#pragma once

#include <set>

#include "GeometrySplit.h"
#include "SceneUtil.h"
#include <fstream>

namespace BSF
{
	// Owns the whole split pipeline. All public functions must be called on the main thread
	// (event sinks and SKSE tasks already run there; the tester queues its calls as SKSE tasks).
	class Splitter
	{
	public:
		static Splitter& Get()
		{
			static Splitter s;
			return s;
		}

		void OnDataLoaded();
		void OnPreLoadGame();   // [+] puts every victim back (geometry + ragdoll) before the game loads a save
		void OnPostLoadGame();
		void OnBeforeSave();    // [v49h42] kSaveGame: each half saved as one body lying where it lies (hidden remnant + reference position)
		// [16:30] copies are remembered in the SKSE co-save (record 'CPYS'), no longer in the plugin's form list
		void OnSave(SKSE::SerializationInterface* a_intfc);
		void OnLoad(SKSE::SerializationInterface* a_intfc);
		void OnRevert(SKSE::SerializationInterface* a_intfc);
		// [v49h48j] every created actor this mod deletes (copies, the tester's corpses / winners / rejected spawns): see Splitter.cpp 'DELS'
		static void NoteDeleted(RE::TESObjectREFR* a_ref);
		// [v46e] invisible helper markers (FXEmptyActivator 000B79FF: floor pool / fluid / CumFX decal spots) live a few seconds.
		// A save made in that window kept them for good (the lists were dropped at a load without deleting them). Every marker is
		// registered here; the save writes the ones still alive (record 'MRKS') and the next load deletes them.
		static void TrackMarker(RE::TESObjectREFR* a_ref);

		// a_force: tester / debug key - skips the trigger rules (chance, attack type), keeps the safety checks.
		// a_swing: attack event of the killing blow ("attackpowerstartleft" ...), used for the cut roll.
		bool TryQueue(RE::Actor* a_victim, const char* a_reason, bool a_force, const std::string& a_swing = {}, bool a_allowPlayer = false);
		// [v49h48o] Physics.bRagdollDeathPush: an NPC killed by a melee blow that is not split - its ragdoll pushed along the blow
		void QueueDeathPush(RE::Actor* a_victim, const std::string& a_swing);
		// [12/03 v33t] game 20:52: the tester's forced kill of the player left no HitData and no combat target ("[Hit #1] none ...
		// attacker 00000000") - no blow direction, no cut impulse. The tester names the attacker for the next TryQueue; it is only
		// used where the engine's own record and the combat target give nothing.
		void HintAggressor(RE::Actor* a_attacker) { _hintAggressor = a_attacker ? a_attacker->GetHandle() : RE::ActorHandle{}; }
		// [12/04 v33w] the next queued victim is killed by the caller itself (tester): the body gets the blow's push at its death
		void HintForcedKill() { _hintForced = true; }
		// [12/05 v43d] user 20:00: the player tests show the horizontal and the midsagittal (left / right) split each on its own button.
		// One-shot plane for the next TryQueue of this actor: 1 = horizontal (never midline), 2 = midline - overrides the blow path /
		// Sagittal.fChance for that one split only, the next split decides as before.
		void ForcePlane(RE::FormID a_id, int a_mode)
		{
			if (a_mode <= 0) _forcePlane.erase(a_id);
			else _forcePlane[a_id] = a_mode;
		}

		// [12/06 v45a] deep stab (Settings [Stab]): a dagger / bare-hand killing blow opens a slit in the belly instead of a split
		bool WantsStab(RE::Actor* a_attacker, RE::TESObjectWEAP* a_weapon, bool a_corpse, std::string* a_why = nullptr);
		// [v45b] a_kind: 0 = Stab.fHorizontalChance decides, 1 = down the belly, 2 = across it; a_allowPlayer: the tester's own body
		bool QueueStab(RE::Actor* a_victim, const char* a_reason, bool a_force, int a_kind = 0, bool a_allowPlayer = false, RE::FormID a_weapon = 0, bool a_power = false);
		int StabCount() const { return static_cast<int>(_stabs.size()); }
		void ClearStabs();
		RE::ActorHandle LastStab() const { return _lastStab; }

		bool IsCopy(RE::FormID a_id) const { return _copies.contains(a_id); }
		// [v46d] General.bExcludePlayer / bExcludeFollowers: why THIS mod leaves the actor alone (nullptr = it may be cut).
		// a_allowPlayer = the tester's own player buttons (as before v46d), a_force = any forced tester button: followers are not held back then.
		// Only this mod's cuts are held back - Dismembering Framework and Next-Gen Decapitations keep working on the actor.
		static const char* Excluded(RE::Actor* a_actor, bool a_allowPlayer = false, bool a_force = false);
		static bool IsFollower(RE::Actor* a_actor);
		static void NoteFollower(RE::Actor* a_actor);   // remembers a living follower, so its corpse stays excluded after the follow flag is cleared
		static void ForgetFollowers();
		bool IsSplitVictim(RE::FormID a_id) const { return _processed.contains(a_id); }
		// [13:50] the victim (upper half) whose lower half is this copy - activating the lower half loots the victim
		RE::ActorHandle VictimOfCopy(RE::FormID a_copy) const;
		// [v49h74c] Next-Gen Decapitations' severed head (a created copy of the NPC, body bones shrunk) -> the beheaded body it came from, else nullptr
		RE::Actor* NgdHeadOwner(RE::TESObjectREFR* a_ref);
		void NoteNgdHead(RE::FormID a_head, RE::FormID a_body);   // [v49h74d] from the Next-Gen decapitation call (its return value)
		// [+] the engine resets an actor to its default outfit when items are added to it (the copy gets the victim's
		// armor added -> it can lose it a moment later). An unequip of an item the copy must wear is undone (max 3x).
		void OnCopyUnequip(RE::Actor* a_copy, RE::FormID a_item);
		// [v49h49m] TESEquipEvent of a half held for PDA (victim or copy), run inside the engine's equip processing - see Splitter.cpp
		void OnHeldEquipEvent(RE::Actor* a_actor, RE::FormID a_item, bool a_equipped);
		// [v49h49m] PDAGX's sculpted wounds on a split half (PDA's stake ending, BSF_PDAHook): a_side 1 upper / 2 lower, a_set 1..3
		std::string ApplyWounds(RE::Actor* a_actor, int a_side, int a_set);

