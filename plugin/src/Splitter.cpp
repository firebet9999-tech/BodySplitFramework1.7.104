#include "PDABridge.h"
#include "Splitter.h"
#include "ModGuards.h"
#include "HangWatch.h"
#include "UI.h"

#include "OBodyLink.h"
#include "Inflation.h"
#include "CumJet.h"
#include "BSFMessages.h"
#include "FadeLock.h"
#include "OrganSystem.h"
#include "OrganChain.h"
#include "SceneUtil.h"
#include "Settings.h"
#include "Events.h"
#include "StabGut.h"
#include "DFRule.h"
#include "DBFLink.h"
#include "FrameProbe.h"

#include <Windows.h>
#ifdef GetObject
#undef GetObject  // [17:35] Windows maps GetObject -> GetObjectW; BSScript::Variable::GetObject is meant here
#endif
#include <ctime>
#include <fstream>
#include <set>
#include <thread>

namespace BSF
{
	std::string LimbState(RE::TESObjectREFR* a_ref);   // [diagnostics 11/27]
	std::string LooseBodies(RE::TESObjectREFR* a_ref);  // [15:45 diagnostics] non-ragdoll rigid bodies (held weapon ...)
	std::string RefEffects(RE::TESObjectREFR* a_ref);

	namespace
	{
		// [v49h73] a copy's base as remembered: a plugin form (the leveled list's pick) - a generated one (FF) may get another id when its
		// actor is made again, so it is not used to tell our copy from another actor
		RE::FormID StableBase(RE::TESObjectREFR* a_ref)
		{
			const auto* b = a_ref ? a_ref->GetBaseObject() : nullptr;
			const RE::FormID id = b ? b->GetFormID() : 0u;
			return (id >> 24) == 0xFF ? 0u : id;
		}

		// [v49h74] user 12/25 12:01 (photo: a whole naked 'Bloodeye Albert' with his head on, lootable, next to his cut halves - "머리가 분리가
		// 되어있었던 경우 아예 새로운 바디 하나가 더 생겨버림"). Log 11:36:26: Next-Gen Decapitations beheaded Albert FE328804 (.135) and a new
		// actor 'Bloodeye Albert ' (trailing space) FF00271B stood there .14 s later - the severed head: a copy of him whose body bones are
		// shrunk to nothing, the head node scaled back up ("sizes: victim ... NPC 1.00/1.24, head 100.00/1.24" - every other split of the
		// day: head 1.00). The next blow fell on that head and this mod split it as a body (#2): its lower-half copy, placed from Albert's
		// base, has no shrunk bones - a whole second Albert under the cut. A body whose head is scaled up 5 times or more against its parent
		// chain, or whose torso is shrunk below a fifth of the root, is a severed head (or another prop of that kind), never split.
		bool ShrunkBody(RE::NiAVObject* a_root, std::string& a_why)
		{
			if (!a_root) {
				return false;
			}
			const float rootScale = std::max(0.0001f, a_root->world.scale);
			auto* head = a_root->GetObjectByName("NPC Head [Head]");
			auto* spine = a_root->GetObjectByName("NPC Spine1 [Spn1]");
			const float headLocal = head ? head->local.scale : 1.0f;
			const float spineRel = spine ? spine->world.scale / rootScale : 1.0f;
			if (headLocal >= 5.0f || spineRel < 0.2f) {
				a_why = std::format("a severed head (Next-Gen Decapitations): its body bones are shrunk (head local scale {:.2f}, Spine1 {:.3f} of the root) - not a body", headLocal, spineRel);
				return true;
			}
			return false;
		}

		// [v49 test build] bug report 1 (friend, 12/07): a woman bandit split down the midline - one half a woman, the other a MAN. The other
		// half is a copy placed from the victim's base (kSpawn). For a leveled actor that base is the temporary 'FF' NPC the leveled list made;
		// CK wiki (GetLeveledActorBase) / UESP talk (LeveledCharacter): placing it again does not give the same person but another roll of the
		// list (sex / race / face), and the copy only takes the victim's meshes where name + vertex count match. Logged here, both sides.
		std::string ActorLook(RE::Actor* a_actor)
		{
			if (!a_actor) {
				return "none";
			}
			auto* b = a_actor->GetActorBase();
			auto* race = a_actor->GetRace();
			const char* rid = race ? race->GetFormEditorID() : nullptr;
			std::string lev = "no";
			if (auto* ex = a_actor->extraList.GetByType<RE::ExtraLeveledCreature>()) {
				lev = std::format("from list {:08X} template {:08X}", ex->originalBase ? ex->originalBase->GetFormID() : 0u,
					ex->templateBase ? ex->templateBase->GetFormID() : 0u);
			}
			const auto bid = b ? b->GetFormID() : 0u;
			const char* hp0 = (b && b->headParts && b->numHeadParts > 0 && b->headParts[0]) ? b->headParts[0]->GetFormEditorID() : nullptr;
			return std::format("base {:08X}{} {} race {:08X} '{}' | template {} (TPLT {:08X}) | leveled: {} | face NPC {:08X} | head parts {} (first '{}') | weight {:.0f}",
				bid, (bid >> 24) == 0xFF ? " (temporary, made by a leveled list)" : "", b ? (b->IsFemale() ? "FEMALE" : "MALE") : "?",
				race ? race->GetFormID() : 0u, rid ? rid : "", b && b->UsesTemplate() ? "yes" : "no", b && b->baseTemplateForm ? b->baseTemplateForm->GetFormID() : 0u,
				lev, b && b->faceNPC ? b->faceNPC->GetFormID() : 0u, b ? static_cast<int>(b->numHeadParts) : -1, hp0 ? hp0 : "", b ? b->weight : 0.0f);
		}
		// [v49h40] see kSpawn: a copy placed from a TEMPORARY leveled NPC must not point at the victim's temporary NPC (load crash)
		std::string UnchainTempBase(RE::Actor* a_victim, RE::Actor* a_copy)
		{
			std::string fix;
			if (!a_victim || !a_copy) {
				return fix;
			}
			auto* vb = a_victim->GetActorBase();
			auto* cb = a_copy->GetActorBase();
			if (!cb || !cb->IsDynamicForm()) {
				return fix;
			}
			if (cb->faceNPC && cb->faceNPC->IsDynamicForm()) {
				RE::TESNPC* face = vb && vb->faceNPC && !vb->faceNPC->IsDynamicForm() ? vb->faceNPC : (vb && !vb->IsDynamicForm() ? vb : nullptr);
				fix += std::format(" face NPC {:08X} -> {:08X}", cb->faceNPC->GetFormID(), face ? face->GetFormID() : 0u);
				cb->faceNPC = face;
			}
			if (auto* cx = a_copy->extraList.GetByType<RE::ExtraLeveledCreature>()) {
				auto* vx = a_victim->extraList.GetByType<RE::ExtraLeveledCreature>();
				auto permanent = [](RE::TESActorBase* a) { return a && !a->IsDynamicForm() ? a : nullptr; };
				if (cx->originalBase && cx->originalBase->IsDynamicForm()) {
					auto* to = vx ? permanent(vx->originalBase) : nullptr;
					fix += std::format(" | leveled source {:08X} -> {:08X}{}", cx->originalBase->GetFormID(), to ? to->GetFormID() : 0u, to ? "" : " (left: no plugin form to use)");
					if (to) cx->originalBase = to;
				}
				if (cx->templateBase && cx->templateBase->IsDynamicForm()) {
					auto* to = vx ? permanent(vx->templateBase) : nullptr;
					fix += std::format(" | leveled template {:08X} -> {:08X}{}", cx->templateBase->GetFormID(), to ? to->GetFormID() : 0u, to ? "" : " (left)");
					if (to) cx->templateBase = to;
				}
			}
			return fix;
		}

		// [v49h48m] user 12/16 22:20 (field, "여성 npc를 분할하면 남성 하체가 나와" - reported before, friend 12/07): the copy was placed
		// from the victim's TEMPORARY leveled NPC; that NPC still names its leveled list for its traits, so placing it rolled the list
		// AGAIN - log 22:15-22:16: #3 victim FEMALE Nord (template 40000D65) -> copy MALE Nord (template 40000D7D), #1 Khajiit ->
		// ElderRace, #2 same race but another face. The leveled list's pick for the victim is kept on it (ExtraLeveledCreature
		// templateBase): that NPC is placed instead - the same sex / race / face / weight - when its own traits do not come from a
		// leveled list again (then it would roll too, and the old way is kept). The copy's base is a plugin NPC then: nothing temporary
		// for a save to chain to ([v49h40]).
		bool TraitsRollAgain(RE::TESNPC* a_npc, std::string& a_chain)
		{
			auto* f = a_npc;
			for (int i = 0; i < 8 && f; ++i) {
				if (!f->baseTemplateForm || !f->actorData.templateUseFlags.all(RE::ACTOR_BASE_DATA::TEMPLATE_USE_FLAG::kTraits)) {
					return false;   // its traits are its own
				}
				auto* next = f->baseTemplateForm;
				a_chain += std::format(" -> traits from {:08X}", next->GetFormID());
				if (next->Is(RE::FormType::LeveledNPC)) {
					a_chain += " (a leveled list)";
					return true;
				}
				f = next->As<RE::TESNPC>();
				if (!f) {
					return true;
				}
			}
			return true;   // too deep a chain: not trusted
		}

		// [v49h50] user 12/20 14:03 (photo: '마즈가크', a female Orc, with a MALE lower half of another race): "예전부터 있던 오류인데 종종
		// 발생 ... 아직도 잠재된 오류". Log 13:54:55 [CopyCheck #55]: victim base FF0027AC (temporary) FEMALE OrcRace, ExtraLeveledCreature
		// original 000CE082 / template 000C3CA2, face NPC 000CE082 -> the copy was placed from 000C3CA2 '산적 무법자': MALE KhajiitRace. The
		// list's 'templateBase' is not always the NPC whose traits the victim got (v49h48m took it on trust - right for the 12/16 cases, wrong
		// here). Every candidate is now CHECKED against the victim before it is used: the NPC that really holds its traits (its template
		// chain followed while it uses the template's traits) must have the victim's race and sex, and must not roll a leveled list again.
		// Candidates in order: the list's pick (templateBase), the victim's face NPC (the NPC whose face the game gave it), the original
		// base; none fits -> the victim's temporary base as before (it may roll - [CopyCheck] then says COPY DIFFERS).
		RE::TESNPC* TraitsHolder(RE::TESNPC* a_npc)
		{
			auto* f = a_npc;
			for (int i = 0; i < 8 && f; ++i) {
				if (!f->baseTemplateForm || !f->actorData.templateUseFlags.all(RE::ACTOR_BASE_DATA::TEMPLATE_USE_FLAG::kTraits)) {
					return f;
				}
				if (f->baseTemplateForm->Is(RE::FormType::LeveledNPC)) {
					return nullptr;   // rolls
				}
				f = f->baseTemplateForm->As<RE::TESNPC>();
			}
			return nullptr;
		}

		RE::TESNPC* CopyBaseFor(RE::Actor* a_victim, std::string& a_why)
		{
			auto* vb = a_victim ? a_victim->GetActorBase() : nullptr;
			if (!vb || !vb->IsDynamicForm()) {
				a_why = "the victim's own base (a plugin NPC)";
				return vb;
			}
			auto* vRace = a_victim->GetRace();
			const bool vFemale = vb->IsFemale();
			auto* ex = a_victim->extraList.GetByType<RE::ExtraLeveledCreature>();
			struct Cand
			{
				RE::TESNPC* npc;
				const char* what;
			};
			std::vector<Cand> cands;
			auto addC = [&](RE::TESForm* a_f, const char* a_what) {
				auto* n = a_f ? a_f->As<RE::TESNPC>() : nullptr;
				if (!n || n->IsDynamicForm()) return;
				for (auto& c : cands) {
					if (c.npc == n) return;
				}
				cands.push_back({ n, a_what });
			};
			if (ex) addC(ex->templateBase, "its leveled list's pick");
			addC(vb->faceNPC, "its face NPC");
			if (ex) addC(ex->originalBase, "its original base");
			std::string tried;
			for (auto& c : cands) {
				std::string chain;
				const bool rolls = TraitsRollAgain(c.npc, chain);
				auto* th = rolls ? nullptr : TraitsHolder(c.npc);
				auto* race = th ? th->race : nullptr;
				const bool sexOk = th && th->IsFemale() == vFemale;
				const bool raceOk = race && race == vRace;
				tried += std::format(" | {} {:08X} '{}': {}", c.what, c.npc->GetFormID(), c.npc->GetName(),
					rolls ? "would roll again" + chain :
					!th   ? std::string("traits not found") :
					        std::format("{} {:08X}{}{}", th->IsFemale() ? "female" : "male", race ? race->GetFormID() : 0u,
								sexOk ? "" : " - SEX DIFFERS", raceOk ? "" : " - RACE DIFFERS"));
				if (th && sexOk && raceOk) {
					a_why = std::format("{} {:08X} '{}' ({}, same race and sex as the victim){}", c.what, c.npc->GetFormID(), c.npc->GetName(),
						vFemale ? "female" : "male", tried);
					return c.npc;
				}
			}
			a_why = std::format("the victim's temporary base - no plugin NPC of its race and sex found{}", tried.empty() ? std::string(" (no candidates)") : tried);
			return vb;
		}

		bool HasModelFor(RE::TESObjectARMO* a_armor, RE::TESRace* a_race);   // defined with CheckCopyArmor
		bool ArmorDrawn(RE::Actor* a_actor, RE::TESObjectARMO* a_armor);

		// [v49h48n B] user 12/17 04:23: "for a very short moment the whole body of the killed NPC shows, then it is split - make that
		// moment as short and as natural as possible". Field log 04:09-04:15 (7 splits): the whole victim stays on screen 0.44-0.62 s
		// after the death while the copy is made (3D load, hands / inventory, dressing, armour 3D), then both halves appear cut. The
		// blade's wound now shows at the death itself: the killing weapon's OWN impact set (what the game plays where that weapon meets
		// skin - blood burst, blood decal on the body, the weapon's flesh sound) is played on the victim at a few points round the cut
		// line, picked inward from just outside the body - the way TickLowerPool picks from a node of the actor's own 3D (a pick that
		// meets the actor's own body ends there: material Skin). The body comes apart moments later where it already bleeds.
		// Returns a log line; a_pick gets the pick node (taken out again before the cut).
		std::string PlayGash(RE::Actor* a_victim, const Geo::PlaneParams& a_plane, const RE::NiPoint3& a_hitDir, RE::FormID a_weapon,
			RE::NiPointer<RE::NiAVObject>& a_pick)
		{
			auto& cfg = Settings::Get();
			auto* root = a_victim ? SceneUtil::Body3D(a_victim) : nullptr;
			auto* rootNode = root ? root->AsNode() : nullptr;
			auto* mgr = RE::BGSImpactManager::GetSingleton();
			if (!rootNode || !mgr) {
				return "no 3D";
			}
			auto* weap = a_weapon ? RE::TESForm::LookupByID<RE::TESObjectWEAP>(a_weapon) : nullptr;
			auto* set = weap ? weap->impactDataSet : nullptr;
			if (!set) {
				return std::format("no impact set ({})", weap ? std::format("weapon {:08X} has none", a_weapon) : std::string("no killing weapon known"));
			}
			RE::NiPoint3 o, n;
			if (!Geo::WorldCut(root, a_plane, o, n)) {
				return "cut plane not found";
			}
			// two axes in the cut plane: the first along the blade (its direction projected into the plane), else any
			RE::NiPoint3 e1 = a_hitDir - n * a_hitDir.Dot(n);
			if (e1.Length() < 0.2f) {
				e1 = std::fabs(n.z) < 0.9f ? RE::NiPoint3(0.0f, 0.0f, 1.0f).Cross(n) : RE::NiPoint3(1.0f, 0.0f, 0.0f).Cross(n);
			}
			e1.Unitize();
			RE::NiPoint3 e2 = n.Cross(e1);
			e2.Unitize();
			// one pick node per point under one holder (an impact the game builds a frame later still finds its own point)
			static const RE::BSFixedString kHolder{ "BSF_GashPicks" };
			if (auto* old = rootNode->GetObjectByName(kHolder); old && old->parent) {
				old->parent->DetachChild(old);
			}
			auto holder = RE::NiPointer<RE::NiNode>(RE::NiNode::Create(8));
			holder->name = kHolder;
			rootNode->AttachChild(holder.get(), true);
			a_pick.reset(holder.get());
			const int pts = std::clamp(cfg.gashPoints, 1, 8);
			const float R = std::clamp(cfg.gashPickRadius, 10.0f, 120.0f);
			const float len = R + std::clamp(cfg.gashPickDepth, 0.0f, 40.0f);
			const auto& w = rootNode->world;
			const auto invRot = w.rotate.Transpose();
			int ok = 0;
			for (int k = 0; k < pts; ++k) {
				// the blade's entry side first (-e1: where the blade came from), then round the body
				const float a = 3.14159265f + 6.2831853f * static_cast<float>(k) / static_cast<float>(pts);
				const RE::NiPoint3 dir = e1 * std::cos(a) + e2 * std::sin(a);
				const RE::NiPoint3 from = o + dir * R;
				auto node = RE::NiPointer<RE::NiNode>(RE::NiNode::Create(0));
				const RE::BSFixedString name{ std::format("BSF_GashPick{}", k).c_str() };
				node->name = name;
				node->local.rotate = invRot;
				node->local.translate = (invRot * (from - w.translate)) * (1.0f / std::max(1e-4f, w.scale));
				node->local.scale = 1.0f;
				holder->AttachChild(node.get(), true);
				RE::NiUpdateData ud{};
				holder->Update(ud);
				RE::NiPoint3 inward = dir * -1.0f;
				ok += mgr->PlayImpactEffect(a_victim, set, name, inward, len, false, false) ? 1 : 0;
			}
			return std::format("weapon {:08X} impact set {:08X} at {} point(s) round the cut line (radius {:.0f}, pick {:.0f}) -> {} played", a_weapon,
				set->GetFormID(), pts, R, len, ok);
		}

		// ---------------------------------------------------------------- [v49h71] CBPC's rest-pose cache, read only ([GenWatch])
		// user 12/25 08:00 (field photo): on a male lower half (the copy) the scrotum stands up above the shaft, toward the belly - the
		// v49h48n picture again, on a copy brought back by a save load. cbp.dll 1.6.2 of this setup (PE stamp 6597EE16, image 0x118000;
		// read in its own cbp.pdb): Thing::Thing looks each physics bone up in two global maps, thingDefaultPosList (NiPoint3, RVA
		// 0x106510) and thingDefaultRotList (NiMatrix33, RVA 0x106520), keyed by (formID of the actor's BASE object, read at Actor+0x40,
		// bone name). A missing key is filled from the bone's local transform of that moment; nothing in cbp.dll clears either map, so
		// the first actor of a base CBPC ever simulates fixes that base's rest pose for the whole game process, every load included
		// (Thing::~Thing puts nothing back either). Split copies are placed from their leveled list's pick (a real NPC such as 0003DE88)
		// and all share that entry - the victims have temporary 'FF' bases of their own. Read here only: the entries of one base, under
		// SEH, on the main thread (CBPC fills them inside its Render hook on the main thread). Another cbp.dll build: nothing is read.
		struct CbpcRawEntry
		{
			const char* key;
			float v[9];
		};

		// walks one std::map<std::pair<DWORD, const char*>, T> of cbp.dll (MSVC node: _Left 0x0 _Parent 0x8 _Right 0x10 _Isnil 0x19,
		// key 0x20 / 0x28, value 0x30) and copies the a_floats floats of every entry of a_id; the key orders by formID first
		int CbpcReadRaw(std::uintptr_t a_map, std::uint32_t a_id, int a_floats, CbpcRawEntry* a_out, int a_cap, std::uint64_t* a_size)
		{
			__try {
				const auto head = *reinterpret_cast<const std::uintptr_t*>(a_map);
				*a_size = *reinterpret_cast<const std::uint64_t*>(a_map + 8);
				if (!head) {
					return -2;
				}
				std::uintptr_t stack[128];
				int sp = 0;
				int n = 0;
				int visits = 0;
				stack[sp++] = *reinterpret_cast<const std::uintptr_t*>(head + 8);   // root = head->_Parent
				while (sp > 0) {
					const std::uintptr_t node = stack[--sp];
					if (!node || node == head || *reinterpret_cast<const char*>(node + 0x19) != 0) {
						continue;
					}
					if (++visits > 200000) {
						return -3;
					}
					const auto id = *reinterpret_cast<const std::uint32_t*>(node + 0x20);
					if (id == a_id && n < a_cap) {
						a_out[n].key = *reinterpret_cast<const char* const*>(node + 0x28);
						for (int i = 0; i < a_floats; ++i) {
							a_out[n].v[i] = *reinterpret_cast<const float*>(node + 0x30 + 4 * i);
						}
						++n;
					}
					if (sp > 125) {
						return -4;
					}
					if (id >= a_id) {
						stack[sp++] = *reinterpret_cast<const std::uintptr_t*>(node);          // _Left
					}
					if (id <= a_id) {
						stack[sp++] = *reinterpret_cast<const std::uintptr_t*>(node + 0x10);   // _Right
					}
				}
				return n;
			} __except (EXCEPTION_EXECUTE_HANDLER) {
				return -1;
			}
		}

		bool CbpcCopyName(const char* a_src, char* a_dst, int a_cap)
		{
			__try {
				int i = 0;
				for (; i < a_cap - 1 && a_src[i]; ++i) {
					a_dst[i] = a_src[i];
				}
				a_dst[i] = 0;
				return true;
			} __except (EXCEPTION_EXECUTE_HANDLER) {
				a_dst[0] = 0;
				return false;
			}
		}

		std::uintptr_t CbpcBase(std::string& a_why)
		{
			static std::uintptr_t s_base = 0;
			static bool s_checked = false;
			static std::string s_why;
			if (!s_checked) {
				auto* h = ::GetModuleHandleW(L"cbp.dll");
				if (!h) {
					a_why = "cbp.dll not loaded";
					return 0;   // asked again next time
				}
				s_checked = true;
				const auto b = reinterpret_cast<std::uintptr_t>(h);
				const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(b);
				const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(b + dos->e_lfanew);
				if (nt->FileHeader.TimeDateStamp == 0x6597EE16u && nt->OptionalHeader.SizeOfImage == 0x118000u) {
					s_base = b;
				} else {
					s_why = std::format("cbp.dll is another build (PE stamp {:08X}, image {:X}) - its rest cache is not read",
						static_cast<std::uint32_t>(nt->FileHeader.TimeDateStamp), static_cast<std::uint32_t>(nt->OptionalHeader.SizeOfImage));
				}
				logger::info("[GenWatch] {}", s_base ? "cbp.dll 1.6.2 (PE stamp 6597EE16) found - CBPC's rest-pose cache is read (read only)" : s_why);
			}
			a_why = s_why;
			return s_base;
		}

		struct CbpcRest
		{
			bool pos{ false };
			bool rot{ false };
			RE::NiPoint3 t{};
			RE::NiMatrix3 r{};
		};

		// CBPC's cached rest pose of every physics bone of one base (key: lower-case bone name); returns "" or why nothing was read
		std::string CbpcRests(std::uint32_t a_baseID, std::unordered_map<std::string, CbpcRest>& a_out)
		{
			a_out.clear();
			std::string why;
			const auto base = CbpcBase(why);
			if (!base) {
				return why.empty() ? std::string("cbp.dll not usable") : why;
			}
			static CbpcRawEntry raw[128];   // main thread only
			std::uint64_t size = 0;
			char name[96];
			const int np = CbpcReadRaw(base + 0x106510, a_baseID, 3, raw, 128, &size);
			if (np < 0) {
				return std::format("rest list unreadable ({})", np);
			}
			for (int i = 0; i < np; ++i) {
				if (raw[i].key && CbpcCopyName(raw[i].key, name, 96) && name[0]) {
					auto& e = a_out[ToLower(name)];
					e.pos = true;
					e.t = { raw[i].v[0], raw[i].v[1], raw[i].v[2] };
				}
			}
			const int nr = CbpcReadRaw(base + 0x106520, a_baseID, 9, raw, 128, &size);
			if (nr < 0) {
				return std::format("rotation list unreadable ({})", nr);
			}
			for (int i = 0; i < nr; ++i) {
				if (raw[i].key && CbpcCopyName(raw[i].key, name, 96) && name[0]) {
					auto& e = a_out[ToLower(name)];
					e.rot = true;
					for (int r = 0; r < 3; ++r) {
						for (int c = 0; c < 3; ++c) {
							e.r.entry[r][c] = raw[i].v[r * 3 + c];
						}
					}
				}
			}
			return {};
		}

		float GenRotDeg(const RE::NiMatrix3& a_a, const RE::NiMatrix3& a_b)
		{
			float tr = 0.0f;
			for (int r = 0; r < 3; ++r) {
				for (int c = 0; c < 3; ++c) {
					tr += a_a.entry[r][c] * a_b.entry[r][c];
				}
			}
			return std::acos(std::clamp((tr - 1.0f) * 0.5f, -1.0f, 1.0f)) * 57.29578f;
		}

		// the bones looked at: SOS / XPMSE chain GenBase > CME GenBase > GenitalsScrotumLag > GenScrot, and the shaft's root Gen01
		constexpr const char* kGenBones[] = { "NPC GenitalsBase [GenBase]", "GenitalsScrotumLag", "NPC GenitalsScrotum [GenScrot]", "NPC Genitals01 [Gen01]" };
		constexpr const char* kGenShort[] = { "GenBase", "ScrotLag", "GenScrot", "Gen01" };

		struct GenSnap
		{
			std::uint32_t copyBase{ 0 };
			std::uint32_t victimBase{ 0 };
			bool have[4]{};
			RE::NiTransform c0[4];   // the copy's own bones before CopyPose
			RE::NiTransform v0[4];   // the victim's at the same moment
			bool relHave{ false };
			RE::NiPoint3 vRel{};     // the victim's scrotum from the shaft's root, in its pelvis frame
		};
		std::unordered_map<std::uint32_t, GenSnap>& GenSnaps()   // by copy formID
		{
			static std::unordered_map<std::uint32_t, GenSnap> m;
			return m;
		}

		std::uint32_t BaseID(RE::TESObjectREFR* a_ref)
		{
			auto* b = a_ref ? a_ref->GetBaseObject() : nullptr;   // TESObjectREFR::data.objectReference (Actor+0x40) - CBPC's key
			return b ? b->GetFormID() : 0u;
		}

		// the scrotum bone from the shaft's root bone, in the pelvis' frame (comparable between two bodies)
		bool GenRel(RE::NiAVObject* a_root, RE::NiPoint3& a_out)
		{
			auto* pel = a_root ? a_root->GetObjectByName("NPC Pelvis [Pelv]") : nullptr;
			auto* sc = a_root ? a_root->GetObjectByName(kGenBones[2]) : nullptr;
			auto* g1 = a_root ? a_root->GetObjectByName(kGenBones[3]) : nullptr;
			if (!pel || !sc || !g1) {
				return false;
			}
			const float s = std::max(1e-4f, pel->world.scale);
			a_out = (pel->world.rotate.Transpose() * (sc->world.translate - g1->world.translate)) * (1.0f / s);
			return true;
		}

		std::string GenFmt(const RE::NiPoint3& a_p)
		{
			return std::format("({:.2f},{:.2f},{:.2f})", a_p.x, a_p.y, a_p.z);
		}

		// one half: every looked-at bone's local transform against CBPC's cached rest of its base, the copy's own pre-pose value and the
		// victim's value at the split
		std::string GenBonesText(RE::NiAVObject* a_root, const std::unordered_map<std::string, CbpcRest>& a_rest, const GenSnap* a_snap, bool a_copy)
		{
			std::string out;
			for (int i = 0; i < 4; ++i) {
				auto* n = a_root->GetObjectByName(kGenBones[i]);
				if (!n) {
					out += std::format(" | {} -", kGenShort[i]);
					continue;
				}
				const auto& t = n->local.translate;
				out += std::format(" | {} T{} s{:.2f}", kGenShort[i], GenFmt(t), n->local.scale);
				if (auto it = a_rest.find(ToLower(kGenBones[i])); it != a_rest.end()) {
					const auto& r = it->second;
					if (r.pos) {
						out += std::format(" CBPCrest T{} off {:.2f}u", GenFmt(r.t), (t - r.t).Length());
					}
					if (r.rot) {
						out += std::format(" {:.1f}deg", GenRotDeg(n->local.rotate, r.r));
					}
				} else {
					out += " (no CBPC rest)";
				}
				if (a_snap && a_snap->have[i]) {
					const auto& ref = a_copy ? a_snap->c0[i] : a_snap->v0[i];
					out += std::format(" vs {} {:.2f}u {:.1f}deg", a_copy ? "own-before-pose" : "at-split", (t - ref.translate).Length(),
						GenRotDeg(n->local.rotate, ref.rotate));
					if (a_copy) {
						out += std::format(" vs victim-at-split {:.2f}u {:.1f}deg", (t - a_snap->v0[i].translate).Length(), GenRotDeg(n->local.rotate, a_snap->v0[i].rotate));
					}
				}
			}
			return out;
		}

		std::string GenRestText(const char* a_who, std::uint32_t a_base, const std::unordered_map<std::string, CbpcRest>& a_rest, const std::string& a_why)
		{
			if (!a_why.empty()) {
				return std::format("{} base {:08X}: {}", a_who, a_base, a_why);
			}
			std::string s = std::format("{} base {:08X}: {} cached bone(s)", a_who, a_base, a_rest.size());
			for (int i = 1; i < 3; ++i) {   // the scrotum pair
				if (auto it = a_rest.find(ToLower(kGenBones[i])); it != a_rest.end() && it->second.pos) {
					s += std::format(" {} T{}", kGenShort[i], GenFmt(it->second.t));
				} else {
					s += std::format(" {} none", kGenShort[i]);
				}
			}
			return s;
		}

		// at the split, right before CopyPose: the copy's own genital bones, the victim's, and what CBPC has cached for both bases
		void GenWatchAssemble(std::uint32_t a_id, RE::Actor* a_victim, RE::NiAVObject* a_victim3D, RE::Actor* a_copy, RE::NiAVObject* a_copy3D)
		{
			if (!Settings::Get().genWatch || !a_victim || !a_victim3D || !a_copy || !a_copy3D) {
				return;
			}
			if (!a_copy3D->GetObjectByName(kGenBones[2]) && !a_victim3D->GetObjectByName(kGenBones[2])) {
				return;   // no scrotum bone on either (female / beast skeleton without SOS bones)
			}
			GenSnap snap;
			snap.copyBase = BaseID(a_copy);
			snap.victimBase = BaseID(a_victim);
			std::string own;
			for (int i = 0; i < 4; ++i) {
				auto* c = a_copy3D->GetObjectByName(kGenBones[i]);
				auto* v = a_victim3D->GetObjectByName(kGenBones[i]);
				if (c && v) {
					snap.have[i] = true;
					snap.c0[i] = c->local;
					snap.v0[i] = v->local;
					own += std::format(" | {} copy T{} victim T{} apart {:.2f}u {:.1f}deg", kGenShort[i], GenFmt(c->local.translate), GenFmt(v->local.translate),
						(c->local.translate - v->local.translate).Length(), GenRotDeg(c->local.rotate, v->local.rotate));
				}
			}
			snap.relHave = GenRel(a_victim3D, snap.vRel);
			std::unordered_map<std::string, CbpcRest> rc, rv;
			const auto wc = CbpcRests(snap.copyBase, rc);
			const auto wv = CbpcRests(snap.victimBase, rv);
			logger::info("[GenWatch #{}] split: copy {:08X} / victim {:08X} before the pose{} | victim scrotum from the shaft root (pelvis frame) {} || CBPC: {} || {}{}",
				a_id, a_copy->GetFormID(), a_victim->GetFormID(), own, snap.relHave ? GenFmt(snap.vRel) : std::string("-"), GenRestText("copy", snap.copyBase, rc, wc),
				GenRestText("victim", snap.victimBase, rv, wv),
				wc.empty() && rc.contains(ToLower(kGenBones[2])) ? " - the copy's base is ALREADY cached: CBPC will use that rest pose for this copy, not the copy's own" : "");
			GenSnaps()[a_copy->GetFormID()] = snap;
		}
	}

	namespace
	{
		// [v5 11/29 20:20] user 20:14: bowel always on the upper half looks staged -> random scenario per split.
		// 1 bowel upper | 2 bowel lower (+ stomach / liver / heart spring lumps on the upper half) | 3 split between the halves:
		// returns 3 (small upper / large lower) or 4 (large upper / small lower) at random. INI weights "w1, w2, w3".
		int PickOrganScenario()
		{
			static std::mt19937 rng{ std::random_device{}() };
			const auto& cfg = Settings::Get();
			auto coin = [&]() { return std::uniform_int_distribution<int>(0, 1)(rng) == 0 ? 3 : 4; };
			// [12/02 v32e] option 4 = bowel in both halves (internal scenario 5)
			// [v49h3] option 5 = scenario 2 + the jejunum on the upper half too (internal scenario 6)
			if (cfg.organScenario >= 1 && cfg.organScenario <= 5) {
				return cfg.organScenario == 5 ? 6 : cfg.organScenario == 4 ? 5 : cfg.organScenario == 3 ? coin() : cfg.organScenario;
			}
			float w[4] = { 1.0f, 1.0f, 1.0f, 0.0f };
			{
				std::stringstream ss(cfg.organScenarioWeights);
				std::string tok;
				for (int i = 0; i < 4 && std::getline(ss, tok, ','); ++i) {
					try {
						w[i] = std::max(0.0f, std::stof(tok));
					} catch (...) {
					}
				}
			}
			const float sum = w[0] + w[1] + w[2] + w[3];
			if (sum <= 0.0f) {
				return 1;
			}
			const float r = std::uniform_real_distribution<float>(0.0f, sum)(rng);
			if (r < w[0]) return 1;
			if (r < w[0] + w[1]) return 2;
			if (r < w[0] + w[1] + w[2]) return coin();
			return 5;
		}

		// [17:35 diagnostics] log 17:05 (#1 +12.2 s, #2 +22.0 s): the lower copy's fadeAmount fell ~0.03 per tick against our reset,
		// then the copy was DISABLED - not by this plugin (no [Cleanup] / [Tester] line), not by DF limb clean-up (no DF cut on #1/#2).
		// Papyrus ObjectReference.Disable(abFadeOut = true) is latent while it fades (CK wiki), so the calling script waits in the
		// VM's waitingLatentReturns for that time: every waiting / running stack whose frames run on this ref, or that sits in
		// Disable / DisableNoWait / Delete, is written out (script type + function chain). Read-only, under the VM's own lock.
		std::string PapyrusCallersOn(RE::TESObjectREFR* a_ref)
		{
			auto* vm = RE::BSScript::Internal::VirtualMachine::GetSingleton();
			if (!vm || !a_ref) {
				return "no VM";
			}
			auto* pol = vm->GetObjectHandlePolicy1();
			const auto typeID = static_cast<RE::VMTypeID>(a_ref->GetFormType());
			std::string out;
			int shown = 0, latentTotal = 0, runningTotal = 0;
			auto dump = [&](RE::BSTHashMap<RE::VMStackID, RE::BSTSmartPointer<RE::BSScript::Stack>>& a_map, const char* a_tag, int& a_total) {
				for (auto& entry : a_map) {
					++a_total;
					auto* stack = entry.second.get();
					if (!stack || shown >= 16) {
						continue;
					}
					bool onRef = false;
					bool disabling = false;
					std::string frames;
					int k = 0;
					for (auto* f = stack->top; f && k < 8; f = f->previousFrame, ++k) {
						std::string fn = f->owningFunction ? f->owningFunction->GetName().c_str() : "?";
						std::string ty = f->owningFunction ? f->owningFunction->GetObjectTypeName().c_str() : "?";
						if (fn == "Disable" || fn == "DisableNoWait" || fn == "Delete") {
							disabling = true;
						}
						if (pol && f->self.IsObject()) {
							if (auto obj = f->self.GetObject(); obj && pol->GetObjectForHandle(typeID, obj->GetHandle()) == a_ref) {
								onRef = true;
							}
						}
						frames += std::format("{}{}.{}", k ? " <- " : "", ty, fn);
					}
					// a fade-out Disable waits as a latent stack: all of them are shown (few); running stacks only when they touch the ref
					if (onRef || disabling || std::strcmp(a_tag, "latent") == 0) {
						++shown;
						out += std::format(" | {} stack {} state {}{}{}: {}", a_tag, entry.first, static_cast<int>(stack->state.get()), onRef ? " ON THIS REF" : "",
							disabling ? " DISABLING" : "", frames);
					}
				}
			};
			{
				RE::BSSpinLockGuard guard(vm->runningStacksLock);
				dump(vm->waitingLatentReturns, "latent", latentTotal);
				dump(vm->allRunningStacks, "running", runningTotal);
			}
			return std::format("latent stacks {} / running {}{}", latentTotal, runningTotal, out.empty() ? " | none on this ref, none in Disable" : out);
		}

		constexpr const char* kPlugin = "BodySplitFramework.esp";
		constexpr RE::FormID kCopyList = 0x804;

		void Equip(RE::Actor* a_actor, RE::TESObjectARMO* a_armor)
		{
			if (!a_actor || !a_armor) {
				return;
			}
			a_actor->AddObjectToContainer(a_armor, nullptr, 1, nullptr);  // the copy's inventory was emptied first
			RE::ActorEquipManager::GetSingleton()->EquipObject(a_actor, a_armor, nullptr, 1, nullptr, false, true, false, true);
		}

		// [diagnostics] armor the actor is wearing right now (names), for the "lower half loses its armor" investigation
		std::string WornList(RE::Actor* a_actor)
		{
			std::string out;
			if (!a_actor) {
				return out;
			}
			for (auto& [obj, data] : a_actor->GetInventory([](RE::TESBoundObject& o) { return o.IsArmor(); })) {
				if (data.second && data.second->IsWorn()) {
					out += std::format("{}'{}'", out.empty() ? "" : ", ", obj->GetName());
				}
			}
			return out.empty() ? "(none)" : out;
		}

		// [13:50] the copy is a living actor until KillImpl - the engine then plays its death line (the "corpse speaks" report:
		// a corpse split spawns and kills the copy, the dead victim itself says nothing). Its voice handles are stopped.
		int SilenceVoice(RE::Actor* a_actor)
		{
			if (!a_actor) {
				return 0;
			}
			int n = 0;
			if (auto* proc = a_actor->GetActorRuntimeData().currentProcess; proc && proc->high) {
				for (auto& h : proc->high->soundHandles) {
					if (h.IsValid() && h.IsPlaying()) {
						h.Stop();
						++n;
					}
				}
			}
			return n;
		}

		std::set<RE::FormID> WornArmor(RE::Actor* a_actor)
		{
			std::set<RE::FormID> out;
			if (!a_actor) {
				return out;
			}
			for (auto& [obj, data] : a_actor->GetInventory([](RE::TESBoundObject& o) { return o.IsArmor(); })) {
				if (obj && data.second && data.second->IsWorn()) {
					out.insert(obj->GetFormID());
				}
			}
			return out;
		}

		// [v40] an item of Next-Gen Decapitations (Decapitated_Neck_ARMO, Decapitated_Head_ARMO ...)
		bool IsNgdItem(RE::TESForm* a_form)
		{
			auto* file = a_form ? a_form->GetFile(0) : nullptr;
			if (!file) {
				return false;
			}
			std::string f(file->GetFilename());
			std::transform(f.begin(), f.end(), f.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
			return f.find("next-gen decapitations") != std::string::npos;
		}

		bool IsGoreItem(RE::TESForm* a_form)
		{
			auto* file = a_form ? a_form->GetFile(0) : nullptr;
			if (!file) {
				return false;
			}
			std::string f(file->GetFilename());
			std::transform(f.begin(), f.end(), f.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
			for (const auto& key : Settings::Get().goreItemPlugins) {
				if (!key.empty() && f.find(key) != std::string::npos) {
					return true;
				}
			}
			return false;
		}

		// [v49h24 12/10 18:49] user: "세로 분할 시 투구 장착 해제 옵션" - a helmet split down the middle would not stay on the head, it
		// falls to the ground. Headgear = helmets (ArmorHelmet), hoods / hats (ClothingHead), circlets (ClothingCirclet); without
		// those keywords: a playable piece on the head (30) or circlet (42) slot that covers nothing of the body / hands / feet.
		// Hair-only pieces (wigs on 31 / 41 alone) are not headgear. Next-Gen Decapitations' and gore-outfit pieces never count.
		bool IsHeadgear(RE::TESObjectARMO* a_armor, std::string* a_why = nullptr)
		{
			if (!a_armor || IsNgdItem(a_armor) || IsGoreItem(a_armor)) {
				return false;
			}
			static RE::BGSKeyword* kHelmet = RE::TESForm::LookupByID<RE::BGSKeyword>(0x0006C0EE);   // ArmorHelmet
			static RE::BGSKeyword* kHead = RE::TESForm::LookupByID<RE::BGSKeyword>(0x0010CD11);     // ClothingHead
			static RE::BGSKeyword* kCirclet = RE::TESForm::LookupByID<RE::BGSKeyword>(0x0010CD08);  // ClothingCirclet
			for (auto* kw : { kHelmet, kHead, kCirclet }) {
				if (kw && a_armor->HasKeyword(kw)) {
					if (a_why) *a_why = std::format("keyword {}", kw->GetFormEditorID());
					return true;
				}
			}
			using S = RE::BGSBipedObjectForm::BipedObjectSlot;
			const auto mask = static_cast<std::uint32_t>(a_armor->GetSlotMask());
			const std::uint32_t headSlots = static_cast<std::uint32_t>(S::kHead) | static_cast<std::uint32_t>(S::kCirclet);
			const std::uint32_t bodySlots = static_cast<std::uint32_t>(S::kBody) | static_cast<std::uint32_t>(S::kHands) | static_cast<std::uint32_t>(S::kForearms) |
				static_cast<std::uint32_t>(S::kFeet) | static_cast<std::uint32_t>(S::kCalves) | static_cast<std::uint32_t>(S::kShield);
			if ((mask & headSlots) && !(mask & bodySlots) && a_armor->GetPlayable() && a_armor->GetName() && *a_armor->GetName()) {
				if (a_why) *a_why = std::format("slots {:08X}", mask);
				return true;
			}
			return false;
		}

		Geo::PlaneParams PlaneFromSettings()
		{
			auto& c = Settings::Get();
			return { c.anchorFraction, c.tiltDeg, c.rollDeg, c.offset };
		}
	}

	// ---------------------------------------------------------------- setup

	void Splitter::OnDataLoaded()
	{
		// [v33z] what the game itself gives a dying body (measured 07:56: next to nothing along the blow) - the settings behind it
		if (auto* gs = RE::GameSettingCollection::GetSingleton()) {
			std::string say;
			for (const char* n : { "fDeathForceDamageMin", "fDeathForceDamageMax", "fDeathForceForceMin", "fDeathForceForceMax", "fDeathForceMassBase", "fDeathForceMassMult",
					 "fDeathForceRangedDamageMin", "fDeathForceRangedDamageMax", "fDeathForceRangedForceMin", "fDeathForceRangedForceMax", "fDeathForceSpellImpactMult" }) {
				auto* s = gs->GetSetting(n);
				say += s ? std::format("{}={:.2f} ", n, s->GetFloat()) : std::format("{}=n/a ", n);
			}
			logger::info("[HitPhys] the game's death force settings: {}", say);
		}
		// [v49h74g] how long the engine keeps a corpse (game hours) - see Settings::corpseClearHours
		if (auto* gs = RE::GameSettingCollection::GetSingleton()) {
			const int want = Settings::Get().corpseClearHours;
			auto* s = gs->GetSetting("iHoursToClearCorpses");
			if (!s || s->GetType() != RE::Setting::Type::kSignedInteger) {
				logger::info("[CorpseKeep] game setting iHoursToClearCorpses not found - left alone");
			} else if (want <= 0) {
				logger::info("[CorpseKeep] iHoursToClearCorpses {} (Copy.iCorpseClearHours 0: the game's value kept)", s->data.i);
			} else if (s->data.i >= want) {
				logger::info("[CorpseKeep] iHoursToClearCorpses {} - already at least {} game hours, kept", s->data.i, want);
			} else {
				const int was = s->data.i;
				s->data.i = want;
				logger::info("[CorpseKeep] iHoursToClearCorpses {} -> {} game hours (corpses stay at least this long once their cell is left)", was, want);
			}
		}
		auto* dh = RE::TESDataHandler::GetSingleton();
		_copyList = dh->LookupForm<RE::BGSListForm>(kCopyList, kPlugin);
		if (!_copyList) {
			logger::error("{} not found - is the plugin enabled? Mod disabled.", kPlugin);
			return;
		}
		_listBaseSize = _copyList->forms.size();
		logger::info("[Save] copy list {:08X}: {} plugin entries, {} script-added (count {}) at startup", _copyList->GetFormID(), _listBaseSize,
			_copyList->scriptAddedTempForms ? _copyList->scriptAddedTempForms->size() : 0, _copyList->scriptAddedFormCount);
		OrganSystem::Get().LoadDefinitions();
		{
			auto& c = Settings::Get();
			logger::info("[Physics] {}", SceneUtil::PickHiddenLayer(c.hiddenLayer, c.organsEnabled ? c.organLayer : -1));
		}
		_ready = true;
		// [diagnostics] Enhanced Blood Textures spasm settings (its globals, read only) - the upper-half launch investigation
		if (auto* ebt = dh->LookupModByName("dD - Enhanced Blood Main.esp")) {
			auto g = [&](RE::FormID a_id) {
				auto* gl = dh->LookupForm<RE::TESGlobal>(a_id, "dD - Enhanced Blood Main.esp");
				return gl ? gl->value : -1.0f;
			};
			logger::info("[EBT] found: spasm chance normal={:.2f} kill={:.2f} head={:.2f} amount={:.0f} massScaled={:.0f} (startup values; MCM may change them)",
				g(0x09A150), g(0x052344), g(0x052343), g(0x052345), g(0x052346));
		}
		StartWorker();
		logger::info("splitter ready (realtime split)");
	}

	void Splitter::RestoreVictim(std::unique_ptr<Geo::ActorCut>& a_upper, SceneUtil::RagdollBackup& a_ragdoll, const char* a_why)
	{
		RE::NiAVObject* root = nullptr;
		RE::NiPointer<RE::Actor> victim;
		if (a_upper) {
			victim = a_upper->actor.get();
		}
		if (victim) {
			root = SceneUtil::Body3D(victim.get());
		}
		const bool preLoad = std::string_view(a_why).rfind("pre-load", 0) == 0;
		if (preLoad && victim && victim->IsPlayerRef()) {
			Tester::LogPlayerBody("pre-load, before the restore");
		}
		const int bodies = SceneUtil::RestoreRagdoll(a_ragdoll, root);
		std::string rep = "swapped back";
		// [v49h63] user 17:45 (photo: after the PDA join the player's face skin and neck were gone on one side, the mouth's inside seen
		// through): PDA's strip had rebuilt the player's shapes 42 times ("rebuilt by another mod", re-apply #1 / #2 of the half) and
		// the join put back only the shapes whose partition was still exactly our cut - a partition another mod built FROM our cut
		// (the cut triangles inside it) stayed on. The join now restores like a save load (RestoreForLoad: the original over such a
		// partition too, the vertex data healed from the clean copy, the report in the line below) - the path every load has used
		// [v49h64b] user 19:01: that made the body half see-through (RaceMenu's rebuilt body overlays replaced) - now only the FaceGen
		// face and its overlays are restored like a load, the body as before (Geo::RestoreForJoin)
		const bool pdaJoin = std::string_view(a_why).rfind("PDA:", 0) == 0;
		if (a_upper) {
			if (pdaJoin) {
				rep = Geo::RestoreForJoin(*a_upper);  // [v49h64b] the face like a load, the body as Restore (see GeometrySplit)
			} else if (preLoad) {
				rep = Geo::RestoreForLoad(*a_upper);  // [12/01] also over a partition another mod swapped in after our cut
			} else {
				Geo::Restore(*a_upper);  // swaps the original partitions back on the shapes it changed (same as cleanup)
			}
			a_upper.reset();
		}
		if (victim) {
			logger::info("[Restore] {} {:08X}: geometry restored ({}), ragdoll bodies restored={}", a_why, victim->GetFormID(), rep, bodies);
			if (preLoad && victim->IsPlayerRef()) {
				Tester::LogPlayerBody("pre-load, after the restore");
			}
		}
	}

	// [16:30] crashes 16:18 / 16:21 (CrashLogger: BGSListForm 'BodySplitFramework.esp' FE476804 in SkyrimSE 20469+0xA4
	// "dec [rbx+0x30]" under LoadGame 20474, size went to -2): the engine takes scriptAddedFormCount forms off the list when a
	// save is loaded. The old cleanup emptied the ID array by hand but left that count (16:21:22 "removed 3 leftover copies",
	// next load 17 s later crashed). The list is now put back to exactly what the plugin defines - array, IDs AND count - and
	// is never written to again.
	void Splitter::ResetCopyList(const char* a_when)
	{
		if (!_copyList) {
			return;
		}
		const auto temp = _copyList->scriptAddedTempForms ? _copyList->scriptAddedTempForms->size() : 0;
		const auto perm = _copyList->forms.size();
		const auto count = _copyList->scriptAddedFormCount;
		if (temp == 0 && perm == _listBaseSize && count == 0) {
			return;
		}
		if (_copyList->scriptAddedTempForms) {
			_copyList->scriptAddedTempForms->clear();
		}
		while (_copyList->forms.size() > _listBaseSize) {
			_copyList->forms.pop_back();
		}
		_copyList->scriptAddedFormCount = 0;
		logger::info("[Save] copy list reset ({}): was {} IDs, {} forms (plugin {}), added count {} -> now clean", a_when, temp, perm, _listBaseSize, count);
	}

	// [v46e] copies switched off but not deleted yet (DeleteCopy waits 3 s): a save in that window kept a disabled copy that no list
	// named any more. They stay in this set until the deferred delete ran (or a load dropped it) and are saved with the live copies.
	namespace
	{
		std::mutex g_pendLock;
		std::set<RE::FormID> g_pendingDelete;

		// [v49h48j] user 12/16 12:09 (test with the player's own save / load keys). Esc-menu loads 13:27 / 13:28 and a fresh start on
		// save 095: a bandit the tester had made and deleted 3 s later ("5 candidates rejected", FF002735 deleted 13:24:08) stood in the
		// arena alive and hostile. The .ess files (change forms read with an LZ4 + ESS parser, 12/16 14:0x): 095 holds FF002735 and
		// FF0027CF, 096 FF00263B / FF0027E0 / FF0027FB, 097 FF00261F / FF002689 - every one an actor this mod deleted earlier - as created
		// ACHR change forms with change flags 0: no deleted / disabled state written (a normally deleted one, the winner FF00274E, has
		// 0x88000023). Loaded, such a record is a new actor in its first state: the rejected spawn alive (fresh start on 095: Census
		// "FF002735 alive HOSTILE"), the old corpse / copy lying where it died (fresh start on 097: FF00261F, FF002689 "dead", not
		// disabled). Which deleted refs the engine still writes was not pinned down; every created actor this mod deletes is noted
		// here, the save names the ones the game still holds ('DELS'), and the next load removes any that came back.
		std::mutex g_delLock;
		std::unordered_map<RE::FormID, std::array<RE::FormID, 2>> g_deletedByUs;   // ref -> { base object, actor base }

		constexpr RE::FormID kMarkerBase = 0x000B79FF;   // FXEmptyActivator - the only base this mod places as a helper marker
		std::mutex g_mrkLock;
		std::vector<RE::ObjectRefHandle> g_markers;

		bool MarkerAlive(RE::TESObjectREFR* a_ref)
		{
			if (!a_ref || a_ref->IsDeleted()) {
				return false;
			}
			const auto* b = a_ref->GetBaseObject();
			return b && b->GetFormID() == kMarkerBase && (a_ref->GetFormID() >> 24) == 0xFF;
		}
	}

	void Splitter::TrackMarker(RE::TESObjectREFR* a_ref)
	{
		if (!MarkerAlive(a_ref)) {
			return;
		}
		std::lock_guard lk(g_mrkLock);
		if (g_markers.size() > 256) {   // markers are deleted by their owners after a few seconds: drop the dead handles
			std::erase_if(g_markers, [](const RE::ObjectRefHandle& h) {
				auto r = h.get();
				return !MarkerAlive(r.get());
			});
		}
		g_markers.push_back(a_ref->GetHandle());
	}

	// [v49h42] user 12/14 03:27: after a save load one lower half flew about every time, and the next save load after that crashed.
	// Logs 03:06 (h40, orc #13) and 03:22 (h41, hunter #18): the flying half was always the one whose COPY reference lay under the
	// arena floor after the load - census at load +1 s: FF0026CD at z -235, FF0026EE at z -171, every other half at z 1-20. Its
	// lower half came back already falling (ropes: floor -634 -> -1011 u within 0.1 s, 'NPC Root' lowest, 1842 u/s at the cut-again
	// frame) and went on whipping (RUNAWAY GUARD, 400-1100 hidden-speed clamps). The saved poses showed why: the hidden remnant
	// (non-colliding, so free to sink) lay up to 5634 u from its half, and visible halves lay 340-610 u from their reference
	// positions - a split half's reference is not kept where the half lies. The load builds each half at its reference with that
	// ragdoll state. Crashes 03:06:52 / 03:24:18: the same two actors' cut joint (Spine1-Spine0) in Havok's island merge while the
	// loaded actor's ragdoll went into the world (SkyrimSE 60650+0x4, entity with no simulation island).
	// So before the game writes the save: the hidden remnant goes back to its place at the cut (as at the split, velocity 0) and the
	// reference goes to where the visible half lies (x / y of its bodies, z of the floor under it or its lowest body).
	// [v49h43] log 03:38-03:42: the references were right (12-40 u moves, all on the floor) and halves still flew after the load - see
	// TryRestore [v49h43] for that. Here: a half that lies on no floor or still flies when the game saves (third crash 03:42:39 was the
	// load of a save made while #55's lower half flew) is put next to its other half first, so no save holds a body out in the void.
	void Splitter::OnBeforeSave()
	{
		if (!Settings::Get().restoreSplits) {
			return;
		}
		struct Half
		{
			RE::Actor* actor{ nullptr };
			RE::NiAVObject* root{ nullptr };
			SceneUtil::RagdollBackup* rb{ nullptr };
			const char* name{ "" };
			std::uint32_t id{ 0 };
			int snapped{ -1 };
			float snapMove{ 0.0f };
			bool hasRest{ false };
			RE::NiPoint3 rest;      // x / y mean, z lowest visible body
			float spread{ 0.0f };
			bool onFloor{ false };
			RE::NiPoint3 floor;
			float speed{ -1.0f };
			bool lost{ false };
			std::string note;
		};
		auto measure = [](Half& h) {
			h.snapped = SceneUtil::SnapHiddenToAnchor(*h.rb, h.root, h.snapMove);
			h.hasRest = SceneUtil::VisibleRest(*h.rb, h.root, h.rest, &h.spread);
			if (h.hasRest) {
				h.onFloor = SceneUtil::FloorBelow(h.actor->GetParentCell(), { h.rest.x, h.rest.y, h.rest.z + 40.0f }, 250.0f, h.floor, nullptr, nullptr, true);
			}
			h.speed = SceneUtil::VisibleMaxSpeed(*h.rb, h.root);
			// [v49h43] a half that is not lying on a floor or still flies (the runaway after a bad load: under the floor at z -1000 and
			// falling, 5000-7000 u/s) - the next load of such a save crashed every time (3 of 3: SkyrimSE 60650+0x4, that actor's cut joint)
			h.lost = !h.hasRest || !h.onFloor || h.speed > 1500.0f;
		};
		auto relocateRef = [](Half& h, const RE::NiPoint3& a_to) {
			const auto from = h.actor->GetPosition();
			const float d = from.GetDistance(a_to);
			if (d > 1.0f) {
				h.actor->data.location = a_to;   // only the saved position: the 3D / ragdoll are not touched here
				h.actor->AddChange(RE::TESObjectREFR::ChangeFlags::kMoved);
			}
			h.note += std::format(" | reference ({:.0f},{:.0f},{:.0f}) -> ({:.0f},{:.0f},{:.0f}) {:.0f} u", from.x, from.y, from.z, a_to.x, a_to.y, a_to.z, d);
			return d > 1.0f;
		};
		int halves = 0, snapped = 0, moved = 0, rescued = 0;
		std::string rep;
		auto finish = [&](Half& h) {
			++halves;
			if (h.snapped > 0) snapped += h.snapped;
			h.note = std::format("#{} {} {:08X}: hidden {} | visible spread {:.0f} u, fastest {:.0f} u/s, {}", h.id, h.name, h.actor->GetFormID(),
				h.snapped < 0 ? std::string("no cut relation") : std::format("{} back at the cut (farthest was {:.1f} u off)", h.snapped, h.snapMove), h.spread, h.speed,
				h.onFloor ? "on the floor" : "NO floor under it") + h.note;
		};
		auto onePair = [&](Half* a_up, Half* a_lo) {
			for (Half* h : { a_up, a_lo }) {
				if (h) measure(*h);
			}
			// a lost half goes next to its partner (one rigid move of all its bodies, lowest body onto the partner's floor)
			for (int i = 0; i < 2; ++i) {
				Half* h = i == 0 ? a_up : a_lo;
				Half* o = i == 0 ? a_lo : a_up;
				if (!h || !h->lost || !h->hasRest || !o || o->lost) {
					continue;
				}
				RE::NiPoint3 dir{ h->rest.x - o->rest.x, h->rest.y - o->rest.y, 0.0f };
				const float len = dir.Length();
				dir = len > 1.0f ? dir / len : RE::NiPoint3{ 1.0f, 0.0f, 0.0f };
				const RE::NiPoint3 target{ o->rest.x + dir.x * 70.0f, o->rest.y + dir.y * 70.0f, o->floor.z + 2.0f };
				const RE::NiPoint3 delta = target - h->rest;
				const int n = SceneUtil::TranslateHalf(*h->rb, h->root, delta);
				h->note += std::format(" | LOST (z {:.0f}, {:.0f} u/s) -> {} bodies moved {:.0f} u next to its other half, velocity 0", h->rest.z, h->speed, n, delta.Length());
				h->rest = target;
				h->floor = { target.x, target.y, o->floor.z };
				h->onFloor = n > 0;
				++rescued;
			}
			for (Half* h : { a_up, a_lo }) {
				if (!h) continue;
				if (h->hasRest && (h->onFloor || !h->lost)) {
					moved += relocateRef(*h, { h->rest.x, h->rest.y, h->onFloor ? h->floor.z : h->rest.z }) ? 1 : 0;
				} else {
					h->note += " | reference left (the half lies nowhere it could be put)";
				}
				finish(*h);
				if (rep.size() < 4000) rep += " | " + h->note;
			}
		};
		for (auto& a : _active) {
			Half up, lo;
			Half* pu = nullptr;
			Half* pl = nullptr;
			RE::NiPointer<RE::Actor> v;
			if (a.upper) v = a.upper->actor.get();
			if (v) {
				up = { v.get(), SceneUtil::Body3D(v.get()), &a.victimRagdoll, "upper", a.id };
				if (up.root) pu = &up;
			}
			auto c = a.copy.get();
			auto* ca = c ? c->As<RE::Actor>() : nullptr;
			if (ca) {
				lo = { ca, ca->Get3D(), &a.copyRagdoll, "lower", a.id };
				if (lo.root) pl = &lo;
			}
			onePair(pu, pl);
		}
		for (auto& k : _corpses) {
			RE::NiPointer<RE::Actor> v;
			if (k.upper) v = k.upper->actor.get();
			if (v) {
				Half up{ v.get(), SceneUtil::Body3D(v.get()), &k.victimRagdoll, "corpse", 0 };
				if (up.root) onePair(&up, nullptr);
			}
		}
		if (halves) {
			logger::info("[Save] before the save: {} half / halves - {} hidden body(ies) put back at the cut, {} lost half / halves put next to the other half, "
						 "{} reference(s) moved to where the half lies{}", halves, snapped, rescued, moved, rep);
		}
	}

	void Splitter::NoteDeleted(RE::TESObjectREFR* a_ref)
	{
		if (!a_ref || a_ref->IsPlayerRef() || (a_ref->GetFormID() >> 24) != 0xFF || !a_ref->As<RE::Actor>()) {
			return;
		}
		auto* base = a_ref->GetBaseObject();
		auto* npc = a_ref->As<RE::Actor>()->GetActorBase();
		std::lock_guard lk(g_delLock);
		g_deletedByUs[a_ref->GetFormID()] = { base ? base->GetFormID() : 0, npc ? npc->GetFormID() : 0 };
	}

	void Splitter::OnSave(SKSE::SerializationInterface* a_intfc)
	{
		{   // [v49h48j] actors this mod deleted that the game still holds as objects (see g_deletedByUs)
			std::vector<std::array<RE::FormID, 3>> keep;
			std::size_t gone = 0;
			{
				std::lock_guard lk(g_delLock);
				for (auto it = g_deletedByUs.begin(); it != g_deletedByUs.end();) {
					auto* r = RE::TESForm::LookupByID<RE::TESObjectREFR>(it->first);
					auto* b = r ? r->GetBaseObject() : nullptr;
					// [v49h74] user 12/25 12:01 (photo: a whole naked 'Bloodeye Albert' next to his cut halves, lootable - his items twice). Log:
					// copy FF002790 was deleted at 11:42:43 (an orphan the cell brought back), the player left the cell at 11:43:00, and the save
					// of 11:43:24 named nothing in 'DELS': by then the game had let the unloaded reference go, so it was not found and was taken
					// for freed. The save still held it (the next session's census at load +1 s: "FF002790 CREATED ... ref from (save) | dead",
					// 134 u from the player) - as the .ess files of 12/16 showed, a deleted created actor can be written with no deleted flag.
					// So an actor this mod deleted is only forgotten when its form id is something else now; one not in memory stays named.
					if (r && (!b || b->GetFormID() != it->second[0])) {   // the FormID belongs to something else now
						it = g_deletedByUs.erase(it);
						++gone;
						continue;
					}
					if (keep.size() < 1024) {
						keep.push_back({ it->first, it->second[0], it->second[1] });
					}
					++it;
				}
			}
			if (a_intfc->OpenRecord('DELS', 1)) {
				const auto n = static_cast<std::uint32_t>(keep.size());
				a_intfc->WriteRecordData(n);
				for (const auto& k : keep) {
					a_intfc->WriteRecordData(k[0]);
					a_intfc->WriteRecordData(k[1]);
					a_intfc->WriteRecordData(k[2]);
				}
			}
			if (!keep.empty()) {
				std::string ids;
				for (const auto& k : keep) {
					if (ids.size() < 600) ids += std::format(" {:08X}", k[0]);
				}
				logger::info("[Save] {} actor(s) this mod deleted are still objects in the game - named in the co-save ('DELS', removed again if a load "
							 "brings them back); {} no longer there:{}", keep.size(), gone, ids);
			}
		}
		if (a_intfc->OpenRecord('CPYS', 1)) {
			std::set<RE::FormID> ids(_copies.begin(), _copies.end());
			std::size_t pend = 0;
			{
				std::lock_guard lk(g_pendLock);
				for (const auto id : g_pendingDelete) {
					pend += ids.insert(id).second ? 1 : 0;
				}
			}
			const auto n = static_cast<std::uint32_t>(ids.size());
			a_intfc->WriteRecordData(n);
			for (const auto id : ids) {
				a_intfc->WriteRecordData(id);
			}
			if (n) {
				logger::info("[Save] {} copies written to the co-save ({} live, {} waiting for their deferred delete)", n, n - pend, pend);
			}
		}
		// [v49h73] the base of each copy (so a form id found later under another base is never taken for ours) and the copies no split
		// tracks any more that the game had let go (removed when they come back). New records: a build without them skips them
		if (a_intfc->OpenRecord('CPYB', 1)) {
			std::vector<std::pair<RE::FormID, RE::FormID>> v;
			for (const auto id : _copies) {
				if (auto it = _copyBases.find(id); it != _copyBases.end() && it->second != 0) {
					v.emplace_back(id, it->second);
				}
			}
			a_intfc->WriteRecordData(static_cast<std::uint32_t>(v.size()));
			for (const auto& [id, b] : v) {
				a_intfc->WriteRecordData(id);
				a_intfc->WriteRecordData(b);
			}
		}
		if (a_intfc->OpenRecord('NGDH', 1)) {   // [v49h74d] Next-Gen's severed heads and their bodies
			std::vector<std::pair<RE::FormID, RE::FormID>> v;
			{
				std::scoped_lock l(_ngdLock);
				v.assign(_ngdHeadOwner.begin(), _ngdHeadOwner.end());
			}
			a_intfc->WriteRecordData(static_cast<std::uint32_t>(v.size()));
			for (const auto& [h, b] : v) {
				a_intfc->WriteRecordData(h);
				a_intfc->WriteRecordData(b);
			}
		}
		if (a_intfc->OpenRecord('ORPH', 1)) {
			std::vector<std::pair<RE::FormID, RE::FormID>> orph;
			for (const auto& [id, b] : _orphanCopies) {
				if (!_orphanFromDels.contains(id)) {   // [v49h74] those are named in 'DELS'
					orph.emplace_back(id, b);
				}
			}
			a_intfc->WriteRecordData(static_cast<std::uint32_t>(orph.size()));
			for (const auto& [id, b] : orph) {
				a_intfc->WriteRecordData(id);
				a_intfc->WriteRecordData(b);
			}
			if (!orph.empty()) {
				logger::info("[Save] {} copy(s) the game had let go, to be removed when they come back, written to the co-save ('ORPH')", orph.size());
			}
		}
		// [v46e] helper markers still in the world (handles that no longer resolve - deleted, or the FormID reused - are skipped)
		std::vector<RE::FormID> mk;
		{
			std::lock_guard lk(g_mrkLock);
			std::erase_if(g_markers, [&](const RE::ObjectRefHandle& h) {
				auto r = h.get();
				if (!MarkerAlive(r.get())) {
					return true;
				}
				mk.push_back(r->GetFormID());
				return false;
			});
		}
		if (a_intfc->OpenRecord('MRKS', 1)) {
			const auto n = static_cast<std::uint32_t>(mk.size());
			a_intfc->WriteRecordData(n);
			for (const auto id : mk) {
				a_intfc->WriteRecordData(id);
			}
			if (n) {
				logger::info("[Save] {} helper marker(s) still in the world written to the co-save (deleted on the next load)", n);
			}
		}
		// [v49h38] the splits themselves (cut again after the load) and their organs' places
		if (Settings::Get().restoreSplits) {
			std::vector<SavedSplit> out;
			auto okVictim = [](RE::Actor* a) { return a && !a->IsPlayerRef() && a->IsDead() && !a->IsDeleted(); };
			for (auto& a : _active) {
				auto v = a.upper ? a.upper->actor.get() : RE::NiPointer<RE::Actor>{};
				auto cref = a.copy.get();
				auto* cp = cref ? cref->As<RE::Actor>() : nullptr;
				if (a.pdaHeld || !okVictim(v.get()) || !a.lower || !cp || cp->IsDeleted()) {
					continue;
				}
				SavedSplit e;
				e.kind = SavedSplit::kPair;
				e.id = a.id;
				e.victim = v->GetFormID();
				e.copy = cp->GetFormID();
				e.plane = a.upper->plane;
				e.organScenario = a.upper->organScenario;
				e.lowerOwnBody = !a.lower->sources;
				e.bellyKeep = a.bellyFollowKeep;
				e.bellyFloor = a.bellyFollowFloor;
				e.poolSet = a.poolSet;
				e.upPoolSet = a.upPool.set;
				e.poseV = SceneUtil::CapturePose(SceneUtil::Body3D(v.get()));   // [v49h39]
				e.poseC = SceneUtil::CapturePose(cp->Get3D());
				out.push_back(std::move(e));
			}
			for (auto& c : _corpses) {
				auto v = c.upper ? c.upper->actor.get() : RE::NiPointer<RE::Actor>{};
				if (!okVictim(v.get())) {
					continue;
				}
				SavedSplit e;
				e.kind = SavedSplit::kCorpse;
				e.victim = v->GetFormID();
				e.plane = c.upper->plane;
				e.organScenario = c.upper->organScenario;
				e.poseV = SceneUtil::CapturePose(SceneUtil::Body3D(v.get()));   // [v49h39]
				out.push_back(std::move(e));
			}
			if (Settings::Get().restoreStabs) {
				for (auto& st : _stabs) {
					auto v = st.victim.get();
					if (st.state != 1 || !okVictim(v.get())) {
						continue;
					}
					SavedSplit e;
					e.kind = SavedSplit::kStab;
					e.id = st.id;
					e.victim = v->GetFormID();
					e.stabHoriz = st.horiz;
					e.stabWeapon = st.hitWeapon;
					out.push_back(std::move(e));
				}
			}
			// still waiting for their 3D (the cell was not loaded since the last load): written as they came (no copy - their backups stay)
			std::vector<const SavedSplit*> all;
			for (const auto& e : out) all.push_back(&e);
			for (const auto& r : _restores) all.push_back(&r);
			if (a_intfc->OpenRecord('SPLT', 2)) {   // [v49h39] v2: + both ragdoll poses
				a_intfc->WriteRecordData(static_cast<std::uint32_t>(all.size()));
				auto putPose = [&](const std::vector<SceneUtil::PoseBody>& a_pose) {
					a_intfc->WriteRecordData(static_cast<std::uint32_t>(std::min<std::size_t>(a_pose.size(), 256)));
					for (std::size_t i = 0; i < a_pose.size() && i < 256; ++i) {
						const auto& b = a_pose[i];
						const auto n = static_cast<std::uint32_t>(std::min<std::size_t>(b.name.size(), 63));
						a_intfc->WriteRecordData(n);
						a_intfc->WriteRecordData(b.name.data(), n);
						a_intfc->WriteRecordData(b.p);
						a_intfc->WriteRecordData(b.q);
					}
				};
				for (const auto* pe : all) {
					const auto& e = *pe;
					a_intfc->WriteRecordData(static_cast<std::uint8_t>(e.kind));
					a_intfc->WriteRecordData(e.id);
					a_intfc->WriteRecordData(e.victim);
					a_intfc->WriteRecordData(e.copy);
					a_intfc->WriteRecordData(e.plane.fraction);
					a_intfc->WriteRecordData(e.plane.tiltDeg);
					a_intfc->WriteRecordData(e.plane.rollDeg);
					a_intfc->WriteRecordData(e.plane.offset);
					a_intfc->WriteRecordData(static_cast<std::uint8_t>(e.plane.sagittal ? 1 : 0));
					a_intfc->WriteRecordData(e.organScenario);
					a_intfc->WriteRecordData(static_cast<std::uint8_t>(e.lowerOwnBody ? 1 : 0));
					a_intfc->WriteRecordData(e.bellyKeep);
					a_intfc->WriteRecordData(e.bellyFloor);
					a_intfc->WriteRecordData(e.poolSet);
					a_intfc->WriteRecordData(e.upPoolSet);
					a_intfc->WriteRecordData(static_cast<std::uint8_t>(e.stabHoriz ? 1 : 0));
					a_intfc->WriteRecordData(e.stabWeapon);
					putPose(e.poseV);
					putPose(e.poseC);
				}
				if (!all.empty()) {
					int k[3]{};
					std::size_t bodies = 0;
					for (const auto* e : all) {
						++k[e->kind];
						bodies += e->poseV.size() + e->poseC.size();
					}
					logger::info("[Save] {} split(s) written to the co-save to be cut again after a load: {} pair(s), {} corpse(s) without their copy, {} stabbed "
								 "corpse(s) ({} of them still waiting from the last load) | ragdoll poses: {} bodies", all.size(), k[0], k[1], k[2], _restores.size(), bodies);
				}
			}
			if (Settings::Get().restoreOrgans) {
				OrganChains::Get().WriteSave(a_intfc);
			}
		}
		// [v46e] Enhanced Blood Textures: whether this mod set EBT's spasm chances to 0, and EBT's values from before that
		Tester::EbtSaveState(a_intfc);
		PDABridge::OnSave(a_intfc);   // [v49h25] PDA's curator mode value from before this mod set it
	}

	void Splitter::OnLoad(SKSE::SerializationInterface* a_intfc)
	{
		_savedCopies.clear();
		_savedMarkers.clear();
		_saved.clear();
		_savedDeleted.clear();   // [v49h48j]
		_savedCopyBases.clear();   // [v49h73]
		_orphanCopies.clear();
		_copyBases.clear();
		_copyWear.clear();         // [v49h74] lists of the world before the load (form ids of another save) - rebuilt at the restore
		_orphanFromDels.clear();
		{
			std::scoped_lock l(_ngdLock);   // [v49h74d] the save's 'NGDH' takes over
			_ngdHeadOwner.clear();
			_ngdHeadLogged.clear();
		}
		{
			std::lock_guard lk(g_delLock);   // this world's objects are gone; the save's list ('DELS') takes over
			g_deletedByUs.clear();
		}
		OrganChains::Get().ClearCarry();
		Tester::EbtRevertState();
		std::uint32_t type = 0, version = 0, length = 0;
		while (a_intfc->GetNextRecordInfo(type, version, length)) {
			if ((type == 'CPYS' || type == 'MRKS') && version == 1) {
				auto& into = type == 'CPYS' ? _savedCopies : _savedMarkers;
				std::uint32_t n = 0;
				a_intfc->ReadRecordData(n);
				for (std::uint32_t i = 0; i < n && i < 4096; ++i) {
					RE::FormID oldId = 0, newId = 0;
					a_intfc->ReadRecordData(oldId);
					if (a_intfc->ResolveFormID(oldId, newId)) {
						into.insert(newId);
					}
				}
			} else if (type == 'NGDH' && version == 1) {   // [v49h74d]
				std::uint32_t n = 0;
				a_intfc->ReadRecordData(n);
				std::scoped_lock l(_ngdLock);
				for (std::uint32_t i = 0; i < n && i < 4096; ++i) {
					RE::FormID h = 0, b = 0, rh = 0, rb = 0;
					if (a_intfc->ReadRecordData(h) != sizeof(h) || a_intfc->ReadRecordData(b) != sizeof(b)) {
						break;
					}
					if (a_intfc->ResolveFormID(h, rh) && a_intfc->ResolveFormID(b, rb)) {
						_ngdHeadOwner[rh] = rb;
					}
				}
			} else if ((type == 'CPYB' || type == 'ORPH') && version == 1) {   // [v49h73]
				std::uint32_t n = 0;
				a_intfc->ReadRecordData(n);
				for (std::uint32_t i = 0; i < n && i < 4096; ++i) {
					RE::FormID id = 0, b = 0, rid = 0, rb = 0;
					if (a_intfc->ReadRecordData(id) != sizeof(id) || a_intfc->ReadRecordData(b) != sizeof(b)) {
						break;
					}
					if (!a_intfc->ResolveFormID(id, rid) || (rid >> 24) != 0xFF) continue;
					if (!b || !a_intfc->ResolveFormID(b, rb)) rb = 0;
					if (type == 'CPYB') {
						if (rb) _savedCopyBases[rid] = rb;
					} else {
						_orphanCopies[rid] = rb;
					}
				}
			} else if (type == 'DELS' && version == 1) {   // [v49h48j]
				std::uint32_t n = 0;
				a_intfc->ReadRecordData(n);
				for (std::uint32_t i = 0; i < n && i < 8192; ++i) {
					RE::FormID id = 0, b = 0, nb = 0, rid = 0, rb = 0, rnb = 0;
					if (a_intfc->ReadRecordData(id) != sizeof(id) || a_intfc->ReadRecordData(b) != sizeof(b) || a_intfc->ReadRecordData(nb) != sizeof(nb)) {
						break;
					}
					if (!a_intfc->ResolveFormID(id, rid)) continue;
					if (!b || !a_intfc->ResolveFormID(b, rb)) rb = 0;
					if (!nb || !a_intfc->ResolveFormID(nb, rnb)) rnb = 0;
					_savedDeleted.push_back({ rid, rb, rnb });
				}
			} else if (type == 'EBTS') {
				Tester::EbtLoadState(a_intfc, version, length);   // [v46e]
			} else if (type == 'PDAC' || type == 'PDAS') {
				PDABridge::OnLoadRecord(a_intfc, type, version, length);   // [v49h25] / [v49h49]
			} else if (type == 'ORGS') {
				OrganChains::Get().ReadSave(a_intfc, version);   // [v49h38]
			} else if (type == 'SPLT' && (version == 1 || version == 2)) {
				// [v49h38] see OnSave
				std::uint32_t n = 0;
				a_intfc->ReadRecordData(n);
				int lost = 0;
				for (std::uint32_t i = 0; i < n && i < 1024; ++i) {
					SavedSplit e;
					std::uint8_t kind = 0, sag = 0, own = 0, hz = 0;
					RE::FormID v = 0, c = 0, w = 0;
					bool ok = a_intfc->ReadRecordData(kind) == sizeof(kind);
					ok = ok && a_intfc->ReadRecordData(e.id) == sizeof(e.id);
					ok = ok && a_intfc->ReadRecordData(v) == sizeof(v);
					ok = ok && a_intfc->ReadRecordData(c) == sizeof(c);
					ok = ok && a_intfc->ReadRecordData(e.plane.fraction) == sizeof(float);
					ok = ok && a_intfc->ReadRecordData(e.plane.tiltDeg) == sizeof(float);
					ok = ok && a_intfc->ReadRecordData(e.plane.rollDeg) == sizeof(float);
					ok = ok && a_intfc->ReadRecordData(e.plane.offset) == sizeof(float);
					ok = ok && a_intfc->ReadRecordData(sag) == sizeof(sag);
					ok = ok && a_intfc->ReadRecordData(e.organScenario) == sizeof(e.organScenario);
					ok = ok && a_intfc->ReadRecordData(own) == sizeof(own);
					ok = ok && a_intfc->ReadRecordData(e.bellyKeep) == sizeof(float);
					ok = ok && a_intfc->ReadRecordData(e.bellyFloor) == sizeof(float);
					ok = ok && a_intfc->ReadRecordData(e.poolSet) == sizeof(e.poolSet);
					ok = ok && a_intfc->ReadRecordData(e.upPoolSet) == sizeof(e.upPoolSet);
					ok = ok && a_intfc->ReadRecordData(hz) == sizeof(hz);
					ok = ok && a_intfc->ReadRecordData(w) == sizeof(w);
					// [v49h39] v2: both ragdoll poses
					auto getPose = [&](std::vector<SceneUtil::PoseBody>& a_pose) {
						std::uint32_t nb = 0;
						if (!ok || a_intfc->ReadRecordData(nb) != sizeof(nb) || nb > 256) {
							ok = false;
							return;
						}
						for (std::uint32_t b = 0; ok && b < nb; ++b) {
							SceneUtil::PoseBody pb;
							std::uint32_t len = 0;
							if (a_intfc->ReadRecordData(len) != sizeof(len) || len > 63) {
								ok = false;
								break;
							}
							pb.name.resize(len);
							ok = (len == 0 || a_intfc->ReadRecordData(pb.name.data(), len) == len) && a_intfc->ReadRecordData(pb.p) == sizeof(pb.p) &&
							     a_intfc->ReadRecordData(pb.q) == sizeof(pb.q);
							if (ok) a_pose.push_back(std::move(pb));
						}
					};
					if (version >= 2) {
						getPose(e.poseV);
						getPose(e.poseC);
					}
					if (!ok) {
						logger::warn("[Restore] split record cut short after {} of {} entries - the rest skipped", i, n);
						break;
					}
					e.kind = static_cast<SavedSplit::Kind>(std::min<std::uint8_t>(kind, 2));
					e.plane.sagittal = sag != 0;
					e.lowerOwnBody = own != 0;
					e.stabHoriz = hz != 0;
					RE::FormID nv = 0, nc = 0, nw = 0;
					if (!a_intfc->ResolveFormID(v, nv) || (e.kind == SavedSplit::kPair && !a_intfc->ResolveFormID(c, nc))) {
						++lost;
						continue;
					}
					e.victim = nv;
					e.copy = e.kind == SavedSplit::kPair ? nc : 0;
					e.stabWeapon = (w && a_intfc->ResolveFormID(w, nw)) ? nw : 0;
					_saved.push_back(std::move(e));
				}
				_ghostReports = 0;
				logger::info("[Restore] {} split(s) read from the co-save{}", _saved.size(), lost ? std::format(" ({} no longer in the game)", lost) : std::string());
			}
		}
	}

	void Splitter::OnRevert(SKSE::SerializationInterface*)
	{
		_savedCopies.clear();
		_savedMarkers.clear();
		_saved.clear();                      // [v49h38]
		_savedDeleted.clear();               // [v49h48j]
		_savedCopyBases.clear();             // [v49h73]
		_orphanCopies.clear();
		_copyBases.clear();
		_copyWear.clear();                   // [v49h74]
		_orphanFromDels.clear();
		{
			std::scoped_lock l(_ngdLock);   // [v49h74d] the save's 'NGDH' takes over
			_ngdHeadOwner.clear();
			_ngdHeadLogged.clear();
		}
		{
			std::lock_guard lk(g_delLock);
			g_deletedByUs.clear();
		}
		OrganChains::Get().ClearCarry();
		Tester::EbtRevertState();   // [v46e]
		PDABridge::OnRevert();      // [v49h25]
		ModGuards::ForgetDecapitated();   // [v49h49x]
		Geo::ForgetLineage(0);            // [v49h75] the shapes of the last world are gone
	}

	void Splitter::OnPreLoadGame()
	{
		// [v49h14 12/10] crash 02:43:19 (loading a save after the armour tests): hdtSMP64 ActorManager::setSkeletonsActive -> ~Skeleton ->
		// the destructor of a deleted created actor (FF002657, FormID 0, kDeleted) read freed memory - the same stack as 12/04 and 12/06
		// ([v46b], see Geo::ReleaseForLoad). hdtSMP lets a skeleton go only when nothing but itself holds its root. Who still holds the
		// halves before and after this mod lets go is written down here, so the next such crash names the holder.
		auto holds = [this](const char* a_when) {
			std::string rep;
			int n = 0;
			auto note = [&](const char* a_what, RE::TESObjectREFR* a_ref) {
				if (!a_ref) return;
				auto* r3 = a_ref->Get3D();
				rep += std::format(" {} {:08X} ref {} 3D {}{};", a_what, a_ref->GetFormID(), a_ref->QRefCount(), r3 ? std::to_string(r3->_refCount) : std::string("none"),
					a_ref->IsDisabled() ? " disabled" : "");
				++n;
			};
			for (auto& a : _active) {
				if (auto cp = a.copy.get()) note("copy", cp.get());
				if (a.upper)
					if (auto v = a.upper->actor.get()) note("victim", v.get());
			}
			for (auto& j : _jobs) {
				if (auto cp = j->copy.get()) note("job copy", cp.get());
			}
			for (auto& k : _corpses) {
				if (k.upper)
					if (auto v = k.upper->actor.get()) note("corpse", v.get());
			}
			logger::info("[Restore] pre-load holds {} ({} ref(s); the counts include this check's own hold):{}", a_when, n, n ? rep : std::string(" none"));
		};
		holds("before the release");
		LogLife("save load starting (kPreLoadGame)");
		SceneUtil::PinCreatedForLoad();   // [v49h36] crash fix: no created actor of this world may be destroyed after the load
		_leftovers.clear();               // [v49h37] copies waiting for removal belong to this world: the load takes them anyway
		for (auto& r : _restores) {       // [v49h39] prepared but not cut yet: joints back before the world goes
			UndoPrepare(r);
		}
		_restores.clear();                // [v49h38] the next save brings its own
		Geo::ClearDroppedOrgans("save load");   // [v49h30]
		ForgetFollowers();   // [v46d] FormIDs of the next save's actors are re-learned from their hits
		// [v46e] the halves do not survive a load (the victim comes back whole, the copy is deleted): their midline marks would only
		// hold DF / Next-Gen back on whoever has that FormID in the next save
		if (const auto mids = SwingProbe::ClearMidline()) {
			logger::info("[Restore] pre-load: {} midline mark(s) cleared - DF / Next-Gen work on every actor of the next save again", mids);
		}
		{
			std::lock_guard lk(g_mrkLock);   // handles of this world's markers: meaningless after the load
			g_markers.clear();
		}
		{
			std::lock_guard lk(g_pendLock);  // deferred copy deletes are dropped by a load (g_loadGeneration)
			g_pendingDelete.clear();
		}
		ResetCopyList("before load");
		// The game keeps the player's 3D across a load (and NPC 3D can survive a same-cell load).
		// Everything this mod changed on a victim is put back before the save state replaces the world.
		int n = 0;
		// [v49h41] user 12/14 02:52: after a load the lower halves (and the left half of a midline split) showed organs frozen in place.
		// Log 02:35:58: the restored lower cuts made "0 lumps" where the first cut made 6 (BSF_ORG_* nodes were already in the copy's 3D)
		// and the copies' shapes came back carrying our cut (heal: 'CuirassMedium_1' 5699 -> 0 degenerate ...). The copy's 3D survives a
		// same-cell load like the victim's (note above) - with our organ meshes, nodes and cut partitions on it, now orphaned. The copy's
		// cut is taken off before the load exactly like the victim's.
		auto cleanCopy = [](std::unique_ptr<Geo::ActorCut>& a_lower, const char* a_why) {
			if (!a_lower) return;
			auto c = a_lower->actor.get();
			const auto rep = Geo::RestoreForLoad(*a_lower);
			logger::info("[Restore] {} copy {:08X}: {}", a_why, c ? c->GetFormID() : 0u, rep);
			a_lower.reset();
		};
		for (auto& j : _jobs) {
			if (j->upper || !j->victimRagdoll.Empty()) {
				RestoreVictim(j->upper, j->victimRagdoll, "pre-load (job)");
				++n;
			}
			if (auto copy = j->copy.get()) {
				SceneUtil::RestoreRagdoll(j->copyRagdoll, copy->Get3D());
			}
			cleanCopy(j->lower, "pre-load (job)");   // [v46b] no hold past the load; [v49h41] its cut off first
		}
		for (auto& a : _active) {
			const auto vh = a.upper ? a.upper->actor : RE::ActorHandle{};
			// [v49h47] user 12/14 09:48 (save / load test). Same-session loads of fresh splits threw halves by up to 4945 u before the
			// first tick (13:16, 13:36, 13:49, 13:58), loads of the same saves from the main menu did not (13:21: 51-329 u). Logs 13:36 /
			// 13:58 ([Ghost], [Trace], pre-load bodies): the game REUSES the very actor objects of the split (pinned by us: "SAME-OBJECT-
			// AS-LIVE", 18 of 18) with their 3D still in the cell's world, and the restore below had made every body of both actors
			// colliding again ("victim L32x22 | copy L32x22" at pre-load and at the first tick) - the victim's whole lower body lies in
			// the copy's lower half and the copy's whole upper body in the victim's upper half; the farther a pair was found apart at the
			// first tick, the larger its throw (#11 lower 4946 u, #15 upper 2610 u, #34 1562 u at 1428 u apart). So the hidden remnant of
			// each half is parked now (joints stay restored: the v49h39 crash guard), and unparked by the restore right before it severs
			// the ragdoll again.
			std::vector<std::string> hidV, hidC;
			for (auto& e : a.victimRagdoll.entries) {
				if (e.hidden && e.node) hidV.emplace_back(e.node->name.c_str());
			}
			for (auto& e : a.copyRagdoll.entries) {
				if (e.hidden && e.node) hidC.emplace_back(e.node->name.c_str());
			}
			{   // [v49h47] see SceneUtil::ReaddStrayBodies
				auto v = vh.get();
				auto c = a.copy.get();
				auto* cell = v ? v->GetParentCell() : nullptr;
				auto* w = cell ? cell->GetbhkWorld() : nullptr;
				const auto rv = v ? SceneUtil::ReaddStrayBodies(SceneUtil::Body3D(v.get()), w) : std::string();
				const auto rc = c ? SceneUtil::ReaddStrayBodies(c->Get3D(), w) : std::string();
				if (!rv.empty() || !rc.empty()) {
					logger::info("[Restore] pre-load #{}: ragdoll bodies out of the world put back - victim{} | copy{}", a.id, rv.empty() ? " none" : rv, rc.empty() ? " none" : rc);
				}
			}
			{   // [v49h48g] user 12/15 22:25 (F5 / F9 test). Run9 log: upper halves under the floor (-60 .. -290 u) after a load came only
				// in the loads whose live halves had NOT just been saved (the 2nd / 3rd F9 of one quicksave: 22:33:52 14, 22:34:53 11,
				// 22:44:04 8, 22:47:36 6; every first load after its save 0, and the same in runs 1, 2, 5, 7: 0 of ~35 such loads). The
				// first load gets the halves as OnBeforeSave left them (hidden remnant snapped back at the cut); a later one gets them as
				// they drifted since (Keyframe "off its split pose": 10-448 u at those loads), parked there, and the game reuses those
				// objects (SAME-OBJECT-AS-LIVE). Split #120 at 22:47:36: hidden L Foot at z -124 at the first tick, the remnant thrown at
				// 3000-12000 u/s in phase 1, the visible upper half 100 u under the floor after the cut. The same snap OnBeforeSave does
				// is done here, before the joints come back and the remnant is parked.
				auto v = vh.get();
				auto c = a.copy.get();
				auto* ca = c ? c->As<RE::Actor>() : nullptr;
				float mv = 0.0f, mc = 0.0f;
				const int sv = v ? SceneUtil::SnapHiddenToAnchor(a.victimRagdoll, SceneUtil::Body3D(v.get()), mv) : -1;
				const int sc = ca ? SceneUtil::SnapHiddenToAnchor(a.copyRagdoll, ca->Get3D(), mc) : -1;
				logger::info("[Restore] pre-load #{}: hidden remnants back at the cut before the park - victim {} (farthest was {:.1f} u off) | copy {} (farthest was {:.1f} u off)",
					a.id, sv, mv, sc, mc);
			}
			std::string zeroBefore;
			{
				auto v = vh.get();
				auto c = a.copy.get();
				zeroBefore =std::format("victim {} | copy {}", v ? SceneUtil::ZeroMassReport(v->Get3D()) : std::string("-"),
					c ? SceneUtil::ZeroMassReport(c->Get3D()) : std::string("-"));
			}
			RestoreVictim(a.upper, a.victimRagdoll, "pre-load (active)");
			if (auto copy = a.copy.get()) {
				SceneUtil::RestoreRagdoll(a.copyRagdoll, copy->Get3D());  // joints back before the load tears the 3D down
			}
			{
				auto v = vh.get();
				auto c = a.copy.get();
				const auto before = std::format("victim {} | copy {}", v ? SceneUtil::LayerHistogram(v->Get3D()) : std::string("-"),
					c ? SceneUtil::LayerHistogram(c->Get3D()) : std::string("-"));
				const int pv = v ? SceneUtil::ParkForLoad(v.get(), hidV) : 0;
				const std::uint32_t vg = v ? SceneUtil::RagdollGroup(v->Get3D()) : 0;   // [v49h47b] the copy shares the victim's group over the load
				const int pc = c ? SceneUtil::ParkForLoad(c->As<RE::Actor>(), hidC, vg) : 0;
				logger::info("[Restore] pre-load #{}: after the restore {}", a.id, before);
				logger::info("[Restore] pre-load #{}: hidden remnants parked (victim {} / copy {}) - bodies now: victim {:08X} {} | copy {:08X} {}", a.id, pv, pc,
					v ? v->GetFormID() : 0u, v ? SceneUtil::LayerHistogram(v->Get3D()) : std::string("-"), c ? c->GetFormID() : 0u,
					c ? SceneUtil::LayerHistogram(c->Get3D()) : std::string("-"));
				logger::info("[Restore] pre-load #{}: parked heights - victim {} | copy {}", a.id, v ? SceneUtil::ParkReport(v.get()) : std::string("-"),
					c ? SceneUtil::ParkReport(c->As<RE::Actor>()) : std::string("-"));
				logger::info("[Restore] pre-load #{}: bodies with 1/mass 0 - victim {} | copy {} (before the restore: {})", a.id,
					v ? SceneUtil::ZeroMassReport(v->Get3D()) : std::string("-"), c ? SceneUtil::ZeroMassReport(c->Get3D()) : std::string("-"), zeroBefore);
			}
			cleanCopy(a.lower, "pre-load (active)");     // [v49h41] see above
			a.colonRim.reset();
			++n;
		}
		for (auto& c : _corpses) {
			RestoreVictim(c.upper, c.victimRagdoll, "pre-load (corpse)");
			++n;
		}
		// [v49h48l] an upper half waiting for its removal (the 0.4 s after its hands were emptied): put back like any corpse, not removed
		for (auto& r : _corpseRemovals) {
			RestoreVictim(r.upper, r.ragdoll, "pre-load (upper half waiting for its removal)");
			++n;
		}
		_corpseRemovals.clear();
		for (auto& p : _previews) {
			Geo::Restore(*p);
		}
		_previews.clear();
		_corpses.clear();
		// [v45a] stabbed corpses: their originals back before the load (the same as a split victim)
		for (auto& st : _stabs) {
			if (st.cut) {
				const auto rep = Geo::RestoreForLoad(*st.cut);
				logger::info("[Restore] pre-load (stab #{}): {}", st.id, rep);
				++n;
			}
		}
		_stabs.clear();
		if (n) {
			logger::info("[Restore] pre-load: {} victim(s) restored", n);
		}
		// [v46b] crash 20:53:58 (hdtSMP skeleton erase -> destructor of an actor the load had deleted): every hold on the halves' 3D
		// goes now, before the load - the organ ropes / chains / stab guts keep NiPointers to the roots and trunk bones (they were
		// only cleared at kPostLoadGame, after the world they belonged to was gone). See Geo::ReleaseForLoad.
		const auto chains = OrganChains::Get().Count();
		const auto guts = StabGuts::Get().Count();
		OrganSystem::Get().Clear();
		OrganChains::Get().Clear();
		StabGuts::Get().Clear();
		const auto geo = Geo::ReleaseForLoad();
		const int jets = CumJet::ReleaseForLoad();
		logger::info("[Restore] pre-load: released ropes / chains {}, stab guts {}, {}, CumFX ropes {}", chains, guts, geo, jets);
		holds("after the release");
	}

	void Splitter::OnPostLoadGame()
	{
		// [+ 12/01 14:35] a calmed belly is for split halves only: the player (self-split tests) never keeps the governor's key
		if (!Settings::Get().bellyCapAlways) {
			Inflation::ReleaseBelly(RE::PlayerCharacter::GetSingleton());
		}
		Inflation::ResetBellyCap();   // [v43m] SGO4's JSON read again (its Custom.json may have changed), every living actor re-checked
		_corpses.clear();
		_jobs.clear();
		_active.clear();
		SyncCorpseBudget();   // back to the base counts
		_previews.clear();
		_copies.clear();
		_processed.clear();
		_leftovers.clear();   // [v49h37] the previous world's
		_hasWork = false;
		if (!SceneUtil::ParkedActors().empty()) {
			_hasWork = true;   // [v49h47] remnants parked at kPreLoadGame are given back by TickRestores
		}
		OrganSystem::Get().Clear();
		OrganChains::Get().Clear();
		StabGuts::Get().Clear();   // [v45a]
		_stabs.clear();
		// [v46e] helper markers the save kept (saved within their few seconds of life): only created refs of FXEmptyActivator
		if (!_savedMarkers.empty()) {
			int del = 0;
			for (const auto id : _savedMarkers) {
				auto* r = RE::TESForm::LookupByID<RE::TESObjectREFR>(id);
				if (!MarkerAlive(r)) {
					continue;
				}
				r->Disable();
				r->SetDelete(true);
				++del;
			}
			logger::info("[Cleanup] {} of {} helper marker(s) left in the save deleted", del, _savedMarkers.size());
			_savedMarkers.clear();
		}
		// [v49h38] splits the save named: their copies are kept (not leftovers), both halves are cut again once the load has settled
		_restores.clear();
		std::set<RE::FormID> keepCopies;
		if (Settings::Get().restoreSplits) {
			for (auto& e : _saved) {
				if (e.kind == SavedSplit::kPair) {
					auto* c = RE::TESForm::LookupByID<RE::Actor>(e.copy);
					if (auto bi = _savedCopyBases.find(e.copy); bi != _savedCopyBases.end()) {
						e.copyBase = bi->second;   // [v49h73]
					}
					if (!c && (e.copy >> 24) == 0xFF && Settings::Get().waitAbsentVictims) {
						// [v49h73] its cell is not loaded and the game let the created copy go (it comes back with the cell): the pair
						// waits for both halves (TryRestore) - before, the split was forgotten here and both came back whole
						keepCopies.insert(e.copy);
						_copies.insert(e.copy);
						if (e.copyBase) {
							_copyBases[e.copy] = e.copyBase;
						}
						logger::info("[Restore] split #{}: its copy {:08X} is not in memory now (its cell is not loaded) - the pair waits for its cell (victim {:08X})",
							e.id, e.copy, e.victim);
						e.waitPair = true;
						_processed.insert(e.victim);
						_restores.push_back(std::move(e));
						continue;
					}
					if (!c || (e.copy >> 24) != 0xFF || c->IsPlayerRef()) {
						logger::info("[Restore] split #{}: its copy {:08X} is not in the loaded game - victim {:08X} stays whole", e.id, e.copy, e.victim);
						continue;
					}
					if (e.copyBase != 0 && (!c->GetBaseObject() || c->GetBaseObject()->GetFormID() != e.copyBase)) {
						logger::info("[Restore] split #{}: form id {:08X} is another actor now (base {:08X}, the copy's was {:08X}) - left alone, victim {:08X} stays whole",
							e.id, e.copy, c->GetBaseObject() ? c->GetBaseObject()->GetFormID() : 0u, e.copyBase, e.victim);
						continue;
					}
					e.copyBase = StableBase(c);
					_copyBases[e.copy] = e.copyBase;
					keepCopies.insert(e.copy);
					_copies.insert(e.copy);
					if (auto* r3 = c->Get3D()) {
						r3->SetAppCulled(true);   // a whole body must not stand there until it is cut again
					}
					SceneUtil::KeepCreated(c, "copy of a split the save brought back");   // [v49h36] the same rule as every copy
				}
				_processed.insert(e.victim);   // not split / stabbed a second time meanwhile
				_restores.push_back(std::move(e));
			}
			if (!_restores.empty()) {
				_hasWork = true;
				logger::info("[Restore] {} split(s) from the save wait for their halves (loading screen closed, 3D + animation graph + ragdoll built, "
							 "then Restore.fDelay {:.1f} s); organ places waiting: {}", _restores.size(), Settings::Get().restoreDelay, OrganChains::Get().CarryCount());
			}
		} else if (!_saved.empty()) {
			logger::info("[Restore] Restore.bKeepSplits is off: {} split(s) in the save are not cut again (their copies are removed)", _saved.size());
		}
		_saved.clear();
		// [v49h48j] actors this mod deleted that the save brought back (see g_deletedByUs): hidden now, removed once the load has settled
		if (!_savedDeleted.empty()) {
			std::set<RE::FormID> inUse(keepCopies.begin(), keepCopies.end());
			for (const auto& r : _restores) {
				inUse.insert(r.victim);
				inUse.insert(r.copy);
			}
			int back = 0, absent = 0, stillDeleted = 0, other = 0, watched = 0;
			std::string rep;
			for (const auto& d : _savedDeleted) {
				auto* a = (d[0] >> 24) == 0xFF ? RE::TESForm::LookupByID<RE::Actor>(d[0]) : nullptr;
				if (a && a->IsPlayerRef()) {
					++absent;
					continue;
				}
				if (!a || a->IsDeleted()) {
					// [v49h74] not in memory now (its cell is not loaded) or still deleted: named again in the next save, and one the game
					// brings back later with its cell is removed then (the orphan watch, base checked)
					{
						std::lock_guard lk(g_delLock);
						g_deletedByUs[d[0]] = { d[1], d[2] };
					}
					if (!a) {
						++absent;
						// at most 128 of them watched (the rest of the 256 is for copies left by clean-ups); not written to 'ORPH' - 'DELS' names them
						if (d[1] != 0 && (d[1] >> 24) != 0xFF && _orphanCopies.size() < 128 && AddOrphanCopy(d[0], d[1], "", true)) {
							_orphanFromDels.insert(d[0]);
							++watched;
						}
					} else {
						++stillDeleted;
					}
					continue;
				}
				auto* b = a->GetBaseObject();
				auto* npc = a->GetActorBase();
				const bool same = (d[1] && b && b->GetFormID() == d[1]) || (d[2] && npc && npc->GetFormID() == d[2]);
				if (!same || inUse.contains(d[0])) {
					++other;
					continue;
				}
				if (auto* r3 = a->Get3D()) {
					r3->SetAppCulled(true);
				}
				a->SetActivationBlocked(true);   // [v49h74] not looted in the seconds before it goes (its items may be copies)
				// [v49h48k] game 16:40 (save 104): FF002806 came back ALIVE, hostile, targeting the player - hidden but its AI ran and it
				// hit the player 4 s after the load (the player died, the game reloaded on its own). A living one is stopped at once:
				// out of combat, AI off - TickLeftovers keeps it so until it is removed.
				if (!a->IsDead()) {
					a->StopCombat();
					a->EnableAI(false);
				}
				SceneUtil::KeepCreated(a, "actor this mod deleted, brought back by the save");
				_leftovers.push_back({ a->GetFormID(), {} });
				++back;
				if (rep.size() < 800) {
					rep += std::format(" {:08X} '{}' {}{}", a->GetFormID(), a->GetDisplayFullName(), a->IsDead() ? "dead" : "ALIVE", a->IsDisabled() ? " disabled" : "");
				}
			}
			if (back) {
				_hasWork = true;
			}
			logger::info("[Cleanup] co-save 'DELS': {} actor(s) this mod had deleted - {} came back with the save (hidden now, removed once the load has "
						 "settled), {} not in the game ({} watched: removed if their cell brings them back), {} still deleted, {} id now used by something else{}",
				_savedDeleted.size(), back, absent, watched, stillDeleted, other, rep);
			_savedDeleted.clear();
		}
		if (!_copyList) {
			return;
		}
		// copies left in the save (game was saved before their cleanup) are removed now.
		// [16:30] only refs that are certainly ours: created (FF) actors, never the player. The co-save names them; saves from
		// before this version still have them in the form list - those IDs are read once, filtered the same way, and the list
		// is reset. (Before: any ID found there was deleted - logs show FE3C303B / FE3C300E / FE3C3037 "deleted", IDs that a
		// broken list record produced, belonging to another plugin's objects.)
		std::set<RE::FormID> ids(_savedCopies.begin(), _savedCopies.end());
		std::size_t fromList = 0;
		if (_copyList->scriptAddedTempForms) {
			for (const auto id : *_copyList->scriptAddedTempForms) {
				fromList += ids.insert(id).second ? 1 : 0;
			}
		}
		std::vector<RE::TESObjectREFR*> leftovers;
		std::string skipped;
		for (const auto id : ids) {
			if ((id >> 24) != 0xFF) {
				skipped += std::format(" {:08X}(not created)", id);
				continue;
			}
			if (keepCopies.contains(id)) {
				continue;   // [v49h38] a split's lower half: cut again, not removed
			}
			auto* actor = RE::TESForm::LookupByID<RE::Actor>(id);
			if (!actor) {
				// [v49h73] not in memory now (its cell is not loaded): before, forgotten here - and brought back whole by its cell
				// later (user 12/25 09:10). Removed when it shows up
				auto bi = _savedCopyBases.find(id);
				AddOrphanCopy(id, bi != _savedCopyBases.end() ? bi->second : 0u, "a copy the save names, not in memory now");
				continue;
			}
			if (actor->IsPlayerRef()) {
				continue;
			}
			leftovers.push_back(actor);
		}
		ResetCopyList("after load");
		// [v49h37] crash 2026-12-13 16:18:15 (user: loading a save that had split corpses in it): the 9 copies the save brought back
		// were disabled here (16:18:14.538, kPostLoadGame) while the game was still building them on its loading thread - 0.5 s later
		// that thread crashed on one of them (Character FF0026FA, a copy named in this log line, SkyrimSE 68010 -> 98520 ... 52662 ->
		// 19351 call [rdx+0x190], rdx = 0: an object of the actor the disable had already taken down). They are hidden now and
		// removed only once the load has settled (TickLeftovers).
		for (auto* ref : leftovers) {
			if (auto* r3 = ref->Get3D()) {
				r3->SetAppCulled(true);
			}
			SceneUtil::KeepCreated(ref, "copy the save brought back");   // [v49h36] same rule as every copy: never destroyed after a load
			_leftovers.push_back({ ref->GetFormID(), {} });
		}
		if (!_leftovers.empty()) {
			_hasWork = true;
			logger::info("[Cleanup] {} copy(s) the save brought back: hidden now, removed once the load has settled (loading screen closed + 5 s, "
				"the actor's 3D and animation graph built)", _leftovers.size());
		}
		_savedCopies.clear();
		if (!leftovers.empty() || !skipped.empty()) {
			logger::info("removed {} leftover copies from the save ({} named by the old form list){}", leftovers.size(), fromList,
				skipped.empty() ? "" : " | left alone (not ours):" + skipped);
		}
	}

	// [v46d] player / follower exclusion (see Splitter.h)
	namespace
	{
		std::mutex g_followerLock;
		std::unordered_set<RE::FormID> g_followers;   // actors seen as followers while alive (this session, cleared on load)
	}

	bool Splitter::IsFollower(RE::Actor* a_actor)
	{
		if (!a_actor || a_actor->IsPlayerRef()) {
			return false;
		}
		if (a_actor->IsPlayerTeammate()) {
			return true;
		}
		static auto* fac = RE::TESForm::LookupByID<RE::TESFaction>(0x0005C84E);   // Skyrim.esm CurrentFollowerFaction
		if (fac && a_actor->GetFactionRank(fac, false) >= 0) {
			return true;
		}
		std::lock_guard lk(g_followerLock);
		return g_followers.contains(a_actor->GetFormID());
	}

	void Splitter::NoteFollower(RE::Actor* a_actor)
	{
		if (!a_actor || a_actor->IsPlayerRef() || a_actor->IsDead()) {
			return;
		}
		bool f = a_actor->IsPlayerTeammate();
		if (!f) {
			static auto* fac = RE::TESForm::LookupByID<RE::TESFaction>(0x0005C84E);
			f = fac && a_actor->GetFactionRank(fac, false) >= 0;
		}
		std::lock_guard lk(g_followerLock);
		if (f) {
			g_followers.insert(a_actor->GetFormID());
		} else {
			g_followers.erase(a_actor->GetFormID());   // dismissed while alive: no longer a follower
		}
	}

	void Splitter::ForgetFollowers()
	{
		std::lock_guard lk(g_followerLock);
		g_followers.clear();
	}

	const char* Splitter::Excluded(RE::Actor* a_actor, bool a_allowPlayer, bool a_force)
	{
		if (!a_actor) {
			return nullptr;
		}
		const auto& cfg = Settings::Get();
		if (a_actor->IsPlayerRef()) {
			return cfg.excludePlayer && !a_allowPlayer ? "player excluded (General.bExcludePlayer - no patch for death-ending mods such as PDA yet)" : nullptr;
		}
		if (cfg.excludeFollowers && !a_force && IsFollower(a_actor)) {
			return "follower excluded (General.bExcludeFollowers - same compatibility reason as the player; DF / Next-Gen still work)";
		}
		return nullptr;
	}

	void Splitter::Report(const std::string& a_text)
	{
		std::lock_guard lk(_reportLock);
		_lastReport = a_text;
		_lastReportTime = Clock::now();
	}

	// [+ 17:40, user: "I may miss it - check that log after every patch"] every [WhoFades] line also goes to an append-only file
	// that survives game restarts (the main log is rewritten at each start): BodySplitFramework_WhoFades.log next to it.
	// A disabled copy also shows a HUD notice and counts on the F1 log page.
	void Splitter::NoteWhoFades(const std::string& a_line, bool a_disabled)
	{
		{
			std::lock_guard lk(_reportLock);
			_whoFadesLast = a_line.substr(0, 600);
		}
		if (a_disabled) {
			++_whoFadesCount;
			Report("[감시] 하체 사본이 외부에서 꺼졌습니다 - 로그 [WhoFades] 기록됨 (F1 > BodySplit 테스터 > 4. 로그)");
		}
		if (auto dir = logger::log_directory()) {
			std::ofstream f(*dir / "BodySplitFramework_WhoFades.log", std::ios::app);
			if (f) {
				const auto t = std::time(nullptr);
				std::tm tm{};
				localtime_s(&tm, &t);
				char ts[32]{};
				std::strftime(ts, sizeof(ts), "%Y-%m-%d %H:%M:%S", &tm);
				f << '[' << ts << "] " << a_line << '\n';
			}
		}
	}

	// ---------------------------------------------------------------- queue

	bool Splitter::TryQueue(RE::Actor* a_victim, const char* a_reason, bool a_force, const std::string& a_swing, bool a_allowPlayer)
	{
		auto& cfg = Settings::Get();
		if (!_ready || !cfg.enabled || !a_victim) {
			return false;
		}
		const auto id = a_victim->GetFormID();
		const char* name = a_victim->GetDisplayFullName();

		auto reject = [&](const char* a_why) {
			if (cfg.debugLog || a_force) {
				logger::info("skip '{}' ({:08X}): {}", name ? name : "?", id, a_why);
			}
			if (a_force) {
				Report(std::format("분할 안 함: {} ({})", name ? name : "?", a_why));
			}
			return false;
		};

		if (IsCopy(id)) {
			return false;  // never split our own copies
		}
		if (_processed.contains(id)) {
			return reject("already split");
		}
		if (const char* ex = Excluded(a_victim, a_allowPlayer, a_force)) {   // [v46d] player / followers
			return reject(ex);
		}
		if (!SceneUtil::Body3D(a_victim)) {
			return reject("no 3D loaded");
		}
		// [v0.9 11/28] gore-mod limb pieces (DF spawns a copy of the dead NPC showing only the cut limb: same name + space,
		// nothing worn) - corpse hits on such a piece split it as if it had a torso (log 11:37: '라'케란 ', '귀족 ')
		if (std::string why; !Geo::HasTorsoMesh(SceneUtil::Body3D(a_victim), why)) {
			return reject(why.c_str());
		}
		if (std::string why; ShrunkBody(SceneUtil::Body3D(a_victim), why)) {   // [v49h74]
			return reject(why.c_str());
		}
		auto* race = a_victim->GetRace();
		if (!race || !race->HasKeywordString("ActorTypeNPC")) {
			return reject("not a humanoid race");
		}
		if (!a_victim->GetActorBase()) {
			return reject("no base");
		}
		for (const auto& kw : cfg.excludeKeywords) {
			if (a_victim->HasKeywordString(kw)) {
				return reject("excluded keyword");
			}
		}
		if (_jobs.size() >= 4) {
			return reject("too many splits in progress");
		}
		if (cfg.dryRun) {
			logger::info("[DryRun] would split '{}' ({:08X}) reason={}", name ? name : "?", id, a_reason);
			return false;
		}

		// cut plane for this split: INI values + [EXTRA] swing-direction roll + random tilt
		auto plane = PlaneFromSettings();
		if (a_swing.find("left") != std::string::npos) {
			plane.rollDeg += cfg.rollFromSwing;
		} else if (a_swing.find("right") != std::string::npos) {
			plane.rollDeg -= cfg.rollFromSwing;
		}
		if (cfg.tiltJitter > 0.0f) {
			std::uniform_real_distribution<float> j(-cfg.tiltJitter, cfg.tiltJitter);
			plane.tiltDeg += j(_rng);
		}
		// [12/01 13:30] a swollen belly at the cut: the plane goes up past the swelling (measured on this body, see InflatedCutRaise)
		// [12/01 14:29] user: back to the old cut - Cut.bInflatedCutRaise is 0 by default now (InflatedCutRaise returns 0, no log)
		// [12/05 v35a] sagittal split (user 12/04 23:03: "세로로 인체모형도 처럼"): down the midline from the crown - normal (1, 0, 0) in the
		// skeleton bind pose (PlaneNormal: roll 90, tilt 0), through the spine (x = 0). Sagittal.fChance of the splits (1 = all).
		// [12/05 v35b] the blow itself first: a vertical blade path in at the head / neck / chest (SwingProbe, measured at the hit)
		std::string swingInfo;
		bool acrossBlow = false;
		bool bySwing = SwingProbe::TakeSagittal(a_victim->GetFormID(), &swingInfo, &acrossBlow);
		// [v43d] the tester's one-shot plane (ForcePlane) wins over the blow path and Sagittal.fChance for this one split
		int forced = 0;
		if (auto fit = _forcePlane.find(a_victim->GetFormID()); fit != _forcePlane.end()) {
			forced = fit->second;
			_forcePlane.erase(fit);
			logger::info("[Split] {:08X}: tester plane -> {}", a_victim->GetFormID(), forced == 2 ? "MIDLINE (left / right)" : "HORIZONTAL (upper / lower)");
			bySwing = forced == 2;
			acrossBlow = forced == 1;
		}
		if (!swingInfo.empty()) {
			logger::info("[Split] {:08X} blow: {}", a_victim->GetFormID(), swingInfo);
		}
		// [12/05 v35c] user 10:58 "가로 방향이었다면 넥스트 젠을 따라서 머리 메쉬를 정상적으로 나누는 방향": Sagittal.fChance (the tester's
		// "모든 분할") only applies to blows that were NOT measured as horizontal - a horizontal blow always keeps the horizontal cut
		if (!bySwing && acrossBlow && cfg.sagittalChance > 0.0f) {
			logger::info("[Split] {:08X}: the blow went across (horizontal) -> no midline split, the head is left to Next-Gen / DF", a_victim->GetFormID());
		}
		if (bySwing || (forced == 0 && cfg.sagittalChance > 0.0f && !acrossBlow)) {
			std::uniform_real_distribution<float> u01(0.0f, 1.0f);
			if (bySwing || cfg.sagittalChance >= 1.0f || u01(_rng) < cfg.sagittalChance) {
				plane.tiltDeg = 0.0f;
				plane.rollDeg = 90.0f;
				plane.offset = 0.0f;
				plane.sagittal = true;
				SwingProbe::MarkMidline(a_victim->GetFormID());   // [v36d] from now on no DF / Next-Gen cut on it (its head is cut in two)
			}
		}
		std::string raiseInfo;
		const float raise = (plane.sagittal || cfg.flatHalves) ? 0.0f : Geo::InflatedCutRaise(a_victim, plane, raiseInfo);   // [v44b] flat: no raise
		plane.offset += raise;
		// [+ 12/01 14:35] user 14:29: instead, the upper half's belly is calmed (and / or every belly capped). Here only the CAP (both
		// halves): the lower half is drawn from the victim's shapes captured at assemble (Cut.bUseVictimShapes) - game 14:41: calming
		// the victim here flattened the lower half too. The calming follows right after that capture (Stage::kAssemble).
		std::string bellyInfo;
		// [v44b] user 16:39 (flat halves): the victim's belly goes NOW - the lower half is captured from the victim at assemble (~0.5 s, the
		// RaceMenu rebuild is done by then), so both halves are flat before anything is cut (log 16:27: start .662 -> assemble 16.160)
		if (Inflation::HaveMorphs() && (cfg.flatHalves || Inflation::MorphCap() > 0.0f || cfg.bellyNodeScaleCap > 0.0f)) {
			Inflation::GovernBelly(a_victim, cfg.flatHalves ? 0.0f : 1.0f, Inflation::MorphCap(), cfg.bellyNodeScaleCap, &bellyInfo);
			if (cfg.flatHalves) logger::info("[BellyGov] split start: flat halves - victim's belly taken off before the capture: {}", bellyInfo);
		}

		auto job = std::make_unique<Job>();
		job->id = _nextId++;
		job->victim = a_victim->GetHandle();
		job->plane = plane;
		job->t0 = job->tStage = Clock::now();
		_processed.insert(id);
		job->corpse = a_victim->IsDead();
		CaptureHit(*job, a_victim, a_swing);
		if (!raiseInfo.empty()) {
			logger::info("[CutRaise #{}] {}", job->id, raiseInfo);
		}
		if (!bellyInfo.empty()) {
			logger::info("[BellyGov #{}] cap on the victim before the split: {}", job->id, bellyInfo);
		}
		logger::info("[Limbs #{}] before split, victim: {}", job->id, LimbState(a_victim));
		logger::info("[Loose #{}] before split, victim non-ragdoll bodies:{}", job->id, LooseBodies(a_victim));
		logger::info("[Split #{}] start '{}' ({:08X}) reason={} force={} swing='{}' tilt={:.1f} roll={:.1f}{}", job->id, name ? name : "?", id, a_reason,
			a_force, a_swing, plane.tiltDeg, plane.rollDeg, plane.sagittal ? " SAGITTAL (midline: victim = right half, copy = left half)" : "");
		// [diagnostics] is EBT's NPC effect (spasm script zbloodnpc) on this victim at all?
		if (auto* mt = a_victim->AsMagicTarget()) {
			int total = 0;
			std::string ebt;
			if (auto* list = mt->GetActiveEffectList()) {
				for (auto* ae : *list) {
					if (!ae) {
						continue;
					}
					++total;
					auto* base = ae->GetBaseObject();
					auto* file = base ? base->GetFile(0) : nullptr;
					std::string fname = file ? std::string(file->GetFilename()) : std::string("?");
					std::string low = fname;
					std::transform(low.begin(), low.end(), low.begin(), [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
					if (low.find("blood") != std::string::npos) {
						ebt += std::format("'{}' {:08X} [{}]{} ", base->GetFullName(), base->GetFormID(), fname,
							ae->flags.any(RE::ActiveEffect::Flag::kInactive) ? " inactive" : "");
					}
				}
			}
			logger::info("[Split #{}] victim active effects: {} total | blood mods: {}", job->id, total, ebt.empty() ? "NONE" : ebt);
		}
		// [23:50] what fills the victim (FHU pools are Papyrus StorageUtil reads, answered a frame or more later) - read now, while
		// the game is still killing the victim, so the organs of both cut halves already have it
		Inflation::Request(a_victim);
		{   // [v49h29] frame-time window from the cut on (the pool comes Blood.fLowerPoolDelay later, in its own window)
			const bool dbf = Settings::Get().dbfPool && DBFLink::Available();
			FrameProbe::Begin(std::format("split #{} from the cut (pools: {})", job->id, dbf ? "DBF" : "EBT"));
		}
		_jobs.push_back(std::move(job));
		_hasWork = true;
		return true;
	}

	// ---------------------------------------------------------------- worker

	// [v49h54] user 15:05 "키를 누르지 않는한 계속해서 애니메이션이 재생이 안되고 그대로 서있는 상태로 대기중": the 14:34 session's logs
	// (BSF + Papyrus + every SKSE log) all stop at 14:48:1x right after a [Hang] that said the stall was outside this mod's code.
	// To name WHO holds the main thread instead of guessing, the hang report now also writes:
	//  * the main thread's call stack (suspended for a few microseconds, unwound into fixed arrays - no allocation / logging while it
	//    is suspended - then resumed; module+offset resolved afterwards)
	//  * which menus are open (a hidden message box / custom menu waiting for a key shows here) and the pause count
	//  * whether the game window has the keyboard focus (a game that lost focus stops until it gets input)
	// and it repeats every 10 s while the stall lasts, plus one line when the main thread comes back.
	namespace HangDiag
	{
		struct Stack
		{
			std::uint64_t pc[40]{};
			int n{ 0 };
		};

		bool Sample(std::uint32_t a_tid, Stack& a_out)
		{
			if (!a_tid || a_tid == ::GetCurrentThreadId()) {
				return false;
			}
			HANDLE h = ::OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION, FALSE, a_tid);
			if (!h) {
				return false;
			}
			bool ok = false;
			if (::SuspendThread(h) != static_cast<DWORD>(-1)) {
				CONTEXT ctx{};
				ctx.ContextFlags = CONTEXT_CONTROL | CONTEXT_INTEGER;
				if (::GetThreadContext(h, &ctx)) {
					ok = true;
					for (int i = 0; i < 40 && ctx.Rip; ++i) {
						a_out.pc[a_out.n++] = ctx.Rip;
						DWORD64 base = 0;
						auto* fe = ::RtlLookupFunctionEntry(ctx.Rip, &base, nullptr);
						if (!fe) {   // leaf function: the return address is on top of the stack
							if (!ctx.Rsp) {
								break;
							}
							ctx.Rip = *reinterpret_cast<const DWORD64*>(ctx.Rsp);
							ctx.Rsp += 8;
							continue;
						}
						PVOID hd = nullptr;
						DWORD64 est = 0;
						::RtlVirtualUnwind(UNW_FLAG_NHANDLER, base, ctx.Rip, fe, &ctx, &hd, &est, nullptr);
					}
				}
				::ResumeThread(h);
			}
			::CloseHandle(h);
			return ok;
		}

		std::string Describe(const Stack& a_s)
		{
			std::string out;
			for (int i = 0; i < a_s.n; ++i) {
				HMODULE mod = nullptr;
				std::string where;
				if (::GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
						reinterpret_cast<LPCWSTR>(a_s.pc[i]), &mod) && mod) {
					char path[MAX_PATH]{};
					::GetModuleFileNameA(mod, path, MAX_PATH);
					const char* file = std::strrchr(path, '\\');
					where = std::format("{}+{:X}", file ? file + 1 : path, a_s.pc[i] - reinterpret_cast<std::uint64_t>(mod));
				} else {
					where = std::format("{:X}", a_s.pc[i]);
				}
				out += (i ? " < " : "") + where;
			}
			return out.empty() ? "-"s : out;
		}

		std::string Menus()
		{
			auto* ui = RE::UI::GetSingleton();
			if (!ui) {
				return "no UI";
			}
			static constexpr std::array<std::string_view, 22> names{
				"MessageBoxMenu"sv, "Console"sv, "Journal Menu"sv, "TweenMenu"sv, "Loading Menu"sv, "Fader Menu"sv, "Dialogue Menu"sv,
				"InventoryMenu"sv, "ContainerMenu"sv, "MapMenu"sv, "FavoritesMenu"sv, "MagicMenu"sv, "StatsMenu"sv, "Sleep/Wait Menu"sv,
				"Lockpicking Menu"sv, "Book Menu"sv, "Main Menu"sv, "RaceSex Menu"sv, "BarterMenu"sv, "Training Menu"sv,
				"CustomMenu"sv, "Crafting Menu"sv
			};
			std::string open;
			for (const auto n : names) {
				if (ui->IsMenuOpen(n)) {
					open += (open.empty() ? "" : ", ") + std::string(n);
				}
			}
			return std::format("open menus [{}] | menu stack {} | game paused {} (pause count {})",
				open.empty() ? "none of the known ones"s : open, ui->menuStack.size(), ui->GameIsPaused(), ui->numPausesGame);
		}

		bool GameHasFocus()
		{
			HWND fg = ::GetForegroundWindow();
			DWORD pid = 0;
			if (fg) {
				::GetWindowThreadProcessId(fg, &pid);
			}
			return pid == ::GetCurrentProcessId();
		}

		// [v49h68] user 12/23 07:32: freeze 07:11:42 (killed after 53 s+) - the thread that runs this mod's tasks sat in the engine's own wait
		// (SkyrimSE.exe+C349C3, the same place it waits in while the window is in the background) with the window in FRONT, so some other
		// thread never woke it - which one, one stack cannot tell. Once a session, a freeze of 20 s+ with the window in front writes a small
		// dump (every thread's stack and registers, no heap) next to the log. Read only. dbghelp is loaded before any freeze (Prepare).
		using MiniDumpWriteDump_t = BOOL(WINAPI*)(HANDLE, DWORD, HANDLE, int, void*, void*, void*);
		MiniDumpWriteDump_t g_writeDump = nullptr;

		void PrepareDump()
		{
			static bool done = false;
			if (done) {
				return;
			}
			done = true;
			if (HMODULE m = ::LoadLibraryW(L"dbghelp.dll")) {
				g_writeDump = reinterpret_cast<MiniDumpWriteDump_t>(::GetProcAddress(m, "MiniDumpWriteDump"));
			}
		}

		std::string WriteDump()
		{
			if (!g_writeDump) {
				return "dbghelp.dll / MiniDumpWriteDump not available";
			}
			auto dir = logger::log_directory();
			if (!dir) {
				return "no log folder";
			}
			std::time_t t = std::time(nullptr);
			std::tm tm{};
			localtime_s(&tm, &t);
			const auto path = *dir / std::format("BodySplitFramework_Hang_{:02}{:02}{:02}.dmp", tm.tm_hour, tm.tm_min, tm.tm_sec);
			HANDLE f = ::CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
			if (f == INVALID_HANDLE_VALUE) {
				return std::format("could not create {}", path.string());
			}
			// MiniDumpNormal (every thread's stack + registers) | MiniDumpWithUnloadedModules 0x20 | MiniDumpWithThreadInfo 0x1000
			const BOOL ok = g_writeDump(::GetCurrentProcess(), ::GetCurrentProcessId(), f, 0x20 | 0x1000, nullptr, nullptr, nullptr);
			LARGE_INTEGER sz{};
			::GetFileSizeEx(f, &sz);
			::CloseHandle(f);
			return ok ? std::format("written {} ({:.1f} MB)", path.string(), sz.QuadPart / 1048576.0) : std::format("FAILED (error {}) {}", ::GetLastError(), path.string());
		}
	}

	void Splitter::StartWorker()
	{
		if (_workerStarted.exchange(true)) {
			return;
		}
		// One tick per ~frame. The tick itself always runs on the main thread through the SKSE task queue.
		std::thread([this]() {
			int stumpN = 0;
			for (;;) {
				std::this_thread::sleep_for(16ms);
				// [11/30 21:05] stump blood scan every ~0.5 s, whether or not a split is running
				if (++stumpN >= 30) {
					stumpN = 0;
					if (Settings::Get().stumpBlood && !_stumpPending.exchange(true)) {
						SKSE::GetTaskInterface()->AddTask([this]() {
							ScanStumps();
							_stumpPending = false;
						});
					}
				}
				// [12/05 v35b] blade paths of attacking actors (SwingProbe) - one cheap main-thread pass per ~16 ms
				if (Settings::Get().enabled && Settings::Get().sagittalBySwing && !_swingPending.exchange(true)) {
					SKSE::GetTaskInterface()->AddTask([this]() {
						SwingProbe::Sample();
						_swingPending = false;
					});
				}
				// [12/05 v36b] hang watch: the mod's own main-thread tasks (swing sample ~16 ms, Tick) stopped running for 3 s
				{
					if (Settings::Get().hangDump) {
						HangDiag::PrepareDump();   // [v49h68] dbghelp loaded now, never during a freeze
					}
					static std::int64_t reported = 0;
					static std::int64_t lastReportMs = 0;   // [v49h54] repeat every 10 s while it lasts
					static std::int64_t hungFrom = 0;
					static int focusWas = -1;
					const auto beat = HangWatch::g_beatMs.load();
					const auto now = HangWatch::NowMs();
					const auto paused = RE::UI::GetSingleton() && RE::UI::GetSingleton()->GameIsPaused();
					// [v49h54] keyboard focus changes of the game window (a game without focus waits for input)
					if (Settings::Get().hangStack) {
						const int focus = HangDiag::GameHasFocus() ? 1 : 0;
						if (focus != focusWas) {
							if (focusWas != -1) {
								logger::info("[Focus] the game window {} the keyboard focus", focus ? "got" : "LOST");
							}
							focusWas = focus;
						}
					}
					if (hungFrom && beat != reported) {
						logger::warn("[Hang] over: the main thread ran this mod's tasks again after {:.1f} s", (beat - hungFrom) / 1000.0);
						hungFrom = 0;
						reported = 0;
						spdlog::default_logger()->flush();
					}
					const bool first = beat != reported;
					if (beat > 0 && now - beat > 3000 && !paused && (first || now - lastReportMs >= 10000)) {
						reported = beat;
						lastReportMs = now;
						if (first) {
							hungFrom = beat;
						}
						const bool inside = HangWatch::g_inside.load();
						logger::warn("[Hang] the main thread has run none of this mod's tasks for {:.1f} s (not paused) | last BSF step: '{}', entered {:.1f} s ago, {}",
							(now - beat) / 1000.0, HangWatch::g_mark.load(), (now - HangWatch::g_markMs.load()) / 1000.0,
							inside ? "STILL INSIDE IT (the freeze is in this mod's code or in what it called)" : "already left it (the freeze is outside this mod's code)");
						if (Settings::Get().hangStack) {
							// two samples 150 ms apart: the same top frames twice = it waits there, different = it is busy in a loop
							for (int k = 0; k < 2; ++k) {
								HangDiag::Stack st;
								if (HangDiag::Sample(HangWatch::g_mainTid.load(), st)) {
									logger::warn("[Hang]   main thread stack #{}: {}", k + 1, HangDiag::Describe(st));
								} else {
									logger::warn("[Hang]   main thread stack #{}: could not be read (thread id {})", k + 1, HangWatch::g_mainTid.load());
								}
								if (k == 0) {
									std::this_thread::sleep_for(150ms);
								}
							}
							logger::warn("[Hang]   {} | game window focus {}", HangDiag::Menus(), HangDiag::GameHasFocus() ? "yes" : "NO");
						}
						// [v49h68] once a session: 20 s+ with the game window in front (a window in the background waits on purpose)
						static bool dumped = false;
						if (Settings::Get().hangDump && !dumped && now - beat >= 20000 && HangDiag::GameHasFocus()) {
							dumped = true;
							logger::warn("[Hang]   writing a stack dump of every thread (once a session, read only) ...");
							spdlog::default_logger()->flush();
							logger::warn("[Hang]   stack dump: {}", HangDiag::WriteDump());
						}
						spdlog::default_logger()->flush();
					}
				}
				if (!_hasWork.load() && !Tester::BattleLive()) {
					// [v49h29] frame-time recorder: the frames before a split are sampled too (one tiny task per ~16 ms)
					if (Settings::Get().frameProbe && !_frameSamplePending.exchange(true)) {
						SKSE::GetTaskInterface()->AddTask([this]() {
							FrameProbe::Sample();
							_frameSamplePending = false;
						});
					}
					continue;  // idle: no cost (the worker never touches the job containers itself); [v34f] a tester battle ticks too (its [Fps] line is the baseline)
				}
				if (!_tickPending.exchange(true)) {
					SKSE::GetTaskInterface()->AddTask([this]() {
						Tick();
						_tickPending = false;
					});
				}
			}
		}).detach();
	}

	// [11/30 21:05] user 21:01: the skin blood band "on the other parts too" - Dismembering Framework's limb stumps (forearm /
	// calf) and the decapitation neck stump, on every actor in the high process and on both halves of our splits. Living actors
	// are passed over unless a limb bone is collapsed (DF cuts a limb by local scale -0.01), so an idle scan is a few name
	// lookups per actor; the band itself is built once per stump (Geo::SyncStumpBlood) and only kept culled with it after.
	void Splitter::ScanStumps()
	{
		if (!Settings::Get().stumpBlood) {
			return;
		}
		static const RE::BSFixedString kLimbs[] = { "NPC L Forearm [LLar]", "NPC R Forearm [RLar]", "NPC L Calf [LClf]", "NPC R Calf [RClf]" };
		std::vector<std::pair<RE::NiPointer<RE::Actor>, bool>> list;  // actor, always look (our split halves)
		for (auto& a : _active) {
			if (a.upper) {
				if (auto v = a.upper->actor.get()) {
					list.emplace_back(v, true);
				}
			}
			if (auto c = a.copy.get()) {
				if (auto* ca = c->As<RE::Actor>()) {
					list.emplace_back(RE::NiPointer<RE::Actor>(ca), true);
				}
			}
		}
		if (auto* pl = RE::ProcessLists::GetSingleton()) {
			for (auto& h : pl->highActorHandles) {
				if (auto a = h.get()) {
					list.emplace_back(a, false);
				}
			}
		}
		std::unordered_set<RE::FormID> done;
		for (auto& [ap, always] : list) {
			auto* a = ap.get();
			if (!a || a->IsPlayerRef() || !done.insert(a->GetFormID()).second) {
				continue;
			}
			auto* root = SceneUtil::Body3D(a);
			if (!root) {
				continue;
			}
			bool look = always || a->IsDead();
			for (std::size_t i = 0; !look && i < std::size(kLimbs); ++i) {
				if (auto* o = root->GetObjectByName(kLimbs[i]); o && o->local.scale < 0.5f) {
					look = true;
				}
			}
			if (!look) {
				continue;
			}
			auto& seen = _stumpSeen[a->GetFormID()];
			if (seen.root != root) {
				seen.root = root;
				seen.skip.clear();
			}
			std::vector<std::string> log;
			const auto t0 = std::chrono::steady_clock::now();
			const int made = Geo::SyncStumpBlood(root, seen.skip, log);
			const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
			for (auto& l : log) {
				if (_stumpLogs < 120) {
					++_stumpLogs;
					logger::info("[Stump] {:08X} '{}'{}: {}{}", a->GetFormID(), a->GetDisplayFullName(), always ? " (split half)" : "", l,
						made > 0 ? std::format(" ({:.1f} ms for {} band(s))", ms, made) : "");
				}
			}
		}
		if (_stumpSeen.size() > 512) {
			_stumpSeen.clear();
		}
	}

	// [11/30 23:30] user 23:28: the halves must follow the belly of FILL HER UP / Soul Gem Oven right away, and the colon's fill
	// spills from the lower half's cut through FluidSuite with GFO's values. See Inflation.h for what was read from those mods.
	bool Splitter::PlaceColonSpout(Active& a_active, RE::Actor* a_copy, std::string& a_info)
	{
		static const RE::BSFixedString kSpout{ "BSF_ColonSpout" };
		auto* root = a_copy ? a_copy->Get3D(false) : nullptr;
		if (!root) {
			a_info = "copy has no 3D";
			return false;
		}
		if (root->GetObjectByName(kSpout)) {
			return true;
		}
		RE::NiPoint3 co, cn;
		if (!a_active.poolHasCut || !Geo::WorldCut(root, a_active.poolPlane, co, cn)) {
			a_info = "cut plane of the copy not found";
			return false;
		}
		const auto pelvis = SceneUtil::NodeWorldPos(root, "NPC Pelvis [Pelv]");
		if (co.GetDistance(pelvis) > 45.0f) {
			a_info = std::format("cut {:.0f}u from the copy's pelvis - not trusted", co.GetDistance(pelvis));
			return false;
		}
		// out of the open end = away from the pelvis (the plane's own sign is not trusted on the copy, as for the pool)
		if (cn * (co - pelvis) < 0.0f) {
			cn = cn * -1.0f;
		}
		const float ln = cn.Length();
		if (ln < 1e-4f) {
			a_info = "cut normal degenerate";
			return false;
		}
		cn = cn / ln;
		auto* parentObj = root->GetObjectByName("NPC Spine [Spn0]");
		if (!parentObj) {
			parentObj = root->GetObjectByName("NPC Pelvis [Pelv]");
		}
		auto* parent = parentObj ? parentObj->AsNode() : nullptr;
		auto* node = parent ? RE::NiNode::Create(0) : nullptr;
		if (!node) {
			a_info = "no trunk bone on the copy";
			return false;
		}
		// FluidSuite's named-node API shoots along the node's local +Y: rotation column 1 = the cut's outward normal
		RE::NiPoint3 helper = std::abs(cn.z) < 0.9f ? RE::NiPoint3{ 0.0f, 0.0f, 1.0f } : RE::NiPoint3{ 1.0f, 0.0f, 0.0f };
		RE::NiPoint3 x = helper.Cross(cn);
		x = x / std::max(1e-6f, x.Length());
		const RE::NiPoint3 z = x.Cross(cn);
		RE::NiTransform T;
		T.translate = co + cn * std::clamp(Settings::Get().colonSpoutOut, 0.0f, 30.0f);
		for (int r = 0; r < 3; ++r) {
			T.rotate.entry[r][0] = r == 0 ? x.x : r == 1 ? x.y : x.z;
			T.rotate.entry[r][1] = r == 0 ? cn.x : r == 1 ? cn.y : cn.z;
			T.rotate.entry[r][2] = r == 0 ? z.x : r == 1 ? z.y : z.z;
		}
		T.scale = parent->world.scale;
		node->name = kSpout;
		node->local = parent->world.Invert() * T;
		parent->AttachChild(node, true);
		node->world = parent->world * node->local;
		a_info = std::format("spout on '{}' at the cut centre ({:.0f},{:.0f},{:.0f}), out ({:.2f},{:.2f},{:.2f})", parent->name.c_str(), co.x, co.y, co.z, cn.x, cn.y, cn.z);
		return true;
	}

	// [00:25] FluidSuite's named-node API with GFO's node values (Speed 0.01, Duration 0.5, Strands 1) gave ~20 particles at the cut
	// (FluidSuite log "GFO fair budget ... live 20"); its opening API runs GFO's whole plan (1000 particles on the copy's own anus).
	// So the anal opening is moved onto the cut: FluidSuite's FindOpening takes the 4 rim bones' mean as centre and Deep1 - centre as
	// inward (FluidSuiteCup_Dev Anatomy.cpp FindOpening / FluidManager.cpp OpeningOutlet), nozzle = centre + outward x 0.6 x scale.
	bool Splitter::UpdateColonRim(Active& a_active, RE::Actor* a_copy, bool a_create)
	{
		static const std::array<RE::BSFixedString, 5> kNames{ "NPC LB Anus2", "NPC RB Anus2", "NPC RT Anus2", "NPC LT Anus2", "NPC Anus Deep1" };
		// spout space: +Y = out of the cut, the rim in X/Z around the spout, Deep1 inside the body
		static const std::array<RE::NiPoint3, 5> kPos{ RE::NiPoint3{ 1.5f, 0.0f, 0.0f }, RE::NiPoint3{ -1.5f, 0.0f, 0.0f }, RE::NiPoint3{ 0.0f, 0.0f, 1.5f },
			RE::NiPoint3{ 0.0f, 0.0f, -1.5f }, RE::NiPoint3{ 0.0f, -3.0f, 0.0f } };
		auto* root = a_copy ? a_copy->Get3D(false) : nullptr;
		auto* rootNode = root ? root->AsNode() : nullptr;
		// [00:45] the copy's own bones are no longer renamed (the 00:40 test: renaming did not take them out of the name lookup -
		// "80 renamed", the lookup still answered the real anus). Instead our rim is the root's FIRST child: NiNode::GetObjectByName
		// walks the children in array order, so FluidSuite meets our 5 nodes before the skeleton's. Only the order of the root's
		// children changes (two slots swapped while the rim is up, swapped back after); no bone is touched.
		const auto findSlot = [&](RE::NiAVObject* a_obj) -> int {
			if (!rootNode) {
				return -1;
			}
			auto& ch = rootNode->GetChildren();
			for (std::uint16_t i = 0; i < ch.capacity(); ++i) {
				if (ch[i].get() == a_obj) {
					return static_cast<int>(i);
				}
			}
			return -1;
		};
		if (!a_create) {
			if (a_active.colonRim) {
				auto* box = a_active.colonRim.get();
				if (rootNode && box->parent == rootNode) {
					const int at = findSlot(box);
					auto& ch = rootNode->GetChildren();
					if (at == 0 && a_active.colonRimSlot > 0 && a_active.colonRimSlot < static_cast<int>(ch.capacity())) {
						std::swap(ch[0], ch[static_cast<std::uint16_t>(a_active.colonRimSlot)]);   // the first child back in place
					}
					rootNode->DetachChild(box);
				} else if (auto* p = box->parent) {
					p->DetachChild(box);
				}
				a_active.colonRim.reset();
				a_active.colonRimSlot = -1;
				logger::info("[Colon #{}] GFO rim at the cut removed (root's children back in order)", a_active.id);
			}
			return true;
		}
		auto* spoutObj = root ? root->GetObjectByName("BSF_ColonSpout") : nullptr;
		if (!spoutObj || !rootNode) {
			return false;
		}
		if (a_active.colonRim) {
			// follow the cut: the rim hangs from the root, so its local is set from the spout every tick
			auto* box = a_active.colonRim.get();
			box->local = root->world.Invert() * spoutObj->world;
			box->world = spoutObj->world;
			if (auto* bn = box->AsNode()) {
				for (auto& c : bn->GetChildren()) {
					if (c) {
						c->world = box->world * c->local;
					}
				}
			}
			return true;
		}
		auto* box = RE::NiNode::Create(5);
		if (!box) {
			return false;
		}
		box->name = "BSF_GfoCut";
		box->local = root->world.Invert() * spoutObj->world;
		rootNode->AttachChild(box, false);
		const int slot = findSlot(box);
		if (slot < 0) {
			rootNode->DetachChild(box);
			return false;
		}
		if (slot > 0) {
			auto& ch = rootNode->GetChildren();
			std::swap(ch[0], ch[static_cast<std::uint16_t>(slot)]);
		}
		a_active.colonRimSlot = slot;
		box->world = spoutObj->world;
		for (std::size_t i = 0; i < kNames.size(); ++i) {
			if (auto* c = RE::NiNode::Create(0)) {
				c->name = kNames[i];
				c->local.translate = kPos[i];
				box->AttachChild(c, true);
				c->world = box->world * c->local;
			}
		}
		a_active.colonRim.reset(box);
		const auto w = box->world.translate;
		// what FluidSuite's name lookup now finds (must be ours, at the cut), and how many nodes of each name the copy has
		std::array<int, 5> count{};
		std::function<void(RE::NiAVObject*)> walk = [&](RE::NiAVObject* a_o) {
			for (std::size_t i = 0; i < kNames.size(); ++i) {
				if (a_o->name == kNames[i]) {
					++count[i];
				}
			}
			if (auto* nn = a_o->AsNode()) {
				for (auto& c : nn->GetChildren()) {
					if (c) {
						walk(c.get());
					}
				}
			}
		};
		walk(root);
		std::string seen;
		for (std::size_t i = 0; i < kNames.size(); ++i) {
			auto* o = root->GetObjectByName(kNames[i]);
			const auto p = o ? o->world.translate : RE::NiPoint3{};
			seen += std::format(" | {} x{}: {} {:.1f}u from the spout", kNames[i].c_str(), count[i], !o ? "MISSING" : o->parent == box ? "ours" : "NOT OURS",
				o ? p.GetDistance(w) : -1.0f);
		}
		logger::info("[Colon #{}] GFO anal rim put on the cut at ({:.0f},{:.0f},{:.0f}), root child slot {} -> 0{}", a_active.id, w.x, w.y, w.z, slot, seen);
		return true;
	}

	void Splitter::TickInflation(Active& a_active)
	{
		auto& cfg = Settings::Get();
		const auto now = Clock::now();
		auto victim = a_active.upper ? a_active.upper->actor.get() : RE::NiPointer<RE::Actor>();
		auto cref = a_active.copy.get();
		auto* copy = cref ? cref->As<RE::Actor>() : nullptr;
		if (!victim || !copy) {
			return;
		}
		// 1) the copy follows every change of the victim's belly (FHU leaking / SGO4 growing): compared every 0.5 s, mirrored at most
		// once a second (each mirror makes RaceMenu rebuild the copy's body; the cut watch then re-cuts it - log "[Cut] re-apply")
		// [12/05 v43] midsagittal split: each half keeps its half of the whole belly - no upper-half calm, no lower-half fall with an
		// opened uterus (there is none), no colon pour (user 17:46: the swelling only, no contents shown)
		const bool sagKeep = a_active.upper && a_active.upper->plane.sagittal && cfg.sagBellyFollow && !cfg.flatHalves;
		// [+ v43r] user 12:40: an actor Soul Gem Oven carries gems in (SGO4 IF: pregnant %, or belly % above its inflation %) drops the game's own Soul Gem
		// Fragments (Skyrim.esm MISC 00067181-00067185, SoulGemPiece001-005) out of the cut, horizontal and sagittal - the more grown
		// the gems, the more fragments: ceil(gem % x 6), the top stage 6. Placed a moment after the split (the halves have parted)
		// just above the cut's centre (horizontal: the lower half's Spine1 = the cut; sagittal: between the halves' Spine0 = the womb)
		// and left to the game's own physics (they fall and lie like any dropped item; nothing of ours holds them).
		if (cfg.sgoGemDrop && a_active.gemState == 0) {
			if (a_active.gemAt == Clock::time_point{}) {
				a_active.gemAt = now + std::chrono::milliseconds(static_cast<int>(std::clamp(cfg.sgoGemDropDelay, 0.0f, 5.0f) * 1000.0f));
			} else if (now >= a_active.gemAt) {
				a_active.gemState = 1;
				const auto f = Inflation::Get(victim->GetFormID());
				const bool sag = a_active.upper && a_active.upper->plane.sagittal;
				// [v43r] test 12:49: the tester's SGO fill read 'SGO4 belly 100% (pregnant 0%, inflated 0%)' - SGO4 IF's belly is
				// min(1, inflation + gem percent) (dse_sgo_QuestBody_Main ActorUpdateGems), its pregnant faction was not set. The gems'
				// share = the larger of the pregnant % and (belly % - inflated %).
				const float gemPct = f.sgo ? std::max(f.sgoPreg, std::clamp(f.sgoBelly - f.sgoInfl, 0.0f, 1.0f)) : 0.0f;
				if (gemPct <= 0.0005f) {
					logger::info("[SoulGem #{}] no fragments: {}", a_active.id, f.sgo ? std::format("Soul Gem Oven reads pregnant {:.0f}%, belly {:.0f}%, inflated {:.0f}%", f.sgoPreg * 100.0f, f.sgoBelly * 100.0f, f.sgoInfl * 100.0f) : "no Soul Gem Oven read for this actor");
				} else {
					const int n = std::clamp(static_cast<int>(std::ceil(gemPct * 6.0f - 1e-3f)), 1, 6);
					auto at = [](RE::Actor* a, const char* b) -> std::optional<RE::NiPoint3> {
						auto* r = a ? a->Get3D() : nullptr;
						auto* o = r ? r->GetObjectByName(b) : nullptr;
						if (!o) return std::nullopt;
						return o->world.translate;
					};
					std::optional<RE::NiPoint3> c;
					if (sag) {
						const auto v0 = at(victim.get(), "NPC Spine [Spn0]"), c0 = at(copy, "NPC Spine [Spn0]");
						if (v0 && c0) c = (*v0 + *c0) * 0.5f;
					} else {
						c = at(copy, "NPC Spine1 [Spn1]");
					}
					static std::mt19937 rng{ std::random_device{}() };
					std::uniform_real_distribution<float> off(-3.0f, 3.0f);
					std::uniform_int_distribution<int> kind(0, 4);
					int placed = 0;
					for (int i = 0; c && i < n; ++i) {
						auto* base = RE::TESForm::LookupByID<RE::TESObjectMISC>(0x00067181 + kind(rng));
						if (!base) continue;
						auto ref = victim->PlaceObjectAtMe(base, false);
						if (!ref) continue;
						ref->SetPosition(RE::NiPoint3{ c->x + off(rng), c->y + off(rng), c->z + 4.0f + 1.5f * static_cast<float>(i) });
						++placed;
					}
					logger::info("[SoulGem #{}] Soul Gem Oven gems {:.0f}% (pregnant {:.0f}%, belly {:.0f}%, inflated {:.0f}%) -> stage {} -> {} of {} Soul Gem Fragment(s) dropped at the {} cut{}",
						a_active.id, gemPct * 100.0f, f.sgoPreg * 100.0f, f.sgoBelly * 100.0f, f.sgoInfl * 100.0f, n, placed, n, sag ? "sagittal" : "horizontal",
						c ? std::format(" ({:.0f},{:.0f},{:.0f})", c->x, c->y, c->z) : " - cut centre not found");
				}
			}
		}
		// [v44b] user 16:39 (flat halves): the uterus is not grown / opened any more, so nothing pours over its rim - the vaginal fill (FILL
		// HER UP's white fluid; Soul Gem Oven alone leaves no white, user 00:56) marks the uterus site's run once, fContentsDelay after the
		// split, and TickFluidFloor lays the white floor texture under the copy's vaginal opening. The 3D CumFX gush from the openings is
		// started by the cut itself (StartOpeningJets, both cut kinds).
		if (cfg.flatHalves && a_active.contentsState == 0) {
			if (a_active.contentsAt == Clock::time_point{}) {
				a_active.contentsAt = now + std::chrono::milliseconds(static_cast<int>(std::clamp(cfg.contentsDelay, 0.0f, 10.0f) * 1000.0f));
			} else if (now >= a_active.contentsAt) {
				const auto f = Inflation::Get(copy->GetFormID());
				if (!(f.fhu && f.fhuReads < 3 && now < a_active.contentsAt + 3s)) {   // FHU's StorageUtil answers may still be on their way
					a_active.contentsState = 1;
					const float vf = f.fhu ? f.vag / std::max(0.01f, f.poolV) : 0.0f;
					if (f.fhu && f.vag > 0.05f && cfg.fluidFloorDecal && !cfg.fluidParticles) {
						Inflation::PlayV31b(copy->GetHandle(), 3, std::string(), cfg.uterusV31bAmount, -1.0f,
							std::format("[Contents #{}] vaginal fill {:.2f} ({:.0f}% of the pool) - white floor texture under the vagina", a_active.id, f.vag, vf * 100.0f));
					} else {
						logger::info("[Contents #{}] no vaginal floor texture: {}", a_active.id, Inflation::Describe(f));
					}
				}
			}
		}
		if (cfg.mirrorBodyMorphs && now >= a_active.nextMorphSync) {
			a_active.nextMorphSync = now + std::chrono::milliseconds(static_cast<int>(std::clamp(cfg.morphSyncInterval, 0.1f, 10.0f) * 1000.0f));
			// [+ 12/01 14:35] belly governor: FHU / SGO4 keep changing the victim's belly - the upper half's share follows them
			const bool capOn = Inflation::MorphCap() > 0.0f || cfg.bellyNodeScaleCap > 0.0f;   // [v43m] iBellyCapMode
			const bool calm = (cfg.upperBellyCalm || cfg.flatHalves) && !sagKeep;
			if (Inflation::HaveMorphs() && (calm || capOn)) {
				std::string gi;
				if (Inflation::GovernBelly(victim.get(), calm ? (cfg.flatHalves ? 0.0f : cfg.upperBellyKeep) : 1.0f, Inflation::MorphCap(), cfg.bellyNodeScaleCap, &gi) > 0 &&
					a_active.bellyGovLogs < 10) {
					++a_active.bellyGovLogs;
					logger::info("[BellyGov #{}] upper half: {}", a_active.id, gi);
				}
			}
			const auto sv = Inflation::Signature(victim.get());
			const auto sc = Inflation::Signature(copy);
			if ((sv != a_active.morphSigV || sc != a_active.morphSigC) &&
				now - a_active.lastMorphMirror >= std::chrono::milliseconds(static_cast<int>(std::clamp(cfg.morphMinGap, 0.0f, 30.0f) * 1000.0f))) {
				std::string info;
				const int n = Inflation::MirrorMorphs(victim.get(), copy, &info);
				if ((capOn || cfg.flatHalves) && Inflation::HaveMorphs()) {
					std::string gi;
					if (Inflation::GovernBelly(copy, cfg.flatHalves ? 0.0f : a_active.bellyFollowKeep, Inflation::MorphCap(), cfg.bellyNodeScaleCap, &gi) > 0 && a_active.bellyGovLogs < 10) {
						++a_active.bellyGovLogs;
						logger::info("[BellyGov #{}] lower half (cap): {}", a_active.id, gi);
					}
				}
				a_active.lastMorphMirror = now;
				a_active.morphSigV = sv;
				a_active.morphSigC = Inflation::Signature(copy);
				if (n > 0 && a_active.morphMirrors < 20) {
					++a_active.morphMirrors;
					logger::info("[Inflation #{}] victim's body changed -> copy: {} (PregnancyBelly total victim {:.3f} / copy {:.3f})", a_active.id, info,
						Inflation::MorphTotal(victim.get(), "PregnancyBelly"), Inflation::MorphTotal(copy, "PregnancyBelly"));
				}
			}
			// [12/01 23:20] user 23:07 idea 1: the lower half's belly falls with the opened uterus' contraction. Anatomy: right after the
			// birth the uterus contracts hard (~1 kg, fundus between the symphysis and the navel) while the stretched abdominal wall stays
			// lax ("still looks pregnant", rectus diastasis in most women) - the wall sinks in, it does not spring back. Share of the belly
			// kept = 1 - f * (1 - s) / (1 - sMin), s = the smallest size the uterus reached; f = fBellyFollowUterus. Calibrated on game 22:26
			// (lower cut ring 11.5 u with the full belly, 7.0 u on the calmed upper half = no belly, uterus 10.8 u -> x0.57 = 6.2 u):
			// f 0.65 leaves ~1.6 u round the uterus instead of ~4.6 u. Steps of 0.1 (every step rebuilds and re-cuts the copy).
			if (cfg.bellyFollowUterus > 0.0f && Inflation::HaveMorphs() && !sagKeep) {
				const float sm = Geo::UterusContraction(copy->GetFormID());
				float keep = 1.0f;
				if (cfg.uterusFollowWall) {
					// [12/01 23:50] user 23:41: the belly goes down as if FHU / SGO4 emptied - share kept = contents left / first contents
					// (user 23:46: no lax postpartum belly left over, it falls all the way); the uterus is pressed into it at every re-cut
					double fill = 0.0, fill0 = 0.0;
					if (Geo::UterusFill(copy->GetFormID(), fill, fill0)) {
						const float frac = static_cast<float>(std::clamp(fill / fill0, 0.0, 1.0));
						keep = 1.0f - std::clamp(cfg.bellyFollowUterus, 0.0f, 1.0f) * (1.0f - frac);
						keep = std::ceil(keep * 10.0f - 1e-3f) / 10.0f;   // steps of 0.1, never below the contents
					} else {
						// [12/02 08:20] game 08:05: no contents surface after a re-cut (the uterus had not been opened) -> the fill was
						// unknown 10 s later and the belly went back to full. Unknown = hold where it is.
						keep = a_active.bellyFollowKeep;
					}
				} else if (sm > 0.0f) {
					const float sMin = std::clamp(cfg.uterusContractMin, 0.3f, 0.99f);
					const float t = std::clamp((1.0f - sm) / (1.0f - sMin), 0.0f, 1.0f);
					keep = 1.0f - std::clamp(cfg.bellyFollowUterus, 0.0f, 1.0f) * t;
					keep = std::ceil(keep * 10.0f - 1e-3f) / 10.0f;   // never ahead of the uterus
				}
				// [12/01 23:35] wall-follows-uterus mode only (bUterusFollowWall 0): the belly stops where the uncorrected uterus would come
				// through the skin. In the follow-wall mode the uterus is pressed into the belly, so this is only logged.
				{
					const float ov = OrganChains::Get().GuardOverflow(copy->GetFormID(), "Uterus");
					if (ov > 0.3f && a_active.bellyFollowKeep < 0.999f) {
						if (!cfg.uterusFollowWall) {
							const float fl = std::min(1.0f, a_active.bellyFollowKeep + 0.1f);
							if (fl > a_active.bellyFollowFloor + 1e-3f) {
								a_active.bellyFollowFloor = fl;
								logger::info("[BellyGov #{}] the uterus reaches {:.1f} u past the lower belly at keep {:.2f} -> the belly stops at {:.2f}", a_active.id, ov,
									a_active.bellyFollowKeep, fl);
							}
						} else if (a_active.bellyGovLogs < 10) {
							++a_active.bellyGovLogs;
							logger::info("[BellyGov #{}] (check) uterus {:.1f} u past the lower belly at keep {:.2f}", a_active.id, ov, a_active.bellyFollowKeep);
						}
					}
					if (!cfg.uterusFollowWall) keep = std::max(keep, a_active.bellyFollowFloor);
				}
				// [12/02 08:10] pace: at most one 0.1 step down per fBellyFollowStepGap seconds (rising is never held)
				if (cfg.bellyFollowStepGap > 0.0f && keep < a_active.bellyFollowKeep - 1e-3f) {
					const auto nowT = std::chrono::steady_clock::now();
					const bool first = a_active.bellyStepAt == std::chrono::steady_clock::time_point{};
					if (!first && nowT - a_active.bellyStepAt < std::chrono::milliseconds(static_cast<int>(cfg.bellyFollowStepGap * 1000.0f))) {
						keep = a_active.bellyFollowKeep;
					} else {
						keep = std::max(keep, std::round((a_active.bellyFollowKeep - 0.1f) * 10.0f) / 10.0f);
						a_active.bellyStepAt = nowT;
					}
				}
				if (keep < 0.999f || a_active.bellyFollowKeep < 0.999f) {
					// game 23:21: the copy's morphs followed (PregnancyBelly 1.60 -> 0.64) but the lower half did not change - it is drawn
					// from the victim's shapes captured at the split (Cut.bUseVictimShapes, matched by shape name + vertex count), which
					// carry the full belly. Once the belly follows, the copy's own body is drawn (every morph of the victim is mirrored
					// to it, OBody preset included - only the governor's key differs)
					if (keep < 0.999f && a_active.lower && a_active.lower->sources) {
						a_active.lower->sources.reset();
						logger::info("[BellyGov #{}] lower half now drawn from the copy's own body (the victim's captured shapes carry the full belly)", a_active.id);
					}
					std::string gi;
					const int ch = Inflation::GovernBelly(copy, keep, Inflation::MorphCap(), cfg.bellyNodeScaleCap, &gi);
					if (ch > 0) {
						HoldCutsSoon(a_active.id, 3);   // [v33n] the rebuilt skin never reaches the screen uncut (see Geo::Watch)
					}
					if (std::abs(keep - a_active.bellyFollowKeep) > 1e-3f) {
						logger::info("[BellyGov #{}] lower half belly {} (uterus smallest x{:.2f}): keep {:.2f} -> {:.2f} | {}", a_active.id,
							cfg.uterusFollowWall ? "follows the contents left" : "follows the uterus", sm,
							a_active.bellyFollowKeep, keep, gi);
						a_active.bellyFollowKeep = keep;
						if (a_active.lower) a_active.lower->uterusKeep = keep;   // [v32e] the uterus' grow target follows on the re-cut
					} else if (ch > 0 && a_active.bellyGovLogs < 10) {
						++a_active.bellyGovLogs;
						logger::info("[BellyGov #{}] lower half (follow {:.2f}): {}", a_active.id, keep, gi);
					}
					if (ch > 0) a_active.morphSigC = Inflation::Signature(copy);
				}
			}
		}
		// the GFO rim on the cut follows the cut every tick, and goes once the last shot has run out
		if (a_active.colonRim) {
			if (now >= a_active.colonRimUntil && a_active.colonState != 1) {
				UpdateColonRim(a_active, copy, false);
			} else {
				UpdateColonRim(a_active, copy, true);
			}
		}
		// 3) colon fluid out of the lower half's cut (FHU anal pool), GFO's own amount, in a few pulses like GFO's shots
		if (!cfg.colonFluid || a_active.colonState == 2 || sagKeep) {
			return;
		}
		if (a_active.colonState == 0) {
			if (!a_active.poolHasCut) {
				return;
			}
			if (a_active.colonStart == Clock::time_point{}) {
				a_active.colonStart = now + std::chrono::milliseconds(static_cast<int>(std::clamp(cfg.colonFluidDelay, 0.0f, 10.0f) * 1000.0f));
				return;
			}
			if (now < a_active.colonStart) {
				return;
			}
			const auto fill = Inflation::Get(copy->GetFormID());
			if (fill.fhu && fill.fhuReads < 3 && now < a_active.colonStart + 3s) {
				return;   // FHU's StorageUtil answers still on their way
			}
			if (!fill.fhu || fill.anal < cfg.colonFluidMin) {
				a_active.colonState = 2;
				logger::info("[Colon #{}] nothing to spill: {}", a_active.id, Inflation::Describe(fill));
				return;
			}
			a_active.colonExcess = fill.anal;
			a_active.colonState = 1;
			a_active.colonNext = now;
			logger::info("[Colon #{}] colon full: {} -> {} pulse(s)", a_active.id, Inflation::Describe(fill), std::max(1, cfg.colonFluidPulses));
		}
		if (a_active.colonState == 1 && now >= a_active.colonNext) {
			std::string info;
			if (!PlaceColonSpout(a_active, copy, info)) {
				if (++a_active.colonTries > 20) {
					a_active.colonState = 2;
					logger::info("[Colon #{}] no spout: {}", a_active.id, info);
				}
				a_active.colonNext = now + 100ms;
				return;
			}
			if (!info.empty()) {
				logger::info("[Colon #{}] {}", a_active.id, info);
			}
			const int n = std::clamp(cfg.colonFluidPulses, 1, 10);
			const float share = static_cast<float>(n - a_active.colonPulse) / (static_cast<float>(n * (n + 1)) * 0.5f);
			// [00:15 diag] where the spout is when FluidSuite gets the request (it reads the node's world position every update)
			if (auto* r3 = copy->Get3D(false)) {
				if (auto* sp = r3->GetObjectByName("BSF_ColonSpout")) {
					const auto w = sp->world.translate;
					const auto y = sp->world.rotate * RE::NiPoint3{ 0.0f, 1.0f, 0.0f };
					const auto pel = SceneUtil::NodeWorldPos(r3, "NPC Pelvis [Pelv]");
					const auto cp = copy->GetPosition();
					logger::info("[Colon #{}] pulse {} spout world ({:.0f},{:.0f},{:.0f}) +Y ({:.2f},{:.2f},{:.2f}) | {:.0f}u from the copy's pelvis, copy ref at ({:.0f},{:.0f},{:.0f}), cell {}",
						a_active.id, a_active.colonPulse + 1, w.x, w.y, w.z, y.x, y.y, y.z, w.GetDistance(pel), cp.x, cp.y, cp.z, copy->GetParentCell() ? "yes" : "NONE");
				}
			}
			// [12/01 04:19] user: "the colon fluid looks more natural from the anus than from the cut" - mode 2 (default now):
			// FluidSuite's GFO anal emission from the copy's own anus bones (no rim moved; the 00:33 comparison: 1000 particles)
			const bool ownAnus = cfg.colonFluidMode == 2;
			// [12/02 v32] user 08:15/08:21: the colon empties out of the anus as the FluidSuite fork's v31b vomit (its anus cup with the
			// spillway half width fColonV31bSpillHalfWidth) - one run of 5 gushes instead of GFO's pulses. With bV31bOneAtATime it
			// waits while the uterus' run still pours (two runs at once = ~2400 particles: the 11:49 frame-rate drop)
			if (ownAnus && cfg.colonFluidV31b && (Inflation::HasV31b() || !cfg.fluidParticles)) {   // [v43h] particles off: only the floor mark
				if (cfg.v31bOneAtATime && Inflation::V31bBusy(copy->GetFormID()) > 0.0f) {
					if (a_active.colonPulse == 0 && a_active.colonTries++ % 8 == 0) {
						logger::info("[Colon #{}] v31b run waits: the uterus' run still pours ({:.1f} s)", a_active.id, Inflation::V31bBusy(copy->GetFormID()));
					}
					a_active.colonNext = now + 250ms;
					return;
				}
				Inflation::PlayV31b(copy->GetHandle(), 1, std::string(), cfg.colonV31bAmount, cfg.colonV31bSpillHalfWidth,
					std::format("[Colon #{}] anal fill {:.2f} - v31b run out of the anus", a_active.id, a_active.colonExcess));
				a_active.colonState = 2;
				return;
			}
			const bool rim = cfg.colonFluidMode == 1 && UpdateColonRim(a_active, copy, true);
			if (cfg.colonFluidMode == 1 && !rim) {
				logger::info("[Colon #{}] GFO rim could not be put on the cut - named-node API instead", a_active.id);
			}
			Inflation::PlayColonPulse(copy->GetHandle(), (rim || ownAnus) ? std::string() : std::string("BSF_ColonSpout"), a_active.colonExcess, share,
				static_cast<int>(a_active.id), a_active.colonPulse + 1);
			++a_active.colonPulse;
			a_active.colonNext = now + std::chrono::milliseconds(static_cast<int>(std::clamp(cfg.colonFluidInterval, 0.1f, 10.0f) * 1000.0f));
			if (rim) {
				// GFO shot durations run to 4 s (GFO_Controller plan); 2 s more for the request to reach FluidSuite through Papyrus
				a_active.colonRimUntil = now + 6s;
			}
			if (a_active.colonPulse >= n) {
				a_active.colonState = 2;
			}
		}
	}

	// [11/30 15:40 user: how much does the mod cost in frame rate?] main-thread time of our tick, per section, logged every 5 s
	// while anything is active. The tick runs from the SKSE task queue at most ~60 times a second (worker sleeps 16 ms), so its
	// cost lands on those frames; the GPU cost of the added meshes (organs, overlays) is NOT in here - read it from the FPS.
	namespace
	{
		constexpr int kDressWait = 3;   // [v34s] ticks between the copy's inventory removal and its armour equip
		constexpr int kHandsTries = 30;  // [v34s] ticks the copy's hands get to become empty before its inventory is cleared (rest kept)
		struct PerfAcc
		{
			double tick{ 0 }, jobs{ 0 }, active{ 0 }, watch{ 0 }, organs{ 0 }, chains{ 0 }, maxTick{ 0 }, maxJobs{ 0 };
			double sub[11]{};   // [v34g] inside 'halves': guard/armour/loot/gore, flight+calm, bleeders, lower pool, upper pool, inflation, fluid floor, lay, fade, voice, keep visible
			int n{ 0 };
			std::chrono::steady_clock::time_point since{ std::chrono::steady_clock::now() };
		};
		PerfAcc g_perf;
		double MsBetween(std::chrono::steady_clock::time_point a, std::chrono::steady_clock::time_point b)
		{
			return std::chrono::duration<double, std::milli>(b - a).count();
		}
	}

	void Splitter::Tick()
	{
		HangWatch::Beat();
		HangWatch::g_mainTid = ::GetCurrentThreadId();   // [v49h54]
		HangWatch::Scope hw("Splitter::Tick (split jobs / halves / organs)");
		Geo::BeginHeavyTick();   // [v49h69] one whole-half cut a frame
		FrameProbe::Sample();   // [v49h29]
		SceneUtil::SweepCreated();   // [v49h36] created actors: let go in their own world (every 2 s)
		const auto now = Clock::now();
		const float dt = std::min(std::chrono::duration<float>(now - _lastTick).count(), 0.1f);
		_lastTick = now;
		const auto pT0 = std::chrono::steady_clock::now();
		double pWatch = 0.0;

		for (auto& job : _jobs) {
			if (now < job->silenceUntil) {
				auto c = job->copy.get();
				job->silenced += SilenceVoice(c ? c->As<RE::Actor>() : nullptr);
			}
			if (job->waitTicks > 0) {
				--job->waitTicks;
				if (job->stage == Stage::kAssemble || job->stage == Stage::kEquip || job->stage == Stage::kDress) {   // [v34m] a freeze in these waits now names the tick
					auto c = job->copy.get();
					auto* ca = c ? c->As<RE::Actor>() : nullptr;
					logger::info("[Split #{}] waiting before {} ({} tick(s) left) | copy 3D {} | AI {}", job->id,
						job->stage == Stage::kAssemble ? "assemble" : job->stage == Stage::kDress ? "dressing" : "equip", job->waitTicks, ca && ca->Get3D() ? "yes" : "no",
						ca ? (ca->IsAIEnabled() ? "on" : "off") : "-");
				}
				continue;
			}
			Step(*job);
		}
		// [v49h69] a heavy split-job step (equip / clear / copy 3D ...: 20-185 ms in the 12/24 log) counts as this tick's big cut
		if (MsBetween(pT0, std::chrono::steady_clock::now()) >= std::max(1.0f, Settings::Get().oneCutJobMs)) {
			Geo::MarkHeavy();
		}
		std::erase_if(_jobs, [](const std::unique_ptr<Job>& j) { return j->stage == Stage::kDone || j->stage == Stage::kFailed; });
		TickDeathPushes();   // [v49h48o]
		const auto pT1 = std::chrono::steady_clock::now();

		// watchdog: another mod may rebuild a cut mesh (morph update, 3D reload) - put the cut back
		auto subT = std::chrono::steady_clock::now();   // [v34g] per step of the per-split update ([Perf] 'halves' detail)
		auto subLap = [&](int a_i) {
			const auto t = std::chrono::steady_clock::now();
			g_perf.sub[a_i] += MsBetween(subT, t);
			subT = t;
		};
		for (auto& a : _active) {
			subT = std::chrono::steady_clock::now();
			GuardPhysics(a);
			CheckCopyArmor(a);
			SyncLoot(a);
			SyncGore(a);
			subLap(0);
			if (now < a.silenceUntil) {
				auto c = a.copy.get();
				const int n = SilenceVoice(c ? c->As<RE::Actor>() : nullptr);
				if (n > 0) {
					a.silenced += n;
					logger::info("[Voice #{}] lower-half copy death line stopped ({} sound(s), {} so far)", a.id, n, a.silenced);
				}
			} else if (a.silenceUntil != Clock::time_point{}) {
				logger::info("[Voice #{}] silencing window over: {} voice sound(s) of the copy stopped", a.id, a.silenced);
				a.silenceUntil = Clock::time_point{};
			}
			subLap(9);
			RecordFlight(a);
			CalmHidden(a);
			TickBend(a);
			TickGenWatch(a);   // [v49h71]
			subLap(1);
			TickBleeders(a);
			subLap(2);
			TickLowerPool(a);
			subLap(3);
			TickUpperPool(a);
			subLap(4);
			TickInflation(a);
			subLap(5);
			TickFluidFloor(a);
			subLap(6);
			TickLayLower(a);
			subLap(7);
			KeepVisible(a);   // [v34g] was the first line of LogFade (same order), timed on its own
			subLap(10);
			LogFade(a);
			subLap(8);
			const auto pW0 = std::chrono::steady_clock::now();
			{   // [v49h66b] the halves of a split player / follower: a rebuilt shape is held back only when it brings nothing new
				auto vu = a.upper ? a.upper->actor.get() : RE::NiPointer<RE::Actor>{};
				const bool strict = a.pdaHeld || (vu && (vu->IsPlayerRef() || IsFollower(vu.get())));
				if (a.upper) {
					a.upper->strictRebuilds = strict;
				}
				if (a.lower) {
					a.lower->strictRebuilds = strict;
				}
			}
			if (a.upper) {
				Geo::Watch(*a.upper);
			}
			if (a.lower) {
				Geo::Watch(*a.lower);
			}
			pWatch += MsBetween(pW0, std::chrono::steady_clock::now());
		}
		for (auto& p : _previews) {
			Geo::Watch(*p);
		}
		WatchCorpses();   // [v49h72]
		TickOrphanCopies();   // [v49h73]
		// [v45a] stabbed corpses: the slit put on after the death, watched like a cut half, belly / contents
		for (auto& st : _stabs) {
			TickStab(st);
		}
		std::erase_if(_stabs, [](const StabEntry& e) { return e.state == 2; });
		const auto pT2 = std::chrono::steady_clock::now();

		Inflation::TickBellyCap([this](RE::FormID a_id) { return IsCopy(a_id) || IsSplitVictim(a_id); });   // [+ 12/01 14:35] Inflation.bBellyCapAlways
		// [v43q] two clocks: the organ / gut physics steps on the wall clock (dt above), the ragdoll it lives in (Havok) on the game's.
		// While the game is paused (console, menus, the tester panel with FreezeTimeOnMenu) or frozen (Main::freezeTime, 'tfc 1') the
		// bodies stand still but the loops kept falling / being pushed - they settled against a frozen body and were out of step with it
		// when it ran on. They now step only while the world does. (Not the cause of the 12:19 observe-camera spike: the observe camera
		// uses ToggleFreeCameraMode(false) and does not stop time - that spike is still unexplained.)
		bool worldStill = false;
		if (Settings::Get().organPauseWithWorld) {
			auto* mn = RE::Main::GetSingleton();
			auto* ui = RE::UI::GetSingleton();
			// Main::freezeTime is at +0x16 in the non-VR SE/AE layout.
			// Access it through CommonLib's relocation helper so this remains
			// compatible with builds where the member is not publicly declared.
			const bool timeFrozen = mn && REL::RelocateMember<bool>(mn, 0x16);
			worldStill = timeFrozen || (ui && ui->GameIsPaused());
		}
		const float odt = worldStill ? 0.0f : dt;
		OrganSystem::Get().Tick(odt);
		const auto pT3 = std::chrono::steady_clock::now();
		Geo::TickSkinFollow(dt);       // [v43n] organ slots on the skin's own bones, before the chains / guards / sag read them
		OrganChains::Get().Tick(odt);   // [v4 11/29 19:50] intestine mesentery lumps (spring physics)
		StabGuts::Get().Tick(odt);      // [v45a] the gut loops out of a deep stab
		ModGuards::Tick(dt);           // [+ v40] traces of halves Next-Gen decapitates
		Geo::TickUterusFluid(dt);      // [12/01 stage 2] contents surface (gravity level) + spill of opened uteri
		Geo::TickSagittalSag(dt);      // [12/05 v43] stomach / brain halves of a midsagittal split sag with gravity
		CumJet::Tick(dt);              // [12/05 v43g] 3D CumFX ropes from the openings / cut faces of a filled body
		const auto pT4 = std::chrono::steady_clock::now();
		if (Settings::Get().perfLog) {
			auto& P = g_perf;
			const double tot = MsBetween(pT0, pT4);
			P.tick += tot;
			P.jobs += MsBetween(pT0, pT1);
			P.active += MsBetween(pT1, pT2);
			P.watch += pWatch;
			P.organs += MsBetween(pT2, pT3);
			P.chains += MsBetween(pT3, pT4);
			P.maxTick = std::max(P.maxTick, tot);
			P.maxJobs = std::max(P.maxJobs, MsBetween(pT0, pT1));
			++P.n;
			{   // [12/03 v33n] one line a second while a split is alive: the frame rate itself (FluidSuite's [perf] is silent without particles)
				static std::chrono::steady_clock::time_point f0{}, fPrev{};
				static int fN = 0;
				static double fWorst = 0.0, fOurs = 0.0, fOursMax = 0.0;
				if (fPrev != std::chrono::steady_clock::time_point{}) fWorst = std::max(fWorst, MsBetween(fPrev, pT0));
				fPrev = pT0;
				if (f0 == std::chrono::steady_clock::time_point{}) f0 = pT0;
				++fN;
				fOurs += tot;
				fOursMax = std::max(fOursMax, tot);
				const double sp = MsBetween(f0, pT4) / 1000.0;
				if (sp >= 1.0) {
					if (!_active.empty() || Tester::BattleLive()) {   // [v34f] also during a 10-fighter battle (the baseline run has no split)
						logger::info("[Fps] {:.0f} fps ({} frames in {:.2f} s, worst frame {:.0f} ms) | BSF {:.1f} ms a frame (worst {:.0f} ms)", fN / sp, fN, sp, fWorst,
							fOurs / fN, fOursMax);
					}
					f0 = pT4;
					fN = 0;
					fWorst = fOurs = fOursMax = 0.0;
				}
			}
			const double span = MsBetween(P.since, pT4) / 1000.0;
			if (span >= 5.0 && P.n > 0) {
				const double k = 1.0 / P.n;
				logger::info("[Perf] last {:.1f} s: {} ticks ({:.0f}/s) | our tick avg {:.3f} ms, max {:.1f} ms (split work max {:.1f} ms) | avg per tick: split jobs {:.3f}, "
							 "halves {:.3f} (cut watch {:.3f}), organ physics {:.3f}, organ ropes {:.3f} ms | {} job(s), {} active split(s) | main-thread share at 60 fps: {:.1f}%",
					span, P.n, P.n / span, P.tick * k, P.maxTick, P.maxJobs, P.jobs * k, P.active * k, P.watch * k, P.organs * k, P.chains * k, _jobs.size(), _active.size(),
					P.tick / (span * 1000.0) * 100.0);
				logger::info("[Perf]   halves per tick: guard/armour/loot/gore {:.3f} | voice {:.3f} | flight+calm {:.3f} | bleeders {:.3f} | lower pool {:.3f} | upper pool {:.3f} | "
							 "inflation {:.3f} | fluid floor {:.3f} | lay {:.3f} | keep visible {:.3f} | weapon fix + reports {:.3f} ms",
					P.sub[0] * k, P.sub[9] * k, P.sub[1] * k, P.sub[2] * k, P.sub[3] * k, P.sub[4] * k, P.sub[5] * k, P.sub[6] * k, P.sub[7] * k, P.sub[10] * k, P.sub[8] * k);
				{   // [11/30 18:20] inside "organ ropes"
					auto& O = OrganChains::Get().Perf();
					const double kn = 1.0 / P.n;
					logger::info("[Perf]   organ ropes / chains per tick: ropes {:.3f} ms ({:.1f} ropes, {:.1f} awake = {:.3f} ms, {:.0f} awake nodes) | chains {:.3f} ms ({:.1f} chains, {:.0f} lumps+proxies) "
								 "of it guards {:.3f} ms ({:.1f})",
						O.ropesMs * kn, O.ropes * kn, O.awake * kn, O.awakeMs * kn, O.nodesAwake * kn, O.chainsMs * kn, O.chains * kn, O.chainNodes * kn, O.guardMs * kn, O.guards * kn);
					O = {};
					const auto rs = OrganChains::RopeSectionMs();
					logger::info("[Perf]   rope sections per tick (all ropes, all threads): setup {:.3f} | substep start {:.3f} | iterations {:.3f} | substep rest {:.3f} | after {:.3f} ms",
						rs[0] * kn, rs[1] * kn, rs[2] * kn, rs[3] * kn, rs[4] * kn);
					const auto sv = OrganChains::RopeSolverMs();
					logger::info("[Perf]   rope solvers per tick: edges {:.2f} | bends {:.2f} | tethers {:.2f} | loops {:.2f} | uterus {:.2f} | lane {:.2f} | cavity {:.2f} | wall {:.2f} | "
								 "skin {:.2f} | floor {:.2f} | prestab {:.2f} | integrate {:.2f} | broadphase {:.2f} ms",
						sv[0] * kn, sv[1] * kn, sv[2] * kn, sv[3] * kn, sv[4] * kn, sv[5] * kn, sv[6] * kn, sv[7] * kn, sv[8] * kn, sv[9] * kn, sv[11] * kn, sv[12] * kn, sv[13] * kn);
				}
				P = PerfAcc{};
				P.since = pT4;
			}
		}
		PDABridge::Tick();   // [v49h25] Player Death Aftermath: hold the player's / followers' halves, answer PDA's bandit menus
		Geo::TickDroppedOrgans(dt);   // [v49h30] the organs PDA's start dropped off the halves
		RunCleanup();
		SyncCorpseBudget();
		PublishFadeLock();
		TickLeftovers();   // [v49h37]
		TickCorpseRemovals();   // [v49h48l]
		TickRestores();    // [v49h38]
		TickTreeCheck();   // [v49h67] read only: [TreeCheck] broken child slots in the 3D of this mod's actors (BTPS crash 12/23)
		// [v49h44] crash 12/14 04:23:39 (SkyrimSE 74481+0x6D on a BSJobs thread: GarbageCollector -> 3D teardown of the deleted
		// Character FF002626, an arena victim): the battle was cleared at 04:23:34.7 (9 splits removed, victims / copies disabled,
		// deleted 3 s later). With no split left _hasWork went false and nothing of this mod ticked - the organ chains / ropes kept
		// their NiPointers into those 3Ds for 5 s. The next battle (04:23:39.6) woke the tick, and at 04:23:39.872-874 every one of
		// them was let go (log: 'dropped (actor / 3D / cut gone) after 148 s', all 18 halves) - in the same instant the game's
		// garbage collector tore the same 3Ds down on its job thread. The 12/10 07:12 crash has the same stack. Now: the tick runs
		// while any organ / rope / skin-follow / gut / CumFX hold remains, and every system lets go of an actor as soon as it is
		// disabled or deleted (SceneUtil::Gone) - the frame after the removal, on the main thread, seconds before the delete.
		_hasWork = !_jobs.empty() || !_active.empty() || !_previews.empty() || !_stabs.empty() || StabGuts::Get().HasWork() || OrganSystem::Get().HasWork() ||
		           Geo::DroppedOrgansAwake() || !_leftovers.empty() || !_restores.empty() || OrganChains::Get().HasWork() || Geo::HoldCount() > 0 ||
		           CumJet::JobCount() > 0 || !SceneUtil::ParkedActors().empty() ||   // [v49h47] parked remnants wait for their unpark
		           !_corpseRemovals.empty() ||                                        // [v49h48l]
		           (Settings::Get().watchCorpses && !_corpses.empty()) ||             // [v49h72] kept upper halves are watched
		           !_orphanCopies.empty();                                            // [v49h73] copies to remove when the game brings them back
	}

	// [v49h37] a copy the save brought back is taken down only when nothing of the load is still working on it: the loading menu
	// closed at least 5 s ago and the actor's 3D and animation graph are built (or its cell is not attached, so nothing loads it);
	// after 30 s it goes regardless. Until then it stays hidden (culled), never disabled.
	void Splitter::TickLeftovers()
	{
		if (_leftovers.empty()) {
			return;
		}
		auto* ui = RE::UI::GetSingleton();
		if (ui && ui->IsMenuOpen(RE::LoadingMenu::MENU_NAME)) {
			for (auto& l : _leftovers) {
				l.settledFrom = {};
			}
			return;
		}
		const auto now = Clock::now();
		for (auto it = _leftovers.begin(); it != _leftovers.end();) {
			auto* a = RE::TESForm::LookupByID<RE::Actor>(it->id);
			if (!a || a->IsDeleted() || a->IsPlayerRef()) {
				it = _leftovers.erase(it);
				continue;
			}
			auto* r3 = a->Get3D();
			if (r3 && !r3->GetAppCulled()) {
				r3->SetAppCulled(true);   // a whole copy of the victim must not stand there meanwhile
			}
			// [v49h48k] a living one that came back (a removed tester fighter) stays out of the fight until it is removed
			if (!a->IsDead() && (a->IsAIEnabled() || a->IsInCombat())) {
				a->StopCombat();
				a->EnableAI(false);
				if (it->frozenLogs < 3) {
					++it->frozenLogs;
					logger::info("[Cleanup] {:08X} '{}' came back alive: combat stopped, AI off until it is removed", it->id, a->GetDisplayFullName());
				}
			}
			if (it->settledFrom == Clock::time_point{}) {
				it->settledFrom = now;
			}
			const float age = std::chrono::duration<float>(now - it->settledFrom).count();
			RE::BSTSmartPointer<RE::BSAnimationGraphManager> graph;
			const bool graphReady = a->GetAnimationGraphManager(graph) && graph && !graph->graphs.empty();
			auto* cell = a->GetParentCell();
			const bool cellAttached = cell && cell->IsAttached();
			const bool built = r3 && a->Is3DLoaded() && graphReady;
			if ((age >= 5.0f && (built || !cellAttached)) || age >= 30.0f) {
				logger::info("[Cleanup] copy {:08X} the save brought back: removed now ({:.1f} s after the load settled | 3D {} | graph {} | cell {})", it->id, age,
					r3 ? "built" : "none", graphReady ? "built" : "none", cellAttached ? "attached" : "not attached");
				DeleteCopy(a);
				it = _leftovers.erase(it);
			} else {
				++it;
			}
		}
	}

	// [v49h38] user 12/13 16:29: after a load the split corpses were whole again (the victim's 3D is built fresh from its record) or gone
	// (the lower-half copy was deleted as a leftover). The co-save names them now (OnSave 'SPLT'); here each is cut again where it lies,
	// with the cut it had - nothing is killed, moved, kicked or posed: the save already put both bodies where they lay.
	void Splitter::TickRestores()
	{
		auto* ui = RE::UI::GetSingleton();
		const bool menuOpen = ui && ui->IsMenuOpen(RE::LoadingMenu::MENU_NAME);
		// [v49h47] remnants parked at kPreLoadGame whose actor has no split waiting in this save (an older save, a split given up): their
		// bodies get back what they had, once the loading menu is gone
		if (!menuOpen) {
			for (const auto id : SceneUtil::ParkedActors()) {
				const bool waiting = std::any_of(_restores.begin(), _restores.end(), [&](const SavedSplit& r) { return r.victim == id || r.copy == id; });
				if (!waiting) {
					// [v49h48e] test 12/15 15:45 (an older save loaded after a newer one): an actor this save does not have (or has without 3D)
					// keeps its parked entries (see SceneUtil::UnparkAfterLoad) - the line below came every tick for 12 actors (110 000 lines,
					// 28 MB of log in 3 minutes). Said once per actor; again only when something was given back.
					static std::unordered_set<RE::FormID> noted;
					auto* pa = RE::TESForm::LookupByID<RE::Actor>(id);
					const bool has3D = pa && SceneUtil::Body3D(pa);
					const int n = pa ? SceneUtil::UnparkAfterLoad(pa) : 0;
					if (n > 0 || has3D || noted.insert(id).second) {
						logger::info("[Restore] {:08X}: no split of it waits in this save - {} parked remnant body(ies) given back{}", id, n,
							has3D ? "" : (pa ? " (no 3D now: kept until it is back)" : " (not in this save: kept until it is back)"));
					}
				}
			}
		}
		if (_restores.empty()) {
			return;
		}
		if (menuOpen) {
			for (auto& r : _restores) {
				r.settledFrom = {};
			}
		}
		// [v49h47] diagnostic: old pinned 3D still in a havok world? (first tick, then first tick with the loading menu closed)
		if (_ghostReports < 2 && (_ghostReports == 0 || !menuOpen)) {
			++_ghostReports;
			auto* pl = RE::PlayerCharacter::GetSingleton();
			auto* cell = pl ? pl->GetParentCell() : nullptr;
			logger::info("[Ghost] {} (loading menu {}): {}", _ghostReports == 1 ? "first restore tick" : "first tick with the menu closed",
				menuOpen ? "up" : "closed", SceneUtil::PinnedGhostReport(cell ? cell->GetbhkWorld() : nullptr));
			logger::info("[Ghost] pinned actors back in the game: {}", SceneUtil::PinnedRevivedReport());   // [v49h48i]
		}
		// [v49h43] also while the loading menu is up: the two halves are separated (phase 0) as soon as their ragdolls are in the world
		for (auto it = _restores.begin(); it != _restores.end();) {
			const int r = TryRestore(*it, menuOpen);
			if (r == 0) {
				++it;
			} else {
				it = _restores.erase(it);
			}
		}
		if (_restores.empty() && OrganChains::Get().CarryCount() > 0) {
			logger::info("[Restore] all splits from the save handled - {} organ place set(s) nobody took (organ off / scenario without them) dropped",
				OrganChains::Get().CarryCount());
			OrganChains::Get().ClearCarry();
		}
	}

	int Splitter::TryRestore(SavedSplit& a_s, bool a_menuOpen)
	{
		const auto now = Clock::now();
		static constexpr const char* kKind[3] = { "split", "corpse", "stabbed corpse" };
		auto* victim = RE::TESForm::LookupByID<RE::Actor>(a_s.victim);
		RE::Actor* copy = a_s.kind == SavedSplit::kPair ? RE::TESForm::LookupByID<RE::Actor>(a_s.copy) : nullptr;
		if (copy && a_s.copyBase != 0) {
			// [v49h73] a created form id can be another actor's after its copy was deleted: only the copy's own base counts
			const auto* cb = copy->GetBaseObject();
			if (!cb || cb->GetFormID() != a_s.copyBase) {
				logger::info("[Restore] split #{}: form id {:08X} is in memory under another base ({:08X}, the copy's was {:08X}) - not its copy, left alone",
					a_s.id, a_s.copy, cb ? cb->GetFormID() : 0u, a_s.copyBase);
				a_s.copy = 0;
				copy = nullptr;
			}
		}
		auto giveUp = [&](const char* a_why) {
			UndoPrepare(a_s);   // [v49h39] a body left whole gets its joints back
			SceneUtil::UnparkAfterLoad(victim);   // [v49h47]
			SceneUtil::UnparkAfterLoad(copy);
			logger::info("[Restore] {} #{} (victim {:08X}{}): not cut again - {}", kKind[a_s.kind], a_s.id, a_s.victim,
				a_s.kind == SavedSplit::kPair ? std::format(", copy {:08X}", a_s.copy) : std::string(), a_why);
			if (copy && !copy->IsDeleted()) {
				_leftovers.push_back({ copy->GetFormID(), {} });   // removed the safe way (v49h37): hidden now, deleted once settled
				_copies.erase(copy->GetFormID());
			} else if (a_s.kind == SavedSplit::kPair && a_s.copy != 0) {
				const RE::FormID cid = a_s.copy;   // [v49h73] not in memory now: removed when the game brings it back (whole)
				a_s.copy = 0;
				AddOrphanCopy(cid, a_s.copyBase, "its split was given up while the copy was not in memory");
			}
			return 2;
		};
		if (!victim && Settings::Get().waitAbsentVictims && (a_s.victim >> 24) != 0xFF &&
			(a_s.kind == SavedSplit::kCorpse || a_s.kind == SavedSplit::kPair)) {
			// [v49h72] a placed reference not in memory now (its cell is not loaded and the game let it go - after a load or in this
			// session): it comes back WHOLE with its cell. Waited for (a created victim, FF: given up as before - its form id may be
			// another actor's). [v49h73] a pair waits AS A PAIR (v49h72 removed its copy here and cut the victim alone: "one half gone",
			// user 12/25 09:10): its copy is a created reference of the same cell, let go and brought back with it; when it is in memory
			// meanwhile it stays hidden
			if (copy) {
				if (auto* c3 = copy->Get3D(); c3 && !c3->GetAppCulled()) {
					c3->SetAppCulled(true);
				}
			}
			if (!a_s.waitAbsent) {
				a_s.waitAbsent = true;
				a_s.waitPair = a_s.kind == SavedSplit::kPair;
				UndoPrepare(a_s);
				a_s.poseV.clear();   // the pose of the body it was: the one that comes back lies as the game puts it
				a_s.poseC.clear();
				a_s.phase = 0;
				a_s.settledFrom = {};
				auto* cal = RE::Calendar::GetSingleton();   // [v49h74g] game day it left, to compare with the day it is found gone
				logger::info("[Restore] {} #{} (victim {:08X}{}): not in memory now (game day {:.2f}) - waits until its cell brings it back", kKind[a_s.kind], a_s.id, a_s.victim,
					a_s.kind == SavedSplit::kPair ? std::format(", copy {:08X} {}", a_s.copy, copy ? "in memory (hidden)" : "not in memory either") : std::string(),
					cal ? cal->GetDaysPassed() : -1.0f);
			}
			return 0;
		}
		if (!victim || victim->IsDeleted() || victim->IsPlayerRef()) {
			// [v49h74g] when and how: the game day and the victim's state (deleted by the engine's corpse clean-up, or never came back)
			auto* cal = RE::Calendar::GetSingleton();
			static std::string goneWhy;
			goneWhy = std::format("the victim is gone ({}, game day {:.2f}, iHoursToClearCorpses {})",
				!victim ? "not in the game any more" : victim->IsDeleted() ? (victim->IsDisabled() ? "deleted + disabled" : "deleted") : "the player",
				cal ? cal->GetDaysPassed() : -1.0f, [] {
					auto* gs = RE::GameSettingCollection::GetSingleton();
					auto* s = gs ? gs->GetSetting("iHoursToClearCorpses") : nullptr;
					return s ? s->data.i : -1;
				}());
			return giveUp(goneWhy.c_str());
		}
		if (a_s.waitAbsent && a_s.waitLogs == 0) {
			a_s.waitLogs = 1;
			logger::info("[Restore] {} #{} (victim {:08X}): back in memory - cut again once its 3D is built{}", kKind[a_s.kind], a_s.id, a_s.victim,
				a_s.kind == SavedSplit::kPair ? std::format(" (copy {:08X} {})", a_s.copy, copy ? "in memory" : "not yet") : std::string());
		}
		if (a_s.kind == SavedSplit::kPair && !copy && a_s.copy != 0) {
			// [v49h73] the copy is not in memory: a victim whose cell is not loaded (a persistent one stays in memory) waits for it -
			// v49h70 cut it alone at once (the copy of the same cell comes back with it). Once the victim is built: a pair waited for
			// in this session gets 5 s for its copy (the victim came back first), a pair from the save none (as v49h70); then the
			// lost-copy path below (cut alone as a corpse) and the copy is removed if it shows up later
			if (a_menuOpen) {
				return 0;
			}
			if (!SceneUtil::Body3D(victim) || !victim->Is3DLoaded()) {
				a_s.waitPair = true;   // its cell is not loaded: both come back with it (the copy maybe a moment later)
				return 0;
			}
			if (a_s.waitPair && a_s.copyMissingFrom == Clock::time_point{}) {
				a_s.copyMissingFrom = now;
				logger::info("[Restore] split #{} (victim {:08X}): built, its copy {:08X} not in memory yet - waited for up to 5 s", a_s.id, a_s.victim, a_s.copy);
			}
			if (a_s.waitPair && now - a_s.copyMissingFrom < std::chrono::seconds(5)) {
				return 0;
			}
			const RE::FormID cid = a_s.copy;
			a_s.copy = 0;
			AddOrphanCopy(cid, a_s.copyBase, "it did not come back with its victim");
		}
		if (a_s.kind == SavedSplit::kPair && (!copy || copy->IsDeleted())) {
			// [v49h70] user 12/24 21:12: "세이브 로드시에 가끔식 상체쪽에서 하체까지 나오는" - log 20:42:08: split #8 (victim 00091918,
			// copy FF0027EE) was given up because its lower-half copy was gone, so the upper half was never cut again and showed the
			// whole body (hit at 20:43:20). A dead victim whose copy is gone is now cut again as a corpse where it lies - the same
			// cut a split gets when its lower half had been cleaned up (RestoreCorpse). Restore.bLostCopyAsCorpse = 0: given up as before
			if (Settings::Get().restoreLostCopyAsCorpse && victim->IsDead()) {
				UndoPrepare(a_s);   // prepared as a pair: joints / filters back first (the copy part has nothing left to touch)
				logger::info("[Restore] split #{} (victim {:08X}, copy {:08X}): its lower-half copy is gone ({}) - the upper half is cut again as a corpse where it lies",
					a_s.id, a_s.victim, a_s.copy, copy ? "deleted" : "not in the game any more");
				a_s.kind = SavedSplit::kCorpse;
				a_s.copy = 0;
				a_s.poseC.clear();
				a_s.settledFrom = {};
				a_s.phase = 0;
				copy = nullptr;
			} else {
				return giveUp("its lower-half copy is gone");
			}
		}
		if (!victim->IsDead()) {
			return giveUp("the victim is alive");
		}
		if (copy) {
			if (auto* c3 = copy->Get3D(); c3 && !c3->GetAppCulled()) {
				c3->SetAppCulled(true);   // the whole copy stays hidden until it is a lower half again
			}
			if (a_s.waitPair && !a_s.copyHeld) {
				a_s.copyHeld = true;   // [v49h73] a new object the cell made: the same rule as every copy (v49h36)
				SceneUtil::KeepCreated(copy, "copy of a split its cell brought back");
			}
		}
		// built = 3D loaded + animation graph (the crash of v49h37: never touch a body the loading thread is still building) + ragdoll
		auto state = [](RE::Actor* a, bool& a_rag) {
			a_rag = false;
			if (!a) return std::string("none");
			auto* r3 = SceneUtil::Body3D(a);
			if (!r3 || !a->Is3DLoaded()) return std::string("no 3D (its cell is not loaded)");
			RE::BSTSmartPointer<RE::BSAnimationGraphManager> graph;
			if (!a->GetAnimationGraphManager(graph) || !graph || graph->graphs.empty()) return std::string("animation graph not built");
			a_rag = a->IsInRagdollState();
			return std::string();
		};
		bool ragV = false, ragC = true;
		const auto sv = state(victim, ragV);
		const auto sc = copy ? state(copy, ragC) : std::string();
		if ((!sv.empty() || !sc.empty()) && a_menuOpen) {
			return 0;   // [v49h43] still loading: nothing to say yet
		}
		if (!sv.empty() || !sc.empty()) {
			if (a_s.phase == 1) {   // [v49h39] its 3D went between the two phases: start over when it is back
				UndoPrepare(a_s);
				a_s.phase = 0;
				logger::info("[Restore] {} #{}: 3D gone between preparation and cut ({} / {}) - prepared again when it is back", kKind[a_s.kind], a_s.id,
					sv.empty() ? "victim built" : sv, sc.empty() ? "copy built" : sc);
			}
			a_s.settledFrom = {};
			if (now >= a_s.nextWaitLog && a_s.waitLogs < 4) {   // no time limit: a split in another cell is cut when its cell loads
				++a_s.waitLogs;
				a_s.nextWaitLog = now + std::chrono::seconds(20);
				logger::info("[Restore] {} #{} waits: victim {:08X} {} | copy {}", kKind[a_s.kind], a_s.id, a_s.victim, sv.empty() ? "built" : sv,
					copy ? (sc.empty() ? std::string("built") : sc) : std::string("-"));
			}
			return 0;
		}
		const bool ragOk = ragV && ragC;
		// [v49h47] diagnostic: where each half's pelvis is from the first tick it is built until 2 s after the preparation - when does
		// the throw of a same-session load happen (before / after the loading menu, before / after phase 0)?
		if (a_s.traceLogs < 14 && (a_s.phase == 0 || now - a_s.phaseAt < std::chrono::seconds(2))) {
			auto pel = [](RE::Actor* a) {
				auto* r3 = a ? SceneUtil::Body3D(a) : nullptr;
				auto* n = r3 ? r3->GetObjectByName("NPC Pelvis [Pelv]") : nullptr;
				return n ? n->world.translate : RE::NiPoint3{};
			};
			const auto pv = pel(victim), pc = pel(copy);
			const bool first = a_s.traceFrom == Clock::time_point{};
			if (first) {
				a_s.traceFrom = now;
				a_s.z0V = pv.z;   // [v49h48e]
				a_s.z0C = pc.z;
			}
			if (first || pv.GetDistance(a_s.traceV) > 30.0f || (copy && pc.GetDistance(a_s.traceC) > 30.0f)) {
				++a_s.traceLogs;
				if (first) {
					logger::info("[Trace] {} #{} first tick bodies: victim {} | copy {}", kKind[a_s.kind], a_s.id, SceneUtil::LayerHistogram(SceneUtil::Body3D(victim)),
						copy ? SceneUtil::LayerHistogram(copy->Get3D()) : std::string("-"));
					logger::info("[Trace] {} #{} first tick parked heights: victim {} | copy {}", kKind[a_s.kind], a_s.id, SceneUtil::ParkReport(victim),
						copy ? SceneUtil::ParkReport(copy) : std::string("-"));
				}
				logger::info("[Trace] {} #{} +{:.3f} s ({}, phase {}{}): victim pelvis ({:.0f},{:.0f},{:.0f}) moved {:.0f} ref ({:.0f},{:.0f},{:.0f}) rag {} | copy pelvis ({:.0f},{:.0f},{:.0f}) moved {:.0f} ref ({:.0f},{:.0f},{:.0f}) rag {}",
					kKind[a_s.kind], a_s.id, std::chrono::duration<float>(now - a_s.traceFrom).count(), a_menuOpen ? "loading menu up" : "menu closed", a_s.phase,
					first ? ", first tick built" : "", pv.x, pv.y, pv.z, first ? 0.0f : pv.GetDistance(a_s.traceV), victim->data.location.x, victim->data.location.y,
					victim->data.location.z, ragV, pc.x, pc.y, pc.z, (first || !copy) ? 0.0f : pc.GetDistance(a_s.traceC), copy ? copy->data.location.x : 0.0f,
					copy ? copy->data.location.y : 0.0f, copy ? copy->data.location.z : 0.0f, ragC);
				// [v49h48e] a half going down through the floor before the cut (15:45:09 #30): its visible bodies, up to 3 times
				if (!first && a_s.phase == 1 && a_s.sinkLogs < 3 &&
					(pv.z < a_s.z0V - 40.0f || (copy && pc.z < a_s.z0C - 40.0f))) {
					++a_s.sinkLogs;
					logger::info("[Trace] {} #{} SINKING before the cut: visible bodies - upper {} | lower {}", kKind[a_s.kind], a_s.id,
						SceneUtil::VisibleBodyReport(a_s.rbV, SceneUtil::Body3D(victim)), copy ? SceneUtil::VisibleBodyReport(a_s.rbC, copy->Get3D()) : std::string("-"));
				}
				if (!first && copy && pc.GetDistance(a_s.traceC) > 30.0f) {   // [v49h47] who moves the copy (sagittal lower jitter 14:35)
					logger::info("[Trace] {} #{} copy bodies: {}", kKind[a_s.kind], a_s.id, SceneUtil::LayerHistogram(copy->Get3D()));
				}
				a_s.traceV = pv;
				a_s.traceC = pc;
			}
		}
		// [v49h43] user 12/14 03:46 (four loads compared, log 03:38-03:42): every split half was thrown about right after a load, before
		// anything of this mod ran. Census at load +1 s (the restore came at +1.17 s: loading menu closed + Restore.fDelay 1.0):
		// victim FF00262C 1900 u from where it was saved (2335,1374), its copy FF002714 at z -1774 under the floor, victim FF00261D at
		// (696,-513), FF002622 at (94,-2118,301), copy FF002751 at z -293 - the pose restore then had to pull halves back by up to
		// 3945 u, and the halves that had gone through the floor kept flying (RUNAWAY GUARD #18 5074 u/s, #55 7266 u/s). The saved
		// references were fine (the h42 pre-save line: every one on the floor, 12-40 u from the half). Most likely: the load builds BOTH
		// actors as whole ragdolls with the game's own collision - the victim's lower body (hidden by us) lies exactly inside the
		// copy's lower body, the copy's upper body inside the victim's - two full bodies in one place push each other apart at once.
		// At the split this never happens: the remnants are made non-colliding in the same frame the copy appears. So now the halves
		// are separated (ragdolls severed, remnants inert, poses from the save) as soon as both ragdolls are in the world - while the
		// loading menu may still be up, no Restore.fDelay first. The cut itself (phase 1) still waits for the menu + fDelay.
		// [v49h47] game 12/14 18:01: the poses from the save were put back (hidden at their saved place, remnant keyframe relation taken
		// right after) and 2 s later both remnants of #15 were 181 / 185 u off it - what moves them between the preparation and the cut
		if (a_s.phase == 1 && std::chrono::duration<float>(now - a_s.phaseAt).count() < 4.0f) {
			float gv = -1.0f, gc = -1.0f;
			const auto rv = SceneUtil::HiddenGapReport(a_s.rbV, SceneUtil::Body3D(victim), gv);
			const auto rc = copy ? SceneUtil::HiddenGapReport(a_s.rbC, copy->Get3D(), gc) : std::string("-");
			if (gv > a_s.gapLogV + 15.0f || gc > a_s.gapLogC + 15.0f) {
				logger::info("[Trace] {} #{} +{:.3f} s after the preparation: hidden remnant gap - upper {} | lower {}", kKind[a_s.kind], a_s.id,
					std::chrono::duration<float>(now - a_s.phaseAt).count(), rv, rc);
				a_s.gapLogV = std::max(gv, a_s.gapLogV);
				a_s.gapLogC = std::max(gc, a_s.gapLogC);
				if (a_s.jointLogs < 8) {   // [v49h48h] the joints on the remnant while it gains speed
					++a_s.jointLogs;
					logger::info("[Joints] {} #{} +{:.3f} s after the preparation: upper {} || lower {}", kKind[a_s.kind], a_s.id,
						std::chrono::duration<float>(now - a_s.phaseAt).count(), SceneUtil::LiveConstraintReport(a_s.rbV, SceneUtil::Body3D(victim), &a_s.rbC),
						copy ? SceneUtil::LiveConstraintReport(a_s.rbC, copy->Get3D(), &a_s.rbV) : std::string("-"));
				}
			}
		}
		if (a_s.kind != SavedSplit::kStab && a_s.phase == 0 && ragOk) {
			a_s.prepWhen = a_menuOpen ? std::string("loading menu still up") :
			                            (a_s.settledFrom == Clock::time_point{} ? std::string("first tick after the loading menu") :
			                                                                      std::format("{:.2f} s after the loading menu", std::chrono::duration<float>(now - a_s.settledFrom).count()));
			PrepareRestore(a_s, victim, copy);
			a_s.phase = 1;
			a_s.phaseAt = now;
			{
				float gv = -1.0f, gc = -1.0f;
				const auto rv = SceneUtil::HiddenGapReport(a_s.rbV, SceneUtil::Body3D(victim), gv);
				const auto rc = copy ? SceneUtil::HiddenGapReport(a_s.rbC, copy->Get3D(), gc) : std::string("-");
				logger::info("[Trace] {} #{} right after the preparation: hidden remnant gap - upper {} | lower {}", kKind[a_s.kind], a_s.id, rv, rc);
				a_s.gapLogV = gv;
				a_s.gapLogC = gc;
				logger::info("[Trace] {} #{} right after the preparation: visible bodies - upper {} | lower {}", kKind[a_s.kind], a_s.id,
					SceneUtil::VisibleBodyReport(a_s.rbV, SceneUtil::Body3D(victim)), copy ? SceneUtil::VisibleBodyReport(a_s.rbC, copy->Get3D()) : std::string("-"));
				logger::info("[Joints] {} #{} right after the preparation: upper {} || lower {}", kKind[a_s.kind], a_s.id,   // [v49h48h]
					SceneUtil::LiveConstraintReport(a_s.rbV, SceneUtil::Body3D(victim), &a_s.rbC),
					copy ? SceneUtil::LiveConstraintReport(a_s.rbC, copy->Get3D(), &a_s.rbV) : std::string("-"));
			}
		}
		// [v49h45] between the preparation and the cut the game may put the remnant back on a colliding layer (its own post-load
		// ragdoll setup) - the same guard the live halves get, every tick until the cut
		if (a_s.phase == 1) {
			auto g = [&](SceneUtil::RagdollBackup& a_b, RE::NiAVObject* a_root, const char* a_what) {
				const auto f = SceneUtil::GuardRagdoll(a_b, a_root);
				if (!f.empty()) {
					logger::info("[Restore] {} #{}: {} guarded before the cut: {}", kKind[a_s.kind], a_s.id, a_what, f);
				}
			};
			g(a_s.rbV, SceneUtil::Body3D(victim), "upper");
			if (copy) g(a_s.rbC, copy->Get3D(), "lower");
			// [v49h48e] test 12/15 15:27:12 (second load of the same save, split #33): the engine reset three hidden remnant bodies of
			// the upper half to their full mass 0.11 s after the preparation ('NPC L Thigh' / 'NPC L Calf' 1/mass 16.7 -> 0.111 = 9 kg,
			// 'NPC L Foot' still 0.09 kg) - the MassGuard of the live halves only starts with the cut, 1.4 s later. A 9 kg calf on a 0.09 kg
			// foot: 0.16 s later the thigh moved at 11314 u/s, at the cut the upper half was 1100 u up (RUNAWAY GUARD, 1500 u travel).
			// The same guard from the preparation on.
			{
				RE::NiAVObject* r3v = SceneUtil::Body3D(victim);
				RE::NiAVObject* r3c = copy ? copy->Get3D() : nullptr;
				for (int k = 0; k < 2; ++k) {
					if (k == 1 && !copy) {
						break;
					}
					auto& bk = k == 0 ? a_s.rbV : a_s.rbC;
					auto& tw = k == 0 ? a_s.rbC : a_s.rbV;
					std::string names;
					const int kept = SceneUtil::KeepKeyMass(bk, k == 0 ? r3v : r3c, copy ? &tw : nullptr, k == 0 ? r3c : r3v, a_s.massLogs < 8 ? &names : nullptr);
					if (kept && a_s.massLogs < 8) {
						++a_s.massLogs;
						logger::info("[MassGuard] {} #{} +{:.2f} s after the preparation (before the cut): {} half: {} hidden body(ies) changed by the engine - kept light (mass / {:.0f}):{}",
							kKind[a_s.kind], a_s.id, std::chrono::duration<float>(now - a_s.phaseAt).count(), k == 0 ? "upper" : "lower", kept,
							bk.keyMassDiv * bk.sevMassDiv, names);
					}
				}
			}
		}
		if (a_menuOpen) {
			return 0;
		}
		if (a_s.settledFrom == Clock::time_point{}) {
			a_s.settledFrom = now;
		}
		const float age = std::chrono::duration<float>(now - a_s.settledFrom).count();
		// a dead body is in its ragdoll once its cell is in the physics world; 4 s more is the most it waits for that
		if (age < std::clamp(Settings::Get().restoreDelay, 0.0f, 10.0f) || (!ragOk && age < 4.0f)) {
			return 0;
		}
		if (!ragOk) {
			logger::info("[Restore] {} #{}: ragdoll state not reported after {:.1f} s (victim {} / copy {}) - cut anyway", kKind[a_s.kind], a_s.id, age, ragV, ragC);
		}
		if (a_s.kind == SavedSplit::kStab) {
			// [v49h39] the body may come back carrying the first stab's edits (RaceMenu rebuilds bodies from a copy of our cut): clean data first
			const auto purged = Geo::PurgeStale(victim, SceneUtil::Body3D(victim));   // [v49h41]
			const auto healed = Geo::HealActor(victim, SceneUtil::Body3D(victim));
			logger::info("[Restore] stabbed corpse #{} ({:08X}): mesh heal before the slit: {}{}", a_s.id, a_s.victim, healed.empty() ? "nothing to heal (or no clean snapshot)" : healed,
				purged.empty() ? std::string() : " | " + purged);
			StabEntry e;
			e.id = _nextId++;
			e.victim = victim->GetHandle();
			e.ref = static_cast<RE::TESObjectREFR*>(victim)->GetHandle();
			e.t0 = now;
			e.applyAt = now;
			e.horiz = a_s.stabHoriz;
			e.hitWeapon = a_s.stabWeapon;
			e.gemState = 1;        // the gems / the fill's floor mark came out the first time
			e.contentsState = 1;
			e.fluidFloor[0].done = e.fluidFloor[1].done = true;
			e.restored = true;
			Geo::SnapshotClean(victim, SceneUtil::Body3D(victim));
			_stabs.push_back(std::move(e));
			_hasWork = true;
			logger::info("[Restore] stabbed corpse #{} -> #{} ({:08X}): {} slit opened again where it lies", a_s.id, _nextId - 1, a_s.victim, a_s.stabHoriz ? "ACROSS" : "DOWN");
			return 1;
		}
		// [v49h39] phase 0: clean meshes, ragdolls severed and put back in their pose from the save; phase 1 (the skeleton has followed
		// the bodies): the cut, the organs in their body space, the half's bookkeeping
		if (a_s.phase == 0) {
			a_s.prepWhen = std::format("{:.2f} s after the loading menu (ragdoll state not reported)", age);
			PrepareRestore(a_s, victim, copy);
			a_s.phase = 1;
			a_s.phaseAt = now;
			return 0;
		}
		if (now - a_s.phaseAt < std::chrono::milliseconds(350)) {
			return 0;
		}
		// [v49h43] prepared early (maybe under the loading menu): the game may have rebuilt a ragdoll since - then prepare again
		{
			const bool liveV = SceneUtil::BackupLive(a_s.rbV, SceneUtil::Body3D(victim));
			const bool liveC = !copy || SceneUtil::BackupLive(a_s.rbC, copy->Get3D());
			if (!liveV || !liveC) {
				logger::info("[Restore] {} #{}: ragdoll rebuilt since the preparation ({}) - victim {} / copy {} - prepared again", kKind[a_s.kind], a_s.id, a_s.prepWhen,
					liveV ? "same" : "rebuilt", liveC ? "same" : "rebuilt");
				// the one still live gets its joints / filters back first (it is severed again below); a rebuilt one has nothing of ours
				if (liveV) SceneUtil::RestoreRagdoll(a_s.rbV, SceneUtil::Body3D(victim)); else a_s.rbV = {};
				if (copy && liveC) SceneUtil::RestoreRagdoll(a_s.rbC, copy->Get3D()); else a_s.rbC = {};
				a_s.prepWhen = std::format("again, {:.2f} s after the loading menu", age);
				PrepareRestore(a_s, victim, copy);
				a_s.phaseAt = now;
				return 0;
			}
		}
		// [v49h69] a whole-half cut already ran in this tick (another restore, a re-cut, a split): this one waits for a later tick
		if (Geo::HeavyDefer(a_s.heavyWaitFrom, now)) {
			return 0;
		}
		if (Settings::Get().liftSunkHalves) {
			// [v49h73] see SceneUtil::LiftHalfAboveFloor (user 12/25 09:10: a midline half restored half in the ground)
			auto* cell = victim->GetParentCell();
			std::string lv, lc;
			const float dv = SceneUtil::LiftHalfAboveFloor(a_s.rbV, SceneUtil::Body3D(victim), cell, a_s.z0V, 15.0f, &lv);
			const float dc = copy ? SceneUtil::LiftHalfAboveFloor(a_s.rbC, copy->Get3D(), copy->GetParentCell(), a_s.z0C, 15.0f, &lc) : 0.0f;
			if (dv > 0.0f || dc > 0.0f) {
				logger::info("[Restore] {} #{}: SUNK before the cut - upper {} | lower {}", kKind[a_s.kind], a_s.id, lv, copy ? lc : std::string("-"));
			}
		}
		const bool ok = a_s.kind == SavedSplit::kPair ? RestorePair(a_s, victim, copy) : RestoreCorpse(a_s, victim);
		if (!ok) {
			return giveUp("the cut failed (see the lines above)");
		}
		return 1;
	}

	void Splitter::PrepareRestore(SavedSplit& a_s, RE::Actor* a_victim, RE::Actor* a_copy)
	{
		auto& cfg = Settings::Get();
		auto* v3 = SceneUtil::Body3D(a_victim);
		auto* c3 = a_copy ? a_copy->Get3D() : nullptr;
		// 1. clean meshes. Game 12/14 01:46: restored halves #6 / #7 were cut from bodies that already carried OUR first cut's weights
		//    (upper reweight 0, lower 14597 / 18436 = every vertex onto the spine: rigid straight legs, the feet - own shapes on the foot
		//    bones - lying apart); #8, whose body came back clean, matched its first cut exactly (12930 / 5884 both times). RaceMenu
		//    rebuilds bodies from a copy of our cut (12/01 09:50 note, Heal). The victim's clean snapshot heals both halves (same meshes).
		const auto pv = Geo::PurgeStale(a_victim, v3);   // [v49h41] orphaned BSF_* nodes of the cut before the load (safety net)
		const auto pc = a_copy ? Geo::PurgeStale(a_copy, c3) : std::string();
		if (!pv.empty() || !pc.empty()) {
			logger::info("[Restore] #{}: before the cut - victim {} | copy {}", a_s.id, pv.empty() ? "clean" : pv, pc.empty() ? "clean" : pc);
		}
		const auto hv = Geo::HealActor(a_victim, v3);
		const auto hc = a_copy ? Geo::HealActor(a_copy, c3, a_victim) : std::string();
		// 2. ragdolls severed exactly as at the split (the hidden remnant inert), then 3. every body back where the save had it
		auto* cell = a_victim->GetParentCell();
		auto* world = cell ? cell->GetbhkWorld() : nullptr;
		const bool sagSplit = a_s.plane.sagittal;
		const std::string& sevRoot = sagSplit ? std::string("|sagittal") : cfg.upperRagdollRoot;
		{   // [v49h47] see SceneUtil::ReaddStrayBodies
			const auto rv = SceneUtil::ReaddStrayBodies(v3, world);
			const auto rc = a_copy ? SceneUtil::ReaddStrayBodies(c3, world) : std::string();
			if (!rv.empty() || !rc.empty()) {
				logger::info("[Restore] #{}: ragdoll bodies out of the world put back - victim{} | copy{}", a_s.id, rv.empty() ? " none" : rv, rc.empty() ? " none" : rc);
			}
		}
		const int unparked = SceneUtil::UnparkAfterLoad(a_victim) + (a_copy ? SceneUtil::UnparkAfterLoad(a_copy) : 0);   // [v49h47]
		{   // [v49h47] see SceneUtil::ZeroMass
			std::string nv, nc;
			const int rv = a_copy ? SceneUtil::RepairZeroMass(v3, c3, nv) : 0;
			const int rc = a_copy ? SceneUtil::RepairZeroMass(c3, v3, nc) : 0;
			if (!nv.empty() || !nc.empty()) {
				logger::info("[Restore] #{}: ragdoll bodies with infinite mass (1/mass 0) given their twin's mass - victim {}:{} | copy {}:{}", a_s.id, rv, nv, rc, nc);
			}
		}
		SceneUtil::SetHiddenTuning(cfg.hiddenDamping, cfg.hiddenGravity);
		const auto s1 = SceneUtil::SeverRagdoll(v3, sevRoot, true, world, 0, cfg.hiddenMassDivisor, cfg.jointMode, a_s.rbV);
		std::string rag = std::format("upper[{}]", s1.text);
		if (a_copy) {
			const std::uint32_t group = (cfg.halvesCollide && !sagSplit) ? 0 : SceneUtil::RagdollGroup(v3);
			const auto s2 = SceneUtil::SeverRagdoll(c3, sevRoot, false, world, group, cfg.hiddenMassDivisor, cfg.jointMode, a_s.rbC);
			rag += std::format(" lower[{}]", s2.text);
		}
		// [v49h42] game 12/14 03:22: hunter #18's lower half came back UNDER the floor (its copy's reference at z -171) and already
		// falling; the h41 limit (150 u) then left it there ('NPC R Foot' 464 u from its saved pose) and it flew about. The saved pose
		// is where the half lay: the visible bodies go back to it however far (Restore.fPoseMaxMove 0 = no limit), the hidden remnant
		// with the cut body - only a saved pose that is not one body (visible bodies spread over more than 300 u) is not used.
		// [v49h41] game 12/14 02:47: lower #86 was put back to its saved pose by up to 452 u (every body, the hidden remnant too) - 3 s
		// later its cut body rose at 4658 u/s (RUNAWAY GUARD) and the half flew about. Now the visible bodies take the saved pose and the
		// hidden remnant is carried rigidly with the cut body (SceneUtil::ApplyPoseHalf); a half whose visible bodies lie farther than
		// Restore.fPoseMaxMove from the saved pose keeps the load's pose (all or nothing)
		const float lim = std::max(0.0f, cfg.restorePoseMaxMove);
		SceneUtil::PoseApplyInfo iv, ic;
		const int nv = SceneUtil::ApplyPoseHalf(a_s.rbV, v3, a_s.poseV, lim, iv);
		const int nc = a_copy ? SceneUtil::ApplyPoseHalf(a_s.rbC, c3, a_s.poseC, lim, ic) : 0;
		auto note = [&](const char* a_half, int a_n, const SceneUtil::PoseApplyInfo& a_i) {
			if (a_n == -2) {
				return std::format("{} NOT moved (its saved visible bodies spread {:.0f} u - not one body lying somewhere: keeps the load's pose)", a_half, a_i.savedSpread);
			}
			if (a_n < 0) {
				return std::format("{} NOT moved ('{}' would go {:.1f} u > {:.0f}: keeps the load's pose)", a_half, a_i.farthest, a_i.maxMove, lim);
			}
			return std::format("{} {} visible bodies (moved up to {:.1f} u, '{}'){}{}", a_half, a_n, a_i.maxMove, a_i.farthest,
				a_i.hiddenFromSave ? std::format(", {} hidden at their saved place", a_i.hidden) :
				a_i.noAnchor       ? std::string(", hidden remnant left (no anchor)") : std::format(", {} hidden carried with the cut body", a_i.hidden),
				a_i.missing ? std::format(", {} missing", a_i.missing) : std::string()) +
			       (a_i.carried ? std::format(", {} more carried with the anchor:{}", a_i.carried, a_i.carriedNames) : std::string());
		};
		a_s.prepNote = std::format("{}pose from the save: {}{}", unparked ? std::format("{} parked remnant body(ies) back first | ", unparked) : std::string(),
			note("upper", nv, iv), a_copy ? ", " + note("lower", nc, ic) : std::string());
		// [v49h45] the remnant goes non-colliding (passive keyframe) now, not at the cut 1.3 s later: from the sever to the cut it was
		// on the world-only layer, and a remnant lying in the floor was pushed out of it with the half on its joint (game 12/14 12:51:
		// lower halves 470-1327 u off before the cut, RUNAWAY #14 / #16 at 7262 / 6701 u/s)
		if (cfg.hiddenKeyframe) {
			const int ku = SceneUtil::StartKeyframe(a_s.rbV, cfg.hiddenKeyframeMassDivisor, cfg.keyframePassive, cfg.keyframePassiveDamping);
			const int kl = a_copy ? SceneUtil::StartKeyframe(a_s.rbC, cfg.hiddenKeyframeMassDivisor, cfg.keyframePassive, cfg.keyframePassiveDamping) : 0;
			a_s.prepNote += std::format(" | remnant non-colliding at once (keyframe: upper {} / lower {})", ku, kl);
		}

		if (a_s.poseV.empty()) {
			a_s.prepNote = "no pose in the save (made before v49h39): the bodies stay where the load put them";
		}
		logger::info("[Restore] {} #{} prepared ({}): meshes healed - victim {} | copy {} || ragdoll severed {} || {}", a_s.kind == SavedSplit::kPair ? "split" : "corpse",
			a_s.id, a_s.prepWhen, hv.empty() ? "nothing to heal (or no clean snapshot)" : hv, a_copy ? (hc.empty() ? "nothing to heal" : hc) : std::string("-"), rag, a_s.prepNote);
	}

	void Splitter::UndoPrepare(SavedSplit& a_s)
	{
		if (a_s.phase != 1) {
			return;
		}
		auto* v = RE::TESForm::LookupByID<RE::Actor>(a_s.victim);
		auto* c = a_s.copy ? RE::TESForm::LookupByID<RE::Actor>(a_s.copy) : nullptr;
		const int a = SceneUtil::RestoreRagdoll(a_s.rbV, v ? SceneUtil::Body3D(v) : nullptr);
		const int b = SceneUtil::RestoreRagdoll(a_s.rbC, c ? c->Get3D() : nullptr);
		a_s.phase = 0;
		logger::info("[Restore] #{}: preparation undone - ragdoll joints / filters back (victim {}, copy {})", a_s.id, a, b);
	}

	bool Splitter::RestoreCorpse(SavedSplit& a_s, RE::Actor* a_victim)
	{
		auto& cfg = Settings::Get();
		auto* v3 = SceneUtil::Body3D(a_victim);
		Geo::SnapshotClean(a_victim, v3);
		auto up = std::make_unique<Geo::ActorCut>();
		up->actor = a_victim->GetHandle();
		up->keep = Geo::Keep::kUpper;
		up->plane = a_s.plane;
		up->organScenario = a_s.organScenario;
		if (!Geo::Apply(*up)) {
			logger::warn("[Restore] corpse ({:08X}): the upper cut failed: {}", a_s.victim, up->summary);
			Geo::Restore(*up);
			return false;
		}
		Corpse k;
		k.victimRagdoll = std::move(a_s.rbV);   // [v49h39] severed and posed in PrepareRestore
		a_s.phase = 0;
		const float off = SceneUtil::PoseOffset(v3, a_s.poseV);
		int kf = 0;
		if (cfg.hiddenKeyframe) {
			kf = k.victimRagdoll.keyframe ? -1 : SceneUtil::StartKeyframe(k.victimRagdoll, cfg.hiddenKeyframeMassDivisor, cfg.keyframePassive, cfg.keyframePassiveDamping);   // [v49h45]
		}
		logger::info("[Restore] corpse ({:08X}, its lower half had been cleaned up): upper half cut again where it lies | {} | {} - off it now by {:.1f} u | hidden keyframe {} bodies",
			a_s.victim, up->summary, a_s.prepNote, off, kf);
		if (a_s.plane.sagittal) {
			SwingProbe::MarkMidline(a_victim->GetFormID());   // [v36d]
		}
		k.upper = std::move(up);
		k.victimId = a_s.victim;   // [v49h72]
		_corpses.push_back(std::move(k));
		while (_corpses.size() > 16) {
			_corpses.pop_front();
		}
		return true;
	}

	bool Splitter::RestorePair(SavedSplit& a_s, RE::Actor* a_victim, RE::Actor* a_copy)
	{
		auto& cfg = Settings::Get();
		const auto t0 = std::chrono::steady_clock::now();
		auto* victim3D = SceneUtil::Body3D(a_victim);
		auto* copy3D = a_copy->Get3D();
		const std::uint32_t id = _nextId++;
		logger::info("[Restore] split #{} -> #{}: victim {:08X} + copy {:08X}, plane fraction {:.2f} tilt {:.1f} roll {:.1f} offset {:.1f}{} | organ scenario {} | "
					 "organ places waiting: {}", a_s.id, id, a_s.victim, a_s.copy, a_s.plane.fraction, a_s.plane.tiltDeg, a_s.plane.rollDeg, a_s.plane.offset,
			a_s.plane.sagittal ? " sagittal" : "", a_s.organScenario, OrganChains::Get().CarryCount());
		// the same preparation as kAssemble, without the pose copy / placing / kill: both bodies already lie where the save put them
		if (cfg.copyNodeScales) {
			std::string ns;
			if (const int n = SceneUtil::MirrorNodeScales(victim3D, copy3D, &ns); n > 0) {
				logger::info("[Restore #{}] copy took the victim's skeleton scales on {} node(s)", id, n);
			}
		}
		auto sources = (cfg.useVictimShapes && !a_s.lowerOwnBody) ? Geo::CaptureSources(victim3D) : nullptr;
		Geo::SnapshotClean(a_victim, victim3D);
		auto up = std::make_unique<Geo::ActorCut>();
		up->actor = a_victim->GetHandle();
		up->keep = Geo::Keep::kUpper;
		up->plane = a_s.plane;
		up->organScenario = a_s.organScenario;
		auto lo = std::make_unique<Geo::ActorCut>();
		lo->actor = a_copy->GetHandle();
		lo->keep = Geo::Keep::kLower;
		lo->plane = a_s.plane;
		lo->sources = sources;
		lo->organScenario = a_s.organScenario;
		if (a_s.plane.sagittal) {   // [v49h63] see kAssemble
			lo->sagOutline = std::make_shared<std::vector<RE::NiPoint3>>();
			up->sagOutline = lo->sagOutline;
		}
		{
			std::string sh;
			if (const int n = Geo::MoveHipSheaths(victim3D, copy3D, sh); n > 0) {
				logger::info("[Restore #{}] {} hip sheath piece(s) moved to the lower half again", id, n);
			}
		}
		const bool okLower = Geo::Apply(*lo);
		const bool okUpper = okLower && Geo::Apply(*up);
		if (!okLower || !okUpper) {
			logger::warn("[Restore #{}] cut failed (lower {} / upper {}): {} | {}", id, okLower, okUpper, lo->summary, up->summary);
			Geo::Restore(*up);
			Geo::Restore(*lo);
			return false;
		}
		if (auto* c3 = a_copy->Get3D()) {
			c3->SetAppCulled(false);   // a lower half again
		}
		a_copy->SetActivationBlocked(true);   // no looting the copy (item duplication), as at the split
		if (const auto fix = UnchainTempBase(a_victim, a_copy); !fix.empty()) {   // [v49h40] a copy from an older save: the next save is clean
			logger::info("[Restore #{}] copy {:08X}: points at plugin forms only now -{}", id, a_copy->GetFormID(), fix);
		}
		{
			std::string names;
			if (const int ms = SceneUtil::MirrorBoneCuts(victim3D, a_copy->Get3D(), &names); ms > 0) {
				logger::info("[Restore #{}] copy bones scaled like the victim's (gore-mod limb cut): {}{}", id, ms, names);
			}
		}
		Active a;
		a.id = id;
		a.restored = true;
		a.victimId = a_s.victim;   // [v49h72]
		a.copyId = a_copy->GetFormID();   // [v49h73]
		a.copyBase = StableBase(a_copy);
		_copyBases[a.copyId] = a.copyBase;
		{
			// [v49h74] user 12/25 12:01 (photos: looting a cut-again bandit took the armour off the upper half only - the lower half kept its
			// trousers / greaves, a man's penis showing through them; the same on a midline pair). Log: every pair of the test had been cut
			// again after a load (game restarts 11:44 / 11:49), and each loot gave "[Loot #8] victim worn changed -> lower half: taken off - |
			// put on ''" - nothing taken off, only SOS's schlong put on. The list of what the copy wears for its victim (_copyWear) is filled
			// at the split only and is not in the save: after a load it was empty, so nothing the victim lost was taken off the copy. A pair
			// cut again now gets it back from what the copy wears (Next-Gen Decapitations' pieces stay the half's own); the first loot sync
			// then also takes off what the victim lost while the pair was away.
			auto& wear = _copyWear[a.copyId];
			if (wear.empty()) {
				std::string names;
				for (const auto wid : WornArmor(a_copy)) {
					auto* armor = RE::TESForm::LookupByID<RE::TESObjectARMO>(wid);
					if (!armor || IsNgdItem(armor)) {
						continue;
					}
					wear.push_back(wid);
					if (names.size() < 400) names += std::format(" '{}'", armor->GetName());
				}
				logger::info("[Restore #{}] copy {:08X}: loot mirror list rebuilt from what it wears ({} item(s)):{}", id, a.copyId, wear.size(), names.empty() ? " -" : names);
			}
		}
		a.copy = static_cast<RE::TESObjectREFR*>(a_copy)->GetHandle();
		const bool sagSplit = a_s.plane.sagittal;
		a.victimRagdoll = std::move(a_s.rbV);   // [v49h39] severed and posed in PrepareRestore
		a.copyRagdoll = std::move(a_s.rbC);
		a_s.phase = 0;
		std::string rag = std::format("{} - off it now by upper {:.1f} u / lower {:.1f} u", a_s.prepNote, SceneUtil::PoseOffset(victim3D, a_s.poseV),
			SceneUtil::PoseOffset(a_copy->Get3D(), a_s.poseC));
		if (cfg.hiddenKeyframe) {
			// [v49h45] already started in PrepareRestore (a second start would scale the remnant's mass twice)
			const int ku = a.victimRagdoll.keyframe ? -1 : SceneUtil::StartKeyframe(a.victimRagdoll, cfg.hiddenKeyframeMassDivisor, cfg.keyframePassive, cfg.keyframePassiveDamping);
			const int kl = a.copyRagdoll.keyframe ? -1 : SceneUtil::StartKeyframe(a.copyRagdoll, cfg.hiddenKeyframeMassDivisor, cfg.keyframePassive, cfg.keyframePassiveDamping);
			rag += std::format(" | hidden keyframe: upper {} / lower {} bodies (-1 = since the preparation)", ku, kl);
		}
		a.upper = std::move(up);
		a.lower = std::move(lo);
		const auto now = Clock::now();
		// an old split: no guard window, no kicks / spin / launch caps, not laid down or pushed apart again, nothing dropped / poured again
		a.t0 = now - std::chrono::seconds(120);
		// [v49h45] the physics guard runs after a load too. Game 12/14 13:02: restored #10 / #17 had 8 hidden bodies of the upper
		// half back on a colliding layer (32: pelvis / legs - inside the copy's visible lower half) from the cut-again frame on, never
		// put back (guardUntil = now switched the guard off for restored splits): the copies' lower halves were shoved through the
		// floor (Pelvis z -323 / -349 one second after the cut, refs at z -96 / -111) and ran away 20 s later (3457 / 7296 u/s)
		a.guardUntil = now + std::chrono::milliseconds(static_cast<long long>(std::max(cfg.guardSeconds, 10.0f) * 1000.0f));
		a.recordUntil = now;
		a.spinUntil = now;
		a.launchUntil = now;
		a.layDone = true;
		a.layReported = true;
		a.apartDone = true;
		a.laySource = "restored";
		a.expire = now + std::chrono::milliseconds(static_cast<long long>(cfg.cleanupSeconds * 1000.0f));
		a.massRatio = SceneUtil::MassRatio(a.victimRagdoll);
		a.gemState = 1;
		a.contentsState = 1;
		a.colonState = 2;
		a.fluidFloor[0].done = a.fluidFloor[1].done = true;
		a.bellyFollowKeep = a_s.bellyKeep;
		a.bellyFollowFloor = a_s.bellyFloor;
		RememberCut(a, a_s.plane);   // the pool's spots out of the open end
		// the floor pool once more (pools are not in a save: EBT decals never, DBF's pool refs carry kRefPermanentlyDeleted - DBF Core/Main.hpp),
		// in its settled shape: the EBT still sets only / DBF with a near-zero growth time
		std::string pools = "off";
		if (cfg.restorePools) {
			const int nPts = std::clamp(cfg.lowerPoolPoints, 1, 6);
			pools.clear();
			if (cfg.lowerPool) {
				a.poolLeft = nPts;   // 'last' from the first step: one still pool per spot
				a.poolSet = std::clamp(a_s.poolSet, 0, 3);
				a.poolNext = now + std::chrono::milliseconds(300);
				pools += "lower";
			}
			if (cfg.upperPool) {
				a.upPool.left = nPts;
				a.upPool.set = std::clamp(a_s.upPoolSet, 0, 3);
				a.upPool.next = now + std::chrono::milliseconds(420);
				pools += pools.empty() ? "upper" : " + upper";
			}
			if (pools.empty()) pools = "pools off in the INI";
		}
		_copies.insert(a_copy->GetFormID());
		_processed.insert(a_victim->GetFormID());
		SceneUtil::KeepCreated(a_copy, "restored split copy");
		if (sagSplit) {   // [v36d] halves of a midline split: no DF / Next-Gen cut on them (the pre-load cleared these marks)
			SwingProbe::MarkMidline(a_victim->GetFormID());
			SwingProbe::MarkMidline(a_copy->GetFormID());
		}
		logger::info("[Restore #{}] cut again in {:.1f} ms: upper {} | lower {} | physics {} | floor pool: {} | organs: ropes / chains now {}", id,
			std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count(), a.upper->summary, a.lower->summary, rag, pools,
			OrganChains::Get().Count());
		_active.push_back(std::move(a));
		_hasWork = true;
		return true;
	}

	// [v49h48o] user 12/17 05:31: "instead of the death motion mod, fall as a ragdoll along the blow". Physics.bRagdollDeaths gives
	// every NPC the game's ragdoll death (ModGuards::ApplyRagdollDeaths); a kill that is split already gets the blow's momentum
	// (CaptureHit -> DeathPush / HitImpulse). A melee kill that is NOT split now gets the same: the killing blow read the same way
	// (Precision contact point + blade speed, weapon weight) and the whole momentum (no cut takes a share) given to the ragdoll once
	// it is dynamic. A death the split / stab path takes over (queued in the same event) is left to it.
	void Splitter::QueueDeathPush(RE::Actor* a_victim, const std::string& a_swing)
	{
		auto& cfg = Settings::Get();
		if (!a_victim || !cfg.hitPhysics || !cfg.ragdollDeathPush || !cfg.blowMomentum || a_victim->IsPlayerRef() || IsCopy(a_victim->GetFormID()) ||
			a_victim->IsInKillMove() || _deathPushes.size() > 24) {
			return;
		}
		auto* race = a_victim->GetRace();
		if (!race || !race->HasKeywordString("ActorTypeNPC")) {
			return;   // creatures keep their own death idles (the ragdoll idle is the character behaviour's)
		}
		auto job = std::make_unique<Job>();
		job->id = 900000 + _nextPushId++;
		job->victim = a_victim->GetHandle();
		job->t0 = job->tStage = Clock::now();
		job->corpse = false;
		CaptureHit(*job, a_victim, a_swing);
		auto* weap = job->hitWeaponForm ? RE::TESForm::LookupByID<RE::TESObjectWEAP>(job->hitWeaponForm) : nullptr;
		if (!job->hitValid || job->blowImpulse <= 0.0f || !weap || !weap->IsMelee()) {
			logger::info("[DeathPush #{}] {:08X} '{}': no push ({})", job->id, a_victim->GetFormID(), a_victim->GetDisplayFullName(),
				!weap ? "no killing weapon" : !weap->IsMelee() ? "not a melee weapon" : "no blow direction / momentum");
			return;
		}
		// DeathPush gives (1 - fBlowCutShare) of the momentum (the rest goes to the cut faces of a split) - no cut here: all of it
		const float keep = std::max(0.05f, 1.0f - std::clamp(cfg.blowCutShare, 0.0f, 1.0f));
		job->blowImpulse /= keep;
		logger::info("[DeathPush #{}] {:08X} '{}' queued: {:.1f} kg m/s along ({:+.2f},{:+.2f},{:+.2f}) ({})", job->id, a_victim->GetFormID(),
			a_victim->GetDisplayFullName(), job->blowImpulse * keep, job->hitDir3.x, job->hitDir3.y, job->hitDir3.z, job->hitSource);
		_deathPushes.push_back(std::move(job));
	}

	void Splitter::TickDeathPushes()
	{
		if (_deathPushes.empty()) return;
		std::erase_if(_deathPushes, [this](std::unique_ptr<Job>& j) {
			auto v = j->victim.get();
			auto* a = v.get();
			if (!a || !a->Get3D() || _processed.contains(a->GetFormID())) {
				return true;   // gone, or split / stabbed after all (that path pushes)
			}
			++j->ticks;
			if (j->ticks < 2) return false;   // a split queued in the same death event shows up in _processed by now
			if (!a->IsDead()) return j->ticks > 90;
			if (!a->IsInRagdollState()) {
				if (j->ticks == 30) logger::info("[DeathPush #{}] {:08X}: not a ragdoll after 30 ticks (a death animation?) - waiting", j->id, a->GetFormID());
				return j->ticks > 120;
			}
			if (DeathPush(*j, a)) return true;
			return ++j->deathPushTries > 40;
		});
	}

	void Splitter::Advance(Job& a_job, Stage a_next, const char* a_label, int a_wait)
	{
		a_job.timings.push_back(std::format("{} {:.1f}ms/{}t", a_label, MsSince(a_job.tStage), a_job.ticks));
		a_job.stage = a_next;
		a_job.ticks = 0;
		a_job.waitTicks = a_wait;
		a_job.tStage = Clock::now();
	}

	void Splitter::Fail(Job& a_job, const char* a_why)
	{
		logger::warn("[Split #{}] failed at stage {}: {}", a_job.id, static_cast<int>(a_job.stage), a_why);
		Report(std::format("분할 #{} 실패: {}", a_job.id, a_why));
		if (a_job.gashPick) {   // [v49h48n B]
			if (auto* par = a_job.gashPick->parent) par->DetachChild(a_job.gashPick.get());
			a_job.gashPick.reset();
		}
		RestoreVictim(a_job.upper, a_job.victimRagdoll, "failed split");
		if (auto copy = a_job.copy.get()) {
			DeleteCopy(copy.get(), a_job.copyRagdoll);
		}
		a_job.stage = Stage::kFailed;
	}

	void Splitter::Step(Job& a_job)
	{
		auto& cfg = Settings::Get();
		auto victimPtr = a_job.victim.get();
		auto* victim = victimPtr.get();
		if (!victim || !SceneUtil::Body3D(victim)) {
			Fail(a_job, "victim unloaded");
			return;
		}
		++a_job.ticks;

		// [12/04 v33w] choice A (user 03:11): a death that is split does not play its death animation (this mod list always
		// plays one: Random Death Animation's 100AnimDeath.esp) - the victim gets the "Ragdoll" event, the one the game's own
		// Ragdoll death idle sends (IDLE 000AB7B8, ENAM "Ragdoll"), so the blow's physics can act on it. Not during a kill move.
		if (cfg.hitPhysics && cfg.skipDeathAnim && !a_job.ragdollAsked && a_job.stage != Stage::kWaitDeath && a_job.ticks >= 4 && victim->IsDead() &&
			!victim->IsInRagdollState() && !victim->IsInKillMove()) {
			a_job.ragdollAsked = true;
			const bool sent = victim->NotifyAnimationGraph("Ragdoll");
			logger::info("[Hit #{}] the victim is dead but not a ragdoll yet (death animation) at tick {} -> \"Ragdoll\" sent to its graph: {}", a_job.id, a_job.ticks,
				sent ? "accepted" : "not accepted");
		}
		// a forced kill (tester) moved nothing: the blow's push on the whole body, once, as soon as its ragdoll is dynamic
		// [v33z] momentum model: every split death (game 07:56: a real kill left the body with 59 u/s, not along the blow, 212 u/s down)
		if (cfg.hitPhysics && !a_job.deathPushDone && a_job.hitValid &&
			(cfg.blowMomentum ? a_job.blowImpulse > 0.0f : (a_job.forcedKill && cfg.deathPushSpeed > 0.0f)) && victim->IsDead() && victim->IsInRagdollState()) {
			if (DeathPush(a_job, victim) || ++a_job.deathPushTries > 40) {
				a_job.deathPushDone = true;
			}
		}

		switch (a_job.stage) {
		case Stage::kWaitDeath:
			{
				// Same rule as decapitation mods: only an actor the game has really killed is split. If another mod keeps
				// it alive (essential, protected, bleedout, "defeat" style mods), nothing is cut and nothing is spawned.
				if (victim->IsDead()) {
					Advance(a_job, Stage::kSpawn, "death");
				} else if (a_job.ticks > cfg.deathWaitFrames) {
					Fail(a_job, "victim did not die (kept alive by the game or another mod) - nothing changed");
				}
				return;
			}

		case Stage::kSpawn:
			{
				if (cfg.gashOnDeath && a_job.stage == Stage::kSpawn && !a_job.gashPick) {
					const auto t = Clock::now();
					const auto r = PlayGash(victim, a_job.plane, a_job.hitDir3, a_job.hitWeaponForm, a_job.gashPick);
					logger::info("[Gash #{}] wound at the death ({:.1f} ms after the start, {:.2f} ms): {}", a_job.id, MsSince(a_job.t0), MsSince(t), r);
				}
				// [v49h24] Sagittal.bDropHelmet: the victim's headgear comes off before anything is cut or copied - it falls to the ground
				// at the head, the copy (left half) is dressed only in what is still worn, and the head is cut without it (hair under it shows)
				if (a_job.plane.sagittal && cfg.sagDropHelmet) {
					RE::NiPoint3 at = victim->GetPosition();
					at.z += 110.0f;
					if (auto* root = victim->Get3D()) {
						if (auto* head = root->GetObjectByName("NPC Head [Head]")) {
							at = head->world.translate;
						}
					}
					std::string dropped;
					std::vector<std::pair<RE::TESObjectARMO*, RE::ExtraDataList*>> heads;
					for (auto& [obj, data] : victim->GetInventory([](RE::TESBoundObject& o) { return o.IsArmor(); })) {
						if (!data.second || !data.second->IsWorn()) continue;
						auto* armor = obj->As<RE::TESObjectARMO>();
						std::string why;
						if (!IsHeadgear(armor, &why)) continue;
						RE::ExtraDataList* xl = nullptr;
						if (data.second->extraLists) {
							for (auto* x : *data.second->extraLists) {
								if (x && x->HasType(RE::ExtraDataType::kWorn)) { xl = x; break; }
							}
						}
						heads.emplace_back(armor, xl);
						dropped += std::format(" '{}' {:08X} ({})", armor->GetName(), armor->GetFormID(), why);
					}
					int k = 0;
					for (auto& [armor, xl] : heads) {
						// a little apart from each other and off the cut line, so two pieces (helmet + circlet) do not start inside each other
						const float side = (k % 2 == 0 ? 1.0f : -1.0f) * cfg.sagHelmetDropSide;
						RE::NiPoint3 p{ at.x + side, at.y, at.z + cfg.sagHelmetDropLift + 4.0f * static_cast<float>(k) };
						victim->RemoveItem(armor, 1, RE::ITEM_REMOVE_REASON::kDropping, xl, nullptr, &p, nullptr);
						++k;
					}
					if (k > 0) {
						logger::info("[Split #{}] sagittal: headgear taken off and dropped at the head ({:.0f},{:.0f},{:.0f}):{}", a_job.id, at.x, at.y, at.z, dropped);
					}
				}
				if (cfg.copyCheck) {
					logger::info("[CopyCheck #{}] victim {:08X} '{}' before the copy: {}", a_job.id, victim->GetFormID(), victim->GetDisplayFullName(), ActorLook(victim));
				}
				std::string baseWhy;
				auto* copyBase = CopyBaseFor(victim, baseWhy);   // [v49h48m] not a new roll of the victim's leveled list
				auto copyRef = victim->PlaceObjectAtMe(copyBase, false);
				if (!copyRef) {
					Fail(a_job, "PlaceObjectAtMe returned null");
					return;
				}
				logger::info("[Split #{}] copy {:08X} placed from {}", a_job.id, copyRef->GetFormID(), baseWhy);
				SceneUtil::KeepCreated(copyRef.get(), "split copy");   // [v49h36] see SceneUtil "Created actors"
				// [v49h40] user 12/14 02:25: crash while loading a save (crash-2026-12-13-17-23-55: loading thread, SkyrimScript HandlePolicy
				// 52662 -> 19351 call [rdx+0x190] on a freed object, the ref = copy FF0026A4). The 12/13 16:18 load crash had the same stack on
				// copy FF0026FA. Both were placed from a TEMPORARY leveled NPC (in that save 2 of the 8 copies were; the other, FF0026A0, loaded
				// that time): the copy's
				// own temporary base (FF0026AA / FF0026FB) then points at the VICTIM's temporary base (face NPC + ExtraLeveledCreature original
				// base FF002623 / FF00261C) - a temporary NPC made from a temporary NPC, which the game itself never does (a leveled actor's
				// temporary base always comes from a plugin form). The copy keeps pointing only at what the victim's own base points at
				// (plugin forms): the same face, the same leveled source - and no temporary form of another actor to resolve at a load.
				if (const auto fix = UnchainTempBase(victim, copyRef->As<RE::Actor>()); !fix.empty()) {
					logger::info("[Split #{}] copy {:08X}: points at plugin forms only now -{}", a_job.id, copyRef->GetFormID(), fix);
				}
				// spawn out of sight; it is moved into place only after both halves are cut
				auto pos = victim->GetPosition();
				pos.z -= cfg.spawnDepth;
				copyRef->SetPosition(pos);
				copyRef->SetActivationBlocked(true);  // [EXTRA] no looting the copy -> no item duplication
				_copies.insert(copyRef->GetFormID());
				TrackRef(copyRef.get());  // save-persistent record, used by OnPostLoadGame
				a_job.copy = copyRef->GetHandle();
				if (a_job.plane.sagittal) {
					SwingProbe::MarkMidline(copyRef->GetFormID());   // [v36d] the left half: no DF / Next-Gen cut either
				}
				// [12/04 v34m] stability (user 19:53): two runs today ended right after "copy wears" of split #7 (19:25 crash: an AI job
				// thread read the copy's long bow - SkyrimSE+1133D8, copy FF002739 on the stack; 19:43 the game stopped with no crash log;
				// 11/29 19:40 the same freeze once). The copy came up with its own AI running and its spawned weapons in hand, and they were
				// removed from its inventory in the same frame. AI off at once, hands emptied in kStrip, the inventory cleared only frames later.
				if (auto* ca = copyRef->As<RE::Actor>()) {
					ca->EnableAI(false);
				}
				// [12/05 v43h] log 22:58 ([HeadCheck]): the victim's head at world scale 0.91, the copy's at 1.03 - the two halves of one
				// body of different sizes. PlaceObjectAtMe gives the copy scale 1.0; the victim's own reference scale goes on it now,
				// before its 3D and ragdoll are built.
				if (cfg.mirrorRefScale) {
					const auto vs = victim->GetReferenceRuntimeData().refScale;
					auto& cs = copyRef->GetReferenceRuntimeData().refScale;
					if (cs != vs) {
						logger::info("[Split #{}] copy scale {:.2f} -> the victim's {:.2f}", a_job.id, cs / 100.0f, vs / 100.0f);
						cs = vs;
					}
				}
				// [+ 11/29 13:00] same OBody body shape on the copy as on the victim (lower half drawn from the copy's own body
				// whenever the victim's shape data does not fit - log 12:51: the 3D rebuild after death, armour not yet drawn)
				if (cfg.mirrorOBodyPreset) {
					OBodyLink::MirrorPreset(victim, copyRef->As<RE::Actor>());
				}
				// [11/30 23:30] belly inflation (user 23:28): what fills the victim (FILL HER UP pools, SGO4 factions) is read now for the
				// organs of both halves, and every RaceMenu body morph of the victim (FHU 'sr_FillHerUp.esp' / SGO4 belly, OBody...) is
				// put on the copy before its 3D is built, so the lower half carries the same belly as the upper one
				Inflation::Request(victim, true);
				if (auto* ca = copyRef->As<RE::Actor>()) {
					Inflation::ForgetFluidRun(ca->GetFormID());   // [v43t] recycled FormID: no run of an earlier copy carries over
					Inflation::Alias(ca->GetFormID(), victim->GetFormID());
					if (cfg.mirrorBodyMorphs) {
						std::string info;
						Inflation::MirrorMorphs(victim, ca, &info);
						logger::info("[Inflation #{}] copy spawned: {}", a_job.id, info);
						if (cfg.flatHalves || Inflation::MorphCap() > 0.0f || cfg.bellyNodeScaleCap > 0.0f) {
							std::string gi;
							Inflation::GovernBelly(ca, cfg.flatHalves ? 0.0f : 1.0f, Inflation::MorphCap(), cfg.bellyNodeScaleCap, &gi);
							logger::info("[BellyGov #{}] lower half ({}) at spawn: {}", a_job.id, cfg.flatHalves ? "flat" : "cap", gi);
						}
					}
				}
				// [16:45] announce the copy to optional add-ons (BodySplitFramework_OBodyRandom gives it the victim's random preset)
				{
					Messages::CopyPair msg{ victim->GetFormID(), copyRef->GetFormID(), a_job.id };
					Messages::Dispatch(Messages::kCopySpawned, &msg, sizeof(msg));
				}
				if (cfg.traceMorphs) {
					if (auto* ca = copyRef->As<RE::Actor>()) {
						OBodyLink::TraceMorphs(a_job.id, victim->GetHandle(), ca->GetHandle());
					}
				}
				Advance(a_job, Stage::kWaitCopy3D, "spawn");
				break;
			}

		case Stage::kWaitCopy3D:
			{
				auto copyRef = a_job.copy.get();
				auto* copy = copyRef ? copyRef->As<RE::Actor>() : nullptr;
				if (!copy) {
					Fail(a_job, "copy vanished");
					return;
				}
				if (!copy->Get3D()) {
					if (a_job.ticks > cfg.maxWaitFrames) {
						Fail(a_job, "copy 3D did not load in time");
					}
					return;
				}
				// [v49 test build] the copy as it came out vs the victim (sex / race / base); on screen too when they differ
				if (cfg.copyCheck) {
					auto* vb = victim->GetActorBase();
					auto* cb = copy->GetActorBase();
					const bool sexSame = vb && cb && vb->IsFemale() == cb->IsFemale();
					const bool raceSame = victim->GetRace() == copy->GetRace();
					logger::info("[CopyCheck #{}] copy {:08X}: {}", a_job.id, copy->GetFormID(), ActorLook(copy));
					logger::info("[CopyCheck #{}] {} | sex {} | race {} | base {} | plane {}", a_job.id, sexSame && raceSame ? "copy matches the victim" : "COPY DIFFERS FROM THE VICTIM",
						sexSame ? std::string("same") : std::format("DIFFERENT ({} -> {})", vb && vb->IsFemale() ? "F" : "M", cb && cb->IsFemale() ? "F" : "M"),
						raceSame ? "same" : "DIFFERENT", vb && cb && vb == cb ? std::string("the same form") : std::format("{:08X} -> {:08X}", vb ? vb->GetFormID() : 0u, cb ? cb->GetFormID() : 0u),
						a_job.plane.sagittal ? "midline" : "horizontal");
					if (!(sexSame && raceSame) && cfg.copyCheckNote) {
						RE::DebugNotification(std::format("BSF 진단: 분할 #{} 사본이 원본과 다름 ({}{})", a_job.id, sexSame ? "" : "성별", raceSame ? "" : (sexSame ? "종족" : "·종족")).c_str());
					}
				}
				Advance(a_job, Stage::kStrip, "copy3D");
				break;
			}

		case Stage::kStrip:
			{
				auto copyRef = a_job.copy.get();
				auto* copy = copyRef ? copyRef->As<RE::Actor>() : nullptr;
				if (!copy) {
					Fail(a_job, "copy vanished");
					return;
				}
				copy->EnableAI(false);
				copy->StopCombat();
				// [v34s] 21:38 test: the hands emptied here were filled again by the game from the copy's OTHER spawned weapons before
				// the inventory went (split #6 unequipped '포스원 도끼' -> held '포스원 육척봉' two ticks later, #8 '강철 도끼' + shield ->
				// '강철 단검', #4 halberd right -> both hands) and the clear then left those dangling (21:29 crash). The weapons, ammo and
				// torches NOT in hand go first, so there is nothing left for the game to put into the emptied hands.
				{
					RE::TESForm* inHand[2] = { copy->GetEquippedObject(false), copy->GetEquippedObject(true) };
					int spare = 0;
					for (auto& [obj, data] : copy->GetInventory()) {
						if (!obj || data.first <= 0 || obj == inHand[0] || obj == inHand[1]) continue;
						const bool handItem = obj->IsWeapon() || obj->IsAmmo() || obj->Is(RE::FormType::Light);
						if (!handItem) continue;
						copy->RemoveItem(obj, data.first, RE::ITEM_REMOVE_REASON::kRemove, nullptr, nullptr);
						++spare;
					}
					if (spare) logger::info("[Split #{}] copy: {} spare weapon / ammo / torch kind(s) removed before the hands are emptied", a_job.id, spare);
				}
				std::string hands;
				auto* mgr = RE::ActorEquipManager::GetSingleton();
				for (const bool left : { false, true }) {
					auto* obj = copy->GetEquippedObject(left);
					auto* bound = obj ? obj->As<RE::TESBoundObject>() : nullptr;
					if (bound && mgr) {
						hands += std::format(" {} '{}'", left ? "left" : "right", bound->GetName());
						mgr->UnequipObject(copy, bound, nullptr, 1, nullptr, false, true, false, true);
					}
				}
				logger::info("[Split #{}] copy: AI off, combat stopped, hands emptied:{} - inventory cleared in {} tick(s)", a_job.id, hands.empty() ? " (nothing)" : hands, std::clamp(cfg.stripWaitTicks, 1, 4));
				Advance(a_job, Stage::kEquip, "strip", std::clamp(cfg.stripWaitTicks, 1, 4));   // [v49h48n A] was 2
				break;
			}

		case Stage::kEquip:
			{
				auto copyRef = a_job.copy.get();
				auto* copy = copyRef ? copyRef->As<RE::Actor>() : nullptr;
				if (!copy) {
					Fail(a_job, "copy vanished");
					return;
				}
				copy->EnableAI(false);
				// [v34s] 21:38 test (v34s first build): 'copy before dressing: 0 item kind(s) in the inventory, hands: right ...' on 6 of
				// 9 copies - kStrip's unequip had NOT emptied the hands (one UNEQUIP logged, no EQUIP after it), so the inventory was
				// cleared under a weapon still held = an equipped object with no inventory entry left; the 21:29 crash equipped exactly
				// such a weapon. Now the hands are unequipped again every tick until they are empty, and an item still held is never
				// removed (kept in the inventory rather than left dangling).
				std::vector<RE::TESBoundObject*> held;
				for (const bool l : { false, true }) {
					auto* o = copy->GetEquippedObject(l);
					if (auto* b = o ? o->As<RE::TESBoundObject>() : nullptr) held.push_back(b);
				}
				if (!held.empty() && a_job.ticks < kHandsTries) {
					auto* mgr = RE::ActorEquipManager::GetSingleton();
					std::string hs;
					for (auto* b : held) {
						hs += std::format(" '{}'", b->GetName());
						if (mgr) {
							// with the inventory entry's own extra list (a tempered / enchanted copy item may need it)
							RE::ExtraDataList* xl = nullptr;
							for (auto& [obj, data] : copy->GetInventory()) {
								if (obj == b && data.second && data.second->extraLists) {
									for (auto* x : *data.second->extraLists) {
										if (x && x->HasType(RE::ExtraDataType::kWorn)) { xl = x; break; }
										if (x && x->HasType(RE::ExtraDataType::kWornLeft)) { xl = x; break; }
									}
								}
							}
							mgr->UnequipObject(copy, b, xl, 1, nullptr, false, true, false, true);
						}
					}
					if (a_job.ticks == 1 || a_job.ticks % 5 == 0) {
						logger::info("[Split #{}] copy still holds{} - unequipped again (try {}), inventory kept until the hands are empty", a_job.id, hs, a_job.ticks);
					}
					return;   // next tick again (a_job.ticks counts the tries)
				}
				// strip what the copy spawned with (outfit, weapons): nothing may drop or be looted twice
				int removed = 0, kept = 0;
				for (auto& [obj, data] : copy->GetInventory()) {
					if (obj && data.first > 0) {
						if (std::find(held.begin(), held.end(), obj) != held.end()) {
							++kept;   // still in hand after kHandsTries: never remove what is equipped
							continue;
						}
						copy->RemoveItem(obj, data.first, RE::ITEM_REMOVE_REASON::kRemove, nullptr, nullptr);
						++removed;
					}
				}
				logger::info("[Split #{}] copy: spawned inventory cleared ({} kinds{}) after {} tick(s) for the hands - dressed in {} ticks", a_job.id, removed,
					kept ? std::format(", {} still held KEPT", kept) : std::string(), a_job.ticks, std::clamp(cfg.dressWaitTicks, 1, kDressWait));
				// [12/04 v34s] 21:29 crash (crash-2026-12-04-12-29-40.log): right after 'spawned inventory cleared' + 'copy wears 4 items'
				// in the SAME tick (log 21:29:40.462-.463) the game equipped the copy's spawned sword '낡은 노드 검' FE10787C - just removed
				// from its inventory - through UAPNG / po3_ItemEquipRestrictor and executed freed memory (EXCEPTION_ACCESS_VIOLATION at a
				// heap address, Character FF00263C = the copy). Same family as 19:25 / 19:43 (copy's spawned weapon right after the
				// removal). The removal and the armour equip are now frames apart: nothing equips into an inventory changed this frame.
				// [v49h48n A] at least one tick apart (the crash above needed the SAME tick); Copy.iDressWaitTicks, at most the old 3
				Advance(a_job, Stage::kDress, "clear", std::clamp(cfg.dressWaitTicks, 1, kDressWait));
				break;
			}

		case Stage::kDress:
			{
				auto copyRef = a_job.copy.get();
				auto* copy = copyRef ? copyRef->As<RE::Actor>() : nullptr;
				if (!copy) {
					Fail(a_job, "copy vanished");
					return;
				}
				copy->EnableAI(false);
				{
					std::string left;   // still something in hand / in the inventory? (should be none)
					for (const bool l : { false, true }) {
						if (auto* o = copy->GetEquippedObject(l)) left += std::format(" {} '{}'", l ? "left" : "right", o->GetName());
					}
					int kinds = 0;
					for (auto& [obj, data] : copy->GetInventory()) kinds += (obj && data.first > 0) ? 1 : 0;
					logger::info("[Split #{}] copy before dressing: {} item kind(s) in the inventory, hands:{}", a_job.id, kinds, left.empty() ? " empty" : left);
				}
				// the copy wears exactly what the victim wears - each half then shows its own part of it.
				// The victim keeps every item (looting stays on the victim only).
				int n = 0;
				for (auto& [obj, data] : victim->GetInventory([](RE::TESBoundObject& o) { return o.IsArmor(); })) {
					if (!data.second || !data.second->IsWorn()) {
						continue;
					}
					if (auto* armor = obj->As<RE::TESObjectARMO>()) {
						if (IsNgdItem(armor)) {
							continue;   // [v40] Next-Gen's neck / head pieces stay on the half it decapitated
						}
						Equip(copy, armor);
						_copyWear[copy->GetFormID()].push_back(armor->GetFormID());
						++n;
					}
				}
				// [v49h48n A] the copy is assembled as soon as every piece it wears is drawn (at the earliest Copy.iEquipMinTicks, at the
				// latest Copy.iEquipWaitTicks - the old fixed wait); pieces the game redraws later are caught by CheckCopyArmor as before
				const int minT = std::clamp(cfg.equipMinTicks, 1, std::max(1, cfg.equipWaitTicks));
				logger::info("[Split #{}] copy wears {} items - assembled once they are drawn ({} to {} ticks)", a_job.id, n, minT, cfg.equipWaitTicks);
				a_job.armourWaitLogged = false;
				Advance(a_job, Stage::kAssemble, "equip", minT);
				break;
			}

		case Stage::kAssemble:
			{
				auto copyRef = a_job.copy.get();
				auto* copy = copyRef ? copyRef->As<RE::Actor>() : nullptr;
				auto* copy3D = copy ? copy->Get3D() : nullptr;
				auto* victim3D = SceneUtil::Body3D(victim);
				if (!copy3D) {
					Fail(a_job, "copy 3D lost");
					return;
				}
				// [v49h48n A] the worn pieces not drawn yet: wait for them (a_job.ticks counts this stage's steps), never past the old wait
				{
					const int minT = std::clamp(cfg.equipMinTicks, 1, std::max(1, cfg.equipWaitTicks));
					std::string missing;
					if (auto it = _copyWear.find(copy->GetFormID()); it != _copyWear.end()) {
						for (const auto id : it->second) {
							auto* armor = RE::TESForm::LookupByID<RE::TESObjectARMO>(id);
							if (armor && HasModelFor(armor, copy->GetRace()) && !ArmorDrawn(copy, armor)) {
								missing += std::format(" '{}'", armor->GetName());
							}
						}
					}
					if (!missing.empty() && a_job.ticks + minT < cfg.equipWaitTicks) {
						if (!a_job.armourWaitLogged) {
							a_job.armourWaitLogged = true;
							logger::info("[Split #{}] armour not drawn yet:{} - waiting (at most {} more tick(s))", a_job.id, missing, cfg.equipWaitTicks - minT - a_job.ticks);
						}
						return;
					}
					logger::info("[Split #{}] armour {} after {} tick(s) of the {} allowed{}", a_job.id, missing.empty() ? "all drawn" : "NOT all drawn", minT + a_job.ticks - 1,
						cfg.equipWaitTicks, missing.empty() ? std::string() : " - assembled anyway (as before):" + missing);
				}
				// [v49h48n B] the death wound's pick nodes leave the victim before anything is cut
				if (a_job.gashPick) {
					if (auto* par = a_job.gashPick->parent) par->DetachChild(a_job.gashPick.get());
					a_job.gashPick.reset();
				}
				// [diagnostics 19:45] the game froze once right after "copy wears" (19:40, no crash log) - every step of
				// this stage is logged so the next freeze names the step
				GenWatchAssemble(a_job.id, victim, victim3D, copy, copy3D);   // [v49h71] measured only
				if (cfg.copyPose) {
					int skipped = 0;
					const int posed = SceneUtil::CopyPose(victim3D, copy3D, cfg.poseSkipPhysicsBones, &skipped);
					logger::info("[Split #{}] assemble: pose ({} bones from the victim, {} bone-physics bone(s) left at the copy's rest pose)", a_job.id, posed, skipped);
				} else {
					logger::info("[Split #{}] assemble: pose (off)", a_job.id);
				}
				// [v43q] game 12/06 11:16-11:20, player '죄수' splits #5 #6 #10: 'sizes: victim ... NPC 0.88/0.91 | copy ... NPC 1.00/1.03' - the
				// player's RaceMenu height / bone sliders live on the 'NPC' node and the skeleton bones of the PLAYER (NiOverride node
				// transforms, keyed to that actor) and the spawned copy never gets them: its half was 13 % bigger than the victim's
				// (the Erin player and every NPC: 'NPC 1.00' on both, no difference). The copy takes the victim's skeleton scales.
				if (cfg.copyNodeScales) {
					std::string ns;
					if (const int n = SceneUtil::MirrorNodeScales(victim3D, copy3D, &ns); n > 0) {
						logger::info("[Split #{}] assemble: copy took the victim's skeleton scales on {} node(s):{}", a_job.id, n, ns);
					}
				}
				logger::info("[Split #{}] assemble: capture victim shapes", a_job.id);

				// victim's shapes as they are now (BodySlide/OBody morphed) - the copy shows exactly these
				auto sources = cfg.useVictimShapes ? Geo::CaptureSources(victim3D) : nullptr;
				Geo::SnapshotClean(victim, victim3D, true);   // [12/01 09:50] clean triangles for the restore / after a reload; [v49h39] + vertex data
				// [+ 12/01 14:50] belly governor: the lower half has just taken the victim's shapes with the full belly - now the upper
				// half (the victim itself) is calmed; RaceMenu rebuilds its body and the cut watch re-cuts it ("[Cut] re-apply")
				// [12/05 v43] user 17:46: a midsagittal split leaves half of the belly on EACH half - neither is calmed (Sagittal.bBellyFollow)
				const bool sagKeepBelly = a_job.plane.sagittal && cfg.sagBellyFollow && !cfg.flatHalves;
				if (Inflation::HaveMorphs() && (cfg.upperBellyCalm || cfg.flatHalves) && !sagKeepBelly) {
					std::string gi;
					Inflation::GovernBelly(victim, cfg.flatHalves ? 0.0f : cfg.upperBellyKeep, Inflation::MorphCap(), cfg.bellyNodeScaleCap, &gi);
					logger::info("[BellyGov #{}] upper half calmed after the lower half took the victim's shapes: {}", a_job.id, gi);
				} else if (sagKeepBelly && Inflation::HaveMorphs()) {
					logger::info("[BellyGov #{}] sagittal split: both halves keep the whole belly (FHU / SGO4 swelling shown on the left and the right half)", a_job.id);
				}

				a_job.upper = std::make_unique<Geo::ActorCut>();
				a_job.upper->actor = victim->GetHandle();
				a_job.upper->keep = Geo::Keep::kUpper;
				a_job.upper->plane = a_job.plane;
				a_job.lower = std::make_unique<Geo::ActorCut>();
				a_job.lower->actor = copy->GetHandle();
				a_job.lower->keep = Geo::Keep::kLower;
				a_job.lower->plane = a_job.plane;
				a_job.lower->sources = sources;
				if (a_job.plane.sagittal) {   // [v49h63] the trunk outline measured on the copy's half is the victim's half's too
					a_job.lower->sagOutline = std::make_shared<std::vector<RE::NiPoint3>>();
					a_job.upper->sagOutline = a_job.lower->sagOutline;
				}
				// [v44b] flat halves: a filled victim's captured shapes may still carry the belly (RaceMenu's rebuild after the governor is
				// asynchronous) - the lower half is drawn from the copy's own body then, flattened at its spawn (the path the belly follow
				// has used since 12/01 23:21)
				if (cfg.flatHalves && sources && Inflation::HaveMorphs()) {
					const auto fv = Inflation::Get(victim->GetFormID());
					if ((fv.sgo && fv.sgoBelly > 0.001f) || (fv.fhu && fv.vag + fv.anal + fv.oral > 0.001f)) {
						a_job.lower->sources.reset();
						logger::info("[BellyGov #{}] flat halves: filled victim ({}) - lower half drawn from the copy's own (flattened) body", a_job.id, Inflation::Describe(fv));
					}
				}
				{
					// [v5 11/29 20:20] organ scenario, the same for both halves (GeometrySplit AttachOrgans)
					const int sc = PickOrganScenario();
					a_job.upper->organScenario = sc;
					a_job.lower->organScenario = sc;
					logger::info("[Split #{}] organ scenario {}", a_job.id, sc);
				}

				{
					std::string sh;
					if (const int n = Geo::MoveHipSheaths(victim3D, copy3D, sh); n > 0) {
						logger::info("[Split #{}] assemble: {} hip sheath piece(s) moved to the lower half:{}", a_job.id, n, sh);
					}
				}
				logger::info("[Split #{}] assemble: cut lower", a_job.id);
				a_job.okLower = Geo::Apply(*a_job.lower);
				if (cfg.spreadAssemble) {
					// [11/30 17:50 perf] the upper cut and the placing follow on the next tick: the copy is not placed yet and the
					// victim stays whole for that one frame, so nothing shows half-done
					Advance(a_job, Stage::kAssembleUpper, "cut lower");
					break;
				}
			}
			[[fallthrough]];
		case Stage::kAssembleUpper:
			{
				auto copyRef = a_job.copy.get();
				auto* copy = copyRef ? copyRef->As<RE::Actor>() : nullptr;
				auto* copy3D = copy ? copy->Get3D() : nullptr;
				auto* victim3D = SceneUtil::Body3D(victim);
				if (!copy3D || !victim3D || !a_job.upper || !a_job.lower) {
					Fail(a_job, "copy / victim 3D lost before the upper cut");
					return;
				}
				if (cfg.spreadAssemble && cfg.copyPose) {
					SceneUtil::CopyPose(victim3D, copy3D, cfg.poseSkipPhysicsBones);   // one tick later: the copy matches the victim's pose of THIS frame
				}
				logger::info("[Split #{}] assemble: cut upper", a_job.id);
				const bool okUpper = Geo::Apply(*a_job.upper);
				if (!a_job.okLower || !okUpper) {
					Fail(a_job, "nothing could be cut (see log)");
					return;
				}

				// place the copy so its pelvis lands exactly on the victim's pelvis
				const auto victimPelvis = SceneUtil::NodeWorldPos(victim3D, "NPC Pelvis [Pelv]");
				const auto copyOffset = SceneUtil::NodeWorldPos(copy3D, "NPC Pelvis [Pelv]") - copy3D->world.translate;
				logger::info("[Split #{}] assemble: place copy", a_job.id);
				{
					// [v43h] the two halves' sizes: reference scale, the 3D root, the 'NPC' node (RaceMenu height) and the head
					auto sz = [](RE::Actor* a) {
						auto* r = a ? a->Get3D() : nullptr;
						if (!r) return std::string("no 3D");
						auto* npc = r->GetObjectByName("NPC");
						auto* hd = r->GetObjectByName("NPC Head [Head]");
						return std::format("ref {:.2f}, root {:.2f}/{:.2f}, NPC {:.2f}/{:.2f}, head {:.2f}/{:.2f}", a->GetReferenceRuntimeData().refScale / 100.0f,
							r->local.scale, r->world.scale, npc ? npc->local.scale : 0.0f, npc ? npc->world.scale : 0.0f, hd ? hd->local.scale : 0.0f,
							hd ? hd->world.scale : 0.0f);
					};
					auto cp = a_job.copy.get();
					logger::info("[Split #{}] sizes: victim {} | copy {}", a_job.id, sz(victim), sz(cp ? cp->As<RE::Actor>() : nullptr));
				}
				copy->data.angle = victim->data.angle;
				copy->SetPosition(victimPelvis - copyOffset, true);
				// instant ragdoll, no death event (other death mods never react to the copy).
				// AI must be on again: an actor with AI off never switches to its ragdoll.
				copy->EnableAI(true);
				// the copy inherits essential/protected from the victim's base record: a protected victim's copy would
				// refuse to die (and stand up) - only OUR copy reference loses the flags, the base record is untouched
				copy->GetActorRuntimeData().boolFlags.reset(RE::Actor::BOOL_FLAGS::kEssential, RE::Actor::BOOL_FLAGS::kProtected);
				logger::info("[Split #{}] copy worn before kill: {}", a_job.id, WornList(copy));
				copy->KillImpl(nullptr, 1000.0f, false, true);
				logger::info("[Split #{}] assemble: copy killed", a_job.id);
				if (cfg.silenceCopyVoice) {
					a_job.silenceUntil = Clock::now() + std::chrono::milliseconds(2500);
					a_job.silenced += SilenceVoice(copy);
				}
				Advance(a_job, Stage::kPhysics, "assemble");
				break;
			}

		case Stage::kPhysics:
			{
				auto copyRef = a_job.copy.get();
				auto* copy = copyRef ? copyRef->As<RE::Actor>() : nullptr;
				if (!copy) {
					Fail(a_job, "copy vanished");
					return;
				}
				const bool ready = victim->IsInRagdollState() && copy->IsInRagdollState();
				if (!ready && a_job.ticks <= cfg.maxWaitFrames) {
					return;  // ragdoll bodies do not exist yet
				}
				// a lower half that did not die would stand up and walk around: undo the whole split instead
				if (!copy->IsDead() || !victim->IsDead()) {
					Fail(a_job, copy->IsDead() ? "victim came back to life - split undone" : "lower-half copy did not die - split undone");
					return;
				}
				// The copy was spawned standing: left alone it would just crumple the same way every time.
				// Before anything else changes the victim's bodies, the copy's ragdoll takes over the victim's
				// ragdoll exactly (every body's pose + velocity), so the lower half keeps falling with the real hit.
				std::string motion;
				if (cfg.inheritMomentum) {
					int matched = 0;
					motion = SceneUtil::MatchRagdoll(SceneUtil::Body3D(victim), copy->Get3D(), &matched);
					if (matched == 0) {
						motion += " -> fallback " + SceneUtil::InheritVelocity(SceneUtil::Body3D(victim), copy->Get3D());
					}
				}
				// [fix 11/27] limbs a gore mod cut off the victim (bone scale) are cut on the copy too
				{
					std::string names;
					const int ms = SceneUtil::MirrorBoneCuts(SceneUtil::Body3D(victim), copy->Get3D(), &names);
					if (ms > 0) {
						logger::info("[Gore #{}] copy bones scaled like the victim's (gore-mod limb cut): {}{}", a_job.id, ms, names);
					}
				}
				// The real split: each actor's ragdoll loses the joint at the cut, its hidden part becomes an inert island.
				// Victim = upper half (head + arms), copy = lower half (pelvis + legs + feet) - two independent ragdolls.
				auto* cell = victim->GetParentCell();
				auto* world = cell ? cell->GetbhkWorld() : nullptr;
				// [12/05 v35a] sagittal: both halves keep the whole spine / pelvis / head bodies in the same place - they must never collide
				const bool sagSplit = a_job.plane.sagittal;
				const std::uint32_t group = (cfg.halvesCollide && !sagSplit) ? 0 : SceneUtil::RagdollGroup(SceneUtil::Body3D(victim));
				const std::string& sevRoot = sagSplit ? std::string("|sagittal") : cfg.upperRagdollRoot;
				SceneUtil::SetHiddenTuning(cfg.hiddenDamping, cfg.hiddenGravity);
				const auto s1 = SceneUtil::SeverRagdoll(SceneUtil::Body3D(victim), sevRoot, true, world, 0, cfg.hiddenMassDivisor, cfg.jointMode, a_job.victimRagdoll);
				const auto s2 = SceneUtil::SeverRagdoll(copy->Get3D(), sevRoot, false, world, group, cfg.hiddenMassDivisor, cfg.jointMode, a_job.copyRagdoll);
				a_job.ragdoll = std::format("upper[{}] lower[{}]", s1.text, s2.text);
				// [12/02 v32f] user 10:41 (upper half's waist floating): the hidden remnant follows the cut's visible body rigidly (hard keyframe)
				if (cfg.hiddenKeyframe) {
					const int ku = SceneUtil::StartKeyframe(a_job.victimRagdoll, cfg.hiddenKeyframeMassDivisor, cfg.keyframePassive, cfg.keyframePassiveDamping);
					const int kl = SceneUtil::StartKeyframe(a_job.copyRagdoll, cfg.hiddenKeyframeMassDivisor, cfg.keyframePassive, cfg.keyframePassiveDamping);
					a_job.ragdoll += std::format(" | hidden keyframe: upper {} / lower {} bodies (mass /{:.0f}, {})", ku, kl, cfg.hiddenKeyframeMassDivisor,
						cfg.keyframePassive ? std::format("PASSIVE damping {:.1f} - velocity never written", cfg.keyframePassiveDamping) : "velocity-driven");
				}
				if (!motion.empty()) {
					a_job.ragdoll += " | " + motion;
				}
				if (cfg.jointMode > 0 && cfg.requireSever && (s1.severed == 0 || s2.severed == 0)) {
					logger::warn("[Split #{}] physics: {}", a_job.id, a_job.ragdoll);
					Fail(a_job, "the joint at the cut could not be removed - split undone (halves would stay glued)");
					return;
				}
				// [v49h48f] the copy's ragdoll where its pelvis was placed (see SceneUtil::PlaceHalfAt - split #112, 12/15 21:58)
				{
					const auto target = SceneUtil::NodeWorldPos(SceneUtil::Body3D(victim), "NPC Pelvis [Pelv]");
					const float d = SceneUtil::PlaceHalfAt(a_job.copyRagdoll, copy->Get3D(), "NPC Pelvis [Pelv]", target, 300.0f);
					if (d > 300.0f) {
						logger::warn("[Place #{}] the lower-half copy's ragdoll was {:.0f} u from the victim's pelvis at the split frame (left where the copy "
									 "was created) - moved there whole and stilled", a_job.id, d);
						a_job.ragdoll += std::format(" | copy ragdoll moved {:.0f} u to the cut", d);
					} else if (d > 0.0f) {
						a_job.ragdoll += std::format(" | copy pelvis body {:.0f} u from the victim's pelvis", d);   // diagnostic
					}
				}
				// [12/05 v35a] sagittal: the halves part sideways (right half to the actor's right, left half to its left), nothing else
				if (sagSplit && cfg.sagittalOpen > 0.0f) {
					RE::NiPoint3 right = SceneUtil::Body3D(victim)->world.rotate * RE::NiPoint3{ 1.0f, 0.0f, 0.0f };
					right.z = 0.0f;
					const float rl = right.Length();
					if (rl > 0.1f) {
						right = right / rl;
						const float v = std::clamp(cfg.sagittalOpen, 0.0f, 400.0f);
						const int nr = SceneUtil::AddVisibleVelocityUps(a_job.victimRagdoll, SceneUtil::Body3D(victim), right * v);
						const int nl = SceneUtil::AddVisibleVelocityUps(a_job.copyRagdoll, copy->Get3D(), right * -v);
						a_job.ragdoll += std::format(" | sagittal open {:.0f} u/s (right {} / left {} bodies)", v, nr, nl);
					}
				}
				// gentle separation along the spine at the cut: upper half one way, lower half the other
				if (!sagSplit && cfg.separationSpeed > 0.0f) {
					const auto up = SceneUtil::NodeWorldPos(SceneUtil::Body3D(victim), cfg.upperRagdollRoot.c_str());
					const auto lo = SceneUtil::NodeWorldPos(copy->Get3D(), "NPC Pelvis [Pelv]");
					auto axis = up - lo;
					const float len = axis.Length();
					if (len > 0.1f) {
						axis = axis / len;
						const float v = cfg.separationSpeed * cfg.havokScale;
						SceneUtil::AddVisibleVelocity(a_job.victimRagdoll, axis * v);
						SceneUtil::AddVisibleVelocity(a_job.copyRagdoll, axis * -v);
						a_job.ragdoll += std::format(" | separation {:.0f}u/s", cfg.separationSpeed);
					}
				}
				// [v0.7] Dismembering-Framework-style cut impulse along the killing blow, on the bodies next to the cut only
				if (!sagSplit && cfg.cutKick && cfg.cutKickSpeed > 0.0f) {
					if (cfg.hitPhysics) {
						// [12/04 v33w] the same impulse budget, as ONE blow at its real point on each half (rigid answer)
						a_job.ragdoll += " | " + HitImpulse(a_job, victim, copy);
					} else {
						a_job.ragdoll += " | " + CutKick(a_job, victim, copy);
						// [12/04 v33v] the standing lower half's legs go along with its pelvis (Settings.h layAtCut)
						if (cfg.layLower && cfg.layAtCut) {
							a_job.ragdoll += " | " + FallAtCut(a_job, copy);
						}
					}
				}
				// [+ 11/29 23:25 user test] halves pushed apart, near-cut bodies only (the cut impulse above moves both halves the SAME
				// way, upper 100 % / lower 60 %, so they can land on top of each other). Direction: along the spine at the cut when the
				// body already lies (halves slide apart), else horizontal along the blow (standing: the impulse under the upper half's
				// centre of mass tips it over, the lower half is pushed back the other way).
				if (!sagSplit && cfg.testSepBoost > 0.0f) {
					const auto upP = SceneUtil::NodeWorldPos(SceneUtil::Body3D(victim), cfg.upperRagdollRoot.c_str());
					const auto loP = SceneUtil::NodeWorldPos(copy->Get3D(), "NPC Pelvis [Pelv]");
					RE::NiPoint3 spine = upP - loP;
					const float sl = spine.Length();
					spine = sl > 0.1f ? spine / sl : RE::NiPoint3{ 0.0f, 0.0f, 1.0f };
					RE::NiPoint3 dir{ spine.x, spine.y, 0.0f };
					const char* how = "spine";
					if (dir.Length() < 0.5f) {   // standing / sitting up: spine mostly vertical
						dir = a_job.hitValid ? RE::NiPoint3{ a_job.hitDir.x, a_job.hitDir.y, 0.0f } : RE::NiPoint3{};
						how = "blow";
						if (dir.Length() < 0.05f) {
							const float yaw = victim->GetAngleZ();
							dir = { std::sin(yaw), std::cos(yaw), 0.0f };
							how = "facing";
						}
					}
					dir = dir / dir.Length();
					const float v = std::clamp(cfg.testSepBoost, 0.0f, 1200.0f);
					const RE::NiPoint3 dvUp = dir * v + RE::NiPoint3{ 0.0f, 0.0f, 0.25f * v };
					const RE::NiPoint3 dvLo = dir * (-v * cfg.cutKickLowerScale) + RE::NiPoint3{ 0.0f, 0.0f, 0.10f * v };
					const auto r1 = SceneUtil::ApplyCutKick(a_job.victimRagdoll, SceneUtil::Body3D(victim), cfg.cutKickUpper, dvUp);
					const auto r2 = SceneUtil::ApplyCutKick(a_job.copyRagdoll, copy->Get3D(), cfg.cutKickLower, dvLo);
					logger::info("[SepBoost #{}] halves pushed apart {:.0f} u/s along the {} ({:+.2f},{:+.2f}) | upper {} | lower {}", a_job.id, v, how, dir.x, dir.y, r1, r2);
					a_job.ragdoll += std::format(" | sep boost {:.0f} u/s ({})", v, how);
				}
				// [+ 11/30 12:20 user: "상체 매쉬가 하체 매쉬 위로 올라가는 현상"] push the two halves apart sideways, whole visible half.
				// Evidence (flight CSV #12-#14): every visible body was already dynamic at f1 and took the impulses, but the cut impulse
				// moves both halves the SAME way and the spine separation is vertical on a standing body; friction stopped them within
				// 0.15-0.6 s about 20-35 u apart. Direction: the spine's horizontal part when the body already lies, else the blow,
				// else the victim's facing. The life / knock state + keyframed body count is logged to see the death animation's share.
				if (!sagSplit) {
					auto lifeTxt = [](RE::Actor* a) {
						const auto* st = a ? a->AsActorState() : nullptr;
						return st ? std::format("life {} knock {}", static_cast<int>(st->GetLifeState()), static_cast<int>(st->GetKnockState())) : std::string("?");
					};
					RE::NiPoint3 cu{}, cl{};
					int kfU = 0, kfL = 0;
					const bool okU = SceneUtil::VisibleCenter(a_job.victimRagdoll, SceneUtil::Body3D(victim), cu, &kfU);
					const bool okL = SceneUtil::VisibleCenter(a_job.copyRagdoll, copy->Get3D(), cl, &kfL);
					const auto upP = SceneUtil::NodeWorldPos(SceneUtil::Body3D(victim), cfg.upperRagdollRoot.c_str());
					const auto loP = SceneUtil::NodeWorldPos(copy->Get3D(), "NPC Pelvis [Pelv]");
					RE::NiPoint3 spine = upP - loP;
					RE::NiPoint3 dir{ spine.x, spine.y, 0.0f };
					const float sl = spine.Length();
					const char* how = "spine";
					if (sl < 0.1f || dir.Length() < 0.5f * sl) {   // standing / sitting up: spine mostly vertical
						dir = a_job.hitValid ? RE::NiPoint3{ a_job.hitDir.x, a_job.hitDir.y, 0.0f } : RE::NiPoint3{};
						how = "blow";
						if (dir.Length() < 0.05f) {
							const float yaw = victim->GetAngleZ();
							dir = { std::sin(yaw), std::cos(yaw), 0.0f };
							how = "facing";
						}
					}
					dir = dir / std::max(0.001f, dir.Length());
					a_job.apartDir = dir;
					int nU = 0, nL = 0;
					if (cfg.apartSpeed > 0.0f) {
						const float v = std::clamp(cfg.apartSpeed, 0.0f, 600.0f);
						nU = SceneUtil::AddVisibleVelocityUps(a_job.victimRagdoll, SceneUtil::Body3D(victim), dir * v);
						nL = SceneUtil::AddVisibleVelocityUps(a_job.copyRagdoll, copy->Get3D(), dir * (-v * cfg.apartLowerScale));
						a_job.ragdoll += std::format(" | apart {:.0f} u/s ({})", v, how);
					}
					const float gap = (okU && okL) ? std::hypot(cu.x - cl.x, cu.y - cl.y) : -1.0f;
					logger::info("[Apart #{}] split frame: halves' centres {:.0f} u apart sideways (upper z {:.0f} / lower z {:.0f}) | push {:.0f} u/s along the {} "
								 "({:+.2f},{:+.2f}): upper {} bodies, lower {} bodies | keyframed visible bodies upper {} lower {} | victim {} | copy {}",
						a_job.id, gap, cu.z, cl.z, cfg.apartSpeed, how, dir.x, dir.y, nU, nL, kfU, kfL, lifeTxt(victim), lifeTxt(copy));
				}
				// [+] PDAGX Blood Fluid: both cut surfaces ("... Mid Cut ...") bleed, its floor blood lands under BOTH halves
				// [22:34] replaced by Dismembering Framework's own limb bleeding (Blood.bDfSpray) when that is on
				if (cfg.pdagxBleed && !cfg.dfSpray && cfg.capEnabled && ::GetModuleHandleW(L"PDAGX_BloodFluid.dll")) {
					if (auto* src = SKSE::GetModCallbackEventSource()) {
						for (RE::Actor* half : { victim, copy }) {
							SKSE::ModCallbackEvent ev{ cfg.pdagxBleedEvent, "body", cfg.pdagxBleedSeconds, half };
							src->SendEvent(&ev);
						}
						a_job.ragdoll += " | PDAGX bleed sent x2";
					}
				}
				logger::info("[Split #{}] physics: ragdollReady={} {}", a_job.id, ready, a_job.ragdoll);
				logger::info("[Split #{}] copy worn after death: {} | victim worn: {}", a_job.id, WornList(copy), WornList(victim));
				logger::info("[Limbs #{}] after split upper: {}", a_job.id, LimbState(victim));
				logger::info("[Limbs #{}] after split lower: {}", a_job.id, LimbState(copy));
				if (cfg.silenceCopyVoice) {
					a_job.silenced += SilenceVoice(copy);
				}
				// [02:47 user: no DF sound on the cut] it was played for corpse splits only (log 02:31-02:40: 4 of 15 splits had a
				// [Sound] line - every df-rule / test kill had none, and Dismembering Framework plays nothing itself for a torso cut)
				if (a_job.corpse ? cfg.corpseSplitSfx : cfg.splitSfxLive) {
					PlaySplitSound(a_job, victim);
				}
				Advance(a_job, Stage::kDone, "physics");
				OrganSystem::Get().OnSplit(victim, copy, a_job.id);
				Finish(a_job);
				break;
			}

		default:
			break;
		}
	}

	// [v0.7] the killing blow as the engine recorded it on the victim (MiddleHighProcessData::lastHitData - the same HitData
	// Dismembering Framework reads in its ProcessHit hook: hitPosition + hitDirection). Read only, no hook.
	// Fallback: from the aggressor (or the combat target) to the victim, horizontal.
	void Splitter::CaptureHit(Job& a_job, RE::Actor* a_victim, const std::string& a_swing)
	{
		a_job.hitValid = false;
		RE::HitData* hd = nullptr;
		if (auto* proc = a_victim->GetActorRuntimeData().currentProcess; proc && proc->middleHigh) {
			hd = proc->middleHigh->lastHitData;
		}
		RE::NiPointer<RE::Actor> aggressor;
		if (hd) {
			aggressor = hd->aggressor.get();
			const auto& d = hd->hitDirection;
			const float len = std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z);
			const bool mine = hd->target.get().get() == a_victim;
			if (len <= 0.01f || !mine) {
				logger::info("[Hit #{}] HitData not used: dir length {:.3f}, target {:08X} (victim {:08X})", a_job.id, len,
					hd->target.get() ? hd->target.get()->GetFormID() : 0, a_victim->GetFormID());
			}
			if (len > 0.01f && mine) {
				a_job.hitValid = true;
				a_job.hitDir = d / len;
				a_job.hitPos = hd->hitPosition;
				a_job.hitPower = hd->flags.any(RE::HitData::Flag::kPowerAttack);
				a_job.hitSource = "HitData";

			}
		}
		// for the log (and the fallback): attacker -> victim, horizontal
		if (!aggressor) {
			aggressor = a_victim->GetActorRuntimeData().currentCombatTarget.get();
		}
		if (!aggressor) {
			aggressor = _hintAggressor.get();   // [v33t] named by the tester for its forced kill
		}
		_hintAggressor = {};
		RE::NiPoint3 fromAttacker{};
		if (aggressor) {
			fromAttacker = a_victim->GetPosition() - aggressor->GetPosition();
			fromAttacker.z = 0.0f;
			const float l = fromAttacker.Length();
			fromAttacker = l > 1.0f ? fromAttacker / l : RE::NiPoint3{};
		}
		if (!a_job.hitValid && fromAttacker.Length() > 0.5f) {
			a_job.hitValid = true;
			a_job.hitDir = fromAttacker;
			a_job.hitPos = a_victim->GetPosition();
			a_job.hitSource = "attacker->victim";
		}
		// [fix 20:35] melee HitData carries no direction (measured: length 0.000 in 4 of 4 arena hits) - the weapon then comes
		// from the attacker's hands and a power attack from the attack event name, so the per-weapon strength still applies
		RE::TESObjectWEAP* weap = hd ? hd->weapon : nullptr;
		if (!weap && aggressor) {
			for (bool left : { false, true }) {
				auto* obj = aggressor->GetEquippedObject(left);
				auto* w = obj ? obj->As<RE::TESObjectWEAP>() : nullptr;
				if (w && w->IsMelee() && !w->IsHandToHandMelee()) {
					weap = w;
					break;
				}
			}
		}
		if (weap) {
			a_job.hitWeaponForm = weap->GetFormID();
			switch (weap->GetWeaponType()) {
			case RE::WEAPON_TYPE::kOneHandSword: a_job.hitWeapon = 1; break;
			case RE::WEAPON_TYPE::kOneHandAxe: a_job.hitWeapon = 2; break;
			case RE::WEAPON_TYPE::kOneHandMace: a_job.hitWeapon = 3; break;
			case RE::WEAPON_TYPE::kTwoHandSword: a_job.hitWeapon = 4; break;
			case RE::WEAPON_TYPE::kTwoHandAxe: a_job.hitWeapon = 5; break;  // battleaxes and warhammers
			case RE::WEAPON_TYPE::kOneHandDagger: a_job.hitWeapon = 6; break;
			default: a_job.hitWeapon = 0; break;
			}
		}
		if (a_swing.find("power") != std::string::npos) {
			a_job.hitPower = true;
		}
		// [12/04 v33w] hit physics: the blow's real point and direction (Events.h HitFeed). Precision's record carries the weapon's
		// velocity at the contact (3D direction + speed); the engine's carries the point, and a direction for projectiles.
		// The point is kept in the anchor bone's frame: the body moves on for 0.5-0.8 s before the cut.
		a_job.forcedKill = std::exchange(_hintForced, false);
		{
			auto* body = SceneUtil::Body3D(a_victim);
			auto* anchor = body ? body->GetObjectByName(Settings::Get().anchorBone) : nullptr;
			RE::NiPoint3 world = anchor ? anchor->world.translate : a_victim->GetPosition() + RE::NiPoint3{ 0.0f, 0.0f, 80.0f };
			std::string feed = "no feed record (anchor bone used)";
			HitFeed::Rec rec;
			if (Settings::Get().hitPhysics && HitFeed::Latest(a_victim->GetFormID(), 2.5f, rec)) {
				const float off = anchor ? (rec.pos - anchor->world.translate).Length() : 0.0f;
				if (off < 150.0f) {   // a record far from the body is not this blow
					world = rec.pos;
					a_job.impactReal = true;
				}
				if (rec.vel.Length() > 30.0f) {
					a_job.hitSpeed = rec.vel.Length();
					a_job.hitDir3 = rec.vel / a_job.hitSpeed;
					a_job.hitValid = true;
					a_job.hitDir = a_job.hitDir3;
					a_job.hitSource = "Precision";
				} else if (rec.dir.Length() > 0.5f) {
					a_job.hitDir3 = rec.dir;
					if (!a_job.hitValid || a_job.hitSource == "attacker->victim") {
						a_job.hitValid = true;
						a_job.hitDir = rec.dir;
						a_job.hitSource = "HitData";
					}
				}
				feed = std::format("{} record {:.2f} s old, {:.0f} u from the anchor bone{}", rec.precision ? "Precision" : "engine",
					std::chrono::duration<float>(Clock::now() - rec.time).count(), off, a_job.impactReal ? "" : " - too far, not used");
			}
			if (a_job.hitDir3.Length() < 0.5f && a_job.hitValid) {
				a_job.hitDir3 = a_job.hitDir;   // horizontal attacker -> victim (or the engine's direction)
				const float l = a_job.hitDir3.Length();
				a_job.hitDir3 = l > 0.01f ? a_job.hitDir3 / l : RE::NiPoint3{};
			}
			// [12/04 v33z] the blow's momentum (Settings.h)
			{
				const auto& cfg = Settings::Get();
				constexpr float kU = 69.99125f;
				const float weight = weap ? static_cast<RE::TESWeightForm*>(weap)->weight : 0.0f;
				const bool measured = a_job.hitSpeed >= cfg.blowMinSpeed;
				const float speed = std::min(measured ? a_job.hitSpeed : cfg.blowDefaultSpeed, cfg.blowMaxSpeed);
				const float mEff = std::max(0.0f, cfg.blowArmMass) + std::clamp(cfg.blowWeaponShare, 0.0f, 1.0f) * weight * std::max(0.0f, cfg.blowKgPerWeight);
				a_job.blowImpulse = mEff * speed / kU * std::max(0.0f, cfg.blowStrength);
				a_job.blowSay = std::format("{:.1f} kg m/s = ({:.1f} kg arm + {:.0f}% of '{}' weight {:.1f} = {:.1f} kg) x {:.0f} u/s ({}) x strength {:.2f}", a_job.blowImpulse,
					cfg.blowArmMass, cfg.blowWeaponShare * 100.0f, weap ? weap->GetName() : "no weapon", weight, weight * cfg.blowKgPerWeight, speed,
					measured ? "blade speed from Precision" : (a_job.hitSpeed > 0.0f ? std::format("default: Precision gave {:.0f} u/s, not a blade speed", a_job.hitSpeed) : std::string("default: no blade speed")),
					cfg.blowStrength);
				logger::info("[Hit #{}] blow momentum: {}", a_job.id, a_job.blowSay);
			}
			// [12/04 v33y] the point rides on the ragdoll bone nearest to it. Game 03:51 (wolf): a bite at the ankle, kept in the
			// spine bone's frame 64 u away, had swung to 89 u from the upper half's centre by the cut.
			RE::NiAVObject* bind = anchor;
			std::string boundTo = "anchor bone";
			if (a_job.impactReal && body && Settings::Get().hitNearestBone) {
				float d = 0.0f;
				if (auto* n = SceneUtil::NearestBodyNode(body, world, &d)) {
					bind = n;
					a_job.impactBone = n->name.c_str();
					boundTo = std::format("'{}' ({:.0f} u from its body)", a_job.impactBone, d);
				}
			}
			if (bind) {
				const auto& t = bind->world;
				a_job.impactLocal = t.rotate.Transpose() * ((world - t.translate) * (t.scale != 0.0f ? 1.0f / t.scale : 1.0f));
			}
			logger::info("[Hit #{}] impact: {} | point ({:.0f},{:.0f},{:.0f}), rides on {} at local ({:+.1f},{:+.1f},{:+.1f}) | direction ({:+.2f},{:+.2f},{:+.2f}) | weapon speed {} | {}{}",
				a_job.id, feed, world.x, world.y, world.z, boundTo, a_job.impactLocal.x, a_job.impactLocal.y, a_job.impactLocal.z, a_job.hitDir3.x, a_job.hitDir3.y, a_job.hitDir3.z,
				a_job.hitSpeed > 0.0f ? std::format("{:.0f} u/s", a_job.hitSpeed) : std::string("not known"), HitFeed::Status(), a_job.forcedKill ? " | forced kill (tester)" : "");
		}
		const float agree = a_job.hitValid ? (a_job.hitDir.x * fromAttacker.x + a_job.hitDir.y * fromAttacker.y) : 0.0f;
		logger::info("[Hit #{}] {} dir ({:+.2f},{:+.2f},{:+.2f}) power={} weapon#{} '{}' | attacker {:08X} -> victim ({:+.2f},{:+.2f}) cos={:+.2f}{}", a_job.id,
			a_job.hitValid ? a_job.hitSource : "none", a_job.hitDir.x, a_job.hitDir.y, a_job.hitDir.z, a_job.hitPower, a_job.hitWeapon,
			weap ? weap->GetName() : "-",
			aggressor ? aggressor->GetFormID() : 0, fromAttacker.x, fromAttacker.y, agree, hd ? "" : " (no HitData)");
	}

	std::string Splitter::CutKick(Job& a_job, RE::Actor* a_victim, RE::Actor* a_copy)
	{
		auto& cfg = Settings::Get();
		if (!a_job.hitValid) {
			return "cut impulse: no hit direction";
		}
		// horizontal blow direction (the half is knocked along the swing, a little lifted so it does not drag on the floor)
		RE::NiPoint3 d{ a_job.hitDir.x, a_job.hitDir.y, 0.0f };
		const float l = d.Length();
		if (l < 0.05f) {
			return "cut impulse: vertical hit direction - skipped";
		}
		d = d / l;
		float speed = cfg.cutKickSpeed * cfg.cutKickMult[std::clamp(a_job.hitWeapon, 0, 6)] * (a_job.hitPower ? cfg.cutKickPowerMult : 1.0f);
		speed = std::clamp(speed, 0.0f, 800.0f);
		const RE::NiPoint3 up = d * speed + RE::NiPoint3{ 0.0f, 0.0f, cfg.cutKickLift * speed };
		const float lo = speed * cfg.cutKickLowerScale;
		const RE::NiPoint3 down = d * lo + RE::NiPoint3{ 0.0f, 0.0f, cfg.cutKickLift * lo };
		const auto r1 = SceneUtil::ApplyCutKick(a_job.victimRagdoll, SceneUtil::Body3D(a_victim), cfg.cutKickUpper, up);
		const auto r2 = SceneUtil::ApplyCutKick(a_job.copyRagdoll, a_copy->Get3D(), cfg.cutKickLower, down);
		logger::info("[CutKick #{}] {} dir ({:+.2f},{:+.2f}) {:.0f} u/s | upper {} | lower {}", a_job.id, a_job.hitSource, d.x, d.y, speed, r1, r2);
		return std::format("cut impulse {:.0f} u/s ({})", speed, a_job.hitSource);
	}

	// ------------------------------------------------------------------------------------------- [12/04 v33w] hit physics
	// User 03:03 (drawing): the blow comes in at the waist along its direction; the upper half turns one way, the lower half
	// the other, both go with the blow. "At health 0 the body just turns into a ragdoll where it stands and drops to the
	// floor - that movement is not there at all. Velocities handed out by hand cannot cope with real hits."
	// Measured (v33v, 02:49-02:55): the tester's kill has no blow in it (KillImpl without an attacker), the cut comes
	// 0.47-0.75 s after the death and found the pelvis already at 23-25 u (57 while it stands); the cut impulse was a speed
	// on two bodies per half, horizontal, never at the point of the hit.
	// Now: the blow is ONE impulse at its real point (HitFeed: Precision's contact point + weapon velocity, the engine's
	// HitData for projectiles; the anchor bone when neither is there) and each piece answers it as a rigid body
	// (SceneUtil::ApplyRigidImpulse): the whole body at a forced death, each half at the cut. The impulse budget at the cut
	// is the one the cut impulse always had (fCutKickSpeed x weapon x power, x mass of the bodies listed next to the cut).
	RE::NiPoint3 Splitter::ImpactPoint(const Job& a_job, RE::Actor* a_victim) const
	{
		auto* body = SceneUtil::Body3D(a_victim);
		RE::NiAVObject* anchor = body && !a_job.impactBone.empty() ? body->GetObjectByName(RE::BSFixedString{ a_job.impactBone.c_str() }) : nullptr;
		if (!anchor) {
			anchor = body ? body->GetObjectByName(Settings::Get().anchorBone) : nullptr;
		}
		if (!anchor) {
			return a_victim->GetPosition();
		}
		const auto& t = anchor->world;
		return t.rotate * (a_job.impactLocal * t.scale) + t.translate;
	}

	namespace
	{
		// [v33y] a piece's long axis from the victim's own bones (the copy's nodes are stale at the cut frame; the mass
		// distribution is no guide either - arms flung out make the shoulder line the widest axis of the upper half).
		// a_kind: 0 whole body (pelvis -> head), 1 upper half (anchor / Spine1 -> head), 2 lower half (calves -> pelvis)
		RE::NiPoint3 PieceAxis(RE::NiAVObject* a_body, int a_kind)
		{
			auto get = [&](const char* a_name) -> RE::NiAVObject* { return a_body ? a_body->GetObjectByName(RE::BSFixedString{ a_name }) : nullptr; };
			auto* head = get("NPC Head [Head]");
			auto* pel = get("NPC Pelvis [Pelv]");
			RE::NiPoint3 d{};
			if (a_kind == 0 && head && pel) {
				d = head->world.translate - pel->world.translate;
			} else if (a_kind == 1) {
				auto* sp = a_body ? a_body->GetObjectByName(Settings::Get().anchorBone) : nullptr;
				if (head && sp) {
					d = head->world.translate - sp->world.translate;
				}
			} else if (a_kind == 2) {
				auto* lc = get("NPC L Calf [LClf]");
				auto* rc = get("NPC R Calf [RClf]");
				if (pel && lc && rc) {
					d = pel->world.translate - (lc->world.translate + rc->world.translate) * 0.5f;
				}
			}
			const float l = d.Length();
			return l > 5.0f ? d / l : RE::NiPoint3{};
		}
	}

	RE::NiPoint3 Splitter::BlowDir(const Job& a_job) const
	{
		// a blow that goes down into the floor moves nothing: its downward part counts fHitDownMult (Precision's own
		// fHitImpulseDownwardsMultiplier is 0.5 in this mod list)
		RE::NiPoint3 d = a_job.hitDir3;
		if (d.z < 0.0f) {
			d.z *= std::clamp(Settings::Get().hitDownMult, 0.0f, 1.0f);
		}
		const float l = d.Length();
		return l > 0.01f ? d / l : RE::NiPoint3{};
	}

	bool Splitter::DeathPush(Job& a_job, RE::Actor* a_victim)
	{
		const auto& cfg = Settings::Get();
		constexpr float kU = 69.99125f;
		auto* body = SceneUtil::Body3D(a_victim);
		RE::NiPoint3 before{};
		int dyn = 0, key = 0;
		if (!body || !SceneUtil::MeanVelocity(body, before, &dyn, &key) || dyn < 4) {
			if (a_job.deathPushTries == 0 || a_job.deathPushTries == 40) {
				logger::info("[HitPhys #{}] death push waits: {} dynamic / {} keyframed ragdoll bodies at tick {}", a_job.id, dyn, key, a_job.ticks);
			}
			return false;
		}
		const RE::NiPoint3 dir = BlowDir(a_job);
		if (dir.Length() < 0.5f) {
			logger::info("[HitPhys #{}] death push: no direction", a_job.id);
			return true;
		}
		// whole-body mass x fDeathPushSpeed: the push a forced kill lacks (a real kill gets the game's own - logged at the cut)
		const RE::NiPoint3 axis = PieceAxis(body, 0);
		const int lever = cfg.hitAxisLever && axis.Length() > 0.5f ? 2 : (a_job.impactReal ? 0 : 1);
		SceneUtil::RigidHit probe = SceneUtil::ApplyRigidImpulse(nullptr, body, ImpactPoint(a_job, a_victim), RE::NiPoint3{}, cfg.hitMaxLever, cfg.hitMaxSpin, cfg.hitMaxSpeed,
			lever, &axis);
		if (!probe.ok) {
			return false;
		}
		// momentum model: (1 - fBlowCutShare) of the blow's momentum; before: fDeathPushSpeed x whole-body mass (forced kills only)
		const float jA = cfg.blowMomentum ? a_job.blowImpulse * (1.0f - std::clamp(cfg.blowCutShare, 0.0f, 1.0f)) : std::clamp(cfg.deathPushSpeed, 0.0f, 600.0f) / kU * probe.mass;
		const float speed = probe.mass > 0.0f ? jA / probe.mass * kU : 0.0f;
		const auto point = ImpactPoint(a_job, a_victim);
		const auto r = SceneUtil::ApplyRigidImpulse(nullptr, body, point, dir * jA, cfg.hitMaxLever, cfg.hitMaxSpin, cfg.hitMaxSpeed, lever, &axis);
		auto* pel = body->GetObjectByName(RE::BSFixedString{ "NPC Pelvis [Pelv]" });
		logger::info("[HitPhys #{}] blow on the whole body ({}, {} kill, tick {}, {:.0f} ms after the split was queued): at ({:.0f},{:.0f},{:.0f}){} along ({:+.2f},{:+.2f},{:+.2f}), {:.0f} u/s x whole body | {} | body moved ({:+.0f},{:+.0f},{:+.0f}) u/s before | pelvis z {:.0f}",
			a_job.id, cfg.blowMomentum ? std::format("{:.1f} of {:.1f} kg m/s", jA, a_job.blowImpulse) : std::string("fDeathPushSpeed"), a_job.forcedKill ? "forced" : "real", a_job.ticks, MsSince(a_job.t0), point.x, point.y, point.z, a_job.impactReal ? std::format(" (on {})", a_job.impactBone) : std::string(" (anchor bone)"), dir.x, dir.y, dir.z, speed, r.text, before.x, before.y,
			before.z, pel ? pel->world.translate.z : 0.0f);
		return true;
	}

	std::string Splitter::HitImpulse(Job& a_job, RE::Actor* a_victim, RE::Actor* a_copy)
	{
		const auto& cfg = Settings::Get();
		constexpr float kU = 69.99125f;
		auto* up3D = SceneUtil::Body3D(a_victim);
		auto* lo3D = a_copy ? a_copy->Get3D() : nullptr;
		// what the kill itself left the body with (a real kill: the game's / Precision's own push; a forced one: the death push)
		RE::NiPoint3 carried{};
		int dyn = 0, key = 0;
		const bool moving = SceneUtil::MeanVelocity(up3D, carried, &dyn, &key);
		// [fix v33z] from the VICTIM's bones: the copy's nodes are stale at this frame - this number always read ~57 (standing)
		auto* pel = up3D ? up3D->GetObjectByName(RE::BSFixedString{ "NPC Pelvis [Pelv]" }) : nullptr;
		float lowest = pel ? pel->world.translate.z : 0.0f;
		for (const char* b : { "NPC L Foot [Lft ]", "NPC R Foot [Rft ]", "NPC L Calf [LClf]", "NPC R Calf [RClf]" }) {
			if (auto* o = up3D ? up3D->GetObjectByName(RE::BSFixedString{ b }) : nullptr) {
				lowest = std::min(lowest, o->world.translate.z);
			}
		}
		const std::string state = std::format("at the cut: victim bodies {} dynamic / {} keyframed, moving ({:+.0f},{:+.0f},{:+.0f}) u/s, pelvis {:.0f} u above its lowest leg bone", dyn, key,
			moving ? carried.x : 0.0f, moving ? carried.y : 0.0f, moving ? carried.z : 0.0f, pel ? pel->world.translate.z - lowest : 0.0f);
		const RE::NiPoint3 dir = BlowDir(a_job);
		if (!a_job.hitValid || dir.Length() < 0.5f) {
			logger::info("[HitPhys #{}] no blow direction - nothing added | {}", a_job.id, state);
			return "hit impulse: no direction";
		}
		float speed = cfg.cutKickSpeed * cfg.cutKickMult[std::clamp(a_job.hitWeapon, 0, 6)] * (a_job.hitPower ? cfg.cutKickPowerMult : 1.0f);
		speed = std::clamp(speed, 0.0f, 800.0f);
		const auto point = ImpactPoint(a_job, a_victim);
		float mUp = SceneUtil::ListedMass(a_job.victimRagdoll, up3D, cfg.cutKickUpper);
		float mLo = SceneUtil::ListedMass(a_job.copyRagdoll, lo3D, cfg.cutKickLower);
		float loScale = cfg.cutKickLowerScale;
		if (cfg.blowMomentum) {
			// the blade passes through: fBlowCutShare of its momentum, half on each cut face (speed x mass below = that impulse)
			const float jFace = a_job.blowImpulse * std::clamp(cfg.blowCutShare, 0.0f, 1.0f) * 0.5f;
			speed = 100.0f;
			loScale = 1.0f;
			mUp = mLo = jFace / (speed / kU);
		}
		// both axes from the victim's bones: the copy was just matched to that pose, its own nodes are not there yet
		const RE::NiPoint3 axUp = PieceAxis(up3D, 1);
		const RE::NiPoint3 axLo = PieceAxis(up3D, 2);
		const int plain = a_job.impactReal ? 0 : 1;
		// [v33z] the cut-phase share acts ON THE CUT FACES: the blade that parts the body passes through the cut, wherever it
		// touched first. Games 08:27 / 08:29: the first contact was a hand / a forearm at the height of each half's own centre
		// -> 2-5 u of lever, 0.06-0.33 rad/s. The cut's place is the anchor bone (the victim's, at this frame).
		RE::NiPoint3 facePoint = point;
		if (cfg.blowMomentum) {
			if (auto* cutBone = up3D ? up3D->GetObjectByName(cfg.anchorBone) : nullptr) {
				facePoint = cutBone->world.translate;
			}
		}
		const auto rUp = SceneUtil::ApplyRigidImpulse(&a_job.victimRagdoll, up3D, facePoint, dir * (speed / kU * mUp), cfg.hitMaxLever, cfg.hitMaxSpin, cfg.hitMaxSpeed,
			cfg.hitAxisLever && axUp.Length() > 0.5f ? 2 : plain, &axUp);
		const auto rLo = SceneUtil::ApplyRigidImpulse(&a_job.copyRagdoll, lo3D, facePoint, dir * (speed * loScale / kU * mLo), cfg.hitMaxLever, cfg.hitMaxSpin,
			cfg.hitMaxSpeed, cfg.hitAxisLever && axLo.Length() > 0.5f ? 2 : plain, &axLo);
		logger::info("[HitPhys #{}] blow ({}) at ({:.0f},{:.0f},{:.0f}){} along ({:+.2f},{:+.2f},{:+.2f}), weapon speed {} | {} {:.0f} u/s x {:.1f} kg upper, {:.0f} u/s x {:.1f} kg lower | {}",
			a_job.id, a_job.hitSource, point.x, point.y, point.z, a_job.impactReal ? std::format(" (on {})", a_job.impactBone) : std::string(" (anchor bone)"), dir.x, dir.y, dir.z,
			a_job.hitSpeed > 0.0f ? std::format("{:.0f} u/s", a_job.hitSpeed) : std::string("not known"),
			cfg.blowMomentum ? std::format("momentum {:.1f} kg m/s, {:.0f}% at the cut ({:.0f},{:.0f},{:.0f}), half per face =", a_job.blowImpulse, cfg.blowCutShare * 100.0f, facePoint.x, facePoint.y, facePoint.z) : std::string("budget"), speed, mUp,
			speed * loScale, mLo, state);
		logger::info("[HitPhys #{}]   upper half: {} | masses: {}", a_job.id, rUp.ok ? rUp.text : rUp.text + " - nothing done", rUp.masses);
		logger::info("[HitPhys #{}]   lower half: {} | masses: {}", a_job.id, rLo.ok ? rLo.text : rLo.text + " - nothing done", rLo.masses);
		return cfg.blowMomentum ? std::format("blow momentum {:.1f} kg m/s, {:.0f}% at the cut ({})", a_job.blowImpulse, cfg.blowCutShare * 100.0f, a_job.hitSource) :
		                          std::format("hit impulse {:.0f} u/s at the blow's point ({})", speed, a_job.hitSource);
	}

	// [12/04 v33v] game 21:38-21:46 (v33u, three kills): the cut impulse moves only the lower half's pelvis + spine stub
	// (156-211 u/s); the legs keep standing, fold, and the pelvis comes down between them with its opening still up (first look
	// 21 / 37 deg). Turning the whole half 1.6 s later laid it down only while it was still on its knees. Here, at the cut, the
	// half still stands ([Apart] lower centre z 32-43): every leg body gets the velocity of one rigid fall about the feet along
	// the blow, v = w x (r - feet), w = (cut impulse speed on the pelvis) / (pelvis height) - the pelvis itself gets nothing on
	// top of the cut impulse, only the spin. Not standing (pelvis lower than fLayCutMinHeight above the lowest leg bone), no blow
	// direction or keyframed bodies: nothing is done and [Lay] watches it as before.
	std::string Splitter::FallAtCut(Job& a_job, RE::Actor* a_copy)
	{
		const auto& cfg = Settings::Get();
		auto* root = a_copy ? a_copy->Get3D() : nullptr;
		auto* pel = root ? root->GetObjectByName(RE::BSFixedString{ "NPC Pelvis [Pelv]" }) : nullptr;
		if (!pel) {
			return "fall at the cut: no pelvis";
		}
		RE::NiPoint3 d{ a_job.hitDir.x, a_job.hitDir.y, 0.0f };
		if (!a_job.hitValid || d.Length() < 0.05f) {
			logger::info("[LayCut #{}] no horizontal blow direction - the lower half is left to the cut impulse", a_job.id);
			return "fall at the cut: no blow direction";
		}
		d = d / d.Length();
		auto at = [&](const char* a_n) {
			auto* o = root->GetObjectByName(RE::BSFixedString{ a_n });
			return o ? o->world.translate : pel->world.translate;
		};
		static const char* kLegs[] = { "NPC L Thigh [LThg]", "NPC R Thigh [RThg]", "NPC L Calf [LClf]", "NPC R Calf [RClf]", "NPC L Foot [Lft ]", "NPC R Foot [Rft ]" };
		const RE::NiPoint3 pp = pel->world.translate;
		const RE::NiPoint3 feet = (at("NPC L Foot [Lft ]") + at("NPC R Foot [Rft ]")) * 0.5f;
		float lowest = pp.z;
		for (const char* b : kLegs) {
			lowest = std::min(lowest, at(b).z);
		}
		const float h = pp.z - lowest;
		RE::NiPoint3 centre{};
		int keyframed = 0;
		SceneUtil::VisibleCenter(a_job.copyRagdoll, root, centre, &keyframed);
		float speed = cfg.cutKickSpeed * cfg.cutKickMult[std::clamp(a_job.hitWeapon, 0, 6)] * (a_job.hitPower ? cfg.cutKickPowerMult : 1.0f);
		speed = std::clamp(speed, 0.0f, 800.0f) * cfg.cutKickLowerScale;   // what CutKick gave the pelvis
		const RE::NiPoint3 rel = feet - pp;
		if (h < std::clamp(cfg.layCutMinHeight, 10.0f, 80.0f) || keyframed > 0 || speed < 1.0f) {
			logger::info("[LayCut #{}] lower half not tipped at the cut: pelvis {:.0f} u above its lowest leg bone (standing from {:.0f}), feet ({:+.0f},{:+.0f}) from the pelvis, {} keyframed visible bodies, cut impulse on the pelvis {:.0f} u/s",
				a_job.id, h, cfg.layCutMinHeight, rel.x, rel.y, keyframed, speed);
			return std::format("fall at the cut: not standing ({:.0f} u) / keyframed {}", h, keyframed);
		}
		const float spin = std::min(speed / h, std::clamp(cfg.layCutMaxSpin, 0.0f, 6.5f));
		const RE::NiPoint3 w = RE::NiPoint3{ -d.y, d.x, 0.0f } * spin;   // up x blow: the top goes along the blow
		const RE::NiPoint3 pivot{ feet.x, feet.y, lowest };
		int bodies = 0;
		std::string parts;
		for (const char* b : kLegs) {
			const RE::NiPoint3 r = at(b) - pivot;
			RE::NiPoint3 dv = w.Cross(r);
			dv.z = std::max(dv.z, 0.0f);   // nothing is pushed into the floor
			const std::vector<std::string> one{ b };
			const int n = SceneUtil::PushBodies(root, one, dv, w);
			bodies += n;
			std::string nm = b;
			const auto lb = nm.find('[');
			parts += std::format(" {} {:.0f}{}", lb != std::string::npos ? nm.substr(lb + 1, nm.size() - lb - 2) : nm, dv.Length(), n ? "" : "(no body)");
		}
		const std::vector<std::string> trunk{ "NPC Pelvis [Pelv]", "NPC Spine [Spn0]" };
		bodies += SceneUtil::PushBodies(root, trunk, RE::NiPoint3{}, w);   // speed from the cut impulse, only the spin here
		logger::info("[LayCut #{}] standing lower half (pelvis {:.0f} u above its feet, feet ({:+.0f},{:+.0f}) from the pelvis) falls like a pole about its feet along the blow ({:+.2f},{:+.2f}): {:.1f} rad/s = pelvis {:.0f} u/s from the cut impulse | legs u/s:{} | {} bodies",
			a_job.id, h, rel.x, rel.y, d.x, d.y, spin, speed, parts, bodies);
		return std::format("fall at the cut {:.1f} rad/s", spin);
	}

	void Splitter::Finish(Job& a_job)
	{
		std::string line;
		for (auto& t : a_job.timings) {
			line += t + " | ";
		}
		// [EXTRA] timing log per stage - tells exactly which step is slow
		logger::info("[Split #{}] done in {:.1f} ms total :: {}", a_job.id, MsSince(a_job.t0), line);
		Report(std::format("분할 #{} 완료 {:.0f} ms\n{}\n{}\n{}\n물리: {}", a_job.id, MsSince(a_job.t0), line,
			a_job.upper ? a_job.upper->summary : "", a_job.lower ? a_job.lower->summary : "", a_job.ragdoll));

		if (a_job.upper) {
			_lastUpper = a_job.upper->actor;
		}
		if (a_job.lower) {
			_lastLower = a_job.lower->actor;
		}
		auto& cfg = Settings::Get();
		Active a;
		a.id = a_job.id;
		a.copy = a_job.copy;
		a.upper = std::move(a_job.upper);
		a.lower = std::move(a_job.lower);
		if (a.upper) {
			if (auto vv = a.upper->actor.get()) {
				a.victimId = vv->GetFormID();   // [v49h72]
			}
		}
		if (auto cc = a.copy.get()) {   // [v49h73]
			a.copyId = cc->GetFormID();
			a.copyBase = StableBase(cc.get());
			_copyBases[a.copyId] = a.copyBase;
		}
		a.victimRagdoll = std::move(a_job.victimRagdoll);
		a.copyRagdoll = std::move(a_job.copyRagdoll);
		a.apartDir = a_job.apartDir;
		a.guardUntil = Clock::now() + std::chrono::milliseconds(static_cast<long long>(cfg.guardSeconds * 1000.0f));
		a.recordUntil = Clock::now() + std::chrono::seconds(60);
		a.t0 = Clock::now();
		a.spinUntil = Clock::now() + std::chrono::milliseconds(static_cast<long long>(cfg.cutKickSpinSeconds * 1000.0f));
		if (a_job.hitValid) {
			RE::NiPoint3 hb{ a_job.hitDir.x, a_job.hitDir.y, 0.0f };
			if (hb.Length() > 0.05f) {
				a.layBlow = hb * (1.0f / hb.Length());
				if (cfg.cutKick) {
					a.layKick = std::clamp(cfg.cutKickSpeed * cfg.cutKickMult[std::clamp(a_job.hitWeapon, 0, 6)] * (a_job.hitPower ? cfg.cutKickPowerMult : 1.0f), 0.0f, 800.0f) *
					            cfg.cutKickLowerScale;
				}
			}
		}
		a.laySource = a_job.hitValid ? a_job.hitSource : "none";
		a.layNext = Clock::now() + std::chrono::milliseconds(static_cast<long long>(std::max(0.2f, cfg.layFirst) * 1000.0f));
		a.launchUntil = Clock::now() + std::chrono::milliseconds(static_cast<long long>(cfg.launchGuardSeconds * 1000.0f));
		a.massRatio = SceneUtil::MassRatio(a.victimRagdoll);
		logger::info("[Split #{}] upper half = {:.0f}% of the whole ragdoll mass (outside kicks are scaled to this)", a.id, a.massRatio * 100.0f);
		a.expire = Clock::now() + std::chrono::milliseconds(static_cast<long long>(cfg.cleanupSeconds * 1000.0f));
		a.silenceUntil = a_job.silenceUntil;
		a.silenced = a_job.silenced;
		RememberCut(a, a_job.plane);
		SetupBleeders(a, a_job.plane);
		SceneUtil::DecalSpyWindow(30000, 300, a.id);  // [05:36] EBT's own death pool under the upper half too, for comparison
		if (cfg.lowerPool) {
			a.poolLeft = std::clamp(std::min(cfg.lowerPoolSteps, std::max(1, cfg.lowerPoolMaxSteps)), 1, 40) + std::clamp(cfg.lowerPoolPoints, 1, 6);
			a.poolSet = static_cast<int>(a.id % 4);
			a.poolNext = Clock::now() + std::chrono::milliseconds(static_cast<int>(std::max(0.0f, cfg.lowerPoolDelay) * 1000.0f));
		}
		if (cfg.upperPool) {
			a.upPool.left = std::clamp(std::min(cfg.lowerPoolSteps, std::max(1, cfg.lowerPoolMaxSteps)), 1, 40) + std::clamp(cfg.lowerPoolPoints, 1, 6);
			a.upPool.set = static_cast<int>((a.id + 2) % 4);   // another EBT set than the lower half's
			a.upPool.next = Clock::now() + std::chrono::milliseconds(static_cast<int>(std::max(0.0f, cfg.lowerPoolDelay) * 1000.0f) + 120);
		}
		_active.push_back(std::move(a));
	}

	// ---------------------------------------------------------------- tester

	bool Splitter::Preview(RE::Actor* a_actor, Geo::Keep a_keep)
	{
		if (!a_actor || !SceneUtil::Body3D(a_actor)) {
			Report("미리보기: 대상의 3D가 없습니다");
			return false;
		}
		// one preview per actor - replace an older one
		for (auto it = _previews.begin(); it != _previews.end(); ++it) {
			if ((*it)->actor.get().get() == a_actor) {
				Geo::Restore(**it);
				_previews.erase(it);
				break;
			}
		}
		auto cut = std::make_unique<Geo::ActorCut>();
		cut->actor = a_actor->GetHandle();
		cut->keep = a_keep;
		cut->plane = PlaneFromSettings();
		{
			std::string ri;
			cut->plane.offset += Geo::InflatedCutRaise(a_actor, cut->plane, ri);
			if (!ri.empty()) logger::info("[CutRaise preview] {}", ri);
		}
		const bool ok = Geo::Apply(*cut);
		Report(std::format("미리보기 ({}): {}", a_keep == Geo::Keep::kUpper ? "상체만" : "하체만", cut->summary));
		if (ok) {
			_previews.push_back(std::move(cut));
			_hasWork = true;
		}
		return ok;
	}

	void Splitter::ClearPreviews()
	{
		for (auto& p : _previews) {
			Geo::Restore(*p);
		}
		_previews.clear();
		Report("미리보기를 모두 되돌렸습니다");
	}

	bool Splitter::RemoveSplitOf(RE::Actor* a_victim)
	{
		if (!a_victim) {
			return false;
		}
		for (auto it = _active.begin(); it != _active.end(); ++it) {
			auto v = it->upper ? it->upper->actor.get() : RE::NiPointer<RE::Actor>{};
			if (v.get() != a_victim) {
				continue;
			}
			RE::FormID copyId = 0;
			if (auto copy = it->copy.get()) {
				copyId = copy->GetFormID();
				DeleteCopy(copy.get(), it->copyRagdoll);
			}
			logger::info("[Split #{}] removed together: upper {:08X} + lower copy {:08X}", it->id, a_victim->GetFormID(), copyId);
			_active.erase(it);
			return true;
		}
		// [v45b] a stabbed corpse: its wound / pocket / loops go with it
		for (auto it = _stabs.begin(); it != _stabs.end(); ++it) {
			auto v = it->victim.get();
			if (v.get() != a_victim) continue;
			if (it->cut) Geo::Restore(*it->cut);
			logger::info("[Stab #{}] removed with {:08X}", it->id, a_victim->GetFormID());
			_stabs.erase(it);
			return true;
		}
		return false;
	}

	// ---------------------------------------------------------------- [12/06 v45a] deep stab

	bool Splitter::WantsStab(RE::Actor* a_attacker, RE::TESObjectWEAP* a_weapon, bool a_corpse, std::string* a_why)
	{
		auto& cfg = Settings::Get();
		if (!cfg.enabled || !cfg.stabOn) {
			return false;
		}
		if (a_weapon && !a_weapon->IsMelee()) {
			return false;
		}
		const std::string wc = ToLower(DFRule::WeaponClass(a_attacker, a_weapon));
		if (std::find(cfg.stabWeapons.begin(), cfg.stabWeapons.end(), wc) == cfg.stabWeapons.end()) {
			return false;
		}
		if (a_corpse && !cfg.stabCorpse) {
			if (a_why) *a_why = "a corpse hit (Stab.bCorpseHits 0)";
			return false;
		}
		std::uniform_real_distribution<float> roll(0.0f, 100.0f);
		const float r = roll(_rng);
		if (r >= cfg.stabChance) {
			if (a_why) *a_why = std::format("{} blow, roll {:.0f} >= Stab.fChance {:.0f}", wc, r, cfg.stabChance);
			return false;
		}
		if (a_why) *a_why = std::format("{} blow (Stab.sWeaponClasses), roll {:.0f} < {:.0f}", wc, r, cfg.stabChance);
		return true;
	}

	bool Splitter::QueueStab(RE::Actor* a_victim, const char* a_reason, bool a_force, int a_kind, bool a_allowPlayer, RE::FormID a_weapon, bool a_power)
	{
		auto& cfg = Settings::Get();
		if (!_ready || !cfg.enabled || !a_victim) {
			return false;
		}
		const auto id = a_victim->GetFormID();
		const char* name = a_victim->GetDisplayFullName();
		auto reject = [&](const char* a_why) {
			logger::info("[Stab] skip '{}' ({:08X}): {}", name ? name : "?", id, a_why);
			if (a_force) {
				Report(std::format("깊은 자상 안 함: {} ({})", name ? name : "?", a_why));
			}
			return false;
		};
		if (!cfg.stabOn && !a_force) return false;
		if (IsCopy(id)) return false;
		if (_processed.contains(id)) return reject("already split / stabbed");
		if (const char* ex = Excluded(a_victim, a_allowPlayer, a_force)) return reject(ex);   // [v46d] player / followers
		auto* root = SceneUtil::Body3D(a_victim);
		if (!root) return reject("no 3D loaded");
		if (std::string why; !Geo::HasTorsoMesh(root, why)) return reject(why.c_str());
		if (std::string why; ShrunkBody(root, why)) return reject(why.c_str());   // [v49h74]
		auto* race = a_victim->GetRace();
		if (!race || !race->HasKeywordString("ActorTypeNPC")) return reject("not a humanoid race");
		for (const auto& kw : cfg.excludeKeywords) {
			if (a_victim->HasKeywordString(kw)) return reject("excluded keyword");
		}
		if (cfg.dryRun) {
			logger::info("[DryRun] would stab '{}' ({:08X}) reason={}", name ? name : "?", id, a_reason);
			return false;
		}
		StabEntry e;
		e.id = _nextId++;
		e.hitWeapon = a_weapon;
		e.hitPower = a_power;
		e.victim = a_victim->GetHandle();
		e.ref = static_cast<RE::TESObjectREFR*>(a_victim)->GetHandle();
		e.t0 = Clock::now();
		e.applyAt = e.t0 + std::chrono::milliseconds(static_cast<int>(std::clamp(cfg.stabDelay, 0.0f, 5.0f) * 1000.0f));
		if (a_kind == 1 || a_kind == 2) {
			e.horiz = a_kind == 2;
		} else {
			std::uniform_real_distribution<float> u01(0.0f, 1.0f);
			e.horiz = u01(_rng) < std::clamp(cfg.stabHzChance, 0.0f, 1.0f);
		}
		_processed.insert(id);
		Inflation::Request(a_victim);   // what fills the body (FHU pools answer a frame or more later)
		Geo::SnapshotClean(a_victim, root, true);   // clean triangles / vertices for the restore before a load; [v49h39] NPC vertex data too
		std::string bellyInfo = "off";
		if (cfg.stabBelly0 && Inflation::HaveMorphs()) {
			bellyInfo.clear();
			Inflation::GovernBelly(a_victim, 0.0f, Inflation::MorphCap(), cfg.bellyNodeScaleCap, &bellyInfo);
		}
		logger::info("[Stab #{}] start '{}' ({:08X}) reason={} force={} dead={} | {} slit ({}) | cut in {:.2f} s | belly to 0: {}", e.id, name ? name : "?", id, a_reason,
			a_force, a_victim->IsDead(), e.horiz ? "ACROSS" : "DOWN", a_kind == 0 ? std::format("Stab.fHorizontalChance {:.2f}", cfg.stabHzChance) : std::string("forced"),
			cfg.stabDelay, bellyInfo);
		_lastStab = a_victim->GetHandle();
		_stabs.push_back(std::move(e));
		// past the budget: the oldest stabbed corpse is closed again (its slit / pocket / loops go)
		while (static_cast<int>(_stabs.size()) > std::max(1, cfg.stabMax)) {
			auto& o = _stabs.front();
			if (o.cut) {
				Geo::Restore(*o.cut);
			}
			logger::info("[Stab #{}] closed again: more than Stab.iMax={} stabbed corpses", o.id, cfg.stabMax);
			_stabs.pop_front();
		}
		_hasWork = true;
		return true;
	}

	void Splitter::ClearStabs()
	{
		const auto n = _stabs.size();
		for (auto& e : _stabs) {
			if (e.cut) {
				Geo::Restore(*e.cut);
			}
		}
		_stabs.clear();
		if (n) {
			logger::info("[Stab] {} stab(s) closed (cleared)", n);
		}
	}

	void Splitter::TickStab(StabEntry& a_s)
	{
		auto& cfg = Settings::Get();
		const auto now = Clock::now();
		auto vp = a_s.victim.get();
		auto* v = vp.get();
		if (!v) {
			a_s.state = 2;
			return;
		}
		if (a_s.state == 0) {
			if (now < a_s.applyAt) {
				return;
			}
			if (!SceneUtil::Body3D(v)) {
				if (++a_s.tries > 600) {
					a_s.state = 2;
					logger::info("[Stab #{}] given up: no 3D", a_s.id);
				}
				return;
			}
			a_s.cut = std::make_unique<Geo::ActorCut>();
			a_s.cut->actor = v->GetHandle();
			a_s.cut->stab = true;
			a_s.cut->stabHoriz = a_s.horiz;
			a_s.cut->keep = Geo::Keep::kUpper;
			const bool ok = Geo::Apply(*a_s.cut);
			Report(std::format("깊은 자상 #{} ({}): {}{}", a_s.id, a_s.horiz ? "가로" : "세로", ok ? "열림" : "실패 - 로그 확인", a_s.restored ? " (세이브 로드 후 복원)" : ""));
			if (!ok) {
				logger::warn("[Stab #{}] the cut failed: {}", a_s.id, a_s.cut->summary);
				Geo::Restore(*a_s.cut);
				a_s.cut.reset();
				a_s.state = 2;
				return;
			}
			a_s.state = 1;
			if (cfg.stabSfx && !a_s.restored) {   // [v49h38] opened again after a load: silent
				PlayStabSound(a_s, v);
			}
			a_s.gemAt = now + std::chrono::milliseconds(static_cast<int>(std::clamp(cfg.sgoGemDropDelay, 0.0f, 5.0f) * 1000.0f));
			a_s.contentsAt = now + std::chrono::milliseconds(static_cast<int>(std::clamp(cfg.contentsDelay, 0.0f, 10.0f) * 1000.0f));
			a_s.nextBelly = now + std::chrono::milliseconds(500);
		}
		if (a_s.state != 1 || !a_s.cut) {
			return;
		}
		{   // [v49h66b] a stabbed player / follower: a rebuilt shape is held back only when it brings nothing new
			auto sv = a_s.victim.get();
			a_s.cut->strictRebuilds = sv && (sv->IsPlayerRef() || IsFollower(sv.get()));
		}
		Geo::Watch(*a_s.cut);
		// the belly stays at 0 (FILL HER UP / Soul Gem Oven keep writing it)
		if (cfg.stabBelly0 && Inflation::HaveMorphs() && now >= a_s.nextBelly) {
			a_s.nextBelly = now + std::chrono::milliseconds(static_cast<int>(std::clamp(cfg.morphSyncInterval, 0.1f, 10.0f) * 1000.0f));
			std::string gi;
			if (Inflation::GovernBelly(v, 0.0f, Inflation::MorphCap(), cfg.bellyNodeScaleCap, &gi) > 0 && a_s.bellyLogs < 8) {
				++a_s.bellyLogs;
				logger::info("[Stab #{}] belly held at 0: {}", a_s.id, gi);
			}
		}
		// Soul Gem Oven gems: the game's own Soul Gem Fragments out of the wound (as on a split)
		if (cfg.sgoGemDrop && a_s.gemState == 0 && now >= a_s.gemAt) {
			a_s.gemState = 1;
			const auto f = Inflation::Get(v->GetFormID());
			const float gemPct = f.sgo ? std::max(f.sgoPreg, std::clamp(f.sgoBelly - f.sgoInfl, 0.0f, 1.0f)) : 0.0f;
			RE::NiPoint3 at, out;
			const bool haveMouth = Geo::StabMouthWorld(*a_s.cut, at, out);
			if (gemPct <= 0.0005f) {
				logger::info("[Stab #{}] no soul gem fragments: {}", a_s.id,
					f.sgo ? std::format("Soul Gem Oven reads pregnant {:.0f}%, belly {:.0f}%, inflated {:.0f}%", f.sgoPreg * 100.0f, f.sgoBelly * 100.0f, f.sgoInfl * 100.0f) :
							"no Soul Gem Oven read for this actor");
			} else if (!haveMouth) {
				logger::info("[Stab #{}] soul gem fragments: the slit is not found on the body - none dropped", a_s.id);
			} else {
				const int n = std::clamp(static_cast<int>(std::ceil(gemPct * 6.0f - 1e-3f)), 1, 6);
				static std::mt19937 rng{ std::random_device{}() };
				std::uniform_real_distribution<float> off(-1.5f, 1.5f);
				std::uniform_int_distribution<int> kind(0, 4);
				int placed = 0;
				const RE::NiPoint3 c = at + out * 6.0f;
				for (int i = 0; i < n; ++i) {
					auto* base = RE::TESForm::LookupByID<RE::TESObjectMISC>(0x00067181 + kind(rng));
					if (!base) continue;
					auto ref = v->PlaceObjectAtMe(base, false);
					if (!ref) continue;
					ref->SetPosition(RE::NiPoint3{ c.x + off(rng), c.y + off(rng), c.z + 2.0f + 1.5f * static_cast<float>(i) });
					++placed;
				}
				logger::info("[Stab #{}] Soul Gem Oven gems {:.0f}% -> {} of {} Soul Gem Fragment(s) dropped out of the wound at ({:.0f},{:.0f},{:.0f})", a_s.id, gemPct * 100.0f,
					placed, n, c.x, c.y, c.z);
			}
		}
		// the vaginal fill's white floor texture (as the flat halves: FILL HER UP's fluid, Soul Gem Oven leaves no white)
		if (a_s.contentsState == 0 && now >= a_s.contentsAt) {
			const auto f = Inflation::Get(v->GetFormID());
			if (!(f.fhu && f.fhuReads < 3 && now < a_s.contentsAt + 3s)) {
				a_s.contentsState = 1;
				const float vf = f.fhu ? f.vag / std::max(0.01f, f.poolV) : 0.0f;
				if (f.fhu && f.vag > 0.05f && cfg.fluidFloorDecal && !cfg.fluidParticles) {
					Inflation::PlayV31b(v->GetHandle(), 3, std::string(), cfg.uterusV31bAmount, -1.0f,
						std::format("[Stab #{}] vaginal fill {:.2f} ({:.0f}% of the pool) - white floor texture under the vagina", a_s.id, f.vag, vf * 100.0f));
				} else {
					logger::info("[Stab #{}] no vaginal floor texture: {}", a_s.id, Inflation::Describe(f));
				}
			}
		}
		TickFluidFloorOn(a_s.id, a_s.ref, a_s.t0, a_s.fluidFloor);
	}

	void Splitter::ClearAll()
	{
		CumJet::ClearAll();   // [v43g]
		ClearPreviews();
		ClearStabs();   // [v45a]
		for (auto& a : _active) {
			if (auto copy = a.copy.get()) {
				DeleteCopy(copy.get(), a.copyRagdoll);
			}
		}
		const auto n = _active.size();
		_active.clear();
		OrganSystem::Get().Clear();
		Report(std::format("분할 사본 {}개 정리", n));
	}

	// ---------------------------------------------------------------- cleanup

	void Splitter::TrackRef(RE::TESObjectREFR* a_ref)
	{
		// [16:30] the form list is no longer written (save-load crash, see ResetCopyList); _copies goes to the co-save
		if (a_ref) {
			_hasWork = true;
		}
	}

	void Splitter::DeleteCopy(RE::TESObjectREFR* a_copy)
	{
		if (!a_copy) {
			return;
		}
		_copies.erase(a_copy->GetFormID());
		_copyWear.erase(a_copy->GetFormID());
		SwingProbe::ForgetMidline(a_copy->GetFormID());   // [v46e] its created FormID may go to a new actor later
		// [fix 20:25] never SetDelete in the same frame: the engine still runs the actor's movement controller this
		// frame (crash 20:19 on the player test's deleted copy). Disable now, delete 3 s later.
		{   // [v49h27] crash recorder
			auto* r3 = a_copy->Get3D();
			logger::info("[Life] copy {:08X} disabled for removal: ref rc {} | 3D {} - deleted in 3 s", a_copy->GetFormID(), a_copy->QRefCount(),
				r3 ? std::format("rc {} (game + hdtSMP + any other holder)", static_cast<std::uint32_t>(r3->_refCount)) : std::string("none"));
		}
		a_copy->Disable();
		const RE::FormID id = a_copy->GetFormID();
		const RE::TESForm* base = a_copy->GetBaseObject();   // [v34t] see SceneUtil::g_loadGeneration
		const std::uint32_t gen = SceneUtil::g_loadGeneration.load();
		{
			std::lock_guard lk(g_pendLock);   // [v46e] a save in the next 3 s still names it (co-save 'CPYS')
			g_pendingDelete.insert(id);
		}
		std::thread([id, base, gen]() {
			std::this_thread::sleep_for(std::chrono::seconds(3));
			SKSE::GetTaskInterface()->AddTask([id, base, gen]() {
				{
					std::lock_guard lk(g_pendLock);
					g_pendingDelete.erase(id);
				}
				if (gen != SceneUtil::g_loadGeneration.load()) {
					logger::info("[Cleanup] copy {:08X}: deferred delete dropped - a save was loaded in between", id);
					return;
				}
				if (auto* r = RE::TESForm::LookupByID<RE::TESObjectREFR>(id); r && r->GetBaseObject() == base) {
					auto* r3 = r->Get3D();
					r->SetDelete(true);
					Splitter::NoteDeleted(r);   // [v49h48j]
					logger::info("[Cleanup] copy {:08X} deleted (deferred) | [Life] ref rc {} | 3D {}", id, r->QRefCount(), r3 ? std::format("still there, rc {}", static_cast<std::uint32_t>(r3->_refCount)) : std::string("none"));
				}
			});
		}).detach();
	}

	void Splitter::DeleteCopy(RE::TESObjectREFR* a_copy, SceneUtil::RagdollBackup& a_copyRagdoll)
	{
		if (!a_copy) {
			return;
		}
		// joints back into the world before the copy's ragdoll is torn down with its 3D
		const int n = SceneUtil::RestoreRagdoll(a_copyRagdoll, a_copy->Get3D());
		if (n != 0) {
			logger::info("[Cleanup] copy {:08X}: ragdoll restored ({}) before removal", a_copy->GetFormID(), n);
		}
		DeleteCopy(a_copy);
	}

	void Splitter::GuardPhysics(Active& a_active)
	{
		if (a_active.pdaHeld) {
			return;   // [v49h25] PDA animates the halves - no ragdoll guard
		}
		// [v49h47] user 12/14 09:48 test, log 14:44 (restore #20, orc hunter): something set the upper half's hidden remnant back to the
		// colliding layer every tick after the load (Guard #20 "filters fixed=2" 82 times, up to 14:44:32.7) and the 10 s window ended
		// in the middle of that fight - from +131 s on 8 hidden bodies (Root, Pelvis, Spine0, legs) stayed on L32 for good, the lower half
		// was thrown (RUNAWAY 6245 u/s, 2000 u to the arena edge), our calm pulled the remnant back 2801 times, and the save made then
		// crashed on its load (60650, this victim's Spine1-Spine0 joint, Spine0 without a simulation island). So the window is no
		// longer the end of it: after it the hidden remnant alone (not visible bodies another mod moved on purpose) is checked five
		// times a second, as long as the split lives.
		const auto now = Clock::now();
		const bool watch = now > a_active.guardUntil;
		if (watch) {
			if (now < a_active.guardWatch) {
				return;
			}
			a_active.guardWatch = now + std::chrono::milliseconds(200);
		} else {
			++a_active.guardTick;
			if (a_active.guardTick > 120 && a_active.guardTick % 6 != 0) {
				return;  // every frame for ~2 s, then ~10 checks per second
			}
		}
		auto check = [&](RE::TESObjectREFR* a_ref, SceneUtil::RagdollBackup& a_b, const char* a_what) {
			if (!a_ref) {
				return;
			}
			const auto fixed = watch ? SceneUtil::GuardHidden(a_b, SceneUtil::Body3D(a_ref)) : SceneUtil::GuardRagdoll(a_b, SceneUtil::Body3D(a_ref));
			if (!fixed.empty()) {
				logger::info("[Guard #{}] {} {:08X}: {}{}", a_active.id, a_what, a_ref->GetFormID(), fixed, watch ? " (after the window)" : "");
			}
		};
		if (a_active.upper) {
			auto v = a_active.upper->actor.get();
			check(v.get(), a_active.victimRagdoll, "upper");
		}
		auto c = a_active.copy.get();
		check(c.get(), a_active.copyRagdoll, "lower");
	}

	void Splitter::OnCopyUnequip(RE::Actor* a_copy, RE::FormID a_item)
	{
		if (!a_copy) {
			return;
		}
		const auto id = a_copy->GetFormID();
		auto it = _copyWear.find(id);
		if (it == _copyWear.end() || std::find(it->second.begin(), it->second.end(), a_item) == it->second.end()) {
			return;
		}
		for (const auto& a : _active) {   // [v49h25] SexLab's undressing of a lower half held for PDA is not undone
			if (a.pdaHeld) {
				auto c = a.copy.get();
				if (c && c->GetFormID() == id) {
					return;
				}
			}
		}
		auto& n = _reequips[(static_cast<std::uint64_t>(id) << 32) | a_item];
		if (n >= 3) {
			return;
		}
		++n;
		const auto handle = a_copy->GetHandle();
		SKSE::GetTaskInterface()->AddTask([handle, a_item, id]() {
			auto ptr = handle.get();
			auto* copy = ptr.get();
			auto* armor = RE::TESForm::LookupByID<RE::TESObjectARMO>(a_item);
			if (!copy || !armor || !copy->Get3D()) {
				return;
			}
			if (copy->GetWornArmor(armor->GetFormID()) == armor) {
				return;  // already back on
			}
			RE::ActorEquipManager::GetSingleton()->EquipObject(copy, armor, nullptr, 1, nullptr, false, true, false, true);
			logger::info("[Equip] COPY {:08X}: '{}' re-equipped (the game took it off)", id, armor->GetName());
		});
	}

	std::string Splitter::ApplyWounds(RE::Actor* a_actor, int a_side, int a_set)
	{
		if (!a_actor) return "no actor";
		for (auto& a : _active) {
			for (auto* c : { a.upper.get(), a.lower.get() }) {
				if (!c) continue;
				auto p = c->actor.get();
				if (p.get() == a_actor) return Geo::SetWounds(*c, a_side, a_set);
			}
		}
		return "not a split half (no cut of it is active)";
	}

	// [v49h49m] user 12/19 15:58 "튀는 정도는 완화가 되었는데 그래도 여전히 좀 심해". Test 15:47:26-28 (build v49h49j): the frame a reset was
	// seen the visible bodies had NOT been moved (undo: 0.0-6.2 u), yet 0.1 s after each UNEQUIP the visible half got 416 / 421 / 1,249 u/s
	// (Spine1, Head) and rose up to +74 u. Each time the hidden remnant had been PLACED 467 / 851 / 839 u from its place at 0 u/s - put
	// there, not thrown - and it is still jointed to the visible half (iJointMode 0). Our put-back runs in a task 1-2 ms after the event:
	// a physics step in between has the joint pull a 0.8 kg remnant ~470 u back in one step, and 0.8 / ~10 kg of a few thousand u/s
	// is the ~400 u/s the visible half got. This runs INSIDE the equip processing (this event is dispatched from it - our sink is in every
	// UNEQUIP's call stack), so the remnant is back before the next step: the reset seen (mass) or not, how far it had been put and
	// on what (its own node / the 3D root / the cut) is logged.
	void Splitter::OnHeldEquipEvent(RE::Actor* a_actor, RE::FormID a_item, bool a_equipped)
	{
		if (!a_actor || !Settings::Get().pdaHeldEquipPutBack) {
			return;
		}
		for (auto& a : _active) {
			// [v49h60] user 17:24 "반쪽은 아예 하늘로 날라갔어" - log 17:22:15-17 (self-test midline split of the player, PDA's bandit event): PDA
			// stripped the halves (bra, gauntlets, boots) while they were still apart (a midline split stays split until the bandit's lines
			// and our window, PDA.bSagittalEventFirst - not a held pair), every UNEQUIP reset the engine's ragdoll ([MassGuard] 'NPC L Calf'
			// 9.00 kg back, a frame later), then the right half rose at 19,531 u/s ([Keyframe #4] RUNAWAY GUARD) and was 3,000 u up 5 s
			// later (Root 35,982 u/s). The same-frame put-back of the held pair (12/19: remnant light again, the visible half back to the
			// frame before the reset, the remnant at the cut for 0.6 s) ran for held pairs only - it runs for every split pair now
			// (Physics.bStripGuard)
			if (!a.pdaHeld && !Settings::Get().stripGuardAll) {
				continue;
			}
			// [v49h61] log 17:36:47: on a pair not held for PDA the guard also ran in the split's own dressing of the copy (EQUIP at +0.3 s)
			// and pulled its remnant 40 - 80 u - not what it is for. Not held: only a strip (UNEQUIP) of a settled pair (2 s on)
			if (!a.pdaHeld && (a_equipped || std::chrono::duration<float>(Clock::now() - a.t0).count() < 2.0f)) {
				continue;
			}
			RE::NiPointer<RE::Actor> up = a.upper ? a.upper->actor.get() : RE::NiPointer<RE::Actor>{};
			auto cc = a.copy.get();
			auto* cp = cc ? cc->As<RE::Actor>() : nullptr;
			int k = -1;
			if (up && up.get() == a_actor) {
				k = 0;
			} else if (cp && cp == a_actor) {
				k = 1;
			}
			if (k < 0) {
				continue;
			}
			auto& bk = k == 0 ? a.victimRagdoll : a.copyRagdoll;
			auto& tw = k == 0 ? a.copyRagdoll : a.victimRagdoll;
			RE::NiAVObject* root = k == 0 ? SceneUtil::Body3D(a_actor) : a_actor->Get3D();
			RE::NiAVObject* troot = k == 0 ? (cp ? cp->Get3D() : nullptr) : (up ? SceneUtil::Body3D(up.get()) : nullptr);
			const float age = std::chrono::duration<float>(Clock::now() - a.t0).count();
			if (!a_actor->IsInRagdollState() || !root || bk.Empty() || root != bk.root.get()) {
				if (a.heldEquipLogs < 16) {
					++a.heldEquipLogs;
					logger::info("[{} #{}] +{:.2f}s {} half {} {:08X} in the equip event: left alone ({})", a.pdaHeld ? "PDAHeld" : "StripGuard", a.id, age, k == 0 ? "upper" : "lower",
						a_equipped ? "EQUIP" : "UNEQUIP", a_item, !a_actor->IsInRagdollState() ? "not a ragdoll now" : "its 3D / stored ragdoll changed");
				}
				return;
			}
			const int kept = SceneUtil::KeepKeyMass(bk, root, &tw, troot, nullptr);
			SceneUtil::ResetUndo u;
			int un = -1;
			const bool fresh = a.heldShot[k].ok && age - a.heldShot[k].at <= 0.1f;
			if (kept > 0 && fresh && Settings::Get().pdaHeldUndoReset) {
				un = SceneUtil::UndoVisibleReset(bk, root, a.heldShot[k], u);
			}
			float mv = 0.0f;
			std::string where;
			const int sn = SceneUtil::SnapHiddenToAnchor(bk, root, mv, &where);
			std::string who;
			const float sp = sn > 0 ? SceneUtil::StillHidden(bk, root, &who) : 0.0f;
			if (kept > 0 || mv > 20.0f) {
				a.heldResetUntil = age + 0.6f;   // the tick keeps putting it back for 0.6 s, as before
			}
			if (sn > 0 && mv > 1.0f) {
				++a.heldResetFrames;
				a.heldResetGap = std::max(a.heldResetGap, mv);
			}
			if (kept > 0 && a.heldTraceUntil[k] < age && a.heldTraceLogs < 16) {
				float z0 = 0.0f, f0 = 0.0f;
				if (SceneUtil::VisibleMotion(bk, root, z0, f0, nullptr)) {
					a.heldTraceUntil[k] = age + 2.5f;
					a.heldTraceNext[k] = age;
					a.heldTraceT0[k] = age;
					a.heldTraceZ0[k] = z0;
					a.heldTracePeakZ[k] = 0.0f;
					a.heldTrace[k].clear();
				}
			}
			if (a.heldEquipLogs < 24) {
				++a.heldEquipLogs;
				auto* form = RE::TESForm::LookupByID(a_item);
				logger::info("[{} #{}] +{:.2f}s {} half {} '{}' - in the equip event: engine reset {} ({} hidden body(ies) heavy again, kept light) | "
							 "remnant put back now: {} body(ies), farthest {:.1f} u{}{} | visible half {}",
					a.pdaHeld ? "PDAHeld" : "StripGuard", a.id, age, k == 0 ? "upper" : "lower", a_equipped ? "EQUIP" : "UNEQUIP", form ? form->GetName() : "?",
					kept > 0 ? "ALREADY DONE" : "not seen yet", kept, std::max(sn, 0), mv, where.empty() ? "" : " - ", where,
					sp > 0.0f ? std::format(", moved with the cut ({:.0f} u/s '{}')", sp, who) : "",
					un > 0 ? std::format("put back as the frame before: {:.1f} u, {:.0f} u/s ('{}')", u.maxMove, u.maxDv, u.dvWho) :
							 (kept > 0 ? (fresh ? "left" : "left (no fresh frame-before record)") : "not touched"));
			}
			return;
		}
	}

	// ---------------------------------------------------------------- [v49h62] trunk bend of a midline split, measured only
	// user 18:08 "장비 벗기기 전에도 저렇게 v 자로 접혔었는데 한쪽 반신만?" - photos 17:24 / 17:45: one midline half creased sharply at the
	// chest / upper belly, before PDA stripped it too. Logs had no bend at all ([Posture] prints 0 for every joint angle, [Where] only
	// heights). Each half: the skeleton chain Pelvis > Spine > Spine1 > Spine2 > Neck > Head and the ragdoll bodies on it (bend between
	// segments, bone-to-bone turn since the split) and the drawn '3BA' skin's cut edge front / back (SkinBendReport) - a skeleton fold
	// and a skin-only fold are told apart. Checked every 0.1 s; a line every 0.5 s for 3 s, every 1 s to 60 s, every 5 s to 90 s; at once (>= 0.2 s
	// apart) when a bend jumps 15 deg. Nothing is changed. Debug.bBendProbe
	void Splitter::TickBend(Active& a_active)
	{
		if (!Settings::Get().bendProbe || !a_active.upper || !a_active.upper->plane.sagittal || a_active.pdaHeld || a_active.bendLogs >= 240) {
			return;
		}
		const float age = std::chrono::duration<float>(Clock::now() - a_active.t0).count();
		if (age > 90.0f) {
			return;
		}
		if (age < a_active.bendCheckAt) {
			return;
		}
		a_active.bendCheckAt = age + 0.1f;
		float cur[2][3]{};
		std::string sk[2], sn[2];
		std::uint32_t ids[2]{};
		bool any = false;
		for (int k = 0; k < 2; ++k) {
			RE::NiAVObject* root = nullptr;
			if (k == 0) {
				if (auto v = a_active.upper->actor.get()) {
					root = SceneUtil::Body3D(v.get());
					ids[0] = v->GetFormID();
				}
			} else if (auto cc = a_active.copy.get()) {
				root = cc->Get3D();
				ids[1] = cc->GetFormID();
			}
			if (!root) {
				continue;
			}
			any = true;
			float nd[4], bd[4], rd[5];
			sk[k] = SceneUtil::SpineBendReport(root, a_active.bendSk[k], nd, bd, rd);
			float smax = 0.0f, sz = 0.0f;
			sn[k] = Geo::SkinBendReport(root, k == 0, a_active.bendSkin[k], smax, sz);
			for (int i = 0; i < 4; ++i) {
				cur[k][0] = std::max(cur[k][0], nd[i]);
				cur[k][1] = std::max(cur[k][1], bd[i]);
			}
			cur[k][2] = smax;
		}
		if (!any) {
			return;
		}
		bool jump = false;
		if (a_active.bendHas) {
			for (int k = 0; k < 2; ++k) {
				for (int j = 0; j < 3; ++j) {
					jump |= std::abs(cur[k][j] - a_active.bendLast[k][j]) >= 15.0f;
				}
			}
		}
		const bool periodic = age >= a_active.bendLogAt;
		if (!periodic && !(jump && age - a_active.bendLastAt >= 0.2f)) {
			return;
		}
		if (periodic) {
			a_active.bendLogAt = age < 3.0f ? age + 0.5f : (age < 60.0f ? age + 1.0f : age + 5.0f);
		}
		a_active.bendLastAt = age;
		a_active.bendHas = true;
		std::copy_n(&cur[0][0], 6, &a_active.bendLast[0][0]);
		for (int k = 0; k < 2; ++k) {
			if (sk[k].empty()) {
				continue;
			}
			++a_active.bendLogs;
			logger::info("[Bend #{}] +{:.2f}s {} half {:08X} ({}){}: {} || {}", a_active.id, age, k == 0 ? "right" : "left", ids[k], k == 0 ? "victim" : "copy",
				jump && !periodic ? " JUMP" : "", sk[k], sn[k]);
		}
	}

	// ---------------------------------------------------------------- [v49h71] [GenWatch] male genital bones of the copy, measured only
	// user 12/25 08:00 "남성기의 음낭이 위로 치솟는 하체 바디쪽 문제 ... 이전에도 발생했던 문제" - the v49h48n picture on a copy brought
	// back by a save load. Nothing in the log said where the scrotum bone was, nor what CBPC holds as its rest pose (see CbpcRests). Each
	// copy with SOS bones (and its victim, the same body shape): every 0.25 s the scrotum's place from the shaft's root (pelvis frame) is
	// checked; a line at +0.5 .. +3 s every 0.5 s, to +15 s every 1.5 s, to +60 s every 5 s, to +5 min every 30 s, then every 60 s (to
	// 15 min, at most 40 lines), and at once when that place jumps 3 u+. A line: each bone's local transform against CBPC's cached rest
	// of the actor's base, the copy's own value before CopyPose and the victim's at the split; whether the bone moved since the last
	// line (CBPC simulating it) or not (left where CBPC last put it); distance to the player and the camera. Debug.bGenWatch
	void Splitter::TickGenWatch(Active& a_active)
	{
		if (!Settings::Get().genWatch || a_active.genNone || a_active.genLogs >= 40) {
			return;
		}
		auto cc = a_active.copy.get();
		auto* copy3D = cc ? cc->Get3D() : nullptr;
		if (!copy3D) {
			return;
		}
		const auto now = Clock::now();
		if (a_active.genT0 == Clock::time_point{}) {
			a_active.genT0 = now;
		}
		const float age = std::chrono::duration<float>(now - a_active.genT0).count();
		if (age > 900.0f || age < a_active.genCheckAt) {
			return;
		}
		a_active.genCheckAt = age + 0.25f;
		auto* scrot = copy3D->GetObjectByName(kGenBones[2]);
		if (!scrot) {
			a_active.genNone = true;   // female / no SOS bones: nothing to watch
			return;
		}
		RE::NiPoint3 rel{};
		const bool relOk = GenRel(copy3D, rel);
		const std::uint32_t copyBase = BaseID(cc.get());
		const GenSnap* snap = nullptr;   // an older copy that had this formID (another base): not ours
		if (auto it = GenSnaps().find(cc->GetFormID()); it != GenSnaps().end() && it->second.copyBase == copyBase) {
			snap = &it->second;
		}
		std::unordered_map<std::string, CbpcRest> rc;
		const auto wc = CbpcRests(copyBase, rc);
		const bool restNow = wc.empty() && rc.contains(ToLower(kGenBones[2]));
		const bool restNew = restNow && !a_active.genRestSeen && a_active.genHas;
		const bool jump = a_active.genHas && relOk && (rel - a_active.genLastRel).Length() >= 3.0f;
		const bool periodic = age >= a_active.genNext;
		if (!periodic && !jump && !restNew) {
			return;
		}
		if (periodic) {
			a_active.genNext = age < 3.0f ? std::max(age + 0.5f, 0.5f) : (age < 15.0f ? age + 1.5f : (age < 60.0f ? age + 5.0f : (age < 300.0f ? age + 30.0f : age + 60.0f)));
		}
		const float moved = a_active.genHas ? (scrot->local.translate - a_active.genLastLocal).Length() : -1.0f;
		a_active.genHas = true;
		a_active.genRestSeen = a_active.genRestSeen || restNow;
		a_active.genLastRel = rel;
		a_active.genLastLocal = scrot->local.translate;
		++a_active.genLogs;
		float dPlayer = -1.0f, dCam = -1.0f;
		if (auto* pl = RE::PlayerCharacter::GetSingleton()) {
			dPlayer = cc->GetPosition().GetDistance(pl->GetPosition());
		}
		if (auto* pc = RE::PlayerCamera::GetSingleton(); pc && pc->cameraRoot) {
			dCam = scrot->world.translate.GetDistance(pc->cameraRoot->world.translate);
		}
		std::string vtext;
		if (a_active.upper) {
			if (auto v = a_active.upper->actor.get()) {
				if (auto* v3 = SceneUtil::Body3D(v.get()); v3 && v3->GetObjectByName(kGenBones[2])) {
					std::unordered_map<std::string, CbpcRest> rv;
					const auto wv = CbpcRests(BaseID(v.get()), rv);
					RE::NiPoint3 vr{};
					const bool vrOk = GenRel(v3, vr);
					vtext = std::format(" || victim {:08X} base {:08X}{}{} | scrotum from the shaft root {}", v->GetFormID(), BaseID(v.get()), wv.empty() ? "" : " CBPC: " + wv,
						GenBonesText(v3, rv, snap, false), vrOk ? GenFmt(vr) : std::string("-"));
				}
			}
		}
		logger::info("[GenWatch #{}] +{:.1f}s{}{}{} copy {:08X} base {:08X} (player {:.0f} u, camera {:.0f} u){}{} | scrotum from the shaft root (pelvis frame) {}{} | GenScrot moved {}{}",
			a_active.id, age, a_active.restored ? " (restored after a load)" : "", jump && !periodic ? " JUMP" : "", restNew ? " CBPC-REST-TAKEN" : "", cc->GetFormID(), copyBase,
			dPlayer, dCam, wc.empty() ? (restNow ? "" : " - CBPC has no rest for this base yet (not simulated so far)") : " CBPC: " + wc, GenBonesText(copy3D, rc, snap, true),
			relOk ? GenFmt(rel) : std::string("-"), snap && snap->relHave ? std::format(" (victim at the split {}, apart {:.2f} u)", GenFmt(snap->vRel), (rel - snap->vRel).Length()) : "",
			moved < 0.0f ? std::string("-") : std::format("{:.3f} u since the last line", moved), vtext);
	}

	// ---------------------------------------------------------------- [fix 2026-11-25] runaway hidden remnant
	void Splitter::CalmHidden(Active& a_active)
	{
		if (a_active.pdaHeld) {
			// [v49h48r] user 12/18 07:40: the split upper half shakes hard during PDA's event (not while one of its animations plays).
			// Everything below - hidden-remnant guard, keyframe, [Pose] - is off for a held pair, so nothing was measured. Measure only:
			// the upper half's bones read fresh from its current 3D (PDA resurrects / re-ragdolls the player, stored bodies may be gone),
			// fastest bone speed and how often a fast bone reverses direction (shake) each 1 s, with the ragdoll / knock state.
			const float age = std::chrono::duration<float>(Clock::now() - a_active.t0).count();
			if (Settings::Get().pdaHeldMotionLog) {
				static constexpr const char* kNodes[] = { "NPC Pelvis [Pelv]", "NPC Spine [Spn0]", "NPC Spine1 [Spn1]", "NPC Spine2 [Spn2]", "NPC Head [Head]",
					"NPC L UpperArm [LUar]", "NPC R UpperArm [RUar]", "NPC L Hand [LHnd]", "NPC R Hand [RHnd]", "NPC L Thigh [LThg]", "NPC R Thigh [RThg]",
					"NPC L Calf [LClf]", "NPC R Calf [RClf]" };
				constexpr std::size_t kN = std::size(kNodes);
				auto v = a_active.upper ? a_active.upper->actor.get() : RE::NiPointer<RE::Actor>{};
				auto* root = v ? SceneUtil::Body3D(v.get()) : nullptr;
				if (root) {
					if (a_active.heldPrev.size() != kN) {
						a_active.heldPrev.assign(kN, RE::NiPoint3{});
						a_active.heldVel.assign(kN, RE::NiPoint3{});
						a_active.heldPrevAge = -1.0f;
					}
					const float dt = a_active.heldPrevAge >= 0.0f ? age - a_active.heldPrevAge : 0.0f;
					if (a_active.heldPrevAge < 0.0f || dt >= 0.03f) {
						for (std::size_t i = 0; i < kN; ++i) {
							auto* n = root->GetObjectByName(RE::BSFixedString{ kNodes[i] });
							if (!n) {
								continue;
							}
							const auto p = n->world.translate;
							if (a_active.heldPrevAge >= 0.0f && dt > 0.0f && dt < 0.5f) {
								const auto vel = (p - a_active.heldPrev[i]) / dt;
								const float sp = vel.Length();
								if (sp > a_active.heldMax) {
									a_active.heldMax = sp;
									a_active.heldMaxNode = kNodes[i];
								}
								const auto& pv = a_active.heldVel[i];
								if (sp > 30.0f && pv.Length() > 30.0f && vel.Dot(pv) < 0.0f) {
									++a_active.heldFlips;
								}
								a_active.heldVel[i] = vel;
							}
							a_active.heldPrev[i] = p;
						}
						a_active.heldPrevAge = age;
						++a_active.heldSamples;
					}
				}
			}
			// [v49h48t] user 12/18 09:41 (approved): measured 09:29:29-34 - while PDA undressed the player the upper half's HIDDEN calves
			// whipped at 1,239-1,887 u/s with 118-234 direction reversals a second (ragdoll state), calm before and after. The hidden
			// remnant's two guards were off for a held pair: the runaway clamp (ClampHidden, fHiddenMaxSpeed - "light bodies on a joint
			// may whip", v32r) and the light-mass guard (KeepKeyMass - an engine mass reset gives the remnant its full mass back). Both
			// act on HIDDEN bodies only, never on the visible half nor on PDA's animations (only in the ragdoll state, not in a scene).
			// No impulse / spin / launch caps, no keyframe motor - PDA still moves the halves itself.
			if (Settings::Get().pdaHeldRemnantGuard) {
				for (int k = 0; k < 2; ++k) {
					auto& bk = k == 0 ? a_active.victimRagdoll : a_active.copyRagdoll;
					auto& tw = k == 0 ? a_active.copyRagdoll : a_active.victimRagdoll;
					RE::NiPointer<RE::Actor> who;
					if (k == 0) {
						if (a_active.upper) who = a_active.upper->actor.get();
					} else if (auto cc = a_active.copy.get()) {
						who = RE::NiPointer<RE::Actor>(cc->As<RE::Actor>());
					}
					RE::NiPointer<RE::Actor> twin;
					if (k == 1) {
						if (a_active.upper) twin = a_active.upper->actor.get();
					} else if (auto cc = a_active.copy.get()) {
						twin = RE::NiPointer<RE::Actor>(cc->As<RE::Actor>());
					}
					RE::NiAVObject* root = who ? (k == 0 ? SceneUtil::Body3D(who.get()) : who->Get3D()) : nullptr;
					RE::NiAVObject* troot = twin ? (k == 1 ? SceneUtil::Body3D(twin.get()) : twin->Get3D()) : nullptr;
					const bool stale = root && !bk.Empty() && root != bk.root.get();
					(k == 0 ? a_active.heldStaleU : a_active.heldStaleL) = stale;
					if (!who || !who->IsInRagdollState() || stale) {
						a_active.heldShot[k].ok = false;   // [v49h49j] not a ragdoll now (PDA's resurrect / scene) - no frame-before record
						continue;
					}
					std::string names;
					const int kept = SceneUtil::KeepKeyMass(bk, root, &tw, troot, a_active.heldMassLogs < 8 ? &names : nullptr);
					// [v49h49i] user 12/19 00:06 "또 다시 발생했어" - test 00:03:50-54 (build 23:58): 0 layer fixes AND 0 made inert, so the
					// engine's reset changed neither the remnant's collision layer nor its gravity / damping - two guesses gone. Still every
					// UNEQUIP reset the remnant (mass) and the hidden calf went to 19,660 / 5,807 u/s, then the visible half flew (L Hand
					// 6,618 u/s, R Hand 2,404). What the reset does to the remnant's PLACE is not measured yet: from the frame a reset is seen,
					// for 0.6 s, every hidden body is put back where it belongs at the cut (SnapHiddenToAnchor - the same put-back done before
					// every save since v49h42) and moved with the cut's visible body (StillHidden); how far it had been moved and how fast it
					// went is logged - the measurement and the fix in one.
					// [v49h49j] user 12/19 00:18 "이번에도 튀었는데 덜 튀어올랐어" - with the remnant put back 1-2 ms after each reset the trunk
					// still rose ~300 u (00:13:03-04.5, OrganChain trunk height) while hidden bodies moving with the cut's visible body were
					// clamped 52 times (> 300 u/s): the visible half itself was moving fast. On the frame a reset is seen its visible bodies go
					// back to the frame before (place, rotation, velocities - the frame before the reset is real physics, the reset is not),
					// BEFORE the remnant is put back at them; how far / how fast the reset had moved them is logged, and the visible half's
					// height / speed is traced for 2.5 s after it (one line per reset).
					const bool undo = Settings::Get().pdaHeldUndoReset;
					if (kept) {
						a_active.heldResetUntil = age + 0.6f;
						SceneUtil::ResetUndo u;
						const bool fresh = a_active.heldShot[k].ok && age - a_active.heldShot[k].at <= 0.1f;
						const int un = (undo && fresh) ? SceneUtil::UndoVisibleReset(bk, root, a_active.heldShot[k], u) : -1;
						if (a_active.heldUndoLogs < 12) {
							++a_active.heldUndoLogs;
							if (un > 0) {
								logger::info("[PDAHeld #{}] +{:.1f}s {} half: the engine's reset had moved the VISIBLE half too - {} visible body(ies) put back as they were "
											 "the frame before: farthest {:.1f} u ('{}'), velocity changed by up to {:.0f} u/s ('{}'), highest body {:+.1f} u",
									a_active.id, age, k == 0 ? "upper" : "lower", un, u.maxMove, u.moveWho, u.maxDv, u.dvWho, u.dz);
							} else {
								logger::info("[PDAHeld #{}] +{:.1f}s {} half: reset seen - visible bodies {} (frame-before record {})", a_active.id, age,
									k == 0 ? "upper" : "lower", undo ? "not put back" : "left as they are (PDA.bHeldUndoReset 0)",
									!a_active.heldShot[k].ok ? "missing" : (fresh ? "ok" : "too old"));
							}
						}
						if (a_active.heldTraceUntil[k] < age && a_active.heldTraceLogs < 16) {
							float z0 = 0.0f, f0 = 0.0f;
							if (SceneUtil::VisibleMotion(bk, root, z0, f0, nullptr)) {
								a_active.heldTraceUntil[k] = age + 2.5f;
								a_active.heldTraceNext[k] = age;
								a_active.heldTraceT0[k] = age;
								a_active.heldTraceZ0[k] = z0;
								a_active.heldTracePeakZ[k] = 0.0f;
								a_active.heldTrace[k].clear();
							}
						}
					}
					if (age <= a_active.heldResetUntil) {
						float mv = 0.0f;
						const int sn = SceneUtil::SnapHiddenToAnchor(bk, root, mv);
						std::string who;
						const float sp = SceneUtil::StillHidden(bk, root, &who);
						if (sn > 0) {
							++a_active.heldResetFrames;
							a_active.heldResetGap = std::max(a_active.heldResetGap, mv);
							if (sp > a_active.heldResetSpeed) {
								a_active.heldResetSpeed = sp;
								a_active.heldResetWho = who;
							}
						}
					} else if (a_active.heldResetFrames > 0) {
						if (a_active.heldResetLogs < 10) {
							++a_active.heldResetLogs;
							logger::info("[PDAHeld #{}] +{:.1f}s after the engine's reset the hidden remnants (both halves) were put back at the cut for {} body-frame(s) - "
										 "they had been up to {:.1f} u from their place, fastest {:.0f} u/s ('{}') before they were moved with the visible body",
								a_active.id, age, a_active.heldResetFrames, a_active.heldResetGap, a_active.heldResetSpeed, a_active.heldResetWho);
						}
						a_active.heldResetFrames = 0;
						a_active.heldResetGap = 0.0f;
						a_active.heldResetSpeed = 0.0f;
						a_active.heldResetWho.clear();
					}
					if (kept) {
						a_active.heldMassKept += kept;
						if (a_active.heldMassLogs < 8) {
							++a_active.heldMassLogs;
							logger::info("[PDAHeld #{}] +{:.1f}s {} half: {} hidden body(ies) made heavy again by the engine - kept light:{}", a_active.id, age,
								k == 0 ? "upper" : "lower", kept, names);
						}
					}
					// [v49h49h] user 12/18 23:55 "공중으로 솟구치는게 아직도 안고쳐졌어" - test 23:53:53-23:54:08 (build 23:50): the layer
					// guard below found nothing to fix (0 layer fixes) while every UNEQUIP (bandit stripping the dead player: gauntlets, boots,
					// circlet ...) again reset the hidden remnant (Root 60 kg, "made heavy again") and the hidden calf whipped at 6,505 /
					// 4,448 / 10,133 u/s, then the visible half flew (hand 2,006, head 1,345 u/s). The joint at the cut stays (iJointMode 0),
					// so only the remnant's motion through that joint can throw the half. EnforceSplit made the remnant inert - no gravity,
					// damping fKeyframePassiveDamping (MakeInert) - and KeepKeyMass gives back only its light mass: whatever else the engine's
					// reset put back (gravity 1, its own low damping) stayed, a light, undamped, falling chain on the visible half's joint.
					// Its gravity / damping are now set again too, with what the engine had put there in the log (the proof for this guess).
					{
						std::string inertNames;
						const int inert = SceneUtil::KeepInert(bk, root, a_active.heldInertLogs < 8 ? &inertNames : nullptr);
						if (inert) {
							a_active.heldInertFixed += inert;
							if (a_active.heldInertLogs < 8) {
								++a_active.heldInertLogs;
								logger::info("[PDAHeld #{}] +{:.1f}s {} half: {} hidden body(ies) had gravity / damping back from the engine - made inert again:{}", a_active.id, age,
									k == 0 ? "upper" : "lower", inert, inertNames);
							}
						}
					}
					// [v49h49g] user 12/18 23:11 (screenshot: the camera high over the bandit camp) - log 23:03:26.43: the bandit took the
					// dead player's things (UNEQUIP), the engine rebuilt the upper half's hidden remnant (Root 60 kg, Pelvis, thighs, calves
					// "made heavy again" in that frame) and with it their collision filter - the hidden legs, back on the colliding layer,
					// lay inside the lower half's copy: 3 s of shaking (4,051-5,747 u/s), then the whole upper half went up (L Hand 5,747 u/s,
					// no reversal), fell back from 23:03:45 (head 1,260-1,553 u/s) and shook on landing. The same thing on a normal split is
					// GuardHidden's job (12/14 14:44: L32 after a reset, the lower half thrown 6,245 u/s), but GuardRagdoll() returns at once
					// for a held pair. Here: GuardHidden for the held pair too - hidden bodies only (never a visible one, never PDA's
					// animations: ragdoll state only, as the two guards above).
					const auto filt = SceneUtil::GuardHidden(bk, root);
					if (!filt.empty()) {
						++a_active.heldFilterFixed;
						if (a_active.heldFilterLogs < 8) {
							++a_active.heldFilterLogs;
							logger::info("[PDAHeld #{}] +{:.1f}s {} half: the hidden remnant was back on a colliding layer - {}", a_active.id, age,
								k == 0 ? "upper" : "lower", filt);
						}
					}
					if (!bk.keyframe || bk.keyPassive) {
						a_active.heldClamped += SceneUtil::ClampHidden(bk, root, Settings::Get().hiddenMaxSpeed);
					}
					// [v49h49j] trace (2.5 s after a reset, every 0.1 s): the visible half's highest body against the reset frame, its fastest body
					if (a_active.heldTraceUntil[k] >= 0.0f) {
						if (age <= a_active.heldTraceUntil[k]) {
							if (age >= a_active.heldTraceNext[k]) {
								a_active.heldTraceNext[k] = age + 0.1f;
								float z = 0.0f, f = 0.0f;
								std::string fw;
								if (SceneUtil::VisibleMotion(bk, root, z, f, &fw)) {
									const float dzv = z - a_active.heldTraceZ0[k];
									a_active.heldTracePeakZ[k] = std::max(a_active.heldTracePeakZ[k], dzv);
									if (a_active.heldTrace[k].size() < 1400) {
										a_active.heldTrace[k] += std::format(" {:.1f}s:{:+.0f}u/{:.0f}", age - a_active.heldTraceT0[k], dzv, f);
										if (f >= 300.0f) {
											a_active.heldTrace[k] += "(" + fw.substr(0, 14) + ")";
										}
									}
								}
							}
						} else {
							++a_active.heldTraceLogs;
							logger::info("[PDAHeld #{}] {} half 2.5 s after the reset at +{:.1f}s - visible half: highest body against then (u) / fastest body (u/s):{} | "
										 "peak {:+.0f} u",
								a_active.id, k == 0 ? "upper" : "lower", a_active.heldTraceT0[k], a_active.heldTrace[k], a_active.heldTracePeakZ[k]);
							a_active.heldTraceUntil[k] = -1.0f;
							a_active.heldTrace[k].clear();
						}
					}
					SceneUtil::ShootPose(bk, root, a_active.heldShot[k]);   // [v49h49j] this frame, for the next one
					a_active.heldShot[k].at = age;
				}
			}
			if (Settings::Get().pdaHeldMotionLog && age >= a_active.heldLogAt) {
				auto v = a_active.upper ? a_active.upper->actor.get() : RE::NiPointer<RE::Actor>{};
				a_active.heldLogAt = age + 1.0f;
				logger::info("[PDAHeld #{}] +{:.1f}s upper {:08X}: {} knock {} | last 1 s: fastest bone {:.0f} u/s ('{}'), {} direction reversal(s) of fast bones in {} sample(s){} | "
							 "remnant guard {}: {} hidden body-frame(s) clamped (> {:.0f} u/s), {} kept light, {} made inert, {} layer fix(es) | stored ragdoll upper {} lower {}",
					a_active.id, age, v ? v->GetFormID() : 0u, v ? (v->IsInRagdollState() ? "ragdoll" : "animated") : "gone",
					v ? static_cast<int>(v->AsActorState()->GetKnockState()) : -1, a_active.heldMax, a_active.heldMaxNode, a_active.heldFlips,
					a_active.heldSamples, a_active.heldFlips >= 6 ? " - SHAKING" : "", Settings::Get().pdaHeldRemnantGuard ? "on" : "OFF", a_active.heldClamped,
					Settings::Get().hiddenMaxSpeed, a_active.heldMassKept, a_active.heldInertFixed, a_active.heldFilterFixed, a_active.heldStaleU ? "STALE (3D rebuilt - not guarded)" : "ok",
					a_active.heldStaleL ? "STALE (3D rebuilt - not guarded)" : "ok");
				a_active.heldMax = 0.0f;
				a_active.heldMaxNode = "";
				a_active.heldFlips = 0;
				a_active.heldSamples = 0;
				a_active.heldClamped = 0;
				a_active.heldMassKept = 0;
				a_active.heldFilterFixed = 0;
				a_active.heldInertFixed = 0;
			}
			return;   // [v49h25] PDA animates the halves - no impulse / spin / launch caps on its SexLab scenes
		}
		// [v49h60] every split pair (not held for PDA): the frame-before record of each half's visible bodies, for the equip event's undo
		// of an engine reset (OnHeldEquipEvent), and the remnant put back at the cut for 0.6 s after such a reset - as for a held pair
		if (Settings::Get().stripGuardAll) {
			const float age = std::chrono::duration<float>(Clock::now() - a_active.t0).count();
			for (int k = 0; k < 2; ++k) {
				auto& bk = k == 0 ? a_active.victimRagdoll : a_active.copyRagdoll;
				RE::NiPointer<RE::Actor> who;
				if (k == 0) {
					if (a_active.upper) who = a_active.upper->actor.get();
				} else if (auto cc = a_active.copy.get()) {
					who = RE::NiPointer<RE::Actor>(cc->As<RE::Actor>());
				}
				RE::NiAVObject* root = who ? (k == 0 ? SceneUtil::Body3D(who.get()) : who->Get3D()) : nullptr;
				if (!who || !root || bk.Empty() || root != bk.root.get() || !who->IsInRagdollState()) {
					a_active.heldShot[k].ok = false;
					continue;
				}
				// [v49h63] logs 17:57:33-36 / 18:24:57-59 (PDA stripping a midline half of the player): every UNEQUIP reset the engine's
				// ragdoll a frame AFTER the equip event - the event's undo above always read "engine reset not seen yet" (10 of 10) and never
				// ran; the reset was seen here a tick later ([MassGuard]: L Calf 9.00 kg back), with the hidden remnant 589-931 u from its
				// place, and the visible half was thrown (130-195 u at 283-364 u/s, [Bend #2] +25.99-28.47 s: its spine thrashed to 47 / 53
				// deg). The held pair (PDA's own scenes) has done this since 12/19: on the frame a reset is seen, the visible bodies go back
				// to the frame before (place, rotation, velocities) BEFORE the remnant is put back at the cut. Now for every split pair,
				// 2 s after the split (the split's own set-up is left alone) - only when the engine has just reset this half's ragdoll
				if (age >= 2.0f) {
					auto& tw = k == 0 ? a_active.copyRagdoll : a_active.victimRagdoll;
					RE::NiAVObject* troot = nullptr;
					if (k == 1) {
						if (a_active.upper) {
							if (auto v = a_active.upper->actor.get()) troot = SceneUtil::Body3D(v.get());
						}
					} else if (auto cc = a_active.copy.get()) {
						troot = cc->Get3D();
					}
					std::string names;
					const int kept = SceneUtil::KeepKeyMass(bk, root, &tw, troot, a_active.massKeptLogs < 12 ? &names : nullptr);
					if (kept > 0) {
						a_active.massKept[k] += kept;
						a_active.heldResetUntil = age + 0.6f;
						SceneUtil::ResetUndo u;
						const bool fresh = a_active.heldShot[k].ok && age - a_active.heldShot[k].at <= 0.1f;
						const int un = (Settings::Get().pdaHeldUndoReset && fresh) ? SceneUtil::UndoVisibleReset(bk, root, a_active.heldShot[k], u) : -1;
						if (a_active.heldUndoLogs < 16) {
							++a_active.heldUndoLogs;
							logger::info("[StripGuard #{}] +{:.2f}s {} half: the engine reset its ragdoll ({} hidden body(ies) kept light:{}) - visible bodies {}", a_active.id, age,
								k == 0 ? "upper" : "lower", kept, names,
								un > 0 ? std::format("put back as the frame before: {} body(ies), farthest {:.1f} u ('{}'), velocity changed by up to {:.0f} u/s ('{}')", un, u.maxMove,
											 u.moveWho, u.maxDv, u.dvWho) :
										 std::format("left as they are (frame-before record {})", !a_active.heldShot[k].ok ? "missing" : (fresh ? "ok" : "too old")));
						}
					}
				}
				if (age <= a_active.heldResetUntil) {
					float mv = 0.0f;
					const int sn = SceneUtil::SnapHiddenToAnchor(bk, root, mv);
					std::string who2;
					const float sp = SceneUtil::StillHidden(bk, root, &who2);
					if (sn > 0) {
						++a_active.heldResetFrames;
						a_active.heldResetGap = std::max(a_active.heldResetGap, mv);
						if (sp > a_active.heldResetSpeed) {
							a_active.heldResetSpeed = sp;
							a_active.heldResetWho = who2;
						}
					}
				} else if (k == 1 && a_active.heldResetFrames > 0) {
					if (a_active.heldResetLogs < 10) {
						++a_active.heldResetLogs;
						logger::info("[StripGuard #{}] +{:.1f}s after the engine's reset the hidden remnants were put back at the cut for {} body-frame(s) - up to {:.1f} u from "
									 "their place, fastest {:.0f} u/s ('{}') before they were moved with the visible body",
							a_active.id, age, a_active.heldResetFrames, a_active.heldResetGap, a_active.heldResetSpeed, a_active.heldResetWho);
					}
					a_active.heldResetFrames = 0;
					a_active.heldResetGap = 0.0f;
					a_active.heldResetSpeed = 0.0f;
					a_active.heldResetWho.clear();
				}
				SceneUtil::ShootPose(bk, root, a_active.heldShot[k]);
				a_active.heldShot[k].at = age;
			}
		}
		// [fix 18:45] outside impulses (EBT spasm) at whole-corpse strength - momentum based (SceneUtil::NormalizeImpulse).
		// Replaces the 18:00 ScaleKick, which only looked at the visible bodies and missed the push through the hidden ones.
		auto& cfg = Settings::Get();
		auto handleImpulse = [&](SceneUtil::RagdollBackup& a_rag, RE::NiAVObject* a_root, SceneUtil::ImpulseState& a_st, const char* a_half) {
			const auto r = SceneUtil::NormalizeImpulse(a_rag, a_root, a_st, cfg.maxSpasmUpSpeed);
			if (!r.corrected) {
				return;
			}
			++a_active.impulses;
			a_active.impulseRemoved += std::max(0.0f, r.systemDvz - r.wholeDvz);
			if (a_active.impulses <= 40) {
				logger::info("[Impulse #{}] {} half pushed from outside (hidden {:+.0f} / visible {:+.0f} u/s, whole half {:+.0f}) -> whole-corpse {:+.0f} u/s{} ({} so far)",
					a_active.id, a_half, r.hiddenDvz, r.visibleDvz, r.systemDvz, r.wholeDvz,
					r.capped > 0.0f ? std::format(", rise limit -{:.0f}", r.capped) : std::string{}, a_active.impulses);
			}
		};
		RE::NiAVObject* upRoot = nullptr;
		if (a_active.upper) {
			if (auto v = a_active.upper->actor.get()) {
				upRoot = SceneUtil::Body3D(v.get());
			}
		}
		auto cRef = a_active.copy.get();
		RE::NiAVObject* loRoot = cRef ? cRef->Get3D() : nullptr;
		// [v0.7] right after the cut impulse no visible body may spin wildly (a cartwheel instead of a fall)
		if (cfg.cutKickMaxSpin > 0.0f && Clock::now() < a_active.spinUntil) {
			const int c1 = SceneUtil::CapSpin(a_active.victimRagdoll, upRoot, cfg.cutKickMaxSpin);
			const int c2 = SceneUtil::CapSpin(a_active.copyRagdoll, loRoot, cfg.cutKickMaxSpin);
			if (c1 + c2 > 0) {
				if (a_active.spinCapped == 0) {
					logger::info("[Spin #{}] spin capped to {:.1f} rad/s: upper {} lower {} bodies (first frame)", a_active.id, cfg.cutKickMaxSpin, c1, c2);
				}
				a_active.spinCapped += c1 + c2;
			}
		}
		// [v0.8] launch guard: no visible body of either half faster than fLaunchMaxSpeed during the first seconds
		if (cfg.launchMaxSpeed > 0.0f) {
			const bool on = Clock::now() < a_active.launchUntil;
			if (on) {
				float seenU = 0.0f, seenL = 0.0f;
				const int c1 = SceneUtil::CapSpeed(a_active.victimRagdoll, upRoot, cfg.launchMaxSpeed, seenU);
				const int c2 = SceneUtil::CapSpeed(a_active.copyRagdoll, loRoot, cfg.launchMaxSpeed, seenL);
				a_active.speedMaxSeen = std::max({ a_active.speedMaxSeen, seenU, seenL });
				if (c1 + c2 > 0) {
					if (a_active.speedCapped == 0) {
						logger::warn("[Launch #{}] speed capped to {:.0f} u/s: upper {} bodies ({:.0f} u/s) lower {} bodies ({:.0f} u/s) - overlap with "
									 "another body (corpse pile?)",
							a_active.id, cfg.launchMaxSpeed, c1, seenU, c2, seenL);
					}
					a_active.speedCapped += c1 + c2;
				}
			} else if (!a_active.speedLogged) {
				a_active.speedLogged = true;
				logger::info("[Launch #{}] guard over: {} body-frames capped, fastest {:.0f} u/s | same-body nodes skipped by the layer give-back so far: {}",
					a_active.id, a_active.speedCapped, a_active.speedMaxSeen, SceneUtil::ApplySharedSkipped());
			}
		}
		if (cfg.scaleKicks) {
			handleImpulse(a_active.victimRagdoll, upRoot, a_active.upImpulse, "upper");
			handleImpulse(a_active.copyRagdoll, loRoot, a_active.loImpulse, "lower");
		}
		// [fix 18:00] the lower-half copy's visible bodies must fall (they had gravity factor 0) - checked a few times
		// because the engine may set it when the copy's ragdoll settles
		// [v11e 11/30] BOTH halves, every frame for 10 s, then every 30th frame: a standing NPC split by the tester (killed in the same
		// frame) keeps its live, keyframed ragdoll with gravity 0; the engine turned it dynamic after the 20 checks and the upper half
		// floated for good (user 10:46 "상체가 공중에 뜬 상태로 픽스"; Snap #9: upper visible 12/12 g0, lower 9/10 g0; the 26 battle
		// splits of the same session 0/12 and 0/10)
		++a_active.gravityChecks;
		if (a_active.gravityChecks <= 600 || a_active.gravityChecks % 30 == 0) {
			const int gu = SceneUtil::EnsureVisibleGravity(a_active.victimRagdoll);
			const int gl = SceneUtil::EnsureVisibleGravity(a_active.copyRagdoll);
			if (gu && a_active.gravityFixedUp < 3) {
				++a_active.gravityFixedUp;
				logger::info("[Gravity #{}] upper half: {} visible bodies had gravity 0 -> 1 (frame {})", a_active.id, gu, a_active.gravityChecks);
			}
			if (gl && a_active.gravityFixedLo < 3) {
				++a_active.gravityFixedLo;
				logger::info("[Gravity #{}] lower half: {} visible bodies had gravity 0 -> 1 (frame {})", a_active.id, gl, a_active.gravityChecks);
			}
		}
		// [+ 11/30 12:20] halves closer than fApartMinGap (centres of mass, sideways) while they are still falling / sliding:
		// both get a sideways nudge away from each other. The life / keyframed state is logged with every nudge (death animation).
		if (!a_active.apartDone && cfg.apartMinGap > 0.0f) {
			++a_active.apartFrames;
			RE::NiPoint3 cu{}, cl{};
			int kfU = 0, kfL = 0;
			const bool ok = SceneUtil::VisibleCenter(a_active.victimRagdoll, upRoot, cu, &kfU) && SceneUtil::VisibleCenter(a_active.copyRagdoll, loRoot, cl, &kfL);
			const float watchFrames = std::max(1.0f, cfg.apartWatchSeconds) * 60.0f;
			const bool watching = ok && std::chrono::duration<float>(Clock::now() - a_active.t0).count() < cfg.apartWatchSeconds;
			// [12:30 test] the copy's nodes still sit at its spawn point for a frame or two (lower z -2948..-2964 at frame 1): such a
			// frame measures nothing. Player split #3 got nudged on that stale frame and again while already flying apart -> 194 u.
			const bool stale = ok && std::abs(cu.z - cl.z) > 150.0f;
			if (ok && !stale) {
				RE::NiPoint3 d{ cu.x - cl.x, cu.y - cl.y, 0.0f };
				const float gap = d.Length();
				if (a_active.apartGapFirst < 0.0f) {
					a_active.apartGapFirst = gap;
				}
				a_active.apartGapMin = std::min(a_active.apartGapMin, gap);
				// already moving apart (> ~40 u/s): no nudge, the push of the split frame is still working
				const bool hadLast = a_active.apartLastGap >= 0.0f;   // two valid frames are needed to see which way the gap goes
				const bool separating = hadLast && gap - a_active.apartLastGap > 0.7f;
				a_active.apartLastGap = gap;
				// [12:55] 12:48 female test: a half still on its feet slid away 466 u (standing bodies barely touch the floor) - past
				// fApartMaxGap the sideways sliding of both halves is braked while it still grows (first 3 s only)
				if (cfg.apartMaxGap > 0.0f && gap > cfg.apartMaxGap && separating &&
					std::chrono::duration<float>(Clock::now() - a_active.t0).count() < 3.0f) {
					SceneUtil::ScaleVisibleHorizontal(a_active.victimRagdoll, upRoot, 0.75f);
					SceneUtil::ScaleVisibleHorizontal(a_active.copyRagdoll, loRoot, 0.75f);
					if (++a_active.apartBrakes == 1) {
						logger::info("[Apart #{}] frame {}: halves {:.0f} u apart and still sliding apart (> {:.0f}) -> braking sideways", a_active.id, a_active.apartFrames, gap, cfg.apartMaxGap);
					}
				}
				if (watching && hadLast && !separating && gap < cfg.apartMinGap && a_active.apartNudges < cfg.apartMaxNudges && a_active.apartFrames - a_active.apartLastNudge >= 6) {
					RE::NiPoint3 dir = gap > 2.0f ? d / gap : a_active.apartDir;
					if (dir.Length() < 0.5f) {
						dir = { 1.0f, 0.0f, 0.0f };
					}
					const float v = std::clamp(cfg.apartNudge, 0.0f, 400.0f);
					const int nU = SceneUtil::AddVisibleVelocityUps(a_active.victimRagdoll, upRoot, dir * v);
					const int nL = SceneUtil::AddVisibleVelocityUps(a_active.copyRagdoll, loRoot, dir * (-v * cfg.apartLowerScale));
					++a_active.apartNudges;
					a_active.apartLastNudge = a_active.apartFrames;
					auto life = [](RE::ObjectRefHandle h) {
						auto r = h.get();
						auto* a = r ? r->As<RE::Actor>() : nullptr;
						return a && a->AsActorState() ? static_cast<int>(a->AsActorState()->GetLifeState()) : -1;
					};
					int lifeU = -1;
					if (a_active.upper) {
						if (auto va = a_active.upper->actor.get()) {
							lifeU = static_cast<int>(va->AsActorState()->GetLifeState());
						}
					}
					logger::info("[Apart #{}] frame {}: halves {:.0f} u apart sideways (< {:.0f}, upper z {:.0f} / lower z {:.0f}) -> nudge {} ({:.0f} u/s, "
								 "{} + {} bodies) | keyframed upper {} lower {} | life upper {} lower {}",
						a_active.id, a_active.apartFrames, gap, cfg.apartMinGap, cu.z, cl.z, a_active.apartNudges, v, nU, nL, kfU, kfL, lifeU, life(a_active.copy));
				}
			}
			const float apartEnd = std::max(cfg.apartWatchSeconds, 3.0f);   // nudges during the watch, brake / measure until 3 s
			if (std::chrono::duration<float>(Clock::now() - a_active.t0).count() >= apartEnd && a_active.apartFrames > 3) {
				a_active.apartDone = true;
				float gapEnd = -1.0f;
				if (ok && !stale) {
					gapEnd = std::hypot(cu.x - cl.x, cu.y - cl.y);
				}
				logger::info("[Apart #{}] after {:.1f} s: halves {:.0f} u apart sideways (first frame {:.0f}, closest {:.0f}), {} nudge(s), {} braked frame(s) | upper z {:.0f} / lower z {:.0f}",
					a_active.id, apartEnd, gapEnd, a_active.apartGapFirst, a_active.apartGapMin, a_active.apartNudges, a_active.apartBrakes, cu.z, cl.z);
			}
			(void)watchFrames;
		}
		const float maxSpeed = Settings::Get().hiddenMaxSpeed;
		int n = 0;
		// [12/02 v32f] keyframed remnants (see SceneUtil::KeyframeHidden): followed every frame, the runaway clamp is not needed for them
		if (a_active.victimRagdoll.keyframe || a_active.copyRagdoll.keyframe) {
			const float dt = std::clamp(RE::GetSecondsSinceLastFrame(), 1.0f / 240.0f, 0.1f);
			float gu = 0.0f, gl = 0.0f;
			int nu = 0, nl = 0;
			if (a_active.upper && a_active.victimRagdoll.keyframe) {
				auto v = a_active.upper->actor.get();
				nu = SceneUtil::KeyframeHidden(a_active.victimRagdoll, v ? SceneUtil::Body3D(v.get()) : nullptr, dt, gu);
			}
			if (a_active.copyRagdoll.keyframe) {
				auto cc = a_active.copy.get();
				nl = SceneUtil::KeyframeHidden(a_active.copyRagdoll, cc ? cc->Get3D() : nullptr, dt, gl);
			}
			const float age = std::chrono::duration<float>(Clock::now() - a_active.t0).count();
			// [v49h48] the remnant stays light: an engine mass reset (save load: 0.2 s after our preparation) is undone the frame it shows
			// (see SceneUtil::KeepKeyMass - a full-mass tail propped the upper half on its cut, head raised)
			for (int k = 0; k < 2; ++k) {
				auto& bk = k == 0 ? a_active.victimRagdoll : a_active.copyRagdoll;
				if (!bk.keyframe) {
					continue;
				}
				RE::NiAVObject* root = nullptr;
				if (k == 0) {
					if (a_active.upper) {
						if (auto v = a_active.upper->actor.get()) root = SceneUtil::Body3D(v.get());
					}
				} else if (auto cc = a_active.copy.get()) {
					root = cc->Get3D();
				}
				RE::NiAVObject* troot = nullptr;
				if (k == 1) {
					if (a_active.upper) {
						if (auto v = a_active.upper->actor.get()) troot = SceneUtil::Body3D(v.get());
					}
				} else if (auto cc = a_active.copy.get()) {
					troot = cc->Get3D();
				}
				auto& tw = k == 0 ? a_active.copyRagdoll : a_active.victimRagdoll;
				std::string names;
				const int kept = SceneUtil::KeepKeyMass(bk, root, &tw, troot, a_active.massKeptLogs < 12 ? &names : nullptr);
				if (kept) {
					a_active.massKept[k] += kept;
					if (a_active.massKeptLogs < 12) {
						++a_active.massKeptLogs;
						logger::info("[MassGuard #{}] +{:.2f}s {} half: {} hidden body(ies) changed by the engine - kept light (mass / {:.0f}):{} | so far upper {} / lower {}",
							a_active.id, age, k == 0 ? "upper" : "lower", kept, bk.keyMassDiv * bk.sevMassDiv, names, a_active.massKept[0], a_active.massKept[1]);
					}
				}
				// [v49h49h] the same reset gives back gravity / damping (see CalmHidden, held pair) - a looted corpse half too
				{
					std::string inertNames;
					const int inert = SceneUtil::KeepInert(bk, root, a_active.inertLogs < 8 ? &inertNames : nullptr);
					if (inert && a_active.inertLogs < 8) {
						++a_active.inertLogs;
						logger::info("[MassGuard #{}] +{:.2f}s {} half: {} hidden body(ies) had gravity / damping back from the engine - made inert again:{}", a_active.id, age,
							k == 0 ? "upper" : "lower", inert, inertNames);
					}
				}
			}
			// [v32p] gap guard / grab: a remnant that cannot reach its target keeps pulling at the visible body (22:21-22:28 split #2 upper:
			// 41-52 u for 7 minutes; the player's grab then flung the half into a wall) - that half drops the keyframe (normal hidden remnant,
			// as the runaway guard below). Grabbing a half drops it too: the grab spring and the keyframe would pull against each other.
			{
				const auto& kc = Settings::Get();
				RE::TESObjectREFR* grabbed = nullptr;
				RE::NiPointer<RE::TESObjectREFR> grabRef;
				if (kc.keyframeOffWhenGrabbed) {
					if (auto* pc = RE::PlayerCharacter::GetSingleton()) {
						grabRef = pc->GetGrabbedRef();
						grabbed = grabRef.get();
					}
				}
				for (int k = 0; k < 2; ++k) {
					auto& bk = k == 0 ? a_active.victimRagdoll : a_active.copyRagdoll;
					if (!bk.keyframe) {
						continue;
					}
					RE::NiPointer<RE::TESObjectREFR> hold;
					if (k == 0) {
						if (a_active.upper) {
							if (auto ua = a_active.upper->actor.get()) hold = RE::NiPointer<RE::TESObjectREFR>(ua.get());
						}
					} else {
						hold = a_active.copy.get();
					}
					RE::TESObjectREFR* who = hold.get();
					const float gap = k == 0 ? gu : gl;
					// [v32r] a passive remnant has no target to reach (its distance from the split pose is information only)
					bk.gapFor = (!bk.keyPassive && kc.keyframeGapSeconds > 0.0f && gap > kc.keyframeGapGuard) ? bk.gapFor + dt : 0.0f;
					const bool gapOut = kc.keyframeGapSeconds > 0.0f && bk.gapFor >= kc.keyframeGapSeconds;
					// [12/04 v34o] user 20:17: a half carried by the player shook. The grab rule (v32p) came before the passive tail (v32r):
					// it dropped the keyframe so the grab spring and the keyframe motor would not pull against each other - but a passive
					// tail has no motor (KeyframeHidden writes no velocity for it). Dropping it gave the carried half its invisible rest of the
					// body back at full mass, with gravity and world collision (StopKeyframe -> EnforceSplit) - legs dragged along the floor
					// under the carried torso. A passive tail now stays as it is (light x fHiddenKeyframeMassDivisor, no collision, no gravity).
					const bool held = grabbed && who && grabbed == who;
					const bool grab = held && !bk.keyPassive;
					if (held && bk.keyPassive && !bk.grabSeen) {
						bk.grabSeen = true;
						logger::info("[Keyframe #{}] +{:.1f}s GRAB: the player holds the {} half - its passive tail stays on (light, no collision, no gravity)",
							a_active.id, age, k == 0 ? "upper" : "lower");
					}
					if (gapOut || grab) {
						SceneUtil::StopKeyframe(bk);
						if (grab) {
							logger::warn("[Keyframe #{}] +{:.1f}s GRAB: the player grabbed the {} half - keyframe off for it (gap now {:.1f} u)", a_active.id, age,
								k == 0 ? "upper" : "lower", gap);
						} else {
							logger::warn("[Keyframe #{}] +{:.1f}s GAP GUARD: {} half's remnant {:.1f} u from its target for {:.1f} s - keyframe off for it (normal hidden remnant)",
								a_active.id, age, k == 0 ? "upper" : "lower", gap, bk.gapFor);
						}
					}
				}
			}
			// [v32k] runaway guard: the anchor keeps rising fast (test 10: +700 u/s for 2 s) -> that half drops the keyframe
			{
				const auto& kc = Settings::Get();
				for (int k = 0; k < 2 && kc.keyframeRunawayUp > 0.0f; ++k) {
					auto& bk = k == 0 ? a_active.victimRagdoll : a_active.copyRagdoll;
					if (!bk.keyframe) {
						continue;
					}
					RE::NiAVObject* root = nullptr;
					if (k == 0) {
						if (a_active.upper) {
							auto v = a_active.upper->actor.get();
							root = v ? SceneUtil::Body3D(v.get()) : nullptr;
						}
					} else {
						auto cc = a_active.copy.get();
						root = cc ? cc->Get3D() : nullptr;
					}
					const float up = SceneUtil::AnchorUpSpeed(bk, root);
					bk.runawayFor = up > kc.keyframeRunawayUp ? bk.runawayFor + dt : 0.0f;
					if (bk.runawayFor >= kc.keyframeRunawaySeconds) {
						SceneUtil::StopKeyframe(bk);
						logger::warn("[Keyframe #{}] +{:.1f}s RUNAWAY GUARD: {} half's cut body rose at {:.0f} u/s for {:.2f} s - keyframe off for it (normal hidden remnant)",
							a_active.id, age, k == 0 ? "upper" : "lower", up, bk.runawayFor);
					}
				}
			}
			// [v32r] drift metric (verification: a half at rest must not travel) + [+] drift guard
			{
				const auto& kc = Settings::Get();
				for (int k = 0; k < 2; ++k) {
					auto& bk = k == 0 ? a_active.victimRagdoll : a_active.copyRagdoll;
					if (!bk.keyframe) {
						continue;
					}
					RE::NiAVObject* root = nullptr;
					if (k == 0) {
						if (a_active.upper) {
							auto v = a_active.upper->actor.get();
							root = v ? SceneUtil::Body3D(v.get()) : nullptr;
						}
					} else {
						auto cc = a_active.copy.get();
						root = cc ? cc->Get3D() : nullptr;
					}
					float p[3];
					if (!SceneUtil::AnchorPos(bk, root, p)) {
						bk.driftOk = false;
						continue;
					}
					if (bk.driftOk) {
						const float dx = p[0] - bk.driftLast[0], dy = p[1] - bk.driftLast[1];
						const float step = std::sqrt(dx * dx + dy * dy);
						bk.driftSpeed = step / dt;
						if (age >= 3.5f) {   // after the gravity-free first 3 s (Gravity log) and the landing
							bk.driftTravel += step;
							bk.driftMax = std::max(bk.driftMax, bk.driftSpeed);
						}
						bk.driftFor = (kc.keyframeDriftSpeed > 0.0f && age >= kc.keyframeDriftAfter && bk.driftSpeed > kc.keyframeDriftSpeed) ?
						                  bk.driftFor + dt : 0.0f;
						if (kc.keyframeDriftSeconds > 0.0f && bk.driftFor >= kc.keyframeDriftSeconds) {
							logger::warn("[Keyframe #{}] +{:.1f}s DRIFT GUARD: {} half's cut body kept sliding at {:.0f} u/s for {:.1f} s ({:.0f} u since +3.5 s) - keyframe off for it",
								a_active.id, age, k == 0 ? "upper" : "lower", bk.driftSpeed, bk.driftFor, bk.driftTravel);
							SceneUtil::StopKeyframe(bk);
						}
					}
					std::copy_n(p, 3, bk.driftLast);
					bk.driftOk = true;
				}
			}
			if (age >= a_active.keyLogAt) {
				a_active.keyLogAt = age < 10.0f ? age + 1.0f : age + 5.0f;
				auto& vu = a_active.victimRagdoll;
				auto& vl = a_active.copyRagdoll;
				logger::info("[Keyframe #{}] +{:.1f}s hidden remnant {}: upper {} bodies ({} {:.1f} u), lower {} bodies ({} {:.1f} u) | "
							 "cut body sideways: upper {:.0f} u/s (max {:.0f}, travel {:.0f} u since +3.5 s), lower {:.0f} u/s (max {:.0f}, travel {:.0f} u)",
					a_active.id, age, Settings::Get().keyframePassive ? "trails (passive)" : "follows the cut", nu,
					vu.keyPassive ? "off its split pose by" : "largest gap", gu, nl, vl.keyPassive ? "off its split pose by" : "largest gap", gl,
					vu.driftSpeed, vu.driftMax, vu.driftTravel, vl.driftSpeed, vl.driftMax, vl.driftTravel);
				// [v43q] user 11:31 photo 2: a left (copy) half stayed upright on one knee and one hand. What holds it: the visible bodies'
				// motion types (dynamic / keyframed / fixed), their height span and speed, and whether any HIDDEN body still collides
				logger::info("[Pose #{}] +{:.1f}s visible bodies: upper {} | lower {}", a_active.id, age, SceneUtil::MotionSummary(vu), SceneUtil::MotionSummary(vl));
				{   // [v49h48h] user 12/16 12:09: enough samples of the sinking halves first. Absolute heights of the visible bodies (the
					// OrganRope / Posture floors are measured from the half itself and read ~0 when a half lies on a surface under the floor)
					RE::NiAVObject* ur = nullptr;
					if (a_active.upper) {
						if (auto v = a_active.upper->actor.get()) ur = SceneUtil::Body3D(v.get());
					}
					auto cc = a_active.copy.get();
					logger::info("[Where #{}] +{:.1f}s upper {} || lower {}", a_active.id, age, ur ? SceneUtil::VisibleBodyReport(vu, ur) : std::string("-"),
						cc ? SceneUtil::VisibleBodyReport(vl, cc->Get3D()) : std::string("-"));
					logger::info("[Where #{}] +{:.1f}s skeleton vs bodies: upper{} || lower{}", a_active.id, age, ur ? SceneUtil::NodeVsBodyReport(vu, ur) : std::string(" -"),
						cc ? SceneUtil::NodeVsBodyReport(vl, cc->Get3D()) : std::string(" -"));
				}
			}
			// [v49h48] user 22:43 (photos: an upper half resting with its head raised, propped on the cut): what holds a resting half
			if (age >= a_active.postureLogAt) {
				a_active.postureLogAt = age < 6.0f ? 6.0f : (age < 12.0f ? 12.0f : age + 30.0f);
				RE::NiAVObject* ur = nullptr;
				if (a_active.upper) {
					if (auto v = a_active.upper->actor.get()) ur = SceneUtil::Body3D(v.get());
				}
				auto cc = a_active.copy.get();
				logger::info("[Posture #{}] +{:.1f}s upper: {}", a_active.id, age, SceneUtil::PostureReport(a_active.victimRagdoll, ur));
				logger::info("[Posture #{}] +{:.1f}s lower: {}", a_active.id, age, SceneUtil::PostureReport(a_active.copyRagdoll, cc ? cc->Get3D() : nullptr));
			}
		}
		// [v32r] a passive remnant keeps the runaway clamp (light bodies on a joint may whip; the clamp only acts above fHiddenMaxSpeed)
		if (a_active.upper && (!a_active.victimRagdoll.keyframe || a_active.victimRagdoll.keyPassive)) {
			auto v = a_active.upper->actor.get();
			n += SceneUtil::ClampHidden(a_active.victimRagdoll, v ? SceneUtil::Body3D(v.get()) : nullptr, maxSpeed);
		}
		auto c = a_active.copy.get();
		if (!a_active.copyRagdoll.keyframe || a_active.copyRagdoll.keyPassive) {
			n += SceneUtil::ClampHidden(a_active.copyRagdoll, c ? c->Get3D() : nullptr, maxSpeed);
		}
		// [12/02 v32e] user 10:41 (photo: the upper half's back / waist floating above the floor). Flight CSV 10:26 at rest: visible
		// Spine1 z 22 / Spine2 20 / head 15 / hands 7-9, the HIDDEN pelvis z 22, thighs 21-23, right calf 28 (knee up), feet 5 / 11 - the
		// invisible lower body (world-only layer 42, gravity 1 since v0.7) lay on the floor on a raised knee and held the torso up
		// through the cut joint. Once a half has come to rest its remnant becomes a ghost (no collision, no gravity, damped): the visible
		// half settles on the floor by its own weight. During the fall the v0.7 remnant stays (no sinking through the floor then).
		if (cfg.hiddenGhostAtRest && !cfg.hiddenKeyframe) {
			const float dt = std::clamp(RE::GetSecondsSinceLastFrame(), 0.0f, 0.1f);
			const float age = std::chrono::duration<float>(Clock::now() - a_active.t0).count();
			for (int k = 0; k < 2; ++k) {
				if (a_active.ghosted[k]) {
					continue;
				}
				auto& bk = k == 0 ? a_active.victimRagdoll : a_active.copyRagdoll;
				RE::NiAVObject* root = nullptr;
				if (k == 0) {
					if (a_active.upper) {
						if (auto v = a_active.upper->actor.get()) root = SceneUtil::Body3D(v.get());
					}
				} else if (c) {
					root = c->Get3D();
				}
				const float sp = SceneUtil::VisibleMaxSpeed(bk, root);
				if (sp < 0.0f) {
					continue;
				}
				a_active.restStill[k] = (age >= cfg.hiddenGhostMinAge && sp < cfg.hiddenGhostSpeed) ? a_active.restStill[k] + dt : 0.0f;
				if (a_active.restStill[k] >= cfg.hiddenGhostStill) {
					const int g = SceneUtil::GhostHidden(bk, root, cfg.hiddenGhostDamping);
					a_active.ghosted[k] = true;
					logger::info("[Rest #{}] {} half at rest (visible bodies < {:.0f} u/s for {:.1f} s, +{:.1f} s): {} hidden body(ies) made a ghost - no collision, "
								 "no gravity, damping {:.1f}", a_active.id, k == 0 ? "upper" : "lower", cfg.hiddenGhostSpeed, cfg.hiddenGhostStill, age, g, cfg.hiddenGhostDamping);
				}
			}
		}
		if (cfg.scaleKicks) {
			// hidden speeds were just set by us - the next frame's change must not count them
			SceneUtil::NoteVelocities(a_active.victimRagdoll, upRoot, a_active.upImpulse);
			SceneUtil::NoteVelocities(a_active.copyRagdoll, loRoot, a_active.loImpulse);
		}
		if (n) {
			const int before = a_active.calmed;
			a_active.calmed += n;
			if (before == 0 || before / 100 != a_active.calmed / 100) {
				logger::info("[Calm #{}] hidden bodies pulled back to the visible half (they had been pushed): {} total", a_active.id, a_active.calmed);
			}
		}
	}

	// ---------------------------------------------------------------- [diagnostics 2026-11-25] flight recorder
	// Arena run 16:46: the resting upper half went from z=23 to z=1660 within one second, 5 s after the split, and flew
	// for ~40 s while the lower half stayed. Every frame for 60 s both halves are recorded (last 40 frames kept); when a
	// visible body moves faster than 1500 units/s the frames before it are written to the log (max 3 dumps per split).
	// [diagnostics] why does the upper half fade away? reads the engine's own fade state of both halves:
	// BSFadeNode currentFade (actor fade: camera obstruction / distance), NiAVObject fadeAmount, hidden flag,
	// disabled / deleted flags, distance to the camera. Logged on change (>0.05) and every 5 s.
	// [fix 20:45] fade watchdog: the engine faded the upper half (a real dead NPC) to 0 in three arena runs, ~10 s after
	// death, while it was neither disabled nor deleted (cause not yet identified - camera distance ruled out). Both halves
	// are kept at full fade every frame; the first catch per split is logged with the full diagnostics below.
	// [diagnostics 11/27] arms/legs crushed or see-through after a split (user report: photo of a split with a Dismembering
	// Framework cut on the same blow). DF hides a cut limb by setting its bone's LOCAL SCALE to -0.01 (DismemberingFramework.dll
	// ModUtils::ToggleNode lambda: movss [node+0x78]) and shows its stump meshes ("AA:<limb>:Skin/Gore/Bone"). This logs, per half:
	// limb bones not at scale 1, every DF stump shape (culled?), dismember partitions switched off, and the lowest shader alpha.
	// [15:45 diagnostics, log 15:41 FadeEp #5/#6: the held weapon's own body (layer 49, dynamic) fell ~19,000u through the floor while
	// still under the corpse's WEAPON node, which dragged the corpse's world bound underground -> engine distance fade]
	// every rigid body under the 3D that is not a ragdoll bone: name, parent, layer, filter, motion type, height vs the ref
	std::string LooseBodies(RE::TESObjectREFR* a_ref)
	{
		auto* root = a_ref ? SceneUtil::Body3D(a_ref) : nullptr;
		if (!root) {
			return "no 3D";
		}
		const float refZ = a_ref->GetPositionZ();
		std::string out;
		int n = 0;
		std::function<void(RE::NiAVObject*, int)> walk = [&](RE::NiAVObject* o, int depth) {
			if (!o || depth > 60) {
				return;
			}
			const char* nm = o->name.c_str();
			const bool bone = std::strncmp(nm, "NPC ", 4) == 0 || std::strncmp(nm, "CME ", 4) == 0 || std::strcmp(nm, "NPC") == 0;
			if (!bone) {
				if (auto* col = o->GetCollisionObject()) {
					if (auto* wo = col->body.get()) {
						if (auto* rb = wo->AsBhkRigidBody()) {
							if (auto* hk = static_cast<RE::hkpRigidBody*>(rb->referencedObject.get()); hk && n < 8) {
								const auto fi = hk->collidable.broadPhaseHandle.collisionFilterInfo;
								out += std::format(" '{}'(parent '{}') layer {} filter {:08X} motion {} inWorld {} z{:+.0f}", nm, o->parent ? o->parent->name.c_str() : "-",
									fi & 0x7F, fi, static_cast<int>(hk->motion.type.get()), hk->world != nullptr, o->world.translate.z - refZ);
								++n;
							}
						}
					}
				}
			}
			if (auto* nd = o->AsNode()) {
				for (auto& ch : nd->GetChildren()) {
					walk(ch.get(), depth + 1);
				}
			}
		};
		walk(root, 0);
		return n ? out : " none";
	}

	std::string LimbState(RE::TESObjectREFR* a_ref)
	{
		auto* root = a_ref ? SceneUtil::Body3D(a_ref) : nullptr;
		if (!root) {
			return "no 3D";
		}
		static constexpr const char* kBones[] = { "NPC L UpperArm [LUar]", "NPC L Forearm [LLar]", "NPC L Hand [LHnd]", "NPC R UpperArm [RUar]",
			"NPC R Forearm [RLar]", "NPC R Hand [RHnd]", "NPC L Thigh [LThg]", "NPC L Calf [LClf]", "NPC L Foot [Lft ]", "NPC R Thigh [RThg]",
			"NPC R Calf [RClf]", "NPC R Foot [Rft ]", "NPC Head [Head]", "NPC Neck [Neck]" };
		std::string bones;
		for (auto* n : kBones) {
			if (auto* o = root->GetObjectByName(n)) {
				if (std::fabs(o->local.scale - 1.0f) > 0.01f || o->world.scale < 0.5f) {
					bones += std::format(" {}={:.2f}/w{:.2f}", n, o->local.scale, o->world.scale);
				}
			}
		}
		std::string shapes;
		float minAlpha = 1.0f;
		std::string lowAlpha;
		RE::BSVisit::TraverseScenegraphGeometries(root, [&](RE::BSGeometry* a_g) {
			if (!a_g) {
				return RE::BSVisit::BSVisitControl::kContinue;
			}
			auto& gd = a_g->GetGeometryRuntimeData();
			const std::string name = a_g->name.c_str();
			if (auto* sp = gd.properties[RE::BSGeometry::States::kEffect].get()) {
				if (auto* bsp = netimmerse_cast<RE::BSShaderProperty*>(sp); bsp && bsp->alpha < 0.99f) {
					minAlpha = std::min(minAlpha, bsp->alpha);
					if (lowAlpha.size() < 300) {
						lowAlpha += std::format(" '{}'={:.2f}", name, bsp->alpha);
					}
				}
			}
			if (a_g->fadeAmount < 0.99f && lowAlpha.size() < 300) {
				lowAlpha += std::format(" '{}' fade={:.2f}", name, a_g->fadeAmount);  // per-shape fade (obstruction / distance)
			}
			auto* skin = gd.skinInstance.get();
			auto* dis = skin ? netimmerse_cast<RE::BSDismemberSkinInstance*>(skin) : nullptr;
			const bool aa = name.rfind("AA:", 0) == 0;
			std::string parts;
			int off = 0;
			if (dis) {
				auto& rd = dis->GetRuntimeData();
				for (std::int32_t i = 0; i < rd.numPartitions && rd.partitions; ++i) {
					parts += std::format("{}{}{}", i ? "," : "", rd.partitions[i].slot, rd.partitions[i].editorVisible ? "" : "x");
					off += rd.partitions[i].editorVisible ? 0 : 1;
				}
			}
			if (aa || off > 0) {
				const int sp = skin && skin->skinPartition ? static_cast<int>(skin->skinPartition->numPartitions) : -1;
				shapes += std::format(" '{}'{}[{}|sp{}]", name, a_g->GetAppCulled() ? "(culled)" : "", parts, sp);
			}
			return RE::BSVisit::BSVisitControl::kContinue;
		});
		return std::format("bones:{} | shapes(AA / partitions off):{} | minAlpha {:.2f}{}", bones.empty() ? " all 1" : bones, shapes.empty() ? " none" : shapes,
			minAlpha, lowAlpha);
	}

	// [diagnostics 11/27] what is attached to a fading half: effect shaders, art objects, active magic effects
	std::string RefEffects(RE::TESObjectREFR* a_ref)
	{
		std::string out;
		if (auto* pl = RE::ProcessLists::GetSingleton(); pl && a_ref) {
			pl->ForEachShaderEffect([&](RE::ShaderReferenceEffect* e) {
				if (e && e->target.get().get() == a_ref) {
					auto* ed = e->effectData;
					auto* file = ed ? ed->GetFile(0) : nullptr;
					out += std::format(" shader {:08X} [{}] age {:.1f}{}", ed ? ed->GetFormID() : 0, file ? file->GetFilename() : "?", e->effectShaderAge,
						e->finished ? " finished" : "");
				}
				return RE::BSContainer::ForEachResult::kContinue;
			});
			pl->ForEachModelEffect([&](RE::ModelReferenceEffect* e) {
				if (e && e->target.get().get() == a_ref) {
					auto* art = e->artObject;
					auto* file = art ? art->GetFile(0) : nullptr;
					out += std::format(" art {:08X} [{}]", art ? art->GetFormID() : 0, file ? file->GetFilename() : "?");
				}
				return RE::BSContainer::ForEachResult::kContinue;
			});
		}
		if (auto* actor = a_ref ? a_ref->As<RE::Actor>() : nullptr) {
			if (auto* mt = actor->AsMagicTarget(); mt && mt->GetActiveEffectList()) {
				int n = 0;
				for (auto* ae : *mt->GetActiveEffectList()) {
					if (!ae || ae->flags.any(RE::ActiveEffect::Flag::kInactive) || n >= 12) {
						continue;
					}
					auto* base = ae->GetBaseObject();
					auto* file = base ? base->GetFile(0) : nullptr;
					out += std::format(" effect '{}' {:08X} [{}]", base ? base->GetFullName() : "?", base ? base->GetFormID() : 0, file ? file->GetFilename() : "?");
					++n;
				}
			}
		}
		return out.empty() ? " none" : out;
	}

	// [14:55] the frame-level fade hook watches exactly the 3D roots KeepVisible resets (after cleanup: no stale pointer)
	void Splitter::PublishFadeLock()
	{
		std::vector<FadeLock::Slot> slots;
		slots.reserve(_active.size() * 2);
		const auto now = Clock::now();
		for (auto& a : _active) {
			auto add = [&](RE::TESObjectREFR* a_ref, int a_half) {
				if (!a_ref || a_ref->IsDisabled() || a_ref->IsMarkedForDeletion()) {
					return;
				}
				if (auto* root = SceneUtil::Body3D(a_ref); root && root->AsFadeNode()) {
					slots.push_back({ root, a.id, a_half, a_half == 1 && now - a.t0 < std::chrono::seconds(3) });
				}
			};
			if (a.upper) {
				auto v = a.upper->actor.get();
				add(v.get(), 0);
			}
			auto c = a.copy.get();
			add(c.get(), 1);
		}
		FadeLock::Publish(slots, Settings::Get().frameFadeLock);
		FadeLock::Report();
	}

	void Splitter::KeepVisible(Active& a_active)
	{
		const auto tickNow = Clock::now();
		const float ageNow = std::chrono::duration<float>(tickNow - a_active.t0).count();
		float tickGapMs = 0.0f;
		if (a_active.lastKeepTick != Clock::time_point{}) {
			tickGapMs = std::chrono::duration<float, std::milli>(tickNow - a_active.lastKeepTick).count();
		}
		a_active.lastKeepTick = tickNow;
		if (a_active.epUp.on || a_active.epLo.on) {
			a_active.keepGapMax = std::max(a_active.keepGapMax, tickGapMs);
		}
		RE::NiPoint3 camPos{};
		if (auto* pc = RE::PlayerCamera::GetSingleton(); pc && pc->cameraRoot) {
			camPos = pc->cameraRoot->world.translate;
		}
		auto actorState = [](RE::TESObjectREFR* a_ref) {
			auto* actor = a_ref ? a_ref->As<RE::Actor>() : nullptr;
			if (!actor) {
				return std::string("not an actor");
			}
			auto* proc = actor->GetActorRuntimeData().currentProcess;
			return std::format("dead={} ragdoll={} process={} ghost={} bits={:08X} bf={:08X} parentCell={}", actor->IsDead(), actor->IsInRagdollState(),
				proc ? static_cast<int>(proc->processLevel.get()) : -1, actor->IsGhost(), actor->GetActorRuntimeData().boolBits.underlying(),
				actor->GetActorRuntimeData().boolFlags.underlying(), actor->GetParentCell() ? actor->GetParentCell()->GetFormID() : 0u);
		};
		// [14:50 diagnostics] episode bookkeeping, no log cap per tick: one line when an engine fade starts, one when it is over
		auto episode = [&](Active::FadeEp& a_ep, const char* a_half, RE::TESObjectREFR* a_ref, RE::NiAVObject* a_root, bool a_faded, float a_fade, float a_amount,
						   int a_shaders) {
			// process level / ragdoll state changes of the half (dead actors drop process level some seconds after death)
			if (auto* actor = a_ref ? a_ref->As<RE::Actor>() : nullptr) {
				auto* proc = actor->GetActorRuntimeData().currentProcess;
				const int pl = proc ? static_cast<int>(proc->processLevel.get()) : -1;
				const int rg = actor->IsInRagdollState() ? 1 : 0;
				if ((a_ep.lastProc != -2 && pl != a_ep.lastProc) || (a_ep.lastRag != -1 && rg != a_ep.lastRag)) {
					if (a_ep.stateLogs < 12) {
						++a_ep.stateLogs;
						logger::info("[FadeEp #{}] {} half: state change at +{:.2f}s: process level {} -> {}, ragdoll {} -> {}", a_active.id, a_half, ageNow,
							a_ep.lastProc, pl, a_ep.lastRag, rg);
					}
				}
				a_ep.lastProc = pl;
				a_ep.lastRag = rg;
			}
			if (a_root && a_ep.root && a_root != a_ep.root) {
				++a_ep.rebuilds;
				if (a_ep.rebuilds <= 10) {
					logger::warn("[FadeEp #{}] {} half: 3D REPLACED at +{:.2f}s (rebuild {}) - a new 3D fades in from the engine's start value", a_active.id,
						a_half, ageNow, a_ep.rebuilds);
				}
			}
			if (a_root) {
				a_ep.root = a_root;
			}
			const float cam = a_root ? camPos.GetDistance(a_root->worldBound.center) : -1.0f;
			if (a_faded) {
				if (!a_ep.on) {
					a_ep = Active::FadeEp{ .on = true, .start = tickNow, .lastSeen = tickNow, .ticks = 0, .quietTicks = 0, .minFade = a_fade,
						.firstFade = a_fade, .minAmount = a_amount, .maxShaders = 0, .camStart = cam, .camMin = cam, .episodes = a_ep.episodes + 1,
						.root = a_ep.root, .rebuilds = a_ep.rebuilds, .lastProc = a_ep.lastProc, .lastRag = a_ep.lastRag, .stateLogs = a_ep.stateLogs };
					a_active.keepGapMax = tickGapMs;
					if (a_ep.episodes <= 30) {
						std::string fnInfo;
						if (auto* fn = a_root ? a_root->AsFadeNode() : nullptr) {
							const auto& rd = fn->GetRuntimeData();
							fnInfo = std::format("fn[{:.0f} {:.0f} u140={:.2f} u14C={:.2f} b={:02X}{:02X}{:02X}{:02X}]", rd.unk128, rd.unk12C, rd.unk140, rd.unk14C,
								rd.unk152, rd.unk153, rd.unk154, rd.unk155);
						}
						// [15:16 log: #2 upper faded with camera->worldBound 8439u while the corpse lay ~700u away] what pulls the root's
						// world bound away: bound vs ref position, and the child nodes / shapes whose bounds lie farthest from the ref
						if (a_root && a_ref) {
							const auto refPos = a_ref->GetPosition();
							struct FarItem
							{
								float d;
								std::string what;
							};
							std::vector<FarItem> farList;
							std::vector<std::string> movedList;
							std::function<void(RE::NiAVObject*, int)> walk = [&](RE::NiAVObject* o, int depth) {
								if (!o || depth > 40) {
									return;
								}
								const float d = o->worldBound.center.GetDistance(refPos);
								const float dt = o->world.translate.GetDistance(refPos);
								if (dt > 300.0f && movedList.size() < 16) {
									// the node ITSELF sits far away (its own world position, not a child's bound): a detached / falling object
									std::string ph = "no body";
									if (auto* col = o->GetCollisionObject()) {
										if (auto* wo = col->body.get()) {
											if (auto* rb = wo->AsBhkRigidBody()) {
												if (auto* hk = static_cast<RE::hkpRigidBody*>(rb->referencedObject.get())) {
													const auto fi = hk->collidable.broadPhaseHandle.collisionFilterInfo;
													ph = std::format("BODY layer {} filter {:08X} motion {} inWorld {}", fi & 0x7F, fi, static_cast<int>(hk->motion.type.get()),
														hk->world != nullptr);
												}
											}
										}
									}
									movedList.push_back(std::format(" {:.0f}u:'{}'{} parent '{}' t({:.0f},{:.0f},{:.0f}) local({:.0f},{:.0f},{:.0f}) {}", dt, o->name.c_str(),
										o->AsGeometry() ? "[geo]" : "", o->parent ? o->parent->name.c_str() : "-", o->world.translate.x, o->world.translate.y,
										o->world.translate.z, o->local.translate.x, o->local.translate.y, o->local.translate.z, ph));
								}
								if (d > 300.0f) {
									std::string phys;
									if (auto* col = o->GetCollisionObject()) {
										if (auto* wo = col->body.get()) {
											if (auto* rb = wo->AsBhkRigidBody()) {
												if (auto* hk = static_cast<RE::hkpRigidBody*>(rb->referencedObject.get())) {
													const auto fi = hk->collidable.broadPhaseHandle.collisionFilterInfo;
													phys = std::format(" BODY layer {} filter {:08X} motion {} inWorld {}", fi & 0x7F, fi,
														static_cast<int>(hk->motion.type.get()), hk->world != nullptr);
												}
											}
										}
									}
									farList.push_back({ d + (phys.empty() ? 0.0f : 0.5f), phys + std::format("'{}'{} c({:.0f},{:.0f},{:.0f}) r{:.0f} t({:.0f},{:.0f},{:.0f}){}", o->name.c_str(), o->AsGeometry() ? "[geo]" : "",
														   o->worldBound.center.x, o->worldBound.center.y, o->worldBound.center.z, o->worldBound.radius, o->world.translate.x,
														   o->world.translate.y, o->world.translate.z, o->GetAppCulled() ? " culled" : "") });
								}
								if (auto* nd = o->AsNode()) {
									for (auto& ch : nd->GetChildren()) {
										walk(ch.get(), depth + 1);
									}
								}
							};
							walk(a_root, 0);
							std::sort(farList.begin(), farList.end(), [](const FarItem& x, const FarItem& y) { return x.d > y.d; });
							std::string list;
							for (std::size_t k = 0; k < farList.size() && k < 12; ++k) {
								list += std::format(" {:.0f}u:{}", farList[k].d, farList[k].what);
							}
							std::string moved;
							for (auto& m : movedList) {
								moved += m;
							}
							logger::warn("[FadeEp #{}] {} half: nodes whose OWN position is >300u from the ref: {}{}", a_active.id, a_half, movedList.size(),
								moved.empty() ? " none" : moved);
							logger::warn("[FadeEp #{}] {} half: root world bound c({:.0f},{:.0f},{:.0f}) r{:.0f} | ref at ({:.0f},{:.0f},{:.0f}) camera->ref {:.0f}u | {} nodes/shapes "
										 "with a bound >300u from the ref:{}",
								a_active.id, a_half, a_root->worldBound.center.x, a_root->worldBound.center.y, a_root->worldBound.center.z, a_root->worldBound.radius,
								refPos.x, refPos.y, refPos.z, camPos.GetDistance(refPos), farList.size(), list.empty() ? " none" : list);
						}
						logger::warn("[FadeEp #{}] {} half: engine fade #{} STARTS at +{:.2f}s | node fade {:.3f} amount {:.3f} | shaders<1 {} | camera->body {:.0f}u | "
									 "gap since our last reset {:.1f}ms | {} flags={:08X} | {}",
							a_active.id, a_half, a_ep.episodes, ageNow, a_fade, a_amount, a_shaders, cam, tickGapMs, fnInfo,
							a_root ? a_root->GetFlags().underlying() : 0u, actorState(a_ref));
					}
				}
				++a_ep.ticks;
				a_ep.quietTicks = 0;
				a_ep.lastSeen = tickNow;
				a_ep.minFade = std::min(a_ep.minFade, a_fade);
				a_ep.minAmount = std::min(a_ep.minAmount, a_amount);
				a_ep.maxShaders = std::max(a_ep.maxShaders, a_shaders);
				if (cam >= 0.0f) {
					a_ep.camMin = std::min(a_ep.camMin, cam);
				}
			} else if (a_ep.on && ++a_ep.quietTicks >= 10) {
				a_ep.on = false;
				if (a_ep.episodes <= 30) {
					const float lastMs = std::chrono::duration<float, std::milli>(a_ep.lastSeen - a_ep.start).count();
					logger::warn("[FadeEp #{}] {} half: engine fade #{} OVER - faded for {:.0f}ms over {} of our ticks (+{:.2f}s .. +{:.2f}s) | lowest node fade "
								 "seen before our reset {:.3f} (first {:.3f}) amount {:.3f} | up to {} shaders<1 per tick | camera->body {:.0f}u at start, {:.0f}u closest | "
								 "longest gap between our resets {:.1f}ms | {}",
						a_active.id, a_half, a_ep.episodes, lastMs, a_ep.ticks, std::chrono::duration<float>(a_ep.start - a_active.t0).count(),
						std::chrono::duration<float>(a_ep.lastSeen - a_active.t0).count(), a_ep.minFade, a_ep.firstFade, a_ep.minAmount, a_ep.maxShaders,
						a_ep.camStart, a_ep.camMin, a_active.keepGapMax, actorState(a_ref));
				}
			}
		};
		auto keep = [&](RE::TESObjectREFR* a_ref, const char* a_half) {
			auto& ep = std::strcmp(a_half, "upper") == 0 ? a_active.epUp : a_active.epLo;
			const bool isLower = std::strcmp(a_half, "lower") == 0;
			if (isLower && a_ref && (a_ref->IsDisabled() || a_ref->IsMarkedForDeletion()) && !a_active.loGoneLogged) {
				// [17:35 diagnostics] this split is still active, so our own clean-up did not do it
				a_active.loGoneLogged = true;
				const auto line = std::format("[WhoFades #{}] lower copy {:08X} is now DISABLED{} at +{:.2f}s while the split is still ours | {}", a_active.id,
					a_ref->GetFormID(), a_ref->IsMarkedForDeletion() ? " + deleted" : "", ageNow, PapyrusCallersOn(a_ref));
				logger::warn("{}", line);
				NoteWhoFades(line, true);
			}
			// [v49h49w] user 20:42 ("하반신 부분이 아예 어디로 날아간건지 안보이기도"): log 20:28:45 - the held lower copy DISABLED at the moment
			// PDA's pdaUtilityScript.CreateSeveredHead ran (Papyrus: CreateSeveredHead <- ImpaleMultiStake <- pdaBanditAftermathScene.ImpalePlayer).
			// Its source (PDA 3.2.2, line 816): with Next-Gen Decapitations.esp loaded it takes every reference of the victim's BASE within 1000 u
			// (PO3 FindAllReferencesOfType) other than the victim and disables it - meant for NGD's severed-head copy; our lower copy is a
			// copy of the same base. Not a fade (no latent stack), so the copy is simply enabled again: PDA's screen is black then (FadeIn
			// before ImpaleMultiStake) and the dead body comes back in its pose (the engine keeps a corpse's ragdoll pose), the cut re-applied
			if (isLower && a_ref && a_active.pdaHeld && a_ref->IsDisabled() && !a_ref->IsMarkedForDeletion() && Settings::Get().pdaKeepLowerEnabled &&
				a_active.loReEnabled < 3) {
				++a_active.loReEnabled;
				a_ref->Enable(false);
				const bool ngd = RE::TESDataHandler::GetSingleton() && RE::TESDataHandler::GetSingleton()->LookupModByName("Next-Gen Decapitations.esp");
				logger::info("[PDA] split #{}: held lower copy {:08X} was disabled by another script at +{:.2f}s{} - enabled again (#{}, PDA.bKeepLowerEnabled)",
					a_active.id, a_ref->GetFormID(), ageNow,
					ngd ? " (Next-Gen Decapitations is loaded: PDA's CreateSeveredHead disables every actor of the victim's base within 1000 u)" : "",
					a_active.loReEnabled);
			}
			if (!a_ref || a_ref->IsDisabled() || a_ref->IsMarkedForDeletion()) {
				episode(ep, a_half, nullptr, nullptr, false, 1.0f, 1.0f, 0);
				return;
			}
			auto* root = SceneUtil::Body3D(a_ref);
			auto* fn = root ? root->AsFadeNode() : nullptr;
			if (!fn) {
				episode(ep, a_half, nullptr, nullptr, false, 1.0f, 1.0f, 0);
				return;
			}
			auto& rd = fn->GetRuntimeData();
			const float fadeBefore = rd.currentFade;
			const float amountBefore = root->fadeAmount;
			const bool inFadeInWindow = std::strcmp(a_half, "lower") == 0 && tickNow - a_active.t0 < std::chrono::seconds(3);
			if (isLower && !inFadeInWindow && root->fadeAmount < 0.999f && a_active.scriptDumpsLo < 3) {
				// [17:35 diagnostics] who is fading the copy out: the first 3 ticks of a lower fade-out
				++a_active.scriptDumpsLo;
				const auto line = std::format("[WhoFades #{}] lower copy {:08X} fading (amount {:.2f}) at +{:.2f}s | {}", a_active.id, a_ref->GetFormID(),
					root->fadeAmount, ageNow, PapyrusCallersOn(a_ref));
				logger::warn("{}", line);
				NoteWhoFades(line, false);
			}
			if (rd.currentFade < 0.999f || root->fadeAmount < 0.999f) {
				// [+ v0.7] a newly placed copy fades in from ~0.4 (normal engine behaviour) - not counted for the lower half's first 3 s,
				// so the 5 log slots stay free for a real fade-out of either half
				const bool fadeIn = std::strcmp(a_half, "lower") == 0 && Clock::now() - a_active.t0 < std::chrono::seconds(3);
				if (a_active.fadeCaught < 5 && !fadeIn) {
					++a_active.fadeCaught;
					logger::warn("[FadeGuard #{}] {} half was being faded by the engine (fade {:.2f}, amount {:.2f}) -> kept visible", a_active.id,
						a_half, rd.currentFade, root->fadeAmount);
					if (a_active.fadeCaught == 1 || a_active.fadeCaught == 5) {
						logger::warn("[FadeGuard #{}] {} attached:{} | {}", a_active.id, a_half, RefEffects(a_ref), LimbState(a_ref));
					}
					a_active.nextFadeLog = Clock::time_point{};  // log the full state right now
				}
				rd.currentFade = 1.0f;
				root->fadeAmount = 1.0f;
			}
			// [06:47 user photos: half-transparent upper halves, "gaps" between armour and cut in close views] PROOF (Look #9, 07:16):
			// after the engine began fading the dead victim near the observe camera (FadeGuard #9, +8.6 s) every body / armour shader
			// stayed at alpha 0.99 for good (+12 / 30 / 60 s) - resetting the fade node does not reset the shaders. Below 1.0 a
			// shader is drawn in the BLENDED pass: armour and skin turn see-through, the ribs and the cavity show through them and the
			// armour seems to stand off the cut. Every lit shader under the half is put back to fully opaque.
			int fixedA = 0;
			// [14:20 diagnostics, user 14:16: an upper half see-through again although this reset runs every tick] what else is
			// below opaque on the half: material alpha, an alpha-blend property, depth write off. Logged, not changed (evidence first).
			int matLow = 0, blend = 0, noZ = 0;
			std::string odd;
			RE::BSVisit::TraverseScenegraphGeometries(root, [&](RE::BSGeometry* g) {
				auto& gr = g->GetGeometryRuntimeData();
				auto* lsp = netimmerse_cast<RE::BSLightingShaderProperty*>(gr.properties[RE::BSGeometry::States::kEffect].get());
				if (lsp && lsp->alpha > 0.0f && lsp->alpha < 0.999f) {
					lsp->alpha = 1.0f;
					++fixedA;
				}
				if (lsp && !g->GetAppCulled()) {
					auto* mat = static_cast<RE::BSLightingShaderMaterialBase*>(lsp->material);
					const float ma = mat ? mat->materialAlpha : 1.0f;
					auto* ap = netimmerse_cast<RE::NiAlphaProperty*>(gr.properties[RE::BSGeometry::States::kProperty].get());
					const bool bl = ap && ap->GetAlphaBlending();
					const bool z = lsp->flags.any(RE::BSShaderProperty::EShaderPropertyFlag::kZBufferWrite);
					if (ma < 0.999f || bl || !z) {
						matLow += ma < 0.999f;
						blend += bl;
						noZ += !z;
						if (odd.size() < 400) {
							odd += std::format(" '{}'(mat {:.2f}{}{})", g->name.c_str(), ma, bl ? " blend" : "", z ? "" : " noZ");
						}
					}
				}
				return RE::BSVisit::BSVisitControl::kContinue;
			});
			if ((matLow + blend + noZ) > 0) {
				const auto now = Clock::now();
				auto& next = std::strcmp(a_half, "upper") == 0 ? a_active.nextOddLogUp : a_active.nextOddLogLo;
				if (now >= next && a_active.oddLogs < 24) {
					next = now + std::chrono::seconds(3);
					++a_active.oddLogs;
					logger::info("[Opaque #{}] {} half {:08X}: material alpha<1 {} | alpha-blend property {} | depth write off {} |{}", a_active.id, a_half,
						a_ref->GetFormID(), matLow, blend, noZ, odd);
				}
			}
			if (fixedA > 0 && a_active.alphaFixLogs < 5) {
				++a_active.alphaFixLogs;
				logger::warn("[FadeGuard #{}] {} half: {} shader(s) left semi-transparent by the engine fade -> alpha 1.0 again", a_active.id, a_half, fixedA);
			}
			episode(ep, a_half, a_ref, root, !inFadeInWindow && (fadeBefore < 0.999f || amountBefore < 0.999f || fixedA > 0), fadeBefore, amountBefore, fixedA);
		};
		if (a_active.upper) {
			if (auto v = a_active.upper->actor.get()) {
				keep(v.get(), "upper");
			}
		}
		if (auto c = a_active.copy.get()) {
			keep(c.get(), "lower");
		}
	}

	void Splitter::LogFade(Active& a_active)
	{
		// [v34g] KeepVisible() is called just before this (Tick) - it keeps the halves drawn, the rest here is the weapon floor fix
		// (always) and diagnostics (only with Debug.bSplitReports)
		// [15:58 diagnostics] when / how the held weapon's body changes (layer 49 + dynamic = fell through the floor in the faded cases)
		if (a_active.weapLogs < 40 || Settings::Get().weaponLandFix) {
			const float age = std::chrono::duration<float>(Clock::now() - a_active.t0).count();
			auto scan = [&](RE::TESObjectREFR* a_ref, const char* a_half) {
				auto* root = a_ref ? SceneUtil::Body3D(a_ref) : nullptr;
				if (!root) {
					return;
				}
				const float refZ = a_ref->GetPositionZ();
				RE::BSVisit::TraverseScenegraphCollision(root, [&](RE::bhkNiCollisionObject* a_col) {
					auto* node = a_col ? a_col->sceneObject : nullptr;
					if (!node || (std::strncmp(node->name.c_str(), "Weapon ", 7) != 0 && std::strncmp(node->name.c_str(), "Shield", 6) != 0)) {
						return RE::BSVisit::BSVisitControl::kContinue;
					}
					auto* wo = a_col->body.get();
					auto* rb = wo ? wo->AsBhkRigidBody() : nullptr;
					auto* hk = rb ? static_cast<RE::hkpRigidBody*>(rb->referencedObject.get()) : nullptr;
					if (!hk) {
						return RE::BSVisit::BSVisitControl::kContinue;
					}
					// [16:10 fix] logs 15:13 / 15:26 / 15:41 / 16:04: every upper half that faded had Dismembering Framework's
					// "Dismembered Right Forearm" (5 of 5) and its held weapon body on layer 49 (dynamic) - DF toggles the collision of the
					// severed forearm's node tree (ModUtils::ToggleCollisionForNodeTree in DF's PDB), the weapon under that hand then
					// cannot touch the floor, falls ~19,000u in ~8 s and drags the corpse's world bound underground -> engine distance fade.
					// A dead NPC's dropped weapon normally sits on layer 32 (DeadBip) with the same group (logs 15:55: 01D61420): only a
					// dynamic weapon / shield body whose layer meets neither Static, Terrain nor Ground is put back on DeadBip.
					if (Settings::Get().weaponLandFix && hk->world) {
						const auto mt = hk->motion.type.get();
						const bool dynamic = mt != RE::hkpMotion::MotionType::kKeyframed && mt != RE::hkpMotion::MotionType::kFixed;
						auto* flt = RE::bhkCollisionFilter::GetSingleton();
						const std::uint32_t lay = hk->collidable.broadPhaseHandle.collisionFilterInfo & 0x7F;
						auto bit = [&](std::uint32_t a, std::uint32_t b) { return flt && a < 64 && ((flt->layerBitfields[a] >> b) & 1ull) != 0; };
						const bool lands = bit(lay, 1) || bit(lay, 13) || bit(lay, 17);
						if (dynamic && !lands && bit(32, 1) && lay != 32) {
							const auto before = hk->collidable.broadPhaseHandle.collisionFilterInfo;
							// [v49h47] diagnostic (user 12/14 17:10 "날아다니는 반신 원인"): does this call touch the ragdoll's own bodies?
							const bool diag = a_active.weapFixes < 6;
							const auto ragBefore = diag ? SceneUtil::LayerHistogram(root) : std::string();
							node->SetCollisionLayer(RE::COL_LAYER::kDeadBip);
							if (diag) {
								logger::info("[WeapFix #{}] {} ragdoll layers before the weapon's SetCollisionLayer(32): {} | after: {}", a_active.id, a_half, ragBefore,
									SceneUtil::LayerHistogram(root));
							}
							bool direct = false;
							if ((hk->collidable.broadPhaseHandle.collisionFilterInfo & 0x7F) != 32) {
								hk->collidable.broadPhaseHandle.collisionFilterInfo = (before & ~0x7Fu) | 32u;
								direct = true;
							}
							++a_active.weapFixes;
							logger::warn("[WeapFix #{}] +{:.2f}s {} '{}': layer {} cannot touch the floor (matrix row {:016X}: static {} terrain {} ground {}) -> layer 32 "
										 "DeadBip like a normally dropped weapon | filter {:08X} -> {:08X}{} | z{:+.0f} vs ref",
								a_active.id, age, a_half, node->name.c_str(), lay, flt ? flt->layerBitfields[lay] : 0ull, bit(lay, 1), bit(lay, 13), bit(lay, 17), before,
								hk->collidable.broadPhaseHandle.collisionFilterInfo, direct ? " (direct write)" : "", node->world.translate.z - refZ);
						}
					}
					const std::uint64_t sig = (static_cast<std::uint64_t>(hk->collidable.broadPhaseHandle.collisionFilterInfo) << 16) |
					                          (static_cast<std::uint64_t>(hk->motion.type.get()) << 8) | (hk->world ? 1u : 0u);
					auto [it, fresh] = a_active.weapSeen.try_emplace(hk, sig);
					if ((fresh || it->second != sig) && a_active.weapLogs < 40) {
						++a_active.weapLogs;
						const auto fi = hk->collidable.broadPhaseHandle.collisionFilterInfo;
						logger::info("[Weap #{}] +{:.2f}s {} '{}': {} layer {} filter {:08X} motion {} inWorld {} | z{:+.0f} vs ref", a_active.id, age, a_half, node->name.c_str(),
							fresh ? "first seen" : "CHANGED ->", fi & 0x7F, fi, static_cast<int>(hk->motion.type.get()), hk->world != nullptr, node->world.translate.z - refZ);
					}
					it->second = sig;
					return RE::BSVisit::BSVisitControl::kContinue;
				});
			};
			if (a_active.upper) {
				auto v = a_active.upper->actor.get();
				scan(v.get(), "upper");
			}
			auto c = a_active.copy.get();
			scan(c.get(), "lower");
		}
		// [13:50] the 20 s victim -> copy bone sync that was here could UNDO a cut DF made on the copy (duplicate-limb bug);
		// replaced by SyncGore (cuts only, both ways, whole life of the split)
		// [v49h50] user 12/20 14:03: "세이브 로드를 불러오니 맨 가슴이 갑옷을 뚫거나 상하체중 바디가 사라져서 내부 메쉬가 그냥 보이는 문제 ... 재현할려고
		// 하니까 안나오더라고" - the halves a SAVE brought back are measured once they have settled: every drawn skinned shape skinned on the
		// CPU as the GPU does (StretchReport: stretched / collapsed triangles and the bones behind them) and which worn layers each half
		// draws / hides, at +3 and +10 s after the re-cut. Only after a load (a battle's own splits are not touched): Debug.bRestoreStretch.
		if (a_active.restored && Settings::Get().restoreStretch && a_active.restoreStretchLogs < 2) {
			static constexpr float kR[] = { 3.0f, 10.0f };
			const float age = std::chrono::duration<float>(Clock::now() - a_active.t0).count();
			if (age >= kR[a_active.restoreStretchLogs]) {
				++a_active.restoreStretchLogs;
				auto v = a_active.upper ? a_active.upper->actor.get() : RE::NiPointer<RE::Actor>{};
				auto c = a_active.copy.get();
				for (int half = 0; half < 2; ++half) {
					auto* r = half == 0 ? (v ? SceneUtil::Body3D(v.get()) : nullptr) : (c ? c->Get3D() : nullptr);
					std::string shown, hidden;
					int nShown = 0, nHidden = 0;
					if (r) {
						RE::BSVisit::TraverseScenegraphGeometries(r, [&](RE::BSGeometry* g) {
							if (!g->GetGeometryRuntimeData().skinInstance) return RE::BSVisit::BSVisitControl::kContinue;
							bool vis = !g->GetAppCulled();
							for (auto* p = g->parent; p && vis; p = p->parent) vis = !p->GetAppCulled();
							const std::string nm = g->name.c_str();
							if (nm.rfind("BSF_", 0) == 0 || nm == "SkinnedDecal") return RE::BSVisit::BSVisitControl::kContinue;
							(vis ? shown : hidden) += " '" + nm + "'";
							(vis ? nShown : nHidden)++;
							return RE::BSVisit::BSVisitControl::kContinue;
						});
					}
					const auto lines = Geo::StretchReport(r);
					logger::info("[Stretch R#{}] +{:.0f}s after the load, {} {:08X}: {} | drawn {}:{} | hidden {}:{}", a_active.id, age, half == 0 ? "upper" : "lower",
						half == 0 ? (v ? v->GetFormID() : 0u) : (c ? c->GetFormID() : 0u),
						lines.empty() ? "no broken triangles" : std::format("{} shape(s) with broken triangles", lines.size()), nShown, shown, nHidden, hidden);
					for (auto& l : lines) {
						logger::info("[Stretch R#{}]   {}", a_active.id, l);
					}
				}
			}
		}
		// [v34g perf] the reports below are diagnostics: the +1 / +4 s [Stretch] skins every shape of both halves on the CPU, right in the
		// split burst of a battle. Off unless Debug.bSplitReports.
		if (!Settings::Get().splitReports) {
			return;
		}
		// [diagnostics 11/27] limb / DF stump state of both halves at +1, +4, +12 s
		{
			static constexpr float kAt[] = { 1.0f, 4.0f, 12.0f };
			const float age = std::chrono::duration<float>(Clock::now() - a_active.t0).count();
			if (a_active.limbLogs < 3 && age >= kAt[a_active.limbLogs]) {
				++a_active.limbLogs;
				auto v = a_active.upper ? a_active.upper->actor.get() : RE::NiPointer<RE::Actor>{};
				auto c = a_active.copy.get();
				logger::info("[Limbs #{}] +{:.0f}s upper: {}", a_active.id, age, LimbState(v.get()));
				logger::info("[Limbs #{}] +{:.0f}s lower: {}", a_active.id, age, LimbState(c.get()));
				logger::info("[Loose #{}] +{:.0f}s upper non-ragdoll bodies:{}", a_active.id, age, LooseBodies(v.get()));
				logger::info("[Loose #{}] +{:.0f}s lower non-ragdoll bodies:{}", a_active.id, age, LooseBodies(c.get()));
				// [+ v0.9] broken-mesh measurement (stretched / collapsed triangles per shape, with the bones behind them)
				if (a_active.limbLogs <= 2) {
					for (int half = 0; half < 2; ++half) {
						auto* r = half == 0 ? (v ? SceneUtil::Body3D(v.get()) : nullptr) : (c ? c->Get3D() : nullptr);
						const auto lines = Geo::StretchReport(r);
						logger::info("[Stretch #{}] +{:.0f}s {}: {}", a_active.id, age, half == 0 ? "upper" : "lower", lines.empty() ? "no broken triangles" :
							std::format("{} shapes with broken triangles", lines.size()));
						for (auto& l : lines) {
							logger::info("[Stretch #{}]   {}", a_active.id, l);
						}

					}
				}
			}
		}
		// [06:47 user photos: the UPPER half drawn half-transparent] what each half really draws with, at +1 / 4 / 12 / 30 / 60 s
		{
			static constexpr float kLook[] = { 1.0f, 4.0f, 12.0f, 30.0f, 60.0f };
			const float age = std::chrono::duration<float>(Clock::now() - a_active.t0).count();
			if (a_active.lookLogs < 5 && age >= kLook[a_active.lookLogs]) {
				++a_active.lookLogs;
				auto v = a_active.upper ? a_active.upper->actor.get() : RE::NiPointer<RE::Actor>{};
				auto c = a_active.copy.get();
				for (int half = 0; half < 2; ++half) {
					auto* r = half == 0 ? (v ? SceneUtil::Body3D(v.get()) : nullptr) : (c ? c->Get3D() : nullptr);
					for (auto& l : SceneUtil::RenderStateReport(r)) {
						logger::info("[Look #{}] +{:.0f}s {}: {}", a_active.id, age, half == 0 ? "upper" : "lower", l);
					}
				}
			}
		}
		const auto now = Clock::now();
		if (now < a_active.nextFadeLog || a_active.fadeLogs >= 200) {
			return;
		}
		a_active.nextFadeLog = now + std::chrono::milliseconds(250);
		RE::NiPoint3 cam{};
		if (auto* pc = RE::PlayerCamera::GetSingleton(); pc && pc->cameraRoot) {
			cam = pc->cameraRoot->world.translate;
		}
		auto describe = [&](RE::TESObjectREFR* a_ref, float& a_last, bool& a_changed) {
			if (!a_ref) {
				return std::string("gone");
			}
			auto* root = SceneUtil::Body3D(a_ref);
			float fade = -1.0f;
			float amount = -1.0f;
			bool hidden = false;
			float dist = -1.0f;
			if (root) {
				if (auto* fn = root->AsFadeNode()) {
					fade = fn->GetRuntimeData().currentFade;
				}
				amount = root->fadeAmount;
				hidden = root->GetFlags().any(RE::NiAVObject::Flag::kHidden);
				dist = root->world.translate.GetDistance(cam);
			}
			if (a_last < 0.0f || std::abs(fade - a_last) > 0.05f) {
				a_changed = true;
			}
			a_last = fade;
			// [diagnostics 20:35] which engine path fades the real dead NPC near the free camera (not the copy)?
			std::string extra;
			if (root) {
				if (auto* fn = root->AsFadeNode()) {
					const auto& rd = fn->GetRuntimeData();
					extra = std::format(" fn[{:.2f} {:.2f} u140={:.2f} u14C={:.2f} b={:02X}{:02X}{:02X}{:02X}]", rd.unk128, rd.unk12C, rd.unk140, rd.unk14C,
						rd.unk152, rd.unk153, rd.unk154, rd.unk155);
				}
				extra += std::format(" flags={:08X} fadeAmt={:.2f}", root->GetFlags().underlying(), root->fadeAmount);
			}
			if (auto* actor = a_ref->As<RE::Actor>()) {
				extra += std::format(" ghost={} bits={:08X} bf={:08X}", actor->IsGhost(), actor->GetActorRuntimeData().boolBits.underlying(),
					actor->GetActorRuntimeData().boolFlags.underlying());
			}
			float pDist = -1.0f;
			if (auto* pl = RE::PlayerCharacter::GetSingleton(); pl && root) {
				pDist = root->world.translate.GetDistance(pl->GetPosition());
			}
			int camState = -1;
			if (auto* pc = RE::PlayerCamera::GetSingleton(); pc && pc->currentState) {
				camState = static_cast<int>(pc->currentState->id);
			}
			return std::format("fade={:.2f} amount={:.2f} hidden={} disabled={} deleted={} 3D={} camDist={:.0f} playerDist={:.0f} cam={}{}",
				fade, amount, hidden, a_ref->IsDisabled(), a_ref->IsMarkedForDeletion(), root != nullptr, dist, pDist, camState, extra);
		};
		bool changed = false;
		RE::TESObjectREFR* up = nullptr;
		if (a_active.upper) {
			if (auto v = a_active.upper->actor.get()) {
				up = v.get();
			}
		}
		auto lo = a_active.copy.get();
		const auto upS = describe(up, a_active.lastUpFade, changed);
		const auto loS = describe(lo.get(), a_active.lastLoFade, changed);
		static int beat = 0;
		if (changed || (++beat % 20) == 0) {
			++a_active.fadeLogs;
			logger::info("[Fade #{}] upper: {} | lower: {}", a_active.id, upS, loS);
		}
	}

	void Splitter::RecordFlight(Active& a_active)
	{
		// [v34g perf] a per-frame text snapshot of every ragdoll body of both halves for 60 s per split - diagnostics only
		if (!Settings::Get().splitReports && !Settings::Get().flightCsv) {
			return;
		}
		if (Clock::now() > a_active.recordUntil || a_active.flightDumps >= 3) {
			return;
		}
		++a_active.flightFrame;
		float upVis = 0, upHid = 0, loVis = 0, loHid = 0;
		std::string line = std::format("f{}", a_active.flightFrame);
		if (a_active.upper) {
			auto v = a_active.upper->actor.get();
			if (v && SceneUtil::Body3D(v.get()) == a_active.victimRagdoll.root.get()) {
				line += " | UP" + SceneUtil::Snapshot(a_active.victimRagdoll, upVis, upHid);
			} else {
				line += " | UP 3D changed";
			}
		}
		auto c = a_active.copy.get();
		if (c && c->Get3D() == a_active.copyRagdoll.root.get()) {
			line += " | LO" + SceneUtil::Snapshot(a_active.copyRagdoll, loVis, loHid);
		} else {
			line += " | LO 3D changed";
		}
		// [diagnostics] an outside kick: the visible bodies' mean vertical speed jumps up within one frame (gravity only
		// ever lowers it). Logged with the time, to compare with Enhanced Blood Textures' spasm loop (0.05-0.9 s waits).
		auto meanVz = [](SceneUtil::RagdollBackup& a_b) {
			float sum = 0.0f;
			int n = 0;
			for (auto& e : a_b.entries) {
				if (!e.hidden && e.node && e.body && SceneUtil::Owns(e)) {
					sum += reinterpret_cast<const float*>(&e.body->motion.linearVelocity)[2] * 69.99125f;
					++n;
				}
			}
			return n ? sum / n : 0.0f;
		};
		const float upVz = a_active.upper ? meanVz(a_active.victimRagdoll) : 0.0f;
		const float loVz = meanVz(a_active.copyRagdoll);
		if (a_active.flightFrame > 2 && a_active.kicks < 40) {
			if (upVz > 80.0f && upVz - a_active.lastUpVz > 120.0f) {  // really moving up (landing also raises vz)
				++a_active.kicks;
				logger::info("[Kick #{}] upper half pushed up: mean vz {:.0f} -> {:.0f} u/s (frame {})", a_active.id, a_active.lastUpVz, upVz, a_active.flightFrame);
			}
			if (loVz > 80.0f && loVz - a_active.lastLoVz > 120.0f) {
				++a_active.kicks;
				logger::info("[Kick #{}] lower half pushed up: mean vz {:.0f} -> {:.0f} u/s (frame {})", a_active.id, a_active.lastLoVz, loVz, a_active.flightFrame);
			}
		}
		a_active.lastUpVz = upVz;
		a_active.lastLoVz = loVz;
		// [diagnostics] full snapshot of both halves every ~5 s (motion type, gravity, mass of every body)
		if (a_active.flightFrame % 300 == 1) {
			logger::info("[Snap #{}] {}", a_active.id, line);
		}
		// [diagnostics 19:10] every frame of the first 15 s to a CSV next to the log (flight_<split id>.csv) - the
		// per-frame launch analysis must not depend on the 1500 u/s dump trigger
		if (Settings::Get().flightCsv && a_active.flightFrame <= 15 * 144) {
			if (!a_active.csv.is_open()) {
				auto dir = logger::log_directory();
				if (dir) {
					a_active.csv.open(*dir / std::format("BodySplitFramework_flight_{}.csv", a_active.id));
					a_active.csv << "frame,ms,half,snapshot\n";
				}
			}
			if (a_active.csv.is_open()) {
				const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - a_active.t0).count();
				a_active.csv << a_active.flightFrame << ',' << ms << ",both,\"" << line << "\"\n";
				if (a_active.flightFrame % 144 == 0) {
					a_active.csv.flush();
				}
			}
		}
		a_active.flight.push_back(std::move(line));
		if (a_active.flight.size() > 40) {
			a_active.flight.pop_front();
		}
		// the split itself gives 90 u/s and the fall a few hundred - 1500 is a launch
		if (a_active.flightFrame > 30 && std::max(upVis, loVis) > 1500.0f) {
			++a_active.flightDumps;
			logger::warn("[Flight #{}] LAUNCH at frame {}: upper visible {:.0f} hidden {:.0f} | lower visible {:.0f} hidden {:.0f} u/s - last {} frames:",
				a_active.id, a_active.flightFrame, upVis, upHid, loVis, loHid, a_active.flight.size());
			for (auto& l : a_active.flight) {
				logger::warn("[Flight #{}] {}", a_active.id, l);
			}
			a_active.flight.clear();
		}
	}

	// ---------------------------------------------------------------- [fix 2026-11-25] lower half lost its armor
	// Evidence (Split #1, arena 16:16): the copy still WEARS robe + boots after death (worn list), no unequip event
	// after the equip stage, but 0.47 s later its body was rebuilt ("new shape '3BA' appeared", shapes 25 -> 11:
	// the robe mesh left the 3D). OBody logged "apply preset" for the fresh copy at that moment; a morph/3D rebuild
	// of a DEAD actor does not draw its worn armor again (same class of bug as the FO4 "dead body morph" fix, which
	// cycles an armor piece; Dismembering Framework's equip on a dead victim does draw). So: when an item the copy
	// must wear has no 3D in its biped, take it off and put it on again - the watchdog then cuts the new meshes.
	namespace
	{
		bool HasModelFor(RE::TESObjectARMO* a_armor, RE::TESRace* a_race)
		{
			if (!a_armor || !a_race) {
				return false;
			}
			for (auto* aa : a_armor->armorAddons) {
				if (aa && aa->IsValidRace(a_race)) {
					return true;
				}
			}
			return false;
		}

		bool ArmorDrawn(RE::Actor* a_actor, RE::TESObjectARMO* a_armor)
		{
			const auto& bip = a_actor->GetCurrentBiped();
			if (!bip) {
				return true;  // cannot tell - never act blindly
			}
			for (auto& o : bip->objects) {
				if (o.item == a_armor && o.partClone) {
					return true;
				}
			}
			return false;
		}
	}

	void Splitter::CheckCopyArmor(Active& a_active)
	{
		if (a_active.pdaHeld) {
			return;   // [v49h25] SexLab undresses the lower half in its own scene
		}
		const auto now = Clock::now();
		if (now < a_active.nextArmorCheck || a_active.armorRedraws >= 4) {
			return;
		}
		a_active.nextArmorCheck = now + std::chrono::milliseconds(250);
		auto ref = a_active.copy.get();
		auto* copy = ref ? ref->As<RE::Actor>() : nullptr;
		if (!copy || !copy->Get3D()) {
			return;
		}
		auto it = _copyWear.find(copy->GetFormID());
		if (it == _copyWear.end()) {
			return;
		}
		std::string fixed;
		for (const auto id : it->second) {
			auto* armor = RE::TESForm::LookupByID<RE::TESObjectARMO>(id);
			// items without a model for this race (hidden effect items) never have a biped part of their own - not a missing armor.
			// [13:50] nameless items WITH a model are checked too: the SOS schlong is nameless (log 13:30 split #2: copy wore '', it was
			// not put on again after the death rebuild -> slot 52 empty -> the body's briefs partition showed on the lower half)
			if (!armor || !HasModelFor(armor, copy->GetRace()) || ArmorDrawn(copy, armor)) {
				continue;
			}
			auto* mgr = RE::ActorEquipManager::GetSingleton();
			if (copy->GetWornArmor(id) == armor) {
				mgr->UnequipObject(copy, armor, nullptr, 1, nullptr, false, true, false, true);
			}
			mgr->EquipObject(copy, armor, nullptr, 1, nullptr, false, true, false, true);
			fixed += std::format("{}'{}'", fixed.empty() ? "" : ", ", armor->GetName());
		}
		if (!fixed.empty()) {
			++a_active.armorRedraws;
			logger::info("[Split #{}] copy {:08X}: worn but not drawn (3D rebuilt after death) -> put on again: {}", a_active.id,
				copy->GetFormID(), fixed);
		}
	}

	// [v49h74c] user 12/25 16:44: "머리 분리후 머리쪽에 퀵 루트가 활성화 되어서 ... 투구를 습득이 되고 그 다음 시체 루팅창이 열리면서 그안에 투구를
	// 또 하나 먹어서 총 2개". Next-Gen Decapitations (ini: bReplicateHeadEquipment = 1, bCanBeActivated = 1) puts a COPY of the head's
	// equipment on the severed head - a created actor 'name ' (trailing space) whose body bones are shrunk - and opens the NPC's own
	// inventory when that head is activated. QuickLoot EE does not activate: it reads the actor under the crosshair, so it showed the
	// head's copied helmet (log 16:20:12: the body's helmet came off at the beheading, 'BDOR Kerketon Helm'; head FF002800 'Bloodeye
	// Albert ' base FE328800 stood by). The head is matched to its body: a dead actor with the same name (the head's trailing space
	// dropped) that wears Next-Gen Decapitations' neck piece, the nearest within 4096 u - only when exactly that is found.
	// [v49h74d] user 12/25 19:34 ("알버트는 똑같은 문제가 생겼는데 다른 참수된 산적은 안생겼어"): v49h74c matched a head to its body by
	// name + Next-Gen's neck piece, the nearest within 4096 u. Log 19:23:14.881: Next-Gen beheaded Albert FE328804; the crosshair was on
	// his head FF0027FD 0.10 s later - before the neck piece was on the body - so no body was found, and that "none" was kept for good:
	// QuickLoot read the head's own copied helmet. The bandits' heads were looked at seconds later (19:23:22: 000E5F74 153 u away) and
	// matched - but among "12 beheaded '산적' near", the nearest is not always the right one. Now the body is the one Next-Gen
	// itself named: its decapitation call returns the head it made (ModGuards NgdThunk -> NoteNgdHead), kept in the co-save ('NGDH').
	// A head without that record (beheaded before v49h74d) falls back to the name + neck-piece match, only when exactly one body fits,
	// and nothing is remembered from a failed look-up (looked at again next time).
	void Splitter::NoteNgdHead(RE::FormID a_head, RE::FormID a_body)
	{
		{
			std::scoped_lock l(_ngdLock);
			if (_ngdHeadOwner.size() >= 1024 && !_ngdHeadOwner.contains(a_head)) {
				_ngdHeadOwner.erase(_ngdHeadOwner.begin());
			}
			_ngdHeadOwner[a_head] = a_body;
			_ngdHeadLogged.erase(a_head);
		}
		logger::info("[QuickLoot] Next-Gen made head {:08X} for {:08X} - QuickLoot on that head shows this body's inventory", a_head, a_body);
	}

	RE::Actor* Splitter::NgdHeadOwner(RE::TESObjectREFR* a_ref)
	{
		auto* head = a_ref ? a_ref->As<RE::Actor>() : nullptr;
		if (!head || (head->GetFormID() >> 24) != 0xFF || head->IsDisabled()) {
			return nullptr;
		}
		const auto hid = head->GetFormID();
		RE::FormID bid = 0;
		bool firstLook = false;
		{
			std::scoped_lock l(_ngdLock);
			if (auto it = _ngdHeadOwner.find(hid); it != _ngdHeadOwner.end()) {
				bid = it->second;
			}
			firstLook = _ngdHeadLogged.insert(hid).second;
		}
		auto trimmed = [](std::string a_n) {
			while (!a_n.empty() && a_n.back() == ' ') {
				a_n.pop_back();
			}
			return a_n;
		};
		if (bid != 0) {
			auto* b = RE::TESForm::LookupByID<RE::Actor>(bid);
			// the record is used only while the head still carries its body's name (Next-Gen adds a trailing space) - a form id taken
			// by something else since is never mistaken for the head
			if (b && trimmed(head->GetDisplayFullName()) != trimmed(b->GetDisplayFullName())) {
				if (firstLook) {
					logger::info("[QuickLoot] {:08X} '{}': the record names {:08X} '{}' - another name now, left alone", hid, head->GetDisplayFullName(), bid, b->GetDisplayFullName());
				}
				return nullptr;
			}
			if (b && !b->IsDeleted() && !b->IsDisabled() && b->IsDead()) {
				if (firstLook) {
					logger::info("[QuickLoot] {:08X} '{}' is Next-Gen's head of {:08X} '{}' -> QuickLoot shows the body's inventory", hid, head->GetDisplayFullName(), bid,
						b->GetDisplayFullName());
				}
				return b;
			}
			if (firstLook) {
				logger::info("[QuickLoot] {:08X}: Next-Gen's head of {:08X}, which is {} - left alone", hid, bid, b ? "not a dead, enabled actor now" : "not in memory");
			}
			return nullptr;
		}
		if (!head->IsDead()) {
			return nullptr;
		}
		std::string why;
		const std::string fullName = head->GetDisplayFullName();
		// [v49h74e] a head the game let go and made again after a trip away can come back without Next-Gen's bone scales (NextGen log
		// 13:59:51: "SetScalesAndCollisions SKIPPED: unexpected scale value") - Next-Gen's trailing space in the name still marks it
		const bool trailing = !fullName.empty() && fullName.back() == ' ';
		if (!ShrunkBody(SceneUtil::Body3D(head), why) && !trailing) {
			std::scoped_lock l(_ngdLock);
			_ngdHeadLogged.erase(hid);   // not a severed head, or its 3D is not built yet: looked at again next time
			return nullptr;
		}
		if (why.empty()) {
			why = "named with Next-Gen's trailing space";
		}
		std::string name = fullName;
		while (!name.empty() && name.back() == ' ') {
			name.pop_back();
		}
		RE::Actor* best = nullptr;
		float bestD = 4096.0f;
		int found = 0;
		std::unordered_set<RE::FormID> seen;
		auto scan = [&](RE::BSTArray<RE::ActorHandle>& a_arr) {
			for (auto& h : a_arr) {
				auto a = h.get();
				if (!a || a.get() == head || !seen.insert(a->GetFormID()).second || !a->IsDead() || a->IsDisabled() || a->IsPlayerRef()) {
					continue;
				}
				std::string an = a->GetDisplayFullName();
				if (an != name || !Geo::BeheadedBy(a.get())) {
					continue;
				}
				const float d = a->GetPosition().GetDistance(head->GetPosition());
				if (d < 4096.0f) {
					++found;
					if (d < bestD) {
						bestD = d;
						best = a.get();
					}
				}
			}
		};
		if (auto* pl = RE::ProcessLists::GetSingleton()) {
			scan(pl->highActorHandles);
			scan(pl->middleHighActorHandles);
			scan(pl->middleLowActorHandles);
			scan(pl->lowActorHandles);
		}
		if (found == 1 && best) {
			{
				std::scoped_lock l(_ngdLock);
				_ngdHeadOwner[hid] = best->GetFormID();
			}
			logger::info("[QuickLoot] {:08X} '{}' is a severed head with no record of Next-Gen's call -> the only beheaded '{}' within 4096 u: {:08X} {:.0f} u away",
				hid, head->GetDisplayFullName(), name, best->GetFormID(), bestD);
			return best;
		}
		if (firstLook) {
			logger::info("[QuickLoot] {:08X} '{}' is a severed head with no record of Next-Gen's call - {} beheaded '{}' within 4096 u: not guessed, left alone (looked at again later)",
				hid, head->GetDisplayFullName(), found, name);
		}
		{
			std::scoped_lock l(_ngdLock);
			_ngdHeadLogged.erase(hid);
			if (found == 0) {
				_ngdHeadLogged.insert(hid);   // logged once; a body found later is still taken (the look-up runs every time)
			}
		}
		return nullptr;
	}

	RE::ActorHandle Splitter::VictimOfCopy(RE::FormID a_copy) const
	{
		for (const auto& a : _active) {
			auto c = a.copy.get();
			if (c && c->GetFormID() == a_copy && a.upper) {
				return a.upper->actor;
			}
		}
		return {};
	}

	// [13:50] looting (user photos 13:40): the victim = upper half owns every item; the copy = lower half only wears copies.
	// Taking boots / armour from the corpse removed them from the upper half only - the lower half kept showing them.
	// The copy now mirrors the victim's worn armour: what the victim stops wearing the copy drops (and loses), what the victim
	// starts wearing (SOS re-equips the schlong after the cuirass is taken, DF adds a stump item) the copy puts on.
	void Splitter::SyncLoot(Active& a_active)
	{
		// [v49h25] each half held for PDA is undressed by its own SexLab scene - no worn-armour mirror while they are alive.
		// [v49h49m] user 12/19 15:58 (photo: the upper half naked, the lower half still in the player's boots / greaves): PDA strips the
		// DEAD player before any scene (test 15:47:26-28: 4 UNEQUIPs on 00000014, dead=true) and the copy, dressed in the player's outfit
		// at the split (15:47:00), kept it all. For a held pair only taking off is carried over, and only while the player is dead
		// (PDA's stripping) - SexLab's undress / redress of a living half is still left to SexLab, nothing is put on.
		const bool held = a_active.pdaHeld;
		auto& cfg = Settings::Get();
		if (held && !cfg.pdaHeldStripLower) {
			return;
		}
		const auto now = Clock::now();
		if (!cfg.syncLoot || now < a_active.nextLootSync) {
			return;
		}
		a_active.nextLootSync = now + std::chrono::milliseconds(250);
		auto v = a_active.upper ? a_active.upper->actor.get() : RE::NiPointer<RE::Actor>{};
		auto cref = a_active.copy.get();
		auto* copy = cref ? cref->As<RE::Actor>() : nullptr;
		if (!v || !copy || !v->Get3D() || !copy->Get3D()) {
			return;
		}
		if (held && !v->IsDead()) {
			return;
		}
		auto& wear = _copyWear[copy->GetFormID()];
		const auto vWorn = WornArmor(v.get());
		const auto cWorn = WornArmor(copy);
		auto* mgr = RE::ActorEquipManager::GetSingleton();
		std::string gone, added;
		for (auto it = wear.begin(); it != wear.end();) {
			if (vWorn.contains(*it)) {
				++it;
				continue;
			}
			auto* armor = RE::TESForm::LookupByID<RE::TESObjectARMO>(*it);
			const auto id = *it;
			it = wear.erase(it);  // first: OnCopyUnequip must not put it back on
			if (!armor) {
				continue;
			}
			if (copy->GetWornArmor(id) == armor) {
				mgr->UnequipObject(copy, armor, nullptr, 1, nullptr, false, true, false, true);
			}
			copy->RemoveItem(armor, 1, RE::ITEM_REMOVE_REASON::kRemove, nullptr, nullptr);
			gone += std::format("{}'{}'", gone.empty() ? "" : ", ", armor->GetName());
		}
		for (const auto id : vWorn) {
			if (held) {
				break;   // [v49h49m] a held pair: nothing is put on
			}
			if (std::find(wear.begin(), wear.end(), id) != wear.end() || cWorn.contains(id)) {
				continue;
			}
			auto* armor = RE::TESForm::LookupByID<RE::TESObjectARMO>(id);
			if (!armor) {
				continue;
			}
			// [v40] Next-Gen Decapitations' neck / head pieces belong to the half whose head it cut off, never to the other half (15:04:11 log:
			// the copy wore them too -> Next-Gen took the copy for decapitated and kept re-equipping them, EQUIP / UNEQUIP every 0.25 s)
			if (IsNgdItem(armor)) {
				continue;
			}
			Equip(copy, armor);
			wear.push_back(id);
			added += std::format("{}'{}'", added.empty() ? "" : ", ", armor->GetName());
		}
		if (!gone.empty() || !added.empty()) {
			a_active.armorRedraws = 0;  // a fresh equip may need its redraw again
			logger::info("[Loot #{}] {}victim worn changed -> lower half: taken off {} | put on {}", a_active.id,
				held ? "PDA stripped the dead player - " : "", gone.empty() ? "-" : gone, added.empty() ? "-" : added);
		}
	}

	// [13:50] limb cuts both ways, cuts only, for the whole life of the split (see SceneUtil::MirrorBoneCuts for the evidence).
	// A DF cut on the copy at a limb the copy hides (an arm) also reaches the victim, with the copy's stump item.
	// [22:34] Dismembering Framework's limb bleeding, on the two torso cut faces (user request 22:34: DF's effect instead of
	// the falling fluid columns; a torso cut is wide, so several emitters). Same spells and the same schedule as DF's
	// DFLimbRefBaseScript.OnUpdate: strength = count / init, count -= 1 + (init - count) / init, next spray after
	// interval / init * (init - count) seconds (at least 0.2). Each emitter rides a bone of its half (Spine1 up, Spine down).
	namespace
	{
		RE::SpellItem* DfSpell(RE::FormID a_local)
		{
			auto* dh = RE::TESDataHandler::GetSingleton();
			return dh ? dh->LookupForm<RE::SpellItem>(a_local, "Dismembering Framework.esm") : nullptr;
		}
		const char* kBleedBoneUp = "NPC Spine1 [Spn1]";
		const char* kBleedBoneLo = "NPC Spine [Spn0]";
	}

	// [05:50] the lower half's cut face (centre + outward normal) in its Spine0 space: the pool is laid out of the open end
	void Splitter::RememberCut(Active& a_active, const Geo::PlaneParams& a_plane)
	{
		auto v = a_active.upper ? a_active.upper->actor.get() : RE::NiPointer<RE::Actor>{};
		auto cref = a_active.copy.get();
		auto* copy = cref ? cref->As<RE::Actor>() : nullptr;
		auto* v3 = v ? SceneUtil::Body3D(v.get()) : nullptr;
		auto* c3 = copy ? copy->Get3D() : nullptr;
		a_active.poolPlane = a_plane;
		RE::NiPoint3 o, n;
		auto* bl = c3 ? c3->GetObjectByName(kBleedBoneLo) : nullptr;
		if (!v3 || !bl || !Geo::WorldCut(v3, a_plane, o, n)) {
			a_active.poolHasCut = false;
			return;
		}
		const auto inv = bl->world.Invert();
		a_active.poolCutLocal = inv * o;
		a_active.poolOutLocal = inv.rotate * n;  // n points out of the LOWER cut face (the bleeders use the same)
		a_active.poolHasCut = true;
	}

	void Splitter::SetupBleeders(Active& a_active, const Geo::PlaneParams& a_plane)
	{
		auto& cfg = Settings::Get();
		if (!cfg.dfSpray || !DfSpell(0x80C)) {
			if (cfg.dfSpray) {
				logger::info("[Bleed #{}] Dismembering Framework blood-spray spell not found - no DF bleeding", a_active.id);
			}
			return;
		}
		auto v = a_active.upper ? a_active.upper->actor.get() : RE::NiPointer<RE::Actor>{};
		auto cref = a_active.copy.get();
		auto* copy = cref ? cref->As<RE::Actor>() : nullptr;
		auto* v3 = v ? SceneUtil::Body3D(v.get()) : nullptr;
		auto* c3 = copy ? copy->Get3D() : nullptr;
		RE::NiPoint3 o, n;
		if (!v3 || !c3 || !Geo::WorldCut(v3, a_plane, o, n)) {
			logger::info("[Bleed #{}] no cut plane - no DF bleeding", a_active.id);
			return;
		}
		auto* bu = v3->GetObjectByName(kBleedBoneUp);
		auto* bl = c3->GetObjectByName(kBleedBoneLo);
		if (!bu || !bl) {
			logger::info("[Bleed #{}] bones missing - no DF bleeding", a_active.id);
			return;
		}
		// in-plane axes
		RE::NiPoint3 ax = std::abs(n.z) < 0.9f ? RE::NiPoint3(0, 0, 1).Cross(n) : RE::NiPoint3(1, 0, 0).Cross(n);
		ax = ax * (1.0f / std::max(1e-4f, ax.Length()));
		const auto ay = n.Cross(ax);
		const int pts = std::clamp(std::min(cfg.dfSprayPoints, std::max(1, cfg.dfSprayMaxPoints)), 1, 12);   // [v49h26] cap
		const float rr = cfg.dfSprayCutRadius * std::clamp(cfg.dfSprayRing, 0.0f, 0.95f);
		// [04:08 user: the torso bleeds too briefly next to DF's own limb cuts] DF's dflimbrefbasescript.pex: InitBloodCount = 40.0
		// (script default - no limb record overrides it), x DF_Features_BloodSpray_BloodFactor_GV (0x828), interval
		// DF_Features_BloodSpray_BloodInterval_GV (0x829); DF_Features_BloodSpray_Status_GV (0x827) = 0 -> DF sprays nothing.
		// We had init 10: 8 sprays in 3.5 s per emitter, DF's limbs 29 sprays in 13.5 s.
		float factor = 1.0f, interval = cfg.dfSprayInterval;
		if (auto* dh = RE::TESDataHandler::GetSingleton()) {
			if (auto* st = dh->LookupForm<RE::TESGlobal>(0x827, "Dismembering Framework.esm"); st && st->value < 0.5f) {
				logger::info("[Bleed #{}] DF blood spray is switched off in DF's MCM - no DF bleeding", a_active.id);
				return;
			}
			if (auto* g = dh->LookupForm<RE::TESGlobal>(0x828, "Dismembering Framework.esm"); g && g->value > 0.0f) {
				factor = g->value;
			}
			if (auto* g = dh->LookupForm<RE::TESGlobal>(0x829, "Dismembering Framework.esm"); g && g->value > 0.0f) {
				interval = g->value;
			}
		}
		a_active.bleedMult = factor;
		a_active.bleedInterval = interval;
		static std::mt19937 rng{ std::random_device{}() };
		std::uniform_real_distribution<float> U(0.0f, 1.0f);
		const auto now = Clock::now();
		for (int half = 0; half < 2; ++half) {
			auto* bone = half == 0 ? bu : bl;
			const auto out = half == 0 ? n * -1.0f : n;  // out of this half's cut face
			const auto inv = bone->world.Invert();
			const float phase = U(rng) * 6.2831853f;
			for (int k = 0; k < pts; ++k) {
				RE::NiPoint3 p = o, d = out;
				float th = 0.0f, rad = 0.0f;
				if (k > 0) {
					th = phase + 6.2831853f * static_cast<float>(k - 1) / static_cast<float>(std::max(1, pts - 1));
					const auto radial = ax * std::cos(th) + ay * std::sin(th);
					rad = rr * (0.85f + 0.3f * U(rng));
					p = o + radial * rad;
					d = out + radial * 0.35f;
				}
				d = d * (1.0f / std::max(1e-4f, d.Length()));
				Active::Bleeder b;
				b.upper = half == 0;
				b.th = th;
				b.rad = rad;
				b.localPos = inv * p;
				b.localDir = inv.rotate * d;
				b.init = std::max(1.0f, cfg.dfSprayInit * factor);  // DF: InitBloodCount *= BloodMult
				b.count = b.init;
				b.next = now + std::chrono::milliseconds(static_cast<int>(U(rng) * 450.0f));  // staggered: not all at once
				a_active.bleeders.push_back(b);
			}
		}
		logger::info("[Bleed #{}] DF blood spray: {} emitters per cut face, init {:.0f} x DF blood factor {:.2f}, DF interval {:.2f} (same schedule as DF's limbs)",
			a_active.id, pts, cfg.dfSprayInit, factor, interval);
		// [12/05 v43] user 17:46 (order 3): a midsagittal cut opens the superior sagittal sinus - it runs in the falx's upper margin,
		// exactly in the cut. Emitters along it on both head halves (head-bone space = the head section's mesh space, BodyParts3D maps:
		// top of the falx at y -2 / 1 / 4 / 7 -> z 9.3 / 10.6 / 10.2 / 8.8), spraying out of each half's face, DF's own schedule.
		if (a_plane.sagittal && cfg.sagBrainBleed) {
			static constexpr float kSss[4][2] = { { 1.0f, 10.3f }, { 4.0f, 9.9f }, { -2.0f, 9.0f }, { 7.0f, 8.5f } };
			const int nb = std::clamp(std::min(cfg.sagBrainBleedPoints, std::max(0, cfg.brainBleedMaxPoints)), 0, 4);   // [v49h26] cap
			int made = 0;
			for (int half = 0; half < 2; ++half) {
				auto* r3 = half == 0 ? v3 : c3;
				if (!r3 || !r3->GetObjectByName("NPC Head [Head]")) continue;
				const float sgn = half == 0 ? 1.0f : -1.0f;   // victim = right half (x > 0), its face looks to -x
				for (int k = 0; k < nb; ++k) {
					Active::Bleeder b;
					b.upper = half == 0;
					b.bone = "NPC Head [Head]";
					b.localPos = RE::NiPoint3(0.0f, kSss[k][0], kSss[k][1]);
					RE::NiPoint3 d(-sgn, 0.0f, -0.25f);
					b.localDir = d * (1.0f / d.Length());
					b.init = std::max(1.0f, cfg.dfSprayInit * factor * 0.6f);
					b.count = b.init;
					b.next = now + std::chrono::milliseconds(150 + static_cast<int>(U(rng) * 600.0f));
					a_active.bleeders.push_back(b);
					++made;
				}
			}
			logger::info("[Bleed #{}] sagittal: {} emitter(s) along the opened superior sagittal sinus of the head halves", a_active.id, made);
		}
	}

	void Splitter::TickBleeders(Active& a_active)
	{
		if (a_active.bleeders.empty()) {
			return;
		}
		auto& cfg = Settings::Get();
		auto* spray = DfSpell(0x80C);
		auto* trace = DfSpell(0x812);
		auto v = a_active.upper ? a_active.upper->actor.get() : RE::NiPointer<RE::Actor>{};
		auto cref = a_active.copy.get();
		auto* copy = cref ? cref->As<RE::Actor>() : nullptr;
		auto* v3 = v ? SceneUtil::Body3D(v.get()) : nullptr;
		auto* c3 = copy ? copy->Get3D() : nullptr;
		if (!spray || !v || !copy || !v3 || !c3) {
			a_active.bleeders.clear();
			return;
		}
		auto* bu = v3->GetObjectByName(kBleedBoneUp);
		auto* bl = c3->GetObjectByName(kBleedBoneLo);
		static std::mt19937 rng{ std::random_device{}() };
		std::uniform_real_distribution<float> J(-0.18f, 0.18f);
		const auto now = Clock::now();
		// [11/30 18:20 diagnostics] projectiles of the first sprays, 0.35 s later: where are they (flying / gone)
		for (auto it = a_active.probes.begin(); it != a_active.probes.end();) {
			if (now - it->at < std::chrono::milliseconds(350)) {
				++it;
				continue;
			}
			auto pr = it->h.get();
			if (pr) {
				const auto p = pr->GetPosition();
				logger::info("[Bleed #{}] {} spray +0.35s: projectile at ({:.0f},{:.0f},{:.0f}), {:.1f}u from its start, {:.1f}u below it, 3D {}", a_active.id,
					it->upper ? "upper" : "lower", p.x, p.y, p.z, p.GetDistance(it->origin), it->origin.z - p.z, pr->Get3D() ? "yes" : "no");
			} else {
				logger::info("[Bleed #{}] {} spray +0.35s: projectile already gone (hit something at once)", a_active.id, it->upper ? "upper" : "lower");
			}
			it = a_active.probes.erase(it);
		}
		// [11/30 18:20] user 18:07: the upper half did not bleed, the bleeding fell from the air. The upper sprays are now placed on
		// the upper half's CURRENT cut face (its own Spine1/Spine2 - both visible-side bones of the victim), a little out of it
		RE::NiPoint3 upO, upN;
		bool upCut = a_active.poolHasCut && Geo::WorldCut(v3, a_active.poolPlane, upO, upN);
		// [v49h48d] test 12/15 14:01-14:05: every sagittal split skipped its torso sprays ("upper spray skipped: 91-94 u from the
		// half", "lower ... 2995-3112 u") - the midline plane's origin is one point of a plane that runs the whole body length, not a
		// point by Spine2 / the pelvis, so the 45 u test failed and the sprays fell back to their spawn-time bone-local origin. For a
		// sagittal cut the cut-face point is the spine's foot on the current plane (Spine1: the middle of the opened trunk).
		const bool sagCut = a_active.poolHasCut && a_active.poolPlane.sagittal;
		auto onPlane = [](const RE::NiPoint3& a_ref, const RE::NiPoint3& a_o, const RE::NiPoint3& a_n) { return a_ref - a_n * ((a_ref - a_o) * a_n); };
		if (upCut) {
			const auto sp2 = SceneUtil::NodeWorldPos(v3, sagCut ? "NPC Spine1 [Spn1]" : "NPC Spine2 [Spn2]");
			if (sagCut) {
				upO = onPlane(sp2, upO, upN);
			}
			upCut = upO.GetDistance(sp2) < 45.0f;
		}
		RE::NiPoint3 upAx, upAy;
		if (upCut) {
			upAx = std::abs(upN.z) < 0.9f ? RE::NiPoint3(0, 0, 1).Cross(upN) : RE::NiPoint3(1, 0, 0).Cross(upN);
			upAx = upAx * (1.0f / std::max(1e-4f, upAx.Length()));
			upAy = upN.Cross(upAx);
		}
		// [v32m] user 14:31 (phone photo: dark streaks falling from the air beside the halves - "the blood starts in the air, not at
		// the cut"). Logs of every test today: the LOWER first spray left from 77-87 u (battle copies: ~3000 u) away from the lower
		// half's pelvis - its bone-local origin was captured while the copy still stood at its spawn spot / in its first pose. The
		// lower sprays now leave the lower half's CURRENT cut face too (the 11/30 upper fix), and a spray whose cut cannot be found
		// near the half is not fired at all (no blood out of thin air).
		RE::NiPoint3 loO, loN;
		bool loCut = a_active.poolHasCut && Geo::WorldCut(c3, a_active.poolPlane, loO, loN);
		const auto loRef = SceneUtil::NodeWorldPos(c3, sagCut ? "NPC Spine1 [Spn1]" : "NPC Pelvis [Pelv]");
		if (loCut) {
			if (sagCut) {
				loO = onPlane(loRef, loO, loN);
			}
			loCut = loO.GetDistance(loRef) < 45.0f;
		}
		RE::NiPoint3 loAx, loAy;
		if (loCut) {
			loAx = std::abs(loN.z) < 0.9f ? RE::NiPoint3(0, 0, 1).Cross(loN) : RE::NiPoint3(1, 0, 0).Cross(loN);
			loAx = loAx * (1.0f / std::max(1e-4f, loAx.Length()));
			loAy = loN.Cross(loAx);
		}
		const float lift = std::clamp(cfg.dfSprayLift, 0.0f, 15.0f);
		for (auto& b : a_active.bleeders) {
			if (b.count <= 0.0f || now < b.next) {
				continue;
			}
			RE::NiAVObject* bone = b.upper ? bu : bl;
			if (!b.bone.empty()) {   // [v43] an emitter on its own bone (sagittal sinus on the head)
				auto* r3 = b.upper ? v3 : c3;
				bone = r3 ? r3->GetObjectByName(b.bone) : nullptr;
			}
			RE::Actor* shooter = b.upper ? v.get() : copy;
			if (!bone || !shooter) {
				b.count = 0.0f;
				continue;
			}
			const float strength = b.count / b.init;
			const auto boneOrigin = bone->world * b.localPos;
			auto origin = boneOrigin;
			auto dir = bone->world.rotate * b.localDir;
			std::string how = "bone-local";
			if (b.bone.empty() && b.upper && upCut) {
				const auto out = upN * -1.0f;   // n points out of the LOWER cut face
				const auto radial = upAx * std::cos(b.th) + upAy * std::sin(b.th);
				origin = upO + radial * b.rad;
				dir = b.rad > 0.0f ? out + radial * 0.35f : out;
				dir = dir * (1.0f / std::max(1e-4f, dir.Length()));
				how = "upper cut now";
			} else if (b.bone.empty() && !b.upper && loCut) {
				const auto radial = loAx * std::cos(b.th) + loAy * std::sin(b.th);
				origin = loO + radial * b.rad;
				dir = b.rad > 0.0f ? loN + radial * 0.35f : loN;
				dir = dir * (1.0f / std::max(1e-4f, dir.Length()));
				how = "lower cut now";
			}
			// [v32m] never from thin air: the origin must lie by its own half (upper: Spine2, lower: pelvis)
			{
				const auto nearRef = !b.bone.empty() ? boneOrigin : b.upper ? (upCut ? upO : SceneUtil::NodeWorldPos(v3, "NPC Spine2 [Spn2]")) : loRef;
				if (origin.GetDistance(nearRef) > 45.0f) {
					if (a_active.skippedSprays++ < 3) {
						logger::warn("[Bleed #{}] {} spray skipped: its origin ({:.0f},{:.0f},{:.0f}) is {:.0f}u from the half ({})", a_active.id,
							b.upper ? "upper" : "lower", origin.x, origin.y, origin.z, origin.GetDistance(nearRef), how);
					}
					b.next = now + std::chrono::milliseconds(300);
					b.count -= 1.0f;   // still runs out on schedule
					continue;
				}
			}
			{
				const auto d0 = dir * (1.0f / std::max(1e-4f, dir.Length()));
				origin = origin + d0 * lift;   // just out of the cut face, not inside the half
			}
			const int hi = b.upper ? 0 : 1;
			if (!a_active.firstLogged[hi]) {
				a_active.firstLogged[hi] = true;
				const auto ref = b.upper ? (upCut ? upO : SceneUtil::NodeWorldPos(v3, "NPC Spine2 [Spn2]")) : SceneUtil::NodeWorldPos(c3, "NPC Pelvis [Pelv]");
				logger::info("[Bleed #{}] {} first spray from ({:.0f},{:.0f},{:.0f}) via {} (+{:.1f}u out) | bone-local origin ({:.0f},{:.0f},{:.0f}) {:.1f}u away | {} {:.1f}u | dir ({:.2f},{:.2f},{:.2f})",
					a_active.id, b.upper ? "upper" : "lower", origin.x, origin.y, origin.z, how, lift, boneOrigin.x, boneOrigin.y, boneOrigin.z,
					boneOrigin.GetDistance(origin), b.upper ? (upCut ? "upper cut centre now" : "upper Spine2 (no cut found)") : "lower Pelvis", origin.GetDistance(ref),
					dir.x, dir.y, dir.z);
			}
			// [v49h26] blood budget: no spray from a half far from the player, and at most iDfSprayBudget sprays a second for all splits
			// together. A dropped spray still counts down on DF's schedule (the emitter ends at the same time, just with less blood).
			{
				bool drop = false;
				const char* why = "";
				if (cfg.dfSprayMaxDistance > 0.0f) {
					if (auto* pl = RE::PlayerCharacter::GetSingleton(); pl && pl->GetPosition().GetDistance(origin) > cfg.dfSprayMaxDistance) {
						drop = true, why = "far from the player";
					}
				}
				static Clock::time_point s_win{};
				static int s_inWin = 0;
				if (!drop && cfg.dfSprayBudget > 0) {
					if (now - s_win >= std::chrono::seconds(1)) {
						s_win = now;
						s_inWin = 0;
					}
					if (s_inWin >= cfg.dfSprayBudget) {
						drop = true, why = "over the spray budget";
					} else {
						++s_inWin;
					}
				}
				if (drop) {
					if (a_active.budgetDropped++ < 2) {
						logger::info("[Bleed #{}] {} spray dropped ({}; Blood.iDfSprayBudget {} / fDfSprayMaxDistance {:.0f})", a_active.id, b.upper ? "upper" : "lower", why,
							cfg.dfSprayBudget, cfg.dfSprayMaxDistance);
					}
					b.count -= 1.0f + (b.init - b.count) / (b.init / std::max(0.01f, a_active.bleedMult));
					const float wait = std::max(0.2f, a_active.bleedInterval / b.init * (b.init - b.count));
					b.next = now + std::chrono::milliseconds(static_cast<int>(wait * 1000.0f));
					continue;
				}
			}
			dir = dir + RE::NiPoint3(J(rng), J(rng), J(rng));
			dir = dir * (1.0f / std::max(1e-4f, dir.Length()));
			RE::Projectile::ProjectileRot rot{ -std::asin(std::clamp(dir.z, -1.0f, 1.0f)), std::atan2(dir.x, dir.y) };
			for (auto* sp : { spray, trace }) {
				if (!sp || (sp == trace && !cfg.dfSprayTrace)) {   // [v49h26] the trace projectile only on request
					continue;
				}
				RE::Projectile::LaunchData ld(shooter, origin, rot, sp);
				ld.power = std::max(0.05f, strength);
				ld.noDamageOutsideCombat = true;
				RE::ProjectileHandle h;
				RE::Projectile::Launch(&h, ld);
				++a_active.sprays;
				if (sp == spray && a_active.probed[hi] < 3) {
					++a_active.probed[hi];
					a_active.probes.push_back({ h, origin, now, b.upper });
				}
			}
			// DF OnUpdate: BloodCount -= 1 + (Init - BloodCount) / (Init / BloodMult); wait = max(0.2, Interval / Init * (Init - BloodCount))
			b.count -= 1.0f + (b.init - b.count) / (b.init / std::max(0.01f, a_active.bleedMult));
			const float wait = std::max(0.2f, a_active.bleedInterval / b.init * (b.init - b.count));
			b.next = now + std::chrono::milliseconds(static_cast<int>(wait * 1000.0f));
		}
		std::erase_if(a_active.bleeders, [](const Active::Bleeder& x) { return x.count <= 0.0f; });
		if (a_active.bleeders.empty()) {
			logger::info("[Bleed #{}] DF blood spray done: {} projectiles ({} spray(s) dropped by the blood budget)", a_active.id, a_active.sprays, a_active.budgetDropped);
		}
	}

	// [23:18] the upper half (the real dead actor) gets Enhanced Blood Textures' death pool; the lower half is our copy and
	// gets none (user photos 23:18). The same pool, made the same way EBT's zbloodnpc.BloodPoolAni makes it: one of its four
	// animated pool impact sets every 0.1 s, then one still pool on top.
	// [02:47 user: still no pool] v1 played the impact from the copy's own Spine/Pelvis node: those nodes sit INSIDE the
	// copy's ragdoll bodies, and EBT's pool sets map skin/armor materials to the pool too (dD - Enhanced Blood Main.esp
	// PNAM: MaterialSkin 00012F3F, ArmorLight 000388FC ... -> BloodSprayPool0N) - a pick that meets the half's own body ends
	// there, not on the floor. EBT itself only plays it at OnDying, before the body lies on the floor.
	// v2: our own ray finds the floor under the half (actor bodies are passed through), a pick node of our own is put on the
	// copy 4 units above that floor and the impact is picked from there: nothing but the floor is in reach.
	// Every run logs what the ray met and which decals the game really made (BGSDecalManager), so a test gives proof.
	void Splitter::TickLowerPool(Active& a_active)
	{
		CheckLowerPool(a_active);
		if (a_active.poolLeft <= 0 || Clock::now() < a_active.poolNext) {
			return;
		}
		static constexpr RE::FormID kAni[4] = { 0x05131A, 0x05131B, 0x05131C, 0x051319 };  // BloodSprayPoolSet01..04_ANI
		static constexpr RE::FormID kStill[4] = { 0x01CC6C, 0x01CC6D, 0x01CC6E, 0x01CC6F };  // BloodSprayPoolSet01..04
		auto& cfg = Settings::Get();
		auto* dh = RE::TESDataHandler::GetSingleton();
		auto cref = a_active.copy.get();
		auto* copy = cref ? cref->As<RE::Actor>() : nullptr;
		auto* mgr = RE::BGSImpactManager::GetSingleton();
		auto* root = copy ? copy->Get3D() : nullptr;
		auto* rootNode = root ? root->AsNode() : nullptr;
		if (!dh || !copy || !rootNode || !mgr) {
			a_active.poolLeft = 0;
			return;
		}
		const int nPts = std::clamp(cfg.lowerPoolPoints, 1, 6);
		const bool last = a_active.poolLeft <= nPts;  // one still pool per spot at the end
		auto* set = dh->LookupForm<RE::BGSImpactDataSet>(last ? kStill[a_active.poolSet] : kAni[a_active.poolSet], "dD - Enhanced Blood Main.esp");
		if (!set && !(cfg.dbfPool && DBFLink::Available())) {   // [v49h28] with DBF the EBT sets are not needed
			logger::info("[Pool #{}] Enhanced Blood Textures pool sets not found - no pool under the lower half", a_active.id);
			a_active.poolLeft = 0;
			return;
		}
		static const char* kNodes[2] = { "NPC Spine [Spn0]", "NPC Pelvis [Pelv]" };
		if (a_active.poolStep == 0 && a_active.poolWait == 0) {
			// the floor under the open end and under the pelvis, found once (the half lies still by now: 1.5 s)
			std::string why[2];
			bool got[2] = { false, false };
			for (int k = 0; k < 2; ++k) {
				const auto from = SceneUtil::NodeWorldPos(root, kNodes[k]) + RE::NiPoint3{ 0.0f, 0.0f, 40.0f };
				got[k] = SceneUtil::FloorBelow(copy->GetParentCell(), from, 300.0f, a_active.poolFloor[k], &why[k]);
			}
			if (got[0] != got[1]) {
				a_active.poolFloor[got[0] ? 1 : 0] = a_active.poolFloor[got[0] ? 0 : 1];
			}
			a_active.poolGround = got[0] || got[1];
			a_active.poolBefore.clear();
			for (auto* e : SceneUtil::WorldDecals()) {
				a_active.poolBefore.push_back(e);
			}
			const auto counters = SceneUtil::DecalCounters(&a_active.poolMgrBefore);
			logger::info("[Pool #{}] floor under the lower half: {} | ray from 40u above Spine0: {} | from above Pelvis: {} | decals before: {}", a_active.id,
				a_active.poolGround ? std::format("({:.0f},{:.0f},{:.0f}) / ({:.0f},{:.0f},{:.0f})", a_active.poolFloor[0].x, a_active.poolFloor[0].y,
										  a_active.poolFloor[0].z, a_active.poolFloor[1].x, a_active.poolFloor[1].y, a_active.poolFloor[1].z) :
										  std::string("NOT FOUND - old way (from the bones)"),
				why[0], why[1], counters);
		}
		RE::NiPoint3 down{ 0.0f, 0.0f, -1.0f };
		bool ok = false;
		std::string via;
		// [05:05 test with the decal scan fixed: 27 new world decals (DF spray), 0 with an EBT pool texture -> v2 (own pick node
		// on the copy) made no pool either] v3: the impact is played from its own reference - Skyrim.esm FXEmptyActivator
		// (000B79FF, effects\fxemptyobject.nif: 3D, no collision, nothing drawn; the object vanilla scripts place to play effects
		// at a point), put 4 units above the floor found under the half. No actor, no skeleton, nothing but the floor below it.
		RE::TESObjectREFR* marker = nullptr;
		if (a_active.poolGround) {
			if (a_active.poolPoints.empty()) {
				// [05:50] spots on the floor out of the open end: cut centre -> its outward normal flattened onto the floor
				RE::NiPoint3 c = (a_active.poolFloor[0] + a_active.poolFloor[1]) * 0.5f;
				RE::NiPoint3 out2{ a_active.poolFloor[0].x - a_active.poolFloor[1].x, a_active.poolFloor[0].y - a_active.poolFloor[1].y, 0.0f };
				std::string src = "pelvis->spine0";
				// [06:00 test: the Spine0-local cut taken at the split put the cut end 134u under the floor (the copy's bones were not
				// posed yet then)] the cut plane is measured on the copy's own skinned mesh NOW, and only trusted near its pelvis
				RE::NiPoint3 co, cn;
				const auto pelvis = SceneUtil::NodeWorldPos(root, kNodes[1]);
				if (a_active.poolHasCut && Geo::WorldCut(root, a_active.poolPlane, co, cn) && co.GetDistance(pelvis) < 45.0f) {
					c = co;
					if (std::sqrt(cn.x * cn.x + cn.y * cn.y) > 0.25f) {
						// out of the open end = away from the pelvis (the plane's own sign is not trusted on the copy)
						const float side = cn.x * (co.x - pelvis.x) + cn.y * (co.y - pelvis.y);
						if (side < 0.0f) {
							cn = cn * -1.0f;
						}
						out2 = { cn.x, cn.y, 0.0f };
						src = std::format("cut normal ({:.2f},{:.2f},{:.2f})", cn.x, cn.y, cn.z);
					} else {
						src = std::format("pelvis->spine0 (cut normal ({:.2f},{:.2f},{:.2f}) nearly vertical)", cn.x, cn.y, cn.z);
					}
				} else {
					src = std::format("pelvis->spine0 (cut plane on the copy {} {:.0f}u from its pelvis)", a_active.poolHasCut ? "found" : "unknown",
						a_active.poolHasCut ? co.GetDistance(pelvis) : -1.0f);
				}
				const float l2 = std::sqrt(out2.x * out2.x + out2.y * out2.y);
				out2 = l2 > 1e-3f ? out2 * (1.0f / l2) : RE::NiPoint3{ 1.0f, 0.0f, 0.0f };
				RE::NiPoint3 fc;
				if (!SceneUtil::FloorBelow(copy->GetParentCell(), c + RE::NiPoint3{ 0.0f, 0.0f, 40.0f }, 300.0f, fc, nullptr)) {
					fc = { c.x, c.y, std::max(a_active.poolFloor[0].z, a_active.poolFloor[1].z) };
				}
				std::string pts;
				for (int i = 0; i < nPts; ++i) {
					RE::NiPoint3 p = fc + out2 * (cfg.lowerPoolOutward + cfg.lowerPoolSpread * static_cast<float>(i));
					RE::NiPoint3 f;
					if (SceneUtil::FloorBelow(copy->GetParentCell(), p + RE::NiPoint3{ 0.0f, 0.0f, 40.0f }, 120.0f, f, nullptr) && std::abs(f.z - fc.z) < 30.0f) {
						p.z = f.z;
					} else {
						p.z = fc.z;
					}
					a_active.poolPoints.push_back(p);
					pts += std::format(" ({:.0f},{:.0f},{:.0f})", p.x, p.y, p.z);
				}
				logger::info("[Pool #{}] cut end at ({:.0f},{:.0f},{:.0f}), floor ({:.0f},{:.0f},{:.0f}), outward ({:.2f},{:.2f}) from {} -> {} spots:{}", a_active.id, c.x, c.y,
					c.z, fc.x, fc.y, fc.z, out2.x, out2.y, src, nPts, pts);
				a_active.poolOut = out2;
			}
			// [v49h28] Dynamic Bloodpool Framework pool from the first spot, spreading outward (DBFLink.h); the EBT impacts only without it
			if (!a_active.poolDbfTried && !a_active.poolPoints.empty()) {
				a_active.poolDbfTried = true;
				const int n = DBFLink::Spawn("Pool", a_active.id, a_active.poolPoints, a_active.poolOut, a_active.restored ? cfg.restorePoolGrow : -1.0f);   // [v49h38]
				// [v49h29] frame-time window from the pool on (the upper half's pool starts 0.12 s later, inside it)
				FrameProbe::Begin(std::format("pool #{} ({})", a_active.id, n > 0 ? (cfg.dbfAlsoEbt ? "DBF + EBT" : "DBF") : n < 0 ? "none: too far" : "EBT impacts"));
				if (n != 0 && !cfg.dbfAlsoEbt) {
					a_active.poolLeft = 0;
					return;
				}
			}
			if (!set) {
				logger::info("[Pool #{}] DBF made no pool and the Enhanced Blood Textures pool sets are not there - no pool under the lower half", a_active.id);
				a_active.poolLeft = 0;
				return;
			}
			if (a_active.poolMarkers.size() < a_active.poolPoints.size()) {
				if (auto* fx = RE::TESForm::LookupByID<RE::TESBoundObject>(0x000B79FF)) {
					while (a_active.poolMarkers.size() < a_active.poolPoints.size()) {
						auto placed = copy->PlaceObjectAtMe(fx, false);
						if (!placed) {
							break;
						}
						auto target = a_active.poolPoints[a_active.poolMarkers.size()];
						target.z += std::max(1.0f, cfg.lowerPoolPickLift);
						placed->SetPosition(target);
						TrackMarker(placed.get());   // [v46e]
						a_active.poolMarkers.push_back(placed->GetHandle());
					}
				}
			}
			bool ready = !a_active.poolMarkers.empty();
			for (auto& h : a_active.poolMarkers) {
				auto m = h.get();
				ready = ready && m && m->Get3D();
			}
			if (!ready && a_active.poolWait < 30 && !a_active.poolMarkers.empty()) {
				++a_active.poolWait;  // their 3D loads a frame or two later
				return;
			}
			if (!a_active.poolMarkers.empty()) {
				// the stills go one per spot at the end, the animated ones round-robin over the spots
				const std::size_t idx = static_cast<std::size_t>(last ? (nPts - a_active.poolLeft) : a_active.poolStep) % a_active.poolMarkers.size();
				if (auto m = a_active.poolMarkers[idx].get()) {
					marker = m.get();
				}
			}
		}
		if (!set) {   // [v49h28] no floor found (DBF needs one) and no EBT sets
			logger::info("[Pool #{}] no floor under the lower half for DBF and no Enhanced Blood Textures pool sets - no pool", a_active.id);
			a_active.poolLeft = 0;
			return;
		}
		if (marker && marker->Get3D()) {
			static const RE::BSFixedString kNone{ "" };
			ok = mgr->PlayImpactEffect(marker, set, kNone, down, std::max(1.0f, cfg.lowerPoolPickLift) + 40.0f, false, false);
			const auto mp = marker->GetPosition();
			via = std::format("FXEmptyActivator at ({:.0f},{:.0f},{:.0f}) after {} ticks ({} spots)", mp.x, mp.y, mp.z, a_active.poolWait, a_active.poolMarkers.size());
		} else if (a_active.poolGround) {
			static const RE::BSFixedString kPick{ "BSF_PoolPick" };
			auto* pickObj = rootNode->GetObjectByName(kPick);
			auto* pick = pickObj ? pickObj->AsNode() : nullptr;
			if (!pick) {
				auto n = RE::NiPointer<RE::NiNode>(RE::NiNode::Create(0));
				n->name = kPick;
				rootNode->AttachChild(n.get(), true);
				pick = n.get();
			}
			const auto& f0 = a_active.poolFloor[a_active.poolStep % 2];
			const auto& f1 = a_active.poolFloor[(a_active.poolStep + 1) % 2];
			const float t = 0.25f + 0.1f * static_cast<float>((a_active.poolStep / 2) % 3);
			RE::NiPoint3 target = f0 + (f1 - f0) * t;
			target.z = std::max(f0.z, f1.z) + std::max(1.0f, cfg.lowerPoolPickLift);
			const auto& w = rootNode->world;
			const auto invRot = w.rotate.Transpose();
			pick->local.rotate = invRot;
			pick->local.translate = (invRot * (target - w.translate)) * (1.0f / std::max(1e-4f, w.scale));
			pick->local.scale = 1.0f;
			RE::NiUpdateData ud{};
			pick->Update(ud);
			ok = mgr->PlayImpactEffect(copy, set, kPick, down, std::max(1.0f, cfg.lowerPoolPickLift) + 40.0f, false, false);
			via = std::format("pick node at ({:.0f},{:.0f},{:.0f}) (no FXEmptyActivator 3D)", pick->world.translate.x, pick->world.translate.y, pick->world.translate.z);
		} else {
			const RE::BSFixedString bone{ kNodes[a_active.poolStep % 2] };
			ok = mgr->PlayImpactEffect(copy, set, bone, down, 512.0f, false, false);
			via = std::string("bone ") + kNodes[a_active.poolStep % 2];
		}
		a_active.poolOk += ok ? 1 : 0;
		if (a_active.poolStep == 0) {
			SceneUtil::DecalSpyWindow(9000, 160, a_active.id);  // [05:36] every EBT decal the game builds from now on: where it lands
			logger::info("[Pool #{}] first impact (EBT set {}{}) from {} -> PlayImpactEffect {}", a_active.id, a_active.poolSet + 1, last ? " still" : " ani", via, ok);
		}
		++a_active.poolStep;
		if (--a_active.poolLeft == 0) {
			a_active.poolCheckPending = true;
			a_active.poolCheckAt = Clock::now() + std::chrono::milliseconds(700);  // decals are built a few frames later
		}
		a_active.poolNext = Clock::now() + std::chrono::milliseconds(static_cast<int>(std::clamp(cfg.lowerPoolInterval, 0.02f, 0.5f) * 1000.0f));
	}

	// [12/03 v33n] the last frame of the blink at the cut (video 14:43, 3 of 4 belly steps looked at: one frame of the 30 fps video
	// still showed the rebuilt skin). Our tick is a task queued every 16 ms; GovernBelly's UpdateModelWeight(actor, false) makes
	// RaceMenu queue ITS task on the same queue, which SKSE runs until it is empty - so the rebuild happens later in the SAME frame,
	// after our tick, and was drawn until the next tick. A task of our own queued right after it runs right behind RaceMenu's
	// (and, a_depth - 1 more times, behind whatever that one queues) and puts our cut back before the frame is drawn.
	void Splitter::HoldCutsSoon(std::uint32_t a_id, int a_depth)
	{
		if (a_depth <= 0 || !Settings::Get().watchSwapEveryTick) {
			return;
		}
		SKSE::GetTaskInterface()->AddTask([this, a_id, a_depth]() {
			for (auto& a : _active) {
				if (a.id != a_id) {
					continue;
				}
				if (a.lower) {
					Geo::HoldSwaps(*a.lower);
				}
				if (a.upper) {
					Geo::HoldSwaps(*a.upper);
				}
				break;
			}
			HoldCutsSoon(a_id, a_depth - 1);
		});
	}

	// [12/03 v33q] see Settings.h layLower. Every fLayInterval s from fLayFirst s after the split: where does the lower half's opening
	// point (OrganChains::OpeningDir - the bowel rope's own "opening UP" direction)? fLayAngle or more from straight up = it lies,
	// done. Still falling (the angle grew 5 deg or more since the last look) = left alone. Otherwise its cut end (spine body) is
	// pushed over and both top bodies get a spin about the horizontal axis that carries the opening that way - through the game's
	// rigid-body setters (SceneUtil::PushBodies, wakes a resting body). Direction: the killing blow (the half goes down the way it
	// was hit); with no blow known, or when two tips along the blow did not do it (it would have to fold over its own legs), away
	// from its feet. Strength: fLaySpeed / fLaySpin, x fLayGrow per further tip, capped - a slump, not a launch. Every look is
	// logged with the blow's source and the cut impulse, so the tests with melee / bow / crossbow / magic / creature kills show
	// which kills lay the half by themselves and which need the tip.
	void Splitter::TickLayLower(Active& a_active)
	{
		if (a_active.pdaHeld) {
			return;   // [v49h25] PDA moves the lower half (resurrect, SexLab) - no lay-down push
		}
		const auto& cfg = Settings::Get();
		if (a_active.layDone || !cfg.layLower || Clock::now() < a_active.layNext) {
			return;
		}
		a_active.layNext = Clock::now() + std::chrono::milliseconds(static_cast<long long>(std::clamp(cfg.layInterval, 0.2f, 5.0f) * 1000.0f));
		const float age = std::chrono::duration<float>(Clock::now() - a_active.t0).count();
		auto cref = a_active.copy.get();
		auto* copy = cref ? cref->As<RE::Actor>() : nullptr;
		auto* root = copy ? copy->Get3D() : nullptr;
		auto* pel = root ? root->GetObjectByName(RE::BSFixedString{ "NPC Pelvis [Pelv]" }) : nullptr;
		RE::NiPoint3 opening{};
		if (!pel || !OrganChains::Get().OpeningDir(copy->GetFormID(), opening)) {
			if (age > 6.0f) {
				logger::info("[Lay #{}] +{:.1f}s: no lower half with a measured opening (no bowel rope on it) - not watched", a_active.id, age);
				a_active.layDone = true;
			}
			return;
		}
		++a_active.layLooks;
		const float angle = std::acos(std::clamp(opening.z, -1.0f, 1.0f)) * 57.2958f;   // 0 = the cut looks straight up
		const float lies = std::clamp(cfg.layAngle, 30.0f, 89.0f);
		const float before = a_active.layLastAngle;
		a_active.layLastAngle = angle;
		if (a_active.layLooks == 1) {
			logger::info("[Lay #{}] +{:.1f}s first look: opening {:.0f} deg from straight up ({}) | blow {} ({:+.2f},{:+.2f}), cut impulse on the lower half {:.0f} u/s", a_active.id,
				age, angle, angle >= lies ? "lies - the kill laid it down by itself" : "stands", a_active.laySource, a_active.layBlow.x, a_active.layBlow.y, a_active.layKick);
		}
		if (angle >= lies) {
			// it lies: looked at for 4 more seconds (does it stay down?), then reported once
			if (!a_active.layReported && age >= cfg.layFirst + 4.0f) {
				a_active.layReported = true;
				a_active.layDone = true;
				logger::info("[Lay #{}] +{:.1f}s: lies and stayed down - opening {:.0f} deg from straight up, {} tip(s) needed (blow {}, cut impulse {:.0f} u/s)", a_active.id, age,
					angle, a_active.layPushes, a_active.laySource, a_active.layKick);
			}
			return;
		}
		// game 20:52 (melee test): the copy's visible bodies were still keyframed for 3 s after the split ("[Apart] keyframed ...
		// lower 8") - tips 1-3 changed nothing (29 deg, +0 each time) and only pushed the strength up; the first one that could
		// act was the strongest (220 u/s). A keyframed half cannot be pushed: it is waited for, and nothing is counted.
		{
			RE::NiPoint3 centre{};
			int keyframed = 0;
			SceneUtil::VisibleCenter(a_active.copyRagdoll, root, centre, &keyframed);
			if (keyframed > 0) {
				if (a_active.layLooks <= 2 || a_active.layLooks % 10 == 0) {
					logger::info("[Lay #{}] +{:.1f}s: stands (opening {:.0f} deg), but {} of its visible bodies are still keyframed - waiting until the game lets it fall", a_active.id,
						age, angle, keyframed);
				}
				a_active.layLastAngle = -1.0f;   // the first look after it turns dynamic only measures
				return;
			}
		}
		if (before < 0.0f || angle - before >= 5.0f) {
			return;   // first look (nothing to compare with yet), or on its way down already
		}
		if (a_active.layPushes >= std::clamp(cfg.layMaxPushes, 0, 12)) {
			a_active.layDone = true;
			logger::info("[Lay #{}] +{:.1f}s: still stands (opening {:.0f} deg from straight up) after {} tip(s) - left as it is", a_active.id, age, angle, a_active.layPushes);
			return;
		}
		auto at = [&](const char* a_n) {
			auto* o = root->GetObjectByName(RE::BSFixedString{ a_n });
			return o ? o->world.translate : pel->world.translate;
		};
		const RE::NiPoint3 pp = pel->world.translate;
		RE::NiPoint3 toFeet = (at("NPC L Foot [Lft ]") + at("NPC R Foot [Rft ]")) * 0.5f - pp;
		toFeet.z = 0.0f;
		const bool feet = toFeet.Length() > 15.0f;
		const RE::NiPoint3 lean{ opening.x, opening.y, 0.0f };
		RE::NiPoint3 dir{ 1.0f, 0.0f, 0.0f };
		const char* why = "no blow, no feet direction, no lean: +x";
		if (a_active.layBlow.Length() > 0.5f && a_active.layPushes < 2) {
			dir = a_active.layBlow;
			why = "along the blow";
		} else if (lean.Length() > 0.08f) {
			dir = lean * (1.0f / lean.Length());
			why = a_active.layBlow.Length() > 0.5f ? "the way it already leans (two tips along the blow were not enough)" : "the way it already leans (no blow direction)";
		} else if (feet) {
			dir = toFeet * (-1.0f / toFeet.Length());
			why = "away from the feet";
		} else if (a_active.layBlow.Length() > 0.5f) {
			dir = a_active.layBlow;
			why = "along the blow";
		}
		RE::NiPoint3 axis = opening.Cross(dir);   // turning about this takes the opening towards dir
		if (axis.Length() < 0.05f) {
			axis = RE::NiPoint3{ 0.0f, 0.0f, 1.0f }.Cross(dir);
		}
		axis.z = 0.0f;                             // a horizontal axis: the half rolls over, it does not twist
		axis = axis * (1.0f / std::max(0.05f, axis.Length()));
		const float grow = std::pow(std::clamp(cfg.layGrow, 1.0f, 2.0f), static_cast<float>(a_active.layPushes));
		const float cap = std::clamp(cfg.layMaxSpeed, 0.0f, 400.0f);
		const float spin = std::min(std::clamp(cfg.laySpin, 0.0f, 6.5f) * grow, 6.5f);
		// [12/03 v33u] game 21:05-21:12 (guard sword 211 u/s, spell 156, wolf 211 on the lower half): it stood at 14-31 deg after
		// every kill and five tips of its spine + pelvis bodies alone (up to 220 u/s, 6.5 rad/s) moved it to 28-32 deg at most - the
		// legs, lying spread on the floor, held the pelvis up through the hip joints. User 21:21: turn the WHOLE half. Every body
		// of the half (pelvis, spine stub, thighs, calves, feet) gets the velocity of one rigid turn about a horizontal axis on
		// the floor under the pelvis: v = w x (r - pivot), plus the same spin - the legs go over with the pelvis instead of
		// holding it. Where the legs are is logged with every tip (along the fall direction / sideways / height, from the pelvis).
		static const char* kHalf[] = { "NPC Pelvis [Pelv]", "NPC Spine [Spn0]", "NPC L Thigh [LThg]", "NPC R Thigh [RThg]", "NPC L Calf [LClf]", "NPC R Calf [RClf]",
			"NPC L Foot [Lft ]", "NPC R Foot [Rft ]" };
		float lowest = pp.z;
		for (const char* b : kHalf) {
			lowest = std::min(lowest, at(b).z);
		}
		const RE::NiPoint3 pivot{ pp.x, pp.y, lowest };
		const RE::NiPoint3 w = axis * spin;
		const RE::NiPoint3 side{ -dir.y, dir.x, 0.0f };
		int bodies = 0;
		float fastest = 0.0f;
		std::string legs;
		for (const char* b : kHalf) {
			const RE::NiPoint3 r = at(b) - pivot;
			RE::NiPoint3 dv = w.Cross(r);
			const float sp = dv.Length();
			if (sp > cap && sp > 1e-3f) {
				dv = dv * (cap / sp);
			}
			fastest = std::max(fastest, std::min(sp, cap));
			const std::vector<std::string> one{ b };
			bodies += SceneUtil::PushBodies(root, one, dv, w);
			if (b != kHalf[0]) {
				const RE::NiPoint3 rel = at(b) - pp;
				std::string nm = b;
				const auto lb = nm.find('[');
				legs += std::format(" {}({:+.0f},{:+.0f},{:+.0f})", lb != std::string::npos ? nm.substr(lb + 1, nm.size() - lb - 2) : nm, rel.x * dir.x + rel.y * dir.y,
					rel.x * side.x + rel.y * side.y, rel.z);
			}
		}
		++a_active.layPushes;
		logger::info("[Lay #{}] +{:.1f}s: stands (opening {:.0f} deg from straight up, {:+.0f} since the last look) -> turn {} {} ({:+.2f},{:+.2f}): whole half {:.1f} rad/s about the floor under the pelvis, {} bodies, fastest {:.0f} u/s | from the pelvis (along the fall, sideways, up):{}",
			a_active.id, age, angle, angle - before, a_active.layPushes, why, dir.x, dir.y, spin, bodies, fastest, legs);
	}

	// [12/03 v33m] user 13:19: "then paint a white fluid texture on the floor, the way the blood texture is painted". Each fluid site of
	// the lower half (the uterus' spout on the cut rim, the anus) pours its fixed share once (Inflation::PlayV31b, fluidBudgetPerActor);
	// fFluidFloorFirst seconds after its run started the floor under it gets iFluidFloorDecals white pool decals, fFluidFloorGap apart
	// (small, small, ... the last one large) - they stay when FluidSuite's particles have run out. Played exactly like the blood pool
	// above: a Skyrim.esm FXEmptyActivator 4 u over the floor our own ray found, BGSImpactManager::PlayImpactEffect straight down,
	// with this plugin's own impact sets (BodySplitFramework.esp xx810 / xx811, texture textures\BodySplitFramework\Fluid).
	// Inflation.bFluidFloorDecal 0 (or the tester's switch) = no decal: the 'without' version of the user's comparison.
	void Splitter::TickFluidFloor(Active& a_active)
	{
		TickFluidFloorOn(a_active.id, a_active.copy, a_active.t0, a_active.fluidFloor);
	}

	// [12/06 v45a] the same pool for any body (a split's lower half, a stabbed corpse): its id (log), the body, when it started, its two sites
	void Splitter::TickFluidFloorOn(std::uint32_t a_id, const RE::ObjectRefHandle& a_copyH, Clock::time_point a_t0, Active::FluidFloor* a_ff)
	{
		static constexpr RE::FormID kSet[2] = { 0x810, 0x811 };   // BSF_FluidPoolSetSmall / BSF_FluidPoolSetLarge
		static constexpr int kSite[2] = { 3, 1 };
		static constexpr const char* kName[2] = { "uterus", "anus" };
		auto& F0 = a_ff[0];
		auto& F1 = a_ff[1];
		// [12/03 v33o] 1.5 s after a site's last decal: every decal of this plugin's texture sets that is alive - how many, on which
		// floor mesh (the node the engine hung it on), how tilted - and how many other (blood) decals share the engine's decal list
		for (int k = 0; k < 2; ++k) {
			auto& F = a_ff[k];
			if (!F.census || Clock::now() < F.censusAt) {
				continue;
			}
			F.census = false;
			std::map<std::string, int> meshes;
			std::map<RE::FormID, int> byTex;
			int ours = 0, others = 0;
			float tiltMax = 0.0f;
			std::string sample;
			for (auto* e : SceneUtil::WorldDecals()) {
				RE::NiPoint3 at;
				RE::FormID tex = 0;
				float wdt = 0.0f;
				bool onActor = false;
				if (!SceneUtil::DecalInfo(e, at, tex, wdt, onActor)) {
					continue;
				}
				auto* tf = RE::TESForm::LookupByID(tex);
				if (!tf || !tf->GetFile(0) || tf->GetFile(0)->GetFilename() != "BodySplitFramework.esp") {
					++others;
					continue;
				}
				++ours;
				++byTex[tex & 0xFFF];
				const auto detail = SceneUtil::DecalDetail(e);
				const auto np = detail.find("node: ");
				std::string node = np != std::string::npos ? detail.substr(np + 6) : std::string("?");
				if (const auto lt = node.find(" < "); lt != std::string::npos) {   // 'Decal Node < mesh < ...' -> the mesh
					node = node.substr(lt + 3);
					if (const auto lt2 = node.find(" < "); lt2 != std::string::npos) {
						node = node.substr(0, lt2);
					}
				}
				++meshes[node];
				float dx = 0, dy = 0, dz = -1;
				if (sscanf_s(detail.c_str(), "dir (%f,%f,%f)", &dx, &dy, &dz) == 3) {
					tiltMax = std::max(tiltMax, std::acos(std::clamp(std::abs(dz), 0.0f, 1.0f)) * 57.2958f);
				}
				if (ours <= 2) {
					sample += " | " + SceneUtil::DescribeDecal(e, nullptr) + " " + detail;
				}
			}
			std::string ms, ts;
			for (auto& [m, c] : meshes) {
				ms += std::format(" '{}' x{}", m, c);
			}
			for (auto& [t, c] : byTex) {
				ts += std::format(" xx{:03X} x{}", t, c);
			}
			logger::info("[FluidFloor #{}] census after {}: {} white decal(s) alive ({}) on {} floor mesh(es):{} | steepest projection {:.0f} deg | {} other decal(s) (blood etc.), decal manager {}{}",
				a_id, kName[k], ours, ts, meshes.size(), ms, tiltMax, others, SceneUtil::DecalCounters(), sample);
		}
		if (F0.done && F1.done) {
			return;
		}
		const auto& cfg = Settings::Get();
		auto cref = a_copyH.get();
		auto* copy = cref ? cref->As<RE::Actor>() : nullptr;
		auto* root = copy ? copy->Get3D() : nullptr;
		auto* mgr = RE::BGSImpactManager::GetSingleton();
		auto* dh = RE::TESDataHandler::GetSingleton();
		if (!copy || !root || !mgr || !dh) {
			return;
		}
		const auto finish = [](Active::FluidFloor& a_f) {
			for (auto& h : a_f.markers) {
				if (auto m = h.get()) {
					m->Disable();
					m->SetDelete(true);
				}
			}
			a_f.markers.clear();
			a_f.done = true;
		};
		const float lift = std::max(1.0f, cfg.lowerPoolPickLift);
		for (int k = 0; k < 2; ++k) {
			auto& F = a_ff[k];
			if (F.done) {
				continue;
			}
			float ago = 0.0f;
			int particles = 0;
			if (!Inflation::FluidRunAt(copy->GetFormID(), kSite[k], ago, particles)) {
				continue;
			}
			// [v43t] a run that started before this split did (an earlier reference with the same recycled FormID) is not this half's
			{
				const float alive = std::chrono::duration<float>(Clock::now() - a_t0).count();
				if (ago > alive + 5.0f) {
					logger::info("[FluidFloor #{}] {}: run +{:.1f}s is older than this split (+{:.1f}s) - an earlier copy's, no decal", a_id, kName[k], ago, alive);
					finish(F);
					continue;
				}
			}
			// [12/03 v33o] user 15:44 / 16:05: the texture has to lie on bumpy and sloped ground too. One engine decal sits on ONE
			// floor mesh and is projected along one direction (v33n log: 'Decal Node < SERuinsRmFloor01', cut straight at the mesh
			// seam). bFluidFloorBlobs: the pool is built from iFluidFloorBlobs small soft blobs (BodySplitFramework.esp xx816 / xx817,
			// 22-28 u) - each has its own floor ray, lies on whatever mesh is under IT and is projected along THAT spot's normal;
			// [+] on a slope the later blobs are placed further downhill (fFluidFloorDownhill), the way a liquid runs.
			if (!F.placed) {
				F.blobs = cfg.fluidFloorBlobs;
			}
			const int n = F.blobs ? std::clamp(cfg.fluidFloorBlobCount, 3, 24) : std::clamp(cfg.fluidFloorDecals, 1, 6);
			// [v33n] without particles there is no pour to wait for: the pool starts at once and grows faster
			const float first = particles > 0 ? std::max(0.0f, cfg.fluidFloorFirst) : std::min(0.6f, std::max(0.0f, cfg.fluidFloorFirst));
			const float gap = F.blobs ? std::clamp(cfg.fluidFloorBlobGap, 0.03f, 2.0f) :
			                  particles > 0 ? std::max(0.1f, cfg.fluidFloorGap) : std::min(1.5f, std::max(0.1f, cfg.fluidFloorGap));
			if (ago < first + gap * static_cast<float>(F.step)) {
				continue;
			}
			if (!cfg.fluidFloorDecal) {
				if (F.step == 0) {
					logger::info("[FluidFloor #{}] {}: no white floor decal (Inflation.bFluidFloorDecal 0) - {} particles poured", a_id, kName[k], particles);
				}
				finish(F);
				continue;
			}
			if (!F.placed) {
				// where this site's fluid comes down: its outlet now, the floor under it, a little out of the opening
				RE::NiPoint3 p{}, out{};
				bool have = false;
				if (k == 0) {
					const RE::BSFixedString nm{ std::format("BSF_USpout{:08X}", copy->GetFormID()).c_str() };
					if (auto* sp = root->GetObjectByName(nm)) {
						p = sp->world.translate;
						out = sp->world.rotate * RE::NiPoint3{ 0.0f, 1.0f, 0.0f };
						have = true;
					} else if (cfg.flatHalves) {
						// [v44b] flat halves: no opened uterus - the copy's vaginal opening (3BA VaginaB1, else between the labia bones)
						auto* vb = root->GetObjectByName(RE::BSFixedString{ "VaginaB1" });
						auto* pl = root->GetObjectByName(RE::BSFixedString{ "NPC L Pussy02" });
						auto* pr = root->GetObjectByName(RE::BSFixedString{ "NPC R Pussy02" });
						auto* pel = root->GetObjectByName(RE::BSFixedString{ "NPC Pelvis [Pelv]" });
						if (vb) {
							p = vb->world.translate;
							have = true;
						} else if (pl && pr) {
							p = (pl->world.translate + pr->world.translate) * 0.5f;
							have = true;
						}
						if (have) out = pel ? pel->world.rotate * RE::NiPoint3{ 0.0f, 1.0f, 0.0f } : RE::NiPoint3{ 1.0f, 0.0f, 0.0f };
					}
				} else {
					static const std::array<RE::BSFixedString, 5> kNames{ "NPC LB Anus2", "NPC RB Anus2", "NPC RT Anus2", "NPC LT Anus2", "NPC Anus Deep1" };
					RE::NiPoint3 c{};
					int got = 0;
					for (int i = 0; i < 4; ++i) {
						if (auto* b = root->GetObjectByName(kNames[i])) {
							c += b->world.translate;
							++got;
						}
					}
					auto* deep = root->GetObjectByName(kNames[4]);
					if (got == 4 && deep) {
						p = c * 0.25f;
						out = p - deep->world.translate;
						have = true;
					} else if (auto* pel = root->GetObjectByName(RE::BSFixedString{ "NPC Pelvis [Pelv]" })) {
						p = pel->world.translate;
						out = pel->world.rotate * RE::NiPoint3{ 0.0f, -1.0f, 0.0f };
						have = true;
					}
				}
				std::string why;
				RE::NiPoint3 fc{}, nc{ 0.0f, 0.0f, 1.0f };
				if (!have || !SceneUtil::FloorBelow(copy->GetParentCell(), p + RE::NiPoint3{ 0.0f, 0.0f, 20.0f }, 320.0f, fc, &why, &nc)) {
					if (++F.tries > 120) {
						logger::info("[FluidFloor #{}] {}: no decal - {}", a_id, kName[k], have ? "no floor under the outlet: " + why : std::string("outlet node not found on the copy"));
						finish(F);
					}
					continue;
				}
				out.z = 0.0f;
				const float ol = std::sqrt(out.x * out.x + out.y * out.y);
				out = ol > 1e-3f ? out * (1.0f / ol) : RE::NiPoint3{ 1.0f, 0.0f, 0.0f };
				std::string pts;
				auto* fx = RE::TESForm::LookupByID<RE::TESBoundObject>(0x000B79FF);
				if (F.blobs) {
					// 1 in the middle, 5 on a ring at 0.45 R, the rest at 0.85 R (golden angle); downhill = the horizontal part of the
					// floor normal under the middle, the shift grows with the blob's number (the pool runs out that way as it grows)
					const float R = std::clamp(cfg.fluidFloorBlobRadius, 6.0f, 80.0f);
					const float slope = std::sqrt(std::max(0.0f, 1.0f - nc.z * nc.z));   // sin of the floor's tilt
					RE::NiPoint3 hill{ nc.x, nc.y, 0.0f };
					const float hl = hill.Length();
					hill = hl > 0.05f ? hill * (1.0f / hl) : RE::NiPoint3{};
					const float run = R * std::clamp(cfg.fluidFloorDownhill, 0.0f, 4.0f) * std::min(1.0f, slope * 2.0f);
					int skipped = 0, steep = 0;
					float zMin = fc.z, zMax = fc.z, tiltMax = 0.0f;
					for (int i = 0; i < n && fx; ++i) {
						const float ring = i == 0 ? 0.0f : i <= 5 ? 0.45f * R : 0.85f * R;
						const float ang = 2.39996f * static_cast<float>(i) + (i > 5 ? 0.4f : 0.0f);
						RE::NiPoint3 s = fc + out * cfg.fluidFloorOut + RE::NiPoint3{ std::cos(ang) * ring, std::sin(ang) * ring, 0.0f } +
						                 hill * (run * static_cast<float>(i) / static_cast<float>(std::max(1, n - 1)));
						RE::NiPoint3 f{}, nb{ 0.0f, 0.0f, 1.0f };
						if (!SceneUtil::FloorBelow(copy->GetParentCell(), s + RE::NiPoint3{ 0.0f, 0.0f, 45.0f }, 130.0f, f, nullptr, &nb) || std::abs(f.z - fc.z) > 60.0f) {
							++skipped;   // nothing under it, or a ledge: no blob in the air / a floor below
							continue;
						}
						if (nb.z < 0.35f) {
							nb = RE::NiPoint3{ 0.0f, 0.0f, 1.0f };   // nearly a wall: projected straight down instead
							++steep;
						}
						auto placed = copy->PlaceObjectAtMe(fx, false);
						if (!placed) {
							break;
						}
						placed->SetPosition(f + nb * lift);
						F.spots.push_back(f);
						F.normals.push_back(nb);
						TrackMarker(placed.get());   // [v46e]
						F.markers.push_back(placed->GetHandle());
						zMin = std::min(zMin, f.z);
						zMax = std::max(zMax, f.z);
						tiltMax = std::max(tiltMax, std::acos(std::clamp(nb.z, -1.0f, 1.0f)) * 57.2958f);
						if (pts.size() < 700) {
							pts += std::format(" ({:.0f},{:.0f},{:.1f} n {:.2f},{:.2f},{:.2f})", f.x, f.y, f.z, nb.x, nb.y, nb.z);
						}
					}
					pts = std::format(" BLOBS R {:.0f} u, floor tilt under the middle {:.0f} deg (normal {:.2f},{:.2f},{:.2f}), downhill run {:.0f} u, heights {:.1f}..{:.1f}, steepest blob {:.0f} deg, {} skipped (no floor / ledge), {} near-wall |",
						R, std::asin(std::clamp(slope, 0.0f, 1.0f)) * 57.2958f, nc.x, nc.y, nc.z, run, zMin, zMax, tiltMax, skipped, steep) + pts;
					SceneUtil::DecalSpyWindow(static_cast<int>((first + gap * static_cast<float>(n) + 3.0f) * 1000.0f), 3 * n + 10, a_id);
				}
				for (int i = 0; i < n && fx && !F.blobs; ++i) {
					// the first one out of the opening, the next ones round it (golden angle), the last (large) one back on the first
					RE::NiPoint3 s = fc + out * cfg.fluidFloorOut;
					if (i > 0 && i + 1 < n) {
						const float ang = 2.39996f * static_cast<float>(i);
						const float cs = std::cos(ang), sn = std::sin(ang);
						s += RE::NiPoint3{ out.x * cs - out.y * sn, out.x * sn + out.y * cs, 0.0f } * cfg.fluidFloorSpread;
					}
					RE::NiPoint3 f{};
					s.z = SceneUtil::FloorBelow(copy->GetParentCell(), s + RE::NiPoint3{ 0.0f, 0.0f, 40.0f }, 120.0f, f, nullptr) && std::abs(f.z - fc.z) < 30.0f ? f.z : fc.z;
					auto placed = copy->PlaceObjectAtMe(fx, false);
					if (!placed) {
						break;
					}
					placed->SetPosition(s + RE::NiPoint3{ 0.0f, 0.0f, lift });
					F.spots.push_back(s);
					TrackMarker(placed.get());   // [v46e]
						F.markers.push_back(placed->GetHandle());
					pts += std::format(" ({:.0f},{:.0f},{:.0f})", s.x, s.y, s.z);
				}
				F.placed = true;
				F.tries = 0;
				logger::info("[FluidFloor #{}] {}: run +{:.1f}s ({} particles{}), outlet ({:.0f},{:.0f},{:.0f}), floor ({:.0f},{:.0f},{:.0f}) tilt {:.0f} deg [{}], out ({:.2f},{:.2f}) -> {} spot(s):{}",
					a_id, kName[k], ago, particles, particles == 0 ? (cfg.fluidParticles ? " - skipped by the global cap" : " - fluid physics off") : "", p.x, p.y, p.z, fc.x, fc.y, fc.z, std::acos(std::clamp(nc.z, -1.0f, 1.0f)) * 57.2958f, why, out.x, out.y,
					F.markers.size(), pts);
				if (F.markers.empty()) {
					finish(F);
				}
				continue;   // their 3D loads a frame or two later
			}
			RE::NiPointer<RE::TESObjectREFR> m;
			if (static_cast<std::size_t>(F.step) < F.markers.size()) {
				m = F.markers[F.step].get();
			}
			if (!m || !m->Get3D()) {
				if (++F.tries > 240) {
					logger::info("[FluidFloor #{}] {}: marker {} never got its 3D - {} of {} decals played", a_id, kName[k], F.step + 1, F.ok, n);
					finish(F);
				}
				continue;
			}
			const bool last = F.step + 1 >= static_cast<int>(F.markers.size());
			static constexpr RE::FormID kBlobSet[2] = { 0x816, 0x817 };   // BSF_FluidBlobSetA / B
			const RE::FormID setId = F.blobs ? kBlobSet[F.step & 1] : kSet[last ? 1 : 0];
			auto* set = dh->LookupForm<RE::BGSImpactDataSet>(setId, "BodySplitFramework.esp");
			if (!set) {
				logger::warn("[FluidFloor #{}] {}: impact set {:03X} not found in BodySplitFramework.esp (the plugin file is older than {}) - no decal", a_id, kName[k],
					setId, F.blobs ? "v33o" : "v33m");
				finish(F);
				continue;
			}
			static const RE::BSFixedString kNone{ "" };
			RE::NiPoint3 down{ 0.0f, 0.0f, -1.0f };
			if (F.blobs && static_cast<std::size_t>(F.step) < F.normals.size()) {
				down = F.normals[F.step] * -1.0f;   // into the surface, along its own normal
			}
			const bool ok = mgr->PlayImpactEffect(m.get(), set, kNone, down, lift + 40.0f, false, false);
			F.ok += ok ? 1 : 0;
			const auto mp = m->GetPosition();
			logger::info("[FluidFloor #{}] {}: decal {}/{} ({}) at ({:.0f},{:.0f},{:.0f}) dir ({:.2f},{:.2f},{:.2f}) run +{:.1f}s -> PlayImpactEffect {}", a_id, kName[k],
				F.step + 1, F.markers.size(), F.blobs ? ((F.step & 1) ? "blob B" : "blob A") : last ? "large" : "small", mp.x, mp.y, mp.z, down.x, down.y, down.z, ago, ok);
			F.tries = 0;
			if (++F.step >= static_cast<int>(F.markers.size())) {
				logger::info("[FluidFloor #{}] {}: done - {}/{} impacts accepted", a_id, kName[k], F.ok, F.markers.size());
				F.census = true;
				F.censusAt = Clock::now() + std::chrono::milliseconds(1500);
				finish(F);
			}
		}
	}

	// [11/30 18:55] user 18:49: "the log said the lower mesh vanished". BodySplitFramework_WhoFades.log: 14 lower halves faded out
	// and DISABLED today by nobody's script (no Papyrus stack on the copy), the last four in the brawl 10 s / 30 s apart. Skyrim's
	// excess-corpse culling: GMSTs iRemoveExcessDeadCount 15 / iRemoveExcessDeadTotalActorCount 20 / fRemoveExcessDeadTime 10 and
	// the Complex pair 3 / 20 / 2.5 (vanilla values, More Dangerous Enemies docs; all four names are in SkyrimSE.exe 1.5.97) - over
	// the count the engine removes a corpse per period; a split adds a second corpse (our copy). The four counts get +1 per live
	// copy, so the budget for every other corpse stays exactly what the game / load order set.
	void Splitter::SyncCorpseBudget()
	{
		static constexpr const char* kNames[4] = { "iRemoveExcessDeadCount", "iRemoveExcessDeadTotalActorCount", "iRemoveExcessDeadComplexCount",
			"iRemoveExcessDeadComplexTotalActorCount" };
		auto* gs = RE::GameSettingCollection::GetSingleton();
		if (!gs) {
			return;
		}
		const int want = Settings::Get().corpseBudget ? static_cast<int>(_active.size()) : 0;
		if (want == _budgetApplied) {
			return;
		}
		RE::Setting* s[4]{};
		for (int i = 0; i < 4; ++i) {
			s[i] = gs->GetSetting(kNames[i]);
			if (!s[i] || s[i]->GetType() != RE::Setting::Type::kSignedInteger) {
				if (_budgetApplied != -2) {
					logger::info("[CorpseBudget] game setting {} not found - corpse budget off", kNames[i]);
				}
				_budgetApplied = -2;
				return;
			}
		}
		if (!_budgetHaveBase) {
			for (int i = 0; i < 4; ++i) _budgetBase[i] = s[i]->data.i;
			_budgetHaveBase = true;
			logger::info("[CorpseBudget] base (game / load order): {} {} | {} {} | {} {} | {} {}", kNames[0], _budgetBase[0], kNames[1], _budgetBase[1], kNames[2],
				_budgetBase[2], kNames[3], _budgetBase[3]);
		}
		std::string line;
		for (int i = 0; i < 4; ++i) {
			s[i]->data.i = _budgetBase[i] + want;
			line += std::format("{}{} {}", i ? ", " : "", kNames[i], s[i]->data.i);
		}
		logger::info("[CorpseBudget] {} live lower half(s) -> {}", want, line);
		_budgetApplied = want;
	}

	// [11/30 18:20] user 18:07 about the lower half's pool ("단면을 기점으로 바닥을 따라서 퍼진 형태 ... 합격 ... 상체 매쉬에 대해서도
	// 동일하게"): the same directional pool out of the UPPER half's open end. Same EBT impact sets, same FXEmptyActivator spots,
	// same spacing (Blood.iLowerPoolPoints / fLowerPoolOutward / fLowerPoolSpread). The cut is measured on the victim's own skin
	// (Spine1 / Spine2 are bones of its visible side), outward = away from its Spine2.
	void Splitter::TickUpperPool(Active& a_active)
	{
		auto& P = a_active.upPool;
		const auto now = Clock::now();
		if (P.cleanupPending && now >= P.cleanupAt) {
			for (auto& h : P.markers) {
				if (auto m = h.get()) {
					m->Disable();
					m->SetDelete(true);
				}
			}
			P.markers.clear();
			P.cleanupPending = false;
		}
		if (P.left <= 0 || now < P.next) {
			return;
		}
		static constexpr RE::FormID kAni[4] = { 0x05131A, 0x05131B, 0x05131C, 0x051319 };  // BloodSprayPoolSet01..04_ANI
		static constexpr RE::FormID kStill[4] = { 0x01CC6C, 0x01CC6D, 0x01CC6E, 0x01CC6F };  // BloodSprayPoolSet01..04
		auto& cfg = Settings::Get();
		auto* dh = RE::TESDataHandler::GetSingleton();
		auto* mgr = RE::BGSImpactManager::GetSingleton();
		auto v = a_active.upper ? a_active.upper->actor.get() : RE::NiPointer<RE::Actor>{};
		auto* v3 = v ? SceneUtil::Body3D(v.get()) : nullptr;
		if (!dh || !mgr || !v || !v3) {
			P.left = 0;
			return;
		}
		const int nPts = std::clamp(cfg.lowerPoolPoints, 1, 6);
		const bool last = P.left <= nPts;
		auto* set = dh->LookupForm<RE::BGSImpactDataSet>(last ? kStill[P.set] : kAni[P.set], "dD - Enhanced Blood Main.esp");
		if (!set && !(cfg.dbfPool && DBFLink::Available())) {   // [v49h28] with DBF the EBT sets are not needed
			logger::info("[UpPool #{}] Enhanced Blood Textures pool sets not found - no pool out of the upper half", a_active.id);
			P.left = 0;
			return;
		}
		if (P.pts.empty()) {
			RE::NiPoint3 co, cn;
			const auto sp2 = SceneUtil::NodeWorldPos(v3, "NPC Spine2 [Spn2]");
			if (!a_active.poolHasCut || !Geo::WorldCut(v3, a_active.poolPlane, co, cn) || co.GetDistance(sp2) > 45.0f) {
				logger::info("[UpPool #{}] no cut on the upper half ({}) - no pool", a_active.id, a_active.poolHasCut ? "cut far from its Spine2" : "no cut plane");
				P.left = 0;
				return;
			}
			RE::NiPoint3 out2{ cn.x, cn.y, 0.0f };
			std::string src;
			if (std::sqrt(cn.x * cn.x + cn.y * cn.y) > 0.25f) {
				if (cn.x * (co.x - sp2.x) + cn.y * (co.y - sp2.y) < 0.0f) {   // out of the open end = away from Spine2
					out2 = out2 * -1.0f;
				}
				src = std::format("cut normal ({:.2f},{:.2f},{:.2f})", cn.x, cn.y, cn.z);
			} else {
				out2 = { co.x - sp2.x, co.y - sp2.y, 0.0f };
				src = std::format("spine2->cut (cut normal ({:.2f},{:.2f},{:.2f}) nearly vertical)", cn.x, cn.y, cn.z);
			}
			const float l2 = std::sqrt(out2.x * out2.x + out2.y * out2.y);
			out2 = l2 > 1e-3f ? out2 * (1.0f / l2) : RE::NiPoint3{ 1.0f, 0.0f, 0.0f };
			RE::NiPoint3 fc;
			if (!SceneUtil::FloorBelow(v->GetParentCell(), co + RE::NiPoint3{ 0.0f, 0.0f, 40.0f }, 300.0f, fc, nullptr)) {
				logger::info("[UpPool #{}] no floor under the upper half's cut - no pool", a_active.id);
				P.left = 0;
				return;
			}
			std::string pts;
			for (int i = 0; i < nPts; ++i) {
				RE::NiPoint3 p = fc + out2 * (cfg.lowerPoolOutward + cfg.lowerPoolSpread * static_cast<float>(i));
				RE::NiPoint3 f;
				if (SceneUtil::FloorBelow(v->GetParentCell(), p + RE::NiPoint3{ 0.0f, 0.0f, 40.0f }, 120.0f, f, nullptr) && std::abs(f.z - fc.z) < 30.0f) {
					p.z = f.z;
				} else {
					p.z = fc.z;
				}
				P.pts.push_back(p);
				pts += std::format(" ({:.0f},{:.0f},{:.0f})", p.x, p.y, p.z);
			}
			logger::info("[UpPool #{}] cut end at ({:.0f},{:.0f},{:.0f}), floor ({:.0f},{:.0f},{:.0f}), outward ({:.2f},{:.2f}) from {} -> {} spots:{}", a_active.id,
				co.x, co.y, co.z, fc.x, fc.y, fc.z, out2.x, out2.y, src, nPts, pts);
			P.out = out2;
		}
		// [v49h28] Dynamic Bloodpool Framework pool out of the upper half's open end (DBFLink.h); the EBT impacts only without it
		if (!P.dbfTried && !P.pts.empty()) {
			P.dbfTried = true;
			const int n = DBFLink::Spawn("UpPool", a_active.id, P.pts, P.out, a_active.restored ? cfg.restorePoolGrow : -1.0f);   // [v49h38]
			if (n != 0 && !cfg.dbfAlsoEbt) {
				P.left = 0;
				return;
			}
		}
		if (!set) {
			logger::info("[UpPool #{}] DBF made no pool and the Enhanced Blood Textures pool sets are not there - no pool out of the upper half", a_active.id);
			P.left = 0;
			return;
		}
		if (P.markers.size() < P.pts.size()) {
			if (auto* fx = RE::TESForm::LookupByID<RE::TESBoundObject>(0x000B79FF)) {
				while (P.markers.size() < P.pts.size()) {
					auto placed = v->PlaceObjectAtMe(fx, false);
					if (!placed) {
						break;
					}
					auto target = P.pts[P.markers.size()];
					target.z += std::max(1.0f, cfg.lowerPoolPickLift);
					placed->SetPosition(target);
					TrackMarker(placed.get());   // [v46e]
					P.markers.push_back(placed->GetHandle());
				}
			}
		}
		bool ready = !P.markers.empty();
		for (auto& h : P.markers) {
			auto m = h.get();
			ready = ready && m && m->Get3D();
		}
		if (!ready) {
			if (P.wait++ < 30 && !P.markers.empty()) {
				return;   // their 3D loads a frame or two later
			}
			logger::info("[UpPool #{}] pool spots never got their 3D - no pool", a_active.id);
			P.left = 0;
			P.cleanupPending = true;
			P.cleanupAt = now;
			return;
		}
		const std::size_t idx = static_cast<std::size_t>(last ? (nPts - P.left) : P.step) % P.markers.size();
		bool ok = false;
		if (auto m = P.markers[idx].get(); m && m->Get3D()) {
			static const RE::BSFixedString kNone{ "" };
			RE::NiPoint3 down{ 0.0f, 0.0f, -1.0f };   // PlayImpactEffect takes a non-const reference
			ok = mgr->PlayImpactEffect(m.get(), set, kNone, down, std::max(1.0f, cfg.lowerPoolPickLift) + 40.0f, false, false);
		}
		P.ok += ok ? 1 : 0;
		++P.step;
		if (--P.left == 0) {
			logger::info("[UpPool #{}] done: {}/{} impacts accepted (EBT set {})", a_active.id, P.ok, P.step, P.set + 1);
			P.cleanupPending = true;
			P.cleanupAt = now + std::chrono::milliseconds(1500);
		}
		P.next = now + std::chrono::milliseconds(static_cast<int>(std::clamp(cfg.lowerPoolInterval, 0.02f, 0.5f) * 1000.0f));
	}

	// [02:47] proof: which world decals appeared while the pool played, and where (vs the floor point under the half)
	void Splitter::CheckLowerPool(Active& a_active)
	{
		if (!a_active.poolCheckPending || Clock::now() < a_active.poolCheckAt) {
			return;
		}
		a_active.poolCheckPending = false;
		std::uint32_t countNow = 0;
		const auto counters = SceneUtil::DecalCounters(&countNow);
		// the pool's own texture sets (every material of EBT's 8 pool sets -> its impact data's decal texture set): DF's blood
		// spray drops land near the half at the same time, only these count as pool decals
		std::set<RE::FormID> poolTex;
		if (auto* dh = RE::TESDataHandler::GetSingleton()) {
			for (const RE::FormID id : { 0x05131Au, 0x05131Bu, 0x05131Cu, 0x051319u, 0x01CC6Cu, 0x01CC6Du, 0x01CC6Eu, 0x01CC6Fu }) {
				if (auto* set = dh->LookupForm<RE::BGSImpactDataSet>(id, "dD - Enhanced Blood Main.esp")) {
					for (auto& entry : set->impactMap) {
						if (auto* ipct = entry.second; ipct && ipct->decalTextureSet) {
							poolTex.insert(ipct->decalTextureSet->GetFormID());
						}
					}
				}
			}
		}
		int fresh = 0;
		int pool = 0;
		int onFloor = 0;
		std::string list;
		RE::NiPoint3 mid = (a_active.poolFloor[0] + a_active.poolFloor[1]) * 0.5f;
		if (!a_active.poolPoints.empty()) {
			mid = {};
			for (auto& p : a_active.poolPoints) {
				mid += p;
			}
			mid = mid * (1.0f / static_cast<float>(a_active.poolPoints.size()));
		}
		// [05:14] every new decal by texture set: count, widest, nearest to the half (pool decals: EBT DODT width 67-100)
		struct TexStat
		{
			int n{ 0 };
			float wMax{ 0.0f };
			float dMin{ 1e9f };
			int actor{ 0 };
		};
		std::map<RE::FormID, TexStat> stats;
		std::map<std::string, int> typeHist;
		for (auto* e : SceneUtil::WorldDecals()) {
			if (std::find(a_active.poolBefore.begin(), a_active.poolBefore.end(), static_cast<void*>(e)) != a_active.poolBefore.end()) {
				continue;
			}
			{
				// [05:27] what the new temp effects really are (type value + RTTI name) - the counter rose 29 -> 73 but none of them
				// passed as a simple / geometry decal
				const auto* rtti = e->GetRTTI();
				typeHist[std::format("{}:{}", static_cast<int>(e->GetType()), rtti && rtti->name ? rtti->name : "?")]++;
			}
			RE::NiPoint3 at;
			RE::FormID tex = 0;
			float wdt = 0.0f;
			bool onActor = false;
			if (!SceneUtil::DecalInfo(e, at, tex, wdt, onActor)) {
				continue;
			}
			++fresh;
			auto& st = stats[tex];
			++st.n;
			st.wMax = std::max(st.wMax, wdt);
			st.dMin = std::min(st.dMin, at.GetDistance(mid));
			st.actor += onActor ? 1 : 0;
			if (poolTex.contains(tex)) {
				++pool;
				if (a_active.poolGround && !onActor && at.GetDistance(mid) < 80.0f) {
					++onFloor;
				}
				if (pool <= 4) {
					list += " | POOL " + SceneUtil::DescribeDecal(e, a_active.poolGround ? &mid : nullptr);
				}
				if (pool <= 3) {
					logger::info("[Pool #{}] pool decal {}: {} | {}", a_active.id, pool, SceneUtil::DescribeDecal(e, a_active.poolGround ? &mid : nullptr), SceneUtil::DecalDetail(e));
				}
			}
		}
		a_active.poolBefore.clear();
		std::string hist;
		for (auto& [tex, st] : stats) {
			auto* f = RE::TESForm::LookupByID(tex);
			hist += std::format(" {:08X}{}x{} w{:.0f} near{:.0f}{}", tex, f && f->GetFile(0) ? std::format("[{}]", f->GetFile(0)->GetFilename()) : std::string(), st.n,
				st.wMax, st.dMin, st.actor ? std::format(" onActor{}", st.actor) : std::string());
		}
		std::string th;
		for (auto& [k, n] : typeHist) {
			th += std::format(" {}x{}", k, n);
		}
		logger::info("[Pool #{}] new temp effects by type:{}", a_active.id, th.empty() ? " none" : th);
		logger::info("[Pool #{}] new decals by texture set:{}", a_active.id, hist.empty() ? " none" : hist);
		// every EBT pool decal in the cell (the upper half's own EBT pool from its death included): proves the scan sees pools
		int allPool = 0;
		int otherLogged = 0;
		float nearest = 1e9f;
		for (auto* e : SceneUtil::WorldDecals()) {
			RE::NiPoint3 at;
			RE::FormID tex = 0;
			float wdt = 0.0f;
			bool onActor = false;
			if (SceneUtil::DecalInfo(e, at, tex, wdt, onActor) && poolTex.contains(tex)) {
				++allPool;
				nearest = std::min(nearest, at.GetDistance(mid));
				if (otherLogged < 4 && at.GetDistance(mid) >= 80.0f && at.GetDistance(mid) < 400.0f) {
					++otherLogged;
					// someone else's pool near the half (the upper half's EBT death pool): its details next to ours
					logger::info("[Pool #{}] other pool decal near: {} | {}", a_active.id, SceneUtil::DescribeDecal(e, &mid), SceneUtil::DecalDetail(e));
				}
			}
		}
		logger::info("[Pool #{}] EBT pool decals in the whole cell: {} (nearest {:.0f}u from the lower half)", a_active.id, allPool, allPool ? nearest : -1.0f);
		// [05:50 test: the only EBT pool decals in the cell were our own 34 - so the big pool under the UPPER half is made of
		// other decals] what lies on the floor around each half, by texture set: the upper half's look is the target
		{
			auto v = a_active.upper ? a_active.upper->actor.get() : RE::NiPointer<RE::Actor>{};
			auto cref2 = a_active.copy.get();
			struct NearStat
			{
				int n{ 0 };
				float w{ 0.0f };
				float dMin{ 1e9f };
				float zMin{ 1e9f };
				float zMax{ -1e9f };
			};
			for (int half = 0; half < 2; ++half) {
				RE::TESObjectREFR* who = half == 0 ? static_cast<RE::TESObjectREFR*>(v.get()) : cref2.get();
				if (!who) {
					continue;
				}
				auto* w3 = who->Get3D();
				RE::NiPoint3 c = who->GetPosition();
				if (w3) {
					c = SceneUtil::NodeWorldPos(w3, half == 0 ? "NPC Spine1 [Spn1]" : "NPC Pelvis [Pelv]");
				}
				std::map<RE::FormID, NearStat> nearMap;
				int total = 0;
				for (auto* e : SceneUtil::WorldDecals()) {
					RE::NiPoint3 at;
					RE::FormID tex = 0;
					float wdt = 0.0f;
					bool onActor = false;
					if (!SceneUtil::DecalInfo(e, at, tex, wdt, onActor) || onActor) {
						continue;
					}
					const float dx = at.x - c.x, dy = at.y - c.y;
					const float d = std::sqrt(dx * dx + dy * dy);
					if (d > 160.0f) {
						continue;
					}
					++total;
					auto& nn = nearMap[tex];
					++nn.n;
					nn.w = std::max(nn.w, wdt);
					nn.dMin = std::min(nn.dMin, d);
					nn.zMin = std::min(nn.zMin, at.z);
					nn.zMax = std::max(nn.zMax, at.z);
				}
				std::string h;
				for (auto& [tex, nn] : nearMap) {
					auto* f = RE::TESForm::LookupByID(tex);
					h += std::format(" {:08X}{}x{} w{:.0f} d{:.0f} z{:.0f}..{:.0f}", tex, f && f->GetFile(0) ? std::format("[{}]", f->GetFile(0)->GetFilename()) : std::string(), nn.n,
						nn.w, nn.dMin, nn.zMin, nn.zMax);
				}
				logger::info("[Pool #{}] floor decals within 160u of the {} half ({}) at ({:.0f},{:.0f},{:.0f}): {}{}", a_active.id, half == 0 ? "UPPER" : "lower",
					half == 0 ? "Spine1" : "Pelvis", c.x, c.y, c.z, total, h);
			}
		}
		if (auto mh = a_active.poolMarker.get()) {
			mh->Disable();
			mh->SetDelete(true);
		}
		a_active.poolMarker = {};
		for (auto& h : a_active.poolMarkers) {
			if (auto m = h.get()) {
				m->Disable();
				m->SetDelete(true);
			}
		}
		a_active.poolMarkers.clear();
		logger::info("[Pool #{}] result: {}/{} impacts accepted | new world decals since the first impact: {}, of them EBT pool decals: {} ({} on the floor "
					 "within 80u of the half; {} pool texture sets known) | decal manager {} (counter {} -> {}){}",
			a_active.id, a_active.poolOk, a_active.poolStep, fresh, pool, onFloor, poolTex.size(), counters, a_active.poolMgrBefore, countNow, list);
		if (onFloor == 0) {
			logger::info("[Pool #{}] NO POOL DECAL under the lower half (see the ray and the decal list above)", a_active.id);
		}
	}

	bool Splitter::ReplayLowerPool()
	{
		if (_active.empty()) {
			return false;
		}
		auto& a = _active.back();
		a.poolLeft = std::clamp(std::min(Settings::Get().lowerPoolSteps, std::max(1, Settings::Get().lowerPoolMaxSteps)), 1, 40) + std::clamp(Settings::Get().lowerPoolPoints, 1, 6);
		for (auto& h : a.poolMarkers) {
			if (auto m = h.get()) {
				m->Disable();
				m->SetDelete(true);
			}
		}
		a.poolMarkers.clear();
		a.poolPoints.clear();
		a.poolDbfTried = false;   // [v49h28] the replay asks DBF again
		a.poolStep = 0;
		a.poolOk = 0;
		a.poolCheckPending = false;
		a.poolWait = 0;
		a.poolSet = (a.poolSet + 1) % 4;
		a.poolNext = Clock::now();
		_hasWork = true;
		logger::info("[Pool #{}] tester: pool under the lower half played again", a.id);
		return true;
	}

	std::string Splitter::ReplayColon(int a_mode)
	{
		if (_active.empty()) {
			return "no split";
		}
		auto& a = _active.back();
		auto cref = a.copy.get();
		auto* copy = cref ? cref->As<RE::Actor>() : nullptr;
		if (!copy) {
			return "no lower half";
		}
		if (a_mode == 1) {
			const auto r = Inflation::PlayOpeningTest(copy->GetHandle(), 1, 50.0f, static_cast<int>(a.id));
			logger::info("[Colon #{}] tester: {}", a.id, r);
			return r;
		}
		a.colonExcess = std::max(a.colonExcess, 6.0f);
		a.colonState = 1;
		a.colonPulse = 0;
		a.colonTries = 0;
		a.colonNext = Clock::now();
		_hasWork = true;
		logger::info("[Colon #{}] tester: the cut spout again (anal fill {:.2f})", a.id, a.colonExcess);
		return "cut spout again";
	}

	void Splitter::SyncGore(Active& a_active)
	{
		const auto now = Clock::now();
		if (now < a_active.nextGoreSync2) {
			return;
		}
		a_active.nextGoreSync2 = now + std::chrono::milliseconds(200);
		auto v = a_active.upper ? a_active.upper->actor.get() : RE::NiPointer<RE::Actor>{};
		auto cref = a_active.copy.get();
		auto* copy = cref ? cref->As<RE::Actor>() : nullptr;
		if (!v || !copy || !SceneUtil::Body3D(v.get()) || !copy->Get3D()) {
			return;
		}
		// [20:10] decapitated upper half: cervical vertebra section on the neck stump (same gender rule as the hollow cut)
		if (auto& cfg = Settings::Get(); cfg.neckBone && a_active.neckLogs < 40) {
			auto* base = v->GetActorBase();
			const bool female = base && base->GetSex() == RE::SEX::kFemale;
			if (!cfg.hollowFemaleOnly || female) {
				bool present = false;
				std::string why;
				if (Geo::AttachNeckBone(SceneUtil::Body3D(v.get()), present, why)) {
					++a_active.neckLogs;
					logger::info("[Neck #{}] +{:.1f}s vertebra section on the neck stump: {}", a_active.id, std::chrono::duration<float>(now - a_active.t0).count(), why);
				} else if (!present && why != "no neck stump" && a_active.neckLogs < 3) {
					++a_active.neckLogs;
					logger::info("[Neck #{}] neck stump found, no vertebra: {}", a_active.id, why);
				}
			}
		}
		// [22:34] the copy's 3D may be rebuilt after its death (re-equip): its cloned hip sheaths come back
		{
			std::string sh;
			if (const int n = Geo::MoveHipSheaths(SceneUtil::Body3D(v.get()), copy->Get3D(), sh); n > 0) {
				if (a_active.sheathLogs++ < 5) {
					logger::info("[Sheath #{}] {} hip sheath piece(s) on the lower half again:{}", a_active.id, n, sh);
				}
				if (a_active.lower) {
					Geo::Watch(*a_active.lower);
				}
			}
		}
		std::string toCopy, toVictim, items;
		const int a = SceneUtil::MirrorBoneCuts(SceneUtil::Body3D(v.get()), copy->Get3D(), &toCopy);
		const int b = SceneUtil::MirrorBoneCuts(copy->Get3D(), SceneUtil::Body3D(v.get()), &toVictim);
		// stump items the copy got from DF but the victim does not wear
		const auto vWorn = WornArmor(v.get());
		for (const auto id : WornArmor(copy)) {
			auto* armor = RE::TESForm::LookupByID<RE::TESObjectARMO>(id);
			if (!armor || vWorn.contains(id) || !IsGoreItem(armor)) {
				continue;
			}
			auto& wear = _copyWear[copy->GetFormID()];
			if (std::find(wear.begin(), wear.end(), id) == wear.end()) {
				wear.push_back(id);  // now shared: the loot mirror keeps it (the victim wears it from here on)
			}
			v->AddObjectToContainer(armor, nullptr, 1, nullptr);
			RE::ActorEquipManager::GetSingleton()->EquipObject(v.get(), armor, nullptr, 1, nullptr, false, true, false, true);
			items += std::format(" '{}'", armor->GetName());
		}
		if ((a > 0 || b > 0 || !items.empty()) && a_active.goreLogs < 20) {
			++a_active.goreLogs;
			logger::info("[Gore #{}] +{:.1f}s cuts mirrored: victim->copy{} | copy->victim{} | stump items to the victim:{}", a_active.id,
				std::chrono::duration<float>(now - a_active.t0).count(), a > 0 ? toCopy : " -", b > 0 ? toVictim : " -", items.empty() ? " -" : items);
		}
	}

	// [13:50] a corpse split makes no sound of its own (the copy's death line is silenced): Dismembering Framework's dismember
	// sound for the weapon, the same forms DF's BaseData template uses (DismemberingSFX: blades 0x819 / heavy 0x81A,
	// blunt + hand-to-hand 0x815 / heavy 0x816, "Dismembering Framework.esm").
	void Splitter::PlaySplitSound(Job& a_job, RE::Actor* a_victim)
	{
		auto* dh = RE::TESDataHandler::GetSingleton();
		if (!dh || !a_victim) {
			return;
		}
		auto* weap = a_job.hitWeaponForm ? RE::TESForm::LookupByID<RE::TESObjectWEAP>(a_job.hitWeaponForm) : nullptr;
		bool blunt = !weap || weap->IsHandToHandMelee() || weap->GetWeaponType() == RE::WEAPON_TYPE::kOneHandMace;
		if (weap && weap->GetWeaponType() == RE::WEAPON_TYPE::kTwoHandAxe && weap->HasKeywordString("WeapTypeWarhammer")) {
			blunt = true;
		}
		const RE::FormID local = blunt ? (a_job.hitPower ? 0x816 : 0x815) : (a_job.hitPower ? 0x81A : 0x819);
		auto* desc = dh->LookupForm<RE::BGSSoundDescriptorForm>(local, "Dismembering Framework.esm");
		if (!desc) {
			logger::info("[Sound #{}] DF sound {:03X} not found (Dismembering Framework.esm missing?)", a_job.id, local);
			return;
		}
		RE::BSSoundHandle h;
		auto* am = RE::BSAudioManager::GetSingleton();
		if (!am || !am->BuildSoundDataFromDescriptor(h, desc)) {
			logger::info("[Sound #{}] DF sound {:03X}: could not build", a_job.id, local);
			return;
		}
		// DF's own MCM switch for its dismember sound (DF_Features_Misc_DismemberSFX_GV 0x82B, default 1)
		if (auto* gv = dh->LookupForm<RE::TESGlobal>(0x82B, "Dismembering Framework.esm"); gv && gv->value < 0.5f) {
			logger::info("[Sound #{}] DF dismember sound is switched off in DF's MCM - not played", a_job.id);
			return;
		}
		auto* body = SceneUtil::Body3D(a_victim);
		RE::NiPoint3 pos = a_job.hitValid ? a_job.hitPos : SceneUtil::NodeWorldPos(body, "NPC Spine1 [Spn1]");
		h.SetPosition(pos);
		// carried by the upper half's cut end (it flies away from the hit point)
		if (auto* node = body ? body->GetObjectByName("NPC Spine1 [Spn1]") : nullptr) {
			h.SetObjectToFollow(node);
		}
		h.SetVolume(std::clamp(Settings::Get().corpseSplitSfxVolume, 0.0f, 2.0f));
		const bool ok = h.Play();
		auto* player = RE::PlayerCharacter::GetSingleton();
		const float dist = player ? player->GetPosition().GetDistance(pos) : -1.0f;
		logger::info("[Sound #{}] {} split: DF dismember sound {:08X} ({}{}) played={} | {:.0f}u from the player", a_job.id, a_job.corpse ? "corpse" : "live",
			desc->GetFormID(), blunt ? "blunt" : "blade", a_job.hitPower ? ", power" : "", ok, dist);
		// proof that it is really audible: still playing 0.25 s later (the sounds are ~1 s long)
		const auto id = a_job.id;
		std::thread([h, id]() mutable {
			std::this_thread::sleep_for(250ms);
			SKSE::GetTaskInterface()->AddTask([h, id]() mutable {
				logger::info("[Sound #{}] +0.25s: DF dismember sound still playing = {} (state {})", id, h.IsPlaying(), static_cast<int>(h.state.get()));
			});
		}).detach();
	}

	// [v47d] user 12/07 16:28 / 16:47: no DF dismember sound on the deep stab - log 16:45-16:46: three stabs, no [Sound] line: only the
	// split's physics stage called PlaySplitSound. The stab plays the same DF forms when its slit opens (Dismembering Framework.esm
	// DismemberingSFX: blades 0x819 / heavy 0x81A, blunt + hand-to-hand 0x815 / heavy 0x816), honours DF's own MCM switch (0x82B) and
	// Halves.fCorpseSplitSfxVolume, and follows the slit's bone. A tester / self stab has no weapon: blade.
	void Splitter::PlayStabSound(const StabEntry& a_s, RE::Actor* a_victim)
	{
		auto* dh = RE::TESDataHandler::GetSingleton();
		if (!dh || !a_victim) {
			return;
		}
		auto* weap = a_s.hitWeapon ? RE::TESForm::LookupByID<RE::TESObjectWEAP>(a_s.hitWeapon) : nullptr;
		bool blunt = weap && (weap->IsHandToHandMelee() || weap->GetWeaponType() == RE::WEAPON_TYPE::kOneHandMace);
		if (weap && weap->GetWeaponType() == RE::WEAPON_TYPE::kTwoHandAxe && weap->HasKeywordString("WeapTypeWarhammer")) {
			blunt = true;
		}
		const RE::FormID local = blunt ? (a_s.hitPower ? 0x816 : 0x815) : (a_s.hitPower ? 0x81A : 0x819);
		auto* desc = dh->LookupForm<RE::BGSSoundDescriptorForm>(local, "Dismembering Framework.esm");
		if (!desc) {
			logger::info("[Sound] stab #{}: DF sound {:03X} not found (Dismembering Framework.esm missing?)", a_s.id, local);
			return;
		}
		if (auto* gv = dh->LookupForm<RE::TESGlobal>(0x82B, "Dismembering Framework.esm"); gv && gv->value < 0.5f) {
			logger::info("[Sound] stab #{}: DF dismember sound is switched off in DF's MCM - not played", a_s.id);
			return;
		}
		RE::BSSoundHandle h;
		auto* am = RE::BSAudioManager::GetSingleton();
		if (!am || !am->BuildSoundDataFromDescriptor(h, desc)) {
			logger::info("[Sound] stab #{}: DF sound {:03X} could not be built", a_s.id, local);
			return;
		}
		auto* body = SceneUtil::Body3D(a_victim);
		const RE::NiPoint3 pos = SceneUtil::NodeWorldPos(body, "NPC Spine1 [Spn1]");
		h.SetPosition(pos);
		if (auto* node = body ? body->GetObjectByName("NPC Spine1 [Spn1]") : nullptr) {
			h.SetObjectToFollow(node);
		}
		h.SetVolume(std::clamp(Settings::Get().corpseSplitSfxVolume, 0.0f, 2.0f));
		const bool ok = h.Play();
		auto* player = RE::PlayerCharacter::GetSingleton();
		const float dist = player ? player->GetPosition().GetDistance(pos) : -1.0f;
		logger::info("[Sound] stab #{}: DF dismember sound {:08X} ({}{}{}) played={} | {:.0f}u from the player", a_s.id, desc->GetFormID(), blunt ? "blunt" : "blade",
			a_s.hitPower ? ", power" : "", weap ? "" : ", no weapon -> blade", ok, dist);
		const auto id = a_s.id;
		std::thread([h, id]() mutable {
			std::this_thread::sleep_for(250ms);
			SKSE::GetTaskInterface()->AddTask([h, id]() mutable {
				logger::info("[Sound] stab #{} +0.25s: DF dismember sound still playing = {} (state {})", id, h.IsPlaying(), static_cast<int>(h.state.get()));
			});
		}).detach();
	}

	// ---------------------------------------------------------------- [v49h27] crash recorder
	// [v49h65] crash 12/20 19:42 (crash-2026-12-20-10-42-14): the loading screen unloaded split victim 000B6DBB (upper#23); while its
	// behaviour graph was being deleted the engine sent "GraphDeleting" to the graph's event sinks (SkyrimSE+2A0560 call [rax+8],
	// return +2A0565) and one sink's table pointed into the heap ("Tried to execute memory at 0x1C4F634EDC0") - a sink object that
	// was freed while still registered. No BSF frame in the stack; BSF's only graph sink (RagWatch) is a static object. The same
	// call site crashed on 11/02 12:43 with no BSF loaded (a bandit too), and 12/16 20:19 had the same GraphDeleting crash. Which
	// module's sink it is cannot be read from the crash log, so the record at every loading screen now lists, per kept half, the
	// sinks on its graph and the module each sink's table lies in (read only; a pointer that cannot be read is named, not followed).
	namespace
	{
		bool ReadWordSafe(const void* a_at, std::uintptr_t& a_out)
		{
			MEMORY_BASIC_INFORMATION mbi{};
			if (!a_at || ::VirtualQuery(a_at, &mbi, sizeof(mbi)) != sizeof(mbi) || mbi.State != MEM_COMMIT ||
				(mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD)) ||
				!(mbi.Protect & (PAGE_READONLY | PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY))) {
				return false;
			}
			const auto end = reinterpret_cast<std::uintptr_t>(mbi.BaseAddress) + mbi.RegionSize;
			if (reinterpret_cast<std::uintptr_t>(a_at) + sizeof(std::uintptr_t) > end) {
				return false;
			}
			std::memcpy(&a_out, a_at, sizeof(a_out));
			return true;
		}

		std::string ModuleAt(std::uintptr_t a_addr)
		{
			HMODULE mod = nullptr;
			if (!::GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
					reinterpret_cast<LPCWSTR>(a_addr), &mod) || !mod) {
				return {};
			}
			char path[MAX_PATH]{};
			::GetModuleFileNameA(mod, path, MAX_PATH);
			const char* file = std::strrchr(path, '\\');
			return std::format("{}+{:X}", file ? file + 1 : path, a_addr - reinterpret_cast<std::uintptr_t>(mod));
		}

		std::string GraphSinkReport(RE::TESObjectREFR* a_ref)
		{
			auto* actor = a_ref ? a_ref->As<RE::Actor>() : nullptr;
			if (!actor) {
				return {};
			}
			RE::BSTSmartPointer<RE::BSAnimationGraphManager> gm;
			if (!actor->GetAnimationGraphManager(gm) || !gm) {
				return " | graph sinks: no graph";
			}
			std::string s;
			int total = 0, bad = 0;
			for (auto& g : gm->graphs) {
				if (!g) {
					continue;
				}
				auto* src = g->GetEventSource<RE::BSAnimationGraphEvent>();
				RE::BSSpinLockGuard lk(src->lock);
				for (auto* sink : src->sinks) {
					++total;
					std::uintptr_t vt = 0;
					if (!ReadWordSafe(sink, vt)) {
						++bad;
						s += std::format(" [{} UNREADABLE]", static_cast<const void*>(sink));
						continue;
					}
					const auto mod = ModuleAt(vt);
					if (mod.empty()) {
						++bad;
						s += std::format(" [{} table {:X} IN NO MODULE - freed?]", static_cast<const void*>(sink), vt);
					} else {
						s += " " + mod;
					}
				}
			}
			return std::format(" | graph sinks {}{}:{}", total, bad ? std::format(" ({} BAD)", bad) : std::string(), s.empty() ? std::string(" -") : s);
		}
	}

	void Splitter::LogLife(const char* a_when)
	{
		std::string rep;
		int n = 0;
		int badSinks = 0;
		auto note = [&](const char* a_what, std::uint32_t a_id, RE::TESObjectREFR* a_ref) {
			if (!a_ref) {
				rep += std::format(" {}#{} gone;", a_what, a_id);
				return;
			}
			auto* r3 = a_ref->Get3D();
			const std::string sinks = Settings::Get().debugGraphSinks ? GraphSinkReport(a_ref) : std::string();   // [v49h65]
			if (sinks.find(" BAD)") != std::string::npos) {
				++badSinks;
			}
			rep += std::format(" {}#{} {:08X} '{}' ref rc {} | 3D {}{}{}{}{};", a_what, a_id, a_ref->GetFormID(), a_ref->GetName(), a_ref->QRefCount(),
				r3 ? std::format("rc {}", static_cast<std::uint32_t>(r3->_refCount)) : std::string("none"), a_ref->IsDisabled() ? " | disabled" : "", a_ref->IsDeleted() ? " | DELETED" : "",
				a_ref->GetParentCell() ? "" : " | no cell", sinks);
			++n;
		};
		for (auto& a : _active) {
			if (a.upper) {
				auto v = a.upper->actor.get();
				note("upper", a.id, v.get());
			}
			auto cp = a.copy.get();
			note(a.pdaHeld ? "lower(PDA)" : "lower", a.id, cp.get());
		}
		for (auto& j : _jobs) {
			auto cp = j->copy.get();
			note("job-copy", j->id, cp.get());
		}
		int k = 0;
		for (auto& c : _corpses) {
			if (c.upper) {
				auto v = c.upper->actor.get();
				note("corpse", static_cast<std::uint32_t>(++k), v.get());
			}
		}
		std::size_t pend = 0;
		{
			std::lock_guard lk(g_pendLock);
			pend = g_pendingDelete.size();
		}
		logger::info("[Life] {}: {} half / corpse reference(s), {} copy delete(s) pending (ref rc counts this check's own hold){}", a_when, n, pend,
			n ? rep : std::string(" none"));
		if (badSinks) {   // [v49h65]
			logger::info("[Life] {}: {} kept half / halves carry a graph event sink that is not a live object - the engine calls it when that graph is deleted (unload)", a_when, badSinks);
		}
	}

	// ---------------------------------------------------------------- [v49h67] 3D tree check (read only)
	// [v49h67] user 12/23 00:39 "로그만 남기는 확인용 검사를 넣어줘": crash 12/23 00:22:11 (Windows dump SkyrimSE.exe.81536.dmp, no
	// CrashLogger log) at BetterThirdPersonSelection.dll+116EDD 'lock inc [rax]' on the main thread. BTPS walks a reference's 3D
	// (the root's children 3 levels down, +67E70 / +67F70: the array at node+0x118, its capacity at +0x120) to find whose collision
	// object its ray hit, and one child slot held 0x40400000000. The same crash: 12/10 03:07 (dump 44528, BSF loaded) and 04/11
	// (CrashLogger, NO BSF - DF + NextGenDecapitations, a dead bandit's 3D). Whether this mod leaves such a slot in its actors' 3D
	// is not known. This check walks each 3D the same way (every level, not 3), reads a pointer only after VirtualQuery says the
	// memory is readable, never writes, calls nothing but AsNode() on an object whose table lies in a loaded module, and logs any
	// broken child slot with its path. One actor per Debug.fTreeCheckInterval (0.5 s; v49h67 0.1 s), round robin: this mod's actors, then other dead actors within 4096 u.
	namespace
	{
		struct TcMem
		{
			struct Region
			{
				std::uintptr_t lo{ 0 }, hi{ 0 };
				bool ok{ false };
			};
			std::vector<Region> regions;   // per walk only (memory can change between frames)

			bool Readable(std::uintptr_t a_at, std::size_t a_len)
			{
				if (a_at < 0x10000 || a_at + a_len < a_at || a_at + a_len > 0x7FFFFFFF0000ull) {
					return false;
				}
				std::uintptr_t at = a_at;
				const std::uintptr_t end = a_at + a_len;
				while (at < end) {
					const Region* hit = nullptr;
					for (const auto& r : regions) {
						if (at >= r.lo && at < r.hi) {
							hit = &r;
							break;
						}
					}
					if (!hit) {
						MEMORY_BASIC_INFORMATION mbi{};
						if (::VirtualQuery(reinterpret_cast<const void*>(at), &mbi, sizeof(mbi)) != sizeof(mbi) || mbi.RegionSize == 0) {
							return false;
						}
						const auto lo = reinterpret_cast<std::uintptr_t>(mbi.BaseAddress);
						const bool ok = mbi.State == MEM_COMMIT && !(mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD)) &&
						                (mbi.Protect & (PAGE_READONLY | PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY));
						regions.push_back({ lo, lo + mbi.RegionSize, ok });
						hit = &regions.back();
					}
					if (!hit->ok) {
						return false;
					}
					at = hit->hi;
				}
				return true;
			}

			template <class T>
			bool Read(std::uintptr_t a_at, T& a_out)
			{
				if (!Readable(a_at, sizeof(T))) {
					return false;
				}
				std::memcpy(&a_out, reinterpret_cast<const void*>(a_at), sizeof(T));
				return true;
			}

			std::string Name(std::uintptr_t a_obj)   // NiObjectNET::name (BSFixedString at +0x10)
			{
				std::uintptr_t p = 0;
				if (!Read(a_obj + 0x10, p) || !p) {
					return "<unnamed>";
				}
				std::string s;
				for (std::size_t i = 0; i < 64; ++i) {
					char c = 0;
					if (!Read(p + i, c)) {
						return s + "<unreadable>";
					}
					if (!c) {
						break;
					}
					s += c;
				}
				return s.empty() ? std::string("<unnamed>") : s;
			}
		};

		std::unordered_map<std::uintptr_t, std::string> g_tcTables;   // object table -> "module+offset" ("" = in no module)

		const std::string& TcTable(std::uintptr_t a_vt)
		{
			if (auto it = g_tcTables.find(a_vt); it != g_tcTables.end()) {
				return it->second;
			}
			if (g_tcTables.size() > 4096) {
				g_tcTables.clear();
			}
			return g_tcTables.emplace(a_vt, ModuleAt(a_vt)).first->second;
		}

		struct TcFind
		{
			std::string kind, path, detail;
			std::uintptr_t parent{ 0 }, value{ 0 };
			std::uint32_t slot{ 0 }, cap{ 0 }, size{ 0 };
		};

		struct TcWalk
		{
			static constexpr int kMaxNodes = 20000;
			TcMem mem;
			int nodes{ 0 }, slots{ 0 };
			bool capped{ false };
			std::vector<std::uintptr_t> stack;
			std::unordered_set<std::uintptr_t> seen;
			std::vector<TcFind> finds;

			std::string Path()
			{
				std::string s;
				for (auto n : stack) {
					s += (s.empty() ? "" : " > ") + std::format("'{}'", mem.Name(n));
				}
				return s;
			}

			void Add(std::string a_kind, std::uintptr_t a_parent, std::uint32_t a_slot, std::uint32_t a_cap, std::uint32_t a_size, std::uintptr_t a_value, std::string a_detail)
			{
				if (finds.size() >= 16) {
					return;
				}
				finds.push_back({ std::move(a_kind), Path(), std::move(a_detail), a_parent, a_value, a_slot, a_cap, a_size });
			}

			// a_node: an object already checked (readable, table in a module, ref count sane)
			void Node(std::uintptr_t a_node, int a_depth)
			{
				if (++nodes > kMaxNodes || a_depth > 64) {
					capped = true;
					return;
				}
				auto* obj = reinterpret_cast<RE::NiAVObject*>(a_node);
				if (!obj->AsNode()) {
					return;
				}
				std::uintptr_t data = 0;
				std::uint16_t cap = 0, size = 0;
				if (!mem.Read(a_node + 0x118, data) || !mem.Read(a_node + 0x120, cap) || !mem.Read(a_node + 0x124, size)) {
					stack.push_back(a_node);
					Add("the node's child array header cannot be read", a_node, 0, 0, 0, 0, {});
					stack.pop_back();
					return;
				}
				if (cap == 0) {
					return;
				}
				stack.push_back(a_node);
				if (!data || !mem.Readable(data, static_cast<std::size_t>(cap) * 8)) {
					Add("the child array itself is unreadable", a_node, 0, cap, size, data, {});
					stack.pop_back();
					return;
				}
				for (std::uint32_t i = 0; i < cap; ++i) {
					std::uintptr_t c = 0;
					std::memcpy(&c, reinterpret_cast<const void*>(data + i * 8), 8);
					if (!c) {
						continue;
					}
					++slots;
					if ((c & 7) || c < 0x10000 || c > 0x7FFFFFFF0000ull) {
						Add("GARBAGE POINTER (misaligned / outside user memory)", a_node, i, cap, size, c, {});
						continue;
					}
					if (!mem.Readable(c, 0x40)) {
						Add("POINTER TO UNREADABLE MEMORY", a_node, i, cap, size, c, {});
						continue;
					}
					std::uintptr_t vt = 0, parent = 0;
					std::uint32_t rc = 0;
					mem.Read(c, vt);
					mem.Read(c + 0x8, rc);
					mem.Read(c + 0x30, parent);
					const std::string& tbl = TcTable(vt);
					if (tbl.empty()) {
						Add("OBJECT TABLE IN NO MODULE (freed or overwritten object)", a_node, i, cap, size, c, std::format("table {:X}, ref count {}", vt, rc));
						continue;
					}
					if (rc == 0 || rc > 1000000) {
						Add(rc == 0 ? "REF COUNT 0 (a freed object still listed)" : "REF COUNT ABSURD", a_node, i, cap, size, c,
							std::format("'{}' {} ref count {}", mem.Name(c), tbl, rc));
						continue;
					}
					if (parent != a_node) {
						Add("PARENT MISMATCH (the child names another parent)", a_node, i, cap, size, c,
							std::format("'{}' {} ref count {} names parent {:X}{}", mem.Name(c), tbl, rc, parent,
								parent && mem.Readable(parent, 0x40) ? std::format(" '{}'", mem.Name(parent)) : std::string()));
						continue;
					}
					if (seen.insert(c).second) {
						Node(c, a_depth + 1);
					}
				}
				stack.pop_back();
			}
		};

		struct TcStats
		{
			Clock::time_point since{};
			int walks{ 0 }, oursWalks{ 0 }, otherWalks{ 0 }, nodes{ 0 }, slots{ 0 }, capped{ 0 };
			int brokenOurs{ 0 }, brokenOther{ 0 };
			double ms{ 0.0 }, maxMs{ 0.0 };
			std::set<RE::FormID> oursSeen, otherSeen;
		};
		TcStats g_tc;
		Clock::time_point g_tcNext{};
		std::size_t g_tcCursor{ 0 };
		std::unordered_map<std::string, int> g_tcLogged;   // one line per broken slot (actor + parent + slot + value)
	}

	void Splitter::TickTreeCheck()
	{
		if (!Settings::Get().treeCheck) {
			return;
		}
		const auto now = Clock::now();
		if (now < g_tcNext) {
			return;
		}
		g_tcNext = now + std::chrono::duration_cast<Clock::duration>(std::chrono::duration<float>(std::clamp(Settings::Get().treeCheckInterval, 0.05f, 10.0f)));   // [v49h68] 0.5 s (was 0.1)
		HangWatch::Scope hw("Splitter::TickTreeCheck (read-only 3D walk)");
		if (g_tc.since == Clock::time_point{}) {
			g_tc.since = now;
		}

		struct Item
		{
			RE::NiPointer<RE::Actor> a;
			std::string role;
			bool ours{ true };
		};
		std::vector<Item> items;
		std::unordered_set<RE::FormID> ours;
		auto add = [&](RE::NiPointer<RE::Actor> a_a, std::string a_role) {
			if (a_a && ours.insert(a_a->GetFormID()).second) {
				items.push_back({ std::move(a_a), std::move(a_role), true });
			}
		};
		auto addRef = [&](RE::TESObjectREFR* a_r, std::string a_role) {
			if (auto* a = a_r ? a_r->As<RE::Actor>() : nullptr) {
				add(RE::NiPointer<RE::Actor>(a), std::move(a_role));
			}
		};
		for (auto& a : _active) {
			if (a.upper) {
				add(a.upper->actor.get(), std::format("upper half (victim) #{}", a.id));
			}
			auto c = a.copy.get();
			addRef(c.get(), std::format("{} #{}", a.pdaHeld ? "lower half copy (PDA)" : "lower half copy", a.id));
		}
		for (auto& j : _jobs) {
			add(j->victim.get(), std::format("victim of split job #{}", j->id));
			auto c = j->copy.get();
			addRef(c.get(), std::format("copy of split job #{}", j->id));
		}
		for (auto& c : _corpses) {
			if (c.upper) {
				add(c.upper->actor.get(), "kept corpse half");
			}
		}
		for (auto& s : _stabs) {
			add(s.victim.get(), std::format("stab #{}", s.id));
		}
		for (auto& l : _leftovers) {
			addRef(RE::TESForm::LookupByID<RE::TESObjectREFR>(l.id), "copy from a save (leftover)");
		}
		for (auto& r : _corpseRemovals) {
			addRef(RE::TESForm::LookupByID<RE::TESObjectREFR>(r.id), std::format("upper half being removed #{}", r.splitId));
		}
		auto* player = RE::PlayerCharacter::GetSingleton();
		if (auto* pl = RE::ProcessLists::GetSingleton(); pl && player) {
			const auto pp = player->GetPosition();
			for (auto& h : pl->highActorHandles) {
				auto a = h.get();
				if (!a || !a->IsDead() || ours.contains(a->GetFormID()) || a->GetPosition().GetDistance(pp) > 4096.0f) {
					continue;
				}
				items.push_back({ std::move(a), "other dead actor (not this mod's)", false });
			}
		}

		if (!items.empty()) {
			auto& it = items[g_tcCursor++ % items.size()];
			auto* root = it.a ? it.a->Get3D() : nullptr;
			if (root) {
				const auto t0 = std::chrono::steady_clock::now();
				TcWalk w;
				const auto r = reinterpret_cast<std::uintptr_t>(root);
				w.seen.insert(r);
				w.Node(r, 0);
				const double ms = MsBetween(t0, std::chrono::steady_clock::now());
				++g_tc.walks;
				(it.ours ? g_tc.oursWalks : g_tc.otherWalks) += 1;
				(it.ours ? g_tc.oursSeen : g_tc.otherSeen).insert(it.a->GetFormID());
				g_tc.nodes += w.nodes;
				g_tc.slots += w.slots;
				g_tc.capped += w.capped ? 1 : 0;
				g_tc.ms += ms;
				g_tc.maxMs = std::max(g_tc.maxMs, ms);
				for (auto& f : w.finds) {
					const auto key = std::format("{:08X}|{:X}|{}|{:X}", it.a->GetFormID(), f.parent, f.slot, f.value);
					auto& seenN = g_tcLogged[key];
					if (++seenN > 1) {
						continue;   // already logged; the summary counts it again
					}
					(it.ours ? g_tc.brokenOurs : g_tc.brokenOther) += 1;
					logger::warn("[TreeCheck] BROKEN CHILD SLOT in {} {:08X} '{}' ({}{}{}{}) | 3D root '{}' rc {}: {} | path {} > slot {} of {} (size {}) | value {:X}{}",
						it.role, it.a->GetFormID(), it.a->GetName(), it.a->IsDead() ? "dead" : "alive", it.a->IsDisabled() ? ", disabled" : "",
						it.a->IsDeleted() ? ", DELETED" : "", it.a->GetParentCell() ? "" : ", no cell", root->name.c_str(), static_cast<std::uint32_t>(root->_refCount),
						f.kind, f.path, f.slot, f.cap, f.size, f.value, f.detail.empty() ? std::string() : " | " + f.detail);
				}
				if (g_tcLogged.size() > 2000) {
					g_tcLogged.clear();
				}
			}
		}

		const double span = std::chrono::duration<double>(now - g_tc.since).count();
		if (span >= 30.0) {
			if (g_tc.walks > 0) {
				logger::info("[TreeCheck] last {:.0f} s: {} walk(s) - {} of this mod's actors ({} actors), {} of other dead actors ({} actors) | {} nodes, {} child slots{} | "
							 "broken slots: {} | walk avg {:.3f} ms, max {:.2f} ms (read only)",
					span, g_tc.walks, g_tc.oursWalks, g_tc.oursSeen.size(), g_tc.otherWalks, g_tc.otherSeen.size(), g_tc.nodes, g_tc.slots,
					g_tc.capped ? std::format(" ({} walk(s) stopped at the node cap)", g_tc.capped) : std::string(),
					g_tc.brokenOurs + g_tc.brokenOther ? std::format("{} new in this mod's actors, {} new in other actors", g_tc.brokenOurs, g_tc.brokenOther) : std::string("none"),
					g_tc.ms / g_tc.walks, g_tc.maxMs);
			}
			g_tc = TcStats{};
			g_tc.since = now;
		}
	}

	// ---------------------------------------------------------------- [v49h25] Player Death Aftermath bridge
	int Splitter::PdaHoldScan(std::vector<std::pair<RE::FormID, RE::FormID>>* a_out)
	{
		int held = 0;
		auto* player = RE::PlayerCharacter::GetSingleton();
		for (auto& a : _active) {
			if (!a.upper || a.upper->plane.sagittal || a.upper->stab) {
				continue;   // horizontal splits only (the user's request: the upper / lower halves)
			}
			auto up = a.upper->actor.get();
			auto lo = a.copy.get();
			auto* loA = lo ? lo->As<RE::Actor>() : nullptr;
			if (!up || !loA) {
				continue;
			}
			const bool isPlayer = up.get() == player;
			if (!isPlayer && !IsFollower(up.get())) {
				continue;
			}
			if (!a.pdaHeld) {
				a.pdaHeld = true;
				a.layDone = true;
				a.guardUntil = Clock::now();
				a.spinUntil = Clock::now();
				a.launchUntil = Clock::now();
				// the copy must take part in the game's AI again (SexLab moves and animates it; an actor with AI off stays frozen)
				if (!loA->IsAIEnabled()) {
					loA->EnableAI(true);
				}
				logger::info("[PDA] split #{} held for Player Death Aftermath: upper {:08X} ({}) | lower copy {:08X} - this mod's ragdoll guard, impulse / spin / "
							 "launch caps, lay-down push, armour mirror and clean-up leave the pair; the cut, organs and blood stay",
					a.id, up->GetFormID(), isPlayer ? "player" : "follower", loA->GetFormID());
			}
			++held;
			if (a_out) {
				a_out->emplace_back(up->GetFormID(), loA->GetFormID());
			}
		}
		return held;
	}

	void Splitter::PdaReleaseAll(const char* a_why)
	{
		for (auto& a : _active) {
			if (a.pdaHeld) {
				// [v49h34] a lower half PDA's ending put on its own stake stays held (no clean-up, no guards / lay-down push on the stake)
				if (auto c = a.copy.get(); c && PDABridge::IsStaked(c->GetFormID())) {
					logger::info("[PDA] split #{} kept: its lower half {:08X} is on its own stake ({})", a.id, c->GetFormID(), a_why);
					continue;
				}
				a.pdaHeld = false;
				a.expire = std::max(a.expire, Clock::now() + std::chrono::seconds(60));
				logger::info("[PDA] split #{} released ({})", a.id, a_why);
			}
		}
	}

	// [v49h49t] the same choice PdaRejoinScan makes, without joining
	int Splitter::PdaSagPending() const
	{
		if (!Settings::Get().pdaSagRejoin) return 0;
		auto* player = RE::PlayerCharacter::GetSingleton();
		int n = 0;
		for (const auto& a : _active) {
			if (!a.upper || !a.upper->plane.sagittal || a.upper->stab) continue;
			auto victim = a.upper->actor.get();
			if (victim && (victim.get() == player || IsFollower(victim.get()))) ++n;
		}
		return n;
	}

	int Splitter::PdaRejoinScan(std::vector<std::pair<RE::FormID, std::string>>* a_out)
	{
		auto& cfg = Settings::Get();
		if (!cfg.pdaSagRejoin) {
			return 0;
		}
		auto* player = RE::PlayerCharacter::GetSingleton();
		int joined = 0;
		for (std::size_t i = 0; i < _active.size();) {
			auto& a = _active[i];
			if (!a.upper || !a.upper->plane.sagittal || a.upper->stab) {
				++i;
				continue;
			}
			auto victim = a.upper->actor.get();
			if (!victim || (victim.get() != player && !IsFollower(victim.get()))) {
				++i;
				continue;
			}
			const RE::FormID vid = victim->GetFormID();
			auto copyRef = a.copy.get();
			auto* copy = copyRef ? copyRef->As<RE::Actor>() : nullptr;
			const RE::FormID cid = copy ? copy->GetFormID() : 0;
			std::string rep;
			// 1) the organs with physics off both halves: the half-brains torn loose (they fall on their cut face), bowel ropes and the
			//    sagging stomach halves to the cell (Geo::DropOrgans, the horizontal bridge's fall)
			//    [v49h49t] user 18:14: every organ half but the uterus (PDA.sDropOrgans; the diaphragm taken away, PDA.sDeleteOrgans)
			rep += "brain: " + Geo::ReleaseSagForRejoin(victim.get());
			if (copy) rep += " / " + Geo::ReleaseSagForRejoin(copy);
			if (cfg.pdaDropOrgans) {
				rep += " | organs " + (Geo::OrgansDropped(vid) ? std::string("already dropped") : Geo::DropOrgans(victim.get(), true));
				if (copy) rep += " / copy " + (Geo::OrgansDropped(cid) ? std::string("already dropped") : Geo::DropOrgans(copy, true));
				if (copy) Geo::LinkDroppedOrgans(cid, vid);   // [v49h49w] the copy goes: its dropped bowel belongs to the victim's (slit-belly) body
			}
			// 2) the other half goes (joints back first)
			if (copyRef) {
				DeleteCopy(copyRef.get(), a.copyRagdoll);
			}
			a.lower.reset();
			a.colonRim.reset();
			// 3) the victim whole again: its own partitions / shapes back, our added meshes off, its ragdoll bodies as before the split
			RestoreVictim(a.upper, a.victimRagdoll, "PDA: the halves joined");
			logger::info("[PDA] split #{} (midsagittal) joined back for PDA: {:08X} ({}) whole again, copy {:08X} removed | {}", a.id, vid,
				victim.get() == player ? "player" : "follower", cid, rep);
			_active.erase(_active.begin() + static_cast<std::ptrdiff_t>(i));
			++joined;
			if (a_out) {
				a_out->emplace_back(vid, rep);
			}
		}
		if (joined > 0) {
			_hasWork = true;
		}
		return joined;
	}

	void Splitter::RunCleanup()
	{
		auto& cfg = Settings::Get();
		const auto now = Clock::now();
		// [EXTRA] time limit + max count of split corpses alive at once.
		// The victim keeps its upper-half cut (it is a corpse); only the lower-half copy is removed.
		auto* player = RE::PlayerCharacter::GetSingleton();
		// [v11 11/30] WhoFades #1 (game 10:13:49): the 9th split of a battle deleted the 1st lower half in front of the player 0.11 s
		// after it started (iMaxActiveSplits 8, the over-limit path skipped the player-distance rule) - the "lower half slowly
		// vanishes" the user saw. Over the limit now the oldest copy the player is NOT near goes; only past twice the limit the
		// oldest goes regardless.
		auto nearPlayer = [&](const Active& a_a) {
			auto copy = a_a.copy.get();
			return copy && copy->Get3D() && player && copy->GetPosition().GetDistance(player->GetPosition()) < cfg.cleanupMinDistance;
		};
		// [v49h73] user 12/25 09:10 (photos: a whole, unlootable body of a bandit lying next to his cut upper half; one midline half gone
		// after a trip away and back; the v49h72 build): log 09:00:06-09:02:32 - while the player was away the game let the unloaded
		// references go: every created copy of the cell ('lower#4 gone' 09:01:01 - all but the unique NPC's) and the victim 000E5F72 (a
		// placed reference that is not persistent). Back in the cell at 09:02:32 the game had made them again from the save data under
		// the same form ids ('[Stump] FF0027E4 / FF0027E0 / FF0027AE / FF002807 / FF00280A' at 09:02:32.75) - WHOLE, and no split knew
		// them (the handles of this mod were dead): the clean-up's delete found nothing, the copies stayed whole (the activation hook
		// keeps them from being looted: "no victim any more"). Since copies are created actors this was so in every build since the
		// first field trips - not something the optimisation patches did. v49h72 cleaned such a pair up at once and cut only the victim
		// again ("one half gone"). Now the pair is put back in the restore list as it is after a save load (both form ids, the cut,
		// the organ scenario) and cut again as a pair when its cell brings both back (TryRestore - the load path, both halves).
		for (std::size_t i = 0; i < _active.size();) {
			// at most 48 splits wait for their cell (a long trip through many fights): past that the clean-up below takes them as before
			// (the upper half queued as a corpse, the copy removed when it comes back)
			if (PairLeftMemory(_active[i]) && std::count_if(_restores.begin(), _restores.end(), [](const SavedSplit& r) { return r.waitAbsent; }) < 48) {
				ParkLostPair(_active[i], "the game let its unloaded references go");
				_active.erase(_active.begin() + static_cast<std::ptrdiff_t>(i));
			} else {
				++i;
			}
		}
		while (!_active.empty()) {
			const int n = static_cast<int>(_active.size());
			const bool tooMany = n > cfg.maxActiveSplits;
			const bool hardCap = n > cfg.maxActiveSplits * 2;
			std::size_t pick = _active.size();
			const char* why = "";
			{
				// [v49h25] a pair held for Player Death Aftermath is never removed (PDA still uses the lower half)
				std::size_t first = 0;
				while (first < _active.size() && (_active[first].pdaHeld || KeepPairAtCleanup(_active[first]))) {   // [v49h48l] kept pairs too
					++first;
				}
				if (first == _active.size()) {
					break;
				}
				if (hardCap) {
					pick = first, why = "over twice the limit";
				} else if (tooMany) {
					for (std::size_t i = first; i < _active.size(); ++i) {
						if (!_active[i].pdaHeld && !KeepPairAtCleanup(_active[i]) && !nearPlayer(_active[i])) {
							pick = i, why = "over the limit, away from the player";
							break;
						}
					}
				}
				if (pick == _active.size()) {
					auto& f = _active[first];
					if (f.expire > now || nearPlayer(f)) {
						break;   // [+] never vanish in front of the player: wait until the player is away (or the copy unloaded)
					}
					pick = first, why = "time limit";
				}
			}
			auto& f = _active[pick];
			logger::info("[Cleanup] split #{} lower half removed ({}, {} splits kept, limit {})", f.id, why, n, cfg.maxActiveSplits);
			if (auto copy = f.copy.get()) {
				DeleteCopy(copy.get(), f.copyRagdoll);
			} else if (f.copyId != 0) {
				AddOrphanCopy(f.copyId, f.copyBase, "its split was cleaned up while the game had let it go");   // [v49h73] removed when it shows up
			}
			// [v49h48l] user 12/16 19:18: the upper half goes with it (hands emptied + belongings in a satchel now, disabled a moment later)
			if (cfg.cleanupRemovesUpper && f.upper) {
				RemoveUpperAtCleanup(f, why);
			}
			// the victim stays cut; remember how to undo it in case a save is loaded while this 3D still exists
			if (f.upper) {
				if (!f.upper->actor.get() && f.victimId != 0) {
					// [v49h72] its reference left memory: the cut belonged to a 3D that is gone (dropped like the oldest corpse below);
					// the reference comes back whole with its cell - cut again as a corpse then
					const auto plane = f.upper->plane;
					const auto sc = f.upper->organScenario;
					RestoreVictim(f.upper, f.victimRagdoll, "clean-up (its reference left memory)");   // our nodes kept 30 s (Grave), records dropped
					QueueCorpseRestore(f.victimId, plane, sc, "its reference left memory before the clean-up");
				} else {
					Corpse k{ std::move(f.upper), std::move(f.victimRagdoll) };
					k.victimId = f.victimId;   // [v49h72]
					_corpses.push_back(std::move(k));
					while (_corpses.size() > 16) {
						_corpses.pop_front();  // oldest: long unloaded in practice, its 3D is gone
					}
				}
			}
			_active.erase(_active.begin() + static_cast<std::ptrdiff_t>(pick));
		}
	}

	// ---------------------------------------------------------------- [v49h72] kept upper halves watched like live halves
	// user 12/25 08:22 (photos 08:17-08:18: a field bandit's upper half shown whole - legs back - once its fur armour was taken; a
	// woman bandit the same; "세이브 로드한 뒤, 혹은 다른 지역으로 이동하고나서 다시 돌아오고 장비를 벗기면 분리되었던 부분이 다시 붙어있고").
	// Log 08:08:51: the clean-up's time limit took the lower halves while the player was away; the upper halves of placed persistent
	// references stay (RemoveUpperAtCleanup) and became 'corpses'. Cut again after the next load at 08:17:09 (RestoreCorpse), then
	// '털가죽 방어구' taken from 000E5F73 at 08:18:04 and from 400452BC at 08:18:22 - the game built the naked body and nothing cut it:
	// a corpse was never watched (Geo::Watch ran for live pairs only, since the corpses were kept - not something the optimisation
	// patches changed). Now each corpse is watched as the upper half of a live split: a rebuilt / new shape (unequip) is cut again in
	// place (Geo::Watch, the live halves' own path); a new 3D in this session (cell left and entered again) and a reference the game
	// let go (handle dead) go through the restore path - ragdoll severed again, cut where it lies (RestoreCorpse), as after a load.
	bool Splitter::PairLeftMemory(const Active& a_a) const
	{
		if (!Settings::Get().waitAbsentVictims || a_a.pdaHeld || !a_a.upper) {
			return false;
		}
		auto v = a_a.upper->actor.get();
		auto c = a_a.copy.get();
		const bool victimLost = !v && a_a.victimId != 0 && (a_a.victimId >> 24) != 0xFF;   // a created victim (FF): its id may be reused - as before
		const bool copyLost = !c && a_a.copyId != 0;
		if (!v && !victimLost) {
			return false;
		}
		if (!victimLost && !copyLost) {
			return false;
		}
		if (v && SceneUtil::Body3D(v.get())) {
			return false;   // the victim is here with its 3D: a copy gone in front of the player - left to the clean-up as before
		}
		return true;
	}

	// [v49h73] see RunCleanup: the pair goes back to the restore list exactly as OnSave writes it (no pose - the bodies the cell brings
	// back lie as the game puts them); what this mod had on the old 3D is dropped (our nodes kept 30 s, see Geo Grave)
	void Splitter::ParkLostPair(Active& a_a, const char* a_why)
	{
		SavedSplit e;
		e.kind = SavedSplit::kPair;
		e.id = a_a.id;
		e.victim = a_a.victimId;
		e.copy = a_a.copyId;
		e.copyBase = a_a.copyBase;
		if (a_a.upper) {
			e.plane = a_a.upper->plane;
			e.organScenario = a_a.upper->organScenario;
		}
		e.lowerOwnBody = a_a.lower && !a_a.lower->sources;
		e.bellyKeep = a_a.bellyFollowKeep;
		e.bellyFloor = a_a.bellyFollowFloor;
		e.poolSet = a_a.poolSet;
		e.upPoolSet = a_a.upPool.set;
		e.waitAbsent = true;
		e.waitPair = true;
		auto v = a_a.upper ? a_a.upper->actor.get() : RE::NiPointer<RE::Actor>{};
		auto c = a_a.copy.get();
		const std::string state = std::format("victim {:08X} {} | copy {:08X} {}", a_a.victimId, v ? "in memory (no 3D)" : "let go", a_a.copyId, c ? "in memory" : "let go");
		RestoreVictim(a_a.upper, a_a.victimRagdoll, "in-session (its pair left memory)");
		if (c) {
			// the copy is still this object (only its victim was let go): whole again and hidden, cut again with its victim
			if (a_a.lower) {
				Geo::Restore(*a_a.lower);
			}
			SceneUtil::RestoreRagdoll(a_a.copyRagdoll, c->Get3D());
			if (auto* c3 = c->Get3D(); c3 && !c3->GetAppCulled()) {
				c3->SetAppCulled(true);   // a whole copy must not be seen until it is a lower half again
			}
		}
		a_a.lower.reset();   // a copy let go: its records dropped with the old object, as the clean-up always did
		if (e.copy != 0) {
			_copies.insert(e.copy);   // still ours (co-save 'CPYS')
		}
		_processed.insert(e.victim);
		for (auto it = _restores.begin(); it != _restores.end(); ++it) {
			if (it->victim == e.victim) {
				_restores.erase(it);   // an older entry of the same victim (a corpse) gives way to the pair
				break;
			}
		}
		_restores.push_back(std::move(e));
		_hasWork = true;
		logger::info("[Restore] split #{} ({}): {} - back in the restore list as a pair, cut again (both halves) when its cell brings them back", a_a.id, state, a_why);
	}

	bool Splitter::AddOrphanCopy(RE::FormID a_id, RE::FormID a_base, const char* a_why, bool a_quiet)
	{
		if (a_id == 0 || (a_id >> 24) != 0xFF) {
			return false;
		}
		for (const auto& r : _restores) {
			if (r.copy == a_id) {
				return false;   // a pair still waits for it
			}
		}
		if (_orphanCopies.size() >= 256 && !_orphanCopies.contains(a_id)) {
			if (!a_quiet) logger::info("[Cleanup] copy {:08X}: {} - not remembered (256 already wait)", a_id, a_why);
			return false;
		}
		_orphanCopies[a_id] = a_base;
		_hasWork = true;
		if (!a_quiet) logger::info("[Cleanup] copy {:08X} (base {:08X}): {} - removed as soon as the game brings it back", a_id, a_base, a_why);
		return true;
	}

	// [v49h73] a copy no split tracks any more that the game brings back with its cell (whole): hidden and removed the safe way (as a
	// leftover of a load: culled now, deleted once its 3D / graph are built). Only a dead created actor of the copy's base (base not
	// known - a save of an older build: a dead created actor of a real, non-generated NPC base) - anything else under that id is
	// left alone and forgotten.
	void Splitter::TickOrphanCopies()
	{
		if (_orphanCopies.empty()) {
			return;
		}
		const auto now = Clock::now();
		if (now < _orphanCheckAt) {
			return;
		}
		_orphanCheckAt = now + std::chrono::seconds(1);
		auto* ui = RE::UI::GetSingleton();
		if (ui && ui->IsMenuOpen(RE::LoadingMenu::MENU_NAME)) {
			return;
		}
		for (auto it = _orphanCopies.begin(); it != _orphanCopies.end();) {
			const RE::FormID id = it->first;
			auto* a = RE::TESForm::LookupByID<RE::Actor>(id);
			if (!a) {
				++it;   // not in memory now
				continue;
			}
			const bool inUse = std::any_of(_active.begin(), _active.end(), [&](const Active& x) { return x.copyId == id; }) ||
			                   std::any_of(_restores.begin(), _restores.end(), [&](const SavedSplit& r) { return r.copy == id; }) ||
			                   std::any_of(_leftovers.begin(), _leftovers.end(), [&](const Leftover& l) { return l.id == id; });
			if (inUse || a->IsDeleted() || a->IsPlayerRef()) {
				it = _orphanCopies.erase(it);
				continue;
			}
			const auto* b = a->GetBaseObject();
			const bool baseOk = it->second != 0 ? (b && b->GetFormID() == it->second) : (b && !b->IsDynamicForm());
			if (!baseOk || !a->IsDead()) {
				logger::info("[Cleanup] copy {:08X}: back in memory but not our copy ({}{}) - left alone, forgotten", id, baseOk ? "" : "another base", a->IsDead() ? "" : " alive");
				it = _orphanCopies.erase(it);
				continue;
			}
			if (auto* r3 = a->Get3D(); r3 && !r3->GetAppCulled()) {
				r3->SetAppCulled(true);
			}
			a->SetActivationBlocked(true);   // [v49h74] its items are copies of another body's: never looted, not even in the second before it goes
			SceneUtil::KeepCreated(a, "copy its cell brought back, no split left");   // the same rule as every copy (v49h36)
			_leftovers.push_back({ id, {} });
			_copies.erase(id);
			logger::info("[Cleanup] copy {:08X} '{}': the game brought it back (whole) with its cell - hidden now, removed once it is built", id, a->GetDisplayFullName());
			it = _orphanCopies.erase(it);
		}
	}

	void Splitter::QueueCorpseRestore(RE::FormID a_victim, const Geo::PlaneParams& a_plane, std::int32_t a_scenario, const char* a_why)
	{
		if (a_victim == 0) {
			return;
		}
		for (const auto& r : _restores) {
			if (r.victim == a_victim) {
				logger::info("[Restore] corpse {:08X}: {} - already waiting to be cut again", a_victim, a_why);
				return;
			}
		}
		const auto waiting = std::count_if(_restores.begin(), _restores.end(), [](const SavedSplit& r) { return r.waitAbsent; });
		if (waiting >= 32) {
			logger::info("[Restore] corpse {:08X}: {} - not queued (32 corpses already wait for their cell)", a_victim, a_why);
			return;
		}
		SavedSplit e;
		e.kind = SavedSplit::kCorpse;
		e.victim = a_victim;
		e.plane = a_plane;
		e.organScenario = a_scenario;
		_restores.push_back(std::move(e));
		_hasWork = true;
		logger::info("[Restore] corpse {:08X}: {} - cut again as a corpse where it lies once its 3D is built", a_victim, a_why);
	}

	void Splitter::WatchCorpses()
	{
		if (!Settings::Get().watchCorpses || _corpses.empty()) {
			return;
		}
		for (auto it = _corpses.begin(); it != _corpses.end();) {
			if (!it->upper) {
				++it;
				continue;
			}
			auto v = it->upper->actor.get();
			if (!v) {
				if (Settings::Get().waitAbsentVictims && it->victimId != 0 && (it->victimId >> 24) != 0xFF) {
					// the game let the reference go with its cell: the cut belonged to a 3D that is gone (dropped like the oldest corpse
					// always was); it comes back whole - cut again then
					const auto id = it->victimId;
					const auto plane = it->upper->plane;
					const auto sc = it->upper->organScenario;
					RestoreVictim(it->upper, it->victimRagdoll, "corpse (its reference left memory)");   // our nodes kept 30 s (Grave), records dropped
					it = _corpses.erase(it);
					QueueCorpseRestore(id, plane, sc, "its reference left memory (cell unloaded)");
				} else {
					++it;   // a created actor (FF): its form id may be another actor's later - left as before
				}
				continue;
			}
			if (v->IsDeleted() || v->IsDisabled() || !v->IsDead()) {
				++it;
				continue;
			}
			auto* root = SceneUtil::Body3D(v.get());
			if (!root) {
				++it;   // unloaded for now: looked at again when it is back
				continue;
			}
			if (it->upper->root && root != it->upper->root) {
				// a new 3D in this session: the whole body is drawn again and its ragdoll is whole again
				const auto id = v->GetFormID();
				const auto plane = it->upper->plane;
				const auto sc = it->upper->organScenario;
				RestoreVictim(it->upper, it->victimRagdoll, "corpse (a new 3D in this session)");   // old records dropped (3D root changed)
				it = _corpses.erase(it);
				QueueCorpseRestore(id, plane, sc, "a new 3D (its cell was left and entered again)");
				continue;
			}
			// [v49h73] user 12/25 09:10 (photo: a midline half standing upright, its leg in the ground): a corpse cut again after a load
			// can keep the gravity 0 its visible bodies had while parked for the load (GuardPhysics gives it back on pairs only) - it
			// then stands where the restore left it. Given back as on a pair: every tick for the first 600, then every 30th
			if (it->victimRagdoll.root.get() == root && (it->gravityChecks < 600 || (it->gravityChecks % 30) == 0)) {
				const int g = SceneUtil::EnsureVisibleGravity(it->victimRagdoll);
				if (g > 0 && it->gravityFixed < 3) {
					++it->gravityFixed;
					logger::info("[Physics] corpse {:08X}: {} visible bod{} had no gravity - given back", v->GetFormID(), g, g == 1 ? "y" : "ies");
				}
			}
			++it->gravityChecks;
			Geo::Watch(*it->upper);   // a rebuilt / new shape (an item taken off) -> cut again in place, as on a live half
			++it;
		}
	}

	// ---------------------------------------------------------------- [v49h48l] the clean-up takes the upper half too
	// User 12/16 19:18: "하체만 사라지게 하지말고 정리할때 해당 하체바디를 가졌던 npc의 상체 바디도 같이 사라지게" - a lone upper half left
	// after its lower half was cleaned up looks odd. A pair whose NPC must keep its body (a quest alias, a unique or persistent NPC,
	// a follower) is not cleaned up at all - both halves stay. Belongings: "시체가 있던 자리에 동전 주머니 같은 오브젝트" - a satchel.

	bool Splitter::KeepPairAtCleanup(Active& a_a)
	{
		if (!Settings::Get().cleanupRemovesUpper) {
			return false;   // the old clean-up (lower half only) - looked at again if the option is turned back on
		}
		if (a_a.keepChecked) {
			return a_a.keepPair;
		}
		a_a.keepChecked = true;
		RE::NiPointer<RE::Actor> v;
		if (a_a.upper) {
			v = a_a.upper->actor.get();
		}
		if (!v) {
			return false;
		}
		// (game 12/16 21:46: every created arena bandit carries the persistent flag - the engine's, not a sign of importance; a pair
		//  kept for it would never be cleaned up and splits would pile up. A placed persistent reference is handled in
		//  RemoveUpperAtCleanup: its upper half stays, the old clean-up.)
		const char* why = nullptr;
		if (v->IsPlayerRef()) {
			why = "the player";
		} else if (v->IsPlayerTeammate()) {
			why = "a follower";
		} else if (v->extraList.HasType(RE::ExtraDataType::kAliasInstanceArray)) {
			why = "held by a quest alias";
		} else if (auto* npc = v->GetActorBase(); npc && npc->IsUnique()) {
			why = "a unique NPC";
		} else if (Settings::Get().cleanupKeepPersistentPairs && (v->GetFormID() >> 24) != 0xFF && v->IsPersistent()) {
			// [v49h74] user 12/25 14:51 ("몇몇 시체는 하체가 사라져 있었는데"): log 14:07:11 - leaving Fort Greymoor, the time-limit clean-up took
			// the lower halves of 8 splits and kept every upper half: all were persistent references placed by a plugin (Skyrim.esm
			// 000E5F72-77, Full Random NPC Pack 400452BA / 4005461F), which RemoveUpperAtCleanup never takes away (scripts may still look
			// for them; the engine's own corpse clean-up leaves persistent corpses too). The result was the lone upper half the user
			// asked to avoid on 12/16. Such a pair is kept whole now, like a unique NPC's. (Created actors - the arena's bandits, whose
			// persistent flag is the engine's - are FF and still cleaned up both halves.)
			why = "a persistent reference placed by a plugin (its upper half cannot be taken away - the lower half alone would leave a lone upper half)";
		}
		if (why) {
			a_a.keepPair = true;
			logger::info("[Cleanup] split #{} kept whole: its NPC {:08X} '{}' is {} - both halves stay (never cleaned up)", a_a.id, v->GetFormID(),
				v->GetDisplayFullName(), why);
		}
		return a_a.keepPair;
	}

	// a satchel (vanilla "small leather pouch" container) found by its model; one that does not respawn is preferred, then one with
	// nothing in it by default, then the lowest FormID - looked up once
	RE::TESObjectCONT* Splitter::LootPouchBase()
	{
		static bool searched = false;
		static RE::TESObjectCONT* pick = nullptr;
		if (searched) {
			return pick;
		}
		searched = true;
		auto* dh = RE::TESDataHandler::GetSingleton();
		if (!dh) {
			return nullptr;
		}
		// [v49h48o] Cleanup.sLootContainer "plugin|form id" first (default: Skyrim.esm MiscSackLargeFlat01_NoRespawn, a vegetable sack
		// lying on the floor - user 12/17 05:31: the satchel looked out of place)
		if (const auto& want = Settings::Get().lootContainer; !want.empty()) {
			const auto bar = want.find('|');
			RE::TESObjectCONT* c = nullptr;
			std::string why;
			if (bar != std::string::npos) {
				std::string plugin = want.substr(0, bar);
				std::string hex = want.substr(bar + 1);
				plugin.erase(0, plugin.find_first_not_of(" \t"));
				plugin.erase(plugin.find_last_not_of(" \t") + 1);
				try {
					const auto local = static_cast<RE::FormID>(std::stoul(hex, nullptr, 16)) & 0x00FFFFFF;
					auto* f = dh->LookupForm(local, plugin);
					c = f ? f->As<RE::TESObjectCONT>() : nullptr;
					if (!c) why = f ? "not a container" : "not found";
				} catch (...) {
					why = "bad form id";
				}
			} else {
				why = "not 'plugin|form id'";
			}
			if (c) {
				pick = c;
				logger::info("[Cleanup] loot container: {:08X} '{}' {} (Cleanup.sLootContainer '{}'{})", c->GetFormID(), c->GetName(), c->GetModel() ? c->GetModel() : "",
					want, c->data.flags.all(RE::CONT_DATA::Flag::kRespawn) ? ", RESPAWNS" : "");
				return pick;
			}
			logger::warn("[Cleanup] Cleanup.sLootContainer '{}': {} - the satchel search instead", want, why);
		}
		int found = 0;
		auto rank = [](RE::TESObjectCONT* c) {
			const bool respawn = c->data.flags.all(RE::CONT_DATA::Flag::kRespawn);
			return (respawn ? 2 : 0) + (c->numContainerObjects > 0 ? 1 : 0);
		};
		std::string seen;
		for (auto* c : dh->GetFormArray<RE::TESObjectCONT>()) {
			if (!c) continue;
			const char* m = c->GetModel();
			if (!m) continue;
			std::string model = m;
			std::transform(model.begin(), model.end(), model.begin(), [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
			if (model.find("satchel") == std::string::npos) continue;
			++found;
			if (seen.size() < 600) {
				seen += std::format(" {:08X} '{}' {}{} items {};", c->GetFormID(), c->GetName(), model,
					c->data.flags.all(RE::CONT_DATA::Flag::kRespawn) ? " respawns" : "", c->numContainerObjects);
			}
			if (!pick || rank(c) < rank(pick) || (rank(c) == rank(pick) && c->GetFormID() < pick->GetFormID())) {
				pick = c;
			}
		}
		if (pick) {
			logger::info("[Cleanup] loot satchel: {:08X} '{}' ({} '{}' satchel container(s):{})", pick->GetFormID(), pick->GetName(), found, "*satchel*", seen);
		} else {
			logger::warn("[Cleanup] loot satchel: no container with a satchel model found - belongings are not kept");
		}
		return pick;
	}

	void Splitter::RemoveUpperAtCleanup(Active& a_a, const char* a_why)
	{
		RE::NiPointer<RE::Actor> v;
		if (a_a.upper) {
			v = a_a.upper->actor.get();
		}
		if (!v || v->IsDeleted() || v->IsDisabled() || v->IsPlayerRef() || !v->IsDead()) {
			return;   // nothing (or nothing safe) to take away - the old path keeps it as a corpse
		}
		auto* a = v.get();
		if ((a->GetFormID() >> 24) != 0xFF && a->IsPersistent()) {
			// a reference placed by a plugin and kept persistent (scripts may still look for it): not disabled - the old clean-up
			logger::info("[Cleanup] split #{} upper half {:08X} '{}' stays: a persistent reference placed by a plugin (only its lower half goes)", a_a.id,
				a->GetFormID(), a->GetDisplayFullName());
			return;
		}
		// what the corpse carries: into a satchel where it lies (all while the 3D is whole)
		std::string pouchRep = "off";
		if (Settings::Get().cleanupLootPouch) {
			pouchRep = "nothing to keep";
			std::vector<std::pair<RE::TESBoundObject*, int>> plain;
			int kinds = 0;
			for (auto& [obj, data] : a->GetInventory()) {
				if (!obj || data.first <= 0) continue;
				if ((obj->IsWeapon() || obj->IsArmor()) && !obj->GetPlayable()) continue;   // skins, the body's own non-playable parts
				++kinds;
			}
			auto* base = kinds > 0 ? LootPouchBase() : nullptr;
			if (base) {
				auto pouch = a->PlaceObjectAtMe(base, false);
				if (pouch) {
					// [v49h48o] where the body lies (the ragdoll moved away from the reference's own position): the floor under its spine
					RE::NiPoint3 at = a->GetPosition();
					std::string where = "the reference's position";
					if (auto* b3 = SceneUtil::Body3D(a)) {
						if (auto* sp = b3->GetObjectByName(RE::BSFixedString{ "NPC Spine [Spn0]" })) {
							RE::NiPoint3 fl;
							if (SceneUtil::FloorBelow(a->GetParentCell(), sp->world.translate + RE::NiPoint3{ 0.0f, 0.0f, 30.0f }, 250.0f, fl, nullptr, nullptr, true)) {
								at = fl;
								where = "the floor under the body's spine";
							}
						}
					}
					{
						static std::mt19937 rng{ std::random_device{}() };
						pouch->data.angle = RE::NiPoint3{ 0.0f, 0.0f, std::uniform_real_distribution<float>(0.0f, 6.2831853f)(rng) };   // SetPosition moves with this angle
					}
					pouch->SetPosition(RE::NiPoint3{ at.x, at.y, at.z + 1.0f });
					// the satchel's own default loot out first (it is not a real find)
					int own = 0;
					for (auto& [obj, data] : pouch->GetInventory()) {
						if (obj && data.first > 0) {
							pouch->RemoveItem(obj, data.first, RE::ITEM_REMOVE_REASON::kRemove, nullptr, nullptr);
							++own;
						}
					}
					// weapons / ammo / torches first, then the rest (the [v34s] order: nothing left for the hands to be filled from)
					int moved = 0, units = 0;
					for (const int pass : { 0, 1 }) {
						for (auto& [obj, data] : a->GetInventory()) {
							if (!obj || data.first <= 0) continue;
							if ((obj->IsWeapon() || obj->IsArmor()) && !obj->GetPlayable()) continue;
							const bool handItem = obj->IsWeapon() || obj->IsAmmo() || obj->Is(RE::FormType::Light);
							if ((pass == 0) != handItem) continue;
							std::vector<RE::ExtraDataList*> lists;
							if (data.second && data.second->extraLists) {
								for (auto* xl : *data.second->extraLists) {
									if (xl) lists.push_back(xl);
								}
							}
							int left = data.first;
							for (auto* xl : lists) {
								const int c = std::max(1, xl->GetCount());
								if (c > left) break;
								a->RemoveItem(obj, c, RE::ITEM_REMOVE_REASON::kStoreInContainer, xl, pouch.get());
								left -= c;
							}
							if (left > 0) {
								a->RemoveItem(obj, left, RE::ITEM_REMOVE_REASON::kStoreInContainer, nullptr, pouch.get());
							}
							++moved;
							units += data.first;
						}
					}
					const std::string name = std::format("{}의 소지품", a->GetDisplayFullName());
					pouch->SetDisplayName(RE::BSFixedString(name.c_str()), true);
					pouchRep = std::format("container {:08X} '{}' at ({:.0f},{:.0f},{:.0f}) ({}): {} kind(s), {} item(s) moved{}", pouch->GetFormID(), name, at.x, at.y,
						at.z, where, moved, units, own ? std::format(" ({} default kind(s) of the container taken out)", own) : std::string());
				} else {
					pouchRep = "the satchel could not be placed";
				}
			} else if (kinds > 0) {
				pouchRep = "no satchel container";
			}
		}
		// what is still in its hands comes off now, while the 3D is whole ([v49h48e] the scabbard crash)
		std::string off;
		auto* mgr = RE::ActorEquipManager::GetSingleton();
		for (const bool left : { false, true }) {
			auto* form = a->GetEquippedObject(left);
			auto* obj = form ? form->As<RE::TESBoundObject>() : nullptr;
			if (mgr && obj && (obj->Is(RE::FormType::Weapon) || obj->Is(RE::FormType::Armor) || obj->Is(RE::FormType::Light))) {
				mgr->UnequipObject(a, obj, nullptr, 1, nullptr, false, true, false, true);
				off += std::format(" {}:'{}'", left ? "L" : "R", obj->GetName());
			}
		}
		CorpseRemoval r;
		r.id = a->GetFormID();
		r.base = a->GetBaseObject();
		r.splitId = a_a.id;
		r.due = Clock::now() + std::chrono::milliseconds(400);
		r.upper = std::move(a_a.upper);
		r.ragdoll = std::move(a_a.victimRagdoll);
		_corpseRemovals.push_back(std::move(r));
		_hasWork = true;
		logger::info("[Cleanup] split #{} upper half {:08X} '{}' goes with it ({}): {} | hands{} - disabled in 0.4 s", a_a.id, a->GetFormID(),
			a->GetDisplayFullName(), a_why, pouchRep, off.empty() ? std::string(" empty") : off);
	}

	void Splitter::TickCorpseRemovals()
	{
		if (_corpseRemovals.empty()) {
			return;
		}
		const auto now = Clock::now();
		for (auto it = _corpseRemovals.begin(); it != _corpseRemovals.end();) {
			if (now < it->due) {
				++it;
				continue;
			}
			auto* v = RE::TESForm::LookupByID<RE::Actor>(it->id);
			if (!v || v->GetBaseObject() != it->base || v->IsDeleted() || v->IsDisabled()) {
				logger::info("[Cleanup] split #{} upper half {:08X}: already gone - nothing to disable", it->splitId, it->id);
				it = _corpseRemovals.erase(it);
				continue;
			}
			// joints back into the world before the ragdoll is torn down with the 3D (the copy's removal does the same)
			const int n = SceneUtil::RestoreRagdoll(it->ragdoll, SceneUtil::Body3D(v));
			it->upper.reset();
			v->Disable();
			const bool created = (it->id >> 24) == 0xFF;
			logger::info("[Cleanup] split #{} upper half {:08X} disabled (ragdoll joints restored {}){}", it->splitId, it->id, n,
				created ? " - a created actor: deleted in 3 s" : " - a placed reference: disabled only (its cell's reset brings it back as the game would)");
			if (created) {
				const RE::FormID id = it->id;
				const RE::TESForm* base = it->base;
				const std::uint32_t gen = SceneUtil::g_loadGeneration.load();
				std::thread([id, base, gen]() {
					std::this_thread::sleep_for(std::chrono::seconds(3));
					SKSE::GetTaskInterface()->AddTask([id, base, gen]() {
						if (gen != SceneUtil::g_loadGeneration.load()) {
							logger::info("[Cleanup] upper half {:08X}: deferred delete dropped - a save was loaded in between", id);
							return;
						}
						if (auto* r = RE::TESForm::LookupByID<RE::TESObjectREFR>(id); r && r->GetBaseObject() == base && !r->IsDeleted()) {
							r->SetDelete(true);
							Splitter::NoteDeleted(r);   // [v49h48j]
							logger::info("[Cleanup] upper half {:08X} deleted (deferred)", id);
						}
					});
				}).detach();
			}
			it = _corpseRemovals.erase(it);
		}
	}
}
