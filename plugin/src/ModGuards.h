#pragma once

// [12/05 v40] Guards inside Dismembering Framework (DF 1.2.3) and Next-Gen Decapitations (NGD 1.4.3) - in memory only, their
// files are never touched. User 14:43 / 15:10 (photos 1-3): a vertical blow from the head split the body down the midline, and
// Next-Gen still cut the whole head off a half. Log + both PDBs:
//   * DF defers a fatal hit: its ProcessHit stores it, TESDeathEvent -> ModEventSink::ProcessEvent -> ProcessDeferredHit ->
//     MainEvent::ProcessHit -> ProcessDismemberment - after this mod's ProcessHit hook has put DF's "can be dismembered" global
//     back, so the per-call gate (v35b / v36d) never saw it.
//   * NGD decapitates in a task 0.16-0.19 s after the hit (NextGenDecapitations.dll OnDecapitate_Step02 -> EquipActorObject in the
//     15:04:11 stacks), reached from DF (its API), the game's DecapitateHandler and Papyrus - every path runs
//     MainEvent::OnDecapitate_Step01 (2 call sites).
// The call sites are verified byte for byte (E8 + the target the PDB names) before they are touched; any other build of DF / NGD
// is left alone and logged.
namespace BSF::ModGuards
{
	void Install();          // after all plugins are loaded (kPostLoad)
	bool WasDecapitated(RE::FormID a_id);   // [v49f] Next-Gen was let through on this actor (its head is a separate piece now)
	void ForgetDecapitated();               // [v49h49x] at the save's revert (load / new game)
	void OnPreLoadGame();    // [v49h47] traces of the last world dropped
	void Tick(float a_dt);   // [+] traces of halves Next-Gen decapitates (photo 4: an upper half sank into the floor)
	void ApplyRagdollDeaths();   // [v49h48o] Physics.bRagdollDeaths: the game's Ragdoll death idle for every NPC (in memory; off = as it was)
	void InstallRagWatch();      // [v49h48p] Physics.bRagWatch: Character NotifyAnimationGraph hook (log only)
	void RagWatch(RE::Actor* a_actor, const char* a_why = nullptr);   // [v49h48p] watch a dying NPC for 240 s: graph events in / out, 3D, ragdoll / knock, idle, travel ([v49h75] + why, root tilt)
	void RagWatchTick(float a_dt);       // [v49h48p] main thread
}
