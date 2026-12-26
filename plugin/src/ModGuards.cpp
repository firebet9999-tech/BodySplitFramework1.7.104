#include "ModGuards.h"

#include "Events.h"
#include "Settings.h"
#include "Splitter.h"
#include "SceneUtil.h"
#include <Windows.h>

#include <functional>
#include <map>
#include <mutex>
#include <unordered_map>

namespace BSF::ModGuards
{
	namespace
	{
		// a call site: module-relative address of an E8 call and the module-relative address it must call (PDB-verified build)
		struct Site
		{
			std::uintptr_t rva;
			std::uintptr_t target;
		};

		// DismemberingFramework.dll 1.2.3 (PE timestamp 0x68B39C35): the 3 callers of MainEvent::ProcessDismemberment (via its
		// incremental-link thunk at +0x1C35): MainEvent::ProcessHit (also the deferred / death-event path), API Dismember, Papyrus
		constexpr std::uint32_t kDfStamp = 0x68B39C35;
		constexpr Site kDfSites[] = { { 0x5680B, 0x1C35 }, { 0x418FD, 0x1C35 }, { 0xBF2AB, 0x1C35 } };
		// NextGenDecapitations.dll 1.4.3 (PE timestamp 0x6916E2FA): the 2 callers of MainEvent::OnDecapitate_Step01 (thunk +0x6CE9) -
		// the ProceedDecapitation task (API / Papyrus) and OnDecapitateTemplate (the game's DecapitateHandler)
		constexpr std::uint32_t kNgdStamp = 0x6916E2FA;
		constexpr Site kNgdSites[] = { { 0x512AD, 0x6CE9 }, { 0x6FF92, 0x6CE9 } };
		constexpr std::uintptr_t kNgdParamsDtor = 0x3D9D0;   // NGDecapitationsAPI::DecapitateParams::~DecapitateParams (Step01 owns its by-value copy)

		std::uint32_t PeStamp(HMODULE a_mod)
		{
			auto* b = reinterpret_cast<const std::uint8_t*>(a_mod);
			const auto pe = *reinterpret_cast<const std::uint32_t*>(b + 0x3C);
			return *reinterpret_cast<const std::uint32_t*>(b + pe + 8);
		}

		// [v40b] 15:45 crash: SKSE::Trampoline::create(size, module) searches upward from (address - 2 GB) and takes the FIRST
		//  free block - with a DLL base as the address that block sits ~2 GB BELOW the DLL, so a call site inside the DLL is
		//  2 GB + its offset away and write_call<5> fails ("displacement is out of range" -> report_and_fail -> game closed).
		//  (CommonLib's own default passes the END of the game's .text, where every site lies below the address.)
		//  Here: our own search, only within +-1 GB of the DLL base, nearest block first; nothing found -> not guarded, no crash.
		void* AllocNear(std::uintptr_t a_base, std::size_t a_size)
		{
			SYSTEM_INFO si{};
			::GetSystemInfo(&si);
			const std::uintptr_t g = si.dwAllocationGranularity;
			constexpr std::uintptr_t kRange = std::uintptr_t(1) << 30;
			const std::uintptr_t lo = a_base > kRange ? a_base - kRange : g;
			const std::uintptr_t hi = a_base + kRange;
			// walk outwards from the base in both directions, one granule at a time over free regions
			for (std::uintptr_t step = g; step < kRange; step += g) {
				for (int dir = 0; dir < 2; ++dir) {
					const std::uintptr_t want = dir == 0 ? (a_base + step) / g * g : (a_base > step ? (a_base - step) / g * g : 0);
					if (want < lo || want >= hi || want == 0) {
						continue;
					}
					MEMORY_BASIC_INFORMATION mbi{};
					if (!::VirtualQuery(reinterpret_cast<void*>(want), &mbi, sizeof(mbi)) || mbi.State != MEM_FREE) {
						continue;
					}
					const auto end = reinterpret_cast<std::uintptr_t>(mbi.BaseAddress) + mbi.RegionSize;
					if (end - want < a_size) {
						continue;
					}
					if (auto* m = ::VirtualAlloc(reinterpret_cast<void*>(want), a_size, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE)) {
						return m;
					}
				}
			}
			return nullptr;
		}

		bool CallsTo(std::uintptr_t a_base, const Site& a_s)
		{
			const auto* p = reinterpret_cast<const std::uint8_t*>(a_base + a_s.rva);
			if (p[0] != 0xE8) {
				return false;
			}
			const auto rel = *reinterpret_cast<const std::int32_t*>(p + 1);
			return a_base + a_s.rva + 5 + static_cast<std::intptr_t>(rel) == a_base + a_s.target;
		}

		std::string Name(RE::Actor* a_a)
		{
			if (!a_a) {
				return "none";
			}
			const char* n = a_a->GetDisplayFullName();
			return std::format("{:08X} '{}'", a_a->GetFormID(), n ? n : "");
		}

