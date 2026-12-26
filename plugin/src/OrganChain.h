#pragma once

#include "WeakNi.h"

// [v4 11/29 19:50] Intestine physics as spring LUMPS (replaces the v3 verlet rope - it uncoiled into a 2 m hose).
// [v5 11/29 20:20] user (v4 test): "fine, but it moves too neatly - small + large intestine look like ONE block". Log of that test:
//   every lump sat at its travel limit the whole time ("max travel so far 5.5 u" = maxIn 2 + maxOut 3.5 on all 9 splits) and every
//   rest depth was negative (the default cut runs at Spine1+0.6 -> Spine2, above the whole bowel), so the lumps were pinned on one
//   sphere each and moved rigidly with the trunk; the lumps also rested on spine bones of the HIDDEN side of the half (the upper
//   actor's invisible hips), so the bowel hung where the ghost legs were.
//   v5: 12 small-intestine lumps numbered along the gut + the colon lumps, loosely LINKED to their gut neighbours (slack 1.35x,
//   never closer than 0.55x), pushed apart from each other, per-lump random stiffness / damping / spill direction / tilt and a
//   random kick at the split, travel growing with how far the lump hangs out of the cut, rest places only on bones of the half's
//   OWN side (hidden-side spine bones are replaced by proxies under the nearest own-side bone).
//   Optional whole-organ lumps (BSF_ORG_*) for stomach / liver (+ gallbladder) / heart in the scenario where the bowel went to the
//   lower half (user 20:14, scenario 2).
#include <future>
#include <memory>

namespace BSF::Geo
{
	struct UterusShape;
}

namespace BSF
{
	class OrganChains
	{
	public:
		static OrganChains& Get()
		{
			static OrganChains s;
			return s;
		}

		// [11/30 18:20 perf] log 18:01: "organ ropes" 5.4 ms per tick with 9 splits although all ropes but one were asleep -
		// where does it go (read and reset by the [Perf] line)
		struct PerfStats
		{
			double ropesMs{ 0.0 }, awakeMs{ 0.0 }, chainsMs{ 0.0 }, guardMs{ 0.0 };
			std::uint64_t ropes{ 0 }, awake{ 0 }, nodesAwake{ 0 }, chains{ 0 }, guards{ 0 }, chainNodes{ 0 };
		};
		PerfStats& Perf() { return _perf; }
		static std::array<double, 14> RopeSolverMs();   // [v34h] edges, bends, tethers, loops, uterus, lane, cavity, wall, skin, floor, prestab, integrate, broadphase
		static std::array<double, 5> RopeSectionMs();   // [v34c] ms since the last call: setup, substep start, iterations, substep rest, after

		struct Lump
		{
			float freq{ 2.2f };     // Hz (randomised per lump)
			float zeta{ 0.3f };     // damping ratio (randomised per lump)
			float maxIn{ 2.0f };    // travel limit while the lump sits inside the half (u)
			float maxOut{ 14.0f };  // cap of the extra travel when it hangs out of the cut
			float spill{ 3.0f };    // push out of the opening for lumps near the cut
			bool forceSpill{ false };  // whole-organ lumps: always lean toward the opening
			// [12/01 15:10] user 15:03 (new organs get physics, the stomach stays closer to the upper half)
			float grav{ 1.0f };   // share of gravity on the spring (organs held by their own fascia / ligaments sag less)
			float soft{ 1.0f };   // random lean / swing / split kick scale (small organs inside the trunk: a jiggle, not a tumble)
			float sag{ 1.2f };    // forceSpill organs: sideways sag per u beyond the opening (was 1.2 for all)
		};
		// returns false for bones that are not lumps (they just follow their spine bone)
		static bool LumpFor(std::string_view a_bone, Lump& a_out);
		// gut order (links between neighbours): BSF_SI_C0..C11, BSF_LI_CEC, BSF_LI_TRR, BSF_LI_TRL, BSF_LI_SIG; -1 = none
		static int GutIndex(std::string_view a_bone);

