#include "Events.h"
#include "HangWatch.h"

#include "DFRule.h"
#include "ModGuards.h"
#include "SceneUtil.h"
#include "Settings.h"
#include "Splitter.h"
#include "UI.h"

#include <Windows.h>
#include <unordered_set>

namespace BSF
{
	namespace
	{
		const char* WeaponTypeName(RE::WEAPON_TYPE a_t)
		{
			switch (a_t) {
			case RE::WEAPON_TYPE::kOneHandSword:
				return "1hsword";
			case RE::WEAPON_TYPE::kOneHandDagger:
				return "dagger";
			case RE::WEAPON_TYPE::kOneHandAxe:
				return "1haxe";
			case RE::WEAPON_TYPE::kOneHandMace:
				return "mace";
			case RE::WEAPON_TYPE::kTwoHandSword:
				return "2hsword";
			case RE::WEAPON_TYPE::kTwoHandAxe:
				return "2haxe";  // also warhammers
			default:
				return "other";
			}
		}
	}

	void CombatEvents::Register()
	{
		auto* holder = RE::ScriptEventSourceHolder::GetSingleton();
		holder->AddEventSink<RE::TESHitEvent>(Get());
		holder->AddEventSink<RE::TESDeathEvent>(Get());
		holder->AddEventSink<RE::TESEquipEvent>(Get());
		holder->AddEventSink<RE::TESActivateEvent>(Get());
		logger::info("hit/death/equip/activate sinks registered");
	}

	RE::BSEventNotifyControl CombatEvents::ProcessEvent(const RE::TESHitEvent* a_event, RE::BSTEventSource<RE::TESHitEvent>*)
	{
		if (!a_event || !a_event->target || !a_event->cause) {
			return RE::BSEventNotifyControl::kContinue;
		}
		auto* target = a_event->target->As<RE::Actor>();
		auto* attacker = a_event->cause->As<RE::Actor>();
		if (target && target->IsPlayerRef()) {
			Tester::NotePlayerHit(a_event->cause.get(), a_event->source, a_event->projectile, static_cast<std::uint32_t>(a_event->flags.underlying()));
		}
		// [+] tester: the test bandit's hit on the player -> lethal + forced body split
		if (target && attacker &&
			((target->IsPlayerRef() && Tester::IsTestAttacker(attacker) &&
				 Tester::TestHitCounts(a_event->source, a_event->projectile, a_event->flags.any(RE::TESHitEvent::Flag::kBashAttack))) ||
				(Tester::IsTestPair(attacker, target) && Tester::PairHitCounts(a_event->source, a_event->flags.any(RE::TESHitEvent::Flag::kBashAttack))))) {
			std::string swing;
			if (auto* proc = attacker->GetActorRuntimeData().currentProcess; proc && proc->high && proc->high->attackData) {
				swing = ToLower(proc->high->attackData->event.c_str());
			}
			auto h = attacker->GetHandle();
			auto th = target->GetHandle();
			const bool isPlayer = target->IsPlayerRef();
			SKSE::GetTaskInterface()->AddTask([h, th, swing, isPlayer]() {
				auto a = h.get();
				auto t = th.get();
				if (!a || !t) {
					return;
				}
				if (isPlayer) {
					Tester::OnPlayerHitByTester(a.get(), swing);
				} else {
					Tester::OnNpcHitByTester(a.get(), t.get(), swing);
				}
			});
			return RE::BSEventNotifyControl::kContinue;
		}
		if (!target || !attacker || Splitter::Get().IsCopy(target->GetFormID())) {
			return RE::BSEventNotifyControl::kContinue;
		}
		auto* weapon = RE::TESForm::LookupByID<RE::TESObjectWEAP>(a_event->source);
		if (!weapon || !weapon->IsMelee()) {
			return RE::BSEventNotifyControl::kContinue;  // spells, arrows, unarmed
		}

		// [v0.9] corpse hit fallback: if the ProcessHit hook never saw this hit on a dead actor (engine path not taken for
		// corpses), decide from the hit event - position = the victim node nearest to the attacker's weapon
		if (target->IsDead() && Settings::Get().enabled && Settings::Get().dfRules && !Splitter::Get().IsSplitVictim(target->GetFormID())) {
			const bool power = a_event->flags.any(RE::TESHitEvent::Flag::kPowerAttack);
			const bool blocked = a_event->flags.any(RE::TESHitEvent::Flag::kHitBlocked);
			const auto wid = weapon->GetFormID();
			SKSE::GetTaskInterface()->AddTask([th = target->GetHandle(), ah = attacker->GetHandle(), power, blocked, wid]() {
				auto t = th.get();
				auto a = ah.get();
				if (t && a) {
					CombatEvents::Get()->OnCorpseHitEvent(t.get(), a.get(), wid, power, blocked);
				}
			});
		}

		LastHit hit;
		hit.time = Clock::now();
		hit.fromPlayer = attacker->IsPlayerRef();
		hit.power = a_event->flags.any(RE::TESHitEvent::Flag::kPowerAttack);
		hit.weaponType = weapon->GetWeaponType();
		hit.blocked = a_event->flags.any(RE::TESHitEvent::Flag::kHitBlocked);
		hit.weapon = weapon->GetFormID();
		hit.attacker = attacker->GetHandle();
		if (auto* proc = attacker->GetActorRuntimeData().currentProcess; proc && proc->high && proc->high->attackData) {
			hit.attackEvent = ToLower(proc->high->attackData->event.c_str());
		}
		_lastHits[target->GetFormID()] = std::move(hit);

		if (_lastHits.size() > 256) {  // keep the map small
			const auto cutoff = Clock::now() - 10s;
			std::erase_if(_lastHits, [&](const auto& p) { return p.second.time < cutoff; });
		}
		return RE::BSEventNotifyControl::kContinue;
	}

	bool CombatEvents::IsSplitBlow(const LastHit& a_hit) const
	{
		auto& cfg = Settings::Get();
		if (std::chrono::duration<float>(Clock::now() - a_hit.time).count() > cfg.hitWindowSec) {
			return false;
		}
		if (cfg.playerAttackerOnly && !a_hit.fromPlayer) {
			return false;
		}
		if (cfg.requirePowerAttack && !a_hit.power) {
			return false;
		}
		const std::string wt = WeaponTypeName(a_hit.weaponType);
		if (!cfg.weaponTypes.empty() && std::find(cfg.weaponTypes.begin(), cfg.weaponTypes.end(), wt) == cfg.weaponTypes.end()) {
			return false;
		}
		// attack direction: horizontal swings are recognised by their attack event name (e.g. attackPowerStartLeft)
		if (!cfg.attackEventFilter.empty()) {
			const bool match = std::any_of(cfg.attackEventFilter.begin(), cfg.attackEventFilter.end(),
				[&](const std::string& f) { return a_hit.attackEvent.find(f) != std::string::npos; });
			if (!match) {
				return false;
			}
		}
		return true;
	}

