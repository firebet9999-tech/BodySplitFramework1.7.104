#include "CumJet.h"

#include "SceneUtil.h"
#include "Settings.h"
#include "Splitter.h"

// [12/05 v43g] see CumJet.h. Main thread only (Emit from the cut, Tick from Splitter's frame update).
namespace BSF::CumJet
{
	namespace
	{
		constexpr int kBones = 24;
		constexpr float kTubeR = 0.05f;   // lf_goo_tube.nif: ring radius at bind
		constexpr const char* kTube = "3DCumFX\\lf_goo_tube.nif";

		struct Drop
		{
			RE::NiPoint3 p, v;
			float r{ 0.1f };
			bool stuck{ false };
		};
		struct Rope
		{
			RE::NiPointer<RE::NiNode> root;
			std::array<RE::NiNode*, kBones> bones{};
			std::vector<RE::BSGeometry*> geos;   // the tube's shapes (their bound follows the drops, see Pose)
			bool logged{ false };
			std::vector<Drop> drops;   // [0] = the oldest (the rope's front)
			float age{ 0.0f }, still{ 0.0f }, fade{ 1.0f };
			bool emitting{ true };
			bool decalDone{ false };
		};
		struct Job
		{
			RE::ActorHandle actor;
			RE::NiPointer<RE::NiAVObject> bone;
			WeakNi<RE::NiNode> parent;   // [v49h27] identity only, checked against Get3D() every tick (WeakNi.h) - the actor's 3D root: the ropes hang under it (drawn and unloaded with it)
			RE::NiPoint3 local, dir;
			std::vector<Pulse> pulses;
			std::string what;
			float t{ 0.0f }, startAt{ 0.0f }, ground{ -1e9f }, spawnAcc{ 0.0f };
			RE::NiPoint3 groundAt;   // [v43h] where the floor was measured (the copy is made ~3000 u below and moved up after the cut)
			int pulse{ 0 }, decals{ 0 };
			Rope* cur{ nullptr };
			std::vector<std::unique_ptr<Rope>> ropes;
			bool done{ false };
			int spurts{ 0 };
		};
		std::vector<std::unique_ptr<Job>> g_jobs;
		// [v43h] the white floor texture where a rope landed: Skyrim.esm FXEmptyActivator over the spot, its 3D a frame or two later,
		// then BGSImpactManager::PlayImpactEffect straight down with this plugin's fluid blob sets (as Splitter::TickFluidFloor)
		struct Decal
		{
			RE::ObjectRefHandle marker;
			int set{ 0 }, tries{ 0 };
			bool played{ false };
			float age{ 0.0f };
			std::string what;
		};
		std::vector<Decal> g_decals;

		void PlaceDecal(RE::Actor* a_actor, const RE::NiPoint3& a_at, const std::string& a_what)
		{
			auto* fx = RE::TESForm::LookupByID<RE::TESBoundObject>(0x000B79FF);
			if (!fx || !a_actor || g_decals.size() > 24) return;
			auto placed = a_actor->PlaceObjectAtMe(fx, false);
			if (!placed) return;
			const float lift = std::max(1.0f, Settings::Get().lowerPoolPickLift);
			placed->SetPosition(a_at + RE::NiPoint3(0.0f, 0.0f, lift));
			Splitter::TrackMarker(placed.get());   // [v46e] a save in the next seconds keeps it -> deleted on the next load
			Decal d;
			d.marker = placed->GetHandle();
			d.set = static_cast<int>(g_decals.size() & 1);
			d.what = a_what;
			g_decals.push_back(std::move(d));
		}

