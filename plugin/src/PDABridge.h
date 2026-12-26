#pragma once

// [v49h25] Player Death Aftermath (PDA) bridge - user 12/10 18:49 / 20:31 / 20:43.
//
// What PDA does (its own sources, Player Death Aftermath\Source):
//  - pdaPlayerScript.PreScene() sets the global PDA_IsRunning (0x230B0B) to 1 the moment a PDA scene is about to start.
//  - A beheaded player gets a body of its own for the head (pdaUtilityScript.CreatePlayerHead: a copy of the player's base),
//    and pdaBanditPlayerScript.StartBanditNecro runs it through pdaNecroScript.PrepareActors / startNecro with the excluded
//    tags "Anal,Vaginal". The lower half of our split is handed to PDA the same way (the Papyrus side: BSF_PDAHook.psc).
//  - A beheaded player never sees the bandit menus: no execution / sell / revive choice, the ending is always the stake.
//    PDA's check for that cannot be used (it would cut the head off - CreatePlayerHead), so the same verdict is given by
//    answering the menus PDA shows in its curator mode (pda_BanditIntroMenu "give up", pda_BanditAftermathMenu "stake",
//    PDAGX's ending menus "stake"). The curator mode is switched on for the bandit event alone and given back afterwards.
//
// Nothing of PDA or PDAGX is changed on disk; only the runtime value of PDA_CuratorMode while a held split is in PDA's
// bandit event (its value before is kept in the co-save, record 'PDAC', and given back when PDA is over or at the next load).
namespace BSF::PDABridge
{
	void OnDataLoaded();
	void OnPostLoadGame();
	void Tick();   // from Splitter::Tick (main thread) - a global read when nothing is held
	void OnSave(SKSE::SerializationInterface* a_intfc);
	bool OnLoadRecord(SKSE::SerializationInterface* a_intfc, std::uint32_t a_type, std::uint32_t a_version, std::uint32_t a_length);
	void OnRevert();
	bool RegisterPapyrus(RE::BSScript::IVirtualMachine* a_vm);
	std::string Status();   // one line for the tester
	bool Ready();           // [v49h30] Player Death Aftermath.esp is loaded (its globals were found)
	bool IsStaked(RE::FormID a_lower);   // [v49h34] this lower-half copy was put on its own stake in PDA's ending (kept for good)
	// [v49h48t] the tester's animation preview: two actors in a SexLab scene with each upper-half candidate animation in turn
	void SetPreviewActors(RE::Actor* a_female, RE::Actor* a_male);
	void SendPreview(const char* a_cmd, float a_num);   // BSF_AnimPreview mod event: start / next / prev / replay / goto / stop
	std::string PreviewStatus();
}