		// log at most once a second per actor and reason
		bool LogNow(RE::FormID a_id, int a_kind)
		{
			static std::mutex m;
			static std::unordered_map<std::uint64_t, std::chrono::steady_clock::time_point> last;
			const auto now = std::chrono::steady_clock::now();
			std::scoped_lock l(m);
			auto& t = last[(static_cast<std::uint64_t>(a_id) << 8) | static_cast<std::uint64_t>(a_kind)];
			if (now - t < std::chrono::seconds(1)) {
				return false;
			}
			t = now;
			return true;
		}

		// ---------------------------------------------------------------- DF
		using DfDismember = bool (*)(RE::Actor*, RE::HitData*, const void*);
		DfDismember g_dfOrig[3]{};

		template <int I>
		bool DfThunk(RE::Actor* a_target, RE::HitData* a_hit, const void* a_params)
		{
			if (a_target && Settings::Get().guardDF && SwingProbe::IsMidline(a_target->GetFormID())) {
				if (LogNow(a_target->GetFormID(), 1)) {
					static constexpr const char* kFrom[] = { "its hit / death-event path", "its API (another mod)", "Papyrus" };
					logger::info("[ModGuard] DF: no dismemberment of {} - a half of a midline split (called from {})", Name(a_target), kFrom[I]);
				}
				return false;
			}
			return g_dfOrig[I](a_target, a_hit, a_params);
		}

		// ---------------------------------------------------------------- NGD
		using NgdStep01 = RE::TESObjectREFR* (*)(RE::Actor*, void*, bool);
		NgdStep01 g_ngdOrig[2]{};
		using NgdDtor = void (*)(void*);
		NgdDtor g_ngdDtor = nullptr;

		// [+] photo 4: what happens to a half Next-Gen decapitates (it sets the actor's life state, hides the head, scales nodes and
		// toggles collisions afterwards - ModUtils::SetScalesAndCollisions, [Nodes] fCOMNodeZPosition*): sampled 0 .. 4 s after
		// [v40c] log 16:01:40 (split #5 upper half FF002656, Next-Gen at +55 s): layers L32x35 L49x6 -> L32x30 L49x11 within 0.26 s, then
		//  ref -37 u, COM -28 u, lowest visible body -59 u in 1 s = the half sank into the floor (photo 4). Layer 49 meets no static /
		//  terrain / ground (the same layer DF's ToggleCollisionForNodeTree uses - weapon fix 11/29). Next-Gen's own
		//  ModUtils::SetScalesAndCollisions (strings in its DLL: "NPC Neck [Neck]", "NPC Spine2 [Spn2]", "NPC Head [Head]") switched 5
		//  bodies of the half off the floor. On a whole body the pelvis / spine / legs still carry it; on an upper half those 5 are most
		//  of what touches the floor. Each body's filter is recorded just before Next-Gen runs; afterwards every body that Next-Gen moved
		//  is logged by name, and (Compat.bNgdKeepHalfOnFloor) all but its head and neck get their old layer back - the head and neck
		//  stay as Next-Gen wants them (the head is gone).
		struct PreBody
		{
			std::string name;
			std::uint32_t filter{ 0 };
		};
		struct Trace
		{
			RE::ActorHandle actor;
			std::string who;
			float t{ 0.0f };
			int next{ 0 };
			float z0{ 0.0f };
			bool z0set{ false };
			std::unordered_map<RE::hkpRigidBody*, PreBody> pre;
			std::unordered_map<std::string, int> seen;   // name -> times reported
			float nextCheck{ 0.0f };
			int restored{ 0 };
		};
		constexpr float kHoldSeconds = 120.0f;   // Next-Gen repeats its scale / collision pass (DoFor, iScalesUpdateFrequencyFactor)

		template <class F>
		void ForEachBody(RE::NiAVObject* a_root, F&& a_f)
		{
			std::function<void(RE::NiAVObject*, int)> walk = [&](RE::NiAVObject* o, int d) {
				if (!o || d > 64) {
					return;
				}
				if (auto* col = o->GetCollisionObject()) {
					if (auto* wo = col->body.get()) {
						if (auto* rb = wo->AsBhkRigidBody()) {
							if (auto* hk = static_cast<RE::hkpRigidBody*>(rb->referencedObject.get())) {
								a_f(o, hk);
							}
						}
					}
				}
				if (auto* nd = o->AsNode()) {
					for (auto& c : nd->GetChildren()) {
						walk(c.get(), d + 1);
					}
				}
			};
			walk(a_root, 0);
		}

		bool IsHeadOrNeck(const std::string& a_n)
		{
			return a_n == "NPC Head [Head]" || a_n == "NPC Neck [Neck]";
		}
		std::vector<Trace> g_traces;
		constexpr float kTraceAt[] = { 0.0f, 0.25f, 0.5f, 1.0f, 2.0f, 4.0f };

