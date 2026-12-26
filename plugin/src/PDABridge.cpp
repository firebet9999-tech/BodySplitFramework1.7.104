#include "PDABridge.h"

#include <atomic>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <deque>
#include <fstream>
#include <random>

#include "GeometrySplit.h"
#include "ModGuards.h"
#include "Settings.h"
#include "Splitter.h"
#include "SceneUtil.h"

namespace BSF::PDABridge
{
	namespace
	{
		constexpr std::string_view kPdaEsp = "Player Death Aftermath.esp";
		constexpr std::string_view kPdagxEsp = "PDA_GoreExpansion.esp";

		RE::TESGlobal* g_running = nullptr;   // PDA_IsRunning      0x230B0B
		RE::TESGlobal* g_curator = nullptr;   // PDA_CuratorMode    0x05F5E7
		RE::TESQuest* g_bandit = nullptr;     // pdaBanditQuest     0x00AF72
		RE::TESGlobal* g_group = nullptr;     // PDA_GroupChance    0x06B131 (PDA default 30) - [v49h33]
		RE::TESGlobal* g_uncon = nullptr;     // PDA_UnconsciousChance 0x02DB92 - [v49h49z]

		// a menu PDA / PDAGX shows in curator mode and the button this mod presses (the verdict PDA gives a beheaded player)
		struct Answer
		{
			RE::BGSMessage* msg{ nullptr };
			std::uint32_t button{ 0 };
			const char* what{ "" };
			bool stake{ false };   // [v49h34] the stake ending's menu: answering it starts the ending
		};
		std::vector<Answer> g_answers;
		// [v49h50] user 12/20 11:57: "가로 단면에 대해 엔딩 연출시 시체를 꼬챙이에 꿴다와 갈고리에 건다만 나오게 해서 2가지중 하나만 선택".
		// The ending menus' other buttons get one more condition IN MEMORY (the esp is not touched): GetGlobalValue(g_horizOnly) == 0, a
		// global made at run time. While a horizontal split of the player is in PDA's event it is 1 - those buttons are not shown. A hidden
		// button keeps the others' indices (CK wiki, Options Menu: "Conditionalizing MessageBox buttons will not change their indices"),
		// so PDA / PDAGX read the stake / hook buttons as before.
		RE::TESGlobal* g_horizOnly = nullptr;
		std::vector<std::string> g_keepTexts;   // the two kept buttons' texts (from PDAGX_EndingMenuHeadless 0xB92: stake, hook)
		bool g_horizHeld = false;               // this event holds a horizontal split (not a joined midline one)
		// [v49h54] user 15:39 "상체쪽 팔을 절단한 메쉬로 엔딩이 표현 되었는데 바닥에 드랍된건 발 메쉬야": log 15:33:46 - PDAGX_EndingMenu5 came
		// up with all 5 buttons and no "[PDA] menu shown" line: the callback watch (ChoiceWatch) never caught the choice, so no BSF_PDAStake,
		// so PDAGX treated the split player as a whole body ("gore: both arms (DMF cut=1)" + "gore: feet" = feet on the ground). The choice is
		// no longer read from the callback: when an ending menu (its buttons hold the stake button) closes, BSF_PDAEndingClosed goes to the
		// Papyrus side, which reads PDAGX's own answer (PDAGX_Main.ForcedStyle(): 1 stake / 2 hook, set right after its Show() returns).
		bool g_endingOpen = false;
		int g_endingBoxes = 0;
		bool g_endLinesQueued = false;   // [v49h59] the sewn body's [엔딩] lines queued once (the watch or the menu's close)

		bool g_engaged = false;      // a held split is in PDA
		bool g_override = false;     // PDA_CuratorMode set to 1 by this mod
		float g_curatorWas = 0.0f;   // its value before
		bool g_loadedOverride = false;   // read from the co-save: the save was made while this mod held the curator mode
		float g_loadedWas = 0.0f;
		// [v49h49z] user 23:59 "끝까지 살려고 매달린다는 선택지가 없는 죽음이 확정된 상태창": in PDA's intro (pdaBanditIntroScene, Fragment_3 -
		// PDA's own source) a beheaded player gets no menu at all (straight to pdaBanditScene, then the narration "이것이 끝이다..." - our log
		// 22:20 run); the menu with "끝까지 살려고 매달린다" is asked only in curator mode, and without it PDA rolls PDA_UnconsciousChance for its
		// execution scene. So until the intro is past (bandit quest stage < 10) the curator mode is 0 and the unconscious chance 0: the split
		// player goes the beheaded way, no box; from stage 10 on the curator mode is 1 again (PDA's / PDAGX's ending menus: the player picks)
		bool g_unconOverride = false;
		float g_unconWas = 0.0f;
		bool g_loadedUnconOverride = false;
		float g_loadedUnconWas = 0.0f;
		// [v49h33] user 12/11 11:59: the split upper half gets 1:1 scenes only - PDA_GroupChance held at 0 during the bandit event
		bool g_groupOverride = false;
		float g_groupWas = 0.0f;
		bool g_loadedGroupOverride = false;
		float g_loadedGroupWas = 0.0f;
		int g_answered = 0;
		std::string g_lastAnswer;

		// thread-safe copy of the held pairs for the Papyrus natives (they run on the VM's threads)
		std::mutex g_lock;
		std::unordered_map<RE::FormID, RE::FormID> g_lowerOf;   // upper -> lower
		std::vector<RE::ActorHandle> g_preview;                   // [v49h48t] the animation preview's actors (female, male)
		std::string g_previewStatus;                              // [v49h48t] what the preview plays now (tester line)
		std::unordered_map<RE::FormID, int> g_role;             // 1 upper, 2 lower
		// [v49h34] user 12/11 12:15: the stake ending keeps the halves apart (BSF_PDAHook.OnBsfStake)
		bool g_stakeSent = false;                     // the ending was announced to the Papyrus side for this PDA event
		std::unordered_set<RE::FormID> g_staked;      // lower-half copies on their own stake (under g_lock)

		// [v49h49] user 12/18 17:31: midsagittal splits joined back into one body for PDA (Splitter::PdaRejoinScan) - their sewn seam is
		// kept on them (laid again when their 3D / naked body is rebuilt: PDA's strip, a resurrect, a save load). Co-save record 'PDAS'.
		struct Stitched
		{
			RE::BSGeometry* builtOn{ nullptr };   // identity only: the naked body the seam was laid on
			std::chrono::steady_clock::time_point next{};
			int builds{ 0 };
			int waits{ 0 };
			// [v49h49u] user 18:50: PDA's ending beheaded it - the body without its head, the seam on the severed head on the stake
			bool beheaded{ false };
			RE::ActorHandle head;
			RE::BSGeometry* headBuiltOn{ nullptr };   // identity only: the head's face the seam was laid on
			int headTries{ 0 };
			int headFails{ 0 };
			bool overlay{ false };   // [v49h49v] the body's seam is the overlay texture (BSF_PDAHook put it on): the mesh seam leaves the body out
			bool faceOverlay{ false };   // [v49h49y] the face's too (Face [Ovl#] = BSF_SeamHead.dds) - not saved: checked again after a load
			bool faceChecked{ false };
			bool headPainted{ false };   // [v49h49y] the severed head's face got the painted seam (no mesh seam to look for on it)
			bool headChecked{ false };
			int faceWatch{ 0 };   // [v49h61] seconds of face-state lines logged after the join
			int bodyWatch{ 0 };   // [v49h75] seconds of body-state lines logged after the join (8; again 5 after each body change)
			int bodyTick{ 0 };    // [v49h75] seconds since the join: one body-state line every 20 s after the first 8
			bool bodyHealTried{ false };   // [v49h75] the last-resort heal (only if a body shape still carries a cut)
		};
		std::unordered_map<RE::FormID, Stitched> g_stitched;   // main thread only
		bool g_eventStitched = false;   // a join happened in this PDA event (its lines)

		// [v49h49] the lines of the joined body (BodySplitFramework_PDAStitch.txt, UTF-8, edited by the user): [봉합] when the halves are
		// sewn together, [장면] now and then while PDA's bandit event runs, [엔딩] at the stake ending. Shown as notifications.
		struct LineFile
		{
			std::vector<std::string> stitch, scene, ending;
			bool loaded{ false };
			std::string from;
		};
		LineFile g_lines;
		std::deque<std::pair<std::chrono::steady_clock::time_point, std::string>> g_lineQueue;
		std::chrono::steady_clock::time_point g_nextSceneLine{};
		std::vector<int> g_sceneOrder;
		std::size_t g_sceneNext = 0;
		std::mt19937 g_lineRng{ std::random_device{}() };

		std::string Trim(std::string a_s)
		{
			while (!a_s.empty() && (a_s.back() == ' ' || a_s.back() == '\t' || a_s.back() == '\r' || a_s.back() == '\n')) a_s.pop_back();
			std::size_t b = 0;
			while (b < a_s.size() && (a_s[b] == ' ' || a_s[b] == '\t')) ++b;
			return a_s.substr(b);
		}

		void LoadLines()
		{
			g_lines = {};
			g_lines.loaded = true;
			const char* path = "Data/SKSE/Plugins/BodySplitFramework_PDAStitch.txt";
			std::ifstream f(path, std::ios::binary);
			if (!f) {
				g_lines.from = "file not found";
				logger::info("[PDA] stitch lines: {} not found - no lines", path);
				return;
			}
			std::vector<std::string>* cur = nullptr;
			std::string line;
			bool first = true;
			while (std::getline(f, line)) {
				if (first && line.size() >= 3 && static_cast<unsigned char>(line[0]) == 0xEF && static_cast<unsigned char>(line[1]) == 0xBB &&
					static_cast<unsigned char>(line[2]) == 0xBF) {
					line = line.substr(3);   // UTF-8 BOM
				}
				first = false;
				line = Trim(line);
				if (line.empty() || line[0] == '#' || line[0] == ';') continue;
				if (line.front() == '[' && line.back() == ']') {
					const std::string sec = line.substr(1, line.size() - 2);
					cur = sec == "봉합" || sec == "stitch" ? &g_lines.stitch : sec == "장면" || sec == "scene" ? &g_lines.scene :
					      sec == "엔딩" || sec == "ending" ? &g_lines.ending : nullptr;
					continue;
				}
				if (cur) cur->push_back(line);
			}
			g_lines.from = std::format("{} [봉합] {} / [장면] {} / [엔딩] {}", path, g_lines.stitch.size(), g_lines.scene.size(), g_lines.ending.size());
			logger::info("[PDA] stitch lines read: {}", g_lines.from);
		}

		// the nearest living NPC round the player that is not a follower (PDA's bandits) - the speaker of a {bandit} line
		std::string SpeakerName()
		{
			auto* player = RE::PlayerCharacter::GetSingleton();
			std::string best = "산적";
			float bd = 2500.0f * 2500.0f;
			if (auto* pl = RE::ProcessLists::GetSingleton(); pl && player) {
				for (auto& h : pl->highActorHandles) {
					auto a = h.get();
					if (!a || a.get() == player || a->IsDead() || !a->Get3D() || Splitter::IsFollower(a.get())) continue;
					const float d = a->GetPosition().GetSquaredDistance(player->GetPosition());
					if (d < bd) {
						const char* n = a->GetDisplayFullName();
						if (n && *n) {
							bd = d;
							best = n;
						}
					}
				}
			}
			return best;
		}

		std::string FillLine(std::string a_l)
		{
			auto rep = [&](const std::string& a_k, const std::string& a_v) {
				for (std::size_t at = a_l.find(a_k); at != std::string::npos; at = a_l.find(a_k, at + a_v.size())) a_l.replace(at, a_k.size(), a_v);
			};
			auto* player = RE::PlayerCharacter::GetSingleton();
			const char* pn = player ? player->GetDisplayFullName() : nullptr;
			rep("{player}", pn && *pn ? pn : "그녀");
			if (a_l.find("{bandit}") != std::string::npos) rep("{bandit}", SpeakerName());
			return a_l;
		}

		void QueueLines(const std::vector<std::string>& a_lines, float a_delay, const char* a_what)
		{
			auto& cfg = Settings::Get();
			if (!cfg.pdaStitchLines || a_lines.empty()) return;
			auto t = std::chrono::steady_clock::now() + std::chrono::milliseconds(static_cast<int>(std::max(0.0f, a_delay) * 1000.0f));
			if (!g_lineQueue.empty()) t = std::max(t, g_lineQueue.back().first + std::chrono::milliseconds(static_cast<int>(std::clamp(cfg.pdaLineGap, 0.5f, 30.0f) * 1000.0f)));
			for (const auto& l : a_lines) {
				g_lineQueue.emplace_back(t, l);
				t += std::chrono::milliseconds(static_cast<int>(std::clamp(cfg.pdaLineGap, 0.5f, 30.0f) * 1000.0f));
			}
			logger::info("[PDA] stitch lines: {} line(s) of {} queued", a_lines.size(), a_what);
		}

		void TickLines(bool a_banditRunning)
		{
			auto& cfg = Settings::Get();
			const auto now = std::chrono::steady_clock::now();
			while (!g_lineQueue.empty() && g_lineQueue.front().first <= now) {
				const std::string l = FillLine(g_lineQueue.front().second);
				g_lineQueue.pop_front();
				RE::DebugNotification(l.c_str());
				logger::info("[PDA] line shown: {}", l);
			}
			if (!cfg.pdaStitchLines || !g_eventStitched || !a_banditRunning || g_lines.scene.empty() || !g_lineQueue.empty()) return;
			if (g_nextSceneLine == std::chrono::steady_clock::time_point{}) {
				g_nextSceneLine = now + std::chrono::seconds(20);
				return;
			}
			if (now < g_nextSceneLine) return;
			if (g_sceneNext >= g_sceneOrder.size()) {   // every line once before any comes again
				g_sceneOrder.resize(g_lines.scene.size());
				for (std::size_t i = 0; i < g_sceneOrder.size(); ++i) g_sceneOrder[i] = static_cast<int>(i);
				std::shuffle(g_sceneOrder.begin(), g_sceneOrder.end(), g_lineRng);
				g_sceneNext = 0;
			}
			const std::string l = FillLine(g_lines.scene[g_sceneOrder[g_sceneNext++]]);
			RE::DebugNotification(l.c_str());
			logger::info("[PDA] line shown: {}", l);
			const float every = std::clamp(cfg.pdaSceneLineEvery, 5.0f, 600.0f);
			std::uniform_real_distribution<float> jit(0.8f, 1.2f);
			g_nextSceneLine = now + std::chrono::milliseconds(static_cast<int>(every * jit(g_lineRng) * 1000.0f));
		}