		void TrackRef(RE::TESObjectREFR* a_ref);
		void DeleteTracked(RE::TESObjectREFR* a_ref) { DeleteCopy(a_ref); }

		// ---- tester
		// [fix 18:45] remove one split completely (copy now; the caller removes the victim) - tester: both halves together
		bool RemoveSplitOf(RE::Actor* a_victim);
		// [+ 02:47] tester: play the lower-half pool again on the newest split (after clearing the floor)
		bool ReplayLowerPool();
		std::string ReplayColon(int a_mode);   // [+ 00:15 test] 0 = the cut spout again, 1 = FluidSuite GFO at the copy's anus (comparison)
		bool Preview(RE::Actor* a_actor, Geo::Keep a_keep);  // cut a living actor in place (no copy, no kill)
		void ClearPreviews();
		void ClearAll();                                       // remove every split corpse copy + previews
		int ActiveCount() const { return static_cast<int>(_active.size()); }
		int JobCount() const { return static_cast<int>(_jobs.size()); }
		std::string LastReport() const
		{
			std::lock_guard lk(_reportLock);
			return _lastReport;
		}
		Clock::time_point LastReportTime() const { return _lastReportTime; }
		// [+ 17:40] watch for the lower copy being faded out / disabled by someone else ([WhoFades]): count this run + last line
		int WhoFadesCount() const { return _whoFadesCount.load(); }
		std::string WhoFadesLast() const
		{
			std::lock_guard lk(_reportLock);
			return _whoFadesLast;
		}
		void NoteWhoFades(const std::string& a_line, bool a_disabled);
		// [v49h25] Player Death Aftermath bridge (PDABridge.cpp). Main thread only.
		// Marks the horizontal splits of the player / followers (both halves still there) as held for PDA; returns how many are held.
		// a_out (optional): upper -> lower FormIDs of every held pair (the bridge's thread-safe copy for the Papyrus natives).
		int PdaHoldScan(std::vector<std::pair<RE::FormID, RE::FormID>>* a_out);
		void PdaReleaseAll(const char* a_why);
		// [v49h49] user 12/18 17:31: a midsagittal split of the player / a follower when PDA's scene starts - its organs with physics fall,
		// the copy (the other half) goes and the victim's own body is whole again (geometry + ragdoll restored, the split forgotten); the
		// PDA bridge lays the sewn seam on it. Returns how many were joined; a_out gets the actors and what was done.
		int PdaSagPending() const;   // [v49h49t] player / follower midline splits a PDA event would join (not joined yet)
		int PdaRejoinScan(std::vector<std::pair<RE::FormID, std::string>>* a_out);
		// [v49h27] crash recorder (user 12/10 22:51): one [Life] line per kept half / corpse - FormID, 3D, reference counts of the 3D root
		// and of the reference, disabled / deleted - at loading screens and save loads. A crash log names the FF actor it died on; this
		// line says which half it was and who still held it. Main thread only.
		void LogLife(const char* a_when);
		// [v49h67] user 12/23 00:39 (crash 00:22:11, BetterThirdPersonSelection.dll+116EDD): BTPS walks the 3D of the actors near the
		// crosshair and died on a child slot holding a broken pointer. Read only: walks the 3D of every actor this mod works on (and,
		// to compare, of other dead actors nearby) the same way and logs any broken child slot - [TreeCheck] lines. Main thread only.
		void TickTreeCheck();
		RE::ActorHandle LastUpper() const { return _lastUpper; }
		RE::ActorHandle LastLower() const { return _lastLower; }
		// [+ 12/04 v34e] both halves (upper, lower) of every split that is still kept, oldest first - the tester's camera tour
		std::vector<std::pair<RE::ActorHandle, RE::ActorHandle>> ActivePairs() const
		{
			std::vector<std::pair<RE::ActorHandle, RE::ActorHandle>> out;
			for (auto& a : _active) {
				if (a.upper && a.lower) {
					out.emplace_back(a.upper->actor, a.lower->actor);
				}
			}
			return out;
		}

	private:
		enum class Stage
		{
			kWaitDeath,  // nothing is touched until the game itself has killed the victim
			kSpawn,
			kWaitCopy3D,
			kStrip,      // [v34m] copy: AI off, hands emptied - its inventory is cleared only a few frames later (kEquip)
			kEquip,      // copy: spawned inventory removed
			kDress,      // [v34s] copy: the victim's worn armour put on - a few frames after the removal (21:29 crash)
			kAssemble,
			kAssembleUpper,  // [11/30 17:50 perf] the upper cut runs one tick after the lower one (the split hitch is spread)
			kPhysics,
			kDone,
			kFailed
		};

