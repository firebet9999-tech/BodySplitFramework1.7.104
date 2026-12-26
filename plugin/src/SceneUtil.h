#pragma once

// Low-level helpers that touch engine structures (3D nodes, Havok bodies).
// Every function here works on ONE actor's own 3D only - nothing shared between actors is modified.

#include "WeakNi.h"

namespace BSF::SceneUtil
{
	// [v34t] save-load generation (+1 at kPreLoadGame / kNewGame). A deferred delete (Disable now, SetDelete 3 s later on a detached
	// timer) looked its ref up again by FormID - after a load the FF ids are handed out anew, so a timer that outlived the load could
	// SetDelete an unrelated reference of the new session. 10:09 crash (crash_v34d: load right after a battle, hdtSMP tearing down a
	// skeleton whose actor - temp base FF002637 - was already deleted) is not proven to be this; the timers now never cross a load.
	inline std::atomic<std::uint32_t> g_loadGeneration{ 0 };

	// ---- Physics split (v0.5)
	// Each half is ONE actor with a full skeleton ragdoll. To make it a real, independent half:
	//  1. every Havok constraint that joins a hidden body to a visible body is taken out of the world
	//     (the joint at the cut is gone -> the visible half is a free ragdoll of its own),
	//  2. the hidden island (now unattached) is made inert: no collision, no gravity, no velocity,
	//  3. optionally the visible bodies join another actor's collision group (the two halves of one body
	//     do not push each other apart at the cut, exactly like one actor's own ragdoll parts).
	// Everything changed is recorded so it can be put back exactly (save load, copy removal).
	struct RagdollBackup
	{
		struct Entry
		{
			RE::NiPointer<RE::NiAVObject> node;
			RE::hkpRigidBody* body{ nullptr };  // identity check only - never dereferenced unless it is still the node's body
			bool hidden{ false };
			std::uint32_t filter{ 0 };          // original collisionFilterInfo (layer bits 0-6, group bits 16-31)
			float gravity{ 1.0f };
			float linDamp{ 0.0f };
			float angDamp{ 0.0f };
			bool massScaled{ false };
			float invMass[4]{};  // original motion.inertiaAndMassInv
			bool keyMass{ false };  // [v32k] made light by StartKeyframe (put back by StopKeyframe / Restore)
			float keyInv[4]{};      // [v49h48] the inverse mass / inertia StartKeyframe (or KeepKeyMass) wrote - an engine reset shows as a change
		};
		WeakNi<RE::NiAVObject> root;   // [v49h27] identity only (never dereferenced) - see WeakNi.h
		RE::bhkWorld* world{ nullptr };
		std::vector<Entry> entries;                       // parents first
		struct Severed
		{
			RE::NiPointer<RE::NiObject> constraint;  // bhkConstraint taken out of the world
			std::vector<std::pair<RE::NiPointer<RE::NiAVObject>, RE::bhkRigidBody*>> lists;  // bodies whose constraint list held it
		};
		std::vector<Severed> severed;
		std::uint32_t forcedGroup{ 0 };                    // group given to the visible bodies (0 = unchanged)
		bool guardJoints{ false };                         // re-cut joints the engine adds back (Physics.iJointMode 2)
		// [12/02 v32e] the half came to rest: its hidden remnant collides with nothing, has no gravity and a high damping - it can no
		// longer hold the visible half up (flight CSV 10:26: hidden pelvis z 22 on a raised knee, visible Spine1 z 22, head 15)
		bool ghost{ false };
		float ghostDamping{ 4.0f };
		// [12/02 v32f] hard keyframe of the hidden remnant (Physics.bHiddenKeyframe): every hidden body follows its pose RELATIVE to the
		// visible body at the cut (anchor) as it was at the split, driven by velocities that reach that pose in one step (the idea of
		// Havok's hkpKeyFrameUtility::applyHardKeyFrame). Its joints stay at rest -> it puts no force or torque on the visible half.
		RE::hkpRigidBody* anchor{ nullptr };
		int anchorIdx{ -1 };
		bool keyframe{ false };
		struct KeyRel
		{
			bool ok{ false };
			float r[9]{};   // anchor^-1 * body rotation (row-major)
			float p[3]{};   // body position in the anchor's frame (havok units)
		};
		std::vector<KeyRel> keyRel;   // per entry
		float runawayFor{ 0.0f };     // [v32k] seconds the anchor has risen faster than Physics.fKeyframeRunawayUp
		float gapFor{ 0.0f };         // [v32p] seconds the remnant has been further than Physics.fKeyframeGapGuard from its target
		float keyMassDiv{ 1.0f };     // [v32k] mass divisor applied by StartKeyframe
		float sevMassDiv{ 1.0f };     // [v49h48] Physics.fHiddenMassDivisor applied by SeverRagdoll (1 = none)
		// [12/02 v32r] user 23:12 (video 23:00: the upper half flew about on its own for 20 s, through the arena floor to z -1709).
		// Log: keyframe on -> the upper half moved 1-8 u EVERY tick for 23 s (the hidden root / pelvis faster than the visible spine:
		// they led), the moment the runaway guard dropped the keyframe (+23.0 s) it came to rest in 2 s and froze at +27.5 s. A body whose
		// velocity is overwritten each step while jointed to a dynamic body is a velocity motor: every step the joint's reaction lands on
		// the visible half only (the remnant's own share is thrown away by the next overwrite) - momentum is added each step, not
		// conserved. Passive remnant: same light (mass / fHiddenKeyframeMassDivisor), non-colliding, gravity-free remnant, but its velocity
		// is never written - only damped (fKeyframePassiveDamping). Joint forces stay internal -> no self-propulsion.
		bool keyPassive{ false };
		bool grabSeen{ false };   // [v34o] the player has held this half while its passive tail stayed on (logged once)
		float keyDamping{ 4.0f };
		// [v32r] drift metric / guard: horizontal travel of the visible anchor
		bool driftOk{ false };
		float driftLast[3]{};
		float driftTravel{ 0.0f };    // game units since the metric started
		float driftSpeed{ 0.0f };     // game units/s, last frame (horizontal)
		float driftFor{ 0.0f };       // seconds above Physics.fKeyframeDriftSpeed
		float driftMax{ 0.0f };       // highest horizontal speed seen
		bool Empty() const { return entries.empty() && severed.empty(); }
	};

