#include "OBodyLink.h"


// see OBodyLink.h. Calls into OBody NG only through its own Papyrus natives (OBodyNative.psc of OBody NG 4.3.7):
//   String[] Function GetAllPossiblePresets(actor a_actor) Global Native
//   Function ApplyPresetByName(Actor a_actor, String a_name) Global Native
namespace BSF::OBodyLink
{
	namespace
	{
		RE::BSScript::Internal::VirtualMachine* VM() { return RE::BSScript::Internal::VirtualMachine::GetSingleton(); }

		// a Papyrus call's result arrives on a VM thread: hand it to the main thread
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

	}

	bool Available()
	{
		auto* vm = VM();
		return vm && vm->TypeIsValid("OBodyNative");
	}

	namespace
	{
		void ApplyNamed(RE::ActorHandle a_h, const std::string& a_name, const std::string& a_why)
		{
			auto a = a_h.get();
			auto* vm = VM();
			if (!a || !vm) {
				return;
			}
			RE::BSTSmartPointer<RE::BSScript::IStackCallbackFunctor> cb{ new Callback([a_h, a_name, a_why](RE::BSScript::Variable) {
				SKSE::GetTaskInterface()->AddTask([a_h, a_name, a_why]() {
					if (auto act = a_h.get()) {
						logger::info("[OBody] mirror: copy {:08X} got preset '{}' ({})", act->GetFormID(), a_name, a_why);
					}
				});
			}) };
			auto* args = RE::MakeFunctionArguments(static_cast<RE::Actor*>(a.get()), RE::BSFixedString(a_name));
			if (!vm->DispatchStaticCall("OBodyNative", "ApplyPresetByName", args, cb)) {
				logger::warn("[OBody] mirror: ApplyPresetByName could not be called for {:08X}", a->GetFormID());
			}
		}
	}

	void MirrorPreset(RE::Actor* a_victim, RE::Actor* a_copy)
	{
		if (!a_victim || !a_copy || !Available()) {
			return;
		}
		const auto victimId = a_victim->GetFormID();
		const auto copyH = a_copy->GetHandle();
		// [16:45] presets of the tester's random-body add-on are mirrored by that add-on itself (BSF::Messages::kCopySpawned)
		// OBody's own record of what it gave the victim. Papyrus GetFormID() is a signed int, so the key is written that way
		auto* vm = VM();
		if (!vm || !vm->TypeIsValid("StorageUtil")) {
			return;
		}
		const std::string key = std::format("obody_{}_preset", static_cast<std::int32_t>(victimId));
		RE::BSTSmartPointer<RE::BSScript::IStackCallbackFunctor> cb{ new Callback([copyH, victimId, key](RE::BSScript::Variable a_result) {
			std::string name;
			if (a_result.IsString()) {
				name = std::string(a_result.GetString());
			}
			SKSE::GetTaskInterface()->AddTask([copyH, victimId, key, name]() {
				if (name.empty()) {
					logger::info("[OBody] mirror: victim {:08X} has no OBody preset on record ({}) - copy left as it is", victimId, key);
					return;
				}
				ApplyNamed(copyH, name, std::format("victim {:08X}, OBody record {}", victimId, key));
			});
		}) };
		auto* args = RE::MakeFunctionArguments(static_cast<RE::TESForm*>(nullptr), RE::BSFixedString(key), RE::BSFixedString(""));
		if (!vm->DispatchStaticCall("StorageUtil", "GetStringValue", args, cb)) {
			logger::warn("[OBody] mirror: StorageUtil.GetStringValue could not be called");
		}
	}

	namespace
	{
		void LogMorphNames(int a_splitId, const char* a_who, int a_ms, RE::ActorHandle a_h)
		{
			auto a = a_h.get();
			auto* vm = VM();
			if (!a || !vm || !vm->TypeIsValid("NiOverride")) {
				logger::info("[Morph #{}] +{}ms {}: {}", a_splitId, a_ms, a_who, a ? "NiOverride script not found" : "gone");
				return;
			}
			const auto id = a->GetFormID();
			const bool has3D = a->Get3D() != nullptr;
			RE::BSTSmartPointer<RE::BSScript::IStackCallbackFunctor> cb{ new Callback([a_splitId, a_who, a_ms, id, has3D](RE::BSScript::Variable a_result) {
				std::vector<std::string> names;
				if (a_result.IsArray()) {
					if (auto arr = a_result.GetArray()) {
						for (std::uint32_t i = 0; i < arr->size(); ++i) {
							if ((*arr)[i].IsString()) {
								names.emplace_back((*arr)[i].GetString());
							}
						}
					}
				}
				std::string sample;
				for (std::size_t i = 0; i < names.size() && i < 4; ++i) {
					sample += (i ? ", " : "") + names[i];
				}
				logger::info("[Morph #{}] +{}ms {} {:08X} (3D {}): {} body-morph names{}{}", a_splitId, a_ms, a_who, id, has3D ? "yes" : "no", names.size(),
					names.empty() ? "" : " e.g. ", sample);
			}) };
			auto* args = RE::MakeFunctionArguments(static_cast<RE::TESObjectREFR*>(a.get()));
			if (!vm->DispatchStaticCall("NiOverride", "GetMorphNames", args, cb)) {
				logger::warn("[Morph #{}] NiOverride.GetMorphNames could not be called", a_splitId);
			}
		}
	}

	void TraceMorphs(int a_splitId, RE::ActorHandle a_victim, RE::ActorHandle a_copy)
	{
		for (int ms : { 300, 1000, 2000 }) {
			std::thread([=]() {
				std::this_thread::sleep_for(std::chrono::milliseconds(ms));
				SKSE::GetTaskInterface()->AddTask([=]() {
					LogMorphNames(a_splitId, "victim", ms, a_victim);
					LogMorphNames(a_splitId, "copy", ms, a_copy);
				});
			}).detach();
		}
	}

}