		struct Node
		{
			RE::NiPointer<RE::NiNode> node;
			RE::NiPointer<RE::NiAVObject> ref;   // own-side spine bone this lump rests on
			RE::NiPoint3 offset;                 // rest position in that bone's space (bind)
			RE::NiMatrix3 rotOffset;             // skin -> bone rotation of that bone
			RE::NiPoint3 x, v, restPrev;         // world position, velocity, last rest position
			bool dynamic{ false };
			bool started{ false };
			Lump lump;
			float depth{ 0.0f };                 // rest depth inside the kept half at the split (u, < 0 = outside the cut)
			int gut{ -1 };
			// randomised at registration
			float freqMul{ 1.0f }, zeta{ 0.3f }, spillMul{ 1.0f };
			RE::NiPoint3 spillJitter, tiltAxis, kick;
			float tilt{ 0.0f };
			float outLatch{ 0.0f };              // [v34k] 0..1: how far it has come out (only grows) - hang / wall / tethers use it
			bool asleep{ false };                // [v34l] whole organ at rest on a still body: held in its bone's space
			float quietT{ 0.0f };
			RE::NiPoint3 sleepOff{}, lastFrameX{};
			RE::NiPoint3 sepOff{};               // [v34k-4] partners (collide / vena cava / omentum) move the spring's target, not the organ
		};

		struct Proxy
		{
			RE::NiPointer<RE::NiNode> node;      // stands in for a spine bone in an organ's skin
			RE::NiPointer<RE::NiAVObject> parent;
		};

		struct Guard;   // [v12 11/30] whole organ kept inside the half's own skin while the body moves (defined below)
		struct Chain
		{
			// [12/04 v34j diag] user 17:23: upper-half heart / stomach / liver shake ("덜덜덜"). Per frame, per whole-organ lump: its own
			// motion against its rest place, the rest place (ragdoll bone) itself, sign flips of the own motion, floor contacts, floor height
			struct Jit
			{
				std::vector<RE::NiPoint3> lastX, lastRest, lastRel, lastStep;
				std::vector<float> lastSwing;
				double sumSwing{ 0 };
				int nTeth{ 0 }, nLink{ 0 }, nColl{ 0 };   // [v34k diag] corrections applied in the window
				double cTeth{ 0 }, cLink{ 0 }, cColl{ 0 };   // their summed size (u)
				double sumX{ 0 }, sumRest{ 0 }, sumRel{ 0 };
				int frames{ 0 }, flips{ 0 }, floorHits{ 0 }, logs{ 0 };
				float floorMin{ 1e9f }, floorMax{ -1e9f }, t0{ -1.0f };
			} jit;
			int sleepLogs{ 0 };                  // [v34l]
			int organKey{ 0 };                   // [v34k] 0 unknown yet, -1 none, 1 heart, 2 liver, 3 stomach
			RE::NiPoint3 lastRest0{};            // [v34k] the organ's rest place last frame (partners read it)
			std::string name;
			RE::ActorHandle actor;
			WeakNi<RE::NiAVObject> root;   // [v49h27] the actor's 3D root, identity only - checked against Get3D() before every use (WeakNi.h)
			std::vector<RE::NiPointer<RE::NiAVObject>> floorBones;   // own-side trunk bones (floor estimate)
			RE::NiPointer<RE::NiAVObject> planeBone;                 // own-side bone the plane is stored in
			std::vector<Node> nodes;
			std::vector<Proxy> proxies;
			std::vector<std::pair<int, int>> links;   // gut neighbours inside this chain
			std::vector<float> linkRest;
			// cut plane in the space of planeBone; keepSign: + = the half's own side
			RE::NiPoint3 planeO, planeN;
			float keepSign{ 1.0f };
			bool hasPlane{ false };
			float age{ 0.0f };
			int logs{ 0 };
			float maxTravel{ 0.0f };
			float stillT{ 0.0f };      // [v32o] how long the half has lain still (Hollow.bOrganCalm)
			float vSmooth{ 0.0f };     // [v49d] plan B for the whole organs: the rest places' fastest speed, smoothed over ~0.05 s (Hollow.bOrganPlanB)
			int planBLogs{ 0 };
			// [12/04 v33v] the real ground under the organ (Hollow.bOrganRayFloor): last ray result, the chain age it was taken at
			float groundZ{ 0.0f };
			float groundAge{ -10.0f };
			bool groundOk{ false };
			int groundLogs{ 0 };
			bool calmLogged{ false };
			std::shared_ptr<Guard> guard;   // [v12] skin guard of a whole organ on proxies (no lumps)
		};