	struct SeverInfo
	{
		int bodies{ 0 };
		int hidden{ 0 };
		int severed{ 0 };          // boundary constraints removed from the world
		int boundaryFound{ 0 };    // boundary constraints seen (in or out of the world)
		int layerDirect{ 0 };      // bodies whose layer had to be written directly (game setter did not stick)
		int unlisted{ 0 };         // list entries removed (so the engine cannot add the joint back from the body's list)
		int rejoinedBySetter{ 0 }; // joints the layer setter put back (re-cut at once)
		std::string colliding;     // hidden bodies still colliding after everything
		std::string sharedVisible; // [v49h47] hidden-side nodes whose body a visible node also carries (kept visible)
		std::string text;
	};

	// a_keepUpper: true = bodies under a_upperRoot stay (victim / upper half), false = the rest stays (copy / lower half)
	// a_hiddenMassDivisor: the hidden island is made this many times lighter (the engine re-attaches the cut joint every frame,
	// so the island must be a weightless, non-colliding remnant that cannot hold or drag the visible half)
	// a_jointMode: 0 = the joint at the cut stays (the engine adds it back every frame anyway; the light weightless hidden
	// remnant then cannot hold or drag the visible half), 1 = cut once, 2 = cut and keep re-cutting (experimental - the
	// engine's re-add and our re-cut fight each other and can launch the halves)
	SeverInfo SeverRagdoll(RE::NiAVObject* a_root, const std::string& a_upperRoot, bool a_keepUpper, RE::bhkWorld* a_world,
		std::uint32_t a_forceGroup, float a_hiddenMassDivisor, int a_jointMode, RagdollBackup& a_backup);

	// Re-applies the split (some engine code resets layers): constraints out of the world, hidden island inert,
	// forced group. Returns a short text of what had to be fixed ("" = nothing).
	std::string GuardRagdoll(RagdollBackup& a_backup, RE::NiAVObject* a_currentRoot);
	std::string GuardHidden(RagdollBackup& a_backup, RE::NiAVObject* a_currentRoot);   // [v49h47] hidden remnant only
	// [v49h49h] the hidden remnant's gravity / damping as EnforceSplit (MakeInert) set them - an engine reset of the ragdoll gives them
	// back (with the mass, which KeepKeyMass keeps); returns how many bodies were set again, a_names: what the engine had put there
	int KeepInert(RagdollBackup& a_backup, RE::NiAVObject* a_currentRoot, std::string* a_names);
	// [v49h49i] the hidden remnant moves with the cut's visible body (its linear / angular velocity); returns the fastest hidden body
	// before (u/s, -1 = nothing done) and, in a_who, its name
	float StillHidden(RagdollBackup& a_backup, RE::NiAVObject* a_currentRoot, std::string* a_who);