		// the seam on every joined actor: laid again when its 3D or its naked body changed (checked once a second)
		// [v49h49v] the painted body seam: BSF_PDAHook.OnBsfSeamOverlay puts BSF_SeamBody.dds on a free 'Body [Ovl#]' (NiOverride, kept in
		// RaceMenu's co-save) - the sender is the actor
		// [v49h49y] a_what: 1 the body (BSF_SeamBody.dds), 2 the body and the face (+ Face [Ovl#] = BSF_SeamHead.dds), 3 the face alone (the
		// severed head) - BSF_PDAHook.OnBsfSeamOverlay reads it from the event's number (0 = 1: the old event)
		void SendSeamOverlay(RE::Actor* a_actor, int a_what = 1)
		{
			SKSE::ModCallbackEvent ev{ "BSF_PDASeamOverlay", "", static_cast<float>(a_what), a_actor };
			if (auto* src = SKSE::GetModCallbackEventSource()) {
				src->SendEvent(&ev);
				logger::info("[PDA] seam on {:08X}: BSF_PDASeamOverlay sent ({}) - painted as RaceMenu overlays", a_actor->GetFormID(),
					a_what == 3 ? "face: BSF_SeamHead.dds" : a_what == 2 ? "body: BSF_SeamBody.dds + face: BSF_SeamHead.dds" : "body: BSF_SeamBody.dds");
			}
		}

		// [v49h49y] the face's painted seam: checked once its face is there (a High Poly Head face - BSF_SeamHead.dds is drawn in its UV map)
		void CheckFaceOverlay(RE::Actor* a_actor, Stitched& a_st, bool a_send)
		{
			if (!a_st.overlay || a_st.faceChecked || !a_actor) return;
			std::string why;
			a_st.faceOverlay = Geo::SeamOverlayFace(a_actor, &why);
			if (!a_st.faceOverlay && (why == "no 3D" || why == "no face shape")) return;   // not loaded yet: checked again
			a_st.faceChecked = true;
			logger::info("[PDA] seam on {:08X}: face {}", a_actor->GetFormID(), a_st.faceOverlay ? "painted too (High Poly Head face)" : "keeps the mesh seam - " + why);
			if (a_st.faceOverlay && a_send) SendSeamOverlay(a_actor, 2);
		}

		// [v49h49v] user 19:45: PDA Addon's stake body 'Guro Belly Cut 2' / 'Guro Intestines' (ToastGuroOutfits / GuroOutfits 0x1721A8 / 0x1721A9)
		// has the bowel hanging out of the slit belly - an actor wearing either loses the bowel this mod dropped on the ground
		bool WearsGutBody(RE::Actor* a_actor)
		{
			static std::vector<RE::FormID> s_ids;
			static bool s_init = false;
			if (!s_init) {
				s_init = true;
				if (auto* dh = RE::TESDataHandler::GetSingleton()) {
					for (const char* plugin : { "ToastGuroOutfits.esp", "GuroOutfits.esp" }) {
						for (RE::FormID lid : { 0x1721A8u, 0x1721A9u }) {
							if (auto* arm = dh->LookupForm<RE::TESObjectARMO>(lid, plugin)) s_ids.push_back(arm->GetFormID());
						}
					}
				}
			}
			for (const auto id : s_ids) {
				if (a_actor->GetWornArmor(id)) return true;
			}
			return false;
		}

		void TickGutBodies()
		{
			static auto s_next = std::chrono::steady_clock::now();
			const auto now = std::chrono::steady_clock::now();
			if (now < s_next || !Settings::Get().pdaGutBodyNoBowel) return;
			s_next = now + std::chrono::seconds(1);
			for (const auto id : Geo::DroppedOrganActors()) {
				auto* a = RE::TESForm::LookupByID<RE::Actor>(id);
				if (!a || !WearsGutBody(a)) continue;
				const int n = Geo::RemoveDroppedBowel(id);
				logger::info("[PDA] {:08X} wears PDA Addon's slit-belly body (Guro Belly Cut 2 / Guro Intestines: the bowel hangs out of it) - "
							 "the bowel dropped on the ground taken away ({} mesh(es))", id, n);
			}
		}

