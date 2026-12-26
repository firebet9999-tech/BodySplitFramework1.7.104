#pragma once
// [12/05 v36b] user 13:02 "튕겼네": the game froze ~1.5 s into a 10-fighter battle (BSF's per-second [Fps] line and every
// main-thread log stopped at 13:01:44.5, another mod's own thread still logged at 13:01:51, no crash-*.log = not an exception).
// No split had started, so nothing of this mod's split code ran. To know - not guess - whether a freeze is inside this mod:
//  * every main-thread entry point of the mod leaves a breadcrumb (Mark: what, when; Leave: back out of it)
//  * the worker thread (already running every 16 ms) sees when the main thread stops running the mod's ~frame task and writes
//    one [Hang] line with the breadcrumb (inside BSF or not, which step, for how long) - flushed at once, it survives a kill.
#include <atomic>
#include <chrono>

namespace BSF::HangWatch
{
	inline std::atomic<const char*> g_mark{ "start" };
	inline std::atomic<bool> g_inside{ false };
	inline std::atomic<std::int64_t> g_markMs{ 0 };
	inline std::atomic<std::int64_t> g_beatMs{ 0 };   // last main-thread task of the mod (Tick / swing sample)
	inline std::atomic<std::uint32_t> g_mainTid{ 0 };   // [v49h54] Win32 id of the thread that runs the beats (the game's main thread)

	inline std::int64_t NowMs()
	{
		return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
	}
	inline void Beat() { g_beatMs = NowMs(); }
	inline void Mark(const char* a_what)
	{
		g_mark = a_what;
		g_markMs = NowMs();
		g_inside = true;
	}
	inline void Leave() { g_inside = false; }
	struct Scope
	{
		explicit Scope(const char* a_what) { Mark(a_what); }
		~Scope() { Leave(); }
	};
}