	RE::BSEventNotifyControl CombatEvents::ProcessEvent(const RE::TESDeathEvent* a_event, RE::BSTEventSource<RE::TESDeathEvent>*)
	{
		if (!a_event || !a_event->actorDying || a_event->dead) {
			return RE::BSEventNotifyControl::kContinue;  // react on "dying" (first event), not on "dead"
		}
		auto* victim = a_event->actorDying->As<RE::Actor>();
		if (!victim || Splitter::Get().IsCopy(victim->GetFormID())) {
			return RE::BSEventNotifyControl::kContinue;
		}
		ModGuards::RagWatch(victim);   // [v49h48p] log only: what this dead NPC's graph is told / does for 240 s
		// [+ 02:47 user] tester: the player's killing hit on the weak neutral test NPC always splits it
		if (auto* killer = a_event->actorKiller ? a_event->actorKiller->As<RE::Actor>() : nullptr;
			killer && killer->IsPlayerRef() && Tester::IsPlayerHitTarget(victim) && !Splitter::Get().IsSplitVictim(victim->GetFormID())) {
			{
				std::lock_guard lk(_snapLock);
				_snaps.erase(victim->GetFormID());
			}
			_lastHits.erase(victim->GetFormID());
			Tester::OnPlayerHitTargetDied(victim, killer);
			return RE::BSEventNotifyControl::kContinue;
		}
		// [+ 06:29 user] tester: 10-fighter battle with "forced split on death" on - every fighter's death splits the torso
		if (Tester::BattleForceSplit() && Tester::IsBattleFighter(victim) && !Splitter::Get().IsSplitVictim(victim->GetFormID())) {
			{
				std::lock_guard lk(_snapLock);
				_snaps.erase(victim->GetFormID());
			}
			_lastHits.erase(victim->GetFormID());
			Tester::OnBattleFighterDied(victim, a_event->actorKiller ? a_event->actorKiller->As<RE::Actor>() : nullptr);
			return RE::BSEventNotifyControl::kContinue;
		}
		auto& cfg = Settings::Get();
		// [v49h49r] user 17:55: a death by an enemy's blow always splits the chosen way (Tester.iForceDeathCut / iForceDeathWho) - the blow's
		// direction, the chance and DF's rules are not asked; the killer stays the killer
		if (cfg.testForceDeathCut > 0 && !Splitter::Get().IsSplitVictim(victim->GetFormID())) {
			auto* killer = a_event->actorKiller ? a_event->actorKiller->As<RE::Actor>() : nullptr;
			if (killer && killer != victim && Tester::ForceDeathApplies(victim)) {
				{
					std::lock_guard lk(_snapLock);
					_snaps.erase(victim->GetFormID());
				}
				_lastHits.erase(victim->GetFormID());
				Tester::OnForcedDeath(victim, killer);
				return RE::BSEventNotifyControl::kContinue;
			}
		}
		// [v49h48o] Physics.bRagdollDeathPush: the blow's push for a melee death (dropped again if the split / stab path takes this death)
		if (cfg.ragdollDeathPush && !victim->IsPlayerRef()) {
			std::string swing;
			if (auto* killer = a_event->actorKiller ? a_event->actorKiller->As<RE::Actor>() : nullptr) {
				if (auto* proc = killer->GetActorRuntimeData().currentProcess; proc && proc->high && proc->high->attackData) {
					swing = ToLower(proc->high->attackData->event.c_str());
				}
			}
			Splitter::Get().QueueDeathPush(victim, swing);
		}
		if (cfg.dfRules) {
			// [v0.8] the fatal hit as Actor::ProcessHit saw it (position, attacker, weapon, flags)
			HitSnap snap;
			bool have = false;
			{
				std::lock_guard lk(_snapLock);
				if (auto s = _snaps.find(victim->GetFormID()); s != _snaps.end()) {
					snap = s->second;
					have = true;
					_snaps.erase(s);
				}
			}
			_lastHits.erase(victim->GetFormID());
			if (!have) {
				if (cfg.debugLog) {
					logger::info("[DFRule] death of {:08X}: no hit recorded (not killed by a hit)", victim->GetFormID());
				}
				return RE::BSEventNotifyControl::kContinue;
			}
			const float age = std::chrono::duration<float>(Clock::now() - snap.time).count();
			if (age > std::max(cfg.hitWindowSec, 1.0f)) {
				if (cfg.debugLog) {
					logger::info("[DFRule] death of {:08X}: last hit {:.2f}s old - not the killing blow", victim->GetFormID(), age);
				}
				return RE::BSEventNotifyControl::kContinue;
			}
			DecideDF(victim, snap, age);
			return RE::BSEventNotifyControl::kContinue;
		}
		auto it = _lastHits.find(victim->GetFormID());
		if (it == _lastHits.end()) {
			return RE::BSEventNotifyControl::kContinue;
		}
		const LastHit hit = it->second;
		_lastHits.erase(it);

		// [12/06 v45a] dagger / bare hands: a deep stab instead of a split
		{
			auto atk = hit.attacker.get();
			if (std::string sw; Splitter::Get().WantsStab(atk.get(), RE::TESForm::LookupByID<RE::TESObjectWEAP>(hit.weapon), false, &sw)) {
				logger::info("death of {:08X}: {} -> deep stab", victim->GetFormID(), sw);
				Splitter::Get().QueueStab(victim, "stab", false, 0, false, hit.weapon, hit.power);
				return RE::BSEventNotifyControl::kContinue;
			}
		}
		if (!IsSplitBlow(hit)) {
			if (cfg.debugLog) {
				logger::info("death of {:08X}: not a split blow (power={} event='{}')", victim->GetFormID(), hit.power, hit.attackEvent);
			}
			return RE::BSEventNotifyControl::kContinue;
		}
		std::uniform_real_distribution<float> roll(0.0f, 100.0f);
		if (roll(_rng) >= cfg.chance) {
			return RE::BSEventNotifyControl::kContinue;
		}
		Splitter::Get().TryQueue(victim, hit.attackEvent.empty() ? "kill" : hit.attackEvent.c_str(), false, hit.attackEvent);
		return RE::BSEventNotifyControl::kContinue;
	}

	void CombatEvents::OnCorpseHit(RE::Actor* a_victim)
	{
		auto& cfg = Settings::Get();
		if (!a_victim || !cfg.enabled || !cfg.dfRules || Splitter::Get().IsCopy(a_victim->GetFormID()) ||
			Splitter::Get().IsSplitVictim(a_victim->GetFormID())) {
			return;
		}
		HitSnap snap;
		{
			std::lock_guard lk(_snapLock);
			auto s = _snaps.find(a_victim->GetFormID());
			if (s == _snaps.end()) {
				return;
			}
			snap = s->second;
			_snaps.erase(s);
		}
		const float age = std::chrono::duration<float>(Clock::now() - snap.time).count();
		_corpseDone[a_victim->GetFormID()] = Clock::now();
		if (_corpseDone.size() > 128) {
			const auto cutoff = Clock::now() - 10s;
			std::erase_if(_corpseDone, [&](const auto& p) { return p.second < cutoff; });
		}
		DecideDF(a_victim, snap, age, true);
	}

	void CombatEvents::MarkCorpseHook(RE::FormID a_id)
	{
		_corpseHook[a_id] = Clock::now();
		if (_corpseHook.size() > 128) {
			const auto cutoff = Clock::now() - 10s;
			std::erase_if(_corpseHook, [&](const auto& p) { return p.second < cutoff; });
		}
	}

