#include "OrganSystem.h"

#include "IniFile.h"
#include "Settings.h"
#include "Splitter.h"

namespace BSF
{
	namespace
	{
		// hkVector4 / hkTransform members are accessed as raw floats so this file does not depend on
		// CommonLib's math helpers. [BUILD-CHECK B-1] field names: motion.linearVelocity, motion.angularVelocity,
		// motion.motionState.transform.translation, collidable.broadPhaseHandle.collisionFilterInfo
		float* Vec(RE::hkVector4& a_v) { return reinterpret_cast<float*>(&a_v); }

		RE::TESBoundObject* ResolveForm(const std::string& a_text)
		{
			// "Plugin.esp|0x805"
			const auto bar = a_text.find('|');
			if (bar == std::string::npos) {
				return nullptr;
			}
			const auto plugin = Trim(a_text.substr(0, bar));
			RE::FormID local = 0;
			try { local = static_cast<RE::FormID>(std::stoul(Trim(a_text.substr(bar + 1)), nullptr, 0)); } catch (...) { return nullptr; }
			return RE::TESDataHandler::GetSingleton()->LookupForm<RE::TESBoundObject>(local, plugin);
		}

		RE::NiPoint3 ParseVec(const std::string& a_text)
		{
			auto parts = SplitList(a_text, false);
			RE::NiPoint3 p{};
			try {
				if (parts.size() > 0) { p.x = std::stof(parts[0]); }
				if (parts.size() > 1) { p.y = std::stof(parts[1]); }
				if (parts.size() > 2) { p.z = std::stof(parts[2]); }
			} catch (...) {}
			return p;
		}

		RE::NiAVObject* FindNode(RE::Actor* a_actor, const std::string& a_name)
		{
			auto* root = a_actor ? a_actor->Get3D() : nullptr;
			return root ? root->GetObjectByName(a_name) : nullptr;
		}

		void ForEachBody(RE::NiAVObject* a_root, const std::function<void(RE::NiAVObject*, RE::hkpRigidBody*)>& a_fn)
		{
			std::function<void(RE::NiAVObject*)> visit = [&](RE::NiAVObject* a_obj) {
				if (!a_obj) {
					return;
				}
				if (auto* col = a_obj->GetCollisionObject()) {
					if (auto* bco = col->AsBhkNiCollisionObject(); bco && bco->body) {
						if (auto* rb = static_cast<RE::hkpRigidBody*>(bco->body->referencedObject.get())) {
							a_fn(a_obj, rb);
						}
					}
				}
				if (auto* node = a_obj->AsNode()) {
					for (auto& child : node->GetChildren()) {
						visit(child.get());
					}
				}
			};
			visit(a_root);
		}
	}

	void OrganSystem::LoadDefinitions()
	{
		_defs.clear();
		const Ini ini("Data/SKSE/Plugins/BodySplitFramework_Organs.ini");
		if (!ini.Loaded()) {
			logger::info("organ definitions not found - organ spill disabled");
			return;
		}
		for (const auto& section : ini.Sections()) {
			if (section.rfind("organ:", 0) != 0) {
				continue;
			}
			OrganDef d;
			d.id = section.substr(6);
			std::string form, offset;
			ini.Get(section + ".Form", form);
			ini.Get(section + ".Half", d.half);
			ini.Get(section + ".Anchor", d.anchorNode);
			ini.Get(section + ".Anchor2", d.anchorNode2);
			ini.Get(section + ".Offset", offset);
			ini.Get(section + ".Chance", d.chance);
			ini.Get(section + ".ReleaseAfter", d.releaseAfter);
			ini.Get(section + ".BreakDistance", d.breakDistance);
			ini.GetList(section + ".Requires", d.requiredIds, true);
			ini.Get(section + ".MesenteryLength", d.mesenteryLength);
			ini.Get(section + ".ExpelSpeed", d.expelSpeed);
			ini.Get(section + ".ExpelTime", d.expelTime);
			ini.Get(section + ".ExpelAxis", d.expelAxis);
			d.half = ToLower(d.half);
			d.offset = ParseVec(offset);
			d.form = ResolveForm(form);
			if (!d.form) {
				logger::warn("organ '{}': form '{}' not found - skipped", d.id, form);
				continue;
			}
			// the organ nif must exist, otherwise PlaceAtMe would spawn an invisible marker
			if (auto* model = d.form->As<RE::TESModel>(); model) {
				std::error_code ec;
				if (!std::filesystem::exists(std::filesystem::path("Data/meshes") / model->GetModel(), ec)) {
					logger::warn("organ '{}': mesh '{}' missing - skipped (run the installer / build the organ rigs)", d.id, model->GetModel());
					continue;
				}
			}
			_defs.push_back(std::move(d));
		}
		logger::info("organ definitions loaded: {}", _defs.size());
	}

