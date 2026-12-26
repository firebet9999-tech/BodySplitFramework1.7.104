#include "FadeLock.h"
#include "Inflation.h"
#include "DFRule.h"
#include "Events.h"
#include "LogBuffer.h"
#include "Settings.h"
#include "SceneUtil.h"
#include "Splitter.h"
#include "UI.h"
#include "ModGuards.h"
#include "PDABridge.h"
#include "DBFLink.h"

namespace
{
	void SetupLog()
	{
		auto dir = logger::log_directory();
		if (!dir) {
			return;
		}
		// [v49h27] crash recorder (user 12/10 22:51): the log of the session that crashed is no longer overwritten by the next start -
		// the last three sessions are kept as BodySplitFramework_prev1.log (newest) .. _prev3.log
		{
			std::error_code ec;
			const auto base = *dir;
			auto prev = [&](int a_i) { return base / std::format("BodySplitFramework_prev{}.log", a_i); };
			std::filesystem::remove(prev(3), ec);
			std::filesystem::rename(prev(2), prev(3), ec);
			std::filesystem::rename(prev(1), prev(2), ec);
			std::filesystem::rename(base / "BodySplitFramework.log", prev(1), ec);
		}
		*dir /= "BodySplitFramework.log";
		auto file = std::make_shared<spdlog::sinks::basic_file_sink_mt>(dir->string(), true);
		auto mem = BSF::LogBuffer::Get();  // [EXTRA] the tester's log page reads this one
		auto log = std::make_shared<spdlog::logger>("global", spdlog::sinks_init_list{ file, mem });
		log->set_level(spdlog::level::info);
		log->flush_on(spdlog::level::info);
		spdlog::set_default_logger(std::move(log));
		spdlog::set_pattern("[%H:%M:%S.%e] [%l] %v");
	}

	// [v49h27] crash recorder: the kept halves at every loading screen (door, fast travel, save load) - see Splitter::LogLife
	class LoadingSink final : public RE::BSTEventSink<RE::MenuOpenCloseEvent>
	{
	public:
		RE::BSEventNotifyControl ProcessEvent(const RE::MenuOpenCloseEvent* a_event, RE::BSTEventSource<RE::MenuOpenCloseEvent>*) override
		{
			const char* name = a_event ? a_event->menuName.c_str() : nullptr;
			if (name && std::string_view(name) == RE::LoadingMenu::MENU_NAME) {
				BSF::Splitter::Get().LogLife(a_event->opening ? "loading screen opened" : "loading screen closed");
			}
			return RE::BSEventNotifyControl::kContinue;
		}
	};
	LoadingSink g_loadingSink;