		void TickDecals(float a_dt)
		{
			if (g_decals.empty()) return;
			auto* mgr = RE::BGSImpactManager::GetSingleton();
			auto* dh = RE::TESDataHandler::GetSingleton();
			static constexpr RE::FormID kBlobSet[2] = { 0x816, 0x817 };   // BSF_FluidBlobSetA / B
			static const RE::BSFixedString kNone{ "" };
			const float lift = std::max(1.0f, Settings::Get().lowerPoolPickLift);
			for (auto& d : g_decals) {
				d.age += a_dt;
				auto m = d.marker.get();
				if (!d.played) {
					if (!m || !mgr || !dh) {
						d.played = true;
						continue;
					}
					if (!m->Get3D()) {
						if (++d.tries > 240) d.played = true;
						continue;
					}
					auto* set = dh->LookupForm<RE::BGSImpactDataSet>(kBlobSet[d.set], "BodySplitFramework.esp");
					RE::NiPoint3 down{ 0.0f, 0.0f, -1.0f };
					const bool ok = set && mgr->PlayImpactEffect(m.get(), set, kNone, down, lift + 40.0f, false, false);
					const auto mp = m->GetPosition();
					logger::info("[CumJet] floor texture where '{}' landed: ({:.0f},{:.0f},{:.0f}) -> PlayImpactEffect {}", d.what, mp.x, mp.y, mp.z, ok);
					d.played = true;
					d.age = 0.0f;
				}
			}
			std::erase_if(g_decals, [](const Decal& d) {
				if (!d.played || d.age < 3.0f) return false;
				if (auto m = d.marker.get()) {
					m->Disable();
					m->SetDelete(true);
				}
				return true;
			});
		}
		RE::NiPointer<RE::NiNode> g_tube;
		bool g_tubeTried = false;
		std::string g_tubeWhy;
		float g_clock = 0.0f;
		std::array<float, 8> g_syncFirst{ -100.0f, -100.0f, -100.0f, -100.0f, -100.0f, -100.0f, -100.0f, -100.0f };
		std::mt19937 g_rng{ std::random_device{}() };

		float Rand(float a, float b) { return std::uniform_real_distribution<float>(a, b)(g_rng); }

		RE::NiPoint3 Norm(const RE::NiPoint3& v)
		{
			const float l = v.Length();
			return l > 1e-6f ? v / l : RE::NiPoint3(0.0f, 0.0f, -1.0f);
		}

		bool Exists(const std::string& a_rel)
		{
			std::error_code ec;
			return std::filesystem::exists(std::filesystem::path("Data") / a_rel, ec);
		}

		RE::NiNode* Tube()
		{
			if (!g_tubeTried) {
				g_tubeTried = true;
				RE::NiPointer<RE::NiNode> node;
				RE::BSModelDB::DBTraits::ArgsType args{};
				if (RE::BSModelDB::Demand(kTube, node, args) != RE::BSResource::ErrorCode::kNone || !node) {
					g_tubeWhy = std::string("meshes\\") + kTube + " not loaded";
				} else {
					g_tube = node;
				}
			}
			return g_tube.get();
		}

		// a rope: a clone of 3D CumFX's tube, its 24 bones found by name, hung under the actor's root
		std::unique_ptr<Rope> NewRope(Job& a_job)
		{
			auto* tpl = Tube();
			if (!tpl || !a_job.parent) return nullptr;
			auto* obj = tpl->Clone();
			auto* node = obj ? obj->AsNode() : nullptr;
			if (!node) return nullptr;
			auto rope = std::make_unique<Rope>();
			rope->root.reset(node);
			node->name = "BSF_CumJetRope";
			for (int i = 0; i < kBones; ++i) {
				const std::string bn = std::format("LFGoo{:02}", i);
				auto* b = node->GetObjectByName(bn.c_str());
				rope->bones[i] = b ? b->AsNode() : nullptr;
				if (!rope->bones[i]) return nullptr;
			}
			// [v43h] game 23:37: the cut's watchdog took the tube ('LFGooTubeShape', skinned, not in the cut) for a new body piece -
			// 'held hidden' and the whole cut re-applied with it hidden ('rope drawn ... CULLED' on every rope). BSF_ names are ours
			// to the watchdog (it skips them).
			RE::BSVisit::TraverseScenegraphGeometries(node, [&](RE::BSGeometry* g) {
				rope->geos.push_back(g);
				g->name = "BSF_CumJetTube";
				g->SetAppCulled(false);
				return RE::BSVisit::BSVisitControl::kContinue;
			});
			a_job.parent->AttachChild(node, true);
			return rope;
		}