		struct Job
		{
			std::uint32_t id{ 0 };
			RE::ActorHandle victim;
			RE::ObjectRefHandle copy;
			Stage stage{ Stage::kWaitDeath };
			bool okLower{ false };   // [11/30 17:50] lower cut result, carried to the upper-cut tick
			RE::NiPointer<RE::NiAVObject> gashPick;   // [v49h48n B] pick nodes of the death wound on the victim (taken out before the cut)
			bool armourWaitLogged{ false };          // [v49h48n A]
			int ticks{ 0 };
			int waitTicks{ 0 };
			Clock::time_point t0;
			Clock::time_point tStage;
			std::vector<std::string> timings;
			Geo::PlaneParams plane;
			std::unique_ptr<Geo::ActorCut> upper;
			std::unique_ptr<Geo::ActorCut> lower;
			std::string ragdoll;
			SceneUtil::RagdollBackup victimRagdoll;
			SceneUtil::RagdollBackup copyRagdoll;
			// [v0.7] the killing blow's direction (victim's HitData, read when the split was queued)
			bool hitValid{ false };
			RE::NiPoint3 hitPos{};
			RE::NiPoint3 hitDir{};
			bool hitPower{ false };
			int hitWeapon{ 0 };  // index into Settings::cutKickMult
			std::string hitSource;
			bool corpse{ false };            // [13:50] split queued on an actor that was already dead (corpse hit)
			RE::FormID hitWeaponForm{ 0 };   // [13:50] the killing weapon (dismember sound choice)
			Clock::time_point silenceUntil{};  // [13:50] copy death-voice silencing window
			int silenced{ 0 };
			RE::NiPoint3 apartDir{};         // [+ 11/30 12:20] horizontal direction the upper half was pushed away from the lower
			// [12/04 v33w] hit physics: where the blow landed (kept relative to the anchor bone - the body moves on before the
			// cut), its direction in the world (3D) and the weapon's speed there when a feed gave one
			bool impactReal{ false };        // position from a hit feed (false = the anchor bone itself)
			RE::NiPoint3 impactLocal{};      // in the frame of impactBone (else the anchor bone) at the moment of the hit
			std::string impactBone;          // [v33y] the ragdoll bone nearest to the contact; empty = the anchor bone
			float blowImpulse{ 0.0f };       // [v33z] kg m/s: the blow's momentum (Settings.h "the blow as momentum")
			std::string blowSay;
			RE::NiPoint3 hitDir3{};          // unit, world
			float hitSpeed{ 0.0f };          // game units / s, 0 = not known
			bool forcedKill{ false };        // the tester killed the victim itself (no blow of the game moved the body)
			bool deathPushDone{ false };
			int deathPushTries{ 0 };
			bool ragdollAsked{ false };      // death animation skipped: "Ragdoll" sent to the victim's graph
		};

