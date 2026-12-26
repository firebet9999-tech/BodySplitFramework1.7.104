#pragma once

// Organ spill after a split.
//
// Design (see 장기시스템_설계.md):
//  * every organ group is ONE havok object (moveable static) whose nif already contains the rigid bodies
//    and the constraints between them -> the anatomical links (oesophagus-stomach-intestines, trachea-lungs)
//    are authored, not simulated by hand.
//  * one or two bodies per group are "anchors" (node name contains "anchor"). Each tick the DLL pulls the
//    anchor towards the cut node of its half by setting its velocity (soft keyframe). The rest of the chain
//    hangs from it and falls out of the cavity under gravity.
//  * collision: every organ body is moved to a layer that collides with the world (ground, statics) but NOT
//    with actors / ragdolls, and all bodies of one spill share a system group so they never push each other
//    apart. During the first ticks speeds are clamped, so an initial overlap can never launch anything.
//  * a "bridge" group is anchored to BOTH halves (anchor A + anchor B); when the halves are farther apart
//    than its length it tears: anchor B is released and that end falls.
namespace BSF
{
	struct OrganDef
	{
		std::string id;
		RE::TESBoundObject* form{ nullptr };
		std::string half{ "upper" };      // upper / lower / bridge
		std::string anchorNode;           // node on the half (bridge: on the upper half)
		std::string anchorNode2;          // bridge only: node on the lower half
		RE::NiPoint3 offset{};            // spawn offset in the anchor node's local space (game units)
		float chance{ 100.0f };
		float releaseAfter{ 0.0f };       // seconds after which the anchor lets go (0 = never)
		float breakDistance{ 0.0f };      // bridge: tear when the anchors are farther apart than this
		std::vector<std::string> requiredIds;  // ids of groups that must have spawned (e.g. HeartLungs needs UpperViscera)
		float mesenteryLength{ 0.0f };    // bodies named "*tether*" may drift at most this far from their rest point (game units)
		float expelSpeed{ 0.0f };         // pressure release: speed pushed along the cut axis (game units / s)
		float expelTime{ 0.0f };          // seconds the push lasts (fades out)
		float expelAxis{ 1.0f };          // +1 / -1 along the anchor node's local Z axis
	};

	class OrganSystem
	{
	public:
		static OrganSystem& Get()
		{
			static OrganSystem s;
			return s;
		}

		void LoadDefinitions();  // after data loaded
		void OnSplit(RE::Actor* a_upper, RE::Actor* a_lower, std::uint32_t a_jobId);
		void Tick(float a_dt);
		void Clear();
		bool HasWork() const { return !_spills.empty(); }

	private:
		struct Body
		{
			RE::hkpRigidBody* rb{ nullptr };
			int anchor{ 0 };              // 0 = free, 1 = anchor A, 2 = anchor B
			bool tether{ false };         // mesentery: soft max-distance to its rest point
			RE::NiPoint3 local{};         // rest position in the anchor node's local space (game units)
			std::uint32_t filterInfo{ 0 };  // original filter from the nif (restored after the guard)
		};

		struct Spill
		{
			std::string id;
			RE::ObjectRefHandle ref;
			RE::ActorHandle actorA;
			RE::ActorHandle actorB;
			std::string nodeA;
			std::string nodeB;
			std::vector<Body> bodies;
			float age{ 0.0f };
			float releaseAfter{ 0.0f };
			float breakDistance{ 0.0f };
			float mesenteryLength{ 0.0f };
			float expelSpeed{ 0.0f };
			float expelTime{ 0.0f };
			float expelAxis{ 1.0f };
			bool filtersRestored{ false };
			bool releasedA{ false };
			bool releasedB{ false };
			bool prepared{ false };
			int guardTicks{ 0 };
			float lifetime{ 0.0f };
		};

		bool Prepare(Spill& a_spill);
		void Drive(Spill& a_spill, float a_dt);

		std::vector<OrganDef> _defs;
		std::vector<Spill> _spills;
		std::uint16_t _nextGroup{ 1 };
		std::mt19937 _rng{ std::random_device{}() };
	};
}