	void CombatEvents::OnCorpseHitEvent(RE::Actor* a_victim, RE::Actor* a_attacker, RE::FormID a_weapon, bool a_power, bool a_blocked)
	{
		const auto id = a_victim->GetFormID();
		const auto now = Clock::now();
		if (auto it = _corpseDone.find(id); it != _corpseDone.end() && now - it->second < 1500ms) {
			return;  // the ProcessHit hook handled it (exact hit position)
		}
		if (auto it = _corpseHook.find(id); it != _corpseHook.end() && now - it->second < 1500ms) {
			return;  // the hook saw this hit and decides it in its own task
		}
		if (Splitter::Get().IsCopy(id) || Splitter::Get().IsSplitVictim(id)) {
			return;
		}
		auto* a3d = a_attacker->Get3D();
		auto* wnode = a3d ? a3d->GetObjectByName("WEAPON") : nullptr;
		if (!wnode && a3d) {
			wnode = a3d->GetObjectByName("NPC R Hand [RHnd]");
		}
		auto* v3d = a_victim->Get3D();
		if (!wnode || !v3d) {
			return;
		}
		static constexpr const char* kNodes[] = { "NPC Spine [Spn0]", "NPC Spine1 [Spn1]", "NPC Spine2 [Spn2]", "NPC Pelvis [Pelv]", "NPC Neck [Neck]",
			"NPC L Forearm [LLar]", "NPC R Forearm [RLar]", "NPC L Calf [LClf]", "NPC R Calf [RClf]", "NPC L Thigh [LThg]", "NPC R Thigh [RThg]" };
		float best = 1e9f;
		RE::NiPoint3 pos;
		for (auto* n : kNodes) {
			if (auto* o = v3d->GetObjectByName(n)) {
				const float d = o->world.translate.GetDistance(wnode->world.translate);
				if (d < best) {
					best = d;
					pos = o->world.translate;
				}
			}
		}
		if (best > 250.0f) {
			return;
		}
		HitSnap s;
		s.time = now;
		s.pos = pos;
		s.aggressor = a_attacker->GetHandle();
		s.weapon = a_weapon;
		s.flags = (a_power ? static_cast<std::uint32_t>(RE::HitData::Flag::kPowerAttack) : 0u) | (a_blocked ? static_cast<std::uint32_t>(RE::HitData::Flag::kBlocked) : 0u);
		if (auto* proc = a_attacker->GetActorRuntimeData().currentProcess; proc && proc->high && proc->high->attackData) {
			s.swing = ToLower(proc->high->attackData->event.c_str());
		}
		logger::info("[DFRule] corpse hit {:08X} without a ProcessHit record - hit event fallback (nearest node {:.0f} u from the weapon)", id, best);
		_corpseDone[id] = now;
		DecideDF(a_victim, s, 0.0f, true);
	}

