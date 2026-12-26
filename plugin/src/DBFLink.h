#pragma once

// [v49h28] Dynamic Bloodpool Framework (DBF, Nexus 172080, Seb263) - user 12/10 22:52 / 23:31.
//
// DBF draws a blood pool as a skinned plane mesh (DynamicDecal-Puddle.nif: 129 bones in rings) placed as a temporary
// activator; every bone is raycast onto the ground while the pool grows. No skin / world decals are made, so the pool does
// not add to the decal load the v49h26 caps were made for. Its own quota keeps at most iMaxBloodpools (36) pools loaded.
//
// What BSF uses of it (its own source, SkyrimSE_DynamicBloodpoolFramework 1.1.1, src/API/Mod-API.h, Core/Init.hpp):
//  - the exported RequestPluginAPI(version, pluginName, pluginVersion) -> Interface_V1 (dtor, GetVersion, SpawnBloodpool)
//  - SpawnBloodpool(Parameters) with NO originRef: no stability wait, no cancel distance (Utils::IsReferenceTooFar needs a
//    reference), the spread direction is Parameters.nodeSpreadDirection itself (Init::BuildInstancePositionParams) and the
//    position is override.position (DBF raycasts the floor itself from 12u above down to 128u below it).
//    DBF only holds handles of what it is given - none here - so nothing of our halves is kept alive by it.
//  - DBF is built with the DLL C runtime (it imports MSVCP140 / VCRUNTIME140), BSF with the static one. The Parameters are
//    handed over by value and DBF destroys them: the profile ID is therefore kept within the std::string small buffer
//    (15 characters) so no heap block of ours is freed by DBF; the callback is a small lambda (std::function small buffer).
//
// When DBF (or the profile) is missing, nothing is spawned and the EBT impact pools run as before.
namespace BSF::DBFLink
{
	void OnPostLoad();   // looks the DLL up (all SKSE plugins are loaded by then)
	bool Available();
	// One pool per spot (spots[0] = the source under the open end; spots[1..] smaller ones further out, Blood.iDbfPoolsPerCut).
	// Returns how many requests DBF accepted (0 = DBF missing / off / profile unknown -> use the old pools).
	// [v49h38] a_durationMult > 0: DBF's growth time multiplier for these pools (Parameters.override.durationMult - DBF Core/Init.hpp
	// multiplies the profile's duration by it); a pool laid again after a save load uses a small one so it is there in its settled shape
	int Spawn(const char* a_tag, int a_id, const std::vector<RE::NiPoint3>& a_spots, const RE::NiPoint3& a_outward, float a_durationMult = -1.0f);
	std::string Status();   // one line for the tester
}
