#pragma once

namespace BSF
{
	// Remembers the last melee hit on every actor, then decides on death whether that hit was a "split" blow.
	class CombatEvents :
		public RE::BSTEventSink<RE::TESHitEvent>,
		public RE::BSTEventSink<RE::TESDeathEvent>,
		public RE::BSTEventSink<RE::TESEquipEvent>,
		public RE::BSTEventSink<RE::TESActivateEvent>
	{
	public:
		static CombatEvents* Get()
		{
			static CombatEvents s;
			return &s;
		}
		static void Register();

		RE::BSEventNotifyControl ProcessEvent(const RE::TESHitEvent* a_event, RE::BSTEventSource<RE::TESHitEvent>*) override;
		RE::BSEventNotifyControl ProcessEvent(const RE::TESDeathEvent* a_event, RE::BSTEventSource<RE::TESDeathEvent>*) override;
		// [diagnostics] every equip/unequip on a split victim or a lower-half copy, with the call stack (which module did it)
		RE::BSEventNotifyControl ProcessEvent(const RE::TESEquipEvent* a_event, RE::BSTEventSource<RE::TESEquipEvent>*) override;
		RE::BSEventNotifyControl ProcessEvent(const RE::TESActivateEvent* a_event, RE::BSTEventSource<RE::TESActivateEvent>*) override;  // [13:50]

	private:
		struct LastHit
		{
			Clock::time_point time;
			bool fromPlayer{ false };
			bool power{ false };
			std::string attackEvent;
			RE::WEAPON_TYPE weaponType{ RE::WEAPON_TYPE::kHandToHandMelee };
			bool blocked{ false };
			RE::FormID weapon{ 0 };
			RE::ActorHandle attacker;
		};

		bool IsSplitBlow(const LastHit& a_hit) const;

	public:
		// [v0.8 fix 09:20] HitData as the engine hands it to Actor::ProcessHit (the same call Dismembering Framework hooks:
		// ID 37673/38627 +0x3C0/+0x4A8). By the time the death event comes, the victim's lastHitData is already cleared
		// (measured: position 0,0,0, no weapon, damage 0 in 3 of 3 arena deaths) - so it is copied here, before the hit runs.
		struct HitSnap
		{
			Clock::time_point time;
			RE::NiPoint3 pos;
			RE::ActorHandle aggressor;
			RE::FormID weapon{ 0 };
			std::uint32_t flags{ 0 };
			float damage{ 0.0f };
			std::string swing;
		};
		static void InstallHitHook();
		void OnProcessHit(RE::Actor* a_victim, const RE::HitData& a_hit);

	private:
		// [v0.8] Dismembering Framework rules (DFRule) for a dying victim and its fatal melee hit
		void DecideDF(RE::Actor* a_victim, const HitSnap& a_hit, float a_age, bool a_corpse = false);

	public:
		// [v0.9] a hit on an actor that was already dead (decided in a task after the hit, DF IfDead)
		void OnCorpseHit(RE::Actor* a_victim);
		void OnCorpseHitEvent(RE::Actor* a_victim, RE::Actor* a_attacker, RE::FormID a_weapon, bool a_power, bool a_blocked);
		void MarkCorpseHook(RE::FormID a_id);

	private:

		std::mutex _snapLock;
		std::unordered_map<RE::FormID, HitSnap> _snaps;
		std::unordered_map<RE::FormID, Clock::time_point> _corpseHook;  // [v0.9] corpse hits the ProcessHit hook saw (before the original ran)
		std::unordered_map<RE::FormID, Clock::time_point> _corpseDone;  // [v0.9] corpse hits already decided (hook or fallback)
		int _dfStats[2]{ 0, 0 };  // no split / split (DF rules)

		std::unordered_map<RE::FormID, LastHit> _lastHits;
		std::mt19937 _rng{ std::random_device{}() };
	};

	// [EXTRA] test key: splits the actor selected in the console (click it with the console open).
	class InputEvents : public RE::BSTEventSink<RE::InputEvent*>
	{
	public:
		static InputEvents* Get()
		{
			static InputEvents s;
			return &s;
		}
		static void Register();

		RE::BSEventNotifyControl ProcessEvent(RE::InputEvent* const* a_event, RE::BSTEventSource<RE::InputEvent*>*) override;
	};

	// [16:45 user] QuickLoot EE on the lower half. QuickLoot EE opens its loot window from SKSE's CrosshairRefEvent
	// (QuickLootEE.log: "Registered struct SKSE::CrosshairRefEvent"). The lower half is a copy whose activation stays blocked
	// (its armour pieces are only copies - looting them would duplicate items). While the crosshair is on a copy, the event
	// that the sinks after this one see names the split VICTIM instead, so QuickLoot shows / takes the victim's real items -
	// the same inventory the E key already opens on the lower half (TESActivateEvent redirect, 13:50). Nothing else is changed.
	// Registered at plugin load so it runs before sinks registered later (QuickLoot registers at its own load / data loaded).
	class CrosshairRedirect : public RE::BSTEventSink<SKSE::CrosshairRefEvent>
	{
	public:
		static CrosshairRedirect* Get()
		{
			static CrosshairRedirect s;
			return &s;
		}
		static void Register();
		RE::BSEventNotifyControl ProcessEvent(const SKSE::CrosshairRefEvent* a_event, RE::BSTEventSource<SKSE::CrosshairRefEvent>*) override;