	// Velocity added to every visible body of the half (Havok units/s) - gentle separation at the cut.
	void AddVisibleVelocity(RagdollBackup& a_backup, const RE::NiPoint3& a_dv);
	// [+ 11/30 12:20] whole-half helpers for pushing the halves apart (game units, once per rigid body - Root and COM share one)
	// mass-weighted centre of the visible bodies; false = none. a_keyframed (optional) = visible bodies that are keyframed / fixed
	bool VisibleCenter(RagdollBackup& a_backup, RE::NiAVObject* a_currentRoot, RE::NiPoint3& a_out, int* a_keyframed = nullptr);
	// adds a_dvUps (game units/s) to every dynamic visible body; returns bodies changed (keyframed / fixed ones cannot take it)
	int AddVisibleVelocityUps(RagdollBackup& a_backup, RE::NiAVObject* a_currentRoot, const RE::NiPoint3& a_dvUps);
	// [+ 11/30 12:55] horizontal velocity of every dynamic visible body x a_factor (halves sliding too far apart)
	int ScaleVisibleHorizontal(RagdollBackup& a_backup, RE::NiAVObject* a_currentRoot, float a_factor);
	int NudgeNodes(RE::NiAVObject* a_root, const std::vector<std::string>& a_names, const RE::NiPoint3& a_dv, float a_spin);  // [+ v0.9] inspection
	int PushBodies(RE::NiAVObject* a_root, const std::vector<std::string>& a_names, const RE::NiPoint3& a_dvUps, const RE::NiPoint3& a_spin);  // [+ 12/01] wakes them

	// [diagnostics 2026-11-25] flight recorder: one line per frame - every ragdoll body of the half with
	// hidden(h)/visible(v), still-ours, collision layer, speed (game units/s) and height. a_maxVisSpeed / a_maxHidSpeed
	// return the fastest visible / hidden body (launch detection).
	std::string Snapshot(RagdollBackup& a_backup, float& a_maxVisSpeed, float& a_maxHidSpeed);

	// [fix 2026-11-25] the hidden remnant must never run away: a hidden body faster than a_maxSpeed (game units/s) gets the
	// visible bodies' average velocity and no spin. Invisible and non-colliding, so this never shows. Returns bodies calmed.
	int ClampHidden(RagdollBackup& a_backup, RE::NiAVObject* a_currentRoot, float a_maxSpeed);
	// [12/02 v32e] the fastest visible body of the half (game units/s), -1 = nothing to read
	float VisibleMaxSpeed(RagdollBackup& a_backup, RE::NiAVObject* a_currentRoot);
	// [12/02 v32e] hidden remnant -> ghost (no collision, no gravity, damping a_damping); returns the hidden bodies changed
	int GhostHidden(RagdollBackup& a_backup, RE::NiAVObject* a_currentRoot, float a_damping);
	// [12/02 v32f] start / run the hidden remnant's hard keyframe (see RagdollBackup::keyframe). Start: captures the relative poses,
	// makes the remnant non-colliding, weightless, undamped; returns the bodies captured (0 = no anchor). Run: once per frame.
	// [v32k] a_massDivisor: the remnant is made this many times lighter while keyframed (test 10: at full mass the keyframed legs
	// and the joint at the cut fed each other and threw the upper half to z 1096 at 700-1450 u/s)
	int StartKeyframe(RagdollBackup& a_backup, float a_massDivisor = 1.0f, bool a_passive = false, float a_passiveDamping = 4.0f);
	// [v32r] world position (game units) of the visible body at the cut (the keyframe anchor); false if gone
	bool AnchorPos(RagdollBackup& a_backup, RE::NiAVObject* a_currentRoot, float a_out[3]);
	// [v49h48] user 23:18 (+ photos 22:43): after a save load the upper half rests propped on its cut, head raised. [Posture] 23:13-23:15:
	// before the load every upper remnant weighed 0.5-2.6 (mass / 50) and every upper half lay flat (head on the floor, elevation -8..+5
	// deg); after the load 5 of 9 remnants weighed 102-122 - their full mass, twice the visible half's 57 - and exactly those 5 rested
	// with the head 12-27 u up (elevation 13-39 deg). [Trace] 23:15:32: StartKeyframe made them light at the preparation (split #2 'NPC R
	// Calf' 1/mass 11.1), 0.2 s later the engine had put the body's own mass back (1/mass 0.111) - the load's ragdoll setup finishes after
	// our first tick. A gravity-free, damped 120 kg tail on the cut joint holds the torso like a roly-poly. While the keyframe is on, a
	// hidden body whose inverse mass is no longer what we wrote (or one skipped at the start: 1/mass 0 then) takes the engine's value as its
	// own mass and is made light again. Returns the bodies fixed; a_names gets their names.
	// [v49h48d] a_twin / a_twinRoot: the other half - its visible bodies give each bone's real mass (a value already light is adopted,
	// one far lighter than mass / divisor is brought back up)
	int KeepKeyMass(RagdollBackup& a_backup, RE::NiAVObject* a_currentRoot, RagdollBackup* a_twin = nullptr, RE::NiAVObject* a_twinRoot = nullptr,
		std::string* a_names = nullptr);
	// [v32k] ends the keyframe (runaway guard): original masses back, the remnant becomes the normal hidden part again
	void StopKeyframe(RagdollBackup& a_backup);
	// [v32k] the anchor's (visible body at the cut) upward speed in game units/s (-1e9 = no anchor)
	float AnchorUpSpeed(RagdollBackup& a_backup, RE::NiAVObject* a_currentRoot);
	int KeyframeHidden(RagdollBackup& a_backup, RE::NiAVObject* a_currentRoot, float a_dt, float& a_worstGap);
	std::string VisibleBodyReport(RagdollBackup& a_backup, RE::NiAVObject* a_currentRoot);   // [v49h48e] diagnostic
	std::string LiveConstraintReport(RagdollBackup& a_backup, RE::NiAVObject* a_currentRoot, RagdollBackup* a_twin);   // [v49h48h] diagnostic
	std::string NodeVsBodyReport(RagdollBackup& a_backup, RE::NiAVObject* a_currentRoot);   // [v49h48h] diagnostic
	std::string HiddenGapReport(RagdollBackup& a_backup, RE::NiAVObject* a_currentRoot, float& a_worst);   // [v49h47] diagnostic
	void SetHiddenTuning(float a_damping, float a_gravity);  // [v0.7] damping < 0 = the body's own, gravity x original
	// [v0.7] picks the hidden remnant's layer from the game's collision matrix (world only); a_forced >= 0 = that layer
	std::string PickHiddenLayer(int a_forced, int a_organLayer);
	std::uint32_t HiddenLayer();
	// [v0.7] Dismembering-Framework-style impulse on the visible bodies next to the cut ("name:weight,..."), sized so they
	// change speed by a_dv (game units/s). Returns a log line.
	std::string ApplyCutKick(RagdollBackup& a_backup, RE::NiAVObject* a_currentRoot, const std::string& a_spec, const RE::NiPoint3& a_dv);