		std::string BodyState(RE::Actor* a_a, float& a_minZ)
		{
			auto* root = a_a ? SceneUtil::Body3D(a_a) : nullptr;
			if (!root) {
				return "no 3D";
			}
			std::map<int, int> layers;
			std::map<int, int> motions;
			int n = 0, inWorld = 0;
			a_minZ = 1e9f;
			std::function<void(RE::NiAVObject*, int)> walk = [&](RE::NiAVObject* o, int d) {
				if (!o || d > 64) {
					return;
				}
				if (auto* col = o->GetCollisionObject()) {
					if (auto* wo = col->body.get()) {
						if (auto* rb = wo->AsBhkRigidBody()) {
							if (auto* hk = static_cast<RE::hkpRigidBody*>(rb->referencedObject.get())) {
								++n;
								++layers[static_cast<int>(hk->collidable.broadPhaseHandle.collisionFilterInfo & 0x7F)];
								++motions[static_cast<int>(hk->motion.type.get())];
								if (hk->world) {
									++inWorld;
								}
								if (o->world.scale > 0.05f) {
									a_minZ = std::min(a_minZ, o->world.translate.z);
								}
							}
						}
					}
				}
				if (auto* nd = o->AsNode()) {
					for (auto& c : nd->GetChildren()) {
						walk(c.get(), d + 1);
					}
				}
			};
			walk(root, 0);
			std::string ls, ms;
			for (auto& [k, v] : layers) ls += std::format(" L{}x{}", k, v);
			for (auto& [k, v] : motions) ms += std::format(" m{}x{}", k, v);
			auto bz = [&](const char* a_n) {
				auto* o = root->GetObjectByName(a_n);
				return o ? std::format("{:.1f}", o->world.translate.z) : std::string("-");
			};
			return std::format("{} rigid bodies ({} in the world) layers{} motions{} | z: ref {:.1f}, COM {}, Pelvis {}, Spine2 {}, Head {}, lowest visible body {:.1f} | life state {}",
				n, inWorld, ls, ms, a_a->GetPositionZ(), bz("NPC COM [COM ]"), bz("NPC Pelvis [Pelv]"), bz("NPC Spine2 [Spn2]"), bz("NPC Head [Head]"), a_minZ,
				static_cast<int>(a_a->AsActorState()->GetLifeState()));
		}

		std::mutex g_decapLock;
		std::unordered_set<RE::FormID> g_decapped;   // [v49f] actors Next-Gen was let through on

		template <int I>
		RE::TESObjectREFR* NgdThunk(RE::Actor* a_actor, void* a_params, bool a_flag)
		{
			if (a_actor && Settings::Get().guardNGD) {
				const auto id = a_actor->GetFormID();
				const bool mid = SwingProbe::IsMidline(id);
				const bool copy = Splitter::Get().IsCopy(id);
				// [v49 test build] bug report 2 (friend 12/07: a whole head fell off a midline-split bandit): every call Next-Gen makes, with
				// what this guard knew at that moment - a decapitation BEFORE the midline mark would show here as 'midline mark no'
				if (Settings::Get().copyCheck && LogNow(id, 3)) {
					logger::info("[ModGuard] Next-Gen decapitation call for {} (from {}): midline mark {}, split copy {}, split victim {}, dead {}", Name(a_actor),
						I == 0 ? "DF / API / Papyrus" : "the game's DecapitateHandler", mid ? "YES" : "no", copy ? "yes" : "no",
						Splitter::Get().IsSplitVictim(id) ? "yes" : "no", a_actor->IsDead() ? "yes" : "no");
				}
				if (mid || copy) {
					if (LogNow(id, 2)) {
						logger::info("[ModGuard] Next-Gen: no decapitation of {} - {} (called from {})", Name(a_actor),
							mid ? "a half of a midline split (its head is already cut in two)" : "a split copy (the other half of a cut body - its head is not its own)",
							I == 0 ? "DF / API / Papyrus" : "the game's DecapitateHandler");
					}
					if (g_ngdDtor && a_params) {
						g_ngdDtor(a_params);   // the callee owns the by-value parameters
					}
					return nullptr;
				}
				if (Splitter::Get().IsSplitVictim(id)) {
					float mz = 0.0f;
					logger::info("[ModGuard] Next-Gen decapitates the split half {} (horizontal split: allowed) - before: {}", Name(a_actor), BodyState(a_actor, mz));
					Trace tr{ a_actor->GetHandle(), Name(a_actor) };
					if (auto* root = SceneUtil::Body3D(a_actor)) {
						ForEachBody(root, [&](RE::NiAVObject* a_o, RE::hkpRigidBody* a_hk) {
							tr.pre[a_hk] = { a_o->name.c_str(), a_hk->collidable.broadPhaseHandle.collisionFilterInfo };
						});
					}
					g_traces.push_back(std::move(tr));
				}
			}
			if (a_actor) {
				std::scoped_lock l(g_decapLock);
				g_decapped.insert(a_actor->GetFormID());
			}
			auto* ret = g_ngdOrig[I](a_actor, a_params, a_flag);
			// [v49h74d] what Next-Gen returns is the severed head it made: remembered as this actor's head (QuickLoot on the head shows this
			// body's inventory - see Splitter::NgdHeadOwner; user 12/25 19:34, Albert's helmet looted twice)
			if (a_actor && ret && ret != a_actor && ret->As<RE::Actor>()) {
				Splitter::Get().NoteNgdHead(ret->GetFormID(), a_actor->GetFormID());
			}
			return ret;
		}