	// [v49f] the head is already a separate piece: Next-Gen was let through on this actor, or a decapitation neck stump is shown on it
	// ('...NeckGore' - Next-Gen Decapitations / vanilla, the same test GeometrySplit::AttachNeckBone uses)
	static bool HeadAlreadyOff(RE::Actor* a_actor)
	{
		if (!a_actor) return false;
		if (ModGuards::WasDecapitated(a_actor->GetFormID())) return true;
		bool stump = false;
		if (auto* root = SceneUtil::Body3D(a_actor)) {
			RE::BSVisit::TraverseScenegraphGeometries(root, [&](RE::BSGeometry* g) {
				std::string nm = g->name.c_str();
				std::transform(nm.begin(), nm.end(), nm.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
				if (nm.find("neckgore") != std::string::npos && !g->GetAppCulled()) {
					stump = true;
					return RE::BSVisit::BSVisitControl::kStop;
				}
				return RE::BSVisit::BSVisitControl::kContinue;
			});
		}
		return stump;
	}

	void CombatEvents::DecideDF(RE::Actor* a_victim, const HitSnap& a_hit, float a_age, bool a_corpse)
	{
		auto& cfg = Settings::Get();
		if (!cfg.enabled || Splitter::Get().IsCopy(a_victim->GetFormID())) {
			return;
		}
		if (const char* ex = Splitter::Excluded(a_victim)) {   // [v46d] player / followers: this mod stays out, DF / Next-Gen are untouched
			if (cfg.debugLog) {
				logger::info("[DFRule] {} of {:08X}: {}", a_corpse ? "corpse hit" : "death", a_victim->GetFormID(), ex);
			}
			return;
		}
		auto attacker = a_hit.aggressor.get();
		auto* weapon = RE::TESForm::LookupByID<RE::TESObjectWEAP>(a_hit.weapon);
		const auto flags = static_cast<RE::HitData::Flag>(a_hit.flags);
		using F = RE::HitData::Flag;
		const bool power = (a_hit.flags & static_cast<std::uint32_t>(F::kPowerAttack)) != 0;
		const bool blocked = (a_hit.flags & static_cast<std::uint32_t>(F::kBlocked)) != 0;
		(void)flags;
		if (weapon && !weapon->IsMelee()) {
			logger::info("[DFRule] death of {:08X}: killed by a ranged weapon '{}' - no torso split", a_victim->GetFormID(), weapon->GetName());
			return;
		}
		// [12/06 v45a] a dagger / bare-hand killing blow: a deep stab instead of a split (Settings [Stab])
		if (std::string sw; Splitter::Get().WantsStab(attacker.get(), weapon, a_corpse, &sw)) {
			logger::info("[DFRule] {} of {:08X}: {} -> deep stab (no split)", a_corpse ? "corpse hit" : "death", a_victim->GetFormID(), sw);
			if (Splitter::Get().QueueStab(a_victim, a_corpse ? "stab-corpse" : "stab", false, 0, false, a_hit.weapon, power)) {
				return;
			}
		} else if (!sw.empty()) {
			logger::info("[DFRule] {} of {:08X}: no deep stab - {}", a_corpse ? "corpse hit" : "death", a_victim->GetFormID(), sw);
			return;   // a stab weapon that rolled no stab does not split the trunk either
		}
		// [v49f 12/08] user 05:28 (bandits, male and female: a whole head lay apart while the body halves showed the brain / head section).
		// Log 05:16-05:18: '산적' FF00262E lost its head to Next-Gen at 05:16:04 (a HORIZONTAL head blow - the normal decapitation) and at
		// 05:18:15 a VERTICAL blow on its corpse split it down the midline: the split drew the head section of a head that was already a
		// separate piece. A body whose head is off (Next-Gen let through on it, or a neck stump on its body) is never split down the
		// midline - any actor (leveled or not: the test is on this actor's own state, not its kind); DF's rules decide the blow instead.
		if (SwingProbe::PeekSagittal(a_victim->GetFormID()) && HeadAlreadyOff(a_victim)) {
			logger::info("[DFRule] {} of {:08X}: a vertical blow, but its head is already off ({}) - no midline split, DF's rules decide", a_corpse ? "corpse hit" : "death",
				a_victim->GetFormID(), ModGuards::WasDecapitated(a_victim->GetFormID()) ? "Next-Gen decapitated it" : "neck stump on the body");
			SwingProbe::TakeSagittal(a_victim->GetFormID(), nullptr);   // consume the verdict
			if (SwingProbe::DropBlowMark(a_victim->GetFormID())) {   // [v49h65] no midline split: the blow's mark goes too
				logger::info("[DFRule] {:08X}: the blow's midline mark dropped (no midline split on it) - later vertical blows are judged afresh", a_victim->GetFormID());
			}
		} else if (SwingProbe::PeekSagittal(a_victim->GetFormID())) {
			logger::info("[DFRule] {} of {:08X}: the blow went in vertically -> midline split (DF's rules not asked)",
				a_corpse ? "corpse hit" : "death", a_victim->GetFormID());
			++_dfStats[1];
			Splitter::Get().TryQueue(a_victim, a_corpse ? "swing-sagittal-corpse" : "swing-sagittal", false, a_hit.swing);
			return;
		}
		const auto r = DFRule::Evaluate(a_victim, attacker.get(), weapon, &a_hit.pos, power, blocked, _rng, a_corpse);
		const char* name = a_victim->GetName();
		const std::string msg = std::format("[DFRule] {} of '{}' {:08X} by {:08X} (hit {:.2f}s before, swing '{}', flags {:X}, dmg {:.1f}) | {}",
			a_corpse ? "corpse hit" : "death", name ? name : "?", a_victim->GetFormID(), attacker ? attacker->GetFormID() : 0, a_age, a_hit.swing,
			a_hit.flags, a_hit.damage, r.why);
		logger::info("{}", msg);
		++_dfStats[r.split ? 1 : 0];
		if (!r.split) {
			return;
		}
		Splitter::Get().TryQueue(a_victim, a_corpse ? "df-rule-corpse" : "df-rule", false, a_hit.swing);
	}

	void CombatEvents::OnProcessHit(RE::Actor* a_victim, const RE::HitData& a_hit)
	{
		// [v49h48q] user 12/17 23:30: with General.bExcludePlayer off the player was still never split in the field - this early return
		// (from v0.8, before the option existed) dropped every hit on the player, so its death always read "no hit recorded". The player
		// now follows the option (Splitter::Excluded); with the option on nothing changes, and followers are untouched here.
		if (!a_victim || (a_victim->IsPlayerRef() && Splitter::Excluded(a_victim)) || Splitter::Get().IsCopy(a_victim->GetFormID())) {
			return;
		}
		HitSnap s;
		s.time = Clock::now();
		s.pos = a_hit.hitPosition;
		s.aggressor = a_hit.aggressor;
		s.weapon = a_hit.weapon ? a_hit.weapon->GetFormID() : 0;
		s.flags = a_hit.flags.underlying();
		s.damage = a_hit.totalDamage;
		if (auto agg = a_hit.aggressor.get()) {
			if (auto* proc = agg->GetActorRuntimeData().currentProcess; proc && proc->high && proc->high->attackData) {
				s.swing = ToLower(proc->high->attackData->event.c_str());
			}
		}
		std::lock_guard lk(_snapLock);
		_snaps[a_victim->GetFormID()] = std::move(s);
		if (_snaps.size() > 256) {
			const auto cutoff = Clock::now() - 10s;
			std::erase_if(_snaps, [&](const auto& p) { return p.second.time < cutoff; });
		}
	}

	namespace
	{
		struct ProcessHitHook
		{
			// bool Actor::ProcessHit(Actor* victim, HitData& hit) - the call inside the engine's hit handler that Dismembering
			// Framework hooks too. The original target is read from the call site, so both hooks chain (load order does not matter).
			static bool thunk(RE::Actor* a_victim, RE::HitData& a_hit)
			{
				const bool on = Settings::Get().enabled && Settings::Get().dfRules;
				// [v0.9 11/28] a corpse (dead before this hit) gets no death event: decide right after the hit, in a task
				const bool corpse = on && a_victim && a_victim->IsDead();
				if (corpse) {
					// [v0.9 fix] the hit event (and its fallback task) is sent from inside the original call - mark the hit first,
					// so the fallback (rough position) never runs for a hit this hook decides with the exact position
					CombatEvents::Get()->MarkCorpseHook(a_victim->GetFormID());
				}
				HangWatch::Scope hw("ProcessHit hook (before DF / the game)");
				if (on) {
					CombatEvents::Get()->OnProcessHit(a_victim, a_hit);
				}
				if (a_victim && Settings::Get().enabled) {
					HitFeed::FromHitData(a_victim, a_hit);   // [v33w] every victim, the player too: where the blow landed
					Splitter::NoteFollower(a_victim);         // [v46d] a follower stays excluded as a corpse (the follow flag may be cleared at death)
				}
				// [12/05 v35b] the blow's path decides horizontal / midline BEFORE Dismembering Framework (the next hook in the chain)
				// cuts the head off: for exactly this call DF's "can be dismembered" global of the victim's class reads 0
				SwingProbe::Verdict sv;
				// [v45a] a dagger / bare-hand blow ends in a deep stab, never a midline split: no blade-path verdict (and no DF block) for it
				bool stabWeapon = false;
				if (Settings::Get().stabOn && a_victim) {
					auto agg = a_hit.aggressor.get();
					const std::string wc = ToLower(DFRule::WeaponClass(agg.get(), a_hit.weapon));
					const auto& sws = Settings::Get().stabWeapons;
					stabWeapon = std::find(sws.begin(), sws.end(), wc) != sws.end();
				}
				// [v46d] an excluded actor (player / follower, General.bExcludePlayer / bExcludeFollowers) gets no verdict at all: no midline
				// mark, so neither Dismembering Framework's limb cuts nor Next-Gen's decapitation is held back for it
				if (a_victim && !stabWeapon && !Splitter::Excluded(a_victim) && Settings::Get().enabled && Settings::Get().sagittalBySwing) {   // [v49h48q] the player too when not excluded
					sv = SwingProbe::Classify(a_victim, a_hit);
				}
				// [v40] marked now, before DF / the game see the hit: DF processes the fatal hit later, on the death event (ProcessDeferredHit),
				// and its guard (ModGuards) must already know this body is being cut down the midline
				if (sv.sagittal) {
					SwingProbe::MarkMidlineAtBlow(a_victim->GetFormID());   // [v49h65] provisional until the split starts
				}
				// [v49 test build] the tester's forced-midline battle: marked here, at the blow, like a measured vertical blade path - the
				// forced split itself is only queued at the death, after Dismembering Framework / Next-Gen have handled the fatal hit
				if (a_victim && !sv.sagittal && Tester::MarkMidlineAtHit(a_victim->GetFormID()) && !SwingProbe::IsMidline(a_victim->GetFormID())) {
					SwingProbe::MarkMidlineAtBlow(a_victim->GetFormID());   // [v49h65] the forced split marks it for real when it starts
					logger::info("[Swing] {:08X}: forced midline battle - marked as a midline cut at the blow (before DF / Next-Gen)", a_victim->GetFormID());
				}
				RE::TESGlobal* dfGate = nullptr;
				float dfGateWas = 0.0f;
				const bool midHalf = a_victim && SwingProbe::IsMidline(a_victim->GetFormID());
				// [v49h49r] the forced midline death (Tester.iForceDeathCut 3): Dismembering Framework is held back on every blow on a chosen
				// victim, so the killing blow takes no head / limb before the midline split (the blow is not known to be lethal yet)
				const bool forcedMid = a_victim && Tester::ForceDeathMidline(a_victim);
				if ((sv.sagittal || midHalf || forcedMid) && Settings::Get().sagittalBlockDF) {
					const char* who = a_victim->IsPlayerRef() ? "Player" : (DFRule::IsNpcVictim(a_victim) ? "NPC" : "Other");
					dfGate = RE::TESForm::LookupByEditorID<RE::TESGlobal>(std::format("DF_Cond_Global_{}_CanBeDismembered_GV", who));
					if (dfGate) {
						dfGateWas = dfGate->value;
						dfGate->value = 0.0f;
					}
					logger::info("[Swing] {:08X}: {} - DF dismemberment {} for this hit", a_victim->GetFormID(),
						sv.sagittal ? "midline cut" : forcedMid && !midHalf ? "forced midline death on (Tester.iForceDeathCut 3)" :
						"a half of a midline split (its head is already cut in two: no decapitation, no limb cut)",
						dfGate ? "held back (DF_Cond_Global_" + std::string(who) + "_CanBeDismembered_GV = 0)" : std::string("NOT held back (DF global not found)"));
				}
				HangWatch::Mark("ProcessHit -> next hook / the game's hit (DF, Next-Gen, vanilla)");
				const bool r = func(a_victim, a_hit);
				HangWatch::Mark("ProcessHit hook (after the game's hit)");
				if (dfGate) {
					dfGate->value = dfGateWas;
				}
				if (corpse) {
					if (auto* ti = SKSE::GetTaskInterface()) {
						ti->AddTask([h = a_victim->GetHandle()]() {
							if (auto v = h.get()) {
								CombatEvents::Get()->OnCorpseHit(v.get());
							}
						});
					}
				}
				return r;
			}
			static inline REL::Relocation<decltype(thunk)> func;
		};
	}

	void CombatEvents::InstallHitHook()
	{
		REL::Relocation<std::uintptr_t> target{ RELOCATION_ID(37673, 38627) };
		const auto site = target.address() + REL::Relocate(0x3C0, 0x4A8);
		const auto op = *reinterpret_cast<const std::uint8_t*>(site);
		if (op != 0xE8) {
			logger::error("[DFRule] ProcessHit call site {:X}: opcode {:02X} is not a call - hook NOT installed", site, op);
			return;
		}
		SKSE::AllocTrampoline(14);
		ProcessHitHook::func = SKSE::GetTrampoline().write_call<5>(site, ProcessHitHook::thunk);
		logger::info("[DFRule] ProcessHit hooked at {:X} (previous target {:X})", site, ProcessHitHook::func.address());
	}

	namespace
	{
		// "module+offset" of the callers (the event is sent from inside the equip/unequip call, so the stack shows who asked)
		std::string CallStack(int a_skip, int a_max)
		{
			void* frames[48]{};
			const auto n = ::RtlCaptureStackBackTrace(static_cast<DWORD>(a_skip), 48, frames, nullptr);
			std::string out;
			int shown = 0;
			for (USHORT i = 0; i < n && shown < a_max; ++i) {
				HMODULE mod = nullptr;
				if (!::GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
						static_cast<LPCWSTR>(frames[i]), &mod) || !mod) {
					continue;
				}
				char path[MAX_PATH]{};
				::GetModuleFileNameA(mod, path, MAX_PATH);
				const char* file = std::strrchr(path, '\\');
				file = file ? file + 1 : path;
				const auto off = reinterpret_cast<std::uintptr_t>(frames[i]) - reinterpret_cast<std::uintptr_t>(mod);
				out += std::format("{}{}+{:X}", shown ? " < " : "", file, off);
				++shown;
			}
			return out;
		}
	}