		// the bones on the drops: bone 0 at the front drop, the tube's +z (its front cap) toward the front, scale = drop radius
		void Pose(Rope& a_rope, RE::NiNode* a_parent)
		{
			auto* root = a_rope.root.get();
			if (!root || !a_parent) return;
			root->local = a_parent->world.Invert();   // the rope's root sits at the world origin: its bones' locals are world
			const int n = static_cast<int>(a_rope.drops.size());
			for (int i = 0; i < kBones; ++i) {
				auto* b = a_rope.bones[i];
				if (!b) continue;
				if (n == 0) {
					b->local.scale = 0.0001f;
					continue;
				}
				const int k = std::min(i, n - 1);
				const auto& d = a_rope.drops[k];
				RE::NiPoint3 t;
				if (n == 1) {
					t = d.v;
				} else if (k == 0) {
					t = a_rope.drops[0].p - a_rope.drops[1].p;
				} else {
					t = a_rope.drops[k - 1].p - d.p;
				}
				if (t.Length() < 1e-4f) t = d.v.Length() > 1e-4f ? d.v : RE::NiPoint3(0.0f, 0.0f, 1.0f);
				const RE::NiPoint3 z = Norm(t);
				const RE::NiPoint3 up = std::abs(z.z) < 0.95f ? RE::NiPoint3(0.0f, 0.0f, 1.0f) : RE::NiPoint3(1.0f, 0.0f, 0.0f);
				const RE::NiPoint3 x = Norm(up.Cross(z));
				const RE::NiPoint3 y = z.Cross(x);
				auto& m = b->local.rotate;
				m.entry[0][0] = x.x, m.entry[1][0] = x.y, m.entry[2][0] = x.z;
				m.entry[0][1] = y.x, m.entry[1][1] = y.y, m.entry[2][1] = y.z;
				m.entry[0][2] = z.x, m.entry[1][2] = z.y, m.entry[2][2] = z.z;
				// skin-to-bone of bone i is +0.01 i along z: its ring lies on the bone's own origin - the drop
				b->local.translate = d.p;
				b->local.scale = std::max(0.0001f, (i < n ? d.r : 0.02f) / kTubeR * a_rope.fade);
			}
			RE::NiUpdateData ud{};
			root->Update(ud);
			// [12/05 v43h] user 23:11: no stream seen from the mouth / the sagittal faces although every job ran ('finished'). The
			// rope's root sits at the world origin and its shapes' bound is the NIF's (a 0.6 u sphere round the tube at bind) carried
			// there - the drops fly 1000s of u away from it, so the renderer's frustum test culled the shape. The bound is now the
			// drops' own sphere, in each shape's space, every frame.
			if (n > 0) {
				RE::NiPoint3 lo = a_rope.drops[0].p, hi = lo;
				float rMax = 0.0f;
				for (const auto& d : a_rope.drops) {
					lo.x = std::min(lo.x, d.p.x), lo.y = std::min(lo.y, d.p.y), lo.z = std::min(lo.z, d.p.z);
					hi.x = std::max(hi.x, d.p.x), hi.y = std::max(hi.y, d.p.y), hi.z = std::max(hi.z, d.p.z);
					rMax = std::max(rMax, d.r);
				}
				const RE::NiPoint3 c = (lo + hi) * 0.5f;
				const float rad = (hi - lo).Length() * 0.5f + rMax * 2.0f + 2.0f;
				for (auto* g : a_rope.geos) {
					if (g->GetAppCulled()) g->SetAppCulled(false);
					const auto inv = g->world.Invert();
					auto& mb = g->GetModelData().modelBound;
					mb.center = inv * c;
					mb.radius = rad / std::max(1e-4f, g->world.scale);
					g->worldBound.center = c;
					g->worldBound.radius = rad;
				}
				root->worldBound.center = c;
				root->worldBound.radius = rad;
				if (!a_rope.logged && a_rope.age > 0.25f) {
					a_rope.logged = true;
					std::string sh;
					for (auto* g : a_rope.geos) {
						sh += std::format("{}'{}'{}{}", sh.empty() ? "" : ", ", g->name.c_str(), g->GetAppCulled() ? " CULLED" : "", g->GetGeometryRuntimeData().properties[RE::BSGeometry::States::kEffect].get() ? "" : " (no shader)");
					}
					logger::info("[CumJet] rope drawn: {} drop(s), front ({:.0f},{:.0f},{:.0f}), bound r {:.1f} u, thickest {:.2f} u, shapes {}", n, a_rope.drops[0].p.x,
						a_rope.drops[0].p.y, a_rope.drops[0].p.z, rad, rMax, sh.empty() ? "none" : sh);
				}
			}
		}

