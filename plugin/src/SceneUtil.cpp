#include "SceneUtil.h"
#include <map>

namespace BSF::SceneUtil
{
	namespace
	{
		RE::hkpWorldObject* GetWorldObject(RE::NiAVObject* a_node)
		{
			auto* col = a_node ? a_node->GetCollisionObject() : nullptr;
			if (!col || !col->body) {
				return nullptr;
			}
			return static_cast<RE::hkpWorldObject*>(col->body->referencedObject.get());
		}

		bool IsUnder(RE::NiAVObject* a_node, RE::NiAVObject* a_ancestor)
		{
			for (auto* p = a_node; p; p = p->parent) {
				if (p == a_ancestor) {
					return true;
				}
			}
			return false;
		}

		void CollectBodies(RE::NiAVObject* a_obj, int a_depth, std::vector<std::pair<RE::NiAVObject*, int>>& a_out)
		{
			if (!a_obj) {
				return;
			}
			// ragdoll bodies sit on the vanilla "NPC ..." bones (XPMSE adds many helper nodes - never touched)
			if (std::strncmp(a_obj->name.c_str(), "NPC ", 4) == 0 && GetWorldObject(a_obj)) {
				a_out.push_back({ a_obj, a_depth });
			}
			if (auto* node = a_obj->AsNode()) {
				for (auto& child : node->GetChildren()) {
					CollectBodies(child.get(), a_depth + 1, a_out);
				}
			}
		}
	}

	namespace
	{
		std::uint32_t& Filter(RE::hkpWorldObject* a_wo) { return a_wo->collidable.broadPhaseHandle.collisionFilterInfo; }
		// [v49h47] a mass record taken while the engine had the body keyframed holds 1/mass 0 (infinite mass): never written onto a
		// dynamic body (game 12/14 19:22: the two lower halves that flew after the same-session load, #12 / #17, were exactly the two whose
		// hidden remnant had 1/mass 0.000 - with infinite mass the remnant kept the load's 170 u/s and slid under the floor at constant
		// speed, 160 u off in 1 s, until the joint at the cut threw the half: 6626 / 6572 u/s)
		bool ZeroMass(const float a_inv[4]) { return !(a_inv[3] > 0.0f); }
		constexpr std::uint32_t kLayerMask = 0x7F;
		constexpr std::uint32_t kNonCol = static_cast<std::uint32_t>(RE::COL_LAYER::kNonCollidable);

		RE::bhkRigidBody* BhkOf(RE::NiAVObject* a_node)
		{
			auto* col = a_node ? a_node->GetCollisionObject() : nullptr;
			auto* wo = col ? col->body.get() : nullptr;
			return wo ? wo->AsBhkRigidBody() : nullptr;
		}

		// bhkConstraint objects listed on a bhkRigidBody (the skeleton's ragdoll joints are stored there)
		template <class F>
		void ForEachConstraint(RE::bhkRigidBody* a_body, F&& a_fn)
		{
			if (!a_body) {
				return;
			}
			for (void* p : a_body->unk28) {
				auto* obj = static_cast<RE::NiObject*>(p);
				if (!obj) {
					continue;
				}
				const auto* rtti = obj->GetRTTI();
				const char* name = rtti ? rtti->GetName() : nullptr;
				if (!name || std::strncmp(name, "bhk", 3) != 0 || !std::strstr(name, "Constraint")) {
					continue;  // not a constraint wrapper - never touched
				}
				auto* ser = static_cast<RE::bhkSerializable*>(obj);
				auto* inst = static_cast<RE::hkpConstraintInstance*>(ser->referencedObject.get());
				if (inst) {
					a_fn(ser, inst);
				}
			}
		}

		void SetHalfFloat(RE::hkHalf& a_h, float a_v) { a_h = a_v; }

		// hidden remnant: no gravity (it cannot hang through the floor and pull the visible half), light damping
		// (it must not hold the visible half in place either) - it just trails along, invisible and non-colliding
		float g_hiddenDamping = -1.0f;  // Physics.fHiddenDamping (set by SetHiddenTuning), < 0 = the body's own damping
		float g_hiddenGravity = 1.0f;   // [v0.7] Physics.fHiddenGravity (x original)
		std::uint32_t g_hiddenLayer = kNonCol;  // [v0.7] picked by PickHiddenLayer (world-only layer)

		// [v0.7] hidden remnant = an invisible corpse part: its own gravity + damping (scaled by the INI), world-only layer
		void MakeInert(RagdollBackup::Entry& a_e, bool a_ghost = false, float a_ghostDamping = 4.0f)
		{
			auto* rb = a_e.body;
			if (a_ghost) {   // [12/02 v32e] at rest: no gravity, damped - follows the visible half through its joint only
				SetHalfFloat(rb->motion.gravityFactor, 0.0f);
				SetHalfFloat(rb->motion.motionState.linearDamping, a_ghostDamping);
				SetHalfFloat(rb->motion.motionState.angularDamping, a_ghostDamping);
				return;
			}
			// absolute factor: the lower-half copy's bodies start with gravity 0 (spawned copy) - x original kept them at 0 (CSV 20:22)
			SetHalfFloat(rb->motion.gravityFactor, g_hiddenGravity);
			SetHalfFloat(rb->motion.motionState.linearDamping, g_hiddenDamping < 0.0f ? a_e.linDamp : g_hiddenDamping);
			SetHalfFloat(rb->motion.motionState.angularDamping, g_hiddenDamping < 0.0f ? a_e.angDamp : g_hiddenDamping);
		}

		int g_applyRestored = 0;
		int g_applySharedSkipped = 0;   // [v49h47] nodes under a changed node holding the changed body itself (diagnostic count)   // [v49h47] bodies under a changed node given back their own filter (diagnostic count)
		// layer (+ group when a_group != 0) of one body; game setter first (updates the broadphase), direct write if it did not stick
		bool ApplyFilter(RE::NiAVObject* a_node, RE::hkpWorldObject* a_wo, std::uint32_t a_layer, std::uint32_t a_group, int& a_direct)
		{
			auto want = [&]() {
				auto f = Filter(a_wo);
				f = (f & ~kLayerMask) | a_layer;
				if (a_group) {
					f = (f & 0xFFFF) | (a_group << 16);
				}
				return f;
			};
			if (Filter(a_wo) == want()) {
				return false;
			}
			// [v49h47] the game's setter changes the node AND every rigid body under it (scene graph). Proof 12/14: the pre-load park
			// set the victim's hidden nodes (Root, Pelvis, ...) to L15 and all 22 bodies of the actor came out L15 ("victim L15x22"),
			// visible torso, arms and head included. A hidden Root / Pelvis / Spine0 of an upper half has the whole visible torso under it:
			// fixing that one body this way made the visible half non-colliding (or, the other way round, the hidden remnant colliding)
			// until the visible bodies were set again. So every other body under the node gets back exactly what it had, top down.
			// only the ragdoll's own "NPC ..." bodies: 12/14 17:22 the first build that also gave back every other body under the node
			// (weapon, other mods' attack bodies) crashed in Precision.dll 0.1 s after the first split - other mods' bodies are left
			// to the game's setter as before.
			std::vector<std::pair<RE::NiAVObject*, int>> under;
			CollectBodies(a_node, 0, under);
			std::vector<std::tuple<RE::NiAVObject*, RE::hkpWorldObject*, std::uint32_t>> keep;
			for (auto& [n, d] : under) {
				if (n == a_node) continue;
				auto* wo = GetWorldObject(n);
				if (!wo) continue;
				// [v49h47] another node under this one that holds the SAME rigid body (game 12/14 19:05: every sagittal half's visible
				// pelvis was set L15 -> L32 three times in every guard call, 170-180 calls in a row, and no other entry moved it - its
				// own "give back" step put it straight back to L15): that body is the one being set, it is never given back
				if (wo == a_wo) {
					++g_applySharedSkipped;
					continue;
				}
				keep.emplace_back(n, wo, Filter(wo));
			}
			if (a_group) {
				a_node->SetCollisionLayerAndGroup(static_cast<RE::COL_LAYER>(a_layer), a_group);
			} else {
				a_node->SetCollisionLayer(static_cast<RE::COL_LAYER>(a_layer));
			}
			if (Filter(a_wo) != want()) {
				Filter(a_wo) = want();
				++a_direct;
			}
			for (auto& [n, wo, f] : keep) {   // CollectBodies is top down: a parent first, then what is under it
				if (Filter(wo) == f) continue;
				n->SetCollisionLayerAndGroup(static_cast<RE::COL_LAYER>(f & kLayerMask), f >> 16);
				if (Filter(wo) != f) {
					Filter(wo) = f;
					++a_direct;
				}
				++g_applyRestored;
			}
			return true;
		}

		// one pass over all entries: visible keep their layer (+ forced group), hidden become non-collidable + inert
		int EnforceSplit(RagdollBackup& a_b, int& a_direct, std::string* a_names = nullptr)
		{
			int fixed = 0;
			for (int pass = 0; pass < 3; ++pass) {
				bool changed = false;
				for (auto& e : a_b.entries) {
					auto* wo = static_cast<RE::hkpWorldObject*>(e.body);
					const std::uint32_t layer = e.hidden ? (a_b.ghost || a_b.keyframe ? kNonCol : g_hiddenLayer) : (e.filter & kLayerMask);
					const std::uint32_t group = e.hidden ? 0 : a_b.forcedGroup;
					const std::uint32_t was = Filter(wo);
					// [v49h47] diagnostic: which other entry does this change move (sagittal halves: the visible pelvis is set back to L15
					// three times in every guard call, live and restored - 160-175 guard calls in a row per half, 12/14 18:54)
					std::vector<std::uint32_t> before;
					if (a_names) {
						before.reserve(a_b.entries.size());
						for (auto& o : a_b.entries) before.push_back(Filter(static_cast<RE::hkpWorldObject*>(o.body)));
					}
					if (ApplyFilter(e.node.get(), wo, layer, group, a_direct)) {
						changed = true;
						++fixed;
						if (a_names && a_names->size() < 600) {
							for (std::size_t k = 0; k < a_b.entries.size(); ++k) {
								auto& o = a_b.entries[k];
								if (&o == &e || o.body == e.body) continue;
								const auto now = Filter(static_cast<RE::hkpWorldObject*>(o.body));
								if ((now & kLayerMask) != (before[k] & kLayerMask)) {
									*a_names += std::format(" [setting {}{} moved {}{} L{}->L{}]", e.hidden ? "hidden " : "", e.node->name.c_str(), o.hidden ? "hidden " : "",
										o.node->name.c_str(), before[k] & kLayerMask, now & kLayerMask);
								}
							}
						}
						if (a_names && a_names->size() < 300) {   // [v49h47] diagnostic: who keeps undoing the split
							*a_names += std::format(" {}{}(L{} g{:X} -> L{} g{:X})", e.hidden ? "hidden " : "", e.node->name.c_str(), was & kLayerMask, was >> 16,
								layer, group ? group : (was >> 16));
						}
					}
				}
				if (!changed) {
					break;
				}
			}
			for (auto& e : a_b.entries) {
				if (e.hidden) {
					MakeInert(e, a_b.ghost || a_b.keyframe, a_b.keyframe ? (a_b.keyPassive ? a_b.keyDamping : 0.0f) : a_b.ghostDamping);
				}
			}
			return fixed;
		}

		bool StillOwns(RagdollBackup::Entry& a_e)
		{
			return a_e.node && GetWorldObject(a_e.node.get()) == a_e.body;
		}
	}

	std::uint32_t RagdollGroup(RE::NiAVObject* a_root)
	{
		std::vector<std::pair<RE::NiAVObject*, int>> bodies;
		CollectBodies(a_root, 0, bodies);
		for (auto& [node, depth] : bodies) {
			if (auto* wo = GetWorldObject(node)) {
				return Filter(wo) >> 16;
			}
		}
		return 0;
	}

	SeverInfo SeverRagdoll(RE::NiAVObject* a_root, const std::string& a_upperRoot, bool a_keepUpper, RE::bhkWorld* a_world,
		std::uint32_t a_forceGroup, float a_hiddenMassDivisor, int a_jointMode, RagdollBackup& a_backup)
	{
		SeverInfo info;
		// [12/05 v35a] sagittal split: a_upperRoot "|sagittal" - the kept half keeps the spine, pelvis, head and its own side's arm and
		// leg chains; the other side's chains ("NPC L ..." / "NPC R ..." and everything under them) become the hidden island.
		// a_keepUpper = keep the right side (x > 0, Keep::kUpper of the plane) -> the left chains are hidden.
		const bool sag = a_upperRoot == "|sagittal";
		auto* upper = (a_root && !sag) ? a_root->GetObjectByName(a_upperRoot) : nullptr;
		if (!upper && !sag) {
			info.text = "upper ragdoll root not found";
			return info;
		}
		const std::string_view hideSide = a_keepUpper ? "NPC L " : "NPC R ";
		auto onHiddenSide = [&](RE::NiAVObject* a_n) {
			for (auto* n = a_n; n && n != a_root; n = n->parent) {
				if (std::string_view(n->name.c_str()).starts_with(hideSide)) {
					return true;
				}
			}
			return false;
		};
		std::vector<std::pair<RE::NiAVObject*, int>> bodies;
		CollectBodies(a_root, 0, bodies);
		std::stable_sort(bodies.begin(), bodies.end(), [](auto& a, auto& b) { return a.second < b.second; });  // parents first

		a_backup = {};
		a_backup.root.reset(a_root);
		a_backup.world = a_world;
		a_backup.forcedGroup = a_forceGroup;
		std::unordered_map<RE::hkpRigidBody*, bool> side;  // body -> hidden
		for (auto& [node, depth] : bodies) {
			auto* rb = static_cast<RE::hkpRigidBody*>(GetWorldObject(node));
			RagdollBackup::Entry e;
			e.node.reset(node);
			e.body = rb;
			e.hidden = sag ? onHiddenSide(node) : (IsUnder(node, upper) != a_keepUpper);
			e.filter = Filter(rb);
			e.gravity = rb->motion.gravityFactor;
			e.linDamp = rb->motion.motionState.linearDamping;
			e.angDamp = rb->motion.motionState.angularDamping;
			side[rb] = e.hidden;
			a_backup.entries.push_back(std::move(e));
			++info.bodies;
		}
		// [v49h47] one rigid body can sit on two "NPC ..." nodes. Game 12/14 19:13 (live battle, every sagittal right half: #1 / #2 /
		// #4, 166-172 guard calls in a row each): the visible 'NPC Pelvis' and the hidden 'NPC L Thigh' carry the SAME body - the
		// guard set it L15 -> L32 for the pelvis and L32 -> L15 for the thigh three times per call, every frame of the half's life
		// (before the h47 give-back the thigh's give-back put it back at once: "Pelvis (L15 -> L32)" x3). That body flipped between
		// colliding and non-colliding all the time - the pelvis of a resting half sank into / was pushed out of the floor and the
		// other half (sagittal jitter 7307 u/s 14:35, Khajiit pelvis 35,982 u/s after the 17:41 / 17:42 loads). A body any visible
		// node carries is visible: the half's own collision body is never made a remnant part.
		{
			std::unordered_set<RE::hkpRigidBody*> visibleBodies;
			for (auto& e : a_backup.entries) {
				if (!e.hidden) visibleBodies.insert(e.body);
			}
			std::string shared;
			for (auto& e : a_backup.entries) {
				if (e.hidden && visibleBodies.contains(e.body)) {
					e.hidden = false;
					side[e.body] = false;
					if (shared.size() < 120) shared += std::format(" '{}'", e.node->name.c_str());
				}
				if (e.hidden) ++info.hidden;
			}
			info.sharedVisible = shared;
		}

		// 1. cut every joint between a hidden and a visible body
		std::unordered_map<RE::hkpRigidBody*, std::pair<RE::NiAVObject*, RE::bhkRigidBody*>> bhkOf;
		for (auto& e : a_backup.entries) {
			bhkOf[e.body] = { e.node.get(), BhkOf(e.node.get()) };
		}
		std::unordered_set<RE::hkpConstraintInstance*> seen;
		std::vector<std::pair<RE::bhkSerializable*, RE::hkpConstraintInstance*>> boundary;
		for (auto& e : a_backup.entries) {
			ForEachConstraint(BhkOf(e.node.get()), [&](RE::bhkSerializable* a_c, RE::hkpConstraintInstance* a_inst) {
				if (!seen.insert(a_inst).second) {
					return;
				}
				auto ia = side.find(reinterpret_cast<RE::hkpRigidBody*>(a_inst->entities[0]));
				auto ib = side.find(reinterpret_cast<RE::hkpRigidBody*>(a_inst->entities[1]));
				if (ia == side.end() || ib == side.end() || ia->second == ib->second) {
					return;  // a joint inside one side (or to something else) - untouched
				}
				boundary.emplace_back(a_c, a_inst);
			});
		}
		info.boundaryFound = static_cast<int>(boundary.size());
		// [v32f] the visible body at the cut (anchor for the hidden remnant's keyframe)
		for (auto& [c, inst] : boundary) {
			for (auto* ent : { inst->entities[0], inst->entities[1] }) {
				auto it = side.find(reinterpret_cast<RE::hkpRigidBody*>(ent));
				if (it != side.end() && !it->second && !a_backup.anchor) {
					a_backup.anchor = it->first;
				}
			}
		}
		for (int i = 0; i < static_cast<int>(a_backup.entries.size()); ++i) {
			if (a_backup.entries[i].body == a_backup.anchor && a_backup.anchor) {
				a_backup.anchorIdx = i;
				break;
			}
		}
		a_backup.guardJoints = a_jointMode >= 2;
		if (a_jointMode <= 0) {
			boundary.clear();  // joints stay - only the hidden remnant is changed below
		}
		{
			std::optional<RE::BSWriteLockGuard> lock;
			if (a_world) {
				lock.emplace(a_world->worldLock);
			}
			for (auto& [c, inst] : boundary) {
				RagdollBackup::Severed sv;
				sv.constraint.reset(c);
				// out of both bodies' constraint lists too: a body that is re-added to the world re-adds every joint on its list
				for (auto* ent : { inst->entities[0], inst->entities[1] }) {
					auto it = bhkOf.find(reinterpret_cast<RE::hkpRigidBody*>(ent));
					if (it == bhkOf.end() || !it->second.second) {
						continue;
					}
					auto& list = it->second.second->unk28;
					for (auto li = list.begin(); li != list.end(); ++li) {
						if (*li == static_cast<void*>(c)) {
							list.erase(li);
							sv.lists.emplace_back(RE::NiPointer<RE::NiAVObject>(it->second.first), it->second.second);
							++info.unlisted;
							break;
						}
					}
				}
				if (inst->owner) {
					c->RemoveFromCurrentWorld();
				}
				if (!inst->owner) {
					++info.severed;
				}
				a_backup.severed.push_back(std::move(sv));
			}
		}

		// 2. hidden island light + weightless + non-colliding, visible bodies keep their layer (+ group)
		if (a_hiddenMassDivisor > 1.0f) {
			// [fix 18:00] Root and COM carry the SAME rigid body: it was divided twice (snapshot: Root 40 -> 2.5 = /16)
			std::unordered_set<RE::hkpRigidBody*> scaled;
			for (auto& e : a_backup.entries) {
				if (!e.hidden || !scaled.insert(e.body).second) {
					continue;
				}
				std::memcpy(e.invMass, &e.body->motion.inertiaAndMassInv, sizeof(e.invMass));
				if (ZeroMass(e.invMass)) {
					continue;   // [v49h47] nothing to scale, and nothing to write back later
				}
				auto* f = reinterpret_cast<float*>(&e.body->motion.inertiaAndMassInv);
				for (int i = 0; i < 4; ++i) {
					f[i] *= a_hiddenMassDivisor;
				}
				e.massScaled = true;
			}
		}
		a_backup.sevMassDiv = a_hiddenMassDivisor > 1.0f ? a_hiddenMassDivisor : 1.0f;
		EnforceSplit(a_backup, info.layerDirect);
		{
			std::optional<RE::BSWriteLockGuard> lock;
			if (a_world) {
				lock.emplace(a_world->worldLock);
			}
			for (auto& sv : a_backup.severed) {
				auto* ser = static_cast<RE::bhkSerializable*>(sv.constraint.get());
				auto* inst = static_cast<RE::hkpConstraintInstance*>(ser->referencedObject.get());
				if (inst && inst->owner) {
					ser->RemoveFromCurrentWorld();  // the layer setter re-added the body (and its joints) to the world
					++info.rejoinedBySetter;
				}
			}
		}
		for (auto& e : a_backup.entries) {
			if (e.hidden && (Filter(e.body) & kLayerMask) != g_hiddenLayer) {
				info.colliding += std::string(e.node->name.c_str()) + " ";
			}
		}
		info.text = std::format("bodies={} hidden={} joints cut {}/{} unlisted={} setter-rejoin={}{}{}{}", info.bodies, info.hidden, info.severed,
			info.boundaryFound, info.unlisted, info.rejoinedBySetter,
			info.layerDirect ? std::format(" layer-direct={}", info.layerDirect) : "",
			a_forceGroup ? std::format(" group={:04X}", a_forceGroup) : "",
			info.colliding.empty() ? " ok" : " STILL COLLIDING: " + info.colliding);
		if (!info.sharedVisible.empty()) {
			info.text += std::format(" | kept visible (body shared with a visible node):{}", info.sharedVisible);
		}
		return info;
	}

	std::string GuardRagdoll(RagdollBackup& a_backup, RE::NiAVObject* a_currentRoot)
	{
		if (a_backup.Empty() || !a_currentRoot || a_currentRoot != a_backup.root.get()) {
			return {};
		}
		for (auto& e : a_backup.entries) {
			if (!StillOwns(e)) {
				return {};  // bodies were rebuilt - nothing of ours left to guard
			}
		}
		int rejoined = 0;
		if (a_backup.guardJoints) {
			std::optional<RE::BSWriteLockGuard> lock;
			if (a_backup.world) {
				lock.emplace(a_backup.world->worldLock);
			}
			for (auto& sv : a_backup.severed) {
				auto* ser = static_cast<RE::bhkSerializable*>(sv.constraint.get());
				auto* inst = static_cast<RE::hkpConstraintInstance*>(ser->referencedObject.get());
				if (inst && inst->owner) {
					ser->RemoveFromCurrentWorld();  // something put the joint back
					++rejoined;
				}
			}
		}
		int direct = 0;
		std::string names;
		const int fixed = EnforceSplit(a_backup, direct, &names);
		if (!rejoined && !fixed) {
			return {};
		}
		return std::format("joints re-cut={} filters fixed={} (direct {}, same-body nodes skipped so far {}):{} | ragdoll now {}", rejoined, fixed, direct,
			g_applySharedSkipped, names, LayerHistogram(a_currentRoot));   // [v49h47] diagnostic
	}

	// [v49h47] after the guard window: only the hidden remnant is checked (a visible body another mod moved on purpose - Next-Gen's
	// head / neck on L49 - is not fought for minutes)
	std::string GuardHidden(RagdollBackup& a_backup, RE::NiAVObject* a_currentRoot)
	{
		if (a_backup.Empty() || !a_currentRoot || a_currentRoot != a_backup.root.get()) {
			return {};
		}
		int fixed = 0, direct = 0;
		std::string names;
		for (auto& e : a_backup.entries) {
			if (!e.hidden || !StillOwns(e)) {
				continue;
			}
			auto* wo = static_cast<RE::hkpWorldObject*>(e.body);
			const std::uint32_t layer = a_backup.ghost || a_backup.keyframe ? kNonCol : g_hiddenLayer;
			const auto was = Filter(wo) & kLayerMask;
			if (ApplyFilter(e.node.get(), wo, layer, 0, direct)) {
				++fixed;
				if (names.size() < 160) names += std::format(" {}(L{}->L{})", e.node->name.c_str(), was, layer);
			}
		}
		if (!fixed) {
			return {};
		}
		// [v49h47] diagnostic: what the (scene-graph) layer change did to the whole ragdoll
		return std::format("hidden filters fixed={} (direct {}):{} | ragdoll now {}", fixed, direct, names, LayerHistogram(a_currentRoot));
	}

	// [+ v0.9 11/28] inspection: shake named ragdoll bodies (arms / legs) a little - like grabbing the corpse and waving it
	int NudgeNodes(RE::NiAVObject* a_root, const std::vector<std::string>& a_names, const RE::NiPoint3& a_dv, float a_spin)
	{
		int n = 0;
		for (auto& nm : a_names) {
			auto* node = a_root ? a_root->GetObjectByName(nm) : nullptr;
			auto* rb = static_cast<RE::hkpRigidBody*>(GetWorldObject(node));
			if (!rb || rb->motion.type.get() == RE::hkpMotion::MotionType::kFixed) {
				continue;
			}
			auto& v = rb->motion.linearVelocity;
			const auto* f = reinterpret_cast<const float*>(&v);
			v = RE::hkVector4(f[0] + a_dv.x, f[1] + a_dv.y, f[2] + a_dv.z, 0.0f);
			auto& w = rb->motion.angularVelocity;
			const auto* g = reinterpret_cast<const float*>(&w);
			w = RE::hkVector4(g[0] + a_spin, g[1] - a_spin, g[2] + a_spin * 0.5f, 0.0f);
			++n;
		}
		return n;
	}

	void AddVisibleVelocity(RagdollBackup& a_backup, const RE::NiPoint3& a_dv)
	{
		for (auto& e : a_backup.entries) {
			if (e.hidden || !StillOwns(e)) {
				continue;
			}
			auto& v = e.body->motion.linearVelocity;
			const auto* f = reinterpret_cast<const float*>(&v);
			v = RE::hkVector4(f[0] + a_dv.x, f[1] + a_dv.y, f[2] + a_dv.z, 0.0f);
		}
	}

	bool VisibleCenter(RagdollBackup& a_backup, RE::NiAVObject* a_currentRoot, RE::NiPoint3& a_out, int* a_keyframed)
	{
		if (a_keyframed) {
			*a_keyframed = 0;
		}
		if (a_backup.Empty() || !a_currentRoot || a_currentRoot != a_backup.root.get()) {
			return false;
		}
		std::unordered_set<RE::hkpRigidBody*> seen;
		RE::NiPoint3 sum{};
		float mass = 0.0f;
		for (auto& e : a_backup.entries) {
			if (e.hidden || !e.node || !e.body || !StillOwns(e) || !seen.insert(e.body).second) {
				continue;
			}
			const auto mt = e.body->motion.type.get();
			if (a_keyframed && (mt == RE::hkpMotion::MotionType::kKeyframed || mt == RE::hkpMotion::MotionType::kFixed)) {
				++*a_keyframed;
			}
			const float m = std::max(0.1f, e.body->motion.GetMass());
			sum += e.node->world.translate * m;
			mass += m;
		}
		if (mass <= 0.0f) {
			return false;
		}
		a_out = sum / mass;
		return true;
	}

	int AddVisibleVelocityUps(RagdollBackup& a_backup, RE::NiAVObject* a_currentRoot, const RE::NiPoint3& a_dvUps)
	{
		if (a_backup.Empty() || !a_currentRoot || a_currentRoot != a_backup.root.get()) {
			return 0;
		}
		const RE::NiPoint3 dv = a_dvUps / 69.99125f;  // game units/s -> havok m/s
		std::unordered_set<RE::hkpRigidBody*> seen;
		int n = 0;
		for (auto& e : a_backup.entries) {
			if (e.hidden || !e.body || !StillOwns(e) || !seen.insert(e.body).second) {
				continue;
			}
			const auto mt = e.body->motion.type.get();
			if (mt == RE::hkpMotion::MotionType::kKeyframed || mt == RE::hkpMotion::MotionType::kFixed) {
				continue;
			}
			auto& v = e.body->motion.linearVelocity;
			const auto* f = reinterpret_cast<const float*>(&v);
			v = RE::hkVector4(f[0] + dv.x, f[1] + dv.y, f[2] + dv.z, 0.0f);
			++n;
		}
		return n;
	}

