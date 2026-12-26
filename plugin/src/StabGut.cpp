#include "StabGut.h"

#include "Settings.h"
#include "SceneUtil.h"

namespace BSF
{
	namespace
	{
		RE::NiPoint3 Xf(const RE::NiTransform& a_t, const RE::NiPoint3& a_p) { return a_t.rotate * (a_p * a_t.scale) + a_t.translate; }

		RE::NiPoint3 InvXf(const RE::NiTransform& a_t, const RE::NiPoint3& a_p)
		{
			const float s = a_t.scale != 0.0f ? a_t.scale : 1.0f;
			return a_t.rotate.Transpose() * (a_p - a_t.translate) / s;
		}

		RE::NiTransform Mul(const RE::NiTransform& a, const RE::NiTransform& b)
		{
			RE::NiTransform r;
			r.rotate = a.rotate * b.rotate;
			r.scale = a.scale * b.scale;
			r.translate = a.rotate * (b.translate * a.scale) + a.translate;
			return r;
		}

		RE::NiPoint3 Unit(const RE::NiPoint3& a_v)
		{
			const float l = a_v.Length();
			return l > 1e-6f ? a_v / l : RE::NiPoint3(0.0f, 0.0f, 1.0f);
		}

		RE::NiMatrix3 AxisAngle(const RE::NiPoint3& a_axis, float a_ang)
		{
			RE::NiMatrix3 m;
			const float l = a_axis.Length();
			if (l < 1e-5f || std::abs(a_ang) < 1e-5f) {
				return m;
			}
			const RE::NiPoint3 k = a_axis / l;
			const float c = std::cos(a_ang), s = std::sin(a_ang), t = 1.0f - c;
			m.entry[0][0] = c + k.x * k.x * t;
			m.entry[0][1] = k.x * k.y * t - k.z * s;
			m.entry[0][2] = k.x * k.z * t + k.y * s;
			m.entry[1][0] = k.y * k.x * t + k.z * s;
			m.entry[1][1] = c + k.y * k.y * t;
			m.entry[1][2] = k.y * k.z * t - k.x * s;
			m.entry[2][0] = k.z * k.x * t - k.y * s;
			m.entry[2][1] = k.z * k.y * t + k.x * s;
			m.entry[2][2] = c + k.z * k.z * t;
			return m;
		}

		RE::NiMatrix3 ShortestArc(RE::NiPoint3 a, RE::NiPoint3 b)
		{
			const float la = a.Length(), lb = b.Length();
			if (la < 1e-6f || lb < 1e-6f) return {};
			a = a / la;
			b = b / lb;
			const RE::NiPoint3 ax = a.Cross(b);
			const float s = ax.Length(), c = a * b;
			if (s < 1e-6f) {
				if (c > 0.0f) return {};
				// opposite: half turn round any axis normal to a
				const RE::NiPoint3 any = std::abs(a.z) < 0.9f ? RE::NiPoint3(0, 0, 1) : RE::NiPoint3(1, 0, 0);
				return AxisAngle(a.Cross(any), 3.14159265f);
			}
			return AxisAngle(ax, std::atan2(s, c));
		}

		// [v45b] the slit on the frontal plane of the reference skin: u along it, w across it (down slit: u = z, across: u = x)
		void UW(const StabGuts::Set& a_s, const RE::NiPoint3& a_q, float& a_u, float& a_w)
		{
			if (a_s.horiz) {
				a_u = a_q.x - a_s.cx;
				a_w = a_q.z - a_s.cz;
			} else {
				a_u = a_q.z - a_s.cz;
				a_w = a_q.x - a_s.cx;
			}
		}
		RE::NiPoint3 FromUW(const StabGuts::Set& a_s, float a_u, float a_w, float a_y)
		{
			return a_s.horiz ? RE::NiPoint3(a_s.cx + a_u, a_y, a_s.cz + a_w) : RE::NiPoint3(a_s.cx + a_w, a_y, a_s.cz + a_u);
		}

		float LensHalf(const StabGuts::Set& a_s, float a_u)
		{
			if (a_s.L <= 0.0f || std::abs(a_u) >= a_s.L) return 0.0f;
			const float s = std::abs(a_u) / a_s.L;
			return a_s.hw * std::pow(std::max(0.0f, 1.0f - std::pow(s, a_s.full)), a_s.tip);
		}

		float YFrontAt(const StabGuts::Set& a_s, float a_u)
		{
			if (a_s.yFront.size() < 2) return a_s.mouth.y;
			const float t = std::clamp((a_u + a_s.L) / std::max(0.01f, 2.0f * a_s.L), 0.0f, 1.0f) * static_cast<float>(a_s.yFront.size() - 1);
			const int i = std::min(static_cast<int>(t), static_cast<int>(a_s.yFront.size()) - 2);
			if (i < 0) return a_s.yFront[0];
			const float f = t - static_cast<float>(i);
			return a_s.yFront[i] + (a_s.yFront[i + 1] - a_s.yFront[i]) * f;
		}
	}

	bool StabGuts::Alive(const Set& a_s) const
	{
		auto a = a_s.actor.get();
		if (!a || SceneUtil::Gone(a.get()) || !a_s.root || !a_s.bodyBone || !a_s.slitBone) return false;   // [v49h44] Gone
		if (SceneUtil::Body3D(a.get()) != a_s.root.get()) return false;
		for (const auto& n : a_s.nodes) {
			if (!n.node || !n.node->parent) return false;   // detached by Restore / a re-apply
		}
		return true;
	}