		struct Active
		{
			std::uint32_t id{ 0 };
			RE::ObjectRefHandle copy;
			// [v49h25] held for Player Death Aftermath: the halves of a split player / follower from the moment PDA's scene starts
			// (PDABridge). This mod's physics guards (ragdoll guard, impulse / spin / launch caps, lay-down push) and the copy's
			// armour mirror / re-equip leave the pair alone - PDA resurrects and animates both halves in SexLab scenes - and the
			// lower half is never cleaned up while it is held. The cut itself (Geo::Watch), organs, blood and visibility keep running.
			bool pdaHeld{ false };
			// [v49h48r] measurement while held (user 12/18 07:40: the upper half shakes hard during PDA, not while an event animation plays)
			float heldLogAt{ 0.0f };
			float heldPrevAge{ -1.0f };
			std::vector<RE::NiPoint3> heldPrev, heldVel;
			float heldMax{ 0.0f };
			const char* heldMaxNode{ "" };
			int heldFlips{ 0 };
			int heldSamples{ 0 };
			int heldClamped{ 0 };      // [v49h48t] hidden bodies held back by the runaway clamp during PDA (last 1 s)
			int heldMassKept{ 0 };     // [v49h48t] hidden bodies the engine made heavy again, kept light during PDA (last 1 s)
			int heldMassLogs{ 0 };
			int heldFilterFixed{ 0 };  // [v49h49g] hidden bodies the engine put back on a colliding layer, made non-colliding again (last 1 s)
			int heldFilterLogs{ 0 };
			int heldInertFixed{ 0 };   // [v49h49h] hidden bodies whose gravity / damping the engine gave back, made inert again (last 1 s)
			int heldInertLogs{ 0 };
			float heldResetUntil{ -1.0f };   // [v49h49i] age until which the hidden remnant is put back at the cut every frame (after an engine reset)
			float heldResetGap{ 0.0f };      // worst distance from its place at the cut seen in that window (u)
			float heldResetSpeed{ 0.0f };    // fastest hidden body in that window before it was stilled (u/s)
			std::string heldResetWho;
			int heldResetFrames{ 0 };
			int heldResetLogs{ 0 };
			// [v49h49j] the visible bodies of each half (0 upper, 1 lower) the frame before; what undoing a reset found; a 2.5 s trace
			SceneUtil::PoseShot heldShot[2];
			int heldUndoLogs{ 0 };
			float heldTraceUntil[2]{ -1.0f, -1.0f };
			float heldTraceNext[2]{ 0.0f, 0.0f };
			float heldTraceT0[2]{ 0.0f, 0.0f };
			float heldTraceZ0[2]{ 0.0f, 0.0f };
			float heldTracePeakZ[2]{ 0.0f, 0.0f };
			std::string heldTrace[2];
			int heldTraceLogs{ 0 };
			int heldEquipLogs{ 0 };      // [v49h49m] lines logged by OnHeldEquipEvent
			int heldStripLogs{ 0 };      // [v49h49m] PDA's stripping carried to the lower half
			int inertLogs{ 0 };        // [v49h49h] the same on a normal split (keyframed remnant)
			bool heldStaleU{ false };  // [v49h48t] the stored ragdoll of a half no longer matches its 3D (rebuilt by the engine / PDA)
			bool heldStaleL{ false };
			bool restored{ false };   // [v49h38] cut again after a save load (no kicks / bleeding / drops; the pool laid once, settled)
			RE::FormID victimId{ 0 };   // [v49h72] the upper half's form id (its handle dies when the game lets an unloaded reference go)
			RE::FormID copyId{ 0 };     // [v49h73] the lower-half copy's form id and base (the game lets an unloaded created copy go too, and
			RE::FormID copyBase{ 0 };   //          brings it back WHOLE under the same form id when the cell loads again)
			// [v49h71] [GenWatch] male genital bones of the copy vs CBPC's cached rest pose (Splitter::TickGenWatch), measured only
			Clock::time_point genT0{};
			float genCheckAt{ 0.0f };
			float genNext{ 0.0f };
			int genLogs{ 0 };
			bool genNone{ false };
			bool genHas{ false };
			bool genRestSeen{ false };
			RE::NiPoint3 genLastRel{};
			RE::NiPoint3 genLastLocal{};
			// [v49h48l] the clean-up keeps this pair whole (its NPC is in a quest alias / unique / a follower - its body must stay); checked once
			bool keepChecked{ false };
			bool keepPair{ false };
			std::unique_ptr<Geo::ActorCut> upper;
			std::unique_ptr<Geo::ActorCut> lower;
			Clock::time_point expire;
			Clock::time_point guardUntil;
			int guardTick{ 0 };
			Clock::time_point guardWatch{};   // [v49h47] after the guard window: hidden remnant checked 5x a second
			SceneUtil::RagdollBackup victimRagdoll;
			SceneUtil::RagdollBackup copyRagdoll;
			Clock::time_point nextArmorCheck;  // [fix] copy armor redraw check
			int armorRedraws{ 0 };
			// [diagnostics] flight recorder (upper launch investigation): last frames of both halves
			Clock::time_point recordUntil;
			std::deque<std::string> flight;
			int flightDumps{ 0 };
			int flightFrame{ 0 };
			int calmed{ 0 };
			int massKept[2]{ 0, 0 };          // [v49h48] hidden bodies made light again after an engine mass reset (upper / lower)
			int massKeptLogs{ 0 };
			float restStill[2]{ 0.0f, 0.0f };   // [v32e] seconds each half (0 upper, 1 lower) has lain still
			bool ghosted[2]{ false, false };     // [v32e] its hidden remnant is a ghost now
			// [v49h62] [Bend] probe of a midline split (see Splitter::TickBend)
			float bendLogAt{ 0.0f };
			float bendLastAt{ -10.0f };
			float bendCheckAt{ 0.0f };
			int bendLogs{ 0 };
			bool bendHas{ false };
			float bendLast[2][3]{};
			SceneUtil::BendState bendSk[2];
			Geo::SkinBendProbe bendSkin[2];
			float keyLogAt{ 0.0f };             // [v32f] next keyframe log (s after the split)
			float postureLogAt{ 3.0f };         // [v49h48] next [Posture] log (s after the split)
			int kicks{ 0 };
			float lastUpVz{ 0.0f };
			float lastLoVz{ 0.0f };
			// [fix] kick scaling (upper half: EBT spasm)
			float massRatio{ 1.0f };
			RE::NiPoint3 kickLastV{};
			bool kickHasLast{ false };
			int kicksScaled{ 0 };
			float kickRemoved{ 0.0f };
			int gravityChecks{ 0 };
			int gravityFixedUp{ 0 }, gravityFixedLo{ 0 };   // [v11e] bodies put back to gravity 1 (log once per half)
			// [+ 11/30 12:20] halves kept apart (user: upper half lands on top of the lower half)
			RE::NiPoint3 apartDir{};
			int apartFrames{ 0 };
			int apartNudges{ 0 };
			int apartLastNudge{ -100 };
			float apartGapFirst{ -1.0f };
			float apartLastGap{ -1.0f };
			int apartBrakes{ 0 };
			float apartGapMin{ 1.0e9f };
			bool apartDone{ false };
			// [fix 18:45] outside impulses (EBT spasm) at whole-corpse strength, measured by momentum
			SceneUtil::ImpulseState upImpulse;
			SceneUtil::ImpulseState loImpulse;
			int impulses{ 0 };
			std::ofstream csv;  // [diagnostics 19:10] per-frame record
			Clock::time_point t0;
			bool gravityLogged{ false };
			float impulseRemoved{ 0.0f };
			// [diagnostics] upper half fading out (user report 18:27): engine fade value of both halves
			Clock::time_point nextFadeLog;
			float lastUpFade{ -1.0f };
			float lastLoFade{ -1.0f };
			int fadeLogs{ 0 };
			int lookLogs{ 0 };  // [06:47]
			int alphaFixLogs{ 0 };  // [06:47] shader alpha restores logged
			int oddLogs{ 0 };  // [14:20] opacity diagnostics logged
			Clock::time_point nextOddLogUp;
			Clock::time_point nextOddLogLo;
			// [14:50 diagnostics, user 14:16 see-through upper half] one engine-fade episode per half: start / end / ticks /
			// fade the engine reached between our resets / camera distance to the body / whether the 3D was replaced
			struct FadeEp
			{
				bool on{ false };
				Clock::time_point start{};
				Clock::time_point lastSeen{};
				int ticks{ 0 };       // our ticks inside the episode that found the half faded
				int quietTicks{ 0 };  // ticks without a fade since the last faded one
				float minFade{ 1.0f };
				float firstFade{ 1.0f };
				float minAmount{ 1.0f };
				int maxShaders{ 0 };  // shaders below alpha 1 in one tick
				float camStart{ 0.0f };
				float camMin{ 1e9f };
				int episodes{ 0 };
				const void* root{ nullptr };  // 3D root seen last tick (replacement = rebuilt 3D)
				int rebuilds{ 0 };
				int lastProc{ -2 };
				int lastRag{ -1 };
				int stateLogs{ 0 };
			};
			FadeEp epUp;
			FadeEp epLo;
			// [15:58] held-weapon body of each half: filter / motion seen last tick (change log with time and height)
			std::unordered_map<const void*, std::uint64_t> weapSeen;
			int weapLogs{ 0 };
			int weapFixes{ 0 };
			// [17:35 diagnostics] lower copy faded out + disabled by someone else (log 17:05: 2 of 9): Papyrus callers, once per half
			int scriptDumpsLo{ 0 };
			bool loGoneLogged{ false };
			int loReEnabled{ 0 };      // [v49h49w] times the held lower copy was enabled again after another script disabled it (PDA.bKeepLowerEnabled)
			Clock::time_point lastKeepTick{};
			float keepGapMax{ 0.0f };  // longest gap between two KeepVisible calls (ms) while an episode runs
			Clock::time_point spinUntil;  // [v0.7] spin cap after the cut impulse
			// [12/03 v33q] the lower half is laid down (TickLayLower)
			RE::NiPoint3 layBlow{};            // horizontal direction of the killing blow (0 = unknown)
			std::string  laySource;            // where that direction came from (HitData / attacker->victim / none)
			float        layKick{ 0.0f };      // u/s the cut impulse gave the lower half
			Clock::time_point layNext{};
			int   layLooks{ 0 }, layPushes{ 0 };
			float layLastAngle{ -1.0f };
			bool  layDone{ false }, layReported{ false };
			Clock::time_point launchUntil;  // [v0.8] linear speed cap (corpse overlap in group fights)
			int speedCapped{ 0 };
			float speedMaxSeen{ 0.0f };
			bool speedLogged{ false };
			int spinCapped{ 0 };
			int limbLogs{ 0 };
			int restoreStretchLogs{ 0 };   // [v49h50] [Stretch R#] after a save load (Debug.bRestoreStretch)
			Clock::time_point nextGoreSync;  // [fix 11/27] victim limb-bone scales -> copy
			int goreSyncs{ 0 };  // [diagnostics 11/27] limb state logs written (+1/+4/+12 s)
			int fadeCaught{ 0 };  // [fix 20:45] fade watchdog catches logged
			Clock::time_point silenceUntil{};  // [13:50] copy death-voice silencing window (continued from the job)
			int silenced{ 0 };
			Clock::time_point nextLootSync{};  // [13:50] worn-armor mirror victim -> copy
			Clock::time_point nextGoreSync2{};  // [13:50] limb cuts mirrored both ways, for the whole life of the split
			int goreLogs{ 0 };
			int neckLogs{ 0 };  // [20:10] neck vertebra on a decapitation stump
			int sheathLogs{ 0 };  // [22:34] hip sheaths cloned onto the copy
			// [22:34] DF-style bleeding of both cut faces: emitters carried by a bone of each half
			struct Bleeder
			{
				bool upper{ true };
				RE::NiPoint3 localPos;
				RE::NiPoint3 localDir;
				float th{ 0.0f }, rad{ 0.0f };   // [11/30 18:20] place on the cut face (upper: taken from its CURRENT cut every spray)
				std::string bone;                // [12/05 v43] own bone (sagittal brain: the opened superior sagittal sinus on 'NPC Head [Head]')
				float count{ 0.0f };
				float init{ 10.0f };
				Clock::time_point next;
			};
			std::vector<Bleeder> bleeders;
			float bleedMult{ 1.0f };      // DF_Features_BloodSpray_BloodFactor_GV at the split
			float bleedInterval{ 1.0f };  // DF_Features_BloodSpray_BloodInterval_GV
			int sprays{ 0 };
			int skippedSprays{ 0 };   // [v32m] sprays not fired: origin away from the half
			int budgetDropped{ 0 };   // [v49h26] sprays dropped by the blood budget (distance / per-second cap)
			// [11/30 18:20 diagnostics] user 18:07: the halves' bleeding fell from the air, the upper half had none. Where the first
			// sprays start (vs the half's current cut) and where their projectiles are 0.35 s later
			struct ProjProbe
			{
				RE::ProjectileHandle h;
				RE::NiPoint3 origin;
				Clock::time_point at;
				bool upper{ true };
			};
			std::vector<ProjProbe> probes;
			int probed[2]{ 0, 0 };
			bool firstLogged[2]{ false, false };
			// [11/30 18:20] the lower half's directional pool (user 18:07: "합격") for the upper half too
			struct UpPool
			{
				int left{ 0 }, set{ 0 }, step{ 0 }, wait{ 0 }, ok{ 0 };
				Clock::time_point next, cleanupAt;
				bool cleanupPending{ false };
				std::vector<RE::NiPoint3> pts;
				std::vector<RE::ObjectRefHandle> markers;
				RE::NiPoint3 out{};          // [v49h28] outward direction on the floor (the DBF pool's spread direction)
				bool dbfTried{ false };      // [v49h28] DBF asked once for this half
			} upPool;
			// [23:18] pool under the lower half
			int poolLeft{ 0 };
			int poolSet{ 0 };
			Clock::time_point poolNext;
			// [02:47] pool v2: picks start just above the floor under the half (own pick node), evidence logged
			int poolStep{ 0 };
			int poolOk{ 0 };
			bool poolGround{ false };
			RE::NiPoint3 poolFloor[2];          // floor under Spine0 / Pelvis (own ray, actor bodies skipped)
			std::vector<void*> poolBefore;      // world decals before the first pool impact
			std::uint32_t poolMgrBefore{ 0 };   // BGSDecalManager decal counter before
			Clock::time_point poolCheckAt{};    // when the decal result is logged (after the last impact)
			bool poolCheckPending{ false };
			RE::ObjectRefHandle poolMarker;      // [05:05] FXEmptyActivator on the floor the pool is played from
			int poolWait{ 0 };                  // ticks waited for its 3D
			// [05:50] the pool flows out of the open end: cut face centre / outward normal in the copy's Spine0 space, the spots
			bool poolHasCut{ false };
			Geo::PlaneParams poolPlane{};  // [06:00] the cut plane: the pool spots are taken from the copy's CURRENT cut at pool time
			RE::NiPoint3 poolCutLocal{};
			RE::NiPoint3 poolOutLocal{};
			std::vector<RE::NiPoint3> poolPoints;           // floor spots (world)
			std::vector<RE::ObjectRefHandle> poolMarkers;   // one FXEmptyActivator per spot
			RE::NiPoint3 poolOut{};                         // [v49h28] outward direction on the floor (the DBF pool's spread direction)
			bool poolDbfTried{ false };                     // [v49h28] DBF asked once for this half
			// [12/03 v33m] white pool decals on the floor under the lower half's fluid sites (0 = uterus spout, 1 = anus)
			struct FluidFloor
			{
				int  step{ 0 }, tries{ 0 }, ok{ 0 };
				bool placed{ false }, done{ false };
				std::vector<RE::NiPoint3> spots;
				std::vector<RE::NiPoint3> normals;   // [v33o] blobs: the floor's normal under each spot (the decal is projected along it)
				std::vector<RE::ObjectRefHandle> markers;
				bool blobs{ false };
				bool census{ false };                // [v33o] count our decals 1.5 s after the last one (which floor mesh each lies on)
				Clock::time_point censusAt{};
			};
			FluidFloor fluidFloor[2];
			// [11/30 23:30] belly inflation (Inflation.h): victim -> copy body morphs kept in step, colon fluid from the lower cut
			Clock::time_point nextMorphSync{};
			Clock::time_point lastMorphMirror{};
			std::uint64_t morphSigV{ 0 }, morphSigC{ 0 };
			int morphMirrors{ 0 };
			int bellyGovLogs{ 0 };   // [+ 12/01 14:35] belly governor log lines written for this split
			float bellyFollowKeep{ 1.0f };   // [12/01 23:20] share of the belly the lower half keeps while the uterus contracts
			float bellyFollowFloor{ 0.0f };
			// [12/02 08:10] user 07:44: the belly fell in ~5 s (23:58 log: keep 1.0 -> 0.6 -> 0.3 -> 0 in 3.6 s - the weir spill at the
			// opening plus the squeeze cascade: a smaller belly re-presses a smaller uterus, the contents over its new room are squeezed
			// out, the share left drops again). One 0.1 step per Inflation.fBellyFollowStepGap seconds at most (~12 s for a full belly).
			std::chrono::steady_clock::time_point bellyStepAt{};  // [12/01 23:35] the belly never falls below this (the uterus came through the skin there)
			int gemState{ 0 };     // [v43r] soul gem fragments: 0 waiting, 1 done
			int contentsState{ 0 };   // [v44b] flat halves: the vaginal fill's floor mark - 0 waiting, 1 done
			Clock::time_point contentsAt{};
			Clock::time_point gemAt{};
			int colonState{ 0 };   // 0 waiting, 1 pulsing, 2 done
			int colonPulse{ 0 };
			int colonTries{ 0 };
			float colonExcess{ 0.0f };
			Clock::time_point colonStart{};
			Clock::time_point colonNext{};
			// [00:25/00:45] GFO anal rim on the cut: 5 nodes named as FluidSuite's anus bones (Anatomy.h anusRim / anusDeep), hung from
			// the copy's root as its first child so the name lookup meets them first - FluidSuite looks them up every update (GFOOutlet),
			// so the rim stays until the last shot has run out (GFO durations up to 4 s); colonRimSlot = the slot swapped with slot 0
			RE::NiPointer<RE::NiAVObject> colonRim;
			int colonRimSlot{ -1 };
			Clock::time_point colonRimUntil{};
		};

