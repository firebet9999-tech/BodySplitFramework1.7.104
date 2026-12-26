// BodySplitFramework_OBodyRandom.dll - optional add-on of BodySplitFramework (the user's own modpack only, 2026-11-29 16:45)
//
// What it does: the BodySplit TESTER's own women (10-person battle fighters, hit-test victims) get a random OBody NG preset,
// and the lower-half copy of such a woman gets the same preset. Nothing else in the game is touched.
// How: it only LISTENS to BodySplitFramework.dll's public SKSE messages (src/BSFMessages.h). The core mod has no OBody random
// code; without this add-on (or with it disabled in MO2) nothing happens.
// OBody NG is used only through its own Papyrus natives (OBodyNative.psc, OBody NG 4.3.7):
//   String[] Function GetAllPossiblePresets(actor a_actor) Global Native
//   Function ApplyPresetByName(Actor a_actor, String a_name) Global Native
// Note (logs 11/29): with the random body ON, 2 of 5 test battles crashed inside Precision.dll (12:44 with the O-menu style
// armour re-equip, 13:08 without it); with it OFF, 0 Precision crashes in 13 battles. Not proven to be the cause.

#include "BSFMessages.h"
#include "IniFile.h"
#include "SKSEMenuFramework.h"

namespace
{
	namespace IG = ImGuiMCP;
	namespace Msg = BSF::Messages;

	struct Cfg
	{
		bool enabled{ true };     // random preset for the tester's women
		int delayMs{ 900 };       // after the announcement (battle spawn) - 0 = at once (before the 3D is built)
		bool mirrorCopy{ true };  // the lower-half copy gets the victim's random preset
		bool refreshArmor{ false };  // re-equip body armour like OBody's O menu (off: Precision crash 12:44 right after it)
	} g_cfg;

	std::mutex g_lock;
	std::unordered_map<RE::FormID, std::string> g_applied;
	std::atomic<int> g_applyCount{ 0 };
	std::atomic<int> g_mirrorCount{ 0 };
	std::string g_last;

	std::filesystem::path IniPath() { return "Data/SKSE/Plugins/BodySplitFramework_OBodyRandom.ini"; }

	void LoadIni()
	{
		const BSF::Ini ini(IniPath());
		ini.Get("general.benabled", g_cfg.enabled);
		ini.Get("general.iapplydelayms", g_cfg.delayMs);
		ini.Get("general.bmirrortocopy", g_cfg.mirrorCopy);
		ini.Get("general.brefresharmor", g_cfg.refreshArmor);
		logger::info("settings: enabled={} delay={}ms mirrorToCopy={} refreshArmor={} (ini {})", g_cfg.enabled, g_cfg.delayMs, g_cfg.mirrorCopy,
			g_cfg.refreshArmor, ini.Loaded() ? "read" : "missing - defaults");
	}

	void SaveIni()
	{
		std::ofstream f(IniPath(), std::ios::trunc);
		f << "; BodySplitFramework OBody 랜덤 체형 애드온 (사용자 모드팩 전용)\n"
		     "; 테스터(BodySplit 테스터)가 소환한 여성 NPC에게만 OBody NG 프리셋을 무작위로 걸고, 그 NPC의 하체 사본에도 같은 프리셋을 겁니다.\n"
		     "; 다른 NPC·OBody 파일·설정은 건드리지 않습니다. 이 애드온을 끄거나 지우면 본 모드에서 이 기능이 완전히 사라집니다.\n"
		     "; (참고: 11/29 테스트에서 이 기능을 켠 전투 5판 중 2판에서 Precision.dll 충돌 - 원인으로 확정되지는 않음)\n"
		     "[General]\n"
		  << "bEnabled = " << (g_cfg.enabled ? 1 : 0) << "\n"
		  << "; 소환 후 프리셋을 거는 시점 (ms, 0 = 바로)\n"
		  << "iApplyDelayMs = " << g_cfg.delayMs << "\n"
		  << "; 하체 사본에도 같은 프리셋\n"
		  << "bMirrorToCopy = " << (g_cfg.mirrorCopy ? 1 : 0) << "\n"
		  << "; O 메뉴처럼 몸 방어구를 다시 입혀 즉시 갱신 (기본 끔 - 12:44 Precision 충돌 직전 동작)\n"
		  << "bRefreshArmor = " << (g_cfg.refreshArmor ? 1 : 0) << "\n";
		logger::info("settings saved to {}", IniPath().string());
	}

	RE::BSScript::Internal::VirtualMachine* VM() { return RE::BSScript::Internal::VirtualMachine::GetSingleton(); }

	class Callback : public RE::BSScript::IStackCallbackFunctor
	{
	public:
		explicit Callback(std::function<void(RE::BSScript::Variable)> a_fn) :
			_fn(std::move(a_fn)) {}
		void operator()(RE::BSScript::Variable a_result) override
		{
			if (_fn) {
				_fn(a_result);
			}
		}
		void SetObject(const RE::BSTSmartPointer<RE::BSScript::Object>&) override {}