	RE::BSEventNotifyControl CombatEvents::ProcessEvent(const RE::TESEquipEvent* a_event, RE::BSTEventSource<RE::TESEquipEvent>*)
	{
		if (!a_event || !a_event->actor) {
			return RE::BSEventNotifyControl::kContinue;
		}
		auto& sp = Splitter::Get();
		const auto id = a_event->actor->GetFormID();
		const bool copy = sp.IsCopy(id);
		if (!copy && !sp.IsSplitVictim(id)) {
			return RE::BSEventNotifyControl::kContinue;
		}
		auto* form = RE::TESForm::LookupByID(a_event->baseObject);
		auto* actor = a_event->actor->As<RE::Actor>();
		logger::info("[Equip] {} {:08X} {} '{}' ({:08X}) dead={} | {}", copy ? "COPY" : "victim", id, a_event->equipped ? "EQUIP" : "UNEQUIP",
			form ? form->GetName() : "?", a_event->baseObject, actor && actor->IsDead(), CallStack(1, 14));
		if (copy && !a_event->equipped && actor) {
			sp.OnCopyUnequip(actor, a_event->baseObject);
		}
		if (actor) {
			sp.OnHeldEquipEvent(actor, a_event->baseObject, a_event->equipped);   // [v49h49m] a half held for PDA: remnant back before the next step
		}
		return RE::BSEventNotifyControl::kContinue;
	}

	// [13:50] the lower half is the copy (activation blocked: its items are only copies). The player activating it gets the
	// victim's loot menu instead - looting works from either half, and SyncLoot then takes the item off both.
	RE::BSEventNotifyControl CombatEvents::ProcessEvent(const RE::TESActivateEvent* a_event, RE::BSTEventSource<RE::TESActivateEvent>*)
	{
		if (!a_event || !a_event->objectActivated || !a_event->actionRef || !Settings::Get().lootFromLower) {
			return RE::BSEventNotifyControl::kContinue;
		}
		auto& sp = Splitter::Get();
		const auto copyId = a_event->objectActivated->GetFormID();
		if (!a_event->actionRef->IsPlayerRef() || !sp.IsCopy(copyId)) {
			return RE::BSEventNotifyControl::kContinue;
		}
		const auto victim = sp.VictimOfCopy(copyId);
		SKSE::GetTaskInterface()->AddTask([victim, copyId]() {
			auto v = victim.get();
			auto* player = RE::PlayerCharacter::GetSingleton();
			if (!v || !player) {
				logger::info("[Loot] lower half {:08X} activated - no victim any more (cleaned up)", copyId);
				return;
			}
			logger::info("[Loot] lower half {:08X} activated -> opening the victim {:08X}'s inventory", copyId, v->GetFormID());
			v->ActivateRef(player, 0, nullptr, 0, false);
		});
		return RE::BSEventNotifyControl::kContinue;
	}

	// ---------------------------------------------------------------- [16:45] QuickLoot EE on the lower half

	void CrosshairRedirect::Register()
	{
		if (auto* src = SKSE::GetCrosshairRefEventSource()) {
			src->AddEventSink(Get());
			logger::info("[QuickLoot] crosshair sink registered (lower half -> victim for QuickLoot EE, Copy.bQuickLootLower)");
		} else {
			logger::warn("[QuickLoot] SKSE crosshair event source not available - lower-half QuickLoot off");
		}
	}

	RE::BSEventNotifyControl CrosshairRedirect::ProcessEvent(const SKSE::CrosshairRefEvent* a_event, RE::BSTEventSource<SKSE::CrosshairRefEvent>*)
	{
		if (!a_event || !a_event->crosshairRef || !Settings::Get().quickLootLower) {
			return RE::BSEventNotifyControl::kContinue;
		}
		auto& sp = Splitter::Get();
		const auto id = a_event->crosshairRef->GetFormID();
		if (!sp.IsCopy(id)) {
			// [v49h74c] Next-Gen Decapitations' severed head: QuickLoot gets the body, as the head's own activation does (the head
			// carries copies of the head equipment - looting them doubled the helmet, user 12/25 16:44)
			if (auto* body = Settings::Get().quickLootNgdHead ? sp.NgdHeadOwner(a_event->crosshairRef.get()) : nullptr) {
				const_cast<SKSE::CrosshairRefEvent*>(a_event)->crosshairRef = RE::NiPointer<RE::TESObjectREFR>(body);
			}
			return RE::BSEventNotifyControl::kContinue;
		}
		auto victim = sp.VictimOfCopy(id).get();
		if (!victim || victim->IsDisabled() || victim->IsMarkedForDeletion()) {
			return RE::BSEventNotifyControl::kContinue;
		}
		// the event object is SKSE's own, built for this one dispatch; later sinks (QuickLoot) read the victim from it
		const_cast<SKSE::CrosshairRefEvent*>(a_event)->crosshairRef = RE::NiPointer<RE::TESObjectREFR>(victim.get());
		if (id != _lastLogged && _logs < 30) {
			_lastLogged = id;
			++_logs;
			logger::info("[QuickLoot] crosshair on lower half {:08X} -> later crosshair sinks (QuickLoot EE) get the victim {:08X} '{}'", id, victim->GetFormID(),
				victim->GetDisplayFullName());
		}
		return RE::BSEventNotifyControl::kContinue;
	}

	// ---------------------------------------------------------------- debug key

	void InputEvents::Register()
	{
		if (Settings::Get().forceSplitKey == 0 && Settings::Get().observeKey == 0) {
			return;
		}
		if (auto* mgr = RE::BSInputDeviceManager::GetSingleton()) {
			mgr->AddEventSink(Get());
			logger::info("test key registered: 0x{:X}", Settings::Get().forceSplitKey);
		}
	}

	RE::BSEventNotifyControl InputEvents::ProcessEvent(RE::InputEvent* const* a_event, RE::BSTEventSource<RE::InputEvent*>*)
	{
		if (!a_event) {
			return RE::BSEventNotifyControl::kContinue;
		}
		for (auto* e = *a_event; e; e = e->next) {
			if (e->GetEventType() != RE::INPUT_EVENT_TYPE::kButton || e->GetDevice() != RE::INPUT_DEVICE::kKeyboard) {
				continue;
			}
			auto* button = e->AsButtonEvent();
			if (!button || !button->IsDown()) {
				continue;
			}
			if (Settings::Get().turntableKey != 0 && button->GetIDCode() == Settings::Get().turntableKey) {
				SKSE::GetTaskInterface()->AddTask([]() { Tester::TurntableStart(); });
				continue;
			}
			if (Settings::Get().probeKey != 0 && button->GetIDCode() == Settings::Get().probeKey) {
				SKSE::GetTaskInterface()->AddTask([]() { Tester::ProbeNext(); });
				continue;
			}
			if (Settings::Get().observeKey != 0 && button->GetIDCode() == Settings::Get().observeKey) {
				SKSE::GetTaskInterface()->AddTask([]() { Tester::ObserveNext(); });
				continue;
			}
			if (Settings::Get().forceSplitKey == 0 || button->GetIDCode() != Settings::Get().forceSplitKey) {
				continue;
			}
			// same action as the tester button: console-selected NPC, else the one under the crosshair
			SKSE::GetTaskInterface()->AddTask([]() { Tester::SplitNow(Tester::Target()); });
		}
		return RE::BSEventNotifyControl::kContinue;
	}

