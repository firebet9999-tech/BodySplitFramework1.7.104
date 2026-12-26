#pragma once

// [v49h29] user 12/11 00:04 / 00:09: frame-time recorder for the split and its blood pool - to compare the DBF pools
// (Dynamic Bloodpool Framework, DBFLink.h) with the EBT impact pools on the user's own PC instead of guessing.
//
// How it measures: RE::GetSecondsSinceLastFrame() (the engine's real time of the last frame) is read once per frame on the
// main thread - from Splitter::Tick while it runs and from a light task of its own while the mod is idle, so the 1 s before a
// split is known too. A window opened by Begin() collects those frames for Debug.fFrameProbeSeconds (3 s) and logs one
// [Frame] line: average / worst frame, frames over 33 ms and 50 ms, the longest gap between two samples (a stall the frame
// sample could miss) and the same numbers for the 1 s before the window. The worker samples about every 16 ms, so above
// ~60 fps not every frame is read: the average is a sample average, the worst frame and the gap still catch a hitch.
namespace BSF::FrameProbe
{
	void Sample();                                // main thread, at most once per frame counts
	void Begin(std::string a_label);              // any thread: opens a window now
	std::string Status();                         // the last result, for the tester
}
