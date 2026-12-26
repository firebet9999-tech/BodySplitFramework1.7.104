#pragma once

// [14:55 user 14:16: upper half see-through again] frame-level view of the engine fade on the two halves.
//
// Evidence that led here (logs 14:13 / 14:24):
//  - #2 / #4 / #5 / #8 upper and #1 lower: the engine started fading the half 8.5 - 9.8 s after the split
//    (BSFadeNode currentFade 0.99, 15-16 lit shaders below alpha 1), and EVERY one of our ticks found it faded again.
//  - our KeepVisible reset runs from a 16 ms worker -> SKSE task, the game runs at 170-200 FPS (5-6 ms frames):
//    the engine had 2-3 frames between two resets, so most frames were drawn with the faded values.
//
// What this does (only for the 3D roots of active halves, every other fade node is untouched):
//  - BSFadeNode::OnVisible (vtable 0x34, the culling call right before the node's geometry is queued for drawing):
//    records the fade the engine left on the node, then puts it back to 1.0 BEFORE the original runs, so the frame is
//    drawn opaque; afterwards records whether the original itself lowered the fade again (fade stepped in the cull).
//  - BSFadeNode::UpdateSelectedDownwardPass (vtable 0x2D): records whether the update lowered the fade, and from where
//    it was called (return address as an offset into SkyrimSE.exe) - the engine path behind the fade.
// Reports are logged from the main-thread tick as "[FadeLock #id] ..." lines (start / over of each episode).
namespace BSF::FadeLock
{
	void Install();

	struct Slot
	{
		const RE::NiAVObject* root{ nullptr };
		std::uint32_t id{ 0 };
		int half{ 0 };  // 0 upper, 1 lower
		bool fadeIn{ false };  // newly placed copy in its first 3 s: fades in from ~0.4 by design - locked, not reported
	};

	// main thread, every tick: the roots to protect / watch (replaces the previous list)
	void Publish(const std::vector<Slot>& a_slots, bool a_lock);

	// main thread, every tick: writes the episode lines
	void Report();
}
