#pragma once

namespace BSF::Tester
{
	// console-selected actor, else the actor under the crosshair (main thread)
	RE::Actor* Target();
	// queue a split on the actor and kill it with an instant ragdoll (main thread)
	bool SplitNow(RE::Actor* a_actor);
	bool StabNow(RE::Actor* a_actor, int a_kind = 0);   // [v45a] [+] deep stab test ([v45b] kind: 0 by chance, 1 down, 2 across)
	// [+] player test: a hostile bandit whose first hit kills the player and splits the player's body
	void SpawnBandit();
	void SpawnBanditForPlayerTest();  // [fix 16:25] arena: player down to the floor first
	void SpawnBanditAt(const RE::NiPoint3* a_pos, float a_yaw);
	void ClearBandit();
	void SpawnPdaTestBandit(int a_plane = 1);   // [v49h49] 1 horizontal, 2 midsagittal (joined + sewn)   // [v49h30] PDA bridge test: a real bandit kills the player (it stays the killer, PDA starts its bandit event)
	inline bool g_testTerrain = false;  // [+ 12/03 v33o] the self-death test happens on a pile of rock / dirt statics (bumpy, sloped ground)
	void LogTerrainCatalogue();        // every static whose model name holds one of Tester.sTestTerrainCatalogue, with its size
	int  BuildTestTerrain(const RE::NiPoint3& a_centre);
	void ClearTestTerrain();
	inline bool g_selfAirDrop = false;  // [+ 12/02 v32e] user 10:39: die + split in the air, then drop (more landing poses)
	// [12/05 v43d] user 20:00: the player tests split horizontally (upper / lower) or down the midline (left / right) on their own
	// buttons. 0 = as the blow / Sagittal.fChance decides, 1 = horizontal, 2 = midline. g_selfPlane: the self-death test (set by its
	// two buttons), g_attackPlane: the attacker tests (guard / creature), cycled on its button.
	inline int g_selfPlane = 1;   // [v45b] 3 = deep stab down, 4 = deep stab across
	inline int g_attackPlane = 0;
	// [v49h49r] user 17:55: an enemy's killing blow splits the chosen way (Tester.iForceDeathCut / iForceDeathWho, see Settings.h)
	bool ForceDeathApplies(RE::Actor* a_victim);
	bool ForceDeathMidline(RE::Actor* a_victim);   // the midline mode is on for this victim (DF held back at its blows)
	void OnForcedDeath(RE::Actor* a_victim, RE::Actor* a_killer);
	const char* ForceDeathCutLabel(int a_mode);
	void PlayerSelfDeathTest();  // [+ v11e] no attacker: our living test actors removed, player killed with no killer + split
	                             // [+ 12/01] moves the player to Unnamed Arena first when it is installed
	void LogNearbyActors(const char* a_why, float a_radius);  // [+ 12/01] census: who is around, created or placed, by which plugin
	void PostLoadCensus();  // [+ 12/01] census at +1 / +5 / +12 s after a load
	void ToggleOrganHide();
	void ToppleLower();
	void ToggleBowelHide();  // [+ 12/01 14:15] intestines hidden / shown (the organs behind them)  // [+ 12/01 12:55] rolls the last lower half over (the opened uterus' contents must follow gravity again)
	void LogPlayerBody(const char* a_why);  // [+ 12/01] the player's shapes / partitions / trunk bones, one line
	void TrackFhu(RE::Actor* a_actor);  // [+ 12/01] FHU pool timeline after a test fill  // [+ 12/01] diagnosis: organ shapes hidden / shown, coats stay
	bool IsTestAttacker(RE::TESObjectREFR* a_ref);
	// [+ 12/03 v33r] player hit test with other kinds of killers: 0 melee bandit, 1 bow, 2 crossbow, 3 magic, 4 creature
	void SpawnAttackerForPlayerTest(int a_kind);
	void SpawnTestAttacker(int a_kind);
	bool TestHitCounts(RE::FormID a_source, RE::FormID a_projectile, bool a_bash = false);   // bow / crossbow: only an arrow / bolt, magic: only a spell
	// [12/04 v33v] every hit event on the player while a hit test is armed, one log line (who, with what, projectile, counted or not)
	void NotePlayerHit(RE::TESObjectREFR* a_cause, RE::FormID a_source, RE::FormID a_projectile, std::uint32_t a_flags);
	void LogCreatureRaces();
	void OnPlayerHitByTester(RE::Actor* a_attacker, const std::string& a_swing);
	// [+] NPC hit test: a neutral NPC + the test bandit; the bandit's first hit on that NPC kills it and splits its body
	enum class VictimKind
	{
		kFemale,
		kMale,
		kBandit
	};
	void SpawnHitTestNpc(VictimKind a_kind);
	void SpawnRealKillNpc(VictimKind a_kind);   // [+ v33y] the bandit's own blow kills (victim health 1, no forced kill)
	bool PairHitCounts(RE::FormID a_source, bool a_bash);   // bandit -> test NPC: only a weapon's own hit
	void SpawnHitTestNpcAt(VictimKind a_kind, bool a_placed, const RE::NiPoint3& a_pos, float a_yaw, const RE::NiPoint3& a_banditPos);
	// [+] arena test: Unnamed Arena.esp's arena cell, player in the stands looking 45 degrees down, NPCs at both ends
	bool ArenaAvailable();
	void ArenaTest(VictimKind a_kind);
	void ArenaToStands();
	// [+ v0.8] 5 vs 5 melee battle on the arena floor, real damage, DF rules decide splits; player neutral on the floor
	void Battle5v5();
	void BattleClear();
	bool IsBattleFighter(RE::TESObjectREFR* a_ref);
	bool MarkMidlineAtHit(RE::FormID a_victim);   // [v49 test build] forced midline battle: mark the blow in the hit hook (real order)
	void GearUpPlayer();                           // [v49b] daedric set + greatsword for the bandit battle
	void ApplyFringeLookAll();                     // [v49 test build] bug 3: the tester's band look on every band already made
	bool BattleForceSplit();
	void SetBattleForceSplit(bool a_on);
	// [v45b] user 19:03: what a fighter's death is forced to: 0 off, 1 split (the blow decides), 2 horizontal, 3 midline, 4 stab down,
	// 5 stab across, 6 [+] one of 2..5 at random
	int BattleForceMode();
	void SetBattleForceMode(int a_mode);
	const char* BattleForceLabel();
	void OnBattleFighterDied(RE::Actor* a_victim, RE::Actor* a_killer);  // [+ 06:29]
	std::string BattleStatus();
	int BattleGender();         // [+ 11/28] 0 = mixed, 1 = men only, 2 = women only
	void SetBattleGender(int a_g);
	void SpectateStart();  // [+] free camera above the stands, turning toward the fight / the two halves
	void SpectateStop();
	// [+ 12/04 v34e] battle director camera: circles the living fighters, looks at every new split for a few seconds and,
	// when the fight is over, visits every split still kept (overview turn, upper cut, lower cut). No key needed while it runs.
	void DirectorStart(bool a_tourOnly);   // true = only the tour of the kept splits, now
	bool DirectorAuto();                   // started by the 10-fighter battle itself
	bool BattleLive();                     // [+ v34f] a 10-fighter battle has fighters (the [Fps] line also runs then - baseline without splits)
	void SetDirectorAuto(bool a_on);
	bool EbtSpasmTestOn();          // [+] test aid: EBT spasm chance forced to 1.0
	void EbtSpasmTest(bool a_on);
	void EbtSpasmDisablePermanent();  // Compat.bDisableEbtSpasm
	// [v46e] Compat.bDisableEbtSpasm = 0: EBT's spasm chances back to the values this mod found before it set them to 0
	// (kept in the co-save, record 'EBTS'; EBT's own plugin values 0.10 / 0.85 / 0.50 when a save was zeroed by an older build)
	bool EbtSpasmRestore();
	void EbtSaveState(SKSE::SerializationInterface* a_intfc);
	void EbtLoadState(SKSE::SerializationInterface* a_intfc, std::uint32_t a_version, std::uint32_t a_length);
	void EbtRevertState();
	void EbtSpasmSet(int a_mode);   // -1 own values, 0 off, 1 always
	int EbtSpasmMode();
	bool IsTestVictim(RE::TESObjectREFR* a_ref);
	// [+] test arena: the fight starts by itself after the spawn; these redo it / move to the vanilla test hall
	void StartFight(RE::FormID a_victim, RE::FormID a_bandit);
	void StartFight();
	void GoToTestHall();
	void RunConsole(const std::string& a_command, RE::TESObjectREFR* a_target);
	// [+] either of the two test NPCs hitting the other (the one hit first dies and splits)
	bool IsTestPair(RE::TESObjectREFR* a_attacker, RE::TESObjectREFR* a_target);
	void OnNpcHitByTester(RE::Actor* a_attacker, RE::Actor* a_victim, const std::string& a_swing);
	std::string VictimStatus();
	std::string BanditStatus();
	std::string BanditWeaponLabel();   // [+ v0.7] melee weapon of the next bandit (in turn / fixed)
	void CycleBanditWeaponMode();
	// [+] observation camera: vanilla free camera (time keeps running) placed around the last split, next angle per call.
	// ObserveStop is also called before every save load, so the camera never survives into the loaded game.
	void ObserveNext();
	void ObserveOverview();   // [+ 12/04 v33v] straight to the overview shot (both halves)
	void ObserveStop();
	void ProbeNext();
	void TurntableStart();  // [+ v0.9] free camera slowly circles the last split's halves, limbs shaken (Debug.iTurntableKey)  // [+ v0.9] measurement: hide the last split's visible meshes one at a time (Debug.iProbeKey)
	std::string ObserveStatus();
	// [+ 02:47 user] player hit test: a neutral NPC with 1 health in front of the player; the player's killing hit splits it
	void SpawnPlayerHitTarget(bool a_female);
	// [+ 12/05 v43f] user 22:11: "summon by race and split it" (the arena drew no Khajiit) - one NPC of the chosen playable race / sex
	// (every loaded plugin, generic records first) in front of the player, then split with the chosen plane (1 horizontal, 2 midline)
	struct RaceChoice
	{
		RE::FormID id{ 0 };
		std::string label;
	};
	std::vector<RaceChoice> RaceChoices();
	void RaceSplitTest(RE::FormID a_race, bool a_female, int a_plane);
	std::string RaceTestStatus();
	void PreviewStart();   // [v49h48t] upper-half animation preview: two Nord NPCs + BSF_AnimPreview "start"
	void PreviewClear();
	// [v49h13 12/09] user 18:47: the vanilla armour test - per material (light + heavy together), every cuirass design, male + female
	// Nord NPCs in that set, killed one by one with the chosen cut (1 horizontal, 2 midline, 3 deep stab down, 4 deep stab across)
	struct ArmorMaterialChoice
	{
		std::string key;
		std::string label;
		int designs{ 0 };
	};
	std::vector<ArmorMaterialChoice> ArmorMaterials();
	void ArmorTestStart(int a_material /* -1: every material */, int a_plane, int a_sexMode /* 0 both, 1 male, 2 female */, int a_paceMs);
	void ArmorTestClear();
	void ArmorTestCancel();   // [v49h14] kPreLoadGame: the run stops, the handles are forgotten (the load removes the NPCs)
	std::string ArmorTestStatus();
	inline int g_armorIdx = 0;
	inline int g_armorPlane = 2;
	inline int g_armorSex = 0;
	inline bool g_armorAll = false;
	inline float g_armorPace = 1.0f;
	inline int g_raceIdx = 0;
	inline bool g_raceFemale = true;
	bool IsPlayerHitTarget(RE::Actor* a_actor);
	void OnPlayerHitTargetDied(RE::Actor* a_victim, RE::Actor* a_killer);
	// [+ 02:47 user] every blood decal on the floor removed at once; the newest split's lower-half pool played again
	void ClearFloorBlood();
	void ReplayLowerPool();
}

namespace BSF::UI
{
	void Register();  // SKSE Menu Framework pages + HUD line (no-op when the framework is not installed)
}