	// ------------------------------------------------------------------------------------------------ [12/04 v33w] hit feed
	namespace SwingProbe
	{
		namespace
		{
			struct Pt
			{
				std::chrono::steady_clock::time_point t;
				RE::NiPoint3 p;
			};
			std::mutex g_lk;
			std::unordered_map<RE::FormID, std::deque<Pt>> g_path;
			std::unordered_map<RE::FormID, Verdict> g_verdicts;
			int g_logs = 0;

			// the weapon model's world centre (blade middle) under the hand node, else the hand node itself
			bool BladePoint(RE::Actor* a_actor, RE::NiPoint3& a_out)
			{
				auto* root = a_actor ? a_actor->Get3D(false) : nullptr;
				if (!root) {
					return false;
				}
				for (const char* nm : { "WEAPON", "SHIELD" }) {
					auto* n = root->GetObjectByName(nm);
					auto* node = n ? n->AsNode() : nullptr;
					if (!node) {
						continue;
					}
					for (auto& c : node->GetChildren()) {
						if (c && c->worldBound.radius > 4.0f && !c->GetFlags().any(RE::NiAVObject::Flag::kHidden)) {
							a_out = c->worldBound.center;
							return true;
						}
					}
				}
				return false;
			}

			RE::NiPoint3 NodePos(RE::Actor* a_a, const char* a_name, bool& a_ok)
			{
				auto* root = a_a ? a_a->Get3D(false) : nullptr;
				auto* n = root ? root->GetObjectByName(a_name) : nullptr;
				a_ok = n != nullptr;
				return n ? n->world.translate : RE::NiPoint3{};
			}
		}

		void Sample()
		{
			HangWatch::Beat();
			HangWatch::g_mainTid = ::GetCurrentThreadId();   // [v49h54]
			HangWatch::Scope hw("SwingProbe::Sample");
			auto* pl = RE::ProcessLists::GetSingleton();
			if (!pl) {
				return;
			}
			const auto now = std::chrono::steady_clock::now();
			auto take = [&](RE::Actor* a) {
				if (!a || a->IsDead()) {
					return;
				}
				const auto st = a->AsActorState()->GetAttackState();
				if (st == RE::ATTACK_STATE_ENUM::kNone) {
					return;
				}
				RE::NiPoint3 p;
				if (!BladePoint(a, p)) {
					return;
				}
				std::lock_guard lk(g_lk);
				auto& d = g_path[a->GetFormID()];
				d.push_back({ now, p });
				while (!d.empty() && now - d.front().t > 400ms) {
					d.pop_front();
				}
			};
			if (auto* player = RE::PlayerCharacter::GetSingleton()) {
				take(player);
			}
			for (auto& h : pl->highActorHandles) {
				if (auto a = h.get()) {
					take(a.get());
				}
			}
			std::lock_guard lk(g_lk);
			if (g_path.size() > 128) {
				std::erase_if(g_path, [&](const auto& kv) { return kv.second.empty() || now - kv.second.back().t > 2s; });
			}
		}

		Verdict Classify(RE::Actor* a_victim, const RE::HitData& a_hit)
		{
			Verdict v;
			v.time = std::chrono::steady_clock::now();
			auto& cfg = Settings::Get();
			auto att = a_hit.aggressor.get();
			if (!a_victim || !att || (a_hit.weapon && !a_hit.weapon->IsMelee())) {
				return v;
			}
			// blade velocity over the last 50-120 ms of the path
			RE::NiPoint3 vel{};
			float span = 0.0f;
			{
				std::lock_guard lk(g_lk);
				auto it = g_path.find(att->GetFormID());
				if (it != g_path.end() && it->second.size() >= 2) {
					const auto& d = it->second;
					const auto& p1 = d.back();
					for (auto k = d.rbegin() + 1; k != d.rend(); ++k) {
						const float dt = std::chrono::duration<float>(p1.t - k->t).count();
						if (dt >= 0.05f) {
							if (dt <= 0.12f) {
								vel = (p1.p - k->p) / dt;
								span = dt;
							}
							break;
						}
					}
				}
			}
			// [12/05 v35c] game 11:10: the probe (centre of the whole weapon model) and Precision's contact velocity disagreed on 3 of 10
			// hits (probe 0.04 / 0.49 / 0.65 up, Precision 0.99 / 0.87 / 0.84 up: the blade tip swings, the model's centre barely moves).
			// Precision's pre-hit record of THIS blow (same attacker, < 0.25 s) is the blade's own velocity where it met the body.
			const char* src = "probe";
			{
				RE::NiPoint3 ppos{}, pvel{};
				if (HitFeed::PreHit(a_victim->GetFormID(), att->GetFormID(), 0.25f, ppos, pvel) && pvel.Length() >= cfg.swingMinSpeed) {
					if (span > 0.0f) {
						const float a = vel.Length(), b = pvel.Length();
						v.text = std::format(" (probe had ({:.0f},{:.0f},{:.0f}) {:.2f} up)", vel.x, vel.y, vel.z, a > 0.01f ? std::abs(vel.z) / a : 0.0f);
						(void)b;
					}
					vel = pvel;
					span = 0.001f;
					src = "Precision contact";
				}
			}
			const std::string probeNote = v.text;
			const float speed = vel.Length();
			v.measured = span > 0.0f && speed >= cfg.swingMinSpeed;
			const float vc = speed > 0.01f ? std::abs(vel.z) / speed : 0.0f;
			v.vertical = v.measured && vc >= cfg.swingVertical;
			// contact zone from the victim's own bones (heights at this moment)
			const RE::NiPoint3 hp = a_hit.hitPosition;
			bool okH = false, okN = false, okS2 = false, okP = false;
			const auto head = NodePos(a_victim, "NPC Head [Head]", okH);
			const auto neck = NodePos(a_victim, "NPC Neck [Neck]", okN);
			const auto sp2 = NodePos(a_victim, "NPC Spine2 [Spn2]", okS2);
			const auto pel = NodePos(a_victim, "NPC Pelvis [Pelv]", okP);
			const char* zone = "?";
			bool upperZone = false;
			if (hp.Length() > 1.0f && okH && okN && okS2 && okP) {
				if (hp.z >= neck.z || hp.GetDistance(head) < 14.0f) {
					zone = "head";
					upperZone = true;
				} else if (hp.z >= sp2.z - 6.0f) {
					zone = "neck/chest";
					upperZone = true;
				} else if (hp.z >= pel.z - 4.0f) {
					zone = "belly";
				} else {
					zone = "legs";
				}
			}
			const float hpNow = a_victim->AsActorValueOwner()->GetActorValue(RE::ActorValue::kHealth);
			const bool fatal = a_victim->IsDead() || hpNow - a_hit.totalDamage <= 0.5f;
			const bool alreadyMid = IsMidline(a_victim->GetFormID());
			// [v49h65b] user 12/20 19:55 ("배나 다리도 포함해줘"): a vertical blow on the belly / legs cuts down the midline too
			// (log 19:33:46 #5: 0.98 up, contact legs -> was cut across by DF's rule). Sagittal.bSwingLowerZones = 0: head / neck / chest only.
			const bool lowerZone = std::string_view(zone) == "belly" || std::string_view(zone) == "legs";
			const bool zoneOk = upperZone || (cfg.swingLowerZones && lowerZone);
			v.sagittal = cfg.sagittalBySwing && v.vertical && zoneOk && fatal && !alreadyMid;
			v.text = std::format("blade {} [{}{}] ({:.0f},{:.0f},{:.0f}) {:.0f} u/s over {:.0f} ms, |v.up|/|v| {:.2f} -> {} | contact {} (z {:+.0f} vs neck, {:.0f} from head) | {} (hp {:.0f} - dmg {:.0f}) -> {}",
				span > 0.0f ? "velocity" : "NOT MEASURED", src, probeNote, vel.x, vel.y, vel.z, speed, span * 1000.0f, vc,
				!v.measured ? "no direction" : (v.vertical ? (vel.z < 0.0f ? "VERTICAL (down)" : "VERTICAL (up)") : "HORIZONTAL"), zone,
				okN ? hp.z - neck.z : 0.0f, okH ? hp.GetDistance(head) : 0.0f, fatal ? (a_victim->IsDead() ? "corpse" : "fatal") : "not fatal", hpNow,
				a_hit.totalDamage, v.sagittal ? "SAGITTAL" : (alreadyMid ? "no midline cut (already split down the midline)" : "no midline cut"));
			v.vel = vel;   // [v49h49g]
			{
				std::lock_guard lk(g_lk);
				g_verdicts[a_victim->GetFormID()] = v;
				if (g_verdicts.size() > 256) {
					const auto cutoff = v.time - 10s;
					std::erase_if(g_verdicts, [&](const auto& kv) { return kv.second.time < cutoff; });
				}
			}
			if (fatal || v.sagittal || g_logs < 40) {
				++g_logs;
				logger::info("[Swing] {:08X} -> {:08X} '{}': {}", att->GetFormID(), a_victim->GetFormID(), a_victim->GetDisplayFullName(), v.text);
			}
			return v;
		}