		void Drop_(Rope& a_rope)
		{
			if (auto* r = a_rope.root.get(); r && r->parent) {
				r->parent->DetachChild(r);
			}
			a_rope.root.reset();
		}
	}

	bool Available(std::string* a_why)
	{
		auto& cfg = Settings::Get();
		std::string why;
		if (!cfg.cumJet) why = "off ([CumFX] bEnabled = 0)";
		else if (!Exists("SKSE\\Plugins\\3DCumFX.dll")) why = "3D CumFX not installed (Data\\SKSE\\Plugins\\3DCumFX.dll)";
		else if (!Exists(std::string("meshes\\") + kTube)) why = std::string("3D CumFX rope missing (meshes\\") + kTube + ")";
		else if (!Tube()) why = g_tubeWhy;
		if (a_why) *a_why = why;
		return why.empty();
	}

	std::vector<Pulse> GushPattern(float a_frac, float a_radius, float a_speed, float a_firstDelay)
	{
		auto& cfg = Settings::Get();
		const float f = std::clamp(a_frac, 0.0f, 1.0f);
		const int n = std::clamp(static_cast<int>(std::lround(cfg.cumJetPulsesMin + (cfg.cumJetPulsesMax - cfg.cumJetPulsesMin) * f)), 1, 8);
		std::vector<Pulse> out;
		float t = std::max(0.0f, a_firstDelay);
		for (int i = 0; i < n; ++i) {
			// a gulp: the opening holds, then lets go (the first ones strongest), then rests before the next
			const float k = 1.0f - 0.55f * static_cast<float>(i) / std::max(1, n - 1);
			Pulse p;
			p.delay = t;
			p.on = std::clamp(cfg.cumJetGushTime * Rand(0.85f, 1.15f), 0.1f, 2.0f);
			p.speed = a_speed * (0.7f + 0.3f * f) * k * Rand(0.9f, 1.1f);
			p.radius = a_radius * (0.8f + 0.4f * f) * (0.75f + 0.25f * k);
			out.push_back(p);
			t += p.on + Rand(cfg.cumJetPauseMin, std::max(cfg.cumJetPauseMin, cfg.cumJetPauseMax));
		}
		return out;
	}

	void Emit(RE::Actor* a_actor, RE::NiAVObject* a_bone, const RE::NiPoint3& a_local, const RE::NiPoint3& a_dir, std::vector<Pulse> a_pulses,
		const std::string& a_what, int a_syncGroup)
	{
		std::string why;
		if (!a_actor || !a_bone || a_pulses.empty()) return;
		if (!Available(&why)) {
			logger::info("[CumJet] {} {:08X}: not started - {}", a_what, a_actor->GetFormID(), why);
			return;
		}
		auto* root3D = a_actor->Get3D();
		auto* parent = root3D ? root3D->AsNode() : nullptr;
		if (!parent) return;
		// the same opening of the same actor again within a few seconds (the cut is re-applied when RaceMenu swaps a partition): once
		for (const auto& j : g_jobs) {
			if (!j->done && j->what == a_what && j->actor.get().get() == a_actor) return;
		}
		auto& cfg = Settings::Get();
		while (static_cast<int>(g_jobs.size()) >= std::max(2, cfg.cumJetMaxJobs)) {
			for (auto& r : g_jobs.front()->ropes) Drop_(*r);
			g_jobs.erase(g_jobs.begin());
		}
		auto job = std::make_unique<Job>();
		job->actor = a_actor->GetHandle();
		job->bone.reset(a_bone);
		job->parent.reset(parent);
		job->local = a_local;
		job->dir = Norm(a_dir);
		job->pulses = std::move(a_pulses);
		job->what = a_what;
		job->t = 0.0f;
		if (a_syncGroup > 0 && a_syncGroup < 8) {
			if (g_clock - g_syncFirst[a_syncGroup] > 1.5f) g_syncFirst[a_syncGroup] = g_clock;
			job->t = g_clock - g_syncFirst[a_syncGroup];   // already this far into the shared schedule
		}
		const RE::NiPoint3 w = a_bone->world * a_local;
		RE::NiPoint3 floor;
		if (SceneUtil::FloorBelow(a_actor->GetParentCell(), w + RE::NiPoint3(0.0f, 0.0f, 5.0f), 400.0f, floor, nullptr, nullptr, true)) {
			job->ground = floor.z;
		} else {
			job->ground = a_actor->GetPositionZ();
		}
		job->groundAt = w;
		logger::info("[CumJet] {} {:08X} '{}': {} spurt(s), first after {:.2f} s, {:.0f} u/s, stream {:.2f} u, opening at ({:.1f},{:.1f},{:.1f}), floor {:.1f} u below{}",
			a_what, a_actor->GetFormID(), a_actor->GetDisplayFullName(), job->pulses.size(), job->pulses.front().delay, job->pulses.front().speed,
			job->pulses.front().radius, w.x, w.y, w.z, w.z - job->ground, a_syncGroup ? std::format(", in step with group {}", a_syncGroup) : std::string());
		g_jobs.push_back(std::move(job));
	}

