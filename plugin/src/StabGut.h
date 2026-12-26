#pragma once

#include "WeakNi.h"

// [12/06 v45a] Deep stab (Settings [Stab]): the loops of OUR small / large intestine meshes that come out of the slit.
//
// The bowel meshes (BSF_Organ_SmallIntestine / 2 / LargeIntestine) are skinned to rope bones (BSF_SI_### / BSF_LI_###) placed along the
// gut. A stab keeps every rope bone at its bind place inside the body (it rides the trunk bone) except one run per gut next to the slit:
// those nodes are free (Verlet rope, exact segment lengths, a bend limit, gravity, the body's own skin, the floor) - the two pinned ends
// of the run sit inside, so the free run comes out of the slit as a loop and goes back in (anatomically: evisceration of a bowel loop
// through an abdominal wound). Inside the body a free node may only be in the slit's channel (lens footprint, reference skin space),
// the abdominal pressure pushes it outward there; outside, the skin (CPU-skinned body vertices with normals) and the floor hold it.

namespace BSF
{
	class StabGuts
	{
	public:
		static constexpr int kNear = 32;   // [v45b] skin samples kept per loop per substep (within 7.5 u)
		static StabGuts& Get()
		{
			static StabGuts s;
			return s;
		}

		struct Node
		{
			RE::NiPointer<RE::NiNode> node;
			std::string name;
			RE::NiPoint3 bind;            // template skin (body) space
			RE::NiPoint3 t0;              // bind tangent (template body space, unit)
			RE::NiPoint3 x, xp;           // world, Verlet
			RE::NiPoint3 xFrame;          // world at the end of the last frame (speed / sleep)
			RE::NiPoint3 pinPrev;         // pinned: world at the last frame (substep interpolation)
			RE::NiPoint3 sleepBody;       // free: body space while asleep
			RE::NiPoint3 vLast;           // [v45b] last substep's motion (kinetic damping)
			bool free{ false };
			int chain{ 0 };               // 0 small intestine, 1 large intestine
			int prev{ -1 }, next{ -1 };   // neighbours along the gut (indices into nodes)
			float r{ 1.0f };
			bool touch{ false };
			bool inside{ true };          // behind the skin (in the channel) this substep
			bool wasOut{ false };         // has been outside the skin once (never slips back into the wound)
			bool nearPin{ false };        // free node next to a pinned end: may stay deep inside (no lead into the channel)
			bool route{ false };          // [v47e] on the gut's way from a pinned end inside to the slit's mouth (per frame, see Step)
			// the skin samples nearest it (indices into skinW), refreshed per substep
			int sIdx[32]{};
			int sK{ 0 };
			// [v47c] probe (log only, no effect on the motion): what acted on this loop since the last probe line
			struct Meter
			{
				int rev{ 0 }, lip{ 0 }, skinOut{ 0 }, skinIn{ 0 }, clamp{ 0 }, deep{ 0 }, sweep{ 0 }, floor{ 0 }, flips{ 0 }, foot{ 0 }, iters{ 0 };
				float vmax{ 0.0f }, vsum{ 0.0f };
				int frames{ 0 };
				float hMin{ 1e9f }, hMax{ -1e9f }, dMin{ 1e9f }, dMax{ -1e9f };
			} m;
		};
		struct Edge { int a, b; float rest; };
		struct Bend { int a, c; float minD; };
		struct SkinBone { RE::NiPointer<RE::NiAVObject> node; RE::NiTransform s2b; };
		struct SkinSample { RE::NiPoint3 v, n; std::uint8_t b[4]{}; float w[4]{}; };