		namespace
		{
			std::mutex g_midLk;
			std::unordered_set<RE::FormID> g_mid;   // a midline split started on it (victim) / a copy of one
			std::unordered_map<RE::FormID, std::chrono::steady_clock::time_point> g_midBlow;   // [v49h65] provisional: a SAGITTAL verdict at the blow
			constexpr float kBlowMarkLife = 1.5f;   // = PeekSagittal / TakeSagittal's default max age
		}
		void MarkMidline(RE::FormID a_actor)
		{
			std::lock_guard lk(g_midLk);
			if (g_mid.size() > 2048) {
				g_mid.clear();
			}
			g_mid.insert(a_actor);
			g_midBlow.erase(a_actor);
		}
		void MarkMidlineAtBlow(RE::FormID a_actor)
		{
			std::lock_guard lk(g_midLk);
			if (g_midBlow.size() > 512) {
				g_midBlow.clear();
			}
			g_midBlow[a_actor] = std::chrono::steady_clock::now();
		}
		bool DropBlowMark(RE::FormID a_actor)
		{
			std::lock_guard lk(g_midLk);
			return g_midBlow.erase(a_actor) > 0;
		}
		bool IsMidline(RE::FormID a_actor)
		{
			std::lock_guard lk(g_midLk);
			if (g_mid.contains(a_actor)) {
				return true;
			}
			auto it = g_midBlow.find(a_actor);
			if (it == g_midBlow.end()) {
				return false;
			}
			const float age = std::chrono::duration<float>(std::chrono::steady_clock::now() - it->second).count();
			if (age <= kBlowMarkLife) {
				return true;
			}
			g_midBlow.erase(it);
			logger::info("[Swing] {:08X}: the midline mark of an earlier vertical blow ran out ({:.1f} s, no midline split followed it) - not a midline half",
				a_actor, age);
			return false;
		}
		void ForgetMidline(RE::FormID a_actor)
		{
			std::lock_guard lk(g_midLk);
			g_mid.erase(a_actor);
			g_midBlow.erase(a_actor);
		}
		std::size_t ClearMidline()
		{
			std::lock_guard lk(g_midLk);
			const auto n = g_mid.size() + g_midBlow.size();
			g_mid.clear();
			g_midBlow.clear();
			return n;
		}

		bool PeekSagittal(RE::FormID a_victim, float a_maxAge)
		{
			std::lock_guard lk(g_lk);
			auto it = g_verdicts.find(a_victim);
			return it != g_verdicts.end() && it->second.sagittal &&
			       std::chrono::duration<float>(std::chrono::steady_clock::now() - it->second.time).count() <= a_maxAge;
		}

		bool PeekBlade(RE::FormID a_victim, RE::NiPoint3& a_vel, float a_maxAge)
		{
			std::lock_guard lk(g_lk);
			auto it = g_verdicts.find(a_victim);
			if (it == g_verdicts.end() || !it->second.measured || it->second.vertical ||
				std::chrono::duration<float>(std::chrono::steady_clock::now() - it->second.time).count() > a_maxAge) {
				return false;
			}
			a_vel = it->second.vel;
			return true;
		}

		bool TakeSagittal(RE::FormID a_victim, std::string* a_info, bool* a_horizontal)
		{
			if (a_horizontal) {
				*a_horizontal = false;
			}
			std::lock_guard lk(g_lk);
			auto it = g_verdicts.find(a_victim);
			if (it == g_verdicts.end()) {
				return false;
			}
			const bool fresh = std::chrono::duration<float>(std::chrono::steady_clock::now() - it->second.time).count() <= 3.0f;
			const bool sag = fresh && it->second.sagittal;
			if (a_info && fresh) {
				*a_info = it->second.text;
			}
			// [12/05 v35c] user 10:58: a blow measured ACROSS the body (horizontal) is never turned into a midline split - the head comes off
			// the normal way (Next-Gen Decapitations / DF) and the torso keeps its horizontal cut
			if (a_horizontal && fresh) {
				*a_horizontal = it->second.measured && !it->second.vertical;
			}
			g_verdicts.erase(it);
			return sag;
		}
	}

	namespace HitFeed
	{
		namespace
		{
			// Mirror of the two things used from Precision's modder interface (PrecisionAPI.h, github.com/ersh1/Precision,
			// "For modders: Copy this file into your own project"): the hit data handed to a post-hit callback, and the first
			// two virtual functions of IVPrecision1 (AddPreHitCallback, AddPostHitCallback - the class has no virtual
			// destructor). Nothing else of the interface is declared or called.
			struct PrecisionHit
			{
				RE::Actor* attacker;
				RE::TESObjectREFR* target;
				RE::hkpRigidBody* hitRigidBody;
				RE::hkpRigidBody* hittingRigidBody;
				RE::NiPoint3 hitPos;
				RE::NiPoint3 separatingNormal;
				RE::NiPoint3 hitPointVelocity;
				std::uint32_t hitBodyShapeKey;
				std::uint32_t hittingBodyShapeKey;
			};
			using PostHitCallback = std::function<void(const PrecisionHit&, const RE::HitData&)>;
			// [12/05 v35c] PrecisionAPI.h (ersh1/Precision main, read 12/05): PreHitModifier { ModifierType : uint8, ModifierOperation :
			// uint8, float }, PreHitCallbackReturn { bool bIgnoreHit = false; std::vector<PreHitModifier> modifiers; },
			// PreHitCallback = std::function<PreHitCallbackReturn(const PrecisionHitData&)>. Nothing is ever ignored or modified here.
			struct PreHitModifier
			{
				std::uint8_t modifierType;
				std::uint8_t modifierOperation;
				float modifierValue;
			};
			struct PreHitReturn
			{
				bool bIgnoreHit = false;
				std::vector<PreHitModifier> modifiers;
			};
			using PreHitCallback = std::function<PreHitReturn(const PrecisionHit&)>;
			struct IPrecision1
			{
				virtual std::uint8_t AddPreHitCallback(SKSE::PluginHandle a_plugin, PreHitCallback&& a_callback) noexcept = 0;
				virtual std::uint8_t AddPostHitCallback(SKSE::PluginHandle a_plugin, PostHitCallback&& a_callback) noexcept = 0;
			};
			struct PreRec
			{
				std::chrono::steady_clock::time_point time{};
				RE::FormID attacker{ 0 };
				RE::NiPoint3 pos{};
				RE::NiPoint3 vel{};
			};
			std::unordered_map<RE::FormID, PreRec> g_pre;
			std::atomic<int> g_preHits{ 0 };
			std::atomic<int> g_preLogs{ 0 };