		// victim side of a split whose copy was already cleaned up (the corpse keeps its cut) -
		// still restorable on a save load, because the game may keep that 3D (always for the player)
		// [12/06 v45a] a stabbed corpse: the cut (slit + pocket + gut loops) on the victim itself, its belly / contents
		struct StabEntry
		{
			std::uint32_t id{ 0 };
			RE::ActorHandle victim;
			RE::ObjectRefHandle ref;
			std::unique_ptr<Geo::ActorCut> cut;
			Clock::time_point t0{}, applyAt{}, nextBelly{}, gemAt{}, contentsAt{};
			int state{ 0 };          // 0 waiting for the cut, 1 open, 2 failed
			bool horiz{ false };     // [v45b] the slit runs across the belly
			int tries{ 0 };
			int gemState{ 0 }, contentsState{ 0 };
			int bellyLogs{ 0 };
			Active::FluidFloor fluidFloor[2];
			RE::FormID hitWeapon{ 0 };   // [v47d] the stabbing weapon (DF sound choice), 0 = tester / unknown -> blade
			bool hitPower{ false };
			bool restored{ false };      // [v49h38] opened again after a save load: no sound, no gems / contents a second time
		};
		std::deque<StabEntry> _stabs;
		void PlayStabSound(const StabEntry& a_s, RE::Actor* a_victim);   // [v47d]
		RE::ActorHandle _lastStab;
		void TickStab(StabEntry& a_s);
		void TickFluidFloorOn(std::uint32_t a_id, const RE::ObjectRefHandle& a_copy, Clock::time_point a_t0, Active::FluidFloor* a_ff);

