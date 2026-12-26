#include "Inflation.h"

#include <Windows.h>
#ifdef GetObject
#undef GetObject  // BSScript::Variable::GetObject
#endif

#include "Settings.h"

// see Inflation.h
namespace BSF::Inflation
{
	namespace skee
	{
		// RaceMenu's public plugin interface, skee64\IPluginInterface.h (expired6978/SKSE64Plugins). The layout used here is the
		// same in every version from RaceMenu 0.4.x (skee\IPluginInterface.h, 2021-01) to the current one: virtual destructor,
		// GetVersion, Revert, then the BodyMorph methods in this order.
		class IPluginInterface
		{
		public:
			IPluginInterface() = default;
			virtual ~IPluginInterface() = default;
			virtual std::uint32_t GetVersion() = 0;
			virtual void Revert() = 0;
		};

		class IInterfaceMap
		{
		public:
			virtual IPluginInterface* QueryInterface(const char* a_name) = 0;
			virtual bool AddInterface(const char* a_name, IPluginInterface* a_interface) = 0;
			virtual IPluginInterface* RemoveInterface(const char* a_name) = 0;
		};

		struct InterfaceExchangeMessage
		{
			enum : std::uint32_t
			{
				kMessage_ExchangeInterface = 0x9E3779B9
			};
			IInterfaceMap* interfaceMap{ nullptr };
		};

		class IBodyMorphInterface : public IPluginInterface
		{
		public:
			class MorphKeyVisitor
			{
			public:
				virtual void Visit(const char*, float) = 0;
			};
			class StringVisitor
			{
			public:
				virtual void Visit(const char*) = 0;
			};
			class ActorVisitor
			{
			public:
				virtual void Visit(RE::TESObjectREFR*) = 0;
			};
			class MorphValueVisitor
			{
			public:
				virtual void Visit(RE::TESObjectREFR*, const char*, const char*, float) = 0;
			};
			class MorphVisitor
			{
			public:
				virtual void Visit(RE::TESObjectREFR*, const char*) = 0;
			};

			virtual void SetMorph(RE::TESObjectREFR* a_actor, const char* a_morphName, const char* a_morphKey, float a_relative) = 0;
			virtual float GetMorph(RE::TESObjectREFR* a_actor, const char* a_morphName, const char* a_morphKey) = 0;
			virtual void ClearMorph(RE::TESObjectREFR* a_actor, const char* a_morphName, const char* a_morphKey) = 0;
			virtual float GetBodyMorphs(RE::TESObjectREFR* a_actor, const char* a_morphName) = 0;
			virtual void ClearBodyMorphNames(RE::TESObjectREFR* a_actor, const char* a_morphName) = 0;
			virtual void VisitMorphs(RE::TESObjectREFR* a_actor, MorphVisitor& a_visitor) = 0;
			virtual void VisitKeys(RE::TESObjectREFR* a_actor, const char* a_name, MorphKeyVisitor& a_visitor) = 0;
			virtual void VisitMorphValues(RE::TESObjectREFR* a_actor, MorphValueVisitor& a_visitor) = 0;
			virtual void ClearMorphs(RE::TESObjectREFR* a_actor) = 0;
			virtual void ApplyVertexDiff(RE::TESObjectREFR* a_refr, RE::NiAVObject* a_rootNode, bool a_erase) = 0;
			virtual void ApplyBodyMorphs(RE::TESObjectREFR* a_refr, bool a_deferUpdate) = 0;
			virtual void UpdateModelWeight(RE::TESObjectREFR* a_refr, bool a_immediate) = 0;
		};
	}

	namespace
	{
		skee::IBodyMorphInterface* g_morph = nullptr;

		std::mutex g_lock;
		std::unordered_map<RE::FormID, Fill> g_fill;
		std::unordered_map<RE::FormID, RE::FormID> g_alias;

		constexpr const char* kBellyNode = "NPC Belly";
		constexpr const char* kFhuPlugin = "sr_FillHerUp.esp";
		constexpr RE::FormID kFhuConfigQuest = 0x001D8C;  // sr_inflateConfig (script sr_inflateConfig)
		constexpr const char* kSgoPlugin = "Sgo4IF.esp";
		constexpr RE::FormID kSgoBelly = 0x000811;  // FactionBellyScalingPercent
		constexpr RE::FormID kSgoPreg = 0x00081D;   // FactionPregnantPercent
		constexpr RE::FormID kSgoInfl = 0x00081E;   // FactionInflatedPercent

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

		struct Collect : skee::IBodyMorphInterface::MorphValueVisitor
		{
			std::map<std::pair<std::string, std::string>, float> values;
			void Visit(RE::TESObjectREFR*, const char* a_name, const char* a_key, float a_value) override
			{
				if (a_name && a_key) {
					values[{ a_name, a_key }] = a_value;
				}
			}
		};

		RE::NiAVObject* Belly(RE::Actor* a_actor)
		{
			auto* root = a_actor ? a_actor->Get3D(false) : nullptr;
			return root ? root->GetObjectByName(kBellyNode) : nullptr;
		}

		// [+ 12/01 14:35] belly governor: per actor, the node scale the other mods set and the one we last wrote
		struct NodeGov
		{
			float orig{ 1.0f };
			float wrote{ -1.0f };
		};
		std::unordered_map<RE::FormID, NodeGov> g_nodeGov;
		std::mutex g_govLock;
		void ForgetNode(RE::FormID a_id)
		{
			std::lock_guard lk(g_govLock);
			g_nodeGov.erase(a_id);
		}
		bool IsBellyMorph(std::string_view a_name)
		{
			const auto& list = Settings::Get().bellyMorphNames;
			if (list.empty()) {
				return a_name.find("Belly") != std::string_view::npos || a_name.find("Pregnan") != std::string_view::npos;
			}
			std::size_t b = 0;
			while (b <= list.size()) {
				auto e = list.find(',', b);
				if (e == std::string::npos) e = list.size();
				std::string_view item(list.data() + b, e - b);
				while (!item.empty() && item.front() == ' ') item.remove_prefix(1);
				while (!item.empty() && item.back() == ' ') item.remove_suffix(1);
				if (!item.empty() && item == a_name) {
					return true;
				}
				b = e + 1;
			}
			return false;
		}