			std::mutex g_lock;
			std::unordered_map<RE::FormID, Rec> g_recs;
			std::atomic<int> g_precisionHits{ 0 };
			std::atomic<int> g_engineHits{ 0 };
			std::atomic<int> g_logs{ 0 };
			std::string g_status = "not looked for yet";
			bool g_inited = false;

			void Store(RE::FormID a_victim, const Rec& a_rec)
			{
				std::lock_guard lk(g_lock);
				auto& slot = g_recs[a_victim];
				// the engine's record of the same blow never replaces Precision's (it has no velocity)
				if (!a_rec.precision && slot.precision && a_rec.time - slot.time < 400ms) {
					return;
				}
				slot = a_rec;
				if (g_recs.size() > 256) {
					const auto cutoff = std::chrono::steady_clock::now() - 10s;
					std::erase_if(g_recs, [&](const auto& p) { return p.second.time < cutoff; });
				}
			}

			PreHitReturn OnPrecisionPreHit(const PrecisionHit& a_hit)
			{
				HangWatch::Scope hw("Precision pre-hit callback");
				if (a_hit.target) {
					PreRec r;
					r.time = std::chrono::steady_clock::now();
					r.attacker = a_hit.attacker ? a_hit.attacker->GetFormID() : 0;
					r.pos = a_hit.hitPos;
					r.vel = a_hit.hitPointVelocity;
					{
						std::lock_guard lk(g_lock);
						g_pre[a_hit.target->GetFormID()] = r;
						if (g_pre.size() > 256) {
							const auto cutoff = r.time - 10s;
							std::erase_if(g_pre, [&](const auto& p) { return p.second.time < cutoff; });
						}
					}
					++g_preHits;
					if (g_preLogs.fetch_add(1) < 6) {
						logger::info("[HitFeed] Precision PRE-hit on {:08X} by {:08X}: blade velocity at the contact ({:.0f},{:.0f},{:.0f}) = {:.0f} u/s",
							a_hit.target->GetFormID(), r.attacker, r.vel.x, r.vel.y, r.vel.z, r.vel.Length());
					}
				}
				return PreHitReturn{};
			}

			void OnPrecisionHit(const PrecisionHit& a_hit, const RE::HitData&)
			{
				HangWatch::Scope hw("Precision post-hit callback");
				if (!a_hit.target) {
					return;
				}
				Rec r;
				r.time = std::chrono::steady_clock::now();
				r.pos = a_hit.hitPos;
				r.vel = a_hit.hitPointVelocity;
				r.attacker = a_hit.attacker ? a_hit.attacker->GetFormID() : 0;
				r.precision = true;
				Store(a_hit.target->GetFormID(), r);
				++g_precisionHits;
				if (g_logs.fetch_add(1) < 12) {   // the first hits of a session: proof of what the feed carries (units, sizes)
					const auto tp = a_hit.target->GetPosition();
					logger::info("[HitFeed] Precision hit on {:08X} by {:08X}: contact ({:.0f},{:.0f},{:.0f}) = target +({:.0f},{:.0f},{:.0f}), weapon velocity there ({:.0f},{:.0f},{:.0f}) = {:.0f} u/s",
						a_hit.target->GetFormID(), r.attacker, r.pos.x, r.pos.y, r.pos.z, r.pos.x - tp.x, r.pos.y - tp.y, r.pos.z - tp.z, r.vel.x, r.vel.y, r.vel.z, r.vel.Length());
				}
			}
		}

		void Init()
		{
			if (g_inited) {
				return;
			}
			g_inited = true;
			if (!Settings::Get().usePrecision) {
				g_status = "Precision feed switched off (Physics.bUsePrecision = 0)";
				logger::info("[HitFeed] {}", g_status);
				return;
			}
			HMODULE mod = ::GetModuleHandleW(L"Precision.dll");
			if (!mod) {
				g_status = "Precision.dll not loaded - engine hit data only";
				logger::info("[HitFeed] {}", g_status);
				return;
			}
			using RequestFn = void* (*)(std::uint8_t);
			auto request = reinterpret_cast<RequestFn>(::GetProcAddress(mod, "RequestPluginAPI"));
			if (!request) {
				g_status = "Precision.dll has no RequestPluginAPI export - engine hit data only";
				logger::info("[HitFeed] {}", g_status);
				return;
			}
			// InterfaceVersion V1 is the first value of the enum; only interface 1's post-hit callback is needed
			void* api = request(0);
			if (!api) {
				g_status = "Precision gave no interface 1 - engine hit data only";
				logger::info("[HitFeed] {}", g_status);
				return;
			}
			const auto res = static_cast<IPrecision1*>(api)->AddPostHitCallback(SKSE::GetPluginHandle(), PostHitCallback(OnPrecisionHit));
			const auto resPre = static_cast<IPrecision1*>(api)->AddPreHitCallback(SKSE::GetPluginHandle(), PreHitCallback(OnPrecisionPreHit));
			g_status = std::format("Precision post-hit callback registered (result {}), pre-hit callback (swing direction) registered (result {})",
				static_cast<int>(res), static_cast<int>(resPre));
			logger::info("[HitFeed] {}", g_status);
		}

		bool PreHit(RE::FormID a_target, RE::FormID a_attacker, float a_maxAgeSeconds, RE::NiPoint3& a_pos, RE::NiPoint3& a_vel)
		{
			std::lock_guard lk(g_lock);
			auto it = g_pre.find(a_target);
			if (it == g_pre.end() || (a_attacker && it->second.attacker && it->second.attacker != a_attacker) ||
				std::chrono::duration<float>(std::chrono::steady_clock::now() - it->second.time).count() > a_maxAgeSeconds) {
				return false;
			}
			a_pos = it->second.pos;
			a_vel = it->second.vel;
			return true;
		}

		void FromHitData(RE::Actor* a_victim, const RE::HitData& a_hit)
		{
			Rec r;
			r.time = std::chrono::steady_clock::now();
			r.pos = a_hit.hitPosition;
			const auto& d = a_hit.hitDirection;
			const float len = d.Length();
			if (len > 0.01f) {
				r.dir = d / len;
			}
			if (auto agg = a_hit.aggressor.get()) {
				r.attacker = agg->GetFormID();
			}
			if (r.pos.Length() < 1.0f) {
				return;   // an empty record (position 0,0,0) says nothing
			}
			Store(a_victim->GetFormID(), r);
			++g_engineHits;
		}

		bool Latest(RE::FormID a_victim, float a_maxAgeSeconds, Rec& a_out)
		{
			std::lock_guard lk(g_lock);
			auto it = g_recs.find(a_victim);
			if (it == g_recs.end()) {
				return false;
			}
			const float age = std::chrono::duration<float>(std::chrono::steady_clock::now() - it->second.time).count();
			if (age > a_maxAgeSeconds) {
				return false;
			}
			a_out = it->second;
			return true;
		}

		std::string Status()
		{
			return std::format("{} | hits seen: Precision {}, engine {}", g_status, g_precisionHits.load(), g_engineHits.load());
		}
	}
}