	void OrganSystem::OnSplit(RE::Actor* a_upper, RE::Actor* a_lower, std::uint32_t a_jobId)
	{
		auto& cfg = Settings::Get();
		if (!cfg.organsEnabled || _defs.empty() || !a_upper || !a_lower) {
			return;
		}
		std::uniform_real_distribution<float> roll(0.0f, 100.0f);
		std::unordered_set<std::string> spawned;
		int count = 0;
		for (const auto& d : _defs) {  // file order = dependency order
			const bool reqOk = std::all_of(d.requiredIds.begin(), d.requiredIds.end(), [&](const std::string& r) { return spawned.contains(r); });
			if (!reqOk || roll(_rng) >= d.chance) {
				continue;
			}
			RE::Actor* owner = d.half == "lower" ? a_lower : a_upper;
			auto* anchor = FindNode(owner, d.anchorNode);
			if (!anchor) {
				logger::warn("[Split #{}] organ '{}': anchor node '{}' not found", a_jobId, d.id, d.anchorNode);
				continue;
			}
			auto ref = owner->PlaceObjectAtMe(d.form, false);
			if (!ref) {
				continue;
			}
			// start inside the cavity: anchor position + offset rotated by the anchor
			const auto pos = anchor->world.translate + anchor->world.rotate * d.offset;
			ref->SetPosition(pos);
			Splitter::Get().TrackRef(ref.get());  // removed automatically if the game is saved and reloaded

			Spill s;
			s.id = ToLower(d.id);
			s.ref = ref->GetHandle();
			s.actorA = (d.half == "bridge" ? a_upper : owner)->GetHandle();
			s.nodeA = d.anchorNode;
			if (d.half == "bridge") {
				s.actorB = a_lower->GetHandle();
				s.nodeB = d.anchorNode2;
			}
			s.releaseAfter = d.releaseAfter;
			s.breakDistance = d.breakDistance;
			s.mesenteryLength = d.mesenteryLength;
			s.expelSpeed = d.expelSpeed;
			s.expelTime = d.expelTime;
			s.expelAxis = d.expelAxis >= 0.0f ? 1.0f : -1.0f;
			s.guardTicks = cfg.organGuardTicks;
			s.lifetime = cfg.cleanupSeconds;
			_spills.push_back(std::move(s));
			spawned.insert(ToLower(d.id));
			++count;
		}
		logger::info("[Split #{}] organs spawned: {}", a_jobId, count);
	}