	void StabGuts::Register(Set&& a_set)
	{
		auto act = a_set.actor.get();
		const RE::FormID id = act ? act->GetFormID() : 0;
		// a re-apply of the same stab (RaceMenu rebuilt the body): the loops go on where they were
		auto take = [&](Set& a_old) {
			int n = 0;
			for (auto& nn : a_set.nodes) {
				if (!nn.free) continue;
				for (const auto& o : a_old.nodes) {
					if (o.free && o.name == nn.name) {
						nn.x = o.x;
						nn.xp = o.xp;
						nn.xFrame = o.xFrame;
						++n;
						break;
					}
				}
			}
			if (n > 0) {
				// [v47c] the probe follows the carried set for 12 s more (the 12/07 16:23:38 re-apply never slept again)
				a_set.probeAt = a_old.age + 0.5f;
				a_set.probeUntil = a_old.age + 12.0f;
				a_set.started = true;
				a_set.carried = true;
				a_set.waitTicks = 0;
				a_set.age = a_old.age;
				a_set.logs = a_old.logs;
				a_set.logAt = a_old.logAt;
				a_set.floorZ = a_old.floorZ;
				a_set.floorOk = a_old.floorOk;
				a_set.floorAge = a_old.floorAge;
			}
			return n;
		};
		int carried = 0;
		for (auto it = _sets.begin(); it != _sets.end(); ++it) {
			auto oa = it->actor.get();
			if (oa && oa->GetFormID() == id) {
				carried = take(*it);
				_sets.erase(it);
				break;
			}
		}
		if (!carried) {
			for (auto it = _dropped.begin(); it != _dropped.end(); ++it) {
				auto oa = it->s.actor.get();
				if (oa && oa->GetFormID() == id && _clock - it->t < 3.0f) {
					carried = take(it->s);
					_dropped.erase(it);
					break;
				}
			}
		}
		// the free runs with their pinned ends, along the gut
		a_set.runs.clear();
		a_set.runRest.clear();
		for (int i = 0; i < static_cast<int>(a_set.nodes.size()); ++i) {
			const auto& n = a_set.nodes[i];
			if (!n.free || (n.prev >= 0 && a_set.nodes[n.prev].free)) continue;
			std::vector<int> run;
			if (n.prev >= 0) run.push_back(n.prev);
			int k = i;
			while (k >= 0 && a_set.nodes[k].free && run.size() < 400) {
				run.push_back(k);
				k = a_set.nodes[k].next;
			}
			if (k >= 0) run.push_back(k);
			std::vector<float> rest;
			for (std::size_t j = 0; j + 1 < run.size(); ++j) rest.push_back(a_set.nodes[run[j]].bind.GetDistance(a_set.nodes[run[j + 1]].bind));
			a_set.runs.push_back(std::move(run));
			a_set.runRest.push_back(std::move(rest));
		}
		int nFree = 0;
		for (auto& n : a_set.nodes) nFree += n.free;
		logger::info("[StabGut] {} registered: {} rope nodes ({} free), {} edges, {} bends, {} skin samples on {} bones{}", a_set.name, a_set.nodes.size(), nFree,
			a_set.edges.size(), a_set.bends.size(), a_set.skin.size(), a_set.skinBones.size(),
			carried ? std::format(" | {} loop node(s) taken over from the previous build (re-apply)", carried) : std::string());
		_sets.push_back(std::move(a_set));
	}

	std::string StabGuts::Status() const
	{
		int free = 0, asleep = 0;
		for (const auto& s : _sets) {
			for (const auto& n : s.nodes) free += n.free;
			asleep += s.asleep;
		}
		return std::format("깊은 자상 장 {}개 (자유 마디 {}, 정지 {})", _sets.size(), free, asleep);
	}

	void StabGuts::Tick(float a_dt)
	{
		_clock += a_dt;
		std::erase_if(_dropped, [&](const Dropped& d) { return _clock - d.t > 3.0f; });
		for (auto it = _sets.begin(); it != _sets.end();) {
			if (!Alive(*it)) {
				logger::info("[StabGut] {} dropped after {:.1f}s (3D gone / rebuilt / restored)", it->name, it->age);
				_dropped.push_back({ _clock, std::move(*it) });
				it = _sets.erase(it);
				continue;
			}
			if (a_dt > 0.0f) {
				const auto t0 = Clock::now();
				Step(*it, std::min(a_dt, 0.05f));
				it->ms += MsSince(t0);
				++it->frames;
			}
			++it;
		}
	}