	int ScaleVisibleHorizontal(RagdollBackup& a_backup, RE::NiAVObject* a_currentRoot, float a_factor)
	{
		if (a_backup.Empty() || !a_currentRoot || a_currentRoot != a_backup.root.get()) {
			return 0;
		}
		std::unordered_set<RE::hkpRigidBody*> seen;
		int n = 0;
		for (auto& e : a_backup.entries) {
			if (e.hidden || !e.body || !StillOwns(e) || !seen.insert(e.body).second) {
				continue;
			}
			const auto mt = e.body->motion.type.get();
			if (mt == RE::hkpMotion::MotionType::kKeyframed || mt == RE::hkpMotion::MotionType::kFixed) {
				continue;
			}
			auto& v = e.body->motion.linearVelocity;
			const auto* f = reinterpret_cast<const float*>(&v);
			v = RE::hkVector4(f[0] * a_factor, f[1] * a_factor, f[2], 0.0f);
			++n;
		}
		return n;
	}

	void SetHiddenTuning(float a_damping, float a_gravity)
	{
		g_hiddenDamping = a_damping < 0.0f ? -1.0f : a_damping;
		g_hiddenGravity = std::clamp(a_gravity, 0.0f, 2.0f);
	}
	std::uint32_t HiddenLayer() { return g_hiddenLayer; }

	// [v0.7] the hidden remnant's collision layer, read from the game's own collision matrix (bhkCollisionFilter::layerBitfields,
	// bit j of row i = layer i collides with layer j). Wanted: collides with the world (Static 1, Terrain 13) and with nothing
	// that moves or is an actor: Biped 8, CharController 30, DeadBip 32, BipedNoCC 33 (the other half, the player, NPCs),
	// Clutter 4/29, Weapon 5, Projectile 6, Spell 7, ConeProjectile 38, SpellExplosion 45, camera 36/39, pickers 40/42/46, LOS 41.
	std::string PickHiddenLayer(int a_forced, int a_organLayer)
	{
		auto* f = RE::bhkCollisionFilter::GetSingleton();
		auto bit = [&](int a, int b) { return f && ((f->layerBitfields[a] >> b) & 1ull) != 0; };
		std::string log;
		if (!f) {
			g_hiddenLayer = kNonCol;
			return "no collision filter - hidden bodies stay NonCollidable (15)";
		}
		// sanity: the matrix must look like the game's (Biped hits Static, NonCollidable hits nothing)
		// (bits 47-63 are set in every row - not layers; NonCollidable still meets the pickers 0/27/38/40/46 - measured 11/27)
		const bool sane = bit(8, 1) && bit(1, 8) && !bit(15, 1) && !bit(15, 8) && !bit(15, 32);
		for (int l = 0; l < 47; ++l) {
			log += std::format(" {}={:012X}", l, f->layerBitfields[l] & 0x7FFFFFFFFFFFull);
		}
		if (a_forced >= 0 && a_forced < 64) {
			g_hiddenLayer = static_cast<std::uint32_t>(a_forced);
			return std::format("hidden layer forced {} (INI) | matrix{}", a_forced, log);
		}
		if (!sane) {
			g_hiddenLayer = kNonCol;
			return "collision matrix not as expected - hidden layer stays 15 |" + log;
		}
		static constexpr int kMust[] = { 1, 13 };
		static constexpr int kBan[] = { 4, 5, 6, 7, 8, 29, 30, 32, 33, 36, 39, 45 };
		// measured 11/27: every ordinary world layer (Static, Debris, ShellCasting ...) also hits DeadBip (= the other half), so
		// pick/query layers are candidates too - judged only by what their row in the matrix says
		// full matrix 11/27: only 42 PathingPick hits Static/Terrain/Ground/Water/walls and none of Biped, DeadBip, CharController,
		// Clutter, Weapon, Projectile, Spell, camera - it also meets ConeProjectile (38: breath/flame cones), so 38 is a penalty only
		static constexpr int kAvoid[] = { 40, 41, 10, 19, 20, 12, 38 };  // item picker, LOS, props, debris, triggers, cone projectiles
		static constexpr int kSkip[] = { 0, 1, 2, 8, 11, 12, 13, 15, 18, 21, 22, 23, 24, 30, 32, 33, 34, 35, 36, 37, 39, 40, 41, 43, 44 };
		int best = -1;
		int bestScore = -1000000;
		std::string cands;
		for (int l = 1; l < 47; ++l) {
			if (std::find(std::begin(kSkip), std::end(kSkip), l) != std::end(kSkip)) {
				continue;
			}
			bool ok = true;
			for (int m : kMust) {
				ok = ok && bit(l, m) && bit(m, l);
			}
			for (int b : kBan) {
				ok = ok && !bit(l, b) && !bit(b, l);
			}
			if (a_organLayer > 0 && a_organLayer < 64) {
				ok = ok && !bit(l, a_organLayer);
			}
			if (!ok) {
				continue;
			}
			int score = 0;
			for (int a : kAvoid) {
				score -= (bit(l, a) || bit(a, l)) ? 10 : 0;
			}
			score -= bit(l, l) ? 5 : 0;                  // the two hidden parts never touch each other
			score += bit(l, 17) ? 2 : 0;                 // ground
			score += bit(l, 2) ? 2 : 0;                  // anim static (doors, moving platforms)
			score -= static_cast<int>(std::bitset<64>(f->layerBitfields[l]).count());  // fewer partners = fewer surprises
			cands += std::format(" {}:{}", l, score);
			if (score > bestScore) {
				bestScore = score;
				best = l;
			}
		}
		if (best < 0) {
			g_hiddenLayer = kNonCol;
			return "no world-only layer in the matrix - hidden layer stays 15 | matrix" + log;
		}
		g_hiddenLayer = static_cast<std::uint32_t>(best);
		return std::format("hidden layer auto = {} ({}) score {} | candidates{} | row {:016X} | matrix{}", best,
			f->collisionLayerNames[best].c_str() ? f->collisionLayerNames[best].c_str() : "?", bestScore, cands, f->layerBitfields[best], log);
	}

	// [v0.7] Dismembering Framework style cut impulse (DF: ModUtils::ApplyLinearImpulse(limb, hitPos, hitPos + hitDirection,
	// fImpulse) -> hkpMotion::ApplyLinearImpulse on the severed part). Here: only the visible bodies listed in a_spec (next to
	// the cut) get it, so the half turns about the cut like a real blow there - nothing pushes the head or the feet.
	// The impulse is sized so those bodies change speed by a_dv (game units/s): J = a_dv * their mass, shared by weight.
	std::string ApplyCutKick(RagdollBackup& a_backup, RE::NiAVObject* a_currentRoot, const std::string& a_spec, const RE::NiPoint3& a_dv)
	{
		if (a_backup.Empty() || !a_currentRoot || a_currentRoot != a_backup.root.get()) {
			return "no ragdoll";
		}
		struct Target
		{
			RagdollBackup::Entry* e;
			float w;
		};
		std::vector<Target> targets;
		std::unordered_set<RE::hkpRigidBody*> seen;
		std::string missing;
		float wSum = 0.0f, mSum = 0.0f;
		std::stringstream ss(a_spec);
		std::string item;
		while (std::getline(ss, item, ',')) {
			const auto colon = item.rfind(':');
			std::string name = item.substr(0, colon);
			while (!name.empty() && name.front() == ' ') {
				name.erase(name.begin());
			}
			const float w = colon == std::string::npos ? 1.0f : std::max(0.0f, std::strtof(item.c_str() + colon + 1, nullptr));
			RagdollBackup::Entry* hit = nullptr;
			for (auto& e : a_backup.entries) {
				if (!e.hidden && e.node && name == e.node->name.c_str() && StillOwns(e)) {
					hit = &e;
					break;
				}
			}
			if (!hit || w <= 0.0f || !seen.insert(hit->body).second) {
				missing += name + " ";
				continue;
			}
			targets.push_back({ hit, w });
			wSum += w;
			mSum += hit->body->motion.GetMass();
		}
		if (targets.empty() || wSum <= 0.0f || mSum <= 0.0f) {
			return "no near-cut body found (" + missing + ")";
		}
		constexpr float kU = 69.99125f;  // game units per havok meter
		const RE::NiPoint3 dvH = a_dv / kU;
		const RE::NiPoint3 J = dvH * mSum;  // total impulse (havok kg*m/s)
		// [fix 20:25] shared by mass x weight (not weight alone): every listed body changes speed by about a_dv x its weight
		// factor - by weight alone the light pelvis (0.9 kg) got 349 u/s while the spine (3.8 kg) got 87 (arena 20:22)
		float wm = 0.0f;
		for (auto& t : targets) {
			wm += t.w * t.e->body->motion.GetMass();
		}
		std::optional<RE::BSWriteLockGuard> lock;
		if (a_backup.world) {
			lock.emplace(a_backup.world->worldLock);
		}
		std::string out = std::format("J {:.1f} ({:.0f},{:.0f},{:.0f} u/s x {:.1f} kg):", J.Length(), a_dv.x, a_dv.y, a_dv.z, mSum);
		for (auto& t : targets) {
			const RE::NiPoint3 j = wm > 0.0f ? J * (t.w * t.e->body->motion.GetMass() / wm) : J * (t.w / wSum);
			const auto* v0 = reinterpret_cast<const float*>(&t.e->body->motion.linearVelocity);
			const float before[3]{ v0[0], v0[1], v0[2] };
			// what hkpMotion::applyLinearImpulse does for a dynamic body: v += J * massInv (written here directly - CommonLib
			// only declares the virtual, and a devirtualized call would not link)
			const float invM = reinterpret_cast<const float*>(&t.e->body->motion.inertiaAndMassInv)[3];
			t.e->body->motion.linearVelocity = RE::hkVector4(before[0] + j.x * invM, before[1] + j.y * invM, before[2] + j.z * invM, 0.0f);
			const auto* v1 = reinterpret_cast<const float*>(&t.e->body->motion.linearVelocity);
			std::string n = t.e->node->name.c_str();
			out += std::format(" {} m{:.1f} dv({:.0f},{:.0f},{:.0f})", n, t.e->body->motion.GetMass(), (v1[0] - before[0]) * kU,
				(v1[1] - before[1]) * kU, (v1[2] - before[2]) * kU);
		}
		if (!missing.empty()) {
			out += " | not found: " + missing;
		}
		return out;
	}

	int CapSpin(RagdollBackup& a_backup, RE::NiAVObject* a_currentRoot, float a_maxRad)
	{
		if (a_maxRad <= 0.0f || a_backup.Empty() || !a_currentRoot || a_currentRoot != a_backup.root.get()) {
			return 0;
		}
		int n = 0;
		std::unordered_set<RE::hkpRigidBody*> seen;
		for (auto& e : a_backup.entries) {
			if (e.hidden || !StillOwns(e) || !seen.insert(e.body).second) {
				continue;
			}
			const auto* w = reinterpret_cast<const float*>(&e.body->motion.angularVelocity);
			const float len = std::sqrt(w[0] * w[0] + w[1] * w[1] + w[2] * w[2]);
			if (len > a_maxRad) {
				const float k = a_maxRad / len;
				e.body->motion.angularVelocity = RE::hkVector4(w[0] * k, w[1] * k, w[2] * k, 0.0f);
				++n;
			}
		}
		return n;
	}
	// [v0.8 11/28] linear speed limit for the visible bodies of a half (game units/s). Battle 6: the lower-half copy appeared
	// INSIDE a fresh corpse (dead ragdolls collide with each other, layer DEADBIP) and the penetration solver shot it to
	// Havok's velocity ceiling (7307 u/s) for 30 frames. Capped, the overlap is pushed apart slowly instead.
	int CapSpeed(RagdollBackup& a_backup, RE::NiAVObject* a_currentRoot, float a_maxUps, float& a_maxSeen)
	{
		if (a_maxUps <= 0.0f || a_backup.Empty() || !a_currentRoot || a_currentRoot != a_backup.root.get()) {
			return 0;
		}
		const float lim = a_maxUps / 69.99125f;
		int n = 0;
		std::unordered_set<RE::hkpRigidBody*> seen;
		for (auto& e : a_backup.entries) {
			if (e.hidden || !StillOwns(e) || !seen.insert(e.body).second) {
				continue;
			}
			const auto* v = reinterpret_cast<const float*>(&e.body->motion.linearVelocity);
			const float len = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
			a_maxSeen = std::max(a_maxSeen, len * 69.99125f);
			if (len > lim) {
				const float k = lim / len;
				e.body->motion.linearVelocity = RE::hkVector4(v[0] * k, v[1] * k, v[2] * k, 0.0f);
				++n;
			}
		}
		return n;
	}
	bool Owns(RagdollBackup::Entry& a_e) { return StillOwns(a_e); }

	float MassRatio(RagdollBackup& a_backup)
	{
		std::unordered_set<RE::hkpRigidBody*> seen;  // Root and COM share one body
		float now = 0.0f, whole = 0.0f;
		for (auto& e : a_backup.entries) {
			if (!e.body || !seen.insert(e.body).second || !StillOwns(e)) {
				continue;
			}
			// visible bodies were never scaled: their current mass is the original; hidden ones keep it in the backup
			const float m0 = e.massScaled && e.invMass[3] > 0.0f ? 1.0f / e.invMass[3] : e.body->motion.GetMass();
			whole += m0;
			if (!e.hidden) {
				now += m0;  // only the visible part is "really" there
			}
		}
		return whole > 0.0f ? std::clamp(now / whole, 0.2f, 1.0f) : 1.0f;
	}

	float ScaleKick(RagdollBackup& a_backup, RE::NiAVObject* a_currentRoot, float a_ratio, RE::NiPoint3& a_lastMeanV, bool& a_hasLast)
	{
		if (a_backup.Empty() || !a_currentRoot || a_currentRoot != a_backup.root.get()) {
			a_hasLast = false;
			return 0.0f;
		}
		RE::NiPoint3 mean{};
		int n = 0;
		int up = 0;
		std::vector<RE::hkpRigidBody*> bodies;
		std::unordered_set<RE::hkpRigidBody*> seen;
		for (auto& e : a_backup.entries) {
			if (!e.body || !seen.insert(e.body).second || !StillOwns(e)) {
				continue;
			}
			bodies.push_back(e.body);
			if (e.hidden) {
				continue;
			}
			const auto* v = reinterpret_cast<const float*>(&e.body->motion.linearVelocity);
			mean += RE::NiPoint3(v[0], v[1], v[2]);
			++n;
		}
		if (!n) {
			a_hasLast = false;
			return 0.0f;
		}
		mean = mean * (1.0f / static_cast<float>(n));
		const RE::NiPoint3 last = a_lastMeanV;
		const bool had = a_hasLast;
		a_lastMeanV = mean;
		a_hasLast = true;
		if (!had) {
			return 0.0f;
		}
		const RE::NiPoint3 dv = mean - last;
		constexpr float kU = 69.99125f;
		// an outside kick: the whole half gains upward speed in one frame and is now moving up (a landing only stops a fall)
		if (dv.z * kU < 120.0f || mean.z * kU < 80.0f) {
			return 0.0f;
		}
		// every visible body got pushed the same way (an internal joint jerk pushes some up, some down)
		for (auto& e : a_backup.entries) {
			if (!e.hidden && e.body && StillOwns(e)) {
				const auto* v = reinterpret_cast<const float*>(&e.body->motion.linearVelocity);
				if (v[2] > last.z) {
					++up;
				}
			}
		}
		if (up * 10 < n * 8) {
			return 0.0f;  // less than 80% pushed up: not an outside impulse
		}
		const RE::NiPoint3 remove = dv * (1.0f - a_ratio);
		std::optional<RE::BSWriteLockGuard> lock;
		if (a_backup.world) {
			lock.emplace(a_backup.world->worldLock);
		}
		for (auto* b : bodies) {
			const auto* v = reinterpret_cast<const float*>(&b->motion.linearVelocity);
			b->motion.linearVelocity = RE::hkVector4(v[0] - remove.x, v[1] - remove.y, v[2] - remove.z, 0.0f);
		}
		a_lastMeanV = mean - remove;
		return remove.z * kU;
	}

	void NoteVelocities(RagdollBackup& a_backup, RE::NiAVObject* a_currentRoot, ImpulseState& a_state)
	{
		if (a_backup.Empty() || !a_currentRoot || a_currentRoot != a_backup.root.get()) {
			a_state.has = false;
			a_state.lastV.clear();
			return;
		}
		a_state.lastV.clear();
		for (auto& e : a_backup.entries) {
			if (!e.body || !StillOwns(e) || a_state.lastV.contains(e.body)) {
				continue;
			}
			const auto* v = reinterpret_cast<const float*>(&e.body->motion.linearVelocity);
			a_state.lastV.emplace(e.body, RE::NiPoint3(v[0], v[1], v[2]));
		}
		a_state.has = !a_state.lastV.empty();
	}

	ImpulseResult NormalizeImpulse(RagdollBackup& a_backup, RE::NiAVObject* a_currentRoot, ImpulseState& a_state, float a_maxUp)
	{
		ImpulseResult r;
		if (a_backup.Empty() || !a_currentRoot || a_currentRoot != a_backup.root.get()) {
			a_state.has = false;
			a_state.lastV.clear();
			return r;
		}
		if (!a_state.has) {
			NoteVelocities(a_backup, a_currentRoot, a_state);
			return r;
		}
		struct Body
		{
			RE::hkpRigidBody* b;
			bool hidden;
			float m;   // current mass
			float m0;  // original mass
			RE::NiPoint3 v;
			RE::NiPoint3 last;
		};
		std::vector<Body> bodies;
		std::unordered_set<RE::hkpRigidBody*> seen;
		for (auto& e : a_backup.entries) {
			if (!e.body || !seen.insert(e.body).second || !StillOwns(e)) {
				continue;
			}
			auto it = a_state.lastV.find(e.body);
			if (it == a_state.lastV.end()) {
				continue;
			}
			const auto* v = reinterpret_cast<const float*>(&e.body->motion.linearVelocity);
			const float m = e.body->motion.GetMass();
			const float m0 = e.massScaled && e.invMass[3] > 0.0f ? 1.0f / e.invMass[3] : m;
			bodies.push_back({ e.body, e.hidden, m, m0, RE::NiPoint3(v[0], v[1], v[2]), it->second });
		}
		RE::NiPoint3 dP{}, dPh{}, dPv{};
		float M = 0.0f, M0 = 0.0f, Mh = 0.0f, Mv = 0.0f;
		for (auto& b : bodies) {
			const RE::NiPoint3 p = (b.v - b.last) * b.m;
			dP += p;
			M += b.m;
			M0 += b.m0;
			if (b.hidden) {
				dPh += p;
				Mh += b.m;
			} else {
				dPv += p;
				Mv += b.m;
			}
		}
		constexpr float kU = 69.99125f;
		if (M <= 0.0f || M0 <= 0.0f || Mh <= 0.0f || Mv <= 0.0f) {
			NoteVelocities(a_backup, a_currentRoot, a_state);
			return r;
		}
		const RE::NiPoint3 dvh = dPh * (1.0f / Mh);
		const RE::NiPoint3 dvv = dPv * (1.0f / Mv);
		r.systemDvz = dP.z / M * kU;
		r.hiddenDvz = dvh.z * kU;
		r.visibleDvz = dvv.z * kU;
		r.momentum = dP.Length() * kU;
		// an impulse from outside: hidden bodies (mass /4, never touching anything) jumped > 250 u/s and at least twice as
		// much as the visible ones. A landing or a hit on the floor pushes the VISIBLE bodies, joint jerks move both ways.
		const float hLen = dvh.Length() * kU;
		const float vLen = dvv.Length() * kU;
		if (hLen > 250.0f && hLen > 2.0f * vLen) {
			RE::NiPoint3 want = dP * (1.0f / M0);  // what the same momentum gives the whole original corpse
			// rise limit: mean upward speed of the visible bodies after the fix
			if (a_maxUp > 0.0f) {
				float vz = 0.0f;
				for (auto& b : bodies) {
					if (!b.hidden) {
						vz += (b.last.z + want.z) * b.m;
					}
				}
				vz /= Mv;
				const float limit = a_maxUp / kU;
				if (vz > limit) {
					r.capped = (vz - limit) * kU;
					want.z -= vz - limit;
				}
			}
			std::optional<RE::BSWriteLockGuard> lock;
			if (a_backup.world) {
				lock.emplace(a_backup.world->worldLock);
			}
			for (auto& b : bodies) {
				const RE::NiPoint3 nv = b.last + want;
				b.b->motion.linearVelocity = RE::hkVector4(nv.x, nv.y, nv.z, 0.0f);
			}
			r.corrected = true;
			r.wholeDvz = want.z * kU;
		}
		NoteVelocities(a_backup, a_currentRoot, a_state);
		return r;
	}

	RE::NiAVObject* Body3D(RE::TESObjectREFR* a_ref)
	{
		if (!a_ref) {
			return nullptr;
		}
		if (a_ref->IsPlayerRef()) {
			if (auto* actor = a_ref->As<RE::Actor>()) {
				if (auto* third = actor->Get3D1(false)) {
					return third;
				}
			}
		}
		return a_ref->Get3D();
	}

	int EnsureVisibleGravity(RagdollBackup& a_backup)
	{
		int fixed = 0;
		for (auto& e : a_backup.entries) {
			if (e.hidden || !e.body || !StillOwns(e)) {
				continue;
			}
			// [v11e] a keyframed / fixed body ignores gravity and the engine rewrites the factor when it turns it dynamic
			// (tester split of a standing NPC, Snap #9 10:26: m4 g0 at f1 -> m2 g0 for good): only dynamic bodies are fixed
			const auto mt = e.body->motion.type.get();
			if (mt == RE::hkpMotion::MotionType::kKeyframed || mt == RE::hkpMotion::MotionType::kFixed) {
				continue;
			}
			if (static_cast<float>(e.body->motion.gravityFactor) < 0.5f) {
				SetHalfFloat(e.body->motion.gravityFactor, 1.0f);
				++fixed;
			}
		}
		return fixed;
	}

	namespace
	{
		// havok hkTransform memory: rotation = 3 column hkVector4s (floats 0-3, 4-7, 8-11), translation floats 12-14
		void ReadXf(const RE::hkpRigidBody* a_b, float a_r[9], float a_p[3])
		{
			const auto* t = reinterpret_cast<const float*>(&a_b->motion.motionState.transform);
			for (int r = 0; r < 3; ++r) {
				for (int c = 0; c < 3; ++c) {
					a_r[r * 3 + c] = t[c * 4 + r];
				}
				a_p[r] = t[12 + r];
			}
		}
		void MulT(const float a[9], const float b[9], float o[9])  // a^T * b
		{
			for (int r = 0; r < 3; ++r)
				for (int c = 0; c < 3; ++c)
					o[r * 3 + c] = a[0 * 3 + r] * b[0 * 3 + c] + a[1 * 3 + r] * b[1 * 3 + c] + a[2 * 3 + r] * b[2 * 3 + c];
		}
		void Mul(const float a[9], const float b[9], float o[9])
		{
			for (int r = 0; r < 3; ++r)
				for (int c = 0; c < 3; ++c)
					o[r * 3 + c] = a[r * 3 + 0] * b[0 * 3 + c] + a[r * 3 + 1] * b[1 * 3 + c] + a[r * 3 + 2] * b[2 * 3 + c];
		}
	}

	int StartKeyframe(RagdollBackup& a_backup, float a_massDivisor, bool a_passive, float a_passiveDamping)
	{
		if (a_backup.Empty() || !a_backup.anchor || a_backup.anchorIdx < 0 || !StillOwns(a_backup.entries[a_backup.anchorIdx])) {
			return 0;
		}
		std::optional<RE::BSWriteLockGuard> lock;
		if (a_backup.world) {
			lock.emplace(a_backup.world->worldLock);
		}
		float ra[9], pa[3];
		ReadXf(a_backup.anchor, ra, pa);
		a_backup.keyRel.assign(a_backup.entries.size(), {});
		std::unordered_set<RE::hkpRigidBody*> done;
		int n = 0;
		for (std::size_t i = 0; i < a_backup.entries.size(); ++i) {
			auto& e = a_backup.entries[i];
			if (!e.hidden || !StillOwns(e) || !done.insert(e.body).second) {
				continue;
			}
			float rb[9], pb[3];
			ReadXf(e.body, rb, pb);
			auto& k = a_backup.keyRel[i];
			MulT(ra, rb, k.r);
			const float d[3] = { pb[0] - pa[0], pb[1] - pa[1], pb[2] - pa[2] };
			for (int r = 0; r < 3; ++r) {
				k.p[r] = ra[0 * 3 + r] * d[0] + ra[1 * 3 + r] * d[1] + ra[2 * 3 + r] * d[2];   // anchor^T * d
			}
			k.ok = true;
			++n;
		}
		// [v32k] light remnant: its joint to the visible half carries only a fraction of the keyframe's momentum (no runaway loop).
		// Its velocity is rewritten every frame, so an outside impulse (EBT spasm) on a light body cannot pile up either.
		if (a_massDivisor > 1.0f) {
			std::unordered_set<RE::hkpRigidBody*> scaled;
			for (auto& e : a_backup.entries) {
				if (!e.hidden || !StillOwns(e) || !scaled.insert(e.body).second) {
					continue;
				}
				if (ZeroMass(reinterpret_cast<const float*>(&e.body->motion.inertiaAndMassInv))) {
					continue;   // [v49h47] infinite mass right now (engine keyframing): not scaled, not recorded
				}
				if (!e.massScaled) {
					std::memcpy(e.invMass, &e.body->motion.inertiaAndMassInv, sizeof(e.invMass));
					e.massScaled = true;
				}
				auto* f = reinterpret_cast<float*>(&e.body->motion.inertiaAndMassInv);
				for (int i = 0; i < 4; ++i) {
					f[i] *= a_massDivisor;
				}
				std::memcpy(e.keyInv, f, sizeof(e.keyInv));   // [v49h48] see KeepKeyMass
				e.keyMass = true;
			}
		}
		a_backup.keyMassDiv = a_massDivisor > 1.0f ? a_massDivisor : 1.0f;
		a_backup.keyPassive = a_passive;   // [v32r] never write its velocity - damped, light, non-colliding, gravity-free
		a_backup.keyDamping = std::max(0.0f, a_passiveDamping);
		a_backup.keyframe = true;
		a_backup.runawayFor = 0.0f;
		int direct = 0;
		EnforceSplit(a_backup, direct);   // non-colliding, no gravity, no damping
		return n;
	}

	void StopKeyframe(RagdollBackup& a_backup)
	{
		if (!a_backup.keyframe) {
			return;
		}
		std::optional<RE::BSWriteLockGuard> lock;
		if (a_backup.world) {
			lock.emplace(a_backup.world->worldLock);
		}
		for (auto& e : a_backup.entries) {
			if (e.keyMass && StillOwns(e) && a_backup.keyMassDiv > 1.0f) {
				auto* f = reinterpret_cast<float*>(&e.body->motion.inertiaAndMassInv);
				for (int i = 0; i < 4; ++i) {
					f[i] /= a_backup.keyMassDiv;   // undo only our part (a Physics.fHiddenMassDivisor scaling stays)
				}
			}
			e.keyMass = false;
		}
		a_backup.keyframe = false;
		a_backup.keyPassive = false;
		int direct = 0;
		EnforceSplit(a_backup, direct);   // back to the normal hidden remnant (world-only layer, gravity)
	}