	// [12/04 v33w] user 03:03 (drawing): "the attack comes in at the waist along the red arrow; the upper half turns one way,
	// the lower half the other, both carried along the blow - the impact has to follow the attack's direction AND position.
	// Velocities handed out by hand cannot cope with that." One piece (the visible, dynamic bodies of a_backup - or, a_backup
	// null / empty, every ragdoll body under a_root: the whole, uncut body) answers ONE impulse at ONE world point the way a
	// free rigid body does:  dv = J / M,  dw = I^-1 (r x J)  with r = point - centre of mass, I = the piece's inertia about
	// that centre (its bodies as point masses + a small own share). Every body gets v += dv + dw x (x - centre), w += dw:
	// nothing inside the piece is stretched, the turn comes from where the blow lands. Written through the game's own
	// bhkRigidBody setters (they wake the bodies). Limits: lever arm, spin, speed per body.
	struct RigidHit
	{
		bool ok{ false };
		int bodies{ 0 };
		float mass{ 0.0f };        // kg
		RE::NiPoint3 centre{};     // game units
		RE::NiPoint3 dv{};         // game units / s of the centre of mass
		RE::NiPoint3 dw{};         // rad / s
		float lever{ 0.0f };       // game units, after the limit
		float leverAsked{ 0.0f };
		float fastest{ 0.0f };     // game units / s, the fastest body's change
		std::string text;
		std::string masses;        // "Pelv 40.0, LThg 9.1, ..." (game 03:47: one lower half weighed 40.0 kg, the others 76.2)
	};
	// a_lever: where the blow counts on the piece.
	//   0 = at the point itself.
	//   1 = only the height of the point above / below the centre (a point that is not a real contact: the anchor bone).
	//   2 = along the piece's long axis a_axis (world, unit): the point is moved onto the line through the centre of mass
	//       along that axis, and not past the piece's own ends. A blade goes THROUGH the trunk and an arrow stops inside it -
	//       the skin point where the contact was reported is not where the blow's momentum acts. Games 03:42 / 03:51: the
	//       skin point 21 u beside the spine gave the whole body 9.3 rad/s, mostly about its own long axis (a spinning top,
	//       not the fall of the user's drawing); a bite at the ankle counted 89 u away from the UPPER half's centre.
	RigidHit ApplyRigidImpulse(RagdollBackup* a_backup, RE::NiAVObject* a_root, const RE::NiPoint3& a_point, const RE::NiPoint3& a_impulseHk, float a_maxLever,
		float a_maxSpin, float a_maxSpeed, int a_lever = 0, const RE::NiPoint3* a_axis = nullptr);
	// the ragdoll body ("NPC ..." bone) whose centre of mass is nearest to a world point
	RE::NiAVObject* NearestBodyNode(RE::NiAVObject* a_root, const RE::NiPoint3& a_world, float* a_dist = nullptr);
	// mass (kg) of the bodies an ApplyCutKick spec lists ("NPC Spine1 [Spn1]:0.6,...") - the impulse budget of the cut
	float ListedMass(RagdollBackup& a_backup, RE::NiAVObject* a_currentRoot, const std::string& a_spec);
	// mass-weighted mean velocity (game units / s) of every ragdoll body under a_root; false = no dynamic body
	bool MeanVelocity(RE::NiAVObject* a_root, RE::NiPoint3& a_v, int* a_dynamic = nullptr, int* a_keyframed = nullptr);
	// [v0.7] visible bodies spinning faster than a_maxRad (rad/s) are slowed to it. Returns bodies changed.
	int CapSpin(RagdollBackup& a_backup, RE::NiAVObject* a_currentRoot, float a_maxRad);
	int CapSpeed(RagdollBackup& a_backup, RE::NiAVObject* a_currentRoot, float a_maxUps, float& a_maxSeen);  // [v0.8] u/s
	bool Owns(RagdollBackup::Entry& a_e);  // the node still carries this exact rigid body

