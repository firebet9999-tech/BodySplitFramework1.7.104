#include "DBFLink.h"

#include "Settings.h"

#include <Windows.h>

#include <atomic>

// [v49h28] see DBFLink.h
namespace BSF::DBFLink
{
	namespace
	{
		// The same layout as DBF 1.1.1 src/API/Mod-API.h (DBF_API::Interface_V1). Only SpawnBloodpool is called; the
		// GetVersion slot is kept for the vtable order and never called (REL::Version is not handed across).
		class Interface_V1
		{
		public:
			virtual ~Interface_V1() = default;

			struct Parameters
			{
				std::string profileID = "";
				RE::TESObjectREFR* originRef = nullptr;

				std::variant<RE::NiAVObject*, RE::BSFixedString> originNodePos = nullptr;
				std::variant<RE::NiAVObject*, RE::BSFixedString> originNodeRot = nullptr;
				RE::NiPoint3 nodeSpreadDirection = { 0.0f, 0.0f, 1.0f };
				bool waitForStableOrigin = true;

				struct Override
				{
					std::optional<RE::NiPoint3> position = std::nullopt;
					std::optional<float> rotation = std::nullopt;
					std::optional<float> scale = std::nullopt;
					std::optional<float> spread = std::nullopt;
					std::optional<float> durationMult = std::nullopt;
				} override;

				std::function<void(bool, RE::TESObjectREFR*)> callback = nullptr;
			};

			virtual void GetVersion_unused() noexcept = 0;
			virtual bool SpawnBloodpool(const Parameters parameters) noexcept = 0;
		};

		// RequestPluginAPI(InterfaceVersion (uint8), const char*, REL::Version): REL::Version is 4 x uint16 (major lowest),
		// 8 bytes - passed in a register; DBF only logs it.
		using RequestFn = void* (*)(std::uint8_t, const char*, std::uint64_t);

		Interface_V1* g_api = nullptr;
		bool g_looked = false;
		std::string g_why = "not looked up yet";
		std::atomic<int> g_sent{ 0 }, g_accepted{ 0 }, g_done{ 0 }, g_failed{ 0 };
		Clock::time_point g_last{};
	}

	void OnPostLoad()
	{
		g_looked = true;
		const auto handle = ::GetModuleHandleW(L"DynamicBloodpoolFramework.dll");
		if (!handle) {
			g_why = "DynamicBloodpoolFramework.dll not loaded";
			logger::info("[DBF] {} - the EBT impact pools are used", g_why);
			return;
		}
		const auto request = reinterpret_cast<RequestFn>(::GetProcAddress(handle, "RequestPluginAPI"));
		if (!request) {
			g_why = "RequestPluginAPI not exported";
			logger::info("[DBF] {} - the EBT impact pools are used", g_why);
			return;
		}
		const std::uint64_t ver = 49ull | (28ull << 16);   // shown in DynamicBloodpoolFramework.log only
		g_api = static_cast<Interface_V1*>(request(0 /* V1 */, "BodySplitFramework", ver));
		g_why = g_api ? "API V1 ready" : "RequestPluginAPI returned nothing";
		logger::info("[DBF] Dynamic Bloodpool Framework: {}", g_why);
	}

	bool Available()
	{
		return g_api != nullptr;
	}

	namespace
	{
		// [v49h50] user 12/20 11:57: "저렇게 시작하는 부분이 칼로 자른듯이 반듯한 직전으로 시작하고 절단면에 떨어져 있는 곳에 시작해서 어색해".
		// DBF grows a pool by moving the rig's bones (rings round the pivot) out, each ray-cast onto the ground (DBF Core/Utils.hpp
		// PerformZRaycast, layer PathPick); a bone whose ray misses or whose step / slope to its parent is too much (fMaxStepHeight 5,
		// fMaxSlopeUp 8 deg) is LOCKED with all its children - that side stops growing while the rest goes on, and the texture
		// (in the mesh's own UVs) is squeezed into a straight seam there. Measured here once the pool has stopped: how far the mesh
		// reaches in each direction (12 sectors, 0 = outward from the cut) and, where it stopped short, what a PathPick ray finds
		// just beyond (the object / layer DBF's own ray would have met).
		std::string PickInfo(RE::TESObjectCELL* a_cell, const RE::NiPoint3& a_at)
		{
			auto* world = a_cell ? a_cell->GetbhkWorld() : nullptr;
			if (!world) return "no world";
			const float sc = RE::bhkWorld::GetWorldScale();
			RE::bhkPickData pick;
			pick.rayInput.from = RE::hkVector4(a_at.x * sc, a_at.y * sc, (a_at.z + 12.0f) * sc, 0.0f);
			pick.rayInput.to = RE::hkVector4(a_at.x * sc, a_at.y * sc, (a_at.z - 40.0f) * sc, 0.0f);
			pick.rayInput.filterInfo = static_cast<std::uint32_t>(RE::COL_LAYER::kPathingPick);
			world->PickObject(pick);
			if (!pick.rayOutput.HasHit()) return "no hit";
			auto* col = pick.rayOutput.rootCollidable;
			auto* ref = col ? RE::TESHavokUtilities::FindCollidableRef(*col) : nullptr;
			const float z = a_at.z + 12.0f - 52.0f * pick.rayOutput.hitFraction;
			return std::format("L{} {}dz {:+.1f}", col ? static_cast<int>(col->GetCollisionLayer()) : -1,
				ref ? std::format("{:08X} '{}' ", ref->GetFormID(), ref->GetName()) : std::string(), z - a_at.z);
		}