	bool OrganSystem::Prepare(Spill& a_spill)
	{
		auto& cfg = Settings::Get();
		auto ref = a_spill.ref.get();
		auto* root = ref ? ref->Get3D() : nullptr;
		if (!root) {
			return false;  // 3D not loaded yet - try next tick
		}
		const std::uint32_t group = _nextGroup++;
		if (_nextGroup == 0) {
			_nextGroup = 1;
		}
		bool anyAnchor = false;
		auto actorA = a_spill.actorA.get();
		auto actorB = a_spill.actorB.get();
		auto* nodeA = FindNode(actorA.get(), a_spill.nodeA);
		auto* nodeB = FindNode(actorB.get(), a_spill.nodeB);
		ForEachBody(root, [&](RE::NiAVObject* a_node, RE::hkpRigidBody* a_rb) {
			Body b;
			b.rb = a_rb;
			b.filterInfo = a_rb->collidable.broadPhaseHandle.collisionFilterInfo;
			const auto name = ToLower(a_node->name.c_str());
			b.tether = name.find("tether") != std::string::npos;
			if (name.find("anchorb") != std::string::npos) {
				b.anchor = 2;
			} else if (name.find("anchor") != std::string::npos) {
				b.anchor = 1;
			}
			anyAnchor |= b.anchor != 0;
			// rest position relative to the anchor node, so several anchors (e.g. the fixed ascending and
			// descending colon) keep their own place instead of collapsing onto one point
			if (auto* ref_node = (b.anchor == 2 ? nodeB : nodeA)) {
				const auto delta = a_node->world.translate - ref_node->world.translate;
				b.local = ref_node->world.rotate.Transpose() * delta;
			}

			// collision: world only (no actors / ragdolls), no collisions inside the same spill
			auto& info = a_rb->collidable.broadPhaseHandle.collisionFilterInfo;
			info = (info & ~0x7Fu) | static_cast<std::uint32_t>(cfg.organLayer);
			if (cfg.organNoSelfCollision) {
				info = (info & 0x0000FFFFu) | (group << 16);  // during the guard: no self collision at all
			}
			// (filter is set right after spawn, before the bodies are in contact - no broadphase refresh needed)
			// start at rest
			auto* lv = Vec(a_rb->motion.linearVelocity);
			auto* av = Vec(a_rb->motion.angularVelocity);
			for (int i = 0; i < 3; ++i) {
				lv[i] = 0.0f;
				av[i] = 0.0f;
			}
			a_spill.bodies.push_back(b);
		});
		if (!anyAnchor && !a_spill.bodies.empty()) {
			a_spill.bodies.front().anchor = 1;  // no named anchor: first body holds the chain
		}
		a_spill.prepared = true;
		return true;
	}