	// [fix 18:00] Enhanced Blood Textures' spasm (fixed-size ApplyHavokImpulse, mostly up, every 0.05-0.9 s) hits the
	// upper half - only ~60% of a body's mass, and its hidden part has no gravity - so each kick was ~1.6x a whole corpse's
	// and the kicks outran gravity (arena 18:00: +150..350 u/s per kick, half flew to z=1960). A sudden velocity jump shared
	// by the whole half (an outside impulse, not a fall or landing) is scaled to a_ratio (= half mass / whole mass): the
	// spasm stays, at the strength a whole corpse would feel. a_lastMeanV keeps the previous frame's mean velocity.
	// Returns the removed vertical speed (u/s) or 0.
	float ScaleKick(RagdollBackup& a_backup, RE::NiAVObject* a_currentRoot, float a_ratio, RE::NiPoint3& a_lastMeanV, bool& a_hasLast);
	// mass of the half now / mass of the whole ragdoll before the split (from the backup)
	float MassRatio(RagdollBackup& a_backup);
	// [fix 18:00] visible bodies with gravity factor 0 get 1 (the lower-half copy had g=0 on every body: it could never
	// fall back down if anything pushed it). Returns how many were fixed.
	int EnsureVisibleGravity(RagdollBackup& a_backup);

	// [fix 20:25] the 3D a split works on: the player's THIRD-person model even in first person (Get3D() returned the
	// first-person arms there -> "nothing could be cut", crash on the deleted copy)
	RE::NiAVObject* Body3D(RE::TESObjectREFR* a_ref);

	// [fix 18:45] EBT spasm (ApplyHavokImpulse) on a split half. Measured (arena 18:36, Flight #2): every spasm puts the
	// same momentum into the half (dP ~24,000-26,600), mostly through the HIDDEN bodies (their mass is /4, so they jump
	// ~4x: Root +1180 u/s) which then drag the visible torso up through the joints - the half gains 2x the speed the same
	// spasm gives an intact corpse, every 0.15 s, and flies away.
	// Fix: each tick the momentum change of the whole half is measured; on a frame where the hidden bodies jumped much
	// more than the visible ones (= an impulse, not a landing: hidden bodies never touch the ground) every body gets
	// the speed change the same momentum gives the WHOLE original corpse (dP / original mass of all bodies).
	struct ImpulseState
	{
		std::unordered_map<RE::hkpRigidBody*, RE::NiPoint3> lastV;  // havok m/s, after our own changes
		bool has{ false };
	};
	struct ImpulseResult
	{
		bool corrected{ false };
		float systemDvz{ 0.0f };   // u/s the half had gained (all bodies, current masses)
		float hiddenDvz{ 0.0f };   // u/s hidden bodies gained (mass weighted)
		float visibleDvz{ 0.0f };  // u/s visible bodies gained
		float wholeDvz{ 0.0f };    // u/s every body gets after the fix (= whole-corpse response)
		float momentum{ 0.0f };    // |dP| (mass * u/s)
		float capped{ 0.0f };      // u/s taken off by the rise limit
	};
	// a_maxUp (u/s, 0 = off): after the fix the visible half may not rise faster than this on an impulse frame
	ImpulseResult NormalizeImpulse(RagdollBackup& a_backup, RE::NiAVObject* a_currentRoot, ImpulseState& a_state, float a_maxUp);
	void NoteVelocities(RagdollBackup& a_backup, RE::NiAVObject* a_currentRoot, ImpulseState& a_state);  // after other changes this tick

	// Collision group (bits 16-31 of the filter info) of the actor's first ragdoll body, 0 if none.
	std::uint32_t RagdollGroup(RE::NiAVObject* a_root);

	// Puts constraints, filters and motion back. Only when a_currentRoot is still the 3D the backup was taken from.
	// Returns the number of things restored (-1 = 3D changed, nothing touched). Clears the backup.
	int RestoreRagdoll(RagdollBackup& a_backup, RE::NiAVObject* a_currentRoot);

	// The destination ragdoll continues the source ragdoll exactly: every "NPC ..." body of a_dst is moved to the
	// same-named body of a_src (position + rotation) and gets its linear + angular velocity.
	// Used so the lower half (a fresh copy) falls with the victim's real hit motion instead of collapsing from a standing pose.
	std::string MatchRagdoll(RE::NiAVObject* a_src, RE::NiAVObject* a_dst, int* a_matched = nullptr);

