#pragma once

// [11/30 23:30] belly inflation compatibility (user 23:28): FILL HER UP (Baka Edition 2.0.3.9) and Soul Gem Oven 4 IF 1.9.4.
//
// What those mods do (read from their own files in the load order, not guessed):
//   FILL HER UP  sr_inflateQuest.psc - the belly is a RaceMenu body morph (default 'PregnancyBelly', MCM InflateMorph1..4) under
//                the key "sr_FillHerUp.esp", value = inflation / 10 (SetBellyMorphValue), or - with body morphs off - a node
//                scale on "NPC Belly" (NiOverride key FHU_MODKEY). The pools are PapyrusUtil StorageUtil floats on the actor:
//                "sr.inflater.cum.vaginal" / ".anal" / ".oral"; pool sizes are sr_inflateConfig.maxInflation (default 6) and
//                OralmaxInflation (default 2) on quest sr_inflateConfig (sr_FillHerUp.esp 001D8C).
//   SGO4 IF      dse_sgo_QuestBody_Main.pex - body sliders from its settings JSON ("Gems": morph 'PregnancyBelly', max 1.0) set
//                with NiOverride.SetBodyMorph under its own keys. Documentation\For Modders\Factions.txt: FactionPregnantPercent,
//                FactionInflatedPercent, FactionBellyScalingPercent (0..100, = pregnant + inflated, "the visual scaling"),
//                Sgo4IF.esp 000811 / 00081D / 00081E.
//
// 1) the lower half is a second actor (a copy): RaceMenu keeps body morphs per reference, so the copy had the victim's morphs
//    only as far as OBody's preset goes (log 23:18 split #1: victim 88 morph names, copy 86). Every morph of the victim, every
//    key, is copied to the copy (RaceMenu's own BodyMorph interface, skee64 IPluginInterface.h) and kept in step while the
//    split lives - FHU / SGO4 keep changing the victim (upper half) and the copy follows within a second.
// 2) stomach / uterus grow with what fills them: stomach with FHU's oral pool, uterus with FHU's vaginal pool + SGO4's belly
//    scaling. Anatomy (bionumbers.hms.harvard.edu 109067: the stomach holds up to ~4 L, ~1-1.5 L after a normal meal; uterus
//    7.5 x 5 x 2.5 cm, capacity 500-1000x at term, ~30 cm long): the pool fraction is taken as VOLUME and the mesh grows by the
//    cube root (stomach 1 L -> 4 L = x1.59 linear, uterus 7.5 cm -> 30 cm = x4 linear at a full pool).
// 3) the colon's fill (FHU anal pool) spills out of the lower half's cut through FluidSuite: OStrands_Fluid.PlaySemenAtNode (the
//    named-node API of the installed Fluid Improved DLL, which draws it with its Generic Fluid Overflow speed / spread / duration)
//    with GFO's own amount mapping (GFO_Controller.VisualUnits) and GFO's intensity dial for the anal channel
//    (GFO_VisualSettings.GetIntensityMultiplier(1)).
namespace BSF::Inflation
{
	void OnPostLoad();  // asks RaceMenu (skee) for its BodyMorph interface
	bool HaveMorphs();

	// 1) victim -> copy, all RaceMenu body morphs + the "NPC Belly" node scale. Returns morph entries changed (set / cleared).
	int MirrorMorphs(RE::Actor* a_victim, RE::Actor* a_copy, std::string* a_info);
	// signature of an actor's body-morph values and belly node scale (changes when FHU / SGO4 change the belly)
	std::uint64_t Signature(RE::Actor* a_actor);
	// belly morph total (all keys) of one morph name, for the logs
	float MorphTotal(RE::Actor* a_actor, const char* a_name);

	// [+ 12/01 14:35] belly governor (user 14:29). Our own body-morph key subtracts from each belly morph so that its total is
	// a_keep x (everything the other keys set), and at most a_cap (0 = no cap); the "NPC Belly" node scale likewise (its value before
	// us is remembered, a_nodeCap 0 = no cap). Only our key is ever written - FHU / SGO4 / OBody values stay as they are.
	// Returns the number of entries changed (the body is rebuilt by RaceMenu when > 0).
	inline constexpr const char* kGovKey = "BodySplitFramework.BellyGovernor";
	int GovernBelly(RE::Actor* a_actor, float a_keep, float a_cap, float a_nodeCap, std::string* a_info);
	void ReleaseBelly(RE::Actor* a_actor);          // our key cleared, node scale back to what the others set
	float BellyNodeOrig(RE::Actor* a_actor);        // NPC Belly scale as the other mods set it (before the governor)
	// Inflation.bBellyCapAlways: caps on living actors near the player (every fBellyCapInterval s). a_skip: split halves (the split
	// governs them itself). With the cap off, our key is taken off the living actors again (their own belly comes back).
	void TickBellyCap(const std::function<bool(RE::FormID)>& a_skip = {});
	// [+ v43m] the belly morph cap in force (0 = none): iBellyCapMode 1 = SGO4's max-level belly x fBellyCapScale, 2 = fBellyMorphCap
	float MorphCap();
	// SGO4's max-level belly morph, read from its own settings the way SGO4 reads them (Custom.json first, then Default.json):
	// PregnancyBellycap (its hard cap of that slider), else the Gems slider's Max; the largest SGO4Gems value seen in game if higher
	float SgoBellyMax(std::string* a_source = nullptr);
	void ResetBellyCap();                           // settings changed: SGO4's JSON read again, the next tick re-checks everyone
	// the cap as a fill fraction (1 = SGO4's max-level belly): our uterus grows no further than the capped belly (bBellyCapUterus)
	float CapFrac();

