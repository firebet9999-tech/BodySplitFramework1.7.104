#pragma once

// [v0.8 11/28] Torso split decided by Dismembering Framework's own rules, as one more "limb" in DF's competition.
//
// DF 1.2.3 (measured from its PDB + disassembly, ValidActorNodes / SetLimbDataImpulse):
//   * per weapon class (DF_Cond_WeapType_<X>_*_GV globals, set by DF's MCM): CanDismember, Regular/PowerAttackChance,
//     Precision, Multiple, IfHeavy, IfBlocked, Impulse
//   * attacker / victim rules (DF_Cond_Global_<Player|NPC|Other>_*_GV): CanBeDismembered, CanDismember, IfFatal, IfDead,
//     IfKillmove
//   * every limb node whose world position is within fPrecision of HitData.hitPosition is a candidate; candidates are
//     sorted by distance; bMultiple = all of them are cut, else only the nearest.
// Here the torso nodes (INI Trigger.sTorsoNodes) take part in that same distance competition with DF's limb nodes
// (forearms, calves, neck). The torso is split only when it wins (or is among the candidates when bMultiple).
namespace BSF::DFRule
{
	struct Result
	{
		bool split{ false };
		std::string why;  // one log line with every decision and distance
	};

	// a_hitPos: HitData.hitPosition of the fatal hit (copied in Actor::ProcessHit), null = unknown.
	// a_dead: [v0.9] the victim was already a corpse when hit (DF IfDead instead of IfFatal)
	bool IsNpcVictim(RE::Actor* a_actor);   // [12/05 v35b] ActorTypeNPC race (DF's "NPC" class)

	Result Evaluate(RE::Actor* a_victim, RE::Actor* a_attacker, RE::TESObjectWEAP* a_weapon, const RE::NiPoint3* a_hitPos, bool a_power,
		bool a_blocked, std::mt19937& a_rng, bool a_dead = false);

	// DF weapon class name of a weapon in the attacker's hands ("OneHandSword", "TwoHandMace", "Beast", ...)
	const char* WeaponClass(RE::Actor* a_attacker, RE::TESObjectWEAP* a_weapon);

	void LogConfig();  // once after data load: which values DF has right now (globals) / which fell back to the INI
}