		struct Corpse
		{
			std::unique_ptr<Geo::ActorCut> upper;
			SceneUtil::RagdollBackup victimRagdoll;
			RE::FormID victimId{ 0 };   // [v49h72] kept: the handle dies when the game lets an unloaded reference go
			int gravityChecks{ 0 };     // [v49h73] visible bodies given their gravity back (a restore leaves them at 0)
			int gravityFixed{ 0 };
		};
		void CaptureHit(Job& a_job, RE::Actor* a_victim, const std::string& a_swing);                         // [v0.7]
		std::string CutKick(Job& a_job, RE::Actor* a_victim, RE::Actor* a_copy);  // [v0.7]
		std::string FallAtCut(Job& a_job, RE::Actor* a_copy);                      // [12/04 v33v] the standing lower half falls like a pole along the blow
		// [12/04 v33w] hit physics: the blow as one impulse at its real point - on the whole body at a forced death, on each half at the cut
		RE::NiPoint3 ImpactPoint(const Job& a_job, RE::Actor* a_victim) const;
		RE::NiPoint3 BlowDir(const Job& a_job) const;
		bool DeathPush(Job& a_job, RE::Actor* a_victim);
		std::string HitImpulse(Job& a_job, RE::Actor* a_victim, RE::Actor* a_copy);
		void RestoreVictim(std::unique_ptr<Geo::ActorCut>& a_upper, SceneUtil::RagdollBackup& a_ragdoll, const char* a_why);