	// [v49h39] user 12/14 01:55 (after a load the split halves lay in another pose: loops 10-20 u off their bodies, BSF log 01:46:34 -
	// "lowest node z -15.2 (floor 3.9)" on a lower half whose loops lay on the floor at the save). The ragdoll of a dead body is not
	// kept exactly by the save, and until the halves are cut again the whole ragdoll (hidden remnant joined again) pulls them about.
	// Every "NPC ..." body's havok position + rotation at the save; put back once the ragdoll is severed again.
	struct PoseBody
	{
		std::string name;
		float p[4]{};   // hkVector4 (havok m)
		float q[4]{};   // hkQuaternion
	};
	std::vector<PoseBody> CapturePose(RE::NiAVObject* a_root);
	// moves every same-named body there (SetPositionAndRotation: the broadphase follows) with no velocity; returns the bodies moved,
	// a_maxMove = the largest move (game units), a_missing = saved bodies this ragdoll lacks
	int ApplyPose(RE::NiAVObject* a_root, const std::vector<PoseBody>& a_pose, float& a_maxMove, int& a_missing,
		float a_limit = 0.0f, std::string* a_farthest = nullptr);
	// [v49h41] one severed half back to its saved pose without tearing it: the VISIBLE bodies take their saved poses; the hidden
	// remnant is carried along rigidly with the anchor (the visible body at the cut) and keeps the relation the load built from the
	// skeleton - its own saved pose may be a trail far from the half, and the one joint still between them would be stretched (game
	// 12/14 02:47: lower #86 moved up to 452 u, 3 s later its cut body rose at 4658 u/s, the half flew about). a_limit > 0: when a
	// visible body would move farther, NOTHING is moved and -1 comes back (the half lies elsewhere now - it keeps the load's pose)
	struct PoseApplyInfo
	{
		float maxMove{ 0.0f };     // visible bodies (u)
		std::string farthest;
		int missing{ 0 };
		int hidden{ 0 };           // hidden bodies carried with the anchor
		bool noAnchor{ false };
		float savedSpread{ 0.0f };  // [v49h42] extent of the saved visible bodies (u); > 300 -> -2, nothing moved
		bool hiddenFromSave{ false };   // [v49h45] the remnant took its saved poses (one body with the half) instead of being carried
		int carried{ 0 };              // [v49h47] other ragdoll bodies of the 3D (not posed above) carried rigidly with the anchor
		std::string carriedNames;
	};
	int ApplyPoseHalf(const RagdollBackup& a_rb, RE::NiAVObject* a_root, const std::vector<PoseBody>& a_pose, float a_limit, PoseApplyInfo& a_info);
	// [v49h42] before a save: every hidden body back to its place relative to the anchor (the visible body at the cut) as it was at the
	// split (keyRel), velocity 0 - the save then holds one coherent body, not a remnant that drifted / sank far from its half.
	// Returns bodies moved, -1 = nothing to do (no keyframe relation / 3D changed); a_maxMove = farthest move (u)
	int SnapHiddenToAnchor(RagdollBackup& a_b, RE::NiAVObject* a_root, float& a_maxMove, std::string* a_where = nullptr);
	// [v49h49j] the visible bodies of a half as they were in one frame (place, rotation, velocities) - taken every frame a held half
	// lies as a ragdoll, so the frame before an engine reset of its ragdoll is known
	struct PoseShot
	{
		struct Body
		{
			int idx{ -1 };                       // entry in the RagdollBackup
			RE::hkpRigidBody* body{ nullptr };   // identity only
			float p[4]{}, q[4]{}, v[4]{}, w[4]{};
		};
		std::vector<Body> bodies;
		bool ok{ false };
		float at{ -1.0f };   // when it was taken (the caller's clock, s) - an old record is never put back
	};
	void ShootPose(RagdollBackup& a_b, RE::NiAVObject* a_root, PoseShot& a_shot);
	struct ResetUndo
	{
		float maxMove{ 0.0f };   // farthest the reset had moved a visible body from where it was the frame before (u)
		std::string moveWho;
		float maxDv{ 0.0f };     // largest velocity change of a visible body against the frame before (u/s)
		std::string dvWho;
		float dz{ 0.0f };        // the visible half's highest body: z now minus z the frame before (u)
	};
	// [v49h49j] the visible bodies back to a_shot (place, rotation, velocities); returns bodies set, -1 = nothing to do
	int UndoVisibleReset(RagdollBackup& a_b, RE::NiAVObject* a_root, const PoseShot& a_shot, ResetUndo& a_out);
	// [v49h62] user 18:08 "장비 벗기기 전에도 v 자로 접혔었는데 한쪽 반신만": the trunk chain of a half (Pelvis > Spine > Spine1 > Spine2 >
	// Neck > Head) measured, never changed. a_nodeDeg / a_bodyDeg: the bend at Spine, Spine1, Spine2, Neck (degrees between the two
	// segments, 0 = straight) from the skeleton nodes / from the ragdoll bodies; a_relDeg: how far each of the 5 bone-to-bone rotations
	// has turned since the first call (the split). Returns the text for the [Bend] line.
	struct BendState
	{
		bool rel0ok{ false };
		RE::NiMatrix3 rel0[5]{};
	};
	std::string SpineBendReport(RE::NiAVObject* a_root, BendState& a_st, float a_nodeDeg[4], float a_bodyDeg[4], float a_relDeg[5]);
	// [v49h49j] the visible half now: z of its highest body (u) and its fastest body (u/s, name); false = none
	bool VisibleMotion(RagdollBackup& a_b, RE::NiAVObject* a_root, float& a_topZ, float& a_fastest, std::string* a_who);
	// [v49h42] where the visible half lies: x / y = mean of its visible bodies, z = the lowest one (false = none)
	bool VisibleRest(RagdollBackup& a_b, RE::NiAVObject* a_root, RE::NiPoint3& a_out, float* a_spread = nullptr);
	// [v49h44] an actor whose 3D the game is about to tear down: disabled (removed split halves, cleared arena fighters) or deleted.
	// Every per-frame system of this mod lets go of such an actor at once, on the main thread, while its 3D still stands.
	inline bool Gone(const RE::Actor* a_actor) { return !a_actor || a_actor->IsDeleted() || a_actor->IsDisabled(); }
	// [v49h43] the backup still describes the bodies on this 3D (none rebuilt since) - false for an empty backup
	bool BackupLive(RagdollBackup& a_b, RE::NiAVObject* a_root);
	// [v49h43] every body of the half (visible + hidden) moved by a_delta (game units), velocity 0 - returns bodies moved
	int TranslateHalf(RagdollBackup& a_b, RE::NiAVObject* a_root, const RE::NiPoint3& a_delta);
	// [v49h73] a half whose visible bodies are under the floor (a restore pulled it down) is lifted above it whole; returns the lift (0 = none, -1 = no backup)
	float LiftHalfAboveFloor(RagdollBackup& a_b, RE::NiAVObject* a_root, RE::TESObjectCELL* a_cell, float a_refZ, float a_tolerance, std::string* a_log);
	float PlaceHalfAt(RagdollBackup& a_b, RE::NiAVObject* a_root, const char* a_node, const RE::NiPoint3& a_target, float a_limit);   // [v49h48f] distance found (moved when > a_limit), -1 = no body
	// the largest distance (game units) between a saved pose and the bodies now
	float PoseOffset(RE::NiAVObject* a_root, const std::vector<PoseBody>& a_pose);

