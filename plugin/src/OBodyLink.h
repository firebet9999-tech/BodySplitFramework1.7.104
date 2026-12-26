#pragma once

// [16:45 user] the random female body for the tester's NPCs moved to the separate add-on BodySplitFramework_OBodyRandom
// (plugin/addon_obody). Left here: the copy mirrors the OBody preset OBody itself recorded for the victim, and the morph trace.
// (history) random female body shapes for the TESTER's own NPCs, through OBody NG's public Papyrus API.
//
// Why: in this load order OBody NG gives vanilla-race NPCs no automatic preset - the active
// OBody_presetDistributionConfig.json (from "OBody NG ORefit MasterList 2025.02") lists every vanilla race in
// blacklistedRacesFemale / blacklistedRacesMale, and per the OBody NG JSON guide (Nexus article 4756) blacklisted races
// get no automatic distribution, while a preset set by hand (the O menu) ignores those rules.
//
// What: the tester asks OBody for the presets it offers that NPC (OBodyNative.GetAllPossiblePresets - the same list the
// O menu shows), picks one at random and applies it with OBodyNative.ApplyPresetByName, then refreshes the worn body
// armour exactly like OBody's own O-menu script does (ForcePresetApplicationImmediate: unequip + equip slot 32, or the
// OBody nude item when naked). Both natives are declared in OBody NG's own OBodyNative.psc.
//
// Nothing of OBody (files, JSON, MCM settings) is changed, and only NPCs the tester spawned itself are touched.
namespace BSF::OBodyLink
{
	// OBodyNative is a known Papyrus type (OBody NG installed and its scripts loaded)
	bool Available();



	// [+ 11/29 13:00] the lower-half copy gets the victim's OBody preset (async, logs "[OBody] mirror ...").
	// Why (log 12:51, splits #1-#9): after death the copy's 3D is rebuilt without its armour; the naked body shape that then
	// shows has another vertex count than the armour's own body, so the victim's captured shape data does not fit it and the
	// copy's OWN body was drawn - without the preset (BONES body r 6.96 = the unmorphed model) until the armour was put on
	// again 0.3-0.5 s later. Preset name: the one the tester gave, else OBody's own record (OBodyNGScript.OnActorGenerated /
	// the O menu: StorageUtil string "obody_<Papyrus FormID>_preset").
	void MirrorPreset(RE::Actor* a_victim, RE::Actor* a_copy);

	// [13:30 diagnostics] RaceMenu's own record of the body morphs on victim and copy (NiOverride.GetMorphNames, RaceMenu
	// NiOverride.psc), logged 0.3 / 1 / 2 s after the copy spawned, plus whether each one has its 3D. Answers whether the copy's
	// morphs are missing, lost, or present but not drawn on the naked body that shows after the 3D rebuild.
	void TraceMorphs(int a_splitId, RE::ActorHandle a_victim, RE::ActorHandle a_copy);
}