		void StartWorker();
		void Tick();
		// [v49h37] copies a save brought back: removed only once the load has settled (see TickLeftovers)
		struct Leftover
		{
			RE::FormID id{ 0 };
			Clock::time_point settledFrom{};   // first tick seen with the loading menu closed
			int frozenLogs{ 0 };               // [v49h48k] log lines about stopping a living one
		};
		std::vector<Leftover> _leftovers;
		void TickLeftovers();
		// [v49h48l] user 12/16 19:18: a cleaned-up split takes its upper half with it. Its hands are emptied (and its belongings put in
		// a satchel) at once while the 3D is whole; the disable follows a moment later (the [v49h48e] scabbard crash: never disable an
		// actor that still holds a weapon) - TickCorpseRemovals
		struct CorpseRemoval
		{
			RE::FormID id{ 0 };
			const RE::TESForm* base{ nullptr };
			std::uint32_t splitId{ 0 };
			Clock::time_point due{};
			std::unique_ptr<Geo::ActorCut> upper;
			SceneUtil::RagdollBackup ragdoll;
		};
		std::vector<CorpseRemoval> _corpseRemovals;
		void TickCorpseRemovals();
		bool KeepPairAtCleanup(Active& a_active);
		void RemoveUpperAtCleanup(Active& a_active, const char* a_why);
		RE::TESObjectCONT* LootPouchBase();
		// [v49h38] user 12/13 16:29: "세이브 로드를 한뒤에도 결과물이 그대로 남게" - splits (and stabbed corpses, and victims whose copy was
		// already cleaned up) go into the co-save ('SPLT'); after the load each is cut again where it lies (TickRestores)
		struct SavedSplit
		{
			enum Kind : std::uint8_t { kPair = 0, kCorpse = 1, kStab = 2 };
			Kind kind{ kPair };
			std::uint32_t id{ 0 };          // the split's number before the load (log)
			RE::FormID victim{ 0 };
			RE::FormID copy{ 0 };           // kPair only
			Geo::PlaneParams plane{};
			std::int32_t organScenario{ 0 };
			bool lowerOwnBody{ false };     // the lower half was drawn from the copy's own body (flat halves), not the victim's shapes
			float bellyKeep{ 1.0f }, bellyFloor{ 0.0f };
			std::int32_t poolSet{ 0 }, upPoolSet{ 0 };
			bool stabHoriz{ false };
			RE::FormID stabWeapon{ 0 };
			Clock::time_point settledFrom{};   // first tick both halves were found built (loading menu closed)
			std::string prepWhen;                // [v49h43] when phase 0 ran (log)
			int waitLogs{ 0 };
			Clock::time_point traceFrom{};       // [v49h47] diagnostic: first tick both halves were built (menu up or not)
			RE::NiPoint3 traceV{}, traceC{};    // [v49h47] last logged pelvis of each half
			int traceLogs{ 0 };
			float gapLogV{ -1.0f }, gapLogC{ -1.0f };   // [v49h47] diagnostic: hidden remnant gap last logged after the preparation
			float z0V{ 0.0f }, z0C{ 0.0f };      // [v49h48e] pelvis heights at the first built tick
			int sinkLogs{ 0 };                   // [v49h48e] diagnostic: visible-body reports of a half sinking before the cut
			int jointLogs{ 0 };                  // [v49h48h] diagnostic: live joint reports between the preparation and the cut
			int massLogs{ 0 };                   // [v49h48e] MassGuard lines logged between the preparation and the cut
			Clock::time_point nextWaitLog{};
			// [v49h39] each half's ragdoll pose at the save (havok bodies); phase 1 = meshes healed, ragdolls severed and put back in
			// that pose - the cut follows once the skeleton has taken the pose (Restore.fPoseSettle)
			std::vector<SceneUtil::PoseBody> poseV, poseC;
			int phase{ 0 };
			Clock::time_point phaseAt{};
			Clock::time_point heavyWaitFrom{};   // [v49h69] the restore cut waits for a tick without another whole-half cut (since)
			SceneUtil::RagdollBackup rbV, rbC;
			std::string prepNote;
			bool waitAbsent{ false };   // [v49h72] its (placed) victim is not in memory now: waited for, not given up
			bool waitPair{ false };     // [v49h73] a pair waited for as a pair: its copy is allowed to be away too (comes back with the cell)
			RE::FormID copyBase{ 0 };   // [v49h73] the copy's base when known (a form id found under another base is not our copy)
			Clock::time_point copyMissingFrom{};   // [v49h73] the victim is built but its copy is not here (since)
			bool copyHeld{ false };     // [v49h73] a copy the cell brought back: held like every copy (SceneUtil::KeepCreated)
		};
		std::vector<SavedSplit> _saved;      // read by OnLoad
		std::vector<SavedSplit> _restores;   // waiting for their halves after the load
		int _ghostReports{ 0 };              // [v49h47] diagnostic: pinned-ghost reports done since the last co-save read
		void TickRestores();
		int TryRestore(SavedSplit& a_s, bool a_menuOpen);     // 0 still waiting, 1 done, 2 given up ([v49h43] a_menuOpen: loading menu still up)
		void PrepareRestore(SavedSplit& a_s, RE::Actor* a_victim, RE::Actor* a_copy);   // [v49h39] phase 0 -> 1
		static void UndoPrepare(SavedSplit& a_s);   // [v49h39] joints / filters back (load / give up between the phases)
		bool RestorePair(SavedSplit& a_s, RE::Actor* a_victim, RE::Actor* a_copy);
		bool RestoreCorpse(SavedSplit& a_s, RE::Actor* a_victim);
		void Step(Job& a_job);
		void Advance(Job& a_job, Stage a_next, const char* a_label, int a_wait = 0);
		void Fail(Job& a_job, const char* a_why);
		void Finish(Job& a_job);
		void DeleteCopy(RE::TESObjectREFR* a_copy);
		void DeleteCopy(RE::TESObjectREFR* a_copy, SceneUtil::RagdollBackup& a_copyRagdoll);  // joints back first, then removed
		void GuardPhysics(Active& a_active);
		void CheckCopyArmor(Active& a_active);
		void SyncLoot(Active& a_active);   // [13:50]
		void SyncGore(Active& a_active);
		void SetupBleeders(Active& a_active, const Geo::PlaneParams& a_plane);
		void TickBleeders(Active& a_active);
		void TickLowerPool(Active& a_active);   // [13:50]
		void TickUpperPool(Active& a_active);   // [11/30 18:20]
		void HoldCutsSoon(std::uint32_t a_id, int a_depth);   // [12/03 v33n] Geo::HoldSwaps right behind RaceMenu's own update task
		void TickFluidFloor(Active& a_active);  // [12/03 v33m] white fluid pool decals under the uterus spout / the anus
		void TickLayLower(Active& a_active);    // [12/03 v33q] a lower half still standing on its cut-up is tipped over along the blow
		RE::ActorHandle _hintAggressor;
		bool _hintForced{ false };
		void TickInflation(Active& a_active);   // [11/30 23:30] belly morphs victim -> copy, colon fluid (Inflation.h)
		bool PlaceColonSpout(Active& a_active, RE::Actor* a_copy, std::string& a_info);
		bool UpdateColonRim(Active& a_active, RE::Actor* a_copy, bool a_create);
		void SyncCorpseBudget();                // [11/30 18:55]
		int _budgetApplied{ -1 };
		std::int32_t _budgetBase[4]{ 0, 0, 0, 0 };
		bool _budgetHaveBase{ false };
		void CheckLowerPool(Active& a_active);
		void RememberCut(Active& a_active, const Geo::PlaneParams& a_plane);  // [05:50]  // [02:47] logs the decals the pool really made
		void PlaySplitSound(Job& a_job, RE::Actor* a_victim);  // [13:50]
		void RecordFlight(Active& a_active);
		void CalmHidden(Active& a_active);
		void TickBend(Active& a_active);   // [v49h62]
		void TickGenWatch(Active& a_active);   // [v49h71]
		void LogFade(Active& a_active);
		void KeepVisible(Active& a_active);
		void PublishFadeLock();
		void RunCleanup();
		void WatchCorpses();   // [v49h72]
		void QueueCorpseRestore(RE::FormID a_victim, const Geo::PlaneParams& a_plane, std::int32_t a_scenario, const char* a_why);   // [v49h72]
		bool PairLeftMemory(const Active& a_a) const;   // [v49h73]
		void ParkLostPair(Active& a_a, const char* a_why);   // [v49h73]
		bool AddOrphanCopy(RE::FormID a_id, RE::FormID a_base, const char* a_why, bool a_quiet = false);   // [v49h73] [v49h74] true = watched
		void TickOrphanCopies();   // [v49h73]
		std::unordered_map<RE::FormID, RE::FormID> _orphanCopies;   // [v49h73] our copies not tracked by any split (id -> base, 0 unknown): removed when they show up
		std::unordered_map<RE::FormID, RE::FormID> _copyBases;      // [v49h73] base of every copy (co-save 'CPYB')
		std::unordered_map<RE::FormID, RE::FormID> _savedCopyBases; // [v49h73] read from the co-save
		Clock::time_point _orphanCheckAt{};
		std::unordered_set<RE::FormID> _orphanFromDels;   // [v49h74] watched because 'DELS' names them (not written to 'ORPH')
		std::unordered_map<RE::FormID, RE::FormID> _ngdHeadOwner;   // [v49h74d] head -> body, from Next-Gen's decapitation call (co-save 'NGDH')
		std::unordered_set<RE::FormID> _ngdHeadLogged;              // [v49h74d] heads whose look-up was logged
		mutable std::mutex _ngdLock;
		void Report(const std::string& a_text);