	void Tick(float a_dt)
	{
		g_clock += a_dt;
		TickDecals(std::clamp(a_dt, 0.0f, 0.1f));
		if (g_jobs.empty()) return;
		auto& cfg = Settings::Get();
		const float dt = std::clamp(a_dt, 0.0f, 0.05f);
		const float g = 690.0f * std::clamp(cfg.cumJetGravity, 0.1f, 3.0f);   // 9.8 m/s^2 in game units (1 u ~ 1.42 cm)
		const float drag = std::clamp(cfg.cumJetDrag, 0.0f, 5.0f);
		for (auto& jp : g_jobs) {
			auto& j = *jp;
			auto act = j.actor.get();
			if (!act || SceneUtil::Gone(act.get()) || !act->Get3D() || act->Get3D() != j.parent.get()) {   // unloaded / 3D rebuilt / [v49h44] disabled or deleted: its ropes go
				for (auto& r : j.ropes) Drop_(*r);
				j.ropes.clear();
				j.done = true;
				continue;
			}
			j.t += dt;
			// the opening now
			const RE::NiPoint3 at = j.bone->world * j.local;
			const RE::NiPoint3 dirW = Norm(j.bone->world.rotate * j.dir);
			// [v43h] game 23:46: the lower half's openings were measured where the copy is made (z -2952, floor 3 u below) - its ropes
			// then fell through the arena floor to that one. The floor is read again once the opening has moved > 60 u from there.
			if ((at - j.groundAt).Length() > 60.0f) {
				RE::NiPoint3 fl;
				const float before = j.ground;
				if (SceneUtil::FloorBelow(act->GetParentCell(), at + RE::NiPoint3(0.0f, 0.0f, 5.0f), 400.0f, fl, nullptr, nullptr, true)) {
					j.ground = fl.z;
				} else {
					j.ground = act->GetPositionZ();
				}
				j.groundAt = at;
				logger::info("[CumJet] {} {:08X}: opening moved - floor read again at ({:.0f},{:.0f},{:.0f}): z {:.1f} (was {:.1f})", j.what, act->GetFormID(), at.x, at.y, at.z,
					j.ground, before);
				for (auto& rp : j.ropes) {
					for (auto& d : rp->drops) {
						if (d.stuck && d.p.z < j.ground - 5.0f) d.stuck = false;   // landed on the old floor: fall again
					}
				}
			}
			// gushing
			if (j.pulse < static_cast<int>(j.pulses.size())) {
				const auto& p = j.pulses[j.pulse];
				const float u = (j.t - p.delay) / std::max(0.05f, p.on);
				if (u >= 0.0f && u <= 1.0f) {
					if (!j.cur) {
						auto r = NewRope(j);
						if (r) {
							j.cur = r.get();
							j.ropes.push_back(std::move(r));
							++j.spurts;
						}
					}
					if (j.cur) {
						j.spawnAcc += dt;
						const float every = p.on / static_cast<float>(kBones - 1);
						while (j.spawnAcc >= every && static_cast<int>(j.cur->drops.size()) < kBones) {
							j.spawnAcc -= every;
							// a gulp: it surges at once, then slackens; thickest in its middle
							const float uu = std::clamp(u, 0.0f, 1.0f);
							const float sp = p.speed * (1.0f - 0.55f * uu * uu);
							Drop d;
							d.p = at;
							RE::NiPoint3 jit(Rand(-1.0f, 1.0f), Rand(-1.0f, 1.0f), Rand(-1.0f, 1.0f));
							d.v = Norm(dirW + jit * 0.04f) * sp;
							d.r = p.radius * (0.55f + 0.45f * std::sin(3.14159265f * std::clamp(uu, 0.05f, 0.95f)));
							// the newest drop goes to the back of the rope: drops[0] is its front
							j.cur->drops.push_back(d);
						}
					}
				} else if (u > 1.0f) {
					if (j.cur) j.cur->emitting = false;
					j.cur = nullptr;
					j.spawnAcc = 0.0f;
					++j.pulse;
				}
			}
			// the drops fly, land, the ropes fade
			for (auto& rp : j.ropes) {
				auto& r = *rp;
				if (!r.root) continue;
				r.age += dt;
				bool moving = false;
				for (auto& d : r.drops) {
					if (d.stuck) continue;
					d.v.z -= g * dt;
					d.v *= std::max(0.0f, 1.0f - drag * dt);
					d.p += d.v * dt;
					const float gz = j.ground + 0.02f + d.r * 0.5f;
					if (d.p.z <= gz) {
						d.p.z = gz;
						d.v = RE::NiPoint3();
						d.stuck = true;
					} else {
						moving = true;
					}
				}
				if (!r.emitting && !moving) r.still += dt;
				// [v43h] the white floor texture where this rope lies (its landed drops' middle), a few per stream
				if (!r.decalDone && cfg.cumJetFloorDecal) {
					RE::NiPoint3 c{};
					int ns = 0;
					for (const auto& d : r.drops) {
						if (d.stuck) c += d.p, ++ns;
					}
					if (ns >= 6 || (!r.emitting && !moving && ns > 0)) {
						r.decalDone = true;
						if (j.decals < std::max(0, cfg.cumJetDecalsPerStream)) {
							++j.decals;
							c = c / static_cast<float>(ns);
							c.z = j.ground;
							PlaceDecal(act.get(), c, j.what);
						}
					}
				}
				if ((!r.emitting && r.still > std::max(0.2f, cfg.cumJetLife)) || r.age > cfg.cumJetLife + 6.0f) {
					r.fade -= dt / std::max(0.1f, cfg.cumJetFade);
				}
				if (r.fade <= 0.0f) {
					Drop_(r);
					continue;
				}
				Pose(r, j.parent.get());
			}
			std::erase_if(j.ropes, [](const std::unique_ptr<Rope>& r) { return !r->root; });
			if (j.pulse >= static_cast<int>(j.pulses.size()) && j.ropes.empty()) {
				logger::info("[CumJet] {} {:08X}: finished ({} spurt(s))", j.what, act->GetFormID(), j.spurts);
				j.done = true;
			}
		}
		std::erase_if(g_jobs, [](const std::unique_ptr<Job>& j) { return j->done && j->ropes.empty(); });
	}

	void ClearAll()
	{
		for (auto& j : g_jobs) {
			for (auto& r : j->ropes) Drop_(*r);
		}
		g_jobs.clear();
		for (auto& d : g_decals) {
			if (auto m = d.marker.get()) {
				m->Disable();
				m->SetDelete(true);
			}
		}
		g_decals.clear();
	}

	std::size_t JobCount() { return g_jobs.size(); }   // [v49h44]

	int ReleaseForLoad()
	{
		int n = 0;
		for (auto& j : g_jobs) {
			for (auto& r : j->ropes) {
				Drop_(*r);
				++n;
			}
		}
		g_jobs.clear();      // Job::parent / bone: NiPointers to the actor's 3D root and a bone
		g_decals.clear();    // handles only; the load takes the markers with the world
		return n;
	}

	std::string Status()
	{
		std::string why;
		const bool ok = Available(&why);
		int ropes = 0;
		for (auto& j : g_jobs) ropes += static_cast<int>(j->ropes.size());
		return ok ? std::format("3D CumFX rope ready - {} stream(s), {} rope(s) in the air", g_jobs.size(), ropes) : why;
	}
}