		// [v6 11/29 20:50] hanging bowel: one rope set per half (small + large intestine chain bones, see tools/export_organs_game.py
		// rope_rig). PBD with exact segment lengths + long range attachments (Kim, Chentanez, Mueller SCA 2012) so nothing stretches
		// ("cheese" in v5), node rotation follows the tube's tangent (round rings), small intestine tethered to the mesentery root
		// (depth 15-20 cm, Gray's), cavity containment on the half's own side, floor, self-repulsion. Anchors / roots that lie on the
		// hidden side of the cut are moved into the opening, so the bowel hangs from the opening rim.
		struct RopeNode
		{
			RE::NiPointer<RE::NiNode> node;
			std::string name;
			RE::NiPoint3 bind;          // skin (body) space
			RE::NiPoint3 x, xp;         // world, verlet
			float r{ 0.75f };
			bool anchored{ false };
			bool si{ false };            // [v9] small intestine (else colon)
			RE::NiPoint3 anchorBody;
			int prev{ -1 }, next{ -1 };
			float tear{ 0.0f };          // [v7] 0..1 on loops whose mesentery tore (pushed out first)
			bool touch{ false };         // [v7] touching floor / cavity wall / another loop this substep
			RE::NiPoint3 xs;             // [v7] displayed position (smoothed: hides solver tremble)
			// [v11 11/30] which side of the half's own wall: 3 not yet judged (starts inside), 0 beyond the cut plane, 1 inside the
			// wall, 2 came back in over the rim OUTSIDE the skin (spilled loop draping down the flank)
			std::uint8_t side{ 3 };
			// [v39] once this loop has come out of the half (side 0 / 2) its mesentery no longer holds it: it hangs on the gut alone
			// (Hollow.bBowelMesReleaseOut). Only ever set, never cleared - no limit that switches on and off with where the loop is.
			bool mesFree{ false };
		};
		// [v11 11/30] the half's own wall from the hollow cut's measured rings (body space): ring k at depth q[k] * depth below the
		// opening centre c0 along -out, centre cen[k], inner wall radius in[k][bin] and skin radius skin[k][bin] (0 = not measured)
		// round the axis, bins counted from u toward w (Contour2: 48)
		struct Wall
		{
			bool ok{ false };
			RE::NiPoint3 c0, out, u, w;
			float depth{ 0.0f };
			std::vector<float> q;
			std::vector<RE::NiPoint3> cen;
			std::vector<std::array<float, 48>> in, skin;
			std::vector<std::array<float, 48>> shell;   // [11/30 16:10] armour / clothes over the skin (empty = skin only)
		};
		// [v12 11/30 12:40 user: "상체 메쉬쪽에서 내부 매쉬가 뚫고 나오는 물리적 문제" - same treatment as the lower half] the organ fit
		// (v11) only checked the bind pose; a whole organ rides its spine bones rigidly while the skin around it blends between them,
		// so a lying / bent half could show the organ through the skin. Every frame: the organ's sampled vertices (skinned like the
		// game does, through the proxies) against the half's measured skin rings in an own trunk bone's space; an organ beyond
		// (skin - gap) is moved inward (up to kMaxShift) and only then shrunk round its centre (down to kMinScale), the best try kept;
		// it relaxes back to its fitted place when the skin gives room again.
		struct Guard
		{
			bool ok{ false };
			std::string name;
			struct Bone { RE::NiPointer<RE::NiAVObject> node; RE::NiTransform s2b; };
			struct Sample { RE::NiPoint3 v; std::uint8_t b[4]{}; float w[4]{}; };
			std::vector<Bone> bones;
			std::vector<Sample> samples;
			RE::NiPointer<RE::NiAVObject> wallBone;   // own trunk bone; the wall below is in its local space
			RE::NiPoint3 c0, out, u, w;
			float depth{ 0.0f };
			std::vector<float> q;
			std::vector<RE::NiPoint3> cen;
			std::vector<std::array<float, 48>> skin;   // [v49h] the INNER wall instead when 'inner' (Hollow.bOrganGuardInner)
			bool inner{ false };
			std::vector<float> allow;                   // [v49h] inner mode: how far past the wall each sample already lay at rest (u, >= 0)
			std::vector<RE::NiTransform> baseLocal;   // the proxies' own local (the correction is written on top each frame)
			RE::NiPoint3 d{};      // correction (wall-bone space)
			float s{ 1.0f };
			float worstSeen{ -1e9f };
			float maxShift{ 0.0f };
			float minScale{ 1.0f };
			int corrected{ 0 };    // frames with a correction
			float rawNow{ -1e9f }; // [12/01 23:35] how far the organ itself (no correction) reaches past the skin this frame (u)
			int logs{ 0 };
			float age{ 0.0f };
			// [v32p] check while it moves: worst left past the skin after the correction / raw, over 5 s windows (logged when > 0, and at 10/30/60 s)
			float winMax{ -1e9f };
			float winRaw{ -1e9f };
			float winT{ 0.0f };
			int winPast{ 0 };     // frames still past the skin after the correction
			int winFrames{ 0 };
			int winLogs{ 0 };
		};
		struct RopeSet
		{
			std::string name;
			RE::ActorHandle actor;
			WeakNi<RE::NiAVObject> root;   // [v49h27] the actor's 3D root, identity only - checked against Get3D() before every use (WeakNi.h)
			RE::NiPointer<RE::NiAVObject> bodyBone;   // own-side trunk bone: body space <-> world
			RE::NiTransform s2b;                      // skin -> bodyBone (template bind)
			std::vector<RE::NiPointer<RE::NiAVObject>> floorBones;
			// [v8b 11/29 23:05] limb bones of the half's own side + how far each lies above the ground at most (u). v8 log: a lower half
			// still standing on its legs had its floor from the pelvis (z 24.8 while the loops hung at 8.7) and a lying upper half had the
			// floor 3.3 u ABOVE its own anchors -> the floor pushed the bowel up into the body against the anchors: stretch x2.7..x7.5,
			// loops through the buttocks. The ground is the lowest of (trunk bone - 2.5, limb bone - its offset), never above an anchor.
			std::vector<std::pair<RE::NiPointer<RE::NiAVObject>, float>> limbFloor;
			// [v49h4 12/08] user photo 13:40 (an upper half held up in the air: its loops piled up in mid-air "as if on a floor"): the ground
			// was "lowest trunk / limb bone - offset", i.e. right under the body wherever the body is. The real ground under the rope now
			// (a ray from the main thread every 0.25 s, as the lumps have since v33v); the bone estimate only when the ray finds nothing
			float groundZ{ 0.0f };
			bool groundOk{ false };
			float groundAge{ -10.0f };
			int groundLogs{ 0 };
			// [12/04 v34d] stepping off the frame (Hollow.bRopeAsync): everything the step reads from the scene is copied here on
			// the main thread, the step itself (a worker) touches no scene object, and its bone transforms wait in out* until the
			// main thread writes them to the bones at the start of the next frame.
			struct Snap
			{
				bool on{ false };
				RE::NiTransform bodyWorld, rootWorld;
				std::vector<float> floorZ, limbZ;            // 1e9 = no such bone
				std::vector<RE::NiTransform> probeWorld;     // skin probe bones
				bool haveUterus{ false };
				std::shared_ptr<Geo::UterusShape> us;
				bool held{ false };
			};
			Snap snap;
			std::vector<RE::NiTransform> outLocal;
			bool outReady{ false };
			double stepMs{ 0.0 };
			bool stepAwake{ false };
			RE::NiPoint3 planeO, planeN;              // body space
			float keepSign{ 1.0f };
			bool hasPlane{ false };
			Wall wall;                                // [v11] skin wall (two-sided)
			bool cupUp{ false };                      // [v32m] the opening faces up (half standing like a cup): overflow drapes over the rim
			int cupFlips{ 0 };
			int dbgOut{ 0 }, dbgOutIn{ 0 };            // [v32m diag] nodes under the opening beyond the skin radius (of them classed inside)
			float dbgOutDeep{ 0.0f };                  // deepest of those below the opening (u)
			float dbgRimLowZ{ 0.0f };                  // [v32m b] world z of the rim's lowest point (cup only)
			// [v33a] constraint fight meter (user 05:25: find WHY the organs wriggle, no freezing): while the body is still, how far each
			// constraint moves the nodes, how much of it the others undo (opposing pairs) and how many nodes hit the speed clamp
			std::vector<float> fNode;                    // [v33c] per node: edges <-> contacts motion undone (top list in the log)
			std::vector<std::vector<int>> near2;         // [v33c] nodes within 2 hops along the edge graph (incl. the ileocaecal junction)
			bool restChecked{ false };
			// [v33f] edges <-> wall split by the wall's parts (0 cup leash, 1 cut face, 2 inner wall, 3 outer wall, 4 rim lift of a
			// straddling edge) and per node (top list with the node's side / depth / distance to the skin)
			float fWallOpp[6]{};
			float fWallMag[6]{};
			std::vector<float> fNodeW;
			std::vector<std::array<float, 6>> fNodeWB;   // [v33h] part 5 = real skin
			int fRimLift{ 0 }, fStraddle{ 0 };
			float fMag[13]{};
			float fOpp[13][13]{};
			float fNet{ 0.0f }, fSum{ 0.0f }, fKE{ 0.0f }, fDampKE{ 0.0f }, fLogAt{ 0.0f };
			int fSteps{ 0 }, fClamp{ 0 }, fNodeSteps{ 0 };
			float dbgUp[10]{};                          // [v32s c] upward world-z push on loops beside the rim, per solver (since the last log)
			int dbgOverN{ 0 };                           // node-steps counted
			int dbgHoldIn{ 0 }, dbgHoldOut{ 0 };       // [v32s] opening-band hold: nodes held inside the rim footprint / let fall outside it (since the last log)
			bool upper{ true };
			bool sagittal{ false };                     // [v49h17] sagittal half: no duodenum on it - BSF_SI_000 stays the anchor
			std::vector<RopeNode> nodes;
			struct Edge { int a, b; float rest; };
			struct Bend { int a, c; float minD; };
			struct Lra { int j, a; float d; };
			struct Teth { int j; RE::NiPoint3 rootBody; float L; };
			std::vector<Edge> edges;
			std::vector<Bend> bends;
			std::vector<Lra> lras;
			std::vector<Teth> teths;
			float age{ 0.0f };
			int logs{ 0 };
			float maxStretch{ 1.0f };
			bool started{ false };
			// [v7 11/29 21:20] stability (user video 21:06/21:07 + log: worst stretch x1.4..x3.0, bowel kept wriggling on the floor)
			RE::NiPoint3 bodyPrev;      // body bone position last tick (inertia transfer / teleport shift)
			float hPrev{ 0.0f };        // last substep (time-corrected Verlet)
			// [+ v33g] real-skin probe (user 08:04: 'is the cause you named really it? check it with logs and data'): the half's own body
			// mesh, CPU-skinned through its bones like the organ guard - the rope's drawn tubes measured against the REAL skin (nearest
			// skin vertex + its normal), not against the measured rings / the cavity table the constraints use
			struct SkinProbe
			{
				struct Bone { RE::NiPointer<RE::NiAVObject> node; RE::NiTransform s2b; };
				struct S { RE::NiPoint3 v, n; std::uint8_t b[4]{}; float w[4]{}; };
				std::vector<Bone> bones;
				std::vector<S> s;
				std::string shape;
				float logAt{ 2.0f };
				int logs{ 0 };
			};
			std::shared_ptr<SkinProbe> skinProbe;
			float floorF{ -1e9f };      // filtered floor
			int waitTicks{ 2 };         // let a freshly placed copy settle before simulating
			int sleeping{ 0 };
			// [v8 11/29 22:30] island sleep (PhysX wake counter 0.4 s / Box2D b2_timeToSleep 0.5 s): the whole rope freezes in body
			// space once 95 % of its loops move < 4 u/s for 0.5 s, wakes when the body is moved / hit
			RE::NiMatrix3 bodyRotPrev;
			bool haveRotPrev{ false };
			bool asleep{ false };
			float calm{ 0.0f };
			int sleeps{ 0 };
			// [11/30 16:20 perf] the [Perf] log: 8 settled splits still cost 1.88 ms of ropes per tick - ropes stay awake. Status line
			// every 10 s (why awake), wake count, and a stall sleep: a rope trembling in place (p95 under fRopeStallP95 while its body
			// lies still) long after the split goes to sleep too
			int wakes{ 0 }, stallSleeps{ 0 };
			float stall{ 0.0f }, p95{ 0.0f }, statT{ 0.0f };
			std::vector<RE::NiPoint3> sleepBody;
			RE::NiPoint3 sleepPos;      // [v34r] body bone where the rope fell asleep (net-motion wake, Hollow.fBowelWakeNet)
			RE::NiMatrix3 sleepRot;
			float followT{ 0.0f };      // [v34r] follow meter while held / dragged (1 line a second)
			int followLogs{ 0 };
			float followBody{ 0.0f }, followOut{ 0.0f }, followIn{ 0.0f };
			int followN{ 0 }, followOutN{ 0 }, followInN{ 0 };
			float lastBodyMove{ 0.0f }; // [v8c] body bone travel last tick (log)
			bool carried{ false };      // state taken over from the previous copy of this half (cut re-applied)
			// [12/01 23:20] user 23:07 idea 2: the loops still inside the lower half lie on the opened uterus and sink into the room its
			// contraction leaves (GeometrySplit UterusShape)
			float uterusS{ 1.0f };
			// [v32o] rest freeze (Hollow.bBowelRestFreeze): how long the body has lain still, the uterus size when it froze, count
			float stillT{ 0.0f };
			float calmT{ 0.0f };     // [v32o] time with the calm damping on (age >= fBowelRestAfter, body still)
			float uterusAtSleep{ -1.0f };
			int restFreezes{ 0 };
			int mesFreed{ 0 };              // [v39] loops whose mesentery let go (they came out)
			std::uint64_t dbgInel{ 0 };     // [v39] node-substeps whose boundary-made speed was taken out (since the last status line)
			int uterusLogs{ 0 };
			float uterusLogT{ 0.0f };
			// [v49 test build] plan B (Hollow.bBowelPlanB): body bone speed smoothed over ~0.05 s (u/s, deg/s - the same at any frame rate),
			// how often the gut was attached to the body / let go with its speed
			float bLin{ 0.0f }, bAng{ 0.0f };
			int planBAttaches{ 0 }, planBLetGo{ 0 };
			struct BodyHist
			{
				float t;
				RE::NiPoint3 p;
				RE::NiMatrix3 r;
			};
			std::deque<BodyHist> bHist;   // the body bone over the last ~0.1 s: net speed, so a lying corpse's jitter (+-0.15 u a tick) does not count
		};
		// builds edges / anchors / tethers from the nodes (names carry index + role) and registers the set
		void RegisterRope(RopeSet&& a_set);
		// [v49h30] the bowel ropes of an actor taken out of the solver (live and recently dropped copies) - GeometrySplit DropOrgans
		// gives them free nodes of their own for the PDA drop
		std::vector<RopeSet> TakeRopes(RE::FormID a_actor);
		void Register(Chain&& a_chain);
		void Tick(float a_dt);
		// [v49h38] user 12/13 16:29 (split corpses came back whole after a load; organs: "laid where they were"): every rope's loops in its
		// half's own body space (the space its sleep already uses) and every chain lump in its own bone's space go into the co-save ('ORGS').
		// After the load the halves are cut again (Splitter TickRestores); a rope / chain registered under the same name (the actor's FormID
		// taken through ResolveFormID) starts from those places - asleep, no spill push, no split kick - instead of from inside the body.
		void WriteSave(SKSE::SerializationInterface* a_intfc);
		void ReadSave(SKSE::SerializationInterface* a_intfc, std::uint32_t a_version);
		void ClearCarry()
		{
			_carryRopes.clear();
			_carryChains.clear();
		}
		std::size_t CarryCount() const { return _carryRopes.size() + _carryChains.size(); }
		void Clear()
		{
			_chains.clear();
			_ropes.clear();
			_droppedRopes.clear();
			_droppedChains.clear();
		}
		std::size_t Count() const { return _chains.size() + _ropes.size(); }
		// [v49h44] anything still to tick / let go (the dropped states wait 2 s for a re-applied cut and hold the actor until then)
		bool HasWork() const { return !_chains.empty() || !_ropes.empty() || !_droppedRopes.empty() || !_droppedChains.empty(); }
		// [12/03 v33p] where an actor's cut opening points in the world (unit vector; z near 1 = the half stands like a cup) -
		// the very direction the bowel's "opening UP (cup)" test uses. false = no bowel rope with a measured wall for that actor.
		bool OpeningDir(RE::FormID a_actor, RE::NiPoint3& a_dir) const;
		// [12/01 23:35] the largest uncorrected reach past the skin (u) of an actor's guarded organs whose name holds a_organ
		// (-1e9 = none). The lower half's belly stops falling where the opened uterus would come through it.
		float GuardOverflow(RE::FormID a_actor, std::string_view a_organ) const
		{
			float best = -1e9f;
			for (const auto& c : _chains) {
				if (!c.guard || !c.guard->ok || c.name.find(a_organ) == std::string::npos) continue;
				auto a = c.actor.get();
				if (a && a->GetFormID() == a_actor) best = std::max(best, c.guard->rawNow);
			}
			return best;
		}

