#pragma once

// [16:45 user] public SKSE messages of BodySplitFramework.dll, so optional add-ons can react without the core mod knowing them.
// The core only DISPATCHES (SKSE::MessagingInterface::Dispatch to every listener of "BodySplitFramework"); with no add-on
// installed nothing happens. Listen with SKSE::GetMessagingInterface()->RegisterListener("BodySplitFramework", cb) (at kPostLoad).
// First user: BodySplitFramework_OBodyRandom.dll (random OBody NG body for the tester's women - the user's modpack only).
namespace BSF::Messages
{
	inline constexpr const char* kSender = "BodySplitFramework";

	enum Type : std::uint32_t
	{
		kTesterWomanSpawned = 0x42534601,  // data: TesterActor - a female NPC the tester spawned (10-person battle fighter, hit-test victim)
		kCopySpawned = 0x42534602,         // data: CopyPair    - the lower-half copy of a split victim was just placed (before its 3D exists)
	};

	struct TesterActor
	{
		RE::FormID actor{ 0 };
		std::uint32_t battleId{ 0 };  // 0 = hit test
	};

	struct CopyPair
	{
		RE::FormID victim{ 0 };
		RE::FormID copy{ 0 };
		std::uint32_t splitId{ 0 };
	};

	inline void Dispatch(Type a_type, void* a_data, std::uint32_t a_size)
	{
		if (auto* m = SKSE::GetMessagingInterface()) {
			m->Dispatch(a_type, a_data, a_size, nullptr);
		}
	}
}