		template <class T, std::size_t N, class F>
		int Patch(const char* a_what, const wchar_t* a_dll, std::uint32_t a_stamp, const Site (&a_sites)[N], T (&a_orig)[N], F a_thunks, SKSE::Trampoline& a_tr)
		{
			auto mod = ::GetModuleHandleW(a_dll);
			if (!mod) {
				logger::info("[ModGuard] {}: not loaded - nothing to guard", a_what);
				return 0;
			}
			const auto base = reinterpret_cast<std::uintptr_t>(mod);
			const auto stamp = PeStamp(mod);
			if (stamp != a_stamp) {
				logger::warn("[ModGuard] {}: a different build (PE timestamp {:08X}, guarded build {:08X}) - NOT guarded", a_what, stamp, a_stamp);
				return 0;
			}
			for (const auto& s : a_sites) {
				if (!CallsTo(base, s)) {
					logger::warn("[ModGuard] {}: call site +{:X} does not call +{:X} - NOT guarded", a_what, s.rva, s.target);
					return 0;
				}
			}
			auto* mem = AllocNear(base, 64);
			if (!mem) {
				logger::warn("[ModGuard] {}: no free memory within 1 GB of the DLL - NOT guarded", a_what);
				return 0;
			}
			const auto m = reinterpret_cast<std::uintptr_t>(mem);
			for (const auto& s : a_sites) {
				const auto d = static_cast<std::int64_t>(m) - static_cast<std::int64_t>(base + s.rva + 5);
				if (d > 0x7FFF0000LL || d < -0x7FFF0000LL) {
					logger::warn("[ModGuard] {}: stub {:X} too far from call site +{:X} ({} bytes) - NOT guarded", a_what, m, s.rva, d);
					::VirtualFree(mem, 0, MEM_RELEASE);
					return 0;
				}
			}
			a_tr.set_trampoline(mem, 64, [](void* a_mem, std::size_t) { ::VirtualFree(a_mem, 0, MEM_RELEASE); });
			int n = 0;
			for (std::size_t i = 0; i < N; ++i) {
				a_orig[i] = reinterpret_cast<T>(a_tr.write_call<5>(base + a_sites[i].rva, a_thunks[i]));
				++n;
			}
			logger::info("[ModGuard] {}: {} call site(s) guarded at {:X} (stubs at {:X}, {:+} bytes from the DLL)", a_what, n, base, m, static_cast<std::int64_t>(m) - static_cast<std::int64_t>(base));
			return n;
		}
	}

	bool WasDecapitated(RE::FormID a_id)
	{
		std::scoped_lock l(g_decapLock);
		return g_decapped.contains(a_id);
	}

	// [v49h49x] user 22:03: after a beheaded PDA test and a save load, the next split of the player (head on) was taken for beheaded again -
	// its scene skipped (log 22:01:28 'beheaded as well'). This set lived for the whole game session and the player is always 00000014:
	// Next-Gen's cut of the run before the load still counted. It belongs to the world it was made in - emptied with the save's revert
	void ForgetDecapitated()
	{
		std::scoped_lock l(g_decapLock);
		if (!g_decapped.empty()) logger::info("[ModGuard] save load / new game: {} actor(s) Next-Gen had beheaded forgotten", g_decapped.size());
		g_decapped.clear();
	}

	void InstallRagWatch();   // [v49h48p] below

	void Install()
	{
		auto& cfg = Settings::Get();
		InstallRagWatch();   // [v49h48p] log only
		static SKSE::Trampoline dfTr("BSF ModGuard DF");
		static SKSE::Trampoline ngdTr("BSF ModGuard NGD");
		if (cfg.guardDF) {
			const std::uintptr_t th[] = { reinterpret_cast<std::uintptr_t>(&DfThunk<0>), reinterpret_cast<std::uintptr_t>(&DfThunk<1>), reinterpret_cast<std::uintptr_t>(&DfThunk<2>) };
			Patch("Dismembering Framework (ProcessDismemberment)", L"DismemberingFramework.dll", kDfStamp, kDfSites, g_dfOrig, th, dfTr);
		} else {
			logger::info("[ModGuard] DF guard off (Compat.bGuardDF = 0)");
		}
		if (cfg.guardNGD) {
			const std::uintptr_t th[] = { reinterpret_cast<std::uintptr_t>(&NgdThunk<0>), reinterpret_cast<std::uintptr_t>(&NgdThunk<1>) };
			if (Patch("Next-Gen Decapitations (OnDecapitate_Step01)", L"NextGenDecapitations.dll", kNgdStamp, kNgdSites, g_ngdOrig, th, ngdTr) > 0) {
				g_ngdDtor = reinterpret_cast<NgdDtor>(reinterpret_cast<std::uintptr_t>(::GetModuleHandleW(L"NextGenDecapitations.dll")) + kNgdParamsDtor);
			}
		} else {
			logger::info("[ModGuard] Next-Gen guard off (Compat.bGuardNGD = 0)");
		}
	}