		void ProbePool(int a_id, int a_idx, RE::TESObjectREFR* a_ref, RE::NiPoint3 a_spot, RE::NiPoint3 a_dir)
		{
			auto* r3 = a_ref ? a_ref->Get3D() : nullptr;
			if (!r3) {
				logger::info("[DBF #{}] pool {} probe: no 3D", a_id, a_idx);
				return;
			}
			const RE::NiPoint3 side{ -a_dir.y, a_dir.x, 0.0f };
			for (const char* layer : { "Root", "RootExt" }) {
				auto* obj = r3->GetObjectByName(layer);
				auto* root = obj ? obj->AsNode() : nullptr;
				if (!root) continue;
				const auto rw = root->world.translate;
				float maxR[12]{}, minZ[12], maxZ[12];
				int cnt[12]{};
				for (int k = 0; k < 12; ++k) minZ[k] = 1e9f, maxZ[k] = -1e9f;
				int nodes = 0;
				for (auto& ch : root->GetChildren()) {
					auto* nd = ch ? ch->AsNode() : nullptr;
					if (!nd) continue;
					++nodes;
					const RE::NiPoint3 d = nd->world.translate - rw;
					const float x = d.x * a_dir.x + d.y * a_dir.y, y = d.x * side.x + d.y * side.y;
					const float r = std::sqrt(x * x + y * y);
					if (r < 0.5f) continue;
					float a = std::atan2(y, x) * 57.29578f;
					if (a < 0.0f) a += 360.0f;
					const int k = std::clamp(static_cast<int>((a + 15.0f) / 30.0f) % 12, 0, 11);
					maxR[k] = std::max(maxR[k], r);
					minZ[k] = std::min(minZ[k], d.z);
					maxZ[k] = std::max(maxZ[k], d.z);
					++cnt[k];
				}
				float best = 0.0f;
				for (float v : maxR) best = std::max(best, v);
				std::string line;
				for (int k = 0; k < 12; ++k) {
					line += std::format(" {}deg r{:.1f}(n{} z{:+.1f}..{:+.1f})", k * 30, maxR[k], cnt[k], cnt[k] ? minZ[k] : 0.0f, cnt[k] ? maxZ[k] : 0.0f);
					if (cnt[k] && maxR[k] < 0.6f * best) {   // stopped short: what lies just beyond
						const float a = k * 30.0f / 57.29578f;
						const RE::NiPoint3 dirK = a_dir * std::cos(a) + side * std::sin(a);
						const RE::NiPoint3 at = rw + dirK * (maxR[k] + 3.0f);
						line += std::format(" [SHORT: beyond {}]", PickInfo(a_ref->GetParentCell(), at));
					}
				}
				const RE::NiPoint3 off = rw - a_spot;
				logger::info("[DBF #{}] pool {} {} ({} bones): centre {:.1f} out / {:.1f} side / {:+.1f} z from the spot | reach by direction (0 = away from the cut):{}",
					a_id, a_idx, layer, nodes, off.x * a_dir.x + off.y * a_dir.y, off.x * side.x + off.y * side.y, off.z, line);
			}
			// what DBF's ray meets between the cut and the spot
			std::string toCut;
			for (float b : { 2.0f, 6.0f, 10.0f, 14.0f }) toCut += std::format(" {}u back: {} |", b, PickInfo(a_ref->GetParentCell(), a_spot - a_dir * b));
			logger::info("[DBF #{}] pool {} toward the cut:{}", a_id, a_idx, toCut);
		}
	}