	private:
		std::function<void(RE::BSScript::Variable)> _fn;
	};

	bool OBodyThere()
	{
		auto* vm = VM();
		return vm && vm->TypeIsValid("OBodyNative");
	}

	void RefreshLikeOBodyMenu(RE::Actor* a_actor)
	{
		auto* mgr = RE::ActorEquipManager::GetSingleton();
		if (!a_actor || !mgr) {
			return;
		}
		if (auto* body = a_actor->GetWornArmor(RE::BGSBipedObjectForm::BipedObjectSlot::kBody)) {
			mgr->UnequipObject(a_actor, body, nullptr, 1, nullptr, false, true, false, true);
			mgr->EquipObject(a_actor, body, nullptr, 1, nullptr, false, true, false, true);
		}
	}

	void ApplyNamed(RE::ActorHandle a_h, const std::string& a_name, const std::string& a_why, bool a_refresh)
	{
		auto a = a_h.get();
		auto* vm = VM();
		if (!a || !vm) {
			return;
		}
		RE::BSTSmartPointer<RE::BSScript::IStackCallbackFunctor> cb{ new Callback([a_h, a_name, a_why, a_refresh](RE::BSScript::Variable) {
			SKSE::GetTaskInterface()->AddTask([a_h, a_name, a_why, a_refresh]() {
				auto act = a_h.get();
				if (!act) {
					return;
				}
				if (a_refresh) {
					RefreshLikeOBodyMenu(act.get());
				}
				{
					std::scoped_lock l{ g_lock };
					g_applied[act->GetFormID()] = a_name;
					g_last = std::format("{:08X} '{}': {}", act->GetFormID(), act->GetDisplayFullName(), a_name);
				}
				logger::info("{:08X} '{}': preset '{}' applied ({}) | 3D {}", act->GetFormID(), act->GetDisplayFullName(), a_name, a_why,
					act->Get3D() ? "loaded" : "not yet built");
			});
		}) };
		auto* args = RE::MakeFunctionArguments(static_cast<RE::Actor*>(a.get()), RE::BSFixedString(a_name));
		if (!vm->DispatchStaticCall("OBodyNative", "ApplyPresetByName", args, cb)) {
			logger::warn("{:08X}: ApplyPresetByName could not be called", a->GetFormID());
		}
	}

	void ApplyRandom(RE::ActorHandle a_h, std::uint32_t a_battle)
	{
		auto a = a_h.get();
		if (!a || a->IsDead() || a->IsDisabled()) {
			return;
		}
		if (!OBodyThere()) {
			logger::warn("OBodyNative script not found (OBody NG not installed?) - random body skipped");
			return;
		}
		RE::BSTSmartPointer<RE::BSScript::IStackCallbackFunctor> cb{ new Callback([a_h, a_battle](RE::BSScript::Variable a_result) {
			std::vector<std::string> names;
			if (a_result.IsArray()) {
				if (auto arr = a_result.GetArray()) {
					for (std::uint32_t i = 0; i < arr->size(); ++i) {
						if ((*arr)[i].IsString()) {
							if (auto s = (*arr)[i].GetString(); !s.empty()) {
								names.emplace_back(s);
							}
						}
					}
				}
			}
			SKSE::GetTaskInterface()->AddTask([a_h, a_battle, names = std::move(names)]() {
				auto act = a_h.get();
				if (!act || act->IsDead() || act->IsDisabled()) {
					return;
				}
				if (names.empty()) {
					logger::warn("{:08X} '{}': OBody offers no preset for this NPC - body left as it is", act->GetFormID(), act->GetDisplayFullName());
					return;
				}
				static std::mt19937 rng{ std::random_device{}() };
				const auto& pick = names[rng() % names.size()];
				++g_applyCount;
				ApplyNamed(a_h, pick,
					std::format("random pick of {}{}", names.size(), a_battle ? std::format(", battle #{}", a_battle) : std::string(", hit test")),
					g_cfg.refreshArmor);
			});
		}) };
		auto* args = RE::MakeFunctionArguments(static_cast<RE::Actor*>(a.get()));
		if (!VM()->DispatchStaticCall("OBodyNative", "GetAllPossiblePresets", args, cb)) {
			logger::warn("{:08X}: GetAllPossiblePresets could not be called", a->GetFormID());
		}
	}

	void Later(int a_ms, std::function<void()> a_fn)
	{
		if (a_ms <= 0) {
			SKSE::GetTaskInterface()->AddTask(std::move(a_fn));
			return;
		}
		std::thread([a_ms, fn = std::move(a_fn)]() mutable {
			std::this_thread::sleep_for(std::chrono::milliseconds(a_ms));
			SKSE::GetTaskInterface()->AddTask(std::move(fn));
		}).detach();
	}