		RE::BGSListForm* _copyList{ nullptr };
		bool _ready{ false };
		Clock::time_point _lastTick{ Clock::now() };

		std::vector<std::unique_ptr<Job>> _jobs;
		std::vector<std::unique_ptr<Job>> _deathPushes;   // [v49h48o] hit data of plain (not split) deaths, pushed once the ragdoll is dynamic
		std::uint32_t _nextPushId{ 1 };
		void TickDeathPushes();
		std::deque<Active> _active;
		std::deque<Corpse> _corpses;
		std::vector<std::unique_ptr<Geo::ActorCut>> _previews;
		std::unordered_set<RE::FormID> _copies;
		std::set<RE::FormID> _savedCopies;   // [16:30] copies the loaded save's co-save says still exist (removed after the load)
		std::vector<std::array<RE::FormID, 3>> _savedDeleted;   // [v49h48j] co-save 'DELS': ref, base, actor base of actors this mod deleted
		std::set<RE::FormID> _savedMarkers;  // [v46e] markers the loaded save still had (deleted after the load)
		std::uint32_t _listBaseSize{ 0 };    // [16:30] the copy list as the plugin defines it (ESP entries)
		void ResetCopyList(const char* a_when);
		std::unordered_map<RE::FormID, std::vector<RE::FormID>> _copyWear;    // copy -> armor it must wear
		std::unordered_map<std::uint64_t, int> _reequips;                     // (copy, item) -> re-equips done
		std::unordered_set<RE::FormID> _processed;
		std::atomic<bool> _tickPending{ false };
		std::atomic<bool> _swingPending{ false };   // [12/05 v35b] SwingProbe::Sample queued
		std::atomic<bool> _frameSamplePending{ false };   // [v49h29] FrameProbe::Sample queued while idle
		// [11/30 21:05] skin blood band on DF limb / neck stumps (every 0.5 s, main thread)
		void ScanStumps();
		std::atomic<bool> _stumpPending{ false };
		struct StumpSeen
		{
			RE::NiAVObject* root{ nullptr };
			std::set<std::string> skip;
		};
		std::unordered_map<RE::FormID, StumpSeen> _stumpSeen;
		int _stumpLogs{ 0 };
		std::atomic<bool> _hasWork{ false };  // the only state the worker thread reads
		std::atomic<bool> _workerStarted{ false };
		std::uint32_t _nextId{ 1 };
		std::mt19937 _rng{ std::random_device{}() };
		std::unordered_map<RE::FormID, int> _forcePlane;   // [v43d] see ForcePlane

		RE::ActorHandle _lastUpper;
		RE::ActorHandle _lastLower;
		mutable std::mutex _reportLock;
		std::string _lastReport;
		std::atomic<int> _whoFadesCount{ 0 };
		std::string _whoFadesLast;
		Clock::time_point _lastReportTime{};
	};
}