	int Spawn(const char* a_tag, int a_id, const std::vector<RE::NiPoint3>& a_spots, const RE::NiPoint3& a_outward, float a_durationMult)
	{
		auto& cfg = Settings::Get();
		if (!cfg.dbfPool || !g_api || a_spots.empty()) {
			return 0;
		}
		if (cfg.dbfProfile.empty() || cfg.dbfProfile.size() > 15) {
			logger::info("[{} #{}] DBF profile '{}' refused: empty or longer than 15 characters (see Blood.sDbfProfile) - EBT pools", a_tag, a_id, cfg.dbfProfile);
			return 0;
		}
		if (cfg.dbfMaxDistance > 0.0f) {
			auto* player = RE::PlayerCharacter::GetSingleton();
			if (player && player->GetPosition().GetDistance(a_spots.front()) > cfg.dbfMaxDistance) {
				logger::info("[{} #{}] DBF pool skipped: {:.0f}u from the player (Blood.fDbfMaxDistance {:.0f})", a_tag, a_id,
					player->GetPosition().GetDistance(a_spots.front()), cfg.dbfMaxDistance);
				return -1;   // no pool at all that far away (the EBT pools are not played either)
			}
		}
		RE::NiPoint3 dir{ a_outward.x, a_outward.y, 0.0f };
		const float l = std::sqrt(dir.x * dir.x + dir.y * dir.y);
		dir = l > 1e-3f ? dir * (1.0f / l) : RE::NiPoint3{ 1.0f, 0.0f, 0.0f };

		const int want = std::clamp(cfg.dbfPoolsPerCut, 1, 3);
		int accepted = 0;
		std::string line;
		for (int i = 0; i < want && i < static_cast<int>(a_spots.size()); ++i) {
			Interface_V1::Parameters p;
			p.profileID = cfg.dbfProfile;   // <= 15 chars: small buffer, no heap block crosses the C runtimes
			p.originRef = nullptr;
			p.nodeSpreadDirection = dir;
			p.waitForStableOrigin = false;
			p.override.position = a_spots[static_cast<std::size_t>(i)];
			// [v49h50] user 11:57 "절단면에 떨어져 있는 곳에 시작": the first spot was Blood.fLowerPoolOutward (10u) out from the floor under the
			// cut ([Pool #3] 11:43: spot 9.6u out). DBF puts the pivot (the pool's start) on the spot itself, so the pool began 10u away.
			// Blood.fDbfStartOffset: the main pool starts this far out instead (-1 = the old spot)
			if (i == 0 && cfg.dbfStartOffset >= 0.0f) {
				const float back = std::max(0.0f, cfg.lowerPoolOutward - cfg.dbfStartOffset);
				auto q = p.override.position.value();
				q.x -= dir.x * back;
				q.y -= dir.y * back;
				p.override.position = q;
			}
			const float scale = std::max(0.05f, cfg.dbfScale) * (i == 0 ? 1.0f : std::clamp(cfg.dbfExtraScale, 0.05f, 2.0f));
			p.override.scale = scale;
			if (a_durationMult > 0.0f) {
				p.override.durationMult = std::clamp(a_durationMult, 0.005f, 10.0f);   // [v49h38]
			} else if (cfg.dbfDurationMult > 0.0f) {
				p.override.durationMult = cfg.dbfDurationMult;
			}
			if (cfg.dbfSpread >= 0.0f) {
				p.override.spread = cfg.dbfSpread;
			}
			const int id = a_id;
			const int idx = i;
			const RE::NiPoint3 spot = p.override.position.value();
			p.callback = [id, idx, spot, dir](bool a_ok, RE::TESObjectREFR* a_ref) {
				// DBF calls this from an SKSE task (main thread) once the pool stopped growing (or failed)
				(a_ok ? g_done : g_failed).fetch_add(1);
				logger::info("[DBF #{}] pool {} {}{}", id, idx, a_ok ? "finished" : "FAILED (no floor / no cell / quota)",
					a_ref ? std::format(" (ref {:08X})", a_ref->GetFormID()) : std::string());
				if (a_ok && a_ref && Settings::Get().dbfProbe) ProbePool(id, idx, a_ref, spot, dir);   // [v49h50]
			};
			g_sent.fetch_add(1);
			const bool ok = g_api->SpawnBloodpool(p);
			if (ok) {
				++accepted;
				g_accepted.fetch_add(1);
			}
			const auto s = p.override.position.value_or(a_spots[static_cast<std::size_t>(i)]);
			line += std::format(" [{}] ({:.0f},{:.0f},{:.0f}) x{:.2f} {}", i, s.x, s.y, s.z, scale, ok ? "accepted" : "refused");
		}
		g_last = Clock::now();
		logger::info("[{} #{}] DBF profile '{}', outward ({:.2f},{:.2f}){}:{}{}", a_tag, a_id, cfg.dbfProfile, dir.x, dir.y,
			a_durationMult > 0.0f ? std::format(", growth time x{:.3f} (laid again after a load)", a_durationMult) : std::string(), line,
			accepted ? "" : " - profile unknown to DBF (its JSON / textures missing?) -> EBT pools");
		return accepted;
	}

	std::string Status()
	{
		if (!g_looked) {
			return "DBF: not looked up yet";
		}
		return std::format("DBF: {} | pools sent {}, accepted {}, finished {}, failed {}", g_why, g_sent.load(), g_accepted.load(), g_done.load(),
			g_failed.load());
	}
}