	int KeepKeyMass(RagdollBackup& a_backup, RE::NiAVObject* a_currentRoot, RagdollBackup* a_twin, RE::NiAVObject* a_twinRoot, std::string* a_names)
	{
		if (!a_backup.keyframe || a_backup.keyMassDiv <= 1.0f || a_backup.Empty() || !a_currentRoot || a_currentRoot != a_backup.root.get()) {
			return 0;
		}
		std::optional<RE::BSWriteLockGuard> lock;
		if (a_backup.world) {
			lock.emplace(a_backup.world->worldLock);
		}
		// [v49h48d] the other half's VISIBLE bodies carry the same bones at their real mass (same skeleton): the reference for what a
		// hidden body weighs. Test 12/15 14:02:31 (same-session load): the "engine value" of 4 of 9 upper remnants was already light
		// ('NPC Root' 1.6, thighs / calves 0.2 = their mass / 50 - the load kept the light state while the first tick saw them
		// keyframed / changed) and the guard divided once more (0.03 / 0.004 kg = mass / 2500): a few-gram body on a 9 kg joint
		// partner is what a constraint solver cannot hold still. A value already in the light range is adopted, not divided again;
		// one that came out far lighter than mass / divisor is brought back to it.
		std::unordered_map<std::string, float> twin;
		std::unordered_map<std::string, std::array<float, 4>> twinInv;   // [v49h48i] the bone's real inverse inertia (xyz) and mass (w)
		if (a_twin && a_twinRoot && a_twin->world == a_backup.world && !a_twin->Empty() && a_twinRoot == a_twin->root.get()) {
			for (auto& t : a_twin->entries) {
				if (!t.hidden && t.node && StillOwns(t)) {
					const auto* ti = reinterpret_cast<const float*>(&t.body->motion.inertiaAndMassInv);
					if (ti[3] > 0.0f) {
						twin.emplace(t.node->name.c_str(), 1.0f / ti[3]);
						if (ti[0] > 0.0f && ti[1] > 0.0f && ti[2] > 0.0f) {
							twinInv.emplace(t.node->name.c_str(), std::array<float, 4>{ ti[0], ti[1], ti[2], ti[3] });
						}
					}
				}
			}
		}
		constexpr float kLightCeiling = 1.8f;   // no real ragdoll body weighs less than 2.0 here ([Posture] 12/14-15: min 2.0); mass / 50 of the
		                                        // heaviest (root, 77 kg) is 1.54
		const float div = a_backup.keyMassDiv * a_backup.sevMassDiv;
		std::unordered_set<RE::hkpRigidBody*> done;
		int n = 0;
		for (auto& e : a_backup.entries) {
			if (!e.hidden || !StillOwns(e) || !done.insert(e.body).second) {
				continue;
			}
			auto* f = reinterpret_cast<float*>(&e.body->motion.inertiaAndMassInv);
			if (ZeroMass(f)) {
				continue;   // infinite mass right now (engine keyframing) - looked at again next frame
			}
			const float m0 = 1.0f / f[3];
			const auto tw = e.node ? twin.find(e.node->name.c_str()) : twin.end();
			const float ref = tw != twin.end() ? tw->second : 0.0f;   // the bone's real mass, 0 = not known
			bool changed = !e.keyMass;
			if (e.keyMass) {
				for (int i = 0; i < 4 && !changed; ++i) {
					changed = std::fabs(f[i] - e.keyInv[i]) > 1e-4f * std::max(1.0f, std::fabs(e.keyInv[i]));
				}
			}
			const bool tooLight = ref > 0.0f && m0 < ref / div * 0.25f;   // < a quarter of the intended light mass
			if (!changed && !tooLight) {
				continue;
			}
			const bool alreadyLight = ref > 0.0f ? m0 < ref / 5.0f : m0 < kLightCeiling;
			float factor = 1.0f;   // multiplies the inverse mass / inertia
			const char* why = "";
			if (tooLight) {
				factor = m0 / (ref / div);   // up to mass / divisor of the twin bone
				why = "too light";
			} else if (!alreadyLight) {
				factor = div;
				why = "reset";
			} else {
				why = "already light";
			}
			// [v49h48e] diagnostic only: how far the body's inverse inertia / mass ratio moved from the one we gave it. Test 12/15 21:36-21:40
			// (54 restored splits): the engine multiplies the hidden bodies' inverse inertia by exactly 1.5 after every load, on every
			// split - also on all the halves that lie still - so it is not what sinks T6 #30; nothing is changed for it.
			float inertiaOff = 1.0f;
			if (e.keyMass && e.keyInv[3] > 0.0f && f[3] > 0.0f) {
				for (int i = 0; i < 3; ++i) {
					const float want = e.keyInv[i] / e.keyInv[3] * f[3];
					if (want > 0.0f && f[i] > 0.0f) {
						const float q = f[i] / want;
						if (std::fabs(std::log(q)) > std::fabs(std::log(inertiaOff))) inertiaOff = q;
					}
				}
			}
			// [v49h48i] user 12/16 12:09 (sinking halves, evidence first). The engine's post-load "reset" puts back the hidden body's
			// MASS but not its inertia: right before this, the inverse inertia stood x50 against the mass (the light inertia kept, the
			// mass made full again - 46 of 46 bodies at the 2nd / 3rd load of one save, run11 / run12). Multiplying all four values by
			// the divisor then left the inertia 50 times too small for the mass (inverse x2500 of the bone's real one), and the same
			// wrong value was stored as the "original" below, put back at the next save / park and found again at the next load - it
			// grew every load. Those light, spinning bodies are what the joint solver threw at 3000-70000 u/s in the second before the
			// cut (12:54:52 run12: 9 of 9 upper remnants, worst gap 959 u at +0.86 s; the 2nd-load gaps 200-400 u, the 3rd 1200-12966 u),
			// and the drawn upper half and its bowel followed the remnant's pelvis under the floor. The loads with no such reset
			// (run13: three loads, no MassGuard line) had none of it. Now the light value is the bone's real one (the other half's
			// same visible bone) / divisor - mass AND inertia - and without a twin the inertia keeps the ratio it had to the mass.
			float g[4];
			const auto ti = e.node ? twinInv.find(e.node->name.c_str()) : twinInv.end();
			const bool fromTwin = ti != twinInv.end() && (tooLight || !alreadyLight || std::fabs(std::log(inertiaOff)) > std::log(1.1f));
			if (fromTwin) {
				for (int i = 0; i < 4; ++i) g[i] = ti->second[i] * div;
				if (!tooLight && alreadyLight) why = "already light, inertia off";
			} else {
				g[3] = f[3] * factor;
				for (int i = 0; i < 3; ++i) {
					g[i] = (e.keyMass && e.keyInv[3] > 0.0f && e.keyInv[i] > 0.0f) ? e.keyInv[i] / e.keyInv[3] * g[3] : f[i] * factor;
				}
			}
			for (int i = 0; i < 4; ++i) {
				f[i] = g[i];
				e.invMass[i] = f[i] / div;   // the original for RestoreRagdoll: the light value x divisor
			}
			e.massScaled = true;
			std::memcpy(e.keyInv, f, sizeof(e.keyInv));
			e.keyMass = true;
			++n;
			if (a_names && a_names->size() < 900 && e.node) {
				*a_names += std::format(" '{}' {:.2f}->{:.2f} ({}{}{})", e.node->name.c_str(), m0, 1.0f / f[3], why,
					ref > 0.0f ? std::format(", twin {:.1f}", ref) : std::string{},
					std::fabs(inertiaOff - 1.0f) > 0.01f ? std::format(", inverse inertia x{:.3g}", inertiaOff) : std::string{});
				if (a_names->size() < 900) *a_names += fromTwin ? " [inertia = twin bone / divisor]" : " [inertia kept to the mass]";
			}
		}
		return n;
	}