		// [v49h49w] user 20:42: "하늘로 시체가 날아올라서 공중에서 엔딩이 처리되는 경우가 있어" - test 20:28 (the only multi-stake ending of the
		// session, Papyrus.0.log): pdaBanditAftermathScene.ImpalePlayer -> pdaUtilityScript.ImpaleMultiStake (PDA 3.2.2 line 1112, used when
		// the Toast DM pack is loaded and a follower is with the player) spawns the multi-stake for the severed heads AT victim1 = the head copy,
		// which CreateSeveredHead placed on the player's own body (PlaceActorAtMe), sets its collision to layer 10 (L_PROPS), waits 3 s
		// (ImpaleSound x3), mounts the heads (DM3 MountActor puts them at the device's position then) - and afterwards resurrects the player
		// and puts the impale pose on it right there: the body stood / lay on the stake's collision, in the air.
		// The device is moved aside before the heads go on it: away from every dead body / the player around it, onto the floor found by a ray.
		bool IsDmDevice(RE::TESObjectREFR* a_ref, std::string& a_why)
		{
			auto* base = a_ref ? a_ref->GetBaseObject() : nullptr;
			if (!base || base->GetFormType() != RE::FormType::Activator) return false;
			bool script = false;
			if (auto* vm = RE::BSScript::Internal::VirtualMachine::GetSingleton()) {
				if (auto* pol = vm->GetObjectHandlePolicy()) {
					const auto h = pol->GetHandleForObject(static_cast<RE::VMTypeID>(a_ref->GetFormType()), a_ref);
					RE::BSTSmartPointer<RE::BSScript::Object> obj;
					script = h && vm->FindBoundObject(h, "dse_dm_ActiPlaceableBase", obj) && obj;
				}
			}
			const auto* file = base->GetFile(0);
			std::string fn = file ? std::string(file->GetFilename()) : std::string();
			std::string model;
			if (auto* m = base->As<RE::TESModel>()) model = m->GetModel() ? m->GetModel() : "";
			auto lower = [](std::string x) { for (auto& c : x) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c))); return x; };
			const std::string lf = lower(fn), lm = lower(model);
			const bool named = lf.find("dmpack") != std::string::npos || lm.find("multistake") != std::string::npos;
			a_why = std::format("base {:08X} [{}] model '{}' | DM3 device script {}", base->GetFormID(), fn, model, script ? "attached" : "not found");
			return script || named;
		}

		void TickMultiStake(bool a_banditRunning)
		{
			static std::unordered_set<RE::FormID> s_done;
			static auto s_next = std::chrono::steady_clock::now();
			const auto& cfg = Settings::Get();
			if (!a_banditRunning || !cfg.pdaMoveMultiStake) {
				if (!a_banditRunning) s_done.clear();
				return;
			}
			const auto now = std::chrono::steady_clock::now();
			if (now < s_next) return;
			s_next = now + std::chrono::milliseconds(150);
			auto* pc = RE::PlayerCharacter::GetSingleton();
			auto* tes = RE::TES::GetSingleton();
			if (!pc || !tes || !pc->Get3D()) return;
			std::vector<RE::TESObjectREFR*> found;
			tes->ForEachReferenceInRange(pc, 260.0f, [&](RE::TESObjectREFR* a_ref) {
				if (a_ref && a_ref->GetFormID() >= 0xFF000000 && !s_done.contains(a_ref->GetFormID()) && a_ref->GetBaseObject() &&
					a_ref->GetBaseObject()->GetFormType() == RE::FormType::Activator && a_ref->Get3D() && !a_ref->IsDisabled()) {
					found.push_back(a_ref);
				}
				return RE::BSContainer::ForEachResult::kContinue;
			});
			for (auto* d : found) {
				const RE::FormID id = d->GetFormID();
				std::string why;
				if (!IsDmDevice(d, why)) {
					s_done.insert(id);
					continue;
				}
				s_done.insert(id);   // seen within 0.15 s of its 3D: PDA mounts the heads 3 s after that (ImpaleSound x3)
				// the bodies around it: the player and every dead actor (our lower copies, followers) within 400 u
				const RE::NiPoint3 dp = d->GetPosition();
				std::vector<RE::NiPoint3> bodies;
				auto addBody = [&](RE::Actor* a) {   // the reference and its 3D (a ragdoll drifts away from the reference's own position)
					bodies.push_back(a->GetPosition());
					if (auto* r3 = a->Get3D()) bodies.push_back(r3->world.translate);
					if (auto* pel = SceneUtil::Body3D(a) ? SceneUtil::Body3D(a)->GetObjectByName("NPC Pelvis [Pelv]") : nullptr) bodies.push_back(pel->world.translate);
				};
				addBody(pc);
				tes->ForEachReferenceInRange(d, 400.0f, [&](RE::TESObjectREFR* a_ref) {
					auto* a = a_ref ? a_ref->As<RE::Actor>() : nullptr;
					if (a && a != pc && a->Get3D() && !a->IsDisabled() && a->IsDead()) addBody(a);
					return RE::BSContainer::ForEachResult::kContinue;
				});
				float near0 = 1e9f;
				for (const auto& b : bodies) near0 = std::min(near0, std::hypot(dp.x - b.x, dp.y - b.y));
				if (near0 > 90.0f) {
					logger::info("[PDA] multi-stake {:08X}: nearest body {:.0f} u away - not on a body, left where it is ({})", id, near0, why);
					continue;
				}
				const float away = std::clamp(cfg.pdaMultiStakeAway, 60.0f, 600.0f);
				float bestScore = -1.0f;
				RE::NiPoint3 best{};
				for (int k = 0; k < 16; ++k) {
					const float ang = static_cast<float>(k) * 6.2831853f / 16.0f;
					const RE::NiPoint3 t{ dp.x + std::cos(ang) * away, dp.y + std::sin(ang) * away, dp.z };
					RE::NiPoint3 floor{};
					std::string flog;
					if (!SceneUtil::FloorBelow(d->GetParentCell(), RE::NiPoint3{ t.x, t.y, t.z + 120.0f }, 320.0f, floor, &flog, nullptr, true)) continue;
					if (std::abs(floor.z - dp.z) > 60.0f) continue;   // a ledge / a roof: not there
					float score = 1e9f;
					for (const auto& b : bodies) score = std::min(score, std::hypot(floor.x - b.x, floor.y - b.y));
					if (score > bestScore) bestScore = score, best = floor;
				}
				if (bestScore < 0.0f) {
					logger::info("[PDA] multi-stake {:08X} on the player's body: no floor found {:.0f} u around it - left where it is ({})", id, away, why);
					continue;
				}
				d->SetPosition(best);
				logger::info("[PDA] multi-stake {:08X} spawned on a body ({:.0f} u from it) moved {:.0f} u aside before the heads are mounted - "
							 "nearest body now {:.0f} u away ({} bodies around), floor {:+.0f} u against its old height | {} (PDA.bMoveMultiStake)",
					id, near0, std::hypot(best.x - dp.x, best.y - dp.y), bestScore,
					bodies.size(), best.z - dp.z, why);
			}
		}

		// [v49h49x] faces held dead (HoldDeadFace)
		struct FaceHold
		{
			RE::ObjectRefHandle actor;
			RE::FormID id{ 0 };
			float mod[14]{};
			float pho[16]{};
			int exprIdx{ -1 };
			float exprVal{ 0.0f };
			int fixes{ 0 };
			int logged{ 0 };
			std::chrono::steady_clock::time_point aliveSince{};   // alive again: let go after 5 s of it (a moment of PDA's resurrect does not end it)
		};
		std::vector<FaceHold> g_faces;

		void TickFaces()
		{
			for (auto it = g_faces.begin(); it != g_faces.end();) {
				auto ref = it->actor.get();
				auto* a = ref ? ref->As<RE::Actor>() : nullptr;
				const auto now = std::chrono::steady_clock::now();
				if (a && !a->IsDead()) {
					if (it->aliveSince == std::chrono::steady_clock::time_point{}) it->aliveSince = now;
				} else {
					it->aliveSince = {};
				}
				const bool aliveLong = it->aliveSince != std::chrono::steady_clock::time_point{} && now - it->aliveSince > std::chrono::seconds(5);
				if (a && !a->IsDisabled() && !a->IsDead() && !aliveLong) {
					++it;
					continue;
				}
				if (!a || a->IsDisabled() || aliveLong) {
					logger::info("[PDA] dead face on {:08X} let go: {} ({} time(s) put back)", it->id, !a ? "gone" : a->IsDisabled() ? "disabled" : "alive again",
						it->fixes);
					it = g_faces.erase(it);
					continue;
				}
				auto* fd = a->GetFaceGenAnimationData();
				if (!fd || !fd->modifierKeyFrame.values || !fd->phenomeKeyFrame.values) {
					++it;
					continue;
				}
				auto& h = *it;
				bool fixed = false;
				if (h.exprIdx >= 0 && fd->expressionKeyFrame.values && static_cast<std::uint32_t>(h.exprIdx) < fd->expressionKeyFrame.count &&
					(!fd->exprOverride || std::abs(fd->expressionKeyFrame.values[h.exprIdx] - h.exprVal) > 0.001f)) {
					fd->SetExpressionOverride(h.exprIdx, h.exprVal);
					fixed = true;
				}
				{
					RE::BSSpinLockGuard guard(fd->lock);
					auto& m = fd->modifierKeyFrame;
					const std::uint32_t nm = std::min<std::uint32_t>(m.count, 14);
					const bool look = h.mod[8] > 0.0f || h.mod[9] > 0.0f || h.mod[10] > 0.0f || h.mod[11] > 0.0f;
					for (std::uint32_t i = 0; i < nm; ++i) {
						float want = h.mod[i];
						if ((i == 0 || i == 1) && want < 0.002f) want = 0.002f;        // a dead eye: no blink through it (Mfg Fix merges values != 0)
						if (i == 8 && !look && want < 0.0005f) want = 0.0005f;         // and no eye wander (any Look value != 0 takes all four)
						if (std::abs(m.values[i] - want) > 0.0001f) {
							m.SetValue(i, want);
							fixed = true;
						}
					}
					auto& p = fd->phenomeKeyFrame;
					const std::uint32_t np = std::min<std::uint32_t>(p.count, 16);
					for (std::uint32_t i = 0; i < np; ++i) {
						if (std::abs(p.values[i] - h.pho[i]) > 0.0001f) {
							p.SetValue(i, h.pho[i]);
							fixed = true;
						}
					}
				}
				if (fixed) {
					++h.fixes;
					if (h.fixes > 1 && h.logged < 5) {   // the first write is the hold itself
						++h.logged;
						logger::info("[PDA] dead face on {:08X}: something had changed PDA's expression - put back (#{})", h.id, h.fixes - 1);
					}
				}
				++it;
			}
		}

		void TickSeams()
		{
			auto& cfg = Settings::Get();
			if (g_stitched.empty() || !cfg.pdaSeam) return;
			const auto now = std::chrono::steady_clock::now();
			for (auto it = g_stitched.begin(); it != g_stitched.end();) {
				auto& st = it->second;
				if (now < st.next) {
					++it;
					continue;
				}
				st.next = now + std::chrono::seconds(1);
				auto* a = RE::TESForm::LookupByID<RE::Actor>(it->first);
				if (!a || a->IsDeleted()) {
					logger::info("[PDA] seam: {:08X} gone - forgotten", it->first);
					it = g_stitched.erase(it);
					continue;
				}
				auto* root = SceneUtil::Body3D(a);
				if (!root) {
					++it;
					continue;
				}
				// [v49h61] user 17:45 (photo 17:41: the sewn body with its face gone - hair, eyes, teeth there, the face skin not): the joined
				// body's FaceGen shapes for 15 s after the join, once a second - drawn / culled, partitions shown / hidden, the shape's own
				// alpha - so what takes the face away (and when) is in the log, not guessed
				if (st.faceWatch < 15) {
					++st.faceWatch;
					std::string fl;
					if (auto* fn = a->GetFaceNodeSkinned()) {
						RE::BSVisit::TraverseScenegraphGeometries(fn, [&](RE::BSGeometry* g) {
							if (!g) return RE::BSVisit::BSVisitControl::kContinue;
							std::string parts;
							if (auto* sk = g->GetGeometryRuntimeData().skinInstance.get()) {
								if (auto* dis = netimmerse_cast<RE::BSDismemberSkinInstance*>(sk)) {
									auto& rd = dis->GetRuntimeData();
									for (std::int32_t i = 0; i < rd.numPartitions && rd.partitions; ++i) {
										parts += std::format("{}{}{}", i ? "," : "", rd.partitions[i].slot, rd.partitions[i].editorVisible ? "" : "x");
									}
								}
							}
							float alpha = -1.0f;
							if (auto* lsp = netimmerse_cast<RE::BSLightingShaderProperty*>(g->GetGeometryRuntimeData().properties[RE::BSGeometry::States::kEffect].get())) {
								if (auto* mat = static_cast<RE::BSLightingShaderMaterialBase*>(lsp->material)) alpha = mat->materialAlpha;
							}
							fl += std::format(" '{}'{}{} a{:.2f}{}", g->name.c_str(), g->GetAppCulled() ? " CULLED" : "", parts.empty() ? "" : " [" + parts + "]", alpha,
								g->GetType() == RE::BSGeometry::Type::kDynamicTriShape ? " dyn" : "");
							return RE::BSVisit::BSVisitControl::kContinue;
						});
					} else {
						fl = " no face node";
					}
					logger::info("[FaceWatch] {:08X} +{}s after the join:{}", it->first, st.faceWatch, fl);
				}
				// [v49h75] user 12/25 22:04 (the 4th "one half see-through after the join": only the head and the feet drawn): the joined
				// body's every skinned shape for 8 s after the join, once a second - triangles, triangles still collapsed by a cut, drawn /
				// culled, dismember partitions shown / hidden, the material's alpha - so what is missing (and on which shape) is in the log
				++st.bodyTick;
				if (st.bodyWatch < 8 || st.bodyTick % (st.bodyTick < 180 ? 20 : 120) == 0) {
					st.bodyWatch = std::min(st.bodyWatch + 1, 8);
					std::string bl, bad;
					int shapes = 0, problems = 0, stillCut = 0;
					auto* faceNode = a->GetFaceNodeSkinned();
					RE::BSVisit::TraverseScenegraphGeometries(root, [&](RE::BSGeometry* g) {
						if (!g) return RE::BSVisit::BSVisitControl::kContinue;
						const std::string_view nm = g->name.c_str();
						if (nm.rfind("BSF_", 0) == 0) return RE::BSVisit::BSVisitControl::kContinue;
						for (auto* p = g->parent; p; p = p->parent) {
							if (p == faceNode) return RE::BSVisit::BSVisitControl::kContinue;   // the face: [FaceWatch]
						}
						auto* sk = g->GetGeometryRuntimeData().skinInstance.get();
						auto* part = sk ? sk->skinPartition.get() : nullptr;
						if (!part) return RE::BSVisit::BSVisitControl::kContinue;
						std::uint32_t tris = 0, degen = 0;
						for (std::uint32_t i = 0; i < part->numPartitions; ++i) {
							const auto& pp = part->partitions[i];
							tris += pp.triangles;
							for (std::uint32_t k = 0; pp.triList && k < pp.triangles; ++k) {
								const auto* t = pp.triList + k * 3;
								degen += (t[0] == t[1] && t[1] == t[2]);
							}
						}
						std::string off;
						if (auto* dis = netimmerse_cast<RE::BSDismemberSkinInstance*>(sk)) {
							auto& rd = dis->GetRuntimeData();
							for (std::int32_t i = 0; i < rd.numPartitions && rd.partitions; ++i) {
								if (!rd.partitions[i].editorVisible) off += std::format("{}{}", off.empty() ? "" : ",", rd.partitions[i].slot);
							}
						}
						bool culled = g->GetAppCulled();
						for (auto* p = g->parent; p && !culled; p = p->parent) culled = p->GetAppCulled();
						float alpha = -1.0f;
						if (auto* lsp = netimmerse_cast<RE::BSLightingShaderProperty*>(g->GetGeometryRuntimeData().properties[RE::BSGeometry::States::kEffect].get())) {
							if (auto* mat = static_cast<RE::BSLightingShaderMaterialBase*>(lsp->material)) alpha = mat->materialAlpha;
						}
						++shapes;
						const bool virt = nm.find("Virtual") != std::string_view::npos;   // collision helpers (never drawn)
						stillCut += degen > 16;
						const bool problem = degen > 16 || (culled && !virt && nm.find("Ovl") == std::string_view::npos) || !off.empty();
						const std::string line = std::format(" '{}' t{}{}{}{} a{:.2f}", g->name.c_str(), tris, degen ? std::format(" CUT {}", degen) : std::string(),
							culled ? " CULLED" : "", off.empty() ? "" : " off[" + off + "]", alpha);
						if (problem) {
							++problems;
							if (bad.size() < 2500) bad += line;
						} else if (bl.size() < 1500 && nm.find("Ovl") == std::string_view::npos) {
							bl += line;
						}
						return RE::BSVisit::BSVisitControl::kContinue;
					});
					// the bones the left / right halves hang on: off their pelvis by how much, and their scale (a skin on a moved / shrunk bone is not drawn where it should be)
					std::string bones;
					if (auto* pel = root->GetObjectByName(RE::BSFixedString{ "NPC Pelvis [Pelv]" })) {
						static constexpr const char* kB[] = { "NPC L Thigh [LThg]", "NPC R Thigh [RThg]", "NPC L Calf [LClf]", "NPC R Calf [RClf]", "NPC L Foot [Lft ]",
							"NPC R Foot [Rft ]", "NPC L UpperArm [LUar]", "NPC R UpperArm [RUar]", "NPC L Hand [LHnd]", "NPC R Hand [RHnd]", "NPC Spine2 [Spn2]", "NPC Head [Head]" };
						for (const char* bn : kB) {
							if (auto* b = root->GetObjectByName(RE::BSFixedString{ bn })) {
								bones += std::format(" {} {:.0f}u s{:.2f}", std::string_view(bn).substr(4, 7), b->world.translate.GetDistance(pel->world.translate), b->local.scale);
							}
						}
					}
					logger::info("[BodyWatch] {:08X} +{}s since the join: {} skinned shape(s), {} with a problem{}{} | bones from the pelvis:{} | fine:{}", it->first, st.bodyTick, shapes,
						problems, problems ? " (a cut left on / culled / partitions hidden):" : "", bad, bones.empty() ? " -" : bones, bl.empty() ? " -" : bl);
					// [v49h77] log only: the v49h75 last-resort heal (HealActor, which writes vertex data too) taken out - nothing here writes to a mesh
					if (stillCut > 0 && !st.bodyHealTried) {
						st.bodyHealTried = true;
						logger::warn("[BodyWatch] {:08X}: {} body shape(s) still show a cut {} s after the join (log only, nothing changed)", it->first, stillCut, st.bodyTick);
					}
				}
				if (st.overlay) {
					if (const int tg = Geo::TagSeamOverlays(a); tg > 0) logger::info("[PDA] seam on {:08X}: {} overlay(s) out of CS Extended Translucency", it->first, tg);   // [v49h49z]
				}
				// [v49h49u] PDA's ending beheaded the joined body (it wears the neck stump): its head hidden (every second - a biped update shows
				// it again), its seam laid again without the face; the severed head on the stake gets the face's part of the seam
				bool relay = false;
				if (cfg.pdaHideBeheadedHead) {
					if (const char* bh = Geo::BeheadedBy(a)) {
						const int hid = Geo::HideBeheadedHead(a);
						if (!st.beheaded) {
							st.beheaded = true;
							relay = true;
							logger::info("[PDA] seam on {:08X}: beheaded by PDA ({}) - {} head shape(s) hidden on the sewn body, its seam laid again without the face", it->first, bh, hid);
						} else if (hid > 0) {
							relay = true;   // shown again by a rebuild: the seam may have been laid with the face meanwhile
						}
						auto head = st.head.get();
						if (!head || head->IsDeleted() || head->IsDisabled()) {
							if (auto* h = Geo::FindSeveredHead(a)) {
								st.head = h->GetHandle();
								st.headBuiltOn = nullptr;
								st.headPainted = false;
								st.headChecked = false;
								st.headFails = 0;
								head = st.head.get();
								logger::info("[PDA] seam on {:08X}: its severed head {:08X} '{}' found", it->first, h->GetFormID(), h->GetDisplayFullName());
							} else if (st.headTries++ % 10 == 0) {
								logger::info("[PDA] seam on {:08X}: no severed head (a copy wearing Guro Head Alt) within 6000 u yet", it->first);
							}
						}
						if (head) {
							auto* hroot = SceneUtil::Body3D(head.get());
							RE::BSGeometry* hb = nullptr;
							const bool hhas = hroot && Geo::HasSeam(hroot, nullptr);
							// [v49h49y] painted on the body: the severed head's face painted as well (the same texture as before the cut)
							if (hroot && st.faceOverlay && !st.headPainted && !st.headChecked) {
								std::string why;
								if (Geo::SeamOverlayFace(head.get(), &why)) {
									if (hhas) Geo::RemoveSeam(hroot);
									SendSeamOverlay(head.get(), 3);
									st.headPainted = true;
									st.headChecked = true;
									logger::info("[PDA] seam on the severed head {:08X} of {:08X}: painted (Face [Ovl#] = BSF_SeamHead.dds)", head->GetFormID(), it->first);
								} else if (why != "no 3D" && why != "no face shape") {
									st.headChecked = true;   // the head copy keeps the mesh seam (below)
									logger::info("[PDA] seam on the severed head {:08X}: mesh seam - {}", head->GetFormID(), why);
								}
							}
							if (hroot && !st.headPainted && (!hhas || !st.headBuiltOn) && st.headFails < 5) {
								const auto hr = Geo::AttachSeam(head.get(), &hb, true);
								const bool ok = hr.rfind("seam laid", 0) == 0;
								st.headBuiltOn = ok ? hb : nullptr;
								st.headFails = ok ? 0 : st.headFails + 1;
								logger::info("[PDA] seam on the severed head {:08X} of {:08X}: {}{}", head->GetFormID(), it->first, hr,
									ok ? "" : std::format(" (try {} of 5)", st.headFails));
							}
						}
					}
				}
				RE::BSGeometry* body = nullptr;
				const bool has = Geo::HasSeam(root, &body);
				if (has && body == st.builtOn && !relay) {
					++it;
					continue;
				}
				if (!body) {   // dressed (no naked body skin): the seam waits under the armour for the strip
					if (has) Geo::RemoveSeam(root);
					if (st.waits++ < 3) logger::info("[PDA] seam on {:08X}: no naked body skin now (dressed) - waits", it->first);
					st.builtOn = nullptr;
					++it;
					continue;
				}
				RE::BSGeometry* built = nullptr;
				CheckFaceOverlay(a, st, true);   // [v49h49y] after a load, or the face was not there at the join
				const auto r = Geo::AttachSeam(a, &built, false, st.overlay, st.faceOverlay);
				st.builtOn = built;
				++st.builds;
				if (has) {   // [v49h75] the body was built anew: 5 more seconds of [BodyWatch] (and one more last-resort heal if a cut shows)
					st.bodyWatch = std::min(st.bodyWatch, 3);
					st.bodyHealTried = false;
				}
				logger::info("[PDA] seam on {:08X} ({} #{}): {}", it->first, has ? "body changed" : "laid", st.builds, r);
				++it;
			}
		}

		// ---- the message box queue (CommonLibSSE-NG upstream, RE'd by alandtse: MessageBoxMenu::GetQueue / RemoveMessageFromQueue /
		// SelectOption). The queue holds the message on screen until it is answered; SE 519819 / AE 406362, remove SE 51426 / AE 52284.
		RE::BSTArray<RE::MessageBoxData*>& MessageQueue()
		{
			static REL::Relocation<RE::BSTArray<RE::MessageBoxData*>*> queue{ RELOCATION_ID(519819, 406362) };
			return *queue;
		}

		[[maybe_unused]] void RemoveFromQueue(RE::MessageBoxData* a_data)   // [v49h49z] unused since the auto answer was removed
		{
			using func_t = void (*)(void*, RE::MessageBoxData*);
			static REL::Relocation<func_t> func{ RELOCATION_ID(51426, 52284) };
			func(nullptr, a_data);   // the menu argument is not used (the queue is global); destroys a_data
		}

		std::vector<std::string> ButtonTexts(RE::BGSMessage* a_msg)
		{
			std::vector<std::string> out;
			if (!a_msg) {
				return out;
			}
			for (auto* b : a_msg->menuButtons) {
				out.emplace_back(b ? b->text.c_str() : "");
			}
			return out;
		}

		// [v49h49z] user 23:29: the auto answer is gone. The stake ending of this mod (BSF_PDAStake: the upper half as PDAGX's bisect upper
		// half, the lower half on a stake of its own) followed the button this mod pressed; it now follows the button the PLAYER presses -
		// the message's callback (PDA's Message.Show() waiting for its button) is wrapped: the original runs first, unchanged, then the
		// choice is read. Nothing is pressed, nothing is taken off the queue.
		void StakeChosen(const char* a_what);
		std::unordered_set<RE::IMessageBoxCallback*> g_watching;   // main thread only

		class ChoiceWatch final : public RE::IMessageBoxCallback
		{
		public:
			ChoiceWatch(RE::BSTSmartPointer<RE::IMessageBoxCallback> a_orig, std::uint8_t a_first, const char* a_what, std::uint32_t a_stakeButton, bool a_stake,
				std::vector<std::string> a_texts, std::vector<int> a_shownToOrig) :
				orig(std::move(a_orig)), first(a_first), what(a_what), stakeButton(a_stakeButton), stake(a_stake), texts(std::move(a_texts)), shownToOrig(std::move(a_shownToOrig))
			{}
			~ChoiceWatch() override { g_watching.erase(this); }
			void Run(Message a_msg) override
			{
				const int shown = static_cast<int>(a_msg) - static_cast<int>(first);
				// [v49h50] hidden buttons (horizontal split: stake / hook only): the shown button's index in the message's own list
				const int b = shown >= 0 && shown < static_cast<int>(shownToOrig.size()) ? shownToOrig[shown] : shown;
				if (orig) {
					orig->Run(a_msg);
				}
				++g_answered;
				const std::string pressed = b >= 0 && b < static_cast<int>(texts.size()) ? texts[b] : std::string{ "?" };
				{
					std::lock_guard lk(g_lock);
					g_lastAnswer = std::format("{} -> 플레이어가 {}번 '{}'", what, b, pressed);
				}
				logger::info("[PDA] menu {}: the player chose button {} '{}'{}", what, b, pressed,
					stake && b == static_cast<int>(stakeButton) ? " - the stake ending: this mod's halves follow" : "");
				if (stake && b == static_cast<int>(stakeButton)) {
					StakeChosen(what);
				}
			}

		private:
			RE::BSTSmartPointer<RE::IMessageBoxCallback> orig;
			std::uint8_t first{ 0 };
			const char* what{ "" };
			std::uint32_t stakeButton{ 0 };
			bool stake{ false };
			std::vector<std::string> texts;
			std::vector<int> shownToOrig;
		};

		// the message on screen is one of PDA's / PDAGX's bandit menus (its buttons, all of them in order, are that message's) -> watch it
		bool WatchMenu()
		{
			auto& q = MessageQueue();
			if (q.empty()) {
				return false;
			}
			auto* d = q.back();
			if (!d || !d->callback || g_watching.contains(d->callback.get())) {
				static RE::MessageBoxData* s_said = nullptr;   // [v49h54] once per box
				if (d && !d->callback && g_endingOpen && s_said != d) {
					s_said = d;
					logger::info("[PDA] ending menu: no callback on the box - not watched (the close decides)");
				}
				return false;
			}
			for (const auto& a : g_answers) {
				const auto texts = ButtonTexts(a.msg);
				if (texts.empty() || d->buttonText.empty() || texts.size() < d->buttonText.size()) {
					continue;
				}
				// [v49h50] the shown buttons are the message's own, in order, some maybe hidden by their conditions
				std::vector<int> map;
				std::size_t j = 0;
				bool same = true;
				for (std::uint32_t i = 0; i < d->buttonText.size(); ++i) {
					const char* shown = d->buttonText[i].c_str();
					while (j < texts.size() && (!shown || texts[j] != shown)) ++j;
					if (j >= texts.size()) {
						same = false;
						break;
					}
					map.push_back(static_cast<int>(j++));
				}
				if (!same) {
					continue;
				}
				auto* w = new ChoiceWatch(d->callback, static_cast<std::uint8_t>(d->unk4C), a.what, a.button, a.stake, texts, map);
				g_watching.insert(w);
				d->callback = RE::BSTSmartPointer<RE::IMessageBoxCallback>(w);
				logger::info("[PDA] menu shown: {} {:08X} ({} of {} buttons shown{}) - left to the player (watched{})", a.what, a.msg ? a.msg->GetFormID() : 0,
					d->buttonText.size(), texts.size(), g_horizOnly && g_horizOnly->value > 1.5f ? ", stake only" : (g_horizOnly && g_horizOnly->value > 0.5f ? ", horizontal split: stake / hook only" : ""),
					a.stake ? std::format(", button {} '{}' starts the halves' stake ending", a.button, a.button < texts.size() ? texts[a.button] : std::string{ "?" }) : std::string{});
				return true;
			}
			{   // [v49h54] why an ending menu was not watched (once per box)
				static RE::MessageBoxData* s_said = nullptr;
				if (g_endingOpen && s_said != d) {
					s_said = d;
					std::string shown;
					for (auto& t : d->buttonText) shown += std::format("{}'{}'", shown.empty() ? "" : ", ", t.c_str() ? t.c_str() : "");
					logger::info("[PDA] ending menu: its buttons matched none of the known menus' button lists ({}) - not watched (the close decides)", shown);
				}
			}
			return false;
		}

		void StakeChosen(const char*)
		{
			// [v49h34] the stake ending starts now (PDA's black-out comes next): the Papyrus side marks each upper half as PDAGX's bisect
			// upper half (no gore body / no limbs on the ground) before PDA impales it, then puts the lower half on its own stake
			if (g_eventStitched && !g_endLinesQueued) {   // [v49h49]
				g_endLinesQueued = true;
				QueueLines(g_lines.ending, 1.0f, "[엔딩]");
			}
			// [v49h54] BSF_PDAStake is no longer sent from here: the ending menu's close (BSF_PDAEndingClosed) lets the Papyrus side read
			// PDAGX's own answer, whether this watch caught the button or not
		}

		bool EventHoldsBoxes();    // [v49h49m] the bandit event's sequence (below) holds other message boxes back now
		void HoldForeignBoxes();


		// [v49h54] the box just opened: one of the bandit ending menus (its buttons hold the stake button)? Remembered for its close; the
		// in-memory stake / hook-only conditions are evaluated here once and logged (log 15:33:46: all 5 buttons were shown with the
		// horizontal-split global at 1 - to see whether the condition itself says "hide" or the game did not ask it)
		void NoteEndingBox()
		{
			auto& q = MessageQueue();
			auto* d = q.empty() ? nullptr : q.back();
			if (!d || g_keepTexts.empty()) return;
			std::vector<std::string> shown;
			for (auto& s2 : d->buttonText) shown.emplace_back(s2.c_str() ? s2.c_str() : "");
			if (std::find(shown.begin(), shown.end(), g_keepTexts[0]) == shown.end()) return;
			g_endingOpen = true;
			++g_endingBoxes;
			std::string list;
			for (const auto& t : shown) list += (list.empty() ? "" : " / ") + t;
			std::string diag;
			auto* pl = RE::PlayerCharacter::GetSingleton();
			for (const auto& a : g_answers) {
				if (!a.stake || !a.msg || ButtonTexts(a.msg).size() != shown.size()) continue;
				std::string one;
				for (auto* b : a.msg->menuButtons) {
					if (!b) continue;
					const bool has = b->conditions.head != nullptr;
					const bool ok = !has || b->conditions(pl, pl);
					one += std::format("{}'{}' {}", one.empty() ? "" : ", ", b->text.c_str(), has ? (ok ? "cond TRUE" : "cond false") : "no cond");
				}
				diag += std::format(" | {} {:08X}: {}", a.what, a.msg->GetFormID(), one);
			}
			logger::info("[PDA] ending menu opened ({} button(s) shown: {}), callback {} | horizontal-split global {:.0f}{}", shown.size(), list,
				d->callback ? "set" : "NONE", g_horizOnly ? g_horizOnly->value : -1.0f, diag);
		}

		void EndingClosed()
		{
			if (!g_endingOpen) return;
			g_endingOpen = false;
			// [v49h59] a sewn midline split: stake is its only ending (PDA.bSagStakeOnly) - its [엔딩] lines start when the menu closes,
			// whether the callback watch caught the button or not
			if (g_eventStitched && !g_endLinesQueued && Settings::Get().pdaSagStakeOnly && g_horizOnly && g_horizOnly->value > 1.5f) {
				g_endLinesQueued = true;
				QueueLines(g_lines.ending, 1.0f, "[엔딩]");
				logger::info("[PDA] ending menu closed on the sewn body (stake only): its [엔딩] lines queued");
			}
			if (!g_horizHeld || !Settings::Get().pdaEndingHalves) {
				logger::info("[PDA] ending menu closed - no horizontal split held / PDA.bEndingHalves off: nothing sent");
				return;
			}
			SKSE::ModCallbackEvent ev{ "BSF_PDAEndingClosed", "", static_cast<float>(g_endingBoxes), RE::PlayerCharacter::GetSingleton() };
			if (auto* src = SKSE::GetModCallbackEventSource()) {
				src->SendEvent(&ev);
			}
			logger::info("[PDA] ending menu closed: BSF_PDAEndingClosed sent - the Papyrus side reads PDAGX's answer (stake / hook) and keeps the halves apart");
		}

		class MenuSink final : public RE::BSTEventSink<RE::MenuOpenCloseEvent>
		{
		public:
			RE::BSEventNotifyControl ProcessEvent(const RE::MenuOpenCloseEvent* a_event, RE::BSTEventSource<RE::MenuOpenCloseEvent>*) override
			{
				const char* name = a_event ? a_event->menuName.c_str() : nullptr;
				if (a_event && a_event->opening && g_engaged && name && std::string_view(name) == RE::MessageBoxMenu::MENU_NAME) {
					// [v49h49n] measurement: every message box during PDA's event (what PDA asks / tells, when)
					SKSE::GetTaskInterface()->AddTask([]() {
						auto& q = MessageQueue();
						auto* d = q.empty() ? nullptr : q.back();
						const char* t = d ? d->bodyText.c_str() : nullptr;
						logger::info("[PDA] message box opened during the event ({} button(s)): '{}'", d ? d->buttonText.size() : 0, std::string(t ? t : "").substr(0, 120));
					});
				}
				if (a_event && a_event->opening && name && std::string_view(name) == RE::MessageBoxMenu::MENU_NAME && EventHoldsBoxes()) {
					SKSE::GetTaskInterface()->AddTask([]() { HoldForeignBoxes(); });   // [v49h49m] PDA's narration waits for our window
				}
				// [v49h49z] user 23:29 "PDA 선택창이 스킵되는 ... 기능 자체를 그냥 없애버려": the menus are no longer answered by this mod - the
				// player chooses; the stake ending's choice is only watched (its callback wrapped) so the halves' ending still starts
				if (a_event && a_event->opening && g_engaged && name && std::string_view(name) == RE::MessageBoxMenu::MENU_NAME) {
					SKSE::GetTaskInterface()->AddTask([]() {
						if (g_engaged) {
							NoteEndingBox();   // [v49h54] before WatchMenu (it may wrap the callback)
							WatchMenu();
						}
					});
				}
				// [v49h54] the ending menu's close: the choice is read on the Papyrus side from PDAGX's answer
				if (a_event && !a_event->opening && g_engaged && name && std::string_view(name) == RE::MessageBoxMenu::MENU_NAME) {
					SKSE::GetTaskInterface()->AddTask([]() { EndingClosed(); });
				}
				return RE::BSEventNotifyControl::kContinue;
			}
		};
		MenuSink g_menuSink;

		// ---------------------------------------------------------------- [v49h49m] the bandit event's sequence
		// User 12/19 15:58 / 16:04 / 16:11: right after PDA has stripped the dead player (pdaBanditScene phase 5: unequipPlayerItems, then
		// SetStage(11) - PDA's own source), the bandit says the user's lines (subtitles, mouth moving with the Korean vowels - no voice
		// yet), then a window with the user's text, then - when it is closed - the organs come off the halves (they used to drop when PDA's
		// scene began). PDA's own narration window (Fragment_11, Debug.MessageBox about 1 s after the strip) is held back while this
		// runs and shown after ours. The text is the user's: Data/SKSE/Plugins/BodySplitFramework_PDAEvent.txt (UTF-8).
		struct EvLine
		{
			std::string text;
			float seconds{ 0.0f };   // 0 = from the text's length
			std::string voice;       // reserved: a voice file (.fuz) - not played yet (logged)
		};
		struct EventFile
		{
			std::vector<EvLine> lines;
			std::string window;
			bool subtitle{ true };   // false = shown as notifications
			bool loaded{ false };
			bool sag{ false };   // [v49h49t] read from the midline split's file
			std::string from;
		};
		EventFile g_ev;
		std::chrono::steady_clock::time_point g_sagWaitT0{};   // [v49h49t] PDA began with a midline split not joined yet

		enum class Seq
		{
			kIdle,
			kWait,
			kLines,
			kWindow,
			kDone
		};
		Seq g_seq = Seq::kIdle;
		std::chrono::steady_clock::time_point g_seqAt{}, g_seqStart{}, g_lineStart{}, g_lineEnd{}, g_mouthEnd{};
		std::size_t g_lineIdx = 0;
		RE::ActorHandle g_speaker;
		std::string g_lineShown;
		RE::MessageBoxData* g_ourBox = nullptr;   // identity only
		std::atomic<bool> g_boxClosed{ false };
		std::vector<std::string> g_heldBoxes;
		int g_heldBoxCount = 0;

		// one mouth shape: phoneme (Skyrim order: 0 Aah, 1 BigAah, 2 BMP, 3 ChJSh, 4 DST, 5 Eee, 6 Eh, 7 FV, 8 I, 9 K, 10 N, 11 Oh,
		// 12 OohQ, 13 R, 14 Th, 15 W; -1 = closed) from t (s) on
		struct Mouth
		{
			float t;
			int ph;
			float v;
		};
		std::vector<Mouth> g_mouth;
		float g_mouthLen = 0.0f;
		float g_mouthCur[16]{};

		std::vector<std::uint32_t> Utf8Points(const std::string& a_s)
		{
			std::vector<std::uint32_t> out;
			for (std::size_t i = 0; i < a_s.size();) {
				const auto c = static_cast<unsigned char>(a_s[i]);
				std::uint32_t cp = c;
				int n = 1;
				if (c >= 0xF0) { cp = c & 0x07; n = 4; } else if (c >= 0xE0) { cp = c & 0x0F; n = 3; } else if (c >= 0xC0) { cp = c & 0x1F; n = 2; }
				for (int k = 1; k < n && i + k < a_s.size(); ++k) cp = (cp << 6) | (static_cast<unsigned char>(a_s[i + k]) & 0x3F);
				out.push_back(cp);
				i += n;
			}
			return out;
		}

		// the mouth follows the text: each Hangul syllable opens it on its vowel (ㅏ wide, ㅓ/ㅑ open, ㅗ/ㅛ round, ㅜ/ㅠ/ㅡ narrow round /
		// flat, ㅣ/ㅐ/ㅔ spread), ㅁ/ㅂ/ㅃ/ㅍ close the lips before it, a final ㅁ/ㅂ/ㅍ closes them after; spaces and punctuation pause
		float BuildMouth(const std::string& a_text, std::vector<Mouth>& a_out)
		{
			a_out.clear();
			float t = 0.0f;
			auto add = [&](int a_ph, float a_v, float a_dur) {
				a_out.push_back({ t, a_ph, a_v });
				t += a_dur;
			};
			static constexpr int kVowel[21] = { 1, 6, 0, 6, 0, 6, 0, 6, 11, 15, 15, 15, 11, 12, 15, 15, 15, 12, 8, 8, 5 };
			static constexpr float kOpen[21] = { 1.0f, 0.8f, 0.9f, 0.8f, 0.8f, 0.8f, 0.8f, 0.8f, 0.9f, 0.8f, 0.8f, 0.7f, 0.9f, 0.8f, 0.8f, 0.8f, 0.7f, 0.8f, 0.6f, 0.6f, 0.7f };
			for (const auto cp : Utf8Points(a_text)) {
				if (cp >= 0xAC00 && cp <= 0xD7A3) {
					const std::uint32_t s = cp - 0xAC00, L = s / 588, V = (s % 588) / 28, T = s % 28;
					if (L == 6 || L == 7 || L == 8 || L == 17) add(2, 0.9f, 0.05f);          // ㅁ ㅂ ㅃ ㅍ: lips together first
					else if (L == 9 || L == 10 || L == 12 || L == 13 || L == 14) add(3, 0.6f, 0.04f);   // ㅅ ㅆ ㅈ ㅉ ㅊ
					add(kVowel[V], kOpen[V], T ? 0.10f : 0.13f);
					if (T == 16 || T == 17 || T == 18 || T == 26) add(2, 0.9f, 0.05f);       // final ㅁ ㅂ ㅄ ㅍ
					else if (T) add(10, 0.4f, 0.04f);                                          // other finals: a short half-closed shape
				} else if (cp == ' ' || cp == '\t') {
					add(-1, 0.0f, 0.07f);
				} else if (cp == '.' || cp == ',' || cp == '!' || cp == '?' || cp == 0x2026 || cp == '~') {
					add(-1, 0.0f, 0.22f);
				} else if (cp < 0x80 && std::isalpha(static_cast<int>(cp))) {
					const char c = static_cast<char>(std::tolower(static_cast<int>(cp)));
					const int ph = c == 'a' ? 1 : c == 'e' ? 6 : c == 'i' ? 5 : c == 'o' ? 11 : c == 'u' ? 12 : (c == 'm' || c == 'b' || c == 'p') ? 2 : -2;
					if (ph != -2) add(ph, 0.8f, 0.07f);
				}
			}
			add(-1, 0.0f, 0.0f);
			return t;
		}

		// [v49h49t] user 18:14: the midline split has its own lines / window (BodySplitFramework_PDAEvent_Sagittal.txt, same form)
		void LoadEvent(bool a_sag = false)
		{
			g_ev = {};
			g_ev.loaded = true;
			g_ev.sag = a_sag;
			const char* path = a_sag ? "Data/SKSE/Plugins/BodySplitFramework_PDAEvent_Sagittal.txt" : "Data/SKSE/Plugins/BodySplitFramework_PDAEvent.txt";
			std::ifstream f(path, std::ios::binary);
			if (!f) {
				g_ev.from = "file not found";
				logger::info("[PDAEvent] {} not found - no lines / window ({})", path,
					a_sag ? "the midline halves are joined + their organs drop when PDA's scene begins, as before" : "organs drop when PDA's scene begins, as before");
				return;
			}
			int sec = 0;   // 1 lines, 2 window, 3 settings
			std::string line;
			bool first = true;
			std::vector<std::string> win;
			while (std::getline(f, line)) {
				if (first && line.size() >= 3 && static_cast<unsigned char>(line[0]) == 0xEF && static_cast<unsigned char>(line[1]) == 0xBB &&
					static_cast<unsigned char>(line[2]) == 0xBF) {
					line = line.substr(3);
				}
				first = false;
				line = Trim(line);
				if (line.empty()) {
					if (sec == 2 && !win.empty()) win.emplace_back();   // a blank line inside the window text is kept
					continue;
				}
				if (line[0] == '#' || line[0] == ';') continue;
				if (line.front() == '[' && line.back() == ']') {
					const std::string name = line.substr(1, line.size() - 2);
					sec = name == "대사" || name == "lines" ? 1 : name == "창" || name == "window" ? 2 : name == "설정" || name == "settings" ? 3 : 0;
					continue;
				}
				if (sec == 1) {
					EvLine l;
					std::string rest = line;
					for (std::size_t bar = rest.find('|'); bar != std::string::npos; bar = rest.find('|')) {
						const std::string opt = Trim(rest.substr(bar + 1));
						rest = Trim(rest.substr(0, bar));
						const auto eq = opt.find('=');
						if (eq == std::string::npos) continue;
						const std::string k = Trim(opt.substr(0, eq)), v = Trim(opt.substr(eq + 1));
						if (k == "초" || k == "seconds") {
							try { l.seconds = std::stof(v); } catch (...) {}
						} else if (k == "음성" || k == "voice") {
							l.voice = v;
						}
					}
					l.text = rest;
					if (!l.text.empty()) g_ev.lines.push_back(std::move(l));
				} else if (sec == 2) {
					win.push_back(line);
				} else if (sec == 3) {
					const auto eq = line.find('=');
					if (eq != std::string::npos && Trim(line.substr(0, eq)) == "표시") {
						g_ev.subtitle = Trim(line.substr(eq + 1)) != "알림";
					}
				}
			}
			while (!win.empty() && win.back().empty()) win.pop_back();
			for (std::size_t i = 0; i < win.size(); ++i) g_ev.window += (i ? "\n" : "") + win[i];
			g_ev.from = std::format("{} - {} line(s), window {} chars, shown as {} ({} split)", path, g_ev.lines.size(), g_ev.window.size(),
				g_ev.subtitle ? "subtitles" : "notifications", a_sag ? "midline" : "horizontal");
			logger::info("[PDAEvent] read: {}", g_ev.from);
		}

		bool EventHasContent() { return !g_ev.lines.empty() || !g_ev.window.empty(); }

		bool EventHoldsBoxes() { return g_seq == Seq::kLines || g_seq == Seq::kWindow || g_seq == Seq::kWait; }

		RE::Actor* PickSpeaker()
		{
			auto* player = RE::PlayerCharacter::GetSingleton();
			RE::Actor* best = nullptr;
			float bd = 2500.0f * 2500.0f;
			if (auto* pl = RE::ProcessLists::GetSingleton(); pl && player) {
				for (auto& h : pl->highActorHandles) {
					auto a = h.get();
					if (!a || a.get() == player || a->IsDead() || !a->Get3D() || Splitter::IsFollower(a.get()) || Splitter::Get().IsCopy(a->GetFormID())) continue;
					const float d = a->GetPosition().GetSquaredDistance(player->GetPosition());
					if (d < bd) {
						bd = d;
						best = a.get();
					}
				}
			}
			return best;
		}

		void SubtitleShow(RE::Actor* a_sp, const std::string& a_text)
		{
			auto* sm = RE::SubtitleManager::GetSingleton();
			auto* player = RE::PlayerCharacter::GetSingleton();
			if (!sm || !a_sp || !player) return;
			RE::BSSpinLockGuard g(sm->lock);
			RE::SubtitleInfo info{};
			info.speaker = a_sp->CreateRefHandle();
			info.subtitle = a_text.c_str();
			info.targetDistance = a_sp->GetPosition().GetDistance(player->GetPosition());
			info.forceDisplay = true;
			sm->subtitles.push_back(info);
		}

		void SubtitleHide(RE::Actor* a_sp, const std::string& a_text)
		{
			auto* sm = RE::SubtitleManager::GetSingleton();
			if (!sm) return;
			RE::BSSpinLockGuard g(sm->lock);
			for (auto it = sm->subtitles.begin(); it != sm->subtitles.end();) {
				const char* t = it->subtitle.c_str();
				auto sp = it->speaker.get();
				if (t && a_text == t && (!a_sp || sp.get() == a_sp)) {
					it = sm->subtitles.erase(it);
				} else {
					++it;
				}
			}
		}

		void MouthSet(RE::Actor* a_sp, int a_ph, float a_v, bool a_snap)
		{
			auto* fd = a_sp ? a_sp->GetFaceGenAnimationData() : nullptr;
			if (!fd || !fd->phenomeKeyFrame.values) return;
			const std::uint32_t n = std::min<std::uint32_t>(fd->phenomeKeyFrame.count, 16);
			for (std::uint32_t i = 0; i < n; ++i) {
				const float want = static_cast<int>(i) == a_ph ? a_v : 0.0f;
				g_mouthCur[i] = a_snap ? want : g_mouthCur[i] + (want - g_mouthCur[i]) * 0.55f;
				fd->phenomeKeyFrame.SetValue(i, g_mouthCur[i]);
			}
		}

		class EvBoxCallback final : public RE::IMessageBoxCallback
		{
		public:
			void Run(Message) override { g_boxClosed = true; }
		};

		bool ShowOurBox(const std::string& a_text)
		{
			auto* fm = RE::MessageDataFactoryManager::GetSingleton();
			auto* is = RE::InterfaceStrings::GetSingleton();
			auto* cr = fm && is ? fm->GetCreator<RE::MessageBoxData>(is->messageBoxData) : nullptr;
			auto* mb = cr ? cr->Create() : nullptr;
			if (!mb) return false;
			mb->unk4C = 4;
			mb->unk38 = 10;
			mb->bodyText = a_text.c_str();
			mb->buttonText.push_back(RE::BSString("OK"));
			mb->callback = RE::make_smart<EvBoxCallback>();
			g_boxClosed = false;
			g_ourBox = mb;
			mb->QueueMessage();
			return true;
		}

		// PDA's own narration (one button, not ours) waits until our window is closed - taken off the queue now, shown again after ours
		void HoldForeignBoxes()
		{
			if (!EventHoldsBoxes()) return;
			auto& q = MessageQueue();
			bool removed = false;
			for (std::uint32_t i = 0; i < q.size();) {
				auto* d = q[i];
				if (d && d != g_ourBox && d->buttonText.size() <= 1) {
					const char* t = d->bodyText.c_str();
					g_heldBoxes.emplace_back(t ? t : "");
					++g_heldBoxCount;
					logger::info("[PDAEvent] a message box held back until our window is closed: '{}'", std::string(t ? t : "").substr(0, 120));
					RemoveFromQueue(d);
					removed = true;
					continue;   // the queue moved down
				}
				++i;
			}
			if (removed && MessageQueue().empty()) {
				if (auto* ui = RE::UIMessageQueue::GetSingleton()) {
					ui->AddMessage(RE::BSFixedString(RE::MessageBoxMenu::MENU_NAME.data()), RE::UI_MESSAGE_TYPE::kHide, nullptr);
				}
			}
		}

		// [v49h49p] user 17:16: the lines stood on top of each other on screen. Taking our entry out of SubtitleManager's list (SubtitleHide)
		// evidently did not clear what the HUD already showed (log 17:06: line 2 started 4.0 s after line 1, one at a time on our side). The engine's own clear (KillSubtitles,
		// SubtitleManager 51755/52628 - what the game calls when it drops every subtitle) between two lines leaves one line at a time.
		void SubtitleClear()
		{
			if (auto* sm = RE::SubtitleManager::GetSingleton()) sm->KillSubtitles();
		}

		void EndLine()
		{
			auto sp = g_speaker.get();
			if (!g_lineShown.empty()) {
				SubtitleHide(sp.get(), g_lineShown);
				if (g_ev.subtitle) SubtitleClear();
			}
			if (sp) MouthSet(sp.get(), -1, 0.0f, true);
			g_lineShown.clear();
		}

		void FinishEvent(const char* a_why)
		{
			if (g_seq == Seq::kDone || g_seq == Seq::kIdle) return;
			EndLine();
			g_seq = Seq::kDone;
			g_ourBox = nullptr;
			const float took = std::chrono::duration<float>(std::chrono::steady_clock::now() - g_seqStart).count();
			logger::info("[PDAEvent] done ({}) after {:.1f} s - the organs come off now; {} held message box(es) shown again", a_why, took, g_heldBoxes.size());
			for (const auto& t : g_heldBoxes) RE::DebugMessageBox(t.c_str());
			g_heldBoxes.clear();
		}

		bool StartLine()
		{
			if (g_lineIdx >= g_ev.lines.size()) return false;
			auto sp = g_speaker.get();
			const auto& l = g_ev.lines[g_lineIdx];
			g_lineShown = FillLine(l.text);
			float mouth = BuildMouth(g_lineShown, g_mouth);
			float dur = std::max(1.2f, mouth + 0.8f);
			if (l.seconds > 0.0f) {
				dur = std::clamp(l.seconds, 0.5f, 60.0f);
				if (mouth > dur - 0.2f && mouth > 0.0f) {   // the given time is shorter: speak faster (at most 1.7x)
					const float k = std::max(1.0f / 1.7f, (dur - 0.2f) / mouth);
					for (auto& m : g_mouth) m.t *= k;
					mouth *= k;
				}
			}
			g_mouthLen = mouth;
			const auto now = std::chrono::steady_clock::now();
			g_lineStart = now;
			g_mouthEnd = now + std::chrono::milliseconds(static_cast<int>(mouth * 1000.0f));
			g_lineEnd = now + std::chrono::milliseconds(static_cast<int>(dur * 1000.0f));
			for (float& c : g_mouthCur) c = 0.0f;
			if (g_ev.subtitle && sp) {
				SubtitleClear();   // [v49h49p] nothing else on screen under the new line
				SubtitleShow(sp.get(), g_lineShown);
			} else {
				RE::DebugNotification(g_lineShown.c_str());
			}
			logger::info("[PDAEvent] line {}/{} by {:08X} '{}': '{}' - {:.1f} s (mouth {:.1f} s, {} shapes){}", g_lineIdx + 1, g_ev.lines.size(),
				sp ? sp->GetFormID() : 0, sp ? sp->GetDisplayFullName() : "?", g_lineShown, dur, mouth, g_mouth.size(),
				l.voice.empty() ? "" : std::format(" | voice '{}' given - voice files are not played yet (mouth only)", l.voice));
			return true;
		}

		void TickEvent(bool a_banditRunning)
		{
			auto& cfg = Settings::Get();
			if (g_seq == Seq::kIdle) {
				if (!cfg.pdaEventSeq || !a_banditRunning || !g_bandit) return;
				// [v49h49t] a midline split (waiting to be joined, or joined already) reads the midline file
				const bool sag = Splitter::Get().PdaSagPending() > 0 || g_eventStitched;
				if (!g_ev.loaded || g_ev.sag != sag) LoadEvent(sag);
				if (!EventHasContent()) return;
				const auto stage = g_bandit->GetCurrentStageID();
				if (stage < static_cast<std::uint16_t>(std::max(0, cfg.pdaEventStage))) return;
				g_seq = Seq::kWait;
				g_seqStart = std::chrono::steady_clock::now();
				g_seqAt = g_seqStart + std::chrono::milliseconds(static_cast<int>(std::clamp(cfg.pdaEventDelay, 0.0f, 30.0f) * 1000.0f));
				logger::info("[PDAEvent] PDA's bandit quest at stage {} (the player stripped) - the bandit's lines start in {:.1f} s", stage, cfg.pdaEventDelay);
				return;
			}
			if (g_seq == Seq::kDone) return;
			const auto now = std::chrono::steady_clock::now();
			if (!a_banditRunning) {
				FinishEvent("PDA's bandit event ended first");
				return;
			}
			if (now - g_seqStart > std::chrono::seconds(240)) {
				FinishEvent("safety time-out 240 s");
				return;
			}
			HoldForeignBoxes();
			if (g_seq == Seq::kWait) {
				if (now < g_seqAt) return;
				auto* sp = PickSpeaker();
				g_speaker = sp ? sp->GetHandle() : RE::ActorHandle{};
				logger::info("[PDAEvent] speaker: {}", sp ? std::format("{:08X} '{}'", sp->GetFormID(), sp->GetDisplayFullName()) : std::string("none found near the player - lines as notifications"));
				g_lineIdx = 0;
				if (!sp) g_ev.subtitle = false;
				g_seq = StartLine() ? Seq::kLines : Seq::kWindow;
				return;
			}
			if (g_seq == Seq::kLines) {
				auto sp = g_speaker.get();
				const float t = std::chrono::duration<float>(now - g_lineStart).count();
				if (sp && now < g_mouthEnd) {
					const Mouth* cur = nullptr;
					for (const auto& m : g_mouth) {
						if (m.t <= t) cur = &m; else break;
					}
					MouthSet(sp.get(), cur ? cur->ph : -1, cur ? cur->v : 0.0f, false);
				} else if (sp) {
					MouthSet(sp.get(), -1, 0.0f, false);
				}
				if (now < g_lineEnd) return;
				EndLine();
				++g_lineIdx;
				if (StartLine()) return;
				g_seq = Seq::kWindow;
				return;
			}
			if (g_seq == Seq::kWindow) {
				if (g_ev.window.empty()) {
					FinishEvent("no window text");
					return;
				}
				if (!g_ourBox) {
					const std::string w = FillLine(g_ev.window);
					if (!ShowOurBox(w)) {
						logger::info("[PDAEvent] our window could not be made (MessageBoxData factory) - shown as a plain message box");
						RE::DebugMessageBox(w.c_str());
						FinishEvent("plain message box");
						return;
					}
					logger::info("[PDAEvent] our window shown: '{}'", w.substr(0, 160));
					return;
				}
				if (g_boxClosed) {
					FinishEvent("our window closed");
				}
			}
		}

		// [v49h49t] user 18:14: a midline split of the player / a follower stays split (not joined yet) until the bandit's lines and our window
		// are done - then its organs fall and the halves are joined + sewn (PdaRejoinScan), as the horizontal split's organs come off then.
		// PDA's scene without a bandit event (or a bandit event that does not start within fSagittalJoinWait s) joins at once, as before.
		bool SagJoinWait(bool a_banditRunning)
		{
			auto& cfg = Settings::Get();
			if (!cfg.pdaEventSeq || !cfg.pdaSagEventFirst || g_seq == Seq::kDone) return false;
			if (Splitter::Get().PdaSagPending() == 0) return false;
			if (!g_ev.loaded || !g_ev.sag) LoadEvent(true);
			if (!EventHasContent()) return false;
			const auto now = std::chrono::steady_clock::now();
			if (g_sagWaitT0 == std::chrono::steady_clock::time_point{}) {
				g_sagWaitT0 = now;
				logger::info("[PDAEvent] a midline split went into PDA: its halves stay split until the bandit's lines and our window are done "
							 "(PDA.bSagittalEventFirst) - then the organs fall and the halves are joined + sewn");
			}
			if (!a_banditRunning && g_seq == Seq::kIdle) {
				const float waited = std::chrono::duration<float>(now - g_sagWaitT0).count();
				if (waited > std::max(1.0f, cfg.pdaSagJoinWait)) {
					logger::info("[PDAEvent] no PDA bandit event after {:.0f} s - the midline halves are joined now (no lines / window)", waited);
					g_seq = Seq::kDone;   // nothing of ours in this PDA scene
					return false;
				}
			}
			return true;
		}

		bool OrgansWait(bool a_banditRunning)
		{
			auto& cfg = Settings::Get();
			if (!cfg.pdaEventSeq || !a_banditRunning || g_seq == Seq::kDone) return false;
			if (!g_ev.loaded) LoadEvent();
			return EventHasContent();
		}

		void Publish(const std::vector<std::pair<RE::FormID, RE::FormID>>& a_pairs)
		{
			std::lock_guard lk(g_lock);
			g_lowerOf.clear();
			g_role.clear();
			for (const auto& [up, lo] : a_pairs) {
				g_lowerOf[up] = lo;
				g_role[up] = 1;
				g_role[lo] = 2;
			}
		}

		void RestoreUncon(const char* a_why)   // [v49h49z]
		{
			if (!g_unconOverride) {
				return;
			}
			if (g_uncon) {
				g_uncon->value = g_unconWas;
			}
			g_unconOverride = false;
			logger::info("[PDA] PDA_UnconsciousChance given back: {} ({})", g_unconWas, a_why);
		}

		void RestoreCurator(const char* a_why)
		{
			RestoreUncon(a_why);   // [v49h49z]
			if (!g_override) {
				return;
			}
			if (g_curator) {
				g_curator->value = g_curatorWas;
			}
			g_override = false;
			logger::info("[PDA] PDA_CuratorMode given back: {} ({})", g_curatorWas, a_why);
		}

		void RestoreGroup(const char* a_why)
		{
			if (!g_groupOverride) {
				return;
			}
			if (g_group) {
				g_group->value = g_groupWas;
			}
			g_groupOverride = false;
			logger::info("[PDA] PDA_GroupChance given back: {} ({})", g_groupWas, a_why);
		}

		void Disengage(const char* a_why)
		{
			if (!g_engaged) {
				return;
			}
			RestoreCurator(a_why);
			RestoreGroup(a_why);
			g_stakeSent = false;
			g_horizHeld = false;   // [v49h50]
			g_endingOpen = false;   // [v49h54]
			g_endingBoxes = 0;
			g_endLinesQueued = false;   // [v49h59]
			if (g_horizOnly) g_horizOnly->value = 0.0f;
			FinishEvent(a_why);   // [v49h49m]
			g_seq = Seq::kIdle;
			g_ev.loaded = false;  // read again for the next event (the user may have edited it)
			g_eventStitched = false;   // [v49h49]
			g_nextSceneLine = {};
			g_sagWaitT0 = {};   // [v49h49t]
			Splitter::Get().PdaReleaseAll(a_why);
			Publish({});
			g_engaged = false;
			logger::info("[PDA] bridge off: {}", a_why);
		}

		// ---- Papyrus natives (BSF_PDAHook.psc)
		std::int32_t HalfRole(RE::StaticFunctionTag*, RE::Actor* a_actor)
		{
			if (!a_actor) {
				return 0;
			}
			std::lock_guard lk(g_lock);
			auto it = g_role.find(a_actor->GetFormID());
			return it == g_role.end() ? 0 : it->second;
		}

		RE::Actor* LowerOf(RE::StaticFunctionTag*, RE::Actor* a_upper)
		{
			if (!a_upper) {
				return nullptr;
			}
			RE::FormID lo = 0;
			{
				std::lock_guard lk(g_lock);
				auto it = g_lowerOf.find(a_upper->GetFormID());
				if (it != g_lowerOf.end()) {
					lo = it->second;
				}
			}
			return lo ? RE::TESForm::LookupByID<RE::Actor>(lo) : nullptr;
		}

		void Note(RE::StaticFunctionTag*, RE::BSFixedString a_line)
		{
			logger::info("[PDA] {}", a_line.c_str() ? a_line.c_str() : "");
		}

		bool LowerScenes(RE::StaticFunctionTag*) { return Settings::Get().pdaBridge && Settings::Get().pdaLowerScene; }
		bool TagFilter(RE::StaticFunctionTag*) { return Settings::Get().pdaBridge && Settings::Get().pdaTagFilter; }
		// [v49h34] the held upper halves (BSF_PDAHook.OnBsfStake)
		std::vector<RE::Actor*> HeldUppers(RE::StaticFunctionTag*)
		{
			std::vector<RE::FormID> ids;
			{
				std::lock_guard lk(g_lock);
				for (const auto& [up, lo] : g_lowerOf) {
					ids.push_back(up);
				}
			}
			std::vector<RE::Actor*> out;
			for (const auto id : ids) {
				if (auto* a = RE::TESForm::LookupByID<RE::Actor>(id)) {
					out.push_back(a);
				}
			}
			return out;
		}
		bool EndingHalves(RE::StaticFunctionTag*) { return Settings::Get().pdaBridge && Settings::Get().pdaEndingHalves; }
		// [v49h75] measurement: an NPC in the bridge's scenes / stake ending watched like a dying NPC ([RagWatch]: animation graph events
		// sent to it and whether its graph took them, ragdoll / knock / life state, the root's tilt) - log only
		void Watch(RE::StaticFunctionTag*, RE::Actor* a_actor, RE::BSFixedString a_why)
		{
			if (!a_actor) {
				return;
			}
			// on the main thread, where the death event's RagWatch runs too (this native runs on a Papyrus VM thread)
			if (auto* ti = SKSE::GetTaskInterface()) {
				ti->AddTask([h = a_actor->GetHandle(), why = std::string(a_why.c_str() ? a_why.c_str() : "")]() {
					if (auto a = h.get()) {
						ModGuards::RagWatch(a.get(), why.c_str());
					}
				});
			}
		}
		// [v49h76] is this AnimEvent in the actor's behavior graph? SendAnimationEvent resolves a name through the root graph's event
		// names (0_master, where FNIS / Pandora add every FNIS mod's events) - the BSF upper variant from S3 needs FNIS_BSFUpper_Behavior.hkx
		// and a Pandora run; without them its events are missing and BSF_PDAHook keeps the variant that starts at S1. Read only.
		bool HasAnimEvent(RE::StaticFunctionTag*, RE::Actor* a_actor, RE::BSFixedString a_event)
		{
			if (!a_actor || !a_event.c_str() || !*a_event.c_str()) {
				return false;
			}
			RE::BSTSmartPointer<RE::BSAnimationGraphManager> mgr;
			if (!a_actor->GetAnimationGraphManager(mgr) || !mgr) {
				return false;
			}
			for (const auto& g : mgr->graphs) {
				auto* bg = g ? g->behaviorGraph : nullptr;
				auto* data = bg ? bg->data.get() : nullptr;
				auto* str = data ? data->stringData.get() : nullptr;
				if (!str) {
					continue;
				}
				for (const auto& n : str->eventNames) {
					const char* c = n.c_str();
					if (c && _stricmp(c, a_event.c_str()) == 0) {
						return true;
					}
				}
			}
			static std::mutex s_saidLock;   // Papyrus VM threads
			static std::unordered_set<std::string> s_said;
			std::lock_guard lk(s_saidLock);
			if (s_said.insert(a_event.c_str()).second) {
				logger::info("[PDA] HasAnimEvent: '{}' is not in {:08X}'s behavior graph (FNIS_BSFUpper_Behavior.hkx + a Pandora run needed for the S3 variant)",
					a_event.c_str(), a_actor->GetFormID());
			}
			return false;
		}
		void MarkStaked(RE::StaticFunctionTag*, RE::Actor* a_lower)
		{
			if (!a_lower) {
				return;
			}
			{
				std::lock_guard lk(g_lock);
				g_staked.insert(a_lower->GetFormID());
			}
			// [v49h48r] user 12/18 06:45 (photo: this lower half on its stake with pelvis / thighs gone): the broken-mesh measurement that
			// the split runs at +1 / +4 s, once more on the stake pose - stretched / collapsed triangles per shape and the bones behind them
			const auto h = a_lower->GetHandle();
			// [v49h48t] user 12/18 09:41 (photo 09:33: the staked upper half's left wrist drawn out into spikes): the same measurement for
			// the upper half of this pair (the actor whose lower half this is)
			RE::ActorHandle hu{};
			{
				std::lock_guard lk(g_lock);
				for (const auto& [up, lo] : g_lowerOf) {
					if (lo == a_lower->GetFormID()) {
						if (auto* u = RE::TESForm::LookupByID<RE::Actor>(up)) {
							hu = u->GetHandle();
						}
					}
				}
			}
			std::thread([h, hu]() {
				float waited = 0.0f;
				for (const float at : { 2.0f, 8.0f }) {
					std::this_thread::sleep_for(std::chrono::milliseconds(static_cast<int>((at - waited) * 1000.0f)));
					waited = at;
					SKSE::GetTaskInterface()->AddTask([h, hu, at]() {
						for (int k = 0; k < 2; ++k) {
							auto a = (k == 0 ? h : hu).get();
							if (!a) {
								continue;
							}
							const auto lines = Geo::StretchReport(a->Get3D());
							logger::info("[Stretch] stake {} {:08X} +{:.0f}s: {}", k == 0 ? "lower" : "upper", a->GetFormID(), at,
								lines.empty() ? std::string("no broken triangles") : std::format("{} shape(s) with broken triangles", lines.size()));
							for (auto& l : lines) {
								logger::info("[Stretch]   {}", l);
							}
						}
					});
				}
			}).detach();
		}
		bool UpperPairOnly(RE::StaticFunctionTag*) { return Settings::Get().pdaBridge && Settings::Get().pdaUpperPairOnly; }   // [v49h33]

		// [v49h49m] PDAGX's sculpted wounds on a split half in PDA's stake ending (BSF_PDAHook.StakeLower): the shape here, the texture by
		// PDAGX's own BodyOverlay on the Papyrus side. Done on the main thread.
		void ApplyWounds(RE::StaticFunctionTag*, RE::Actor* a_actor, std::int32_t a_side, std::int32_t a_set)
		{
			if (!a_actor || !Settings::Get().pdaEndingWounds) return;
			const auto h = a_actor->GetHandle();
			SKSE::GetTaskInterface()->AddTask([h, a_side, a_set]() {
				auto a = h.get();
				if (!a) return;
				const auto r = Splitter::Get().ApplyWounds(a.get(), a_side, a_set);
				logger::info("[PDA] ending wounds on {:08X} ({} half, PDAGX set {}): {}", a->GetFormID(), a_side == 1 ? "upper" : "lower", a_set, r);
			});
		}
		bool EndingWounds(RE::StaticFunctionTag*) { return Settings::Get().pdaBridge && Settings::Get().pdaEndingWounds; }
		// [v49h49x] user 21:40: "PDA에서 설정한 표정이 엔딩 이후 시간이 아무리 지나도 그대로 유지가 되어야" - PDA's death expression held on the
		// dead player's face (see Settings pdaHoldDeadFace). The values are PDA's own arrays (pdaUtilityScript.GetDeathExpression /
		// Modifier / Phoneme, as ApplyDeadExpression sets them: SetModifier / SetPhoneme = value / 100 into the console keyframes, the
		// last expression above 0 as the override) + its 1Toast rule (SetPhonemeModifier(victim, 0, 1, 100): the mouth open on the stake)
		bool HoldDeadFace(RE::StaticFunctionTag*, RE::Actor* a_actor, std::vector<std::int32_t> a_expr, std::vector<std::int32_t> a_mod,
			std::vector<std::int32_t> a_pho, bool a_mouthOpen)
		{
			if (!a_actor || !Settings::Get().pdaBridge || !Settings::Get().pdaHoldDeadFace) return false;
			FaceHold h;
			h.actor = a_actor->CreateRefHandle();
			h.id = a_actor->GetFormID();
			for (std::size_t i = 0; i < a_mod.size() && i < 14; ++i) h.mod[i] = std::clamp(a_mod[i], 0, 100) / 100.0f;
			for (std::size_t i = 0; i < a_pho.size() && i < 16; ++i) h.pho[i] = std::clamp(a_pho[i], 0, 100) / 100.0f;
			if (a_mouthOpen) h.pho[1] = 1.0f;
			for (std::size_t i = 0; i < a_expr.size() && i < 17; ++i) {
				if (a_expr[i] > 0) h.exprIdx = static_cast<int>(i), h.exprVal = std::clamp(a_expr[i], 0, 100) / 100.0f;
			}
			std::string mods, phos;
			for (int i = 0; i < 14; ++i) if (h.mod[i] > 0.0f) mods += std::format(" {}={:.2f}", i, h.mod[i]);
			for (int i = 0; i < 16; ++i) if (h.pho[i] > 0.0f) phos += std::format(" {}={:.2f}", i, h.pho[i]);
			std::string now;
			if (auto* fd = a_actor->GetFaceGenAnimationData(); fd && fd->modifierKeyFrame.values) {
				for (std::uint32_t i = 0; i < std::min<std::uint32_t>(fd->modifierKeyFrame.count, 14); ++i)
					if (fd->modifierKeyFrame.values[i] != 0.0f) now += std::format(" {}={:.2f}", i, fd->modifierKeyFrame.values[i]);
			}
			std::erase_if(g_faces, [&](const FaceHold& f) { return f.id == h.id; });
			g_faces.push_back(h);
			logger::info("[PDA] dead face held on {:08X} (PDA.bHoldDeadFace): PDA's expression {} | modifiers{} | phonemes{} | on the face now (modifiers):{} - kept every "
						 "frame while it is dead (eyes >= 0.002: no Mfg Fix blink / eye wander)",
				h.id, h.exprIdx >= 0 ? std::format("#{} {:.2f}", h.exprIdx, h.exprVal) : std::string("none"), mods.empty() ? " none" : mods,
				phos.empty() ? " none" : phos, now.empty() ? " none" : now);
			return true;
		}

		// [v49h49i] user 12/19 00:20: split AND beheaded at once (Next-Gen took the head at the split, 00:12:40) - the upper half had no
		// scene, the head and the lower half had theirs, and the user wants exactly that whenever the two come together. It came only
		// from the missing BSF upper variant; with it registered the headless upper half would have got an oral animation. The upper
		// half's own head is off when Next-Gen was let through on it or it wears a neck-stump item (the items GeometrySplit::BeheadedBy
		// knows: Toast's Guro Neck Alt, Next-Gen's neck - PDA's own beheading puts the Guro neck on).
		bool Beheaded(RE::StaticFunctionTag*, RE::Actor* a_actor)
		{
			if (!a_actor) {
				return false;
			}
			if (ModGuards::WasDecapitated(a_actor->GetFormID())) {
				return true;
			}
			auto* dh = RE::TESDataHandler::GetSingleton();
			if (!dh) {
				return false;
			}
			static constexpr std::pair<RE::FormID, const char*> kItems[] = {
				{ 0x0FDA6A, "ToastGuroOutfits.esp" },
				{ 0x0FDA6A, "GuroOutfits.esp" },
				{ 0x000806, "Next-Gen Decapitations.esp" },
			};
			for (const auto& [id, plugin] : kItems) {
				if (auto* arm = dh->LookupForm<RE::TESObjectARMO>(id, plugin); arm && a_actor->GetWornArmor(arm->GetFormID())) {
					return true;
				}
			}
			return false;
		}

		// [v49h32] user 12/11 10:54: 'Toast Neck Fuck' (10:49 test) is made for PDA's severed-head body (neck stump) and looks wrong
		// on a split upper half that still has its whole torso. Names from INI PDA.sUpperExcludeAnims, compared without case.
		bool NameIn(RE::BSFixedString a_name, const std::vector<std::string>& a_list)
		{
			if (!a_name.c_str()) {
				return false;
			}
			std::string n = a_name.c_str();
			while (!n.empty() && (n.back() == ' ' || n.back() == '\t')) n.pop_back();
			std::size_t b = 0;
			while (b < n.size() && (n[b] == ' ' || n[b] == '\t')) ++b;
			n = n.substr(b);
			for (auto& c : n) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
			for (const auto& x : a_list) {
				if (!x.empty() && x == n) {
					return true;
				}
			}
			return false;
		}
		bool UpperExcluded(RE::StaticFunctionTag*, RE::BSFixedString a_name) { return NameIn(a_name, Settings::Get().pdaUpperExcludeAnims); }
		// [v49h35] user 12/11 13:00: the soul gem insertion (Toast Necromancy) is kept off both halves
		bool AnyExcluded(RE::StaticFunctionTag*, RE::BSFixedString a_name)
		{
			// [v49h48r] 'Toast Necromancy' (in PDA.sExcludeAnims) was still the lower half's first animation at 07:33:02 - every answer logged
			const bool r = NameIn(a_name, Settings::Get().pdaExcludeAnims);
			static std::atomic<int> logged{ 0 };
			if (r || logged.load() < 60) {
				++logged;
				logger::info("[PDA] AnyExcluded('{}') -> {} (PDA.sExcludeAnims: {} name(s))", a_name.c_str() ? a_name.c_str() : "", r, Settings::Get().pdaExcludeAnims.size());
			}
			return r;
		}
		// [v49h48t] user 12/18 09:41: the tester's animation preview - two actors (female, male) the DLL spawned for it
		std::vector<RE::Actor*> PreviewActors(RE::StaticFunctionTag*)
		{
			std::vector<RE::Actor*> out;
			std::lock_guard lk(g_lock);
			for (const auto& hh : g_preview) {
				auto a = hh.get();
				out.push_back(a.get());
			}
			return out;
		}
		void PreviewSet(RE::StaticFunctionTag*, std::int32_t a_idx, std::int32_t a_total, RE::BSFixedString a_name, RE::BSFixedString a_tags)
		{
			std::lock_guard lk(g_lock);
			g_previewStatus = a_total > 0 ? std::format("{}/{} '{}' [{}]", a_idx, a_total, a_name.c_str() ? a_name.c_str() : "", a_tags.c_str() ? a_tags.c_str() : "")
			                              : std::string(a_name.c_str() ? a_name.c_str() : "");
		}
		// [v49h48r] PDA.sUpperPassiveTags: the only tags tried for a split upper half (animations the player plays awake are not used)
		std::vector<RE::BSFixedString> UpperPassiveTags(RE::StaticFunctionTag*)
		{
			std::vector<RE::BSFixedString> out;
			for (const auto& t : Settings::Get().pdaUpperPassiveTags) {
				out.emplace_back(t);
			}
			return out;
		}
	}

	void OnDataLoaded()
	{
		auto* dh = RE::TESDataHandler::GetSingleton();
		if (!dh || !dh->LookupModByName(kPdaEsp)) {
			logger::info("[PDA] Player Death Aftermath.esp not loaded - bridge idle");
			return;
		}
		g_running = dh->LookupForm<RE::TESGlobal>(0x230B0B, kPdaEsp);
		g_curator = dh->LookupForm<RE::TESGlobal>(0x05F5E7, kPdaEsp);
		g_bandit = dh->LookupForm<RE::TESQuest>(0x00AF72, kPdaEsp);
		g_group = dh->LookupForm<RE::TESGlobal>(0x06B131, kPdaEsp);
		g_uncon = dh->LookupForm<RE::TESGlobal>(0x02DB92, kPdaEsp);   // [v49h49z]
		g_answers.clear();
		LoadLines();   // [v49h49]
		auto add = [&](RE::FormID a_id, std::string_view a_file, std::uint32_t a_button, const char* a_what, bool a_stake = false) {
			auto* m = dh->LookupModByName(a_file) ? dh->LookupForm<RE::BGSMessage>(a_id, a_file) : nullptr;
			if (!m) {
				return;
			}
			const auto t = ButtonTexts(m);
			g_answers.push_back({ m, a_button, a_what, a_stake });
			logger::info("[PDA] menu known: {} {:08X} ({} buttons) - the player chooses; button {} '{}' starts this mod's stake ending", a_what, m->GetFormID(), t.size(), a_button,
				a_button < t.size() ? t[a_button] : std::string{ "?" });
		};
		add(0x05F5E6, kPdaEsp, 1, "pda_BanditIntroMenu (give up -> rape scene, no execution)");
		add(0x05F5E9, kPdaEsp, 1, "pda_BanditAftermathMenu (stake)", true);
		add(0x000856, kPdagxEsp, 1, "PDAGX_EndingMenu5 (stake)", true);
		add(0x000857, kPdagxEsp, 1, "PDAGX_EndingMenu4 (stake)", true);
		// [v49h49x] user 22:02: with the head off as well PDA went another way - log 21:56:34: a 2-button box nobody answered, no
		// BSF_PDAStake, so the upper half was not PDAGX's bisect upper half (PDAGX: "gore: four limbs (DMF cut=1)", "severed part laid on
		// the ground" - the legs of a body that has none) and the lower half was never staked. It is PDAGX_Main.OnDecapMenu: PDA found the
		// player beheaded before its ending menu, PDAGX asks stake / hook (PDA_GoreExpansion.esp 0xB92 PDAGX_EndingMenuHeadless: button 0 "시체를 꼬챙이에 꿴다", 1 "시체를 갈고리에 건다" - read from the esp)
		add(0x000B92, kPdagxEsp, 0, "PDAGX_EndingMenuHeadless (head already off: stake / hook)", true);
		// [v49h50] horizontal split: the ending menus offer stake / hook only (conditions added in memory, see g_horizOnly)
		if (!g_horizOnly) {
			if (auto* f = RE::IFormFactory::GetConcreteFormFactoryByType<RE::TESGlobal>()) {
				g_horizOnly = f->Create();
				if (g_horizOnly) {
					g_horizOnly->value = 0.0f;
					// [v49h59] a global made at run time had no type (the CK's are 'f' / 's' / 'l'): log 15:33:46 showed all 5 buttons with this
					// global at 1 - GetGlobalValue reading an untyped global is the first suspect. Typed as a float global now
					g_horizOnly->type = RE::TESGlobal::Type::kFloat;
					g_horizOnly->SetFormEditorID("BSF_PDAEndingLimit");
				}
			}
		}
		g_keepTexts.clear();
		if (auto* hl = dh->LookupModByName(kPdagxEsp) ? dh->LookupForm<RE::BGSMessage>(0x000B92, kPdagxEsp) : nullptr) {
			g_keepTexts = ButtonTexts(hl);
		}
		if (g_keepTexts.size() != 2) g_keepTexts = { "시체를 꼬챙이에 꿴다", "시체를 갈고리에 건다" };
		static std::unordered_set<RE::BGSMessage*> s_conditioned;
		// [v49h59] user 16:45 "세로 절단의 PDA 에서도 꼬챙이만 엔딩에서 선택할수 있게": the global's value says what the menus offer -
		// 0 every button, 1 (a horizontal split) stake / hook, 2 (a midline split, sewn) stake only. Buttons other than stake / hook: shown
		// only at 0 (GetGlobalValue == 0); the hook button: shown below 2 (GetGlobalValue < 1.5), the headless menu's hook too
		auto addCond = [](RE::BGSMessage::MESSAGEBOX_BUTTON* a_b, RE::CONDITION_ITEM_DATA::OpCode a_op, float a_val) {
			auto* item = new RE::TESConditionItem();
			item->data.functionData.function = RE::FUNCTION_DATA::FunctionID::kGetGlobalValue;
			item->data.functionData.params[0] = g_horizOnly;
			item->data.comparisonValue.f = a_val;
			item->data.flags.opCode = a_op;
			item->data.flags.isOR = false;   // AND with the button's own conditions
			item->data.object = RE::CONDITIONITEMOBJECT::kSelf;
			item->next = a_b->conditions.head;
			a_b->conditions.head = item;
		};
		for (const auto& a : g_answers) {
			if (!g_horizOnly || !a.stake || s_conditioned.contains(a.msg)) continue;
			int hidden = 0, kept = 0, hook = 0;
			for (auto* b : a.msg->menuButtons) {
				if (!b) continue;
				const std::string bt = b->text.c_str();
				if (bt == g_keepTexts[0]) {
					++kept;
				} else if (bt == g_keepTexts[1]) {
					addCond(b, RE::CONDITION_ITEM_DATA::OpCode::kLessThan, 1.5f);
					++hook;
				} else {
					addCond(b, RE::CONDITION_ITEM_DATA::OpCode::kEqualTo, 0.0f);
					++hidden;
				}
			}
			s_conditioned.insert(a.msg);
			logger::info("[PDA] {}: {} button(s) shown only with no split held, hook {} (not on a midline split), stake kept ('{}')", a.what, hidden, hook ? "conditioned" : "-", g_keepTexts[0]);
		}
		if (auto* ui = RE::UI::GetSingleton()) {
			ui->AddEventSink<RE::MenuOpenCloseEvent>(&g_menuSink);
		}
		logger::info("[PDA] bridge ready: PDA_IsRunning {} | PDA_CuratorMode {} | pdaBanditQuest {} | {} menu(s) | INI PDA.bEnable {} bForceDeath {} bLowerScene {} bTagFilter {}",
			g_running ? "found" : "MISSING", g_curator ? "found" : "MISSING", g_bandit ? "found" : "MISSING", g_answers.size(), Settings::Get().pdaBridge,
			Settings::Get().pdaForceDeath, Settings::Get().pdaLowerScene, Settings::Get().pdaTagFilter);
	}

	void OnPostLoadGame()
	{
		g_engaged = false;
		g_horizHeld = false;   // [v49h50]
		if (g_horizOnly) g_horizOnly->value = 0.0f;
		g_stakeSent = false;
		g_endingOpen = false;   // [v49h54]
		g_endingBoxes = 0;
		g_endLinesQueued = false;   // [v49h59]
		{
			std::lock_guard lk(g_lock);
			g_staked.clear();
		}
		g_override = false;
		Publish({});
		if (g_loadedOverride && g_curator) {
			g_curator->value = g_loadedWas;
			logger::info("[PDA] the save was made while this mod held PDA_CuratorMode - given back: {}", g_loadedWas);
		}
		g_loadedOverride = false;
		g_groupOverride = false;
		if (g_loadedGroupOverride && g_group) {
			g_group->value = g_loadedGroupWas;
			logger::info("[PDA] the save was made while this mod held PDA_GroupChance - given back: {}", g_loadedGroupWas);
		}
		g_loadedGroupOverride = false;
		g_unconOverride = false;   // [v49h49z]
		if (g_loadedUnconOverride && g_uncon) {
			g_uncon->value = g_loadedUnconWas;
			logger::info("[PDA] the save was made while this mod held PDA_UnconsciousChance - given back: {}", g_loadedUnconWas);
		}
		g_loadedUnconOverride = false;
	}

	void Tick()
	{
		if (!g_running) {
			return;
		}
		auto& cfg = Settings::Get();
		TickSeams();   // [v49h49] joined bodies keep their seam (also after PDA)
		TickGutBodies();   // [v49h49v]
		TickFaces();       // [v49h49x]
		TickLines(g_bandit && g_bandit->IsRunning());
		if (!cfg.pdaBridge) {
			Disengage("PDA.bEnable off");
			return;
		}
		if (g_running->value < 0.5f) {
			Disengage("PDA_IsRunning back to 0");
			return;
		}
		TickMultiStake(g_bandit && g_bandit->IsRunning());   // [v49h49w] also without a split: PDA's own multi-stake ending
		// [v49h49] user 12/18 17:31: a midsagittal split goes into PDA as ONE body - joined back, sewn (the seam), its organs on the ground
		const bool sagWait = SagJoinWait(g_bandit && g_bandit->IsRunning());   // [v49h49t]
		if (!sagWait) {
			std::vector<std::pair<RE::FormID, std::string>> joined;
			if (Splitter::Get().PdaRejoinScan(&joined) > 0) {
				if (!g_lines.loaded) LoadLines();
				for (auto& [id, rep] : joined) {
					auto& st = g_stitched[id];
					st = {};
					std::string r = "PDA.bSeam off";
					if (cfg.pdaSeam) {
						if (auto* a = RE::TESForm::LookupByID<RE::Actor>(id)) {
							RE::BSGeometry* built = nullptr;
							st.overlay = Geo::SeamOverlayBody(a);   // [v49h49v]
							CheckFaceOverlay(a, st, false);         // [v49h49y]
							if (st.overlay) SendSeamOverlay(a, st.faceOverlay ? 2 : 1);
							r = Geo::AttachSeam(a, &built, false, st.overlay, st.faceOverlay);
							st.builtOn = built;
							st.builds = 1;
						}
						st.next = std::chrono::steady_clock::now() + std::chrono::seconds(1);
					}
					logger::info("[PDA] {:08X} joined + sewn: {}", id, r);
				}
				if (!g_eventStitched) {
					g_eventStitched = true;
					QueueLines(g_lines.stitch, 2.5f, "[봉합]");
				}
			}
		}
		std::vector<std::pair<RE::FormID, RE::FormID>> pairs;
		const int held = Splitter::Get().PdaHoldScan(&pairs);
		Publish(pairs);
		if ((held > 0 || g_eventStitched || sagWait) && !g_engaged) {
			g_engaged = true;
			logger::info("[PDA] PDA's scene is starting (PDA_IsRunning = 1) with {} held split(s) / {} of the player / followers - bridge on", held,
				g_eventStitched ? "a midsagittal split joined back into one sewn body" : sagWait ? "a midsagittal split (joined after our window)" : "no joined body");
		}
		if (!g_engaged) {
			return;
		}
		{   // [v49h50] a horizontal split in this event: the ending menus offer stake / hook only
			const bool h = held > 0 && !g_eventStitched && !sagWait;
			const bool sag = g_eventStitched || sagWait;   // [v49h59] a midline split in this event (sewn, or to be sewn)
			// [v49h75] user 12/25 22:04: a horizontal split gets the stake only too (PDA.bHorizStakeOnly) - the global's 2 (stake only) is
			// what the midline split already uses; the stake / hook value 1 stays for PDA.bHorizStakeOnly off
			const float want = h ? (cfg.pdaHorizStakeOnly ? 2.0f : (cfg.pdaHorizStakeHookOnly ? 1.0f : 0.0f)) : (sag && cfg.pdaSagStakeOnly ? 2.0f : 0.0f);
			if (g_horizOnly && g_horizOnly->value != want) {
				g_horizOnly->value = want;
				logger::info("[PDA] ending menus: {} (horizontal split held {}, midline split {}, PDA.bHorizStakeOnly {}, PDA.bHorizStakeHookOnly {}, PDA.bSagStakeOnly {})",
					want > 1.5f ? "stake only" : want > 0.5f ? "stake / hook only" : "all buttons", h, sag, cfg.pdaHorizStakeOnly, cfg.pdaHorizStakeHookOnly, cfg.pdaSagStakeOnly);
			}
			g_horizHeld = h;
		}
		const bool banditNow = g_bandit && g_bandit->IsRunning();
		{   // [v49h49n] measurement: where PDA's bandit event is (user 12/19 16:56: "PDA가 재생을 안했어" - no stage / menu was logged)
			static int s_lastStage = -1;
			const int st = banditNow ? static_cast<int>(g_bandit->GetCurrentStageID()) : -1;
			if (st != s_lastStage) {
				logger::info("[PDA] pdaBanditQuest {} (was {})", st < 0 ? std::string("not running") : std::format("stage {}", st), s_lastStage);
				s_lastStage = st;
			}
		}
		TickEvent(banditNow);   // [v49h49m]
		// [v49h30] user 12/11 03:02: once PDA is detected, the organs with physics (bowel + stomach / liver) come off the halves and fall
		// [v49h49m] in the bandit event with the user's lines / window: after our window is closed (OrgansWait)
		static bool s_waitLogged = false;
		if (cfg.pdaDropOrgans && OrgansWait(banditNow) && !pairs.empty()) {
			if (!s_waitLogged) {
				s_waitLogged = true;
				logger::info("[PDAEvent] organs stay in the halves until the bandit's lines and our window are done (PDA.bEventSequence)");
			}
		} else if (cfg.pdaDropOrgans) {
			s_waitLogged = false;
			for (auto& [up, lo] : pairs) {
				for (const RE::FormID id : { up, lo }) {
					if (Geo::OrgansDropped(id)) continue;
					auto* a = RE::TESForm::LookupByID<RE::Actor>(id);
					const std::string r = a ? Geo::DropOrgans(a) : std::string("not found");
					logger::info("[PDA] organs of {:08X} ({}) dropped to the ground: {}", id, id == up ? "upper half" : "lower half", r);
				}
			}
		}
		const bool banditRunning = g_bandit && g_bandit->IsRunning();
		if (cfg.pdaForceDeath && g_curator && banditRunning) {
			// [v49h49z] the intro (stage < 10): the beheaded player's way - no menu (curator 0, unconscious chance 0); after it: curator 1
			const bool intro = g_bandit->GetCurrentStageID() < 10;
			if (!g_override) {
				g_curatorWas = g_curator->value;
				g_override = true;
			}
			const float want = intro ? 0.0f : 1.0f;
			if (g_curator->value != want) {
				g_curator->value = want;
				logger::info("[PDA] bandit event: PDA_CuratorMode -> {} ({}; the player's own value {} comes back when the event is over)", want,
					intro ? "the intro: the split player goes PDA's beheaded way - no '끝까지 살려고 매달린다' menu, no execution roll" :
							"the intro is past: PDA's / PDAGX's ending menus are asked, the player picks",
					g_curatorWas);
			}
			if (intro && g_uncon && !g_unconOverride) {
				g_unconWas = g_uncon->value;
				g_unconOverride = true;
				g_uncon->value = 0.0f;
				logger::info("[PDA] bandit event: PDA_UnconsciousChance {} -> 0 for the intro (no execution scene)", g_unconWas);
			}
			if (!intro) {
				RestoreUncon("the intro is past");
			}
		}
		if (g_override && !banditRunning) {
			RestoreCurator("the bandit event is over");
		}
		// [v49h33] PDA rolls PDA_GroupChance when it picks the player's scene partners (pdaNecroScript.PrepareActors, WithGroup) -
		// at 0 the upper half always gets one partner, so a 1:1 animation can be chosen for it
		if (cfg.pdaUpperPairOnly && !g_groupOverride && g_group && banditRunning) {
			g_groupWas = g_group->value;
			g_group->value = 0.0f;
			g_groupOverride = true;
			logger::info("[PDA] bandit event: PDA_GroupChance {} -> 0 for this event (the split upper half gets 1:1 scenes only, PDA.bUpperPairOnly)", g_groupWas);
		}
		if (g_groupOverride && (!banditRunning || !cfg.pdaUpperPairOnly)) {
			RestoreGroup(!banditRunning ? "the bandit event is over" : "PDA.bUpperPairOnly off");
		}
		if (g_engaged) {
			if (auto* ui = RE::UI::GetSingleton(); ui && ui->IsMenuOpen(RE::MessageBoxMenu::MENU_NAME)) {
				WatchMenu();   // [v49h49z] watched, never answered (the menu sink normally gets it first)
			}
		}
	}

	void OnSave(SKSE::SerializationInterface* a_intfc)
	{
		if (!g_stitched.empty() && a_intfc->OpenRecord('PDAS', 2)) {   // [v49h49] the joined, sewn bodies ([v49h49v] v2: + painted body seam)
			const std::uint32_t n = static_cast<std::uint32_t>(g_stitched.size());
			a_intfc->WriteRecordData(n);
			for (auto& [id, st] : g_stitched) {
				a_intfc->WriteRecordData(id);
				const std::uint8_t ov = st.overlay ? 1 : 0;
				a_intfc->WriteRecordData(ov);
			}
		}
		if (a_intfc->OpenRecord('PDAC', 3)) {   // [v49h33] v2: + PDA_GroupChance, [v49h49z] v3: + PDA_UnconsciousChance
			const std::uint8_t on = g_override ? 1 : 0;
			a_intfc->WriteRecordData(on);
			a_intfc->WriteRecordData(g_curatorWas);
			const std::uint8_t gon = g_groupOverride ? 1 : 0;
			a_intfc->WriteRecordData(gon);
			a_intfc->WriteRecordData(g_groupWas);
			const std::uint8_t uon = g_unconOverride ? 1 : 0;
			a_intfc->WriteRecordData(uon);
			a_intfc->WriteRecordData(g_unconWas);
		}
	}

	bool OnLoadRecord(SKSE::SerializationInterface* a_intfc, std::uint32_t a_type, std::uint32_t a_version, std::uint32_t)
	{
		if (a_type == 'PDAS' && (a_version == 1 || a_version == 2)) {   // [v49h49]
			std::uint32_t n = 0;
			a_intfc->ReadRecordData(n);
			for (std::uint32_t i = 0; i < n && i < 64; ++i) {
				RE::FormID id = 0, rid = 0;
				a_intfc->ReadRecordData(id);
				std::uint8_t ov = 0;
				if (a_version >= 2) a_intfc->ReadRecordData(ov);
				if (a_intfc->ResolveFormID(id, rid)) g_stitched[rid].overlay = ov != 0;
			}
			logger::info("[PDA] co-save: {} joined, sewn body/bodies - their seam is laid again once their 3D is there", g_stitched.size());
			return true;
		}
		if (a_type != 'PDAC' || (a_version < 1 || a_version > 3)) {
			return false;
		}
		std::uint8_t on = 0;
		float was = 0.0f;
		a_intfc->ReadRecordData(on);
		a_intfc->ReadRecordData(was);
		g_loadedOverride = on != 0;
		g_loadedWas = was;
		if (a_version >= 2) {
			std::uint8_t gon = 0;
			float gwas = 0.0f;
			a_intfc->ReadRecordData(gon);
			a_intfc->ReadRecordData(gwas);
			g_loadedGroupOverride = gon != 0;
			g_loadedGroupWas = gwas;
		}
		if (a_version >= 3) {   // [v49h49z]
			std::uint8_t uon = 0;
			float uwas = 0.0f;
			a_intfc->ReadRecordData(uon);
			a_intfc->ReadRecordData(uwas);
			g_loadedUnconOverride = uon != 0;
			g_loadedUnconWas = uwas;
		}
		return true;
	}

	void OnRevert()
	{
		g_stitched.clear();   // [v49h49] (the load's 'PDAS' record brings them back)
		g_lineQueue.clear();
		g_seq = Seq::kIdle;   // [v49h49m]
		g_ev.loaded = false;
		Geo::ForgetWounds(0);
		g_heldBoxes.clear();
		g_ourBox = nullptr;
		g_eventStitched = false;
		g_sagWaitT0 = {};   // [v49h49t]
		g_faces.clear();    // [v49h49x]
		g_loadedOverride = false;
		g_loadedUnconOverride = false;   // [v49h49z]
		g_loadedGroupOverride = false;
	}

	bool RegisterPapyrus(RE::BSScript::IVirtualMachine* a_vm)
	{
		if (!a_vm) {
			return false;
		}
		a_vm->RegisterFunction("HalfRole", "BSF_PDAHook", HalfRole);
		a_vm->RegisterFunction("LowerOf", "BSF_PDAHook", LowerOf);
		a_vm->RegisterFunction("Note", "BSF_PDAHook", Note);
		a_vm->RegisterFunction("LowerScenes", "BSF_PDAHook", LowerScenes);
		a_vm->RegisterFunction("TagFilter", "BSF_PDAHook", TagFilter);
		a_vm->RegisterFunction("UpperExcluded", "BSF_PDAHook", UpperExcluded);   // [v49h32]
		a_vm->RegisterFunction("AnyExcluded", "BSF_PDAHook", AnyExcluded);       // [v49h35]
		a_vm->RegisterFunction("UpperPairOnly", "BSF_PDAHook", UpperPairOnly);   // [v49h33]
		a_vm->RegisterFunction("Beheaded", "BSF_PDAHook", Beheaded);             // [v49h49i]
		a_vm->RegisterFunction("ApplyWounds", "BSF_PDAHook", ApplyWounds);       // [v49h49m]
		a_vm->RegisterFunction("EndingWounds", "BSF_PDAHook", EndingWounds);
		a_vm->RegisterFunction("HoldDeadFace", "BSF_PDAHook", HoldDeadFace);   // [v49h49x]
		a_vm->RegisterFunction("HeldUppers", "BSF_PDAHook", HeldUppers);         // [v49h34]
		a_vm->RegisterFunction("EndingHalves", "BSF_PDAHook", EndingHalves);
		a_vm->RegisterFunction("MarkStaked", "BSF_PDAHook", MarkStaked);
		a_vm->RegisterFunction("UpperPassiveTags", "BSF_PDAHook", UpperPassiveTags);   // [v49h48r]
		a_vm->RegisterFunction("PreviewActors", "BSF_PDAHook", PreviewActors);         // [v49h48t]
		a_vm->RegisterFunction("PreviewSet", "BSF_PDAHook", PreviewSet);               // [v49h48t]
		a_vm->RegisterFunction("Watch", "BSF_PDAHook", Watch);                         // [v49h75]
		a_vm->RegisterFunction("HasAnimEvent", "BSF_PDAHook", HasAnimEvent);           // [v49h76]
		logger::info("[PDA] Papyrus natives registered (BSF_PDAHook: HalfRole, LowerOf, Note, LowerScenes, TagFilter, UpperExcluded, AnyExcluded, UpperPairOnly, HeldUppers, EndingHalves, MarkStaked, UpperPassiveTags, PreviewActors, PreviewSet, Watch, HasAnimEvent) | upper-half excluded animations: {} | upper-half tags: {}", Settings::Get().pdaUpperExcludeAnims.size(), Settings::Get().pdaUpperPassiveTags.size());
		return true;
	}

	void SetPreviewActors(RE::Actor* a_female, RE::Actor* a_male)
	{
		std::lock_guard lk(g_lock);
		g_preview.clear();
		g_preview.push_back(a_female ? a_female->GetHandle() : RE::ActorHandle{});
		g_preview.push_back(a_male ? a_male->GetHandle() : RE::ActorHandle{});
	}

	void SendPreview(const char* a_cmd, float a_num)
	{
		SKSE::ModCallbackEvent ev{ "BSF_AnimPreview", a_cmd, a_num, RE::PlayerCharacter::GetSingleton() };
		if (auto* src = SKSE::GetModCallbackEventSource()) {
			src->SendEvent(&ev);
		}
		logger::info("[Preview] BSF_AnimPreview '{}' ({}) sent", a_cmd, a_num);
	}

	std::string PreviewStatus()
	{
		std::lock_guard lk(g_lock);
		return g_previewStatus.empty() ? std::string("(아직 재생 안 함)") : g_previewStatus;
	}

	bool IsStaked(RE::FormID a_lower)
	{
		std::lock_guard lk(g_lock);
		return g_staked.contains(a_lower);
	}

	bool Ready()
	{
		return g_running != nullptr;
	}

	std::string Status()
	{
		if (!g_running) {
			return "PDA 없음 (Player Death Aftermath.esp 미로드)";
		}
		std::size_t n = 0;
		std::string last;
		{
			std::lock_guard lk(g_lock);
			n = g_lowerOf.size();
			last = g_lastAnswer;
		}
		return std::format("PDA_IsRunning {:.0f} | 연동 {} | 붙잡은 분할 {} | 꿰맨 몸 {} | 큐레이터 모드 {} | 플레이어 선택 {}회{}", g_running->value, g_engaged ? "켜짐" : "꺼짐", n,
			g_stitched.size(),
			g_override ? std::format("이 모드가 1로 둠 (원래 {:.0f})", g_curatorWas) : std::string{ "원래 값" }, g_answered,
			last.empty() ? std::string{} : " - 마지막: " + last);
	}
}
