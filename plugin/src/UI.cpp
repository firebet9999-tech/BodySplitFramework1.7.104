#include "PDABridge.h"
#include "ModGuards.h"
#include "DBFLink.h"
#include "FrameProbe.h"
#include "UI.h"
#include "StabGut.h"
#include "CumJet.h"

#include <set>
#include "IniFile.h"
#include "OrganChain.h"
#include "Inflation.h"

#include "GeometrySplit.h"
#include "LogBuffer.h"
#include "BSFMessages.h"
#include "SceneUtil.h"
#include "Settings.h"
#include "Splitter.h"

#include "SKSEMenuFramework.h"

// ============================================================================ tester actions (main thread)

namespace BSF::Tester
{
	namespace
	{
		RE::Actor* AsNpc(RE::TESObjectREFR* a_ref)
		{
			auto* a = a_ref ? a_ref->As<RE::Actor>() : nullptr;
			return a && !a->IsPlayerRef() ? a : nullptr;
		}

		// crash 2026-11-25 07:07:12 (SkyrimSE+06EDFC2, MovementControllerNPC -> deleted Character FF002600):
		// a spawned ref deleted in the same frame is still referenced by its movement controller job.
		// Disable now (hides it, stops AI), mark it deleted only after the engine has dropped it.
		// [v49h48e] crashes 12-10 16:12:52, 12-14 04:23:39, 12-15 15:07:51 (same stack every time: SkyrimSE 74481 GetNodeByName
		// <- 15496 the engine's scabbard removal <- 15494 <- IED <- 15491 <- actor update 35538, R15 = the actor's 'WEAPON' node,
		// the Character always carrying the disabled flag 0x800 we had just set): an actor disabled while it holds a weapon
		// (a fighter mid-swing, a corpse with its blade) has its weapon / scabbard taken off one frame later from a 3D that is
		// already being released. The weapons now come off while the 3D is still whole (unequip applied at once, AI off so a
		// living fighter does not draw again), and the disable follows 0.4 s later.
		void DisableNow(RE::TESObjectREFR* a_ref)
		{
			a_ref->Disable();
			const auto id = a_ref->GetFormID();
			const RE::TESForm* base = a_ref->GetBaseObject();   // [v34t] same reference still? (ids are reused after a load)
			const std::uint32_t gen = SceneUtil::g_loadGeneration.load();
			std::thread([id, base, gen]() {
				std::this_thread::sleep_for(std::chrono::milliseconds(3000));
				SKSE::GetTaskInterface()->AddTask([id, base, gen]() {
					if (gen != SceneUtil::g_loadGeneration.load()) {
						logger::info("[Tester] {:08X}: deferred delete dropped - a save was loaded in between", id);
						return;
					}
					if (auto* r = RE::TESForm::LookupByID<RE::TESObjectREFR>(id); r && !r->IsDeleted() && r->GetBaseObject() == base) {
						r->SetDelete(true);
						Splitter::NoteDeleted(r);   // [v49h48j] named in the co-save while the game still holds it
						logger::info("[Tester] {:08X} deleted (deferred)", id);  // [diagnostics] timing vs. the upper-half launch
					}
				});
			}).detach();
		}

		void DisableDeleteLater(RE::TESObjectREFR* a_ref)
		{
			if (!a_ref || a_ref->IsDisabled()) {
				return;
			}
			auto* a = a_ref->As<RE::Actor>();
			if (!a || a->IsPlayerRef() || !a->Get3D()) {
				DisableNow(a_ref);
				return;
			}
			static std::unordered_set<RE::FormID> pending;   // [v49h48e] a second clear in the 0.4 s (battle clear + arena sweep) skips it
			if (!pending.insert(a->GetFormID()).second) {
				return;
			}
			if (!a->IsDead()) {
				a->StopCombat();
				a->EnableAI(false);
			}
			std::string off;
			auto* mgr = RE::ActorEquipManager::GetSingleton();
			for (const bool left : { false, true }) {
				auto* form = a->GetEquippedObject(left);
				auto* obj = form ? form->As<RE::TESBoundObject>() : nullptr;
				if (obj && (obj->Is(RE::FormType::Weapon) || obj->Is(RE::FormType::Armor) || obj->Is(RE::FormType::Light))) {
					mgr->UnequipObject(a, obj, nullptr, 1, nullptr, false, true, false, true);
					off += std::format(" {}:'{}'", left ? "L" : "R", obj->GetName());
				}
			}
			const auto id = a->GetFormID();
			const RE::TESForm* base = a->GetBaseObject();
			const std::uint32_t gen = SceneUtil::g_loadGeneration.load();
			logger::info("[Tester] {:08X} '{}' ({}): hands emptied before the disable{} - disabled in 0.4 s", id, a->GetDisplayFullName(),
				a->IsDead() ? "dead" : "alive, AI off", off.empty() ? std::string(" (nothing in hand)") : off);
			std::thread([id, base, gen]() {
				std::this_thread::sleep_for(std::chrono::milliseconds(400));
				SKSE::GetTaskInterface()->AddTask([id, base, gen]() {
					pending.erase(id);
					if (gen != SceneUtil::g_loadGeneration.load()) {
						return;   // a save was loaded in between: the loaded game decides about it
					}
					if (auto* r = RE::TESForm::LookupByID<RE::TESObjectREFR>(id); r && !r->IsDeleted() && !r->IsDisabled() && r->GetBaseObject() == base) {
						DisableNow(r);
					}
				});
			}).detach();
		}

		// [fix 17:40] arena fighters: melee only, no shields (casters kept summoning and fighting from range; the fight
		// dragged on). A base whose spell list holds castable spells (not abilities) is not used.
		bool CastsSpells(RE::TESNPC* a_base)
		{
			auto* sl = a_base ? a_base->actorEffects : nullptr;
			if (!sl || !sl->spells) {
				return false;
			}
			for (std::uint32_t i = 0; i < sl->numSpells; ++i) {
				auto* sp = sl->spells[i];
				if (sp && sp->GetSpellType() == RE::MagicSystem::SpellType::kSpell) {
					return true;
				}
			}
			return false;
		}

		// takes away shields, bows, crossbows and staves; keeps a melee weapon it has, else gives one (random type)
		std::string ArmMelee(RE::Actor* a_actor)
		{
			if (!a_actor) {
				return {};
			}
			auto* mgr = RE::ActorEquipManager::GetSingleton();
			std::vector<std::pair<RE::TESBoundObject*, std::int32_t>> drop;
			RE::TESObjectWEAP* melee = nullptr;
			for (auto& [obj, data] : a_actor->GetInventory()) {
				if (!obj || data.first <= 0) {
					continue;
				}
				if (auto* w = obj->As<RE::TESObjectWEAP>()) {
					if (w->IsBow() || w->IsCrossbow() || w->IsStaff()) {
						drop.emplace_back(obj, data.first);
					} else if (w->IsMelee() && !w->IsHandToHandMelee() && !melee) {
						melee = w;
					}
				} else if (auto* ar = obj->As<RE::TESObjectARMO>(); ar && ar->IsShield()) {
					drop.emplace_back(obj, data.first);
				}
			}
			for (auto& [obj, n] : drop) {
				mgr->UnequipObject(a_actor, obj, nullptr, 1, nullptr, false, true, false, true);
				a_actor->RemoveItem(obj, n, RE::ITEM_REMOVE_REASON::kRemove, nullptr, nullptr);
			}
			if (!melee) {
				// Skyrim.esm iron weapons: sword, war axe, mace, greatsword, battleaxe, warhammer
				static constexpr RE::FormID kMelee[] = { 0x00012EB7, 0x00013790, 0x00013982, 0x0001359D, 0x00013980, 0x00013981 };
				static std::mt19937 rng{ std::random_device{}() };
				for (int t = 0; t < 6 && !melee; ++t) {
					auto* w = RE::TESForm::LookupByID<RE::TESObjectWEAP>(kMelee[rng() % 6]);
					if (w && w->IsMelee()) {
						melee = w;
					}
				}
				if (melee) {
					a_actor->AddObjectToContainer(melee, nullptr, 1, nullptr);
				}
			}
			if (melee) {
				mgr->EquipObject(a_actor, melee, nullptr, 1, nullptr, false, true, false, true);
			}
			return std::format("{} removed, melee '{}'", drop.size(), melee ? melee->GetName() : "-");
		}

		// [+] skip spawning bases that can be rejected without a placed actor (no template for traits / factions)
		bool BaseCanMatch(RE::TESNPC* a_base, bool a_wantBandit, bool a_wantFemale, RE::TESFaction* a_banditFaction)
		{
			if (!a_base) {
				return false;
			}
			using F = RE::ACTOR_BASE_DATA::TEMPLATE_USE_FLAG;
			const bool templated = a_base->UsesTemplate() && a_base->baseTemplateForm;
			const auto flags = a_base->actorData.templateUseFlags;
			if (!templated || !flags.any(F::kTraits)) {
				if (!a_wantBandit && a_base->IsFemale() != a_wantFemale) {
					return false;
				}
			}
			if (!templated || !flags.any(F::kFactions)) {
				const bool bandit = a_banditFaction && a_base->IsInFaction(a_banditFaction);
				if (bandit != a_wantBandit) {
					return false;
				}
			}
			return true;
		}
	}

	// ---------------------------------------------------------------- [+] test arena helpers
	void RunConsole(const std::string& a_command, RE::TESObjectREFR* a_target)
	{
		auto* factory = RE::IFormFactory::GetConcreteFormFactoryByType<RE::Script>();
		auto* script = factory ? factory->Create() : nullptr;
		if (!script) {
			return;
		}
		script->SetCommand(a_command);
		script->CompileAndRun(a_target);
		delete script;
		logger::info("[Tester] console: {}{}", a_command, a_target ? std::format(" (on {:08X})", a_target->GetFormID()) : "");
	}

	namespace
	{
		constexpr float kTwoPi = 6.2831853f;

		// distance (game units) a ray travels from a_from along a_dir before it hits something solid (walls, props, actors)
		float FreeRay(RE::bhkWorld* a_world, const RE::NiPoint3& a_from, const RE::NiPoint3& a_to)
		{
			const float s = RE::bhkWorld::GetWorldScale();
			RE::bhkPickData pick;
			pick.rayInput.from = RE::hkVector4(a_from.x * s, a_from.y * s, a_from.z * s, 0.0f);
			pick.rayInput.to = RE::hkVector4(a_to.x * s, a_to.y * s, a_to.z * s, 0.0f);
			pick.rayInput.filterInfo = static_cast<std::uint32_t>(RE::COL_LAYER::kCharController);
			a_world->PickObject(pick);
			const float len = (a_to - a_from).Length();
			return pick.rayOutput.HasHit() ? len * pick.rayOutput.hitFraction : len;
		}

		struct Spot
		{
			bool ok{ false };
			float yaw{ 0.0f };
			float free{ 0.0f };
		};

		// the most open horizontal direction around the player that also has floor under the fight positions
		Spot FindOpenDirection(RE::PlayerCharacter* a_player)
		{
			Spot best;
			auto* cell = a_player->GetParentCell();
			auto* world = cell ? cell->GetbhkWorld() : nullptr;
			if (!world) {
				return best;
			}
			const auto base = a_player->GetPosition();
			const RE::NiPoint3 eye{ base.x, base.y, base.z + 90.0f };
			const float facing = a_player->GetAngleZ();
			float bestScore = -1e9f;
			for (int i = 0; i < 24; ++i) {
				const float yaw = facing + static_cast<float>(i) * (kTwoPi / 24.0f);
				const RE::NiPoint3 dir{ std::sin(yaw), std::cos(yaw), 0.0f };
				const float free = 40.0f + FreeRay(world, eye + dir * 40.0f, eye + dir * 1400.0f);
				if (free < 520.0f) {
					continue;  // too tight for a fight
				}
				// floor under the victim and the bandit (no fight over a ledge)
				bool floor = true;
				for (float d : { 300.0f, 470.0f }) {
					const auto p = eye + dir * d;
					if (FreeRay(world, p, RE::NiPoint3{ p.x, p.y, base.z - 120.0f }) > 90.0f + 120.0f - 1.0f) {
						floor = false;
					}
				}
				if (!floor) {
					continue;
				}
				float diff = std::fabs(std::remainder(yaw - facing, kTwoPi));
				const float score = std::min(free, 1000.0f) - diff * 250.0f;  // open space first, then the player's view
				if (score > bestScore) {
					bestScore = score;
					best = { true, yaw, free };
				}
			}
			return best;
		}
	}

	RE::Actor* Target()
	{
		if (auto ref = RE::Console::GetSelectedRef(); auto* a = AsNpc(ref.get())) {
			return a;
		}
		if (auto* pick = RE::CrosshairPickData::GetSingleton()) {
			if (auto ref = pick->targetActor.get(); auto* a = AsNpc(ref.get())) {
				return a;
			}
			if (auto ref = pick->target.get(); auto* a = AsNpc(ref.get())) {
				return a;
			}
		}
		return nullptr;
	}

	bool SplitNow(RE::Actor* a_actor)
	{
		if (!a_actor) {
			RE::DebugNotification("BodySplit: 대상 NPC가 없습니다 (콘솔에서 클릭하거나 조준하세요)");
			return false;
		}
		// queue first, then kill: our own death event is then ignored (already being processed)
		if (!Splitter::Get().TryQueue(a_actor, "tester", true)) {
			RE::DebugNotification("BodySplit: 분할할 수 없는 대상 (테스터 4번 페이지 로그 확인)");
			return false;
		}
		if (!a_actor->IsDead()) {
			a_actor->EnableAI(true);  // the test NPC is spawned with AI off - it would never ragdoll
			a_actor->KillImpl(RE::PlayerCharacter::GetSingleton(), 10000.0f, true, true);  // instant ragdoll
		}
		RE::DebugNotification("BodySplit: 분할 테스트 시작");
		return true;
	}

	// [12/06 v45a] [+] deep stab test: queue first, then kill (the death event of our own kill is then ignored)
	bool StabNow(RE::Actor* a_actor, int a_kind)
	{
		if (!a_actor) {
			RE::DebugNotification("BodySplit: 대상 NPC가 없습니다 (콘솔에서 클릭하거나 조준하세요)");
			return false;
		}
		if (!Splitter::Get().QueueStab(a_actor, "tester stab", true, a_kind)) {
			RE::DebugNotification("BodySplit: 깊은 자상 불가 (로그 확인)");
			return false;
		}
		if (!a_actor->IsDead()) {
			a_actor->EnableAI(true);
			a_actor->KillImpl(RE::PlayerCharacter::GetSingleton(), 10000.0f, true, true);
		}
		RE::DebugNotification("BodySplit: 깊은 자상 테스트 시작");
		return true;
	}

	RE::Actor* Nearest(float a_maxDist)
	{
		auto* player = RE::PlayerCharacter::GetSingleton();
		auto* lists = RE::ProcessLists::GetSingleton();
		if (!player || !lists) {
			return nullptr;
		}
		RE::Actor* best = nullptr;
		float bestD = a_maxDist;
		for (auto& h : lists->highActorHandles) {
			auto ptr = h.get();
			auto* a = ptr.get();
			if (!a || a->IsPlayerRef() || !a->Get3D() || Splitter::Get().IsCopy(a->GetFormID())) {
				continue;
			}
			auto* race = a->GetRace();
			if (!race || !race->HasKeywordString("ActorTypeNPC")) {
				continue;
			}
			const float d = a->GetPosition().GetDistance(player->GetPosition());
			if (d < bestD) {
				bestD = d;
				best = a;
			}
		}
		return best;
	}

	// ------------------------------------------------------------ [+] player kill test (hostile bandit)

	namespace
	{
		void Later(std::chrono::milliseconds a_delay, std::function<void()> a_fn);   // defined further down (same unnamed namespace)
		RE::ObjectRefHandle g_bandit;
		std::atomic<bool> g_armed{ false };
		std::atomic<bool> g_pdaTest{ false };   // [v49h30] the armed attacker is the PDA bridge test's bandit (see SpawnPdaTestBandit)
		std::atomic<int> g_pdaTestPlane{ 1 };   // [v49h49] 1 = horizontal (upper / lower halves), 2 = midsagittal (joined back + sewn)
		std::vector<RE::ActorHandle> g_pdaHeldFollowers;   // [v49h49] followers held still until the test bandit's hit (12/18 test: one killed it first)
		std::vector<RE::ObjectRefHandle> g_pdaExtras;   // [v49h30] the other bandits of the PDA test (removed at the next PDA test)
		std::atomic<int> g_hitLogs{ 0 };   // [12/04 v33v] hit events on the player logged for the armed test
		std::string g_banditName;
		RE::ActorHandle g_victim;  // [+] neutral NPC for the NPC hit test

		// [+ v0.7 11/27] the attacker's weapon varies (melee only - no bows, staves, spells): every bandit spawn takes the next
		// type in turn, or one fixed type chosen in the tester. Skyrim.esm iron set (every type the cut impulse scales by)
		struct BanditWeapon
		{
			RE::FormID id;
			const char* label;
		};
		constexpr BanditWeapon kBanditWeapons[] = {
			{ 0x00012EB7, "한손검" }, { 0x00013790, "한손도끼" }, { 0x00013982, "철퇴" }, { 0x0001397E, "단검" },
			{ 0x0001359D, "양손검" }, { 0x00013980, "양손도끼" }, { 0x00013981, "전투망치" },
		};
		constexpr int kBanditWeaponCount = static_cast<int>(std::size(kBanditWeapons));
		std::atomic<int> g_weaponMode{ 0 };  // 0 = in turn, 1..N = that weapon only
		int g_weaponNext = 0;
		RE::FormID g_banditWeapon = 0;       // the weapon this spawn's bandit must hold

		RE::TESObjectWEAP* ChooseBanditWeapon()
		{
			const int mode = g_weaponMode.load();
			int idx = mode > 0 ? mode - 1 : g_weaponNext;
			if (mode == 0) {
				g_weaponNext = (g_weaponNext + 1) % kBanditWeaponCount;
			}
			for (int t = 0; t < kBanditWeaponCount; ++t) {
				auto* w = RE::TESForm::LookupByID<RE::TESObjectWEAP>(kBanditWeapons[(idx + t) % kBanditWeaponCount].id);
				if (w && w->IsMelee() && !w->IsHandToHandMelee()) {
					g_banditWeapon = w->GetFormID();
					return w;
				}
			}
			g_banditWeapon = 0;
			return nullptr;
		}

		// the bandit holds exactly the chosen melee weapon: every other weapon and every shield goes
		std::string ArmBandit(RE::Actor* a_actor)
		{
			auto* want = g_banditWeapon ? RE::TESForm::LookupByID<RE::TESObjectWEAP>(g_banditWeapon) : nullptr;
			if (!a_actor || !want) {
				return ArmMelee(a_actor);
			}
			auto* mgr = RE::ActorEquipManager::GetSingleton();
			int removed = 0;
			bool has = false;
			for (auto& [obj, data] : a_actor->GetInventory()) {
				if (!obj || data.first <= 0) {
					continue;
				}
				auto* w = obj->As<RE::TESObjectWEAP>();
				auto* ar = obj->As<RE::TESObjectARMO>();
				if (w == want) {
					has = true;
					continue;
				}
				if ((w && !w->IsHandToHandMelee()) || (ar && ar->IsShield())) {
					mgr->UnequipObject(a_actor, obj, nullptr, 1, nullptr, false, true, false, true);
					a_actor->RemoveItem(obj, data.first, RE::ITEM_REMOVE_REASON::kRemove, nullptr, nullptr);
					++removed;
				}
			}
			if (!has) {
				a_actor->AddObjectToContainer(want, nullptr, 1, nullptr);
			}
			mgr->EquipObject(a_actor, want, nullptr, 1, nullptr, false, true, false, true);
			return std::format("{} removed, melee '{}' (type {})", removed, want->GetName(), static_cast<int>(want->GetWeaponType()));
		}

		// ---- [+ 12/03 v33r] other kinds of killers for the player hit test (user 18:25: "melee, bow, crossbow, magic, creature
		// enemies - check that the physics is applied properly"). Nothing is taken by a remembered form ID: weapon, ammunition,
		// spell and creature are searched in the loaded data by what they ARE, and what was picked is logged.
		int g_attackKind = 0;            // 0 melee bandit, 1 bow, 2 crossbow, 3 magic, 4 creature
		RE::FormID g_attackSpell = 0;
		int g_castTries = 0;
		RE::FormID g_attackWeapon = 0, g_attackAmmo = 0;   // [v33u] bow / crossbow test: what the tester shoots
		int g_creatureNext = 0;
		constexpr const char* kAttackKind[] = { "근접", "활", "석궁", "마법", "크리처" };

		// official files first (0), then the rest (1)
		int FileRank(const RE::TESForm* a_form)
		{
			const auto* f = a_form ? a_form->GetFile(0) : nullptr;
			if (!f) {
				return 2;
			}
			const std::string_view n = f->GetFilename();
			return (n == "Skyrim.esm" || n == "Dawnguard.esm" || n == "Dragonborn.esm" || n == "HearthFires.esm" || n == "Update.esm") ? 0 : 1;
		}

		// the plainest bow / crossbow of the load order: playable, named, not enchanted, lowest gold value
		RE::TESObjectWEAP* FindRangedWeapon(bool a_crossbow)
		{
			RE::TESObjectWEAP* best = nullptr;
			int bestRank = 99, bestValue = 0;
			for (auto* w : RE::TESDataHandler::GetSingleton()->GetFormArray<RE::TESObjectWEAP>()) {
				if (!w || !w->GetPlayable() || w->formEnchanting || !w->GetName() || !*w->GetName()) {
					continue;
				}
				if (a_crossbow ? !w->IsCrossbow() : !w->IsBow()) {
					continue;
				}
				const int rank = FileRank(w);
				const int value = w->GetGoldValue();
				if (value <= 0) {
					continue;
				}
				if (!best || rank < bestRank || (rank == bestRank && value < bestValue)) {
					best = w;
					bestRank = rank;
					bestValue = value;
				}
			}
			return best;
		}

		// its plainest ammunition: playable, named, arrow / bolt as asked, lowest damage
		RE::TESAmmo* FindAmmo(bool a_bolt)
		{
			RE::TESAmmo* best = nullptr;
			int bestRank = 99;
			float bestDamage = 0.0f;
			for (auto* am : RE::TESDataHandler::GetSingleton()->GetFormArray<RE::TESAmmo>()) {
				if (!am || !am->GetPlayable() || !am->GetName() || !*am->GetName() || am->IsBolt() != a_bolt) {
					continue;
				}
				const int rank = FileRank(am);
				const float damage = am->GetRuntimeData().data.damage;
				if (damage <= 0.0f) {
					continue;
				}
				if (!best || rank < bestRank || (rank == bestRank && damage < bestDamage)) {
					best = am;
					bestRank = rank;
					bestDamage = damage;
				}
			}
			return best;
		}

		// the cheapest hostile, aimed, fire-and-forget Destruction spell with a projectile (a bolt that flies at the target)
		RE::SpellItem* FindAttackSpell()
		{
			RE::SpellItem* best = nullptr;
			int bestRank = 99;
			float bestCost = 0.0f;
			for (auto* sp : RE::TESDataHandler::GetSingleton()->GetFormArray<RE::SpellItem>()) {
				if (!sp || sp->GetSpellType() != RE::MagicSystem::SpellType::kSpell || sp->GetCastingType() != RE::MagicSystem::CastingType::kFireAndForget ||
					sp->GetDelivery() != RE::MagicSystem::Delivery::kAimed || !sp->IsHostile() || sp->GetAssociatedSkill() != RE::ActorValue::kDestruction ||
					!sp->GetName() || !*sp->GetName()) {
					continue;
				}
				float cost = 0.0f;
				bool projectile = false;
				for (auto* e : sp->effects) {
					if (e && e->baseEffect) {
						cost += e->cost;
						projectile = projectile || e->baseEffect->data.projectileBase != nullptr;
					}
				}
				if (!projectile || cost <= 0.0f) {
					continue;
				}
				const int rank = FileRank(sp);
				if (!best || rank < bestRank || (rank == bestRank && cost < bestCost)) {
					best = sp;
					bestRank = rank;
					bestCost = cost;
				}
			}
			return best;
		}

		// a bandit whose own combat style rates ranged fighting highest (the archers), for the bow / crossbow
		RE::TESNPC* FindArcherBase(float& a_ranged, float& a_melee)
		{
			RE::TESNPC* best = nullptr;
			a_ranged = -1.0f;
			a_melee = 0.0f;
			for (auto* npc : RE::TESDataHandler::GetSingleton()->GetFormArray<RE::TESNPC>()) {
				if (!npc || npc->IsUnique() || !npc->GetFile(0) || std::string_view(npc->GetFile(0)->GetFilename()) != "Skyrim.esm") {
					continue;
				}
				const std::string name = npc->GetName();
				if (name != "산적" && name != "Bandit" && name != "산적 약탈자" && name != "Bandit Marauder") {
					continue;
				}
				auto* cs = npc->GetCombatStyle();
				const float ranged = cs ? cs->generalData.rangedScoreMult : 0.0f;
				if (ranged > a_ranged) {
					best = npc;
					a_ranged = ranged;
					a_melee = cs ? cs->generalData.meleeScoreMult : 0.0f;
				}
			}
			return best;
		}

		// the next creature of Tester.sCreatureRaces that exists here
		RE::TESNPC* FindCreatureBase(std::string& a_race)
		{
			const auto races = SplitList(Settings::Get().testCreatureRaces, true);
			if (races.empty()) {
				return nullptr;
			}
			for (std::size_t t = 0; t < races.size(); ++t) {
				const auto& want = races[(static_cast<std::size_t>(g_creatureNext) + t) % races.size()];
				RE::TESNPC* fallback = nullptr;
				for (auto* npc : RE::TESDataHandler::GetSingleton()->GetFormArray<RE::TESNPC>()) {
					if (!npc || npc->IsUnique() || FileRank(npc) != 0) {
						continue;
					}
					auto* race = npc->GetRace();
					const char* id = race ? race->GetFormEditorID() : nullptr;
					if (!id || ToLower(id) != want) {
						continue;
					}
					if (npc->GetName() && *npc->GetName()) {
						g_creatureNext = static_cast<int>((static_cast<std::size_t>(g_creatureNext) + t + 1) % races.size());
						a_race = want;
						return npc;
					}
					if (!fallback) {
						fallback = npc;
					}
				}
				if (fallback) {
					g_creatureNext = static_cast<int>((static_cast<std::size_t>(g_creatureNext) + t + 1) % races.size());
					a_race = want;
					return fallback;
				}
				logger::info("[Tester] creature race '{}' (Tester.sCreatureRaces): no non-unique NPC of that race in the official files - next one", want);
			}
			return nullptr;
		}

		// every weapon and shield goes, then the given things are added and worn
		std::string ArmWith(RE::Actor* a_actor, RE::TESBoundObject* a_weapon, RE::TESBoundObject* a_ammo)
		{
			auto* mgr = RE::ActorEquipManager::GetSingleton();
			int removed = 0;
			for (auto& [obj, data] : a_actor->GetInventory()) {
				if (!obj || data.first <= 0 || obj == a_weapon || obj == a_ammo) {
					continue;
				}
				auto* w = obj->As<RE::TESObjectWEAP>();
				auto* ar = obj->As<RE::TESObjectARMO>();
				if ((w && !w->IsHandToHandMelee()) || (ar && ar->IsShield()) || obj->As<RE::TESAmmo>()) {
					mgr->UnequipObject(a_actor, obj, nullptr, 1, nullptr, false, true, false, true);
					a_actor->RemoveItem(obj, data.first, RE::ITEM_REMOVE_REASON::kRemove, nullptr, nullptr);
					++removed;
				}
			}
			if (a_weapon) {
				a_actor->AddObjectToContainer(a_weapon, nullptr, 1, nullptr);
				mgr->EquipObject(a_actor, a_weapon, nullptr, 1, nullptr, false, true, false, true);
			}
			if (a_ammo) {
				a_actor->AddObjectToContainer(a_ammo, nullptr, 60, nullptr);
				mgr->EquipObject(a_actor, a_ammo, nullptr, 60, nullptr, false, true, false, true);
			}
			return std::format("{} weapon(s) / shield(s) / ammunition removed", removed);
		}

		// magic: the spell is cast at the player from the test attacker (the game's own cast, an aimed projectile) - now and every
		// 2.5 s until one hits; it does not depend on what the NPC's combat AI decides to do
		void CastAtPlayerStep()
		{
			if (!g_armed || g_attackKind != 3) {
				return;
			}
			auto ref = g_bandit.get();
			auto* caster = ref ? ref->As<RE::Actor>() : nullptr;
			auto* player = RE::PlayerCharacter::GetSingleton();
			auto* spell = RE::TESForm::LookupByID<RE::SpellItem>(g_attackSpell);
			if (!caster || caster->IsDead() || !player || player->IsDead() || !spell) {
				return;
			}
			if (caster->Get3D()) {
				if (auto* mc = caster->GetMagicCaster(RE::MagicSystem::CastingSource::kInstant)) {
					mc->CastSpellImmediate(spell, false, player, 1.0f, false, 0.0f, caster);
					++g_castTries;
					logger::info("[Tester] magic test: '{}' cast at the player by {:08X} from {:.0f} u (cast {})", spell->GetName(), caster->GetFormID(),
						caster->GetPosition().GetDistance(player->GetPosition()), g_castTries);
				}
			}
			if (g_castTries < 8) {
				Later(2500ms, []() { CastAtPlayerStep(); });
			}
		}

		// [12/03 v33t] user 20:54: "a hostile GUARD instead of a bandit" (the bandit's kill brought up another mod's defeat choice box).
		// A non-unique Skyrim.esm NPC whose name says guard; Whiterun's first.
		// [12/03 v33u] game 21:07: the guard with the bow circled the player for 95 s and no arrow hit counted. Like the spell, the
		// arrow / bolt is launched by the tester from the test attacker at the player (the game's own Projectile::LaunchArrow with
		// the chosen weapon and ammunition) - now and every 2.5 s until one hits.
		void ShootAtPlayerStep()
		{
			if (!g_armed || (g_attackKind != 1 && g_attackKind != 2)) {
				return;
			}
			auto ref = g_bandit.get();
			auto* shooter = ref ? ref->As<RE::Actor>() : nullptr;
			auto* player = RE::PlayerCharacter::GetSingleton();
			auto* weapon = RE::TESForm::LookupByID<RE::TESObjectWEAP>(g_attackWeapon);
			auto* ammo = RE::TESForm::LookupByID<RE::TESAmmo>(g_attackAmmo);
			if (!shooter || shooter->IsDead() || !player || player->IsDead() || !weapon || !ammo) {
				return;
			}
			if (shooter->Get3D()) {
				RE::NiPoint3 from = shooter->GetPosition();
				from.z += 100.0f;                       // about chest / bow height
				RE::NiPoint3 to = player->GetPosition();
				to.z += 70.0f;                          // the player's trunk
				const RE::NiPoint3 d = to - from;
				const float flat = std::sqrt(d.x * d.x + d.y * d.y);
				RE::Projectile::ProjectileRot rot{};
				rot.z = std::atan2(d.x, d.y);           // heading (game angle: 0 = +y)
				rot.x = -std::atan2(d.z, std::max(1.0f, flat));   // pitch (positive = down)
				RE::ProjectileHandle handle;
				RE::Projectile::LaunchArrow(&handle, shooter, ammo, weapon, from, rot);
				++g_castTries;
				logger::info("[Tester] {} test: '{}' shot at the player by {:08X} from {:.0f} u with '{}' (shot {}, heading {:.2f} pitch {:.2f})", kAttackKind[g_attackKind],
					ammo->GetName(), shooter->GetFormID(), d.Length(), weapon->GetName(), g_castTries, rot.z, rot.x);
			}
			if (g_castTries < 10) {
				Later(2500ms, []() { ShootAtPlayerStep(); });
			}
		}

		RE::TESNPC* FindGuardBase()
		{
			RE::TESNPC* fallback = nullptr;
			for (auto* npc : RE::TESDataHandler::GetSingleton()->GetFormArray<RE::TESNPC>()) {
				if (!npc || npc->IsUnique() || !npc->GetFile(0) || std::string_view(npc->GetFile(0)->GetFilename()) != "Skyrim.esm") {
					continue;
				}
				const std::string name = npc->GetName();
				if (name.find("경비병") == std::string::npos && name.find("Guard") == std::string::npos) {
					continue;
				}
				if (name.find("화이트런") != std::string::npos || name.find("Whiterun") != std::string::npos) {
					return npc;
				}
				if (!fallback) {
					fallback = npc;
				}
			}
			return fallback;
		}

		RE::TESNPC* FindBanditBase()
		{
			auto* dh = RE::TESDataHandler::GetSingleton();
			RE::TESNPC* fallback = nullptr;
			for (auto* npc : dh->GetFormArray<RE::TESNPC>()) {
				if (!npc || npc->IsUnique()) {
					continue;
				}
				const std::string name = npc->GetName();
				if (name != "산적" && name != "Bandit" && name != "산적 약탈자" && name != "Bandit Marauder") {
					continue;
				}
				// a melee bandit from Skyrim.esm first (EncBandit01Melee... records come first in the file)
				if (npc->GetFile(0) && std::string_view(npc->GetFile(0)->GetFilename()) == "Skyrim.esm") {
					return npc;
				}
				if (!fallback) {
					fallback = npc;
				}
			}
			return fallback;
		}
	}

	void SpawnBandit() { SpawnBanditAt(nullptr, 0.0f); }

	// [v49h30] user 12/11 02:44: "PDA 연동은 초반부부터 실행이 안 돼 - 다음 절차로 안 넘어가고 그대로". Log 02:39:24: the test was the
	// player self-death test, which kills with NO killer and refuses to run with any living NPC within 1500 u (made on purpose so that
	// PDA starts nothing, 11/30). Papyrus.0.log 02:39:24: pdaPlayerScript.StartPDA() line 280 'Cannot call IsCommandedActor() on a None
	// object' - PDA's own source (pdaPlayerScript.psc, OnDying -> StartPDA): with no killer it searches 1500 u for an aggressor, finds
	// none and goes to its no-aggressor branch (prompt / generic scene / nothing) - PDA_IsRunning never became 1, so the bridge never
	// engaged ([PDA] lines stop at the hook registration). The bandit event needs a killer in BanditFaction (CheckKiller()). This test
	// does what a real death does: a hostile Skyrim.esm bandit, its first weapon hit kills the player WITH the bandit as the killer
	// (KillImpl(attacker), so OnDying(akKiller) gets it), the player is split horizontally (the bridge handles the upper / lower
	// halves only) and the bandit is NOT removed - PDA takes it as the aggressor.
	void SpawnPdaTestBandit(int a_plane)
	{
		g_pdaTestPlane = a_plane == 2 ? 2 : 1;
		if (!PDABridge::Ready()) {
			RE::DebugNotification("BodySplit: Player Death Aftermath가 로드되지 않았습니다");
			logger::warn("[Tester] PDA test: Player Death Aftermath.esp not loaded");
			return;
		}
		if (!Settings::Get().pdaBridge) {
			RE::DebugNotification("BodySplit: PDA 연동이 꺼져 있습니다 (테스터의 PDA 연동 체크)");
			logger::warn("[Tester] PDA test: PDA.bEnable is off");
			return;
		}
		for (auto& h : g_pdaExtras) {
			if (auto r = h.get()) DisableDeleteLater(r.get());
		}
		g_pdaExtras.clear();
		SpawnBanditAt(nullptr, 0.0f);
		if (!g_armed) {
			return;
		}
		g_pdaTest = true;
		// [v49h30] user 12/11 03:02: about 4 bandits for the PDA test - the armed one (the killer) + 3 more beside / behind it. They are
		// PDA's bandits for the scenes (same Skyrim.esm record, BanditFaction kept) but stay out of the fight until the player is dead
		// (aggression 0): only the armed bandit's first weapon hit kills, no other blow can kill the player first.
		std::string extras;
		if (auto lead = g_bandit.get(); lead) {
			auto* base = lead->GetBaseObject();
			auto* player = RE::PlayerCharacter::GetSingleton();
			const float yaw = player->GetAngleZ();
			static constexpr float kSide[3] = { -160.0f, 160.0f, 0.0f };
			static constexpr float kBack[3] = { 80.0f, 80.0f, 220.0f };
			for (int i = 0; i < 3 && base; ++i) {
				auto ref = player->PlaceObjectAtMe(base, false);
				SceneUtil::KeepCreated(ref.get(), "tester spawn");   // [v49h36] see SceneUtil "Created actors"
				auto* b = ref ? ref->As<RE::Actor>() : nullptr;
				if (!b) continue;
				auto pos = lead->GetPosition();
				pos.x += std::cos(yaw) * kSide[i] + std::sin(yaw) * kBack[i];
				pos.y += -std::sin(yaw) * kSide[i] + std::cos(yaw) * kBack[i];
				b->data.angle.z = yaw + 3.14159f;
				b->SetPosition(pos, true);
				RunConsole("setav aggression 0", b);
				RunConsole("stopcombat", b);
				// [v49h48t] test 12/18 09:22: aggression 0 did not keep them out - the armed bandit went for the follower first, these
				// three helped it (an ally in combat) and killed the player with daggers (deep stab, no split, no PDA bridge). Held in
				// place (restrained: no movement, no attack) until the armed bandit's hit, then free for PDA's scenes.
				RunConsole("setrestrained 1", b);
				g_pdaExtras.push_back(b->GetHandle());
				extras += std::format(" {:08X}", b->GetFormID());
			}
		}
		// [v49h49] test 12/18 11:32: the follower (Uthgerd) attacked the test bandit and killed it before its hit - every follower near the
		// player is held still (restrained) until the hit, then free again (PDA may use them)
		std::string held;
		g_pdaHeldFollowers.clear();
		if (auto* pl = RE::ProcessLists::GetSingleton()) {
			auto* player = RE::PlayerCharacter::GetSingleton();
			for (auto& h : pl->highActorHandles) {
				auto a = h.get();
				if (!a || a.get() == player || a->IsDead() || !Splitter::IsFollower(a.get())) continue;
				if (player && a->GetPosition().GetDistance(player->GetPosition()) > 4000.0f) continue;
				RunConsole("stopcombat", a.get());
				RunConsole("setrestrained 1", a.get());
				g_pdaHeldFollowers.push_back(a->GetHandle());
				held += std::format(" {:08X}", a->GetFormID());
			}
		}
		const bool sag = g_pdaTestPlane == 2;
		logger::info("[Tester] PDA test armed: the bandit's first weapon hit kills the player with the bandit as the killer + {} split; the bandit stays "
					 "(PDA's aggressor) | {} more bandit(s) out of the fight (restrained until the hit):{} | follower(s) held still until the hit:{} | PDA.bForceDeath {} "
					 "bLowerScene {} bTagFilter {} bSagittalRejoin {}",
			sag ? "MIDSAGITTAL" : "horizontal", g_pdaExtras.size(), extras, held.empty() ? " none" : held, Settings::Get().pdaForceDeath, Settings::Get().pdaLowerScene,
			Settings::Get().pdaTagFilter, Settings::Get().pdaSagRejoin);
		RE::DebugNotification(std::format("BodySplit: PDA 테스트 - 산적 {}명, 무기 든 산적의 첫 타격에 사망 + {}", 1 + g_pdaExtras.size(), sag ? "세로(좌우) 분할" : "상하 분할").c_str());
	}

	void SpawnBanditAt(const RE::NiPoint3* a_pos, float a_yaw)
	{
		g_attackKind = 0;
		auto* player = RE::PlayerCharacter::GetSingleton();
		auto* base = FindBanditBase();
		if (!player || !base) {
			RE::DebugNotification("BodySplit: 산적 NPC 기록을 찾지 못했습니다");
			logger::warn("[Tester] no bandit base found");
			return;
		}
		ClearBandit();
		auto ref = player->PlaceObjectAtMe(base, false);
		SceneUtil::KeepCreated(ref.get(), "tester spawn");   // [v49h36] see SceneUtil "Created actors"
		auto* bandit = ref ? ref->As<RE::Actor>() : nullptr;
		if (!bandit) {
			return;
		}
		const float yaw = player->GetAngleZ();
		auto pos = player->GetPosition();
		pos.x += std::sin(yaw) * 400.0f;
		pos.y += std::cos(yaw) * 400.0f;
		if (a_pos) {
			pos = *a_pos;
			bandit->data.angle.z = a_yaw;
		}
		bandit->SetPosition(pos, true);
		// [+ v0.7] a melee weapon of the current turn (sword, axe, mace, dagger, greatsword, battleaxe, warhammer) - never a bow
		ChooseBanditWeapon();
		logger::info("[Tester] bandit weapon: {}", ArmBandit(bandit));
		g_bandit = bandit->GetHandle();
		g_banditName = bandit->GetDisplayFullName();
		g_hitLogs = 0;
		g_armed = true;
		logger::info("[Tester] hostile bandit spawned {:08X} (base {:08X} '{}') - its first hit kills and splits the player", bandit->GetFormID(),
			base->GetFormID(), g_banditName);
		RE::DebugNotification("BodySplit: 적대 산적 소환 - 첫 타격에 플레이어 즉사 + 몸통 분할");
	}

	// [+ 12/03 v33r] the test attacker of one kind, in front of the player; its first hit OF THAT KIND kills and splits the player
	void SpawnTestAttacker(int a_kind)
	{
		a_kind = std::clamp(a_kind, 0, 4);
		auto* player = RE::PlayerCharacter::GetSingleton();
		if (!player) {
			return;
		}
		RE::TESNPC* base = nullptr;
		RE::TESObjectWEAP* weapon = nullptr;
		RE::TESAmmo* ammo = nullptr;
		RE::SpellItem* spell = nullptr;
		std::string what;
		RE::TESNPC* guard = a_kind == 4 ? nullptr : FindGuardBase();
		if (a_kind == 0) {
			base = guard ? guard : FindBanditBase();
			what = "melee weapon of the current turn";
		} else if (a_kind == 1 || a_kind == 2) {
			float ranged = 0.0f, melee = 0.0f;
			base = guard ? guard : FindArcherBase(ranged, melee);
			weapon = FindRangedWeapon(a_kind == 2);
			ammo = FindAmmo(a_kind == 2);
			what = std::format("combat style ranged x{:.2f} / melee x{:.2f} | weapon {:08X} '{}' | ammunition {:08X} '{}'", ranged, melee, weapon ? weapon->GetFormID() : 0,
				weapon ? weapon->GetName() : "-", ammo ? ammo->GetFormID() : 0, ammo ? ammo->GetName() : "-");
			if (!weapon || !ammo) {
				logger::warn("[Tester] {} test: no {} found in the loaded data ({})", kAttackKind[a_kind], !weapon ? "weapon" : "ammunition", what);
				RE::DebugNotification(a_kind == 2 ? "BodySplit: 석궁 또는 볼트를 찾지 못했습니다 (로그 확인)" : "BodySplit: 활 또는 화살을 찾지 못했습니다 (로그 확인)");
				return;
			}
		} else if (a_kind == 3) {
			base = guard ? guard : FindBanditBase();
			spell = FindAttackSpell();
			what = std::format("spell {:08X} '{}'", spell ? spell->GetFormID() : 0, spell ? spell->GetName() : "-");
			if (!spell) {
				logger::warn("[Tester] magic test: no hostile aimed fire-and-forget Destruction spell with a projectile found");
				RE::DebugNotification("BodySplit: 쏠 수 있는 파괴 마법을 찾지 못했습니다 (로그 확인)");
				return;
			}
		} else {
			std::string race;
			base = FindCreatureBase(race);
			what = "race " + race;
		}
		if (!base) {
			logger::warn("[Tester] {} test: no NPC record to spawn ({})", kAttackKind[a_kind], what);
			RE::DebugNotification("BodySplit: 소환할 적 기록을 찾지 못했습니다 (로그 확인)");
			return;
		}
		ClearBandit();
		auto ref = player->PlaceObjectAtMe(base, false);
		SceneUtil::KeepCreated(ref.get(), "tester spawn");   // [v49h36] see SceneUtil "Created actors"
		auto* enemy = ref ? ref->As<RE::Actor>() : nullptr;
		if (!enemy) {
			return;
		}
		// archers and the caster stand far enough to shoot, the creature close enough to charge
		const float dist = a_kind == 0 ? 400.0f : a_kind == 4 ? 500.0f : 900.0f;
		const float yaw = player->GetAngleZ();
		auto pos = player->GetPosition();
		pos.x += std::sin(yaw) * dist;
		pos.y += std::cos(yaw) * dist;
		enemy->data.angle.z = yaw + 3.14159f;   // facing the player
		enemy->SetPosition(pos, true);
		std::string armed = "as it comes";
		if (base == guard && guard) {
			// a guard is no enemy by itself: out of every faction (no arrest talk, no bounty, no friends who join in), aggressive
			// towards anyone who is not an ally, and sent at the player - the console commands the arena fights already use
			RunConsole("removefromallfactions", enemy);
			RunConsole("setav aggression 2", enemy);
			RunConsole("startcombat 00000014", enemy);
		}
		if (a_kind == 0) {
			ChooseBanditWeapon();
			armed = ArmBandit(enemy);
		} else if (a_kind == 1 || a_kind == 2) {
			armed = ArmWith(enemy, weapon, ammo);
			g_attackWeapon = weapon->GetFormID();
			g_attackAmmo = ammo->GetFormID();
			g_castTries = 0;
		} else if (a_kind == 3) {
			armed = ArmWith(enemy, nullptr, nullptr);
			enemy->AddSpell(spell);
			g_attackSpell = spell->GetFormID();
			g_castTries = 0;
		}
		g_attackKind = a_kind;
		{
			// [+ v33w] game 02:52 / 02:54: the first arrow's own damage brought up the game's "low health" help box, which
			// paused the game in the middle of the split (the halves stayed frozen until it was closed); game 03:28: a guard's
			// power attack killed the player outright before the tester's own kill. Test only: more health (the test save is
			// loaded again afterwards, nothing of this is kept).
			RunConsole("modav health 3000", RE::PlayerCharacter::GetSingleton());
		}
		g_bandit = enemy->GetHandle();
		g_banditName = enemy->GetDisplayFullName();
		g_hitLogs = 0;
		g_armed = true;
		logger::info("[Tester] {} test: hostile {:08X} '{}' (base {:08X} [{}]) {:.0f} u in front of the player | {} | {} - its first {} kills and splits the player",
			kAttackKind[a_kind], enemy->GetFormID(), g_banditName, base->GetFormID(), base->GetFile(0) ? base->GetFile(0)->GetFilename() : std::string_view("?"), dist, what, armed,
			a_kind == 3 ? "spell hit" : a_kind == 4 ? "hit" : "arrow / bolt hit");
		RE::DebugNotification(std::format("BodySplit: {} 적 소환 - 첫 {} 명중에 플레이어 즉사 + 몸통 분할", kAttackKind[a_kind], a_kind == 3 ? "마법" : a_kind == 4 ? "공격" : "화살·볼트").c_str());
		if (a_kind == 3) {
			Later(1500ms, []() { CastAtPlayerStep(); });
		} else if (a_kind == 1 || a_kind == 2) {
			Later(1500ms, []() { ShootAtPlayerStep(); });
		}
	}

	// bow / crossbow: only a projectile hit counts (not a bash with the bow in close combat); magic: only a hit whose source is a spell
	// [12/04 v33v] game 21:42 (v33u): nine practice arrows shot by the tester hit the player (blood, low-health box, dead
	// after 20 s of damage) and none counted - the bow / crossbow test asked for a projectile in the hit event. Creation Kit
	// wiki, Talk:OnHit - ObjectReference ("Projectile"): two authors report that the projectile is None when an NPC's arrow
	// hits the player. The hit event's source (the weapon) decides instead: a bow / crossbow, the weapon or ammunition the
	// tester shoots - and not a bash with it. NotePlayerHit logs what every hit event of an armed test really carried.
	bool TestHitCounts(RE::FormID a_source, RE::FormID a_projectile, bool a_bash)
	{
		switch (g_attackKind) {
		case 1:
		case 2:
			{
				if (a_projectile != 0) {
					return true;
				}
				if (a_bash || !a_source) {
					return false;
				}
				if (a_source == g_attackWeapon || a_source == g_attackAmmo) {
					return true;
				}
				auto* w = RE::TESForm::LookupByID<RE::TESObjectWEAP>(a_source);
				return w && (w->GetWeaponType() == RE::WEAPON_TYPE::kBow || w->GetWeaponType() == RE::WEAPON_TYPE::kCrossbow);
			}
		case 3:
			{
				auto* f = a_source ? RE::TESForm::LookupByID(a_source) : nullptr;
				return f && f->Is(RE::FormType::Spell);
			}
		default:
			{
				// [12/04 v33w] game 03:30 (melee): the event that triggered the kill was the SPELL 'H2H_Stamina' (another mod's effect
				// at the start of the swing) - the blade had not landed, so there was no contact point and Precision's record came
				// too late. Melee: only a weapon's own hit counts. Creature: anything but a spell.
				auto* f = a_source ? RE::TESForm::LookupByID(a_source) : nullptr;
				if (g_attackKind == 0) {
					return f && f->Is(RE::FormType::Weapon) && !a_bash;
				}
				return !f || !f->Is(RE::FormType::Spell);
			}
		}
	}

	void NotePlayerHit(RE::TESObjectREFR* a_cause, RE::FormID a_source, RE::FormID a_projectile, std::uint32_t a_flags)
	{
		if (!g_armed || g_hitLogs.fetch_add(1) >= 12) {
			return;
		}
		auto* src = a_source ? RE::TESForm::LookupByID(a_source) : nullptr;
		auto* prj = a_projectile ? RE::TESForm::LookupByID(a_projectile) : nullptr;
		const bool bash = (a_flags & static_cast<std::uint32_t>(RE::TESHitEvent::Flag::kBashAttack)) != 0;
		const bool ours = a_cause && IsTestAttacker(a_cause);
		logger::info("[Tester] hit event on the player ({} test armed): cause {:08X} '{}'{} | source {:08X} '{}' (form type {}) | projectile {:08X} '{}' | flags {:#x} -> {}",
			kAttackKind[std::clamp(g_attackKind, 0, 4)], a_cause ? a_cause->GetFormID() : 0, a_cause ? a_cause->GetName() : "none", ours ? " = the test attacker" : " (not the test attacker)",
			a_source, src ? src->GetName() : "none", src ? static_cast<int>(src->GetFormType()) : -1, a_projectile, prj ? prj->GetName() : "none", a_flags,
			ours && TestHitCounts(a_source, a_projectile, bash) ? "counts: kill + split" : "does not count");
	}

	// which creature races the loaded official files hold as non-unique NPCs (editor ID x records) - the names for Tester.sCreatureRaces
	void LogCreatureRaces()
	{
		std::map<std::string, int> races;
		for (auto* npc : RE::TESDataHandler::GetSingleton()->GetFormArray<RE::TESNPC>()) {
			if (!npc || npc->IsUnique() || FileRank(npc) != 0) {
				continue;
			}
			auto* race = npc->GetRace();
			const char* id = race ? race->GetFormEditorID() : nullptr;
			if (id && *id) {
				++races[ToLower(id)];
			}
		}
		std::string line;
		int n = 0;
		for (auto& [id, c] : races) {
			line += std::format(" {} x{}", id, c);
			if (++n % 12 == 0) {
				logger::info("[Tester] races of non-unique NPCs:{}", line);
				line.clear();
			}
		}
		if (!line.empty()) {
			logger::info("[Tester] races of non-unique NPCs:{}", line);
		}
		logger::info("[Tester] {} race(s) listed | Tester.sCreatureRaces = '{}'", races.size(), Settings::Get().testCreatureRaces);
		RE::DebugNotification(std::format("BodySplit: 종족 {}개를 로그에 남겼습니다", races.size()).c_str());
	}

	void ClearBandit()
	{
		g_armed = false;
		g_pdaTest = false;
		if (auto ref = g_bandit.get()) {
			DisableDeleteLater(ref.get());
		}
		g_bandit = {};
	}

	bool IsTestAttacker(RE::TESObjectREFR* a_ref)
	{
		if (!g_armed || !a_ref) {
			return false;
		}
		auto ref = g_bandit.get();
		return ref && ref.get() == a_ref;
	}

	namespace
	{
		// [+ 12/04 v33v] waits (0.1 s steps, 5 s at most) until the split that was just queued has its two halves, then the overview shot
		void CamWhenSplit(RE::ActorHandle a_before, int a_try)
		{
			auto p = Splitter::Get().LastLower().get();
			auto up = Splitter::Get().LastUpper().get();
			auto was = a_before.get();
			// [v33w] game 02:52: the camera looked at z -1423 - the lower half's copy was not at the body yet
			const bool placed = p && up && p->Get3D() && up->Get3D() && (p->Get3D()->world.translate - up->Get3D()->world.translate).Length() < 500.0f;
			if (p && p.get() != was.get() && placed) {
				ObserveOverview();
				return;
			}
			if (a_try < 50) {
				Later(100ms, [a_before, a_try]() { CamWhenSplit(a_before, a_try + 1); });
			}
		}
	}

	void OnPlayerHitByTester(RE::Actor* a_attacker, const std::string& a_swing)
	{
		auto* player = RE::PlayerCharacter::GetSingleton();
		if (!player || !g_armed.exchange(false)) {
			return;
		}
		// [v33w] game 03:28: the blow itself had killed the player - the tester returned and nothing was split. A real kill is
		// split as it is (the game's own push, no forced kill).
		const bool realKill = player->IsDead();
		if (g_pdaTest.exchange(false)) {   // [v49h30] see SpawnPdaTestBandit
			for (auto& h : g_pdaExtras) {   // the other bandits may take part now (PDA calms / directs them itself)
				if (auto r = h.get()) {
					RunConsole("setrestrained 0", r.get());   // [v49h48t]
					RunConsole("setav aggression 1", r.get());
				}
			}
			for (auto& h : g_pdaHeldFollowers) {   // [v49h49]
				if (auto f = h.get()) RunConsole("setrestrained 0", f.get());
			}
			g_pdaHeldFollowers.clear();
			logger::info("[Tester] PDA test: the bandit {:08X} hit the player (swing '{}') -> {} + {} split, the bandit stays as the killer", a_attacker ? a_attacker->GetFormID() : 0,
				a_swing, realKill ? "the blow itself killed the player" : "lethal hit with the bandit as the killer", g_pdaTestPlane.load() == 2 ? "midsagittal" : "horizontal");
			Splitter::Get().HintAggressor(a_attacker);
			if (!realKill) {
				Splitter::Get().HintForcedKill();
			}
			Splitter::Get().ForcePlane(player->GetFormID(), g_pdaTestPlane.load());   // 1 horizontal: the bridge holds the halves / 2 midsagittal: joined + sewn
			if (!Splitter::Get().TryQueue(player, "PDA bandit test", true, a_swing, true)) {
				Splitter::Get().ForcePlane(player->GetFormID(), 0);
				RE::DebugNotification("BodySplit: 플레이어 분할 불가 (로그 확인)");
			}
			if (!realKill) {
				player->KillImpl(a_attacker, 100000.0f, true, true);   // OnDying(akKiller = the bandit) -> PDA's CheckKiller -> bandit event
			}
			g_bandit = {};   // not removed: PDA's aggressor
			return;
		}
		logger::info("[Tester] player hit by the test attacker - kind {} ({}), swing='{}' -> {}", g_attackKind, kAttackKind[std::clamp(g_attackKind, 0, 4)], a_swing,
			realKill ? "the blow itself killed the player: body split of a real kill" : "lethal hit + body split");
		// queue first (player allowed for this test), then the lethal hit
		Splitter::Get().HintAggressor(a_attacker);   // [v33t] the blow comes from this attacker (direction for the cut impulse and the lay-down)
		if (!realKill) {
			Splitter::Get().HintForcedKill();        // [v33w] no blow of the game kills here: the body gets the blow's push at its death
		}
		Splitter::Get().ForcePlane(player->GetFormID(), g_attackPlane);   // [v43d] 0 = the blow decides, 1 = horizontal, 2 = midline
		if (!Splitter::Get().TryQueue(player, "bandit test", true, a_swing, true)) {
			Splitter::Get().ForcePlane(player->GetFormID(), 0);
			RE::DebugNotification("BodySplit: 플레이어 분할 불가 (로그 확인)");
		}
		// [12/03 v33u] game 21:12: after the wolf's kill another mod asked about a "hunter ambush" and moved the player into its own
		// scene although the wolf was removed at once. The death is given no killer, like the self-death test ("PDA 장면 방지");
		// the blow's direction comes from HintAggressor above.
		const auto lowerBefore = Splitter::Get().LastLower();
		if (!realKill) {
			player->KillImpl(nullptr, 100000.0f, true, true);
		}
		// [+ 12/04 v33v] the recordings of 21:38-21:46 missed the fall (the death camera looked away): overview shot as soon as the split is done
		if (Settings::Get().testAttackAutoCam) {
			CamWhenSplit(lowerBefore, 0);
		}
		// [v33t] user 20:54: "once the player is dead, remove that NPC at once" (guard or creature) - nothing of another mod's
		// aftermath starts with it, and it does not keep hitting the halves
		logger::info("[Tester] player dead -> test attacker {:08X} removed at once", a_attacker ? a_attacker->GetFormID() : 0);
		ClearBandit();
	}

	namespace
	{
		constexpr RE::FormID kBanditFaction = 0x0001BCC0;  // Skyrim.esm BanditFaction

		// generic (not unique, not essential/protected), adult, playable-race NPC records of Skyrim.esm
		std::vector<RE::TESNPC*> VictimCandidates()
		{
			std::vector<RE::TESNPC*> out;
			auto* dh = RE::TESDataHandler::GetSingleton();
			if (!dh) {
				return out;
			}
			for (auto* npc : dh->GetFormArray<RE::TESNPC>()) {
				if (!npc || npc->IsUnique() || npc->IsEssential() || npc->IsProtected() || npc->IsSummonable()) {
					continue;
				}
				auto* file = npc->GetFile(0);
				if (!file || std::string_view(file->GetFilename()) != "Skyrim.esm") {
					continue;
				}
				auto* race = npc->race;
				if (!race || !race->HasKeywordString("ActorTypeNPC") || race->data.flags.none(RE::RACE_DATA::Flag::kPlayable) ||
					race->data.flags.any(RE::RACE_DATA::Flag::kChild)) {
					continue;
				}
				// [12/05 v43d] user 19:37 (Khajiit / Argonian sections): Tester.sVictimRaces narrows the pool to those races
				if (!Settings::Get().testVictimRaces.empty()) {
					const char* id = race->GetFormEditorID();
					std::string low = id ? id : "";
					std::transform(low.begin(), low.end(), low.begin(), [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
					bool hit = false;
					for (const auto& w : SplitList(Settings::Get().testVictimRaces, true)) {
						hit = hit || (!w.empty() && low.find(w) != std::string::npos);
					}
					if (!hit) {
						continue;
					}
				}
				out.push_back(npc);
			}
			return out;
		}
	}

	namespace
	{
		// Toast's Guro gore outfits (Guro Custom / Mid Quad / Left Hand ...) are put on some NPCs by other mods: such an NPC
		// already has hidden body parts before any split. Worn or carried items and the 3D are checked.
		std::string GuroMark(RE::Actor* a_actor)
		{
			auto low = [](std::string v) {
				std::transform(v.begin(), v.end(), v.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
				return v;
			};
			for (auto& [obj, data] : a_actor->GetInventory()) {
				if (!obj || data.first <= 0) {
					continue;
				}
				const std::string n = low(obj->GetName() ? obj->GetName() : "");
				auto* file = obj->GetFile(0);
				const std::string fn = low(file ? std::string(file->GetFilename()) : std::string());
				if (n.find("guro") != std::string::npos || fn.find("guro") != std::string::npos) {
					return std::format("item '{}' [{}]", obj->GetName(), fn);
				}
			}
			std::string hit;
			if (auto* root = a_actor->Get3D(false)) {
				RE::BSVisit::TraverseScenegraphGeometries(root, [&](RE::BSGeometry* g) {
					const std::string n = low(g->name.c_str() ? g->name.c_str() : "");
					if (n.find("guro") != std::string::npos || n.find("gore") != std::string::npos || n.find("bloodyribs") != std::string::npos) {
						hit = std::format("shape '{}'", g->name.c_str());
						return RE::BSVisit::BSVisitControl::kStop;
					}
					return RE::BSVisit::BSVisitControl::kContinue;
				});
			}
			return hit;
		}

	}

	// [+ 12/04 v33y] real-kill test: every other tester kill is forced (KillImpl), so what a REAL killing blow does to the body
	// (the game's and Precision's own push, the death animation and its skip) was never measured. Here the victim has 1 health
	// and the bandit's own blow kills it; the tester only queues the split once the NPC is really dead.
	std::atomic<bool> g_realKill{ false };
	std::atomic<int>  g_realKillLogs{ 0 };

	void SpawnHitTestNpc(VictimKind a_kind)
	{
		g_realKill = false;
		SpawnHitTestNpcAt(a_kind, false, {}, 0.0f, {});
	}

	void SpawnRealKillNpc(VictimKind a_kind)
	{
		g_realKill = true;
		g_realKillLogs = 0;
		SpawnHitTestNpcAt(a_kind, false, {}, 0.0f, {});
	}

	bool PairHitCounts(RE::FormID a_source, bool a_bash)
	{
		// game 03:30: other mods fire spell hit events at the START of a swing ('H2H_Stamina', 'Neck Injury') with the attacker
		// as cause - the blade has not landed then
		auto* f = a_source ? RE::TESForm::LookupByID(a_source) : nullptr;
		return f && f->Is(RE::FormType::Weapon) && !a_bash;
	}

	// a_placed: victim at a_pos facing a_yaw, bandit at a_banditPos facing the victim (arena); else around the player
	void SpawnHitTestNpcAt(VictimKind a_kind, bool a_placed, const RE::NiPoint3& a_pos, float a_yaw, const RE::NiPoint3& a_banditPos)
	{
		auto* player = RE::PlayerCharacter::GetSingleton();
		if (!player) {
			return;
		}
		if (auto old = g_victim.get()) {
			// [fix 18:45] the previous split's halves go together (before: only the upper half faded away, the
			// lower-half copy stayed until the 300 s cleanup)
			Splitter::Get().RemoveSplitOf(old.get());
			DisableDeleteLater(old.get());
		}
		g_victim = {};
		static std::mt19937 rng{ std::random_device{}() };
		auto pool = VictimCandidates();
		std::shuffle(pool.begin(), pool.end(), rng);
		auto* banditFaction = RE::TESForm::LookupByID<RE::TESFaction>(kBanditFaction);
		float yaw = a_yaw;
		RE::NiPoint3 pos = a_pos;
		RE::NiPoint3 banditPos = a_banditPos;
		if (!a_placed) {
			// [+] open space: the pair is placed along the most open direction (never into a wall), victim first, bandit behind it
			const auto spot = FindOpenDirection(player);
			yaw = spot.ok ? spot.yaw : player->GetAngleZ();
			const RE::NiPoint3 dir{ std::sin(yaw), std::cos(yaw), 0.0f };
			pos = player->GetPosition() + dir * 300.0f;
			banditPos = player->GetPosition() + dir * 470.0f;
			if (!spot.ok) {
				RE::DebugNotification("BodySplit: 주변에 넓은 공간이 없습니다 - 정면에 소환 (넓은 곳이나 테스트 공간에서 하세요)");
			}
		}
		RE::Actor* npc = nullptr;
		int tries = 0;
		for (auto* base : pool) {
			if (!BaseCanMatch(base, a_kind == VictimKind::kBandit, a_kind == VictimKind::kFemale, banditFaction)) {
				continue;
			}
			if (++tries > 40) {
				break;
			}
			auto ref = player->PlaceObjectAtMe(base, false);
			SceneUtil::KeepCreated(ref.get(), "tester spawn");   // [v49h36] see SceneUtil "Created actors"
			auto* a = ref ? ref->As<RE::Actor>() : nullptr;
			if (!a) {
				continue;
			}
			// templates are resolved only on the placed actor: check sex / faction there
			auto* resolved = a->GetActorBase();
			const bool female = resolved && resolved->IsFemale();
			const bool bandit = banditFaction && a->IsInFaction(banditFaction);
			const bool ok = a_kind == VictimKind::kBandit ? bandit : (!bandit && female == (a_kind == VictimKind::kFemale));
			// [fix 16:40] a ghost ('유령', base 000B117E) vanishes into an effect when it dies - both halves disappeared
			const bool ghost = a->IsGhost() || a->HasKeywordString("ActorTypeGhost");
			const bool caster = CastsSpells(resolved);
			// [06:29 user] NPCs in Guro gore outfits are never test victims (their cut looks wrong by nature - not ours to fix)
			const std::string guro = GuroMark(a);
			if (!guro.empty()) {
				logger::info("[Tester] skipped {:08X} '{}' as hit-test victim: Guro gore ({})", a->GetFormID(), a->GetDisplayFullName(), guro);
			}
			if (!ok || ghost || caster || a->IsEssential() || !guro.empty()) {
				DisableDeleteLater(a);
				continue;
			}
			npc = a;
			break;
		}
		if (!npc) {
			RE::DebugNotification("BodySplit: 조건에 맞는 NPC를 찾지 못했습니다");
			logger::warn("[Tester] no victim found for kind {}", static_cast<int>(a_kind));
			return;
		}
		const auto armed = ArmMelee(npc);
		npc->data.angle.z = yaw;  // faces the bandit
		npc->SetPosition(pos, true);
		npc->GetActorRuntimeData().boolFlags.reset(RE::Actor::BOOL_FLAGS::kEssential, RE::Actor::BOOL_FLAGS::kProtected);
		npc->AsActorValueOwner()->SetActorValue(RE::ActorValue::kAggression, 0.0f);  // never starts a fight with the player
		if (g_realKill) {
			npc->AsActorValueOwner()->SetBaseActorValue(RE::ActorValue::kHealth, 1.0f);   // one hit of any weapon kills
			npc->AsActorValueOwner()->SetActorValue(RE::ActorValue::kDamageResist, 0.0f);
			logger::info("[Tester] real-kill test: victim {:08X} '{}' has health {:.0f} - the bandit's own blow kills it, no forced kill", npc->GetFormID(),
				npc->GetDisplayFullName(), npc->AsActorValueOwner()->GetActorValue(RE::ActorValue::kHealth));
		}
		g_victim = npc->GetHandle();
		// [16:45 user] the random OBody body is a separate add-on now (BodySplitFramework_OBodyRandom, the user's modpack only):
		// the core only announces the tester's woman; with no add-on installed nothing happens
		if (a_kind == VictimKind::kFemale) {
			Messages::TesterActor msg{ npc->GetFormID(), 0 };
			Messages::Dispatch(Messages::kTesterWomanSpawned, &msg, sizeof(msg));
		}
		SpawnBanditAt(&banditPos, std::atan2(pos.x - banditPos.x, pos.y - banditPos.y));  // the attacker: its first hit on this NPC kills it (the game's own death) and splits it
		auto bandit = g_bandit.get();
		if (auto* ba = bandit ? bandit->As<RE::Actor>() : nullptr) {
			ba->AsActorValueOwner()->SetActorValue(RE::ActorValue::kAggression, 0.0f);
			RunConsole("setghost 1", ba);  // [+] the victim can never kill the attacker (mages, archers)
			logger::info("[Tester] arena fighters armed: victim {} | bandit {}", armed, ArmBandit(ba));
			// [fix 16:34] neither side may run away (Confidence 4 = foolhardy): in the 2nd arena run both kept ~1500 apart
			ba->AsActorValueOwner()->SetActorValue(RE::ActorValue::kConfidence, 4.0f);
		}
		npc->AsActorValueOwner()->SetActorValue(RE::ActorValue::kConfidence, 4.0f);
		// [+] the fight starts by itself a moment later (3D and AI need a few frames)
		if (bandit) {
			const auto vId = npc->GetFormID();
			const auto bId = bandit->GetFormID();
			const auto kind = a_kind;
			std::thread([vId, bId, kind, pos, yaw, banditPos]() {
				std::this_thread::sleep_for(1500ms);
				auto replaced = std::make_shared<std::atomic<bool>>(false);
				SKSE::GetTaskInterface()->AddTask([vId, bId, kind, pos, yaw, banditPos, replaced]() {
					// [06:29 user] a Guro outfit that only showed up with the loaded 3D / leveled inventory: another victim instead
					static int s_guroRetries = 0;
					auto* v = RE::TESForm::LookupByID<RE::Actor>(vId);
					if (const std::string guro = v ? GuroMark(v) : std::string(); !guro.empty() && s_guroRetries < 5) {
						++s_guroRetries;
						logger::info("[Tester] victim {:08X} turned out to wear Guro gore ({}) - replaced (try {})", vId, guro, s_guroRetries);
						*replaced = true;
						SpawnHitTestNpcAt(kind, true, pos, yaw, banditPos);
						return;
					}
					s_guroRetries = 0;
					// [fix v33z] game 07:56: the base health of 1 did not hold (the leveled NPC stood at 269 and took 5 hits) -
					// its health is damaged down to 1 here, when its 3D and stats are in place
					if (g_realKill && v) {
						auto* avo = v->AsActorValueOwner();
						const float cur = avo->GetActorValue(RE::ActorValue::kHealth);
						if (cur > 1.5f) {
							avo->RestoreActorValue(RE::ACTOR_VALUE_MODIFIER::kDamage, RE::ActorValue::kHealth, -(cur - 1.0f));
						}
						logger::info("[Tester] real-kill test: victim {:08X} health {:.1f} -> {:.1f}", vId, cur, avo->GetActorValue(RE::ActorValue::kHealth));
					}
					StartFight(vId, bId);
				});
				std::this_thread::sleep_for(300ms);
				if (replaced->load()) {
					return;
				}
				// [+] the order is repeated until the attacker is really fighting (startcombat alone did not always stick)
				for (int i = 0; i < 15; ++i) {
					std::this_thread::sleep_for(2000ms);
					SKSE::GetTaskInterface()->AddTask([vId, bId, i]() {
						auto* b = RE::TESForm::LookupByID<RE::Actor>(bId);
						auto* v = RE::TESForm::LookupByID<RE::Actor>(vId);
						if (!b || !v || v->IsDead() || !g_armed) {
							return;
						}
						const float d = b->GetPosition().GetDistance(v->GetPosition());
						// [diagnostics] who each side is fighting and with what (why they did not close in)
						auto tgtName = [](RE::Actor* a) -> std::string {
							auto t = a->GetActorRuntimeData().currentCombatTarget.get();
							return t ? std::format("{:08X}", t->GetFormID()) : std::string("none");
						};
						auto weap = [](RE::Actor* a) -> std::string {
							auto* r = a->GetEquippedObject(false);
							auto* l = a->GetEquippedObject(true);
							return std::format("R='{}' L='{}'", r ? r->GetName() : "-", l ? l->GetName() : "-");
						};
						logger::info("[Tester] fight check #{}: distance={:.0f} | bandit combat={} target={} {} | victim combat={} target={} {}", i + 1, d,
							b->IsInCombat(), tgtName(b), weap(b), v->IsInCombat(), tgtName(v), weap(v));
						if (!b->IsInCombat()) {
							StartFight(vId, bId);
						}
						// [fix 16:34] approach assist: still far apart after 6 s -> the attacker is put 250 units in front of
						// the victim (facing it), the fight then happens in view instead of never
						if (i >= 2 && d > 500.0f) {
							const auto vp = v->GetPosition();
							auto dir = b->GetPosition() - vp;
							dir.z = 0.0f;
							const float len = dir.Length();
							if (len > 1.0f) {
								dir /= len;
							}
							const RE::NiPoint3 np{ vp.x + dir.x * 250.0f, vp.y + dir.y * 250.0f, vp.z };
							b->data.angle.z = std::atan2(vp.x - np.x, vp.y - np.y);
							b->SetPosition(np, true);
							StartFight(vId, bId);
							logger::info("[Tester] approach assist: bandit moved next to the victim (was {:.0f} apart)", d);
						}
					});
				}
			}).detach();
		}
		static constexpr const char* kKind[] = { "여성 NPC", "남성 NPC", "산적" };
		logger::info("[Tester] NPC hit test ({}): victim {:08X} '{}' (base {:08X}), bandit {:08X} - console: prid {:08X} / startcombat {:08X}",
			kKind[static_cast<int>(a_kind)], npc->GetFormID(), npc->GetDisplayFullName(), npc->GetActorBase() ? npc->GetActorBase()->GetFormID() : 0,
			bandit ? bandit->GetFormID() : 0, bandit ? bandit->GetFormID() : 0, npc->GetFormID());
		RE::DebugNotification(std::format("BodySplit: {} '{}' + 산적 소환", kKind[static_cast<int>(a_kind)], npc->GetDisplayFullName()).c_str());
	}

	void StartFight(RE::FormID a_victim, RE::FormID a_bandit)
	{
		auto* v = RE::TESForm::LookupByID<RE::TESObjectREFR>(a_victim);
		auto* b = RE::TESForm::LookupByID<RE::TESObjectREFR>(a_bandit);
		if (!v || !b || v->IsDead() || !g_armed) {
			return;
		}
		// [fix 17:50] the spawned NPC's inventory (leveled items) is only filled after spawning: arm again now
		// (run 17:50 still had '포스원 육척봉' in the left hand after the spawn-time pass)
		static RE::FormID s_armedFor = 0;
		if (s_armedFor != a_victim) {
			s_armedFor = a_victim;
			logger::info("[Tester] fight start, armed again: victim {} | bandit {}", ArmMelee(v->As<RE::Actor>()), ArmBandit(b->As<RE::Actor>()));
		}
		RunConsole(std::format("startcombat {:08X}", a_victim), b);
		RunConsole(std::format("startcombat {:08X}", a_bandit), v);
	}

	void StartFight()
	{
		auto v = g_victim.get();
		auto b = g_bandit.get();
		if (v && b) {
			StartFight(v->GetFormID(), b->GetFormID());
		} else {
			RE::DebugNotification("BodySplit: 먼저 피격 테스트 대상을 소환하세요");
		}
	}

	void GoToTestHall()
	{
		RunConsole("coc qasmoke", RE::PlayerCharacter::GetSingleton());
	}

	// ---------------------------------------------------------------- [+] arena test (Unnamed Arena.esp, read only)
	// The arena cell of "Unnamed Arena" (JamesDogg, an empty navmeshed arena made for testing combat mods): flat round
	// floor (z 0, r ~3000) and a ring of stands (z ~964, r ~3270). The player stands in the stands and looks 45 degrees
	// down; the two NPCs start at both ends of the floor and meet right below the player.
	namespace
	{
		constexpr RE::FormID kArenaMarker = 0x81A;  // XMarkerHeading "aaaPresidentRoom" inside the arena cell
		constexpr const char* kArenaPlugin = "Unnamed Arena.esp";
		// Measured from the arena navmesh along this direction: floor (z ~10) to r ~2590, a ~700 high wall at r ~2810,
		// stands rising from z ~720 (front row) to ~980 (back) between r 2810 and 3400. The player stands in the FRONT row:
		// from the back row a 45 degree look ends on the steps / wall, not on the floor.
		const RE::NiPoint3 kStands{ 1384.0f, 2494.0f, 760.0f };  // front row, r 2850, navmesh z ~720
		constexpr float kMeetDist = 840.0f;   // eye ~840 above the floor -> 45 degrees down lands 840 units out
		constexpr float kSpread = 450.0f;     // NPC start points left / right of the meeting point (was 800: 1600 apart, they kept their distance)
		                                      // (1400 apart they never closed in - the bandit stayed near its start point)

		RE::TESObjectREFR* ArenaMarker()
		{
			auto* dh = RE::TESDataHandler::GetSingleton();
			return dh ? dh->LookupForm<RE::TESObjectREFR>(kArenaMarker, kArenaPlugin) : nullptr;
		}

		void Later(std::chrono::milliseconds a_delay, std::function<void()> a_fn)
		{
			std::thread([a_delay, a_fn]() {
				std::this_thread::sleep_for(a_delay);
				SKSE::GetTaskInterface()->AddTask(a_fn);
			}).detach();
		}

		bool InArena(RE::PlayerCharacter* a_player)
		{
			auto* m = ArenaMarker();
			return m && a_player && a_player->GetParentCell() && a_player->GetParentCell() == m->GetParentCell() && a_player->Is3DLoaded();
		}

		void ArenaStage(VictimKind a_kind, int a_try)
		{
			auto* player = RE::PlayerCharacter::GetSingleton();
			if (!InArena(player)) {
				if (a_try < 40) {
					Later(250ms, [a_kind, a_try]() { ArenaStage(a_kind, a_try + 1); });
				} else {
					RE::DebugNotification("BodySplit: 투기장 셀이 로드되지 않았습니다");
				}
				return;
			}
			ArenaToStands();
			// meeting point M: kMeetDist in front of the stands on the floor (45 degrees down from the eye).
			// The two NPCs start kSpread to the left / right of M (both ends of the floor) and run to each other.
			const RE::NiPoint3 flat{ kStands.x, kStands.y, 0.0f };
			const float r = flat.Length();
			const RE::NiPoint3 dir = flat * (-1.0f / r);  // toward the arena centre
			const RE::NiPoint3 perp{ dir.y, -dir.x, 0.0f };
			const RE::NiPoint3 m = flat + dir * kMeetDist;
			const RE::NiPoint3 victimPos = m + perp * kSpread + RE::NiPoint3(0.0f, 0.0f, 30.0f);
			const RE::NiPoint3 banditPos = m - perp * kSpread + RE::NiPoint3(0.0f, 0.0f, 30.0f);
			const float victimYaw = std::atan2(banditPos.x - victimPos.x, banditPos.y - victimPos.y);
			logger::info("[Arena] stands=({:.0f},{:.0f},{:.0f}) meet=({:.0f},{:.0f}) victim=({:.0f},{:.0f}) bandit=({:.0f},{:.0f})", kStands.x, kStands.y,
				kStands.z, m.x, m.y, victimPos.x, victimPos.y, banditPos.x, banditPos.y);
			g_realKill = false;
			SpawnHitTestNpcAt(a_kind, true, victimPos, victimYaw, banditPos);
			SpectateStart();  // [+] the stands view follows the fight
		}
	}

	bool ArenaAvailable() { return ArenaMarker() != nullptr; }

	// eye of the spectator camera: above the front edge of the stands (r ~2790), so the parapet never blocks the floor
	RE::NiPoint3 ArenaEye()
	{
		const RE::NiPoint3 flat{ kStands.x, kStands.y, 0.0f };
		const float r = flat.Length();
		const RE::NiPoint3 e = flat * ((r - 60.0f) / r);
		return { e.x, e.y, 850.0f };
	}

	RE::NiPoint3 ArenaMeet()
	{
		const RE::NiPoint3 flat{ kStands.x, kStands.y, 0.0f };
		return flat * ((flat.Length() - kMeetDist) / flat.Length());
	}

	void ArenaToStands()
	{
		auto* player = RE::PlayerCharacter::GetSingleton();
		if (!InArena(player)) {
			RE::DebugNotification("BodySplit: 먼저 투기장으로 이동하세요");
			return;
		}
		const RE::NiPoint3 flat{ kStands.x, kStands.y, 0.0f };
		const RE::NiPoint3 m = flat * ((flat.Length() - kMeetDist) / flat.Length());
		player->data.angle.z = std::atan2(m.x - kStands.x, m.y - kStands.y);  // facing the meeting point
		player->SetPosition(kStands, true);
		player->data.angle.x = 0.7854f;  // head 45 degrees down
		if (auto* cam = RE::PlayerCamera::GetSingleton()) {
			cam->ForceFirstPerson();
		}
		SpectateStart();
	}

	// [fix 16:25] player kill test: in the arena the player stands in the stands (z ~760) and the bandit, placed 400 in front,
	// lands on the floor below and can never reach the player (11/25 20:19). The player is moved down to the arena floor
	// (meeting point, facing the centre, third person) first; the bandit is placed a second later in front of him.
	void SpawnBanditForPlayerTest() { SpawnAttackerForPlayerTest(0); }

	// [12/03 v33s] game 20:45: pressed in the player's house the enemy would have been placed 900 u away through the walls. Like the
	// self-death test, the player is taken to the test arena first (when Unnamed Arena.esp is there); the usual flow follows.
	namespace
	{
		void AttackAfterArena(int a_kind, int a_try)
		{
			auto* player = RE::PlayerCharacter::GetSingleton();
			if (!player || player->IsDead()) {
				return;
			}
			if (InArena(player)) {
				SpawnAttackerForPlayerTest(a_kind);
			} else if (a_try < 40) {
				Later(250ms, [a_kind, a_try]() { AttackAfterArena(a_kind, a_try + 1); });
			} else {
				RE::DebugNotification("BodySplit: 투기장 셀이 로드되지 않았습니다");
			}
		}
	}

	void SpawnAttackerForPlayerTest(int a_kind)
	{
		auto* player = RE::PlayerCharacter::GetSingleton();
		if (!player) {
			return;
		}
		if (!InArena(player)) {
			if (auto* marker = ArenaMarker()) {
				ObserveStop();
				SpectateStop();
				logger::info("[Tester] player hit test ({}): player not in the arena -> moved to Unnamed Arena first", kAttackKind[std::clamp(a_kind, 0, 4)]);
				RE::DebugNotification("BodySplit: 피격 테스트 - 먼저 투기장으로 이동합니다");
				player->MoveTo(marker);
				Later(1500ms, [a_kind]() { AttackAfterArena(a_kind, 0); });
				return;
			}
			SpawnTestAttacker(a_kind);
			return;
		}
		ObserveStop();
		SpectateStop();
		const RE::NiPoint3 flat{ kStands.x, kStands.y, 0.0f };
		const RE::NiPoint3 dir = flat * (-1.0f / flat.Length());  // toward the arena centre
		RE::NiPoint3 floor = ArenaMeet();
		floor.z = 40.0f;
		player->data.angle.x = 0.0f;
		player->data.angle.z = std::atan2(dir.x, dir.y);
		player->SetPosition(floor, true);
		if (auto* cam = RE::PlayerCamera::GetSingleton()) {
			cam->ForceThirdPerson();
		}
		logger::info("[Tester] player test: player moved from the stands to the arena floor ({:.0f},{:.0f},{:.0f}), third person", floor.x, floor.y,
			floor.z);
		Later(1000ms, [a_kind]() { SpawnTestAttacker(a_kind); });
	}

	void ArenaTest(VictimKind a_kind)
	{
		auto* player = RE::PlayerCharacter::GetSingleton();
		auto* marker = ArenaMarker();
		if (!player || !marker) {
			RE::DebugNotification("BodySplit: Unnamed Arena.esp 가 없습니다 - QASmoke 테스트를 쓰세요");
			return;
		}
		if (!InArena(player)) {
			player->MoveTo(marker);  // cell load; the rest continues once the player is inside
			Later(1500ms, [a_kind]() { ArenaStage(a_kind, 0); });
		} else {
			ArenaStage(a_kind, 0);
		}
	}

	// ---------------------------------------------------------------- [+ v0.8] 5 vs 5 arena battle (real combat)
	// Ten generic melee NPCs (no casters, ghosts, essentials, no Guro gore outfits) in two teams on the arena floor. Nobody
	// is invulnerable and nobody is killed by the tester: they fight with normal damage, and a body is split only when
	// Dismembering Framework's own rules pick the torso (Events.cpp DecideDF). The player stands on the floor next to the
	// fight (third person) and is neutral to both teams: the two runtime team factions are enemies of each other only.
	namespace
	{
		struct Fighter
		{
			RE::ActorHandle h;
			int team{ 0 };
			std::string name;
			std::string weapon;
			RE::FormID weaponId{ 0 };
			bool dead{ false };
			bool female{ false };
		};
		std::vector<Fighter> g_fighters;
		std::atomic<bool> g_battleLive{ false };   // [+ v34f] a 10-fighter battle is being fought (read by the splitter's worker thread)
		std::atomic<int> g_battleId{ 0 };
		std::atomic<int> g_battleForceMode{ 0 };  // [+ 06:29 user] every fighter's death splits the torso (test data); [v45b] which cut (see UI.h)
		std::atomic<int> g_battleGender{ 0 };  // [11/28 18:14 user] 0 = 5 men + 5 women, 1 = men only, 2 = women only, [v49] 3 = leveled bandits
		// [v49 test build] the fighters' FormIDs for the hit hook (another thread may ask): a forced midline battle marks the blow at the hit
		std::mutex g_fighterLk;
		std::unordered_set<RE::FormID> g_fighterIds;
		void NoteFighters()
		{
			std::lock_guard lk(g_fighterLk);
			g_fighterIds.clear();
			for (auto& f : g_fighters) {
				if (auto a = f.h.get()) {
					g_fighterIds.insert(a->GetFormID());
				}
			}
		}
		// [v49 test build] bug reports 1 / 2 (friend 12/07, real bandits in the world): the ordinary battle places NPC records - most of them
		// come out as themselves. A bandit met in the world is a LEVELED actor (a leveled NPC list picks a record and the game makes a
		// temporary 'FF' NPC from it). These are the leveled lists whose every NPC (down to 3 nested lists) is in BanditFaction - placing one
		// makes exactly such a bandit.
		std::vector<RE::TESLevCharacter*> BanditLists(int& a_seen)
		{
			std::vector<RE::TESLevCharacter*> out;
			a_seen = 0;
			auto* dh = RE::TESDataHandler::GetSingleton();
			auto* bf = RE::TESForm::LookupByID<RE::TESFaction>(0x0001BCC0);   // Skyrim.esm BanditFaction
			if (!dh || !bf) {
				return out;
			}
			for (auto* lv : dh->GetFormArray<RE::TESLevCharacter>()) {
				if (!lv) {
					continue;
				}
				++a_seen;
				int npcs = 0, bandits = 0;
				std::function<void(RE::TESLevCharacter*, int)> walk = [&](RE::TESLevCharacter* a_l, int a_d) {
					if (!a_l || a_d > 3) {
						return;
					}
					for (auto* f : a_l->GetContainedForms()) {
						if (!f) {
							continue;
						}
						if (auto* n = f->As<RE::TESNPC>()) {
							++npcs;
							bandits += n->IsInFaction(bf) ? 1 : 0;
						} else if (auto* sub = f->As<RE::TESLevCharacter>()) {
							walk(sub, a_d + 1);
						}
					}
				};
				walk(lv, 0);
				if (npcs >= 2 && bandits == npcs) {
					out.push_back(lv);
				}
			}
			return out;
		}
		// [11/28 18:14 user] fighters 1 m (70 units) further apart: neighbours on the ring were 204 apart (r 330) -> 274 (r 443)
		constexpr float kRingR = 443.0f;
		// [v0.9 11/28] free-for-all (user: "10 people, everybody is everybody's enemy"): one runtime faction per fighter
		constexpr int kFighters = 10;
		RE::TESFaction* g_team[kFighters]{};

		// a runtime faction that exists only in memory (never written to a plugin). Its id is a free created-form id.
		RE::TESFaction* TeamFaction(int a_team)
		{
			if (g_team[a_team]) {
				return g_team[a_team];
			}
			auto* factory = RE::IFormFactory::GetConcreteFormFactoryByType<RE::TESFaction>();
			auto* f = factory ? factory->Create() : nullptr;
			if (!f) {
				logger::error("[Battle] faction factory missing");
				return nullptr;
			}
			for (RE::FormID id = 0xFFFE0100 + static_cast<RE::FormID>(a_team); id < 0xFFFEFFFF; id += kFighters) {
				if (!RE::TESForm::LookupByID(id)) {
					f->SetFormID(id, false);
					break;
				}
			}
			f->fullName = std::format("BSF Fighter {}", a_team + 1);
			g_team[a_team] = f;
			logger::info("[Battle] runtime faction '{}' {:08X} created", f->GetFullName(), f->GetFormID());
			return f;
		}

		bool SetupTeams()
		{
			for (int i = 0; i < kFighters; ++i) {
				if (!TeamFaction(i)) {
					return false;
				}
			}
			for (int i = 0; i < kFighters; ++i) {
				for (int j = i + 1; j < kFighters; ++j) {
					g_team[i]->SetEnemy(g_team[j], false, false);  // engine SetFactionFightReaction both ways + reaction cache cleared
				}
			}
			logger::info("[Battle] {} fighter factions {:08X}..{:08X}: all enemies of each other (the player is in none: neutral)", kFighters,
				g_team[0]->GetFormID(), g_team[kFighters - 1]->GetFormID());
			return true;
		}

		// exactly this melee weapon in the right hand: other weapons, shields, bows and staves go
		std::string ArmWith(RE::Actor* a_actor, RE::TESObjectWEAP* a_want)
		{
			if (!a_actor || !a_want) {
				return ArmMelee(a_actor);
			}
			auto* mgr = RE::ActorEquipManager::GetSingleton();
			bool has = false;
			int removed = 0;
			for (auto& [obj, data] : a_actor->GetInventory()) {
				if (!obj || data.first <= 0) {
					continue;
				}
				auto* w = obj->As<RE::TESObjectWEAP>();
				auto* ar = obj->As<RE::TESObjectARMO>();
				if (w == a_want) {
					has = true;
					continue;
				}
				if ((w && !w->IsHandToHandMelee()) || (ar && ar->IsShield())) {
					mgr->UnequipObject(a_actor, obj, nullptr, 1, nullptr, false, true, false, true);
					a_actor->RemoveItem(obj, data.first, RE::ITEM_REMOVE_REASON::kRemove, nullptr, nullptr);
					++removed;
				}
			}
			if (!has) {
				a_actor->AddObjectToContainer(a_want, nullptr, 1, nullptr);
			}
			mgr->EquipObject(a_actor, a_want, nullptr, 1, nullptr, false, true, false, true);
			return std::format("{} ({} removed)", a_want->GetName(), removed);
		}

		void MakeFighter(RE::Actor* a_actor, int a_team)
		{
			std::vector<RE::TESFaction*> old;
			a_actor->VisitFactions([&](RE::TESFaction* a_f, std::int8_t a_rank) {
				if (a_f && a_rank >= 0) {
					old.push_back(a_f);
				}
				return false;
			});
			for (auto* f : old) {
				a_actor->RemoveFromFaction(f);  // bandit / town / guard factions: no old friendships or hatreds (with the player either)
			}
			if (auto* f = TeamFaction(a_team)) {
				a_actor->AddToFaction(f, 0);
			}
			a_actor->GetActorRuntimeData().boolFlags.reset(RE::Actor::BOOL_FLAGS::kEssential, RE::Actor::BOOL_FLAGS::kProtected);
			auto* av = a_actor->AsActorValueOwner();
			av->SetActorValue(RE::ActorValue::kAggression, 1.0f);  // attacks ENEMIES on sight (every other fighter is one, never the player)
			av->SetActorValue(RE::ActorValue::kConfidence, 4.0f);  // foolhardy: nobody runs away
			av->SetActorValue(RE::ActorValue::kAssistance, 0.0f);  // free-for-all: nobody helps anybody
			logger::info("[Battle] {:08X} '{}' -> fighter #{} (left {} factions)", a_actor->GetFormID(), a_actor->GetDisplayFullName(), a_team + 1,
				old.size());
		}

		RE::Actor* NearestEnemy(RE::Actor* a_of, int a_team)
		{
			RE::Actor* best = nullptr;
			float bd = 1e9f;
			for (auto& f : g_fighters) {
				auto a = f.h.get();
				if (f.team == a_team || !a || a->IsDead()) {
					continue;
				}
				const float d = a->GetPosition().GetDistance(a_of->GetPosition());
				if (d < bd) {
					bd = d;
					best = a.get();
				}
			}
			return best;
		}

		void BattleTick(int a_id, int a_n)
		{
			if (a_id != g_battleId.load()) {
				return;  // a newer battle (or clear) took over
			}
			auto* player = RE::PlayerCharacter::GetSingleton();
			int aliveN = 0;
			std::string line;
			for (auto& f : g_fighters) {
				auto a = f.h.get();
				if (!a) {
					continue;
				}
				if (a->IsDead()) {
					if (!f.dead) {
						f.dead = true;
						logger::info("[Battle] #{} {:08X} '{}' (fighter #{}, {}) died - split={}", a_id, a->GetFormID(), f.name, f.team + 1, f.weapon,
							Splitter::Get().IsSplitVictim(a->GetFormID()));
					}
					continue;
				}
				++aliveN;
				auto t = a->GetActorRuntimeData().currentCombatTarget.get();
				const bool tgtPlayer = t && t->IsPlayerRef();
				line += std::format(" #{}{:X}:{}{}{:.0f}", f.team + 1, a->GetFormID() & 0xFFFF, a->IsInCombat() ? "C" : "-",
					tgtPlayer ? "!PLAYER!" : "", a->AsActorValueOwner()->GetActorValue(RE::ActorValue::kHealth));
				if (tgtPlayer || (player && a->IsHostileToActor(player))) {
					// must never happen (the player is neutral). StopCombat alone did not hold (battle 6: the guard turned back
					// every 2 s and killed the player) -> the fighter leaves the battle at once
					logger::warn("[Battle] #{} {:08X} '{}' turned on the PLAYER (combat target {}, hostile {}) - removed from the battle", a_id,
						a->GetFormID(), f.name, tgtPlayer, a->IsHostileToActor(player));
					a->StopCombat();
					DisableDeleteLater(a.get());
					f.h = {};
					continue;
				}
				// idle fighter (its enemy died, or the fight never started): the nearest living enemy
				const bool tgtOk = t && !t->IsDead() && !tgtPlayer;
				if (!a->IsInCombat() || !tgtOk) {
					if (auto* e = NearestEnemy(a.get(), f.team)) {
						RunConsole(std::format("startcombat {:08X}", e->GetFormID()), a.get());
					}
				}
			}
			if (a_n % 3 == 0) {
				logger::info("[Battle] #{} t={}s alive {} |{}", a_id, a_n * 2, aliveN, line);
			}
			if (aliveN <= 1) {
				// [v0.9 11/28] the last one standing leaves the arena (user: the player hit the survivor while cutting corpses and was
				// killed by it) - the floor is left to the player and the corpses
				std::string winner = "없음";
				for (auto& f : g_fighters) {
					auto a = f.h.get();
					if (a && !a->IsDead()) {
						winner = f.name;
						logger::info("[Battle] #{} winner {:08X} '{}' removed from the arena (the player may now cut the corpses safely)", a_id,
							a->GetFormID(), f.name);
						a->StopCombat();
						DisableDeleteLater(a.get());
						f.h = {};
					}
				}
				logger::info("[Battle] #{} over after {}s: winner {}", a_id, a_n * 2, winner);
				g_battleLive = false;
				RE::DebugNotification(std::format("BodySplit: 개인전 종료 - 승자 {} (퇴장). 이제 시체를 마음껏 베어도 됩니다", winner).c_str());
				return;
			}
			if (a_n < 150) {  // 5 minutes
				Later(2000ms, [a_id, a_n]() { BattleTick(a_id, a_n + 1); });
			}
		}

		// [+] leftovers of an earlier battle that came back with a save (the fighter list is empty after a load): every
		// spawned (FF) actor inside the arena cell - never the player, followers / teammates or a split's lower-half copy
		// [v49b] game 21:27: '158 of 1080 leveled NPC lists' found, '0 fighters' placed - PlaceObjectAtMe (TESDataHandler::
		// CreateReferenceAtLocation) gives no actor for a leveled NPC list. The console's placeatme does what the game does for a leveled
		// actor (rolls the list, makes the temporary 'FF' NPC). Run on the player; the new actor is the one reference of the cell that was
		// not there before (the cell holds it at once).
		RE::Actor* PlaceLeveled(RE::PlayerCharacter* a_player, RE::TESBoundObject* a_list)
		{
			auto* cell = a_player ? a_player->GetParentCell() : nullptr;
			if (!cell || !a_list) {
				return nullptr;
			}
			std::unordered_set<RE::FormID> before;
			cell->ForEachReference([&](RE::TESObjectREFR* a_ref) {
				if (a_ref && a_ref->As<RE::Actor>()) {
					before.insert(a_ref->GetFormID());
				}
				return RE::BSContainer::ForEachResult::kContinue;
			});
			RunConsole(std::format("placeatme {:08X} 1", a_list->GetFormID()), a_player);
			RE::Actor* found = nullptr;
			cell->ForEachReference([&](RE::TESObjectREFR* a_ref) {
				auto* a = a_ref ? a_ref->As<RE::Actor>() : nullptr;
				if (a && !a->IsPlayerRef() && !before.contains(a->GetFormID())) {
					found = a;
					return RE::BSContainer::ForEachResult::kStop;
				}
				return RE::BSContainer::ForEachResult::kContinue;
			});
			if (!found) {
				logger::warn("[Battle] placeatme {:08X} made no new actor in the player's cell", a_list->GetFormID());
			}
			return found;
		}

		int ClearArenaLeftovers()
		{
			int left = 0;
			auto* player = RE::PlayerCharacter::GetSingleton();
			auto* marker = ArenaMarker();
			auto* cell = marker ? marker->GetParentCell() : nullptr;
			if (!player || !cell || player->GetParentCell() != cell) {
				return 0;
			}
			std::vector<RE::Actor*> gone;
			cell->ForEachReference([&](RE::TESObjectREFR* a_ref) {
				auto* a = a_ref ? a_ref->As<RE::Actor>() : nullptr;
				if (a && !a->IsPlayerRef() && (a->GetFormID() >> 24) == 0xFF && !a->IsPlayerTeammate() && !a->IsDisabled() &&
					!Splitter::Get().IsCopy(a->GetFormID()) && !IsBattleFighter(a)) {
					gone.push_back(a);
				}
				return RE::BSContainer::ForEachResult::kContinue;
			});
			for (auto* a : gone) {
				Splitter::Get().RemoveSplitOf(a);
				DisableDeleteLater(a);
				++left;
			}
			return left;
		}

		void BattleSpawn(int a_id)
		{
			auto* player = RE::PlayerCharacter::GetSingleton();
			if (!player || a_id != g_battleId.load()) {
				return;
			}
			ObserveStop();
			SpectateStop();
			ClearBandit();
			if (auto old = g_victim.get()) {
				Splitter::Get().RemoveSplitOf(old.get());
				DisableDeleteLater(old.get());
			}
			g_victim = {};
			if (const int left = ClearArenaLeftovers(); left > 0) {
				logger::info("[Battle] #{} removed {} leftover actors from the arena", a_id, left);
			}
			if (!SetupTeams()) {
				RE::DebugNotification("BodySplit: 팀 팩션을 만들지 못했습니다 (로그 확인)");
				return;
			}
			// layout: the two lines face each other across the meeting point, 700 apart; the player stands on the floor
			// 450 units from the middle (toward the arena centre), looking at it in third person.
			const RE::NiPoint3 flat{ kStands.x, kStands.y, 0.0f };
			const RE::NiPoint3 dir = flat * (-1.0f / flat.Length());  // toward the arena centre
			const RE::NiPoint3 perp{ dir.y, -dir.x, 0.0f };
			const RE::NiPoint3 m = ArenaMeet();
			RE::NiPoint3 pp = m + dir * (kRingR + 290.0f);  // outside the ring of fighters
			pp.z = 40.0f;
			player->data.angle.x = 0.0f;
			player->data.angle.z = std::atan2(-dir.x, -dir.y);  // facing the fight
			player->SetPosition(pp, true);
			if (auto* cam = RE::PlayerCamera::GetSingleton()) {
				cam->ForceThirdPerson();
			}

			static std::mt19937 rng{ std::random_device{}() };
			// 5 men + 5 women, or one sex only (sex is only known on the placed actor: templates)
			const int gender = g_battleGender.load();
			std::vector<RE::TESBoundObject*> pool;
			if (gender == 3) {
				int seen = 0;
				const auto lists = BanditLists(seen);
				logger::info("[Battle] #{} leveled bandits: {} of {} leveled NPC lists hold only BanditFaction NPCs", a_id, lists.size(), seen);
				if (lists.empty()) {
					RE::DebugNotification("BodySplit: 산적 레벨드 목록을 찾지 못했습니다 (로그 확인)");
					return;
				}
				for (int k = 0; k < 300; ++k) {
					pool.push_back(lists[rng() % lists.size()]);   // the same list many times: every placement is a new roll
				}
			} else {
				for (auto* n : VictimCandidates()) {
					pool.push_back(n);
				}
				std::shuffle(pool.begin(), pool.end(), rng);
			}
			int need[2] = { gender == 2 ? 0 : (gender == 1 || gender == 3 ? kFighters : 5), gender == 1 ? 0 : (gender == 2 || gender == 3 ? kFighters : 5) };  // [female]
			int placedN = 0;
			int rejected = 0;
			int weaponIdx = static_cast<int>(rng() % kBanditWeaponCount);
			for (auto* base : pool) {
				if (placedN >= kFighters || rejected > (gender == 0 ? 120 : 240)) {
					break;
				}
				RE::NiPointer<RE::TESObjectREFR> ref;
				RE::Actor* a = nullptr;
				if (gender == 3) {
					a = PlaceLeveled(player, base);   // [v49b] a real leveled actor (see PlaceLeveled)
					SceneUtil::KeepCreated(a, "tester spawn (leveled)");   // [v49h36]
				} else {
					ref = player->PlaceObjectAtMe(base, false);
					SceneUtil::KeepCreated(ref.get(), "tester spawn");   // [v49h36] see SceneUtil "Created actors"
					a = ref ? ref->As<RE::Actor>() : nullptr;
				}
				if (!a) {
					++rejected;
					continue;
				}
				auto* resolved = a->GetActorBase();
				const int female = resolved && resolved->IsFemale() ? 1 : 0;
				const int team = need[female] > 0 ? placedN : -1;
				const bool ghost = a->IsGhost() || a->HasKeywordString("ActorTypeGhost");
				const std::string guro = GuroMark(a);
				// [fix 11/28 battle 6] a guard keeps his crime faction (not a normal faction - removing factions does not touch it):
				// with a bounty on the player he turned on the player in the middle of the fight and killed him. No guards.
				const bool guard = a->IsGuard();
				if (guard) {
					logger::info("[Battle] skipped {:08X} '{}': guard (crime faction - may arrest / attack the player)", a->GetFormID(),
						a->GetDisplayFullName());
				}
				if (team < 0 || ghost || guard || CastsSpells(resolved) || a->IsEssential() || !guro.empty()) {
					if (!guro.empty()) {
						logger::info("[Battle] skipped {:08X} '{}': Guro gore outfit ({})", a->GetFormID(), a->GetDisplayFullName(), guro);
					}
					++rejected;
					DisableDeleteLater(a);
					continue;
				}
				if (gender == 3) {
					--need[0];
					--need[1];   // any sex: one place less for both
				} else {
					--need[female];
				}
				++placedN;
				// a ring of 10 around the meeting point, everybody facing the middle
				const float ang = 6.2831853f * static_cast<float>(team) / static_cast<float>(kFighters);
				const RE::NiPoint3 off = perp * (std::cos(ang) * kRingR) + dir * (std::sin(ang) * kRingR);
				RE::NiPoint3 pos = m + off;
				pos.z = 30.0f;
				a->data.angle.z = std::atan2(-off.x, -off.y);
				a->SetPosition(pos, true);
				MakeFighter(a, team);
				auto* w = RE::TESForm::LookupByID<RE::TESObjectWEAP>(kBanditWeapons[weaponIdx % kBanditWeaponCount].id);
				++weaponIdx;
				Fighter f;
				f.h = a->GetHandle();
				f.team = team;
				f.name = a->GetDisplayFullName();
				// [fix 09:32 crash] NO inventory change in the spawn frame: the new actor's leveled inventory is still being
				// built while the AI job threads already read it (crash SkyrimSE+01133D8 on the bow just removed from
				// FF0026BF, 0.24 s after the spawn). Armed 2 s later instead.
				f.weapon = w ? w->GetName() : "-";
				f.weaponId = w ? w->GetFormID() : 0;
				f.female = female != 0;
				g_fighters.push_back(f);
				logger::info("[Battle] #{} fighter #{}: {:08X} '{}' (placed {:08X}{}, actor base {:08X}, {}) weapon {}", a_id, team + 1, a->GetFormID(), f.name,
					base->GetFormID(), gender == 3 ? " = leveled list" : "", resolved ? resolved->GetFormID() : 0u, female ? "F" : "M", f.weapon);
			}
			NoteFighters();
			g_battleLive = placedN > 1;
			logger::info("[Battle] #{} spawned {} fighters (free-for-all, {} candidates rejected); player on the floor at ({:.0f},{:.0f}) neutral", a_id,
				placedN, rejected, pp.x, pp.y);
			RE::DebugNotification(std::format("BodySplit: {}인 개인전 준비 - 2초 뒤 시작", placedN).c_str());
			// [16:45 user] random OBody bodies moved to the separate add-on BodySplitFramework_OBodyRandom: announce each woman
			for (auto& f : g_fighters) {
				if (auto a = f.h.get(); a && f.female) {
					Messages::TesterActor msg{ a->GetFormID(), static_cast<std::uint32_t>(a_id) };
					Messages::Dispatch(Messages::kTesterWomanSpawned, &msg, sizeof(msg));
				}
			}
			// leveled inventories fill a moment after spawning: arm again, a second Guro check on the loaded 3D, then fight
			Later(2000ms, [a_id]() {
				if (a_id != g_battleId.load()) {
					return;
				}
				for (auto& f : g_fighters) {
					auto a = f.h.get();
					if (!a) {
						continue;
					}
					const std::string guro = GuroMark(a.get());
					if (!guro.empty()) {
						logger::info("[Battle] removed {:08X} '{}' after 3D load: Guro gore ({})", a->GetFormID(), f.name, guro);
						DisableDeleteLater(a.get());
						f.h = {};
						continue;
					}
					// [fix 11/28] anybody hostile to the player (crime faction, bounty, old grudge) does not fight next to him
					if (auto* pl = RE::PlayerCharacter::GetSingleton(); pl && a->IsHostileToActor(pl)) {
						logger::warn("[Battle] removed {:08X} '{}' before the fight: hostile to the player", a->GetFormID(), f.name);
						DisableDeleteLater(a.get());
						f.h = {};
						continue;
					}
					f.weapon = ArmWith(a.get(), RE::TESForm::LookupByID<RE::TESObjectWEAP>(f.weaponId));
				}
				std::erase_if(g_fighters, [](const Fighter& f) { return !f.h; });
				NoteFighters();
				for (auto& f : g_fighters) {
					logger::info("[Battle] #{} armed {}: {}", a_id, f.name, f.weapon);
				}
				// the fight starts a second after arming (equip finished)
				Later(1000ms, [a_id]() {
					if (a_id != g_battleId.load()) {
						return;
					}
					for (auto& f : g_fighters) {
						auto a = f.h.get();
						if (auto* e = a ? NearestEnemy(a.get(), f.team) : nullptr) {
							RunConsole(std::format("startcombat {:08X}", e->GetFormID()), a.get());
						}
					}
					RE::DebugNotification("BodySplit: 개인전 시작 - 전원이 서로 적");
					if (DirectorAuto()) {
						DirectorStart(false);   // [+ v34e] the camera films the fight and then every split
					}
					Later(2000ms, [a_id]() { BattleTick(a_id, 1); });
				});
			});
		}
	}

	// [v49b] user 21:35: in a battle of real (hostile) bandits the player may be attacked - a daedric set + daedric greatsword (Skyrim.esm,
	// UESP ids) worn at once, health filled
	void GearUpPlayer()
	{
		auto* pl = RE::PlayerCharacter::GetSingleton();
		auto* mgr = RE::ActorEquipManager::GetSingleton();
		if (!pl || !mgr) {
			return;
		}
		static constexpr RE::FormID kGear[] = { 0x0001396B, 0x0001396A, 0x0001396C, 0x0001396D, 0x000139B7 };   // armor, boots, gauntlets, helmet, greatsword
		std::string got;
		for (const auto id : kGear) {
			auto* obj = RE::TESForm::LookupByID<RE::TESBoundObject>(id);
			if (!obj) {
				got += std::format(" {:08X} missing", id);
				continue;
			}
			bool have = false;
			for (auto& [o, data] : pl->GetInventory()) {
				if (o == obj && data.first > 0) {
					have = true;
					break;
				}
			}
			if (!have) {
				pl->AddObjectToContainer(obj, nullptr, 1, nullptr);
			}
			mgr->EquipObject(pl, obj, nullptr, 1, nullptr, false, true, false, true);
			got += std::format(" '{}'", obj->GetName());
		}
		pl->AsActorValueOwner()->RestoreActorValue(RE::ACTOR_VALUE_MODIFIER::kDamage, RE::ActorValue::kHealth, 100000.0f);
		logger::info("[Tester] player gear for the bandit battle:{} | health filled", got);
		RE::DebugNotification("BodySplit: 데이드릭 갑옷 + 데이드릭 대검 장착, 체력 회복");
	}

	// [v49 test build] bug 3: the tester's band look on every loaded actor (victims and lower-half copies alike)
	void ApplyFringeLookAll()
	{
		auto* lists = RE::ProcessLists::GetSingleton();
		if (!lists) {
			return;
		}
		auto& cfg = Settings::Get();
		int actors = 0, bands = 0;
		auto scan = [&](RE::BSTArray<RE::ActorHandle>& a_list) {
			for (auto& h : a_list) {
				auto a = h.get();
				auto* root = a ? a->Get3D() : nullptr;
				if (!root) {
					continue;
				}
				const int n = Geo::ApplyFringeLook(root, cfg.fringeLookMode, cfg.fringeHidden);
				if (n > 0) {
					++actors;
					bands += n;
				}
			}
		};
		scan(lists->highActorHandles);
		scan(lists->middleHighActorHandles);
		scan(lists->middleLowActorHandles);
		scan(lists->lowActorHandles);
		logger::info("[Fringe] tester look: mode {} (specular {}), {} - {} band(s) on {} actor(s) changed", cfg.fringeLookMode,
			cfg.fringeLookMode == 1 ? std::format("x{:.2f}", cfg.fringeSpecWeak) : (cfg.fringeLookMode == 2 ? std::string("0") : std::string("as the template")),
			cfg.fringeHidden ? "HIDDEN" : "drawn", bands, actors);
		RE::DebugNotification(std::format("BodySplit: 단면 핏줄기 띠 {}개 변경", bands).c_str());
	}

	void BattleClear()
	{
		++g_battleId;
		int n = 0;
		for (auto& f : g_fighters) {
			if (auto a = f.h.get()) {
				Splitter::Get().RemoveSplitOf(a.get());
				DisableDeleteLater(a.get());
				++n;
			}
		}
		g_fighters.clear();
		NoteFighters();
		g_battleLive = false;
		const int left = ClearArenaLeftovers();
		logger::info("[Battle] cleared {} fighters, {} arena leftovers", n, left);
	}

	void Battle5v5()
	{
		auto* player = RE::PlayerCharacter::GetSingleton();
		auto* marker = ArenaMarker();
		if (!player || !marker) {
			RE::DebugNotification("BodySplit: Unnamed Arena.esp 가 없습니다");
			return;
		}
		BattleClear();
		const int id = g_battleId.load();
		if (!InArena(player)) {
			player->MoveTo(marker);
			auto wait = std::make_shared<std::function<void(int)>>();
			*wait = [id, wait](int a_try) {
				if (InArena(RE::PlayerCharacter::GetSingleton())) {
					BattleSpawn(id);
				} else if (a_try < 40) {
					Later(250ms, [wait, a_try]() { (*wait)(a_try + 1); });
				}
			};
			Later(1500ms, [wait]() { (*wait)(0); });
		} else {
			BattleSpawn(id);
		}
	}

	bool IsBattleFighter(RE::TESObjectREFR* a_ref)
	{
		for (auto& f : g_fighters) {
			if (auto a = f.h.get(); a && a.get() == a_ref) {
				return true;
			}
		}
		return false;
	}

	int BattleGender() { return g_battleGender.load(); }
	bool BattleForceSplit() { return g_battleForceMode.load() != 0; }
	void SetBattleForceSplit(bool a_on) { SetBattleForceMode(a_on ? 1 : 0); }
	int BattleForceMode() { return g_battleForceMode.load(); }
	void SetBattleForceMode(int a_mode)
	{
		g_battleForceMode = ((a_mode % 7) + 7) % 7;
		logger::info("[Battle] forced cut on every death -> {} ({})", g_battleForceMode.load(), BattleForceLabel());
	}
	const char* BattleForceLabel()
	{
		static constexpr const char* kL[7] = { "끔", "강제 분할 (타격이 결정)", "강제 가로 분할", "강제 세로 분할", "강제 세로 자상", "강제 가로 자상", "[+] 무작위 (가로·세로·자상 2종)" };
		return kL[std::clamp(g_battleForceMode.load(), 0, 6)];
	}

	// [+ 06:29 user] 10-fighter battle with the option on: the fighter's death always splits the torso (no DF chance roll)
	void OnBattleFighterDied(RE::Actor* a_victim, RE::Actor* a_killer)
	{
		std::string swing;
		if (auto* proc = a_killer ? a_killer->GetActorRuntimeData().currentProcess : nullptr; proc && proc->high && proc->high->attackData) {
			swing = proc->high->attackData->event.c_str();
			std::transform(swing.begin(), swing.end(), swing.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
		}
		auto* base = a_victim->GetActorBase();
		logger::info("[Battle] {:08X} '{}' ({}) killed by {:08X} (swing '{}') -> forced torso split", a_victim->GetFormID(), a_victim->GetDisplayFullName(),
			base && base->IsFemale() ? "female" : "male", a_killer ? a_killer->GetFormID() : 0, swing);
		// [v45b] the forced kind: 2 horizontal, 3 midline, 4 / 5 deep stab down / across, 6 one of them at random
		int mode = BattleForceMode();
		if (mode == 6) {
			static std::mt19937 rng{ std::random_device{}() };
			mode = std::uniform_int_distribution<int>(2, 5)(rng);
			logger::info("[Battle] random forced cut for {:08X}: {}", a_victim->GetFormID(), mode);
		}
		if (mode == 4 || mode == 5) {
			if (!Splitter::Get().QueueStab(a_victim, "battle forced stab", true, mode == 5 ? 2 : 1)) {
				logger::info("[Battle] forced stab of {:08X} refused (see the lines above)", a_victim->GetFormID());
			}
			return;
		}
		if (mode == 2 || mode == 3) {
			Splitter::Get().ForcePlane(a_victim->GetFormID(), mode == 3 ? 2 : 1);
		}
		if (!Splitter::Get().TryQueue(a_victim, "battle forced split", true, swing, false)) {
			Splitter::Get().ForcePlane(a_victim->GetFormID(), 0);
			logger::info("[Battle] forced split of {:08X} refused (see the lines above)", a_victim->GetFormID());
		}
	}
	// [v49h49r] user 17:55: "when an enemy hits me, split only the way I chose (e.g. always down the midline, whatever the blow)" - the
	// killing blow only (user's answer: a fight goes on as usual until the blow that kills), the killer stays the killer (PDA goes on)
	bool ForceDeathApplies(RE::Actor* a_victim)
	{
		const auto& c = Settings::Get();
		if (!a_victim || c.testForceDeathCut <= 0 || Splitter::Get().IsCopy(a_victim->GetFormID())) return false;
		const int who = std::clamp(c.testForceDeathWho, 0, 2);
		return a_victim->IsPlayerRef() ? who != 1 : who != 0;
	}
	bool ForceDeathMidline(RE::Actor* a_victim)
	{
		return Settings::Get().testForceDeathCut == 3 && ForceDeathApplies(a_victim) && !a_victim->IsDead();
	}
	const char* ForceDeathCutLabel(int a_mode)
	{
		static const char* kL[] = { "끔 (평소 판정)", "분할 (단면은 타격대로)", "가로 분할 (상·하체)", "세로 분할 (좌·우)", "세로 자상", "가로 자상", "무작위 (가로·세로·자상)" };
		return kL[std::clamp(a_mode, 0, 6)];
	}
	void OnForcedDeath(RE::Actor* a_victim, RE::Actor* a_killer)
	{
		std::string swing;
		if (auto* proc = a_killer ? a_killer->GetActorRuntimeData().currentProcess : nullptr; proc && proc->high && proc->high->attackData) {
			swing = ToLower(proc->high->attackData->event.c_str());
		}
		int mode = std::clamp(Settings::Get().testForceDeathCut, 0, 6);
		if (mode == 6) {
			static std::mt19937 rng{ std::random_device{}() };
			mode = std::uniform_int_distribution<int>(2, 5)(rng);
		}
		const bool pl = a_victim->IsPlayerRef();
		logger::info("[ForceDeath] {:08X} '{}' killed by {:08X} '{}' (swing '{}') -> forced: {}", a_victim->GetFormID(), a_victim->GetDisplayFullName(),
			a_killer ? a_killer->GetFormID() : 0, a_killer ? a_killer->GetDisplayFullName() : "", swing, ForceDeathCutLabel(mode));
		Splitter::Get().HintAggressor(a_killer);   // the blow's direction for the cut impulse / the lay-down
		if (mode == 4 || mode == 5) {
			if (!Splitter::Get().QueueStab(a_victim, "forced death stab", true, mode == 5 ? 2 : 1, pl)) {
				Splitter::Get().HintAggressor(nullptr);
				logger::info("[ForceDeath] forced stab of {:08X} refused (see the lines above)", a_victim->GetFormID());
				if (pl) RE::DebugNotification("BodySplit: 자상 불가 (로그 확인)");
			}
			return;
		}
		if (mode == 2 || mode == 3) {
			Splitter::Get().ForcePlane(a_victim->GetFormID(), mode == 3 ? 2 : 1);
		}
		if (!Splitter::Get().TryQueue(a_victim, "forced death split", true, swing, pl)) {
			Splitter::Get().ForcePlane(a_victim->GetFormID(), 0);
			Splitter::Get().HintAggressor(nullptr);
			logger::info("[ForceDeath] forced split of {:08X} refused (see the lines above)", a_victim->GetFormID());
			if (pl) RE::DebugNotification("BodySplit: 분할 불가 (로그 확인)");
		}
	}

	void SetBattleGender(int a_g) { g_battleGender = std::clamp(a_g, 0, 3); }
	// [v49 test build] forced midline battle: the blow on a fighter is marked as a midline cut in the hit hook, BEFORE Dismembering
	// Framework / Next-Gen see it - the same order as a real vertical blade path (Events.cpp ProcessHit), not after the death
	bool MarkMidlineAtHit(RE::FormID a_victim)
	{
		if (!g_battleLive.load() || g_battleForceMode.load() != 3) {
			return false;
		}
		std::lock_guard lk(g_fighterLk);
		return g_fighterIds.contains(a_victim);
	}

	std::string BattleStatus()
	{
		if (g_fighters.empty()) {
			return "없음";
		}
		int alive = 0, split = 0;
		for (auto& f : g_fighters) {
			auto a = f.h.get();
			if (!a) {
				continue;
			}
			if (a->IsDead()) {
				split += Splitter::Get().IsSplitVictim(a->GetFormID()) ? 1 : 0;
			} else {
				++alive;
			}
		}
		return std::format("{}명 생존, 몸통 분할 {}회", alive, split);
	}

	bool IsTestVictim(RE::TESObjectREFR* a_ref)
	{
		auto v = g_victim.get();
		return a_ref && v && v.get() == a_ref;
	}

	bool IsTestPair(RE::TESObjectREFR* a_attacker, RE::TESObjectREFR* a_target)
	{
		auto v = g_victim.get();
		auto b = g_bandit.get();
		if (!g_armed || !v || !b || !a_attacker || !a_target) {
			return false;
		}
		return a_attacker == b.get() && a_target == v.get();  // only the bandit's hit counts (it cannot be killed by the victim: 5000 HP)
	}

	void OnNpcHitByTester(RE::Actor* a_attacker, RE::Actor* a_victim, const std::string& a_swing)
	{
		if (!a_victim || !g_armed) {
			return;
		}
		if (g_realKill) {
			if (!a_victim->IsDead()) {
				if (g_realKillLogs++ < 6) {
					logger::info("[Tester] real-kill test: the bandit's hit (swing='{}') did not kill {:08X} - health {:.1f}, waiting for the next hit", a_swing,
						a_victim->GetFormID(), a_victim->AsActorValueOwner()->GetActorValue(RE::ActorValue::kHealth));
				}
				return;
			}
			if (!g_armed.exchange(false)) {
				return;
			}
			const bool already = Splitter::Get().IsSplitVictim(a_victim->GetFormID());
			logger::info("[Tester] real-kill test: NPC {:08X} killed by the bandit's own blow (swing='{}', ragdoll {}, kill move {}) -> body split of a real kill{}",
				a_victim->GetFormID(), a_swing, a_victim->IsInRagdollState(), a_victim->IsInKillMove(), already ? " (already queued by the normal rules)" : "");
			if (!already) {
				Splitter::Get().HintAggressor(a_attacker);
				if (!Splitter::Get().TryQueue(a_victim, "bandit npc real kill", true, a_swing, false)) {
					RE::DebugNotification("BodySplit: NPC 분할 불가 (로그 확인)");
				}
			}
		} else {
			if (a_victim->IsDead() || !g_armed.exchange(false)) {
				return;
			}
			logger::info("[Tester] NPC {:08X} hit by the test bandit (swing='{}') -> lethal hit + body split", a_victim->GetFormID(), a_swing);
			Splitter::Get().HintAggressor(a_attacker);
			Splitter::Get().HintForcedKill();   // [v33y] like the player test: the forced kill carries no blow, the death push gives it
			if (!Splitter::Get().TryQueue(a_victim, "bandit npc test", true, a_swing, false)) {
				RE::DebugNotification("BodySplit: NPC 분할 불가 (로그 확인)");
			}
			// test NPC only: a protected base (Lydia) can only be killed by the player otherwise
			a_victim->GetActorRuntimeData().boolFlags.reset(RE::Actor::BOOL_FLAGS::kEssential, RE::Actor::BOOL_FLAGS::kProtected);
			a_victim->KillImpl(a_attacker, 100000.0f, true, true);  // the game's own death from this hit: its ragdoll carries the hit
		}
		// [+] the attacker leaves the stage 2.5 s later, so the halves can be watched without it standing over them
		const auto bId = a_attacker ? a_attacker->GetFormID() : 0;
		std::thread([bId]() {
			std::this_thread::sleep_for(2500ms);
			SKSE::GetTaskInterface()->AddTask([bId]() {
				auto b = g_bandit.get();
				if (b && b->GetFormID() == bId) {
					ClearBandit();
					logger::info("[Tester] test bandit {:08X} removed after the kill", bId);
				}
			});
		}).detach();
	}

	std::string VictimStatus()
	{
		auto v = g_victim.get();
		if (!v) {
			return "없음";
		}
		return std::format("{} [{:08X}] {}", v->GetDisplayFullName(), v->GetFormID(), v->IsDead() ? "사망" : "생존");
	}

	// [+ v0.7] tester: which melee weapon the next bandit gets
	std::string BanditWeaponLabel()
	{
		const int mode = g_weaponMode.load();
		if (mode > 0 && mode <= kBanditWeaponCount) {
			return std::string("고정: ") + kBanditWeapons[mode - 1].label;
		}
		return std::string("순환 (다음: ") + kBanditWeapons[g_weaponNext % kBanditWeaponCount].label + ")";
	}
	void CycleBanditWeaponMode()
	{
		g_weaponMode = (g_weaponMode.load() + 1) % (kBanditWeaponCount + 1);
		logger::info("[Tester] bandit weapon mode -> {}", BanditWeaponLabel());
	}

	std::string BanditStatus()
	{
		auto ref = g_bandit.get();
		if (!ref) {
			return "없음";
		}
		auto* a = ref->As<RE::Actor>();
		return std::format("{} [{:08X}] {} / {}", g_banditName, ref->GetFormID(), a && a->IsDead() ? "사망" : "생존",
			g_armed ? "대기 중 (다음 타격에 즉사 + 분할)" : "발동 끝");
	}

	// ------------------------------------------------------------ [+] observation camera
	// Only uses the game's own free camera (same as the console "tfc 1"): no hook, nothing stays changed.

	namespace
	{
		int g_shot = -1;
		std::atomic<int> g_dirId{ 0 };          // [+ v34e] battle director camera run (any other camera mode ends it)
		std::atomic<bool> g_dirAuto{ false };   // [+ v34e] the 10-fighter battle starts the director by itself
		bool g_ownCam = false;  // the free camera is ours (never touch one the user opened with "tfc")
		bool g_playerHidden = false;  // [+] player 3D culled while the observe camera is on
		std::atomic<bool> g_spectate{ false };  // [+] arena stands camera running
		float g_savedFov = 0.0f;                 // [+] stands telephoto: the game's FOV while it runs (0 = not changed)

		// [+] the fighters are ~1200 units below/ahead of the stands: a narrower view (50 instead of the game's FOV)
		// makes them readable. Always restored (end of spectating, observation, save load).
		void SpecFov(bool a_on)
		{
			auto* cam = RE::PlayerCamera::GetSingleton();
			if (!cam) {
				return;
			}
			// PlayerCamera::worldFOV is at +0x13C in the non-VR SE/AE layout.
			// Use CommonLib's relocation helper instead of relying on the public
			// member declaration, which can be hidden by the selected build config.
			auto& worldFov = REL::RelocateMember<float>(cam, 0x13C);
			if (a_on && g_savedFov == 0.0f) {
				g_savedFov = worldFov;
				worldFov = 50.0f;
			} else if (!a_on && g_savedFov != 0.0f) {
				worldFov = g_savedFov;
				g_savedFov = 0.0f;
			}
		}
		std::string g_shotName = "꺼짐";

		struct Shot
		{
			bool upper;
			float yawDeg;    // around the body, relative to the half's own facing
			float pitchDeg;  // camera elevation
			float distMul;
			const char* name;
		};
		constexpr Shot kShots[] = {
			{ true, 0, 15, 1.0f, "상체 단면 - 정면" }, { true, 90, 15, 1.0f, "상체 단면 - 오른쪽" }, { true, 180, 15, 1.0f, "상체 단면 - 뒤" },
			{ true, 270, 15, 1.0f, "상체 단면 - 왼쪽" }, { true, 30, 60, 0.6f, "상체 단면 - 가까이 위에서" },
			{ false, 0, 15, 1.0f, "하체 단면 - 정면" }, { false, 90, 15, 1.0f, "하체 단면 - 오른쪽" }, { false, 180, 15, 1.0f, "하체 단면 - 뒤" },
			{ false, 270, 15, 1.0f, "하체 단면 - 왼쪽" }, { false, 30, 60, 0.6f, "하체 단면 - 가까이 위에서" },
			{ true, 45, 35, 3.0f, "전체 - 두 반쪽" },
		};
		constexpr int kShotCount = static_cast<int>(sizeof(kShots) / sizeof(kShots[0]));

		RE::FreeCameraState* FreeCam()
		{
			auto* cam = RE::PlayerCamera::GetSingleton();
			if (!cam || !cam->currentState || cam->currentState->id != RE::CameraStates::kFree) {
				return nullptr;
			}
			return static_cast<RE::FreeCameraState*>(cam->currentState.get());
		}
	}

	void ObserveNext()
	{
		++g_dirId;  // [v34e] a manual shot takes over from the director
		g_spectate = false;  // close-up shots take over from the stands view
		SpecFov(false);
		auto& cfg = Settings::Get();
		auto upPtr = Splitter::Get().LastUpper().get();
		auto loPtr = Splitter::Get().LastLower().get();
		if (!upPtr || !loPtr || !upPtr->Get3D() || !loPtr->Get3D()) {
			RE::DebugNotification("BodySplit: 관찰할 분할이 없습니다 (먼저 분할하세요)");
			return;
		}
		g_shot = (g_shot + 1) % kShotCount;
		const auto& shot = kShots[g_shot];
		auto* actor = shot.upper ? upPtr.get() : loPtr.get();
		auto* root = actor->Get3D();
		// look at the cut: the anchor bone (Spine1) of that half, or the middle of both halves for the overview
		RE::NiPoint3 target;
		auto* bone = root->GetObjectByName(cfg.anchorBone);
		target = bone ? bone->world.translate : root->world.translate;
		if (g_shot == kShotCount - 1) {
			auto* b2 = loPtr->Get3D()->GetObjectByName(cfg.anchorBone);
			const auto t2 = b2 ? b2->world.translate : loPtr->Get3D()->world.translate;
			target = (target + t2) * 0.5f;
		}
		// facing of that half's pelvis-spine (ragdoll may lie in any direction): use the bone's forward (+Y) axis
		float baseYaw = actor->GetAngleZ();
		if (bone) {
			const auto fwd = bone->world.rotate * RE::NiPoint3(0.0f, 1.0f, 0.0f);
			if (std::abs(fwd.x) + std::abs(fwd.y) > 0.1f) {
				baseYaw = std::atan2(fwd.x, fwd.y);
			}
		}
		const float yaw = baseYaw + shot.yawDeg * 0.0174533f;
		const float pitch = shot.pitchDeg * 0.0174533f;
		const float dist = cfg.observeDistance * shot.distMul;
		RE::NiPoint3 pos = target + RE::NiPoint3(std::sin(yaw) * std::cos(pitch), std::cos(yaw) * std::cos(pitch), std::sin(pitch)) * dist;
		// [+] never inside a wall / under the floor: the camera stops before whatever is between it and the cut
		if (auto* cell = actor->GetParentCell(); cell && cell->GetbhkWorld()) {
			const auto from = target + (pos - target) * 0.35f + RE::NiPoint3(0.0f, 0.0f, 8.0f);
			const float len = (pos - from).Length();
			const float free = FreeRay(cell->GetbhkWorld(), from, pos);
			if (len > 1.0f && free < len - 1.0f) {
				pos = from + (pos - from) * (std::max(0.0f, free - 12.0f) / len);
			}
		}
		// [+] the player's own body is hidden while observing (it kept standing in the shots)
		if (auto* player = RE::PlayerCharacter::GetSingleton(); player && !g_playerHidden && !player->IsDead()) {   // [v11f] a dead player is the split itself (its upper half)
			if (auto* p3 = player->Get3D1(false)) {
				p3->SetAppCulled(true);
				g_playerHidden = true;
			}
		}

		auto* cam = RE::PlayerCamera::GetSingleton();
		if (!FreeCam() && cam) {
			// time keeps running: a frozen world (tfc 1) left on across a save load froze the player's animation
			cam->ToggleFreeCameraMode(false);
			g_ownCam = true;
		}
		auto* fc = FreeCam();
		if (!fc) {
			RE::DebugNotification("BodySplit: 자유 카메라를 켜지 못했습니다");
			return;
		}
		const auto d = target - pos;
		fc->translation = pos;
		fc->rotation.x = -std::atan2(d.z, std::sqrt(d.x * d.x + d.y * d.y));  // pitch (positive = look down)
		fc->rotation.y = std::atan2(d.x, d.y);                                 // yaw (0 = +Y)
		g_shotName = std::format("{}/{} {}", g_shot + 1, kShotCount, shot.name);
		logger::info("[Observe] {} target=({:.0f},{:.0f},{:.0f}) cam=({:.0f},{:.0f},{:.0f}) rot=({:.2f},{:.2f})", g_shotName, target.x, target.y, target.z, pos.x,
			pos.y, pos.z, fc->rotation.x, fc->rotation.y);
		RE::DebugNotification(std::format("BodySplit 관찰 {}", g_shotName).c_str());
	}

	void ObserveOverview()
	{
		g_shot = kShotCount - 2;   // ObserveNext steps to the last shot: "전체 - 두 반쪽"
		ObserveNext();
	}

	// ---------------------------------------------------------------- [+ v0.9 11/28] shape probe (measurement tool)
	// User 11/28: "the end of a forearm cut by DF stays as a flat stretched sheet - find the real cause". Each press hides ONE
	// visible mesh of the last split (upper half first, then the lower half) and shows its name; the press after the last one
	// shows everything again. The mesh whose hiding removes the artefact is the culprit; its full data goes to the log.
	namespace
	{
		struct ProbeItem
		{
			RE::NiPointer<RE::BSGeometry> geo;
			bool upper{ true };
		};
		std::vector<ProbeItem> g_probe;
		int g_probeIdx = -1;

		std::string ProbeDescribe(RE::BSGeometry* a_g, RE::NiAVObject* a_root)
		{
			std::string s = std::format("'{}' parent '{}'", a_g->name.c_str(), a_g->parent ? a_g->parent->name.c_str() : "-");
			const auto& wb = a_g->worldBound;
			auto* sp = a_root ? a_root->GetObjectByName(Settings::Get().anchorBone) : nullptr;
			const auto ref = sp ? sp->world.translate : (a_root ? a_root->world.translate : RE::NiPoint3{});
			s += std::format(" | bound r {:.1f} at anchor+({:.0f},{:.0f},{:.0f})", wb.radius, wb.center.x - ref.x, wb.center.y - ref.y, wb.center.z - ref.z);
			auto& gd = a_g->GetGeometryRuntimeData();
			auto* skin = gd.skinInstance.get();
			if (!skin) {
				return s + " | rigid";
			}
			if (auto* dis = netimmerse_cast<RE::BSDismemberSkinInstance*>(skin)) {
				auto& rd = dis->GetRuntimeData();
				s += " | partitions";
				for (std::int32_t i = 0; i < rd.numPartitions && rd.partitions; ++i) {
					s += std::format(" {}{}", rd.partitions[i].slot, rd.partitions[i].editorVisible ? "" : "(off)");
				}
			}
			if (skin->skinPartition) {
				std::uint32_t tris = 0, live = 0;
				for (std::uint32_t i = 0; i < skin->skinPartition->numPartitions; ++i) {
					const auto& p = skin->skinPartition->partitions[i];
					tris += p.triangles;
					for (std::uint32_t k = 0; p.triList && k < p.triangles; ++k) {
						const auto* t = p.triList + k * 3;
						live += (t[0] != t[1] && t[1] != t[2] && t[0] != t[2]) ? 1 : 0;
					}
				}
				s += std::format(" | {} verts, {}/{} tris drawn", skin->skinPartition->vertexCount, live, tris);
			}
			if (skin->skinData && skin->bones) {
				std::string odd;
				for (std::uint32_t i = 0; i < skin->skinData->bones; ++i) {
					auto* b = skin->bones[i];
					if (!b) {
						odd += " <null>";
						continue;
					}
					if (std::abs(b->world.scale - 1.0f) > 0.05f || std::abs(b->local.scale - 1.0f) > 0.05f) {
						odd += std::format(" {}(local {:.2f} world {:.2f})", b->name.c_str(), b->local.scale, b->world.scale);
					}
				}
				s += std::format(" | {} bones, scaled:{}", skin->skinData->bones, odd.empty() ? " none" : odd);
				s += " | bones:";
				for (std::uint32_t i = 0; i < skin->skinData->bones && i < 40; ++i) {
					s += std::format(" {}", skin->bones[i] ? skin->bones[i]->name.c_str() : "-");
				}
			}
			return s;
		}

		void ProbeRestore()
		{
			if (g_probeIdx >= 0 && g_probeIdx < static_cast<int>(g_probe.size()) && g_probe[g_probeIdx].geo) {
				g_probe[g_probeIdx].geo->SetAppCulled(false);
			}
		}
	}

	void ProbeNext()
	{
		auto up = Splitter::Get().LastUpper().get();
		auto lo = Splitter::Get().LastLower().get();
		// [+ v0.9] an actor picked in the console (e.g. an ordinary, unsplit corpse) is measured too - for comparison
		if (auto* sel = Target(); sel && g_probeIdx < 0 && sel != up.get() && sel != lo.get()) {
			const auto lines = Geo::StretchReport(sel->Get3D());
			logger::info("[Probe] selected {:08X} '{}' (dead={}, split={}): {}", sel->GetFormID(), sel->GetDisplayFullName(), sel->IsDead(),
				Splitter::Get().IsSplitVictim(sel->GetFormID()), lines.empty() ? "no broken triangles" : std::format("{} shapes", lines.size()));
			for (auto& l : lines) {
				logger::info("[Probe]   {}", l);
			}
		}
		if (g_probeIdx < 0) {
			g_probe.clear();
			if (!up || !up->Get3D()) {
				RE::DebugNotification("BodySplit: 조사할 분할이 없습니다");
				return;
			}
			// [+ v33g] lower half first (user 08:04: find what pokes out of the lower half's front - its few meshes come up first)
			for (int half : { 1, 0 }) {
				auto a = half == 0 ? up : lo;
				auto* root = a ? a->Get3D() : nullptr;
				if (!root) {
					continue;
				}
				RE::BSVisit::TraverseScenegraphGeometries(root, [&](RE::BSGeometry* g) {
					bool visible = !g->GetAppCulled();
					for (auto* p = g->parent; p && visible; p = p->parent) {
						visible = !p->GetAppCulled();
					}
					if (visible) {
						g_probe.push_back({ RE::NiPointer<RE::BSGeometry>(g), half == 0 });
					}
					return RE::BSVisit::BSVisitControl::kContinue;
				});
			}
			logger::info("[Probe] {} visible meshes on the last split (upper {:08X}, lower {:08X}):", g_probe.size(), up ? up->GetFormID() : 0,
				lo ? lo->GetFormID() : 0);
			for (std::size_t i = 0; i < g_probe.size(); ++i) {
				auto a = g_probe[i].upper ? up : lo;
				logger::info("[Probe]   #{} {} {}", i + 1, g_probe[i].upper ? "upper" : "lower", ProbeDescribe(g_probe[i].geo.get(), a ? a->Get3D() : nullptr));
			}
			for (int half = 0; half < 2; ++half) {
				auto a = half == 0 ? up : lo;
				const auto lines = Geo::StretchReport(a ? a->Get3D() : nullptr);
				logger::info("[Probe] stretch {}: {}", half == 0 ? "upper" : "lower", lines.empty() ? "no broken triangles" : std::format("{} shapes", lines.size()));
				for (auto& l : lines) {
					logger::info("[Probe]   {}", l);
				}
			}
		}
		ProbeRestore();
		++g_probeIdx;
		if (g_probeIdx >= static_cast<int>(g_probe.size())) {
			g_probeIdx = -1;
			g_probe.clear();
			RE::DebugNotification("BodySplit 도형 조사: 끝 - 모두 다시 표시");
			return;
		}
		auto& it = g_probe[g_probeIdx];
		if (it.geo) {
			it.geo->SetAppCulled(true);
		}
		const auto msg = std::format("도형 조사 {}/{}: {} '{}' 숨김", g_probeIdx + 1, g_probe.size(), it.upper ? "상체" : "하체", it.geo ? it.geo->name.c_str() : "?");
		RE::DebugNotification(("BodySplit " + msg).c_str());
		logger::info("[Probe] hidden #{} {}", g_probeIdx + 1, it.geo ? it.geo->name.c_str() : "?");
	}

	// ---------------------------------------------------------------- [+ v0.9 11/28] turntable inspection
	// User 11/28: "pick up the upper and lower half yourself and check arms, legs, hands and feet for broken parts - turn the
	// view slowly and shake them, never snap the camera". One key: the free camera circles the upper half slowly (one turn in
	// 16 s, two heights), then the lower half; every 2 s the arm / leg bodies get a small push so loose or stretched skin moves.
	namespace
	{
		std::atomic<int> g_turnId{ 0 };
		constexpr int kTurnSteps = 320;  // 50 ms each = 16 s per half

		RE::NiPoint3 HalfCentre(RE::NiAVObject* a_root, bool a_upper)
		{
			static const std::vector<std::string> kUp{ "NPC Spine1 [Spn1]", "NPC Spine2 [Spn2]", "NPC L Hand [LHnd]", "NPC R Hand [RHnd]",
				"NPC Head [Head]", "NPC L Forearm [LLar]", "NPC R Forearm [RLar]" };
			static const std::vector<std::string> kLo{ "NPC Pelvis [Pelv]", "NPC L Calf [LClf]", "NPC R Calf [RClf]", "NPC L Foot [Lft ]",
				"NPC R Foot [Rft ]", "NPC L Thigh [LThg]", "NPC R Thigh [RThg]" };
			RE::NiPoint3 s{};
			int n = 0;
			for (auto& nm : a_upper ? kUp : kLo) {
				if (auto* o = a_root->GetObjectByName(nm); o && o->world.scale > 0.1f) {
					s += o->world.translate;
					++n;
				}
			}
			return n ? s / static_cast<float>(n) : a_root->world.translate;
		}

		void TurnStep(int a_id, int a_half, int a_step)
		{
			if (a_id != g_turnId.load()) {
				return;
			}
			auto h = a_half == 0 ? Splitter::Get().LastUpper() : Splitter::Get().LastLower();
			auto a = h.get();
			auto* root = a ? a->Get3D() : nullptr;
			auto* fc = FreeCam();
			if (!root || !fc) {
				ObserveStop();
				RE::DebugNotification("BodySplit: 회전 관찰 중단");
				return;
			}
			if (a_step >= kTurnSteps) {
				if (a_half == 0) {
					RE::DebugNotification("BodySplit 회전 관찰: 하체");
					Later(300ms, [a_id]() { TurnStep(a_id, 1, 0); });
				} else {
					ObserveStop();
					RE::DebugNotification("BodySplit 회전 관찰: 끝");
				}
				return;
			}
			const auto c = HalfCentre(root, a_half == 0);
			const float t = static_cast<float>(a_step) / static_cast<float>(kTurnSteps);
			const float yaw = t * 6.2831853f * 1.0f;
			const float pitch = (a_step < kTurnSteps / 2 ? 30.0f : 60.0f) * 0.0174533f;  // first half turn lower, then from above
			const float dist = Settings::Get().observeDistance * 1.2f;
			const RE::NiPoint3 pos = c + RE::NiPoint3(std::sin(yaw) * std::cos(pitch), std::cos(yaw) * std::cos(pitch), std::sin(pitch)) * dist;
			const auto d = c - pos;
			fc->translation = pos;
			fc->rotation.x = -std::atan2(d.z, std::sqrt(d.x * d.x + d.y * d.y));
			fc->rotation.y = std::atan2(d.x, d.y);
			// shake: every 2 s a small push on the limbs, alternating direction
			if (a_step % 40 == 10) {
				static const std::vector<std::string> kArms{ "NPC L UpperArm [LUar]", "NPC R UpperArm [RUar]", "NPC L Forearm [LLar]",
					"NPC R Forearm [RLar]", "NPC L Hand [LHnd]", "NPC R Hand [RHnd]" };
				static const std::vector<std::string> kLegs{ "NPC L Thigh [LThg]", "NPC R Thigh [RThg]", "NPC L Calf [LClf]", "NPC R Calf [RClf]",
					"NPC L Foot [Lft ]", "NPC R Foot [Rft ]" };
				const float sgn = (a_step / 40) % 2 ? -1.0f : 1.0f;
				const int n = SceneUtil::NudgeNodes(root, a_half == 0 ? kArms : kLegs, RE::NiPoint3(60.0f * sgn, -40.0f * sgn, 90.0f), 3.0f * sgn);
				if (a_step == 10) {
					logger::info("[Turntable] {} half {:08X}: shaking {} limb bodies every 2 s", a_half == 0 ? "upper" : "lower", a->GetFormID(), n);
				}
			}
			Later(50ms, [a_id, a_half, a_step]() { TurnStep(a_id, a_half, a_step + 1); });
		}
	}

	void TurntableStart()
	{
		auto up = Splitter::Get().LastUpper().get();
		auto lo = Splitter::Get().LastLower().get();
		if (!up || !lo || !up->Get3D() || !lo->Get3D()) {
			RE::DebugNotification("BodySplit: 관찰할 분할이 없습니다 (먼저 분할하세요)");
			return;
		}
		const int id = ++g_turnId;
		++g_dirId;
		g_spectate = false;
		SpecFov(false);
		if (auto* player = RE::PlayerCharacter::GetSingleton(); player && !g_playerHidden && !player->IsDead()) {   // [v11f] a dead player is the split itself (its upper half)
			if (auto* p3 = player->Get3D1(false)) {
				p3->SetAppCulled(true);
				g_playerHidden = true;
			}
		}
		auto* cam = RE::PlayerCamera::GetSingleton();
		if (!FreeCam() && cam) {
			cam->ToggleFreeCameraMode(false);
			g_ownCam = true;
		}
		if (!FreeCam()) {
			RE::DebugNotification("BodySplit: 자유 카메라를 켜지 못했습니다");
			return;
		}
		RE::DebugNotification("BodySplit 회전 관찰: 상체 (16초씩, 팔다리를 흔들며 천천히 회전)");
		TurnStep(id, 0, 0);
	}

	void ObserveStop()
	{
		++g_turnId;  // [+ v0.9] a running turntable stops too
		++g_dirId;   // [+ v34e] and the battle director
		g_spectate = false;
		SpecFov(false);
		auto* cam = RE::PlayerCamera::GetSingleton();
		if (g_ownCam && cam && FreeCam()) {
			cam->ToggleFreeCameraMode(false);
		}
		g_ownCam = false;
		g_shot = -1;
		g_shotName = "꺼짐";
		if (g_playerHidden) {
			if (auto* player = RE::PlayerCharacter::GetSingleton()) {
				if (auto* p3 = player->Get3D1(false)) {
					p3->SetAppCulled(false);
				}
			}
			g_playerHidden = false;
		}
	}

	// ------------------------------------------------------------ [+ 12/04 v34e] battle director camera
	// User 12/04 12:31: "film the 10-fighter test for more of the NPCs". Only the game's own free camera (time keeps running):
	// while the fight lasts it slowly circles the living fighters and looks at every new split for a few seconds; when the
	// fight is over it visits every split that is still kept: a half turn around both halves, then the upper cut, then the
	// lower cut. No key is needed while it runs. Ends by itself, or with any other camera mode / 관찰 끝 / a save load.
	namespace
	{
		using DClock = std::chrono::steady_clock;
		struct Dir
		{
			int battle{ 0 };
			bool tour{ false };
			float az{ 0.6f };
			RE::NiPoint3 look{};
			float dist{ 600.0f };
			float pitch{ 0.55f };
			float clampLen{ -1.0f };   // [v34f] the free length toward the camera (walls): drops at once, grows back slowly
			bool have{ false };
			RE::FormID lastLower{ 0 };
			DClock::time_point closeUntil{};
			DClock::time_point overSince{};
			bool over{ false };
			std::vector<std::pair<RE::ActorHandle, RE::ActorHandle>> pairs;
			std::size_t idx{ 0 };
			DClock::time_point shotStart{};
			int shotPart{ -1 };
			int shown{ 0 };
			DClock::time_point last{};
		} g_dir;

		bool DirPair(const std::pair<RE::ActorHandle, RE::ActorHandle>& a_p, RE::NiPoint3& a_up, RE::NiPoint3& a_lo)
		{
			auto u = a_p.first.get();
			auto l = a_p.second.get();
			auto* ur = u ? u->Get3D() : nullptr;
			auto* lr = l ? l->Get3D() : nullptr;
			if (!ur || !lr) {
				return false;
			}
			a_up = HalfCentre(ur, true);
			a_lo = HalfCentre(lr, false);
			return true;
		}

		// the point of a half that carries the cut, and the horizontal direction the cut faces (away from the half's far end)
		bool DirCut(RE::Actor* a_half, bool a_upper, RE::NiPoint3& a_cut, float& a_az)
		{
			auto* root = a_half ? a_half->Get3D() : nullptr;
			if (!root) {
				return false;
			}
			auto pos = [root](const char* a_name, RE::NiPoint3& a_out) {
				auto* n = root->GetObjectByName(a_name);
				if (!n || n->world.scale <= 0.1f) {
					return false;
				}
				a_out = n->world.translate;
				return true;
			};
			RE::NiPoint3 farEnd{}, l{}, r{};
			bool haveFarEnd = false;
			if (a_upper) {
				if (!pos("NPC Spine1 [Spn1]", a_cut) && !pos("NPC Spine2 [Spn2]", a_cut)) {
					a_cut = HalfCentre(root, true);
				}
				haveFarEnd = pos("NPC Head [Head]", farEnd);
			} else {
				if (!pos("NPC Pelvis [Pelv]", a_cut)) {
					a_cut = HalfCentre(root, false);
				}
				if (pos("NPC L Calf [LClf]", l) && pos("NPC R Calf [RClf]", r)) {
					farEnd = (l + r) * 0.5f;
					haveFarEnd = true;
				}
			}
			if (haveFarEnd) {
				const auto d = a_cut - farEnd;
				if (std::abs(d.x) + std::abs(d.y) > 8.0f) {
					a_az = std::atan2(d.x, d.y);
					return true;
				}
			}
			return true;  // upright half: the azimuth stays as it was
		}

		void DirTick(int a_id)
		{
			if (a_id != g_dirId.load()) {
				return;
			}
			auto* player = RE::PlayerCharacter::GetSingleton();
			auto* fc = FreeCam();
			if (!player || !fc) {
				logger::info("[Director] stopped: the free camera is gone");
				ObserveStop();
				return;
			}
			auto& D = g_dir;
			const auto now = DClock::now();
			const float dt = std::clamp(std::chrono::duration<float>(now - D.last).count(), 0.0f, 0.1f);
			D.last = now;
			const float obs = Settings::Get().observeDistance;
			RE::NiPoint3 want = D.look;
			float wantDist = D.dist;
			float wantPitch = D.pitch;
			bool snap = !D.have;

			if (!D.tour) {
				std::vector<RE::NiPoint3> pts;
				if (D.battle == g_battleId.load()) {
					for (auto& f : g_fighters) {
						auto a = f.h.get();
						auto* r = a && !a->IsDead() ? a->Get3D() : nullptr;
						if (r) {
							auto* b = r->GetObjectByName("NPC Spine1 [Spn1]");
							pts.push_back(b ? b->world.translate : r->world.translate);
						}
					}
				}
				auto up = Splitter::Get().LastUpper();
				auto lo = Splitter::Get().LastLower();
				RE::NiPoint3 a, b;
				if (auto l = lo.get(); l && l->GetFormID() != D.lastLower && DirPair({ up, lo }, a, b) && (a - b).Length() < 500.0f) {
					D.lastLower = l->GetFormID();
					D.closeUntil = now + 3500ms;
					auto u = up.get();
					logger::info("[Director] new split: {:08X} '{}' - close look for 3.5 s", u ? u->GetFormID() : 0, u ? u->GetDisplayFullName() : "?");
				}
				if (now < D.closeUntil && DirPair({ up, lo }, a, b)) {
					want = (a + b) * 0.5f;
					wantDist = std::clamp((a - b).Length() * 0.8f + obs * 3.0f, obs * 3.0f, obs * 6.0f);
					wantPitch = 0.45f;
				} else if (!pts.empty()) {
					RE::NiPoint3 c{};
					for (auto& p : pts) {
						c += p;
					}
					c = c / static_cast<float>(pts.size());
					float rad = 0.0f;
					for (auto& p : pts) {
						rad = std::max(rad, (p - c).Length());
					}
					want = c;
					wantDist = std::clamp(rad * 1.5f + 280.0f, 380.0f, 1000.0f);
					wantPitch = 0.55f;
				}
				D.az += 0.10f * dt;
				// the fight is over (one or nobody left) and the last split is finished: the tour of every kept split
				if (pts.size() <= 1) {
					if (!D.over) {
						D.over = true;
						D.overSince = now;
					} else if (now - D.overSince > 4s && now >= D.closeUntil && Splitter::Get().JobCount() == 0) {
						D.pairs = Splitter::Get().ActivePairs();
						D.tour = true;
						D.idx = 0;
						D.shotPart = -1;
						logger::info("[Director] fight over: tour of {} kept split(s)", D.pairs.size());
					}
				} else {
					D.over = false;
				}
			}
			if (D.tour) {
				// one split: 0-4.5 s half turn around both halves, 4.5-6.5 s the upper cut, 6.5-8.5 s the lower cut, [+] 8.5-11.5 s organs
				bool placed = false;
				while (D.idx < D.pairs.size()) {
					RE::NiPoint3 a, b;
					if (!DirPair(D.pairs[D.idx], a, b)) {
						++D.idx;
						D.shotPart = -1;
						continue;
					}
					auto u = D.pairs[D.idx].first.get();
					auto l = D.pairs[D.idx].second.get();
					if (D.shotPart < 0) {
						D.shotStart = now;
						D.shotPart = 0;
						++D.shown;
						snap = true;
						logger::info("[Director] tour {}/{}: {:08X} '{}' halves {:.0f} apart", D.idx + 1, D.pairs.size(), u->GetFormID(), u->GetDisplayFullName(),
							(a - b).Length());
						RE::DebugNotification(std::format("BodySplit 촬영 {}/{}: {}", D.idx + 1, D.pairs.size(), u->GetDisplayFullName()).c_str());
					}
					const float t = std::chrono::duration<float>(now - D.shotStart).count();
					// [+][v34k] 8.5-11.5 s: a still close-up of the upper half's heart / liver / stomach (user 17:23: they shook - shown up
					// close and without camera motion, so any shake of the organs themselves is what moves on screen)
					RE::NiPoint3 orgC{};
					int orgN = 0;
					if (t >= 8.5f) {
						if (auto* ur = u ? u->Get3D() : nullptr) {
							for (const char* nm : { "BSF_ORG_Heart", "BSF_ORG_Liver", "BSF_ORG_Stomach" }) {
								if (auto* o = ur->GetObjectByName(nm); o && o->world.scale > 0.1f) {
									orgC += o->world.translate;
									++orgN;
								}
							}
						}
					}
					if (t >= 11.5f || (t >= 8.5f && orgN == 0)) {
						++D.idx;
						D.shotPart = -1;
						continue;
					}
					const int part = t < 4.5f ? 0 : t < 6.5f ? 1 : t < 8.5f ? 2 : 3;
					if (part == 3) {
						if (part != D.shotPart) {
							snap = true;
							logger::info("[Director] organ close-up: {:08X} '{}' ({} organ(s))", u->GetFormID(), u->GetDisplayFullName(), orgN);
						}
						want = orgC * (1.0f / static_cast<float>(orgN));
						wantDist = obs * 0.55f;
						wantPitch = 0.75f;   // from above, the camera holds still
					} else if (part == 0) {
						want = (a + b) * 0.5f;
						wantDist = std::clamp((a - b).Length() * 0.8f + obs * 2.8f, obs * 2.8f, obs * 6.0f);
						wantPitch = 0.50f;
						D.az += 0.70f * dt;  // 4.5 s = half a turn
					} else {
						float az = D.az;
						RE::NiPoint3 cut{};
						DirCut(part == 1 ? u.get() : l.get(), part == 1, cut, az);
						if (part != D.shotPart) {
							D.az = az - 0.35f;   // starts a little to one side of the cut and sweeps across it
							snap = true;
						}
						want = cut;
						wantDist = obs * 1.3f;
						wantPitch = 0.45f;
						D.az += 0.35f * dt;
					}
					D.shotPart = part;
					placed = true;
					break;
				}
				if (!placed) {
					logger::info("[Director] tour finished: {} split(s) shown", D.shown);
					RE::DebugNotification(std::format("BodySplit 촬영: 끝 (분할 {}개)", D.shown).c_str());
					ObserveStop();
					return;
				}
			}
			if (snap) {
				D.look = want;
				D.dist = wantDist;
				D.pitch = wantPitch;
				D.have = true;
			} else {
				const float k = 1.0f - std::exp(-dt * 3.0f);
				D.look += (want - D.look) * k;
				D.dist += (wantDist - D.dist) * k;
				D.pitch += (wantPitch - D.pitch) * k;
			}
			RE::NiPoint3 pos = D.look + RE::NiPoint3(std::sin(D.az) * std::cos(D.pitch), std::cos(D.az) * std::cos(D.pitch), std::sin(D.pitch)) * D.dist;
			// [v34f] never inside the arena wall or a pillar (user video 12:5x: some shots were all rock): the camera stops before
			// whatever stands between it and what it looks at; the stop shortens at once and lengthens again over about a second
			if (auto* cell = player->GetParentCell(); cell && cell->GetbhkWorld()) {
				const RE::NiPoint3 from = D.look + RE::NiPoint3(0.0f, 0.0f, 30.0f);
				const float len = (pos - from).Length();
				if (len > 1.0f) {
					const float free = std::max(0.0f, FreeRay(cell->GetbhkWorld(), from, pos) - 15.0f);
					if (D.clampLen < 0.0f || free < D.clampLen || snap) {
						D.clampLen = free;
					} else {
						D.clampLen += (free - D.clampLen) * (1.0f - std::exp(-dt * 1.5f));
					}
					if (D.clampLen < len) {
						pos = from + (pos - from) * (D.clampLen / len);
					}
				}
			}
			const auto d = D.look - pos;
			fc->translation = pos;
			fc->rotation.x = -std::atan2(d.z, std::sqrt(d.x * d.x + d.y * d.y));
			fc->rotation.y = std::atan2(d.x, d.y);
		}
	}

	bool DirectorAuto() { return g_dirAuto.load(); }
	bool BattleLive() { return g_battleLive.load(); }
	void SetDirectorAuto(bool a_on)
	{
		g_dirAuto = a_on;
		logger::info("[Director] started by the 10-fighter battle -> {}", a_on);
	}

	void DirectorStart(bool a_tourOnly)
	{
		auto* player = RE::PlayerCharacter::GetSingleton();
		auto* cam = RE::PlayerCamera::GetSingleton();
		if (!player || !cam) {
			return;
		}
		ObserveStop();  // any other camera mode ends (and an older director run)
		g_dir = Dir{};
		g_dir.battle = g_battleId.load();
		g_dir.last = DClock::now();
		if (auto l = Splitter::Get().LastLower().get()) {
			g_dir.lastLower = l->GetFormID();  // an older split is not "new"
		}
		if (a_tourOnly) {
			g_dir.pairs = Splitter::Get().ActivePairs();
			if (g_dir.pairs.empty()) {
				RE::DebugNotification("BodySplit: 촬영할 분할이 없습니다 (먼저 분할하세요)");
				return;
			}
			g_dir.tour = true;
		}
		if (!g_playerHidden && !player->IsDead()) {
			if (auto* p3 = player->Get3D1(false)) {
				p3->SetAppCulled(true);
				g_playerHidden = true;
			}
		}
		if (!FreeCam()) {
			cam->ToggleFreeCameraMode(false);  // time keeps running
			g_ownCam = true;
		}
		if (!FreeCam()) {
			RE::DebugNotification("BodySplit: 자유 카메라를 켜지 못했습니다");
			ObserveStop();
			return;
		}
		const int id = ++g_dirId;
		g_shotName = a_tourOnly ? "자동 촬영 (분할 순회)" : "자동 촬영 (전투)";
		logger::info("[Director] run {} started ({})", id, a_tourOnly ? "tour only" : "battle, then tour");
		RE::DebugNotification(a_tourOnly ? "BodySplit: 분할 순회 촬영 시작" : "BodySplit: 자동 촬영 카메라 시작");
		std::thread([id]() {
			while (id == g_dirId.load()) {
				std::this_thread::sleep_for(16ms);
				SKSE::GetTaskInterface()->AddTask([id]() { DirTick(id); });
			}
		}).detach();
	}

	// ------------------------------------------------------------ [+] arena spectator camera
	// Free camera (time keeps running) fixed above the front edge of the stands. Every frame it turns toward the fight:
	// the middle of the victim and the bandit, after the split the middle of the two halves. At the meeting point the
	// view is 45 degrees down. Ends with ObserveNext / ObserveStop (관찰 끝) or a save load.
	namespace
	{
		std::atomic<bool> g_specThread{ false };
		RE::NiPoint3 g_specLook{};
		bool g_specHasLook = false;
		bool g_specUser = false;  // [fix] the user moved the camera: auto aim is off
		bool g_specSet = false;
		RE::NiPoint3 g_specLastPos{};
		float g_specLastRx = 0.0f;
		float g_specLastRy = 0.0f;

		// a_bone: a bone of the VISIBLE part. The old version used Spine1 for both halves - on the lower half Spine1 is a
		// hidden, weightless ghost body, so the camera aimed at wherever that ghost hung (2026-11-25 video: walls/floor)
		bool CenterOf(RE::TESObjectREFR* a_ref, RE::NiPoint3& a_out, const char* a_bone = "NPC Spine1 [Spn1]")
		{
			auto* root = a_ref ? a_ref->Get3D() : nullptr;
			if (!root) {
				return false;
			}
			auto* n = root->GetObjectByName(a_bone);
			if (!n) {
				n = root->GetObjectByName("NPC Pelvis [Pelv]");
			}
			a_out = n ? n->world.translate : root->world.translate;
			return true;
		}

		void SpectateTick()
		{
			if (!g_spectate) {
				return;
			}
			auto* player = RE::PlayerCharacter::GetSingleton();
			if (!InArena(player)) {
				return;
			}
			// what to look at: the two halves of the newest split, else the two fighters, else the meeting point
			RE::NiPoint3 a, b, c, look = ArenaMeet();
			auto up = Splitter::Get().LastUpper().get();
			auto lo = Splitter::Get().LastLower().get();
			auto v = g_victim.get();
			auto bd = g_bandit.get();
			const char* what = "meet";
			if (v && v->IsDead() && up && lo && up.get() == v.get() && CenterOf(up.get(), a, "NPC Spine2 [Spn2]") &&
				CenterOf(lo.get(), b, "NPC Pelvis [Pelv]")) {
				look = (a + b) * 0.5f;
				what = "halves";
				CenterOf(lo.get(), c);  // lower half's Spine1 (hidden part) - logged to verify the ghost drift
			} else if (CenterOf(v.get(), a) && CenterOf(bd.get(), b)) {
				look = (a + b) * 0.5f;
				what = "fighters";
			} else if (CenterOf(v.get(), a)) {
				look = a;
				what = "victim";
			}
			static int s_logTick = 0;
			if (++s_logTick % 60 == 0) {  // [diagnostics] about once a second
				logger::info("[Spectate] look at {} ({:.0f},{:.0f},{:.0f}) a=({:.0f},{:.0f},{:.0f}) b=({:.0f},{:.0f},{:.0f}) lowerSpine1=({:.0f},{:.0f},{:.0f})",
					what, look.x, look.y, look.z, a.x, a.y, a.z, b.x, b.y, b.z, c.x, c.y, c.z);
			}
			g_specLook = g_specHasLook ? g_specLook + (look - g_specLook) * 0.12f : look;  // smooth
			g_specHasLook = true;

			auto* cam = RE::PlayerCamera::GetSingleton();
			if (!FreeCam() && cam) {
				cam->ToggleFreeCameraMode(false);
				g_ownCam = true;
			}
			auto* fc = FreeCam();
			if (!fc) {
				return;
			}
			if (!g_playerHidden && !player->IsDead()) {   // [v11f] a dead player is the split itself
				if (auto* p3 = player->Get3D1(false)) {
					p3->SetAppCulled(true);
					g_playerHidden = true;
				}
			}
			// [fix 17:40] the user can look around: as soon as the camera is not where we put it last frame (mouse / WASD of
			// the game's own free camera), it is the user's - nothing is forced any more until "관중석으로" is pressed again
			if (g_specUser) {
				return;
			}
			if (g_specSet) {
				const auto moved = (fc->translation - g_specLastPos).Length();
				// angles wrap at +-pi (the first run saw a "turn" of exactly 2 pi = 6.283 without any input)
				auto wrap = [](float a) {
					while (a > 3.14159265f) {
						a -= 6.28318531f;
					}
					while (a < -3.14159265f) {
						a += 6.28318531f;
					}
					return std::abs(a);
				};
				const float turned = wrap(fc->rotation.x - g_specLastRx) + wrap(fc->rotation.y - g_specLastRy);
				// 18:08-18:10 runs: a drift of 0.008-0.025 rad came ~14 s after every split without any input -> not the user
				if (moved > 5.0f || turned > 0.1f) {
					g_specUser = true;
					logger::info("[Spectate] user took over the camera (moved {:.1f}, turned {:.3f})", moved, turned);
					RE::DebugNotification("BodySplit: 시점 직접 조작 중 (마우스 + WASD) - 자동 추적 꺼짐");
					return;
				}
			}
			const auto eye = ArenaEye();
			const auto d = g_specLook - eye;
			fc->translation = eye;
			fc->rotation.x = -std::atan2(d.z, std::sqrt(d.x * d.x + d.y * d.y));
			fc->rotation.y = std::atan2(d.x, d.y);
			g_specLastPos = fc->translation;
			g_specLastRx = fc->rotation.x;
			g_specLastRy = fc->rotation.y;
			g_specSet = true;
		}
	}

	// ---------------------------------------------------------------- [+] EBT spasm test switch
	// Test aid only: Enhanced Blood Textures rolls its corpse spasm (zblood_spas_chance_normal 0.10 / _kill 0.85), so a
	// test may go many runs without one. This sets both chances to 1.0 in memory (no file is touched) and puts the old
	// values back when switched off or before a save is loaded.
	namespace
	{
		float g_ebtSaved[2]{ -1.0f, -1.0f };
		RE::TESGlobal* EbtGlobal(RE::FormID a_id)
		{
			auto* dh = RE::TESDataHandler::GetSingleton();
			return dh ? dh->LookupForm<RE::TESGlobal>(a_id, "dD - Enhanced Blood Main.esp") : nullptr;
		}
	}

	int g_ebtMode = -1;  // -1 = EBT's own values, 0 = spasm off, 1 = spasm always
	bool EbtSpasmTestOn() { return g_ebtSaved[0] >= 0.0f; }
	int EbtSpasmMode() { return g_ebtMode; }

	// a_mode: -1 = put EBT's own values back, 0 = no spasm (chance 0), 1 = spasm every time (chance 1)
	void EbtSpasmSet(int a_mode)
	{
		auto* gn = EbtGlobal(0x09A150);  // zblood_spas_chance_normal
		auto* gk = EbtGlobal(0x052344);  // zblood_spas_chance_kill
		if (!gn || !gk) {
			if (a_mode >= 0) {
				RE::DebugNotification("BodySplit: Enhanced Blood Textures가 없습니다");
			}
			return;
		}
		if (a_mode >= 0) {
			if (g_ebtSaved[0] < 0.0f) {
				g_ebtSaved[0] = gn->value;
				g_ebtSaved[1] = gk->value;
			}
			const float v = a_mode == 1 ? 1.0f : 0.0f;
			gn->value = v;
			gk->value = v;
			g_ebtMode = a_mode;
			logger::info("[EBT test] spasm chance -> {:.0f} (own values normal {:.2f}, kill {:.2f} kept for restore)", v, g_ebtSaved[0], g_ebtSaved[1]);
			RE::DebugNotification(a_mode == 1 ? "BodySplit: EBT 경련 항상 발생 (테스트)" : "BodySplit: EBT 경련 끔 (테스트)");
		} else if (g_ebtSaved[0] >= 0.0f) {
			gn->value = g_ebtSaved[0];
			gk->value = g_ebtSaved[1];
			logger::info("[EBT test] spasm chance restored: normal {:.2f}, kill {:.2f}", g_ebtSaved[0], g_ebtSaved[1]);
			g_ebtSaved[0] = g_ebtSaved[1] = -1.0f;
			g_ebtMode = -1;
			RE::DebugNotification("BodySplit: EBT 경련 확률 원래대로");
		}
		if (a_mode < 0) {
			EbtSpasmDisablePermanent();  // the mod's own setting wins over "EBT's own values"
		}
	}

	void EbtSpasmTest(bool a_on) { EbtSpasmSet(a_on ? 1 : -1); }

	// [fix 19:40] Compat.bDisableEbtSpasm: EBT's death spasm chances -> 0 on every load / new game (and again after a
	// test restore or a save, which put EBT's own values back). Papyrus reads these globals right before each spasm, so
	// a value of 0 means ApplyHavokImpulse is never called. Nothing in EBT's files is touched; the globals live in the
	// save, so turning this option off later means setting the chances again in EBT's MCM.
	// [v46e] what this mod changed in EBT, so it can be put back (Compat.bDisableEbtSpasm = 0, e.g. before removing the mod)
	namespace
	{
		bool g_ebtOwn = false;                                  // the chances are 0 because of this mod
		float g_ebtOrig[3]{ 0.10f, 0.85f, 0.50f };              // normal / kill / head before that
		constexpr float kEbtPluginDefault[3]{ 0.10f, 0.85f, 0.50f };   // dD - Enhanced Blood Main.esp GLOB 0x09A150 / 0x052344 / 0x052343
	}

	void EbtSaveState(SKSE::SerializationInterface* a_intfc)
	{
		if (!a_intfc->OpenRecord('EBTS', 1)) {
			return;
		}
		const std::uint8_t own = g_ebtOwn ? 1 : 0;
		a_intfc->WriteRecordData(own);
		for (const float v : g_ebtOrig) {
			a_intfc->WriteRecordData(v);
		}
	}

	void EbtLoadState(SKSE::SerializationInterface* a_intfc, std::uint32_t a_version, std::uint32_t a_length)
	{
		if (a_version != 1 || a_length < sizeof(std::uint8_t) + 3 * sizeof(float)) {
			return;
		}
		std::uint8_t own = 0;
		a_intfc->ReadRecordData(own);
		for (auto& v : g_ebtOrig) {
			a_intfc->ReadRecordData(v);
		}
		g_ebtOwn = own != 0;
	}

	void EbtRevertState()
	{
		g_ebtOwn = false;
		std::copy(std::begin(kEbtPluginDefault), std::end(kEbtPluginDefault), std::begin(g_ebtOrig));
	}

	bool EbtSpasmRestore()
	{
		if (Settings::Get().disableEbtSpasm || !g_ebtOwn) {
			return false;
		}
		auto* gn = EbtGlobal(0x09A150);
		auto* gk = EbtGlobal(0x052344);
		auto* gh = EbtGlobal(0x052343);
		if (!gn || !gk) {
			return false;
		}
		gn->value = g_ebtOrig[0];
		gk->value = g_ebtOrig[1];
		if (gh) {
			gh->value = g_ebtOrig[2];
		}
		g_ebtOwn = false;
		logger::info("[EBT] death spasm chances given back to EBT (Compat.bDisableEbtSpasm = 0): normal {:.2f}, kill {:.2f}, head {:.2f}", g_ebtOrig[0],
			g_ebtOrig[1], g_ebtOrig[2]);
		return true;
	}

	void EbtSpasmDisablePermanent()
	{
		if (!Settings::Get().disableEbtSpasm) {
			return;
		}
		auto* gn = EbtGlobal(0x09A150);  // zblood_spas_chance_normal
		auto* gk = EbtGlobal(0x052344);  // zblood_spas_chance_kill
		auto* gh = EbtGlobal(0x052343);  // zblood_spas_chance_head (kill-move head spasm, same impulse)
		if (!gn || !gk) {
			return;  // EBT not installed
		}
		if (!g_ebtOwn && g_ebtSaved[0] < 0.0f) {   // [v46e] remember what EBT had (not while the test switch holds its own copy)
			const bool zero = gn->value == 0.0f && gk->value == 0.0f && (!gh || gh->value == 0.0f);
			if (zero) {
				// already 0 with no record of ours: a save zeroed by a build before v46e -> EBT's own plugin values
				std::copy(std::begin(kEbtPluginDefault), std::end(kEbtPluginDefault), std::begin(g_ebtOrig));
			} else {
				g_ebtOrig[0] = gn->value;
				g_ebtOrig[1] = gk->value;
				g_ebtOrig[2] = gh ? gh->value : kEbtPluginDefault[2];
			}
			g_ebtOwn = true;
			logger::info("[EBT] values kept for a later restore ({}): normal {:.2f}, kill {:.2f}, head {:.2f}", zero ? "EBT plugin defaults" : "found in the save",
				g_ebtOrig[0], g_ebtOrig[1], g_ebtOrig[2]);
		}
		static bool logged = false;
		if (!logged || gn->value != 0.0f || gk->value != 0.0f || (gh && gh->value != 0.0f)) {
			logger::info("[EBT] death spasm disabled by Compat.bDisableEbtSpasm (was normal {:.2f}, kill {:.2f}, head {:.2f})",
				gn->value, gk->value, gh ? gh->value : -1.0f);
			logged = true;
		}
		gn->value = 0.0f;
		gk->value = 0.0f;
		if (gh) {
			gh->value = 0.0f;
		}
		g_ebtSaved[0] = g_ebtSaved[1] = -1.0f;  // nothing to restore: 0 is now the intended value
		g_ebtMode = -1;
	}

	void SpectateStart()
	{
		++g_dirId;
		g_spectate = true;
		g_specHasLook = false;
		g_specUser = false;
		g_specSet = false;
		SpecFov(true);
		RE::DebugNotification("BodySplit: 관중석 시점 - 자동 추적 중, 마우스/WASD로 움직이면 직접 조작");
		g_shotName = "관중석 시점";
		if (!g_specThread.exchange(true)) {
			std::thread([]() {
				while (g_spectate) {
					std::this_thread::sleep_for(16ms);
					SKSE::GetTaskInterface()->AddTask([]() { SpectateTick(); });
				}
				g_specThread = false;
			}).detach();
		}
	}

	void SpectateStop()
	{
		g_spectate = false;
		SpecFov(false);
	}

	std::string ObserveStatus() { return g_shotName; }

	// [EXTRA] spawn a test NPC in front of the player: a copy of the target's base, else Lydia's base record
	void SpawnTestNpc(RE::Actor* a_like)
	{
		auto* player = RE::PlayerCharacter::GetSingleton();
		RE::TESBoundObject* base = a_like ? a_like->GetActorBase() : nullptr;
		if (!base) {
			base = RE::TESForm::LookupByID<RE::TESNPC>(0x000A2C8E);  // Lydia (Skyrim.esm)
		}
		if (!player || !base) {
			RE::DebugNotification("BodySplit: 소환할 NPC를 찾지 못했습니다");
			return;
		}
		auto ref = player->PlaceObjectAtMe(base, false);
		SceneUtil::KeepCreated(ref.get(), "tester spawn");   // [v49h36] see SceneUtil "Created actors"
		if (!ref) {
			return;
		}
		const float yaw = player->GetAngleZ();
		auto pos = player->GetPosition();
		pos.x += std::sin(yaw) * 150.0f;
		pos.y += std::cos(yaw) * 150.0f;
		ref->SetPosition(pos);
		if (auto* a = ref->As<RE::Actor>()) {
			a->EnableAI(false);  // stands still for the test
		}
		logger::info("[Tester] spawned test NPC {:08X} ({})", ref->GetFormID(), base->GetName());
	}

	// ------------------------------------------------------------ [+ 02:47 user] player hit test + floor blood

	namespace
	{
		RE::ActorHandle g_playerTarget;  // neutral, weak NPC the player kills with one hit
	}

	void SpawnPlayerHitTarget(bool a_female)
	{
		auto* player = RE::PlayerCharacter::GetSingleton();
		if (!player) {
			return;
		}
		if (auto old = g_playerTarget.get()) {
			Splitter::Get().RemoveSplitOf(old.get());
			DisableDeleteLater(old.get());
		}
		g_playerTarget = {};
		static std::mt19937 rng{ std::random_device{}() };
		auto pool = VictimCandidates();
		std::shuffle(pool.begin(), pool.end(), rng);
		auto* banditFaction = RE::TESForm::LookupByID<RE::TESFaction>(kBanditFaction);
		RE::Actor* npc = nullptr;
		int tries = 0;
		for (auto* base : pool) {
			if (!BaseCanMatch(base, false, a_female, banditFaction)) {
				continue;
			}
			if (++tries > 40) {
				break;
			}
			auto ref = player->PlaceObjectAtMe(base, false);
			SceneUtil::KeepCreated(ref.get(), "tester spawn");   // [v49h36] see SceneUtil "Created actors"
			auto* a = ref ? ref->As<RE::Actor>() : nullptr;
			if (!a) {
				continue;
			}
			auto* resolved = a->GetActorBase();
			const bool female = resolved && resolved->IsFemale();
			const bool bandit = banditFaction && a->IsInFaction(banditFaction);
			const bool ghost = a->IsGhost() || a->HasKeywordString("ActorTypeGhost");
			if (bandit || female != a_female || ghost || CastsSpells(resolved) || a->IsEssential()) {
				DisableDeleteLater(a);
				continue;
			}
			npc = a;
			break;
		}
		if (!npc) {
			RE::DebugNotification("BodySplit: 조건에 맞는 NPC를 찾지 못했습니다");
			return;
		}
		// in front of the player, facing the player, in the most open direction (not into a wall)
		const auto spot = FindOpenDirection(player);
		const float yaw = spot.ok ? spot.yaw : player->GetAngleZ();
		const RE::NiPoint3 dir{ std::sin(yaw), std::cos(yaw), 0.0f };
		npc->data.angle.z = yaw + 3.14159265f;
		npc->SetPosition(player->GetPosition() + dir * 160.0f, true);
		npc->GetActorRuntimeData().boolFlags.reset(RE::Actor::BOOL_FLAGS::kEssential, RE::Actor::BOOL_FLAGS::kProtected);
		RunConsole("removefromallfactions", npc);  // neutral: no crime faction, no friends who join in
		auto* av = npc->AsActorValueOwner();
		av->SetActorValue(RE::ActorValue::kAggression, 0.0f);   // never attacks
		av->SetActorValue(RE::ActorValue::kConfidence, 2.0f);   // average: neither flees at once nor charges
		av->SetBaseActorValue(RE::ActorValue::kHealth, 1.0f);   // one hit of any weapon kills (armor cannot save 1 HP)
		av->SetActorValue(RE::ActorValue::kDamageResist, 0.0f);
		g_playerTarget = npc->GetHandle();
		logger::info("[Tester] player hit test: neutral {} NPC '{}' {:08X} placed 160u in front of the player, health 1 (one hit kills, the split is forced)",
			a_female ? "female" : "male", npc->GetDisplayFullName(), npc->GetFormID());
		RE::DebugNotification("BodySplit: 앞의 NPC를 근접 무기로 한 번 치면 몸통이 분할됩니다");
	}

	// [+ 12/05 v43f] user 22:11: the race test - see UI.h
	namespace
	{
		RE::ActorHandle g_raceTarget;
		std::string g_raceStatus = "없음";
	}

	std::vector<RaceChoice> RaceChoices()
	{
		std::vector<RaceChoice> out;
		auto* dh = RE::TESDataHandler::GetSingleton();
		if (!dh) {
			return out;
		}
		for (auto* race : dh->GetFormArray<RE::TESRace>()) {
			if (!race || !race->HasKeywordString("ActorTypeNPC") || race->data.flags.none(RE::RACE_DATA::Flag::kPlayable) ||
				race->data.flags.any(RE::RACE_DATA::Flag::kChild)) {
				continue;
			}
			const char* eid = race->GetFormEditorID();
			std::string label = eid && *eid ? std::string(eid) : std::format("{:08X}", race->GetFormID());
			if (const char* nm = race->GetFullName(); nm && *nm) {
				label += std::format(" ({})", nm);
			}
			out.push_back({ race->GetFormID(), label });
		}
		std::sort(out.begin(), out.end(), [](const RaceChoice& a, const RaceChoice& b) { return a.label < b.label; });
		return out;
	}

	std::string RaceTestStatus() { return g_raceStatus; }

	void RaceSplitTest(RE::FormID a_race, bool a_female, int a_plane)
	{
		auto* player = RE::PlayerCharacter::GetSingleton();
		auto* dh = RE::TESDataHandler::GetSingleton();
		auto* race = RE::TESForm::LookupByID<RE::TESRace>(a_race);
		if (!player || !dh || !race) {
			RE::DebugNotification("BodySplit: 종족을 찾지 못했습니다");
			return;
		}
		if (auto old = g_raceTarget.get()) {
			Splitter::Get().RemoveSplitOf(old.get());
			DisableDeleteLater(old.get());
		}
		g_raceTarget = {};
		const char* reid = race->GetFormEditorID();
		const std::string rname = reid && *reid ? reid : std::format("{:08X}", a_race);
		// records of that race and sex: generic ones first, then unique ones (a test copy - deleted with the next test)
		std::vector<RE::TESNPC*> generic, unique;
		for (auto* npc : dh->GetFormArray<RE::TESNPC>()) {
			if (!npc || npc->race != race || npc->IsSummonable()) {
				continue;
			}
			if (npc->IsFemale() != a_female && !(npc->UsesTemplate() && npc->baseTemplateForm)) {
				continue;
			}
			(npc->IsUnique() || npc->IsEssential() || npc->IsProtected() ? unique : generic).push_back(npc);
		}
		static std::mt19937 rng{ std::random_device{}() };
		std::shuffle(generic.begin(), generic.end(), rng);
		std::shuffle(unique.begin(), unique.end(), rng);
		RE::Actor* npc = nullptr;
		bool wasUnique = false;
		int tries = 0;
		for (auto* list : { &generic, &unique }) {
			for (auto* base : *list) {
				if (npc || ++tries > 40) {
					break;
				}
				auto ref = player->PlaceObjectAtMe(base, false);
				SceneUtil::KeepCreated(ref.get(), "tester spawn");   // [v49h36] see SceneUtil "Created actors"
				auto* a = ref ? ref->As<RE::Actor>() : nullptr;
				if (!a) {
					continue;
				}
				auto* resolved = a->GetActorBase();
				// the spawned actor must really be that race and sex (a template may change both)
				if (a->GetRace() != race || !resolved || resolved->IsFemale() != a_female || a->IsGhost()) {
					DisableDeleteLater(a);
					continue;
				}
				npc = a;
				wasUnique = list == &unique;
			}
		}
		if (!npc) {
			g_raceStatus = std::format("{} {}: 이 종족·성별의 NPC 레코드 없음", rname, a_female ? "여" : "남");
			logger::info("[Tester] race test: no {} {} NPC record could be spawned ({} generic, {} unique candidates)", a_female ? "female" : "male", rname,
				generic.size(), unique.size());
			RE::DebugNotification(std::format("BodySplit: {} {} NPC를 찾지 못했습니다", rname, a_female ? "여성" : "남성").c_str());
			return;
		}
		const auto spot = FindOpenDirection(player);
		const float yaw = spot.ok ? spot.yaw : player->GetAngleZ();
		const RE::NiPoint3 dir{ std::sin(yaw), std::cos(yaw), 0.0f };
		npc->data.angle.z = yaw + 3.14159265f;
		npc->SetPosition(player->GetPosition() + dir * 200.0f, true);
		npc->GetActorRuntimeData().boolFlags.reset(RE::Actor::BOOL_FLAGS::kEssential, RE::Actor::BOOL_FLAGS::kProtected);
		RunConsole("removefromallfactions", npc);
		npc->AsActorValueOwner()->SetActorValue(RE::ActorValue::kAggression, 0.0f);
		npc->EnableAI(false);
		g_raceTarget = npc->GetHandle();
		auto* base = npc->GetActorBase();
		auto* file = base ? base->GetFile(0) : nullptr;
		g_raceStatus = std::format("{} {} '{}' ({}) - {}", rname, a_female ? "여" : "남", npc->GetDisplayFullName(), file ? file->GetFilename() : "?",
			a_plane == 4 ? "가로 자상 대기" : a_plane == 3 ? "세로 자상 대기" : a_plane == 2 ? "세로 분할 대기" : "가로 분할 대기");
		logger::info("[Tester] race test: {} {} -> '{}' {:08X} (base {:08X} from {}, {} record{}), 200 u in front of the player, {} split in 1.5 s",
			a_female ? "female" : "male", rname, npc->GetDisplayFullName(), npc->GetFormID(), base ? base->GetFormID() : 0, file ? file->GetFilename() : "?",
			wasUnique ? "unique" : "generic", wasUnique ? " - test copy, deleted with the next test" : "", a_plane == 4 ? "deep stab across" : a_plane == 3 ? "deep stab down" : a_plane == 2 ? "midline" : "horizontal");
		const auto h = npc->GetHandle();
		Later(std::chrono::milliseconds(1500), [h, a_plane]() {
			auto p = h.get();
			auto* a = p.get();
			if (!a || !a->Is3DLoaded()) {
				g_raceStatus += " - 3D 없음, 취소";
				logger::info("[Tester] race test: the NPC has no 3D after 1.5 s - no split");
				return;
			}
			if (a_plane == 3 || a_plane == 4) {   // [v45a] deep stab ([v45b] 3 down, 4 across)
				StabNow(a, a_plane == 4 ? 2 : 1);
				return;
			}
			Splitter::Get().ForcePlane(a->GetFormID(), a_plane);
			if (!SplitNow(a)) {
				Splitter::Get().ForcePlane(a->GetFormID(), 0);
			}
		});
	}

	// ------------------------------------------------------------ [v49h48t] user 12/18 09:41: the upper-half animation preview
	// "Play each animation in 3D so I can see what kind it is and pick the ones to filter out." Two Nord NPCs (female, male) in front
	// of the player; BSF_PDAHook.psc (BSF_AnimPreview event) builds the upper half's candidate list exactly as a split upper half's
	// scene would (PDA.sUpperPassiveTags in order, oral and neither vaginal nor anal, 1:1, minus the excluded names) and plays them one
	// at a time in a SexLab scene (the female in the victim's place, as the split upper half). Not a split - whole bodies.
	namespace
	{
		std::vector<RE::ActorHandle> g_previewActors;

		RE::Actor* SpawnRaceSex(RE::TESRace* a_race, bool a_female)
		{
			auto* player = RE::PlayerCharacter::GetSingleton();
			auto* dh = RE::TESDataHandler::GetSingleton();
			if (!player || !dh || !a_race) {
				return nullptr;
			}
			std::vector<RE::TESNPC*> generic;
			for (auto* npc : dh->GetFormArray<RE::TESNPC>()) {
				if (!npc || npc->race != a_race || npc->IsSummonable() || npc->UsesTemplate() || npc->IsFemale() != a_female) {
					continue;
				}
				if (npc->IsUnique() || npc->IsEssential() || npc->IsProtected()) {
					continue;
				}
				generic.push_back(npc);
			}
			static std::mt19937 rng{ std::random_device{}() };
			std::shuffle(generic.begin(), generic.end(), rng);
			int tries = 0;
			for (auto* base : generic) {
				if (++tries > 40) {
					break;
				}
				auto ref = player->PlaceObjectAtMe(base, false);
				SceneUtil::KeepCreated(ref.get(), "tester spawn");
				auto* a = ref ? ref->As<RE::Actor>() : nullptr;
				if (!a) {
					continue;
				}
				auto* resolved = a->GetActorBase();
				if (a->GetRace() != a_race || !resolved || resolved->IsFemale() != a_female || a->IsGhost()) {
					DisableDeleteLater(a);
					continue;
				}
				return a;
			}
			return nullptr;
		}
	}

	void PreviewClear()
	{
		PDABridge::SendPreview("stop", 0.0f);
		const auto old = g_previewActors;
		g_previewActors.clear();
		Later(std::chrono::milliseconds(2500), [old]() {
			for (auto& h : old) {
				if (auto a = h.get()) DisableDeleteLater(a.get());
			}
		});
		PDABridge::SetPreviewActors(nullptr, nullptr);
	}

	void PreviewStart()
	{
		auto* player = RE::PlayerCharacter::GetSingleton();
		auto* race = RE::TESForm::LookupByID<RE::TESRace>(0x00013746);   // NordRace
		if (!player || !race) {
			return;
		}
		for (auto& h : g_previewActors) {
			if (auto a = h.get()) DisableDeleteLater(a.get());
		}
		g_previewActors.clear();
		auto* f = SpawnRaceSex(race, true);
		auto* m = SpawnRaceSex(race, false);
		if (!f || !m) {
			if (f) DisableDeleteLater(f);
			if (m) DisableDeleteLater(m);
			RE::DebugNotification("BodySplit: 미리보기용 노드 NPC를 만들지 못했습니다");
			logger::warn("[Preview] could not spawn the preview actors (female {}, male {})", f != nullptr, m != nullptr);
			return;
		}
		const auto spot = FindOpenDirection(player);
		const float yaw = spot.ok ? spot.yaw : player->GetAngleZ();
		const RE::NiPoint3 dir{ std::sin(yaw), std::cos(yaw), 0.0f };
		const RE::NiPoint3 side{ dir.y, -dir.x, 0.0f };
		for (auto* a : { f, m }) {
			a->data.angle.z = yaw + 3.14159265f;
			a->SetPosition(player->GetPosition() + dir * 170.0f + side * (a == m ? 60.0f : 0.0f), true);
			a->GetActorRuntimeData().boolFlags.reset(RE::Actor::BOOL_FLAGS::kEssential, RE::Actor::BOOL_FLAGS::kProtected);
			RunConsole("removefromallfactions", a);
			a->AsActorValueOwner()->SetActorValue(RE::ActorValue::kAggression, 0.0f);
			g_previewActors.push_back(a->GetHandle());
		}
		PDABridge::SetPreviewActors(f, m);
		logger::info("[Preview] actors: female '{}' {:08X}, male '{}' {:08X} - 170 u in front of the player; the list is built in 2 s", f->GetDisplayFullName(),
			f->GetFormID(), m->GetDisplayFullName(), m->GetFormID());
		Later(std::chrono::milliseconds(2000), []() { PDABridge::SendPreview("start", 0.0f); });
	}

	// ------------------------------------------------------------ [v49h13 12/09] user 18:47 / 18:49: the vanilla armour test
	// "One button per material: male and female NPCs in that material's armour - every design of it (Stalhrim has a light and a heavy
	// set: 4 NPCs; steel has several slightly different cuirasses: more) - killed with the chosen cut, one at a time (no overload)."
	// The sets are read from the game's own records, not from a list typed in here: every playable, unenchanted, untemplated light /
	// heavy armour piece first defined in Skyrim.esm / Update.esm / Dawnguard.esm / HearthFires.esm / Dragonborn.esm. Its material is
	// its 'ArmorMaterial...' keyword (Light / Heavy at the end dropped: DLC2ArmorMaterialStalhrimLight / ...Heavy -> Stalhrim). A design
	// is a cuirass with its own model (the first armour addon's male + female .nif) - two records with the same model are one design.
	// Helmet, gauntlets and boots of the same material and weight class are added round-robin over the designs.
	namespace
	{
		struct ArmorDesign
		{
			RE::TESObjectARMO* body{ nullptr };
			RE::TESObjectARMO* head{ nullptr };
			RE::TESObjectARMO* hands{ nullptr };
			RE::TESObjectARMO* feet{ nullptr };
			bool heavy{ false };
		};
		struct ArmorGroup
		{
			std::string stem;
			std::string label;
			std::vector<ArmorDesign> designs;
			int light{ 0 }, heavy{ 0 };
		};
		std::vector<ArmorGroup> g_armorGroups;
		bool g_armorScanned = false;
		std::string g_armorStatus = "없음";
		std::vector<RE::ActorHandle> g_armorActors;
		std::atomic<int> g_armorRun{ 0 };
		std::array<RE::ActorHandle, 12> g_armorSlots{};

		std::string ToLowerAscii(std::string a_s)
		{
			for (auto& c : a_s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
			return a_s;
		}

		bool IsVanillaPlugin(const RE::TESFile* a_file)
		{
			if (!a_file) return false;
			const std::string n = ToLowerAscii(std::string(a_file->GetFilename()));
			return n == "skyrim.esm" || n == "update.esm" || n == "dawnguard.esm" || n == "hearthfires.esm" || n == "dragonborn.esm";
		}

		std::string ArmorStem(RE::TESObjectARMO* a_armo)
		{
			for (std::uint32_t i = 0; i < a_armo->numKeywords; ++i) {
				auto* kw = a_armo->keywords ? a_armo->keywords[i] : nullptr;
				const char* eid = kw ? kw->GetFormEditorID() : nullptr;
				if (!eid || !*eid) continue;
				std::string s(eid);
				const auto p = s.find("ArmorMaterial");
				if (p == std::string::npos) continue;
				s = s.substr(p + 13);
				for (const char* suf : { "Light", "Heavy" }) {
					const std::string sf(suf);
					if (s.size() > sf.size() && s.compare(s.size() - sf.size(), sf.size(), sf) == 0) {
						s.resize(s.size() - sf.size());
						break;
					}
				}
				if (!s.empty()) return s;
			}
			return {};
		}

		std::string DesignKey(RE::TESObjectARMO* a_armo)
		{
			if (a_armo->armorAddons.empty() || !a_armo->armorAddons[0]) return std::format("{:08X}", a_armo->GetFormID());
			auto* aa = a_armo->armorAddons[0];
			const char* m = aa->bipedModels[RE::SEXES::kMale].GetModel();
			const char* f = aa->bipedModels[RE::SEXES::kFemale].GetModel();
			return ToLowerAscii(std::string(m ? m : "") + "|" + (f ? f : ""));
		}

		void ScanArmor()
		{
			g_armorGroups.clear();
			auto* dh = RE::TESDataHandler::GetSingleton();
			if (!dh) return;
			using Slot = RE::BGSBipedObjectForm::BipedObjectSlot;
			struct Pieces
			{
				std::vector<RE::TESObjectARMO*> body, head, hands, feet;
			};
			std::map<std::string, std::array<Pieces, 2>> by;   // stem -> [light, heavy]
			int seen = 0, kept = 0, noStem = 0;
			for (auto* armo : dh->GetFormArray<RE::TESObjectARMO>()) {
				if (!armo) continue;
				++seen;
				if (armo->formEnchanting || armo->templateArmor || (armo->formFlags & 0x4) != 0 || !IsVanillaPlugin(armo->GetFile(0))) continue;   // 0x4: Non-Playable (ARMO record flag)
				const bool heavy = armo->IsHeavyArmor();
				if (!heavy && !armo->IsLightArmor()) continue;
				const char* nm = armo->GetName();
				if (!nm || !*nm) continue;
				std::string stem = ArmorStem(armo);
				if (stem.empty()) {
					++noStem;
					if (!armo->HasPartOf(Slot::kBody)) continue;
					stem = std::string("(재질 키워드 없음) ") + nm;   // guild / unique sets without a material keyword: one group per cuirass name
				}
				auto& P = by[stem][heavy ? 1 : 0];
				if (armo->HasPartOf(Slot::kBody)) P.body.push_back(armo);
				else if (armo->HasPartOf(Slot::kHead) || armo->HasPartOf(Slot::kHair)) P.head.push_back(armo);
				else if (armo->HasPartOf(Slot::kHands)) P.hands.push_back(armo);
				else if (armo->HasPartOf(Slot::kFeet)) P.feet.push_back(armo);
				else continue;
				++kept;
			}
			for (auto& [stem, pc] : by) {
				ArmorGroup g;
				g.stem = stem;
				std::string sample;
				for (int h = 0; h < 2; ++h) {
					auto& P = pc[h];
					std::set<std::string> keys;
					int n = 0;
					for (auto* b : P.body) {
						if (!keys.insert(DesignKey(b)).second) continue;   // the same model again: not a new design
						ArmorDesign d;
						d.body = b;
						d.heavy = h == 1;
						d.head = P.head.empty() ? nullptr : P.head[n % P.head.size()];
						d.hands = P.hands.empty() ? nullptr : P.hands[n % P.hands.size()];
						d.feet = P.feet.empty() ? nullptr : P.feet[n % P.feet.size()];
						g.designs.push_back(d);
						if (sample.empty()) sample = b->GetName();
						++n;
					}
					(h == 1 ? g.heavy : g.light) = n;
				}
				if (g.designs.empty()) continue;
				g.label = std::format("{} - {} (경갑 {} · 중갑 {} -> 디자인 {})", stem, sample, g.light, g.heavy, g.designs.size());
				g_armorGroups.push_back(std::move(g));
			}
			g_armorScanned = true;
			std::size_t designs = 0;
			for (auto& g : g_armorGroups) designs += g.designs.size();
			logger::info("[ArmorTest] scanned {} armour records: {} vanilla light / heavy pieces kept, {} without a material keyword -> {} materials, {} cuirass designs",
				seen, kept, noStem, g_armorGroups.size(), designs);
			for (auto& g : g_armorGroups) {
				std::string list;
				for (auto& d : g.designs) list += std::format(" [{} '{}' {:08X}]", d.heavy ? "H" : "L", d.body->GetName(), d.body->GetFormID());
				logger::info("[ArmorTest]   {}:{}", g.stem, list);
			}
		}

		// a plain NPC of the race / sex in plain clothes would do - the armour is what is tested: Nord (Skyrim.esm 00013746), generic records first
		RE::Actor* SpawnArmorNpc(bool a_female, const RE::NiPoint3& a_pos, float a_faceYaw)
		{
			auto* player = RE::PlayerCharacter::GetSingleton();
			auto* dh = RE::TESDataHandler::GetSingleton();
			auto* race = RE::TESForm::LookupByID<RE::TESRace>(0x00013746);
			if (!player || !dh || !race) return nullptr;
			// plain generic records first, then templated ones (checked after the spawn), then unique ones (a copy, deleted with the test)
			static std::vector<RE::TESNPC*> pool[2][3];
			auto& PP = pool[a_female ? 1 : 0];
			if (PP[0].empty() && PP[1].empty() && PP[2].empty()) {
				for (auto* npc : dh->GetFormArray<RE::TESNPC>()) {
					if (!npc || npc->race != race || npc->IsSummonable()) continue;
					const bool tpl = npc->UsesTemplate();
					if (!tpl && npc->IsFemale() != a_female) continue;
					PP[npc->IsUnique() || npc->IsEssential() || npc->IsProtected() ? 2 : tpl ? 1 : 0].push_back(npc);
				}
			}
			static std::mt19937 rng{ std::random_device{}() };
			for (int tries = 0; tries < 30; ++tries) {
				auto& P = !PP[0].empty() && tries < 10 ? PP[0] : !PP[1].empty() && tries < 20 ? PP[1] : !PP[2].empty() ? PP[2] : !PP[0].empty() ? PP[0] : PP[1];
				if (P.empty()) break;
				auto* base = P[std::uniform_int_distribution<std::size_t>(0, P.size() - 1)(rng)];
				auto ref = player->PlaceObjectAtMe(base, false);
				SceneUtil::KeepCreated(ref.get(), "tester spawn");   // [v49h36] see SceneUtil "Created actors"
				auto* a = ref ? ref->As<RE::Actor>() : nullptr;
				if (!a) continue;
				auto* rb = a->GetActorBase();
				if (a->GetRace() != race || !rb || rb->IsFemale() != a_female || a->IsGhost()) {
					DisableDeleteLater(a);
					continue;
				}
				a->data.angle.z = a_faceYaw;
				a->SetPosition(a_pos, true);
				a->GetActorRuntimeData().boolFlags.reset(RE::Actor::BOOL_FLAGS::kEssential, RE::Actor::BOOL_FLAGS::kProtected);
				RunConsole("removefromallfactions", a);
				a->AsActorValueOwner()->SetActorValue(RE::ActorValue::kAggression, 0.0f);
				a->EnableAI(false);
				return a;
			}
			return nullptr;
		}

		void DressArmor(RE::Actor* a_actor, const ArmorDesign& a_d)
		{
			auto* mgr = RE::ActorEquipManager::GetSingleton();
			if (!a_actor || !mgr) return;
			RunConsole("removeallitems", a_actor);   // nothing of its own outfit left over the test set
			for (auto* p : { a_d.body, a_d.head, a_d.hands, a_d.feet }) {
				if (!p) continue;
				a_actor->AddObjectToContainer(p, nullptr, 1, nullptr);
				mgr->EquipObject(a_actor, p, nullptr, 1, nullptr, false, true, false, true);
			}
		}

		struct ArmorJob
		{
			ArmorDesign d;
			std::string stem;
			bool female{ false };
		};

		void ArmorStep(int a_run, std::shared_ptr<std::vector<ArmorJob>> a_jobs, std::size_t a_i, int a_plane, int a_paceMs, RE::NiPoint3 a_origin, float a_yaw)
		{
			if (a_run != g_armorRun.load()) return;
			if (a_i >= a_jobs->size()) {
				g_armorStatus = std::format("끝 - {}명 처리", a_jobs->size());
				logger::info("[ArmorTest] run {} done: {} NPCs", a_run, a_jobs->size());
				return;
			}
			const auto& job = (*a_jobs)[a_i];
			// 12 places in 3 rows of 4 in front of the player (the open side), used in turn
			const int k = static_cast<int>(a_i % 12), row = k / 4, col = k % 4;
			const RE::NiPoint3 fwd{ std::sin(a_yaw), std::cos(a_yaw), 0.0f }, side{ fwd.y, -fwd.x, 0.0f };
			const RE::NiPoint3 pos = a_origin + fwd * (230.0f + 150.0f * static_cast<float>(row)) + side * (130.0f * (static_cast<float>(col) - 1.5f));
			if (auto old = g_armorSlots[k].get()) {   // [+] a place used again (13th NPC on): the one that stood there goes first - corpses never pile up
				Splitter::Get().RemoveSplitOf(old.get());
				DisableDeleteLater(old.get());
			}
			g_armorSlots[k] = {};
			auto* a = SpawnArmorNpc(job.female, pos, a_yaw + 3.14159265f);
			const char* kPl[] = { "", "가로 분할", "세로 분할", "세로 자상", "가로 자상" };
			if (!a) {
				logger::info("[ArmorTest] {}/{} {} '{}': no {} Nord NPC could be spawned - skipped", a_i + 1, a_jobs->size(), job.stem, job.d.body->GetName(), job.female ? "female" : "male");
			} else {
				g_armorActors.push_back(a->GetHandle());
				g_armorSlots[k] = a->GetHandle();
				g_armorStatus = std::format("{}/{} {} '{}' ({}) {} - {}", a_i + 1, a_jobs->size(), job.stem, job.d.body->GetName(), job.d.heavy ? "중갑" : "경갑", job.female ? "여" : "남",
					kPl[std::clamp(a_plane, 1, 4)]);
				logger::info("[ArmorTest] {}/{} {} {} design '{}' {:08X} (helmet {}, gauntlets {}, boots {}) on {} NPC '{}' {:08X} -> {} in 1.8 s", a_i + 1, a_jobs->size(), job.stem,
					job.d.heavy ? "heavy" : "light", job.d.body->GetName(), job.d.body->GetFormID(), job.d.head ? job.d.head->GetName() : "-", job.d.hands ? job.d.hands->GetName() : "-",
					job.d.feet ? job.d.feet->GetName() : "-", job.female ? "female" : "male", a->GetDisplayFullName(), a->GetFormID(), kPl[std::clamp(a_plane, 1, 4)]);
				const auto h = a->GetHandle();
				const ArmorDesign d = job.d;
				Later(std::chrono::milliseconds(400), [h, d]() {   // dressed once its 3D is loading (an outfit put on at load would cover a set given before)
					if (auto p = h.get()) DressArmor(p.get(), d);
				});
				Later(std::chrono::milliseconds(1800), [h, d, a_plane, a_run]() {
					if (a_run != g_armorRun.load()) return;
					auto p = h.get();
					auto* x = p.get();
					if (!x || !x->Is3DLoaded()) {
						logger::info("[ArmorTest] the NPC has no 3D after 1.8 s - no cut");
						return;
					}
					auto* worn = x->GetWornArmor(RE::BGSBipedObjectForm::BipedObjectSlot::kBody);
					if (worn != d.body) {
						logger::info("[ArmorTest] {:08X} wears {} instead of '{}' - dressed again", x->GetFormID(), worn ? worn->GetName() : "nothing", d.body->GetName());
						DressArmor(x, d);
					}
					if (a_plane == 3 || a_plane == 4) {
						StabNow(x, a_plane == 4 ? 2 : 1);
						return;
					}
					Splitter::Get().ForcePlane(x->GetFormID(), a_plane);
					if (!SplitNow(x)) Splitter::Get().ForcePlane(x->GetFormID(), 0);
				});
			}
			Later(std::chrono::milliseconds(a_paceMs), [a_run, a_jobs, a_i, a_plane, a_paceMs, a_origin, a_yaw]() { ArmorStep(a_run, a_jobs, a_i + 1, a_plane, a_paceMs, a_origin, a_yaw); });
		}
	}

	std::vector<ArmorMaterialChoice> ArmorMaterials()
	{
		if (!g_armorScanned) ScanArmor();
		std::vector<ArmorMaterialChoice> out;
		for (auto& g : g_armorGroups) out.push_back({ g.stem, g.label, static_cast<int>(g.designs.size()) });
		return out;
	}

	std::string ArmorTestStatus() { return g_armorStatus; }

	void ArmorTestCancel()
	{
		++g_armorRun;
		g_armorActors.clear();
		g_armorSlots.fill({});
		g_armorStatus = "세이브 로드로 중단";
	}

	void ArmorTestClear()
	{
		++g_armorRun;
		int n = 0;
		for (auto& h : g_armorActors) {
			if (auto p = h.get()) {
				Splitter::Get().RemoveSplitOf(p.get());
				DisableDeleteLater(p.get());
				++n;
			}
		}
		g_armorActors.clear();
		g_armorSlots.fill({});
		g_armorStatus = std::format("정리됨 ({}명)", n);
		logger::info("[ArmorTest] cleared: {} test NPCs removed with their splits", n);
	}

	void ArmorTestStart(int a_material, int a_plane, int a_sexMode, int a_paceMs)
	{
		auto* player = RE::PlayerCharacter::GetSingleton();
		if (!player) return;
		if (!g_armorScanned) ScanArmor();
		ArmorTestClear();
		const int run = g_armorRun.load();
		auto jobs = std::make_shared<std::vector<ArmorJob>>();
		for (int gi = 0; gi < static_cast<int>(g_armorGroups.size()); ++gi) {
			if (a_material >= 0 && gi != a_material) continue;
			for (auto& d : g_armorGroups[gi].designs) {
				if (a_sexMode != 2) jobs->push_back({ d, g_armorGroups[gi].stem, false });
				if (a_sexMode != 1) jobs->push_back({ d, g_armorGroups[gi].stem, true });
			}
		}
		if (jobs->empty()) {
			g_armorStatus = "고른 재질에 갑옷이 없음";
			return;
		}
		const auto spot = FindOpenDirection(player);
		const float yaw = spot.ok ? spot.yaw : player->GetAngleZ();
		logger::info("[ArmorTest] run {}: {} ({} NPCs, {}, one every {} ms, cut {})", run,
			a_material >= 0 && a_material < static_cast<int>(g_armorGroups.size()) ? g_armorGroups[a_material].stem : std::string("every material"), jobs->size(),
			a_sexMode == 0 ? "male + female" : a_sexMode == 1 ? "male" : "female", a_paceMs, a_plane);
		RE::DebugNotification(std::format("BodySplit: 갑옷 테스트 {}명 - {:.1f}초에 1명씩", jobs->size(), a_paceMs / 1000.0f).c_str());
		ArmorStep(run, jobs, 0, std::clamp(a_plane, 1, 4), std::max(500, a_paceMs), player->GetPosition(), yaw);
	}

	bool IsPlayerHitTarget(RE::Actor* a_actor)
	{
		auto t = g_playerTarget.get();
		return a_actor && t && t.get() == a_actor;
	}

	// from the death event: the player's killing hit on the test NPC always splits the torso (no DF chance roll)
	void OnPlayerHitTargetDied(RE::Actor* a_victim, RE::Actor* a_killer)
	{
		std::string swing;
		if (auto* proc = a_killer ? a_killer->GetActorRuntimeData().currentProcess : nullptr; proc && proc->high && proc->high->attackData) {
			swing = proc->high->attackData->event.c_str();
			std::transform(swing.begin(), swing.end(), swing.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
		}
		logger::info("[Tester] player hit test NPC {:08X} killed by {:08X} (swing '{}') -> forced torso split", a_victim->GetFormID(),
			a_killer ? a_killer->GetFormID() : 0, swing);
		if (!Splitter::Get().TryQueue(a_victim, "player hit test", true, swing, false)) {
			RE::DebugNotification("BodySplit: 분할 불가 (로그 확인)");
		}
	}

	// [+ v11e 11/30] player test WITHOUT an attacker (user 10:45: with the bandit test PDA takes the killer and starts its bandit scene).
	// PDA (pdaPlayerScript.psc StartPDA) uses the killer, else the first living NPC within 1500 u (FindAllReferencesOfFormType(PlayerRef,
	// 43, 1500.0)); without one it only shows pda_NoAggressorPrompt, whose 2nd button "시체 감상 (아무 일 없음)" does nothing. So: our own
	// living test actors are removed, the player dies with no killer and is split. Other living NPCs nearby are never touched (they
	// belong to the player's world) - the test stops and names them instead.
	// [+ 12/01 05:30] actor census: every actor in the player's cell (or within a_radius outdoors) with where it comes from.
	// A ref id FFxxxxxx is a CREATED ref (PlaceAtMe / script spawn) - the base's plugin then names the mod that spawned it;
	// a plugin ref id names the plugin that placed it in the cell. Used after a load and by the self-death test.
	void LogNearbyActors(const char* a_why, float a_radius)
	{
		auto* pl = RE::PlayerCharacter::GetSingleton();
		auto* lists = RE::ProcessLists::GetSingleton();
		if (!pl || !lists) {
			return;
		}
		auto* cell = pl->GetParentCell();
		const bool interior = cell && cell->IsInteriorCell();
		std::set<RE::FormID> seen;
		int n = 0, living = 0, hostile = 0;
		std::string lines;
		auto scan = [&](RE::BSTArray<RE::ActorHandle>& a_arr, const char* a_tier) {
			for (auto& h : a_arr) {
				auto a = h.get();
				if (!a || a.get() == pl || !seen.insert(a->GetFormID()).second) {
					continue;
				}
				const float d = a->GetPosition().GetDistance(pl->GetPosition());
				if (interior ? a->GetParentCell() != cell : d > a_radius) {
					continue;
				}
				auto* base = a->GetActorBase();
				auto* bfile = base ? base->GetFile(0) : nullptr;
				auto* rfile = a->GetFile(0);
				const bool created = (a->GetFormID() >> 24) == 0xFF;
				const bool hos = a->IsHostileToActor(pl);
				auto t = a->GetActorRuntimeData().currentCombatTarget.get();
				const auto& p = a->GetPosition();
				++n;
				if (!a->IsDead() && !a->IsDisabled()) {
					++living;
					hostile += hos ? 1 : 0;
				}
				if (lines.size() < 6000) {
					lines += std::format("\n    {:08X} {} '{}' base {:08X} from {} | ref from {} | {}{}{}{} | target {} | pos ({:.0f},{:.0f},{:.0f}) r{:.0f} from origin, {:.0f} from player [{}]",
						a->GetFormID(), created ? "CREATED" : "placed", a->GetDisplayFullName(), base ? base->GetFormID() : 0,
						bfile ? bfile->GetFilename() : std::string_view("?"), created ? std::string_view("(save)") : (rfile ? rfile->GetFilename() : std::string_view("?")),
						a->IsDead() ? "dead" : "alive", a->IsDisabled() ? " disabled" : "", hos ? " HOSTILE" : "", a->IsInCombat() ? " in-combat" : "",
						t ? (t.get() == pl ? std::string("PLAYER") : std::format("{:08X}", t->GetFormID())) : std::string("-"), p.x, p.y, p.z,
						std::sqrt(p.x * p.x + p.y * p.y), d, a_tier);
				}
			}
		};
		scan(lists->highActorHandles, "high");
		scan(lists->middleHighActorHandles, "midhigh");
		scan(lists->middleLowActorHandles, "midlow");
		scan(lists->lowActorHandles, "low");
		logger::info("[Census] {}: cell '{}' {:08X} - {} actor(s), {} living, {} hostile to the player{}", a_why, cell ? cell->GetFormEditorID() : "", cell ? cell->GetFormID() : 0,
			n, living, hostile, lines);
		logger::info("[Census] {}: pinned actors back in the game: {}", a_why, SceneUtil::PinnedRevivedReport());   // [v49h48i]
	}

	// [+ 12/01 09:15] user 09:06 (photo 08:45): after an in-game reload that followed a player split the player stood with only arms,
	// upper chest and feet drawn although the pre-load restore logged "geometry restored". Measurement first: every visible shape of
	// the player (vertices / triangles / hidden), the dismember partitions that are off, and the world scale + position of the trunk /
	// leg bones - collapsed bones, culled partitions or a still-cut partition each leave a different trace here.
	void LogPlayerBody(const char* a_why)
	{
		auto* pl = RE::PlayerCharacter::GetSingleton();
		auto* root = pl ? pl->Get3D(false) : nullptr;
		if (!root) {
			logger::info("[PlayerBody] {}: no 3D", a_why);
			return;
		}
		std::string shapes;
		RE::BSVisit::TraverseScenegraphGeometries(root, [&](RE::BSGeometry* g) {
			auto& gd = g->GetGeometryRuntimeData();
			auto* sk = gd.skinInstance.get();
			auto* part = sk ? sk->skinPartition.get() : nullptr;
			std::uint32_t tris = 0, verts = 0, degen = 0;
			std::string bufs;
			if (part) {
				verts = part->vertexCount;
				for (std::uint32_t i = 0; i < part->numPartitions; ++i) {
					const auto& pp = part->partitions[i];
					tris += pp.triangles;
					for (std::uint32_t k = 0; pp.triList && k < pp.triangles; ++k) {
						const auto* t = pp.triList + k * 3;
						degen += (t[0] == t[1] && t[1] == t[2]);
					}
				}
				// [12/01 09:30] which skin partition / D3D buffers the shape draws with (an in-session reload drew only the kept half)
				const std::string nm = g->name.c_str();
				if (nm.find("Ovl") == std::string::npos && part->numPartitions > 0 && part->partitions[0].buffData) {
					bufs = std::format(" part {:p} vb {:p} ib {:p}", static_cast<const void*>(part), static_cast<const void*>(part->partitions[0].buffData->vertexBuffer),
						static_cast<const void*>(part->partitions[0].buffData->indexBuffer));
				}
			}
			std::string off;
			if (auto* dis = sk ? netimmerse_cast<RE::BSDismemberSkinInstance*>(sk) : nullptr) {
				auto& rd = dis->GetRuntimeData();
				for (std::int32_t i = 0; i < rd.numPartitions && rd.partitions; ++i) {
					if (!rd.partitions[i].editorVisible) off += std::format("{}{}", off.empty() ? "" : ",", rd.partitions[i].slot);
				}
			}
			bool culledUp = false;
			for (auto* p = g->parent; p; p = p->parent) culledUp |= p->GetAppCulled();
			if (shapes.size() < 9000) {
				shapes += std::format("\n    '{}' v{} t{}{}{}{}{}{}{}", g->name.c_str(), verts, tris, degen ? std::format(" degenerate {}", degen) : std::string{}, bufs, g->GetAppCulled() ? " HIDDEN" : "", culledUp ? " (parent hidden)" : "",
					off.empty() ? "" : " partitions off [" + off + "]", part ? "" : " (no partition)");
			}
			return RE::BSVisit::BSVisitControl::kContinue;
		});
		std::string bones;
		for (const char* b : { "NPC Root [Root]", "NPC COM [COM ]", "NPC Pelvis [Pelv]", "NPC Spine [Spn0]", "NPC Spine1 [Spn1]", "NPC Spine2 [Spn2]", "NPC L Thigh [LThg]",
				 "NPC L Calf [LClf]", "NPC L Foot [Lft ]", "NPC R Thigh [RThg]", "NPC R Foot [Rft ]", "NPC Head [Head]" }) {
			auto* n = root->GetObjectByName(b);
			if (!n) {
				bones += std::format(" {}=missing", b);
				continue;
			}
			const auto& w = n->world.translate;
			bones += std::format(" {}=s{:.2f}/w{:.2f} ({:.0f},{:.0f},{:.0f}){}", b, n->local.scale, n->world.scale, w.x, w.y, w.z, n->GetAppCulled() ? " HIDDEN" : "");
		}
		logger::info("[PlayerBody] {}: bones{} | shapes:{}", a_why, bones, shapes);
	}

	// after a load: the census at +1 / +5 / +12 s shows who was in the save and who a script spawns after the load
	void PostLoadCensus()
	{
		for (int sec : { 1, 5, 12 }) {
			Later(std::chrono::milliseconds(sec * 1000), [sec]() {
				// [12/01 09:50] body partitions rebuilt by another mod from a copy of our cut (in-session reload after a split):
				// the clean triangles go back (player + loaded actors that were split this session)
				std::string heal;
				auto healOne = [&](RE::Actor* a) {
					// [v43p 12/06 10:46] user: "without FHU the body that must be hidden beside the section shows". Log 10:40-10:42: splits #2 /
					// #3 / #4 came 11 s after a load, and this pass at load +12 s put the player's fresh cut back ('Body [Ovl0]' 17794 -> 0
					// degenerate, 3BA 17794 ...) - the whole body showed on the victim half; #1 (long after its load) kept its cut. An actor
					// split after the load (Splitter clears its lists at every load) carries OUR live cut, not a leftover: never healed.
					if (a && (Splitter::Get().IsSplitVictim(a->GetFormID()) || Splitter::Get().IsCopy(a->GetFormID()))) {
						heal += std::format(" {:08X}: split after the load - its cut is live, left alone", a->GetFormID());
						return;
					}
					if (auto* r = a ? SceneUtil::Body3D(a) : nullptr) {
						if (auto h = Geo::HealActor(a, r); !h.empty()) heal += std::format(" {:08X}:{}", a->GetFormID(), h);
					}
				};
				healOne(RE::PlayerCharacter::GetSingleton());
				if (auto* pl = RE::ProcessLists::GetSingleton()) {
					for (auto& h : pl->highActorHandles) {
						if (auto ap = h.get()) healOne(ap.get());
					}
				}
				logger::info("[Heal] load +{} s: {}", sec, heal.empty() ? "nothing to heal" : heal);
				LogNearbyActors(std::format("load +{} s", sec).c_str(), 4096.0f);
				if (sec != 12) LogPlayerBody(std::format("load +{} s", sec).c_str());
			});
		}
	}

	// [+ 12/01 12:55] user 12:14: "if the lower half later falls over sideways, is the surface recomputed?" - the half is rolled
	// about its own long axis (pelvis -> spine): a sideways push under the hips plus a spin round that axis, through the game's
	// rigid-body setters so a resting body wakes up
	void ToppleLower()
	{
		auto lo = Splitter::Get().LastLower().get();
		auto* root = lo ? lo->Get3D() : nullptr;
		if (!root) {
			RE::DebugNotification("BodySplit: 굴릴 하체가 없습니다 (먼저 분할하세요)");
			return;
		}
		auto pos = [&](const char* a_n) {
			auto* o = root->GetObjectByName(a_n);
			return o ? o->world.translate : RE::NiPoint3{};
		};
		RE::NiPoint3 axis = pos("NPC Spine [Spn0]") - pos("NPC Pelvis [Pelv]");
		if (axis.Length() < 0.1f) axis = pos("NPC Pelvis [Pelv]") - (pos("NPC L Calf [LClf]") + pos("NPC R Calf [RClf]")) * 0.5f;
		axis.z = 0.0f;
		if (axis.Length() < 0.1f) axis = { 1.0f, 0.0f, 0.0f };
		axis = axis / axis.Length();
		const RE::NiPoint3 side{ -axis.y, axis.x, 0.0f };
		static const std::vector<std::string> kBodies{ "NPC Pelvis [Pelv]", "NPC Spine [Spn0]", "NPC L Thigh [LThg]", "NPC R Thigh [RThg]" };
		const int n = SceneUtil::PushBodies(root, kBodies, side * 160.0f + RE::NiPoint3{ 0.0f, 0.0f, 120.0f }, axis * 6.0f);
		logger::info("[Topple] lower half {:08X}: {} bodies pushed sideways ({:+.2f},{:+.2f}) 160 u/s, up 120 u/s, spin 6 rad/s round the body axis ({:+.2f},{:+.2f})",
			lo->GetFormID(), n, side.x, side.y, axis.x, axis.y);
		RE::DebugNotification(n > 0 ? "BodySplit: 하체를 굴렸습니다" : "BodySplit: 하체 물리 몸체를 찾지 못했습니다");
	}

	// [+ 12/01 05:45] diagnosis for the white coat: hides / shows every organ shape ("BSF Organ") of the player and the actors
	// around (named "BSF_<file>.nif"), so only the coats (BSF_OrganCum / BSF_WallCum) stay on screen - shows directly whether a coat is drawn at all.
	void ToggleOrganHide()
	{
		static bool hidden = false;
		hidden = !hidden;
		int organs = 0, coats = 0;
		std::string halves;
		auto visit = [&](RE::NiAVObject* a_root) {
			if (!a_root) return;
			RE::BSVisit::TraverseScenegraphGeometries(a_root, [&](RE::BSGeometry* g) -> RE::BSVisit::BSVisitControl {
				const std::string_view n = g->name.c_str();
				// organ shapes are named "BSF_<file>.nif" when attached (GeometrySplit AttachOrgans; 05:46 run: "BSF Organ" matched 0)
				// [+ v43s] the skin-following organ halves too (their skin's bones are the 'BSF_SF_<organ>_<slot>' nodes) - test 12:58:
				// this toggle hid only the 6 whole organs, so it could not tell whether the patches under the breast are organ halves
				bool sfHalf = false;
				if (auto* sk = g->GetGeometryRuntimeData().skinInstance.get(); sk && sk->bones && sk->skinData && sk->skinData->bones > 0) {
					for (std::uint32_t b = 0; b < sk->skinData->bones && !sfHalf; ++b) {
						sfHalf = sk->bones[b] && std::string_view(sk->bones[b]->name.c_str()).starts_with("BSF_SF_");
					}
				}
				if ((n.starts_with("BSF_") && n.ends_with(".nif")) || sfHalf) {
					g->SetAppCulled(hidden);
					++organs;
					if (sfHalf && halves.size() < 600) halves += std::format(" '{}'", n);
				} else if (n == "BSF_OrganCum" || n == "BSF_WallCum") {
					++coats;
				}
				return RE::BSVisit::BSVisitControl::kContinue;
			});
		};
		std::set<RE::FormID> seen;
		if (auto* pl = RE::PlayerCharacter::GetSingleton()) {
			visit(pl->Get3D(false));
			visit(pl->Get3D(true));
			seen.insert(pl->GetFormID());
		}
		if (auto* lists = RE::ProcessLists::GetSingleton()) {
			for (auto& h : lists->highActorHandles) {
				if (auto a = h.get(); a && seen.insert(a->GetFormID()).second) {
					visit(a->Get3D());
				}
			}
		}
		logger::info("[Tester] organ shapes {} ({} shapes), coats on screen: {} | skin-following organ halves:{}", hidden ? "HIDDEN" : "shown", organs, coats, halves.empty() ? " none" : halves);
		RE::DebugNotification(std::format("BodySplit: 장기 {}개 {} / 흰색 코팅 {}개", organs, hidden ? "숨김" : "다시 표시", coats).c_str());
	}

	// [+ 12/01 14:15] the intestines (ropes spilling out of the cut) cover the organs behind them: hides / shows only them
	void ToggleBowelHide()
	{
		static bool hidden = false;
		hidden = !hidden;
		int n = 0;
		auto visit = [&](RE::NiAVObject* a_root) {
			if (!a_root) return;
			RE::BSVisit::TraverseScenegraphGeometries(a_root, [&](RE::BSGeometry* g) -> RE::BSVisit::BSVisitControl {
				const std::string_view nm = g->name.c_str();
				if (nm.starts_with("BSF_") && nm.ends_with(".nif") && nm.find("Intestine") != std::string_view::npos) {
					g->SetAppCulled(hidden);
					++n;
				}
				return RE::BSVisit::BSVisitControl::kContinue;
			});
		};
		std::set<RE::FormID> seen;
		if (auto* pl = RE::PlayerCharacter::GetSingleton()) {
			visit(pl->Get3D(false));
			visit(pl->Get3D(true));
			seen.insert(pl->GetFormID());
		}
		if (auto* lists = RE::ProcessLists::GetSingleton()) {
			for (auto& h : lists->highActorHandles) {
				if (auto a = h.get(); a && seen.insert(a->GetFormID()).second) visit(a->Get3D());
			}
		}
		logger::info("[Tester] intestine shapes {} ({} shapes)", hidden ? "HIDDEN" : "shown", n);
		RE::DebugNotification(std::format("BodySplit: 장 {}개 {}", n, hidden ? "숨김" : "다시 표시").c_str());
	}

	// [+ 12/01 08:30] FHU pool timeline after a test fill (+2 / +20 / +45 / +90 s): shows whether FHU itself lowers a pool before the split
	void TrackFhu(RE::Actor* a_actor)
	{
		if (!a_actor) return;
		const RE::ActorHandle h = a_actor->GetHandle();
		for (int sec : { 2, 20, 45, 90 }) {
			Later(std::chrono::milliseconds(sec * 1000), [h, sec]() {
				if (auto a = h.get()) Inflation::LogFhuPools(a.get(), std::format("fill +{} s", sec));
			});
		}
	}

	// ------------------------------------------------------------ [+ 12/03 v33o] bumpy test terrain (see Settings.h testTerrainPieces)
	namespace
	{
		std::vector<RE::ObjectRefHandle> g_terrain;
		float g_terrainTop = 0.0f;                          // highest piece top (object bounds), world z
		float g_terrainRing = 0.0f;                         // ring radius of the pile as built
		std::vector<std::pair<RE::NiPoint3, float>> g_terrainSpots;   // each piece: its place and the top its bounds promise

		struct TerrainPiece
		{
			RE::TESObjectSTAT* st{ nullptr };
			std::string model;
			RE::NiPoint3 lo, hi;
			RE::FormID material{ 0 };   // the static's directional material (snow / moss / ash laid on its upward faces), 0 = none
		};
		std::vector<TerrainPiece> FindStatics(const std::vector<std::string>& a_keys, std::size_t a_perKey)
		{
			std::vector<TerrainPiece> out;
			auto* dh = RE::TESDataHandler::GetSingleton();
			if (!dh) {
				return out;
			}
			std::vector<std::size_t> got(a_keys.size(), 0);
			for (auto* st : dh->GetFormArray<RE::TESObjectSTAT>()) {
				const char* m = st ? st->GetModel() : nullptr;
				if (!m || !*m) {
					continue;
				}
				const std::string low = ToLower(m);
				for (std::size_t k = 0; k < a_keys.size(); ++k) {
					if (got[k] >= a_perKey || low.find(a_keys[k]) == std::string::npos) {
						continue;
					}
					const auto& b = st->boundData;
					TerrainPiece p;
					p.st = st;
					p.model = m;
					p.lo = { static_cast<float>(b.boundMin.x), static_cast<float>(b.boundMin.y), static_cast<float>(b.boundMin.z) };
					p.hi = { static_cast<float>(b.boundMax.x), static_cast<float>(b.boundMax.y), static_cast<float>(b.boundMax.z) };
					p.material = st->data.materialObj ? st->data.materialObj->GetFormID() : 0;
					out.push_back(std::move(p));
					++got[k];
					break;
				}
			}
			return out;
		}
	}

	void LogTerrainCatalogue()
	{
		const auto keys = SplitList(Settings::Get().testTerrainCatalogue, true);
		const auto all = FindStatics(keys, 60);
		logger::info("[Terrain] catalogue: {} static(s) whose model name holds one of '{}' (size = object bounds, u):", all.size(), Settings::Get().testTerrainCatalogue);
		for (const auto& p : all) {
			logger::info("[Terrain]   {:08X} [{}] '{}' size {:.0f} x {:.0f} x {:.0f} (z {:.0f}..{:.0f}){}", p.st->GetFormID(),
				p.st->GetFile(0) ? p.st->GetFile(0)->GetFilename() : std::string_view("?"), p.model, p.hi.x - p.lo.x, p.hi.y - p.lo.y, p.hi.z - p.lo.z, p.lo.z, p.hi.z,
				p.material ? std::format(" directional material {:08X}", p.material) : std::string());
		}
		RE::DebugNotification(std::format("BodySplit: 지형 후보 {}개를 로그 [Terrain]에 남겼습니다", all.size()).c_str());
	}

	void ClearTestTerrain()
	{
		int n = 0;
		for (auto& h : g_terrain) {
			if (auto r = h.get()) {
				DisableDeleteLater(r.get());
				++n;
			}
		}
		g_terrain.clear();
		g_terrainSpots.clear();
		g_terrainTop = 0.0f;
		if (n > 0) {
			logger::info("[Terrain] {} test terrain piece(s) removed", n);
		}
	}

	int BuildTestTerrain(const RE::NiPoint3& a_centre)
	{
		ClearTestTerrain();
		const auto& cfg = Settings::Get();
		auto* player = RE::PlayerCharacter::GetSingleton();
		const auto want = SplitList(cfg.testTerrainPieces, true);
		std::vector<TerrainPiece> pieces;
		std::string missing;
		for (const auto& w : want) {
			// game 16:28: the first 'cavegdirtmound02' static found was drawn snow-white - several statics share one model and differ
			// in their directional material (snow / moss on the upward faces). The one without such a material is taken if there is one.
			auto f = FindStatics(std::vector<std::string>{ w }, 400);
			if (f.empty()) {
				missing += " " + w;
				continue;
			}
			auto it = std::find_if(f.begin(), f.end(), [](const TerrainPiece& a_p) { return a_p.material == 0; });
			pieces.push_back(it != f.end() ? *it : f.front());
		}
		if (player && pieces.empty()) {
			// none of the listed names exists in this load order: the first statics the catalogue names find, so there is ground at all
			pieces = FindStatics(SplitList(cfg.testTerrainCatalogue, true), 2);
			if (pieces.size() > 7) {
				pieces.resize(7);
			}
			logger::warn("[Terrain] none of Tester.sTestTerrainPieces '{}' found - {} catalogue static(s) used instead", cfg.testTerrainPieces, pieces.size());
		}
		if (!player || pieces.empty()) {
			logger::warn("[Terrain] no test terrain: none of Tester.sTestTerrainPieces '{}' is a static's model name here (see the catalogue button)", cfg.testTerrainPieces);
			RE::DebugNotification("BodySplit: 테스트 지형 조각을 찾지 못했습니다 (로그 [Terrain])");
			return 0;
		}
		float meanW = 0.0f;
		for (const auto& p : pieces) {
			meanW += 0.5f * ((p.hi.x - p.lo.x) + (p.hi.y - p.lo.y));
		}
		meanW /= static_cast<float>(pieces.size());
		g_terrainTop = a_centre.z;
		const int count = std::clamp(cfg.testTerrainCount, 1, 19);
		const float ring = std::max(40.0f, meanW * std::clamp(cfg.testTerrainSpacing, 0.1f, 2.0f));
		g_terrainRing = ring;
		std::string placedInfo;
		for (int i = 0; i < count; ++i) {
			const auto& p = pieces[static_cast<std::size_t>(i) % pieces.size()];
			const float h = std::max(1.0f, p.hi.z - p.lo.z);
			// slot 0 in the middle, 1..6 on a ring, 7.. on a second ring (golden-angle yaw so no two copies look alike)
			RE::NiPoint3 pos = a_centre;
			if (i > 0) {
				const int k = i <= 6 ? i - 1 : i - 7;
				const int n = i <= 6 ? std::min(6, count - 1) : std::max(1, count - 7);
				const float r = i <= 6 ? ring : ring * 1.9f;
				const float a = 6.28318f * static_cast<float>(k) / static_cast<float>(n) + (i <= 6 ? 0.0f : 0.26f);
				pos.x += std::cos(a) * r;
				pos.y += std::sin(a) * r;
			}
			pos.z = a_centre.z - p.lo.z - std::clamp(cfg.testTerrainSink, 0.0f, 0.95f) * h;
			auto ref = player->PlaceObjectAtMe(p.st, false);
			if (!ref) {
				continue;
			}
			// moved while disabled, then enabled: its 3D and its (fixed) collision are built where it is enabled. (Creation Kit wiki,
			// TranslateTo notes: for a static that is not a MoveableStatic "the collision box stays in place" when the reference is
			// moved.) Whether the pile is solid where it is drawn is measured, not assumed: the ray check 3 s later, log [Terrain].
			ref->Disable();
			ref->data.angle = RE::NiPoint3{ 0.0f, 0.0f, 2.39996f * static_cast<float>(i) };
			ref->SetPosition(pos);
			ref->Enable(false);
			g_terrain.push_back(ref->GetHandle());
			g_terrainTop = std::max(g_terrainTop, pos.z + p.hi.z);
			g_terrainSpots.emplace_back(pos, pos.z + p.hi.z);
			if (placedInfo.size() < 900) {
				placedInfo += std::format(" {} {:08X}{} at ({:.0f},{:.0f},{:.0f}) top z {:.0f}", std::filesystem::path(p.model).filename().string(), p.st->GetFormID(),
					p.material ? std::format(" (material {:08X})", p.material) : std::string(), pos.x, pos.y, pos.z, pos.z + p.hi.z);
			}
		}
		logger::info("[Terrain] test terrain: {} piece(s) round ({:.0f},{:.0f},{:.0f}), ring {:.0f} u (mean width {:.0f} u), sunk {:.0f}% |{}{}", g_terrain.size(),
			a_centre.x, a_centre.y, a_centre.z, ring, meanW, cfg.testTerrainSink * 100.0f, placedInfo, missing.empty() ? std::string() : " | not found:" + missing);
		return static_cast<int>(g_terrain.size());
	}

	void PlayerSelfDeathStage(int a_try);

	// [+ 12/01 05:30] user 05:21: the self-death test needs no NPC around; the test spot (the user's house) has 도로롱. The test now
	// moves the player to Unnamed Arena first (same MoveTo as the arena test) and continues there once the cell is loaded.
	void SelfDeathNow();

	void PlayerSelfDeathTest()
	{
		auto* player = RE::PlayerCharacter::GetSingleton();
		if (!player || player->IsDead()) {
			return;
		}
		// [v49h49r] user 17:55: no trip to the arena - the player dies and splits right where it stands. Only the bumpy test ground (built in
		// the arena) still goes the old way, when the player is in the arena already.
		if (!(g_testTerrain && InArena(player))) {
			ObserveStop();
			SpectateStop();
			if (auto* cam = RE::PlayerCamera::GetSingleton()) {
				cam->ForceThirdPerson();
			}
			logger::info("[Tester] player self-death test in place ({})", player->GetParentCell() ? player->GetParentCell()->GetFormEditorID() : "?");
			Later(300ms, []() { SelfDeathNow(); });   // the menu is closed by then
			return;
		}
		auto* marker = ArenaMarker();
		if (marker && !InArena(player)) {
			ObserveStop();
			SpectateStop();
			logger::info("[Tester] player self-death test: player not in the arena -> moved to Unnamed Arena first");
			RE::DebugNotification("BodySplit: 자체 사망 테스트 - 먼저 투기장으로 이동합니다");
			player->MoveTo(marker);
			Later(1500ms, []() { PlayerSelfDeathStage(0); });
			return;
		}
		PlayerSelfDeathStage(-1);
	}

	void PlayerSelfDeathStage(int a_try)
	{
		auto* player = RE::PlayerCharacter::GetSingleton();
		if (!player || player->IsDead()) {
			return;
		}
		if (a_try >= 0 && !InArena(player)) {
			if (a_try < 40) {
				Later(250ms, [a_try]() { PlayerSelfDeathStage(a_try + 1); });
			} else {
				RE::DebugNotification("BodySplit: 투기장 셀이 로드되지 않았습니다");
			}
			return;
		}
		LogNearbyActors("self-death test start", 3000.0f);
		ObserveStop();
		SpectateStop();
		ClearBandit();
		int removed = 0;
		if (auto v = g_victim.get(); v && !v->IsDead()) {
			DisableDeleteLater(v.get());
			g_victim = {};
			++removed;
		}
		if (auto t = g_playerTarget.get(); t && !t->IsDead()) {
			DisableDeleteLater(t.get());
			g_playerTarget = {};
			++removed;
		}
		for (auto& f : g_fighters) {
			if (auto a = f.h.get(); a && !a->IsDead()) {
				DisableDeleteLater(a.get());
				++removed;
			}
		}
		if (InArena(player)) {
			const RE::NiPoint3 flat{ kStands.x, kStands.y, 0.0f };
			const RE::NiPoint3 dir = flat * (-1.0f / flat.Length());
			RE::NiPoint3 floor = ArenaMeet();
			floor.z = 40.0f;
			// game 16:28: the middle of the middle mound is nearly level (5 x 5 rays: 11.5 u of height, tilt mean 9 deg; the lower half
			// lay on 4 deg). fTestTerrainStand: the test happens that share of the ring radius out, towards the first ring piece -
			// on the middle piece's flank, where the next piece begins (a slope and a seam between two meshes).
			if (g_testTerrain) {
				floor.x += g_terrainRing * std::clamp(Settings::Get().testTerrainStand, 0.0f, 1.5f);
			}
			// [+ 12/03 v33o] bumpy test terrain: piled up first (a_try -2 = it has had 3 s to load its 3D + collision), the player
			// is then put on top of whatever our own floor ray finds there
			if (g_testTerrain && a_try != -2) {
				RE::NiPoint3 c = ArenaMeet();
				// the arena floor's own height there, found once by a ray (kept: a later ray would hit the previous pile)
				static bool haveBase = false;
				static float baseZ = 0.0f;
				if (!haveBase) {
					RE::NiPoint3 hit{};
					std::string w;
					haveBase = g_terrain.empty() && SceneUtil::FloorBelow(player->GetParentCell(), RE::NiPoint3{ c.x, c.y, 60.0f }, 400.0f, hit, &w);
					baseZ = haveBase ? hit.z : 0.0f;
					logger::info("[Terrain] arena floor at the test spot ({:.0f},{:.0f}): z {:.1f} [{}]{}", c.x, c.y, baseZ, w, haveBase ? "" : " - NOT FOUND, 0 is used");
				}
				c.z = baseZ;
				if (BuildTestTerrain(c) > 0) {
					RE::DebugNotification("BodySplit: 테스트 지형을 쌓는 중 (3초)");
					Later(3000ms, []() { PlayerSelfDeathStage(-2); });
					return;
				}
			}
			if (g_testTerrain && !g_terrain.empty()) {
				// proof that the pile is solid where it is drawn: one ray down over every piece (what it hits, how far below the
				// top its bounds promise) and a 5 x 5 grid of rays over the middle (how bumpy / tilted the ground is there)
				auto* cell = player->GetParentCell();
				int solid = 0, loaded = 0;
				std::string each;
				for (std::size_t i = 0; i < g_terrainSpots.size(); ++i) {
					const auto& [at, topZ] = g_terrainSpots[i];
					auto r = i < g_terrain.size() ? g_terrain[i].get() : nullptr;
					loaded += r && r->Get3D() ? 1 : 0;
					RE::NiPoint3 hit{};
					std::string w;
					const bool ok = SceneUtil::FloorBelow(cell, RE::NiPoint3{ at.x, at.y, topZ + 30.0f }, topZ + 30.0f - at.z + 400.0f, hit, &w);
					const bool own = ok && r && w.find(std::format("{:08X}", r->GetFormID())) != std::string::npos;
					solid += own ? 1 : 0;
					if (each.size() < 900) {
						each += std::format(" #{} top {:.0f} ray z {:.0f} [{}]", i, topZ, ok ? hit.z : -9999.0f, w);
					}
				}
				float zLo = 1e9f, zHi = -1e9f, tiltHi = 0.0f, tiltSum = 0.0f;
				int rays = 0;
				for (int gy = -2; gy <= 2; ++gy) {
					for (int gx = -2; gx <= 2; ++gx) {
						RE::NiPoint3 hit{}, nn{ 0.0f, 0.0f, 1.0f };
						if (SceneUtil::FloorBelow(cell, RE::NiPoint3{ floor.x + 15.0f * gx, floor.y + 15.0f * gy, g_terrainTop + 30.0f }, g_terrainTop + 430.0f, hit, nullptr, &nn)) {
							const float tilt = std::acos(std::clamp(nn.z, -1.0f, 1.0f)) * 57.2958f;
							zLo = std::min(zLo, hit.z);
							zHi = std::max(zHi, hit.z);
							tiltHi = std::max(tiltHi, tilt);
							tiltSum += tilt;
							++rays;
						}
					}
				}
				logger::info("[Terrain] check 3 s after building: {}/{} pieces have their 3D, {}/{} are hit by a ray from above |{}", loaded, g_terrain.size(), solid, g_terrain.size(), each);
				logger::info("[Terrain] the ground at the test spot (5 x 5 rays, 60 x 60 u): height {:.1f}..{:.1f} (range {:.1f} u), tilt mean {:.0f} deg, max {:.0f} deg", zLo, zHi,
					rays ? zHi - zLo : 0.0f, rays ? tiltSum / static_cast<float>(rays) : 0.0f, tiltHi);
				RE::NiPoint3 top{};
				std::string why;
				if (SceneUtil::FloorBelow(cell, RE::NiPoint3{ floor.x, floor.y, g_terrainTop + 30.0f }, g_terrainTop + 430.0f, top, &why)) {
					floor.z = top.z + 6.0f;
				}
				logger::info("[Terrain] the player goes on top: ground at z {:.0f} [{}]", top.z, why);
			} else if (!g_testTerrain) {
				ClearTestTerrain();
			}
			player->data.angle.x = 0.0f;
			player->data.angle.z = std::atan2(dir.x, dir.y);
			player->SetPosition(floor, true);
		}
		if (auto* cam = RE::PlayerCamera::GetSingleton()) {
			cam->ForceThirdPerson();
		}
		logger::info("[Tester] player self-death test: {} living test actor(s) removed, death in 3.5 s (after their deferred delete)", removed);
		RE::DebugNotification("BodySplit: 플레이어 자체 사망 테스트 - 3.5초 뒤 사망 + 몸통 분할");
		Later(3500ms, []() { SelfDeathNow(); });
	}

	// [v49h49r] the death itself (in place, or after the arena set-up above)
	void SelfDeathNow()
	{
		{
			auto* pl = RE::PlayerCharacter::GetSingleton();
			if (!pl || pl->IsDead()) {
				return;
			}
			std::string nearList;
			int n = 0;
			if (auto* lists = RE::ProcessLists::GetSingleton()) {
				for (auto& h : lists->highActorHandles) {
					auto a = h.get();
					if (!a || a.get() == pl || a->IsDead() || a->IsDisabled() || a->IsDeleted()) {
						continue;
					}
					if (a->GetPosition().GetDistance(pl->GetPosition()) <= 1500.0f) {
						++n;
						if (nearList.size() < 300) {
							nearList += std::format(" {:08X} '{}'", a->GetFormID(), a->GetDisplayFullName());
						}
					}
				}
			}
			// [v49h49r] user's choice 17:55: warn and go on (it used to stop here) - PDA may take one of them as its aggressor
			if (n > 0) {
				logger::warn("[Tester] player self-death test: {} living NPC(s) within 1500 u - PDA may take one as its aggressor, going on:{}", n, nearList);
				LogNearbyActors("self-death test with NPCs near", 3000.0f);
				RE::DebugNotification(std::format("BodySplit: 주변 1500유닛에 살아 있는 NPC {}명 - PDA 장면이 시작될 수 있음", n).c_str());
			} else {
				logger::info("[Tester] player self-death test: no living NPC within 1500 u");
			}
			logger::info("[Tester] player self-death test: the player dies with no killer + split (button {})", g_selfPlane);
			// [+ 12/02 v32e] user 10:39: die and split in the air, then fall to the floor - the halves land in many poses (more data).
			// Skyrim gravity ~9.8 m/s2 x 70 u/m = 686 u/s2: 450..650 u = 1.15..1.38 s of fall, the split (~0.8 s) is done before landing.
			if (g_selfAirDrop) {
				static std::mt19937 rng{ std::random_device{}() };
				const float h = std::uniform_real_distribution<float>(450.0f, 650.0f)(rng);
				const float yaw = std::uniform_real_distribution<float>(-3.14159f, 3.14159f)(rng);
				RE::NiPoint3 p = pl->GetPosition();
				p.z += h;
				pl->data.angle.z = yaw;
				pl->SetPosition(p, true);
				logger::info("[Tester] air drop: raised {:.0f} u (yaw {:.0f} deg) - death + split in the air", h, yaw * 57.2958f);
			}
			if (g_selfPlane == 3 || g_selfPlane == 4) {   // [v45b] deep stab on the player's own body
				if (!Splitter::Get().QueueStab(pl, "player self stab", true, g_selfPlane == 4 ? 2 : 1, true)) {
					RE::DebugNotification("BodySplit: 플레이어 자상 불가 (로그 확인)");
				}
				pl->KillImpl(nullptr, 100000.0f, true, true);
				return;
			}
			Splitter::Get().ForcePlane(pl->GetFormID(), g_selfPlane);   // [v43d] the button pressed: 1 = horizontal, 2 = midline
			if (!Splitter::Get().TryQueue(pl, "player self test", true, std::string{}, true)) {
				Splitter::Get().ForcePlane(pl->GetFormID(), 0);
				RE::DebugNotification("BodySplit: 플레이어 분할 불가 (로그 확인)");
			}
			pl->KillImpl(nullptr, 100000.0f, true, true);
		}
	}

	void ClearFloorBlood()
	{
		std::uint32_t before = 0;
		const auto c0 = SceneUtil::DecalCounters(&before);
		const int n = SceneUtil::ClearFloorDecals();
		logger::info("[Tester] floor blood cleared: {} floor/wall decals hidden + expired (decal manager before: {})", n, c0);
		RE::DebugNotification(std::format("BodySplit: 바닥 혈흔 {}개 지움", n).c_str());
		// the game's own removal, checked a second later
		std::thread([]() {
			std::this_thread::sleep_for(1000ms);
			SKSE::GetTaskInterface()->AddTask([]() { logger::info("[Tester] floor blood +1s: decal manager {}", SceneUtil::DecalCounters()); });
		}).detach();
	}

	void ReplayLowerPool()
	{
		if (!Splitter::Get().ReplayLowerPool()) {
			RE::DebugNotification("BodySplit: 진행 중인 분할이 없습니다");
		}
	}
}

// ============================================================================ pages

namespace BSF::UI
{
	namespace IG = ImGuiMCP;

	namespace
	{
		std::mutex g_infoLock;
		std::string g_targetInfo = "-";
		std::vector<std::string> g_inspect;
		std::atomic<bool> g_infoPending{ false };
		bool g_autoScroll = true;

		// target info is gathered on the main thread, the page only shows the last result
		void RequestTargetInfo()
		{
			if (g_infoPending.exchange(true)) {
				return;
			}
			SKSE::GetTaskInterface()->AddTask([]() {
				std::string info = "대상 없음 - 콘솔(~)에서 NPC를 클릭하거나 조준하세요";
				if (auto* a = Tester::Target()) {
					auto* base = a->GetActorBase();
					auto* race = a->GetRace();
					info = std::format("{}  [{:08X}]  {}  종족:{}  {}  3D:{}", a->GetDisplayFullName(), a->GetFormID(),
						base && base->GetSex() == RE::SEX::kFemale ? "여성" : "남성", race ? race->GetFormEditorID() : "?",
						a->IsDead() ? "사망" : "생존", a->Get3D() ? "있음" : "없음");
				}
				std::lock_guard lk(g_infoLock);
				g_targetInfo = std::move(info);
				g_infoPending = false;
			});
		}

		void Task(std::function<void()> a_fn)
		{
			SKSE::GetTaskInterface()->AddTask(std::move(a_fn));
		}

		// [v49h49s] user 18:10 (easier to read): the help bubble wraps (it ran off the screen in one long line before)
		void Help(const char* a_text)
		{
			IG::SameLine();
			IG::TextColored({ 0.65f, 0.65f, 0.65f, 1.0f }, "(?)");
			if (IG::IsItemHovered() && IG::BeginTooltip()) {
				IG::PushTextWrapPos(IG::GetFontSize() * 34.0f);
				IG::TextUnformatted(a_text);
				IG::PopTextWrapPos();
				IG::EndTooltip();
			}
		}

		// [v49h49s] a grey note that wraps at the window's edge (IG::TextDisabled ran past it)
		void Note(const char* a_text)
		{
			IG::PushStyleColor(IG::ImGuiCol_Text, IG::ImVec4{ 0.62f, 0.62f, 0.62f, 1.0f });
			IG::PushTextWrapPos(0.0f);
			IG::TextUnformatted(a_text);
			IG::PopTextWrapPos();
			IG::PopStyleColor();
		}

		// [v49h49g] user 12/18 23:42 "설정을 변경해도 게임을 껐다 키면 초기 설정으로 다시 변해": the tester's values went to
		// BodySplitFramework_Tester.ini only through the save button (on 2 of the 5 pages) - a switch changed on page 1 (General.
		// bExcludePlayer -> false 23:37:04) was the INI's default again after the restart. Now every page writes the file by itself as soon
		// as a value differs from what was last written and no control is held (a slider is written once, on release, not every frame).
		void AutoSave()
		{
			static std::string s_last;
			static bool s_init = false;
			const std::string now = Settings::Get().TesterSnapshot();
			if (!s_init) {
				s_init = true;
				s_last = now;   // what the game started with (main INI + tester INI): nothing to write yet
				return;
			}
			if (now == s_last || IG::IsAnyItemActive()) {
				return;
			}
			if (Settings::Get().SaveTester()) {
				s_last = now;
				logger::info("[Tester] changed values saved by themselves (BodySplitFramework_Tester.ini) - they stay after a restart");
			}
		}

		void SaveButton()
		{
			IG::Separator();
			if (IG::Button("  INI에 저장 (테스터 값 유지)  ")) {
				const bool ok = Settings::Get().SaveTester();
				RE::DebugNotification(ok ? "BodySplit: 테스터 값 저장됨" : "BodySplit: 저장 실패");
			}
			Help("BodySplitFramework_Tester.ini에 저장합니다. 값을 바꾸면 자동으로도 저장됩니다 (v49h49g). 원본 INI와 주석은 그대로 두고, 다음 실행부터 이 값이 우선 적용됩니다. 파일을 지우면 원래 값으로 돌아갑니다.");
		}

		void ReportBox()
		{
			const auto rep = Splitter::Get().LastReport();
			if (!rep.empty()) {
				IG::Separator();
				IG::TextColored({ 0.55f, 0.9f, 1.0f, 1.0f }, "%s", "최근 결과");
				IG::TextWrapped("%s", rep.c_str());
			}
		}

		// ------------------------------------------------------------ 1. split test

		void __stdcall PageTest()
		{
			AutoSave();   // [v49h49g] (the previous frame's changes)
			RequestTargetInfo();
			auto& c = Settings::Get();
			// [v49h49s] user 18:10: same controls, easier to read - the switches moved to "2. 호환 설정", the dev toggles to "6. 개발 · 진단";
			// here the tests in the order they are used (the three used every time open, the rest folded)
			IG::TextColored({ 1.0f, 0.82f, 0.3f, 1.0f }, "플레이어 절단: %s   |   동료 절단: %s   |   PDA 연동: %s", c.excludePlayer ? "제외" : "허용", c.excludeFollowers ? "제외" : "허용", c.pdaBridge ? "켬" : "끔");
			Help("바꾸려면 '2. 호환 설정' 페이지에서 바꿉니다. 플레이어 테스트와 '피격 사망 시 분할 방식 고정'은 이 설정과 상관없이 플레이어를 나눕니다.");
			IG::Separator();
			IG::TextWrapped("%s", "실시간 분할 테스터입니다. 대상은 콘솔(~)에서 클릭한 NPC, 없으면 조준 중인 NPC입니다. 버튼을 누르고 메뉴를 닫으면 바로 실행됩니다.");
			IG::Separator();
			{
				std::lock_guard lk(g_infoLock);
				IG::Text("대상: %s", g_targetInfo.c_str());
			}
			IG::Text("진행 중 %d  /  유지 중인 분할 %d  (최대 %d, %.0f초 후 정리)", Splitter::Get().JobCount(), Splitter::Get().ActiveCount(), c.maxActiveSplits, c.cleanupSeconds);
			IG::Spacing();
			// [12/05 v43d] user 20:00: "테스트 기능 창이 너무 난잡하다" - the same controls, grouped: what is used every test is open at the
			// top, the rest folded below (nothing removed: every button / switch of v43c is still here and does the same thing)
			if (IG::CollapsingHeader("1. 분할 실행 · 정리 (콘솔 대상 / 가장 가까운 NPC)", IG::ImGuiTreeNodeFlags_DefaultOpen)) {
			if (IG::Button("  대상 지금 분할 (죽이고 상·하체로)  ", { 0, 34 })) {
				Task([]() { Tester::SplitNow(Tester::Target()); });
			}
			Help("판정 조건(강공격·확률·무기)은 건너뛰고 바로 분할합니다. 키보드 단축키: Home");
			IG::SameLine();
			if (IG::Button("  가장 가까운 NPC 분할  ", { 0, 34 })) {
				Task([]() { Tester::SplitNow(Tester::Nearest(3000.0f)); });
			}
			// [12/06 v45a] deep stab (dagger / bare hands): the belly's slit and the gut loops instead of a split
			if (IG::Button("  대상 세로 자상  ", { 0, 34 })) {
				Task([]() { Tester::StabNow(Tester::Target(), 1); });
			}
			IG::SameLine();
			if (IG::Button("  대상 가로 자상  ", { 0, 34 })) {
				Task([]() { Tester::StabNow(Tester::Target(), 2); });
			}
			IG::SameLine();
			if (IG::Button("  가장 가까운 NPC 깊은 자상  ", { 0, 34 })) {
				Task([]() { Tester::StabNow(Tester::Nearest(3000.0f)); });
			}
			IG::SameLine();
			if (IG::Button("깊은 자상 모두 닫기")) {
				Task([]() { Splitter::Get().ClearStabs(); });
			}
			IG::Text("깊은 자상 %d  |  %s", Splitter::Get().StabCount(), StabGuts::Get().Status().c_str());
			Help("단검·맨손 치명타와 같은 처리: 배 한가운데 세로 자상(Stab.fZ0~fZ1, 폭 Stab.fHalfWidth)이 열리고, 소장·대장 고리가 자상으로 빠져나옵니다. 배는 0, 내용물(소울젬 조각·흰 바닥 텍스처)은 분할과 같습니다. 로그: [Stab #] / [StabGut] / [Cut] STAB 줄.");
				{
					auto& c = Settings::Get();
					const int mode = c.sagittalChance >= 1.0f ? 2 : (c.sagittalBySwing ? 1 : 0);
					static const char* kLbl[] = { "세로 분할(정중시상): 끔", "세로 분할(정중시상): 세로 궤적일 때", "세로 분할(정중시상): 가로 궤적 외 모두" };
					if (IG::Button(kLbl[mode])) {
						const int next = (mode + 1) % 3;
						c.sagittalChance = next == 2 ? 1.0f : 0.0f;
						c.sagittalBySwing = next >= 1;
					}
				}
			Help("세로(정중시상) 분할 방식입니다. 끔 / 세로 궤적일 때(머리·목·가슴을 세로로 벤 공격만) / 가로 궤적 외 모두. 투기장·NPC 테스트·실전 모두에 적용됩니다. 플레이어 테스트는 아래 2번의 버튼이 따로 정합니다.");
			IG::Checkbox("세로 분할 시 투구류 해제 (바닥에 떨어짐)##sagHelmet", &Settings::Get().sagDropHelmet);
			Help("세로로 갈라지는 순간, 분할되는 대상이 쓰고 있던 머리 장비(투구·후드·모자·서클렛)를 벗겨 머리 위치에서 바닥으로 떨어뜨립니다. 반으로 갈린 투구가 머리에 씌워진 채 남지 않게 하는 옵션입니다. 떨어진 장비는 줍거나 루팅할 수 있고, 머리 단면은 투구 없이(머리카락 포함) 잘립니다. 가발처럼 머리카락 슬롯만 쓰는 장비와 Next-Gen 참수·고어 의상 조각은 벗기지 않습니다. INI: Sagittal.bDropHelmet. 로그: [Split #] sagittal: headgear 줄.");
			if (IG::Button("바닥 혈흔 모두 지우기")) {
				Task([]() { Tester::ClearFloorBlood(); });
			}
			IG::SameLine();
			if (IG::Button("하체 웅덩이 다시 (마지막 분할)")) {
				Task([]() { Tester::ReplayLowerPool(); });
			}
			Help("지우기: 지금 바닥·벽에 남아 있는 혈흔 데칼(피 웅덩이, 튄 피)을 한 번에 숨기고 게임이 바로 지우게 합니다. 몸에 묻은 피는 그대로입니다. 다시: 가장 최근 분할의 하체 밑에 웅덩이를 한 번 더 만듭니다. 바닥을 지운 뒤 누르면 웅덩이가 생기는지 바로 확인할 수 있고, 결과는 로그 [Pool] 줄에 남습니다.");
			if (IG::Button("분할 시체 모두 정리")) {
				Task([]() { Splitter::Get().ClearAll(); });
			}
			// [v49h50] user 12/20 11:57: the paint texture on an UNCUT body (the cut ruled out as the cause)
			IG::Separator();
			IG::Text("혈흔 칠 테스트 (멀쩡한 바디)");
			{
				auto paintTest = [](int a_side) {
					Task([a_side]() {
						RE::Actor* a = Tester::Target();
						if (!a) a = RE::PlayerCharacter::GetSingleton();
						const auto line = Geo::PaintTestIntact(a, a_side);
						logger::info("{}", line);
						RE::DebugNotification(a_side < 0 ? "BodySplit: 칠 테스트 지움" : (line.find("NOTHING") != std::string::npos ? "BodySplit: 칠 테스트 실패 (로그 [PaintTest])" : "BodySplit: 칠 테스트 완료 (로그 [PaintTest])"));
					});
				};
				if (IG::Button("  아래로 칠하기 (하체처럼)  ##painttest0")) paintTest(0);
				IG::SameLine();
				if (IG::Button("  위로 칠하기 (상체처럼)  ##painttest1")) paintTest(1);
				IG::SameLine();
				if (IG::Button("칠 테스트 지우기##painttestc")) paintTest(-1);
				IG::Checkbox("UV 시험 카드로 칠하기##paintdbg", &Settings::Get().paintDebugTexture);
				IG::SameLine();
				IG::Checkbox("텍스처 교체 시 기존 텍스처 비우기 (수정)##texclear", &Settings::Get().texSwapClear);
				IG::SliderFloat("칠 띠 길이##painttestlen", &Settings::Get().paintTestLength, 4.0f, 40.0f, "%.1f u");
			}
			Help("자르지 않은 몸(콘솔로 고른 NPC, 없으면 플레이어)의 허리(NPC Spine1 높이)를 한 바퀴 두르는 고리를 기준으로, 가로 단면 혈흔과 똑같은 방식(몸 복사본 + 고리 UV + 같은 셰이더 + 혈흔 칠 텍스처)으로 칠합니다. "
			     "절단 처리 없이 텍스처가 몸에 어떻게 입혀지는지만 봅니다. 'UV 시험 카드'를 켜면 각도(12색)와 깊이(줄무늬)가 보이는 시험 텍스처로 칠합니다. "
			     "'기존 텍스처 비우기'는 이번 수정입니다: 끄면 예전 방식(교체가 먹지 않던 방식)으로 칠해 비교할 수 있습니다. 결과는 로그 [PaintTest] 줄(텍스처 교체 전·후, 3초 뒤)에 남습니다.");
			}
			if (IG::CollapsingHeader("2. 플레이어 테스트 (지금 그 자리에서)", IG::ImGuiTreeNodeFlags_DefaultOpen)) {
			IG::TextColored({ 1.0f, 0.55f, 0.45f, 1.0f }, "%s", "지금 그 자리에서 즉시 사망 + 분할 (공격자 없음) - 단면을 골라서");
			if (IG::Button("  가로 단면 (상·하체)  ##selfH", { 0, 30 })) {
				Tester::g_selfPlane = 1;
				Task([]() { Tester::PlayerSelfDeathTest(); });
			}
			IG::SameLine();
			if (IG::Button("  세로 단면 (좌·우)  ##selfS", { 0, 30 })) {
				Tester::g_selfPlane = 2;
				Task([]() { Tester::PlayerSelfDeathTest(); });
			}
			// [v45b] user 19:03: the player's own body with the deep stab (the wound's wall / pocket / finish on the player's body)
			if (IG::Button("  세로 자상  ##selfStabV", { 0, 30 })) {
				Tester::g_selfPlane = 3;
				Task([]() { Tester::PlayerSelfDeathTest(); });
			}
			IG::SameLine();
			if (IG::Button("  가로 자상  ##selfStabH", { 0, 30 })) {
				Tester::g_selfPlane = 4;
				Task([]() { Tester::PlayerSelfDeathTest(); });
			}
Help("[v49h49r] 투기장으로 보내지 않고, 누르면 지금 서 있는 자리에서 바로 공격자 없이 사망 + 분할됩니다. 주변 1500유닛 안에 살아 있는 NPC가 있으면 PDA가 그 NPC를 가해자로 잡아 장면을 시작할 수 있다고 알림만 띄우고 그대로 진행합니다(로그에 이름 기록). 아래 '울퉁불퉁한 테스트 지형'은 투기장 안에 있을 때만 예전 방식(지형을 쌓고 3.5초 뒤)으로 진행됩니다.");
			IG::Checkbox("공중에서 사망·분할 후 낙하##airdrop", &Tester::g_selfAirDrop);
			IG::Checkbox("울퉁불퉁한 테스트 지형 위에서##terrain", &Tester::g_testTerrain);
			Help("자체 사망 테스트 자리에 게임 기본 바위·흙더미(Tester.sTestTerrainPieces)를 쌓아 울퉁불퉁하고 경사진 바닥을 만든 뒤 그 위에서 분할합니다. 임시 오브젝트라 다음 테스트나 '지형 지우기'로 사라집니다. 로그 [Terrain].");
			IG::SameLine();
			if (IG::Button("지형 후보 로그##terraincat")) {
				Task([]() { Tester::LogTerrainCatalogue(); });
			}
			IG::SameLine();
			if (IG::Button("지형 지우기##terrainclr")) {
				Task([]() { Tester::ClearTestTerrain(); });
			}
			IG::SameLine();
			if (IG::Button("지형 설정 다시 읽기##terrainini")) {
				Task([]() { Settings::Get().ReloadTestTerrain(); });
			}
			IG::Spacing();
			IG::TextColored({ 1.0f, 0.55f, 0.45f, 1.0f }, "%s", "피격 (공격자가 플레이어를 침)");
			{
				static const char* kAP[] = { "피격 단면: 타격 궤적대로", "피격 단면: 가로 고정 (상·하체)", "피격 단면: 세로 고정 (좌·우)" };
				if (IG::Button(kAP[std::clamp(Tester::g_attackPlane, 0, 2)])) {
					Tester::g_attackPlane = (Tester::g_attackPlane + 1) % 3;
				}
				Help("누를 때마다 바뀝니다. 타격 궤적대로 = 실전과 같은 판정(세로로 벤 머리·목·가슴 공격이면 좌·우, 그 밖은 상·하체). 고정을 고르면 이번 피격 분할만 그 단면으로 나뉩니다.");
			}
			if (IG::Button("  적대 경비병 소환 - 근접 (첫 타격 = 플레이어 즉사 + 몸통 분할)  ", { 0, 30 })) {
				Task([]() { Tester::SpawnBanditForPlayerTest(); });
			}
			Help("투기장 관람석에 있으면 먼저 플레이어를 경기장 바닥(3인칭)으로 내린 뒤, 플레이어 앞 400유닛에 쇠 검을 든 산적을 세웁니다. 산적의 첫 타격이 들어오면 플레이어가 즉사하고, 판정 조건과 상관없이 몸통(Spine1~Spine2)에서 상·하체로 나뉩니다. 3인칭에서 보세요.");
			if (IG::Button("크리처 (순환)##atk4")) {
				Task([]() { Tester::SpawnAttackerForPlayerTest(4); });
			}
			if (IG::Button("산적 지우기")) {
				Task([]() { Tester::ClearBandit(); });
			}
			IG::Text("산적: %s", Tester::BanditStatus().c_str());
			if (IG::Button(std::format("산적 무기: {}", Tester::BanditWeaponLabel()).c_str())) {
				Task([]() { Tester::CycleBanditWeaponMode(); });
			}
			Help("근접 무기만 씁니다(활·지팡이·마법 없음). '순환'은 산적을 부를 때마다 한손검 > 한손도끼 > 철퇴 > 단검 > 양손검 > 양손도끼 > 전투망치 순으로 바꿉니다. 누를 때마다 순환 / 한 가지 고정으로 바뀝니다.");
			}
			// [v49h49r] user 17:55: a death by an enemy's blow always splits the chosen way
			if (IG::CollapsingHeader("3. 피격 사망 시 분할 방식 고정", IG::ImGuiTreeNodeFlags_DefaultOpen)) {
				auto& fc = Settings::Get();
				if (IG::BeginCombo("분할 방식##fdcut", Tester::ForceDeathCutLabel(fc.testForceDeathCut))) {
					for (int i = 0; i <= 6; ++i) {
						if (IG::Selectable(Tester::ForceDeathCutLabel(i), fc.testForceDeathCut == i)) fc.testForceDeathCut = i;
					}
					IG::EndCombo();
				}
				Help("적의 타격에 죽으면(죽는 그 한 방) 타격 방향·분할 확률·DF 판정과 상관없이 여기서 고른 방식으로만 나뉩니다. 때린 적은 그대로 살해자가 되므로 PDA 같은 사망 후 연출은 실전처럼 이어집니다. 세로 분할을 고르면 대상이 맞는 동안 DF의 머리·팔다리 절단을 막아 세로 단면이 온전히 나오게 합니다. 고른 값은 테스터 INI에 저장되어 다음 실행에도 유지됩니다.");
				IG::TextUnformatted("대상:");
				IG::SameLine();
				IG::RadioButton("플레이어##fdwho", &fc.testForceDeathWho, 0);
				IG::SameLine();
				IG::RadioButton("NPC##fdwho", &fc.testForceDeathWho, 1);
				IG::SameLine();
				IG::RadioButton("둘 다##fdwho", &fc.testForceDeathWho, 2);
				if (fc.testForceDeathCut > 0 && fc.testForceDeathWho != 1 && fc.excludePlayer) {
					IG::TextColored({ 1.0f, 0.75f, 0.3f, 1.0f }, "%s", "참고: 플레이어 제외(General.bExcludePlayer)가 켜져 있어도 이 고정은 플레이어를 나눕니다");
				}
				SaveButton();
			}
			if (IG::CollapsingHeader("4. PDA 연동 테스트 (산적 소환 · 상체 후보 애니 미리보기)")) {
				// [v49h30] user 12/11 02:44: the self-death test kills with no killer on purpose (PDA starts nothing) - this one is the PDA test
				if (IG::Button("  PDA 연동 테스트: 산적 4명 소환 (첫 타격에 사망 + 상하 분할)  ", { 0, 30 })) {
					Task([]() { Tester::SpawnPdaTestBandit(1); });
				}
				// [v49h49] user 12/18 17:31
				if (IG::Button("  PDA 연동 테스트: 산적 4명 소환 (첫 타격에 사망 + 세로 분할 -> 꿰매서 합침)  ##pdasag", { 0, 30 })) {
					Task([]() { Tester::SpawnPdaTestBandit(2); });
				}
				Help("PDA는 플레이어를 죽인 가해자가 있어야 산적 이벤트를 시작합니다. '플레이어 자기 사망 테스트'는 PDA가 아무것도 시작하지 않도록 가해자 없이 죽이는 테스트라 PDA 연동 확인에는 쓸 수 없습니다. 이 버튼은 Skyrim.esm 산적 4명(무기 든 산적 1명 + 그 옆·뒤에 3명, 3명은 플레이어가 죽을 때까지 싸우지 않음)을 앞에 소환하고, 무기 든 산적의 첫 무기 타격에 플레이어가 그 산적을 가해자로 하여 죽고 상하로 분할됩니다. 산적들은 지우지 않고 PDA 장면에 남깁니다(다음 PDA 테스트 때 지움). 주변에 다른 NPC가 있어도 됩니다. 로그: [Tester] PDA test / [PDA] 줄.");
				// [v49h48t] user 12/18 09:41: the upper-half candidate animations, one by one in 3D
				IG::TextColored({ 1.0f, 0.82f, 0.3f, 1.0f }, "%s", "상체 후보 애니 3D 미리보기");
				if (IG::Button("  미리보기 시작 (노드 남녀 2명 소환 + 후보 목록)  ##pvstart", { 0, 30 })) {
					Task([]() { Tester::PreviewStart(); });
				}
				IG::SameLine();
				if (IG::Button("정리##pvclear")) {
					Task([]() { Tester::PreviewClear(); });
				}
				if (IG::Button("  < 이전  ##pvprev", { 0, 30 })) {
					Task([]() { PDABridge::SendPreview("prev", 0.0f); });
				}
				IG::SameLine();
				if (IG::Button("  다시  ##pvagain", { 0, 30 })) {
					Task([]() { PDABridge::SendPreview("replay", 0.0f); });
				}
				IG::SameLine();
				if (IG::Button("  다음 >  ##pvnext", { 0, 30 })) {
					Task([]() { PDABridge::SendPreview("next", 0.0f); });
				}
				IG::Text("지금: %s", PDABridge::PreviewStatus().c_str());
				Help("분할 상체 장면이 고를 후보와 똑같은 목록(INI PDA.sUpperPassiveTags 태그 순서, 구강만 / 질·애널 없음, 1:1, 제외 이름 빼고)을 만들어 노드 여성·남성 NPC로 하나씩 SexLab 장면을 재생합니다(여성이 분할 상체 자리). 분할 없이 온몸으로 보여 줍니다. 걸러낼 애니는 이름을 INI PDA.sUpperExcludeAnims에 넣습니다. 로그: [Preview] / [PDA] Preview 줄.");
			}
			if (IG::CollapsingHeader("5. 관찰 카메라")) {
			if (IG::Button("다음 각도 (End 키)")) {
				Task([]() { Tester::ObserveNext(); });
			}
			Help("게임 기본 자유 카메라(콘솔 tfc 1과 같음)를 켜고 시간을 멈춘 채, 마지막 분할의 상체·하체 단면을 정면·좌우·뒤·위 등 11가지 각도로 차례로 보여 줍니다. 다른 모드에 아무것도 걸지 않습니다.");
			IG::SameLine();
			if (IG::Button("관찰 끝")) {
				Task([]() { Tester::ObserveStop(); });
			}
			IG::SameLine();
			IG::SliderFloat("거리", &c.observeDistance, 30.0f, 200.0f, "%.0f");
			IG::Text("관찰: %s", Tester::ObserveStatus().c_str());
			}
			if (IG::CollapsingHeader("6. NPC 대상 테스트 (피격 · 직접 타격 · 1:1 투기장)")) {
			IG::Text("%s", "NPC 피격 테스트 대상:");
			IG::SameLine();
			if (IG::Button("여성 NPC")) {
				Task([]() { Tester::SpawnHitTestNpc(Tester::VictimKind::kFemale); });
			}
			IG::SameLine();
			if (IG::Button("남성 NPC")) {
				Task([]() { Tester::SpawnHitTestNpc(Tester::VictimKind::kMale); });
			}
			IG::SameLine();
			if (IG::Button("산적##victim")) {
				Task([]() { Tester::SpawnHitTestNpc(Tester::VictimKind::kBandit); });
			}
			IG::Text("%s", "실제 사망 테스트 (강제 사망 없음):");
			IG::SameLine();
			if (IG::Button("여성 NPC##real")) {
				Task([]() { Tester::SpawnRealKillNpc(Tester::VictimKind::kFemale); });
			}
			IG::SameLine();
			if (IG::Button("남성 NPC##real")) {
				Task([]() { Tester::SpawnRealKillNpc(Tester::VictimKind::kMale); });
			}
			Help("NPC 피격 테스트와 같은 배치지만 NPC 체력이 1이고, 테스터가 죽이지 않습니다.\n산적의 실제 타격으로 게임이 죽인 것이 확인된 뒤에 분할합니다.\n실제 사망에서 게임·Precision이 몸을 얼마나 미는지, 사망 모션 건너뛰기가 되는지 로그([HitPhys], [Hit])에 남습니다.");
			Help("Skyrim.esm의 일반 NPC(고유·필수·보호 NPC 제외) 중 무작위로 하나와 공격할 산적을 세웁니다. 주변을 광선으로 재서 벽이 없고 바닥이 있는 가장 넓은 방향에 300/470유닛 거리로 배치합니다. 산적은 무적(ghost), 1.5초 뒤 싸움이 저절로 시작됩니다. 산적의 첫 타격이 들어오면 게임이 NPC를 죽이고, 실제로 죽은 것이 확인된 뒤에만 몸통에서 나뉩니다.");
			IG::TextColored({ 1.0f, 0.55f, 0.45f, 1.0f }, "%s", "플레이어 직접 타격 테스트 (중립 NPC, 체력 1)");
			if (IG::Button("직접 타격: 여성 NPC")) {
				Task([]() { Tester::SpawnPlayerHitTarget(true); });
			}
			IG::SameLine();
			if (IG::Button("직접 타격: 남성 NPC")) {
				Task([]() { Tester::SpawnPlayerHitTarget(false); });
			}
			Help("플레이어 정면 160유닛(벽이 없는 가장 넓은 방향)에 중립 NPC를 세웁니다. 모든 세력에서 빼서(범죄·동료 반응 없음) 공격성 0, 체력 1이라 어떤 근접 공격이든 한 번에 죽습니다. 플레이어의 그 일격으로 죽으면 DF 확률과 상관없이 몸통이 상·하체로 분할됩니다. 웅덩이·사운드 확인용.");
			IG::TextColored({ 1.0f, 0.85f, 0.4f, 1.0f }, "%s", "투기장 테스트 (관중석 45도 시점, Unnamed Arena)");
			if (IG::Button("투기장: 여성 NPC")) {
				Task([]() { Tester::ArenaTest(Tester::VictimKind::kFemale); });
			}
			IG::SameLine();
			if (IG::Button("투기장: 남성 NPC")) {
				Task([]() { Tester::ArenaTest(Tester::VictimKind::kMale); });
			}
			IG::SameLine();
			if (IG::Button("투기장: 산적")) {
				Task([]() { Tester::ArenaTest(Tester::VictimKind::kBandit); });
			}
			IG::SameLine();
			if (IG::Button("관중석으로")) {
				Task([]() { Tester::ArenaToStands(); });
			}
			Help("설치된 'Unnamed Arena'(전투 모드 테스트용 빈 투기장)의 셀로 이동합니다. 원본 모드는 읽기만 하고 고치지 않습니다. 플레이어는 관중석 맨 앞줄(바닥에서 약 720 높이)에서 1인칭으로 45도 아래를 보고, 피해자와 산적은 화면 양쪽 끝(서로 1600유닛)에서 시작해 플레이어 바로 아래(약 840유닛 앞)에서 만나 싸웁니다. 카메라는 관중석 앞쪽에 고정되어 싸움(분할 후엔 두 반쪽)을 따라 고개를 돌립니다.");
			if (IG::Button("테스트 NPC 소환")) {
				Task([]() { Tester::SpawnTestNpc(Tester::Target()); });
			}
			Help("대상이 있으면 같은 NPC를, 없으면 리디아를 플레이어 앞에 세웁니다 (AI 꺼짐).");
			if (IG::Button("싸움 다시 시작")) {
				Task([]() { Tester::StartFight(); });
			}
			IG::SameLine();
			if (IG::Button("테스트 공간으로 이동 (QASmoke)")) {
				Task([]() { Tester::GoToTestHall(); });
			}
			Help("바닐라 개발용 테스트 공간(coc qasmoke)으로 이동합니다. 넓은 바닥에서 싸움과 분리를 한눈에 볼 수 있습니다.");
			IG::Text("테스트 NPC: %s", Tester::VictimStatus().c_str());
			}
			if (IG::CollapsingHeader("7. 종족별 분할 테스트 (소환 -> 분할)")) {
				static std::vector<Tester::RaceChoice> races;
				if (races.empty()) {
					races = Tester::RaceChoices();
					// Khajiit first (the arena never drew one) - the list is sorted by EditorID
					for (std::size_t i = 0; i < races.size(); ++i) {
						if (races[i].label.rfind("KhajiitRace", 0) == 0) {
							Tester::g_raceIdx = static_cast<int>(i);
							break;
						}
					}
				}
				if (races.empty()) {
					Note("플레이어블 종족 목록이 비어 있습니다");
				} else {
					Tester::g_raceIdx = std::clamp(Tester::g_raceIdx, 0, static_cast<int>(races.size()) - 1);
					IG::SetNextItemWidth(320.0f);
					if (IG::BeginCombo("종족##racepick", races[Tester::g_raceIdx].label.c_str())) {
						for (int i = 0; i < static_cast<int>(races.size()); ++i) {
							if (IG::Selectable(std::format("{}##race{}", races[i].label, i).c_str(), i == Tester::g_raceIdx)) {
								Tester::g_raceIdx = i;
							}
						}
						IG::EndCombo();
					}
					IG::SameLine();
					if (IG::Button(Tester::g_raceFemale ? "성별: 여##racesex" : "성별: 남##racesex")) {
						Tester::g_raceFemale = !Tester::g_raceFemale;
					}
					const auto rid = races[Tester::g_raceIdx].id;
					const bool fem = Tester::g_raceFemale;
					if (IG::Button("  소환 후 가로 분할 (상·하체)  ##raceH", { 0, 30 })) {
						Task([rid, fem]() { Tester::RaceSplitTest(rid, fem, 1); });
					}
					IG::SameLine();
					if (IG::Button("  소환 후 세로 분할 (좌·우)  ##raceS", { 0, 30 })) {
						Task([rid, fem]() { Tester::RaceSplitTest(rid, fem, 2); });
					}
					IG::SameLine();
					if (IG::Button("  소환 후 세로 자상  ##raceStab", { 0, 30 })) {
						Task([rid, fem]() { Tester::RaceSplitTest(rid, fem, 3); });
					}
					IG::SameLine();
					if (IG::Button("  소환 후 가로 자상  ##raceStabH", { 0, 30 })) {
						Task([rid, fem]() { Tester::RaceSplitTest(rid, fem, 4); });
					}
					IG::Text("최근: %s", Tester::RaceTestStatus().c_str());
					Help("고른 종족·성별의 NPC 하나를 플레이어 앞 200유닛(벽이 없는 쪽)에 세우고, 1.5초 뒤 고른 단면으로 바로 분할합니다. 모든 플러그인에서 찾고, 일반 NPC가 없으면 고유 NPC의 시험용 복사본을 씁니다(다음 테스트 때 지워짐). 세력에서 빼고 AI를 꺼서 아무도 싸우지 않습니다. 결과는 로그 [Tester] race test 줄.");
				}
			}
			// [v49h13 12/09] user 18:47 / 18:49: every vanilla light / heavy armour, by material, male and female
			if (IG::CollapsingHeader("8. 바닐라 갑옷 재질별 분할 테스트 (경갑·중갑, 남·여)")) {
				static std::vector<Tester::ArmorMaterialChoice> mats;
				if (mats.empty()) {
					mats = Tester::ArmorMaterials();
				}
				if (mats.empty()) {
					Note("바닐라 갑옷을 찾지 못했습니다 (로그 [ArmorTest])");
				} else {
					Tester::g_armorIdx = std::clamp(Tester::g_armorIdx, 0, static_cast<int>(mats.size()) - 1);
					IG::SetNextItemWidth(560.0f);
					if (IG::BeginCombo("재질##armormat", mats[Tester::g_armorIdx].label.c_str())) {
						for (int i = 0; i < static_cast<int>(mats.size()); ++i) {
							if (IG::Selectable(std::format("{}##armor{}", mats[i].label, i).c_str(), i == Tester::g_armorIdx)) {
								Tester::g_armorIdx = i;
							}
						}
						IG::EndCombo();
					}
					static const char* kAP[] = { "", "사망 시: 가로 분할 (상·하체)", "사망 시: 세로 분할 (좌·우)", "사망 시: 세로 자상", "사망 시: 가로 자상" };
					Tester::g_armorPlane = std::clamp(Tester::g_armorPlane, 1, 4);
					if (IG::Button(std::format("{}##armorplane", kAP[Tester::g_armorPlane]).c_str())) {
						Tester::g_armorPlane = Tester::g_armorPlane % 4 + 1;
					}
					IG::SameLine();
					static const char* kSx[] = { "성별: 남·여 둘 다", "성별: 남성만", "성별: 여성만" };
					if (IG::Button(std::format("{}##armorsex", kSx[std::clamp(Tester::g_armorSex, 0, 2)]).c_str())) {
						Tester::g_armorSex = (Tester::g_armorSex + 1) % 3;
					}
					IG::SameLine();
					IG::Checkbox("모든 재질 연속##armorall", &Tester::g_armorAll);
					IG::SetNextItemWidth(260.0f);
					IG::SliderFloat("한 명 간격 (초)##armorpace", &Tester::g_armorPace, 0.5f, 3.0f, "%.1f");
					const int mi = Tester::g_armorAll ? -1 : Tester::g_armorIdx;
					const int pl = Tester::g_armorPlane, sx = Tester::g_armorSex, pace = static_cast<int>(Tester::g_armorPace * 1000.0f);
					int count = 0;
					for (int i = 0; i < static_cast<int>(mats.size()); ++i) {
						if (mi < 0 || i == mi) count += mats[i].designs * (sx == 0 ? 2 : 1);
					}
					if (IG::Button(std::format("  갑옷 테스트 시작 ({}명)  ##armorgo", count).c_str(), { 0, 30 })) {
						Task([mi, pl, sx, pace]() { Tester::ArmorTestStart(mi, pl, sx, pace); });
					}
					IG::SameLine();
					if (IG::Button("정지·정리##armorclr")) {
						Task([]() { Tester::ArmorTestClear(); });
					}
					IG::Text("진행: %s", Tester::ArmorTestStatus().c_str());
					Help("고른 재질의 바닐라 갑옷(Skyrim.esm·Update·Dawnguard·HearthFires·Dragonborn, 마법부여·템플릿 없는 것)을 경갑·중갑 모두 모아, 흉갑 디자인(모델이 다른 것)마다 남·녀 노드 NPC를 하나씩 세웁니다. 투구·건틀릿·장화도 같은 재질에서 입힙니다. 한 명씩 정해진 간격(기본 1초)으로 플레이어 앞 열린 쪽 12자리에 세우고, 1.8초 뒤 고른 방식으로 죽입니다. 재질은 갑옷의 'ArmorMaterial...' 키워드로 나눕니다(스탈림 경갑·중갑 -> 한 재질, 디자인 2개 -> 4명). 재질 키워드가 없는 길드·고유 세트는 흉갑 이름별로 따로 나옵니다. 자리는 12개라 13번째부터는 그 자리에 있던 시체를 지우고 세웁니다. 로그 [ArmorTest] 줄에 재질별 디자인 목록과 각 NPC가 남습니다.");
				}
			}
			if (IG::CollapsingHeader("9. 투기장 10인 개인전")) {
			{
				// [+ 11/28 18:14 user] who fights: mixed / men only / women only
				static const char* kG[] = { "참가자: 혼성 (남5·여5)", "참가자: 남성만 10명", "참가자: 여성만 10명", "[v49] 참가자: 레벨드 산적 10명" };
				if (IG::Button(kG[std::clamp(Tester::BattleGender(), 0, 3)])) {
					Tester::SetBattleGender((Tester::BattleGender() + 1) % 4);
				}
				IG::SameLine();
				// [+ 06:29 user] every death in the battle splits the torso: many male / female samples per run
				if (IG::Button(std::format("사망 시: {}##battleforce", Tester::BattleForceLabel()).c_str())) {
					Tester::SetBattleForceMode(Tester::BattleForceMode() + 1);
				}
				Help("누를 때마다 바뀝니다: 끔 -> 강제 분할(타격이 가로/세로 결정) -> 강제 가로 -> 강제 세로 -> 강제 세로 자상 -> 강제 가로 자상 -> 무작위 (가로·세로·세로 자상·가로 자상 중 하나). 전투원이 죽을 때마다 DF 확률 없이 그대로 적용됩니다. 로그 [Battle].");
			}
			if (IG::Button("  투기장 10인 개인전 시작  ", { 0, 30 })) {
				Task([]() { Tester::Battle5v5(); });
			}
			IG::SameLine();
			if (IG::Button("전투 정리")) {
				Task([]() { Tester::BattleClear(); });
			}
			IG::SameLine();
			IG::Text("%s", Tester::BattleStatus().c_str());
			Help("투기장 바닥에 일반 근접 NPC 10명(왼쪽 버튼으로 혼성 남5·여5 / 남성만 / 여성만 선택, 마법사·유령·경비병·필수 NPC·Guro 고어 의상 제외)을 반지름 443 원형(옆 사람과 약 274 = 예전보다 1m 더 떨어짐)으로 세우고 전원이 서로 적인 개인전을 합니다. 무적·즉사 없이 실제 피해로 싸웁니다. 몸통 분할은 Dismembering Framework의 규칙(무기별 확률·정밀도, 타격 위치에 가장 가까운 부위)으로 몸통이 뽑혔을 때만 일어납니다. 각자 런타임 전용 팩션을 하나씩 가지고 서로만 적대하며, 플레이어는 어디에도 속하지 않아 중립입니다. 마지막 1명이 남으면 그 NPC는 바로 퇴장하므로, 그 뒤 플레이어가 시체를 베어도 공격받지 않습니다 (DF 규칙으로 시체도 절단). 판정 내역은 로그의 [DFRule] / [Battle] 줄에 남습니다. '사망 시 강제 상하체 분리'를 켜면 DF 규칙·확률과 관계없이 참가자가 죽을 때마다 몸통이 상·하체로 분리됩니다(테스트 데이터 수집용).");
			// [+ 12/04 v34e] the camera films the fight and afterwards every split by itself (no key needed while it runs)
			if (IG::Button(Tester::DirectorAuto() ? "자동 촬영 카메라: 켬" : "자동 촬영 카메라: 끔")) {
				Tester::SetDirectorAuto(!Tester::DirectorAuto());
			}
			Help("켜면 10인 개인전이 시작될 때 게임의 자유 카메라가 스스로 움직입니다: 싸우는 동안은 살아 있는 참가자들 주위를 천천히 돌고, 분할이 일어나면 3.5초 동안 그 분할을 가까이 비추고, 전투가 끝나면 유지 중인 모든 분할을 차례로(두 반쪽 주위 반 바퀴 -> 상체 단면 -> 하체 단면, 분할 하나에 8.5초) 보여준 뒤 스스로 끝납니다. 플레이어 몸은 촬영 동안만 숨깁니다. End 키(다음 각도)나 '관찰 끝', 세이브 로드로 언제든 멈춥니다.");
			IG::SameLine();
			if (IG::Button("분할 순회 촬영 (지금)")) {
				Task([]() { Tester::DirectorStart(true); });
			}
			Note(Settings::Get().testVictimRaces.empty() ? "참가 종족: 모든 플레이어블 종족 (Tester.sVictimRaces 로 좁힐 수 있음)" : std::format("참가 종족: {} (Tester.sVictimRaces)", Settings::Get().testVictimRaces).c_str());
			Note("여성 체형 무작위(OBody)는 별도 애드온 BodySplitFramework_OBodyRandom 으로 분리됨 (설치·활성화 시 그쪽 메뉴에서 설정)");
			}
			if (IG::CollapsingHeader("10. 배 팽창 · 장기 확인 테스트 (FHU · 소울젬 · CumFX)")) {
				// [v43g] 3D CumFX
				IG::TextColored({ 1.0f, 0.85f, 0.4f, 1.0f }, "%s", "3D CumFX 분출 (구강·질·애널 / 세로 단면)");
				IG::Text("%s", CumJet::Status().c_str());
				if (IG::Button("분출 줄기 모두 지우기##cumjetclr")) {
					Task([]() { CumJet::ClearAll(); });
				}
				Help("3D CumFX가 설치돼 있을 때만 동작합니다(그 모드의 줄기 메쉬·재질을 씀). 가로 분할: FILL HER UP 수치가 [CumFX] fMinFill 이상인 구멍(위쪽 반신은 입, 아래쪽은 질·애널)에서 울컥-쉼-울컥 하며 끊어서 나옵니다. 세로 분할: 위·자궁·직장 단면에서 짧고 굵게 한 번, 좌우 반신이 함께. 로그 [CumJet] 줄.");
			// [+ 12/01] the fill buttons can also act on the player (Tester::Target() never answers the player)
			static bool fillPlayer = false;
			IG::Checkbox("채우기 대상 = 플레이어", &fillPlayer);
			auto fillTarget = []() -> RE::Actor* {
				return fillPlayer ? static_cast<RE::Actor*>(RE::PlayerCharacter::GetSingleton()) : Tester::Target();
			};
			if (IG::Button("질(자궁) 가득")) {
				Task([fillTarget]() { Inflation::TestFill(fillTarget(), 1, -1.0f, 2.0f); Tester::TrackFhu(fillTarget()); });
			}
			IG::SameLine();
			if (IG::Button("항문(대장) 가득")) {
				Task([fillTarget]() { Inflation::TestFill(fillTarget(), 2, -1.0f, 2.0f); Tester::TrackFhu(fillTarget()); });
			}
			IG::SameLine();
			if (IG::Button("입(위) 가득")) {
				Task([fillTarget]() { Inflation::TestFill(fillTarget(), 3, -1.0f, 2.0f); Tester::TrackFhu(fillTarget()); });
			}
			// [+ 12/02 12:51] user: "how is the uterus cut with a half-inflated belly - test several belly sizes": vaginal pool to a
			// chosen share of the FHU pool (FHU's own InflateTo, the same call as the full button)
			{
				static float vagShare = 0.5f;
				IG::SetNextItemWidth(160.0f);
				IG::SliderFloat("##vagshare", &vagShare, 0.05f, 1.0f, "%.2f");
				IG::SameLine();
				if (IG::Button("질(자궁) 이 비율로 채우기")) {
					const float share = vagShare;
					Task([fillTarget, share]() {
						auto* t = fillTarget();
						if (!t) return;
						const auto f = Inflation::Get(t->GetFormID());
						const float pool = f.poolV > 0.0f ? f.poolV : Settings::Get().fhuPool;
						logger::info("[Inflation test] vaginal pool to {:.2f} of {:.1f} = {:.2f}", share, pool, share * pool);
						Inflation::TestFill(t, 1, share * pool, 2.0f);
						Tester::TrackFhu(t);
					});
				}
				Help("FILL HER UP 질 풀을 MCM 최대치의 이 비율만큼만 채웁니다(어중간한 배 팽창 테스트). 자궁 크기 = 세제곱근(1 + 63 x 비율) 배, 로그 [Inflation test] / [Cut] ... uterus.");
				}
				// [+ 12/03 v33k] user 12:07: womb, colon and stomach each filled to the same share of its own FHU pool - 20/40/60/80/100 %
				// [+ 12/03 v33m] user 13:19: the two versions of the comparison (white floor texture on / off) without restarting the game
				IG::Checkbox("유체 입자(물리) 사용 (끄면 바닥 텍스처만)##fluidparticles", &Settings::Get().fluidParticles);
				Help("끄면 FluidSuite 입자를 전혀 내보내지 않고 바닥 흰색 텍스처만 찍습니다(유체 물리 비용 0). 로그 [V31b] ... no particles / [FluidFloor] / [Fps].");
				IG::Checkbox("유체 바닥 흰색 텍스처 (끄면 미적용 버전)##fluidfloor", &Settings::Get().fluidFloorDecal);
				IG::Checkbox("흰색 텍스처를 작은 얼룩 여러 장으로 (이음매·굴곡 대응)##fluidblobs", &Settings::Get().fluidFloorBlobs);
				Help("켜면 웅덩이를 작은 얼룩 여러 장(Inflation.iFluidFloorBlobs)으로 만들어, 얼룩마다 자기 자리 바닥과 기울기에 맞춰 찍습니다. 끄면 v33m의 큰 텍스처 3장. 로그 [FluidFloor].");
				Help("분할 뒤 자궁·항문에서 정해진 양(Inflation.iFluidBudgetPerActor, 기본 1200입자를 부위 수로 균등 분배)만 한 번 분출하고, 그 자리 바닥에 흰색 유체 웅덩이 텍스처를 찍습니다. 끄면 텍스처 없이 입자만 나왔다가 사라집니다. 로그 [V31b] / [FluidFloor].");
				IG::Text("%s", "자궁·대장·위 같은 비율로:");
				for (int pc : { 20, 40, 60, 80, 100 }) {
					IG::SameLine();
					if (IG::Button(std::format("{}%##fill3_{}", pc, pc).c_str())) {
						const float share = pc / 100.0f;
						Task([fillTarget, share]() {
							auto* t = fillTarget();
							if (!t) return;
							const auto f = Inflation::Get(t->GetFormID());
							const float pv = f.poolV > 0.0f ? f.poolV : Settings::Get().fhuPool;
							const float po = f.poolO > 0.0f ? f.poolO : 2.0f;
							logger::info("[Inflation test] womb / colon / stomach each to {:.0f}%: vaginal {:.2f} of {:.1f}, anal {:.2f} of {:.1f}, oral {:.2f} of {:.1f}",
								share * 100.0f, share * pv, pv, share * pv, pv, share * po, po);
							// [fix 12/03 v33l] the 12:14 run sent the three InflateTo calls in one frame: FHU QueueActor put all three into the same free
							// alias (InflateThread01), the first clear() emptied it under the other two (Papyrus.0.log 12:14:45 "Cannot call
							// IsInFaction() on a None object", sr_inflateThread StartInflation) and every pool stayed 0.00. FHU also refuses a second
							// fill while inflaterAnimatingFaction is held for the 2 s inflate animation ("already animating") -> one call every 4 s.
							Inflation::TestFill(t, 1, share * pv, 2.0f);
							Tester::TrackFhu(t);
							std::thread([fillTarget, share, pv, po]() {
								std::this_thread::sleep_for(std::chrono::milliseconds(4000));
								SKSE::GetTaskInterface()->AddTask([fillTarget, share, pv]() {
									if (auto* t2 = fillTarget()) Inflation::TestFill(t2, 2, share * pv, 2.0f);
								});
								std::this_thread::sleep_for(std::chrono::milliseconds(4000));
								SKSE::GetTaskInterface()->AddTask([fillTarget, share, po]() {
									if (auto* t3 = fillTarget()) {
										// FluidSuite sr_inflateThread.psc:56 stores OralcumAmount = amount * 0.75 (12:22 run: asked 0.40, got 0.30) -> ask / 0.75
									Inflation::TestFill(t3, 3, share * po / 0.75f, 2.0f);  // no cap here: FHU itself clamps oralCum to its oral pool (12:43 run: capped ask 2.00 -> 1.50 of 1.60)
										Tester::TrackFhu(t3);
									}
								});
							}).detach();
						});
					}
				}
				Help("질(자궁)·항문(대장)·입(위)를 각자 FILL HER UP 풀(MCM 최대치)의 같은 비율로 4초 간격으로 차례대로 채웁니다(FHU는 동시에 넣으면 셋 다 실패). 버튼을 누르고 메뉴를 닫은 뒤 약 10초 기다리세요. FHU가 배 팽창 총량을 제한하면 실제 값은 분할 순간 로그 [FHU pools] at the split 줄에서 확인됩니다.");
			// [+ 12/01 05:15] Soul Gem Oven 4 driven through its own functions (dse_sgo_QuestDatabase_Main.ActorGemAdd / ActorGemClear)
			if (IG::Button("소울젬 오븐 가득")) {
				Task([fillTarget]() { Inflation::TestSgo(fillTarget(), 1.0f); });
			}
			IG::SameLine();
			if (IG::Button("소울젬 반")) {
				Task([fillTarget]() { Inflation::TestSgo(fillTarget(), 0.5f); });
			}
			IG::SameLine();
			if (IG::Button("소울젬 비우기")) {
				Task([fillTarget]() { Inflation::TestSgo(fillTarget(), 0.0f); });
			}
			if (IG::Button("장기 숨기기/보이기 (흰색 코팅만 확인)")) {
				Task([]() { Tester::ToggleOrganHide(); });
			}
			Help("분할된 몸의 장기 메쉬만 숨겨서 흰색 코팅(자궁·위·난소·하체 내벽)이 실제로 그려지는지 바로 확인합니다. 다시 누르면 장기가 돌아옵니다.");
			if (IG::Button("장 숨기기/보이기 (뒤쪽 장기 확인)")) {
				Task([]() { Tester::ToggleBowelHide(); });
			}
			Help("소장·대장 메쉬만 숨겨서 그 뒤에 있는 신장·췌장·비장·요근·방광·직장 등이 보이게 합니다. 다시 누르면 돌아옵니다.");
			if (IG::Button("하체 굴리기 (쓰러짐 수면 재계산 확인)")) {
				Task([]() { Tester::ToppleLower(); });
			}
			Help("마지막으로 분할된 하체를 옆으로 굴려 넘어뜨립니다. 열린 자궁의 내용물 수면이 새 중력 방향으로 다시 계산되고 다시 넘치는지 확인합니다 (로그 [Topple] / [UFluid]).");
			if (IG::Button("하체 단면 유체 다시")) {
				Task([]() { Splitter::Get().ReplayColon(0); });
			}
			IG::SameLine();
			if (IG::Button("비교: 하체 항문 GFO")) {
				Task([]() { Splitter::Get().ReplayColon(1); });
			}
			Help("FILL HER UP 자신의 함수(sr_inflateQuest.InflateTo)로 대상의 질·항문·입 풀을 MCM 최대치까지 채웁니다(2초에 걸쳐 배가 부풂). 채운 뒤 '대상 지금 분할'을 누르면 하체 배가 상체와 같게 나오는지, 위·자궁이 커지는지, 하체 단면에서 FluidSuite 유체(GFO 값)가 나오는지 확인할 수 있습니다. 결과는 로그 [Inflation] / [Colon] 줄에 남습니다.");
			}
			ReportBox();
		}

		// ------------------------------------------------------------ 2. compatibility (v49h49s: the switches from the top of page 1)

		void __stdcall PageCompat()
		{
			AutoSave();
			auto& c = Settings::Get();
			if (IG::CollapsingHeader("플레이어 · 동료 절단 제외", IG::ImGuiTreeNodeFlags_DefaultOpen)) {
				if (IG::Checkbox("플레이어는 이 모드로 절단하지 않음 (기본: 켜짐)##excludeplayer", &c.excludePlayer)) {
					logger::info("[Tester] General.bExcludePlayer -> {} ({})", c.excludePlayer, c.excludePlayer ? "the player is not cut" : "the player can be cut");
				}
				// [v46d] user 22:19: the same switch for followers (same compatibility reason)
				if (IG::Checkbox("동료(팔로워)도 이 모드로 절단하지 않음 (기본: 켜짐)##excludefollowers", &c.excludeFollowers)) {
					logger::info("[Tester] General.bExcludeFollowers -> {} ({})", c.excludeFollowers, c.excludeFollowers ? "followers are not cut" : "followers can be cut");
				}
				IG::TextWrapped("%s",
					"사망 후 엔딩 모드와 함께 쓸 때를 위한 옵션입니다. PDA는 아래 'PDA 연동'이 켜져 있으면 분할된 플레이어·동료를 받아서 그대로 진행하므로, "
					"PDA만 쓴다면 두 체크를 끄고 써도 됩니다. 연동 패치가 없는 다른 사망 후 엔딩 모드를 쓴다면 켜 두세요.");
				Note("켜짐 = 가로 분할·세로 분할·깊은 자상이 플레이어(동료)에게는 적용되지 않음 (다른 NPC는 그대로). "
					"Dismembering Framework의 팔·다리 절단과 Next-Gen Decapitations의 참수는 막지 않습니다. "
					"테스터 버튼(1. 분할 테스트 페이지)은 이 설정과 상관없이 직접 누를 때 동작합니다. "
					"바꾼 값은 자동으로 저장됩니다 (INI: [General] bExcludePlayer / bExcludeFollowers).");
			}
			if (IG::CollapsingHeader("PDA (Player Death Aftermath) 연동", IG::ImGuiTreeNodeFlags_DefaultOpen)) {
				// [v49h25] user 12/10 20:43: Player Death Aftermath compatibility for the horizontal split (needs the two switches above off)
				if (IG::Checkbox("PDA(Player Death Aftermath) 연동 (기본: 켜짐)##pdabridge", &c.pdaBridge)) {
					logger::info("[Tester] PDA.bEnable -> {}", c.pdaBridge);
				}
				Help("플레이어·동료가 상하로 분할된 채 PDA 장면이 시작되면(PDA_IsRunning = 1) 두 반쪽을 PDA에 넘깁니다. 이 모드의 물리 보정(래그돌 가드·충격/회전 제한·눕히기)과 하체 갑옷 동기화·정리는 그 쌍에서 손을 떼고, 절단면·장기·혈흔은 그대로 유지됩니다. 하체는 PDA의 잘린 머리처럼 따로 된 몸으로 PDA 장면에 들어갑니다. 위의 '플레이어/동료 절단하지 않음'을 꺼야 작동합니다. INI: PDA.bEnable. 로그: [PDA] 줄.");
				IG::Checkbox("산적 이벤트: 도입 선택창 없이 사망 판정 (엔딩은 직접 고름)##pdaforcedeath", &c.pdaForceDeath);
				Help("분할된 채 PDA 산적 이벤트에 들어가면 PDA가 참수된 플레이어에게 내리는 판정과 똑같이 진행합니다: 처형/팔기/되살리기 선택 없이 강간 장면 -> 말뚝 엔딩. 처음 장면(산적 이벤트 도입부)은 참수된 플레이어와 같은 길로 갑니다: \"끝까지 살려고 매달린다\" 선택창 없이 바로 장면, 처형 판정 없음(도입부 동안 큐레이터 모드 0·기절 확률 0). 도입부가 지나면 큐레이터 모드 1 - PDA·PDAGX 엔딩 선택창은 플레이어가 직접 고릅니다(v49h49z: 자동 응답 기능 삭제, 꼬챙이 엔딩을 고르면 이 모드의 상·하체 엔딩이 이어짐). 원래 큐레이터 값은 세이브에 보관했다가 이벤트가 끝나거나 다음 로드 때 되돌립니다. INI: PDA.bForceDeath.");
				IG::Checkbox("하체 별도 장면 (PDA 머리 방식)##pdalower", &c.pdaLowerScene);
				IG::SameLine();
				IG::Checkbox("태그 제한 (상체 구강 / 하체 질·애널)##pdatags", &c.pdaTagFilter);
				Help("하체 별도 장면: PDA가 상체(플레이어) 장면을 시작할 때마다 하체 복제본도 PDA의 함수(PrepareActors / startNecro, 제외 태그 Oral)로 다른 산적과의 장면에 넣습니다. 태그 제한: 상체는 구강 태그만 있는 애니(질·애널 없음), 하체는 질·애널 애니(구강 없음)만 쓰게 SexLab 스레드 훅이 다시 고릅니다. 우선순위(v49h32): 하체는 Necro 태그 애니 먼저, 상체는 Sleeping 태그 애니 먼저(Necro 애니는 다른 게 없을 때만). 상체에 맞는 구강 애니가 하나도 없으면 상체 장면은 생략됩니다. INI: PDA.bLowerScene / PDA.bTagFilter.");
				// [v49h34] user 12/11 12:15
				IG::Checkbox("꼬챙이 엔딩에서 상·하체 구분 (하체도 자기 꼬챙이)##pdahalves", &c.pdaEndingHalves);
				Help("이 모드가 꼬챙이 엔딩 선택창에 답하는 순간, 상체를 PDAGX의 '허리 절단 상체'로 등록합니다(PDAGX 기록 LED_BISECT). 그러면 PDAGX가 상체에 팔다리 절단 바디를 입히거나 팔·다리를 바닥에 떨어뜨리지 않습니다(Dismembering Framework 절단 기록이 있으면 그렇게 골랐음). 상체가 PDA 꼬챙이에 꿰이면 하체는 그 옆 자기 꼬챙이(자세 1Toast5)에 꿰고 혈흔을 입힙니다 - PDAGX의 '하체 꼬챙이' 옵션과 같은 자리·방식. 꼬챙이에 꿴 하체는 정리되지 않고 남습니다. INI: PDA.bEndingHalves. 로그: [PDA] stake ending 줄.");
				// [v49h33] user 12/11 11:59
				IG::Checkbox("상체는 1:1 장면만 (3인 이상 애니 제외)##pdapair", &c.pdaUpperPairOnly);
				Help("분할된 상체의 장면에서는 3인 이상용 애니메이션(인원 3명 이상, Threesome·Group·FMM 등 그룹 태그)을 고르지 않습니다. 그러려면 장면 인원이 2명이어야 하므로, 산적 이벤트 동안 PDA의 그룹 확률(PDA_GroupChance)을 0으로 두었다가 이벤트가 끝나면 원래 값으로 되돌립니다(세이브에도 보관). INI: PDA.bUpperPairOnly.");
				{   // [v49h32] user 12/11 10:54: head-stump animations are kept off a split upper half
					std::string ex;
					for (const auto& x : c.pdaUpperExcludeAnims) {
						ex += ex.empty() ? x : ", " + x;
					}
					IG::TextColored({ 0.65f, 0.65f, 0.65f, 1.0f }, "상체 제외 애니 (머리 절단용): %s", ex.empty() ? "(없음)" : ex.c_str());
					std::string ex2;   // [v49h35] both halves
					for (const auto& x : c.pdaExcludeAnims) {
						ex2 += ex2.empty() ? x : ", " + x;
					}
					IG::TextColored({ 0.65f, 0.65f, 0.65f, 1.0f }, "상·하체 공통 제외 애니 (소울젬 삽입 등): %s", ex2.empty() ? "(없음)" : ex2.c_str());
					Help("PDA의 머리 절단(목 단면) 메쉬에 맞춰 만든 애니메이션은 몸통이 통째로 있는 상체에 쓰면 어색하므로, 분할된 상체의 장면에서는 고르지 않습니다(하체·일반 장면은 그대로). 이름은 대소문자 무시, 정확히 일치. INI: PDA.sUpperExcludeAnims (쉼표로 구분, 게임 재시작 후 적용).");
				}
				// [v49h30] user 12/11 03:02 (answers: physics fall; bowel + stomach / liver)
				IG::Checkbox("PDA 감지 시 장기를 몸에서 떼어 바닥에 떨어뜨림 - 자궁만 남김 (기본: 켜짐)##pdadrop", &c.pdaDropOrgans);
				Help("PDA 장면에서 상·하체(또는 세로로 갈라진 좌·우 반쪽)에 달린 소장·대장과 장기들(INI PDA.sDropOrgans: 위·간·담낭·심장·폐·기관·식도·신장·비장·췌장·방광·직장)을 몸에서 떼어 그 자리 셀에 두고 물리로 바닥에 떨어뜨립니다. 자궁(나팔관·난소·질 포함)은 남고, 횡격막은 떨어뜨리지 않고 지웁니다(PDA.sDeleteOrgans). 대사·창 연출이 있으면 우리 창의 OK를 누른 뒤에 떨어집니다. 다시 잘려도 그 반쪽에 이 장기들이 다시 생기지 않습니다. INI: PDA.bDropOrgans. 로그: [OrganDrop] / [PDA] 줄.");
				// [v49h49t] user 18:14
				IG::Checkbox("세로 분할도 대사 -> 창 -> 장기 분리 뒤에 꿰매 합침 (기본: 켜짐)##pdasagfirst", &c.pdaSagEventFirst);
				Help("세로(좌·우)로 갈라진 채 PDA 산적 이벤트에 들어가면, 상·하체 분할과 같은 단계(장비를 다 벗긴 직후)에 가해자 대사 -> 우리 창이 나오고, OK를 누르면 장기(자궁만 남김)가 떨어진 뒤 두 반쪽을 하나로 꿰매 합칩니다. 대사·창 문구는 SKSE\\Plugins\\BodySplitFramework_PDAEvent_Sagittal.txt 에 따로 씁니다(상·하체용 파일과 같은 형식). 끄면 예전처럼 PDA 장면이 시작되자마자 합칩니다. INI: PDA.bSagittalEventFirst / fSagittalJoinWait.");
				Note(PDABridge::Status().c_str());
				Note("PDA 연동 테스트 버튼: '1. 분할 테스트 > 4. PDA 연동 테스트'");
			}
			if (IG::CollapsingHeader("혈흔 웅덩이 · 사망 연출 (DBF · 레그돌 · EBT 경련)", IG::ImGuiTreeNodeFlags_DefaultOpen)) {
				// [v49h28] user 12/10 23:31: Dynamic Bloodpool Framework pools in place of the EBT impact pools
				if (IG::Checkbox("Dynamic Bloodpool Framework 혈흔 웅덩이 사용 (기본: 켜짐)##dbfpool", &c.dbfPool)) {
					logger::info("[Tester] Blood.bDbfPool -> {}", c.dbfPool);
				}
				Help("DBF가 설치돼 있으면 상·하체 단면 앞 바닥의 웅덩이를 EBT 충격 데칼(16+3장) 대신 DBF 메쉬 웅덩이 1개로 만듭니다. 데칼을 쓰지 않아 데칼 한도에 영향이 없습니다. DBF나 프로필(BSF_Cut, Sanguine Symphony 텍스처 사용)이 없으면 예전 EBT 웅덩이로 돌아갑니다. INI: Blood.bDbfPool / sDbfProfile / fDbfScale / fDbfDurationMult / iDbfPoolsPerCut. 로그: [DBF] 줄. (이 체크는 이번 실행에만 적용 - 저장은 INI)");
				Note(DBFLink::Status().c_str());
				Note(FrameProbe::Status().c_str());   // [v49h29] last [Frame] window
				// [v49h48o] user 12/17 05:31: death animation mods -> the game's ragdoll death along the blow
				if (IG::Checkbox("사망 모션 모드 미적용 - 레그돌로 쓰러짐 (기본: 꺼짐, 시험 중)##ragdeath", &c.ragdollDeaths)) {
					Task([]() { ModGuards::ApplyRagdollDeaths(); });
					logger::info("[Tester] Physics.bRagdollDeaths -> {}", c.ragdollDeaths);
				}
				Help("켜면 Random Death Animation(100AnimDeath.esp)·Underdog - Death Animations·Female Death Animation의 사망 모션 대신, 플레이어를 뺀 모든 NPC가 게임 원래의 레그돌 사망으로 쓰러집니다. 그 모드들의 파일은 건드리지 않고 게임 메모리 안의 'Ragdoll' 사망 조건만 바꾸며, 끄면 원래 조건으로 바로 돌아갑니다. 12/17 투기장 시험에서 켰을 때 분할 반신이 몇 분간 바닥을 기어다니는 문제가 나와 기본은 꺼짐입니다(원인 조사 중). 로그: [RagdollDeath], [RagWatch].");
				IG::Checkbox("근접 무기로 죽으면 타격 방향으로 밀려 쓰러짐 (기본: 켜짐)##ragpush", &c.ragdollDeathPush);
				Help("분할되지 않은 사망에도 분할 때와 같은 타격 운동량(칼날 속도 x 무기 무게, Precision 타격 방향)을 레그돌에 줍니다. 활·마법은 밀지 않습니다. 로그: [DeathPush].");
				// [v46e] EBT spasm: on = this mod keeps EBT's spasm chances at 0; off = the values from before are given back at once
				if (IG::Checkbox("Enhanced Blood Textures 사후 경련 끄기 (기본: 켜짐)##ebtspasmoff", &c.disableEbtSpasm)) {
					const bool on = c.disableEbtSpasm;
					Task([on]() {
						if (on) {
							Tester::EbtSpasmDisablePermanent();
						} else {
							Tester::EbtSpasmRestore();
						}
					});
					logger::info("[Tester] Compat.bDisableEbtSpasm -> {}", c.disableEbtSpasm);
				}
				Help("EBT 사후 경련은 분할된 몸을 튕겨 내므로 기본으로 끕니다. 모드를 지우기 전에 이 체크를 해제하면 EBT 원래 확률로 돌아갑니다. INI: Compat.bDisableEbtSpasm.");
			}
			if (IG::CollapsingHeader("배 팽창 (FILL HER UP · 소울젬 오븐)")) {
			// [+ 12/01 14:35] belly governor (user 14:29): upper half calmed / belly cap - applied on the next split (and every 0.5 s while it lives)
			{
				auto& gc = Settings::Get();
				// [v44b] user 16:39: both halves flat (sections / organs as made), the fill only comes out (CumFX, white floor, gem fragments)
				IG::Checkbox("분할된 두 반신 배 0 (내용물만 배출 - 가로·세로 공통)", &gc.flatHalves);
				Help("켜면 FILL HER UP·소울젬 오븐으로 부푼 배가 분할 순간 두 반신 모두 0으로 돌아가고, 단면·장기는 원래 만든 메쉬 그대로 나옵니다. 내용물은 3D CumFX 분출·흰색 바닥 텍스처·소울젬 파편으로만 나옵니다. 다음 분할부터 적용.");
				IG::Checkbox("상체 배 가라앉히기", &gc.upperBellyCalm);
				IG::SameLine();
				IG::SliderFloat("상체에 남길 배 비율##belly", &gc.upperBellyKeep, 0.0f, 1.0f, "%.2f");
				// [+ v43m 12/06 01:19] user: FHU + Soul Gem Oven both at max -> the belly far too big
				static const char* capModes[] = { "끔", "소울젬 오븐 최대 레벨 기준", "직접 정한 값" };
				bool capChanged = false;
				capChanged |= IG::Combo("배 팽창 최대치 기준##bellycap", &gc.bellyCapMode, capModes, 3);
				if (gc.bellyCapMode == 1) {
					capChanged |= IG::SliderFloat("소울젬 오븐 최대치의 몇 배까지##bellycap", &gc.bellyCapScale, 0.3f, 2.0f, "%.2f");
				} else if (gc.bellyCapMode == 2) {
					capChanged |= IG::SliderFloat("배 모프 최대치 (모든 모드 합계)##bellycap", &gc.bellyMorphCap, 0.1f, 3.0f, "%.2f");
				}
				capChanged |= IG::SliderFloat("최대치 근처 부드럽게 (0=딱 멈춤)##bellycap", &gc.bellyCapSoft, 0.0f, 0.5f, "%.2f");
				capChanged |= IG::Checkbox("살아 있는 캐릭터에 항상 적용##bellycap", &gc.bellyCapAlways);
				IG::SameLine();
				capChanged |= IG::Checkbox("플레이어##bellycap", &gc.bellyCapPlayer);
				IG::SameLine();
				capChanged |= IG::Checkbox("NPC##bellycap", &gc.bellyCapNPC);
				capChanged |= IG::Checkbox("절단면 자궁도 최대치에 맞춤##bellycap", &gc.bellyCapUterus);
				if (capChanged) {
					Task([]() { Inflation::ResetBellyCap(); });
				}
				IG::Text("현재 최대치: 배 모프 %.2f (소울젬 오븐 최대 레벨 = %.2f)", Inflation::MorphCap(), Inflation::SgoBellyMax());
			}
			Help("상체 배 가라앉히기: 분할할 때 상체(원래 캐릭터)의 배 팽창(FHU·소울젬 오븐 모프, NPC Belly 크기)을 이 비율만 남기고 줄입니다. 0 = 평평, 1 = 그대로. 하체는 배가 그대로 남습니다. 배 팽창 최대치: FILL HER UP·소울젬 오븐 등 여러 모드의 배 모프 합계가 이 값을 넘지 않게 합니다. '소울젬 오븐 최대 레벨 기준'은 소울젬 오븐 설정(Custom.json -> Default.json의 PregnancyBellycap, Gems 슬라이더 Max)에서 읽은 최대 배 크기 x 배율입니다. 다른 모드의 값은 건드리지 않고 이 모드 전용 키로만 빼서 맞추며, 끄면 그 키를 지워 원래 배로 돌아옵니다. 로그 [BellyGov] / [BellyCap].");
			}
			SaveButton();
			ReportBox();
		}

		// ------------------------------------------------------------ 6. dev / diagnostics (v49h49s)

		void __stdcall PageDev()
		{
			AutoSave();
			auto& c = Settings::Get();
			(void)c;
			Note("개발 중에 쓰던 A/B 비교 토글과 진단 도구입니다. 평소 플레이·테스트에는 쓰지 않아도 됩니다.");
			// [v49 test build] user 12/07 20:59: bug reports from a friend's game (1 copy of another sex, 2 a whole head falls off a midline
			// split, 3 the cut's rim glares / vanishes) + plan B for the gut
			if (IG::CollapsingHeader("[v49 테스트] 버그 제보 확인 · 장 고정(B안)", IG::ImGuiTreeNodeFlags_DefaultOpen)) {
				auto& vc = Settings::Get();
				Note("1·2번: '1. 분할 테스트 > 9. 투기장 10인 개인전'에서 참가자를 '레벨드 산적 10명', 사망 시를 '강제 세로 분할'로 두고 시작");
				if (IG::Button("플레이어 테스트 장비 (데이드릭 갑옷 + 대검, 체력 회복)##v49gear")) {
					Task([]() { Tester::GearUpPlayer(); });
				}
				Help("산적이 플레이어를 공격해도 버티고 바로 처치할 수 있게 데이드릭 갑옷·장화·건틀릿·투구와 데이드릭 대검을 넣고 바로 장착합니다. 이미 가지고 있으면 장착만 합니다. 누를 때마다 체력도 가득 채웁니다.");
				if (IG::Button(vc.guardNGD ? "Next-Gen 머리 분리 막기: 켬 (정상)##v49ngd" : "Next-Gen 머리 분리 막기: 끔 (친구 환경 재현)##v49ngd")) {
					vc.guardNGD = !vc.guardNGD;
					logger::info("[ModGuard] tester: Next-Gen guard {}", vc.guardNGD ? "ON" : "OFF (as on a different Next-Gen build: the guard is not installed there)");
				}
				Help("끄면 세로로 갈린 몸에도 Next-Gen이 머리를 자릅니다. 친구분 Next-Gen 버전이 달라서 막는 장치가 켜지지 않았을 때와 같은 상태입니다. 게임 시작 때 장치가 설치된 경우에만 바뀝니다 (로그 [ModGuard] ... guarded).");
				IG::Text("사본 점검 [CopyCheck]: %s | 화면 알림: %s", vc.copyCheck ? "켬" : "끔", vc.copyCheckNote ? "켬" : "끔");
				IG::Separator();
				Note("3번: 가로 단면 테두리의 DF 핏줄기 띠 (Hollow.bFringe)");
				static const char* kLook[] = { "띠 반사광: 원래대로 (DF 텍스처, 반사 1.0)", "띠 반사광: 약하게", "띠 반사광: 없음" };
				if (IG::Button(std::format("{}##v49look", kLook[std::clamp(vc.fringeLookMode, 0, 2)]).c_str())) {
					vc.fringeLookMode = (vc.fringeLookMode + 1) % 3;
					Task([]() { Tester::ApplyFringeLookAll(); });
				}
				IG::SameLine();
				if (IG::Button(vc.fringeHidden ? "띠: 숨김##v49hide" : "띠: 보임##v49hide")) {
					vc.fringeHidden = !vc.fringeHidden;
					Task([]() { Tester::ApplyFringeLookAll(); });
				}
				IG::SliderFloat("약하게의 반사 배율##v49weak", &vc.fringeSpecWeak, 0.0f, 1.0f, "%.2f");
				IG::SliderFloat("띠를 피부에서 띄우는 높이 (새 분할부터)##v49lift", &vc.hollowFringeLift, 0.0f, 0.5f, "%.2f u");
				Help("반사광·숨김은 누르는 즉시 이미 만들어진 모든 띠에도 적용됩니다. 높이는 다음 분할부터 적용 (원래 0.04u). 흰 띠가 반사광 때문이면 '약하게/없음'에서 사라지고, 띠가 옷 위로 비쳐 나오는 깊이 문제면 '숨김'에서만 사라지고 높이를 낮출수록 줄어듭니다. 로그 [Fringe] / 분할 줄의 'fringe ... look'.");
				IG::Separator();
				Note("장 고정 B안 (Hollow.bBowelPlanB, Stab.bGutPlanB)");
				if (IG::Button(vc.bowelPlanB ? "가로·세로 장: B안 켬##v49pb" : "가로·세로 장: B안 끔 (v48 그대로)##v49pb")) {
					vc.bowelPlanB = !vc.bowelPlanB;
				}
				IG::SameLine();
				if (IG::Button(vc.stabGutPlanB ? "자상 장: B안 켬##v49pbs" : "자상 장: B안 끔 (v48 그대로)##v49pbs")) {
					vc.stabGutPlanB = !vc.stabGutPlanB;
				}
				IG::SliderFloat("가만히 있은 뒤 몸에 붙이기까지 (초)##v49settle", &vc.planBSettle, 0.5f, 10.0f, "%.1f");
				IG::SliderFloat("풀리는 몸 속도 (u/s)##v49wake", &vc.planBWakeSpeed, 10.0f, 120.0f, "%.0f");
				Help("흘러나온 뒤(상체 8초, 하체 12초 이후) 몸이 위 시간만큼 가만히 있으면 장을 몸에 붙입니다. E로 집거나 공격·외침 등으로 몸이 위 속도보다 빨리 움직이는 순간 그 프레임에 풀리고, 몸이 움직이던 속도를 그대로 이어받아 출발합니다. 쌓인 시체가 조금씩 미끄러지는 정도로는 풀리지 않습니다. 로그 [OrganRope] ... attached / let go, [StabGut] ... attached / let go.");
				IG::Separator();
				Note("[v49e] 세로 분할 남성기 단면 (Sagittal.bGenitalCap)");
				if (IG::Button(vc.sagGenitalCap ? "남성기 단면: 켬 (새 분할부터)##v49gc" : "남성기 단면: 끔##v49gc")) {
					vc.sagGenitalCap = !vc.sagGenitalCap;
				}
				Help("SOS 성기 메쉬가 세로로 잘린 자리에 단면을 붙입니다. 잘린 메쉬 정점의 뼈 가중치를 그대로 받아 크기·발기·물리에 맞춰 같이 움직입니다. 로그 [GenitalCut].");
				IG::Separator();
				Note("[v49d] 상체 간·위 흘러내림 (Hollow.bOrganUpperFixed / bOrganPlanB)");
				if (IG::Button(vc.organUpperFixed ? "간·위: 고정 (v48)##v49uf" : "간·위: 흘러내림 물리 (새 분할부터)##v49uf")) {
					vc.organUpperFixed = !vc.organUpperFixed;
				}
				IG::SameLine();
				if (IG::Button(vc.organPlanB ? "장기 잠듦/풀림: B안##v49opb" : "장기 잠듦/풀림: v48 그대로##v49opb")) {
					vc.organPlanB = !vc.organPlanB;
				}
				IG::SliderFloat("간이 제자리에서 나올 수 있는 거리 (u)##v49lr", &vc.liverReach, 1.0f, 20.0f, "%.1f");
				IG::SliderFloat("위가 제자리에서 나올 수 있는 거리 (u)##v49sr", &vc.stomachReach, 1.0f, 25.0f, "%.1f");
				Help("두 거리는 바로 적용됩니다(이미 나온 장기도 다음에 깨어날 때부터). 1u = 1.43cm. 기본 간 4 / 위 7 = 살아 있는 몸에서 자세가 바뀔 때 움직이는 범위(간 최대 39mm, Beillas 2009) 기준.");
				Help("흘러내림: 간·위가 해부학 한계(간 fLiverReach 4u, 위 fStomachReach 7u) 안에서 단면 밖으로 흘러내립니다. 몸이 0.3초 가만히 있고 장기가 0.5초 조용하면 뼈에 붙어 잠들고(떨림 없음), 몸이 움직이면 그 속도를 그대로 갖고 풀립니다. B안: 풀림 판정을 장 B안과 같은 '부드럽게 한 몸 속도'로 해서, 시체 더미에 한 프레임 부딪힌 정도로는 풀리지 않습니다. 로그 [OrganChain] ... at rest / plan B.");
				IG::Separator();
				IG::TextColored({ 1.0f, 0.85f, 0.4f, 1.0f }, "%s", "[v49c] 가로 단면: 장기 단면 메쉬 (Hollow.bTransSection)");
				if (IG::Button(vc.transSection ? "장기 단면: 켬 (새 분할부터)##v49ts" : "장기 단면: 끔 (예전 통장기)##v49ts")) {
					vc.transSection = !vc.transSection;
				}
				IG::SameLine();
				if (IG::Button(vc.transSecPlate ? "상체 단면판: 보임##v49tsp" : "상체 단면판: 숨김##v49tsp")) {
					vc.transSecPlate = !vc.transSecPlate;
				}
				IG::Text("장 배치: %s", vc.organScenario == 5 ? "5번 고정 (소·대장 하체 + 상체에도 소장)" : vc.organScenario == 2 ? "2번 고정 (소·대장 모두 하체 = 해부학)" : vc.organScenario == 0 ? "무작위" : std::format("{}번 고정", vc.organScenario).c_str());
				IG::SameLine();
				if (IG::Button("2번(해부학)으로##v49sc2")) vc.organScenario = 2;
				Help("켜면 가로 분할의 단면이 모드 자체 장기 메쉬를 절단면에서 실제로 자른 모양으로 나옵니다 (세로 분할의 장기 반쪽과 같은 텍스처·단면 아틀라스). 상체: 간·위·비장·췌장·신장·요근·대동맥·하대정맥 단면 + 그 사이를 채우는 단면판, 몸통 뼈에 고정(물리·충돌 없음, 장과 서로 부딪히지 않음). 하체: 같은 장기들의 아래쪽 단면(고정) + 잘린 간 아래 조각(덩어리 물리). 단면판은 숨겨서 비교할 수 있습니다. 로그 [TransSection], 분할 줄의 'section ...', 'section holds ...'.");
				IG::Separator();
				// [v49h 12/08] user 05:59 / 06:20: the v49g prototype, step 1 in the game
				IG::TextColored({ 1.0f, 0.85f, 0.4f, 1.0f }, "%s", "[v49h] 가로 단면 1단계 (프로토타입 v49g 반영)");
				if (IG::Button(vc.hollowBackMuscles ? "등 근육(척추세움근): 켬 (새 분할부터)##v49hbm" : "등 근육(척추세움근): 끔##v49hbm")) {
					vc.hollowBackMuscles = !vc.hollowBackMuscles;
				}
				IG::SameLine();
				if (IG::Button(vc.organGuardInner ? "장기 벽 검사: 안쪽 벽##v49hgi" : "장기 벽 검사: 피부(예전)##v49hgi")) {
					vc.organGuardInner = !vc.organGuardInner;
				}
				if (IG::Button(vc.hollowAnatomicWall ? "몸통 벽: 해부학 두께 (등 쪽 두꺼움)##v49haw" : "몸통 벽: 균일 0.9u (예전)##v49haw")) {
					vc.hollowAnatomicWall = !vc.hollowAnatomicWall;
				}
				IG::SameLine();
				if (IG::Button("장 배치 4번(양쪽)으로 되돌리기##v49hsc4")) vc.organScenario = 4;
				IG::SameLine();
				if (IG::Button("장 배치 5번 (하체 장 + 상체 소장)##v49hsc5")) vc.organScenario = 5;
				Help("등 근육: BodyParts3D 척추세움근을 3BA 몸에 맞춘 좌우 한 줄씩의 근육(척추 뼈와 같이 고정, 떨림 없음)이 척추 양옆에 들어가고, 잘린 면은 뼈 단면과 같은 방식으로 근육 단면 텍스처로 막힙니다. 로그: 분할 줄의 'MUSCLES: ...'. "
					 "장기 벽 검사: 안쪽 벽 = 통장기(간·위·신장·비장 등)가 피부가 아니라 복강 안쪽 벽을 넘지 못하게 매 프레임 되밀어 넣습니다(처음부터 벽에 닿아 있던 부분은 그 자리까지만 허용). 로그 [OrganGuard] '... past the inner wall ...'. "
					 "소·대장을 자르지 않는 배치는 위의 '2번(해부학)' 버튼(소·대장 통째로 하체, 간·위는 상체)입니다. "
					 "몸통 벽(v49h2): 해부학 두께 = 절단면에서 방향별 벽 두께를 BodyParts3D 실측 비율로 (척추 쪽 피부 반지름의 약 67%, 옆·앞 19~27%, 지방띠는 피부 밑 0.9u 이내). 로그: 분할 줄 끝 'anatomic wall ...'. 새 분할부터 적용.");
			}
			if (IG::CollapsingHeader("이전 실험 · 진단 (평소엔 쓰지 않음)", IG::ImGuiTreeNodeFlags_DefaultOpen)) {
			IG::TextColored({ 1.0f, 0.85f, 0.4f, 1.0f }, "%s", "절단선 미리보기 (죽이지 않고 그 자리에서 잘라 보기)");
			if (IG::Button("상체만 남기기")) {
				Task([]() { Splitter::Get().Preview(Tester::Target(), Geo::Keep::kUpper); });
			}
			IG::SameLine();
			if (IG::Button("하체만 남기기")) {
				Task([]() { Splitter::Get().Preview(Tester::Target(), Geo::Keep::kLower); });
			}
			IG::SameLine();
			if (IG::Button("미리보기 모두 되돌리기")) {
				Task([]() { Splitter::Get().ClearPreviews(); });
			}
			Help("2번 페이지에서 절단 위치를 바꾼 뒤 다시 누르면 새 위치로 다시 잘립니다. 다른 NPC는 영향을 받지 않습니다.");
			IG::TextUnformatted("다른 공격 종류로 피격:");
			IG::SameLine();
			// [user 08:13] bows / crossbows / magic do not split a body by default (Trigger.bSplitRanged / bSplitMagic)
			if (IG::Button(Settings::Get().splitRanged ? "활##atk1" : "활 (꺼짐)##atk1")) {
				if (Settings::Get().splitRanged) {
					Task([]() { Tester::SpawnAttackerForPlayerTest(1); });
				} else {
					RE::DebugNotification("BodySplit: 활·석궁 분할은 꺼져 있습니다 (Trigger.bSplitRanged)");
				}
			}
			IG::SameLine();
			if (IG::Button(Settings::Get().splitRanged ? "석궁##atk2" : "석궁 (꺼짐)##atk2")) {
				if (Settings::Get().splitRanged) {
					Task([]() { Tester::SpawnAttackerForPlayerTest(2); });
				} else {
					RE::DebugNotification("BodySplit: 활·석궁 분할은 꺼져 있습니다 (Trigger.bSplitRanged)");
				}
			}
			IG::SameLine();
			if (IG::Button(Settings::Get().splitMagic ? "마법##atk3" : "마법 (꺼짐)##atk3")) {
				if (Settings::Get().splitMagic) {
					Task([]() { Tester::SpawnAttackerForPlayerTest(3); });
				} else {
					RE::DebugNotification("BodySplit: 마법 분할은 꺼져 있습니다 (Trigger.bSplitMagic)");
				}
			}
			IG::SameLine();
			if (IG::Button("종족 로그##atkraces")) {
				Task([]() { Tester::LogCreatureRaces(); });
			}
			Help("근접은 위의 산적 버튼입니다. 활·석궁: 원거리 성향이 가장 높은 산적에게 가장 기본적인 활/석궁과 화살/볼트를 쥐여 900유닛 앞에 세웁니다(화살·볼트가 맞아야 인정, 근접 가격은 제외). 마법: 산적이 가장 싼 조준형 파괴 마법을 2.5초마다 플레이어에게 쏩니다(마법 명중만 인정). 크리처: Tester.sCreatureRaces 의 종족을 차례로 500유닛 앞에 소환합니다. 무엇을 골랐는지는 로그 [Tester]에 남습니다. 하체가 타격으로 눕는지는 로그 [Lay].");
			IG::Checkbox("(구) 서 있는 하체 눕히기##laylower", &Settings::Get().layLower);
			IG::SameLine();
			IG::Checkbox("(구) 절단 순간 다리째##layatcut", &Settings::Get().layAtCut);
			IG::SameLine();
			IG::Checkbox("피격 테스트 자동 전체 카메라##autocam", &Settings::Get().testAttackAutoCam);
			Help("분할 후 하체의 절단면이 계속 위를 보고 서 있으면(수직에서 Physics.fLayAngle 미만) 타격 방향으로 약하게 밀어 눕힙니다. 처음 fLaySpeed / fLaySpin, 안 넘어가면 fLayGrow 배씩 조금 더, 최대 iLayMaxPushes 번. 타격으로 이미 넘어지는 중이면 건드리지 않습니다. 로그 [Lay].");
			{
				const int m = Tester::EbtSpasmMode();
				IG::Text("EBT 경련 테스트: %s", m == 1 ? "항상 발생" : (m == 0 ? "끔" : (Settings::Get().disableEbtSpasm ? "모드 설정으로 꺼짐 (bDisableEbtSpasm)" : "원래 확률")));
				if (IG::Button("경련 끄기")) {
					Task([]() { Tester::EbtSpasmSet(0); });
				}
				IG::SameLine();
				if (IG::Button("경련 항상")) {
					Task([]() { Tester::EbtSpasmSet(1); });
				}
				IG::SameLine();
				if (IG::Button("원래 확률로")) {
					Task([]() { Tester::EbtSpasmSet(-1); });
				}
				IG::SameLine();
				auto& cfg = Settings::Get();
				if (IG::Button(cfg.hiddenMassDivisor > 1.5f ? "숨김 질량: 1/4" : "숨김 질량: 1/1")) {
					cfg.hiddenMassDivisor = cfg.hiddenMassDivisor > 1.5f ? 1.0f : 4.0f;
					logger::info("[Tester] hidden mass divisor -> {:.0f}", cfg.hiddenMassDivisor);
				}
				IG::SameLine();
				if (IG::Button(cfg.scaleKicks ? "충격 보정: 켜짐" : "충격 보정: 꺼짐")) {
					cfg.scaleKicks = !cfg.scaleKicks;
					logger::info("[Tester] kick scaling {}", cfg.scaleKicks ? "ON" : "OFF");
				}
				Help("테스트 전용: Enhanced Blood Textures의 사후 경련(시체에 위쪽 충격) 확률을 메모리에서만 0 또는 1로 바꿉니다(파일은 건드리지 않음). '원래 확률로'를 누르거나 세이브를 불러오거나 저장하면 EBT 원래 값으로 돌아갑니다. '충격 보정'은 상체에 들어오는 바깥 충격을 온전한 시체 세기로 줄이는 기능(bScaleKicks)을 이번 실행에서만 켜고 끕니다.");
				// [+ v0.7] A/B switches for the cut impulse and the hidden remnant (this run only)
				if (IG::Button(cfg.cutKick ? "절단 충격: 켜짐" : "절단 충격: 꺼짐")) {
					cfg.cutKick = !cfg.cutKick;
					logger::info("[Tester] cut impulse {}", cfg.cutKick ? "ON" : "OFF");
				}
				IG::SameLine();
				const bool oldHidden = SceneUtil::HiddenLayer() == 15;
				if (IG::Button(oldHidden ? "숨긴 몸체: 옛 방식(통과·무중력)" : "숨긴 몸체: 바닥 충돌·중력")) {
					const bool toOld = !oldHidden;
					cfg.hiddenGravity = toOld ? 0.0f : 1.0f;
					cfg.hiddenDamping = toOld ? 2.0f : -1.0f;
					Task([toOld]() {
						auto& c = Settings::Get();
						logger::info("[Tester] hidden remnant -> {} | {}", toOld ? "OLD (layer 15, no gravity)" : "NEW (world only, gravity)",
							SceneUtil::PickHiddenLayer(toOld ? 15 : c.hiddenLayer, c.organsEnabled ? c.organLayer : -1));
					});
				}
				Help("절단 충격: 맞은 방향(엔진 HitData)으로 절단면 바로 옆 몸체(상체 Spine1·Spine2, 하체 Spine·골반)에만 충격을 줍니다. 숨긴 몸체: 보이지 않는 나머지 몸이 바닥·벽과만 부딪히고 중력을 받습니다(옛 방식은 바닥을 통과해 가라앉아 상체를 세워 받쳤음). 둘 다 이번 실행에서만 바뀌며 다음 분할부터 적용됩니다.");
			}
			if (IG::Button("도형 진단")) {
				Task([]() {
					auto lines = Geo::Inspect(Tester::Target());
					for (auto& l : lines) {
						logger::info("[Inspect] {}", l);
					}
					std::lock_guard lk(g_infoLock);
					g_inspect = std::move(lines);
				});
			}
			Help("대상이 입은 모든 도형(바디·갑옷)의 정점 수, 정점 데이터 유무, 기준 뼈 유무를 보여줍니다.");
			{
				std::lock_guard lk(g_infoLock);
				if (!g_inspect.empty() && IG::CollapsingHeader("도형 진단 결과", IG::ImGuiTreeNodeFlags_DefaultOpen)) {
					for (auto& l : g_inspect) {
						IG::TextUnformatted(l.c_str());
					}
				}
			}
			}
			ReportBox();
		}

		// ------------------------------------------------------------ 2. cut / cap / blood

		void __stdcall PageCut()
		{
			AutoSave();   // [v49h49g] (the previous frame's changes)
			auto& c = Settings::Get();
			IG::TextWrapped("%s", "절단면 위치는 Toast 'Guro Bisect Horiz' 메쉬에서 측정한 값이 기본입니다 (Spine1에서 Spine2 쪽으로 60%, 앞쪽이 12.4도 낮음).");
			if (IG::CollapsingHeader("절단 위치", IG::ImGuiTreeNodeFlags_DefaultOpen)) {
				IG::SliderFloat("Spine1 -> Spine2 비율", &c.anchorFraction, -1.0f, 2.0f, "%.2f");
				Help("0 = Spine1 뼈 위치, 1 = Spine2 뼈 위치. 음수는 아래(배꼽 쪽), 1보다 크면 위(가슴 쪽)");
				IG::SliderFloat("앞뒤 기울기 (도)", &c.tiltDeg, -45.0f, 45.0f, "%.1f");
				IG::SliderFloat("좌우 기울기 (도)", &c.rollDeg, -45.0f, 45.0f, "%.1f");
				IG::SliderFloat("위아래 이동 (유닛)", &c.offset, -20.0f, 20.0f, "%.1f");
				IG::SliderFloat("베기 방향 기울기 (도)", &c.rollFromSwing, 0.0f, 30.0f, "%.1f");
				Help("왼쪽/오른쪽 강공격으로 죽였을 때 그 방향으로 절단면을 이만큼 더 기울입니다.");
				IG::SliderFloat("무작위 기울기 (+-도)", &c.tiltJitter, 0.0f, 20.0f, "%.1f");
				IG::Checkbox("하체 사본에 원본의 체형 그대로 사용", &c.useVictimShapes);
				IG::Checkbox("팔·손·머리는 상체, 다리는 하체에 그대로 (몸통만 자름)", &c.keepLimbs);
				Help("정점이 주로 붙어 있는 뼈를 보고, 팔·손·머리 쪽은 무조건 상체, 다리 쪽은 무조건 하체에 남깁니다. 절단면은 몸통에만 생깁니다.");
				IG::Checkbox("절단선 걸친 삼각형은 양쪽에 남기기 (톱니 틈 없음)", &c.overlapEdge);
				Help("절단선에 걸친 삼각형을 상체·하체 양쪽에 모두 남겨, 단면 테두리가 톱니처럼 벌어지지 않게 합니다. 겹치는 부분은 단면 덮개 뒤에 숨습니다.");
				Help("OBody/바디슬라이드 프리셋이 사본에 다르게 걸려도, 죽은 NPC의 실제 체형 데이터를 하체에 씁니다.");
			}
			if (IG::CollapsingHeader("단면 (체강)", IG::ImGuiTreeNodeFlags_DefaultOpen)) {
				IG::Checkbox("단면 덮개 사용 (Toast Mid Cut)", &c.capEnabled);
				IG::SliderFloat("체강 깊이 (유닛)", &c.cavityDepth, 0.0f, 20.0f, "%.1f");
				Help("0이면 평평한 단면, 클수록 가운데가 몸 안쪽으로 깊게 들어간 빈 속(체강) 모양");
				IG::Checkbox("몸 굵기에 자동 맞춤", &c.capAutoFit);
				IG::SliderFloat("맞춤 여유", &c.capFitMargin, 0.9f, 1.2f, "%.2f");
				const char* tex[] = { "Toast/NGD 원래 단면", "BodySplit 근육 단면" };
				IG::Combo("단면 텍스처", &c.capTexture, tex, 2);
			}
			if (IG::CollapsingHeader("혈흔 (PDAGX)", IG::ImGuiTreeNodeFlags_DefaultOpen)) {
				IG::Checkbox("가로 절단 테두리 혈흔을 피부에 직접 칠하기 (끄면 예전 띠)##horizpaint", &c.cutPaintHoriz);
				IG::Checkbox("  └ 절단 고리 중심 기준으로 칠하기 (끄면 예전: 휜 중심선 - 핏줄기가 휨)##horizring", &c.paintHorizRingCentre);   // [v49h49y]
				Help("v49h49x. 켜면 상·하체 절단 테두리의 붉은 혈흔을 피부 메쉬 복사본에 칠해서, 자세·굽힘·배 팽창과 상관없이 피부 밑으로 숨지 않습니다. 팔·손·다리에는 칠하지 않아 DF 절단부와 겹치지 않습니다. 끄면 예전 방식(피부 위에 띄운 DF 띠 + 핏방울 띠)으로 돌아갑니다. 새로 자르는 시체부터 적용 (INI: Blood.bHorizontalPaint).");
				IG::Checkbox("절단부 혈흔 오버레이", &c.bloodOverlay);
				IG::SliderInt("상처 단계 (w1~w3)", &c.woundLevel, 1, 3);
				IG::Checkbox("PDAGX 유체 피: 두 단면에서 피가 흐르고 떨어진 곳에 웅덩이", &c.pdagxBleed);
				Help("PDAGX Blood Fluid가 설치돼 있을 때만 동작합니다. PDAGX의 공개 신호(PDAGX_Bleed_Body)만 보내고 PDAGX 파일은 건드리지 않습니다. 상체와 하체 양쪽 단면에서 피가 흘러 바닥에 떨어진 자리에 혈흔·웅덩이가 생깁니다.");
				Help("PDAGX의 body_wounds_bisect_up/lo_a_wN 텍스처를 바디 위에 한 겹 더 그립니다.");
			}
			IG::Spacing();
			if (IG::Button("  바뀐 값으로 미리보기 다시 (상체)  ")) {
				Task([]() { Splitter::Get().Preview(Tester::Target(), Geo::Keep::kUpper); });
			}
			IG::SameLine();
			if (IG::Button("  (하체)  ")) {
				Task([]() { Splitter::Get().Preview(Tester::Target(), Geo::Keep::kLower); });
			}
			SaveButton();
			ReportBox();
		}

		// ------------------------------------------------------------ 3. physics / trigger

		void __stdcall PagePhysics()
		{
			AutoSave();   // [v49h49g] (the previous frame's changes)
			auto& c = Settings::Get();
			if (IG::CollapsingHeader("물리", IG::ImGuiTreeNodeFlags_DefaultOpen)) {
				IG::Checkbox("숨긴 쪽 래그돌 충돌 끄기", &c.disableHiddenCollision);
				Help("상체 쪽은 골반·다리 몸체, 하체 쪽은 Spine1 위(가슴·팔·머리) 몸체가 아무것과도 부딪히지 않게 됩니다.");
				IG::SliderFloat("숨긴 쪽 질량 나누기", &c.hiddenMassDivisor, 1.0f, 5000.0f, "%.0f");
				IG::SliderFloat("숨긴 쪽 중력 배율", &c.hiddenGravity, 0.0f, 1.0f, "%.2f");
				IG::Checkbox("절단 충격 켜기", &c.cutKick);
				IG::SliderFloat("절단 충격 세기 (u/s)", &c.cutKickSpeed, 0.0f, 600.0f, "%.0f");
				IG::SliderFloat("하체 몫", &c.cutKickLowerScale, 0.0f, 1.5f, "%.2f");
				IG::SliderFloat("강공격 배율", &c.cutKickPowerMult, 1.0f, 2.0f, "%.2f");
				IG::SliderFloat("위쪽 성분", &c.cutKickLift, 0.0f, 0.6f, "%.2f");
				IG::SliderFloat("회전 상한 (rad/s, 0=끔)", &c.cutKickMaxSpin, 0.0f, 30.0f, "%.1f");
				Help("Dismembering Framework와 같은 방식: 엔진이 기록한 타격 방향(HitData.hitDirection) x 무기별 세기. 단, 절단면 바로 옆 몸체에만 줘서 머리·다리를 밀어 이상하게 돌지 않게 합니다. 회전 상한은 분할 직후 0.6초 동안만 적용됩니다.");
				IG::Checkbox("하체도 타격의 운동량을 이어받기", &c.inheritMomentum);
				Help("하체 사본은 멈춘 상태로 생기므로, 맞은 순간 원본(골반)의 속도를 그대로 넘겨 두 반쪽이 함께 자연스럽게 날아가게 합니다.");
				IG::Checkbox("하체 사본 자세를 원본과 맞추기", &c.copyPose);
				IG::SliderInt("장비 입힌 뒤 대기 틱", &c.equipWaitTicks, 1, 30);
			}
			if (IG::CollapsingHeader("전투 판정", IG::ImGuiTreeNodeFlags_DefaultOpen)) {
				IG::Checkbox("모드 켜기", &c.enabled);
				IG::SliderFloat("분할 확률 (%)", &c.chance, 0.0f, 100.0f, "%.0f");
				IG::Checkbox("강공격으로 죽였을 때만", &c.requirePowerAttack);
				IG::Checkbox("플레이어가 죽였을 때만", &c.playerAttackerOnly);
				IG::SliderFloat("마지막 타격 인정 시간 (초)", &c.hitWindowSec, 0.1f, 2.0f, "%.2f");
				IG::Checkbox("판정만 하고 분할 안 함 (DryRun)", &c.dryRun);
				std::string f;
				for (auto& s : c.attackEventFilter) {
					f += s + " ";
				}
				IG::TextColored({ 0.65f, 0.65f, 0.65f, 1.0f }, "가로 베기 판정 단어: %s", f.c_str());
			}
			if (IG::CollapsingHeader("정리", IG::ImGuiTreeNodeFlags_DefaultOpen)) {
				IG::SliderFloat("하체 사본 유지 시간 (초)", &c.cleanupSeconds, 10.0f, 1800.0f, "%.0f");
				IG::SliderInt("동시에 유지할 분할 수", &c.maxActiveSplits, 1, 30);
				// [v49h48l] user 12/16 19:18
				IG::Checkbox("정리할 때 상체도 함께 치우기 (퀘스트·고유 NPC·동료는 상하체 모두 유지)##rmup", &c.cleanupRemovesUpper);
				IG::Checkbox("치운 시체의 소지품을 그 자리 자루에 남기기##pouch", &c.cleanupLootPouch);
				IG::SameLine();
				Help("시체가 누워 있던 바닥에 인게임 채소 자루(Skyrim.esm MiscSackLargeFlat01_NoRespawn, 바닥에 눕힌 큰 자루)를 두고 못 챙긴 소지품을 옮깁니다. INI Cleanup.sLootContainer = \"플러그인|폼ID\"로 다른 용기(예: Skyrim.esm|10E886 세워 둔 큰 자루)를 쓸 수 있고, 비우면 예전 가방을 씁니다.");
				// [v49h38] user 12/13 16:29
				IG::Checkbox("세이브 로드 후에도 분할 시체 유지 (기본: 켜짐)##rsplit", &c.restoreSplits);
				IG::SameLine();
				IG::Checkbox("자상 시체도##rstab", &c.restoreStabs);
				IG::Checkbox("장기는 놓인 자리 그대로##rorg", &c.restoreOrgans);
				IG::SameLine();
				IG::Checkbox("바닥 혈흔 다시 (퍼지지 않고 그 모양으로)##rpool", &c.restorePools);
				IG::SliderFloat("로드 후 다시 자르기 전 대기 (초)##rdelay", &c.restoreDelay, 0.0f, 5.0f, "%.1f");
				IG::SliderFloat("저장된 자세로 되돌릴 최대 거리 (u, 0=무제한)##rpose", &c.restorePoseMaxMove, 0.0f, 600.0f, "%.0f");   // [v49h41]
				Help("저장할 때 분할 쌍(상체 + 하체 사본)·하체가 정리된 상체 시체·자상 시체와 절단면 설정을 세이브(co-save)에 기록하고, 로드 후 로딩 화면이 닫히고 두 반쪽의 3D·애니 그래프·래그돌이 다 만들어지면 누운 자리 그대로 다시 자릅니다(죽이기·이동·충격 없음). 장기는 저장 때 몸 기준 위치로 되돌려 놓은 채 잠든 상태로 시작하고, 바닥 혈흔은 저장되지 않으므로 다 퍼진 모양으로 한 번 다시 깝니다(DBF 성장 시간 x Restore.fPoolGrowMult). 다른 셀의 시체는 그 셀이 로드될 때 잘립니다. INI: [Restore]. 로그: [Restore] / [Save] 줄.");
			}
			if (IG::CollapsingHeader("세부 조정 (타격 물리 · DF 판정 배수)")) {
			IG::Checkbox("타격 물리: 맞은 지점에 한 번의 충격 (Physics.bHitPhysics)##hitphys", &Settings::Get().hitPhysics);
			IG::SameLine();
			IG::SetNextItemWidth(200.0f);
			IG::SliderFloat("테스터 사망 밀림 u/s##deathpush", &Settings::Get().deathPushSpeed, 0.0f, 400.0f, "%.0f");
			IG::Checkbox("타격 운동량 모델 (무기 무게 x 칼날 속도)##blowmom", &Settings::Get().blowMomentum);
			IG::SameLine();
			IG::SetNextItemWidth(150.0f);
			IG::SliderFloat("세기 배율##blowstr", &Settings::Get().blowStrength, 0.0f, 5.0f, "%.2f");
			IG::SameLine();
			IG::SetNextItemWidth(150.0f);
			IG::SliderFloat("절단 순간 몫##blowcut", &Settings::Get().blowCutShare, 0.0f, 1.0f, "%.2f");
			Help("타격 운동량 J = (팔 유효질량 2.9 kg + 무기 무게의 절반) x 접촉 순간 칼날 속도(Precision 측정, 없으면 986 u/s = 14.09 m/s) x 세기 배율.\n사망 순간 몸 전체에 (1 - 절단 몫) x J, 몸이 갈라지는 순간 절단면 양쪽에 절단 몫 x J를 절반씩. 조각별로 속도를 따로 주지 않습니다.\n세기 배율 1 = 문헌·측정값 그대로의 추정. 끄면 예전 방식(조각별 속도 예산, 테스터 사망 밀림).");
			IG::Checkbox("몸통 긴 축 기준 (팽이 회전 없음)##hitaxis", &Settings::Get().hitAxisLever);
			IG::SameLine();
			IG::Checkbox("맞은 점을 가까운 뼈에##hitbone", &Settings::Get().hitNearestBone);
			Help("긴 축 기준(Physics.bHitAxisLever): 칼날은 몸통을 가로질러 지나가고 화살은 몸 안에서 멈추므로, 충격이 작용하는 점을 조각의 긴 축(전신 골반-머리, 상체 척추-머리, 하체 종아리-골반) 위로 옮기고 조각의 끝을 넘지 않게 합니다. 긴 축을 도는 팽이 회전이 없어지고 쓰러지는 회전만 남습니다. 끄면 피부의 접촉점 그대로 계산합니다.\n가까운 뼈(Physics.bHitNearestBone): 맞은 점을 척추 뼈 대신 가장 가까운 래그돌 뼈에 묶어 절단 순간까지 따라가게 합니다(다리를 맞았으면 다리에).");
			{
				auto& cfg = Settings::Get();
				if (IG::Button(cfg.dfRules ? "몸통 분할 판정: DF 규칙" : "몸통 분할 판정: 옛 방식(강공격·무기 필터)")) {
					cfg.dfRules = !cfg.dfRules;
					logger::info("[Tester] DF rules -> {}", cfg.dfRules);
				}
				IG::SetNextItemWidth(160);
				IG::SliderFloat("몸통 확률 배수##df", &cfg.dfTorsoChanceMult, 0.0f, 4.0f, "x%.2f");
				IG::SameLine();
				IG::SetNextItemWidth(160);
				IG::SliderFloat("몸통 반경 배수##df", &cfg.dfTorsoPrecisionMult, 0.5f, 4.0f, "x%.2f");
				Help("몸통에만 적용됩니다(DF의 팔·다리 절단 확률은 그대로). 몸통 반경 = DF 정밀도(기본 25) x 이 값이고, 척추 선(Spine-Spine1-Spine2)까지의 거리로 잽니다. 팔뚝·종아리·목 노드가 더 가까우면 여전히 그 부위(DF)가 이깁니다. 확률 배수는 DF 무기 확률에 곱해 최대 100%까지 올라갑니다.");
				if (IG::Button(cfg.dfTorsoMulti ? "몸통 다중 절단: 켜짐 (모든 무기)" : "몸통 다중 절단: DF 무기 설정대로")) {
					cfg.dfTorsoMulti = !cfg.dfTorsoMulti;
				}
				IG::SameLine();
				IG::SetNextItemWidth(160);
				IG::SliderFloat("직격 판정 거리##df", &cfg.dfDirectHit, 0.0f, 25.0f, "%.0f");
				Help("DF의 다중 절단(bMultiple: 정밀도 거리 안의 부위를 모두 자름)을 몸통에 모든 무기로 적용합니다. 팔·다리가 더 가까워도 몸통이 사정거리 안이면 같이 잘립니다. 단, 팔·다리 노드가 '직격 판정 거리' 안에 있으면 그 부위를 직접 맞힌 것으로 보고 몸통은 자르지 않습니다(왼팔만 맞았는데 몸까지 잘리는 문제 방지).");
				IG::SetNextItemWidth(160);
				IG::SliderFloat("전체 확률 배수##df", &cfg.dfChanceMult, 0.0f, 4.0f, "x%.2f");
				IG::SameLine();
				IG::SetNextItemWidth(160);
				IG::SliderFloat("전체 정밀도 배수##df", &cfg.dfPrecisionMult, 0.5f, 3.0f, "x%.2f");
				Help("전체 배수는 판정 계산의 DF 값(팔·다리 경쟁 반경 포함)에 곱합니다. 1.00이면 DF와 똑같습니다. DF 자체의 절단에는 영향을 주지 않습니다.");
			}
				{
					static constexpr float kSep[] = { 0.0f, 300.0f, 500.0f, 800.0f };
					auto& sep = Settings::Get().testSepBoost;
					int cur = 0;
					for (int k = 0; k < 4; ++k) {
						if (std::abs(sep - kSep[k]) < 1.0f) cur = k;
					}
					const std::string label = cur == 0 ? std::string("상·하체 벌리는 충격: 끔") : std::format("상·하체 벌리는 충격: {:.0f} u/s", kSep[cur]);
					if (IG::Button(label.c_str())) {
						sep = kSep[(cur + 1) % 4];
						logger::info("[SepBoost] test impulse pushing the halves apart -> {:.0f} u/s", sep);
					}
					Help("테스트용: 분할 순간 절단면 옆 몸통 부위(기존 절단 충격과 같은 부위)에 상체와 하체를 서로 반대 방향으로 미는 충격을 더합니다. 누워 있으면 척추 방향으로 벌어지고, 서 있으면 상체는 타격 방향으로 넘어지고 하체는 반대로 밀립니다. 누를 때마다 끔 -> 300 -> 500 -> 800 u/s. 투기장뿐 아니라 모든 분할에 적용되며 게임을 끄면 꺼집니다.");
				}
			}
			IG::Checkbox("분할 후 화면 왼쪽 위에 결과 한 줄 표시 (테스트용, 기본: 꺼짐)", &c.hud);
			IG::Checkbox("자세한 로그", &c.debugLog);
			SaveButton();
		}

		// ------------------------------------------------------------ 4. log

		void __stdcall PageLog()
		{
			AutoSave();   // [v49h49g] (the previous frame's changes)
			ReportBox();
			IG::Separator();
			{
				// [+ 17:40] lower copy faded out / disabled by someone else - watched every run ([WhoFades])
				const int n = Splitter::Get().WhoFadesCount();
				if (n > 0) {
					IG::TextColored({ 1.0f, 0.45f, 0.35f, 1.0f }, "하체 외부 비활성화 감시: 이번 실행 %d건 - BodySplitFramework_WhoFades.log 확인", n);
					const auto last = Splitter::Get().WhoFadesLast();
					IG::TextWrapped("%s", last.c_str());
				} else {
					Note("하체 외부 비활성화 감시: 이번 실행 0건 (생기면 HUD 알림 + BodySplitFramework_WhoFades.log 기록)");
				}
			}
			IG::Separator();
			if (IG::Button("로그 지우기")) {
				LogBuffer::Get()->Clear();
			}
			IG::SameLine();
			IG::Checkbox("맨 아래로 따라가기", &g_autoScroll);
			IG::SameLine();
			Note("전체 로그: 내 문서\\My Games\\Skyrim Special Edition\\SKSE\\BodySplitFramework.log");
			if (IG::BeginChild("##bsf_log", { 0, 0 }, 1)) {
				for (auto& l : LogBuffer::Get()->Snapshot()) {
					IG::TextUnformatted(l.c_str());
				}
				if (g_autoScroll) {
					IG::SetScrollHereY(1.0f);
				}
			}
			IG::EndChild();
		}

		// ------------------------------------------------------------ 5. per-organ view (v43w)
		// [+ v43w 12/06 15:07] user: "a way to hide each organ, so we can see WHICH organ broke / came out of the body - easy to read".
		// Every shape drawn on the last split's two actors, grouped by what it is (Korean names), each group with: show / hide, show only
		// this, and a bright glow to find it on screen. Hiding never touches what the cut itself hid (the shape's own state is restored).
		struct OrganVisGeo
		{
			RE::NiPointer<RE::BSGeometry> geo;
			int half{ 0 };               // 0 = LastUpper (upper / right half), 1 = LastLower (lower / left half)
			bool origCulled{ false };
			bool hadOwnEmit{ false };
			RE::NiColor origEmit{};
			float origEmitMult{ 1.0f };
			bool glowing{ false };
		};
		struct OrganVisGroup
		{
			std::string key, label;
			std::vector<OrganVisGeo> geos;
			int count[2]{ 0, 0 };
			bool visible{ true };
			bool glow{ false };
		};
		std::mutex g_ovLock;
		std::vector<OrganVisGroup> g_ov;
		std::string g_ovInfo = "목록 없음 - '목록 새로고침'을 누르세요 (마지막 분할의 두 반쪽)";
		int g_ovHalf = 2;   // 0 = A only, 1 = B only, 2 = both

		std::pair<std::string, std::string> OrganVisKey(const std::string& a_name)
		{
			std::string n = a_name;
			std::string low = n;
			for (auto& c : low) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
			struct M { const char* sub; const char* key; const char* label; };
			static constexpr M kMap[] = {
				{ "saginnerwall", "InnerWall", "몸통 안쪽 벽 (내벽)" }, { "saggravidwall", "GravidWall", "부른 자궁 - 바깥 벽" }, { "saggravidface", "GravidFace", "부른 자궁 - 단면" },
				{ "sagtorso", "Torso", "몸통 단면 (뼈·근육·지방층)" }, { "saghead", "Head", "머리 단면" }, { "sagtail", "Tail", "꼬리 단면" },
				{ "organcum", "Coat", "흰색 코팅 (FHU)" }, { "wallcum", "Coat", "흰색 코팅 (FHU)" },
				{ "skinblood", "SkinBlood", "피부 혈흔" }, { "faceedge", "FaceEdge", "얼굴 단면 테두리" },
				{ "gallbladder", "Gallbladder", "쓸개" }, { "liver", "Liver", "간" }, { "heart", "Heart", "심장" }, { "lung", "Lung", "폐" },
				{ "trachea", "Trachea", "기관(숨통)" }, { "esophagus", "Esophagus", "식도" }, { "stomach", "Stomach", "위" },
				{ "pancreas", "Pancreas", "이자(췌장)" }, { "spleen", "Spleen", "비장" }, { "kidney", "Kidney", "신장" },
				{ "diaphragm", "Diaphragm", "횡격막" }, { "aorta", "Aorta", "대동맥" }, { "veins", "Veins", "정맥" }, { "vessel", "Vessel", "혈관" },
				{ "gravid", "GravidHalf", "부른 자궁" }, { "uterus", "Uterus", "자궁" }, { "vagina", "Vagina", "질" }, { "ovary", "Ovary", "난소" },
				{ "tube", "Tube", "난관" }, { "bladder", "Bladder", "방광" }, { "urethra", "Urethra", "요도" }, { "rectum", "Rectum", "직장" },
				{ "smallintestine", "SI", "소장" }, { "largeintestine", "LI", "대장" }, { "bsf_si", "SI", "소장" }, { "bsf_li", "LI", "대장" },
				{ "brain", "Brain", "뇌" }, { "bone", "Bone", "뼈" },
				{ "mid cut", "Wall", "절단면 덮개·내벽" }, { "hollow", "Wall", "절단면 덮개·내벽" }, { "cap", "Wall", "절단면 덮개·내벽" },
			};
			if (low.rfind("bsf", 0) == 0) {
				for (const auto& m : kMap) {
					if (low.find(m.sub) != std::string::npos) return { m.key, m.label };
				}
				return { n, n };   // one of ours with no name in the table: shown as it is
			}
			for (const auto& m : kMap) {   // the body's own internal shapes (e.g. a race's brain) - else the skin / hair / head
				if (std::string_view(m.key) == "Brain" && low.find(m.sub) != std::string::npos) return { m.key, m.label };
			}
			return { "Body", "몸 피부·머리·머리카락 (원래 메쉬)" };
		}

		void OrganVisRefresh()
		{
			std::vector<OrganVisGroup> out;
			auto up = Splitter::Get().LastUpper().get();
			auto lo = Splitter::Get().LastLower().get();
			int n = 0;
			for (int half = 0; half < 2; ++half) {
				auto a = half == 0 ? up : lo;
				auto* root = a ? a->Get3D() : nullptr;
				if (!root) continue;
				RE::BSVisit::TraverseScenegraphGeometries(root, [&](RE::BSGeometry* g) -> RE::BSVisit::BSVisitControl {
					bool culled = g->GetAppCulled();
					for (auto* p = g->parent; p && !culled; p = p->parent) culled = p->GetAppCulled();
					if (culled) return RE::BSVisit::BSVisitControl::kContinue;   // hidden by the cut / the game: not ours to show
					const auto [key, label] = OrganVisKey(g->name.c_str());
					auto it = std::find_if(out.begin(), out.end(), [&](const OrganVisGroup& e) { return e.key == key; });
					if (it == out.end()) {
						out.push_back({ key, label });
						it = out.end() - 1;
					}
					OrganVisGeo og;
					og.geo = RE::NiPointer<RE::BSGeometry>(g);
					og.half = half;
					og.origCulled = g->GetAppCulled();
					it->geos.push_back(og);
					++it->count[half];
					++n;
					return RE::BSVisit::BSVisitControl::kContinue;
				});
			}
			std::stable_sort(out.begin(), out.end(), [](const OrganVisGroup& a, const OrganVisGroup& b) { return (a.key == "Body") < (b.key == "Body"); });
			std::string names;
			for (const auto& g : out) names += std::format(" {}({}/{})", g.key, g.count[0], g.count[1]);
			logger::info("[OrganVis] {} shapes in {} groups on {:08X} / {:08X}:{}", n, out.size(), up ? up->GetFormID() : 0u, lo ? lo->GetFormID() : 0u, names);
			std::lock_guard lk(g_ovLock);
			// restore the old list's changes first (a new split / a refresh never leaves something hidden or glowing)
			for (auto& gr : g_ov) {
				for (auto& og : gr.geos) {
					if (!og.geo) continue;
					og.geo->SetAppCulled(og.origCulled);
					if (og.glowing) {
						if (auto* l = netimmerse_cast<RE::BSLightingShaderProperty*>(og.geo->GetGeometryRuntimeData().properties[RE::BSGeometry::States::kEffect].get())) {
							l->SetFlags(RE::BSShaderProperty::EShaderPropertyFlag8::kOwnEmit, og.hadOwnEmit);
							if (l->emissiveColor) *l->emissiveColor = og.origEmit;
							l->emissiveMult = og.origEmitMult;
						}
					}
				}
			}
			g_ov = std::move(out);
			g_ovInfo = n ? std::format("마지막 분할: 반쪽 A {:08X} (상체 / 오른쪽 반신), 반쪽 B {:08X} (하체 / 왼쪽 반신) - 메쉬 {}개, {}종류", up ? up->GetFormID() : 0u,
			                              lo ? lo->GetFormID() : 0u, n, g_ov.size()) :
			                   std::string("분할된 반쪽이 없습니다");
		}

		// apply a group's state (main thread)
		void OrganVisApply(OrganVisGroup& a_g)
		{
			for (auto& og : a_g.geos) {
				if (!og.geo) continue;
				const bool halfOn = g_ovHalf == 2 || g_ovHalf == og.half;
				og.geo->SetAppCulled(a_g.visible && halfOn ? og.origCulled : true);
				auto* l = netimmerse_cast<RE::BSLightingShaderProperty*>(og.geo->GetGeometryRuntimeData().properties[RE::BSGeometry::States::kEffect].get());
				if (!l) continue;
				if (a_g.glow && !og.glowing) {
					og.hadOwnEmit = l->flags.all(RE::BSShaderProperty::EShaderPropertyFlag::kOwnEmit);
					if (l->emissiveColor) og.origEmit = *l->emissiveColor;
					og.origEmitMult = l->emissiveMult;
					l->SetFlags(RE::BSShaderProperty::EShaderPropertyFlag8::kOwnEmit, true);
					if (l->emissiveColor) *l->emissiveColor = RE::NiColor(0.15f, 1.0f, 0.25f);
					l->emissiveMult = 2.0f;
					og.glowing = true;
				} else if (!a_g.glow && og.glowing) {
					l->SetFlags(RE::BSShaderProperty::EShaderPropertyFlag8::kOwnEmit, og.hadOwnEmit);
					if (l->emissiveColor) *l->emissiveColor = og.origEmit;
					l->emissiveMult = og.origEmitMult;
					og.glowing = false;
				}
			}
		}
		void OrganVisApplyAll()
		{
			std::lock_guard lk(g_ovLock);
			for (auto& g : g_ov) OrganVisApply(g);
		}

		void __stdcall PageOrgans()
		{
			AutoSave();   // [v49h49g] (the previous frame's changes)
			IG::TextWrapped("%s", "마지막으로 분할된 두 반쪽의 메쉬를 종류별로 보여 줍니다. 체크를 끄면 숨기고, '만 보기'는 그것만 남기고, '강조'는 초록색으로 빛나게 해서 화면에서 바로 찾을 수 있습니다. 분할이 다시 일어나면 '목록 새로고침'을 누르세요.");
			if (IG::Button("목록 새로고침")) Task([]() { OrganVisRefresh(); });
			IG::SameLine();
			if (IG::Button("모두 보이기")) Task([]() { std::lock_guard lk(g_ovLock); for (auto& g : g_ov) { g.visible = true; g.glow = false; OrganVisApply(g); } });
			IG::SameLine();
			if (IG::Button("모두 숨기기")) Task([]() { std::lock_guard lk(g_ovLock); for (auto& g : g_ov) { g.visible = false; OrganVisApply(g); } });
			IG::SameLine();
			if (IG::Button("피부만 숨기기 (안쪽 보기)")) Task([]() { std::lock_guard lk(g_ovLock); for (auto& g : g_ov) { g.visible = g.key != "Body"; OrganVisApply(g); } });
			Note("반쪽:");
			IG::SameLine();
			bool halfChanged = false;
			halfChanged |= IG::RadioButton("양쪽##ovh", &g_ovHalf, 2);
			IG::SameLine();
			halfChanged |= IG::RadioButton("A (상체 / 오른쪽)##ovh", &g_ovHalf, 0);
			IG::SameLine();
			halfChanged |= IG::RadioButton("B (하체 / 왼쪽)##ovh", &g_ovHalf, 1);
			if (halfChanged) Task([]() { OrganVisApplyAll(); });
			{
				std::lock_guard lk(g_ovLock);
				IG::TextColored({ 0.55f, 0.9f, 1.0f, 1.0f }, "%s", g_ovInfo.c_str());
				IG::Separator();
				for (std::size_t i = 0; i < g_ov.size(); ++i) {
					auto& g = g_ov[i];
					bool vis = g.visible, glow = g.glow;
					if (IG::Checkbox(std::format("{}##ovv{}", g.label, i).c_str(), &vis)) {
						Task([i, vis]() { std::lock_guard lk(g_ovLock); if (i < g_ov.size()) { g_ov[i].visible = vis; OrganVisApply(g_ov[i]); } });
					}
					IG::SameLine(300.0f);
					IG::TextColored({ 0.65f, 0.65f, 0.65f, 1.0f }, "A %d / B %d", g.count[0], g.count[1]);
					IG::SameLine(400.0f);
					if (IG::Button(std::format("만 보기##ovs{}", i).c_str())) {
						Task([i]() { std::lock_guard lk(g_ovLock); for (std::size_t k = 0; k < g_ov.size(); ++k) { g_ov[k].visible = k == i; OrganVisApply(g_ov[k]); } });
					}
					IG::SameLine();
					if (IG::Checkbox(std::format("강조##ovg{}", i).c_str(), &glow)) {
						Task([i, glow]() { std::lock_guard lk(g_ovLock); if (i < g_ov.size()) { g_ov[i].glow = glow; OrganVisApply(g_ov[i]); } });
					}
				}
			}
		}

		// ------------------------------------------------------------ HUD

		void __stdcall Hud()
		{
			if (!Settings::Get().hud) {
				return;
			}
			const auto t = Splitter::Get().LastReportTime();
			if (t == Clock::time_point{} || Clock::now() - t > 5s) {
				return;
			}
			auto rep = Splitter::Get().LastReport();
			if (const auto nl = rep.find('\n'); nl != std::string::npos) {
				rep.resize(nl);
			}
			IG::SetNextWindowPos({ 16.0f, 16.0f }, IG::ImGuiCond_Always, { 0.0f, 0.0f });
			IG::SetNextWindowBgAlpha(0.45f);
			const int flags = IG::ImGuiWindowFlags_NoDecoration | IG::ImGuiWindowFlags_NoInputs | IG::ImGuiWindowFlags_AlwaysAutoResize |
			                  IG::ImGuiWindowFlags_NoSavedSettings | IG::ImGuiWindowFlags_NoFocusOnAppearing | IG::ImGuiWindowFlags_NoNav |
			                  IG::ImGuiWindowFlags_NoMove;
			if (IG::Begin("##bsf_hud", nullptr, flags)) {
				IG::TextColored({ 1.0f, 0.6f, 0.5f, 1.0f }, "BodySplit  %s", rep.c_str());
			}
			IG::End();
		}
	}

	void Register()
	{
		if (!SKSEMenuFramework::IsInstalled()) {
			logger::warn("SKSE Menu Framework not installed - tester pages not available (Home key still works)");
			return;
		}
		SKSEMenuFramework::SetSection("BodySplit 테스터");
		// [v49h49s] user 18:10: pages in the order they are used
		SKSEMenuFramework::AddSectionItem("1. 분할 테스트", PageTest);
		SKSEMenuFramework::AddSectionItem("2. 호환 설정 (플레이어 · PDA · 혈흔 · 배 팽창)", PageCompat);
		SKSEMenuFramework::AddSectionItem("3. 절단 위치 · 단면 · 혈흔", PageCut);
		SKSEMenuFramework::AddSectionItem("4. 물리 · 전투 판정", PagePhysics);
		SKSEMenuFramework::AddSectionItem("5. 장기별 보기 · 숨기기 · 강조", PageOrgans);
		SKSEMenuFramework::AddSectionItem("6. 개발 · 진단", PageDev);
		SKSEMenuFramework::AddSectionItem("7. 로그", PageLog);
		SKSEMenuFramework::AddHudElement(Hud);
		logger::info("SKSE Menu Framework tester registered");
	}
}