	void OnPreLoadGame()
	{
		// [v49h47] a same-session load keeps the actors (and their rigid bodies): a trace from the last world must not go on
		// changing layers on the restored halves (14:56 #29 RUNAWAY 2 s after its restore, 57 s after the decapitation)
		if (!g_traces.empty()) {
			logger::info("[ModGuard] load: {} Next-Gen trace(s) of the last world dropped", g_traces.size());
		}
		g_traces.clear();
	}

	void RagWatchTick(float a_dt);   // [v49h48p] below

	void Tick(float a_dt)
	{
		RagWatchTick(a_dt);   // [v49h48p]
		for (auto it = g_traces.begin(); it != g_traces.end();) {
			it->t += a_dt;
			auto a = it->actor.get();
			if (!a || it->t > kHoldSeconds) {
				if (it->restored > 0) {
					logger::info("[ModGuard] {}: stopped watching Next-Gen's collision changes after {:.0f} s ({} layer(s) given back in all)", it->who, it->t, it->restored);
				}
				it = g_traces.erase(it);
				continue;
			}
			if (it->t >= it->nextCheck) {
				it->nextCheck = it->t + (it->t < 5.0f ? 0.0f : 0.1f);
				const bool fix = Settings::Get().ngdKeepHalfOnFloor;
				std::string moved;
				int back = 0;
				if (auto* root = SceneUtil::Body3D(a.get())) {
					ForEachBody(root, [&](RE::NiAVObject* a_o, RE::hkpRigidBody* a_hk) {
						auto p = it->pre.find(a_hk);
						if (p == it->pre.end()) {
							return;
						}
						const std::uint32_t now = a_hk->collidable.broadPhaseHandle.collisionFilterInfo;
						const std::uint32_t was = p->second.filter;
						if ((now & 0x7F) == (was & 0x7F)) {
							return;
						}
						const bool headNeck = IsHeadOrNeck(p->second.name);
						// [v49h47] user 12/14 17:10 ("날아다니는 하체·반신 원인을 확실히"): only Next-Gen's own off-floor layer (49) is given back.
						// The rule gave back EVERY layer that differed from the one recorded before the decapitation - and the decapitation
						// comes first in a split, so the split's hidden remnant (put on L15 by the sever right after) was "given back" to L32
						// every frame for 5 s and every 0.1 s for 120 s, with the game's setter that changes every body under the node
						// (Root / Pelvis of an upper half = the whole half). Log 17:30: on the two Next-Gen halves of the battle (#5 / #6,
						// FF002625 / FF002621) and on no other, all 10 hidden bodies were back on L32 at every guard check (190 / 188 times in
						// 47 s); every half that flew today was a Next-Gen half (live 14:43 #11 35,984 u/s 964 u, 14:55 #18 44,154 u/s 779 u,
						// #20 52,880 u/s 1,242 u; after a load #20 / #29 RUNAWAY 6,245 / 5,561 u/s - the trace survived the same-session load),
						// and both crashes after a RUNAWAY were on the same two actors. A colliding hidden remnant lies inside the other
						// half (horizontal split: the victim's invisible legs in the copy's visible legs) and the two push each other apart.
						const bool ngLayer = (now & 0x7F) == 49u;
						if (it->seen[p->second.name]++ == 0) {
							moved += std::format(" '{}' L{}->L{} (filter {:08X}->{:08X}){}", p->second.name, was & 0x7F, now & 0x7F, was, now,
								headNeck ? " kept (Next-Gen's head / neck)" : (!ngLayer ? " kept (not Next-Gen's layer - the split's)" : (fix ? " -> given back" : "")));
						}
						if (fix && !headNeck && ngLayer) {
							SceneUtil::SetBodyLayer(a_o, was & 0x7F);   // this body only
							++back;
						}
					});
				}
				it->restored += back;
				if (!moved.empty()) {
					logger::info("[ModGuard] +{:.2f}s {}: Next-Gen moved{}", it->t, it->who, moved);
				}
			}
			if (it->next >= static_cast<int>(std::size(kTraceAt))) {
				++it;
				continue;
			}
			if (it->t >= kTraceAt[it->next]) {
				float mz = 0.0f;
				const std::string s = BodyState(a.get(), mz);
				if (!it->z0set) {
					it->z0 = mz;
					it->z0set = true;
				}
				logger::info("[ModGuard] after Next-Gen +{:.2f}s {}: {} | lowest visible body moved {:+.1f} u since the decapitation", it->t, it->who, s, mz - it->z0);
				++it->next;
			}
			++it;
		}
	}