	int KeepInert(RagdollBackup& a_backup, RE::NiAVObject* a_currentRoot, std::string* a_names)
	{
		if (a_backup.Empty() || !a_currentRoot || a_currentRoot != a_backup.root.get()) {
			return 0;
		}
		std::optional<RE::BSWriteLockGuard> lock;
		if (a_backup.world) {
			lock.emplace(a_backup.world->worldLock);
		}
		const bool ghost = a_backup.ghost || a_backup.keyframe;
		const float damp = a_backup.keyframe ? (a_backup.keyPassive ? a_backup.keyDamping : 0.0f) : a_backup.ghostDamping;
		std::unordered_set<RE::hkpRigidBody*> done;
		int n = 0;
		for (auto& e : a_backup.entries) {
			if (!e.hidden || !StillOwns(e) || !done.insert(e.body).second) {
				continue;
			}
			auto* rb = e.body;
			const float g = static_cast<float>(rb->motion.gravityFactor);
			const float ld = static_cast<float>(rb->motion.motionState.linearDamping);
			const float ad = static_cast<float>(rb->motion.motionState.angularDamping);
			const float wantG = ghost ? 0.0f : g_hiddenGravity;
			const float wantL = ghost ? damp : (g_hiddenDamping < 0.0f ? e.linDamp : g_hiddenDamping);
			const float wantA = ghost ? damp : (g_hiddenDamping < 0.0f ? e.angDamp : g_hiddenDamping);
			// hkHalf keeps ~3 significant digits
			const bool off = std::fabs(g - wantG) > 0.02f || std::fabs(ld - wantL) > 0.02f * std::max(1.0f, wantL) || std::fabs(ad - wantA) > 0.02f * std::max(1.0f, wantA);
			if (!off) {
				continue;
			}
			MakeInert(e, ghost, damp);
			++n;
			if (a_names && a_names->size() < 700 && e.node) {
				const auto* v = reinterpret_cast<const float*>(&rb->motion.linearVelocity);
				*a_names += std::format(" '{}' gravity {:.2f} damping {:.2f}/{:.2f} (speed {:.0f} u/s) -> {:.2f} / {:.2f}", e.node->name.c_str(), g, ld, ad,
					std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]) * 69.99125f, wantG, wantL);
			}
		}
		return n;
	}

	float StillHidden(RagdollBackup& a_backup, RE::NiAVObject* a_currentRoot, std::string* a_who)
	{
		if (a_backup.Empty() || !a_currentRoot || a_currentRoot != a_backup.root.get() || !a_backup.anchor || a_backup.anchorIdx < 0 ||
			!StillOwns(a_backup.entries[a_backup.anchorIdx])) {
			return -1.0f;
		}
		std::optional<RE::BSWriteLockGuard> lock;
		if (a_backup.world) {
			lock.emplace(a_backup.world->worldLock);
		}
		const auto va = a_backup.anchor->motion.linearVelocity;
		const auto wa = a_backup.anchor->motion.angularVelocity;
		float worst = 0.0f;
		std::unordered_set<RE::hkpRigidBody*> done;
		for (auto& e : a_backup.entries) {
			if (!e.hidden || !StillOwns(e) || !done.insert(e.body).second) {
				continue;
			}
			const auto* v = reinterpret_cast<const float*>(&e.body->motion.linearVelocity);
			const float sp = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]) * 69.99125f;
			if (sp > worst) {
				worst = sp;
				if (a_who && e.node) *a_who = e.node->name.c_str();
			}
			e.body->motion.linearVelocity = va;
			e.body->motion.angularVelocity = wa;
		}
		return worst;
	}

	bool AnchorPos(RagdollBackup& a_backup, RE::NiAVObject* a_currentRoot, float a_out[3])
	{
		if (a_backup.Empty() || !a_currentRoot || a_currentRoot != a_backup.root.get() || !a_backup.anchor || a_backup.anchorIdx < 0 ||
			!StillOwns(a_backup.entries[a_backup.anchorIdx])) {
			return false;
		}
		float r[9], p[3];
		ReadXf(a_backup.anchor, r, p);
		for (int i = 0; i < 3; ++i) {
			a_out[i] = p[i] * 69.99125f;
		}
		return true;
	}

	float AnchorUpSpeed(RagdollBackup& a_backup, RE::NiAVObject* a_currentRoot)
	{
		if (a_backup.Empty() || !a_currentRoot || a_currentRoot != a_backup.root.get() || !a_backup.anchor || a_backup.anchorIdx < 0 ||
			!StillOwns(a_backup.entries[a_backup.anchorIdx])) {
			return -1e9f;
		}
		return reinterpret_cast<const float*>(&a_backup.anchor->motion.linearVelocity)[2] * 69.99125f;
	}

	int KeyframeHidden(RagdollBackup& a_backup, RE::NiAVObject* a_currentRoot, float a_dt, float& a_worstGap)
	{
		a_worstGap = 0.0f;
		if (!a_backup.keyframe || a_backup.Empty() || !a_currentRoot || a_currentRoot != a_backup.root.get() || a_backup.anchorIdx < 0 ||
			!StillOwns(a_backup.entries[a_backup.anchorIdx]) || a_dt <= 1e-4f) {
			return 0;
		}
		std::optional<RE::BSWriteLockGuard> lock;
		if (a_backup.world) {
			lock.emplace(a_backup.world->worldLock);
		}
		float ra[9], pa[3];
		ReadXf(a_backup.anchor, ra, pa);
		const auto* va = reinterpret_cast<const float*>(&a_backup.anchor->motion.linearVelocity);
		const auto* wa = reinterpret_cast<const float*>(&a_backup.anchor->motion.angularVelocity);
		const float inv = 1.0f / a_dt;
		constexpr float kMaxLin = 6.0f;    // [v32k] havok units/s of correction (420 game units/s; was 20 = 1400)
		constexpr float kMaxAng = 20.0f;   // rad/s of correction
		int n = 0;
		for (std::size_t i = 0; i < a_backup.entries.size() && i < a_backup.keyRel.size(); ++i) {
			auto& e = a_backup.entries[i];
			const auto& k = a_backup.keyRel[i];
			if (!k.ok || !StillOwns(e)) {
				continue;
			}
			float rb[9], pb[3];
			ReadXf(e.body, rb, pb);
			float rt[9];
			Mul(ra, k.r, rt);
			float pt[3];
			for (int r = 0; r < 3; ++r) {
				pt[r] = pa[r] + ra[r * 3 + 0] * k.p[0] + ra[r * 3 + 1] * k.p[1] + ra[r * 3 + 2] * k.p[2];
			}
			// linear: the anchor's rigid motion at the target + the gap closed in one step (clamped)
			const float rr[3] = { pt[0] - pa[0], pt[1] - pa[1], pt[2] - pa[2] };
			float cl[3] = { (pt[0] - pb[0]) * inv, (pt[1] - pb[1]) * inv, (pt[2] - pb[2]) * inv };
			const float gap = std::sqrt((pt[0] - pb[0]) * (pt[0] - pb[0]) + (pt[1] - pb[1]) * (pt[1] - pb[1]) + (pt[2] - pb[2]) * (pt[2] - pb[2]));
			a_worstGap = std::max(a_worstGap, gap * 69.99125f);
			const float cm = std::sqrt(cl[0] * cl[0] + cl[1] * cl[1] + cl[2] * cl[2]);
			if (cm > kMaxLin) {
				for (float& x : cl) x *= kMaxLin / cm;
			}
			const float v[3] = { va[0] + (wa[1] * rr[2] - wa[2] * rr[1]) + cl[0], va[1] + (wa[2] * rr[0] - wa[0] * rr[2]) + cl[1],
				va[2] + (wa[0] * rr[1] - wa[1] * rr[0]) + cl[2] };
			// angular: rotation error R_t * R_b^T as axis * angle
			float rbt[9];
			for (int r = 0; r < 3; ++r)
				for (int c = 0; c < 3; ++c)
					rbt[r * 3 + c] = rb[c * 3 + r];
			float re[9];
			Mul(rt, rbt, re);
			const float tr = std::clamp((re[0] + re[4] + re[8] - 1.0f) * 0.5f, -1.0f, 1.0f);
			const float ang = std::acos(tr);
			float ax[3] = { re[7] - re[5], re[2] - re[6], re[3] - re[1] };
			const float sn = std::sqrt(ax[0] * ax[0] + ax[1] * ax[1] + ax[2] * ax[2]);
			float wc[3] = { 0.0f, 0.0f, 0.0f };
			if (sn > 1e-6f && ang > 1e-5f) {
				const float m = std::min(ang * inv, kMaxAng) / sn;
				wc[0] = ax[0] * m, wc[1] = ax[1] * m, wc[2] = ax[2] * m;
			}
			if (a_backup.keyPassive) {   // [v32r] measured only (distance from the split pose) - no velocity motor
				++n;
				continue;
			}
			e.body->motion.linearVelocity = RE::hkVector4(v[0], v[1], v[2], 0.0f);
			e.body->motion.angularVelocity = RE::hkVector4(wa[0] + wc[0], wa[1] + wc[1], wa[2] + wc[2], 0.0f);
			++n;
		}
		return n;
	}

	// [v49h48e] diagnostic: the VISIBLE bodies of a half between the preparation and the cut - test 12/15 15:45:09 (an older save loaded in
	// the same session): the restored upper half #30 went through the floor at 700 u/s before the cut and came back 30 s later. Which of
	// its visible bodies cannot touch the floor (layer, no-collision bit, out of the world, keyframed / infinite mass, gravity)?
	std::string VisibleBodyReport(RagdollBackup& a_backup, RE::NiAVObject* a_currentRoot)
	{
		if (a_backup.Empty() || !a_currentRoot || a_currentRoot != a_backup.root.get()) {
			return "no backup";
		}
		std::unordered_set<RE::hkpRigidBody*> done;
		std::map<std::uint32_t, int> layers;
		int n = 0, nocol = 0, out = 0, grav0 = 0, inf = 0, keyed = 0;
		float lowZ = 1e9f, sumVz = 0.0f;
		std::string lowName, odd;
		for (auto& e : a_backup.entries) {
			if (e.hidden || !StillOwns(e) || !done.insert(e.body).second) continue;
			++n;
			const std::uint32_t f = Filter(e.body);
			const std::uint32_t layer = f & 0x7F;
			++layers[layer];
			const bool nc = (f & (1u << 14)) != 0;
			const bool inW = e.body->world != nullptr;
			const float g = static_cast<float>(e.body->motion.gravityFactor);
			const float im = reinterpret_cast<const float*>(&e.body->motion.inertiaAndMassInv)[3];
			const int mt = static_cast<int>(e.body->motion.type.get());
			float r[9], p[3];
			ReadXf(e.body, r, p);
			const auto* v = reinterpret_cast<const float*>(&e.body->motion.linearVelocity);
			const float z = p[2] * 69.99125f;
			sumVz += v[2] * 69.99125f;
			if (z < lowZ) {
				lowZ = z;
				lowName = e.node ? e.node->name.c_str() : "?";
			}
			nocol += nc;
			out += !inW;
			grav0 += g == 0.0f;
			inf += im == 0.0f;
			keyed += mt == 4 || mt == 5;
			if ((nc || !inW || g == 0.0f || im == 0.0f || mt == 4 || mt == 5 || layer != 32) && odd.size() < 400) {
				odd += std::format(" '{}' L{}{}{} g{:.1f} 1/m {:.3f} m{} z{:.0f}", e.node ? e.node->name.c_str() : "?", layer, nc ? " NOCOL" : "",
					inW ? "" : " OUT", g, im, mt, z);
			}
		}
		std::string ls;
		for (auto& [l, c] : layers) ls += std::format(" L{}x{}", l, c);
		return std::format("{} visible:{} | no-collision {} | out of the world {} | gravity 0 {} | infinite mass {} | keyframed {} | lowest z {:.0f} '{}' | mean vz {:.0f} u/s{}",
			n, ls, nocol, out, grav0, inf, keyed, lowZ, lowName, n ? sumVz / n : 0.0f, odd.empty() ? std::string() : " | odd:" + odd);
	}

	// [v49h48h] diagnostic: the joints the havok world really has on a half's bodies right now (hkpEntity constraintsMaster / Slave, not
	// the bhk wrapper list). Run9/run10 12/15: on the 2nd / 3rd F9 of one quicksave the upper half's hidden remnant (gravity 0, no
	// collision, light) is still at +0.3 s, then from ~+0.45 s gains 2000-60000 u/s per tick and drags the visible half under the floor;
	// on the 1st load of the same save, from the same start, it stays still. Something drives it - a joint that should not be there
	// (to the other half, to another object, a duplicate) would show here.
	std::string LiveConstraintReport(RagdollBackup& a_backup, RE::NiAVObject* a_currentRoot, RagdollBackup* a_twin)
	{
		if (a_backup.Empty() || !a_currentRoot || a_currentRoot != a_backup.root.get()) {
			return "no backup";
		}
		std::unordered_map<const void*, std::pair<bool, const char*>> mine;  // live body -> hidden, name
		for (auto& e : a_backup.entries) {
			if (StillOwns(e)) mine[e.body] = { e.hidden, e.node ? e.node->name.c_str() : "?" };
		}
		std::unordered_set<const void*> twin;  // pointer compare only, never dereferenced
		if (a_twin && !a_twin->Empty()) {
			for (auto& e : a_twin->entries) twin.insert(e.body);
		}
		std::unordered_set<const void*> seen;
		std::map<std::pair<const void*, const void*>, int> pairs;
		int total = 0, hh = 0, hv = 0, vv = 0, toTwin = 0, foreign = 0, nullEnt = 0, outW = 0, noOwner = 0;
		std::string odd;
		int contacts = 0, hiddenContacts = 0;
		std::string hiddenContactNames;
		auto visit = [&](RE::hkpConstraintInstance* a_c) {
			if (!a_c || !seen.insert(a_c).second) return;
			const void* a = a_c->entities[0];
			const void* b = a_c->entities[1];
			if (a_c->data && a_c->data->GetType() == RE::hkpConstraintData::kContact) {   // a touch, not a joint
				++contacts;
				for (const void* x : { a, b }) {
					auto it = x ? mine.find(x) : mine.end();
					if (it != mine.end() && it->second.first) {
						++hiddenContacts;
						if (hiddenContactNames.size() < 200) hiddenContactNames += std::format(" '{}'", it->second.second);
					}
				}
				return;
			}
			++total;
			if (!a || !b) {
				++nullEnt;
				return;
			}
			const auto mm = std::minmax(a, b);
			++pairs[{ mm.first, mm.second }];
			if (!a_c->owner) ++noOwner;
			for (const void* x : { a, b }) {
				if (!reinterpret_cast<const RE::hkpWorldObject*>(x)->world) ++outW;
			}
			auto ia = mine.find(a);
			auto ib = mine.find(b);
			if (ia != mine.end() && ib != mine.end()) {
				const int h = static_cast<int>(ia->second.first) + static_cast<int>(ib->second.first);
				(h == 2 ? hh : h == 1 ? hv : vv)++;
				return;
			}
			const void* other = ia == mine.end() ? a : b;
			const auto& self = ia == mine.end() ? ib->second : ia->second;
			const bool tw = twin.contains(other);
			tw ? ++toTwin : ++foreign;
			if (odd.size() < 600) {
				auto* ob = reinterpret_cast<const RE::hkpRigidBody*>(other);
				float r[9], p[3];
				ReadXf(ob, r, p);
				odd += std::format(" {}'{}'->{} (z {:.0f}, m{}, L{}, {})", self.first ? "hidden " : "", self.second, tw ? "OTHER HALF" : "SOMETHING ELSE",
					p[2] * 69.99125f, static_cast<int>(ob->motion.type.get()), Filter(const_cast<RE::hkpRigidBody*>(ob)) & 0x7F,
					ob->world ? "in a world" : "OUT");
			}
		};
		for (auto& [ent, info] : mine) {
			auto* en = reinterpret_cast<const RE::hkpEntity*>(ent);
			struct SmallArr { const RE::hkConstraintInternal* data; std::uint16_t size; };   // hkSmallArray layout (members private)
			const auto& sm = *reinterpret_cast<const SmallArr*>(&en->constraintsMaster);
			for (std::uint16_t i = 0; i < sm.size && sm.data; ++i) visit(sm.data[i].constraint);
			for (auto* c : en->constraintsSlave) visit(c);
		}
		int dup = 0;
		for (auto& [k, v] : pairs) {
			if (v > 1) dup += v - 1;
		}
		return std::format("{} live joint(s): hidden-hidden {} | hidden-visible {} | visible-visible {} | to the other half {} | to something else {} | duplicate pairs {} | entity missing {} | entity out of the world {} | no owner {} | contacts {} (on hidden bodies {}{}){}",
			total, hh, hv, vv, toTwin, foreign, dup, nullEnt, outW, noOwner, contacts, hiddenContacts, hiddenContactNames, odd.empty() ? std::string() : " |" + odd);
	}

	// [v49h48h] diagnostic: where the drawn skeleton is against the havok bodies. Test 12/16 12:53-12:57 (one save loaded three times from
	// the Esc menu): the visible bodies of the upper halves lay on the floor (lowest z 4), the tour camera, aimed at the halves' bone
	// nodes, was under the floor, the bowel ropes' trunk-bone floor -210 .. -520 u and the hidden remnant 1200-12966 u off its pose.
	std::string NodeVsBodyReport(RagdollBackup& a_backup, RE::NiAVObject* a_currentRoot)
	{
		if (a_backup.Empty() || !a_currentRoot || a_currentRoot != a_backup.root.get()) {
			return "no backup";
		}
		std::string r;
		for (const char* nm : { "NPC Pelvis [Pelv]", "NPC Spine1 [Spn1]", "NPC Head [Head]", "NPC L Calf [LClf]" }) {
			auto* n = a_currentRoot->GetObjectByName(nm);
			float bz = 0.0f;
			bool have = false, hid = false;
			for (auto& e : a_backup.entries) {
				if (e.node.get() == n && StillOwns(e)) {
					float rr[9], p[3];
					ReadXf(e.body, rr, p);
					bz = p[2] * 69.99125f;
					have = true;
					hid = e.hidden;
					break;
				}
			}
			if (!n) continue;
			r += std::format(" {}{}: node z {:.0f}{}", hid ? "hidden " : "", nm, n->world.translate.z, have ? std::format(" body z {:.0f} (node-body {:.0f})", bz, n->world.translate.z - bz) : std::string(" no body"));
		}
		return r;
	}

	std::string HiddenGapReport(RagdollBackup& a_backup, RE::NiAVObject* a_currentRoot, float& a_worst)
	{
		// [v49h47] diagnostic: which hidden body is farthest from its place relative to the anchor (keyRel), where it is, how fast
		a_worst = -1.0f;
		if (a_backup.Empty() || !a_currentRoot || a_currentRoot != a_backup.root.get() || !a_backup.anchor || a_backup.anchorIdx < 0 ||
			a_backup.anchorIdx >= static_cast<int>(a_backup.entries.size()) || !StillOwns(a_backup.entries[a_backup.anchorIdx]) ||
			a_backup.keyRel.size() != a_backup.entries.size()) {
			return "no keyframe relation";
		}
		float ra[9], pa[3];
		ReadXf(a_backup.anchor, ra, pa);
		std::string worstName;
		float wz = 0.0f, wv = 0.0f, wSel = 0.0f, wInvM = 0.0f, wDv = 0.0f, wDvz = 0.0f, wDamp = 0.0f;
		std::uint32_t wl = 0;
		// velocity change since this report last ran (per body, diagnostic): joint forces of a gravity-free, damped remnant cannot
		// speed it up for long - a body that gains speed every frame is driven from outside
		static std::unordered_map<const void*, std::array<float, 3>> s_lastV;
		float maxDv = 0.0f;
		std::string maxDvName;
		int n = 0, far = 0;
		for (std::size_t i = 0; i < a_backup.entries.size(); ++i) {
			auto& e = a_backup.entries[i];
			const auto& k = a_backup.keyRel[i];
			if (!e.hidden || !k.ok || !StillOwns(e)) continue;
			float rb[9], pb[3];
			ReadXf(e.body, rb, pb);
			float pt[3];
			for (int r = 0; r < 3; ++r) {
				pt[r] = pa[r] + ra[r * 3 + 0] * k.p[0] + ra[r * 3 + 1] * k.p[1] + ra[r * 3 + 2] * k.p[2];
			}
			const float g = std::sqrt((pt[0] - pb[0]) * (pt[0] - pb[0]) + (pt[1] - pb[1]) * (pt[1] - pb[1]) + (pt[2] - pb[2]) * (pt[2] - pb[2])) * 69.99125f;
			++n;
			if (g > 50.0f) ++far;
			const auto* vv = reinterpret_cast<const float*>(&e.body->motion.linearVelocity);
			float dv = 0.0f, dvz = 0.0f;
			if (auto it = s_lastV.find(e.body); it != s_lastV.end()) {
				const float d0 = vv[0] - it->second[0], d1 = vv[1] - it->second[1], d2 = vv[2] - it->second[2];
				dv = std::sqrt(d0 * d0 + d1 * d1 + d2 * d2) * 69.99125f;
				dvz = d2 * 69.99125f;
			}
			s_lastV[e.body] = { vv[0], vv[1], vv[2] };
			if (dv > maxDv) {
				maxDv = dv;
				maxDvName = std::format("'{}' dz {:.0f}", e.node ? e.node->name.c_str() : "?", dvz);
			}
			if (g > a_worst) {
				a_worst = g;
				worstName = e.node ? e.node->name.c_str() : "?";
				wz = pb[2] * 69.99125f;
				const auto* v = reinterpret_cast<const float*>(&e.body->motion.linearVelocity);
				wv = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]) * 69.99125f;
				wSel = static_cast<float>(e.body->motion.gravityFactor);
				wl = Filter(e.body) & 0x7F;
				wInvM = reinterpret_cast<const float*>(&e.body->motion.inertiaAndMassInv)[3];
				wDamp = static_cast<float>(e.body->motion.motionState.linearDamping);
				wDv = dv;
				wDvz = dvz;
			}
		}
		// the joints on the remnant: are their motors on? (a powered ragdoll drives its limbs toward the animation pose; a remnant that
		// collides with nothing and has no gravity moved 106 u away from the cut in 0.5 s after a load, at 150 u/s)
		std::unordered_set<RE::hkpRigidBody*> hidBodies;
		for (auto& e : a_backup.entries) {
			if (e.hidden && StillOwns(e)) hidBodies.insert(e.body);
		}
		std::unordered_set<const void*> seenJ;
		int joints = 0, ragMotors = 0, hingeMotors = 0;
		for (auto& e : a_backup.entries) {
			if (!StillOwns(e) || !e.node) continue;
			ForEachConstraint(BhkOf(e.node.get()), [&](RE::bhkSerializable*, RE::hkpConstraintInstance* a_inst) {
				if (!seenJ.insert(a_inst).second) return;
				auto* b0 = reinterpret_cast<RE::hkpRigidBody*>(a_inst->entities[0]);
				auto* b1 = reinterpret_cast<RE::hkpRigidBody*>(a_inst->entities[1]);
				if (!hidBodies.contains(b0) && !hidBodies.contains(b1)) return;
				++joints;
				auto* d = a_inst->data;
				const int type = d ? d->GetType() : -1;
				if (type == RE::hkpConstraintData::ConstraintType::kRagdoll) {
					if (static_cast<RE::hkpRagdollConstraintData*>(d)->atoms.ragdollMotors.enabled) ++ragMotors;
				} else if (type == RE::hkpConstraintData::ConstraintType::kLimitedHinge) {
					if (static_cast<RE::hkpLimitedHingeConstraintData*>(d)->atoms.angMotor.enabled) ++hingeMotors;
				}
			});
		}
		const auto* av = reinterpret_cast<const float*>(&a_backup.anchor->motion.linearVelocity);
		const std::string an = a_backup.entries[a_backup.anchorIdx].node ? a_backup.entries[a_backup.anchorIdx].node->name.c_str() : "?";
		const float aInvM = reinterpret_cast<const float*>(&a_backup.anchor->motion.inertiaAndMassInv)[3];
		return std::format("worst {:.0f} u '{}' z {:.0f} {:.0f} u/s (dv {:.0f}, dz {:.0f} since last) gravity {:.2f} damping {:.1f} layer {} 1/mass {:.3f} | "
						   "{} of {} hidden > 50 u | biggest dv {:.0f} {} | anchor '{}' z {:.0f} {:.0f} u/s 1/mass {:.3f} | remnant joints {}: ragdoll motors on {}, hinge motors on {}",
			std::max(a_worst, 0.0f), worstName, wz, wv, wDv, wDvz, wSel, wDamp, wl, wInvM, far, n, maxDv, maxDvName, an, pa[2] * 69.99125f,
			std::sqrt(av[0] * av[0] + av[1] * av[1] + av[2] * av[2]) * 69.99125f, aInvM, joints, ragMotors, hingeMotors);
	}

	float VisibleMaxSpeed(RagdollBackup& a_backup, RE::NiAVObject* a_currentRoot)
	{
		if (a_backup.Empty() || !a_currentRoot || a_currentRoot != a_backup.root.get()) {
			return -1.0f;
		}
		float m2 = -1.0f;
		for (auto& e : a_backup.entries) {
			if (e.hidden || !StillOwns(e)) {
				continue;
			}
			const auto* v = reinterpret_cast<const float*>(&e.body->motion.linearVelocity);
			m2 = std::max(m2, v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
		}
		return m2 < 0.0f ? -1.0f : std::sqrt(m2) * 69.99125f;
	}

	int GhostHidden(RagdollBackup& a_backup, RE::NiAVObject* a_currentRoot, float a_damping)
	{
		if (a_backup.Empty() || !a_currentRoot || a_currentRoot != a_backup.root.get()) {
			return 0;
		}
		std::optional<RE::BSWriteLockGuard> lock;
		if (a_backup.world) {
			lock.emplace(a_backup.world->worldLock);
		}
		a_backup.ghost = true;
		a_backup.ghostDamping = std::max(0.0f, a_damping);
		int direct = 0;
		EnforceSplit(a_backup, direct);
		int n = 0;
		for (auto& e : a_backup.entries) {
			if (e.hidden && StillOwns(e)) {
				++n;
			}
		}
		return n;
	}

	int ClampHidden(RagdollBackup& a_backup, RE::NiAVObject* a_currentRoot, float a_maxSpeed)
	{
		if (a_maxSpeed < 0.0f || a_backup.Empty() || !a_currentRoot || a_currentRoot != a_backup.root.get()) {
			return 0;
		}
		// a_maxSpeed 0 = follow always: every hidden body moves exactly with the visible half each frame
		const float limit = a_maxSpeed / 69.99125f;  // game units/s -> havok m/s
		float avg[3]{};
		int nVis = 0;
		std::vector<RagdollBackup::Entry*> fast;
		for (auto& e : a_backup.entries) {
			if (!StillOwns(e)) {
				continue;
			}
			const auto* v = reinterpret_cast<const float*>(&e.body->motion.linearVelocity);
			if (!e.hidden) {
				avg[0] += v[0];
				avg[1] += v[1];
				avg[2] += v[2];
				++nVis;
			} else if (limit <= 0.0f || v[0] * v[0] + v[1] * v[1] + v[2] * v[2] > limit * limit) {
				fast.push_back(&e);  // follow mode (0) or a runaway: faster than the limit
			}
		}
		if (fast.empty()) {
			return 0;
		}
		if (nVis) {
			avg[0] /= nVis;
			avg[1] /= nVis;
			avg[2] /= nVis;
		}
		std::optional<RE::BSWriteLockGuard> lock;
		if (a_backup.world) {
			lock.emplace(a_backup.world->worldLock);
		}
		int changed = 0;
		const float notable = 200.0f / 69.99125f;  // only a real difference counts (log)
		for (auto* e : fast) {
			const auto* v = reinterpret_cast<const float*>(&e->body->motion.linearVelocity);
			const float dx = v[0] - avg[0], dy = v[1] - avg[1], dz = v[2] - avg[2];
			if (dx * dx + dy * dy + dz * dz > notable * notable) {
				++changed;
			}
			e->body->motion.linearVelocity = RE::hkVector4(avg[0], avg[1], avg[2], 0.0f);  // trails along with the visible half
			// [fix 20:30] the angular velocity is zeroed only in follow mode (0). Zeroing it every frame froze the hidden
			// pelvis in its death orientation -> the spine joints held the torso UPRIGHT on an invisible pedestal
			// (flight CSV 19:18-19:21: chest 24-45 u above the floor in 4 of 6 runs, hidden pelvis -8..-18 below it)
			if (limit <= 0.0f) {
				e->body->motion.angularVelocity = RE::hkVector4(0.0f, 0.0f, 0.0f, 0.0f);
			}
		}
		return changed;
	}

	std::string Snapshot(RagdollBackup& a_backup, float& a_maxVisSpeed, float& a_maxHidSpeed)
	{
		a_maxVisSpeed = 0.0f;
		a_maxHidSpeed = 0.0f;
		std::string out;
		for (auto& e : a_backup.entries) {
			if (!e.node) {
				continue;
			}
			std::string n = e.node->name.c_str();
			if (const auto lb = n.find('['); lb != std::string::npos) {
				n = n.substr(lb + 1, n.size() - lb - 2);  // "NPC L Thigh [LThg]" -> "LThg"
			}
			const bool owns = StillOwns(e);
			float speed = -1.0f;
			std::uint32_t layer = 0xFF;
			if (owns) {
				const auto* v = reinterpret_cast<const float*>(&e.body->motion.linearVelocity);
				speed = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]) * 69.99125f;  // havok m/s -> game units/s
				layer = Filter(static_cast<RE::hkpWorldObject*>(e.body)) & kLayerMask;
				(e.hidden ? a_maxHidSpeed : a_maxVisSpeed) = std::max(e.hidden ? a_maxHidSpeed : a_maxVisSpeed, speed);
			}
			int mtype = -1;
			float grav = -1.0f, mass = -1.0f, vz = 0.0f;
			if (owns) {
				mtype = static_cast<int>(e.body->motion.type.underlying());
				grav = static_cast<float>(e.body->motion.gravityFactor);
				mass = e.body->motion.GetMass();
				vz = reinterpret_cast<const float*>(&e.body->motion.linearVelocity)[2] * 69.99125f;
			}
			// m = hkpMotion type (1-3,6 dynamic, 4 keyframed, 5 fixed), g = gravity factor, k = mass, vz = vertical speed
			out += std::format(" {}{}{}:L{}:v{:.0f}:vz{:.0f}:z{:.0f}:m{}:g{:.1f}:k{:.1f}", n, e.hidden ? "h" : "v", owns ? "" : "!", layer, speed, vz,
				e.node->world.translate.z, mtype, grav, mass);
		}
		return out;
	}

	int RestoreRagdoll(RagdollBackup& a_backup, RE::NiAVObject* a_currentRoot)
	{
		if (a_backup.Empty()) {
			return 0;
		}
		if (!a_currentRoot || a_currentRoot != a_backup.root.get()) {
			a_backup = {};
			return -1;  // the actor got new 3D: its new bodies were never touched
		}
		int restored = 0;
		// joints back first (the island is attached again before it gets gravity back)
		if (a_backup.world) {
			RE::BSWriteLockGuard lock(a_backup.world->worldLock);
			for (auto& sv : a_backup.severed) {
				auto* ser = static_cast<RE::bhkSerializable*>(sv.constraint.get());
				for (auto& [node, bhk] : sv.lists) {
					auto* col = node ? node->GetCollisionObject() : nullptr;
					if (col && col->body.get() == bhk) {
						bhk->unk28.push_back(static_cast<void*>(ser));  // the list's own reference was never released
					}
				}
				auto* inst = static_cast<RE::hkpConstraintInstance*>(ser->referencedObject.get());
				// [v49h47] a joint whose body is out of the world stays out (crash 60650: a joint added with a body in no island)
				const bool bodiesIn = inst && inst->entities[0] && inst->entities[1] && static_cast<RE::hkpWorldObject*>(inst->entities[0])->world &&
				                      static_cast<RE::hkpWorldObject*>(inst->entities[1])->world;
				if (inst && !inst->owner && bodiesIn) {
					ser->MoveToWorld(a_backup.world);
					++restored;
				}
			}
		}
		for (auto& e : a_backup.entries) {
			if (!StillOwns(e)) {
				continue;
			}
			if (e.massScaled && !ZeroMass(e.invMass)) {
				std::memcpy(&e.body->motion.inertiaAndMassInv, e.invMass, sizeof(e.invMass));
			}
			e.body->motion.gravityFactor = e.gravity;
			e.body->motion.motionState.linearDamping = e.linDamp;
			e.body->motion.motionState.angularDamping = e.angDamp;
		}
		for (int pass = 0; pass < 3; ++pass) {
			bool changed = false;
			for (auto& e : a_backup.entries) {
				if (!StillOwns(e)) {
					continue;
				}
				int direct = 0;
				if (ApplyFilter(e.node.get(), e.body, e.filter & kLayerMask, a_backup.forcedGroup ? (e.filter >> 16) : 0, direct)) {
					changed = true;
					++restored;
				}
			}
			if (!changed) {
				break;
			}
		}
		a_backup = {};
		return restored;
	}

	namespace
	{
		RE::bhkRigidBody* BhkBody(RE::NiAVObject* a_node)
		{
			auto* col = a_node ? a_node->GetCollisionObject() : nullptr;
			auto* wo = col ? col->body.get() : nullptr;
			return wo ? wo->AsBhkRigidBody() : nullptr;
		}
	}

	std::string MatchRagdoll(RE::NiAVObject* a_src, RE::NiAVObject* a_dst, int* a_matched)
	{
		int matched = 0;
		int missing = 0;
		if (a_src && a_dst) {
			std::vector<std::pair<RE::NiAVObject*, int>> bodies;
			CollectBodies(a_dst, 0, bodies);
			for (auto& [node, depth] : bodies) {
				auto* srcNode = a_src->GetObjectByName(node->name);
				auto* srcBody = BhkBody(srcNode);
				auto* dstBody = BhkBody(node);
				auto* srcRb = static_cast<RE::hkpRigidBody*>(GetWorldObject(srcNode));
				if (!srcBody || !dstBody || !srcRb) {
					++missing;
					continue;
				}
				RE::hkVector4 pos;
				RE::hkQuaternion rot;
				srcBody->GetPosition(pos);
				srcBody->GetRotation(rot);
				dstBody->SetPositionAndRotation(pos, rot);  // game function: also updates the broadphase
				dstBody->SetLinearVelocity(srcRb->motion.linearVelocity);
				dstBody->SetAngularVelocity(srcRb->motion.angularVelocity);
				++matched;
			}
		}
		if (a_matched) {
			*a_matched = matched;
		}
		return std::format("ragdoll matched {} bodies (missing {})", matched, missing);
	}

	std::vector<PoseBody> CapturePose(RE::NiAVObject* a_root)
	{
		std::vector<PoseBody> out;
		if (!a_root) {
			return out;
		}
		std::vector<std::pair<RE::NiAVObject*, int>> bodies;
		CollectBodies(a_root, 0, bodies);
		for (auto& [node, depth] : bodies) {
			auto* bb = BhkBody(node);
			if (!bb) {
				continue;
			}
			RE::hkVector4 pos;
			RE::hkQuaternion rot;
			bb->GetPosition(pos);
			bb->GetRotation(rot);
			PoseBody b;
			b.name = node->name.c_str();
			std::memcpy(b.p, &pos, sizeof(b.p));
			std::memcpy(b.q, &rot.vec, sizeof(b.q));
			out.push_back(std::move(b));
		}
		return out;
	}

	int ApplyPose(RE::NiAVObject* a_root, const std::vector<PoseBody>& a_pose, float& a_maxMove, int& a_missing,
		float a_limit, std::string* a_farthest)
	{
		a_maxMove = 0.0f;
		a_missing = 0;
		if (!a_root) {
			return 0;
		}
		struct Todo
		{
			RE::bhkRigidBody* bb;
			const PoseBody* b;
		};
		std::vector<Todo> todo;
		for (const auto& b : a_pose) {
			auto* bb = BhkBody(a_root->GetObjectByName(b.name.c_str()));
			if (!bb) {
				++a_missing;
				continue;
			}
			RE::hkVector4 now;
			bb->GetPosition(now);
			float cur[4];
			std::memcpy(cur, &now, sizeof(cur));
			const float dx = cur[0] - b.p[0], dy = cur[1] - b.p[1], dz = cur[2] - b.p[2];
			const float d = std::sqrt(dx * dx + dy * dy + dz * dz) * 69.99125f;
			if (d > a_maxMove) {
				a_maxMove = d;
				if (a_farthest) *a_farthest = b.name;
			}
			todo.push_back({ bb, &b });
		}
		if (a_limit > 0.0f && a_maxMove > a_limit) {
			return -1;
		}
		const RE::hkVector4 zero(0.0f);
		for (auto& t : todo) {
			RE::hkVector4 pos;
			RE::hkQuaternion rot;
			std::memcpy(&pos, t.b->p, sizeof(t.b->p));
			std::memcpy(&rot.vec, t.b->q, sizeof(t.b->q));
			t.bb->SetPositionAndRotation(pos, rot);   // game function: also updates the broadphase
			t.bb->SetLinearVelocity(zero);
			t.bb->SetAngularVelocity(zero);
		}
		return static_cast<int>(todo.size());
	}

	namespace
	{
		struct Q
		{
			float x, y, z, w;
		};
		Q QMul(const Q& a, const Q& b)
		{
			return { a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y, a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
				a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w, a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z };
		}
		Q QConj(const Q& a) { return { -a.x, -a.y, -a.z, a.w }; }
		Q QNorm(Q a)
		{
			const float l = std::sqrt(a.x * a.x + a.y * a.y + a.z * a.z + a.w * a.w);
			if (l > 1e-6f) {
				a.x /= l, a.y /= l, a.z /= l, a.w /= l;
			}
			return a;
		}
		void QRot(const Q& q, const float v[3], float o[3])   // q v q*
		{
			const Q p{ v[0], v[1], v[2], 0.0f };
			const Q r = QMul(QMul(q, p), QConj(q));
			o[0] = r.x, o[1] = r.y, o[2] = r.z;
		}
		void BodyXf(RE::bhkRigidBody* a_bb, float a_p[4], Q& a_q)
		{
			RE::hkVector4 pos;
			RE::hkQuaternion rot;
			a_bb->GetPosition(pos);
			a_bb->GetRotation(rot);
			std::memcpy(a_p, &pos, sizeof(float) * 4);
			std::memcpy(&a_q, &rot.vec, sizeof(float) * 4);
		}
		void SetBody(RE::bhkRigidBody* a_bb, const float a_p[4], const Q& a_q)
		{
			RE::hkVector4 pos;
			RE::hkQuaternion rot;
			std::memcpy(&pos, a_p, sizeof(float) * 4);
			std::memcpy(&rot.vec, &a_q, sizeof(float) * 4);
			a_bb->SetPositionAndRotation(pos, rot);
			const RE::hkVector4 zero(0.0f);
			a_bb->SetLinearVelocity(zero);
			a_bb->SetAngularVelocity(zero);
		}
	}

	int ApplyPoseHalf(const RagdollBackup& a_rb, RE::NiAVObject* a_root, const std::vector<PoseBody>& a_pose, float a_limit, PoseApplyInfo& a_info)
	{
		a_info = {};
		if (!a_root || a_pose.empty()) {
			return 0;
		}
		std::unordered_map<std::string, const PoseBody*> byName;
		for (const auto& b : a_pose) {
			byName.emplace(b.name, &b);
		}
		std::unordered_set<std::string> hiddenNames;
		for (const auto& e : a_rb.entries) {
			if (e.hidden && e.node) {
				hiddenNames.insert(e.node->name.c_str());
			}
		}
		struct Todo
		{
			RE::bhkRigidBody* bb;
			float p[4];
			Q q;
		};
		std::vector<Todo> vis;
		std::unordered_set<RE::bhkRigidBody*> seen;
		for (const auto& b : a_pose) {
			if (hiddenNames.contains(b.name)) {
				continue;
			}
			auto* bb = BhkBody(a_root->GetObjectByName(b.name.c_str()));
			if (!bb) {
				++a_info.missing;
				continue;
			}
			if (!seen.insert(bb).second) {
				continue;
			}
			float now[4];
			Q qn;
			BodyXf(bb, now, qn);
			const float dx = now[0] - b.p[0], dy = now[1] - b.p[1], dz = now[2] - b.p[2];
			const float d = std::sqrt(dx * dx + dy * dy + dz * dz) * 69.99125f;
			if (d > a_info.maxMove) {
				a_info.maxMove = d;
				a_info.farthest = b.name;
			}
			Todo t{ bb, {}, {} };
			std::memcpy(t.p, b.p, sizeof(t.p));
			std::memcpy(&t.q, b.q, sizeof(t.q));
			t.q = QNorm(t.q);
			vis.push_back(t);
		}
		{
			float lo[3]{ 1e9f, 1e9f, 1e9f }, hi[3]{ -1e9f, -1e9f, -1e9f };
			for (const auto& t : vis) {
				for (int i = 0; i < 3; ++i) {
					lo[i] = std::min(lo[i], t.p[i]);
					hi[i] = std::max(hi[i], t.p[i]);
				}
			}
			if (!vis.empty()) {
				const float ex[3]{ hi[0] - lo[0], hi[1] - lo[1], hi[2] - lo[2] };
				a_info.savedSpread = std::sqrt(ex[0] * ex[0] + ex[1] * ex[1] + ex[2] * ex[2]) * 69.99125f;
				if (a_info.savedSpread > 300.0f) {
					return -2;
				}
			}
		}
		if (a_limit > 0.0f && a_info.maxMove > a_limit) {
			return -1;
		}
		// the hidden remnant: one rigid move, the anchor's (load pose -> saved pose)
		std::vector<Todo> hid;
		const bool anchorOk = a_rb.anchorIdx >= 0 && a_rb.anchorIdx < static_cast<int>(a_rb.entries.size()) && a_rb.entries[a_rb.anchorIdx].node;
		RE::bhkRigidBody* abb = nullptr;
		const PoseBody* asv = nullptr;
		if (anchorOk) {
			const std::string an = a_rb.entries[a_rb.anchorIdx].node->name.c_str();
			abb = BhkBody(a_root->GetObjectByName(an.c_str()));
			if (auto it = byName.find(an); it != byName.end()) {
				asv = it->second;
			}
		}
		// [v49h45] since v49h42 the remnant is put back at the cut right before every save (SnapHiddenToAnchor), so its saved poses
		// are one body with the visible half: then they are used as saved (the whole half exactly as it lay). Game 12/14 12:51: carried
		// with the cut body from the load's pose instead, lower halves #13 / #14 / #16 / #17 were 470-1327 u off within 1.3 s and fell
		// under the floor (Pelvis z -804 / -947 / -805) - a remnant built from the load's own pose can sit inside the floor.
		bool savedHidden = false;
		if (asv) {
			savedHidden = true;
			int nHid = 0;
			for (const auto& e : a_rb.entries) {
				if (!e.hidden || !e.node) continue;
				auto it = byName.find(e.node->name.c_str());
				if (it == byName.end()) { savedHidden = false; break; }
				const float dx = it->second->p[0] - asv->p[0], dy = it->second->p[1] - asv->p[1], dz = it->second->p[2] - asv->p[2];
				if (std::sqrt(dx * dx + dy * dy + dz * dz) * 69.99125f > 200.0f) { savedHidden = false; break; }
				++nHid;
			}
			savedHidden = savedHidden && nHid > 0;
		}
		a_info.hiddenFromSave = savedHidden;
		if (savedHidden) {
			for (const auto& e : a_rb.entries) {
				if (!e.hidden || !e.node) continue;
				auto* bb = BhkBody(e.node.get());
				if (!bb || !seen.insert(bb).second) continue;
				const PoseBody* b = byName.find(e.node->name.c_str())->second;
				Todo t{ bb, {}, {} };
				std::memcpy(t.p, b->p, sizeof(t.p));
				std::memcpy(&t.q, b->q, sizeof(t.q));
				t.q = QNorm(t.q);
				hid.push_back(t);
			}
		} else if (abb && asv) {
			float pa[4];
			Q qa;
			BodyXf(abb, pa, qa);
			Q qt;
			std::memcpy(&qt, asv->q, sizeof(qt));
			const Q dq = QNorm(QMul(QNorm(qt), QConj(QNorm(qa))));
			for (const auto& e : a_rb.entries) {
				if (!e.hidden || !e.node) {
					continue;
				}
				auto* bb = BhkBody(e.node.get());
				if (!bb || !seen.insert(bb).second) {
					continue;
				}
				float pb[4];
				Q qb;
				BodyXf(bb, pb, qb);
				const float rel[3] = { pb[0] - pa[0], pb[1] - pa[1], pb[2] - pa[2] };
				float r[3];
				QRot(dq, rel, r);
				Todo t{ bb, { asv->p[0] + r[0], asv->p[1] + r[1], asv->p[2] + r[2], 0.0f }, QNorm(QMul(dq, qb)) };
				hid.push_back(t);
			}
		} else if (!hiddenNames.empty()) {
			a_info.noAnchor = true;   // the hidden remnant stays as the load built it
		}
		// [v49h47] every other ragdoll body of this 3D goes with the anchor (load pose -> saved pose) too. Game 12/14 13:36 (same-session
		// load right after the battle): split #2's upper half was already 2488 u from where it was saved at the first tick; the pose put
		// its 10 visible + 8 hidden bodies back, but 22 bodies are in the 3D - the 4 left out stayed where the load had thrown them and
		// their joints pulled the posed half straight back to them (trace: 2318 u in the next 0.12 s, then 306 / 430 / 239 ... u a tick
		// toward the first-tick place, through the arena). Bodies never left behind -> nothing to pull the half away.
		std::vector<Todo> rest;
		if (abb && asv) {
			float pa[4];
			Q qa;
			BodyXf(abb, pa, qa);
			Q qt;
			std::memcpy(&qt, asv->q, sizeof(qt));
			const Q dq = QNorm(QMul(QNorm(qt), QConj(QNorm(qa))));
			std::vector<std::pair<RE::NiAVObject*, int>> all;
			CollectBodies(a_root, 0, all);
			for (auto& [n, d] : all) {
				auto* bb = BhkBody(n);
				if (!bb || !seen.insert(bb).second) {
					continue;
				}
				float pb[4];
				Q qb;
				BodyXf(bb, pb, qb);
				const float rel[3] = { pb[0] - pa[0], pb[1] - pa[1], pb[2] - pa[2] };
				float r[3];
				QRot(dq, rel, r);
				rest.push_back({ bb, { asv->p[0] + r[0], asv->p[1] + r[1], asv->p[2] + r[2], 0.0f }, QNorm(QMul(dq, qb)) });
				if (a_info.carriedNames.size() < 200) {
					a_info.carriedNames += std::format(" '{}'{}", n->name.c_str(), hiddenNames.contains(n->name.c_str()) ? "(hidden)" : "");
				}
			}
		}
		for (auto& t : vis) {
			SetBody(t.bb, t.p, t.q);
		}
		for (auto& t : hid) {
			SetBody(t.bb, t.p, t.q);
		}
		a_info.hidden = static_cast<int>(hid.size());
		for (auto& t : rest) {
			SetBody(t.bb, t.p, t.q);
		}
		a_info.carried = static_cast<int>(rest.size());
		return static_cast<int>(vis.size());
	}

	namespace
	{
		Q MatToQuat(const float m[9])   // row-major rotation (v' = M v)
		{
			Q q{};
			const float tr = m[0] + m[4] + m[8];
			if (tr > 0.0f) {
				const float s = std::sqrt(tr + 1.0f) * 2.0f;
				q.w = 0.25f * s;
				q.x = (m[7] - m[5]) / s;
				q.y = (m[2] - m[6]) / s;
				q.z = (m[3] - m[1]) / s;
			} else if (m[0] > m[4] && m[0] > m[8]) {
				const float s = std::sqrt(1.0f + m[0] - m[4] - m[8]) * 2.0f;
				q.w = (m[7] - m[5]) / s;
				q.x = 0.25f * s;
				q.y = (m[1] + m[3]) / s;
				q.z = (m[2] + m[6]) / s;
			} else if (m[4] > m[8]) {
				const float s = std::sqrt(1.0f + m[4] - m[0] - m[8]) * 2.0f;
				q.w = (m[2] - m[6]) / s;
				q.x = (m[1] + m[3]) / s;
				q.y = 0.25f * s;
				q.z = (m[5] + m[7]) / s;
			} else {
				const float s = std::sqrt(1.0f + m[8] - m[0] - m[4]) * 2.0f;
				q.w = (m[3] - m[1]) / s;
				q.x = (m[2] + m[6]) / s;
				q.y = (m[5] + m[7]) / s;
				q.z = 0.25f * s;
			}
			return QNorm(q);
		}
	}

	int SnapHiddenToAnchor(RagdollBackup& a_b, RE::NiAVObject* a_root, float& a_maxMove, std::string* a_where)
	{
		a_maxMove = 0.0f;
		if (a_b.Empty() || !a_root || a_root != a_b.root.get() || !a_b.anchor || a_b.anchorIdx < 0 ||
			a_b.anchorIdx >= static_cast<int>(a_b.entries.size()) || !StillOwns(a_b.entries[a_b.anchorIdx]) ||
			a_b.keyRel.size() != a_b.entries.size()) {
			return -1;
		}
		float ra[9], pa[3];
		ReadXf(a_b.anchor, ra, pa);
		int n = 0;
		std::unordered_set<RE::hkpRigidBody*> done;
		for (std::size_t i = 0; i < a_b.entries.size(); ++i) {
			auto& e = a_b.entries[i];
			const auto& k = a_b.keyRel[i];
			if (!e.hidden || !k.ok || !StillOwns(e) || !done.insert(e.body).second) {
				continue;
			}
			auto* bb = BhkBody(e.node.get());
			if (!bb) {
				continue;
			}
			float rt[9];
			Mul(ra, k.r, rt);   // body rotation = anchor * rel
			float pt[4]{ pa[0], pa[1], pa[2], 0.0f };
			for (int r = 0; r < 3; ++r) {
				pt[r] += ra[r * 3 + 0] * k.p[0] + ra[r * 3 + 1] * k.p[1] + ra[r * 3 + 2] * k.p[2];
			}
			float now[4];
			Q qn;
			BodyXf(bb, now, qn);
			const float dx = now[0] - pt[0], dy = now[1] - pt[1], dz = now[2] - pt[2];
			const float gap = std::sqrt(dx * dx + dy * dy + dz * dz) * 69.99125f;
			// [v49h49m] where the engine had put the farthest one (test 12/19 15:47: 467-851 u away at 0 u/s - placed, not thrown):
			// against its own skeleton node, the actor's 3D root and the cut's visible body - which of them it was placed on
			if (a_where && gap > a_maxMove && gap > 20.0f && e.node) {
				const auto& nw = e.node->world.translate;
				const auto& rw = a_root->world.translate;
				const float bx = now[0] * 69.99125f, by = now[1] * 69.99125f, bz = now[2] * 69.99125f;
				auto d3 = [](float a, float b, float c) { return std::sqrt(a * a + b * b + c * c); };
				*a_where = std::format("'{}' {:.0f} u from its place, motion type {} | from its own node {:.1f} u, from the 3D root {:.1f} u (dz {:+.0f}), "
									   "from the cut's visible body {:.1f} u (dz {:+.0f})",
					e.node->name.c_str(), gap, static_cast<int>(e.body->motion.type.get()), d3(bx - nw.x, by - nw.y, bz - nw.z),
					d3(bx - rw.x, by - rw.y, bz - rw.z), bz - rw.z, d3(bx - pa[0] * 69.99125f, by - pa[1] * 69.99125f, bz - pa[2] * 69.99125f),
					bz - pa[2] * 69.99125f);
			}
			a_maxMove = std::max(a_maxMove, gap);
			SetBody(bb, pt, MatToQuat(rt));
			++n;
		}
		return n;
	}

	std::string SpineBendReport(RE::NiAVObject* a_root, BendState& a_st, float a_nodeDeg[4], float a_bodyDeg[4], float a_relDeg[5])
	{
		static constexpr const char* kChain[6] = { "NPC Pelvis [Pelv]", "NPC Spine [Spn0]", "NPC Spine1 [Spn1]", "NPC Spine2 [Spn2]", "NPC Neck [Neck]",
			"NPC Head [Head]" };
		static constexpr const char* kShort[6] = { "Pelv", "Spn0", "Spn1", "Spn2", "Neck", "Head" };
		for (int i = 0; i < 4; ++i) a_nodeDeg[i] = a_bodyDeg[i] = 0.0f;
		for (int i = 0; i < 5; ++i) a_relDeg[i] = 0.0f;
		if (!a_root) {
			return "no 3D";
		}
		constexpr float kDeg = 57.29578f;
		RE::NiAVObject* nd[6]{};
		RE::NiPoint3 np[6]{}, bp[6]{};
		bool bok[6]{};
		Q bq[6]{};
		for (int i = 0; i < 6; ++i) {
			nd[i] = a_root->GetObjectByName(RE::BSFixedString{ kChain[i] });
			if (!nd[i]) {
				return std::format("no '{}' in the skeleton", kChain[i]);
			}
			np[i] = nd[i]->world.translate;
			if (auto* bb = BhkBody(nd[i])) {
				float p[4];
				BodyXf(bb, p, bq[i]);
				bp[i] = RE::NiPoint3{ p[0], p[1], p[2] } * 69.99125f;
				bok[i] = true;
			}
		}
		auto bend = [&](const RE::NiPoint3& a, const RE::NiPoint3& b, const RE::NiPoint3& c) {
			RE::NiPoint3 u = b - a, v = c - b;
			const float lu = u.Length(), lv = v.Length();
			if (lu < 0.01f || lv < 0.01f) return 0.0f;
			return std::acos(std::clamp(u.Dot(v) / (lu * lv), -1.0f, 1.0f)) * kDeg;
		};
		std::string nodes, bodies, rels;
		for (int i = 1; i <= 4; ++i) {
			a_nodeDeg[i - 1] = bend(np[i - 1], np[i], np[i + 1]);
			nodes += std::format("{}{} {:.0f}", i > 1 ? ", " : "", kShort[i], a_nodeDeg[i - 1]);
			if (bok[i - 1] && bok[i] && bok[i + 1]) {
				a_bodyDeg[i - 1] = bend(bp[i - 1], bp[i], bp[i + 1]);
				bodies += std::format("{}{} {:.0f}", i > 1 ? ", " : "", kShort[i], a_bodyDeg[i - 1]);
			} else {
				bodies += std::format("{}{} -", i > 1 ? ", " : "", kShort[i]);
			}
		}
		// bone-to-bone rotation (child in its chain parent's frame) against the first call
		RE::NiMatrix3 rel[5];
		for (int i = 0; i < 5; ++i) {
			rel[i] = nd[i]->world.rotate.Transpose() * nd[i + 1]->world.rotate;
		}
		if (!a_st.rel0ok) {
			for (int i = 0; i < 5; ++i) a_st.rel0[i] = rel[i];
			a_st.rel0ok = true;
		}
		std::string bodyRot;
		for (int i = 0; i < 5; ++i) {
			const RE::NiMatrix3 d = a_st.rel0[i].Transpose() * rel[i];
			const float tr = d.entry[0][0] + d.entry[1][1] + d.entry[2][2];
			a_relDeg[i] = std::acos(std::clamp((tr - 1.0f) * 0.5f, -1.0f, 1.0f)) * kDeg;
			rels += std::format("{}{}>{} {:.0f}", i ? ", " : "", kShort[i], kShort[i + 1], a_relDeg[i]);
			if (bok[i] && bok[i + 1]) {
				const float dq = std::abs(bq[i].x * bq[i + 1].x + bq[i].y * bq[i + 1].y + bq[i].z * bq[i + 1].z + bq[i].w * bq[i + 1].w);
				bodyRot += std::format("{}{}>{} {:.0f}", i ? ", " : "", kShort[i], kShort[i + 1], 2.0f * std::acos(std::clamp(dq, 0.0f, 1.0f)) * kDeg);
			}
		}
		// node vs body at each bone (does the skeleton follow its bodies?)
		std::string gap;
		for (int i = 0; i < 6; ++i) {
			if (bok[i]) gap += std::format("{}{} {:.1f}", gap.empty() ? "" : ", ", kShort[i], (np[i] - bp[i]).Length());
		}
		return std::format("skeleton bend (deg between segments, 0 = straight) {} | ragdoll bodies {} | bone-to-bone turn since the split {} | "
						   "body-to-body angle now {} | node-body gap (u) {}",
			nodes, bodies, rels, bodyRot.empty() ? "-" : bodyRot, gap.empty() ? "-" : gap);
	}

	// [v49h49j] user 12/19 00:18 "이번에도 튀었는데 덜 튀어올랐어" - test 00:13:02-06 (build v49h49i): every UNEQUIP while the bandit
	// stripped the dead player reset the upper half's ragdoll; the hidden remnant was put back at the cut 1-2 ms after it (425.6 u, then
	// 905.4 u from its place), yet the trunk still rose from 58 u over the floor (02.995) to 136 (03.43), 166 (04.01) and ~300 u (04.51)
	// and came down by 06.49 (the diaphragm's trunk-bone height, OrganChain). Putting back the remnant alone did not stop it: what the
	// reset did to the VISIBLE bodies was never measured. These take the visible bodies every frame and, on the frame a reset is seen,
	// put them back as they were the frame before - logging how far and how fast the reset had moved them (the proof, either way).
	void ShootPose(RagdollBackup& a_b, RE::NiAVObject* a_root, PoseShot& a_shot)
	{
		a_shot.ok = false;
		a_shot.bodies.clear();
		if (a_b.Empty() || !a_root || a_root != a_b.root.get()) {
			return;
		}
		std::unordered_set<RE::hkpRigidBody*> done;
		for (std::size_t i = 0; i < a_b.entries.size(); ++i) {
			auto& e = a_b.entries[i];
			if (e.hidden || !StillOwns(e) || !done.insert(e.body).second) {
				continue;
			}
			auto* bb = BhkBody(e.node.get());
			if (!bb) {
				continue;
			}
			PoseShot::Body b;
			b.idx = static_cast<int>(i);
			b.body = e.body;
			Q q;
			BodyXf(bb, b.p, q);
			std::memcpy(b.q, &q, sizeof(float) * 4);
			std::memcpy(b.v, &e.body->motion.linearVelocity, sizeof(float) * 4);
			std::memcpy(b.w, &e.body->motion.angularVelocity, sizeof(float) * 4);
			a_shot.bodies.push_back(b);
		}
		a_shot.ok = !a_shot.bodies.empty();
	}

	int UndoVisibleReset(RagdollBackup& a_b, RE::NiAVObject* a_root, const PoseShot& a_shot, ResetUndo& a_out)
	{
		a_out = {};
		if (!a_shot.ok || a_b.Empty() || !a_root || a_root != a_b.root.get()) {
			return -1;
		}
		constexpr float kU = 69.99125f;
		float topNow = -1e30f, topWas = -1e30f;
		int n = 0;
		for (const auto& s : a_shot.bodies) {
			if (s.idx < 0 || s.idx >= static_cast<int>(a_b.entries.size())) {
				continue;
			}
			auto& e = a_b.entries[s.idx];
			if (e.hidden || e.body != s.body || !StillOwns(e)) {
				continue;
			}
			auto* bb = BhkBody(e.node.get());
			if (!bb) {
				continue;
			}
			float now[4];
			Q qn;
			BodyXf(bb, now, qn);
			const float dx = now[0] - s.p[0], dy = now[1] - s.p[1], dz = now[2] - s.p[2];
			const float mv = std::sqrt(dx * dx + dy * dy + dz * dz) * kU;
			const auto* v = reinterpret_cast<const float*>(&e.body->motion.linearVelocity);
			const float ex = v[0] - s.v[0], ey = v[1] - s.v[1], ez = v[2] - s.v[2];
			const float dv = std::sqrt(ex * ex + ey * ey + ez * ez) * kU;
			const char* nm = e.node ? e.node->name.c_str() : "";
			if (mv > a_out.maxMove) {
				a_out.maxMove = mv;
				a_out.moveWho = nm;
			}
			if (dv > a_out.maxDv) {
				a_out.maxDv = dv;
				a_out.dvWho = nm;
			}
			topNow = std::max(topNow, now[2] * kU);
			topWas = std::max(topWas, s.p[2] * kU);
			Q q;
			std::memcpy(&q, s.q, sizeof(float) * 4);
			SetBody(bb, s.p, q);   // place + rotation (velocities zeroed) ...
			RE::hkVector4 lin, ang;
			std::memcpy(&lin, s.v, sizeof(float) * 4);
			std::memcpy(&ang, s.w, sizeof(float) * 4);
			bb->SetLinearVelocity(lin);   // ... then the velocities of the frame before
			bb->SetAngularVelocity(ang);
			++n;
		}
		if (n > 0) {
			a_out.dz = topNow - topWas;
		}
		return n;
	}

	bool VisibleMotion(RagdollBackup& a_b, RE::NiAVObject* a_root, float& a_topZ, float& a_fastest, std::string* a_who)
	{
		a_topZ = -1e30f;
		a_fastest = 0.0f;
		if (a_b.Empty() || !a_root || a_root != a_b.root.get()) {
			return false;
		}
		constexpr float kU = 69.99125f;
		bool any = false;
		std::unordered_set<RE::hkpRigidBody*> done;
		for (auto& e : a_b.entries) {
			if (e.hidden || !StillOwns(e) || !done.insert(e.body).second) {
				continue;
			}
			auto* bb = BhkBody(e.node.get());
			if (!bb) {
				continue;
			}
			float p[4];
			Q q;
			BodyXf(bb, p, q);
			a_topZ = std::max(a_topZ, p[2] * kU);
			const auto* v = reinterpret_cast<const float*>(&e.body->motion.linearVelocity);
			const float sp = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]) * kU;
			if (sp > a_fastest) {
				a_fastest = sp;
				if (a_who && e.node) *a_who = e.node->name.c_str();
			}
			any = true;
		}
		return any;
	}

	int TranslateHalf(RagdollBackup& a_b, RE::NiAVObject* a_root, const RE::NiPoint3& a_delta)
	{
		if (a_b.Empty() || !a_root || a_root != a_b.root.get()) {
			return 0;
		}
		const float k = 1.0f / 69.99125f;
		std::unordered_set<RE::hkpRigidBody*> done;
		int n = 0;
		for (auto& e : a_b.entries) {
			if (!StillOwns(e) || !done.insert(e.body).second) {
				continue;
			}
			auto* bb = BhkBody(e.node.get());
			if (!bb) {
				continue;
			}
			float p[4];
			Q q;
			BodyXf(bb, p, q);
			p[0] += a_delta.x * k;
			p[1] += a_delta.y * k;
			p[2] += a_delta.z * k;
			SetBody(bb, p, q);
			++n;
		}
		return n;
	}

	// [v49h48f] test 12/15 21:58 (battle, split #112): at the split frame the lower-half copy's ragdoll was still 3000 u under the world,
	// where the copy is created ('lower z -3053', its 8 visible bodies keyframed) - its pelvis was placed on the victim's, its bodies not.
	// They came up at 6819 u/s (Launch guard: 700 u/s for 1.5 s), crossed the floor from below and the half flew to z 2190 before it
	// fell back (+6 s). Same start (copy bones 3000 u down at the split frame) in #18 / #116 / #31 / #35 without the flight. A half
	// whose pelvis BODY is farther than a_limit from a_target is moved there whole (every body by the same offset, the pose kept) and
	// stilled.
	float PlaceHalfAt(RagdollBackup& a_b, RE::NiAVObject* a_root, const char* a_node, const RE::NiPoint3& a_target, float a_limit)
	{
		if (a_b.Empty() || !a_root || a_root != a_b.root.get()) {
			return -1.0f;
		}
		RE::hkpRigidBody* pel = nullptr;
		for (auto& e : a_b.entries) {
			if (e.node && StillOwns(e) && std::strcmp(e.node->name.c_str(), a_node) == 0) {
				pel = e.body;
				break;
			}
		}
		if (!pel) {
			return -1.0f;
		}
		std::optional<RE::BSWriteLockGuard> lock;
		if (a_b.world) {
			lock.emplace(a_b.world->worldLock);
		}
		float r[9], p[3];
		ReadXf(pel, r, p);
		const RE::NiPoint3 at{ p[0] * 69.99125f, p[1] * 69.99125f, p[2] * 69.99125f };
		const RE::NiPoint3 d = a_target - at;
		const float dist = d.Length();
		if (dist <= a_limit) {
			return dist;
		}
		lock.reset();
		TranslateHalf(a_b, a_root, d);
		if (a_b.world) {
			lock.emplace(a_b.world->worldLock);
		}
		std::unordered_set<RE::hkpRigidBody*> done;
		for (auto& e : a_b.entries) {
			if (StillOwns(e) && done.insert(e.body).second) {
				e.body->motion.linearVelocity = RE::hkVector4(0.0f);
				e.body->motion.angularVelocity = RE::hkVector4(0.0f);
			}
		}
		return dist;
	}

	// [v49h73] user 12/25 09:10 (photo: after a load one midline half stood half in the ground, its leg under it, the trunk upright).
	// Log 08:58:59-08:59:05: split #7 (000E5F72, sagittal) - its visible bodies lay on the floor at the first tick (lowest z -5594), the
	// saved pose was put on (moved up to 108 u) and 0.23 s later the hidden remnant was thrown (741-839 u/s); at the cut the right foot
	// was at z -5675, 81 u under the floor (-5594), the pelvis 19 u under it, the half upright (COM 78 u above its lowest shape). Each
	// visible body is probed with a straight ray from above it - from a_refZ + 25 at least (the pelvis height when the half was first
	// built, before anything pulled it), so a body under a table / an overhang it was lying under is not put on top of it - and when
	// one lies more than a_tolerance under the floor found there, the whole half (hidden bodies too) is moved up by that much + 3 u and
	// stilled. Nothing else is changed.
	float LiftHalfAboveFloor(RagdollBackup& a_b, RE::NiAVObject* a_root, RE::TESObjectCELL* a_cell, float a_refZ, float a_tolerance, std::string* a_log)
	{
		if (a_b.Empty() || !a_root || a_root != a_b.root.get() || !a_cell) {
			return -1.0f;
		}
		float worst = 0.0f;
		std::string who;
		int probes = 0;
		std::unordered_set<RE::hkpRigidBody*> seen;
		for (auto& e : a_b.entries) {
			if (e.hidden || !StillOwns(e) || !seen.insert(e.body).second) {
				continue;
			}
			auto* bb = BhkBody(e.node.get());
			if (!bb) {
				continue;
			}
			float p[4];
			Q q;
			BodyXf(bb, p, q);
			const RE::NiPoint3 at{ p[0] * 69.99125f, p[1] * 69.99125f, p[2] * 69.99125f };
			const float startZ = a_refZ != 0.0f ? std::max(at.z + 20.0f, a_refZ + 25.0f) : at.z + 20.0f;
			RE::NiPoint3 fl;
			if (!FloorBelow(a_cell, { at.x, at.y, startZ }, startZ - at.z + 200.0f, fl, nullptr, nullptr, true)) {
				continue;
			}
			++probes;
			const float under = fl.z - at.z;   // > 0: the body's centre is under the floor surface
			if (under > worst) {
				worst = under;
				who = e.node->name.c_str();
			}
		}
		if (probes == 0 || worst <= a_tolerance) {
			if (a_log) {
				*a_log = probes ? std::format("on the floor (deepest {:.0f} u)", worst) : std::string("no floor found");
			}
			return 0.0f;
		}
		const float dz = worst + 3.0f;
		TranslateHalf(a_b, a_root, { 0.0f, 0.0f, dz });
		{
			std::optional<RE::BSWriteLockGuard> lock;
			if (a_b.world) {
				lock.emplace(a_b.world->worldLock);
			}
			std::unordered_set<RE::hkpRigidBody*> done;
			for (auto& e : a_b.entries) {
				if (StillOwns(e) && done.insert(e.body).second) {
					e.body->motion.linearVelocity = RE::hkVector4(0.0f);
					e.body->motion.angularVelocity = RE::hkVector4(0.0f);
				}
			}
		}
		if (a_log) {
			*a_log = std::format("'{}' was {:.0f} u under the floor - the half lifted {:.0f} u and stilled", who, worst, dz);
		}
		return dz;
	}

	bool BackupLive(RagdollBackup& a_b, RE::NiAVObject* a_root)
	{
		if (a_b.Empty() || !a_root || a_root != a_b.root.get()) {
			return false;
		}
		for (auto& e : a_b.entries) {
			if (!StillOwns(e)) {
				return false;
			}
		}
		return true;
	}

	bool VisibleRest(RagdollBackup& a_b, RE::NiAVObject* a_root, RE::NiPoint3& a_out, float* a_spread)
	{
		if (a_b.Empty() || !a_root || a_root != a_b.root.get()) {
			return false;
		}
		RE::NiPoint3 sum{}, lo{ 1e9f, 1e9f, 1e9f }, hi{ -1e9f, -1e9f, -1e9f };
		int n = 0;
		for (auto& e : a_b.entries) {
			if (e.hidden || !StillOwns(e)) {
				continue;
			}
			const auto& p = e.node->world.translate;
			sum += p;
			lo = { std::min(lo.x, p.x), std::min(lo.y, p.y), std::min(lo.z, p.z) };
			hi = { std::max(hi.x, p.x), std::max(hi.y, p.y), std::max(hi.z, p.z) };
			++n;
		}
		if (!n) {
			return false;
		}
		a_out = { sum.x / n, sum.y / n, lo.z };
		if (a_spread) {
			*a_spread = (hi - lo).Length();
		}
		return true;
	}

	float PoseOffset(RE::NiAVObject* a_root, const std::vector<PoseBody>& a_pose)
	{
		float worst = 0.0f;
		for (const auto& b : a_pose) {
			auto* bb = a_root ? BhkBody(a_root->GetObjectByName(b.name.c_str())) : nullptr;
			if (!bb) {
				continue;
			}
			RE::hkVector4 now;
			bb->GetPosition(now);
			float cur[4];
			std::memcpy(cur, &now, sizeof(cur));
			const float dx = cur[0] - b.p[0], dy = cur[1] - b.p[1], dz = cur[2] - b.p[2];
			worst = std::max(worst, std::sqrt(dx * dx + dy * dy + dz * dz) * 69.99125f);
		}
		return worst;
	}

	std::string InheritVelocity(RE::NiAVObject* a_src, RE::NiAVObject* a_dst)
	{
		auto* com = a_src ? a_src->GetObjectByName("NPC COM [COM ]") : nullptr;
		auto* srcBody = static_cast<RE::hkpRigidBody*>(GetWorldObject(com));
		if (!srcBody || !a_dst) {
			return "momentum: no source body";
		}
		const auto v = srcBody->motion.linearVelocity;
		std::vector<std::pair<RE::NiAVObject*, int>> bodies;
		CollectBodies(a_dst, 0, bodies);
		for (auto& [node, depth] : bodies) {
			if (auto* rb = static_cast<RE::hkpRigidBody*>(GetWorldObject(node))) {
				rb->motion.linearVelocity = v;
			}
		}
		const auto* f = reinterpret_cast<const float*>(&v);
		return std::format("momentum ({:.1f},{:.1f},{:.1f}) x{}", f[0], f[1], f[2], bodies.size());
	}

	// [fix 11/27] gore mods cut a limb by scaling its bone: Dismembering Framework sets the bone's LOCAL scale to -0.01
	// (DismemberingFramework.dll, ModUtils::ToggleNode: movss [node+0x78]), other gore mods ("Guro ..." items) do the same and
	// add stump items. The lower-half copy wears the same stump items but is a freshly spawned actor: its bones are all at
	// scale 1, so the stumps were drawn over whole limbs and a leg cut off on the victim came back on the copy.
	// Every "NPC ..." bone whose scale differs on the source gets the source's scale on the destination.
	int MirrorBoneScales(RE::NiAVObject* a_src, RE::NiAVObject* a_dst, std::string* a_names)
	{
		if (!a_src || !a_dst) {
			return 0;
		}
		int n = 0;
		RE::BSVisit::TraverseScenegraphObjects(a_dst, [&](RE::NiAVObject* a_obj) {
			if (!a_obj || std::strncmp(a_obj->name.c_str(), "NPC ", 4) != 0) {
				return RE::BSVisit::BSVisitControl::kContinue;
			}
			auto* src = a_src->GetObjectByName(a_obj->name);
			if (!src) {
				return RE::BSVisit::BSVisitControl::kContinue;
			}
			const float want = src->local.scale;
			// only gore cuts (scale below 0.5, DF uses -0.01): body-shape bone scales (RaceMenu, NiOverride) are never touched
			const bool srcCut = want < 0.5f;
			const bool dstCut = a_obj->local.scale < 0.5f;
			if ((srcCut || dstCut) && std::fabs(a_obj->local.scale - want) > 0.001f) {
				a_obj->local.scale = want;
				++n;
				if (a_names && a_names->size() < 300) {
					*a_names += std::format(" {}={:.2f}", a_obj->name.c_str(), want);
				}
			}
			return RE::BSVisit::BSVisitControl::kContinue;
		});
		if (n > 0) {
			RE::NiUpdateData ud{};
			a_dst->Update(ud);
		}
		return n;
	}

	// [13:50] duplicate-limb bug (user report: a leg cut off the lower half stays on it and a second leg drops).
	// Evidence (log 12:28:43, split #5, corpse hit): 43.597 COPY EQUIP 'Dismembered Right Calf' (DF cut the lower half's leg),
	// 43.638 "[Gore #5] copy bones scaled like the victim's again: NPC R Calf=1.00" - MirrorBoneScales put the copy's cut bone
	// back to the (uncut) victim's scale, so the leg came back while DF's severed leg lay on the floor.
	// This version only ever adds cuts; it is run both ways (victim <-> copy).
	int MirrorBoneCuts(RE::NiAVObject* a_src, RE::NiAVObject* a_dst, std::string* a_names)
	{
		if (!a_src || !a_dst) {
			return 0;
		}
		int n = 0;
		RE::BSVisit::TraverseScenegraphObjects(a_dst, [&](RE::NiAVObject* a_obj) {
			if (!a_obj || std::strncmp(a_obj->name.c_str(), "NPC ", 4) != 0) {
				return RE::BSVisit::BSVisitControl::kContinue;
			}
			auto* src = a_src->GetObjectByName(a_obj->name);
			if (!src) {
				return RE::BSVisit::BSVisitControl::kContinue;
			}
			const float want = src->local.scale;
			if (want < 0.5f && a_obj->local.scale >= 0.5f) {
				a_obj->local.scale = want;
				++n;
				if (a_names && a_names->size() < 300) {
					*a_names += std::format(" {}={:.2f}", a_obj->name.c_str(), want);
				}
			}
			return RE::BSVisit::BSVisitControl::kContinue;
		});
		if (n > 0) {
			RE::NiUpdateData ud{};
			a_dst->Update(ud);
		}
		return n;
	}

	// [v49h48] diagnostic (user 22:43, two photos: a horizontal upper half rests with its head raised, its weight seemingly on the
	// abdominal cut like a roly-poly). What holds it there: every visible body's lowest point above the floor (shape AABB), its mass,
	// the half's centre of mass, the torso's elevation (Spine1 -> head), the hidden remnant (mass, gravity, where it hangs) and,
	// per joint of this half, the solver's last impulses (friction / twist / cone / plane / ball socket) - a joint that carries the
	// half at rest shows non-zero limit or friction impulses.
	std::string PostureReport(RagdollBackup& a_backup, RE::NiAVObject* a_currentRoot)
	{
		if (a_backup.Empty() || !a_currentRoot || a_currentRoot != a_backup.root.get()) {
			return "none";
		}
		std::optional<RE::BSWriteLockGuard> lock;
		if (a_backup.world) {
			lock.emplace(a_backup.world->worldLock);
		}
		constexpr float k = 69.99125f;
		auto tag = [](RE::NiAVObject* a_n) -> std::string {
			if (!a_n) return "?";
			std::string n = a_n->name.c_str();
			const auto a = n.find('['), b = n.find(']');
			if (a != std::string::npos && b != std::string::npos && b > a + 1) {
				std::string t = n.substr(a + 1, b - a - 1);
				while (!t.empty() && t.back() == ' ') t.pop_back();
				return t;
			}
			return n.size() > 10 ? n.substr(0, 10) : n;
		};
		struct B
		{
			std::string tag;
			bool hidden;
			float m;      // havok kg (1/invMass)
			float p[3];   // body origin, game units
			float lo;     // shape AABB bottom, game units
			float v;      // speed, game units/s
			float w;      // angular speed, rad/s
		};
		std::vector<B> bs;
		std::unordered_map<const RE::hkpRigidBody*, std::size_t> idx;
		std::unordered_set<RE::hkpRigidBody*> seen;
		for (auto& e : a_backup.entries) {
			if (!e.body || !StillOwns(e) || !seen.insert(e.body).second) continue;
			B b{ tag(e.node.get()), e.hidden, 0.0f, {}, 0.0f, 0.0f, 0.0f };
			{
				const auto* lv = reinterpret_cast<const float*>(&e.body->motion.linearVelocity);
				const auto* av = reinterpret_cast<const float*>(&e.body->motion.angularVelocity);
				b.v = std::sqrt(lv[0] * lv[0] + lv[1] * lv[1] + lv[2] * lv[2]) * k;
				b.w = std::sqrt(av[0] * av[0] + av[1] * av[1] + av[2] * av[2]);
			}
			const float im = reinterpret_cast<const float*>(&e.body->motion.inertiaAndMassInv)[3];
			b.m = im > 0.0f ? 1.0f / im : 0.0f;
			const auto* t = reinterpret_cast<const float*>(&e.body->motion.motionState.transform.translation);
			for (int i = 0; i < 3; ++i) b.p[i] = t[i] * k;
			b.lo = b.p[2];
			if (const auto* sh = e.body->collidable.shape) {
				RE::hkAabb box;
				sh->GetAabbImpl(e.body->motion.motionState.transform, 0.0f, box);
				b.lo = reinterpret_cast<const float*>(&box.min)[2] * k;
			}
			idx[e.body] = bs.size();
			bs.push_back(std::move(b));
		}
		float flo = 1e9f, M = 0.0f, com[3]{}, hm = 0.0f, hc[3]{};
		for (auto& b : bs) {
			if (b.hidden) {
				hm += b.m;
				for (int i = 0; i < 3; ++i) hc[i] += b.m * b.p[i];
				continue;
			}
			flo = std::min(flo, b.lo);
			M += b.m;
			for (int i = 0; i < 3; ++i) com[i] += b.m * b.p[i];
		}
		if (M <= 0.0f || flo > 1e8f) {
			return "no visible bodies";
		}
		for (float& c : com) c /= M;
		std::string out = std::format("flo(lowest shape) z {:.1f} | visible mass {:.1f}, COM {:.1f} u above it |", flo, M, com[2] - flo);
		const B* sp1 = nullptr;
		const B* head = nullptr;
		for (auto& b : bs) {
			if (b.hidden) continue;
			if (b.tag == "Spn1") sp1 = &b;
			if (b.tag == "Head") head = &b;
			out += std::format(" {} m{:.1f} lo{:.1f} o{:.1f}{}", b.tag, b.m, b.lo - flo, b.p[2] - flo,
				(b.v > 20.0f || b.w > 1.0f) ? std::format(" v{:.0f}/{:.1f}", b.v, b.w) : std::string{});
		}
		if (sp1 && head) {
			const float dx = head->p[0] - sp1->p[0], dy = head->p[1] - sp1->p[1], dz = head->p[2] - sp1->p[2];
			const float h = std::sqrt(dx * dx + dy * dy);
			const float cx = com[0] - sp1->p[0], cy = com[1] - sp1->p[1];
			out += std::format(" | torso Spn1->Head {:.0f} u, elevation {:.0f} deg, COM {:.0f} u from Spn1 along the flo", std::sqrt(h * h + dz * dz),
				std::atan2(dz, h) * 57.29578f, std::sqrt(cx * cx + cy * cy));
		}
		if (hm > 0.0f) {
			for (float& c : hc) c /= hm;
			float g = -1.0f, ld = -1.0f;
			for (auto& e : a_backup.entries) {
				if (e.hidden && e.body && StillOwns(e)) {
					g = static_cast<float>(e.body->motion.gravityFactor);
					ld = static_cast<float>(e.body->motion.motionState.linearDamping);
					break;
				}
			}
			float hv = 0.0f, hlo = 1e9f;
			for (auto& b : bs) {
				if (b.hidden) { hv = std::max(hv, b.v); hlo = std::min(hlo, b.p[2]); }
			}
			out += std::format(" | hidden remnant mass {:.2f} (gravity {:.2f}, damping {:.1f}, fastest {:.0f} u/s, lowest body {:.0f} u above the flo), its COM {:.0f} u above the flo, {:.0f} u from the visible COM",
				hm, g, ld, hv, hlo - flo, hc[2] - flo, std::sqrt((hc[0] - com[0]) * (hc[0] - com[0]) + (hc[1] - com[1]) * (hc[1] - com[1]) + (hc[2] - com[2]) * (hc[2] - com[2])));
		}
		// joints
		std::unordered_set<const void*> seenJ;
		std::string js;
		int nj = 0;
		for (auto& e : a_backup.entries) {
			if (!StillOwns(e) || !e.node) continue;
			ForEachConstraint(BhkOf(e.node.get()), [&](RE::bhkSerializable*, RE::hkpConstraintInstance* a_inst) {
				if (!seenJ.insert(a_inst).second) return;
				auto* b0 = reinterpret_cast<RE::hkpRigidBody*>(a_inst->entities[0]);
				auto* b1 = reinterpret_cast<RE::hkpRigidBody*>(a_inst->entities[1]);
				const auto i0 = idx.find(b0), i1 = idx.find(b1);
				if (i0 == idx.end() || i1 == idx.end()) return;
				const auto& A = bs[i0->second];
				const auto& Bb = bs[i1->second];
				if (A.hidden && Bb.hidden) return;   // inside the remnant
				++nj;
				auto* d = a_inst->data;
				const int type = d ? d->GetType() : -1;
				const auto* in = a_inst->internal;
				const auto* rt = in ? reinterpret_cast<const RE::hkpSolverResults*>(in->runtime) : nullptr;
				const bool live = in != nullptr;
				std::string j = std::format(" [{}{}-{}{}{}", A.hidden ? "h:" : "", A.tag, Bb.hidden ? "h:" : "", Bb.tag, live ? "" : " (out of world)");
				if (type == RE::hkpConstraintData::ConstraintType::kRagdoll) {
					auto* rd = static_cast<RE::hkpRagdollConstraintData*>(d);
					auto& a = rd->atoms;
					j += std::format(" rag fric {:.2f}{} twist {:.0f}..{:.0f} cone {:.0f} plane {:.0f}..{:.0f}", a.angFriction.maxFrictionTorque,
						a.angFriction.enabled ? "" : "(off)", a.twistLimit.minAngle * 57.3f, a.twistLimit.maxAngle * 57.3f, a.coneLimit.maxAngle * 57.3f,
						a.planesLimit.minAngle * 57.3f, a.planesLimit.maxAngle * 57.3f);
					if (rt && in->runtimeSize >= sizeof(RE::hkpRagdollConstraintData::Runtime)) {
						const auto* r = reinterpret_cast<const RE::hkpRagdollConstraintData::Runtime*>(in->runtime);
						auto& s = r->solverResults;
						j += std::format(" | imp fric {:.3f} {:.3f} {:.3f} twist {:.3f} cone {:.3f} (angle {:.0f}) plane {:.3f} lin {:.3f} {:.3f} {:.3f}", s[3].impulse, s[4].impulse,
							s[5].impulse, s[6].impulse, s[7].impulse, r->coneAngle * 57.3f, s[8].impulse, s[9].impulse, s[10].impulse, s[11].impulse);
					} else {
						j += " | no runtime";
					}
				} else if (type == RE::hkpConstraintData::ConstraintType::kLimitedHinge) {
					auto* hd = static_cast<RE::hkpLimitedHingeConstraintData*>(d);
					auto& a = hd->atoms;
					j += std::format(" hinge fric {:.2f}{} limit {:.0f}..{:.0f}", a.angFriction.maxFrictionTorque, a.angFriction.enabled ? "" : "(off)",
						a.angLimit.minAngle * 57.3f, a.angLimit.maxAngle * 57.3f);
					if (rt && in->runtimeSize >= sizeof(RE::hkpLimitedHingeConstraintData::Runtime)) {
						const auto* r = reinterpret_cast<const RE::hkpLimitedHingeConstraintData::Runtime*>(in->runtime);
						auto& s = r->solverResults;
						j += std::format(" | imp fric {:.3f} limit {:.3f} (angle {:.0f}) ang {:.3f} {:.3f} lin {:.3f} {:.3f} {:.3f}", s[1].impulse, s[2].impulse,
							s[2].data * -57.3f, s[3].impulse, s[4].impulse, s[5].impulse, s[6].impulse, s[7].impulse);
					} else {
						j += " | no runtime";
					}
				} else {
					j += std::format(" type {}", type);
				}
				js += j + "]";
			});
		}
		out += std::format(" | joints {}:{}", nj, js);
		return out;
	}

	std::string MotionSummary(RagdollBackup& a_backup)
	{
		if (a_backup.Empty()) {
			return "none";
		}
		int dyn = 0, kf = 0, fx = 0, hidColl = 0;
		float zlo = 1e9f, zhi = -1e9f, vmax = 0.0f;
		std::string lowName, hidNames, fastName;
		std::unordered_set<RE::hkpRigidBody*> seen;
		for (auto& e : a_backup.entries) {
			if (!e.body || !StillOwns(e) || !seen.insert(e.body).second) {
				continue;
			}
			if (e.hidden) {
				const auto hl = Filter(e.body) & kLayerMask;
				if (hl != kNonCol) {   // world-only (g_hiddenLayer: still meets the ground) or anything else
					++hidColl;
					if (hidNames.size() < 160) hidNames += std::format(" {}(layer {})", e.node->name.c_str(), hl);
				}
				continue;
			}
			const auto mt = e.body->motion.type.get();
			if (mt == RE::hkpMotion::MotionType::kKeyframed) ++kf;
			else if (mt == RE::hkpMotion::MotionType::kFixed) ++fx;
			else ++dyn;
			const float z = e.node ? e.node->world.translate.z : 0.0f;
			if (z < zlo) { zlo = z; lowName = e.node->name.c_str(); }
			zhi = std::max(zhi, z);
			const auto* f = reinterpret_cast<const float*>(&e.body->motion.linearVelocity);
			const float sp = std::sqrt(f[0] * f[0] + f[1] * f[1] + f[2] * f[2]) * 69.99125f;
			if (sp > vmax) { vmax = sp; fastName = e.node ? e.node->name.c_str() : ""; }
		}
		return std::format("dynamic {} keyframed {} fixed {}, z span {:.1f} u (lowest '{}'), fastest {:.0f} u/s ('{}'), hidden bodies with a colliding layer {}{}", dyn, kf, fx,
			zhi > zlo ? zhi - zlo : 0.0f, lowName, vmax, fastName, hidColl, hidNames);
	}

	int MirrorNodeScales(RE::NiAVObject* a_src, RE::NiAVObject* a_dst, std::string* a_names)
	{
		// [v43q fix] test 11:52: name lookups found a bone of the same name inside a worn / attached NIF first ('NPC Spine2 [Spn2]'
		// 0.90 on the victim - not its skeleton's: the victim's head kept world 0.92) and made the copy's chest 10 % smaller (head
		// world 0.83). Only the 'NPC' node (RaceMenu height, the evidence: 'NPC 0.88/0.91' vs '1.00/1.03'), and by WORLD scale.
		if (!a_src || !a_dst) {
			return 0;
		}
		auto* s = a_src->GetObjectByName("NPC");
		auto* d = a_dst->GetObjectByName("NPC");
		if (!s || !d || !d->parent) {
			return 0;
		}
		const float pw = d->parent->world.scale;
		if (pw <= 1e-4f) {
			return 0;
		}
		const float want = s->world.scale / pw;
		if (want < 0.5f || want > 2.0f || std::abs(want - d->local.scale) <= 0.002f) {
			return 0;
		}
		if (a_names) {
			*a_names += std::format(" NPC {:.3f}->{:.3f} (world {:.3f} -> victim's {:.3f})", d->local.scale, want, d->world.scale, s->world.scale);
		}
		d->local.scale = want;
		RE::NiUpdateData ud{};
		a_dst->Update(ud);
		return 1;
	}

	// [v49h48n] user 12/17 04:23 (field photos): on the lower half of a male split the scrotum sat above the shaft, pushed toward the
	// belly; on a female lower half two round bulges stood out of the buttocks. Both are bones CBPC moves (CBPCMasterConfig_SOSScroum:
	// 'NPC GenitalsScrotum [GenScrot]', CBPCMasterConfig_3BA: 'NPC L/R Butt'). CBPC keeps, per actor and bone, the bone's local
	// position / rotation of the FIRST frame it processes it as that bone's rest pose (cbp.pdb, class Thing: updateThingFirstRun,
	// thingDefaultPos, thingDefaultRot) and moves the bone around that pose from then on. The copy is prepared fSpawnDepth (3000 u)
	// under the victim - past CBPC's ActorBounceDistance (2048, CBPCSystem.ini) - so CBPC first sees it AFTER CopyPose gave it the
	// victim's local transforms, including the offsets CBPC itself had put on the victim's scrotum / butt while it fell. Those
	// offsets became the copy's rest pose for good (and CBPC's own offsets came on top). The copy now keeps its own (animation) value
	// on those bones, so CBPC finds the real rest pose. Names: CBPC's own config map, so a friend's setup with other bones is covered.
	const std::unordered_set<std::string>& PhysicsBoneNames()
	{
		static const std::unordered_set<std::string> names = [] {
			std::unordered_set<std::string> s;
			// built in (CBBE 3BA CBPC config + SOS / SOS scrotum + vagina maps), in case no config can be read
			for (const char* n : { "NPC GenitalsScrotum [GenScrot]", "GenitalsScrotumLag", "NPC Genitals01 [Gen01]", "NPC Genitals02 [Gen02]",
				     "NPC Genitals03 [Gen03]", "NPC Genitals04 [Gen04]", "NPC Genitals05 [Gen05]", "NPC Genitals06 [Gen06]", "GenitalsLag01",
				     "GenitalsLag02", "GenitalsLag03", "GenitalsLag04", "GenitalsLag05", "GenitalsLag06", "NPC L Breast", "NPC R Breast",
				     "L Breast01", "L Breast02", "L Breast03", "R Breast01", "R Breast02", "R Breast03", "NPC L Butt", "NPC R Butt", "NPC Belly",
				     "HDT Belly", "NPC L FrontThigh", "NPC R FrontThigh", "NPC L RearThigh", "NPC R RearThigh", "NPC L RearCalf [LrClf]",
				     "NPC R RearCalf [RrClf]", "VaginaB1", "Clitoral1", "NPC L Pussy02", "NPC R Pussy02" }) {
				s.insert(ToLower(n));
			}
			int files = 0, added = 0;
			std::error_code ec;
			const std::filesystem::path dir{ "Data/SKSE/Plugins" };
			for (std::filesystem::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
				const auto fn = ToLower(it->path().filename().string());
				if (fn.rfind("cbpcmasterconfig", 0) != 0 || it->path().extension() != ".txt") continue;
				std::ifstream in(it->path());
				if (!in) continue;
				++files;
				bool map = false;
				for (std::string line; std::getline(in, line);) {
					if (const auto h = line.find('#'); h != std::string::npos) line.erase(h);
					const auto b = line.find_first_not_of(" \t\r");
					if (b == std::string::npos) continue;
					line = line.substr(b, line.find_last_not_of(" \t\r") - b + 1);
					if (line.front() == '[') {
						map = ToLower(line).rfind("[configmap]", 0) == 0;
						continue;
					}
					if (!map || line.front() == '<' || line.front() == '>') continue;
					const auto eq = line.find('=');
					if (eq == std::string::npos || eq == 0) continue;
					auto key = line.substr(0, eq);
					key.erase(key.find_last_not_of(" \t") + 1);
					if (!key.empty() && s.insert(ToLower(key)).second) ++added;
				}
			}
			logger::info("[PosePhysics] CopyPose leaves {} bone-physics bones to the copy ({} CBPC master config file(s) read, {} name(s) beyond the "
			             "built-in list{})", s.size(), files, added, ec ? std::format(", folder: {}", ec.message()) : std::string{});
			return s;
		}();
		return names;
	}

	int CopyPose(RE::NiAVObject* a_src, RE::NiAVObject* a_dst, bool a_skipPhysics, int* a_skipped)
	{
		if (!a_src || !a_dst) {
			return 0;
		}
		int n = 0;
		const auto* skip = a_skipPhysics ? &PhysicsBoneNames() : nullptr;
		std::function<void(RE::NiAVObject*)> visit = [&](RE::NiAVObject* a_obj) {
			if (!a_obj) {
				return;
			}
			if (a_obj->name.size() > 0 && skip && skip->contains(ToLower(a_obj->name.c_str()))) {
				if (a_skipped) ++*a_skipped;   // the copy's own value stays (its children are still copied)
			} else if (a_obj->name.size() > 0) {
				if (auto* src = a_src->GetObjectByName(a_obj->name)) {
					a_obj->local.rotate = src->local.rotate;
					a_obj->local.translate = src->local.translate;
					++n;
				}
			}
			if (auto* node = a_obj->AsNode()) {
				for (auto& child : node->GetChildren()) {
					visit(child.get());
				}
			}
		};
		if (auto* dstNode = a_dst->AsNode()) {
			for (auto& child : dstNode->GetChildren()) {  // keep the root itself (world placement) untouched
				visit(child.get());
			}
		}
		RE::NiUpdateData ud{};
		a_dst->Update(ud);
		return n;
	}

	RE::NiPoint3 NodeWorldPos(RE::NiAVObject* a_root, const char* a_name)
	{
		if (!a_root) {
			return {};
		}
		if (auto* node = a_root->GetObjectByName(a_name)) {
			return node->world.translate;
		}
		return a_root->world.translate;
	}

	// ------------------------------------------------------------------ [02:47] floor decals + rays

	std::vector<RE::BSTempEffect*> WorldDecals()
	{
		std::vector<RE::BSTempEffect*> out;
		auto add = [&](RE::BSTempEffect* a_e) {
			if (a_e && std::find(out.begin(), out.end(), a_e) == out.end()) {
				out.push_back(a_e);
			}
		};
		if (auto* dm = RE::BGSDecalManager::GetSingleton()) {
			for (auto& e : dm->decals) {
				add(e.get());
			}
			for (auto& n : dm->decalNodes) {
				if (n) {
					for (auto& e : n->GetRuntimeData().decals) {
						add(e.get());
					}
				}
			}
		}
		// [04:56 test: the manager's own list stayed empty while its counter rose 22 -> 79] the game keeps world decals in
		// BGSDecalNode children of the objects they lie on: every one under the player's cell is collected
		if (auto* pc = RE::PlayerCharacter::GetSingleton(); pc && pc->GetParentCell()) {
			auto* ld = pc->GetParentCell()->GetRuntimeData().loadedData;
			std::function<void(RE::NiAVObject*, int)> walk = [&](RE::NiAVObject* a_o, int a_depth) {
				auto* node = a_o ? a_o->AsNode() : nullptr;
				if (!node || a_depth > 24) {
					return;
				}
				if (auto* dn = netimmerse_cast<RE::BGSDecalNode*>(node)) {
					for (auto& e : dn->GetRuntimeData().decals) {
						add(e.get());
					}
				}
				for (auto& c : node->GetChildren()) {
					walk(c.get(), a_depth + 1);
				}
			};
			if (ld && ld->cell3D) {
				walk(ld->cell3D.get(), 0);
			}
		}
		if (auto* pl = RE::ProcessLists::GetSingleton()) {
			RE::BSSpinLockGuard g(pl->globalEffectsLock);
			for (auto& e : pl->globalTempEffects) {
				if (!e) {
					continue;
				}
				const auto t = e->GetType();
				if (t == RE::TEMP_EFFECT_TYPE::kDecal || t == RE::TEMP_EFFECT_TYPE::kGeometryDecal) {
					add(e.get());
				}
			}
		}
		return out;
	}

	// [05:43 test: 34 new temp effects "7:BSTempEffectSimpleDecal"] in 1.5.97 the simple (floor / wall) decal does NOT report
	// kDecal from GetType() - it returns the base kDefault (7). It is recognised by its RTTI name instead.
	bool IsSimpleDecal(RE::BSTempEffect* a_e)
	{
		if (!a_e) {
			return false;
		}
		if (a_e->GetType() == RE::TEMP_EFFECT_TYPE::kDecal) {
			return true;
		}
		const auto* rtti = a_e->GetRTTI();
		return rtti && rtti->name && std::string_view(rtti->name) == "BSTempEffectSimpleDecal";
	}

	std::string DecalDetail(RE::BSTempEffect* a_e)
	{
		if (!IsSimpleDecal(a_e)) {
			return "not a simple decal";
		}
		auto* d = static_cast<RE::BSTempEffectSimpleDecal*>(a_e);
		std::string chain;
		RE::NiAVObject* o = d->decalNode.get();
		for (int i = 0; o && i < 6; ++i, o = o->parent) {
			const char* n = o->name.c_str();
			std::string ref;
			if (auto* u = o->GetUserData()) {
				ref = std::format("[{:08X}]", u->GetFormID());
			}
			chain += std::format("{}{}{}{}", i ? " < " : "", n && *n ? n : "-", ref, o->GetAppCulled() ? "(culled)" : "");
		}
		auto* g = d->effect3D.get();
		return std::format("dir ({:.2f},{:.2f},{:.2f}) {:.0f}x{:.0f}x{:.0f} perm {} life {:.1f} age {:.2f} init {} | 3D {} | shape {} | node: {}",
			d->direction1.x, d->direction1.y, d->direction1.z, d->width, d->height, d->depth, d->permanent, d->lifetime, d->age, d->initialized,
			g ? std::format("'{}' culled={} parent={}", g->name.c_str() ? g->name.c_str() : "-", g->GetAppCulled(), g->parent ? "yes" : "NO") : std::string("NONE"),
			d->avShape ? std::format("culled={} parent={}", d->avShape->GetAppCulled(), d->avShape->parent ? "yes" : "NO") : std::string("none"),
			chain.empty() ? std::string("none") : chain);
	}

	std::string DescribeDecal(RE::BSTempEffect* a_effect, const RE::NiPoint3* a_ref)
	{
		if (!a_effect) {
			return "null";
		}
		const auto t = a_effect->GetType();
		RE::NiPoint3 at{};
		RE::FormID tex = 0;
		const char* kind = "effect";
		std::string extra;
		if (IsSimpleDecal(a_effect)) {
			auto* d = static_cast<RE::BSTempEffectSimpleDecal*>(a_effect);
			at = d->origin1;
			tex = d->textureSet ? d->textureSet->GetFormID() : 0;
			kind = "floor/wall decal";
			extra = std::format(" {:.0f}x{:.0f}", d->width, d->height);
		} else if (t == RE::TEMP_EFFECT_TYPE::kGeometryDecal) {
			auto* d = static_cast<RE::BSTempEffectGeometryDecal*>(a_effect);
			at = d->origin;
			tex = d->texSet ? d->texSet->GetFormID() : 0;
			kind = "decal ON A MESH";
			if (d->attachedGeometry) {
				extra = std::format(" on '{}'", d->attachedGeometry->name.c_str());
			}
		}
		std::string out = std::format("{} at ({:.0f},{:.0f},{:.0f}) txst {:08X}{} life {:.0f}s", kind, at.x, at.y, at.z, tex, extra, a_effect->lifetime);
		if (a_ref) {
			out += std::format(" | {:.0f}u from the floor point", at.GetDistance(*a_ref));
		}
		return out;
	}

	std::string DecalCounters(std::uint32_t* a_count)
	{
		auto* dm = RE::BGSDecalManager::GetSingleton();
		if (!dm) {
			return "no decal manager";
		}
		if (a_count) {
			*a_count = dm->decalCount;
		}
		return std::format("list {} (count {}, skin {}, this frame {})", dm->decals.size(), dm->decalCount, dm->skinDecalCount, dm->decalCountCurrentFrame);
	}

	bool DecalInfo(RE::BSTempEffect* a_e, RE::NiPoint3& a_at, RE::FormID& a_tex, float& a_width, bool& a_onActor)
	{
		a_onActor = false;
		if (!a_e) {
			return false;
		}
		const auto t = a_e->GetType();
		if (IsSimpleDecal(a_e)) {
			auto* d = static_cast<RE::BSTempEffectSimpleDecal*>(a_e);
			a_at = d->origin1;
			a_tex = d->textureSet ? d->textureSet->GetFormID() : 0;
			a_width = d->width;
			return true;
		}
		if (t == RE::TEMP_EFFECT_TYPE::kGeometryDecal) {
			auto* d = static_cast<RE::BSTempEffectGeometryDecal*>(a_e);
			a_at = d->origin;
			a_tex = d->texSet ? d->texSet->GetFormID() : 0;
			a_width = d->width;
			// skinned target = a body / armour piece (blood on a person), not the floor
			a_onActor = d->attachedGeometry && d->attachedGeometry->GetGeometryRuntimeData().skinInstance;
			return true;
		}
		return false;
	}

	// [05:14 test: 0 cleared - the floor decals are GEOMETRY decals (projected onto the floor mesh), not simple decals]
	int ClearFloorDecals()
	{
		int n = 0;
		for (auto* e : WorldDecals()) {
			RE::NiPoint3 at;
			RE::FormID tex = 0;
			float wdt = 0.0f;
			bool onActor = false;
			if (!DecalInfo(e, at, tex, wdt, onActor) || onActor) {
				continue;  // blood on bodies stays (only floor / walls are cleared)
			}
			if (auto* g = e->Get3D()) {
				g->SetAppCulled(true);  // gone from the screen right now
			}
			if (IsSimpleDecal(e)) {
				static_cast<RE::BSTempEffectSimpleDecal*>(e)->permanent = false;
			}
			e->lifetime = 0.01f;  // and removed by the game itself on its next update
			e->age = 1.0f;
			++n;
		}
		return n;
	}

	// ---------------------------------------------------------------------------------------------------------------
	// decal spy
	namespace
	{
		std::atomic<long long> g_spyUntil{ 0 };
		std::atomic<int> g_spyLeft{ 0 };
		std::atomic<std::uint32_t> g_spyTag{ 0 };
		long long SpyNow()
		{
			return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
		}
		bool SpyOn()
		{
			return SpyNow() < g_spyUntil.load() && g_spyLeft.load() > 0;
		}
		std::string SpyChain(RE::NiAVObject* a_o)
		{
			std::string s;
			for (int i = 0; a_o && i < 7; ++i, a_o = a_o->parent) {
				const char* n = a_o->name.c_str();
				const auto* rtti = a_o->GetRTTI();
				std::string ref;
				if (auto* u = a_o->GetUserData()) {
					ref = std::format("[{:08X}]", u->GetFormID());
				}
				s += std::format("{}{}({}){}", i ? " < " : "", n && *n ? n : "-", rtti && rtti->name ? rtti->name : "?", ref);
			}
			return s.empty() ? std::string("none") : s;
		}
		void SpyLog(const char* a_what, RE::BSTempEffectGeometryDecal* a_d, const std::string& a_extra = {})
		{
			if (!a_d || !SpyOn()) {
				return;
			}
			// only Enhanced Blood Textures decals (the pools): DF's own spray decals would flood the window
			const auto* file = a_d->texSet ? a_d->texSet->GetFile(0) : nullptr;
			// [12/03 v33o] + this plugin's white floor decals: which floor mesh each one lies on
			if (!file || (file->GetFilename().find("Enhanced Blood") == std::string_view::npos && file->GetFilename().find("BodySplitFramework") == std::string_view::npos)) {
				return;
			}
			if (--g_spyLeft < 0) {
				return;
			}
			const auto tex = a_d->texSet ? a_d->texSet->GetFormID() : 0;
			logger::info("[DecalSpy {}] {} {:p} tex {:08X} at ({:.0f},{:.0f},{:.0f}) dir ({:.2f},{:.2f},{:.2f}) w {:.0f} flags {:X} life {:.1f} age {:.2f} init {} | decal geo {} | on: {} | parent: {} | decalNode: {} | queued {}{}",
				g_spyTag.load(), a_what, static_cast<void*>(a_d), tex, a_d->origin.x, a_d->origin.y, a_d->origin.z, a_d->direction.x, a_d->direction.y, a_d->direction.z,
				a_d->width, a_d->flags, a_d->lifetime, a_d->age, a_d->initialized,
				a_d->decal ? std::format("{} tris-shape culled={}", a_d->decal->name.c_str() ? a_d->decal->name.c_str() : "-", a_d->decal->GetAppCulled()) : std::string("null"),
				SpyChain(a_d->attachedGeometry.get()), SpyChain(a_d->attachedGeometryParent.get()), SpyChain(a_d->decalNode.get()),
				a_d->queuedDecal ? "yes" : "no", a_extra);
		}
		struct SpyInit
		{
			static void thunk(RE::BSTempEffectGeometryDecal* a_this)
			{
				func(a_this);
				SpyLog("Initialize", a_this);
			}
			static inline REL::Relocation<decltype(thunk)> func;
		};
		struct SpyAttach
		{
			static void thunk(RE::BSTempEffectGeometryDecal* a_this)
			{
				func(a_this);
				SpyLog("Attach", a_this);
			}
			static inline REL::Relocation<decltype(thunk)> func;
		};
		struct SpyDetach
		{
			static void thunk(RE::BSTempEffectGeometryDecal* a_this)
			{
				SpyLog("Detach", a_this);
				func(a_this);
			}
			static inline REL::Relocation<decltype(thunk)> func;
		};
		struct SpyUpdate
		{
			static bool thunk(RE::BSTempEffectGeometryDecal* a_this, float a_dt)
			{
				const bool r = func(a_this, a_dt);
				if (!r) {
					SpyLog("Update->false (finished)", a_this);
				}
				return r;
			}
			static inline REL::Relocation<decltype(thunk)> func;
		};
	}

	void InstallDecalSpy()
	{
		REL::Relocation<std::uintptr_t> vt{ RE::VTABLE_BSTempEffectGeometryDecal[0] };
		SpyInit::func = vt.write_vfunc(0x25, SpyInit::thunk);
		SpyAttach::func = vt.write_vfunc(0x26, SpyAttach::thunk);
		SpyDetach::func = vt.write_vfunc(0x27, SpyDetach::thunk);
		SpyUpdate::func = vt.write_vfunc(0x28, SpyUpdate::thunk);
		logger::info("[DecalSpy] geometry decal Initialize/Attach/Detach/Update hooked (logs only inside a pool window)");
	}

	void DecalSpyWindow(int a_ms, int a_maxLines, std::uint32_t a_tag)
	{
		g_spyTag = a_tag;
		g_spyLeft = std::max(g_spyLeft.load(), a_maxLines);
		g_spyUntil = std::max(g_spyUntil.load(), SpyNow() + a_ms);
	}

	std::vector<std::string> RenderStateReport(RE::NiAVObject* a_root)
	{
		std::vector<std::string> out;
		if (!a_root) {
			return out;
		}
		int total = 0;
		RE::BSVisit::TraverseScenegraphGeometries(a_root, [&](RE::BSGeometry* g) {
			if (g->GetAppCulled()) {
				return RE::BSVisit::BSVisitControl::kContinue;
			}
			bool hiddenUp = false;
			for (auto* p = g->parent; p; p = p->parent) {
				hiddenUp = hiddenUp || p->GetAppCulled();
			}
			if (hiddenUp) {
				return RE::BSVisit::BSVisitControl::kContinue;
			}
			++total;
			auto& rd = g->GetGeometryRuntimeData();
			auto* ap = netimmerse_cast<RE::NiAlphaProperty*>(rd.properties[RE::BSGeometry::States::kProperty].get());
			auto* sp = netimmerse_cast<RE::BSShaderProperty*>(rd.properties[RE::BSGeometry::States::kEffect].get());
			auto* lsp = netimmerse_cast<RE::BSLightingShaderProperty*>(sp);
			const float shA = sp ? sp->alpha : 1.0f;
			float matA = 1.0f;
			if (lsp && lsp->material) {
				matA = static_cast<RE::BSLightingShaderMaterialBase*>(lsp->material)->materialAlpha;
			}
			const float fade = sp && sp->fadeNode ? sp->fadeNode->GetRuntimeData().currentFade : -1.0f;
			const bool blend = ap && (ap->alphaFlags & 1);
			const bool effect = sp && sp->effectData;
			if (!blend && shA > 0.999f && matA > 0.999f && (fade < 0.0f || fade > 0.999f) && !effect) {
				return RE::BSVisit::BSVisitControl::kContinue;
			}
			out.push_back(std::format("'{}' {} alpha {} | shader alpha {:.2f} material alpha {:.2f} fade {:.2f}{} | flags {:016X}", g->name.c_str(),
				sp ? (sp->GetRTTI() && sp->GetRTTI()->name ? sp->GetRTTI()->name : "?") : "no shader",
				ap ? std::format("{:04X}/{}", ap->alphaFlags, ap->alphaThreshold) : std::string("none"), shA, matA, fade, effect ? " EFFECT-SHADER" : "",
				sp ? sp->flags.underlying() : 0ull));
			return RE::BSVisit::BSVisitControl::kContinue;
		});
		// effect shaders (TESEffectShader: ghost / ethereal / spell membranes) currently playing on this 3D's reference
		std::string fx;
		if (auto* ref = a_root->GetUserData(); ref) {
			if (auto* pl = RE::ProcessLists::GetSingleton()) {
				pl->ForEachShaderEffect([&](RE::ShaderReferenceEffect* e) {
					if (e && e->target.get().get() == ref) {
						auto* sh = e->effectData;
						fx += std::format(" {:08X}{}{}", sh ? sh->GetFormID() : 0, sh && sh->GetFile(0) ? std::format("[{}]", sh->GetFile(0)->GetFilename()) : std::string(),
							e->finished ? "(finished)" : "");
					}
					return RE::BSContainer::ForEachResult::kContinue;
				});
			}
		}
		const float rootFade = a_root->AsFadeNode() ? a_root->AsFadeNode()->GetRuntimeData().currentFade : -1.0f;
		out.insert(out.begin(), std::format("{} visible geometries, {} blended / faded / with an effect shader | root fade {:.2f} | effect shaders on the ref:{}", total,
			out.size(), rootFade, fx.empty() ? " none" : fx));
		return out;
	}

	bool FloorBelow(RE::TESObjectCELL* a_cell, const RE::NiPoint3& a_from, float a_length, RE::NiPoint3& a_floor, std::string* a_log, RE::NiPoint3* a_normal,
		bool a_passSmall)
	{
		auto* world = a_cell ? a_cell->GetbhkWorld() : nullptr;
		if (!world) {
			if (a_log) {
				*a_log = "no havok world";
			}
			return false;
		}
		const float s = RE::bhkWorld::GetWorldScale();
		RE::NiPoint3 from = a_from;
		const RE::NiPoint3 end{ a_from.x, a_from.y, a_from.z - a_length };
		for (int i = 0; i < 10 && from.z > end.z; ++i) {
			RE::bhkPickData pick;
			pick.rayInput.from = RE::hkVector4(from.x * s, from.y * s, from.z * s, 0.0f);
			pick.rayInput.to = RE::hkVector4(end.x * s, end.y * s, end.z * s, 0.0f);
			pick.rayInput.filterInfo = static_cast<std::uint32_t>(RE::COL_LAYER::kCharController);
			world->PickObject(pick);
			if (!pick.rayOutput.HasHit()) {
				if (a_log) {
					*a_log += std::format("{}no hit below {:.0f}u", a_log->empty() ? "" : " | ", a_from.z - from.z);
				}
				return false;
			}
			const float fr = pick.rayOutput.hitFraction;
			const RE::NiPoint3 hit{ from.x, from.y, from.z + (end.z - from.z) * fr };
			auto* col = pick.rayOutput.rootCollidable;
			const auto layer = col ? col->GetCollisionLayer() : RE::COL_LAYER::kUnidentified;
			auto* ref = col ? RE::TESHavokUtilities::FindCollidableRef(*col) : nullptr;
			const int li = static_cast<int>(layer);
			// collision layers 4 clutter, 5 weapon, 6 projectile, 7 spell, 19 small debris, 25 shell casing (Creation Kit layer list)
			const bool small = a_passSmall && (li == 4 || li == 5 || li == 6 || li == 7 || li == 19 || li == 25);
			const bool actorBody = small || layer == RE::COL_LAYER::kBiped || layer == RE::COL_LAYER::kDeadBip || layer == RE::COL_LAYER::kBipedNoCC ||
			                       layer == RE::COL_LAYER::kCharController || layer == RE::COL_LAYER::kPathingPick || (ref && ref->As<RE::Actor>());
			if (a_log) {
				*a_log += std::format("{}L{} {}{:.1f}u{}", a_log->empty() ? "" : " | ", static_cast<int>(layer),
					ref ? std::format("{:08X} '{}' ", ref->GetFormID(), ref->GetName()) : std::string(), a_from.z - hit.z,
					small ? " (small object - passed)" : actorBody ? " (actor body - passed)" : " = FLOOR");
			}
			if (!actorBody) {
				a_floor = hit;
				if (a_normal) {
					const auto* nf = reinterpret_cast<const float*>(&pick.rayOutput.normal);
					RE::NiPoint3 nn{ nf[0], nf[1], nf[2] };
					const float nl = nn.Length();
					*a_normal = nl > 1e-4f ? nn * (1.0f / nl) : RE::NiPoint3{ 0.0f, 0.0f, 1.0f };
				}
				return true;
			}
			from = RE::NiPoint3{ hit.x, hit.y, hit.z - 0.5f };  // on through the body
		}
		return false;
	}

	// [+ 12/01 12:55] test push through the game's own bhkRigidBody setters (they wake a resting body - writing hkpMotion
	// directly, as NudgeNodes does, leaves a deactivated island asleep: game 12:47, console pushes did not move the half)
	int PushBodies(RE::NiAVObject* a_root, const std::vector<std::string>& a_names, const RE::NiPoint3& a_dvUps, const RE::NiPoint3& a_spin)
	{
		constexpr float kU = 69.99125f;  // game units per havok meter
		int n = 0;
		for (auto& nm : a_names) {
			auto* node = a_root ? a_root->GetObjectByName(nm) : nullptr;
			auto* rb = static_cast<RE::hkpRigidBody*>(GetWorldObject(node));
			auto* bb = node ? BhkBody(node) : nullptr;
			if (!rb || !bb || rb->motion.type.get() == RE::hkpMotion::MotionType::kFixed) {
				continue;
			}
			const auto* f = reinterpret_cast<const float*>(&rb->motion.linearVelocity);
			const auto* g = reinterpret_cast<const float*>(&rb->motion.angularVelocity);
			const RE::hkVector4 v(f[0] + a_dvUps.x / kU, f[1] + a_dvUps.y / kU, f[2] + a_dvUps.z / kU, 0.0f);
			const RE::hkVector4 w(g[0] + a_spin.x, g[1] + a_spin.y, g[2] + a_spin.z, 0.0f);
			bb->SetLinearVelocity(v);
			bb->SetAngularVelocity(w);
			++n;
		}
		return n;
	}

	float ListedMass(RagdollBackup& a_backup, RE::NiAVObject* a_currentRoot, const std::string& a_spec)
	{
		if (a_backup.Empty() || !a_currentRoot || a_currentRoot != a_backup.root.get()) {
			return 0.0f;
		}
		float mass = 0.0f;
		std::unordered_set<RE::hkpRigidBody*> seen;
		std::stringstream ss(a_spec);
		std::string item;
		while (std::getline(ss, item, ',')) {
			std::string name = item.substr(0, item.rfind(':'));
			while (!name.empty() && name.front() == ' ') {
				name.erase(name.begin());
			}
			for (auto& e : a_backup.entries) {
				if (!e.hidden && e.node && e.body && name == e.node->name.c_str() && StillOwns(e) && seen.insert(e.body).second) {
					mass += e.body->motion.GetMass();
					break;
				}
			}
		}
		return mass;
	}

	bool MeanVelocity(RE::NiAVObject* a_root, RE::NiPoint3& a_v, int* a_dynamic, int* a_keyframed)
	{
		constexpr float kU = 69.99125f;
		std::vector<std::pair<RE::NiAVObject*, int>> list;
		CollectBodies(a_root, 0, list);
		std::unordered_set<RE::hkpRigidBody*> seen;
		RE::NiPoint3 sum{};
		float mass = 0.0f;
		int dyn = 0, key = 0;
		for (auto& [node, depth] : list) {
			auto* rb = static_cast<RE::hkpRigidBody*>(GetWorldObject(node));
			if (!rb || !seen.insert(rb).second) {
				continue;
			}
			const auto mt = rb->motion.type.get();
			if (mt == RE::hkpMotion::MotionType::kKeyframed || mt == RE::hkpMotion::MotionType::kFixed) {
				++key;
				continue;
			}
			const float m = std::max(0.05f, rb->motion.GetMass());
			const auto* f = reinterpret_cast<const float*>(&rb->motion.linearVelocity);
			sum += RE::NiPoint3{ f[0], f[1], f[2] } * m;
			mass += m;
			++dyn;
		}
		if (a_dynamic) {
			*a_dynamic = dyn;
		}
		if (a_keyframed) {
			*a_keyframed = key;
		}
		if (mass <= 0.0f) {
			return false;
		}
		a_v = sum * (kU / mass);
		return true;
	}

	RigidHit ApplyRigidImpulse(RagdollBackup* a_backup, RE::NiAVObject* a_root, const RE::NiPoint3& a_point, const RE::NiPoint3& a_impulseHk, float a_maxLever,
		float a_maxSpin, float a_maxSpeed, int a_lever, const RE::NiPoint3* a_axis)
	{
		constexpr float kU = 69.99125f;  // game units per havok meter
		RigidHit out;
		struct Piece
		{
			RE::hkpRigidBody* rb;
			RE::bhkRigidBody* bb;
			float m;
			RE::NiPoint3 x;  // centre of mass, havok meters
			std::string name;
		};
		std::vector<Piece> parts;
		std::unordered_set<RE::hkpRigidBody*> seen;
		int skipped = 0;
		RE::NiPoint3 nodeSum{};
		auto take = [&](RE::NiAVObject* a_node) {
			auto* rb = static_cast<RE::hkpRigidBody*>(GetWorldObject(a_node));
			auto* bb = a_node ? BhkBody(a_node) : nullptr;
			if (!rb || !bb || !seen.insert(rb).second) {
				return;
			}
			const auto mt = rb->motion.type.get();
			if (mt == RE::hkpMotion::MotionType::kKeyframed || mt == RE::hkpMotion::MotionType::kFixed) {
				++skipped;
				return;
			}
			// hkMotionState: transform (0x00), sweptTransform (0x40) = centerOfMass0, centerOfMass1 (0x50), ... - the body's
			// current centre of mass in world space is centerOfMass1. It is the body itself that counts: at the split frame the
			// copy's NODES still stand where it was spawned (game 03:30: nodes at z -2951, bodies already matched to the victim).
			const auto* ms = reinterpret_cast<const float*>(&rb->motion.motionState);
			RE::NiPoint3 x{ ms[20], ms[21], ms[22] };
			const RE::NiPoint3 nodeHk = a_node->world.translate / kU;
			if (!(std::isfinite(x.x) && std::isfinite(x.y) && std::isfinite(x.z)) || x.Length() > 1.0e5f) {
				x = nodeHk;
			}
			const float m = std::max(0.05f, rb->motion.GetMass());
			nodeSum += nodeHk * m;
			std::string nm = a_node->name.c_str();
			if (const auto lb = nm.find('['), rbk = nm.find(']'); lb != std::string::npos && rbk != std::string::npos && rbk > lb + 1) {
				nm = nm.substr(lb + 1, rbk - lb - 1);
			}
			parts.push_back({ rb, bb, m, x, nm });
		};
		if (a_backup && !a_backup->Empty()) {
			if (!a_root || a_root != a_backup->root.get()) {
				out.text = "no ragdoll";
				return out;
			}
			for (auto& e : a_backup->entries) {
				if (!e.hidden && e.node && e.body && StillOwns(e)) {
					take(e.node.get());
				}
			}
		} else {
			std::vector<std::pair<RE::NiAVObject*, int>> list;
			CollectBodies(a_root, 0, list);
			for (auto& [node, depth] : list) {
				take(node);
			}
		}
		if (parts.size() < 2) {
			out.text = std::format("no dynamic bodies ({} dynamic, {} keyframed / fixed)", parts.size(), skipped);
			return out;
		}
		float M = 0.0f;
		RE::NiPoint3 C{};
		for (auto& p : parts) {
			M += p.m;
			C += p.x * p.m;
		}
		C = C * (1.0f / M);
		// inertia about C: bodies as point masses + 0.4 m r^2 with r = 0.1 m each (a limb segment is not a point - keeps the
		// tensor invertible when the bodies lie on one line)
		double I[3][3]{};
		for (auto& p : parts) {
			const RE::NiPoint3 d = p.x - C;
			const double d2 = static_cast<double>(d.x) * d.x + static_cast<double>(d.y) * d.y + static_cast<double>(d.z) * d.z;
			const double dd[3]{ d.x, d.y, d.z };
			for (int a = 0; a < 3; ++a) {
				for (int b = 0; b < 3; ++b) {
					I[a][b] += p.m * ((a == b ? d2 : 0.0) - dd[a] * dd[b]);
				}
				I[a][a] += 0.4 * p.m * 0.1 * 0.1;
			}
		}
		RE::NiPoint3 r = a_point / kU - C;
		std::string leverSay;
		if (a_lever == 1) {
			r.x = 0.0f;
			r.y = 0.0f;
			leverSay = "above / below (height only) ";
		} else if (a_lever == 2 && a_axis && a_axis->Length() > 0.5f) {
			const RE::NiPoint3 a = *a_axis / a_axis->Length();
			const float s = r.Dot(a);
			float sMin = 0.0f, sMax = 0.0f;
			for (auto& p : parts) {
				const float t = (p.x - C).Dot(a);
				sMin = std::min(sMin, t);
				sMax = std::max(sMax, t);
			}
			constexpr float kEnd = 0.12f;  // a body reaches about this far past its own centre
			const float sIn = std::clamp(s, sMin - kEnd, sMax + kEnd);
			const float off = std::sqrt(std::max(0.0f, r.SqrLength() - s * s));
			leverSay = std::format("along its long axis ({:+.2f},{:+.2f},{:+.2f}); {:.0f} u beside the axis left out{} - ", a.x, a.y, a.z, off * kU,
				std::abs(s - sIn) > 0.01f ? std::format(", {:.0f} u past its end cut off", std::abs(s - sIn) * kU) : std::string());
			r = a * sIn;
		}
		out.leverAsked = r.Length() * kU;
		const float maxLever = std::max(0.0f, a_maxLever) / kU;
		if (r.Length() > maxLever && r.Length() > 1e-5f) {
			r = r * (maxLever / r.Length());
		}
		const RE::NiPoint3 L = r.Cross(a_impulseHk);
		const RE::NiPoint3 dv = a_impulseHk * (1.0f / M);
		// dw = I^-1 L (cofactors)
		const double det = I[0][0] * (I[1][1] * I[2][2] - I[1][2] * I[2][1]) - I[0][1] * (I[1][0] * I[2][2] - I[1][2] * I[2][0]) +
		                   I[0][2] * (I[1][0] * I[2][1] - I[1][1] * I[2][0]);
		RE::NiPoint3 dw{};
		if (std::abs(det) > 1e-12) {
			const double inv[3][3]{
				{ (I[1][1] * I[2][2] - I[1][2] * I[2][1]) / det, (I[0][2] * I[2][1] - I[0][1] * I[2][2]) / det, (I[0][1] * I[1][2] - I[0][2] * I[1][1]) / det },
				{ (I[1][2] * I[2][0] - I[1][0] * I[2][2]) / det, (I[0][0] * I[2][2] - I[0][2] * I[2][0]) / det, (I[0][2] * I[1][0] - I[0][0] * I[1][2]) / det },
				{ (I[1][0] * I[2][1] - I[1][1] * I[2][0]) / det, (I[0][1] * I[2][0] - I[0][0] * I[2][1]) / det, (I[0][0] * I[1][1] - I[0][1] * I[1][0]) / det },
			};
			dw = RE::NiPoint3{ static_cast<float>(inv[0][0] * L.x + inv[0][1] * L.y + inv[0][2] * L.z), static_cast<float>(inv[1][0] * L.x + inv[1][1] * L.y + inv[1][2] * L.z),
				static_cast<float>(inv[2][0] * L.x + inv[2][1] * L.y + inv[2][2] * L.z) };
		}
		const float spinAsked = dw.Length();
		if (!std::isfinite(spinAsked)) {
			dw = RE::NiPoint3{};
		} else if (spinAsked > a_maxSpin && spinAsked > 1e-5f) {
			dw = dw * (a_maxSpin / spinAsked);
		}
		const float maxSpeed = std::max(0.0f, a_maxSpeed) / kU;
		float fastest = 0.0f;
		for (auto& p : parts) {
			RE::NiPoint3 inc = dv + dw.Cross(p.x - C);
			const float sp = inc.Length();
			if (sp > maxSpeed && sp > 1e-5f) {
				inc = inc * (maxSpeed / sp);
			}
			fastest = std::max(fastest, std::min(sp, maxSpeed));
			const auto* f = reinterpret_cast<const float*>(&p.rb->motion.linearVelocity);
			const auto* g = reinterpret_cast<const float*>(&p.rb->motion.angularVelocity);
			const RE::hkVector4 v(f[0] + inc.x, f[1] + inc.y, f[2] + inc.z, 0.0f);
			const RE::hkVector4 w(g[0] + dw.x, g[1] + dw.y, g[2] + dw.z, 0.0f);
			p.bb->SetLinearVelocity(v);
			p.bb->SetAngularVelocity(w);
		}
		out.ok = true;
		out.bodies = static_cast<int>(parts.size());
		out.mass = M;
		out.centre = C * kU;
		out.dv = dv * kU;
		out.dw = dw;
		out.lever = r.Length() * kU;
		out.fastest = fastest * kU;
		const RE::NiPoint3 nodeC = nodeSum * (kU / M);
		const std::string nodesSay = (nodeC - out.centre).Length() > 30.0f ? std::format(" (its nodes still say z {:.0f})", nodeC.z) : std::string();
		out.text = std::format("{} bodies {:.1f} kg, centre z {:.0f}{}, blow {:.0f} u {}from it{} -> centre {:+.0f},{:+.0f},{:+.0f} u/s, turn {:.2f} rad/s{} about ({:+.2f},{:+.2f},{:+.2f}), fastest body {:.0f} u/s{}",
			out.bodies, M, out.centre.z, nodesSay, out.leverAsked, leverSay, out.lever + 0.5f < out.leverAsked ? std::format(" (counted as {:.0f})", out.lever) : std::string(), out.dv.x, out.dv.y, out.dv.z,
			dw.Length(), spinAsked > a_maxSpin ? std::format(" (limited from {:.2f})", spinAsked) : std::string(), dw.Length() > 1e-4f ? dw.x / dw.Length() : 0.0f,
			dw.Length() > 1e-4f ? dw.y / dw.Length() : 0.0f, dw.Length() > 1e-4f ? dw.z / dw.Length() : 0.0f, out.fastest, skipped ? std::format(", {} keyframed left out", skipped) : std::string());
		for (auto& p : parts) {
			out.masses += std::format("{}{} {:.1f}", out.masses.empty() ? "" : ", ", p.name, p.m);
		}
		return out;
	}

	RE::NiAVObject* NearestBodyNode(RE::NiAVObject* a_root, const RE::NiPoint3& a_world, float* a_dist)
	{
		constexpr float kU = 69.99125f;
		std::vector<std::pair<RE::NiAVObject*, int>> list;
		CollectBodies(a_root, 0, list);
		RE::NiAVObject* best = nullptr;
		float bestD = 1.0e9f;
		for (auto& [node, depth] : list) {
			auto* rb = static_cast<RE::hkpRigidBody*>(GetWorldObject(node));
			if (!rb) {
				continue;
			}
			const auto* ms = reinterpret_cast<const float*>(&rb->motion.motionState);
			RE::NiPoint3 x{ ms[20] * kU, ms[21] * kU, ms[22] * kU };
			if (!(std::isfinite(x.x) && std::isfinite(x.y) && std::isfinite(x.z)) || (x - node->world.translate).Length() > 60.0f) {
				x = node->world.translate;   // a body that is not where its bone is (not simulated yet): the bone
			}
			const float d = (x - a_world).Length();
			if (d < bestD) {
				bestD = d;
				best = node;
			}
		}
		if (a_dist) {
			*a_dist = best ? bestD : 0.0f;
		}
		return best;
	}

	// ======================================================================================== Created actors [v49h36]
	// Crashes 12/04 01:09, 12/06 11:53, 12/07 09:33, 12/09 17:43, 12/10 04:29 (same stack every time): hdtSMP64 3.4.0 ActorManager::
	// setSkeletonsActive (ActorManager.cpp:377, the purge `std::erase_if(... skeleton->_refCount == 1)`) destroys a Skeleton entry;
	// its NiPointer<TESObjectREFR> skeletonOwner is the LAST reference of a created actor (FF00xxxx, kDeleted, ParentCell None,
	// FormID cleared to 0 by the load) - so the actor's destructor runs right there (SkyrimSE 39212 -> 36196 -> 36197 -> 19100 ->
	// 19154 jmp [rax+0xE8]) after the load had torn the old world down, and reads freed memory (rax = 0xFFFFFFFFFFFFFFFF / heap).
	// Three of those crashes have "BodySplit_Test.ess" / "game load" on the stack: a save was being loaded or had just been loaded.
	// The actors were this mod's: split copies and the tester's spawns (10-fighter test, armour test).
	// hdtSMP can drop a skeleton only when nothing else holds its root; whenever another holder lets go only after the load, the
	// destructor runs in a world that is gone. Releasing more of this mod's holds at kPreLoadGame ([v46b], [v49h14]) did not end it
	// (12/07 - 12/10 after it). The fix does not depend on who holds the root last:
	//  - every actor this mod creates is held by this mod (one reference);
	//  - in the session that made it, the hold is let go only once the actor is deleted and ours is its only reference left - the
	//    destructor then runs here, on the main thread, in the world it belongs to (the normal way any actor goes);
	//  - at kPreLoadGame the ones still alive are pinned for good: no reference drop after the load can reach 0, so their
	//    destructor never runs in the next world. Cost: one dead actor object (no 3D, no cell) per pinned actor per load.
	namespace
	{
		struct CreatedEntry
		{
			RE::NiPointer<RE::TESObjectREFR> ref;
			RE::FormID id{ 0 };
			std::string what;
			std::uint32_t gen{ 0 };   // g_loadGeneration when it was made: an older one belongs to a world that is gone - pinned
		};
		std::mutex g_createdLock;
		std::vector<CreatedEntry> g_created;
		std::vector<RE::NiPointer<RE::TESObjectREFR>>* g_pinned = new std::vector<RE::NiPointer<RE::TESObjectREFR>>();   // never freed on purpose
		std::size_t g_pinnedTotal = 0, g_letGoTotal = 0;
		std::chrono::steady_clock::time_point g_lastSweep{};
	}

	void KeepCreated(RE::TESObjectREFR* a_ref, const char* a_what)
	{
		if (!a_ref || !a_ref->As<RE::Actor>() || a_ref->IsPlayerRef()) {
			return;
		}
		std::lock_guard lk(g_createdLock);
		for (const auto& e : g_created) {
			if (e.ref.get() == a_ref) {
				return;
			}
		}
		g_created.push_back({ RE::NiPointer<RE::TESObjectREFR>(a_ref), a_ref->GetFormID(), a_what ? a_what : "", g_loadGeneration.load() });
		logger::info("[Life] created actor {:08X} ({}) held by this mod until it is deleted and nothing else holds it | {} held", a_ref->GetFormID(),
			a_what ? a_what : "", g_created.size());
	}

	void SweepCreated()
	{
		const auto now = std::chrono::steady_clock::now();
		if (now - g_lastSweep < std::chrono::seconds(2)) {
			return;
		}
		g_lastSweep = now;
		std::vector<RE::NiPointer<RE::TESObjectREFR>> drop;   // released after the lock (the destructor may run)
		{
			std::lock_guard lk(g_createdLock);
			const auto gen = g_loadGeneration.load();
			for (auto it = g_created.begin(); it != g_created.end();) {
				if (it->gen != gen) {   // made before a load / new game that PinCreatedForLoad did not see: never let go
					logger::info("[Life] created actor {:08X} ({}) belongs to a world before the last load - pinned for good", it->id, it->what);
					g_pinned->push_back(std::move(it->ref));
					it = g_created.erase(it);
					++g_pinnedTotal;
					continue;
				}
				auto* r = it->ref.get();
				const bool deleted = r && (r->IsDeleted() || r->GetFormID() == 0);
				if (r && deleted && r->QRefCount() == 1 && !r->Get3D()) {
					logger::info("[Life] created actor {:08X} ({}) deleted, nothing else holds it - let go now (in its own world)", it->id, it->what);
					drop.push_back(std::move(it->ref));
					it = g_created.erase(it);
					++g_letGoTotal;
				} else {
					++it;
				}
			}
		}
		drop.clear();
	}

	void PinCreatedForLoad()
	{
		std::lock_guard lk(g_createdLock);
		std::string rep;
		for (auto& e : g_created) {
			auto* r = e.ref.get();
			if (!r) continue;
			auto* r3 = r->Get3D();
			rep += std::format(" {:08X}({}) ref {}{}{} 3D {};", e.id, e.what, r->QRefCount(), r->IsDeleted() ? " deleted" : "", r->IsDisabled() ? " disabled" : "",
				r3 ? std::to_string(r3->_refCount) : std::string("none"));
			g_pinned->push_back(std::move(e.ref));
		}
		g_pinnedTotal += g_created.size();
		logger::info("[Life] save load: {} created actor(s) pinned for good (their destructor must not run after the load tears the world down; "
			"{} pinned in all, {} let go in their own world):{}",
			g_created.size(), g_pinnedTotal, g_letGoTotal, rep.empty() ? std::string(" none") : rep);
		g_created.clear();
	}

	// [v49h47] diagnostic (user 12/14 09:48 - same-session load of fresh splits, 13:16: five halves near the player thrown up to 4939 u
	// before the first tick, the same save loaded from the main menu at 13:21 moved 51-329 u): are the actors pinned at the last load
	// (their old 3D kept alive) still in a havok world with their old ragdoll bodies - ghost bodies the new ragdolls are built inside?
	// [v49h47] one body's layer, nothing else (the game's setter alone changes every body under the node - see ApplyFilter)
	bool SetBodyLayer(RE::NiAVObject* a_node, std::uint32_t a_layer)
	{
		auto* wo = GetWorldObject(a_node);
		if (!wo) return false;
		int direct = 0;
		return ApplyFilter(a_node, wo, a_layer & kLayerMask, 0, direct);
	}

	// [v49h47] same-session load: the hidden remnant of each half is parked (non-colliding, no gravity, damped, still) at kPreLoadGame
	// and unparked right before its restore severs it again (or after the load when the save has no split for it). See Splitter.cpp
	// OnPreLoadGame for the evidence.
	namespace
	{
		struct Parked
		{
			RE::FormID actor{ 0 };
			std::string node;
			std::uint32_t filter{ 0 };
			float gravity{ 1.0f }, lin{ 0.0f }, ang{ 0.05f };
			float invMass[4]{};
			bool light{ false };   // a hidden body: its inverse mass / inertia were raised
		};
		std::vector<Parked> g_parked;
		constexpr float kParkDamping = 20.0f;   // signature of a parked body (no game / mod value uses it)
		constexpr float kParkLight = 50.0f;     // hidden bodies 50x lighter over the load
		constexpr std::uint32_t kNoCollisionBit = 1u << 14;   // RE::CFilter::Flag::kNoCollision
	}

	// [v49h47c] every ragdoll body of the actor: still, no gravity, damped; the hidden ones also light; a_group (the other half's) on all
	// of them. Evidence (12/14 14:08 / 14:17 / 14:26 same-session loads): the load resets every body's LAYER (L32x22 at the first tick
	// although parked on L15) but keeps gravity / damping and the GROUP (copy g0329 = its victim's at the first tick) - a non-colliding
	// layer cannot be carried over the load, so the halves are kept apart by the group and calmed by damping instead.
	int ParkForLoad(RE::Actor* a_actor, const std::vector<std::string>& a_nodes, std::uint32_t a_group)
	{
		auto* r3 = a_actor ? Body3D(a_actor) : nullptr;
		if (!r3) return 0;
		std::vector<std::pair<RE::NiAVObject*, int>> all;
		CollectBodies(r3, 0, all);
		int n = 0;
		for (auto& [node, d] : all) {
			auto* wo = GetWorldObject(node);
			if (!wo) continue;
			auto* rb = static_cast<RE::hkpRigidBody*>(wo);
			const std::string nm = node->name.c_str();
			const bool hidden = std::find(a_nodes.begin(), a_nodes.end(), nm) != a_nodes.end();
			bool known = false;
			for (auto& p : g_parked) {
				if (p.actor == a_actor->GetFormID() && p.node == nm) { known = true; break; }
			}
			if (known) continue;
			Parked p{ a_actor->GetFormID(), nm, Filter(wo), rb->motion.gravityFactor, rb->motion.motionState.linearDamping,
				rb->motion.motionState.angularDamping, {}, hidden };
			std::memcpy(p.invMass, &rb->motion.inertiaAndMassInv, sizeof(p.invMass));
			g_parked.push_back(p);
			rb->motion.gravityFactor = 0.0f;
			rb->motion.motionState.linearDamping = kParkDamping;
			rb->motion.motionState.angularDamping = kParkDamping;
			rb->motion.linearVelocity = RE::hkVector4(0.0f);
			rb->motion.angularVelocity = RE::hkVector4(0.0f);
			if (hidden) {
				float m[4];
				std::memcpy(m, p.invMass, sizeof(m));
				for (auto& v : m) v *= kParkLight;
				std::memcpy(&rb->motion.inertiaAndMassInv, m, sizeof(m));
			}
			// [v49h47] game 12/14 17:47 (same-session load 3): lower #41's copy came out of the loading screen 126 u UNDER the floor
			// (first tick: pelvis z -126, ref z -122; saved at z 0), the restore put it back by 138 u, its hidden remnant was 214 u off
			// and 1.5 s later the half flew at 5992 u/s (RUNAWAY) - the next load of the same state crashed (60650, its Spine1). A
			// remnant is non-colliding while the half lies, so parts of it can rest IN the floor; the load gives every body its biped
			// layer again (L32) and the floor then pushes those parts out - downward, with the half on their joints. Over the load the
			// hidden bodies carry the engine's no-collision flag (CFilter::kNoCollision, bit 14; a layer change keeps the other bits)
			if (hidden) {
				Filter(wo) |= kNoCollisionBit;
			}
			if (a_group && (Filter(wo) >> 16) != a_group) {
				node->SetCollisionLayerAndGroup(static_cast<RE::COL_LAYER>(Filter(wo) & kLayerMask), a_group);
				if ((Filter(wo) >> 16) != a_group) Filter(wo) = (Filter(wo) & 0xFFFF) | (a_group << 16);
			}
			++n;
		}
		return n;
	}

	int ApplySharedSkipped() { return g_applySharedSkipped; }

	std::string ZeroMassReport(RE::NiAVObject* a_root)
	{
		// [v49h47] diagnostic: ragdoll bodies with 1/mass 0 and their motion type
		std::vector<std::pair<RE::NiAVObject*, int>> all;
		CollectBodies(a_root, 0, all);
		std::string out;
		int n = 0;
		for (auto& [node, d] : all) {
			auto* rb = static_cast<RE::hkpRigidBody*>(GetWorldObject(node));
			if (!rb || !ZeroMass(reinterpret_cast<const float*>(&rb->motion.inertiaAndMassInv))) continue;
			++n;
			if (out.size() < 200) out += std::format(" '{}'m{}", node->name.c_str(), static_cast<int>(rb->motion.type.underlying()));
		}
		return n ? std::format("{}:{}", n, out) : std::string("0");
	}

	int RepairZeroMass(RE::NiAVObject* a_root, RE::NiAVObject* a_twin, std::string& a_names)
	{
		// [v49h47] a dynamic ragdoll body with 1/mass 0 (see ZeroMass) gets the mass of the same bone of the other half's actor (the copy
		// is built from the victim: same skeleton, same ragdoll)
		if (!a_root || !a_twin) return 0;
		std::vector<std::pair<RE::NiAVObject*, int>> all;
		CollectBodies(a_root, 0, all);
		int n = 0;
		for (auto& [node, d] : all) {
			auto* rb = static_cast<RE::hkpRigidBody*>(GetWorldObject(node));
			if (!rb) continue;
			const auto mt = rb->motion.type.get();
			if (mt == RE::hkpMotion::MotionType::kKeyframed || mt == RE::hkpMotion::MotionType::kFixed) continue;
			if (!ZeroMass(reinterpret_cast<const float*>(&rb->motion.inertiaAndMassInv))) continue;
			auto* twin = static_cast<RE::hkpRigidBody*>(GetWorldObject(a_twin->GetObjectByName(node->name)));
			if (!twin || twin == rb || ZeroMass(reinterpret_cast<const float*>(&twin->motion.inertiaAndMassInv))) {
				if (a_names.size() < 200) a_names += std::format(" '{}'(no twin mass)", node->name.c_str());
				continue;
			}
			std::memcpy(&rb->motion.inertiaAndMassInv, &twin->motion.inertiaAndMassInv, sizeof(float) * 4);
			if (a_names.size() < 200) a_names += std::format(" '{}'", node->name.c_str());
			++n;
		}
		return n;
	}

	std::string ParkReport(RE::Actor* a_actor)
	{
		// [v49h47] where the parked bodies of one actor are: the hidden remnant's lowest body against the visible half's lowest
		// (a remnant body below the visible half lies in the floor), and how many still carry the no-collision flag
		if (!a_actor) return {};
		auto* r3 = Body3D(a_actor);
		if (!r3) return "no 3D";
		float hLow = 1e9f, vLow = 1e9f;
		std::string hName, vName;
		int hid = 0, vis = 0, noCol = 0;
		std::vector<float> hz;
		for (auto& p : g_parked) {
			if (p.actor != a_actor->GetFormID()) continue;
			auto* node = r3->GetObjectByName(p.node);
			auto* wo = GetWorldObject(node);
			if (!wo) continue;
			const auto* rb = static_cast<RE::hkpRigidBody*>(wo);
			const auto* t = reinterpret_cast<const float*>(&rb->motion.motionState.transform);
			const float z = t[14] * 69.99125f;
			if (p.light) {
				++hid;
				hz.push_back(z);
				if (Filter(wo) & kNoCollisionBit) ++noCol;
				if (z < hLow) { hLow = z; hName = p.node; }
			} else {
				++vis;
				if (z < vLow) { vLow = z; vName = p.node; }
			}
		}
		int below = 0;
		for (float z : hz) {
			if (vis && z < vLow - 5.0f) ++below;
		}
		return std::format("visible {} lowest z {:.0f} '{}' | hidden {} lowest z {:.0f} '{}', {} more than 5 u below the visible half, {} no-collision",
			vis, vis ? vLow : 0.0f, vName, hid, hid ? hLow : 0.0f, hName, below, noCol);
	}

	int UnparkAfterLoad(RE::Actor* a_actor)
	{
		if (!a_actor) return 0;
		auto* r3 = Body3D(a_actor);
		// [v49h48e] test 12/15 15:45:09 / 15:58:48 (an older save loaded after a newer one, same session): the parked entries of an actor
		// whose 3D was not there (the save in between did not have it) were dropped here unapplied. Its 3D is pinned (Life) and came back
		// with the next load as the same object - still parked: all 10 visible bodies of upper #30 with gravity 0 (the engine had reset the
		// park damping), no entry left to give it back; the half sank through the floor before the cut (-400 u in 1 s) and fell for 30 s
		// after it. Without its 3D the entries stay until it is back.
		if (!r3) return 0;
		int n = 0;
		for (auto it = g_parked.begin(); it != g_parked.end();) {
			if (it->actor != a_actor->GetFormID()) { ++it; continue; }
			auto* node = r3 ? r3->GetObjectByName(it->node) : nullptr;
			if (auto* wo = GetWorldObject(node)) {
				auto* rb = static_cast<RE::hkpRigidBody*>(wo);
				// only what is still ours (a rebuilt 3D has fresh bodies: left alone)
				bool any = false;
				if ((Filter(wo) >> 16) != (it->filter >> 16)) {
					node->SetCollisionLayerAndGroup(static_cast<RE::COL_LAYER>(Filter(wo) & kLayerMask), it->filter >> 16);
					if ((Filter(wo) >> 16) != (it->filter >> 16)) Filter(wo) = (Filter(wo) & 0xFFFF) | (it->filter & 0xFFFF0000u);
					any = true;
				}
				if (it->light && (Filter(wo) & kNoCollisionBit) && !(it->filter & kNoCollisionBit)) {
					Filter(wo) &= ~kNoCollisionBit;   // the sever right after sets the remnant's layer with the game's setter
					any = true;
				}
				// [v49h48e] or the park's gravity 0 kept while the engine reset the damping (pinned 3D back from an earlier load): the body
				// had gravity before the park
				if (rb->motion.gravityFactor == 0.0f && (rb->motion.motionState.linearDamping == kParkDamping || it->gravity != 0.0f)) {
					rb->motion.gravityFactor = it->gravity;
					rb->motion.motionState.linearDamping = it->lin;
					rb->motion.motionState.angularDamping = it->ang;
					if (it->light && !ZeroMass(it->invMass)) {
						std::memcpy(&rb->motion.inertiaAndMassInv, it->invMass, sizeof(it->invMass));
					}
					any = true;
				}
				n += any ? 1 : 0;
			}
			it = g_parked.erase(it);
		}
		return n;
	}

	std::vector<RE::FormID> ParkedActors()
	{
		std::vector<RE::FormID> r;
		for (auto& p : g_parked) {
			if (std::find(r.begin(), r.end(), p.actor) == r.end()) r.push_back(p.actor);
		}
		return r;
	}

	// [v49h47] user 12/14 09:48 test: crashes 14:45 / 14:57 (60650+0x4, the victim's Spine1-Spine0 joint added in FinishLoadGame with
	// Spine0 in no simulation island) came on the second same-session load of victims whose 'NPC Pelvis' had come back from the first
	// load keyframed and OUT of the world (first-tick logs 14:56: #19 / #20 / #22 "m4x1 (1 not in a world: 'NPC Pelvis')", all 22 in
	// the world at the pre-load before) - and stayed so, saved and loaded again (main-menu load 15:03: the same three). A body of the
	// ragdoll out of the world while its joints and the rest are in it: put back into the cell's world.
	std::string ReaddStrayBodies(RE::NiAVObject* a_root, RE::bhkWorld* a_world)
	{
		if (!a_root || !a_world) return {};
		std::vector<std::pair<RE::NiAVObject*, int>> bodies;
		CollectBodies(a_root, 0, bodies);
		int inWorld = 0;
		std::vector<RE::NiAVObject*> stray;
		for (auto& [n, d] : bodies) {
			auto* wo = GetWorldObject(n);
			if (!wo) continue;
			if (wo->world) ++inWorld; else stray.push_back(n);
		}
		if (stray.empty() || inWorld == 0) return {};   // all in, or the whole ragdoll out (not ours to add)
		std::string r;
		RE::BSWriteLockGuard lock(a_world->worldLock);
		for (auto* n : stray) {
			auto* bb = BhkBody(n);
			if (!bb) continue;
			bb->MoveToWorld(a_world);
			auto* wo = GetWorldObject(n);
			auto* hk = static_cast<RE::hkpRigidBody*>(wo);
			if (hk) {   // it came back keyframed with 1000-4400 u/s (first-tick logs): still
				hk->motion.linearVelocity = RE::hkVector4(0.0f);
				hk->motion.angularVelocity = RE::hkVector4(0.0f);
			}
			r += std::format(" '{}' m{} -> {}", n->name.c_str(), hk ? static_cast<int>(hk->motion.type.get()) : -1, wo && wo->world ? "in the world" : "STILL OUT");
		}
		return r;
	}

	// [v49h47] diagnostic: collision layers / motion types of every ragdoll body of a 3D ("L32x12 L50x10 m2x12 m4x10")
	std::string LayerHistogram(RE::NiAVObject* a_root)
	{
		if (!a_root) return "no 3D";
		std::vector<std::pair<RE::NiAVObject*, int>> bodies;
		CollectBodies(a_root, 0, bodies);
		std::map<int, int> layers, motions, groups;
		int out = 0;
		int noGrav = 0, parkDamp = 0;
		float vmax = 0.0f;
		std::string vname, outNames;
		for (auto& [n, d] : bodies) {
			auto* wo = GetWorldObject(n);
			if (!wo) continue;
			++layers[static_cast<int>(Filter(wo) & 0x7F)];
			++groups[static_cast<int>(Filter(wo) >> 16)];
			if (!wo->world) {
				++out;
				if (outNames.size() < 200) {
					outNames += std::format(" '{}'", n->name.c_str());
					// [v49h47] the joints listed on it: is the other body in a world? (crash 60650: a joint added at the load with one
					// entity out of the world)
					ForEachConstraint(BhkBody(n), [&](RE::bhkSerializable*, RE::hkpConstraintInstance* a_inst) {
						for (auto* ent : { a_inst->entities[0], a_inst->entities[1] }) {
							auto* ewo = reinterpret_cast<RE::hkpWorldObject*>(ent);
							auto* owner = ewo ? ewo->GetUserData() : nullptr;
							(void)owner;
							outNames += std::format("[joint {} {}]", ewo && ewo->world ? "in" : "OUT", a_inst->owner ? "owned" : "free");
						}
					});
				}
			}
			auto* bb = BhkBody(n);
			if (auto* hk = bb ? static_cast<RE::hkpRigidBody*>(bb->referencedObject.get()) : nullptr) {
				++motions[static_cast<int>(hk->motion.type.get())];
				if (hk->motion.gravityFactor == 0.0f) ++noGrav;
				if (hk->motion.motionState.linearDamping == 20.0f) ++parkDamp;
				const auto* v = reinterpret_cast<const float*>(&hk->motion.linearVelocity);
				const float sp = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]) * 69.99125f;
				if (sp > vmax) {
					vmax = sp;
					vname = std::format("'{}' m{} z{:.0f}", n->name.c_str(), static_cast<int>(hk->motion.type.get()), n->world.translate.z);
				}
			}
		}
		std::string r;
		for (auto& [k, v] : layers) r += std::format("L{}x{} ", k, v);
		for (auto& [k, v] : motions) r += std::format("m{}x{} ", k, v);
		r += std::format("gravity0 {} parkDamping {} fastest {:.0f} u/s {} ", noGrav, parkDamp, vmax, vmax > 0.0f ? vname : std::string());
		for (auto& [k, v] : groups) r += std::format("g{:04X}x{} ", k, v);
		if (out) r += std::format("({} not in a world:{})", out, outNames);
		return r;
	}

	// [v49h48i] diagnostic. Test 12/16 13:27 / 13:28 (the 2nd / 3rd Esc-menu load of one save): FF002735, a 10-fighter spawn the tester
	// deleted 3 s after making it (13:24:08, "5 candidates rejected") and pinned at the next load "ref 3 deleted disabled 3D none", stood
	// in the arena alive and hostile (Census: CREATED '산적' alive HOSTILE) - not at the 1st load of that save. Every pinned actor that is
	// no longer deleted+disabled, or not dead, or is the live form of its id again, with its state.
	std::string PinnedRevivedReport()
	{
		std::lock_guard lk(g_createdLock);
		std::string rep;
		int n = 0, seen = 0;
		std::unordered_set<const void*> dup;
		for (auto& p : *g_pinned) {
			auto* r = p.get();
			if (!r || !dup.insert(r).second) continue;
			++seen;
			auto* a = r->As<RE::Actor>();
			const bool del = r->IsDeleted(), dis = r->IsDisabled(), dead = a ? a->IsDead() : true;
			const bool live = RE::TESForm::LookupByID(r->GetFormID()) == r;
			if (del && dis && dead && !live) continue;
			++n;
			if (rep.size() < 1500) {
				const auto& pos = r->GetPosition();
				rep += std::format(" {:08X} '{}'{}{}{}{} 3D {} cell {} pos ({:.0f},{:.0f},{:.0f}) refs {};", r->GetFormID(), r->GetDisplayFullName(), del ? " deleted" : " NOT-DELETED",
					dis ? " disabled" : " ENABLED", dead ? " dead" : " ALIVE", live ? " live-form" : "", r->Get3D() ? "yes" : "none",
					r->GetParentCell() ? std::format("{:08X}", r->GetParentCell()->GetFormID()) : std::string("none"), pos.x, pos.y, pos.z, r->QRefCount());
			}
		}
		return std::format("{} distinct pinned actor(s), {} not (deleted, disabled, dead and gone from the form map){}", seen, n, rep.empty() ? std::string() : ":" + rep);
	}

	std::string PinnedGhostReport(RE::bhkWorld* a_world)
	{
		std::lock_guard lk(g_createdLock);
		auto* hw = a_world ? static_cast<RE::hkpWorld*>(a_world->referencedObject.get()) : nullptr;
		int with3D = 0, ghosts = 0, inThis = 0, same = 0;
		std::string rep;
		for (auto& p : *g_pinned) {
			auto* r = p.get();
			if (!r) continue;
			if (RE::TESForm::LookupByID(r->GetFormID()) == r) ++same;
			auto* r3 = r->Get3D();
			if (!r3) continue;
			++with3D;
			std::vector<std::pair<RE::NiAVObject*, int>> bodies;
			CollectBodies(r3, 0, bodies);
			int inWorld = 0, inCur = 0;
			RE::NiPoint3 pel{};
			for (auto& [n, d] : bodies) {
				auto* wo = GetWorldObject(n);
				if (wo && wo->world) {
					++inWorld;
					if (hw && wo->world == hw) ++inCur;
				}
				if (std::strstr(n->name.c_str(), "Pelvis")) pel = n->world.translate;
			}
			ghosts += inWorld;
			inThis += inCur;
			if (rep.size() < 1500)
				rep += std::format(" {:08X}{}{}: 3D rc {} bodies {} in a world {} (this cell's {}) pelvis ({:.0f},{:.0f},{:.0f});", r->GetFormID(),
					r->IsDeleted() ? " deleted" : "", RE::TESForm::LookupByID(r->GetFormID()) == r ? " SAME-OBJECT-AS-LIVE" : "", static_cast<std::uint32_t>(r3->_refCount),
					bodies.size(), inWorld, inCur, pel.x, pel.y, pel.z);
		}
		return std::format("{} pinned, {} still the live form, {} with 3D, {} old body(ies) in a havok world ({} in this cell's world){}",
			g_pinned->size(), same, with3D, ghosts, inThis, rep);
	}

	std::string CreatedStatus()
	{
		std::lock_guard lk(g_createdLock);
		return std::format("created actors held {}, let go {}, pinned at loads {}", g_created.size(), g_letGoTotal, g_pinnedTotal);
	}
}