	void StabGuts::Step(Set& S, float a_dt)
	{
		auto& cfg = Settings::Get();
		S.age += a_dt;
		const auto& rw = S.root->world;
		const RE::NiTransform T = Mul(S.bodyBone->world, S.s2b);   // template body -> world
		const RE::NiTransform M = Mul(S.slitBone->world, S.refToBone);   // reference skin -> world (the slit)
		const RE::NiMatrix3 restRot = S.bodyBone->world.rotate * S.s2b.rotate;
		const RE::NiPoint3 outW = Unit(M.rotate * S.out);
		const RE::NiPoint3 mouthW = Xf(M, S.mouth);
		auto act = S.actor.get();

		// pinned nodes ride the trunk (the first frame of a set has no last place: no sweep from the origin)
		const bool firstFrame = !S.haveBodyPrev;
		for (auto& n : S.nodes) {
			if (n.free) continue;
			const auto cur = Xf(T, n.bind);
			n.pinPrev = firstFrame ? cur : n.x;
			n.x = n.xp = cur;
		}
		const RE::NiPoint3 bodyNow = S.bodyBone->world.translate;
		const RE::NiPoint3 bodyDelta = S.haveBodyPrev ? bodyNow - S.bodyPrev : RE::NiPoint3{};
		const float bodyMove = bodyDelta.Length();
		S.bodyPrev = bodyNow;
		S.haveBodyPrev = true;
		// [v49 test build] plan B (Stab.bGutPlanB, user 12/07): the body's rigid motion this frame (relative damping), its net speed over the last
		// ~0.1 s (a lying corpse's jitter adds up to ~nothing), whether the player holds it
		const bool planB = cfg.stabGutPlanB;
		const RE::NiPoint3 bodyP0 = bodyNow - bodyDelta;
		RE::NiMatrix3 bodyRd;   // identity
		if (S.haveRotPrev) bodyRd = S.bodyBone->world.rotate * S.bodyRotPrev.Transpose();
		S.bodyRotPrev = S.bodyBone->world.rotate;
		S.haveRotPrev = true;
		bool held = false;
		if (planB) {
			if (auto* pc = RE::PlayerCharacter::GetSingleton()) {
				auto g = pc->GetGrabbedRef();
				held = g && act && g.get() == act.get();
			}
			if (bodyMove > 60.0f) S.bHist.clear();
			S.bHist.push_back({ S.age, bodyNow, S.bodyBone->world.rotate });
			while (S.bHist.size() > 2 && S.bHist[1].t <= S.age - 0.1f) S.bHist.pop_front();
			const auto& o = S.bHist.front();
			const float span = S.age - o.t;
			S.bLin = S.bAng = 0.0f;
			if (span > 1e-3f) {
				S.bLin = bodyNow.GetDistance(o.p) / span;
				const RE::NiMatrix3 Rn = S.bodyBone->world.rotate * o.r.Transpose();
				const float trn = std::clamp((Rn.entry[0][0] + Rn.entry[1][1] + Rn.entry[2][2] - 1.0f) * 0.5f, -1.0f, 1.0f);
				S.bAng = std::acos(trn) * 57.29578f / span;
			}
		}
		const bool tele = bodyMove > 60.0f;
		const bool bWake = planB && !tele && (held || S.bLin > cfg.planBWakeSpeed || S.bAng > cfg.planBWakeTurn || bodyMove > 2.0f);
		const bool bStill = planB && !tele && !held && S.bLin < cfg.planBStillSpeed && S.bAng < cfg.planBStillTurn;
		S.stillB = bStill ? S.stillB + a_dt : 0.0f;
		const bool relMove = planB && cfg.planBRelDamp && !tele && (held || S.bLin > 0.5f * cfg.planBWakeSpeed || S.bAng > 0.5f * cfg.planBWakeTurn);

		if (!S.started) {
			if (S.waitTicks-- > 0) {
				return;
			}
			// the free run starts at its own bind place inside the body, pushed out of the wound (abdominal pressure)
			for (auto& n : S.nodes) {
				if (!n.free) continue;
				n.x = Xf(T, n.bind);
				n.xp = n.x - outW * (cfg.stabGutPush * (1.0f / 120.0f));
				n.xFrame = n.x;
			}
			S.started = true;
			logger::info("[StabGut] {} started: slit mouth ({:.0f},{:.0f},{:.0f}) out ({:.2f},{:.2f},{:.2f}){}", S.name, mouthW.x, mouthW.y, mouthW.z, outW.x, outW.y, outW.z,
				S.carried ? " (carried over)" : "");
		}
		// teleport (load door / moveto): the free loops come along with the body
		if (bodyMove > 60.0f) {
			for (auto& n : S.nodes) {
				if (!n.free) continue;
				n.x += bodyDelta;
				n.xp += bodyDelta;
				n.xFrame += bodyDelta;
			}
			logger::info("[StabGut] {}: body moved {:.0f} u in one frame - loops carried along", S.name, bodyMove);
		}

		// sleep (PhysX-style): the loops at rest on a still body are held in the body's space; any real motion wakes them
		if (S.asleep) {
			const RE::NiPoint3 dp = bodyNow - S.sleepPos;
			const RE::NiMatrix3 dr = S.bodyBone->world.rotate * S.sleepRot.Transpose();
			const float rotDev = std::abs(dr.entry[0][0] - 1.0f) + std::abs(dr.entry[1][1] - 1.0f) + std::abs(dr.entry[2][2] - 1.0f);
			const bool oldWake = dp.Length() > 2.0f || rotDev > 0.004f || bodyMove > 0.6f;
			if (planB ? bWake : oldWake) {
				S.asleep = false;
				S.calm = 0.0f;
				++S.wakes;
				if (planB) {
					// [v49 test build] plan B: each loop starts with the speed its attached place has this frame (the body's motion), not from rest
					const int subW = std::clamp(static_cast<int>(std::ceil(a_dt * 120.0f)), 1, 6);
					const float hW = a_dt / static_cast<float>(subW);
					const float vcap = std::max(0.0f, cfg.planBInheritMax);
					float vSum = 0.0f;
					int cnt = 0;
					for (auto& n : S.nodes) {
						if (!n.free) continue;
						const RE::NiPoint3 now = Xf(T, n.sleepBody);
						RE::NiPoint3 v = (now - n.x) * (1.0f / std::max(a_dt, 1e-4f));   // n.x: its attached place last frame
						if (now.GetDistance(n.x) > 25.0f) v = RE::NiPoint3{};
						const float vl = v.Length();
						if (vl > vcap && vl > 0.0f) v *= vcap / vl;
						n.x = now;
						n.xp = now - v * hW;
						n.xFrame = now;
						n.vLast = v * hW;
						vSum += v.Length();
						++cnt;
					}
					++S.planBLetGo;
					if (S.planBLetGo <= 20) {
						logger::info("[StabGut] {} +{:.1f}s: plan B let go ({}) - body {:.0f} u/s, {:.0f} deg/s; loops start at {:.0f} u/s", S.name, S.age,
							held ? "grabbed by the player" : "body moved", S.bLin, S.bAng, cnt ? vSum / cnt : 0.0f);
					}
				} else {
					for (auto& n : S.nodes) {
						if (n.free) n.xp = n.x;
					}
				}
			} else {
				for (auto& n : S.nodes) {
					if (n.free) n.x = n.xp = n.xFrame = Xf(T, n.sleepBody);
				}
			}
		}

		if (!S.asleep) {
			// the skin this frame (CPU skinning of the reference body's own vertices, the same bones the game draws it with)
			std::vector<RE::NiTransform> BM(S.skinBones.size());
			for (std::size_t k = 0; k < S.skinBones.size(); ++k) {
				BM[k] = S.skinBones[k].node ? Mul(S.skinBones[k].node->world, S.skinBones[k].s2b) : M;
			}
			S.skinW.resize(S.skin.size());
			S.skinNW.resize(S.skin.size());
			for (std::size_t i = 0; i < S.skin.size(); ++i) {
				const auto& s = S.skin[i];
				RE::NiPoint3 p{}, q{};
				for (int k = 0; k < 4; ++k) {
					if (s.w[k] <= 0.0f) continue;
					const auto& b = BM[s.b[k]];
					p += Xf(b, s.v) * s.w[k];
					q += (b.rotate * s.n) * s.w[k];
				}
				S.skinW[i] = p;
				S.skinNW[i] = Unit(q);
			}
			// the ground under the wound (Havok ray; actor bodies passed)
			S.floorAge += a_dt;
			if (S.floorAge > 0.3f && act) {
				S.floorAge = 0.0f;
				RE::NiPoint3 hit;
				const RE::NiPoint3 from{ mouthW.x, mouthW.y, mouthW.z + 30.0f };
				if (SceneUtil::FloorBelow(act->GetParentCell(), from, 400.0f, hit, nullptr, nullptr, true)) {
					S.floorZ = hit.z;
					S.floorOk = true;
				}
			}
			const RE::NiTransform Minv = [&] {
				RE::NiTransform r;
				r.rotate = M.rotate.Transpose();
				r.scale = M.scale != 0.0f ? 1.0f / M.scale : 1.0f;
				r.translate = -(r.rotate * M.translate) * r.scale;
				return r;
			}();
			// [v47e] user 12/07 16:50 (probe 16:45:47 / 16:46:17, both DOWN stabs: never asleep in 12 s with a still body and still skin,
			// 500-700 turn-backs per 0.5 s). The loops that buzzed were the two ENDS of the eviscerated loop, where the gut goes back in:
			// 'BSF_SI_083' / '084' lay over the opening (foot 468/468) and were pushed up EVERY iteration by the skin field - which bridges the
			// hole with the two lips' samples (a skin that is not there) - while the inextensible sweep drew them back toward their pinned
			// end inside (sweep ~120 per 0.5 s); 'BSF_LI_007' (next to its pin, r 1.5) sat 1.1 u in the lip's skin, pushed out every
			// iteration and drawn back the same way. Those loops are the ROUTE: the gut from a pinned end inside to the slit's mouth (arc
			// length along the run from the pin <= the pin's distance to the slit's middle line + 2 r). On the route the gut must pass the
			// opening and drape over the lip: the skin keeps it only out of the skin itself (signed distance >= 0, not >= r), and the lips
			// do not hold it out of the wound (it is on its way in). Every other loop keeps the old contacts.
			{
				for (auto& n : S.nodes) n.route = false;
				for (std::size_t ri = 0; ri < S.runs.size(); ++ri) {
					const auto& run = S.runs[ri];
					const auto& rr = S.runRest[ri];
					const int nR = static_cast<int>(run.size());
					if (nR < 3) continue;
					for (const int dir : { 1, -1 }) {
						const int i0 = dir > 0 ? 0 : nR - 1;
						const auto& pin = S.nodes[run[i0]];
						if (pin.free) continue;
						RE::NiPoint3 qp = Xf(Minv, pin.x);
						float pu, pw;
						UW(S, qp, pu, pw);
						const float uc = std::clamp(pu, -S.L, S.L);
						const float dPin = qp.GetDistance(FromUW(S, uc, 0.0f, YFrontAt(S, uc)));
						float s = 0.0f;
						for (int k = i0 + dir; k >= 0 && k < nR; k += dir) {
							s += rr[std::min(k, k - dir)];
							auto& n = S.nodes[run[k]];
							if (!n.free || s > dPin + 2.0f * n.r) break;
							n.route = true;
						}
					}
				}
			}
			const float g = 686.0f * cfg.stabGutGravity;   // 9.8 m/s2 in game units
			const int sub = std::clamp(static_cast<int>(std::ceil(a_dt * 120.0f)), 1, 6);
			const float h = a_dt / static_cast<float>(sub);
			const float keepV = std::pow(std::clamp(cfg.stabGutDamping, 0.5f, 1.0f), h * 120.0f);
			const float fric = std::clamp(cfg.stabGutFriction, 0.0f, 1.0f);
			const float press = 1.2f * 686.0f;   // abdominal pressure on loops still behind the skin
			const float pressFor = 1.5f;
			for (int st = 0; st < sub; ++st) {
				const float f = static_cast<float>(st + 1) / static_cast<float>(sub);
				for (auto& n : S.nodes) {
					if (!n.free) {
						const auto cur = Xf(T, n.bind);
						n.x = n.pinPrev + (cur - n.pinPrev) * f;
						continue;
					}
					const RE::NiPoint3 v = (n.x - n.xp) * keepV;
					n.xp = n.x;
					RE::NiPoint3 acc{ 0.0f, 0.0f, -g };
					// the first push out of the wound (abdominal pressure) on the loop still inside, easing off over pressFor seconds
					if (n.inside && !n.wasOut && S.age < pressFor) acc += outW * (press * (1.0f - S.age / pressFor));
					n.x += v + acc * (h * h);
					n.touch = false;
					// the skin samples nearest this loop (up to kNear within 8 u) for this substep; each iteration blends them into a smooth
					// signed distance (one nearest sample's plane jumped from sample to sample on the curved flank: sim 12/06 - stretch x1.3 and
					// a 10 u/s tremble lying on the back)
					n.sK = 0;
					float far2[kNear];
					for (std::size_t i = 0; i < S.skinW.size(); ++i) {
						const float d2 = (S.skinW[i] - n.x).SqrLength();
						if (d2 > 56.25f) continue;   // (kSkinR + 1.5)^2: what this substep's motion can reach
						if (n.sK < kNear) {
							int k = n.sK++;
							while (k > 0 && far2[k - 1] > d2) {
								far2[k] = far2[k - 1];
								n.sIdx[k] = n.sIdx[k - 1];
								--k;
							}
							far2[k] = d2;
							n.sIdx[k] = static_cast<int>(i);
						} else if (d2 < far2[kNear - 1]) {
							int k = kNear - 1;
							while (k > 0 && far2[k - 1] > d2) {
								far2[k] = far2[k - 1];
								n.sIdx[k] = n.sIdx[k - 1];
								--k;
							}
							far2[k] = d2;
							n.sIdx[k] = static_cast<int>(i);
						}
					}
				}
				// [v45b 19:25] a smooth field: every sample within kSkinR counts with a weight that falls to 0 at kSkinR ((1 - r^2/R^2)^3, compact
				// support) - the 6 nearest with 1/r^4 weights jumped whenever the nearest six changed (sim 19:22: a 0.1 u, 4 Hz swing face down)
				constexpr float kSkinR = 6.0f;   // ~3 samples (2 u apart) across: the weights reach 0 where the set's edge is
				auto skinField = [&](const Node& a_n, float& a_d, RE::NiPoint3& a_nrm) {
					if (a_n.sK == 0) return false;
					float ws = 0.0f, dd = 0.0f;
					RE::NiPoint3 nn{};
					for (int k = 0; k < a_n.sK; ++k) {
						const auto& sp = S.skinW[a_n.sIdx[k]];
						const auto& sn = S.skinNW[a_n.sIdx[k]];
						const float q = 1.0f - (a_n.x - sp).SqrLength() / (kSkinR * kSkinR);
						if (q <= 0.0f) continue;
						const float w = q * q * q;
						dd += w * ((a_n.x - sp) * sn);
						nn += sn * w;
						ws += w;
					}
					if (ws < 1e-4f) return false;
					a_d = dd / ws;
					a_nrm = Unit(nn);
					return true;
				};
				for (int it = 0; it < 6; ++it) {
					// segment lengths (the gut does not stretch)
					for (const auto& e : S.edges) {
						auto& A = S.nodes[e.a];
						auto& B = S.nodes[e.b];
						const float wa = A.free ? 1.0f : 0.0f, wb = B.free ? 1.0f : 0.0f;
						if (wa + wb <= 0.0f) continue;
						RE::NiPoint3 d = B.x - A.x;
						const float l = d.Length();
						if (l < 1e-5f) continue;
						const RE::NiPoint3 c = d * ((l - e.rest) / (l * (wa + wb)));
						A.x += c * wa;
						B.x -= c * wb;
					}
					// bend limit (no fold back on itself)
					for (const auto& b : S.bends) {
						auto& A = S.nodes[b.a];
						auto& C = S.nodes[b.c];
						const float wa = A.free ? 1.0f : 0.0f, wc = C.free ? 1.0f : 0.0f;
						if (wa + wc <= 0.0f) continue;
						RE::NiPoint3 d = C.x - A.x;
						const float l = d.Length();
						if (l >= b.minD || l < 1e-5f) continue;
						const RE::NiPoint3 c = d * ((l - b.minD) / (l * (wa + wc)));
						A.x += c * wa;
						C.x -= c * wc;
					}
					// loops do not pass through each other (behind the skin they may crowd the channel)
					for (std::size_t i = 0; i < S.nodes.size(); ++i) {
						auto& A = S.nodes[i];
						if (!A.free) continue;
						for (std::size_t j = i + 1; j < S.nodes.size(); ++j) {
							auto& B = S.nodes[j];
							if (!B.free || (A.inside && B.inside)) continue;
							if (A.chain == B.chain && std::abs(static_cast<int>(i) - static_cast<int>(j)) <= 2) continue;
							RE::NiPoint3 d = B.x - A.x;
							const float l = d.Length(), m = A.r + B.r;
							if (l >= m || l < 1e-5f) continue;
							const RE::NiPoint3 c = d * ((l - m) / (l * 4.0f));   // half a fix each iteration: no tug of war with the floor / skin
							A.x += c;
							B.x -= c;
						}
					}
					// the wound's channel, the skin, the floor
					for (auto& n : S.nodes) {
						if (!n.free) continue;
						RE::NiPoint3 q = Xf(Minv, n.x);   // reference skin space
						float qu, qw;
						UW(S, q, qu, qw);
						const float yF = YFrontAt(S, qu);
						const float lh = LensHalf(S, qu);
						const bool inFoot = std::abs(qu) < S.L && std::abs(qw) < lh + n.r * 0.6f;
						float dSkin = 0.0f;
						RE::NiPoint3 sN = outW;
						const bool sOk = skinField(n, dSkin, sN);
						if (!sOk) {
							// no skin within kSkinR: inside only in the wound's own column (deep in the channel), else free in the air
							dSkin = (std::abs(qu) < S.L + 1.0f && std::abs(qw) < lh + 1.0f && q.y < yF) ? q.y - yF : 100.0f;
						}
						if (S.age < S.probeUntil) {
							const float hh = q.y - yF;
							n.m.hMin = std::min(n.m.hMin, hh);
							n.m.hMax = std::max(n.m.hMax, hh);
							if (sOk) {
								n.m.dMin = std::min(n.m.dMin, dSkin);
								n.m.dMax = std::max(n.m.dMax, dSkin);
							}
							n.m.flips += (dSkin < 0.0f) != n.inside;
							n.m.foot += inFoot;
							++n.m.iters;
						}
						n.inside = dSkin < 0.0f;
						if (!n.inside && dSkin > n.r * 0.5f) {
							n.wasOut = true;   // came out: from now on it does not slip back into the wound
						}
						if (n.inside && n.wasOut && inFoot && !n.nearPin && !n.route) {
							// a loop that has come out stays out (the wound's lips hold it): it rests on the mouth of the slit
							q.y = std::max(q.y, yF + n.r * 0.3f);
							const RE::NiPoint3 moved = Xf(M, q) - n.x;
							n.x += moved;
							n.xp += moved;   // [v45b 19:27] held, not thrown: the hold gives the loop no speed (sim: it pumped a 4 u/s swing)
							n.inside = false;
							++S.lipHolds;
							++n.m.lip;
						}
						if (n.inside) {
							if (inFoot) {
								// in the slit: held between its lips, never deeper than the wound's pocket (sim 12/06 lying on the back: with no
								// bottom the loop sank through the whole trunk to the floor)
								const float lim = std::max(lh - n.r * 0.35f, 0.15f);
								const float yMin = yF - S.depth + n.r;
								if (std::abs(qw) > lim || q.y < yMin) {
									if (std::abs(qw) > lim) qw = qw > 0.0f ? lim : -lim;
									if (q.y < yMin && !n.nearPin) {
										q.y = yMin;
										n.touch = true;
									}
									n.x = Xf(M, FromUW(S, qu, qw, q.y));
									++S.clamps;
									++n.m.clamp;
								}
								continue;
							}
							if (sOk && dSkin > -1.5f) {
								n.x += sN * ((n.route ? 0.0f : n.r) - dSkin);   // just under the skin beside the slit: back out (route: onto it)
								n.touch = true;
								++S.contactsSkin;
								++n.m.skinIn;
								continue;
							}
							if (!n.nearPin) {
								// deep inside, beside the channel: led into the channel (never out through the skin)
								const float uc = std::clamp(qu, -0.8f * S.L, 0.8f * S.L);
								const float lim = std::max(LensHalf(S, uc) - n.r * 0.35f, 0.15f);
								n.x = Xf(M, FromUW(S, uc, std::clamp(qw, -lim, lim), q.y));
								++S.deepProj;
								++n.m.deep;
							}
							continue;
						}
						if (sOk && dSkin < (n.route ? 0.0f : n.r)) {
							n.x += sN * ((n.route ? 0.0f : n.r) - dSkin);
							n.touch = true;
							++S.contactsSkin;
							++n.m.skinOut;
						}
						if (S.floorOk && n.x.z < S.floorZ + n.r) {
							n.x.z = S.floorZ + n.r;
							n.touch = true;
							++S.contactsFloor;
							++n.m.floor;
						}
					}
				}
				// contact friction (velocity taken out where a loop lies on the skin / the floor)
				for (auto& n : S.nodes) {
					if (!(n.free && n.touch)) continue;
					// [v49 test build] plan B, body moving: friction on the speed RELATIVE to the body (the skin moves with it; not on the floor)
					RE::NiPoint3 vb{};
					if (relMove && !(S.floorOk && n.x.z <= S.floorZ + n.r + 0.05f)) vb = (bodyRd * (n.x - bodyP0) + bodyNow - n.x) * (h / std::max(a_dt, 1e-4f));
					const RE::NiPoint3 v = (n.x - n.xp) - vb;
					n.xp = n.x - (v * fric + vb);
				}
				// the gut does not stretch: Gauss-Seidel leaves the hanging loop's weight as stretch over the flank (sim: x1.32 lying on the
				// back). Each run is swept from its two pinned ends toward its middle and every segment longer than its rest is drawn back
				// to it (only shortened - Mueller 2012 'follow the leader', both ends); the middle segment shares what is left.
				// only past kSweepSlack (sim 12/06: a full sweep to the exact rest fought the floor / the skin - a 3..16 u/s tremble that never
				// slept; with 8 % slack every pose went to rest, stretch <= x1.08)
				constexpr float kSweepSlack = 1.08f;
				for (std::size_t ri = 0; ri < S.runs.size(); ++ri) {
					const auto& run = S.runs[ri];
					const auto& rr = S.runRest[ri];
					const int nR = static_cast<int>(run.size());
					if (nR < 3) continue;
					const int mid = nR / 2;
					// inelastic: the node is put back at its rest length and only its speed AWAY from its leader is taken out (a position
					// fix without that would hand the node the fix as speed: sim 12/06 - with the floor / the lips it pumped a 3 Hz swing)
					auto pull = [&](int a_from, int a_to) {
						auto& A = S.nodes[run[a_from]];
						auto& B = S.nodes[run[a_to]];
						if (!B.free) return;
						const float rest = rr[std::min(a_from, a_to)] * kSweepSlack;
						RE::NiPoint3 d = B.x - A.x;
						const float l = d.Length();
						if (l <= rest || l < 1e-5f) return;
						const RE::NiPoint3 u = d / l;
						RE::NiPoint3 v = B.x - B.xp;
						const float vr = v * u;
						if (vr > 0.0f) v -= u * vr;
						B.x = A.x + u * rest;
						B.xp = B.x - v;
						++B.m.sweep;
					};
					for (int pass = 0; pass < 2; ++pass) {   // twice: the middle's share (below) is passed on to its neighbours
					for (int k = 1; k <= mid; ++k) pull(k - 1, k);
					for (int k = nR - 2; k > mid; --k) pull(k + 1, k);
					auto& A = S.nodes[run[mid]];
					auto& B = S.nodes[run[mid + 1]];
					const float rest = rr[mid] * kSweepSlack;
					RE::NiPoint3 d = B.x - A.x;
					const float l = d.Length();
					if (l > rest && l > 1e-5f && A.free && B.free) {
						const RE::NiPoint3 u = d / l;
						const RE::NiPoint3 c = u * ((l - rest) * 0.5f);
						for (auto* N : { &A, &B }) {
							RE::NiPoint3 v = N->x - N->xp;
							const float vr = (v * u) * (N == &A ? -1.0f : 1.0f);   // apart from the other
							if (vr > 0.0f) v -= u * (vr * (N == &A ? -1.0f : 1.0f));
							N->x += N == &A ? c : c * -1.0f;
							N->xp = N->x - v;
							++N->m.sweep;
						}
					}
					}
				}
				// kinetic damping (dynamic relaxation, Day 1965 / Barnes 1999): a loop whose motion turns back within one substep has passed
				// the turning point of a swing between two constraints that disagree (sim 19:20: a 3.9 / 7.6 u/s swing that never ended,
				// skin <-> bend <-> self-contact <-> the inextensible sweep). Its speed is taken out right there - every other motion (falling,
				// sliding, being dragged by the body) goes on untouched, so the loops still come to rest where the forces say
				for (auto& n : S.nodes) {
					if (!n.free) continue;
					const RE::NiPoint3 v = n.x - n.xp;
					if (v * n.vLast < 0.0f) {
						n.xp = n.x;
						n.vLast = RE::NiPoint3{};
						++S.kdamps;
						++n.m.rev;
					} else {
						n.vLast = v;
					}
				}
			}
			// stretch meter, sleep
			float stretch = 1.0f, vmax = 0.0f;
			for (const auto& e : S.edges) {
				const float l = S.nodes[e.a].x.GetDistance(S.nodes[e.b].x);
				if (e.rest > 1e-4f) stretch = std::max(stretch, l / e.rest);
			}
			for (auto& n : S.nodes) {
				if (!n.free) continue;
				const float vn = n.x.GetDistance(n.xFrame) / std::max(a_dt, 1e-4f);
				vmax = std::max(vmax, vn);
				n.xFrame = n.x;
				n.m.vmax = std::max(n.m.vmax, vn);
				n.m.vsum += vn;
				++n.m.frames;
			}
			// [v47c] probe: the sleep test's own numbers, and whether the skin under the loops trembles in the slit bone's frame (ragdoll)
			if (S.age < S.probeUntil) {
				S.probeVmax = std::max(S.probeVmax, vmax);
				S.probeBodyMove += bodyMove;
				S.probeCalmMax = std::max(S.probeCalmMax, S.calm);
				++S.probeFrames;
				if (S.skinLocPrev.size() != S.skinW.size()) S.skinLocPrev.assign(S.skinW.size(), RE::NiPoint3{ 1e9f, 0.0f, 0.0f });
				for (std::size_t i = 0; i < S.skinW.size(); ++i) {
					const RE::NiPoint3 loc = Xf(Minv, S.skinW[i]);
					if (S.skinLocPrev[i].x < 1e8f) {
						const float d = loc.GetDistance(S.skinLocPrev[i]);
						if (d > S.probeSkinJit) {
							S.probeSkinJit = d;
							S.probeSkinJitIdx = static_cast<int>(i);
						}
					}
					S.skinLocPrev[i] = loc;
				}
			}
			S.maxStretch = std::max(S.maxStretch, stretch);
			// [v49 test build] plan B: after fGutSettleAfter, the body still for fPlanBSettle -> attached to the body (let go above the frame it moves)
			const bool planBAttach = planB && !held && S.age > cfg.stabGutSettleAfter && S.stillB >= cfg.planBSettle &&
			                         (stretch < cfg.planBMaxStretch || S.stillB >= 2.0f * cfg.planBSettle);
			if (planBAttach) {
				S.calm = 2.0f;   // the attach below
				++S.planBAttaches;
				if (S.planBAttaches <= 20) {
					logger::info("[StabGut] {} +{:.1f}s: plan B attached to the body (still {:.1f} s, body {:.1f} u/s; loops vmax {:.1f} u/s, stretch x{:.2f})", S.name, S.age, S.stillB,
						S.bLin, vmax, stretch);
				}
			}
			if (planBAttach || (S.age > 2.0f && vmax < 1.5f && bodyMove < 0.05f)) {
				S.calm += planBAttach ? 0.0f : a_dt;
				if (S.calm > 1.0f) {
					S.asleep = true;
					++S.sleeps;
					S.sleepPos = bodyNow;
					S.sleepRot = S.bodyBone->world.rotate;
					const RE::NiTransform Ti = [&] {
						RE::NiTransform r;
						r.rotate = T.rotate.Transpose();
						r.scale = T.scale != 0.0f ? 1.0f / T.scale : 1.0f;
						r.translate = -(r.rotate * T.translate) * r.scale;
						return r;
					}();
					for (auto& n : S.nodes) {
						if (n.free) n.sleepBody = Xf(Ti, n.x);
					}
				}
			} else {
				S.calm = 0.0f;
			}
		}

		// bones: pinned at their bind, free ones turned with the tube's tangent
		for (std::size_t i = 0; i < S.nodes.size(); ++i) {
			auto& n = S.nodes[i];
			RE::NiTransform wt;
			wt.translate = n.x;
			wt.scale = S.bodyBone->world.scale * S.s2b.scale;
			wt.rotate = restRot;
			if (n.free && n.prev >= 0 && n.next >= 0) {
				const RE::NiPoint3 t1 = S.nodes[n.next].x - S.nodes[n.prev].x;
				const RE::NiPoint3 t0w = restRot * n.t0;
				wt.rotate = ShortestArc(t0w, t1) * restRot;
			}
			n.node->local.translate = InvXf(rw, wt.translate);
			n.node->local.rotate = rw.rotate.Transpose() * wt.rotate;
			n.node->local.scale = rw.scale != 0.0f ? wt.scale / rw.scale : 1.0f;
			n.node->world = wt;
		}

		// [v47c] user 12/07 16:28 "깊은 자상에 대해서는 떨림 증상이 조금 있어" (from right after the stab, 16:32). Log 16:23:18-26: the loops
		// slept only at +8 s, and up to then ~4 kinetic damps (a loop's motion turning back within ONE substep) per substep with ~4 lip holds
		// per iteration and ~10 skin pushes per iteration - a buzz between constraints. Which loops, which constraints, how high over the
		// mouth, how deep in the skin field, and whether the skin itself trembles in the slit bone's frame: one line per 0.5 s, 5 loops each.
		if (S.age < S.probeUntil + 0.6f && S.age >= S.probeAt && S.probeLines < 60) {
			S.probeAt = S.age + 0.5f;
			++S.probeLines;
			std::vector<int> idx;
			for (int i = 0; i < static_cast<int>(S.nodes.size()); ++i) {
				if (S.nodes[i].free) idx.push_back(i);
			}
			std::sort(idx.begin(), idx.end(), [&](int a, int b) {
				const auto& A = S.nodes[a].m;
				const auto& B = S.nodes[b].m;
				return A.rev != B.rev ? A.rev > B.rev : A.vmax > B.vmax;
			});
			int revAll = 0, movers = 0;
			for (int i : idx) {
				revAll += S.nodes[i].m.rev;
				movers += S.nodes[i].m.vmax >= 1.5f;
			}
			std::string top;
			for (int k = 0; k < std::min<int>(5, static_cast<int>(idx.size())); ++k) {
				const auto& n = S.nodes[idx[k]];
				const auto& m = n.m;
				top += std::format(" | {} {}{}{} rev {} lip {} skinOut {} skinIn {} clamp {} deep {} sweep {} floor {} flips {} foot {}/{} v max {:.1f} avg {:.1f} u/s h {:.2f}..{:.2f} dSkin {}",
					n.name, n.inside ? "in" : "out", n.wasOut ? ",wasOut" : "", n.route ? ",route" : (n.nearPin ? ",nearPin" : ""), m.rev, m.lip, m.skinOut, m.skinIn, m.clamp, m.deep, m.sweep, m.floor,
					m.flips, m.foot, m.iters, m.vmax, m.frames ? m.vsum / m.frames : 0.0f, m.hMin < 1e8f ? m.hMin : 0.0f, m.hMax > -1e8f ? m.hMax : 0.0f,
					m.dMin < 1e8f ? std::format("{:.2f}..{:.2f} (r {:.2f})", m.dMin, m.dMax, n.r) : std::string("none"));
			}
			std::string skinJ = "-";
			if (S.probeSkinJitIdx >= 0 && S.probeSkinJitIdx < static_cast<int>(S.skin.size())) {
				const auto& sm = S.skin[S.probeSkinJitIdx];
				int bk = 0;
				for (int k = 1; k < 4; ++k) {
					if (sm.w[k] > sm.w[bk]) bk = k;
				}
				const auto& sb = S.skinBones[sm.b[bk]];
				skinJ = std::format("{:.3f} u/frame (sample {} on '{}')", S.probeSkinJit, S.probeSkinJitIdx, sb.node ? sb.node->name.c_str() : "?");
			}
			logger::info("[StabGutProbe] {} +{:.1f}s{}: {} frames, {} loop(s) >= 1.5 u/s (sleep test vmax {:.1f}, calm {:.2f} s), turn-backs {} | body moved {:.2f} u | skin in the slit bone's frame: worst {}{}",
				S.name, S.age, S.asleep ? " ASLEEP" : "", S.probeFrames, movers, S.probeVmax, S.probeCalmMax, revAll, S.probeBodyMove, skinJ, top);
			for (auto& n : S.nodes) n.m = {};
			S.probeVmax = S.probeBodyMove = S.probeSkinJit = S.probeCalmMax = 0.0f;
			S.probeSkinJitIdx = -1;
			S.probeFrames = 0;
		}
		if (S.age >= S.logAt) {
			S.logAt = S.age < 10.0f ? S.age + 2.5f : S.age + 15.0f;
			int out = 0, freeN = 0;
			float lowest = 1e9f, far = 0.0f;
			for (const auto& n : S.nodes) {
				if (!n.free) continue;
				++freeN;
				out += !n.inside;
				lowest = std::min(lowest, n.x.z);
				far = std::max(far, (n.x - mouthW) * outW);
			}
			if (S.logs < 40) {
				++S.logs;
				logger::info("[StabGut] {} +{:.1f}s: {}/{} free node(s) outside, reach {:.1f} u out of the slit, lowest z {:.0f} (floor {}), worst stretch x{:.2f} | contacts skin {} floor {} | slit holds {} deep leads {} lip holds {} turn damps {} | {} | {:.3f} ms/frame",
					S.name, S.age, out, freeN, far, lowest, S.floorOk ? std::format("{:.0f}", S.floorZ) : "none", S.maxStretch, S.contactsSkin, S.contactsFloor, S.clamps,
					S.deepProj, S.lipHolds, S.kdamps, S.asleep ? std::format("ASLEEP ({} sleep(s), {} wake(s))", S.sleeps, S.wakes) : std::format("awake ({} sleep(s), {} wake(s))", S.sleeps, S.wakes),
					S.frames ? S.ms / S.frames : 0.0);
			}
			S.maxStretch = 1.0f;
			S.contactsSkin = S.contactsFloor = S.clamps = S.deepProj = S.lipHolds = S.kdamps = 0;
			S.ms = 0.0;
			S.frames = 0;
		}
	}
}