	// [v49h48o] user 12/17 05:31: "a mod in my list makes the dying take a set motion - fall as a ragdoll along the blow instead, as an
	// option". The list: Random Death Animation (100AnimDeath.esp, IDLE overrides) + Underdog - Death Animations (OAR, no conditions,
	// 59 variants) + Female Death Animation (DAR, IsFemale). In 100AnimDeath.esp (read 12/17): the character death idles under 0008A915
	// are 'Ragdoll' 000AB7B8 (ENAM "Ragdoll", the game's ragdoll death) and right after it 'DeathAnimationStart' 0008A916 (ENAM
	// "DeathAnim") - the plugin took every condition off DeathAnimationStart and gave Ragdoll four OR'd special-case conditions, so
	// almost every death plays the death animation the OAR / DAR mods replace. With Physics.bRagdollDeaths the Ragdoll idle's
	// conditions are replaced IN MEMORY (no file touched) by one: "the subject is not the player" - every NPC death takes the game's
	// own ragdoll death, the player's death stays as it was (PDA). Off again: the plugin's conditions back, exactly as they were.
	namespace
	{
		RE::TESConditionItem* g_ragOrig = nullptr;
		RE::TESConditionItem* g_ragOurs = nullptr;
		bool g_ragOn = false;
	}

	void ApplyRagdollDeaths()
	{
		const bool want = Settings::Get().ragdollDeaths;
		auto* idle = RE::TESForm::LookupByID<RE::TESIdleForm>(0x000AB7B8);
		if (!idle || idle->animEventName != "Ragdoll") {
			logger::warn("[RagdollDeath] the game's Ragdoll death idle 000AB7B8 not found (or not ENAM 'Ragdoll': '{}') - death animations left as they are",
				idle ? idle->animEventName.c_str() : "-");
			return;
		}
		if (want == g_ragOn) {
			return;
		}
		if (want) {
			auto* pc = RE::PlayerCharacter::GetSingleton();
			if (!pc) {
				return;
			}
			if (!g_ragOurs) {
				auto* c = new RE::TESConditionItem();
				c->next = nullptr;
				c->data.comparisonValue.f = 0.0f;
				c->data.flags.isOR = false;
				c->data.flags.opCode = RE::CONDITION_ITEM_DATA::OpCode::kEqualTo;
				c->data.functionData.function = RE::FUNCTION_DATA::FunctionID::kGetIsReference;
				c->data.functionData.params[0] = static_cast<RE::TESObjectREFR*>(pc);
				c->data.functionData.params[1] = nullptr;
				c->data.object = RE::CONDITIONITEMOBJECT::kSelf;
				g_ragOurs = c;
			}
			int n = 0;
			std::string had;
			for (auto* c = idle->conditions.head; c; c = c->next) {
				++n;
				if (had.size() < 200) had += std::format(" fn {}{}", static_cast<int>(c->data.functionData.function.get()), c->data.flags.isOR ? " OR" : "");
			}
			g_ragOrig = idle->conditions.head;
			idle->conditions.head = g_ragOurs;
			g_ragOn = true;
			logger::info("[RagdollDeath] on: every NPC death takes the game's Ragdoll death idle (000AB7B8 conditions -> 'GetIsReference player == 0'; "
			             "the {} condition(s) it had:{} kept to be put back)", n, had);
		} else {
			idle->conditions.head = g_ragOrig;
			g_ragOn = false;
			logger::info("[RagdollDeath] off: the Ragdoll death idle's own conditions are back (death animations as the load order has them)");
		}
	}
	// [v49h48p] user 12/17 06:16 ("ㅇㅇ" to: default off + find the cause by measurement). Arena run 05:54 with Physics.bRagdollDeaths on:
	// all 3 split halves' cut bodies slid at 27 / 55 / 86 u/s from +2 s on (about 4000 u each, jumps up to 185000 u/s at +70 s), and a
	// midline half (FF00262A) was still crawling across the floor at +150 s while its logged ragdoll bodies read 0 u/s. Run 06:01 with it
	// off: 6 splits, 0-10 u. What is not known: whether a dead actor keeps being sent the "Ragdoll" idle (the condition we put on it is
	// true for every NPC, always), whether its 3D / ragdoll is rebuilt, or something else moves it. RagWatch records, per NPC that dies
	// (240 s, 40 at most): every event its behaviour graph is told (Character NotifyAnimationGraph, IAnimationGraphManagerHolder vfunc
	// 01) and every event the graph sends out (BSAnimationGraphEvent sink), and on the main thread the 3D pointer, ragdoll / knock /
	// life state, the last idle played and how far its pelvis travels. Nothing is changed - log only.
	namespace
	{
		using RwClock = std::chrono::steady_clock;
		struct RwEntry
		{
			RE::FormID id{ 0 };
			std::string name;
			RwClock::time_point t0;
			const void* last3D{ nullptr };
			int rag{ -1 }, knock{ -1 }, life{ -1 };
			RE::FormID idle{ 0xFFFFFFFF };
			bool posOk{ false };
			RE::NiPoint3 posLast{};
			float travel{ 0.0f }, travelWin{ 0.0f };
			float nextSum{ 5.0f };
			float sampleAcc{ 0.0f };
			std::map<std::string, int> inWin, outWin;
			int inTotal{ 0 }, outTotal{ 0 }, inLogged{ 0 }, outLogged{ 0 };
		};
		std::recursive_mutex g_rwLk;
		std::unordered_map<RE::FormID, RwEntry> g_rw;
		std::atomic<int> g_rwN{ 0 };
		bool g_rwHooked = false;