		// body-shape keys (OBody preset, RaceMenu sliders, BodyGen) are not inflation: the governor leaves them alone
		bool IgnoredKey(std::string_view a_key)
		{
			std::string k(a_key);
			std::transform(k.begin(), k.end(), k.begin(), [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
			std::string list = Settings::Get().bellyIgnoreKeys;
			std::transform(list.begin(), list.end(), list.begin(), [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
			std::size_t b = 0;
			while (b < list.size()) {
				auto e = list.find(',', b);
				if (e == std::string::npos) e = list.size();
				std::string item = list.substr(b, e - b);
				while (!item.empty() && item.front() == ' ') item.erase(item.begin());
				while (!item.empty() && item.back() == ' ') item.pop_back();
				if (!item.empty() && k.find(item) != std::string::npos) {
					return true;
				}
				b = e + 1;
			}
			return false;
		}

		float VarFloat(const RE::BSScript::Variable& a_v, float a_def)
		{
			if (a_v.IsFloat()) {
				return a_v.GetFloat();
			}
			if (a_v.IsInt()) {
				return static_cast<float>(a_v.GetSInt());
			}
			return a_def;
		}

		// an auto property of a quest's script, read from the VM (FHU's MCM pool sizes)
		float QuestFloat(RE::FormID a_local, const char* a_plugin, const char* a_script, const char* a_prop, float a_def, bool& a_ok)
		{
			a_ok = false;
			auto* dh = RE::TESDataHandler::GetSingleton();
			auto* q = dh ? dh->LookupForm<RE::TESQuest>(a_local, a_plugin) : nullptr;
			auto* vm = VM();
			if (!q || !vm) {
				return a_def;
			}
			auto* policy = vm->GetObjectHandlePolicy();
			if (!policy) {
				return a_def;
			}
			const auto h = policy->GetHandleForObject(RE::TESQuest::FORMTYPE, q);
			if (!h) {
				return a_def;
			}
			RE::BSTSmartPointer<RE::BSScript::Object> obj;
			if (!vm->FindBoundObject(h, a_script, obj) || !obj) {
				return a_def;
			}
			const auto* var = obj->GetProperty(a_prop);
			if (!var || !(var->IsFloat() || var->IsInt())) {
				return a_def;
			}
			a_ok = true;
			return VarFloat(*var, a_def);
		}

		void ReadSgo(RE::Actor* a_actor, Fill& a_f)
		{
			auto* dh = RE::TESDataHandler::GetSingleton();
			if (!a_actor || !dh || !dh->LookupModByName(kSgoPlugin)) {
				return;
			}
			auto rank = [&](RE::FormID a_id) {
				auto* fac = dh->LookupForm<RE::TESFaction>(a_id, kSgoPlugin);
				if (!fac) {
					return 0.0f;
				}
				const auto r = a_actor->GetFactionRank(fac, a_actor->IsPlayerRef());
				return r > 0 ? std::clamp(static_cast<float>(r) / 100.0f, 0.0f, 1.0f) : 0.0f;
			};
			a_f.sgo = true;
			a_f.sgoBelly = rank(kSgoBelly);
			a_f.sgoPreg = rank(kSgoPreg);
			a_f.sgoInfl = rank(kSgoInfl);
		}

		// pool fraction taken as volume, mesh grows by its cube root up to the anatomical maximum (linear)
		float Grow(float a_fraction, float a_maxLinear)
		{
			const float m = std::clamp(a_maxLinear, 1.0f, 8.0f);
			const float f = std::clamp(a_fraction, 0.0f, 1.0f);
			const float volume = 1.0f + (m * m * m - 1.0f) * f;
			return std::cbrt(volume);
		}
	}

	// [+ v43m 12/06 01:19] belly cap at Soul Gem Oven's max-level belly (user: "FHU + SGO both at max -> far too big").
	// Evidence (read 01:25): SGO4 IF 1.9.4 dse_sgo_QuestConfig_Main reads "../../../configs/dse-soulgem-oven/settings/Custom.json"
	// (JsonUtil, from Data/SKSE/Plugins/StorageUtilData = Data/configs/...) and falls back to Default.json; dse_sgo_QuestBody_Main
	// applies the Gems sliders (Default and the user's Custom.json: morph 'PregnancyBelly' Max 1.0, key "SGO4Gems") at a percentage of
	// their Max, capped by '<slider>cap' (Default.json "PregnancyBellycap": 1.0, "Hardcapped at 1.0 scaling" - its Inflation.txt).
	// Game log 00:45: PregnancyBelly[SGO4Gems]=1.000 at SGO4 belly 100%, + PregnancyBelly[sr_fillherup.esp]=0.720 -> 1.720.
	namespace
	{
		std::mutex g_capLock;
		bool g_sgoRead{ false };
		float g_sgoJson{ 0.0f };      // SGO4's max-level belly from its JSON (0 = not found)
		float g_sgoSeen{ 0.0f };      // the largest SGO4Gems value seen in game
		std::string g_sgoSrc;
		std::atomic<int> g_capEpoch{ 0 };

		std::string ReadText(const std::filesystem::path& a_p)
		{
			std::ifstream f(a_p, std::ios::binary);
			if (!f) {
				return {};
			}
			std::stringstream ss;
			ss << f.rdbuf();
			return ss.str();
		}

		// "key" : number at top level of a JSON text (SGO4's settings are flat apart from "Sliders")
		std::optional<float> JsonNumber(const std::string& a_text, const std::string& a_key)
		{
			const auto at = a_text.find("\"" + a_key + "\"");
			if (at == std::string::npos) {
				return std::nullopt;
			}
			auto c = a_text.find(':', at + a_key.size() + 2);
			if (c == std::string::npos) {
				return std::nullopt;
			}
			++c;
			while (c < a_text.size() && std::isspace(static_cast<unsigned char>(a_text[c]))) ++c;
			try {
				std::size_t used = 0;
				const float v = std::stof(a_text.substr(c, 32), &used);
				return used ? std::optional<float>(v) : std::nullopt;
			} catch (...) {
				return std::nullopt;
			}
		}

		// the largest Max of a belly morph in SGO4's "Gems" slider list ({"Max": .., "Name": .., "Type": "morph"})
		std::optional<float> GemsBellyMax(const std::string& a_text)
		{
			const auto g = a_text.find("\"Gems\"");
			if (g == std::string::npos) {
				return std::nullopt;
			}
			const auto lb = a_text.find('[', g), rb = a_text.find(']', g);
			if (lb == std::string::npos || rb == std::string::npos || rb < lb) {
				return std::nullopt;
			}
			std::optional<float> best;
			std::size_t b = lb;
			while (true) {
				const auto o = a_text.find('{', b);
				if (o == std::string::npos || o > rb) break;
				const auto e = a_text.find('}', o);
				if (e == std::string::npos || e > rb) break;
				const std::string obj = a_text.substr(o, e - o + 1);
				b = e + 1;
				std::string lo = obj;
				std::transform(lo.begin(), lo.end(), lo.begin(), [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
				if (lo.find("\"morph\"") == std::string::npos) continue;          // bone sliders: node scale, not this cap
				const auto n = obj.find("\"Name\"");
				if (n == std::string::npos) continue;
				const auto q1 = obj.find('"', obj.find(':', n) + 1);
				const auto q2 = q1 == std::string::npos ? q1 : obj.find('"', q1 + 1);
				if (q2 == std::string::npos) continue;
				if (!IsBellyMorph(std::string_view(obj).substr(q1 + 1, q2 - q1 - 1))) continue;
				if (auto m = JsonNumber(obj, "Max"); m && *m > 0.0f) {
					best = best ? std::max(*best, *m) : *m;
				}
			}
			return best;
		}

		void ReadSgoJson()
		{
			g_sgoRead = true;
			g_sgoJson = 0.0f;
			g_sgoSrc.clear();
			auto* dh = RE::TESDataHandler::GetSingleton();
			if (!dh || (!dh->LookupModByName(kSgoPlugin) && !dh->LookupModByName("dse-soulgem-oven.esp"))) {
				g_sgoSrc = "Soul Gem Oven not loaded";
				return;
			}
			const std::filesystem::path dir = "Data/configs/dse-soulgem-oven/settings";
			const std::string custom = ReadText(dir / "Custom.json"), def = ReadText(dir / "Default.json");
			// SGO4's own order: the user's Custom.json, then Default.json
			std::optional<float> cap, gems;
			std::string capFrom, gemsFrom;
			if (auto v = JsonNumber(custom, "PregnancyBellycap")) { cap = v; capFrom = "Custom.json"; }
			else if (auto w = JsonNumber(def, "PregnancyBellycap")) { cap = w; capFrom = "Default.json"; }
			if (auto v = GemsBellyMax(custom)) { gems = v; gemsFrom = "Custom.json"; }
			else if (auto w = GemsBellyMax(def)) { gems = w; gemsFrom = "Default.json"; }
			if (cap && *cap > 0.0f) {
				g_sgoJson = *cap;
			} else if (gems) {
				g_sgoJson = *gems;
			}
			g_sgoSrc = std::format("SGO4 JSON: PregnancyBellycap {} ({}), Gems belly slider Max {} ({}){}", cap ? std::format("{:.3f}", *cap) : "-",
				capFrom.empty() ? "not set" : capFrom, gems ? std::format("{:.3f}", *gems) : "-", gemsFrom.empty() ? "not set" : gemsFrom,
				custom.empty() && def.empty() ? " - neither file could be read" : "");
		}
	}

	float SgoBellyMax(std::string* a_source)
	{
		std::lock_guard lk(g_capLock);
		if (!g_sgoRead) {
			ReadSgoJson();
			logger::info("[BellyCap] {} -> SGO4 max-level belly {:.3f}", g_sgoSrc, g_sgoJson);
		}
		float m = std::max(g_sgoJson, g_sgoSeen);
		if (a_source) {
			*a_source = g_sgoSrc + (g_sgoSeen > g_sgoJson + 1e-3f ? std::format(", seen in game {:.3f}", g_sgoSeen) : std::string());
		}
		if (m <= 0.0f) {
			m = std::max(0.05f, Settings::Get().bellyCapFallback);
		}
		return m;
	}

	void ResetBellyCap()
	{
		{
			std::lock_guard lk(g_capLock);
			g_sgoRead = false;
		}
		++g_capEpoch;
	}

	float MorphCap()
	{
		const auto& cfg = Settings::Get();
		switch (cfg.bellyCapMode) {
		case 0:
			return 0.0f;
		case 2:
			return std::max(0.0f, cfg.bellyMorphCap);
		default:
			return SgoBellyMax() * std::clamp(cfg.bellyCapScale, 0.05f, 5.0f);
		}
	}

	float CapFrac()
	{
		const auto& cfg = Settings::Get();
		if (!cfg.bellyCapUterus) {
			return 1.0f;
		}
		const float cap = MorphCap();
		if (cap <= 0.0f) {
			return 1.0f;
		}
		return std::clamp(cap / SgoBellyMax(), 0.0f, 1.0f);   // fill fraction 1 = SGO4's max-level belly
	}

	void OnPostLoad()
	{
		auto* msg = SKSE::GetMessagingInterface();
		if (!msg) {
			return;
		}
		skee::InterfaceExchangeMessage ex;
		msg->Dispatch(skee::InterfaceExchangeMessage::kMessage_ExchangeInterface, &ex, sizeof(ex), "skee");
		if (!ex.interfaceMap) {
			logger::warn("[Inflation] RaceMenu (skee) did not answer the interface exchange - body morphs of the lower half are not mirrored");
			return;
		}
		auto* bm = ex.interfaceMap->QueryInterface("BodyMorph");
		g_morph = static_cast<skee::IBodyMorphInterface*>(bm);
		logger::info("[Inflation] RaceMenu BodyMorph interface {} (version {})", g_morph ? "found" : "NOT found", g_morph ? g_morph->GetVersion() : 0u);
	}

	bool HaveMorphs() { return g_morph != nullptr; }

	std::uint64_t Signature(RE::Actor* a_actor)
	{
		if (!a_actor) {
			return 0;
		}
		std::uint64_t h = 1469598103934665603ull;
		auto mix = [&](std::uint64_t v) {
			h ^= v;
			h *= 1099511628211ull;
		};
		if (g_morph) {
			Collect c;
			g_morph->VisitMorphValues(a_actor, c);
			for (auto& [k, v] : c.values) {
				mix(std::hash<std::string>{}(k.first));
				mix(std::hash<std::string>{}(k.second));
				mix(static_cast<std::uint64_t>(std::lround(v * 1000.0f)));
			}
		}
		if (auto* b = Belly(a_actor)) {
			mix(static_cast<std::uint64_t>(std::lround(b->local.scale * 1000.0f)));
		}
		return h;
	}

	float MorphTotal(RE::Actor* a_actor, const char* a_name)
	{
		return g_morph && a_actor ? g_morph->GetBodyMorphs(a_actor, a_name) : 0.0f;
	}

	float BellyNodeOrig(RE::Actor* a_actor)
	{
		auto* b = Belly(a_actor);
		if (!b) {
			return 1.0f;
		}
		std::lock_guard lk(g_govLock);
		auto it = g_nodeGov.find(a_actor->GetFormID());
		// our write still stands -> the others' value is the remembered one; anything else is theirs
		if (it != g_nodeGov.end() && it->second.wrote > 0.0f && std::abs(b->local.scale - it->second.wrote) < 1e-4f) {
			return it->second.orig;
		}
		return b->local.scale;
	}

	int GovernBelly(RE::Actor* a_actor, float a_keep, float a_cap, float a_nodeCap, std::string* a_info)
	{
		if (!a_actor) {
			return 0;
		}
		a_keep = std::clamp(a_keep, 0.0f, 1.0f);
		int changed = 0;
		std::string note;
		if (g_morph) {
			Collect c;
			g_morph->VisitMorphValues(a_actor, c);
			std::map<std::string, float> others, ours;
			for (auto& [k, val] : c.values) {
				if (!IsBellyMorph(k.first) || (k.second != kGovKey && IgnoredKey(k.second))) {
					continue;
				}
				(k.second == kGovKey ? ours : others)[k.first] += val;
				if (k.second == "SGO4Gems" && val > 0.0f) {   // [v43m] SGO4's own key: the largest value it really sets
					std::lock_guard lk(g_capLock);
					if (val > g_sgoSeen + 1e-3f) {
						g_sgoSeen = val;
					}
				}
			}
			for (auto& [name, cur] : ours) {
				others.try_emplace(name, 0.0f);
			}
			for (auto& [name, tot] : others) {
				float target = tot > 0.0f ? tot * a_keep : tot;
				if (a_cap > 0.0f && target > a_cap) {
					target = a_cap;
				}
				// [+ v43m] Inflation.fBellyCapSoftness: the last part below the cap eases in (tanh knee) instead of a hard stop
				if (const float soft = std::clamp(Settings::Get().bellyCapSoft, 0.0f, 0.9f); a_cap > 0.0f && soft > 0.0f) {
					const float raw = tot > 0.0f ? tot * a_keep : tot;
					const float knee = a_cap * (1.0f - soft);
					if (raw > knee) {
						target = std::min(target, knee + (a_cap - knee) * std::tanh((raw - knee) / (a_cap - knee)));
					}
				}
				const float want = std::min(0.0f, target - tot);
				const float have = ours.contains(name) ? ours[name] : 0.0f;
				if (std::abs(want - have) > 1e-3f) {
					if (std::abs(want) < 1e-4f) {
						g_morph->ClearMorph(a_actor, name.c_str(), kGovKey);
					} else {
						g_morph->SetMorph(a_actor, name.c_str(), kGovKey, want);
					}
					++changed;
				}
				if (a_info && std::abs(tot) > 1e-3f) {
					note += std::format(" {} {:.3f}->{:.3f}", name, tot, tot + want);
				}
			}
			if (changed > 0) {
				g_morph->UpdateModelWeight(a_actor, false);
			}
		}
		if (auto* b = Belly(a_actor)) {
			const float orig = BellyNodeOrig(a_actor);
			float target = orig > 1.0f ? 1.0f + (orig - 1.0f) * a_keep : orig;
			if (a_nodeCap > 0.0f && target > a_nodeCap) {
				target = std::max(1.0f, a_nodeCap);
			}
			if (std::abs(b->local.scale - target) > 1e-4f) {
				b->local.scale = target;
				RE::NiUpdateData ud{};
				b->Update(ud);
				++changed;
			}
			{
				std::lock_guard lk(g_govLock);
				auto& g = g_nodeGov[a_actor->GetFormID()];
				g.orig = orig;
				g.wrote = target;
			}
			if (a_info && (orig > 1.0001f || target != orig)) {
				note += std::format(" | NPC Belly {:.3f}->{:.3f}", orig, target);
			}
		}
		if (a_info) {
			*a_info = std::format("keep {:.2f} cap {:.2f} node cap {:.2f}:{} ({} change(s))", a_keep, a_cap, a_nodeCap,
				note.empty() ? std::string(" no belly morphs") : note, changed);
		}
		return changed;
	}

	void ReleaseBelly(RE::Actor* a_actor)
	{
		if (!a_actor) {
			return;
		}
		bool any = false;
		if (g_morph) {
			Collect c;
			g_morph->VisitMorphValues(a_actor, c);
			for (auto& [k, val] : c.values) {
				if (k.second == kGovKey) {
					g_morph->ClearMorph(a_actor, k.first.c_str(), kGovKey);
					any = true;
				}
			}
			if (any) {
				g_morph->UpdateModelWeight(a_actor, false);
			}
		}
		if (auto* b = Belly(a_actor)) {
			const float orig = BellyNodeOrig(a_actor);
			if (std::abs(b->local.scale - orig) > 1e-4f) {
				b->local.scale = orig;
				RE::NiUpdateData ud{};
				b->Update(ud);
			}
		}
		ForgetNode(a_actor->GetFormID());
	}

	void TickBellyCap(const std::function<bool(RE::FormID)>& a_skip)
	{
		if (!g_morph) {
			return;   // no RaceMenu BodyMorph interface: nothing to cap or to clear
		}
		auto& cfg = Settings::Get();
		const float cap = MorphCap();
		const bool on = cfg.bellyCapAlways && (cap > 0.0f || cfg.bellyNodeScaleCap > 0.0f);
		static auto next = std::chrono::steady_clock::now();
		static bool wasOn = false;
		static int epoch = -1;
		static bool released = true;      // nothing of ours left on living actors
		const auto now = std::chrono::steady_clock::now();
		if (now < next) {
			return;
		}
		next = now + std::chrono::milliseconds(static_cast<int>(std::clamp(on ? cfg.bellyCapInterval : 3.0f, 0.05f, 10.0f) * 1000.0f));
		if (on != wasOn || epoch != g_capEpoch.load()) {
			std::string src;
			const float sgo = SgoBellyMax(&src);
			logger::info("[BellyCap] {} | mode {} -> morph cap {:.3f} (SGO4 max-level belly {:.3f} x {:.2f}), node cap {:.2f}, softness {:.2f}, "
						 "player {} / NPCs {}, every {:.2f} s | {}",
				on ? "ON" : "off", cfg.bellyCapMode, cap, sgo, cfg.bellyCapScale, cfg.bellyNodeScaleCap, cfg.bellyCapSoft,
				cfg.bellyCapPlayer ? "yes" : "no", cfg.bellyCapNPC ? "yes" : "no", cfg.bellyCapInterval, src);
			wasOn = on;
			epoch = g_capEpoch.load();
			released = false;   // a toggle or a new setting: everyone is looked at again
		}
		if (!on && released) {
			return;
		}
		std::vector<RE::Actor*> actors;
		auto* pc = RE::PlayerCharacter::GetSingleton();
		if (pc) {
			actors.push_back(pc);
		}
		if (auto* pl = RE::ProcessLists::GetSingleton()) {
			for (auto& h : pl->highActorHandles) {
				if (auto ac = h.get()) {
					actors.push_back(ac.get());
				}
			}
		}
		static int logged = 0;
		int stillOurs = 0;
		for (auto* a : actors) {
			if (!a || !a->Is3DLoaded() || a->IsDead()) {
				continue;   // split halves are governed by the split itself (Splitter::TickInflation)
			}
			if (a_skip && a_skip(a->GetFormID())) {
				continue;   // a living half of a self-split test: the split's own governor
			}
			const bool want = on && (a == pc ? cfg.bellyCapPlayer : cfg.bellyCapNPC);
			if (want) {
				std::string info;
				if (GovernBelly(a, 1.0f, cap, cfg.bellyNodeScaleCap, &info) > 0 && logged < 60) {
					++logged;
					logger::info("[BellyCap] {:08X} '{}': {}", a->GetFormID(), a->GetName(), info);
				}
				continue;
			}
			// the cap is off (or not for this actor): our key comes off, the others' belly is shown as they set it
			Collect c;
			g_morph->VisitMorphValues(a, c);
			bool ours = false;
			for (auto& [k, v] : c.values) {
				if (k.second == kGovKey) {
					ours = true;
					break;
				}
			}
			if (ours) {
				ReleaseBelly(a);
				++stillOurs;
				if (logged < 60) {
					++logged;
					logger::info("[BellyCap] {:08X} '{}': cap off -> our key cleared, belly as the other mods set it", a->GetFormID(), a->GetName());
				}
			}
		}
		if (!on && stillOurs == 0) {
			released = true;
		}
	}

	int MirrorMorphs(RE::Actor* a_victim, RE::Actor* a_copy, std::string* a_info)
	{
		if (!a_victim || !a_copy) {
			return 0;
		}
		int set = 0, cleared = 0;
		std::string belly;
		if (g_morph) {
			Collect v, c;
			g_morph->VisitMorphValues(a_victim, v);
			g_morph->VisitMorphValues(a_copy, c);
			// [+ 12/01 14:35] the belly governor's own key (kGovKey) is per half - never copied, never cleared on the copy
			std::erase_if(v.values, [](const auto& e) { return e.first.second == kGovKey; });
			std::erase_if(c.values, [](const auto& e) { return e.first.second == kGovKey; });
			for (auto& [k, val] : v.values) {
				auto it = c.values.find(k);
				if (it == c.values.end() || std::abs(it->second - val) > 1e-4f) {
					g_morph->SetMorph(a_copy, k.first.c_str(), k.second.c_str(), val);
					++set;
				}
			}
			for (auto& [k, val] : c.values) {
				if (!v.values.contains(k)) {
					g_morph->ClearMorph(a_copy, k.first.c_str(), k.second.c_str());
					++cleared;
				}
			}
			if (set + cleared > 0) {
				g_morph->UpdateModelWeight(a_copy, false);
			}
			// the belly morphs (any name with "Belly" / "Pregnan") and their keys, for the log
			for (auto& [k, val] : v.values) {
				const std::string_view n = k.first;
				if ((n.find("Belly") != std::string_view::npos || n.find("Pregnan") != std::string_view::npos) && std::abs(val) > 1e-3f) {
					belly += std::format(" {}[{}]={:.3f}", k.first, k.second, val);
				}
			}
			if (a_info) {
				*a_info = std::format("{} victim morph entries, {} set / {} cleared on the copy{}", v.values.size(), set, cleared,
					belly.empty() ? std::string(" | belly morphs: none") : " | belly morphs:" + belly);
			}
		} else if (a_info) {
			*a_info = "RaceMenu BodyMorph interface missing";
		}
		// FHU's node mode (body morphs off) and SGO4 bone sliders scale "NPC Belly" through NiOverride on the victim only
		// [+ 12/01 14:35] the value the other mods set (the upper half's own node may be calmed by the belly governor)
		auto* vb = Belly(a_victim);
		auto* cb = Belly(a_copy);
		if (vb && cb) {
			const float vo = BellyNodeOrig(a_victim), co = BellyNodeOrig(a_copy);
			if (std::abs(vo - co) > 1e-4f) {
				cb->local.scale = vo;
				ForgetNode(a_copy->GetFormID());
				if (a_info) {
					*a_info += std::format(" | NPC Belly scale {:.3f} -> copy", vo);
				}
				++set;
			}
		}
		return set + cleared;
	}

	void Alias(RE::FormID a_copy, RE::FormID a_victim)
	{
		std::lock_guard lk(g_lock);
		g_alias[a_copy] = a_victim;
	}

	void Request(RE::Actor* a_victim, bool a_keep)
	{
		if (!a_victim) {
			return;
		}
		auto& cfg = Settings::Get();
		const auto id = a_victim->GetFormID();
		// [23:50] the read is started when the split is queued (Papyrus answers a frame or more later); at the copy's spawn the
		// complete answer is kept, so the organs of the cut never see an emptied entry while a second read is on its way
		if (a_keep) {
			std::lock_guard lk(g_lock);
			if (auto it = g_fill.find(id); it != g_fill.end() && (!it->second.fhu || it->second.fhuReads >= 3)) {
				ReadSgo(a_victim, it->second);
				return;
			}
		}
		Fill f;
		f.poolV = cfg.fhuPool;
		f.poolO = cfg.fhuOralPool;
		ReadSgo(a_victim, f);
		auto* dh = RE::TESDataHandler::GetSingleton();
		auto* vm = VM();
		const bool fhu = dh && dh->LookupModByName(kFhuPlugin) && vm && vm->TypeIsValid("StorageUtil");
		std::string pools = "FHU not loaded";
		if (fhu) {
			f.fhu = true;
			bool okV = false, okO = false;
			f.poolV = QuestFloat(kFhuConfigQuest, kFhuPlugin, "sr_inflateConfig", "maxInflation", cfg.fhuPool, okV);
			f.poolO = QuestFloat(kFhuConfigQuest, kFhuPlugin, "sr_inflateConfig", "OralmaxInflation", cfg.fhuOralPool, okO);
			if (!(f.poolV > 0.01f)) f.poolV = cfg.fhuPool;
			if (!(f.poolO > 0.01f)) f.poolO = cfg.fhuOralPool;
			pools = std::format("FHU pools vaginal/anal {:.2f} ({}), oral {:.2f} ({})", f.poolV, okV ? "MCM" : "INI fallback", f.poolO, okO ? "MCM" : "INI fallback");
		}
		{
			std::lock_guard lk(g_lock);
			g_fill[id] = f;
		}
		LogFhuPools(a_victim, "at the split read");
		logger::info("[Inflation] {:08X} '{}': {} | SGO4 {}", id, a_victim->GetDisplayFullName(), pools,
			f.sgo ? std::format("belly {:.0f}% (pregnant {:.0f}%, inflated {:.0f}%)", f.sgoBelly * 100.0f, f.sgoPreg * 100.0f, f.sgoInfl * 100.0f) :
					std::string("not loaded"));
		if (!fhu) {
			return;
		}
		struct Key
		{
			const char* key;
			int slot;
		};
		static constexpr Key kKeys[] = { { "sr.inflater.cum.vaginal", 0 }, { "sr.inflater.cum.anal", 1 }, { "sr.inflater.cum.oral", 2 } };
		for (const auto& k : kKeys) {
			const int slot = k.slot;
			RE::BSTSmartPointer<RE::BSScript::IStackCallbackFunctor> cb{ new Callback([id, slot](RE::BSScript::Variable a_r) {
				const float v = std::max(0.0f, VarFloat(a_r, 0.0f));
				std::lock_guard lk(g_lock);
				auto& F = g_fill[id];
				(slot == 0 ? F.vag : slot == 1 ? F.anal : F.oral) = v;
				++F.fhuReads;
			}) };
			auto* args = RE::MakeFunctionArguments(static_cast<RE::TESForm*>(a_victim), RE::BSFixedString(k.key), 0.0f);
			if (!vm->DispatchStaticCall("StorageUtil", "GetFloatValue", args, cb)) {
				logger::warn("[Inflation] StorageUtil.GetFloatValue({}) could not be called", k.key);
			}
		}
	}

	Fill Get(RE::FormID a_id)
	{
		RE::FormID id = a_id;
		Fill f;
		bool have = false;
		{
			std::lock_guard lk(g_lock);
			if (auto it = g_alias.find(a_id); it != g_alias.end()) {
				id = it->second;
			}
			if (auto it = g_fill.find(id); it != g_fill.end()) {
				f = it->second;
				have = true;
			}
		}
		// SGO4's factions are live: read them again from the source actor
		if (auto* src = RE::TESForm::LookupByID<RE::Actor>(id)) {
			if (!have) {
				auto& cfg = Settings::Get();
				f.poolV = cfg.fhuPool;
				f.poolO = cfg.fhuOralPool;
			}
			ReadSgo(src, f);
		}
		return f;
	}

	float StomachScale(const Fill& a_f)
	{
		if (!a_f.fhu || a_f.poolO <= 0.0f) {
			return 1.0f;
		}
		return Grow(a_f.oral / a_f.poolO, Settings::Get().stomachMaxScale);
	}

	float UterusScale(const Fill& a_f)
	{
		float frac = 0.0f;
		if (a_f.fhu && a_f.poolV > 0.0f) {
			frac += a_f.vag / a_f.poolV;
		}
		if (a_f.sgo) {
			frac += a_f.sgoBelly;
		}
		frac = std::min(frac, CapFrac());   // [v43m] no bigger than the capped belly (Inflation.bBellyCapUterus)
		return Grow(frac, Settings::Get().uterusMaxScale);
	}

	std::string Describe(const Fill& a_f)
	{
		std::string s;
		if (a_f.fhu) {
			s += std::format("FHU vaginal {:.2f}/{:.1f} anal {:.2f}/{:.1f} oral {:.2f}/{:.1f} ({} of 3 read)", a_f.vag, a_f.poolV, a_f.anal, a_f.poolV, a_f.oral,
				a_f.poolO, a_f.fhuReads);
		} else {
			s += "FHU -";
		}
		if (a_f.sgo) {
			s += std::format(", SGO4 belly {:.0f}%", a_f.sgoBelly * 100.0f);
		}
		return s;
	}

	// [+ 12/01 08:30] user 08:04: "maybe FHU's automatic expel lowers the fluid, so the stomach / uterus get smaller - check the logs and
	// data and verify it for sure". One line per call with every FHU value that can move the pools (StorageUtil keys written by
	// sr_inflateThread, the game-hour clock FHU's deflation timer runs on, its MCM minimum time and the two event globals that turn
	// deflation off / into absorption - sr_inflateQuest MonitoringInflation.OnUpdateGameTime reads exactly these).
	void LogFhuPools(RE::Actor* a_actor, const std::string& a_why)
	{
		auto* dh = RE::TESDataHandler::GetSingleton();
		auto* vm = VM();
		if (!a_actor || !vm || !dh || !dh->LookupModByName(kFhuPlugin) || !vm->TypeIsValid("StorageUtil")) {
			return;
		}
		struct Acc
		{
			std::mutex m;
			float v[7]{};
			int got = 0;
		};
		static constexpr const char* kK[7] = { "sr.inflater.cum.vaginal", "sr.inflater.cum.anal", "sr.inflater.cum.oral", "sr.inflater.time.vaginal",
			"sr.inflater.time.anal", "sr.inflater.time.oral", "sr.inflater.amount" };
		auto acc = std::make_shared<Acc>();
		const auto id = a_actor->GetFormID();
		const std::string name = a_actor->GetDisplayFullName();
		bool okMin = false, okMax = false;
		const float minH = QuestFloat(kFhuConfigQuest, kFhuPlugin, "sr_inflateConfig", "minInflationTime", -1.0f, okMin);
		const float maxI = QuestFloat(kFhuConfigQuest, kFhuPlugin, "sr_inflateConfig", "maxInflation", -1.0f, okMax);
		auto glob = [](const char* a_ed) -> std::string {
			auto* g = RE::TESForm::LookupByEditorID<RE::TESGlobal>(a_ed);
			return g ? std::format("{:g}", g->value) : std::string("?");
		};
		auto* gdp = RE::TESForm::LookupByEditorID<RE::TESGlobal>("GameDaysPassed");
		const float days = gdp ? gdp->value : -1.0f;
		const std::string globals = std::format("NoDeflation {} AbsorbSperm {} AbsorbSpermOral {}", glob("sr_OnEventNoDeflation"), glob("sr_OnEventAbsorbSperm"),
			glob("sr_OnEventAbsorbSpermOral"));
		const auto t0 = std::chrono::steady_clock::now();
		for (int i = 0; i < 7; ++i) {
			RE::BSTSmartPointer<RE::BSScript::IStackCallbackFunctor> cb{ new Callback([acc, i, id, name, a_why, minH, okMin, maxI, days, globals, t0](RE::BSScript::Variable a_r) {
				std::lock_guard lk(acc->m);
				acc->v[i] = VarFloat(a_r, 0.0f);
				if (++acc->got < 7) {
					return;
				}
				auto hrs = [&](float a_t) { return a_t > 0.0f && days > 0.0f ? std::format("{:.2f}h ago", (days - a_t) * 24.0f) : std::string("never"); };
				logger::info("[FHU pools] {} {:08X} '{}': vaginal {:.2f} anal {:.2f} oral {:.2f} (FHU belly amount {:.2f}, pool max {:.1f}) | last fill vag {} anal {} oral {} | "
							 "FHU deflates a pool only {} game h after its last fill, out of combat, alive | {} | read in {} ms",
					a_why, id, name, acc->v[0], acc->v[1], acc->v[2], acc->v[6], maxI, hrs(acc->v[3]), hrs(acc->v[4]), hrs(acc->v[5]),
					okMin ? std::format("{:g}", minH) : std::string("?"), globals,
					std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count());
			}) };
			auto* args = RE::MakeFunctionArguments(static_cast<RE::TESForm*>(a_actor), RE::BSFixedString(kK[i]), 0.0f);
			if (!vm->DispatchStaticCall("StorageUtil", "GetFloatValue", args, cb)) {
				logger::warn("[FHU pools] StorageUtil.GetFloatValue({}) could not be called", kK[i]);
				return;
			}
		}
	}

	std::string TestFill(RE::Actor* a_actor, int a_h, float a_level, float a_time)
	{
		auto* dh = RE::TESDataHandler::GetSingleton();
		auto* vm = VM();
		auto* file = dh ? dh->LookupModByName(kFhuPlugin) : nullptr;
		if (!a_actor || !vm || !file) {
			return "FILL HER UP (sr_FillHerUp.esp) not loaded";
		}
		auto* policy = vm->GetObjectHandlePolicy();
		if (!policy) {
			return "no Papyrus handle policy";
		}
		// the quest that carries sr_inflateQuest (found by its bound script, not by a guessed form id)
		RE::VMHandle handle = 0;
		RE::FormID qid = 0;
		for (auto* q : dh->GetFormArray<RE::TESQuest>()) {
			if (!q || q->GetFile(0) != file) {
				continue;
			}
			const auto h = policy->GetHandleForObject(RE::TESQuest::FORMTYPE, q);
			RE::BSTSmartPointer<RE::BSScript::Object> obj;
			if (h && vm->FindBoundObject(h, "sr_inflateQuest", obj) && obj) {
				handle = h;
				qid = q->GetFormID();
				break;
			}
		}
		if (!handle) {
			return "quest with script sr_inflateQuest not found";
		}
		const auto id = a_actor->GetFormID();
		const std::string name = a_actor->GetDisplayFullName();
		RE::BSTSmartPointer<RE::BSScript::IStackCallbackFunctor> cb{ new Callback([id, name, a_h, a_level](RE::BSScript::Variable) {
			logger::info("[Inflation test] FHU InflateTo('{}' {:08X}, h {}, level {:.2f}) returned", name, id, a_h, a_level);
		}) };
		auto* args = RE::MakeFunctionArguments(static_cast<RE::Actor*>(a_actor), static_cast<std::int32_t>(a_h), static_cast<float>(a_level),
			static_cast<float>(a_time), RE::BSFixedString(""));
		if (!vm->DispatchMethodCall(handle, "sr_inflateQuest", "InflateTo", args, cb)) {
			return "sr_inflateQuest.InflateTo could not be called";
		}
		const auto r = std::format("FHU InflateTo('{}', {}, level {:.2f}, {:.1f} s) queued on quest {:08X}", name, a_h == 1 ? "vaginal" : a_h == 2 ? "anal" : "oral",
			a_level, a_time, qid);
		logger::info("[Inflation test] {}", r);
		return r;
	}

	// [fix 12/01 05:25] two different SGO APIs (both measured, not guessed):
	//  - dse-soulgem-oven beta8 (source dse_sgo_QuestDatabase_Main.psc:661): Bool ActorGemAdd(Actor Who, Float Val = 0.0), up to
	//    ActorGemMax gems of value 0..6.
	//  - SGO4 IF 1.9.4 (Sgo4IF.esp overrides the .pex, disassembled 05:20): Bool ActorGemAdd(Actor Who, Float Val, Int IdOverride),
	//    ActorGemMax returns 1 (ONE pregnancy entry), Val > 1 is clamped to 0.99, the belly is min(1, inflation + gem percent)
	//    (dse_sgo_QuestBody_Main ActorUpdateGems). The 05:16 run sent the 2-argument call to the 3-argument IF function: all six
	//    calls failed at once (logged as "refused").
	// a_fill: 0 = clear, 0..1 = how full the womb is.
	std::string TestSgo(RE::Actor* a_actor, float a_fill)
	{
		auto* dh = RE::TESDataHandler::GetSingleton();
		auto* vm = VM();
		auto* file = dh ? dh->LookupModByName("dse-soulgem-oven.esp") : nullptr;
		if (!a_actor || !vm || !file) {
			return "Soul Gem Oven (dse-soulgem-oven.esp) not loaded";
		}
		const bool isIF = dh->LookupModByName("Sgo4IF.esp") != nullptr;
		auto* policy = vm->GetObjectHandlePolicy();
		if (!policy) {
			return "no Papyrus handle policy";
		}
		auto find = [&](const char* a_script) -> RE::VMHandle {
			for (auto* q : dh->GetFormArray<RE::TESQuest>()) {
				if (!q || q->GetFile(0) != file) {
					continue;
				}
				const auto h = policy->GetHandleForObject(RE::TESQuest::FORMTYPE, q);
				RE::BSTSmartPointer<RE::BSScript::Object> obj;
				if (h && vm->FindBoundObject(h, a_script, obj) && obj) {
					return h;
				}
			}
			return 0;
		};
		const auto hData = find("dse_sgo_QuestDatabase_Main");
		const auto hBody = find("dse_sgo_QuestBody_Main");
		if (!hData) {
			return "quest with script dse_sgo_QuestDatabase_Main not found";
		}
		const auto id = a_actor->GetFormID();
		const RE::ActorHandle who = a_actor->GetHandle();
		const float fill = std::clamp(a_fill, 0.0f, 1.0f);
		// step 3: body update (forced)
		auto update = [hBody, id, who]() {
			auto* v = VM();
			auto a = who.get();
			if (!v || !a || !hBody) {
				return;
			}
			RE::BSTSmartPointer<RE::BSScript::IStackCallbackFunctor> cb{ new Callback([id](RE::BSScript::Variable) {
				logger::info("[Inflation test] SGO Body.ActorUpdate({:08X}, force) returned", id);
			}) };
			v->DispatchMethodCall(hBody, "dse_sgo_QuestBody_Main", "ActorUpdate", RE::MakeFunctionArguments(static_cast<RE::Actor*>(a.get()), true), cb);
		};
		// [fix 05:40] measured in game 05:30: ActorGemAdd -> "added", yet the belly stayed 0 % (faction rank 0, no SGO4Gems morph at the
		// split 37 s later). IF's ActorUpdateGems multiplies the gem percent by ActorGemCountRelative = StorageUtil 'GemCount' /
		// 'GemCountMax', which only its insemination (ApplyGemOverrides) fills - a bare gem entry shows nothing. IF's other belly
		// source is its own inflation (belly = min(1, SGO4InflationAmount + gem percent)), so the test also sets that through
		// IF's ActorInflationSet(Who, value, Limit = false). IF grows the belly smoothly (.SmoothBellyScaling), so it takes a while.
		auto inflate = [hData, id, who, update](float a_val) {
			auto* v = VM();
			auto a = who.get();
			if (!v || !a) {
				return;
			}
			RE::BSTSmartPointer<RE::BSScript::IStackCallbackFunctor> cb{ new Callback([id, a_val, update](RE::BSScript::Variable) {
				logger::info("[Inflation test] SGO4 IF ActorInflationSet({:08X}, {:.2f}, no limit) returned", id, a_val);
				update();
			}) };
			if (!v->DispatchMethodCall(hData, "dse_sgo_QuestDatabase_Main", "ActorInflationSet",
					RE::MakeFunctionArguments(static_cast<RE::Actor*>(a.get()), static_cast<float>(a_val), false), cb)) {
				update();
			}
		};
		// step 2: the gems (after the clear has run - the calls are chained through their callbacks)
		auto add = [hData, id, who, fill, isIF, update, inflate]() {
			auto* v = VM();
			auto a = who.get();
			if (!v || !a) {
				return;
			}
			if (fill <= 0.0f) {
				if (isIF) {
					inflate(0.0f);
				} else {
					update();
				}
				return;
			}
			if (isIF) {
				const float val = std::min(fill, 0.99f);
				RE::BSTSmartPointer<RE::BSScript::IStackCallbackFunctor> cb{ new Callback([id, val, fill, inflate](RE::BSScript::Variable a_r) {
					logger::info("[Inflation test] SGO4 IF ActorGemAdd({:08X}, {:.2f}, 0) -> {}", id, val, a_r.IsBool() ? (a_r.GetBool() ? "added" : "refused (already one)") : "no result (call failed)");
					inflate(fill);
				}) };
				v->DispatchMethodCall(hData, "dse_sgo_QuestDatabase_Main", "ActorGemAdd",
					RE::MakeFunctionArguments(static_cast<RE::Actor*>(a.get()), static_cast<float>(val), static_cast<std::int32_t>(0)), cb);
			} else {
				const int gems = std::max(1, static_cast<int>(std::lround(fill * 6.0f)));
				for (int i = 0; i < gems; ++i) {
					const bool last = i + 1 == gems;
					RE::BSTSmartPointer<RE::BSScript::IStackCallbackFunctor> cb{ new Callback([id, i, last, update](RE::BSScript::Variable a_r) {
						logger::info("[Inflation test] SGO ActorGemAdd({:08X}, 6.0) #{} -> {}", id, i + 1, a_r.IsBool() ? (a_r.GetBool() ? "added" : "refused (gem max)") : "no result (call failed)");
						if (last) {
							update();
						}
					}) };
					v->DispatchMethodCall(hData, "dse_sgo_QuestDatabase_Main", "ActorGemAdd",
						RE::MakeFunctionArguments(static_cast<RE::Actor*>(a.get()), 6.0f), cb);
				}
			}
		};
		// step 1: clear what the actor had, so "full" / "half" always end at the same state
		RE::BSTSmartPointer<RE::BSScript::IStackCallbackFunctor> cb{ new Callback([id, add](RE::BSScript::Variable) {
			logger::info("[Inflation test] SGO ActorGemClear({:08X}) returned", id);
			add();
		}) };
		const bool sent = vm->DispatchMethodCall(hData, "dse_sgo_QuestDatabase_Main", "ActorGemClear", RE::MakeFunctionArguments(static_cast<RE::Actor*>(a_actor)), cb);
		const auto r = std::format("SGO{} womb {:.0f}% on '{}' ({}{})", isIF ? "4 IF" : " beta8", fill * 100.0f, a_actor->GetDisplayFullName(),
			sent ? "clear -> add -> body update queued" : "ActorGemClear could not be called", hBody ? "" : ", body quest not found");
		logger::info("[Inflation test] {}", r);
		return r;
	}

	std::string PlayOpeningTest(RE::ActorHandle a_actor, int a_channel, float a_amount, int a_splitId)
	{
		auto* vm = VM();
		auto a = a_actor.get();
		if (!vm || !a || !vm->TypeIsValid("OStrands_Fluid")) {
			return "OStrands_Fluid not loaded / no actor";
		}
		RE::BSTSmartPointer<RE::BSScript::IStackCallbackFunctor> cb{ new Callback([a_splitId, a_channel, a_amount](RE::BSScript::Variable a_r) {
			logger::info("[Colon #{}] OStrands_Fluid.PlaySemenAtOpening(channel {}, {:.1f}) {}", a_splitId, a_channel, a_amount, a_r.IsBool() && a_r.GetBool() ? "queued" : "REFUSED");
		}) };
		auto* args = RE::MakeFunctionArguments(static_cast<RE::Actor*>(a.get()), static_cast<std::int32_t>(a_channel), static_cast<float>(a_amount));
		if (!vm->DispatchStaticCall("OStrands_Fluid", "PlaySemenAtOpening", args, cb)) {
			return "PlaySemenAtOpening could not be called";
		}
		return std::format("PlaySemenAtOpening({:08X}, channel {}, {:.1f}) dispatched", a->GetFormID(), a_channel, a_amount);
	}

	// [12/02 v32] see Inflation.h
	namespace
	{
		using V31bFn = int (*)(RE::Actor*, int, const char*, float, float);
		V31bFn V31bApi()
		{
			static V31bFn fn = nullptr;
			if (!fn) {
				if (HMODULE m = ::GetModuleHandleW(L"OStrands_Fluid_Improved.dll")) {
					fn = reinterpret_cast<V31bFn>(::GetProcAddress(m, "FSCup_PlayV31b"));
				}
			}
			return fn;
		}
		std::unordered_map<RE::FormID, std::chrono::steady_clock::time_point> g_v31bUntil;
		// [12/03 v33m] fixed fluid budget - see Settings.h (fluidBudgetPerActor)
		struct FluidPlanState
		{
			int sites{ 0 };                                                   // fluid sites of this actor, fixed at its first run
			std::array<std::chrono::steady_clock::time_point, 4> ran{};       // per v31b site: when its run started (or was skipped)
			std::array<int, 4> gave{ -1, -1, -1, -1 };                        // particles asked for (-1 = not yet, 0 = skipped: global cap)
			std::chrono::steady_clock::time_point made{};
		};
		std::unordered_map<RE::FormID, FluidPlanState> g_fluidPlan;
		std::vector<std::pair<std::chrono::steady_clock::time_point, int>> g_fluidLive;   // (alive until, particles) of every run, all actors
		// FluidSuite Cup FluidManager::StartV31b: amount 6.6 = the whole v31b run, log "[cup] v31b run (v32) ...: 5 x about 240 particles"
		constexpr float kV31bFullParticles = 1200.0f;
	}
	bool FluidRunDone(RE::FormID a_actor, int a_site)
	{
		const auto& cfg = Settings::Get();
		if (a_site < 0 || a_site > 3) return false;
		if (cfg.fluidParticles && (cfg.fluidBudgetPerActor <= 0 || !cfg.fluidOneShot)) return false;
		const auto it = g_fluidPlan.find(a_actor);
		return it != g_fluidPlan.end() && it->second.gave[a_site] >= 0;
	}
	bool FluidRunAt(RE::FormID a_actor, int a_site, float& a_secondsAgo, int& a_particles)
	{
		if (a_site < 0 || a_site > 3) return false;
		const auto it = g_fluidPlan.find(a_actor);
		if (it == g_fluidPlan.end() || it->second.gave[a_site] < 0) return false;
		a_secondsAgo = std::chrono::duration<float>(std::chrono::steady_clock::now() - it->second.ran[a_site]).count();
		a_particles = it->second.gave[a_site];
		return true;
	}
	void ForgetFluidRun(RE::FormID a_actor)
	{
		const bool had = g_fluidPlan.erase(a_actor) > 0;
		g_v31bUntil.erase(a_actor);
		if (had) logger::info("[V31b] {:08X}: fluid run state of an earlier reference with this FormID forgotten (new copy)", a_actor);
	}
	bool HasV31b() { return V31bApi() != nullptr; }
	float V31bBusy(RE::FormID a_actor)
	{
		const auto it = g_v31bUntil.find(a_actor);
		if (it == g_v31bUntil.end()) return 0.0f;
		return std::max(0.0f, std::chrono::duration<float>(it->second - std::chrono::steady_clock::now()).count());
	}
	bool PlayV31b(RE::ActorHandle a_actor, int a_site, const std::string& a_node, float a_amount, float a_spillHalfWidth, const std::string& a_why)
	{
		const auto& cfg = Settings::Get();
		auto fn = cfg.fluidParticles ? V31bApi() : nullptr;   // [v43h] FluidSuite not used at all when the particles are off
		auto a = a_actor.get();
		if ((!fn && cfg.fluidParticles) || !a) {
			logger::info("[V31b] {}: {} - not played", a_why, a ? "FluidSuite Cup v32 (FSCup_PlayV31b) not loaded" : "no actor");
			return false;
		}
		// [12/03 v33m] fixed budget: this actor's share for this site, once (see Settings.h)
		const auto  id = a->GetFormID();
		const auto  nowT = std::chrono::steady_clock::now();
		const bool  siteOk = a_site >= 0 && a_site <= 3;
		if (g_fluidPlan.size() > 64) {
			std::erase_if(g_fluidPlan, [&](const auto& a_kv) { return nowT - a_kv.second.made > std::chrono::minutes(10); });
		}
		auto& st = g_fluidPlan[id];
		if (st.made == std::chrono::steady_clock::time_point{}) st.made = nowT;
		int particles = static_cast<int>(std::lround(std::clamp(a_amount / 6.6f, 0.05f, 1.0f) * kV31bFullParticles));
		std::string plan;
		std::erase_if(g_fluidLive, [&](const auto& a_e) { return a_e.first <= nowT; });
		int live = 0;
		for (const auto& e : g_fluidLive) live += e.second;
		if (!cfg.fluidParticles && siteOk) {
			// [12/03 v33n] no fluid physics: the site only marks its run - Splitter::TickFluidFloor paints the floor
			if (st.gave[a_site] < 0) {
				st.ran[a_site] = nowT;
				st.gave[a_site] = 0;
				logger::info("[V31b] {}: no particles (Inflation.bFluidParticles 0){}", a_why, cfg.fluidFloorDecal ? " - white floor texture only" : " - and no floor texture");
			}
			return true;
		}
		if (cfg.fluidBudgetPerActor > 0 && siteOk) {
			if (cfg.fluidOneShot && st.gave[a_site] >= 0) {
				return true;   // this site has had its share (callers ask FluidRunDone first): nothing more is poured
			}
			if (st.sites == 0) {
				const auto f = Get(id);
				if (!f.fhu || f.fhuReads < 3) {
					st.sites = 2;   // the fill is not known (yet): uterus + colon assumed
				} else {
					const bool ut = a_site != 1 || f.vag > 0.01f || (f.sgo && f.sgoBelly > 0.01f);
					const bool co = a_site == 1 || (cfg.colonFluid && f.anal >= cfg.colonFluidMin);
					st.sites = std::max(1, (ut ? 1 : 0) + (co ? 1 : 0));
				}
			}
			particles = std::max(60, cfg.fluidBudgetPerActor / st.sites);
			plan = std::format(" | fixed budget {} / {} site(s) = {} particles, once", cfg.fluidBudgetPerActor, st.sites, particles);
			if (cfg.fluidGlobalCap > 0 && live + particles > cfg.fluidGlobalCap) {
				const int room = cfg.fluidGlobalCap - live;
				if (room < 60) {
					st.ran[a_site] = nowT;
					st.gave[a_site] = 0;
					logger::info("[V31b] {}: SKIPPED{} - {} particles alive over all split actors, cap {} (Inflation.iFluidGlobalCap){}", a_why, plan, live,
						cfg.fluidGlobalCap, cfg.fluidFloorDecal ? " - floor decal only" : "");
					return true;
				}
				plan += std::format(", cut to {} ({} alive over all split actors, cap {})", room, live, cfg.fluidGlobalCap);
				particles = room;
			}
			a_amount = 6.6f * static_cast<float>(particles) / kV31bFullParticles;
		}
		const int ok = fn(a.get(), a_site, a_node.c_str(), a_amount, a_spillHalfWidth);
		if (ok) {
			g_v31bUntil[id] = nowT + std::chrono::milliseconds(static_cast<int>(std::max(0.0f, cfg.v31bRunSeconds) * 1000.0f));
			if (siteOk && st.gave[a_site] < 0) {
				st.ran[a_site] = nowT;
				st.gave[a_site] = particles;
			}
			g_fluidLive.emplace_back(nowT + std::chrono::milliseconds(static_cast<int>(std::clamp(cfg.fluidParticleLife, 1.0f, 600.0f) * 1000.0f)), particles);
		}
		logger::info("[V31b] {}: FSCup_PlayV31b({:08X}, site {}, '{}', amount {:.2f}, spillway half width {:.2f}) {}{} | {} particles alive over all split actors before it",
			a_why, id, a_site, a_node, a_amount, a_spillHalfWidth, ok ? "queued" : "REFUSED", plan, live);
		return ok != 0;
	}

	void PlayAtNode(RE::ActorHandle a_actor, const std::string& a_node, float a_amount, const std::string& a_why, bool a_log)
	{
		if (!Settings::Get().fluidParticles) {   // [v43h] user 23:53: FluidSuite is not used (frame rate) - 3D CumFX streams instead
			if (a_log) logger::info("[UFluid] {}: FluidSuite off (Inflation.bFluidParticles 0) - not handed over", a_why);
			return;
		}
		auto* vm = VM();
		auto a = a_actor.get();
		if (!vm || !a || !vm->TypeIsValid("OStrands_Fluid")) {
			logger::info("[UFluid] {}: OStrands_Fluid (FluidSuite) not loaded / no actor - nothing drawn", a_why);
			return;
		}
		RE::BSTSmartPointer<RE::BSScript::IStackCallbackFunctor> cb{ new Callback([a_why, a_amount, a_log](RE::BSScript::Variable a_r) {
			const bool ok = a_r.IsBool() && a_r.GetBool();
			if (!a_log && ok) return;   // [12/01 12:30] a stream of small hand-overs: only refusals and the sampled ones are logged
			logger::info("[UFluid] {} -> OStrands_Fluid.PlaySemenAtNode({:.2f}) {}", a_why, a_amount, ok ? "queued" : "REFUSED");
		}) };
		auto* args = RE::MakeFunctionArguments(static_cast<RE::Actor*>(a.get()), RE::BSFixedString(a_node), static_cast<float>(a_amount));
		if (!vm->DispatchStaticCall("OStrands_Fluid", "PlaySemenAtNode", args, cb)) {
			logger::warn("[UFluid] {}: OStrands_Fluid.PlaySemenAtNode could not be called", a_why);
		}
	}

	void PlayColonPulse(RE::ActorHandle a_copy, const std::string& a_node, float a_excess, float a_share, int a_splitId, int a_pulse)
	{
		if (!Settings::Get().fluidParticles) {   // [v43h] FluidSuite not used - the anus' 3D CumFX gulps show the colon
			logger::info("[Colon #{}] pulse {}: FluidSuite off (Inflation.bFluidParticles 0) - 3D CumFX shows it", a_splitId, a_pulse);
			return;
		}
		auto* vm = VM();
		if (!vm || !vm->TypeIsValid("OStrands_Fluid")) {
			logger::info("[Colon #{}] OStrands_Fluid (FluidSuite) script not loaded - no colon fluid", a_splitId);
			return;
		}
		// GFO_Controller.VisualUnits (01-FluidSuite Source\Scripts\GFO_Controller.psc), unchanged
		const float e = a_excess;
		const float units = !(e > 0.0f) ? 0.0f : e <= 0.5f ? e * 100.0f : e < 5.0f ? 50.0f + (e - 0.5f) * (50.0f / 4.5f) : 100.0f;
		auto play = [a_copy, a_node, units, a_share, a_splitId, a_pulse, e](float a_mult, bool a_dial) {
			auto c = a_copy.get();
			auto* v = VM();
			if (!c || !v) {
				return;
			}
			// node API caps at 100 (NodeEmission::kMaxAmount), the GFO opening API at 200 (GFOEmission::kMaxAmount, = GFO's own 100 x dial 2)
			const bool opening = a_node.empty();
			float amount = std::clamp(units * a_share * a_mult * Settings::Get().colonFluidScale, 0.0f, opening ? 200.0f : 100.0f);
			// [12/01 12:30] all pulses together at most iColonFluidMaxParticles (the shares add up to 1): the 11:49 bursts of 1444 + 963
			// particles plus the FHU test's 1500 took the game to 17 fps (OSF [perf] 56.8 ms a frame at 2961 particles)
			const float uncapped = amount;
			if (Settings::Get().colonFluidMaxParticles > 0) {
				amount = std::min(amount, Settings::Get().colonFluidMaxParticles / std::max(1.0f, Settings::Get().colonParticlesPerAmount) * a_share);
			}
			if (amount < uncapped) {
				logger::info("[Colon #{}] pulse {}: amount {:.1f} capped to {:.2f} (~{:.0f} particles, iColonFluidMaxParticles {})", a_splitId, a_pulse, uncapped, amount,
					amount * Settings::Get().colonParticlesPerAmount, Settings::Get().colonFluidMaxParticles);
			}
			if (!(amount > 0.0f)) {
				logger::info("[Colon #{}] pulse {}: amount 0 (GFO dial {:.2f}) - skipped", a_splitId, a_pulse, a_mult);
				return;
			}
			RE::BSTSmartPointer<RE::BSScript::IStackCallbackFunctor> cb{ new Callback([a_splitId, a_pulse, amount, units, a_mult, a_share, e, a_dial, opening](RE::BSScript::Variable a_r) {
				const bool ok = a_r.IsBool() && a_r.GetBool();
				logger::info("[Colon #{}] pulse {}: anal fill {:.2f} -> GFO units {:.1f} x dial {:.2f}{} x share {:.2f} = {:.1f} -> OStrands_Fluid.{} {}", a_splitId,
					a_pulse, e, units, a_mult, a_dial ? "" : " (GFO dial not found)", a_share, amount,
					opening ? "PlaySemenAtOpening(anal)" : "PlaySemenAtNode", ok ? "queued" : "REFUSED");
			}) };
			if (opening) {
				// GFO's own emission (strand plan, random speed / cone / duration ranges, budget) - the anal rim it reads is ours, at the cut
				auto* args = RE::MakeFunctionArguments(static_cast<RE::Actor*>(c.get()), static_cast<std::int32_t>(1), static_cast<float>(amount));
				if (!v->DispatchStaticCall("OStrands_Fluid", "PlaySemenAtOpening", args, cb)) {
					logger::warn("[Colon #{}] OStrands_Fluid.PlaySemenAtOpening could not be called", a_splitId);
				}
				return;
			}
			auto* args = RE::MakeFunctionArguments(static_cast<RE::Actor*>(c.get()), RE::BSFixedString(a_node), static_cast<float>(amount));
			if (!v->DispatchStaticCall("OStrands_Fluid", "PlaySemenAtNode", args, cb)) {
				logger::warn("[Colon #{}] OStrands_Fluid.PlaySemenAtNode could not be called", a_splitId);
			}
		};
		if (vm->TypeIsValid("GFO_VisualSettings")) {
			RE::BSTSmartPointer<RE::BSScript::IStackCallbackFunctor> cb{ new Callback([play](RE::BSScript::Variable a_r) {
				float m = VarFloat(a_r, 1.0f);
				const bool valid = m >= 0.0f && m <= 2.0f;   // GFO: -100..+100 dial -> 0..2, 0 = channel off
				SKSE::GetTaskInterface()->AddTask([play, m, valid]() { play(valid ? m : 1.0f, valid); });
			}) };
			auto* args = RE::MakeFunctionArguments(static_cast<std::int32_t>(1));   // 1 = anal channel
			if (vm->DispatchStaticCall("GFO_VisualSettings", "GetIntensityMultiplier", args, cb)) {
				return;
			}
		}
		play(1.0f, false);
	}
}