	void OnMessage(SKSE::MessagingInterface::Message* a_msg)
	{
		switch (a_msg->type) {
		case SKSE::MessagingInterface::kPostLoad:
			BSF::ModGuards::Install();   // [v40] DF / Next-Gen guards (their DLLs are loaded by now)
			BSF::Inflation::OnPostLoad();  // [11/30 23:30] RaceMenu's BodyMorph interface (belly morphs -> lower-half copy)
			BSF::DBFLink::OnPostLoad();    // [v49h28] Dynamic Bloodpool Framework API (pools in place of the EBT impact pools)
			break;
		case SKSE::MessagingInterface::kDataLoaded:
			BSF::Splitter::Get().OnDataLoaded();
			BSF::CombatEvents::Register();
			BSF::HitFeed::Init();   // [12/04 v33w] Precision's post-hit callback (contact point + weapon velocity of every melee hit)
			BSF::InputEvents::Register();
			BSF::UI::Register();
			BSF::Geo::DumpRaceMeshes();   // [12/05 v43d] beast / Erin head + tail meshes for their sagittal sections
			BSF::Geo::PreloadModels();    // [v49h4] the first split of a session no longer reads our NIFs mid-fight
			BSF::PDABridge::OnDataLoaded();   // [v49h25] Player Death Aftermath bridge (forms, menus to answer)
			BSF::ModGuards::ApplyRagdollDeaths();   // [v49h48o]
			if (auto* ui = RE::UI::GetSingleton()) {
				ui->AddEventSink<RE::MenuOpenCloseEvent>(&g_loadingSink);   // [v49h27] crash recorder
			}
			break;
		case SKSE::MessagingInterface::kPreLoadGame:
			++BSF::SceneUtil::g_loadGeneration;   // [v34t] deferred deletes never cross a load
			BSF::Tester::ObserveStop();  // our free camera must not survive a load
			BSF::Tester::ArmorTestCancel();  // [v49h14] no armour-test step may run on into the loaded world
			BSF::Tester::EbtSpasmTest(false);  // [+] test switch: EBT's own value back
			BSF::Splitter::Get().OnPreLoadGame();
			BSF::ModGuards::OnPreLoadGame();   // [v49h47]
			break;
		case SKSE::MessagingInterface::kSaveGame:
			BSF::Tester::EbtSpasmTest(false);  // [+] never saved with the test value (re-applies the permanent off)
			BSF::Splitter::Get().OnBeforeSave();   // [v49h42]
			break;
		case SKSE::MessagingInterface::kPostLoadGame:
		case SKSE::MessagingInterface::kNewGame:
			if (a_msg->type == SKSE::MessagingInterface::kNewGame) ++BSF::SceneUtil::g_loadGeneration;
			BSF::Splitter::Get().OnPostLoadGame();
			BSF::PDABridge::OnPostLoadGame();   // [v49h25] PDA's curator mode back if the save was made while this mod held it
			BSF::Tester::EbtSpasmDisablePermanent();  // [fix 19:40] EBT death spasm off (Compat.bDisableEbtSpasm)
			BSF::Tester::EbtSpasmRestore();           // [v46e] ... or, with the option off, EBT's values back (only what this mod had set)
			BSF::ModGuards::ApplyRagdollDeaths();      // [v49h48o] (the option may have been changed in the menu / INI)
			BSF::DFRule::LogConfig();                  // [v0.8] DF's rules as the save has them (MCM globals)
			BSF::Tester::PostLoadCensus();             // [+ 12/01] who is around after the load (arena hostile spawn hunt)
			break;
		default:
			break;
		}
	}
}

SKSEPluginLoad(const SKSE::LoadInterface* a_skse)
{
	SKSE::Init(a_skse);
	SetupLog();
	logger::info("BodySplitFramework {} loaded", SKSE::PluginDeclaration::GetSingleton()->GetVersion().string());

	BSF::Settings::Get().Load();
	BSF::CombatEvents::InstallHitHook();
	// [14:55] frame-level fade view / lock on active halves. [15:08] only when bFrameFadeLock = 1: the first start with this hook
	// crashed at the main menu inside the engine cull (SkyrimSE+0D515A5, crash-2026-11-29-06-04-35) - causality being checked
	if (BSF::Settings::Get().frameFadeLock) {
		BSF::FadeLock::Install();
	} else {
		logger::info("[FadeLock] not installed (Debug.bFrameFadeLock = 0)");
	}
	BSF::SceneUtil::InstallDecalSpy();  // [05:36] where the lower-half pool decals go  // [v0.8] fatal-hit position for the Dismembering Framework rules
	BSF::CrosshairRedirect::Register();  // [16:45] QuickLoot EE on the lower half (before other plugins add their crosshair sinks)
	SKSE::GetMessagingInterface()->RegisterListener(OnMessage);
	// [v49h25] BSF_PDAHook.psc natives (the SexLab thread hook that gives PDA's scenes of the halves their animations)
	if (auto* pap = SKSE::GetPapyrusInterface()) {
		pap->Register(BSF::PDABridge::RegisterPapyrus);
	}
	// [16:30] live copies are remembered in the co-save instead of the plugin's form list (save-load crash fix)
	if (auto* ser = SKSE::GetSerializationInterface()) {
		ser->SetUniqueID('BSFW');
		ser->SetSaveCallback([](SKSE::SerializationInterface* a) { BSF::Splitter::Get().OnSave(a); });
		ser->SetLoadCallback([](SKSE::SerializationInterface* a) { BSF::Splitter::Get().OnLoad(a); });
		ser->SetRevertCallback([](SKSE::SerializationInterface* a) { BSF::Splitter::Get().OnRevert(a); });
	}
	return true;
}