		float RwAge(const RwEntry& a_e) { return std::chrono::duration<float>(RwClock::now() - a_e.t0).count(); }

		std::string RwCounts(const std::map<std::string, int>& a_m)
		{
			std::string s;
			for (auto& [k, v] : a_m) {
				if (s.size() > 500) {
					s += " ...";
					break;
				}
				s += std::format(" '{}'x{}", k, v);
			}
			return s.empty() ? std::string(" -") : s;
		}

		struct RwNotifyHook
		{
			static bool thunk(RE::IAnimationGraphManagerHolder* a_this, const RE::BSFixedString& a_event)
			{
				const bool r = func(a_this, a_event);
				if (a_this && g_rwN.load(std::memory_order_relaxed) > 0) {
					const RE::FormID id = static_cast<RE::Character*>(a_this)->GetFormID();
					std::lock_guard lk(g_rwLk);
					if (auto it = g_rw.find(id); it != g_rw.end()) {
						auto& e = it->second;
						const std::string ev = a_event.c_str() ? a_event.c_str() : "";
						++e.inWin[ev];
						++e.inTotal;
						if (e.inLogged < 40) {
							++e.inLogged;
							logger::info("[RagWatch] {:08X} '{}' +{:.2f}s graph IN  '{}' -> {}", id, e.name, RwAge(e), ev, r ? "accepted" : "not accepted");
						}
					}
				}
				return r;
			}
			static inline REL::Relocation<decltype(thunk)> func;
		};

		class RwSink : public RE::BSTEventSink<RE::BSAnimationGraphEvent>
		{
		public:
			RE::BSEventNotifyControl ProcessEvent(const RE::BSAnimationGraphEvent* a_ev, RE::BSTEventSource<RE::BSAnimationGraphEvent>*) override
			{
				if (!a_ev || !a_ev->holder || g_rwN.load(std::memory_order_relaxed) == 0) {
					return RE::BSEventNotifyControl::kContinue;
				}
				const RE::FormID id = a_ev->holder->GetFormID();
				std::lock_guard lk(g_rwLk);
				if (auto it = g_rw.find(id); it != g_rw.end()) {
					auto& e = it->second;
					const std::string tag = a_ev->tag.c_str() ? a_ev->tag.c_str() : "";
					++e.outWin[tag];
					++e.outTotal;
					if (e.outLogged < 40) {
						++e.outLogged;
						logger::info("[RagWatch] {:08X} '{}' +{:.2f}s graph OUT '{}'{}", id, e.name, RwAge(e), tag,
							a_ev->payload.c_str() && *a_ev->payload.c_str() ? std::format(" ('{}')", a_ev->payload.c_str()) : std::string());
					}
				}
				return RE::BSEventNotifyControl::kContinue;
			}
		};
		RwSink g_rwSink;
	}

	void InstallRagWatch()
	{
		if (g_rwHooked || !Settings::Get().ragWatch) {
			return;
		}
		REL::Relocation<std::uintptr_t> vt{ RE::VTABLE_Character[3] };   // Character's IAnimationGraphManagerHolder table
		RwNotifyHook::func = vt.write_vfunc(0x1, RwNotifyHook::thunk);    // NotifyAnimationGraph
		g_rwHooked = true;
		logger::info("[RagWatch] on: Character NotifyAnimationGraph watched for NPCs that die (log only)");
	}

	void RagWatch(RE::Actor* a_actor, const char* a_why)
	{
		if (!g_rwHooked || !a_actor || a_actor->IsPlayerRef()) {
			return;
		}
		auto* idle = RE::TESForm::LookupByID<RE::TESIdleForm>(0x000AB7B8);
		const bool ours = idle && g_ragOurs && idle->conditions.head == g_ragOurs;
		{
			std::lock_guard lk(g_rwLk);
			if (g_rw.size() >= 40 || g_rw.contains(a_actor->GetFormID())) {
				return;
			}
			RwEntry e;
			e.id = a_actor->GetFormID();
			e.name = a_actor->GetDisplayFullName() ? a_actor->GetDisplayFullName() : "";
			e.t0 = RwClock::now();
			g_rw.emplace(e.id, std::move(e));
			g_rwN.store(static_cast<int>(g_rw.size()), std::memory_order_relaxed);
		}
		const bool sink = a_actor->AddAnimationGraphEventSink(&g_rwSink);
		logger::info("[RagWatch] {:08X} '{}' {}: watched for 240 s | Ragdoll death idle conditions now: {} | graph event sink {}", a_actor->GetFormID(),
			a_actor->GetDisplayFullName(), a_why && *a_why ? a_why : "dying", ours ? "OURS (any NPC)" : "the load order's own", sink ? "added" : "NOT added");
	}

