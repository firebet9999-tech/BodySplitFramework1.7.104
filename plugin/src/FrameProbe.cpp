#include "FrameProbe.h"

#include "Settings.h"

#include <deque>
#include <mutex>

// [v49h29] see FrameProbe.h
namespace BSF::FrameProbe
{
	namespace
	{
		struct Window
		{
			std::string label;
			Clock::time_point t0, end;
			int n{ 0 }, over33{ 0 }, over50{ 0 };
			double sum{ 0.0 }, worst{ 0.0 }, gap{ 0.0 };
			double baseAvg{ 0.0 }, baseWorst{ 0.0 };
			int baseN{ 0 };
		};

		std::mutex g_lock;
		std::deque<std::pair<Clock::time_point, double>> g_recent;   // (when, frame ms), the last ~1.5 s
		std::vector<Window> g_windows;
		Clock::time_point g_last{};
		std::string g_lastResult = "no window yet";
	}

	void Sample()
	{
		if (!Settings::Get().frameProbe) {
			return;
		}
		const auto now = Clock::now();
		std::lock_guard lk(g_lock);
		const double sinceMs = g_last == Clock::time_point{} ? 0.0 : std::chrono::duration<double, std::milli>(now - g_last).count();
		if (g_last != Clock::time_point{} && sinceMs < 2.0) {
			return;   // the idle task and Tick in the same frame: one sample
		}
		g_last = now;
		const double frame = static_cast<double>(RE::GetSecondsSinceLastFrame()) * 1000.0;
		if (!(frame > 0.0) || frame > 5000.0) {
			return;   // loading screen / pause leftovers
		}
		g_recent.emplace_back(now, frame);
		while (!g_recent.empty() && now - g_recent.front().first > 1500ms) {
			g_recent.pop_front();
		}
		for (auto& w : g_windows) {
			if (now < w.t0) {
				continue;
			}
			++w.n;
			w.sum += frame;
			w.worst = std::max(w.worst, frame);
			w.over33 += frame > 33.4 ? 1 : 0;
			w.over50 += frame > 50.0 ? 1 : 0;
			w.gap = std::max(w.gap, sinceMs);
		}
		for (auto it = g_windows.begin(); it != g_windows.end();) {
			if (now < it->end) {
				++it;
				continue;
			}
			const auto& w = *it;
			const double secs = std::chrono::duration<double>(now - w.t0).count();
			const double avg = w.n ? w.sum / w.n : 0.0;
			g_lastResult = std::format("{}: avg {:.1f} ms ({:.0f} fps), worst {:.1f} ms, >33 ms {} | 1 s before: avg {:.1f}, worst {:.1f}", w.label, avg,
				avg > 0.0 ? 1000.0 / avg : 0.0, w.worst, w.over33, w.baseAvg, w.baseWorst);
			logger::info("[Frame] {}: {:.1f} s, {} frames sampled | frame avg {:.1f} ms ({:.0f} fps), worst {:.1f} ms, over 33 ms: {}, over 50 ms: {} | longest gap "
						 "between samples {:.0f} ms | the 1 s before: avg {:.1f} ms ({:.0f} fps), worst {:.1f} ms ({} frames)",
				w.label, secs, w.n, avg, avg > 0.0 ? 1000.0 / avg : 0.0, w.worst, w.over33, w.over50, w.gap, w.baseAvg, w.baseAvg > 0.0 ? 1000.0 / w.baseAvg : 0.0,
				w.baseWorst, w.baseN);
			it = g_windows.erase(it);
		}
	}

	void Begin(std::string a_label)
	{
		auto& cfg = Settings::Get();
		if (!cfg.frameProbe) {
			return;
		}
		const auto now = Clock::now();
		std::lock_guard lk(g_lock);
		if (g_windows.size() >= 8) {
			return;   // a battle full of splits: the first windows are enough
		}
		Window w;
		w.label = std::move(a_label);
		w.t0 = now;
		w.end = now + std::chrono::milliseconds(static_cast<int>(std::clamp(cfg.frameProbeSeconds, 0.5f, 30.0f) * 1000.0f));
		double s = 0.0;
		for (const auto& [t, ms] : g_recent) {
			if (now - t <= 1000ms) {
				s += ms;
				w.baseWorst = std::max(w.baseWorst, ms);
				++w.baseN;
			}
		}
		w.baseAvg = w.baseN ? s / w.baseN : 0.0;
		g_windows.push_back(std::move(w));
	}

	std::string Status()
	{
		std::lock_guard lk(g_lock);
		return "Frame: " + g_lastResult;
	}
}
