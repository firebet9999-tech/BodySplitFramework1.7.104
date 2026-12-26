#include "FadeLock.h"

#include <intrin.h>

namespace BSF::FadeLock
{
	namespace
	{
		using Clock = std::chrono::steady_clock;
		constexpr int kMax = 32;

		struct SlotState
		{
			std::atomic<const RE::NiAVObject*> root{ nullptr };
			std::atomic<std::uint32_t> id{ 0 };
			std::atomic<int> half{ 0 };
			std::atomic<bool> fadeIn{ false };
			// written by the hooks (any thread)
			std::atomic<std::uint32_t> visCalls{ 0 };
			std::atomic<std::uint32_t> visFaded{ 0 };    // OnVisible found the node fade (currentFade) below 1
			std::atomic<std::uint32_t> visAmount{ 0 };   // OnVisible found fadeAmount below 1 (not locked - disable fades go through)
			std::atomic<std::uint32_t> visStepped{ 0 };  // the original OnVisible lowered currentFade itself
			std::atomic<int> minFade{ 10000 };
			std::atomic<int> minAmount{ 10000 };
			std::atomic<int> minU140{ 10000 };
			std::atomic<std::uint32_t> updCalls{ 0 };
			std::atomic<std::uint32_t> updLowered{ 0 };  // UpdateSelectedDownwardPass lowered currentFade
			std::atomic<std::uintptr_t> updCaller{ 0 };
			std::atomic<std::uintptr_t> visCaller{ 0 };
			// main thread only
			std::uint32_t seenFaded{ 0 }, seenAmount{ 0 }, seenStepped{ 0 }, seenUpd{ 0 }, seenCalls{ 0 };
			std::uint32_t epFaded{ 0 }, epAmount{ 0 }, epStepped{ 0 }, epUpd{ 0 }, epCalls{ 0 };
			bool on{ false };
			int quiet{ 0 };
			Clock::time_point start{};
			Clock::time_point last{};
			int episodes{ 0 };
		};

		std::array<SlotState, kMax> g_slots;
		std::atomic<int> g_count{ 0 };
		std::atomic<bool> g_lock{ true };
		bool g_installed{ false };

		int Find(const RE::NiAVObject* a_node)
		{
			const int n = g_count.load(std::memory_order_acquire);
			for (int i = 0; i < n; ++i) {
				if (g_slots[i].root.load(std::memory_order_relaxed) == a_node) {
					return i;
				}
			}
			return -1;
		}

		void AtomicMin(std::atomic<int>& a_v, int a_new)
		{
			int cur = a_v.load(std::memory_order_relaxed);
			while (a_new < cur && !a_v.compare_exchange_weak(cur, a_new, std::memory_order_relaxed)) {
			}
		}

		std::uintptr_t Offset(void* a_ret)
		{
			return reinterpret_cast<std::uintptr_t>(a_ret) - REL::Module::get().base();
		}

		struct OnVisibleHook
		{
			static void thunk(RE::BSFadeNode* a_this, RE::NiCullingProcess& a_process)
			{
				const int i = a_this ? Find(a_this) : -1;
				if (i < 0) {
					func(a_this, a_process);
					return;
				}
				auto& s = g_slots[i];
				auto& rd = a_this->GetRuntimeData();
				s.visCalls.fetch_add(1, std::memory_order_relaxed);
				if (rd.currentFade < 0.999f) {
					s.visFaded.fetch_add(1, std::memory_order_relaxed);
					AtomicMin(s.minFade, static_cast<int>(rd.currentFade * 10000.0f));
					AtomicMin(s.minU140, static_cast<int>(rd.unk140 * 10000.0f));
					s.visCaller.store(Offset(_ReturnAddress()), std::memory_order_relaxed);
				}
				if (a_this->fadeAmount < 0.999f) {
					s.visAmount.fetch_add(1, std::memory_order_relaxed);
					AtomicMin(s.minAmount, static_cast<int>(a_this->fadeAmount * 10000.0f));
				}
				const bool lock = g_lock.load(std::memory_order_relaxed);
				if (lock) {
					rd.currentFade = 1.0f;  // drawn opaque this frame (fadeAmount is left alone: a real Disable fade-out still runs)
				}
				func(a_this, a_process);
				if (rd.currentFade < 0.999f) {
					s.visStepped.fetch_add(1, std::memory_order_relaxed);
				}
			}
			static inline REL::Relocation<decltype(thunk)> func;
		};

		struct UpdateSelectedHook
		{
			static void thunk(RE::BSFadeNode* a_this, RE::NiUpdateData& a_data, std::uint32_t a_arg2)
			{
				const int i = a_this ? Find(a_this) : -1;
				if (i < 0) {
					func(a_this, a_data, a_arg2);
					return;
				}
				auto& s = g_slots[i];
				const float before = a_this->GetRuntimeData().currentFade;
				func(a_this, a_data, a_arg2);
				s.updCalls.fetch_add(1, std::memory_order_relaxed);
				if (a_this->GetRuntimeData().currentFade < before - 0.0001f) {
					s.updLowered.fetch_add(1, std::memory_order_relaxed);
					s.updCaller.store(Offset(_ReturnAddress()), std::memory_order_relaxed);
				}
			}
			static inline REL::Relocation<decltype(thunk)> func;
		};
	}