		struct Set
		{
			std::string name;
			RE::ActorHandle actor;
			WeakNi<RE::NiAVObject> root;   // [v49h27] identity only - Alive() checks it is the live 3D before Step reads it (WeakNi.h)
			RE::NiPointer<RE::NiAVObject> bodyBone;   // trunk bone: template body space <-> world
			RE::NiTransform s2b;                      // template body -> bodyBone (template bind)
			std::vector<Node> nodes;
			std::vector<Edge> edges;
			std::vector<Bend> bends;
			// [v45a] each free run with its two pinned ends (node indices along the gut) and its segments' rest lengths (built at Register)
			std::vector<std::vector<int>> runs;
			std::vector<std::vector<float>> runRest;   // runRest[run][k]: rest of segment k -> k + 1
			// the slit (reference skin space) and the trunk bone that carries it
			RE::NiPointer<RE::NiAVObject> slitBone;
			RE::NiTransform refToBone;
			float cx{ 0.0f }, cz{ 0.0f }, L{ 0.0f }, hw{ 0.0f }, full{ 2.5f }, tip{ 1.8f };   // [v45b] centre, half length, half width, lens shape
			bool horiz{ false };                       // [v45b] the slit runs across (u = x) or down (u = z)
			float depth{ 9.0f };                       // the wound's pocket depth below the outermost surface (the channel's bottom)
			std::vector<float> yFront;                // outermost surface's y along the slit's middle line, 16 samples u = -L..L
			RE::NiPoint3 mouth{}, out{ 0.0f, 1.0f, 0.0f };
			// the body's skin (reference skin space), CPU-skinned every frame
			std::vector<SkinBone> skinBones;
			std::vector<SkinSample> skin;
			std::vector<RE::NiPoint3> skinW, skinNW;
			// state
			float floorZ{ -1e9f };
			bool floorOk{ false };
			float floorAge{ 10.0f };
			float age{ 0.0f };
			bool started{ false };
			bool carried{ false };
			int waitTicks{ 2 };
			bool asleep{ false };
			float calm{ 0.0f };
			RE::NiPoint3 bodyPrev{};
			RE::NiPoint3 sleepPos{};
			RE::NiMatrix3 sleepRot{};
			bool haveBodyPrev{ false };
			// [v49 test build] plan B (Stab.bGutPlanB): the body's net speed over ~0.1 s, its rotation last frame, how long it has lain still
			struct BodyHist
			{
				float t;
				RE::NiPoint3 p;
				RE::NiMatrix3 r;
			};
			std::deque<BodyHist> bHist;
			float bLin{ 0.0f }, bAng{ 0.0f }, stillB{ 0.0f };
			RE::NiMatrix3 bodyRotPrev{};
			bool haveRotPrev{ false };
			int planBAttaches{ 0 }, planBLetGo{ 0 };
			int logs{ 0 };
			float logAt{ 0.5f };
			// meters since the last status line
			float maxStretch{ 1.0f };
			int contactsSkin{ 0 }, contactsFloor{ 0 }, clamps{ 0 }, deepProj{ 0 }, lipHolds{ 0 }, kdamps{ 0 };
			double ms{ 0.0 };
			int frames{ 0 }, sleeps{ 0 }, wakes{ 0 };
			// [v47c] probe (log only): 0.5 s lines for the first 12 s of a set (and 12 s after a re-apply carry-over)
			float probeAt{ 0.5f }, probeUntil{ 12.0f };
			int probeLines{ 0 };
			float probeVmax{ 0.0f }, probeBodyMove{ 0.0f }, probeSkinJit{ 0.0f }, probeCalmMax{ 0.0f };
			int probeSkinJitIdx{ -1 }, probeFrames{ 0 };
			std::vector<RE::NiPoint3> skinLocPrev;   // skin samples in the slit bone's frame last frame (does the skin itself tremble?)
		};

		void Register(Set&& a_set);
		void Tick(float a_dt);
		void Clear()
		{
			_sets.clear();
			_dropped.clear();
		}
		bool HasWork() const { return !_sets.empty(); }
		std::size_t Count() const { return _sets.size(); }
		std::string Status() const;   // tester line

	private:
		void Step(Set& a_s, float a_dt);
		bool Alive(const Set& a_s) const;
		struct Dropped
		{
			float t;
			Set s;
		};
		std::vector<Set> _sets;
		std::vector<Dropped> _dropped;
		float _clock{ 0.0f };
	};
}