	struct Fill
	{
		bool fhu{ false }, sgo{ false };
		int fhuReads{ 0 };  // FHU StorageUtil answers in (3 = all)
		float oral{ 0.0f }, vag{ 0.0f }, anal{ 0.0f };
		float poolV{ 6.0f }, poolO{ 2.0f };
		float sgoBelly{ 0.0f }, sgoPreg{ 0.0f }, sgoInfl{ 0.0f };
	};
	// starts the async FHU reads, SGO4 read now. a_keep: an earlier complete read of this actor is kept (only SGO4 refreshed)
	void Request(RE::Actor* a_victim, bool a_keep = false);
	void Alias(RE::FormID a_copy, RE::FormID a_victim);  // the copy reads its victim's fill
	Fill Get(RE::FormID a_id);
	float StomachScale(const Fill& a_f);
	float UterusScale(const Fill& a_f);
	std::string Describe(const Fill& a_f);

	// [+ 23:55 test] fills the actor through FILL HER UP itself: sr_inflateQuest.InflateTo(actor, h, level, time) - h 1 vaginal,
	// 2 anal, 3 oral; level <= 0 = FHU's own maximum (MCM maxInflation). Returns what was dispatched, for the tester's log.
	std::string TestFill(RE::Actor* a_actor, int a_h, float a_level, float a_time);
	void LogFhuPools(RE::Actor* a_actor, const std::string& a_why);  // [+ 12/01] every FHU value that can move the pools, one line
	// [+ 12/01 05:15 test] Soul Gem Oven 4 (dse-soulgem-oven.esp) through its own functions: a_gems > 0 = that many full gems
	// (dse_sgo_QuestDatabase_Main.ActorGemAdd(actor, a_level) each - SGO refuses past the actor's gem max), 0 = ActorGemClear; then
	// dse_sgo_QuestBody_Main.ActorUpdate(actor, Force = true) so the belly follows at once
	std::string TestSgo(RE::Actor* a_actor, float a_fill);  // 0 = clear, 0..1 womb fill (SGO beta8 or SGO4 IF API)

	// [+ 00:15 test] FluidSuite's own GFO opening emission (OStrands_Fluid.PlaySemenAtOpening: 0 vaginal, 1 anal, 2 oral) on an actor
	std::string PlayOpeningTest(RE::ActorHandle a_actor, int a_channel, float a_amount, int a_splitId);

	// 3) one pulse of colon fluid at a node of the copy (async: GFO dial -> PlaySemenAtNode); a_share of GFO's amount
	// a_node empty = FluidSuite's GFO anal opening emission (PlaySemenAtOpening), its rim moved to the cut by Splitter (see colonRim)
	void PlayColonPulse(RE::ActorHandle a_copy, const std::string& a_node, float a_excess, float a_share, int a_splitId, int a_pulse);
	// [12/01 stage 2] FluidSuite particles at a named node of the actor (OStrands_Fluid.PlaySemenAtNode, its public Papyrus API) - uterus spill
	void PlayAtNode(RE::ActorHandle a_actor, const std::string& a_node, float a_amount, const std::string& a_why, bool a_log = true);
	// [12/02 v32] the user's FluidSuite fork (FluidSuite Cup v32, OStrands_Fluid_Improved.dll): its v31b vomit ("the best so far",
	// 2026-12-01) for our own fluid - FSCup_PlayV31b(actor, site, node, amount, spillway half width). a_site 3 = the v31b mouth cup
	// with its spillway crest on a_node (the uterus' lowest rim point), 1 = the anus. false = the fork / its v32 API is not there.
	bool  HasV31b();
	bool  PlayV31b(RE::ActorHandle a_actor, int a_site, const std::string& a_node, float a_amount, float a_spillHalfWidth, const std::string& a_why);
	float V31bBusy(RE::FormID a_actor);   // seconds a v31b run started on this actor still pours (0 = none)
	// [12/03 v33m] fixed fluid budget (Settings.h fluidBudgetPerActor): PlayV31b gives every site of an actor the same share once.
	// FluidRunDone: this site has had its run (or was skipped by the global cap) - nothing more is poured there.
	// FluidRunAt: true once the site's run started / was skipped; a_secondsAgo since then, a_particles asked for (0 = skipped).
	bool  FluidRunDone(RE::FormID a_actor, int a_site);
	bool  FluidRunAt(RE::FormID a_actor, int a_site, float& a_secondsAgo, int& a_particles);
	// [v43t] user 13:52: white floor pools with FHU / SGO empty. The run state is keyed by the copy's FormID, and the engine hands a new
	// copy a recycled temporary FormID (log 13:46 / 13:48: FF002610 reused, 'run +292.4s' / '+444.4s' = an earlier split's run). A new
	// copy forgets whatever an earlier reference with the same FormID left.
	void  ForgetFluidRun(RE::FormID a_actor);
}