	private:
		RE::FormID _lastLogged{ 0 };
		int _logs{ 0 };
	};

	// [12/04 v33w] where and how the last blow landed on every actor - the data the hit physics needs (user 03:03: "the impact
	// has to follow the attack's direction and position"). Two feeds:
	//  * Precision (ersh1, in this mod list 2.0.4): its post-hit callback hands over the exact contact point and the weapon's
	//    velocity at that point for every melee hit. Only the callback is used (interface 1, the first two virtual functions).
	//  * the engine's HitData in Actor::ProcessHit (the hook above): position for every hit, direction for projectiles.
	// [12/05 v35b] user 10:38: "무기 궤적이 가로냐 세로냐의 구분을 확실하게 ... 타격점이 어떤식으로 맞았냐도". The blade of every
	// attacking actor is sampled each ~16 ms (world centre of the weapon model under its hand node); at the hit (before Dismembering
	// Framework sees it) the last 50-120 ms of that path give the blade's velocity, its angle to the victim's up axis (vertical /
	// horizontal) and the body zone the contact point lies in (head / neck-chest / belly / legs, from the victim's own bones).
	// A vertical blow in at the head, neck or chest that kills (or lands on a corpse) is a midline (sagittal) cut.
	namespace SwingProbe
	{
		struct Verdict
		{
			std::chrono::steady_clock::time_point time{};
			bool measured{ false };
			bool vertical{ false };
			bool sagittal{ false };
			std::string text;
			RE::NiPoint3 vel{};   // [v49h49g] the blade's velocity at the contact (DFRule: does a horizontal blow go on into the trunk)
		};
		void Sample();                                                       // main thread
		Verdict Classify(RE::Actor* a_victim, const RE::HitData& a_hit);     // ProcessHit, before DF; stores the verdict
		bool PeekSagittal(RE::FormID a_victim, float a_maxAge = 1.5f);
		bool PeekBlade(RE::FormID a_victim, RE::NiPoint3& a_vel, float a_maxAge = 1.5f);   // [v49h49g] a MEASURED horizontal blow's velocity (not consumed)
		bool TakeSagittal(RE::FormID a_victim, std::string* a_info, bool* a_horizontal = nullptr);   // Splitter::Request (consumes); a_horizontal: the blow was MEASURED across (not down)
		// [12/05 v36d] user 13:50: a half that was already cut down the midline lost its head to Next-Gen / DF on a later (horizontal)
		// corpse hit - the head section stayed on the neck, the head mesh flew off. Every actor of a midline split (victim from the
		// moment the split is decided, copy from its spawn) is remembered; DF's dismemberment is held back on EVERY hit to them.
		void MarkMidline(RE::FormID a_actor);
		bool IsMidline(RE::FormID a_actor);
		// [v49h65] user 12/20 19:45 (vertical blows kept giving upper / lower splits). Log 19:36-19:39: the mark set AT THE BLOW (a
		// SAGITTAL verdict, before DF / the game) stayed on when no midline split followed - 000B6DBB 19:36:52 (head already off: the
		// v49f rule refused the midline split) and 19:39:35 (the blow did not kill: hp 350 left 27) - and every later vertical blow on
		// it read "no midline cut (already split down the midline)" -> DF's rule cut it across (#11 19:36:54, #18 19:39:47). A blow's
		// mark is now provisional: it counts for 1.5 s (the time the death / corpse hit has to start the split, = PeekSagittal) and
		// becomes a real mark only when a midline split starts (MarkMidline); a refused split drops it at once (DropBlowMark).
		void MarkMidlineAtBlow(RE::FormID a_actor);
		bool DropBlowMark(RE::FormID a_actor);
		// [v46e] the marks never outlive what they were for: all go before a save is loaded (the halves do not survive a load),
		// a copy's mark goes with the copy (its created FormID can be handed to a new actor later)
		void ForgetMidline(RE::FormID a_actor);
		std::size_t ClearMidline();
	}

	namespace HitFeed
	{
		struct Rec
		{
			std::chrono::steady_clock::time_point time{};
			RE::NiPoint3 pos{};     // game units, world
			RE::NiPoint3 vel{};     // weapon velocity at the contact (game units / s); zero = not known
			RE::NiPoint3 dir{};     // unit direction when only a direction is known (projectile HitData)
			RE::FormID attacker{ 0 };
			bool precision{ false };
		};
		void Init();                                                // looks for Precision once (no Precision = engine feed only)
		void FromHitData(RE::Actor* a_victim, const RE::HitData& a_hit);
		bool Latest(RE::FormID a_victim, float a_maxAgeSeconds, Rec& a_out);
		// [12/05 v35c] Precision's PRE-hit callback (PendingHit::Run calls it right before the engine's hit - and so before
		// Dismembering Framework / Next-Gen Decapitations): the blade's velocity at the contact point, for the swing direction
		bool PreHit(RE::FormID a_target, RE::FormID a_attacker, float a_maxAgeSeconds, RE::NiPoint3& a_pos, RE::NiPoint3& a_vel);
		std::string Status();
	}
}