	// Linear velocity of the source's pelvis (COM) body given to every ragdoll body of the destination.
	std::string InheritVelocity(RE::NiAVObject* a_src, RE::NiAVObject* a_dst);

	// [fix 11/27] gore-mod limb cuts (bone scaled to -0.01 by Dismembering Framework etc.) carried from the victim to the copy.
	// Returns the bones changed; a_names (optional) gets "name=scale" of each.
	int MirrorBoneScales(RE::NiAVObject* a_src, RE::NiAVObject* a_dst, std::string* a_names = nullptr);
	// [13:50] cuts only: a limb bone cut on a_src (scale < 0.5) gets the same scale on a_dst; a cut on a_dst is NEVER undone
	int MirrorBoneCuts(RE::NiAVObject* a_src, RE::NiAVObject* a_dst, std::string* a_names = nullptr);

	// Copy local rotation/translation of every named node from a_src to a_dst (scale is kept).
	// [v49h48n] a_skipPhysics: the bones a bone-physics mod moves (CBPC config map) are left as they are on a_dst; a_skipped counts them
	int CopyPose(RE::NiAVObject* a_src, RE::NiAVObject* a_dst, bool a_skipPhysics = false, int* a_skipped = nullptr);
	// [v49h48n] lower-case names of the bones CBPC moves (its CBPCMasterConfig*.txt [ConfigMap] + a built-in list); read once
	const std::unordered_set<std::string>& PhysicsBoneNames();
	// [v43q] skeleton node scales ("NPC" and "NPC ..." bones, RaceMenu / NiOverride height + bone sliders) from a_src to a_dst
	// [v43q] diagnostics: motion types / heights / speeds of a ragdoll backup's visible bodies, hidden bodies still colliding
	std::string MotionSummary(RagdollBackup& a_backup);
	// [v49h48] diagnostic: what holds a resting half (heights above the floor, masses, centre of mass, joint impulses)
	std::string PostureReport(RagdollBackup& a_backup, RE::NiAVObject* a_currentRoot);
	int MirrorNodeScales(RE::NiAVObject* a_src, RE::NiAVObject* a_dst, std::string* a_names = nullptr);

	// World position of a named node, or the root position when not found.
	RE::NiPoint3 NodeWorldPos(RE::NiAVObject* a_root, const char* a_name);