		// [12/02 08:05] user 07:47: the uterus gives way to the bowel (design compromise). World position + radius of every loop of
		// the actor's rope on that half that is still inside it (side 1 / not judged yet) - the live set, else one dropped < 2 s ago
		// (a re-cut drops the old copy while the new cut is being made). false = no such rope.
		bool RopeInside(RE::FormID a_actor, bool a_upper, std::vector<std::pair<RE::NiPoint3, float>>& a_out) const;
		// [12/02 v32e] lower half, uterus + bowel: body-space y of the line between them at height a_z (the cavity's back wall + Hollow.fBowelLaneRoom)
		static float LaneY(float a_z);

	private:
		PerfStats _perf;
		void TickRope(RopeSet& a_r, float a_dt);
		std::vector<Chain> _chains;
		bool _ropeHeldLogged{ false };   // [v34o]
		std::vector<RopeSet> _ropes;
		std::future<void> _ropeBatch;   // [v34d] the rope steps of the last frame, still running or done
		void JoinRopes();               // waits for them and writes their bone transforms (main thread)
		void FillSnap(RopeSet& a_r);
		void RopeGround(RopeSet& a_r, float a_dt);   // [v49h4] the real ground under the loops (main thread)
		// [v8 11/29 22:30] the cut is re-applied several times right after a split and whenever a blood decal / equipment changes the
		// 3D (log 21:34-21:43: "registered" -> "dropped after 0.2s" up to 3x per split, and again 5 min later on a lying corpse);
		// every re-registration restarted the bowel from the bind pose INSIDE the body -> it never spilled / vanished. Dropped sets
		// are kept here for a moment so the next copy of the same half takes over their state.
		struct Dropped
		{
			float t;
			RopeSet r;
		};
		struct DroppedChain
		{
			float t;
			Chain c;
		};
		std::vector<Dropped> _droppedRopes;
		std::vector<DroppedChain> _droppedChains;
		// [v49h38] organ places read from the co-save, by rope / chain name (see WriteSave)
		struct CarryRope
		{
			struct N
			{
				std::string name;
				RE::NiPoint3 body, anchorBody;
				float tear{ 0.0f };
				std::uint8_t side{ 3 };
				bool anchored{ false }, mesFree{ false };
			};
			struct T
			{
				std::uint32_t j;
				RE::NiPoint3 root;
				float L;
			};
			struct La
			{
				std::uint32_t j, a;
				float d;
			};
			std::vector<N> nodes;
			std::vector<T> teths;
			std::vector<La> lras;
			float age{ 0.0f };
			int mesFreed{ 0 };
		};
		struct CarryChain
		{
			struct N
			{
				std::string bone;
				RE::NiPoint3 off, sepOff;
				float outLatch{ 0.0f };
			};
			std::vector<N> nodes;
			float age{ 0.0f }, stillT{ 0.0f };
			bool calmLogged{ false };
		};
		std::unordered_map<std::string, CarryRope> _carryRopes;
		std::unordered_map<std::string, CarryChain> _carryChains;
		bool TakeCarry(RopeSet& a_r);
		bool TakeCarry(Chain& a_c);
		float _clock{ 0.0f };
	};
}