	void Install()
	{
		if (g_installed) {
			return;
		}
		g_installed = true;
		REL::Relocation<std::uintptr_t> vt{ RE::VTABLE_BSFadeNode[0] };
		OnVisibleHook::func = vt.write_vfunc(0x34, OnVisibleHook::thunk);
		UpdateSelectedHook::func = vt.write_vfunc(0x2D, UpdateSelectedHook::thunk);
		logger::info("[FadeLock] BSFadeNode OnVisible (0x34) / UpdateSelectedDownwardPass (0x2D) hooked - acts only on the 3D roots of active halves");
	}

	void Publish(const std::vector<Slot>& a_slots, bool a_lock)
	{
		g_lock.store(a_lock, std::memory_order_relaxed);
		const int n = std::min(static_cast<int>(a_slots.size()), kMax);
		for (int i = 0; i < n; ++i) {
			auto& s = g_slots[i];
			const bool same = s.root.load(std::memory_order_relaxed) == a_slots[i].root && s.id.load() == a_slots[i].id && s.half.load() == a_slots[i].half;
			if (!same) {
				// slot now watches another half: close the old episode silently, start counters fresh
				s.root.store(nullptr, std::memory_order_relaxed);
				s.visCalls = 0, s.visFaded = 0, s.visAmount = 0, s.visStepped = 0, s.updCalls = 0, s.updLowered = 0;
				s.minFade = 10000, s.minAmount = 10000, s.minU140 = 10000, s.updCaller = 0, s.visCaller = 0;
				s.seenFaded = s.seenAmount = s.seenStepped = s.seenUpd = s.seenCalls = 0;
				s.on = false, s.quiet = 0, s.episodes = 0;
				s.id.store(a_slots[i].id);
				s.half.store(a_slots[i].half);
				s.root.store(a_slots[i].root, std::memory_order_release);
			}
			s.fadeIn.store(a_slots[i].fadeIn, std::memory_order_relaxed);
		}
		for (int i = n; i < kMax; ++i) {
			g_slots[i].root.store(nullptr, std::memory_order_relaxed);
		}
		g_count.store(n, std::memory_order_release);
	}

	void Report()
	{
		const int n = g_count.load(std::memory_order_acquire);
		const auto now = Clock::now();
		for (int i = 0; i < n; ++i) {
			auto& s = g_slots[i];
			if (!s.root.load(std::memory_order_relaxed)) {
				continue;
			}
			const auto faded = s.visFaded.load(), amount = s.visAmount.load(), stepped = s.visStepped.load(), upd = s.updLowered.load(), calls = s.visCalls.load();
			const bool active = faded != s.seenFaded || amount != s.seenAmount || stepped != s.seenStepped || upd != s.seenUpd;
			const char* half = s.half.load() == 0 ? "upper" : "lower";
			if (s.fadeIn.load(std::memory_order_relaxed) && !s.on) {
				s.seenFaded = faded, s.seenAmount = amount, s.seenStepped = stepped, s.seenUpd = upd, s.seenCalls = calls;
				continue;
			}
			if (active) {
				if (!s.on) {
					s.on = true;
					s.start = now;
					s.epFaded = s.seenFaded, s.epAmount = s.seenAmount, s.epStepped = s.seenStepped, s.epUpd = s.seenUpd, s.epCalls = s.seenCalls;
					s.minFade = 10000, s.minAmount = 10000, s.minU140 = 10000;
					++s.episodes;
					if (s.episodes <= 30) {
						logger::warn("[FadeLock #{}] {} half: engine fade episode {} STARTS (frame-level) | node fade below 1 in {} drawn frames so far, fadeAmount below 1 in {}, "
									 "lowered inside OnVisible {}, inside UpdateSelectedDownwardPass {} | caller of the cull SkyrimSE+{:X}, of the update SkyrimSE+{:X}",
							s.id.load(), half, s.episodes, faded - s.epFaded, amount - s.epAmount, stepped - s.epStepped, upd - s.epUpd, s.visCaller.load(),
							s.updCaller.load());
					}
				}
				s.quiet = 0;
				s.last = now;
			} else if (s.on && ++s.quiet >= 15) {
				s.on = false;
				if (s.episodes <= 30) {
					logger::warn("[FadeLock #{}] {} half: engine fade episode {} OVER after {:.0f}ms | drawn frames {}: node fade found below 1 in {} (lowest {:.3f}, u140 lowest {:.3f}) -> {} | "
								 "fadeAmount below 1 in {} (lowest {:.3f}, not locked) | lowered inside OnVisible itself {} | inside UpdateSelectedDownwardPass {} | callers: cull "
								 "SkyrimSE+{:X}, update SkyrimSE+{:X}",
						s.id.load(), half, s.episodes, std::chrono::duration<float, std::milli>(s.last - s.start).count(), calls - s.epCalls, faded - s.epFaded,
						s.minFade.load() / 10000.0f, s.minU140.load() / 10000.0f, g_lock.load() ? "set back to 1.0 before drawing" : "NOT locked (bFrameFadeLock=0)",
						amount - s.epAmount, s.minAmount.load() / 10000.0f, stepped - s.epStepped, upd - s.epUpd, s.visCaller.load(), s.updCaller.load());
				}
			}
			s.seenFaded = faded, s.seenAmount = amount, s.seenStepped = stepped, s.seenUpd = upd, s.seenCalls = calls;
		}
	}
}