	// ------------------------------------------------------------------ [02:47] floor decals (blood pools) + rays
	// World decals the game currently keeps (BGSDecalManager::decals + kDecal/kGeometryDecal of ProcessLists'
	// global temp effects, de-duplicated). Main thread only.
	std::vector<RE::BSTempEffect*> WorldDecals();
	// "simple decal at (x,y,z) txst XXXXXXXX" (+ distance to a_ref when given)
	std::string DescribeDecal(RE::BSTempEffect* a_effect, const RE::NiPoint3* a_ref = nullptr);
	// BGSDecalManager's own counters "decals N (count C, skin S)"
	std::string DecalCounters(std::uint32_t* a_count = nullptr);
	// [+ 02:47 user] every floor/wall decal (blood pools, splatters) hidden at once and expired. Returns how many.
	int ClearFloorDecals();
	// [06:47] translucency check: every geometry that blends / is faded / carries an effect shader (name, alpha, fades)
	std::vector<std::string> RenderStateReport(RE::NiAVObject* a_root);
	bool IsSimpleDecal(RE::BSTempEffect* a_e);
	std::string DecalDetail(RE::BSTempEffect* a_e);
	// [05:36] decal spy: hooks BSTempEffectGeometryDecal Initialize/Attach/Detach/Update and logs every geometry decal (texture,
	// place, what it was laid on, which node holds it) inside a time window - proof of where the pool decals go
	void InstallDecalSpy();
	void DecalSpyWindow(int a_ms, int a_maxLines, std::uint32_t a_tag);
	// position, texture set, width of a world decal; a_onActor = it lies on a skinned mesh (a body / worn armour)
	bool DecalInfo(RE::BSTempEffect* a_e, RE::NiPoint3& a_at, RE::FormID& a_tex, float& a_width, bool& a_onActor);

	// One straight ray, every hit in order: actor bodies (and any ref in a_skip) are passed through, the first other
	// hit is the floor. a_log gets "L13 terrain 18.2u | L32 DeadBip 'name' 3.1u ...". false = nothing within a_length.
	// [12/03 v33o] a_normal: the hit surface's normal (havok's hkpWorldRayCastOutput::normal, world space; flat floor = 0,0,1)
	// [12/04 v33w] a_passSmall: clutter / weapons / projectiles / spells / small debris are passed too (an arrow stuck in the
	// body is not the floor - game 02:52: the organ ray stopped at z 67-70 inside a standing, arrow-hit body)
	bool FloorBelow(RE::TESObjectCELL* a_cell, const RE::NiPoint3& a_from, float a_length, RE::NiPoint3& a_floor, std::string* a_log = nullptr,
		RE::NiPoint3* a_normal = nullptr, bool a_passSmall = false);

	// [v49h36] actors this mod creates (split copies, tester spawns) - crash fix, see SceneUtil.cpp "Created actors".
	void KeepCreated(RE::TESObjectREFR* a_ref, const char* a_what);
	void SweepCreated();                 // main thread: lets go of deleted ones that only this mod still holds
	void PinCreatedForLoad();            // kPreLoadGame: the ones still alive are never let go (see SceneUtil.cpp)
	std::string CreatedStatus();
	std::string PinnedGhostReport(RE::bhkWorld* a_world);
	std::string PinnedRevivedReport();   // [v49h48i] diagnostic
	std::string LayerHistogram(RE::NiAVObject* a_root);
	bool SetBodyLayer(RE::NiAVObject* a_node, std::uint32_t a_layer);   // [v49h47] one body only (bodies under it keep theirs)
	std::string ReaddStrayBodies(RE::NiAVObject* a_root, RE::bhkWorld* a_world);   // [v49h47] ragdoll bodies out of the world put back
	// [v49h47] kPreLoadGame: the named (hidden) ragdoll bodies of a split half become non-colliding, gravity-free, damped and still, so a
	// same-session load that keeps the actor (it does: the game reuses the very object, log 13:36) does not start with two whole
	// colliding bodies lying inside each other. Unpark gives back the recorded filter / gravity / damping (right before the restore
	// severs the ragdoll again, or after the load for an actor without a split in the save).
	int ParkForLoad(RE::Actor* a_actor, const std::vector<std::string>& a_nodes, std::uint32_t a_group = 0);   // a_group: every body of the actor gets it (the other half's)
	int UnparkAfterLoad(RE::Actor* a_actor);
	std::string ParkReport(RE::Actor* a_actor);   // [v49h47] diagnostic: hidden remnant vs visible half heights, no-collision flags
	int RepairZeroMass(RE::NiAVObject* a_root, RE::NiAVObject* a_twin, std::string& a_names);   // [v49h47] dynamic bodies with 1/mass 0 get the twin bone's mass
	std::string ZeroMassReport(RE::NiAVObject* a_root);   // [v49h47] diagnostic
	int ApplySharedSkipped();   // [v49h47] diagnostic: nodes skipped by the layer setter's give-back because they hold the body being set
	std::vector<RE::FormID> ParkedActors();      // [v49h47] diagnostic: layers / motion types of the ragdoll bodies   // [v49h47] diagnostic: old pinned 3D still in a havok world?
}