	// messages of BodySplitFramework.dll (SKSE delivers them on the thread that dispatched - the core dispatches on the main thread)
	void OnCore(SKSE::MessagingInterface::Message* a_msg)
	{
		if (!a_msg || !a_msg->data) {
			return;
		}
		switch (a_msg->type) {
		case Msg::kTesterWomanSpawned:
			{
				if (a_msg->dataLen < sizeof(Msg::TesterActor) || !g_cfg.enabled) {
					return;
				}
				const auto m = *static_cast<const Msg::TesterActor*>(a_msg->data);
				auto* actor = RE::TESForm::LookupByID<RE::Actor>(m.actor);
				if (!actor) {
					return;
				}
				Later(m.battleId ? g_cfg.delayMs : 500, [h = actor->GetHandle(), b = m.battleId]() { ApplyRandom(h, b); });
				break;
			}
		case Msg::kCopySpawned:
			{
				if (a_msg->dataLen < sizeof(Msg::CopyPair) || !g_cfg.mirrorCopy) {
					return;
				}
				const auto m = *static_cast<const Msg::CopyPair*>(a_msg->data);
				std::string name;
				{
					std::scoped_lock l{ g_lock };
					if (auto it = g_applied.find(m.victim); it != g_applied.end()) {
						name = it->second;
					}
				}
				auto* copy = RE::TESForm::LookupByID<RE::Actor>(m.copy);
				if (name.empty() || !copy || !OBodyThere()) {
					return;
				}
				++g_mirrorCount;
				ApplyNamed(copy->GetHandle(), name, std::format("split #{}: lower-half copy of {:08X}", m.splitId, m.victim), false);
				break;
			}
		default:
			break;
		}
	}

	void __stdcall Page()
	{
		IG::TextColored({ 1.0f, 0.75f, 0.45f, 1.0f }, "%s", "BodySplit 테스터 전용 - OBody 랜덤 체형 (사용자 모드팩 전용 애드온)");
		IG::Checkbox("테스터가 소환한 여성 NPC에게 OBody 프리셋 무작위 적용", &g_cfg.enabled);
		IG::SetNextItemWidth(200);
		IG::SliderInt("적용 시점 (ms, 개인전 소환 후)", &g_cfg.delayMs, 0, 1800);
		IG::Checkbox("하체 사본에도 같은 프리셋", &g_cfg.mirrorCopy);
		IG::Checkbox("O 메뉴처럼 몸 방어구 다시 입히기 (권장 안 함)", &g_cfg.refreshArmor);
		IG::Text("OBody NG: %s | 적용 %d회, 하체 사본 %d회", OBodyThere() ? "있음" : "없음", g_applyCount.load(), g_mirrorCount.load());
		{
			std::scoped_lock l{ g_lock };
			if (!g_last.empty()) {
				IG::TextColored({ 0.65f, 0.65f, 0.65f, 1.0f }, "마지막: %s", g_last.c_str());
			}
		}
		if (IG::Button("설정 저장 (BodySplitFramework_OBodyRandom.ini)")) {
			SaveIni();
		}
		IG::TextColored({ 0.65f, 0.65f, 0.65f, 1.0f }, "%s", "참고: 11/29 테스트에서 이 기능을 켠 전투 5판 중 2판 Precision.dll 충돌 (원인 미확정)");
	}

	void SetupLog()
	{
		auto dir = logger::log_directory();
		if (!dir) {
			return;
		}
		*dir /= "BodySplitFramework_OBodyRandom.log";
		auto sink = std::make_shared<spdlog::sinks::basic_file_sink_mt>(dir->string(), true);
		auto log = std::make_shared<spdlog::logger>("global", std::move(sink));
		log->set_level(spdlog::level::info);
		log->flush_on(spdlog::level::info);
		spdlog::set_default_logger(std::move(log));
		spdlog::set_pattern("[%H:%M:%S.%e] [%l] %v");
	}

	void OnSKSE(SKSE::MessagingInterface::Message* a_msg)
	{
		switch (a_msg->type) {
		case SKSE::MessagingInterface::kPostLoad:
			if (SKSE::GetMessagingInterface()->RegisterListener(Msg::kSender, OnCore)) {
				logger::info("listening to {} messages", Msg::kSender);
			} else {
				logger::warn("{}.dll not loaded - this add-on does nothing", Msg::kSender);
			}
			break;
		case SKSE::MessagingInterface::kDataLoaded:
			if (SKSEMenuFramework::IsInstalled()) {
				SKSEMenuFramework::SetSection("BodySplit OBody 랜덤 체형 (애드온)");
				SKSEMenuFramework::AddSectionItem("설정", Page);
			}
			logger::info("OBody NG {}", OBodyThere() ? "found" : "NOT found (OBodyNative script missing)");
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
	logger::info("BodySplitFramework_OBodyRandom {} loaded", SKSE::PluginDeclaration::GetSingleton()->GetVersion().string());
	LoadIni();
	SKSE::GetMessagingInterface()->RegisterListener(OnSKSE);
	return true;
}