	void RagWatchTick(float a_dt)
	{
		if (g_rwN.load(std::memory_order_relaxed) == 0) {
			return;
		}
		std::vector<RE::FormID> ids;
		{
			std::lock_guard lk(g_rwLk);
			for (auto& [id, e] : g_rw) {
				e.sampleAcc += a_dt;
				if (e.sampleAcc >= 0.1f) {
					e.sampleAcc = 0.0f;
					ids.push_back(id);
				}
			}
		}
		for (const auto id : ids) {
			// everything read from the game first, outside the lock (the graph hooks take it on other threads)
			auto* a = RE::TESForm::LookupByID<RE::Actor>(id);
			const bool gone = !a || a->IsDeleted() || a->IsDisabled();
			RE::NiAVObject* root = nullptr;
			int rag = 0, knock = 0, life = 0;
			RE::FormID idle = 0;
			bool pelOk = false;
			RE::NiPoint3 pel{};
			float tilt = -1.0f;   // [v49h75]
			bool isSplit = false;
			if (!gone) {
				root = a->Get3D(false);
				rag = a->IsInRagdollState() ? 1 : 0;
				knock = static_cast<int>(a->AsActorState()->GetKnockState());
				life = static_cast<int>(a->AsActorState()->GetLifeState());
				if (auto* proc = a->GetActorRuntimeData().currentProcess; proc && proc->middleHigh && proc->middleHigh->lastIdlePlayed) {
					idle = proc->middleHigh->lastIdlePlayed->GetFormID();
				}
				if (root) {
					if (auto* pn = root->GetObjectByName(RE::BSFixedString{ "NPC Pelvis [Pelv]" })) {
						pel = pn->world.translate;
						pelOk = true;
					}
					// [v49h75] how far the 3D's root leans from upright (0 = standing, 90 = lying): a body posed on a stake stands
					const float zz = std::clamp(root->world.rotate.entry[2][2], -1.0f, 1.0f);
					tilt = std::acos(zz) * 57.29578f;
				}
				isSplit = Splitter::Get().IsSplitVictim(id);
			}
			bool reSink = false;
			{
				std::lock_guard lk(g_rwLk);
				auto it = g_rw.find(id);
				if (it == g_rw.end()) {
					continue;
				}
				auto& e = it->second;
				const float age = RwAge(e);
				if (gone || age > 240.0f) {
					logger::info("[RagWatch] {:08X} '{}' +{:.1f}s end ({}): graph IN {} event(s), OUT {}, pelvis travelled {:.0f} u", id, e.name, age,
						!a ? "gone" : (a->IsDeleted() ? "deleted" : (a->IsDisabled() ? "disabled" : "240 s")), e.inTotal, e.outTotal, e.travel);
					g_rw.erase(it);
					g_rwN.store(static_cast<int>(g_rw.size()), std::memory_order_relaxed);
					continue;
				}
				std::string chg;
				if (static_cast<const void*>(root) != e.last3D) {
					chg += std::format(" 3D {} -> {}", e.last3D, static_cast<const void*>(root));
					reSink = root && e.last3D;
					e.last3D = root;
					e.posOk = false;
				}
				if (rag != e.rag) {
					chg += std::format(" ragdoll {} -> {}", e.rag, rag);
					e.rag = rag;
				}
				if (knock != e.knock) {
					chg += std::format(" knock {} -> {}", e.knock, knock);
					e.knock = knock;
				}
				if (life != e.life) {
					chg += std::format(" life {} -> {}", e.life, life);
					e.life = life;
				}
				if (idle != e.idle) {
					chg += std::format(" last idle {:08X} -> {:08X}", e.idle, idle);
					e.idle = idle;
				}
				if (pelOk) {
					if (e.posOk) {
						const float d = pel.GetDistance(e.posLast);
						if (d > 500.0f) {
							chg += std::format(" pelvis JUMP {:.0f} u", d);
						}
						e.travel += d;
						e.travelWin += d;
					}
					e.posLast = pel;
					e.posOk = true;
				}
				if (!chg.empty()) {
					logger::info("[RagWatch] {:08X} '{}' +{:.2f}s{} | root tilt {:.0f} deg", id, e.name, age, chg, tilt);
				}
				if (age >= e.nextSum) {
					e.nextSum = age < 30.0f ? age + 5.0f : age + 10.0f;
					logger::info("[RagWatch] {:08X} '{}' +{:.1f}s {} | pelvis moved {:.0f} u in the window ({:.0f} u in all), at ({:.0f},{:.0f},{:.0f}) | ragdoll {} knock {} life {} | root tilt {:.0f} deg | graph IN:{} | OUT:{}",
						id, e.name, age, isSplit ? "split victim" : "whole body", e.travelWin, e.travel, e.posLast.x, e.posLast.y, e.posLast.z, e.rag, e.knock, e.life, tilt,
						RwCounts(e.inWin), RwCounts(e.outWin));
					e.travelWin = 0.0f;
					e.inWin.clear();
					e.outWin.clear();
				}
			}
			if (reSink && a) {
				const bool sk = a->AddAnimationGraphEventSink(&g_rwSink);
				logger::info("[RagWatch] {:08X} new 3D: graph event sink {}", id, sk ? "re-added" : "NOT re-added");
			}
		}
	}
}