	void OrganSystem::Drive(Spill& a_spill, float a_dt)
	{
		auto& cfg = Settings::Get();
		const float scale = cfg.havokScale;  // game units -> havok units
		const float dt = std::max(a_dt, 1.0f / 240.0f);

		auto nodeOf = [&](int a_anchor) -> RE::NiAVObject* {
			auto actor = (a_anchor == 1 ? a_spill.actorA : a_spill.actorB).get();
			return FindNode(actor.get(), a_anchor == 1 ? a_spill.nodeA : a_spill.nodeB);
		};
		auto targetOf = [&](int a_anchor, RE::NiPoint3& a_out, const RE::NiPoint3* a_local = nullptr) -> bool {
			auto* node = nodeOf(a_anchor);
			if (!node) {
				return false;
			}
			a_out = node->world.translate;
			if (a_local) {
				a_out += node->world.rotate * (*a_local);
			}
			return true;
		};

		// bridge tears when the halves drift apart
		if (a_spill.breakDistance > 0.0f && !a_spill.releasedB) {
			RE::NiPoint3 a, b;
			if (targetOf(1, a) && targetOf(2, b) && a.GetDistance(b) > a_spill.breakDistance) {
				a_spill.releasedB = true;
				logger::info("organ '{}': bridge torn at {:.0f} units", a_spill.id, a.GetDistance(b));
			}
		}
		if (a_spill.releaseAfter > 0.0f && a_spill.age >= a_spill.releaseAfter) {
			a_spill.releasedA = true;
			a_spill.releasedB = true;
		}

		for (auto& b : a_spill.bodies) {
			auto* lv = Vec(b.rb->motion.linearVelocity);
			auto* av = Vec(b.rb->motion.angularVelocity);

			const bool held = (b.anchor == 1 && !a_spill.releasedA) || (b.anchor == 2 && !a_spill.releasedB);
			if (held) {
				RE::NiPoint3 target;
				if (targetOf(b.anchor, target, &b.local)) {
					// soft keyframe: velocity that closes the gap to the cut point within one tick
					const auto* p = Vec(b.rb->motion.motionState.transform.translation);
					const float tx = target.x * scale, ty = target.y * scale, tz = target.z * scale;
					lv[0] = (tx - p[0]) / dt * cfg.organAnchorStrength;
					lv[1] = (ty - p[1]) / dt * cfg.organAnchorStrength;
					lv[2] = (tz - p[2]) / dt * cfg.organAnchorStrength;
					for (int i = 0; i < 3; ++i) {
						av[i] *= 0.5f;
					}
				}
			}

			// mesentery: a tether body may not drift farther than MesenteryLength from its rest point;
			// beyond that it is pulled back softly (like the real fan-shaped mesentery holding the bowel loops)
			if (b.tether && a_spill.mesenteryLength > 0.0f && !held) {
				RE::NiPoint3 rest;
				if (targetOf(1, rest, &b.local)) {
					const auto* p = Vec(b.rb->motion.motionState.transform.translation);
					const float dx = rest.x * scale - p[0], dy = rest.y * scale - p[1], dz = rest.z * scale - p[2];
					const float dist = std::sqrt(dx * dx + dy * dy + dz * dz);
					const float maxd = a_spill.mesenteryLength * scale;
					if (dist > maxd && dist > 0.0f) {
						const float k = (dist - maxd) / dist / dt * 0.5f;
						lv[0] += dx * k; lv[1] += dy * k; lv[2] += dz * k;
					}
				}
			}

			// pressure release: free bodies are pushed out of the cavity along the cut axis for a moment
			if (!held && a_spill.expelSpeed > 0.0f && a_spill.age < a_spill.expelTime) {
				if (auto* node = nodeOf(1)) {
					const float fade = 1.0f - a_spill.age / a_spill.expelTime;
					const RE::NiPoint3 axis = node->world.rotate * RE::NiPoint3(0.0f, 0.0f, a_spill.expelAxis);
					const float push = a_spill.expelSpeed * scale * fade * dt * 6.0f;
					lv[0] += axis.x * push; lv[1] += axis.y * push; lv[2] += axis.z * push;
				}
			}

			// spawn guard: nothing may be launched by an initial overlap
			if (a_spill.guardTicks > 0 || !held) {
				const float maxSpeed = (a_spill.guardTicks > 0 ? cfg.organGuardMaxSpeed : cfg.organMaxSpeed) * scale;
				const float sp = std::sqrt(lv[0] * lv[0] + lv[1] * lv[1] + lv[2] * lv[2]);
				if (!held && sp > maxSpeed && sp > 0.0f) {
					const float k = maxSpeed / sp;
					for (int i = 0; i < 3; ++i) {
						lv[i] *= k;
					}
				}
				const float as = std::sqrt(av[0] * av[0] + av[1] * av[1] + av[2] * av[2]);
				if (as > cfg.organMaxSpin && as > 0.0f) {
					const float k = cfg.organMaxSpin / as;
					for (int i = 0; i < 3; ++i) {
						av[i] *= k;
					}
				}
			}
		}
		if (a_spill.guardTicks > 0) {
			--a_spill.guardTicks;
		} else if (!a_spill.filtersRestored && cfg.organSelfCollisionAfterGuard) {
			// after the guard: self collision back on (the nif's own filter keeps constraint-linked neighbours
			// apart), so coils cannot pass through each other while they unravel. Layer stays forced.
			for (auto& b : a_spill.bodies) {
				auto& info = b.rb->collidable.broadPhaseHandle.collisionFilterInfo;
				info = (b.filterInfo & ~0x7Fu) | static_cast<std::uint32_t>(cfg.organLayer);
			}
			a_spill.filtersRestored = true;
		}
	}

	void OrganSystem::Tick(float a_dt)
	{
		for (auto& s : _spills) {
			s.age += a_dt;
			if (!s.prepared && !Prepare(s)) {
				if (s.age > 3.0f) {
					s.lifetime = 0.0f;  // never loaded - drop it
				}
				continue;
			}
			Drive(s, a_dt);
		}
		std::erase_if(_spills, [](Spill& s) {
			if (s.age < s.lifetime) {
				return false;
			}
			if (auto ref = s.ref.get()) {
				Splitter::Get().DeleteTracked(ref.get());
			}
			return true;
		});
	}

	void OrganSystem::Clear()
	{
		_spills.clear();
	}
}
