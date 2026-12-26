#include "OrganChain.h"

#include "Settings.h"
#include "GeometrySplit.h"
#include "SceneUtil.h"

#include <algorithm>
#include <execution>
#include <functional>
#include <array>
#include <atomic>
#include <numbers>
#include <tuple>
#include <queue>
#include <unordered_map>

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

		RE::NiMatrix3 AxisAngle(const RE::NiPoint3& a_axis, float a_ang)
		{
			RE::NiMatrix3 m;
			const float l = a_axis.Length();
			if (l < 1e-5f || std::abs(a_ang) < 1e-5f) {
				return m;   // identity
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

		std::mt19937& Rng()
		{
			static thread_local std::mt19937 r{ std::random_device{}() };   // [v34a] ropes are stepped on several threads
			return r;
		}
		float U(float a, float b) { return std::uniform_real_distribution<float>(a, b)(Rng()); }
		RE::NiPoint3 RandUnit()
		{
			RE::NiPoint3 p;
			do {
				p = { U(-1, 1), U(-1, 1), U(-1, 1) };
			} while (p.SqrLength() > 1.0f || p.SqrLength() < 1e-3f);
			return p / p.Length();
		}

		constexpr float kGravity = 600.0f;        // u/s^2 (Skyrim ~686; a little less reads better for soft tissue)
		constexpr int kSubsteps = 4;
		constexpr float kSnap = 40.0f;            // rest place jumped further than this (teleport / cell change): snap, no fling
		constexpr float kFloorAboveSpine = 2.5f;  // spine bones lie ~2.5 u above the back skin of the 3BA trunk
		constexpr float kLumpRadius = 1.2f;
		constexpr float kRepel = 2.6f;            // lumps never closer than this (coil thickness ~2 x 0.66 u + gaps)
		constexpr float kLinkSlack = 1.35f, kLinkMin = 0.55f;

		struct Row
		{
			const char* prefix;
			OrganChains::Lump lump;
		};
		// travel inside: under the mesocolon heights (transverse 7.4 / sigmoid 6.3 cm at 1.16 cm/u - PMC5126238); outside the cut
		// the gut hangs free up to maxOut. Frequencies / damping are the mean of the per-lump random range.
		constexpr Row kLumps[] = {
			{ "BSF_SI_C", { 1.9f, 0.22f, 2.0f, 14.0f, 3.0f, false } },
			{ "BSF_LI_CEC", { 2.4f, 0.28f, 1.5f, 10.0f, 1.5f, false } },
			{ "BSF_LI_TRR", { 1.8f, 0.22f, 4.5f, 12.0f, 2.0f, false } },
			{ "BSF_LI_TRL", { 1.8f, 0.22f, 4.5f, 12.0f, 2.0f, false } },
			{ "BSF_LI_SIG", { 2.0f, 0.22f, 4.0f, 12.0f, 2.0f, false } },
			// [v9 11/30 06:40] whole organs (scenario 2): maxIn = how far they may slide BEYOND the opening, spill = where the spring
			// pulls them (beyond the opening, u) - both measured from the rest depth (log 23:46: rest depth stomach 3.0 / liver 7.0 /
			// heart 13.3 u, travel cap 4.5 / 3.0 / 2.5 u -> only the stomach ever reached the cut). Stomach (on the oesophagus and
			// gastric ligaments) hangs out furthest, the heavy liver (coronary / falciform ligaments) partly, the heart (pericardium,
			// great vessels) only sinks down to the opening.
			// [v10 11/30 08:00] user: "more physics" -> softer, less damped springs (freq -30 %, damping -35 %), a little further
			// out, and they sag / sway more once out of the cut (see perpMax and the swing below)
			// [12/01 15:10] user 15:03: "even when it flows out, keep it closer to the upper half" - pulled 2.0 u beyond the opening
			// (was 5.5), slides at most 4 u (was 8), a stiffer spring (1.8 Hz, was 1.4) and half the sideways sag once out (0.6 / u)
			{ "BSF_ORG_Stomach", { 1.8f, 0.22f, 4.0f, 4.0f, 2.0f, true, 1.0f, 1.0f, 0.6f } },
			// [v49c 12/07] the liver's lower wedge on a horizontal cut (organ section): cut off from every ligament (coronary / triangular /
			// falciform all attach above the cut - Elsevier Complete Anatomy, PMC4038911), it only rests on the right kidney and the hepatic
			// flexure -> no lean toward the opening of its own (no forceSpill, spill 0), most of gravity on the spring (0.8) so it slides out
			// when the cut faces down, a short travel inside (2.5 u) and out (6 u). Listed BEFORE 'BSF_ORG_Liver' (prefix match).
			{ "BSF_ORG_LiverLower", { 1.6f, 0.25f, 2.5f, 6.0f, 0.0f, false, 0.8f, 0.5f, 0.6f } },
			{ "BSF_ORG_Liver", { 1.7f, 0.20f, 5.0f, 5.0f, 3.5f, true } },
			{ "BSF_ORG_Heart", { 1.8f, 0.20f, 2.0f, 4.0f, 1.2f, true } },
			// [12/01 15:10] user 15:03: the organs added at 14:10 get physics too - each a jiggle lump in its place (no spill toward
			// the opening; the skin guard keeps them inside). Travel = how far the organ moves in a living body: 4D-CT, max inspiration
			// -> expiration (AAPM 2005 abstract 3867): kidneys 1.90 cm, spleen 2.29, pancreas 1.73; diaphragm 1.5 cm in quiet breathing
			// (JNM review PMC4487884) - at 1.16 cm/u: 1.6 / 2.0 / 1.5 / 1.3 u. Bladder / rectum (pelvic, held by the pelvic floor) and
			// psoas (a muscle on the spine) are given less. Gravity on the spring 15-35 % (held by fascia / peritoneum - the full 600 u/s2
			// pinned every lump at its travel limit in v4), lean / swing / kick 20-45 %.
			{ "BSF_ORG_Kidney", { 2.6f, 0.30f, 1.6f, 3.0f, 0.2f, false, 0.25f, 0.35f } },
			{ "BSF_ORG_Spleen", { 2.2f, 0.26f, 2.0f, 4.0f, 0.4f, false, 0.30f, 0.45f } },
			{ "BSF_ORG_Pancreas", { 2.6f, 0.30f, 1.5f, 3.0f, 0.3f, false, 0.25f, 0.35f } },
			{ "BSF_ORG_Bladder", { 2.2f, 0.26f, 1.2f, 4.0f, 0.4f, false, 0.35f, 0.45f } },
			{ "BSF_ORG_Rectum", { 2.6f, 0.30f, 0.8f, 3.0f, 0.2f, false, 0.25f, 0.30f } },
			{ "BSF_ORG_Psoas", { 3.2f, 0.35f, 0.4f, 2.0f, 0.0f, false, 0.15f, 0.20f } },
			{ "BSF_ORG_Diaphragm", { 2.8f, 0.30f, 1.3f, 3.0f, 0.2f, false, 0.20f, 0.25f } },
		};
	}


	// ============================================================== [v6] hanging bowel rope solver
	namespace
	{
		// trunk cavity: z, inner half width, inner y min (posterior), inner y max (anterior) - body space of the user's 3BA build
		// (tools/organs_v2.py _CAV: Guro Skeleton bones minus wall, skin slices below the costal margin)
		constexpr float kCav[][4] = { { 66.0f, 4.6f, -5.6f, 0.6f }, { 69.0f, 6.4f, -6.4f, 1.2f }, { 72.0f, 7.2f, -6.8f, 1.8f }, { 76.0f, 7.6f, -6.2f, 2.6f },
			{ 80.0f, 7.4f, -5.6f, 2.4f }, { 84.0f, 6.6f, -4.6f, 3.9f }, { 87.0f, 6.6f, -5.0f, 5.2f }, { 90.0f, 7.0f, -5.2f, 4.0f }, { 93.0f, 7.5f, -5.8f, 4.3f },
			{ 96.0f, 7.9f, -6.7f, 4.4f }, { 99.0f, 8.2f, -7.4f, 4.2f }, { 102.0f, 8.3f, -7.8f, 3.2f }, { 105.0f, 8.1f, -7.8f, 2.4f }, { 108.0f, 6.6f, -7.2f, 0.8f },
			{ 111.0f, 5.0f, -5.8f, -0.3f }, { 114.0f, 2.9f, -4.1f, -1.6f }, { 116.0f, 1.0f, -3.4f, -2.2f } };
		void CavityAt(float z, float& X, float& y0, float& y1)
		{
			constexpr int n = static_cast<int>(std::size(kCav));
			if (z <= kCav[0][0]) { X = kCav[0][1]; y0 = kCav[0][2]; y1 = kCav[0][3]; return; }
			if (z >= kCav[n - 1][0]) { X = kCav[n - 1][1]; y0 = kCav[n - 1][2]; y1 = kCav[n - 1][3]; return; }
			for (int i = 0; i + 1 < n; ++i) {
				if (z <= kCav[i + 1][0]) {
					const float t = (z - kCav[i][0]) / (kCav[i + 1][0] - kCav[i][0]);
					X = kCav[i][1] + (kCav[i + 1][1] - kCav[i][1]) * t;
					y0 = kCav[i][2] + (kCav[i + 1][2] - kCav[i][2]) * t;
					y1 = kCav[i][3] + (kCav[i + 1][3] - kCav[i][3]) * t;
					return;
				}
			}
		}
		// [v11] polar radius of a hollow ring (same bins as GeometrySplit ArrAt / Contour2: centres at (i + 0.5) / 48 of a turn)
		float WallAt(const std::array<float, 48>& a_r, float a_th)
		{
			float t = a_th / 6.2831853f;
			t -= std::floor(t);
			const float f = t * 48.0f - 0.5f;
			const int i0 = static_cast<int>(std::floor(f));
			const float k = f - static_cast<float>(i0);
			const float x = a_r[(i0 % 48 + 48) % 48], y = a_r[((i0 + 1) % 48 + 48) % 48];
			return x + (y - x) * k;
		}
		// [12/04 v34i perf] the same lookup as WallAt, split in two: the angle -> (bins, fraction) part once per angle, then each table.
		// Several tables are read at the same angle in the wall solver (inner / skin / shell of two rings) - same arithmetic, same values.
		struct WIx
		{
			int i0, i1;
			float k;
		};
		WIx WallIx(float a_th)
		{
			float t = a_th / 6.2831853f;
			t -= std::floor(t);
			const float f = t * 48.0f - 0.5f;
			const int i0 = static_cast<int>(std::floor(f));
			return { (i0 % 48 + 48) % 48, ((i0 + 1) % 48 + 48) % 48, f - static_cast<float>(i0) };
		}
		float WallAt(const std::array<float, 48>& a_r, const WIx& a_ix)
		{
			const float x = a_r[a_ix.i0], y = a_r[a_ix.i1];
			return x + (y - x) * a_ix.k;
		}
		constexpr float kWallGap = 0.2f;      // [v11] node surface <-> wall / skin
		constexpr float kWallStep = 0.6f;     // [v11b] most a node is moved by one wall projection (56 per tick)
		// [11/30 18:20] kWallLift (both ends of an inside/outside edge, rim only) replaced by the one-node lift in solveWall
		constexpr float kR_SI = 0.75f, kR_LI = 1.9f;
		constexpr float kMesMax = 17.0f;      // mesentery depth root -> bowel 15-20 cm over most of its length (Gray's) = 13-17 u
		constexpr float kMesDJ = 1.5f;        // duodeno-jejunal end (suspensory ligament: short)
		constexpr float kMesIleal = 5.0f;     // ileal end (lets the caecum + ascending colon hang, user's reference sketches)
		const RE::NiPoint3 kRoot0{ -1.4f, -3.4f, 82.6f };   // root of the mesentery: left of L2 ...
		const RE::NiPoint3 kRoot1{ 3.4f, -3.6f, 72.4f };    // ... to the right sacroiliac joint (~15 cm)
		constexpr int kRopeSub = 4, kRopeIter = 14;
		constexpr float kRopeDamp = 0.985f;
		constexpr float kPelvicFloor = 66.0f;  // lowest measured row of the cavity table (Guro Skeleton pelvic outlet) = pelvic floor

		std::string Role(const std::string& a_name)
		{
			// BSF_LI_012_HF -> "HF"
			const auto p = a_name.find('_', 7);
			return p == std::string::npos ? std::string() : a_name.substr(p + 1);
		}
		int RopeIndex(const std::string& a_name)
		{
			// [v49h17 12/10] BSF_SI_D0..D3: the duodenum's rope nodes (pylorus end first) come before BSF_SI_000: -100 .. -97
			const bool duo = a_name.size() > 7 && a_name[7] == 'D';
			int i = 0;
			for (std::size_t k = duo ? 8 : 7; k < a_name.size() && a_name[k] >= '0' && a_name[k] <= '9'; ++k) {
				i = i * 10 + (a_name[k] - '0');
			}
			return duo ? i - 100 : i;
		}
		RE::NiMatrix3 ShortestArc(RE::NiPoint3 a, RE::NiPoint3 b)
		{
			const float la = a.Length(), lb = b.Length();
			if (la < 1e-6f || lb < 1e-6f) return {};
			a = a / la; b = b / lb;
			const RE::NiPoint3 ax = a.Cross(b);
			const float s = ax.Length(), c = a * b;
			if (s < 1e-6f) {
				return {};   // parallel (anti-parallel never happens frame to frame)
			}
			return AxisAngle(ax, std::atan2(s, c));
		}
	}

	void OrganChains::RegisterRope(RopeSet&& a_r)
	{
		JoinRopes();   // [v34d] no rope step may run while the list changes
		auto& R = a_r;
		const float jig = std::clamp(Settings::Get().organJiggle, 0.3f, 2.5f);
		// order: small intestine by index, then large intestine
		std::vector<int> si, li;
		for (int i = 0; i < static_cast<int>(R.nodes.size()); ++i) {
			auto& n = R.nodes[i];
			const bool isSI = n.name.starts_with("BSF_SI_");
			n.r = isSI ? kR_SI : kR_LI;
			n.si = isSI;
			(isSI ? si : li).push_back(i);
		}
		auto byIdx = [&](int a, int b) { return RopeIndex(R.nodes[a].name) < RopeIndex(R.nodes[b].name); };
		std::sort(si.begin(), si.end(), byIdx);
		std::sort(li.begin(), li.end(), byIdx);
		auto link = [&](const std::vector<int>& c) {
			for (std::size_t k = 0; k + 1 < c.size(); ++k) {
				auto& A = R.nodes[c[k]];
				auto& B = R.nodes[c[k + 1]];
				A.next = c[k + 1];
				B.prev = c[k];
				R.edges.push_back({ c[k], c[k + 1], std::max(0.2f, A.bind.GetDistance(B.bind)) });
			}
			for (std::size_t k = 0; k + 2 < c.size(); ++k) {
				const float L = R.nodes[c[k]].bind.GetDistance(R.nodes[c[k + 1]].bind) + R.nodes[c[k + 1]].bind.GetDistance(R.nodes[c[k + 2]].bind);
				R.bends.push_back({ c[k], c[k + 2], L * 0.62f });
			}
		};
		link(si);
		link(li);
		if (!si.empty() && !li.empty()) {   // terminal ileum enters the caecum
			R.edges.push_back({ si.back(), li.front(), std::max(0.2f, R.nodes[si.back()].bind.GetDistance(R.nodes[li.front()].bind)) });
		}
		// [v43p] game 12/06 10:46, the FILL HER UP split (#1) only: 155-187 inner-wall bins moved in front of the grown stomach +
		// gravid uterus by up to 10.3-11.0 u (GeometrySplit MakeSagWall: in = max(1.6, organ - 0.4)). The colon there rests in its
		// own bind pose 2.7-6.2 u from the axis (BSF_LI_013 2.7, LI_014 6.2, LI_016 5.9, LI_017 3.9, SI_001 4.8), but an inside loop
		// may only reach (in - r - 0.2) = 0.2 u for a 1.9 u colon in a 1.6 u bin: no place satisfies both its gut segments and that
		// wall. Fight meter, whole run (+4 .. +23 s): 91-93 % of all motion cancelling, biggest pair edges <-> wall 0.133 u per node
		// per substep, inner wall 100 % on those nodes; the three splits without the grown organs: inner wall 0.000, 43-58 %.
		// A position-based solver only settles when its constraints can all hold at once (Mueller et al. 2007, PBD: a rest state
		// that violates a constraint is pushed forever). So the rest pose must be inside the wall: a bin never stands closer to the
		// axis than a loop that rests in it needs (bind radius + tube radius + gap). Bins with no loop resting in them keep the
		// organ cut. Only ever widens the inner wall up to where the gut itself lies - a split without grown organs, whose bind pose
		// is already inside (inner wall 0.000 above), is unchanged.
		if (Settings::Get().bowelWallFitsBind && R.wall.ok && R.wall.q.size() >= 2 && R.wall.in.size() == R.wall.q.size() && R.wall.cen.size() == R.wall.q.size()) {
			auto& W = R.wall;
			const float qMax = W.q.back();
			int raised = 0;
			float most = 0.0f;
			std::string who;
			std::vector<std::array<char, 48>> hit(W.in.size());
			for (auto& h : hit) h.fill(0);
			for (const auto& n : R.nodes) {
				const RE::NiPoint3 p = n.bind;   // body space = the rope's bind space (toBody(bodyBone world * s2b * bind) = bind)
				const float d = (W.c0 - p) * W.out;
				if (d < -(n.r + kWallGap)) continue;   // rests beyond the cut plane: not inside this half
				const float qq = d / std::max(1.0f, W.depth);
				if (qq > qMax) continue;               // past the measured rings: the cavity table holds it
				std::size_t k = 1;
				while (k + 1 < W.q.size() && W.q[k] < qq) ++k;
				const float t = std::clamp((qq - W.q[k - 1]) / std::max(1e-4f, W.q[k] - W.q[k - 1]), 0.0f, 1.0f);
				const RE::NiPoint3 c = W.cen[k - 1] + (W.cen[k] - W.cen[k - 1]) * t;
				const RE::NiPoint3 rel0 = p - c;
				const RE::NiPoint3 rel = rel0 - W.out * (rel0 * W.out);
				const float a = rel * W.u, b = rel * W.w;
				const float rho = std::sqrt(a * a + b * b);
				const WIx ix = WallIx(std::atan2(b, a));
				const float need = rho + n.r + kWallGap + 0.05f;
				const float ri = WallAt(W.in[k - 1], ix) + (WallAt(W.in[k], ix) - WallAt(W.in[k - 1], ix)) * t;
				if (ri >= need) continue;
				// the four table values the solver interpolates here are all raised to 'need' (never past the skin of that bin)
				float up = 0.0f;
				for (std::size_t kk : { k - 1, k }) {
					for (int bi : { ix.i0, ix.i1 }) {
						const float cap = kk < W.skin.size() ? std::max(W.in[kk][bi], W.skin[kk][bi]) : need;
						const float nv = std::min(need, cap);
						if (nv > W.in[kk][bi]) {
							up = std::max(up, nv - W.in[kk][bi]);
							W.in[kk][bi] = nv;
							if (!hit[kk][bi]) hit[kk][bi] = 1, ++raised;
						}
					}
				}
				if (up > 0.0f) {
					most = std::max(most, up);
					if (who.size() < 200) who += std::format("{}{} (rho {:.1f}, wall {:.1f} -> {:.1f})", who.empty() ? "" : ", ", n.name, rho, ri, need);
				}
			}
			logger::info("[OrganRope] {} wall fits the rest pose: {} inner-wall bins widened to the loops resting in them (up to {:.1f} u){}{}",
				R.name, raised, most, raised ? " - " : "", who);
		}
		// anchors in body space, moved into the opening when they lie on the hidden side
		auto intoHalf = [&](RE::NiPoint3 p) {
			if (R.hasPlane) {
				const float d = (p - R.planeO) * R.planeN * R.keepSign;
				if (d < 0.8f) p += R.planeN * (R.keepSign * (0.8f - d));
			}
			return p;
		};
		std::string torn;
		// [v7] anchors / mesentery roots also inside the cavity cross-section (an anchor outside the wall made its neighbours fight
		// the wall every substep = tremble)
		auto cavClamp = [&](RE::NiPoint3 q, float r) {
			q.z = std::max(q.z, kPelvicFloor + r);
			float X, y0, y1;
			CavityAt(q.z, X, y0, y1);
			X = std::max(0.3f, X - r - 0.4f);
			y0 += r + 0.4f;
			y1 -= r + 0.4f;
			const float yc = (y0 + y1) * 0.5f, Y = std::max(0.3f, (y1 - y0) * 0.5f);
			const float e = std::sqrt((q.x / X) * (q.x / X) + ((q.y - yc) / Y) * ((q.y - yc) / Y));
			if (e > 1.0f) {
				q.x /= e;
				q.y = yc + (q.y - yc) / e;
			}
			return q;
		};
		auto anchor = [&](int i) {
			R.nodes[i].anchored = true;
			R.nodes[i].anchorBody = cavClamp(intoHalf(R.nodes[i].bind), R.nodes[i].r);
		};
		// duodeno-jejunal flexure (the duodenum itself rides on the spine bones). [v10] only when this half has the START of the
		// small intestine: scenario 3 gives the lower half the transected ileum, whose cut end is free (held by its mesentery only)
		// [v49h17 12/10] user 12:55 / 12:58 (option A): the duodenum is part of the rope again (BSF_SI_D0..D3 before BSF_SI_000). Its
		// pylorus end (D0) is the anchor now - the stomach holds it - and BSF_SI_000 (the duodeno-jejunal flexure) hangs from the
		// duodenum instead of being pinned on its own; the duodenum itself is retroperitoneal: short tethers below
		// [v49h19 12/10] user 13:33: "after the jejunum physics the gut is caught in the upper body and trembles". Fight meter 13:28:13-15
		// (player, upper half, body still): edges <-> tethers 0.34-0.40 u and bends <-> tethers 0.15-0.32 u per node per substep, 96 % of
		// all constraint motion cancelling; the fastest nodes BSF_SI_D1 / D2 / D3 at 140-220 u/s with the body at 0.00 u. The duodenum's
		// short tethers (0.6 u) aimed at cavClamp(intoHalf(bind)): a node on the hidden side of the cut is put 0.8 u inside the plane, one
		// past the cavity outline is pulled into it - those targets lie closer together than the edges (4.6 u) and at other angles than
		// the bends, which no node position can meet. A duodenum node is held (anchor / short tether) only where its bind position is in
		// this half and in the cavity already (target within Hollow.fDuodenumHoldShift of it); the others are the cut end and hang free on
		// the gut, like any transected end.
		const float duoShift = std::max(0.1f, Settings::Get().duodenumHoldShift);
		std::vector<std::uint8_t> duoHeld(R.nodes.size(), 1);
		std::string duoInfo;
		for (int i : si) {
			if (RopeIndex(R.nodes[i].name) >= 0) continue;
			const float mv = (cavClamp(intoHalf(R.nodes[i].bind), R.nodes[i].r) - R.nodes[i].bind).Length();
			duoHeld[i] = mv <= duoShift ? 1 : 0;
			duoInfo += std::format(" {} {} ({:.1f} u)", R.nodes[i].name.substr(7), duoHeld[i] ? "held" : "free", mv);
		}
		if (!si.empty() && (R.nodes[si.front()].name == "BSF_SI_000" || (R.nodes[si.front()].name.starts_with("BSF_SI_D") && duoHeld[si.front()]))) anchor(si.front());
		bool anyDuoHeld = false;
		for (int i : si)
			if (RopeIndex(R.nodes[i].name) < 0 && duoHeld[i]) anyDuoHeld = true;
		// [v49h19] no duodenum node in this half / all of them past the cut: the flexure keeps its pin as before v49h17
		if (R.sagittal || !Settings::Get().duodenumRope || !anyDuoHeld) {   // sagittal halves (duodenum cut away) / rope off: the flexure keeps its pin
			for (int i : si)
				if (R.nodes[i].name == "BSF_SI_000") anchor(i);
		}
		{
			// colon: upper half hangs from the flexures, lower half is held at caecum, mid ascending / descending colon and rectum.
			// Random tears (user 20:14 "random"): a flexure may have torn loose -> that side of the colon falls as one thick rope.
			const bool tearHF = R.upper && U(0, 1) < 0.35f;
			const bool tearSF = R.upper && !tearHF && U(0, 1) < 0.25f;
			for (int i : li) {
				const auto ro = Role(R.nodes[i].name);
				bool a = false;
				if (R.upper) {
					a = (ro == "HF" && !tearHF) || (ro == "SF" && !tearSF);
				} else {
					// [v7] mid ascending / descending no longer pinned. [v10 11/30 user] only the rectum stays fixed in the pelvis; the
					// caecum end is free and spills out of the lower half with the ileum
					a = ro == "RE";
				}
				if (a) anchor(i);
			}
			if (tearHF) torn += " hepatic-flexure";
			if (tearSF) torn += " splenic-flexure";
		}
		// long range attachments: graph distance from every anchor (Dijkstra over the edges)
		std::vector<std::vector<std::pair<int, float>>> adj(R.nodes.size());
		for (auto& e : R.edges) {
			adj[e.a].push_back({ e.b, e.rest });
			adj[e.b].push_back({ e.a, e.rest });
		}
		for (int a = 0; a < static_cast<int>(R.nodes.size()); ++a) {
			if (!R.nodes[a].anchored) continue;
			std::vector<float> dist(R.nodes.size(), 1e9f);
			using QE = std::pair<float, int>;
			std::priority_queue<QE, std::vector<QE>, std::greater<QE>> pq;
			dist[a] = 0.0f;
			pq.push({ 0.0f, a });
			while (!pq.empty()) {
				auto [d0, k] = pq.top();
				pq.pop();
				if (d0 > dist[k]) continue;
				for (auto [j, L] : adj[k]) {
					if (d0 + L < dist[j]) {
						dist[j] = d0 + L;
						pq.push({ dist[j], j });
					}
				}
			}
			for (int j = 0; j < static_cast<int>(R.nodes.size()); ++j) {
				if (j != a && dist[j] < 1e8f && !R.nodes[j].anchored) R.lras.push_back({ j, a, dist[j] });
			}
		}
		// mesentery tethers along the small intestine; 1-3 random tears let single loops dangle much further
		std::vector<std::pair<float, float>> tears;
		const int nt = static_cast<int>(U(1.0f, 3.99f));
		for (int k = 0; k < nt; ++k) tears.push_back({ U(0.15f, 0.9f), U(1.8f, 2.8f) });
		// [v10] position along the WHOLE small intestine (node index / last index), not along this half's part: a half that
		// only has the ileum keeps the ileal mesentery lengths (the cut end is not a short duodeno-jejunal end)
		int siLast = 138;   // BSF_SI_000..138 (two NIFs, 139 nodes)
		for (int i : si) siLast = std::max(siLast, RopeIndex(R.nodes[i].name));
		for (std::size_t k = 0; k < si.size(); ++k) {
			if (RopeIndex(R.nodes[si[k]].name) < 0) {
				if (!duoHeld[si[k]]) continue;   // [v49h19] cut end: no target it can reach without fighting its edges / bends
				// [v49h17] duodenum (option A): fixed on the back wall in life - a short tether to where it lies, so it sways a little and
				// keeps the jejunum joined to the stomach; never pulled out like the free loops (Hollow.fDuodenumTether)
				R.teths.push_back({ si[k], cavClamp(intoHalf(R.nodes[si[k]].bind), R.nodes[si[k]].r), std::max(0.2f, Settings::Get().duodenumTether) });
				continue;
			}
			const float t = std::clamp(static_cast<float>(RopeIndex(R.nodes[si[k]].name)) / static_cast<float>(siLast), 0.0f, 1.0f);
			const RE::NiPoint3 root = cavClamp(intoHalf(kRoot0 * (1.0f - t) + kRoot1 * t), 0.5f);
			const float e = kMesDJ * (1.0f - t) + kMesIleal * t;
			float L = e + (kMesMax - e) * std::sqrt(std::sin(std::numbers::pi_v<float> * t));
			for (auto [tc, mul] : tears) {
				const float w = std::clamp(1.0f - std::abs(t - tc) / 0.07f, 0.0f, 1.0f);
				L *= 1.0f + (mul - 1.0f) * w;
				R.nodes[si[k]].tear = std::max(R.nodes[si[k]].tear, w);
			}
			// [v32q] user 22:44: the lower half's loops come out half-way as if caught inside - its mesentery (cut with the body) lets them
			// hang further (Hollow.fBowelLowerMesMul; the random tears above stay on top)
			const float lowMul = R.upper ? 1.0f : std::clamp(Settings::Get().bowelLowerMesMul, 1.0f, 3.0f);
			R.teths.push_back({ si[k], root, L * jig * lowMul });
		}
		// [v8] same half registered again (cut re-applied): take over the previous copy's state - positions, velocities, anchors,
		// mesentery tears, age - instead of restarting from the bind pose inside the body
		{
			const RopeSet* donor = nullptr;
			float donorAgo = 0.0f;
			for (auto& o : _ropes) {
				if (o.name == R.name && o.started && o.nodes.size() == R.nodes.size()) donor = &o;
			}
			if (!donor) {
				for (auto& d : _droppedRopes) {
					if (d.r.name == R.name && d.r.started && d.r.nodes.size() == R.nodes.size() && _clock - d.t < 2.0f) {
						donor = &d.r;
						donorAgo = _clock - d.t;
					}
				}
			}
			std::vector<int> map(R.nodes.size(), -1);
			bool ok = donor != nullptr;
			if (ok) {
				std::unordered_map<std::string, int> idx;
				for (int j = 0; j < static_cast<int>(donor->nodes.size()); ++j) idx[donor->nodes[j].name] = j;
				for (int i = 0; i < static_cast<int>(R.nodes.size()) && ok; ++i) {
					auto f = idx.find(R.nodes[i].name);
					if (f == idx.end()) ok = false;
					else map[i] = f->second;
				}
			}
			if (ok) {
				std::vector<int> inv(donor->nodes.size(), -1);
				for (int i = 0; i < static_cast<int>(map.size()); ++i) inv[map[i]] = i;
				for (int i = 0; i < static_cast<int>(R.nodes.size()); ++i) {
					auto& n = R.nodes[i];
					const auto& o = donor->nodes[map[i]];
					n.anchored = o.anchored;
					n.anchorBody = o.anchorBody;
					n.tear = o.tear;
					n.x = o.x;
					n.xp = o.xp;
					n.xs = o.xs;
					n.side = o.side;   // [v11] a loop draping outside the skin stays outside after the re-apply
					n.mesFree = o.mesFree;   // [v39]
				}
				R.lras.clear();
				for (auto& L : donor->lras) R.lras.push_back({ inv[L.j], inv[L.a], L.d });
				R.teths.clear();
				for (auto& T : donor->teths) R.teths.push_back({ inv[T.j], T.rootBody, T.L });
				R.age = donor->age;
				R.logs = donor->logs;
				R.maxStretch = donor->maxStretch;
				R.started = true;
				R.waitTicks = 0;
				R.bodyPrev = donor->bodyPrev;
				R.hPrev = donor->hPrev;
				R.floorF = donor->floorF;
				R.bodyRotPrev = donor->bodyRotPrev;
				R.haveRotPrev = donor->haveRotPrev;
				R.asleep = donor->asleep;
				R.calm = donor->calm;
				R.sleeps = donor->sleeps;
				R.stillT = donor->stillT;              // [v32o]
				R.calmT = donor->calmT;
				R.uterusAtSleep = donor->uterusAtSleep;
				R.restFreezes = donor->restFreezes;
				R.mesFreed = donor->mesFreed;   // [v39]
				R.sleepPos = donor->sleepPos;   // [v34r]
				R.sleepRot = donor->sleepRot;
				R.sleepBody.clear();
				if (donor->asleep && donor->sleepBody.size() == donor->nodes.size()) {
					R.sleepBody.resize(R.nodes.size());
					for (int i = 0; i < static_cast<int>(R.nodes.size()); ++i) R.sleepBody[i] = donor->sleepBody[map[i]];
				} else {
					R.asleep = false;
				}
				R.carried = true;
				logger::info("[OrganRope] {} re-registered (cut re-applied): state carried over from the previous copy (age {:.1f}s, {}, dropped {:.2f}s ago)",
					R.name, R.age, R.asleep ? "asleep" : "awake", donorAgo);
				for (auto it = _droppedRopes.begin(); it != _droppedRopes.end(); ++it) {
					if (&it->r == donor) {
						_droppedRopes.erase(it);
						break;
					}
				}
				_ropes.push_back(std::move(R));
				return;
			}
		}
		// [v49h38] a split brought back by a save load: the loops start where they lay when the game was saved
		if (TakeCarry(R)) {
			_ropes.push_back(std::move(R));
			return;
		}
		int na = 0;
		for (auto& n : R.nodes) na += n.anchored ? 1 : 0;
		std::string tearStr;
		for (auto [tc, mul] : tears) tearStr += std::format(" {:.2f}x{:.1f}", tc, mul);
		logger::info("[OrganRope] {} registered: {} small + {} large intestine nodes, {} edges, {} anchors, {} LRA, mesentery tears at{}, torn colon:{}",
			R.name, si.size(), li.size(), R.edges.size(), na, R.lras.size(), tearStr, torn.empty() ? " none" : torn);
		if (!duoInfo.empty()) logger::info("[OrganRope] {} duodenum (hold within {:.1f} u of the bind position):{}", R.name, duoShift, duoInfo);
		_ropes.push_back(std::move(R));
	}

	std::atomic<std::uint64_t> g_ropeNs[5]{};
	std::atomic<std::uint64_t> g_solveNs[14]{};   // [v34h] inside the substeps, per solver (all ropes, all threads)
	std::array<double, 14> OrganChains::RopeSolverMs()
	{
		std::array<double, 14> out{};
		for (int i = 0; i < 14; ++i) {
			out[i] = static_cast<double>(g_solveNs[i].exchange(0, std::memory_order_relaxed)) / 1.0e6;
		}
		return out;
	}

	std::array<double, 5> OrganChains::RopeSectionMs()
	{
		std::array<double, 5> out{};
		for (int i = 0; i < 5; ++i) {
			out[i] = static_cast<double>(g_ropeNs[i].exchange(0, std::memory_order_relaxed)) / 1.0e6;
		}
		return out;
	}

	void OrganChains::TickRope(RopeSet& R, float a_dt)
	{
		// [12/04 v34c] where one rope's 5 ms go (game 09:3x: one awake rope = 5.1 ms of a frame): section timers, summed over all
		// ropes and threads, printed with [Perf]. 0 setup before the substeps, 1 substep start, 2 iterations, 3 rest of the
		// substep, 4 after the substeps.
		struct RopeProf
		{
			std::chrono::steady_clock::time_point last{ std::chrono::steady_clock::now() };
			int sec{ 0 };
			void to(int a_next)
			{
				const auto n = std::chrono::steady_clock::now();
				g_ropeNs[sec].fetch_add(static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(n - last).count()), std::memory_order_relaxed);
				last = n;
				sec = a_next;
			}
			~RopeProf() { to(sec); }
		} prof;
		struct SolveLap   // [v34h] per solver inside the substeps
		{
			std::chrono::steady_clock::time_point t{ std::chrono::steady_clock::now() };
			void go(int a_k)
			{
				const auto n = std::chrono::steady_clock::now();
				g_solveNs[a_k].fetch_add(static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(n - t).count()), std::memory_order_relaxed);
				t = n;
			}
		} sl;
		// [v7 11/29 21:20] user video + log (worst stretch x1.4..x3.0, wriggling on the floor, bowel through the buttocks / not spilling
		// from the lower half):
		//  * inertia transfer: 85 % of the body bone's own motion is carried over to every free node each tick (100 % on a jump
		//    > 25 u: the lower copy is placed after the cut) - the rope only feels what is left, so fast ragdoll falls / teleports no
		//    longer drag it apart
		//  * time-corrected Verlet (frame time varies); floor / cavity-wall contacts without rebound + friction; after every substep
		//    the velocity is clamped (220 u/s) and damped x0.7 on nodes touching something; anchors and mesentery roots sit inside
		//    the cavity wall (an anchor outside it made its neighbours fight the wall every substep); filtered floor; sleep; the
		//    drawn position is a low-pass of the solver's (tools/rope_sim7.py twin: fastest node 1670 -> 14..150 u/s, median 2..6)
		//  * cavity closed at the pelvic floor; evisceration push out of the opening at the split (intra-abdominal pressure),
		//    stronger and longer on loops whose mesentery tore
		const auto& cfg = Settings::Get();
		const float dt = std::min(a_dt, 1.0f / 20.0f);
		const float h = dt / kRopeSub;
		const RE::NiTransform bw = R.snap.on ? R.snap.bodyWorld : R.bodyBone->world;   // [v34d] the snapshot when stepped off the frame
		auto toWorld = [&](const RE::NiPoint3& p) { return Xf(bw, Xf(R.s2b, p)); };
		// [v34i perf] InvXf(R.s2b, InvXf(bw, x)) with the two transposes made once per step (bw and R.s2b do not change inside it)
		const RE::NiMatrix3 bwT = bw.rotate.Transpose(), s2bT = R.s2b.rotate.Transpose();
		const float bwS = bw.scale != 0.0f ? bw.scale : 1.0f, s2bS = R.s2b.scale != 0.0f ? R.s2b.scale : 1.0f;
		auto toBody = [&](const RE::NiPoint3& x) { return s2bT * ((bwT * (x - bw.translate) / bwS) - R.s2b.translate) / s2bS; };
		const RE::NiMatrix3 Rbw = bw.rotate * R.s2b.rotate;
		const int N = static_cast<int>(R.nodes.size());
		if (R.waitTicks > 0) {
			--R.waitTicks;
			for (auto& n : R.nodes) {
				n.x = toWorld(n.anchored ? n.anchorBody : n.bind);
				n.xp = n.x;
				n.xs = n.x;
			}
			R.bodyPrev = bw.translate;
			R.bodyRotPrev = bw.rotate;
			R.haveRotPrev = true;
		} else if (!R.started) {
			for (auto& n : R.nodes) {
				n.x = toWorld(n.bind);
				n.xp = n.x - RandUnit() * (U(0.0f, 12.0f) * h);
				n.xs = n.x;
			}
			R.bodyPrev = bw.translate;
			R.bodyRotPrev = bw.rotate;
			R.haveRotPrev = true;
			R.hPrev = h;
			R.started = true;
		}
		// [v49 test build] plan B (Settings bowelPlanB, user 12/07 20:20-20:59): where every loop of an attached (asleep) gut was drawn last
		// frame (in body space: the body's last place) - a loop let go this frame takes (now - then) as its speed, the body's own motion
		const bool planB = cfg.bowelPlanB;
		std::vector<RE::NiPoint3> attPrev;
		if (planB && R.asleep && R.sleepBody.size() == R.nodes.size()) {
			attPrev.reserve(R.nodes.size());
			for (auto& n : R.nodes) attPrev.push_back(n.x);
		}
		RE::NiMatrix3 bodyRd;   // this tick's body rotation (identity until measured) - the body's rigid motion field for plan B's relative damping
		const RE::NiPoint3 bodyP0 = R.bodyPrev;
		const RE::NiPoint3 bodyP1 = bw.translate;
		bool bodyTeleport = false;
		// inertia transfer / teleport shift. [v8] jitter-sized motions (ragdoll settling, <= 0.6 u / 1.5 deg per tick) carry the whole rigid
		// motion of the body bone - rotation included - to the free loops: v7 carried 85 % of the translation only, so every tiny
		// rock of a lying corpse moved the cavity wall / anchors through the loops (twin: lying, jitter 0.15 u / 0.3 deg -> 25 % asleep)
		bool wake = false;
		bool bodyStill = false;   // [v32o] this tick's body motion is in the rigid-carry range (a lying / settling corpse)
		bool restStill = false;   // [v32p] still enough for the rest freeze (Hollow.fBowelRestMove / fBowelRestTurn)
		{
			const RE::NiPoint3 d = bw.translate - R.bodyPrev;
			const float dl = d.Length();
			RE::NiMatrix3 Rd;   // identity
			float rotDeg = 0.0f;
			if (R.haveRotPrev) {
				Rd = bw.rotate * R.bodyRotPrev.Transpose();
				const float tr = std::clamp((Rd.entry[0][0] + Rd.entry[1][1] + Rd.entry[2][2] - 1.0f) * 0.5f, -1.0f, 1.0f);
				rotDeg = std::acos(tr) * 57.29578f;
			}
			// [v49 test build] plan B: a teleport is only a jump past fPlanBTeleport in one frame - a shout / a hard knock at a low frame rate
			// moved a body 25-60 u in a frame and was taken for a teleport (gut carried rigidly, never woken)
			const float tpD = planB ? std::max(25.0f, cfg.planBTeleport) : 25.0f;
			bodyRd = Rd;
			bodyTeleport = dl > tpD;
			// [v34r] user 21:02: 'stiff, then follows ~0.7 s late after a harder move'. The carry below moved every free loop rigidly with
			// the body on any tick under 0.6 u / 1.5 deg (36 u/s, 90 deg/s = every slow drag) - the spilled loops rode along like one block
			// - and teleported 85 % of faster moves into them. Loops still INSIDE the half are held by the cavity (moving with it is right
			// for them); loops OUTSIDE it (side 0 beyond the cut, 2 outside the skin) hang on the bowel alone: only corpse jitter
			// (<= fBowelSpillCarryMove / Turn, twin 0.15 u / 0.3 deg) is still carried, fading out to none at 0.6 u / 1.5 deg.
			// [v34r b] 21:20 test: with no carry during the split itself the falling halves peaked at stretch x2.1-x4.0 within +1..+3 s
			// (v34q x1.58, v34p x2.14; recovered to x1.00 at once) - the spill phase (push to 3 s, torn push to 4 s) keeps the old carry
			const bool spillFreeNow = cfg.bowelSpillFree && R.age >= cfg.bowelSpillFreeAfter;
			auto spilled = [&](const RopeNode& a_n) { return spillFreeNow && (a_n.side == 0 || a_n.side == 2); };
			if (dl <= 0.6f && rotDeg <= 1.5f) {
				float fOut = 1.0f;
				if (spillFreeNow) {
					const float m0 = std::clamp(cfg.bowelSpillCarryMove, 0.0f, 0.59f), t0 = std::clamp(cfg.bowelSpillCarryTurn, 0.0f, 1.49f);
					const float a = dl <= m0 ? 0.0f : (dl - m0) / (0.6f - m0);
					const float b = rotDeg <= t0 ? 0.0f : (rotDeg - t0) / (1.5f - t0);
					fOut = 1.0f - std::clamp(std::max(a, b), 0.0f, 1.0f);
				}
				for (auto& n : R.nodes) {
					if (n.anchored) continue;
					const RE::NiPoint3 cx = Rd * (n.x - R.bodyPrev) + bw.translate;
					const RE::NiPoint3 cp = Rd * (n.xp - R.bodyPrev) + bw.translate;
					const RE::NiPoint3 cs = Rd * (n.xs - R.bodyPrev) + bw.translate;
					if (spilled(n) && fOut < 1.0f) {   // same share for position and last position: no speed is made up
						n.x += (cx - n.x) * fOut;
						n.xp += (cp - n.xp) * fOut;
						n.xs += (cs - n.xs) * fOut;
					} else {
						n.x = cx;
						n.xp = cp;
						n.xs = cs;
					}
				}
			} else {
				const float k = dl > tpD ? 1.0f : 0.85f;
				for (auto& n : R.nodes) {
					if (n.anchored) continue;
					if (dl <= tpD && spilled(n)) continue;   // [v34r] outside loops keep their own motion (a teleport still keeps the pose)
					n.x += d * k;
					n.xp += d * k;
				}
			}
			// woken by a push / hit / drag: > 0.6 u or > 1.5 deg in one tick (~36 u/s, ~90 deg/s at 60 fps); a teleport (> 25 u) keeps the pose
			wake = (dl > 0.6f && dl <= 25.0f) || rotDeg > 1.5f;
			bodyStill = dl <= 0.6f && rotDeg <= 1.5f;
			restStill = dl <= cfg.bowelRestMove && rotDeg <= cfg.bowelRestTurn;
			if (planB) {
				// [v49 test build] plan B: the body's NET speed over the last ~0.1 s (u/s, deg/s): the same at 60 or 200 fps, and a lying corpse's
				// jitter (+-0.15 u / 0.3 deg a tick, back and forth) adds up to ~nothing - the per-tick test read that jitter as 9-30 u/s
				if (bodyTeleport) R.bHist.clear();
				R.bHist.push_back({ R.age, bw.translate, bw.rotate });
				while (R.bHist.size() > 2 && R.bHist[1].t <= R.age - 0.1f) R.bHist.pop_front();
				const auto& o = R.bHist.front();
				const float span = R.age - o.t;
				float lin = 0.0f, ang = 0.0f;
				if (span > 1e-3f) {
					lin = bw.translate.GetDistance(o.p) / span;
					const RE::NiMatrix3 Rn = bw.rotate * o.r.Transpose();
					const float trn = std::clamp((Rn.entry[0][0] + Rn.entry[1][1] + Rn.entry[2][2] - 1.0f) * 0.5f, -1.0f, 1.0f);
					ang = std::acos(trn) * 57.29578f / span;
				}
				R.bLin = lin;
				R.bAng = ang;
				// let go: the body moves faster than fPlanBWakeSpeed / fPlanBWakeTurn, or one hard knock (> 2 u in one frame)
				wake = !bodyTeleport && (lin > cfg.planBWakeSpeed || ang > cfg.planBWakeTurn || dl > 2.0f);
				restStill = !bodyTeleport && lin < cfg.planBStillSpeed && ang < cfg.planBStillTurn;
			}
			R.lastBodyMove = dl;
			R.bodyPrev = bw.translate;
			R.bodyRotPrev = bw.rotate;
			R.haveRotPrev = true;
		}
		float floorRaw = 1e9f;
		if (R.snap.on) {
			for (float z : R.snap.floorZ) floorRaw = std::min(floorRaw, z - kFloorAboveSpine);
			for (std::size_t i = 0; i < R.limbFloor.size() && i < R.snap.limbZ.size(); ++i) floorRaw = std::min(floorRaw, R.snap.limbZ[i] - R.limbFloor[i].second);
		} else {
			for (auto& b : R.floorBones) {
				if (b) floorRaw = std::min(floorRaw, b->world.translate.z - kFloorAboveSpine);
			}
			for (auto& [b, off] : R.limbFloor) {   // [v8b] standing / kneeling halves: feet / hands / head reach the ground, not the trunk
				if (b && b->parent) floorRaw = std::min(floorRaw, b->world.translate.z - off);
			}
		}
		if (cfg.organRayFloor && R.groundOk) floorRaw = R.groundZ;   // [v49h4] the real ground (RopeGround), the bones only without a hit
		if (R.floorF < -1e8f || std::abs(floorRaw - R.floorF) > 30.0f) {
			R.floorF = floorRaw;
		} else {
			R.floorF += (floorRaw - R.floorF) * 0.15f;   // ragdoll bones jitter: the floor must not
		}
		float floorZ = R.floorF;
		for (auto& n : R.nodes) {   // [v8b] the ground is never above the bowel's own attachments (they sit inside the body)
			if (n.anchored) floorZ = std::min(floorZ, toWorld(n.anchorBody).z - n.r);
		}
		// [12/01 23:20] user 23:07 idea 2 - anatomy: the gravid uterus pushes the small intestine and the omentum up and aside; once it
		// empties and contracts (right after a birth ~1 kg, fundus between the symphysis and the navel) the loops fall back into the room
		// it leaves - the abdominal cavity has no empty space. Lower half only: the loops still inside lie ON the uterus (no longer
		// through it) once it has started to contract, and sink toward it with fBowelSettle x (how far it has contracted); the small
		// intestine (mobile on its 15-20 cm mesentery) fully, the colon (mostly retroperitoneal) at 35 %.
		Geo::UterusShape us;
		bool uContact = false;
		float settleW = 0.0f;
		bool uWake = false;
		bool uEvac = false;
		bool uLane = false;   // [v32e] uterus in front of the lane line, the loops behind it
		bool uKnown = false;  // [v32o]
		if (!R.upper && (cfg.bowelUterusContact || cfg.bowelSettle > 0.0f || cfg.bowelUterusEvac)) {
			auto getUterus = [&]() {
				if (R.snap.on) {
					if (R.snap.haveUterus && R.snap.us) {
						us = *R.snap.us;
						return true;
					}
					return false;
				}
				auto ua = R.actor.get();
				return ua && Geo::GetUterusShape(ua->GetFormID(), us);
			};
			if (getUterus()) {
				const float sMin = std::clamp(cfg.uterusContractMin, 0.3f, 0.99f);
				// [12/01 23:50] follow-wall mode: the uterus fills the belly whatever its size - the loops sink as the contents leave
				const float gone = cfg.uterusFollowWall ? (1.0f - us.fillFrac) : std::clamp((1.0f - us.sMinSeen) / (1.0f - sMin), 0.0f, 1.0f);
				settleW = cfg.bowelSettle > 0.0f ? std::clamp(gone, 0.0f, 1.0f) : 0.0f;
				uContact = cfg.bowelUterusContact && (us.sMinSeen < 0.97f || us.fillFrac < 0.97f);
				uEvac = cfg.bowelUterusEvac && R.hasPlane;
				uLane = cfg.bowelUterusLane && R.hasPlane;
				// [v37] after the spill the evacuation push is gone (bowelPushSpillOnly): a shrinking uterus no longer moves any loop, so it no
				// longer keeps the rope awake either
				const bool evacLive = uEvac && (!cfg.bowelPushSpillOnly || R.age < std::max(8.0f, cfg.bowelLowerPressEnd));
				uWake = (uContact || evacLive || settleW > 0.0f) && std::abs(us.sz - R.uterusS) > 0.01f;   // the uterus is still moving: no sleep
				// [v32o] a frozen rope wakes for the uterus only once it changed by fBowelUterusWake since the freeze (it shrinks the whole
				// time the contents drain - 0.01 a tick kept the lower rope awake and wriggling for 40 s)
				if (cfg.bowelRestFreeze && cfg.bowelUterusWake > 0.0f && R.asleep) {
					uWake = (uContact || evacLive || settleW > 0.0f) && R.uterusAtSleep > 0.0f && std::abs(us.sz - R.uterusAtSleep) > cfg.bowelUterusWake;
				}
				R.uterusS = us.sz;
				uKnown = true;
			}
		}
		// [v34r] net wake: a slow drag (every tick under 0.6 u / 1.5 deg) never woke an asleep rope - it rode along frozen in body space
		// until one tick passed the limit. Woken too once the body is fBowelWakeNet / fBowelWakeNetTurn away from where it fell asleep
		// (jitter of a lying corpse does not add up to that).
		bool wakeNet = false;
		if (R.asleep && !planB && (cfg.bowelWakeNet > 0.0f || cfg.bowelWakeNetTurn > 0.0f)) {   // [v49] plan B: a pile creeping never lets go
			const float far = bw.translate.GetDistance(R.sleepPos);
			const RE::NiMatrix3 Rn = bw.rotate * R.sleepRot.Transpose();
			const float tr = std::clamp((Rn.entry[0][0] + Rn.entry[1][1] + Rn.entry[2][2] - 1.0f) * 0.5f, -1.0f, 1.0f);
			const float turn = std::acos(tr) * 57.29578f;
			wakeNet = (cfg.bowelWakeNet > 0.0f && far > cfg.bowelWakeNet && far <= 25.0f) || (cfg.bowelWakeNetTurn > 0.0f && turn > cfg.bowelWakeNetTurn);
			if (wakeNet && R.wakes < 20) {
				logger::info("[OrganRope] {} +{:.1f}s: woken by a slow move ({:.2f} u / {:.1f} deg from where it fell asleep, {:.2f} u this tick)", R.name, R.age, far, turn, R.lastBodyMove);
			}
		}
		// [v49 test build] plan B: a loop let go starts with the speed its attached place had this frame (the body's motion) - before,
		// x = xp made it start from rest and the strong touch damping kept it there: the body went, the gut was dragged after it
		auto letGo = [&](const char* a_why) {
			if (!planB || attPrev.size() != R.nodes.size() || R.sleepBody.size() != R.nodes.size()) return;
			const float inv = 1.0f / std::max(a_dt, 1e-4f);
			const float vcap = std::max(0.0f, cfg.planBInheritMax);
			float vSum = 0.0f;
			int cnt = 0;
			for (int i = 0; i < N; ++i) {
				auto& n = R.nodes[i];
				if (n.anchored) continue;
				const RE::NiPoint3 now = toWorld(R.sleepBody[i]);
				RE::NiPoint3 v = (now - attPrev[i]) * inv;
				if (now.GetDistance(attPrev[i]) > 25.0f) v = RE::NiPoint3{};   // a stale last place (carried-over set): no speed made up
				const float vl = v.Length();
				if (vl > vcap && vl > 0.0f) v *= vcap / vl;
				n.x = now;
				n.xp = now - v * h;
				n.xs = now;
				vSum += v.Length();
				++cnt;
			}
			R.hPrev = h;
			++R.planBLetGo;
			if (R.planBLetGo <= 20) {
				logger::info("[OrganRope] {} +{:.1f}s: plan B let go ({}) - body {:.0f} u/s, {:.0f} deg/s; loops start at {:.0f} u/s (the body's own motion)", R.name, R.age,
					a_why, R.bLin, R.bAng, cnt ? vSum / cnt : 0.0f);
			}
		};
		if (R.asleep && (wake || wakeNet || uWake || !cfg.organPhysics || R.sleepBody.size() != R.nodes.size())) {
			R.asleep = false;
			letGo(wake ? "body moved" : (uWake ? "uterus" : "settings / re-applied"));
			R.calm = 0.0f;
			R.stall = 0.0f;
			R.stillT = 0.0f;
			++R.wakes;
			if (R.restFreezes > 0 && R.wakes <= 20) {
				logger::info("[OrganRope] {} +{:.1f}s: woken ({}) - moves freely until it lies still again", R.name, R.age,
					wake ? std::format("body moved {:.2f} u / turned this tick", R.lastBodyMove) : uWake ? std::format("uterus x{:.2f} -> x{:.2f}", R.uterusAtSleep, us.sz) : "settings / re-applied");
			}
		}
		// [v32o] still time of the body (rigid-carry range every tick), the base of the rest freeze below
		// [v32p] user 22:32: dragging the upper half (22:28) moved it <= 0.6 u a tick, counted as still: the loops froze mid-swing (p95 35 u/s,
		// stretch x1.33) and rode into the wall with it. Now only a body this still counts, and never one the player holds.
		bool held = R.snap.on && R.snap.held;
		if (auto* pc = R.snap.on ? nullptr : RE::PlayerCharacter::GetSingleton()) {
			auto g = pc->GetGrabbedRef();
			auto me = R.actor.get();
			held = g && me && g.get() == me.get();
		}
		if (held && R.asleep) {
			R.asleep = false;
			letGo("grabbed by the player");
			R.calm = 0.0f;
			R.stall = 0.0f;
			++R.wakes;
			if (R.wakes <= 20) logger::info("[OrganRope] {} +{:.1f}s: woken (grabbed by the player)", R.name, R.age);
		}
		R.stillT = (restStill && !wake && !held) ? R.stillT + a_dt : 0.0f;
		if (R.asleep) {
			for (int i = 0; i < N; ++i) {
				auto& n = R.nodes[i];
				n.x = n.anchored ? toWorld(n.anchorBody) : toWorld(R.sleepBody[i]);
				n.xp = n.x;
				n.xs = n.x;
			}
		}
		const bool physics = cfg.organPhysics && R.started && R.waitTicks == 0 && !R.asleep;
		const float hr = R.hPrev > 0.0f ? h / R.hPrev : 1.0f;
		if (physics) R.hPrev = h;
		const RE::NiPoint3 pN = R.hasPlane ? Rbw * R.planeN : RE::NiPoint3{};
		const RE::NiPoint3 outward = pN * -R.keepSign;      // out of the half through the opening (world)
		// evisceration push out of the opening at the split (all loops near the cut; the torn-mesentery loops harder and longer)
		// [v8c 11/29 23:30] user: on a lying half the bowel stayed as a clump in the opening. The push ended after 1.5 s while the
		// ragdoll was still falling (halves settle in ~2-3 s, log +2..+3 s) and only reached 14 u deep (cut z ~87 -> pelvic floor 66 =
		// ~21 u): now 3 s / whole cavity depth, so the loops are still pressed out once the half lies still
		const float push = R.age < 3.0f ? 1200.0f * (1.0f - R.age / 3.0f) : 0.0f;
		const float pushTear = R.age < 4.0f ? 2200.0f * (1.0f - R.age / 4.0f) : 0.0f;
		constexpr float kPushDepth = 21.0f;
		// [v9 11/30 06:40] user: more small intestine must come out, the colon about as now. Anatomy: the small intestine is
		// intraperitoneal on a 15-20 cm mesentery (mobile), the ascending / descending colon retroperitoneal (fixed) -> the
		// small-intestine loops get a 1.6x push and afterwards a weak lasting pressure (falls 350 -> 0 u/s^2 from 3 s to 8 s)
		// so loops left inside after the ragdoll settled still slide out; the colon keeps the v8c push.
		constexpr float kSiPushMul = 1.6f;
		// [v32q] lower half (user 22:44 'more of the small / large intestine should flow out, the drape stays'): the pressure lasts to
		// Hollow.fBowelLowerPressEnd, Hollow.fBowelLowerPressMul stronger, and presses the colon too (x Hollow.fBowelLowerColonPush)
		const float pressEnd = R.upper ? 8.0f : std::max(8.0f, cfg.bowelLowerPressEnd);
		const float pressMul = R.upper ? 1.0f : std::clamp(cfg.bowelLowerPressMul, 0.0f, 4.0f);
		const float siPress = (R.age >= 3.0f && R.age < pressEnd) ? 350.0f * pressMul * (1.0f - (R.age - 3.0f) / (pressEnd - 3.0f)) : 0.0f;
		const float liPushMul = R.upper ? 1.0f : std::clamp(cfg.bowelLowerColonPush, 0.0f, 4.0f);
		auto w = [&](int i) { return R.nodes[i].anchored ? 0.0f : 1.0f; };
		// [v37] the lane / uterus pushes belong to the spill: they fade out with it, after it only gravity moves the loops (see Settings.h
		// bowelPushSpillOnly - a lasting push that switches on and off with where a loop is keeps pumping energy into a still body)
		const float pushFade = !cfg.bowelPushSpillOnly ? 1.0f : (R.age < pressEnd ? 1.0f - R.age / pressEnd : 0.0f);
		const bool laneWall = uLane && cfg.bowelLaneWall;
		// [v32o] the spill is over and the body lies still: the loops lose their speed fast (strong damping while the still time runs up
		// to the freeze) - a body that moves keeps the normal damping (natural fall / swing when picked up or knocked over)
		const float restAfter = R.upper ? cfg.bowelRestAfter : std::max(cfg.bowelRestAfter, cfg.bowelLowerPressEnd);   // [v32q] after the lower pressure
		R.calmT = ((cfg.bowelRestFreeze || planB) && R.age >= restAfter && R.stillT > 0.0f && !R.asleep) ? R.calmT + a_dt : 0.0f;   // [v49] plan B: calm before attaching
		// [v49 test build] plan B: while the body moves (held, knocked, thrown), contact damping and the speed clamp act on the loops' speed
		// RELATIVE to the body - a loop that rides along keeps riding; only its motion against the body / the others is damped
		const bool relDamp = planB && cfg.planBRelDamp && !bodyTeleport && (held || R.bLin > 0.5f * cfg.planBWakeSpeed || R.bAng > 0.5f * cfg.planBWakeTurn);
		// [v49h4 12/08] user 12:05 (video: the loops hanging out of a held / dragged half came along "a little stiff"). Log 11:52:40-47
		// (half held, a line per ~60 ticks): the outside loops at 45-152 u/s against the body's 106-133 u/s - they rode with the body
		// as one block. Cause: a touching outside loop lost half its speed RELATIVE TO THE BODY every substep (0.5^240 per second at
		// 60 fps) and every loop 1.5 % of its world speed every substep (0.985^240 = 2.7 % kept after 1 s: a swing died in ~0.3 s).
		// Wet bowel slides on wet bowel almost without friction (Sliker et al., IEEE TBME 2020: 0.0004-0.018 on small intestine).
		// While the body moves (relDamp), a loop OUTSIDE the half (side 0 / 2) keeps fPlanBMoveDampKeep of its world speed after 1 s
		// and fPlanBMoveTouchKeep of its speed against the body on contact - per second, so the same at any frame rate. Loops inside
		// the half and every loop of a still body: exactly as before.
		const bool moveSoft = relDamp && cfg.planBMoveSoft;
		const float softDampSub = moveSoft ? std::pow(std::clamp(cfg.planBMoveDampKeep, 0.001f, 1.0f), h) : kRopeDamp;
		const float softTouchSub = moveSoft ? std::pow(std::clamp(cfg.planBMoveTouchKeep, 0.001f, 1.0f), h) : 0.5f;
		const float hOverDt = h / std::max(a_dt, 1e-4f);
		const float calmK = R.calmT > 0.0f ? std::clamp(cfg.bowelCalmDamp, 0.5f, 1.0f) / kRopeDamp : 1.0f;
		std::vector<RE::NiPoint3> bndPrev, bndYield;
		const bool tetherYield = cfg.bowelTetherYield && cfg.bowelInelastic;
		// [v43o 12/06 09:30] user: "with FILL HER UP full the large / small intestine shook enormously". Fight meter 09:26 (sagittal,
		// FHU full, left half FF002600): after the v43l tether yield the tethers are down to 0.05 u, but edges 0.24 / bends 0.16 /
		// contacts 0.08 / wall 0.19 u per node per substep still cancel 96-97 % (net 0.02-0.03 of 0.75-0.87); 'edges <-> contacts by node:
		// LI_005 34 %, LI_014 21 %, LI_016 15 %', 'edges <-> wall: cut face + rounded rim 0.066, inner wall 0.083', status AWAKE p95
		// 25.7 u/s at +10 s and LI_014 still at +131 s. The same fight as the tethers had: a segment (edge / bend) pulls a loop straight
		// back into the wall or the neighbouring loop that has just pushed it out, every iteration. A wall cannot be pulled into, so the
		// share of a segment's correction that points into the boundary push this node got (bndYield) is not taken by it - the other
		// end of the segment moves by it instead (the segment's length still converges); if that end is held too, the rest is left -
		// up to fBowelEdgeYieldStretch, beyond which the segment wins again (no gaps in the gut).
		const bool edgeYield = cfg.bowelEdgeYield && tetherYield;
		const float edgeYieldMax = std::max(1.0f, cfg.bowelEdgeYieldStretch);
		auto pairYield = [&](int a_i, int a_j, RE::NiPoint3& a_di, RE::NiPoint3& a_dj) {
			if (bndYield.empty()) return;
			auto block = [&](int k, RE::NiPoint3& dk, RE::NiPoint3& dOther) {
				if (static_cast<std::size_t>(k) >= bndYield.size()) return;
				const float bl = bndYield[k].Length();
				if (bl < 1e-4f) return;
				const RE::NiPoint3 nn = bndYield[k] / bl;
				const float dn = dk * nn;
				if (dn >= 0.0f) return;
				const RE::NiPoint3 r = nn * dn;   // the part into the boundary
				dk -= r;
				dOther -= r;                     // the other end takes it (same change of the segment)
			};
			block(a_i, a_di, a_dj);
			block(a_j, a_dj, a_di);              // the other end held too: what it cannot take is dropped
		};
		auto solveEdges = [&]() {
			for (auto& e : R.edges) {
				auto& A = R.nodes[e.a];
				auto& B = R.nodes[e.b];
				const RE::NiPoint3 d = B.x - A.x;
				const float l = d.Length();
				const float wa = w(e.a), wb = w(e.b);
				if (l < 1e-6f || wa + wb == 0.0f) continue;
				const float c = (l - e.rest) / l / (wa + wb);
				RE::NiPoint3 dA = d * (c * wa), dB = d * (-c * wb);
				if (edgeYield && l < e.rest * edgeYieldMax) {
					pairYield(static_cast<int>(e.a), static_cast<int>(e.b), dA, dB);
					if (wa == 0.0f) dA = RE::NiPoint3{};
					if (wb == 0.0f) dB = RE::NiPoint3{};
				}
				A.x += dA;
				B.x += dB;
			}
		};
		auto solveBends = [&]() {
			for (auto& b : R.bends) {
				auto& A = R.nodes[b.a];
				auto& C = R.nodes[b.c];
				const RE::NiPoint3 d = C.x - A.x;
				const float l = d.Length();
				const float wa = w(b.a), wc = w(b.c);
				if (l >= b.minD || l < 1e-6f || wa + wc == 0.0f) continue;
				const float c = (l - b.minD) / l / (wa + wc);
				RE::NiPoint3 dA = d * (c * wa), dC = d * (-c * wc);
				if (edgeYield) {
					pairYield(static_cast<int>(b.a), static_cast<int>(b.c), dA, dC);
					if (wa == 0.0f) dA = RE::NiPoint3{};
					if (wc == 0.0f) dC = RE::NiPoint3{};
				}
				A.x += dA;
				C.x += dC;
			}
		};
		// [v33e] test 06:10 (cut face solid): the upper half fell asleep by itself at +6 s, the lower half kept creeping (3-35 u/s) with
		// edges <-> wall (0.15 u per node per substep) and tethers <-> wall (0.04) as the only fights left: a loop draped OUTSIDE the skin
		// was pulled by its mesentery / gut-length limit in a straight line to its anchor INSIDE the body - straight through the flesh the
		// wall keeps it out of. The mesentery of a loop hanging over the cut runs over the rim: for an outside loop with its anchor
		// inside, the length is measured along anchor -> rim edge -> loop, and the loop is pulled toward the rim edge, not into the body.
		auto rimPointW = [&](const RE::NiPoint3& a_x, RE::NiPoint3& a_rim) {
			const auto& W = R.wall;
			if (!W.ok || W.skin.empty()) return false;
			const RE::NiPoint3 rel = toBody(a_x) - W.c0;
			const RE::NiPoint3 rr = rel - W.out * (rel * W.out);
			const float rl = rr.Length();
			if (rl < 1e-3f) return false;
			const float rTh = std::max(0.5f, WallAt(W.skin[0], std::atan2(rr * W.w, rr * W.u)));
			a_rim = toWorld(W.c0 + rr * (rTh / rl) + W.out * 0.5f);
			return true;
		};
		auto limitPath = [&](RopeNode& n, const RE::NiPoint3& a, float L, bool overRim) {
			RE::NiPoint3 rim;
			if (overRim && rimPointW(n.x, rim)) {
				const float toRim = rim.GetDistance(a);
				const RE::NiPoint3 d = n.x - rim;
				const float l = d.Length();
				const float left = std::max(0.0f, L - toRim);
				if (l > left && l > 1e-4f) n.x = rim + d * (left / l);
				return;
			}
			const RE::NiPoint3 d = n.x - a;
			const float l = d.Length();
			if (l > L) n.x = a + d * (L / l);
		};
		std::vector<RE::NiPoint3> tethRootW;   // [v34i]
		// [v43l] user 00:56 (sagittal, FHU full: one half's loops wriggled for 90 s). Fight meter 00:48: right half 'tethers <-> wall /
		// cup / rim-lift 0.216 u per node per substep', colon nodes LI_005 / LI_006 at 105-160 u/s for 30 s, left LI_014 the same
		// (edges / contacts <-> cut face + inner wall); 98 % of all constraint motion cancelling. The grown stomach + gravid uterus take
		// their part of the cut face / cavity (the wall), the colon's attachments still pull its loops straight back into it every
		// iteration, the wall throws them out again. A distance limit (mesentery tether, long-range attachment) now never pulls a
		// loop back against what a boundary pushed it by in this or the last substep (the boundary wins; Mueller et al. 2007 PBD:
		// collision constraints after the others) - the loop rests on the wall instead of being tugged through it.
		auto yieldToWall = [&](RopeNode& n, const RE::NiPoint3& a_before) {
			if (!tetherYield || bndYield.empty()) return;
			const std::size_t i = static_cast<std::size_t>(&n - R.nodes.data());
			if (i >= bndYield.size()) return;
			const float dl = bndYield[i].Length();
			if (dl < 1e-4f) return;
			const RE::NiPoint3 nn = bndYield[i] / dl;
			const float dn = (n.x - a_before) * nn;
			if (dn < 0.0f) n.x -= nn * dn;   // the pull back into the boundary is taken out; along it the limit still holds
		};
		auto solveTethers = [&]() {
			const bool rimPath = cfg.bowelTetherOverRim && R.wall.ok;
			// long range attachments (never further from an anchor than along the gut)
			// [v39] straight line (Hollow.bBowelLraStraight): the straight distance to an anchor is never more than the gut length
			// between them, so with every edge at its length this limit is always met - it can only stop stretching, never fight the
			// edges. The over-rim path (v33e) was shorter than the gut can reach and switched on / off with the loop's side.
			const bool lraRim = rimPath && !cfg.bowelLraStraight;
			for (auto& L : R.lras) {
				auto& n = R.nodes[L.j];
				const RE::NiPoint3 b0 = n.x;
				limitPath(n, R.nodes[L.a].x, L.d, lraRim && n.side == 2 && R.nodes[L.a].side != 2);
				yieldToWall(n, b0);
			}
			// mesentery (its root lies inside the body)
			// [v34i perf] a root's world position depends only on bw / R.s2b, fixed for the whole step: made once, not 56 times
			if (tethRootW.size() != R.teths.size()) {
				tethRootW.resize(R.teths.size());
				for (std::size_t k = 0; k < R.teths.size(); ++k) tethRootW[k] = toWorld(R.teths[k].rootBody);
			}
			for (std::size_t k = 0; k < R.teths.size(); ++k) {
				const auto& T = R.teths[k];
				auto& n = R.nodes[T.j];
				if (n.anchored) continue;
				if (n.mesFree) continue;   // [v39] spilled: hangs on the gut alone
				const RE::NiPoint3 b0 = n.x;
				limitPath(n, tethRootW[k], T.L, rimPath && n.side == 2);
				yieldToWall(n, b0);
			}
		};
		// contacts: pure position projections (v8: no xp edits inside the solve - velocity is derived after it, Mueller et al. 2007)
		auto solveFloor = [&]() {
			for (auto& n : R.nodes) {
				if (n.anchored || n.x.z >= floorZ + n.r) continue;
				n.x.z = floorZ + n.r;
				n.touch = true;
			}
		};
		// [11/30 15:50 perf, user: frame cost] [Perf] log: organ ropes 4.5 ms of main-thread time per tick with ONE split (168 nodes, the
		// all-pairs loop contact ran 4 substeps x 14 iterations = 56 x 14 000 pair tests). Broad phase once per substep: the pairs
		// closer than contact + kLoopMargin (a node moves <= 220 u/s * h ~ 0.9 u per substep) - the 14 iterations test only those.
		constexpr float kLoopMargin = 2.5f;
		static thread_local std::vector<std::pair<int, int>> loopCand;
		// [v33c] fight meter 05:44 (one boundary): with the body still the only fight left was edges <-> contacts (0.05 u per node per
		// substep, lower half crept at 5-8 u/s and never slept). The contact exclusion only knew the chain's next / prev: the edge between
		// the terminal ileum and the caecum (r 0.75 + 1.9) was not excluded - its contact (min 2.75 u) and its edge (rest = bind distance)
		// can never both hold. Excluded now: every pair within 2 hops on the EDGE GRAPH (what PBD rope contact filters use).
		if (R.near2.size() != R.nodes.size()) {
			std::vector<std::vector<int>> adj(R.nodes.size());
			for (const auto& e : R.edges) {
				adj[e.a].push_back(e.b);
				adj[e.b].push_back(e.a);
			}
			R.near2.assign(R.nodes.size(), {});
			for (std::size_t i = 0; i < R.nodes.size(); ++i) {
				for (int a : adj[i]) {
					R.near2[i].push_back(a);
					for (int b : adj[a]) if (b != static_cast<int>(i)) R.near2[i].push_back(b);
				}
			}
		}
		auto isNear = [&](int i, int j) {
			if (!cfg.bowelContactGraphSkip) {
				const auto& A = R.nodes[i];
				return j == A.next || j == A.prev || (A.next >= 0 && j == R.nodes[A.next].next) || (A.prev >= 0 && j == R.nodes[A.prev].prev);
			}
			for (int k : R.near2[i]) if (k == j) return true;
			return false;
		};
		// [v33c] one-time check: pairs the contacts keep apart further than they rest in the model's own pose (bind)
		if (!R.restChecked) {
			R.restChecked = true;
			int bad = 0;
			std::vector<std::tuple<float, int, int>> worst;
			for (int i = 0; i < N; ++i) {
				for (int j = i + 1; j < N; ++j) {
					if (isNear(i, j)) continue;
					const float mn = R.nodes[i].r + R.nodes[j].r + 0.1f;
					const float d = R.nodes[i].bind.GetDistance(R.nodes[j].bind);
					if (d < mn) {
						++bad;
						worst.emplace_back(d - mn, i, j);
					}
				}
			}
			std::sort(worst.begin(), worst.end());
			std::string ws;
			for (std::size_t q = 0; q < worst.size() && q < 8; ++q) {
				ws += std::format("{}{}-{} {:.2f}/{:.2f}", q ? ", " : "", R.nodes[std::get<1>(worst[q])].name, R.nodes[std::get<2>(worst[q])].name,
					std::get<0>(worst[q]) + R.nodes[std::get<1>(worst[q])].r + R.nodes[std::get<2>(worst[q])].r + 0.1f,
					R.nodes[std::get<1>(worst[q])].r + R.nodes[std::get<2>(worst[q])].r + 0.1f);
			}
			logger::info("[OrganFight] {} rest pose check: {} contact pairs (not edge neighbours) rest closer than the contact keeps them{}{}",
				R.name, bad, bad ? " - worst (bind / contact min, u): " : "", ws);
		}
		auto gatherLoops = [&]() {
			loopCand.clear();
			for (int i = 0; i < N; ++i) {
				auto& A = R.nodes[i];
				for (int j = i + 1; j < N; ++j) {
					auto& B = R.nodes[j];
					const float mn = A.r + B.r + 0.1f + kLoopMargin;
					// [v34i perf] the cheap distance test first, the edge-graph test only for the close pairs (same pairs, same order)
					if ((B.x - A.x).SqrLength() < mn * mn && !isNear(i, j)) loopCand.emplace_back(i, j);
				}
			}
		};
		auto solveLoops = [&]() {   // loops push each other apart (not the direct / second neighbours)
			for (const auto& [i, j] : loopCand) {
				auto& A = R.nodes[i];
				{
					auto& B = R.nodes[j];
					const float mn = A.r + B.r + 0.1f;
					const RE::NiPoint3 d = B.x - A.x;
					const float l2 = d.SqrLength();
					if (l2 >= mn * mn || l2 < 1e-10f) continue;
					const float l = std::sqrt(l2);
					const float wa = w(i), wb = w(j);
					if (wa + wb == 0.0f) continue;
					const RE::NiPoint3 c = d * ((mn - l) / l / (wa + wb));
					A.x -= c * wa;
					B.x += c * wb;
					A.touch = B.touch = true;
				}
			}
		};
		auto solveCavity = [&]() {   // inside the half: trunk cavity incl. the pelvic floor; not right at the opening (no flicker)
			if (!R.hasPlane) return;
			for (auto& n : R.nodes) {
				if (n.anchored) continue;
				RE::NiPoint3 q = toBody(n.x);
				// [v8c 11/29 23:40] log (fastest-node lines): the trembling loop was always 0.3..2.5 u inside the opening and touching -
				// it crossed the old on/off threshold (1.5 u) where the cavity wall switched on at full size and threw it in. The wall
				// now closes in gradually: wide open at the cut, the real cavity from 4 u inward (continuous -> no snap).
				const float dIn = (q - R.planeO) * R.planeN * R.keepSign;
				if (dIn <= 0.0f) continue;
				// [v33b] fight meter 05:35 (body still, rest freeze off): 84-92 % of all constraint motion cancelled out; the biggest pair was
				// cavity <-> wall (upper half 1.0-1.5 u per node per substep, mean speed 114-146 u/s). Two boundaries for one body: this
				// analytic cavity pulled loops lying OUTSIDE the skin (side 2, below the cut plane) back in while the measured wall pushed
				// them out, and inside the measured rings its ellipse disagreed with the measured inner wall. One boundary now: the wall
				// rules where it was measured and everything outside the skin; this table only past the measured rings.
				bool radial = true;
				if (cfg.bowelOneBoundary && R.wall.ok && R.wall.q.size() >= 2) {
					if (n.side == 2) continue;   // outside the skin: the wall's outer side only (no pelvic floor / ellipse out there)
					const float dw = (R.wall.c0 - q) * R.wall.out;
					if (dw / std::max(1.0f, R.wall.depth) <= R.wall.q.back()) radial = false;   // measured inner wall covers it
				}
				const float open = std::clamp(1.0f - dIn / 4.0f, 0.0f, 1.0f);
				const float widen = 1.0f + 3.0f * open * open;
				bool moved = false;
				const float zMin = kPelvicFloor + n.r, zMax = 112.0f - n.r;
				if (q.z < zMin) { q.z = zMin; moved = true; }
				if (q.z > zMax) { q.z = zMax; moved = true; }
				float X, y0, y1;
				CavityAt(q.z, X, y0, y1);
				X = std::max(0.3f, X - n.r - 0.4f) * widen;
				y0 += n.r + 0.4f;
				y1 -= n.r + 0.4f;
				const float yc = (y0 + y1) * 0.5f, Y = std::max(0.3f, (y1 - y0) * 0.5f) * widen;
				const float e = std::sqrt((q.x / X) * (q.x / X) + ((q.y - yc) / Y) * ((q.y - yc) / Y));
				if (radial && e > 1.0f) {
					q.x /= e;
					q.y = yc + (q.y - yc) / e;
					moved = true;
				}
				if (moved) {
					n.x = toWorld(q);
					n.touch = true;
				}
			}
		};
		// [v11 11/30] the half's own wall, two-sided (user photo 08:22: loops through the lower half's skin right beside the cut - the
		// graded cavity opens up to x4 in the first 4 u - and on the flank; spilled loops lying along the outside sank into the skin).
		// Rings measured on this actor's own body by the hollow cut. A node inside stays inside the inner wall; a node that came back
		// in through the cut plane outside the rim (rho beyond the middle of the rim) is outside and stays outside the skin; under the
		// body (radial direction pointing down in the world) the floor decides - the body lies on that loop and hides it.
		// Twin (tools/rope_sim9.py, lying lower half): nodes in the flesh 0.67..2.02 per frame -> 0, skin cuts 0.05..0.13 -> 0.
		// [v33f] fight meter part split: what each part of the wall moved each node this substep (5 parts, see RopeSet::fWallOpp)
		std::vector<RE::NiPoint3> fcw;
		auto wRec = [&](const RopeNode& a_n, int a_part, const RE::NiPoint3& a_before) {
			if (fcw.empty()) return;
			const std::size_t i = static_cast<std::size_t>(&a_n - R.nodes.data());
			fcw[i * 6 + a_part] += a_n.x - a_before;
		};
		// [v33h] the half's REAL skin as the wall below the opening (v33g skin probe, 09:15 run, lower half asleep without any freeze:
		// 23 of 168 loops classed inside had their drawn tube 1.3-5.8 u past the real skin, all at the bottom of the pelvis - body z
		// 67-71 near the midline (perineum / pubis), where the measured rings (outline of hips + thighs, r 11-12.6 u) and the fixed
		// pelvic floor (z 66 from the generic cavity table, not this body) still saw 7-12 u of room. That is how loops came out
		// over the pubis (user photo 08:04) or under the crotch. Each tick every inside loop deeper than fBowelSkinWallDepth takes
		// the nearest vertex of the CPU-skinned body mesh and its normal; in the solver its drawn tube stays on the inner side of
		// that tangent plane (the usual PBD collision: a contact plane per particle per step). It follows this body, its pose and its
		// legs; the rings / cavity table stay as they were (both only push inward there too - no fight).
		std::vector<RE::NiPoint3> skP, skN;
		std::vector<char> skOn;
		if (physics && cfg.bowelSkinWall && R.skinProbe && R.wall.ok && R.hasPlane) {
			auto& SP = *R.skinProbe;
			std::vector<RE::NiTransform> M(SP.bones.size());
			for (std::size_t i = 0; i < SP.bones.size(); ++i) if (SP.bones[i].node) M[i] = (R.snap.on && i < R.snap.probeWorld.size() ? R.snap.probeWorld[i] : SP.bones[i].node->world) * SP.bones[i].s2b;
			std::vector<RE::NiPoint3> P, Nn;
			P.reserve(SP.s.size());
			Nn.reserve(SP.s.size());
			for (const auto& s : SP.s) {
				RE::NiPoint3 pp{}, nn{};
				float ws = 0.0f;
				for (int k = 0; k < 4; ++k) {
					if (s.w[k] <= 0.0f || s.b[k] >= M.size() || !SP.bones[s.b[k]].node) continue;
					pp += Xf(M[s.b[k]], s.v) * s.w[k];
					nn += (M[s.b[k]].rotate * s.n) * s.w[k];
					ws += s.w[k];
				}
				if (ws <= 0.0f) continue;
				pp = pp / ws;
				if ((toBody(pp) - R.planeO) * R.planeN * R.keepSign < 0.0f) continue;   // the other half's part of the mesh
				const float nl = nn.Length();
				if (nl < 1e-4f) continue;
				P.push_back(pp);
				Nn.push_back(nn / nl);
			}
			if (!P.empty()) {
				constexpr float kCell = 5.0f;
				auto cell = [](float v) { return static_cast<int>(std::floor(v / kCell)); };
				auto key = [](int x, int y, int z) { return (static_cast<std::int64_t>(x + 100000) << 42) ^ (static_cast<std::int64_t>(y + 100000) << 21) ^ static_cast<std::int64_t>(z + 100000); };
				std::unordered_map<std::int64_t, std::vector<int>> grid;
				grid.reserve(P.size());
				for (int k = 0; k < static_cast<int>(P.size()); ++k) grid[key(cell(P[k].x), cell(P[k].y), cell(P[k].z))].push_back(k);
				skP.assign(N, RE::NiPoint3{});
				skN.assign(N, RE::NiPoint3{});
				skOn.assign(N, 0);
				// [v33j] v33i run 11:24 (belly up): the biggest real-skin fight was BSF_LI_027 (21-31 %), 17 u deep at the pelvic floor, one
				// edge from the anchored rectum end BSF_LI_028_RE - which sits OUTSIDE the real skin (+0.7 u: the anus, where the rectum leaves
				// the body). A tube that must stay fully inside the skin, tied one segment from a fixed point outside it, can never settle; the
				// tug pulled the whole colon back in (outside loops 34 -> 0, mean speed 35-49 u/s). The loops within fBowelSkinWallAnchorHops
				// edges of an anchor are the gut on its way out of the body: they keep only the rings, not the real skin.
				std::vector<int> hop(N, 1 << 20);
				{
					std::vector<std::vector<int>> adj(N);
					for (const auto& e : R.edges) adj[e.a].push_back(e.b), adj[e.b].push_back(e.a);
					std::vector<int> q;
					for (int i = 0; i < N; ++i) if (R.nodes[i].anchored) hop[i] = 0, q.push_back(i);
					for (std::size_t h = 0; h < q.size(); ++h)
						for (int b : adj[q[h]]) if (hop[b] > hop[q[h]] + 1) hop[b] = hop[q[h]] + 1, q.push_back(b);
				}
				for (int i = 0; i < N; ++i) {
					const auto& n = R.nodes[i];
					if (n.anchored || hop[i] <= cfg.bowelSkinWallAnchorHops) continue;
					const bool inS = n.side == 1 || n.side == 3;
					// [v33i] outside loops too (v33h run 10:47: 35 loops lying on the buttocks sank up to 3.6 u into them - the measured rings
					// see the back at 7.3-7.9 u, the real buttocks reach 11-13 u; and the inside loops the skin now held in were tied by their
					// edges to those sunk outside loops: edges <-> contacts up to 0.33, mean speed 12-30 u/s). Same real skin, other side.
					const bool outS = n.side == 2 && cfg.bowelSkinWallOut;
					if (!inS && !outS) continue;
					const float dOpen = (R.wall.c0 - toBody(n.x)) * R.wall.out;
					if (inS ? dOpen < cfg.bowelSkinWallDepth : dOpen <= 0.0f) continue;   // inside: past the opening band; outside: below the cut plane
					const int cx = cell(n.x.x), cy = cell(n.x.y), cz = cell(n.x.z);
					float bd = 1e30f;
					int best = -1;
					for (int ax = -1; ax <= 1; ++ax)
						for (int ay = -1; ay <= 1; ++ay)
							for (int az = -1; az <= 1; ++az) {
								auto it = grid.find(key(cx + ax, cy + ay, cz + az));
								if (it == grid.end()) continue;
								for (int k : it->second) {
									const float d2 = (P[k] - n.x).SqrLength();
									if (d2 < bd) bd = d2, best = k;
								}
							}
					if (best < 0) continue;   // no skin within a cell: deep inside / far outside, nothing to keep off
					if (outS && Nn[best].z < -0.5f) continue;   // under the body: the floor decides (as the outer wall)
					skP[i] = P[best];
					skN[i] = Nn[best];
					skOn[i] = inS ? 1 : 2;
				}
			}
		}
		auto solveSkin = [&]() {
			if (skOn.empty()) return;
			for (int i = 0; i < N; ++i) {
				if (!skOn[i]) continue;
				auto& n = R.nodes[i];
				const float rD = std::max(n.r, n.si ? cfg.bowelSkinRadiusSI : cfg.bowelSkinRadiusLI);
				const float s = (n.x - skP[i]) * skN[i];
				float mv = 0.0f;
				if (skOn[i] == 1) {   // inside: the tube stays under the skin
					const float lim = -(rD + kWallGap);
					if (s <= lim) continue;
					mv = -std::min(s - lim, kWallStep);
				} else {              // [v33i] outside: the tube stays on the skin
					const float lim = rD + kWallGap;
					if (s >= lim) continue;
					mv = std::min(lim - s, kWallStep);
				}
				const RE::NiPoint3 b0 = n.x;
				n.x += skN[i] * mv;
				n.touch = true;
				wRec(n, 5, b0);
			}
		};
		// [v43q] one-hop neighbours on the edge graph (the ileocaecal junction is an edge between the two chains, not prev / next)
		std::vector<std::vector<int>> adj1;
		if (cfg.bowelRimTie) {
			adj1.assign(R.nodes.size(), {});
			for (const auto& e : R.edges) {
				if (e.a >= 0 && e.b >= 0 && static_cast<std::size_t>(e.a) < adj1.size() && static_cast<std::size_t>(e.b) < adj1.size()) adj1[e.a].push_back(e.b), adj1[e.b].push_back(e.a);
			}
		}
		auto solveWall = [&]() {
			const auto& W = R.wall;
			if (!W.ok || W.q.size() < 2) return;
			const float qMax = W.q.back();
			// [v32m] user 13:28: a half standing like a cup (its opening up) holds its organs; what does not fit spills OVER the cut
			// and hangs a little over the rim - it does not slide down the outside of the body. Lying / upside down: gravity decides
			// as before. Opening direction in the world = W.out (points out of the opening) through the body transform.
			bool cupDrape = false;
			if (cfg.bowelCupDrape) {
				RE::NiPoint3 ow = toWorld(W.c0 + W.out) - toWorld(W.c0);
				const float ol = ow.Length();
				const float up = ol > 1e-4f ? ow.z / ol : 0.0f;
				const float on = std::clamp(cfg.bowelCupUpright, 0.0f, 0.99f);
				const bool was = R.cupUp;
				R.cupUp = R.cupUp ? up > on - 0.1f : up > on;   // a little hysteresis
				if (R.cupUp != was && R.cupFlips < 20) {
					++R.cupFlips;
					logger::info("[OrganRope] {} {} opening {} (up {:.2f}): overflow {}", R.name, R.upper ? "upper" : "lower", R.cupUp ? "faces UP - cup" : "no longer up", up,
						R.cupUp ? (cfg.bowelCupDrapeGravity ? std::format("drapes over the rim and hangs down with gravity (at most {:.1f} u sideways from it)", cfg.bowelCupDrapeReach) : std::format("drapes over the rim (at most {:.1f} u below it)", cfg.bowelCupDrapeDepth)) : "falls with gravity");
				}
				cupDrape = R.cupUp;
			}
			R.dbgOut = 0; R.dbgOutIn = 0; R.dbgOutDeep = 0.0f;
			// [v32m b] test 19: the half leans (up 0.92), so 'depth below the opening' along its axis is not height - loops hung 5-10 u
			// lower than the opening in the world while counted ABOVE the cut (depth -0.6..-1.7). In the cup the rule is by world height:
			// a loop outside the rim's footprint stays no lower than the rim's lowest point minus fBowelCupDrapeDepth.
			float rimR0 = 0.0f, rimLowZ = -1e9f;
			if (cupDrape) {
				for (float v : W.skin[0]) rimR0 = std::max(rimR0, v);
				const RE::NiPoint3 cw = toWorld(W.c0);
				RE::NiPoint3 dn = toBody(cw + RE::NiPoint3(0.0f, 0.0f, -1.0f)) - W.c0;
				dn = dn - W.out * (dn * W.out);
				const float dl = dn.Length();
				rimLowZ = dl > 1e-4f ? toWorld(W.c0 + dn * (rimR0 / dl)).z : cw.z;
			}
			R.dbgRimLowZ = rimLowZ;
			for (auto& n : R.nodes) {
				if (n.anchored) continue;
				if (cupDrape) {
					// [v32m c] side view of test 20: with a world-height shelf the overflow stood out in the air as a stiff chain in front
					// of the leaning half. Now a leash to the rim: a loop outside the rim's footprint stays within fBowelCupDrapeDepth of
					// the nearest rim point (the cut edge) - the overflow lies on the edge and hangs over it a little, at any tilt.
					const RE::NiPoint3 pb = toBody(n.x);
					const RE::NiPoint3 rel = pb - W.c0;
					const float al = rel * W.out;
					const RE::NiPoint3 rr = rel - W.out * al;
					const float rl = rr.Length();
					const float rTh = rl > 1e-3f ? std::max(0.5f, WallAt(W.skin[0], std::atan2(rr * W.w, rr * W.u))) : rimR0;
					if (rl > rTh + 0.3f) {
						const RE::NiPoint3 rimPt = W.c0 + rr * (rTh / rl) + W.out * 0.5f;   // just above the cut edge
						if (cfg.bowelCupDrapeGravity) {
							// [v32s] sideways only: the loop hangs straight down from the rim edge, gravity and the floor decide how far
							const RE::NiPoint3 rw = toWorld(rimPt);
							const float hx = rw.x - n.x.x, hy = rw.y - n.x.y;
							const float h = std::sqrt(hx * hx + hy * hy);
							const float over = h - cfg.bowelCupDrapeReach;
							if (over > 0.0f) {
								const RE::NiPoint3 b0 = n.x;
								const float k = std::min(kWallStep, over) / h;
								n.x.x += hx * k;
								n.x.y += hy * k;
								n.touch = true;
								wRec(n, 0, b0);
							}
						} else {
							const RE::NiPoint3 toRim = rimPt - pb;
							const float dist = toRim.Length();
							const float over = dist - cfg.bowelCupDrapeDepth;
							if (over > 0.0f) {
								const RE::NiPoint3 b0 = n.x;
								n.x = toWorld(pb + toRim * (std::min(kWallStep, over) / dist));
								n.touch = true;
								wRec(n, 0, b0);
							}
						}
					}
				}
				RE::NiPoint3 p = toBody(n.x);
				const float d = (W.c0 - p) * W.out;   // depth below the opening
				if (d <= 0.0f) {
					n.side = 0;
					// [v33g] v33f fight meter (07:49, body still): every edges <-> wall motion left came from ONE colon run over the rim - the
					// caecum inside (inner wall pushes it in), the ascending colon just outside (rho 9.4-10.3 vs rim skin 7.4) flipping between
					// 'above the cut' (no wall at all) and 'outside' (pushed out by its whole tube radius at once) every few substeps, its edge
					// pulling it back each time. The wall had a step at the cut plane: full clearance just below it, none just above.
					// The flesh of the cut is a solid band (inner wall .. skin) with a top face; a node keeps its radius from it ABOVE the plane
					// too: over the face it rests one radius above it, beside the outer edge / inner edge it keeps its radius from that edge
					// (a rounded rim = the band offset by the node radius, the usual PBD collision surface). Continuous with the walls below:
					// at the plane both ask the same distance, so a loop hanging over the rim lies ON the rounded edge instead of flickering.
					if (cfg.bowelRoundRim && !W.in.empty() && !W.skin.empty()) {
						const float hgt = -d;   // height above the cut plane
						const float rOutR = std::max(n.r, n.si ? cfg.bowelSkinRadiusSI : cfg.bowelSkinRadiusLI) + kWallGap;   // as the outer wall below
						const float rInR = n.r + kWallGap;                                                                     // as the inner wall below
						if (hgt < std::max(rOutR, rInR)) {
							const RE::NiPoint3 c = W.cen.empty() ? W.c0 : W.cen[0];
							const RE::NiPoint3 rel0 = p - c;
							const RE::NiPoint3 rr = rel0 - W.out * (rel0 * W.out);
							const float rho = rr.Length();
							if (rho > 1e-3f) {
								const float th = std::atan2(rr * W.w, rr * W.u);
								const WIx ix0 = WallIx(th);   // [v34i]
								const float ri0 = WallAt(W.in[0], ix0);
								float rs0 = std::max(ri0, WallAt(W.skin[0], ix0));
								if (W.shell.size() == W.skin.size()) rs0 = std::max(rs0, WallAt(W.shell[0], ix0));
								float X = rho, Y = hgt;   // (radius, height) in the cut's own half plane
								bool hit = false;
								auto corner = [&](float a_rc, float a_R) {
									const float dx = X - a_rc;
									const float l = std::sqrt(dx * dx + Y * Y);
									if (l >= a_R) return;
									const float to = std::min(a_R, l + kWallStep);
									if (l < 1e-4f) { Y = std::min(a_R, kWallStep); }
									else { X = a_rc + dx * (to / l); Y = Y * (to / l); }
									hit = true;
								};
								bool skip = false;
								if (rho >= rs0) {
									// beneath the body the floor decides (as the outer wall below)
									const RE::NiPoint3 dw = toWorld(c + rr * (1.0f / rho)) - toWorld(c);
									skip = dw.z < -0.5f * dw.Length();
									if (!skip) corner(rs0, rOutR);
								} else if (rho <= ri0) {
									corner(ri0, rInR);
								} else {
									// over the face: its clearance runs from the inner wall's to the outer wall's across the band (no step at either edge)
									const float s = rs0 > ri0 + 1e-3f ? std::clamp((rho - ri0) / (rs0 - ri0), 0.0f, 1.0f) : 1.0f;
									const float R = rInR + (rOutR - rInR) * s;
									if (Y < R) {
										Y = std::min(R, Y + kWallStep);
										hit = true;
									}
								}
								if (hit && !skip) {
									const RE::NiPoint3 b0 = n.x;
									p = p + W.out * (Y - hgt) + rr * ((X - rho) / rho);
									n.x = toWorld(p);
									n.touch = true;
									wRec(n, 1, b0);
								}
							}
						}
					}
					continue;
				}
				const float qq = d / std::max(1.0f, W.depth);
				if (qq > qMax) {
					if (n.side == 3) n.side = 1;
					if (cupDrape && !cfg.bowelCupDrapeGravity && n.side == 2 && d > cfg.bowelCupDrapeDepth) {   // [v32m] cup: an outside loop far down comes back up (v32s: not with the gravity drape)
						const RE::NiPoint3 b0 = n.x;
						n.x = toWorld(p + W.out * std::min(kWallStep, d - cfg.bowelCupDrapeDepth));
						n.touch = true;
						wRec(n, 3, b0);
					}
					continue;   // past the measured rings: cavity table only
				}
				std::size_t k = 1;
				while (k + 1 < W.q.size() && W.q[k] < qq) ++k;
				const float t = std::clamp((qq - W.q[k - 1]) / std::max(1e-4f, W.q[k] - W.q[k - 1]), 0.0f, 1.0f);
				const RE::NiPoint3 c = W.cen[k - 1] + (W.cen[k] - W.cen[k - 1]) * t;
				const RE::NiPoint3 rel0 = p - c;
				const float along = rel0 * W.out;
				const RE::NiPoint3 rel = rel0 - W.out * along;
				const float a = rel * W.u, b = rel * W.w;
				const float rho = std::sqrt(a * a + b * b);
				const float th = std::atan2(b, a);
				const WIx ix = WallIx(th);   // [v34i] one angle, many tables
				const float ri = WallAt(W.in[k - 1], ix) + (WallAt(W.in[k], ix) - WallAt(W.in[k - 1], ix)) * t;
				float rs = std::max(ri, WallAt(W.skin[k - 1], ix) + (WallAt(W.skin[k], ix) - WallAt(W.skin[k - 1], ix)) * t);
				// [11/30 16:10] the visible outside: armour / clothes over the skin (user photo 16:05, loop out through the belt)
				const float rsh = W.shell.size() == W.skin.size() ? WallAt(W.shell[k - 1], ix) + (WallAt(W.shell[k], ix) - WallAt(W.shell[k - 1], ix)) * t : 0.0f;
				// [v43q] an outside loop still within one tube radius under the opening and tied to an inside loop: back over the rim
				if (n.side == 2 && cfg.bowelRimTie && d < n.r + kWallGap) {
					const std::size_t ni2 = static_cast<std::size_t>(&n - R.nodes.data());
					for (int j : ni2 < adj1.size() ? adj1[ni2] : std::vector<int>{}) {
						const auto& o = R.nodes[j];
						if (o.side == 1 && (W.c0 - toBody(o.x)) * W.out > 0.0f) { n.side = 0; break; }
					}
				}
				if (n.side == 3) n.side = 1;   // starts at its anatomical place: inside
				else if (n.side == 0) {
					// [v33d] test 05:52 (one boundary): a loop sinking back from the pile on the opening was called 'outside' whenever it
					// came down past the middle of the flesh band (rho >= (inner + skin) / 2) - 'draping outside the skin' 21 -> 147 in 4 s,
					// the wall then pushed those loops out THROUGH the body and they fell through the pelvis to the floor. Before v33b the
					// cavity table dragged them back in: that tug of war (cavity <-> wall) was the biggest source of the wriggle.
					// The cut face is flesh: over the hole (inside the inner wall at the opening) a loop goes in, beyond the skin it is
					// outside, and on the flesh band itself it rests on the cut face (stays above the plane).
					if (cfg.bowelCutFaceSolid) {
						const float ri0 = WallAt(W.in[0], ix);
						const float rs0 = std::max(ri0, WallAt(W.skin[0], ix));
						// [v43q] game 12/06 11:20 (kneeling lower half, opening up 0.77-0.85): the caecum BSF_LI_000_CE sank back past the rim
						// skin (8.3 u from the axis, rim skin 7.6) and was called 'outside' while the ileum end it is tied to (BSF_SI_138, 6.5 u)
						// was inside: one 2-3 u segment through a 1 u flesh band. Outer wall pushed one out, inner wall the other in, the rim lift
						// raised it - 13 straddling edges and 13 rim lifts per substep, 59 % + 32 % of all the edges <-> wall fight, 91-96 %
						// cancelling for the whole run. A loop tied to a loop that lies inside under the opening cannot hang outside the skin: its
						// tube goes over the rim. It rests on the cut face (as on the flesh band) instead of becoming an outside loop.
						bool tiedIn = false;
						const std::size_t ni = static_cast<std::size_t>(&n - R.nodes.data());
						if (cfg.bowelRimTie && rho >= rs0 && ni < adj1.size()) {
							for (int j : adj1[ni]) {
								const auto& o = R.nodes[j];
								if (o.side == 1 && (W.c0 - toBody(o.x)) * W.out > 0.0f) { tiedIn = true; break; }
							}
						}
						if (rho <= ri0) {
							n.side = 1;
						} else if (rho >= rs0 && !tiedIn) {
							n.side = 2;
						} else {
							const RE::NiPoint3 b0 = n.x;
							n.x = toWorld(p + W.out * (d + 0.05f));   // back onto the face
							n.touch = true;
							wRec(n, 1, b0);
							continue;
						}
					} else {
						n.side = rho < 0.5f * (ri + rs) ? 1 : 2;
					}
				}
				if (rho > rs) {   // [v32m diag]
					++R.dbgOut;
					if (n.side == 1) ++R.dbgOutIn;
					R.dbgOutDeep = std::max(R.dbgOutDeep, d);
				}
				float lim = -1.0f;
				float lift = 0.0f;   // [v32m] cup drape: move toward the opening
				if (n.side == 1) {
					lim = std::max(0.2f, ri - n.r - kWallGap);
					if (rho <= lim) continue;
				} else if (n.side == 2) {
					// [v32l] user 13:07 (photo: lower-half loops lying INTO the belly skin below the cut): the node radius is the rope's
					// packing radius, the drawn tube is thicker - measured on the NIFs, distance of the vertices to the rope polyline:
					// small intestine p50 0.77 / p90 1.40, colon p90 2.61 / p99 2.71 (kR 0.75 / 1.9) -> up to 0.9 u of tube in the skin
					const float rOut = std::max(n.r, n.si ? cfg.bowelSkinRadiusSI : cfg.bowelSkinRadiusLI);
					lim = std::max(rs, rsh) + rOut + kWallGap;
					// [v32m] cup: an outside loop hangs at most fBowelCupDrapeDepth below the opening (draped over the rim)
					if (cupDrape && !cfg.bowelCupDrapeGravity && d > cfg.bowelCupDrapeDepth) {   // v32s: the gravity drape has no axis lift
						lift = std::min(kWallStep, d - cfg.bowelCupDrapeDepth);
					}
					const auto applyLift = [&]() {
						if (lift > 0.0f) {
							const RE::NiPoint3 b0 = n.x;
							n.x = toWorld(p + W.out * lift);
							n.touch = true;
							wRec(n, 3, b0);
						}
					};
					if (rho >= lim || rho < 1e-3f) { applyLift(); continue; }
					const RE::NiPoint3 dw = toWorld(c + rel * (1.0f / rho)) - toWorld(c);
					if (dw.z < -0.5f * dw.Length()) { applyLift(); continue; }   // beneath the body: the floor decides
				} else {
					continue;
				}
				// [v11b] at most kWallStep per projection: after a re-apply on a falling body (game 10:02, carried over, body moved 2.2 u
				// per tick) a node far outside the new wall jumped there at once and stretched its edges x2.4 for a frame
				const float move = std::abs(rho - lim);
				const float frac = move > kWallStep ? kWallStep / move : 1.0f;
				p = c + W.out * (along + lift) + rel * ((rho + (lim - rho) * frac) / std::max(rho, 1e-3f));
				const RE::NiPoint3 b0 = n.x;
				n.x = toWorld(p);
				n.touch = true;
				wRec(n, n.side == 1 ? 2 : 3, b0);
			}
			// [11/30 18:20] user 18:07: inner parts still seem to come out THROUGH the halves beside the cut. The nodes were held on
			// their side of the wall, but the tube between an inside node and an outside node (both under the opening) ran through
			// the wall - a segment is 3 u, the wall ~1-2 u. Python twin (chord_cmp.py, lower half lying, tilt 12): 0.85 such edges
			// per frame (1.00 settled) with the node-only wall; the old rim lift (kWallLift, both nodes, up to 3 u deep) -> 0 but the
			// fastest node 42 -> 87 u/s; lifting only the SHALLOWER node of such an edge over the opening, at most kWallStep per
			// pass -> 0 edges, fastest 46 u/s (p90 21.1 -> 20.3), spill unchanged.
			for (auto& e : R.edges) {
				auto& A = R.nodes[e.a];
				auto& B = R.nodes[e.b];
				if (!((A.side == 1 && B.side == 2) || (A.side == 2 && B.side == 1))) continue;
				const float dA = (W.c0 - toBody(A.x)) * W.out, dB = (W.c0 - toBody(B.x)) * W.out;
				if (!fcw.empty()) ++R.fStraddle;
				if (std::min(dA, dB) <= -std::min(A.r, B.r)) continue;   // one end already over the opening: the tube goes over the rim
				auto& m = dA < dB ? A : B;
				if (m.anchored) continue;
				const float d = std::min(dA, dB);
				const float step = std::min(kWallStep, d + m.r);
				if (step <= 0.0f) continue;
				const RE::NiPoint3 b0 = m.x;
				m.x = toWorld(toBody(m.x) + W.out * step);
				m.touch = true;
				wRec(m, 4, b0);
				if (!fcw.empty()) ++R.fRimLift;
			}
		};
		// [v8 11/29 22:30] one Gauss-Seidel loop for ALL constraints (Mueller et al. 2007 PBD): v7 projected cavity / loops / floor once
		// after the edge loop and the edge passes after them pulled the loops back through the wall every substep (python twin
		// ablation: cavity off -> fastest node 210 -> 24 u/s; loop contacts off -> median of the fastest 94 -> 12 u/s). Contacts every
		// iteration (twin: every 2nd left one colon node trembling between the back wall and the small intestine at 158 u/s).
		// [v32s c] diagnostics (user 04:41: loops beside the rim stay at its height): which constraint pushes the loops beside the rim UP
		std::vector<char> overN(R.nodes.size(), 0);
		std::vector<float> z0(R.nodes.size(), 0.0f);
		auto markOver = [&]() {
			const auto& W = R.wall;
			for (std::size_t i = 0; i < R.nodes.size(); ++i) {
				overN[i] = 0;
				auto& n = R.nodes[i];
				if (n.anchored || !W.ok || W.skin.empty()) continue;
				const RE::NiPoint3 rel = toBody(n.x) - W.c0;
				const float al = rel * W.out;
				const RE::NiPoint3 rr = rel - W.out * al;
				const float rl = rr.Length();
				const float rTh = rl > 1e-3f ? WallAt(W.skin[0], std::atan2(rr * W.w, rr * W.u)) : 0.0f;
				if (rl > rTh + n.r && al > -4.0f && al < 6.0f && n.x.z > floorZ + n.r + 1.0f) {
					overN[i] = 1;
					++R.dbgOverN;
				}
			}
		};
		auto zSnap = [&]() {
			for (std::size_t i = 0; i < R.nodes.size(); ++i) z0[i] = R.nodes[i].x.z;
		};
		auto zAcc = [&](int k) {
			for (std::size_t i = 0; i < R.nodes.size(); ++i) {
				if (!overN[i]) continue;
				const float up = R.nodes[i].x.z - z0[i];
				if (up > 0.0f) R.dbgUp[k] += up;
				else R.dbgUp[9] += -up;   // slot 9: all downward moves by constraints
				z0[i] = R.nodes[i].x.z;
			}
		};
		// [v33a] fight meter: per node, the displacement each constraint makes in one substep (vector); summed while the body is still
		constexpr int kFC = 13;
		const bool fOn = cfg.bowelFightMeter && R.age >= 4.0f && R.lastBodyMove < 0.2f && !R.asleep;
		std::vector<RE::NiPoint3> fx0(fOn ? R.nodes.size() : 0), fc(fOn ? R.nodes.size() * kFC : 0);
		if (fOn) fcw.assign(R.nodes.size() * 6, RE::NiPoint3{});
		auto fSnap = [&]() {
			if (!fOn) return;
			for (std::size_t i = 0; i < R.nodes.size(); ++i) fx0[i] = R.nodes[i].x;
		};
		auto fAcc = [&](int k) {
			if (!fOn) return;
			for (std::size_t i = 0; i < R.nodes.size(); ++i) {
				fc[i * kFC + k] += R.nodes[i].x - fx0[i];
				fx0[i] = R.nodes[i].x;
			}
		};
		auto fClose = [&]() {   // end of a substep: magnitudes, cancelled share, opposing pairs
			if (!fOn) return;
			for (std::size_t i = 0; i < R.nodes.size(); ++i) {
				if (R.nodes[i].anchored) continue;
				RE::NiPoint3 net{};
				float sum = 0.0f;
				float mag[kFC];
				for (int k = 0; k < kFC; ++k) {
					const RE::NiPoint3& c = fc[i * kFC + k];
					mag[k] = c.Length();
					R.fMag[k] += mag[k];
					sum += mag[k];
					net += c;
				}
				R.fSum += sum;
				R.fNet += net.Length();
				for (int a = 0; a < kFC; ++a) {
					if (mag[a] < 1e-5f) continue;
					for (int b = a + 1; b < kFC; ++b) {
						if (mag[b] < 1e-5f) continue;
						const float dot = fc[i * kFC + a] * fc[i * kFC + b];
						if (dot < 0.0f) {
							R.fOpp[a][b] += -dot / std::max(mag[a], mag[b]);   // u of motion one undoes of the other
							if (a == 0 && b == 3) {
								if (R.fNode.size() != R.nodes.size()) R.fNode.assign(R.nodes.size(), 0.0f);
								R.fNode[i] += -dot / std::max(mag[a], mag[b]);
							}
						}
					}
				}
				{   // [v33f] edges <-> each part of the wall
					const RE::NiPoint3& ce = fc[i * kFC + 0];
					const float me = mag[0];
					if (R.fNodeW.size() != R.nodes.size()) {
						R.fNodeW.assign(R.nodes.size(), 0.0f);
						R.fNodeWB.assign(R.nodes.size(), std::array<float, 6>{});
					}
					for (int b = 0; b < 6; ++b) {
						const RE::NiPoint3& cw = fcw[i * 6 + b];
						const float mw = cw.Length();
						R.fWallMag[b] += mw;
						if (me < 1e-5f || mw < 1e-5f) continue;
						const float dot = ce * cw;
						if (dot >= 0.0f) continue;
						const float u = -dot / std::max(me, mw);
						R.fWallOpp[b] += u;
						R.fNodeW[i] += u;
						R.fNodeWB[i][b] += u;
					}
				}
				++R.fNodeSteps;
			}
			for (auto& c : fc) c = RE::NiPoint3{};
			for (auto& c : fcw) c = RE::NiPoint3{};
			++R.fSteps;
		};
		const bool inelastic = cfg.bowelInelastic;   // [v39]
		const bool floorWins = cfg.bowelFloorWins;   // [v40]
		std::vector<RE::NiPoint3> xFl(floorWins ? N : 0);
		std::vector<RE::NiPoint3> dBnd(inelastic ? N : 0), xBnd(inelastic ? N : 0);
		for (int s = 0; s < kRopeSub && physics; ++s) {
			prof.to(1);   // [v34c] substep start: overlap fix, broad phase
			sl.t = std::chrono::steady_clock::now();
			// [v32o] pre-stabilisation (Macklin et al. 2014 'Unified Particle Physics for Real-Time Applications', 4.4 Initial Conditions): loops that already
			// overlap at the start of the substep are pushed apart in x AND xp - the fix makes no speed. Before, every overlap left in a pile
			// was resolved in x only and turned into velocity (v = x - xp): the pile kept pumping energy into itself = the wriggle.
			fSnap();
			if (cfg.bowelContactNoBounce) {
				gatherLoops();
				for (int it = 0; it < 2; ++it) {
					for (const auto& [i, j] : loopCand) {
						auto& A = R.nodes[i];
						auto& B = R.nodes[j];
						const float mn = A.r + B.r + 0.1f;
						const RE::NiPoint3 d = B.x - A.x;
						const float l2 = d.SqrLength();
						if (l2 >= mn * mn || l2 < 1e-10f) continue;
						const float l = std::sqrt(l2);
						const float wa = w(i), wb = w(j);
						if (wa + wb == 0.0f) continue;
						const RE::NiPoint3 c = d * ((mn - l) / l / (wa + wb));
						A.x -= c * wa;
						A.xp -= c * wa;
						B.x += c * wb;
						B.xp += c * wb;
					}
				}
			}
			fAcc(12);   // pre-stabilisation (x and xp: no speed made)
			sl.go(11);
			for (auto& n : R.nodes) {
				n.touch = false;
				if (n.anchored) {
					n.x = toWorld(n.anchorBody);
					n.xp = n.x;
					continue;
				}
				RE::NiPoint3 acc{ 0.0f, 0.0f, -kGravity };
				if (settleW > 0.0f && n.side == 1 && R.hasPlane) {
					const float dIn = (toBody(n.x) - R.planeO) * R.planeN * R.keepSign;
					if (dIn > 4.0f) {   // not in the opening band (the evisceration push works there)
						RE::NiPoint3 dc = us.centreW - n.x;
						const float l = dc.Length();
						if (l > 1e-3f) acc += dc * (cfg.bowelSettle * settleW * (n.si ? 1.0f : 0.35f) / l);
					}
				}
				// [12/02 08:20] user 07:47 ("let them come out smoothly"): a loop inside the opened uterus is pushed out of the half through
				// the opening, never sideways into the skin (the old contact pushed it to the uterus' nearest surface = against the wall)
				// [v32e] lane: a loop still inside the half is pressed up out of the opening (the uterus takes the front)
				RE::NiPoint3 pacc{};   // [v43q] every push out of the opening, summed (lifted at most fBowelPushLiftMax x gravity, below)
				if (uLane && n.side == 1 && !n.anchored && R.age >= 1.0f && pushFade > 0.0f) {
					const float dIn = (toBody(n.x) - R.planeO) * R.planeN * R.keepSign;
					if (dIn > 0.0f) pacc += outward * (cfg.bowelLaneOutAcc * (n.si ? 1.0f : 0.35f) * pushFade);
				}
				if (uEvac && n.side == 1 && !n.anchored && pushFade > 0.0f) {
					RE::NiPoint3 probe = n.x;
					if (us.PushOut(probe, n.r, 1e9f)) pacc += outward * (cfg.bowelUterusEvacAcc * pushFade);
				}
				if ((push > 0.0f || pushTear > 0.0f || siPress > 0.0f) && R.hasPlane) {
					const float dIn = (toBody(n.x) - R.planeO) * R.planeN * R.keepSign;   // depth inside the half
					if (dIn > 0.0f && dIn < kPushDepth) {
						const float k = n.si ? kSiPushMul : liPushMul;
						pacc += outward * ((push * k + (n.si ? siPress : siPress * (R.upper ? 0.0f : 0.5f * liPushMul))) * (1.0f - dIn / kPushDepth) + pushTear * n.tear);
					}
				}
				// [v43q] user 11:31: a kneeling lower half with its cut facing up threw its loops up into the air, then they fell back. The
				// evisceration pushes act along 'out of the opening' (outward): 1200 u/s2 x1.6 for the small intestine (1920) fading over
				// 3 s, torn loops 2200, then 350 x1.5 = 525 to +12 s - with the opening UP (log 11:20 'cup (up 0.77-0.85)', 11:14 0.70-0.73,
				// test 12:06 0.80) that is up to 3.2x gravity (600) straight up: at +2 s the whole rope stood 8 u higher (lowest node
				// 15.6 -> 23.6 u) with a segment stretched x5.93. A corpse has no abdominal muscle tone (intra-abdominal pressure ~0); what
				// drives loops out is gravity and the bowel's own slack - nothing can launch them upward faster than they fall. The pushes
				// keep their sideways part; their upward part is held to fBowelPushLiftMax x gravity (they still bulge out of an upward
				// cut and drape over the rim, they never fly).
				if (pacc.z > 0.0f) pacc.z = std::min(pacc.z, std::max(0.0f, cfg.bowelPushLiftMax) * kGravity);
				acc += pacc;
				const bool softOut = moveSoft && (n.side == 0 || n.side == 2);   // [v49h4] see moveSoft
				RE::NiPoint3 v = (n.x - n.xp) * ((softOut ? softDampSub : kRopeDamp) * hr);
				// [v32o] calm damping leaves a falling loop's downward speed alone (no slow-motion fall) - test 22:10: the upper rope froze at
				// +8.0 s with p95 163.7 u/s because the still time had already run up during the spill
				if (calmK < 1.0f) {
					const float vz = v.z;
					v *= calmK;
					if (vz < 0.0f) v.z = vz;
				}
				n.xp = n.x;
				n.x += v + acc * (h * h);
			}
			sl.go(12);
			gatherLoops();
			markOver();
			zSnap();
			fSnap();   // after the free motion (gravity / pushes): only constraint moves are counted
			sl.go(13);
			prof.to(2);   // [v34c] the constraint iterations
			sl.t = std::chrono::steady_clock::now();
			// [v39] what the one-sided boundaries (loop contacts, uterus, lane, cavity, wall / rim / cup, real skin, floor) moved each node
			// in this substep - after it, the speed those pushes made AWAY from the surface is taken out (Hollow.bBowelInelastic)
			if (inelastic) {
				if (tetherYield) {   // [v43l] the last substep's boundary pushes count for this substep's first iteration
					bndPrev = dBnd;
					bndYield = bndPrev;
				}
				for (auto& d : dBnd) d = RE::NiPoint3{};
			}
			for (int it = 0; it < kRopeIter; ++it) {
				solveEdges();
				zAcc(0);
				fAcc(0);
				sl.go(0);
				solveBends();
				zAcc(1);
				fAcc(1);
				sl.go(1);
				solveTethers();
				zAcc(2);
				fAcc(2);
				sl.go(2);
				if (inelastic) {
					for (int i = 0; i < N; ++i) xBnd[i] = R.nodes[i].x;
				}
				solveLoops();
				zAcc(3);
				fAcc(3);
				sl.go(3);
				if (uContact) {   // [12/01 23:20] on the uterus, not through it (the wall / cavity after it win)
					for (auto& n : R.nodes) {
						if (n.anchored || n.side != 1) continue;
						if (us.PushOut(n.x, n.r + kWallGap, kWallStep)) n.touch = true;
					}
				}
				fAcc(4);
				sl.go(4);
				if (laneWall) {   // [v32e] behind the lane line (body space y), at most kWallStep per pass ([v37] off by default)
					for (auto& n : R.nodes) {
						if (n.anchored || n.side != 1) continue;
						RE::NiPoint3 q = toBody(n.x);
						if ((q - R.planeO) * R.planeN * R.keepSign <= 0.0f) continue;   // over the opening: free
						const float lim = LaneY(q.z) - n.r - kWallGap;
						if (q.y <= lim) continue;
						q.y = std::max(lim, q.y - kWallStep);
						n.x = toWorld(q);
						n.touch = true;
					}
				}
				zAcc(4);
				fAcc(5);   // lane
				sl.go(5);
				if (floorWins) {
					for (int i = 0; i < N; ++i) xFl[i] = R.nodes[i].x;
				}
				solveCavity();
				fAcc(6);
				sl.go(6);
				solveWall();
				sl.go(7);
				solveSkin();   // [v33h]
				// [v40] at the ground the floor decides (Hollow.bBowelFloorWins). Fight meter 15:03 (FF002702, a lower half lying with the
				// bottom of its opening on the ground, loops 0.0-0.6 u over the floor): wall / rim <-> floor 0.28, edges <-> wall 0.50 u per node
				// per substep, 94-98 % cancelling - the walls pushed loops lying on the ground down into it, the floor pushed them back up.
				// The cut's walls may move a loop sideways or up there, never down into the ground (the body lies ON the floor: no room
				// under its rim). Same rule as 'beneath the body the floor decides' (v11), for every wall part.
				if (floorWins) {
					for (int i = 0; i < N; ++i) {
						auto& n = R.nodes[i];
						if (n.anchored || n.x.z >= xFl[i].z) continue;
						const float g = floorZ + n.r;
						if (n.x.z < g + 0.05f) n.x.z = std::max(n.x.z, std::min(xFl[i].z, g));
					}
				}
				zAcc(5);
				fAcc(7);   // wall + cup + rim edge lift + real skin
				sl.go(8);
				solveFloor();
				zAcc(6);
				fAcc(8);
				sl.go(9);
				if (inelastic) {
					for (int i = 0; i < N; ++i) dBnd[i] += R.nodes[i].x - xBnd[i];
					if (tetherYield && bndPrev.size() == dBnd.size()) {
						bndYield.resize(dBnd.size());
						for (int i = 0; i < N; ++i) bndYield[i] = bndPrev[i] + dBnd[i];
					}
				}
			}
			prof.to(3);   // [v34c] rest of the substep
			// [v9c 11/30 07:20] (v9d: before the last edge passes - v9c log: one-frame stretch x3.4 when the hold ran after them) wound edge: the bowel creeps back INTO the half through the opening. Game log (v9b, bodies at rest,
			// "body moved 0.00 u"): lower-half small intestine 63% -> 5% and 76% -> 6% outside within 8 s. Python twin: the same
			// drain appears as soon as the cut end lies higher than the rest of the half (tilt 12 deg: 50% -> 6% in 6 s, flat: stays
			// 45%) - the loops still inside pull the hanging part back over the frictionless rim like a siphon. Inward motion
			// through the opening band (2 u outside .. 3 u inside) is now held: small creep cancelled, faster motion kept at 10%.
			if (R.hasPlane) {
				const RE::NiPoint3 inN = pN * R.keepSign;   // world direction of increasing depth in the half
				for (auto& n : R.nodes) {
					if (n.anchored) continue;
					const float dNow = (toBody(n.x) - R.planeO) * R.planeN * R.keepSign;
					const float dPrev = (toBody(n.xp) - R.planeO) * R.planeN * R.keepSign;
					const float inward = dNow - dPrev;
					// [v32s d] diag 05:04 (slippery spilled loops, p95 220 u/s at +10 s): loops beside the rim still hung at most 2.6 u below it,
					// held up by edges (40 %), contacts (30 %), wall (22 %) - they hang from the pile ON the opening, and that pile could not move
					// down at all: this hold covered 2 u ABOVE the cut plane too, so the pile was a fixed shelf and the overflow a cantilever from
					// it. The hold now starts at the plane (fBowelHoldAbove, was 2): the pile settles, its edge slides over the rim and hangs.
					if (inward <= 0.0f || dPrev < -std::max(0.0f, cfg.bowelHoldAbove) || dPrev > 3.0f) continue;
					// [v32s b] only a loop over the opening itself goes back INTO the half - one beside the rim just falls past it
					if (cfg.bowelHoldFootprintOnly && R.wall.ok && !R.wall.skin.empty()) {
						const auto& W = R.wall;
						const RE::NiPoint3 rel = toBody(n.x) - W.c0;
						const RE::NiPoint3 rr = rel - W.out * (rel * W.out);
						const float rl = rr.Length();
						const float rTh = rl > 1e-3f ? WallAt(W.skin[0], std::atan2(rr * W.w, rr * W.u)) : 0.0f;
						if (rl > rTh + n.r) {
							++R.dbgHoldOut;
							continue;
						}
					}
					++R.dbgHoldIn;
					n.x -= inN * (inward < 0.03f ? inward : inward * 0.9f);
				}
			}
			zAcc(7);   // the opening-band hold
			fAcc(9);
			for (int it = 0; it < 2; ++it) {   // segments back to length last (no stretch)
				solveEdges();
			}
			zAcc(0);
			fAcc(10);
			if (inelastic) {
				for (int i = 0; i < N; ++i) xBnd[i] = R.nodes[i].x;
			}
			solveFloor();
			if (inelastic) {
				for (int i = 0; i < N; ++i) dBnd[i] += R.nodes[i].x - xBnd[i];
			}
			zAcc(6);
			fAcc(11);
			// velocity edits only: no rebound off the floor, friction on contact, clamp 220 u/s
			const float vmax = 220.0f * h;
			for (auto& n : R.nodes) {
				if (n.anchored) continue;
				RE::NiPoint3 v = n.x - n.xp;
				// [v49] plan B, body moving: the body's own motion at this loop (per substep); zero otherwise and on the floor (the floor does not move)
				RE::NiPoint3 vb{};
				if (relDamp && n.x.z > floorZ + n.r + 0.05f) vb = (bodyRd * (n.x - bodyP0) + bodyP1 - n.x) * hOverDt;
				v -= vb;
				// [v39] inelastic boundaries (Mueller et al. 2007 PBD 3.4: colliding vertices get their velocity set by restitution and
				// friction - here restitution 0). A boundary that pushed this loop out of an overlap made that push into speed (v = x - xp):
				// the part of the speed along the push is taken out, so a loop pressed against a wall / another loop / the floor rests
				// there instead of being thrown off it every substep. Fight meter 14:41-14:42 (body still): edges <-> contacts 0.01-0.04,
				// contacts <-> cavity up to 0.14, edges <-> wall up to 0.15 u per node per substep = 2-36 u/s made each substep.
				if (inelastic) {
					const std::size_t i = static_cast<std::size_t>(&n - R.nodes.data());
					const float dl = dBnd[i].Length();
					if (dl > 1e-5f) {
						const RE::NiPoint3 nn = dBnd[i] / dl;
						const float vn = v * nn;
						if (vn > 0.0f) {
							v -= nn * std::min(vn, dl);   // at most what the boundaries made in this substep
							++R.dbgInel;
						}
					}
				}
				// [v39] spilled loops hang on the gut alone once out (Hollow.bBowelMesReleaseOut) - after the spill (pressure end: upper 8 s,
				// lower fBowelLowerPressEnd), so the spill itself keeps the shape it had; then what is out slumps once and rests
				if (cfg.bowelMesReleaseOut && !n.mesFree && R.age >= pressEnd && (n.side == 0 || n.side == 2)) {
					n.mesFree = true;
					++R.mesFreed;
				}
				v += vb;   // [v49] back to world speed (vb = 0 unless plan B with the body moving)
				if (n.x.z <= floorZ + n.r + 0.05f && v.z > 0.0f) v.z = 0.0f;
				v -= vb;
				if (n.touch) {
					// [v32s c] a spilled loop (over the opening or outside the skin) touching others slides on them: wet bowel is very low
					// friction (Lyle et al. via Sliker et al. TBME 2020: 0.0004-0.018 on small intestine). Halving its speed every substep
					// held the overflow beside the rim (diag 04:56: loops there pushed UP by edges / contacts / wall as much as gravity
					// pulled, terminal speed 2.5 u/s) until the rest freeze locked it at the rim's height.
					bool spilled = n.side == 2;
					if (!spilled && R.hasPlane) spilled = (toBody(n.x) - R.planeO) * R.planeN * R.keepSign <= 0.0f;
					// [v32s e] test 05:21 (lying lower half): slippery in EVERY direction let the spilled pile shake at the 220 u/s clamp until the
					// forced freeze (p95 220 at +15 s, 0 still) - the wriggle again. Only the fall is slippery now: the downward part keeps
					// fBowelSpillTouchDamp, sideways / upward motion of a touching loop is halved as before (as the v32o calm damping)
					const float vz = v.z;
					v *= (moveSoft && (n.side == 0 || n.side == 2)) ? softTouchSub : 0.5f;   // [v49h4] see moveSoft
					if (spilled && vz < 0.0f) v.z = vz * std::clamp(cfg.bowelSpillTouchDamp, 0.0f, 1.0f);
				}
				const float sp = v.Length();
				if (sp > vmax) v *= vmax / sp;
				v += vb;   // [v49] the clamp / touch damping above acted on the speed relative to the moving body
				if (fOn) {
					const RE::NiPoint3 v0 = n.x - n.xp;
					R.fDampKE += std::max(0.0f, v0.SqrLength() - v.SqrLength()) / (h * h);   // (u/s)^2 taken out by touch damping / clamp
					R.fKE += v.SqrLength() / (h * h);
					if (sp > vmax * 0.999f) ++R.fClamp;
				}
				n.xp = n.x - v;
			}
			fClose();
		}
		prof.to(4);   // [v34c] after the substeps: transforms, status
		if (fOn && R.fSteps > 0 && R.age >= R.fLogAt) {
			R.fLogAt = R.age + 1.0f;
			static constexpr const char* kFN[13] = { "edges", "bends", "tethers", "contacts", "uterus", "lane", "cavity", "wall/cup/rim-lift",
				"floor", "band-hold", "final edges", "final floor", "pre-stab" };
			const float ns = static_cast<float>(std::max(1, R.fNodeSteps));
			std::string mags;
			for (int k = 0; k < kFC; ++k) {
				if (R.fMag[k] / ns < 1e-4f) continue;
				mags += std::format("{}{} {:.3f}", mags.empty() ? "" : ", ", kFN[k], R.fMag[k] / ns);
			}
			std::vector<std::tuple<float, int, int>> pairs;
			for (int a = 0; a < kFC; ++a)
				for (int b = a + 1; b < kFC; ++b)
					if (R.fOpp[a][b] > 0.0f) pairs.emplace_back(R.fOpp[a][b], a, b);
			std::sort(pairs.begin(), pairs.end(), [](auto& x, auto& y) { return std::get<0>(x) > std::get<0>(y); });
			std::string opp;
			for (std::size_t q = 0; q < pairs.size() && q < 6; ++q) {
				opp += std::format("{}{} <-> {} {:.3f}", q ? ", " : "", kFN[std::get<1>(pairs[q])], kFN[std::get<2>(pairs[q])], std::get<0>(pairs[q]) / ns);
			}
			std::string topN;
			if (R.fNode.size() == R.nodes.size()) {
				std::vector<std::pair<float, int>> tn;
				for (std::size_t i = 0; i < R.fNode.size(); ++i) if (R.fNode[i] > 0.0f) tn.emplace_back(R.fNode[i], static_cast<int>(i));
				std::sort(tn.begin(), tn.end(), [](auto& x, auto& y) { return x.first > y.first; });
				float tot = 0.0f;
				for (auto& t : tn) tot += t.first;
				for (std::size_t q = 0; q < tn.size() && q < 6; ++q)
					topN += std::format("{}{} {:.0f}%", q ? ", " : "", R.nodes[tn[q].second].name, tot > 0.0f ? 100.0f * tn[q].first / tot : 0.0f);
				std::fill(R.fNode.begin(), R.fNode.end(), 0.0f);
			}
			logger::info("[OrganFight] {} +{:.1f}s edges <-> contacts by node: {}", R.name, R.age, topN);
			{   // [v33f] edges <-> wall: which part of the wall, which nodes
				static constexpr const char* kWP[6] = { "cup leash", "cut face + rounded rim", "inner wall", "outer wall", "rim lift", "real skin" };
				std::string parts;
				for (int b = 0; b < 6; ++b)
					parts += std::format("{}{} {:.3f} (moves {:.3f})", b ? ", " : "", kWP[b], R.fWallOpp[b] / ns, R.fWallMag[b] / ns);
				std::string topW;
				if (R.fNodeW.size() == R.nodes.size()) {
					std::vector<std::pair<float, int>> tn;
					float tot = 0.0f;
					for (std::size_t i = 0; i < R.fNodeW.size(); ++i) {
						tot += R.fNodeW[i];
						if (R.fNodeW[i] > 0.0f) tn.emplace_back(R.fNodeW[i], static_cast<int>(i));
					}
					std::sort(tn.begin(), tn.end(), [](auto& x, auto& y) { return x.first > y.first; });
					const auto& W = R.wall;
					for (std::size_t q = 0; q < tn.size() && q < 8; ++q) {
						const int i = tn[q].second;
						const auto& n = R.nodes[i];
						int bb = 0;
						for (int b = 1; b < 6; ++b) if (R.fNodeWB[i][b] > R.fNodeWB[i][bb]) bb = b;
						float dep = 0.0f, rr = 0.0f, rs0 = 0.0f;
						if (W.ok && !W.skin.empty()) {
							const RE::NiPoint3 rel = toBody(n.x) - W.c0;
							dep = -(rel * W.out);
							const RE::NiPoint3 rp = rel - W.out * (rel * W.out);
							rr = rp.Length();
							rs0 = rr > 1e-3f ? WallAt(W.skin[0], std::atan2(rp * W.w, rp * W.u)) : 0.0f;
						}
						int nb2 = 0;   // edge neighbours on the other side (1 vs 2)
						for (const auto& e : R.edges) {
							if (e.a != i && e.b != i) continue;
							const auto& o = R.nodes[e.a == i ? e.b : e.a];
							if ((n.side == 1 && o.side == 2) || (n.side == 2 && o.side == 1)) ++nb2;
						}
						topW += std::format("{}{} {:.0f}% [{} {:.0f}%, side {}, {:.1f} u below the opening, {:.1f} u from the axis (rim skin {:.1f}), {:.1f} u over the floor, {} edge(s) to the other side]",
							q ? "; " : "", n.name, tot > 0.0f ? 100.0f * tn[q].first / tot : 0.0f, kWP[bb],
							R.fNodeW[i] > 0.0f ? 100.0f * R.fNodeWB[i][bb] / R.fNodeW[i] : 0.0f, static_cast<int>(n.side), dep, rr, rs0, n.x.z - floorZ - n.r, nb2);
					}
					std::fill(R.fNodeW.begin(), R.fNodeW.end(), 0.0f);
					for (auto& a : R.fNodeWB) a = std::array<float, 6>{};
				}
				logger::info("[OrganFight] {} +{:.1f}s edges <-> wall by part (u undone, per node per substep): {} | straddling edges {:.2f} per substep, rim lifts {:.2f} | by node: {}",
					R.name, R.age, parts, R.fStraddle / static_cast<float>(std::max(1, R.fSteps)), R.fRimLift / static_cast<float>(std::max(1, R.fSteps)), topW);
				for (auto& v : R.fWallOpp) v = 0.0f;
				for (auto& v : R.fWallMag) v = 0.0f;
				R.fStraddle = R.fRimLift = 0;
			}
			logger::info("[OrganFight] {} +{:.1f}s body still: per node per substep, constraint moves (u): {} | {:.0f}% of all constraint motion cancels out "
						 "(net {:.3f} of {:.3f}) | opposing pairs (u undone): {} | mean speed {:.1f} u/s, damping took {:.1f} (u/s)^2 per node-step, at the 220 clamp {:.1f}%",
				R.name, R.age, mags, R.fSum > 0.0f ? 100.0f * (1.0f - R.fNet / R.fSum) : 0.0f, R.fNet / ns, R.fSum / ns, opp,
				std::sqrt(R.fKE / ns), R.fDampKE / ns, 100.0f * R.fClamp / ns);
			for (auto& m : R.fMag) m = 0.0f;
			for (auto& row : R.fOpp) for (auto& o : row) o = 0.0f;
			R.fNet = R.fSum = R.fKE = R.fDampKE = 0.0f;
			R.fSteps = R.fClamp = R.fNodeSteps = 0;
		}
		// [+ v33g] real-skin probe (user 08:04 photo: something still pokes out of the lower half's front - check the cause with data):
		// the drawn tubes (xs, drawn radius fBowelSkinRadiusSI / LI) against the half's own CPU-skinned body mesh. A loop classed inside
		// whose tube reaches past the skin = pokes OUT; a loop classed outside whose tube is under the skin = sinks IN. For each, what the
		// ring model the constraints use thinks there (depth, past the measured rings -> cavity table only, ring skin radius).
		if (R.skinProbe && cfg.bowelSkinProbe && R.started && R.age >= R.skinProbe->logAt && R.skinProbe->logs < 40) {
			auto& SP = *R.skinProbe;
			SP.logAt = R.age + (R.asleep ? 10.0f : 3.0f);
			++SP.logs;
			std::vector<RE::NiTransform> M(SP.bones.size());
			for (std::size_t i = 0; i < SP.bones.size(); ++i) if (SP.bones[i].node) M[i] = (R.snap.on && i < R.snap.probeWorld.size() ? R.snap.probeWorld[i] : SP.bones[i].node->world) * SP.bones[i].s2b;
			std::vector<RE::NiPoint3> SPp, SPn;
			SPp.reserve(SP.s.size());
			SPn.reserve(SP.s.size());
			for (const auto& s : SP.s) {
				RE::NiPoint3 pp{}, nn{};
				float ws = 0.0f;
				for (int k = 0; k < 4; ++k) {
					if (s.w[k] <= 0.0f || s.b[k] >= M.size() || !SP.bones[s.b[k]].node) continue;
					pp += Xf(M[s.b[k]], s.v) * s.w[k];
					nn += (M[s.b[k]].rotate * s.n) * s.w[k];
					ws += s.w[k];
				}
				if (ws <= 0.0f) continue;
				pp = pp / ws;
				if (R.hasPlane && (toBody(pp) - R.planeO) * R.planeN * R.keepSign < 0.0f) continue;   // the other half's part of the mesh
				const float nl = nn.Length();
				if (nl < 1e-4f) continue;
				SPp.push_back(pp);
				SPn.push_back(nn / nl);
			}
			struct Hit { float v; int i; float s; std::size_t k; };
			std::vector<Hit> outH, inH;
			int nIn = 0, nOut = 0;
			for (int i = 0; i < N && !SPp.empty(); ++i) {
				const auto& n = R.nodes[i];
				if (n.side == 0) continue;   // above the cut plane: no skin there
				const RE::NiPoint3 x = n.xs;
				std::size_t best = 0;
				float bd = 1e30f;
				for (std::size_t k = 0; k < SPp.size(); ++k) {
					const float d2 = (SPp[k] - x).SqrLength();
					if (d2 < bd) bd = d2, best = k;
				}
				const float sd = (x - SPp[best]) * SPn[best];   // + = outside the skin
				const float rD = std::max(n.r, n.si ? cfg.bowelSkinRadiusSI : cfg.bowelSkinRadiusLI);
				if (n.side == 2) {
					++nOut;
					if (sd < rD) inH.push_back({ rD - sd, i, sd, best });
				} else {
					++nIn;
					if (sd + rD > 0.0f) outH.push_back({ sd + rD, i, sd, best });
				}
			}
			auto ringSay = [&](const RE::NiPoint3& a_x) {
				const auto& W = R.wall;
				if (!W.ok || W.q.size() < 2) return std::string("no rings");
				const RE::NiPoint3 pb = toBody(a_x);
				const float d = (W.c0 - pb) * W.out;
				if (d <= 0.0f) return std::format("{:.1f} u above the cut", -d);
				const float qq = d / std::max(1.0f, W.depth);
				if (qq > W.q.back()) return std::format("{:.1f} u deep, q {:.2f} PAST the measured rings (to q {:.2f}) - cavity table only", d, qq, W.q.back());
				std::size_t k = 1;
				while (k + 1 < W.q.size() && W.q[k] < qq) ++k;
				const float t = std::clamp((qq - W.q[k - 1]) / std::max(1e-4f, W.q[k] - W.q[k - 1]), 0.0f, 1.0f);
				const RE::NiPoint3 c = W.cen[k - 1] + (W.cen[k] - W.cen[k - 1]) * t;
				RE::NiPoint3 rel = pb - c;
				rel -= W.out * (rel * W.out);
				const float rho = rel.Length();
				const float th = std::atan2(rel * W.w, rel * W.u);
				const float ri = WallAt(W.in[k - 1], th) + (WallAt(W.in[k], th) - WallAt(W.in[k - 1], th)) * t;
				const float rs = WallAt(W.skin[k - 1], th) + (WallAt(W.skin[k], th) - WallAt(W.skin[k - 1], th)) * t;
				return std::format("{:.1f} u deep, q {:.2f}, {:.0f} deg: r {:.1f} vs ring inner {:.1f} / skin {:.1f}", d, qq, th * 57.29578f, rho, ri, rs);
			};
			auto list = [&](std::vector<Hit>& a_h, const char* a_what) {
				std::sort(a_h.begin(), a_h.end(), [](const Hit& a, const Hit& b) { return a.v > b.v; });
				std::string s;
				for (std::size_t q = 0; q < a_h.size() && q < 6; ++q) {
					const auto& n = R.nodes[a_h[q].i];
					const RE::NiPoint3 pb = toBody(n.xs);
					s += std::format("{}{} {} {:.2f} u (centre {:+.2f} u from the skin, side {}{}, body ({:.0f},{:.0f},{:.0f}); rings: {})", q ? "; " : "", n.name, a_what,
						a_h[q].v, a_h[q].s, static_cast<int>(n.side), n.anchored ? ", ANCHORED" : "", pb.x, pb.y, pb.z, ringSay(n.xs));
				}
				return s;
			};
			logger::info("[SkinProbe] {} +{:.1f}s{} real skin '{}' ({} verts on this half): inside {} nodes, {} poke OUT of the skin{}{} | outside {} nodes, {} sink INTO the skin{}{}",
				R.name, R.age, R.asleep ? " (asleep)" : "", SP.shape, SPp.size(), nIn, outH.size(), outH.empty() ? "" : ": ", list(outH, "out by"), nOut, inH.size(),
				inH.empty() ? "" : ": ", list(inH, "in by"));
		}
		// island sleep (see RopeSet::asleep): 95th percentile of the loops' speed < 4 u/s for 0.5 s, not during the evisceration push
		if (physics) {
			std::vector<float> sp;
			sp.reserve(R.nodes.size());
			int still = 0;
			for (auto& n : R.nodes) {
				if (n.anchored) continue;
				const float v = (n.x - n.xp).Length() / std::max(h, 1e-4f);
				sp.push_back(v);
				still += v < 3.0f ? 1 : 0;
			}
			R.sleeping = still;
			float worstNow = 1.0f;   // [v8b] never fall asleep stretched (v8 log: one rope froze at x1.6)
			for (auto& e : R.edges) worstNow = std::max(worstNow, R.nodes[e.a].x.GetDistance(R.nodes[e.b].x) / e.rest);
			bool hasSI = false;
			for (auto& n : R.nodes) hasSI |= n.si;
			// [v9] not asleep while the small-intestine pressure still works (until 8 s)
			R.p95 = 0.0f;
			if (!sp.empty()) {
				const std::size_t k = std::min(sp.size() - 1, static_cast<std::size_t>(sp.size() * 0.95f));
				std::nth_element(sp.begin(), sp.begin() + k, sp.end());
				R.p95 = sp[k];
			}
			if (!sp.empty() && R.age > (hasSI ? (R.upper ? 8.0f : std::max(8.0f, cfg.bowelLowerPressEnd)) : 2.5f) && worstNow < 1.1f) {   // [v32q] lower: after its pressure
				R.calm = R.p95 < 4.0f ? R.calm + a_dt : 0.0f;
			} else {
				R.calm = 0.0f;
			}
			// [11/30 16:20 perf] stall sleep: still trembling long after the split, body lying still, not stretched
			const bool stallOn = cfg.ropeStallP95 > 0.0f && cfg.ropeStallAge > 0.0f;
			if (stallOn && !sp.empty() && R.age > cfg.ropeStallAge && worstNow < 1.15f && R.lastBodyMove < 0.3f && R.p95 < cfg.ropeStallP95) {
				R.stall += a_dt;
			} else {
				R.stall = 0.0f;
			}
			const bool stalled = R.calm <= 0.5f && R.stall > 1.5f;
			// [v32o] rest freeze: spilled (age >= fBowelRestAfter) and the body has lain still for fBowelRestStill - frozen whatever the loops
			// still do among themselves (no external energy reaches them, so any motion left is the constraints fighting = the wriggle)
			// the calm time (damping on) has to run fBowelRestStill first, then the loops must have slowed below fBowelRestP95 - or 3x that
			// time has passed (whatever still moves then is the constraints fighting, not a fall)
			const bool rest = !(R.calm > 0.5f || stalled) && cfg.bowelRestFreeze && R.calmT >= cfg.bowelRestStill &&
			                  (R.p95 < cfg.bowelRestP95 || R.calmT >= 3.0f * cfg.bowelRestStill);
			// [v49 test build] plan B: after the spill, the body still for fPlanBSettle (net speed under fPlanBStillSpeed) -> attached to the body,
			// whatever the loops still do among themselves (the constraint fight that wriggles) - let go the frame the body moves (above)
			const bool planBRest = planB && !held && R.age >= restAfter && R.stillT >= cfg.planBSettle &&
			                       (worstNow < cfg.planBMaxStretch || R.stillT >= 2.0f * cfg.planBSettle);
			if (planBRest && !(R.calm > 0.5f || stalled || rest)) {
				++R.planBAttaches;
				if (R.planBAttaches <= 20) {
					logger::info("[OrganRope] {} +{:.1f}s: plan B attached to the body (still {:.1f} s, body {:.1f} u/s {:.1f} deg/s; loops p95 {:.1f} u/s, stretch x{:.2f})",
						R.name, R.age, R.stillT, R.bLin, R.bAng, R.p95, worstNow);
				}
			}
			if (R.calm > 0.5f || stalled || rest || planBRest) {
				if (rest) {
					++R.restFreezes;
					if (R.restFreezes <= 20) {
						logger::info("[OrganRope] {} +{:.1f}s: rest freeze #{} (body still {:.1f} s, calm {:.1f} s; p95 {:.1f} u/s, stretch x{:.2f} - the island / stall sleep would not take it)",
							R.name, R.age, R.restFreezes, R.stillT, R.calmT, R.p95, worstNow);
					}
				}
				R.uterusAtSleep = uKnown ? us.sz : -1.0f;
				if (stalled) {
					++R.stallSleeps;
					logger::info("[OrganRope] {} +{:.1f}s: stall sleep (p95 {:.1f} u/s < {:.1f} for 1.5 s, body still, stretch x{:.2f})", R.name, R.age, R.p95, cfg.ropeStallP95, worstNow);
				}
				R.stall = 0.0f;
				R.asleep = true;
				++R.sleeps;
				R.sleepPos = bw.translate;   // [v34r] net-motion wake
				R.sleepRot = bw.rotate;
				R.sleepBody.resize(R.nodes.size());
				for (int i = 0; i < N; ++i) {
					auto& n = R.nodes[i];
					R.sleepBody[i] = toBody(n.xs);   // freeze where it is drawn (no last-frame hop)
					n.x = n.xs;
					n.xp = n.xs;
				}
			}
		}
		// bones: position + rotation that turns the rest tangent onto the current one (rings stay perpendicular to the tube)
		const RE::NiTransform rw = R.snap.on ? R.snap.rootWorld : R.root->world;
		if (R.snap.on) {
			R.outLocal.resize(R.nodes.size());
			R.outReady = true;
		}
		float worst = 1.0f;
		for (auto& e : R.edges) worst = std::max(worst, R.nodes[e.a].x.GetDistance(R.nodes[e.b].x) / e.rest);
		if (physics) R.maxStretch = std::max(R.maxStretch, worst);
		// displayed position: low-pass of the solver position (hides sub-frame tremble; jumps / teleports pass straight through)
		for (auto& n : R.nodes) {
			if (!physics || n.anchored || (n.x - n.xs).Length() > 10.0f) {
				n.xs = n.x;
			} else {
				n.xs += (n.x - n.xs) * 0.45f;
			}
		}
		for (int i = 0; i < N; ++i) {
			auto& n = R.nodes[i];
			const int a = n.prev >= 0 ? n.prev : i;
			const int b = n.next >= 0 ? n.next : i;
			RE::NiMatrix3 rot = Rbw;
			if (a != b) {
				const RE::NiPoint3 tRest = Rbw * (R.nodes[b].bind - R.nodes[a].bind);
				const RE::NiPoint3 tCur = R.nodes[b].xs - R.nodes[a].xs;
				rot = ShortestArc(tRest, tCur) * Rbw;
			}
			RE::NiTransform wt;
			wt.translate = n.xs;
			wt.rotate = rot;
			wt.scale = bw.scale * R.s2b.scale;
			if (R.snap.on) {
				auto& o = R.outLocal[static_cast<std::size_t>(i)];   // written to the bone by the main thread next frame (JoinRopes)
				o.translate = InvXf(rw, n.xs);
				o.rotate = rw.rotate.Transpose() * wt.rotate;
				o.scale = rw.scale != 0.0f ? wt.scale / rw.scale : 1.0f;
			} else {
				n.node->world = wt;
				n.node->local.translate = InvXf(rw, n.xs);
				n.node->local.rotate = rw.rotate.Transpose() * wt.rotate;
				n.node->local.scale = rw.scale != 0.0f ? wt.scale / rw.scale : 1.0f;
			}
		}
		R.age += a_dt;
		R.statT += a_dt;
		// [12/01 23:20] the loops on the contracted uterus (user 23:07 idea 2): every 4 s, 5 lines
		if ((uContact || uEvac || settleW > 0.0f) && R.uterusLogs < 5) {
			R.uterusLogT += a_dt;
			if (R.uterusLogT >= 4.0f) {
				R.uterusLogT = 0.0f;
				++R.uterusLogs;
				int inside = 0, onIt = 0;
				for (auto& n : R.nodes) {
					if (n.anchored || n.side != 1) continue;
					++inside;
					RE::NiPoint3 probe = n.x;
					if (us.PushOut(probe, n.r + kWallGap + 1.0f, 100.0f)) ++onIt;   // within 1 u of its surface
				}
				logger::info("[OrganRope] {} +{:.1f}s uterus x{:.2f} (smallest x{:.2f}): settle {:.2f}, {} of {} loops inside the half lie on it",
					R.name, R.age, us.sz, us.sMinSeen, settleW, onIt, inside);
			}
		}
		// [v34r] follow meter (user 21:02 'reacts late'): while the player holds the half or it moves (> 0.6 u a tick), mean world speed of
		// the body bone vs the loops outside the half and those inside it, once a second (30 lines a rope)
		if (!R.asleep && (held || R.lastBodyMove > 0.6f) && R.followLogs < 30) {
			R.followBody += R.lastBodyMove / std::max(a_dt, 1e-4f);
			for (auto& n : R.nodes) {
				if (n.anchored) continue;
				const float v = (n.x - n.xp).Length() / std::max(h, 1e-4f);
				if (n.side == 0 || n.side == 2) { R.followOut += v; ++R.followOutN; }
				else { R.followIn += v; ++R.followInN; }
			}
			++R.followN;
			R.followT += a_dt;
			if (R.followT >= 1.0f) {
				++R.followLogs;
				logger::info("[OrganRope] {} +{:.1f}s follow{}: body {:.0f} u/s | loops outside the half {:.0f} u/s ({} a tick), inside {:.0f} u/s ({} a tick) - mean over {} ticks",
					R.name, R.age, held ? (cfg.planBMoveSoft && cfg.bowelPlanB ? " (held, soft)" : " (held)") : "", R.followBody / R.followN, R.followOutN ? R.followOut / R.followOutN : 0.0f, R.followOutN / R.followN,
					R.followInN ? R.followIn / R.followInN : 0.0f, R.followInN / R.followN, R.followN);
				R.followT = R.followBody = R.followOut = R.followIn = 0.0f;
				R.followN = R.followOutN = R.followInN = 0;
			}
		}
		if (R.logs >= 8 && R.statT >= 10.0f) {   // [11/30 16:20 perf] why a rope is still awake
			R.statT = 0.0f;
			// [+ v37] which pushes still act on the loops now (after the spill: none = only gravity, constraints and contacts)
			std::string pushes;
			if (R.age < 4.0f) pushes += " split";
			if (R.age >= 3.0f && R.age < pressEnd) pushes += " pressure";
			if (!R.upper && cfg.bowelUterusLane && pushFade > 0.0f) pushes += std::format(" lane x{:.2f}", pushFade);
			if (!R.upper && cfg.bowelUterusEvac && pushFade > 0.0f) pushes += std::format(" uterus x{:.2f}", pushFade);
			if (settleW > 0.0f) pushes += " settle";
			logger::info("[OrganRope] {} +{:.0f}s status: {} | p95 {:.1f} u/s, {} still of {} | sleeps {} (stall {}), wakes {}, body moved {:.2f} u last tick | pushes now:{}{} | [v39] mesentery let go {} loops, boundary speed taken out {} node-steps",
				R.name, R.age, R.asleep ? "asleep" : "AWAKE", R.p95, R.sleeping, R.nodes.size(), R.sleeps, R.stallSleeps, R.wakes, R.lastBodyMove,
				pushes.empty() ? " none (gravity only)" : pushes, (!R.upper && laneWall) ? " | lane wall ON" : "", R.mesFreed, R.dbgInel);
			R.dbgInel = 0;
			// [v34q diag] 20:38 run: 3 lower ropes (of 18) awake for 100+ s with the body still (p95 1.5-60 u/s) - which loops move, where
			// they are (side / depth below the opening / radius vs the ring-0 skin) and whether an edge to them crosses the wall
			if (!R.asleep && R.lastBodyMove < 0.2f && R.age > 20.0f) {
				std::vector<std::pair<float, int>> sp;
				sp.reserve(R.nodes.size());
				for (int i = 0; i < static_cast<int>(R.nodes.size()); ++i) {
					const auto& n = R.nodes[i];
					if (!n.anchored) sp.emplace_back((n.x - n.xp).Length() / std::max(h, 1e-4f), i);
				}
				std::sort(sp.begin(), sp.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
				std::vector<char> cross(R.nodes.size(), 0);
				for (auto& e : R.edges) {
					const auto& A = R.nodes[e.a];
					const auto& B = R.nodes[e.b];
					if ((A.side == 1 && B.side == 2) || (A.side == 2 && B.side == 1)) cross[e.a] = cross[e.b] = 1;
				}
				float worstNow = 1.0f;
				for (auto& e : R.edges) worstNow = std::max(worstNow, R.nodes[e.a].x.GetDistance(R.nodes[e.b].x) / e.rest);
				std::string s;
				for (std::size_t q = 0; q < sp.size() && q < 5; ++q) {
					const auto& n = R.nodes[sp[q].second];
					float dep = 0.0f, rho = 0.0f, rSkin = 0.0f;
					if (R.wall.ok && !R.wall.skin.empty()) {
						const RE::NiPoint3 rel = toBody(n.x) - R.wall.c0;
						const float al = rel * R.wall.out;
						const RE::NiPoint3 rr = rel - R.wall.out * al;
						dep = -al;
						rho = rr.Length();
						rSkin = rho > 1e-3f ? WallAt(R.wall.skin[0], WallIx(std::atan2(rr * R.wall.w, rr * R.wall.u))) : 0.0f;
					}
					s += std::format("{}{} {:.0f} u/s (side {}, {:+.1f} u below the opening, r {:.1f} vs ring-0 skin {:.1f}, {:.1f} u over the floor{}{})",
						q ? "; " : "", n.name, sp[q].first, static_cast<int>(n.side), dep, rho, rSkin, n.x.z - floorZ, n.touch ? ", touching" : "",
						cross[sp[q].second] ? ", EDGE THROUGH THE WALL" : "");
				}
				int nCross = 0;
				for (char c : cross) nCross += c;
				logger::info("[OrganRope] {} +{:.0f}s awake while the body lies still: stretch now x{:.2f}, calm {:.2f} s, nodes on a through-wall edge {} | fastest: {}",
					R.name, R.age, worstNow, R.calm, nCross, s);
			}
		}
		if ((R.logs < 8 && R.age > 1.0f * (R.logs + 1)) || (R.logs >= 8 && R.logs < 16 && R.age > 5.0f * (R.logs - 6))) {   // [v32m] + every 5 s to 50 s
			++R.logs;
			float lowest = 1e9f, moving = 0.0f;
			const RopeNode* fast = nullptr;
			for (auto& n : R.nodes) {
				lowest = std::min(lowest, n.x.z);
				const float sp = (n.x - n.xp).Length() / std::max(h, 1e-4f);
				if (sp > moving) {
					moving = sp;
					fast = &n;
				}
			}
			{   // [v9] how much of each bowel lies outside the half (the user's "how much spills")
				int siN = 0, siOut = 0, liN = 0, liOut = 0;
				float far = 0.0f;
				for (auto& n : R.nodes) {
					const float d = R.hasPlane ? (toBody(n.x) - R.planeO) * R.planeN * R.keepSign : 1.0f;
					(n.si ? siN : liN) += 1;
					if (d < 0.0f) {
						(n.si ? siOut : liOut) += 1;
						far = std::max(far, -d);
					}
				}
				int sd[4] = { 0, 0, 0, 0 };
				for (auto& n : R.nodes) sd[std::min<int>(n.side, 3)] += 1;
				// [11/30 18:20 diagnostics] user 18:07: inner parts still seem to come out THROUGH the halves along the cut. Nodes are
				// held, but the tube between an inside node and an outside node (both under the opening) runs through the wall; and past
				// the measured rings only the generic cavity table holds the loops
				int chords = 0, deepIn = 0, deepOut = 0;
				float drapeMax = 0.0f;
				std::string diagW, diagB;
				if (R.wall.ok && R.wall.q.size() >= 2) {
					auto depthOf = [&](const RopeNode& a_n) { return (R.wall.c0 - toBody(a_n.x)) * R.wall.out; };
					for (auto& e : R.edges) {
						const auto& A = R.nodes[e.a];
						const auto& B = R.nodes[e.b];
						if (((A.side == 1 && B.side == 2) || (A.side == 2 && B.side == 1)) && depthOf(A) > 0.0f && depthOf(B) > 0.0f) ++chords;
					}
					const float qMax = R.wall.q.back() * std::max(1.0f, R.wall.depth);
					// [v32m diag] world heights: the opening centre vs the lowest node outside the rim's footprint (radial > ring-0 skin)
					{
						const RE::NiPoint3 cw = toWorld(R.wall.c0);
						float r0 = 0.0f;
						for (float v : R.wall.skin[0]) r0 = std::max(r0, v);
						float lowZ = 1e9f; int lowSide = -1; float lowD = 0.0f;
						for (auto& n : R.nodes) {
							const RE::NiPoint3 pb = toBody(n.x);
							const RE::NiPoint3 rel = pb - R.wall.c0;
							const float al = rel * R.wall.out;
							const RE::NiPoint3 rr = rel - R.wall.out * al;
							if (rr.Length() <= r0 + 0.5f) continue;
							if (n.x.z < lowZ) { lowZ = n.x.z; lowSide = n.side; lowD = -al; }
						}
						// the DRAWN bones (what the mesh follows) - lowest of all, anywhere
						float boneLow = 1e9f; std::string boneName;
						for (auto& n : R.nodes) {
							if (n.node && (R.snap.on ? n.xs.z : n.node->world.translate.z) < boneLow) { boneLow = R.snap.on ? n.xs.z : n.node->world.translate.z; boneName = n.name; }
						}
						float nodeLow = 1e9f;
						for (auto& n : R.nodes) nodeLow = std::min(nodeLow, n.x.z);
						diagB = std::format(" | lowest rope node z {:.1f}, lowest drawn bone z {:.1f} ({})", nodeLow, boneLow, boneName);
						diagW = std::format(" | opening centre z {:.1f}, rim lowest z {:.1f}, ring-0 skin r {:.1f}; lowest node outside the rim footprint z {:.1f} ({:+.1f} vs the opening, depth {:.1f}, side {})",
							cw.z, R.dbgRimLowZ, r0, lowZ < 1e8f ? lowZ : 0.0f, lowZ < 1e8f ? lowZ - cw.z : 0.0f, lowD, lowSide);
					}
					for (auto& n : R.nodes) {
						if (n.side == 2) drapeMax = std::max(drapeMax, depthOf(n));   // [v32m] how far an outside loop hangs below the rim
						if (n.anchored || depthOf(n) <= qMax) continue;
						(n.side == 2 ? deepOut : deepIn) += 1;
					}
				}
				// [v32p diag] user 22:44 (lower half: the loops seem caught inside, half out): which constraint is at its limit -
				// mesentery tether / long-range attachment taut (>= 97 %), for the loops beyond the cut and those still inside
				{
					int tOut = 0, tIn = 0, lOut = 0, lIn = 0;
					std::vector<char> tt(R.nodes.size(), 0), lt(R.nodes.size(), 0);
					for (auto& T : R.teths) {
						const auto& n = R.nodes[T.j];
						if (n.x.GetDistance(toWorld(T.rootBody)) >= 0.97f * T.L) tt[T.j] = 1;
					}
					for (auto& L : R.lras) {
						if (R.nodes[L.j].x.GetDistance(R.nodes[L.a].x) >= 0.97f * L.d) lt[L.j] = 1;
					}
					for (std::size_t i = 0; i < R.nodes.size(); ++i) {
						const float d = R.hasPlane ? (toBody(R.nodes[i].x) - R.planeO) * R.planeN * R.keepSign : 1.0f;
						if (tt[i]) (d < 0.0f ? tOut : tIn) += 1;
						if (lt[i]) (d < 0.0f ? lOut : lIn) += 1;
					}
					diagB += std::format(" | taut: mesentery {} out / {} in, gut-length (LRA) {} out / {} in", tOut, tIn, lOut, lIn);
				}
				diagB += std::format(" | opening-band hold: {} node-steps held inside the rim footprint, {} let fall beside the rim", R.dbgHoldIn, R.dbgHoldOut);
				R.dbgHoldIn = R.dbgHoldOut = 0;
				diagB += std::format(" | beside-the-rim loops ({} node-steps): pushed UP by edges {:.0f}, bends {:.0f}, tethers {:.0f}, contacts {:.0f}, uterus/lane {:.0f}, wall/cup {:.0f}, floor {:.0f}, band hold {:.0f} u in total; pushed down {:.0f} u",
					R.dbgOverN, R.dbgUp[0], R.dbgUp[1], R.dbgUp[2], R.dbgUp[3], R.dbgUp[4], R.dbgUp[5], R.dbgUp[6], R.dbgUp[7], R.dbgUp[9]);
				for (auto& u : R.dbgUp) u = 0.0f;
				R.dbgOverN = 0;
				logger::info("[OrganRope] {}   outside the half: small intestine {}/{} ({:.0f}%), colon {}/{} ({:.0f}%), farthest {:.1f} u out | wall {}: inside {}, draping outside the skin {}, beyond the cut {} | through-wall edges {}, past the measured rings: inside {} / outside {} | opening {} , outside loops hang down to {:.1f} u below the rim | beyond the skin radius under the opening: {} nodes ({} classed inside), deepest {:.1f} u{}",
					R.name, siOut, siN, siN ? 100.0f * siOut / siN : 0.0f, liOut, liN, liN ? 100.0f * liOut / liN : 0.0f, far, R.wall.ok ? "on" : "off", sd[1] + sd[3], sd[2], sd[0],
					chords, deepIn, deepOut, R.cupUp ? "UP (cup)" : "not up", drapeMax, R.dbgOut, R.dbgOutIn, R.dbgOutDeep, diagW + diagB);
			}
			if (fast && moving > 60.0f) {   // [v8c] which loop moves and what it touches (wriggle hunt)
				const float dIn = R.hasPlane ? (toBody(fast->x) - R.planeO) * R.planeN * R.keepSign : 0.0f;
				logger::info("[OrganRope] {}   fastest = {} ({:.0f} u/s): {:.1f} u above floor, depth in the half {:+.1f} u, touching {}, body moved {:.2f} u last tick",
					R.name, fast->name, moving, fast->x.z - floorZ, dIn, fast->touch ? "yes" : "no", R.lastBodyMove);
			}
			logger::info("[OrganRope] {} +{:.1f}s: lowest node z {:.1f} (floor {:.1f}), worst stretch x{:.3f} (now x{:.3f}), fastest node {:.1f} u/s, {} still{}{}",
				R.name, R.age, lowest, floorZ, R.maxStretch, worst, moving, R.sleeping, R.asleep ? ", ISLAND ASLEEP" : "", R.carried ? ", carried over" : "");
		}
	}

	bool OrganChains::LumpFor(std::string_view a_bone, Lump& a_out)
	{
		for (const auto& r : kLumps) {
			if (a_bone.starts_with(r.prefix)) {
				a_out = r.lump;
				return true;
			}
		}
		return false;
	}

	int OrganChains::GutIndex(std::string_view a_bone)
	{
		if (a_bone.starts_with("BSF_SI_C")) {
			int i = 0;
			for (char ch : a_bone.substr(8)) {
				if (ch < '0' || ch > '9') {
					return -1;
				}
				i = i * 10 + (ch - '0');
			}
			return i;
		}
		if (a_bone == "BSF_LI_CEC") return 100;
		if (a_bone == "BSF_LI_TRR") return 101;
		if (a_bone == "BSF_LI_TRL") return 102;
		if (a_bone == "BSF_LI_SIG") return 103;
		return -1;
	}

	void OrganChains::Register(Chain&& a_chain)
	{
		// links between gut neighbours present in this chain (the small intestine's last lump -> caecum = 100 when both are here)
		int maxSI = -1;
		for (auto& n : a_chain.nodes) {
			if (n.gut >= 0 && n.gut < 100) maxSI = std::max(maxSI, n.gut);
		}
		for (std::size_t i = 0; i < a_chain.nodes.size(); ++i) {
			for (std::size_t j = 0; j < a_chain.nodes.size(); ++j) {
				const int gi = a_chain.nodes[i].gut, gj = a_chain.nodes[j].gut;
				if (gi < 0 || gj < 0 || i == j) continue;
				const bool next = (gj == gi + 1 && (gi < 100) == (gj < 100)) || (gi == maxSI && gj == 100);
				if (next) {
					a_chain.links.emplace_back(static_cast<int>(i), static_cast<int>(j));
					a_chain.linkRest.push_back(std::max(1.0f, a_chain.nodes[i].x.GetDistance(a_chain.nodes[j].x)));
				}
			}
		}
		int dyn = 0;
		std::string depths;
		for (auto& n : a_chain.nodes) {
			// per-lump randomness: no two lumps swing alike
			n.freqMul = U(0.7f, 1.3f);
			n.zeta = n.lump.zeta * U(0.6f, 1.3f);
			n.spillMul = U(0.6f, 1.4f);
			n.spillJitter = RandUnit() * 0.7f;
			n.tiltAxis = RandUnit();
			n.tilt = U(-0.45f, 0.45f) * n.lump.soft;
			n.kick = RandUnit() * U(15.0f, 55.0f) * n.lump.soft;
			if (n.dynamic) {
				++dyn;
				depths += std::format(" {}:{:.1f}", n.node ? n.node->name.c_str() : "?", n.depth);
			}
		}
		// [v8] cut re-applied: the lumps keep where they were and how they move (no second kick, no snap back to the rest place)
		{
			const Chain* donor = nullptr;
			for (auto& o : _chains) {
				if (o.name == a_chain.name && o.age > 0.0f) donor = &o;
			}
			if (!donor) {
				for (auto& d : _droppedChains) {
					if (d.c.name == a_chain.name && _clock - d.t < 2.0f) donor = &d.c;
				}
			}
			if (donor) {
				int got = 0;
				for (auto& n : a_chain.nodes) {
					if (!n.node) continue;
					for (auto& o : donor->nodes) {
						if (o.node && o.started && o.node->name == n.node->name) {
							n.x = o.x;
							n.v = o.v;
							n.restPrev = o.restPrev;
							n.started = true;
							n.freqMul = o.freqMul;
							n.zeta = o.zeta;
							n.spillMul = o.spillMul;
							n.spillJitter = o.spillJitter;
							n.tiltAxis = o.tiltAxis;
							n.tilt = o.tilt;
							n.kick = o.kick;
							n.outLatch = o.outLatch;   // [v34k]
							n.sepOff = o.sepOff;       // [v34k-4]
							++got;
							break;
						}
					}
				}
				a_chain.age = donor->age;
				a_chain.logs = donor->logs;
				a_chain.maxTravel = donor->maxTravel;
				a_chain.stillT = donor->stillT;          // [v32o]
				a_chain.calmLogged = donor->calmLogged;
				logger::info("[OrganChain] {} re-registered (cut re-applied): {} lumps carried over (age {:.1f}s)", a_chain.name, got, a_chain.age);
				for (auto it = _droppedChains.begin(); it != _droppedChains.end(); ++it) {
					if (&it->c == donor) {
						_droppedChains.erase(it);
						break;
					}
				}
				_chains.push_back(std::move(a_chain));
				return;
			}
		}
		if (TakeCarry(a_chain)) {   // [v49h38] see RegisterRope
			_chains.push_back(std::move(a_chain));
			return;
		}
		logger::info("[OrganChain] {} registered: {} lumps ({} spring), {} links, {} proxies, plane {}, rest depth in the half (u):{}", a_chain.name,
			a_chain.nodes.size(), dyn, a_chain.links.size(), a_chain.proxies.size(), a_chain.hasPlane ? "yes" : "no", depths);
		_chains.push_back(std::move(a_chain));
	}

	namespace
	{
		// [v12 11/30] see OrganChains::Guard
		constexpr float kGuardGap = 0.5f, kGuardMaxShift = 6.0f, kGuardMinScale = 0.8f;
		void TickGuard(OrganChains::Chain& a_c, float a_dt)
		{
			auto& G = *a_c.guard;
			if (!G.wallBone || G.q.size() < 2 || G.samples.empty()) {
				return;
			}
			G.age += a_dt;
			const auto& bw = G.wallBone->world;
			// skinning matrices of this frame (proxies already written this frame)
			std::vector<RE::NiTransform> M(G.bones.size());
			for (std::size_t i = 0; i < G.bones.size(); ++i) {
				if (G.bones[i].node) M[i] = G.bones[i].node->world * G.bones[i].s2b;
			}
			std::vector<RE::NiPoint3> P(G.samples.size());
			RE::NiPoint3 c{};
			for (std::size_t i = 0; i < G.samples.size(); ++i) {
				const auto& sm = G.samples[i];
				RE::NiPoint3 p{};
				float ws = 0.0f;
				for (int k = 0; k < 4; ++k) {
					if (sm.w[k] <= 0.0f || sm.b[k] >= M.size() || !G.bones[sm.b[k]].node) continue;
					p += Xf(M[sm.b[k]], sm.v) * sm.w[k];
					ws += sm.w[k];
				}
				P[i] = ws > 0.0f ? p / ws : p;
				c += P[i];
			}
			c = c / static_cast<float>(P.size());
			const float bs = bw.scale != 0.0f ? bw.scale : 1.0f;
			// [v49h] inner mode: the first frame records how far each sample already lies past the inner wall (organs that touch the wall at
			// rest - the liver on the diaphragm, the bowel on the flank); those may stay where they were, never go further out
			const bool needAllow = G.inner && G.allow.size() != P.size();
			if (needAllow) G.allow.assign(P.size(), 0.0f);
			auto eval = [&](const RE::NiPoint3& a_d, float a_s, RE::NiPoint3& a_dir) {
				const RE::NiPoint3 dW = bw.rotate * (a_d * bs);
				float mp = -1e9f;
				for (std::size_t si = 0; si < P.size(); ++si) {
					const auto& p0 = P[si];
					const RE::NiPoint3 qw = c + (p0 - c) * a_s + dW;
					const RE::NiPoint3 q = InvXf(bw, qw);
					const float dep = (G.c0 - q) * G.out;
					const float qq = dep / std::max(1.0f, G.depth);
					if (dep <= 0.0f || qq > G.q.back()) continue;
					std::size_t k = 1;
					while (k + 1 < G.q.size() && G.q[k] < qq) ++k;
					const float t = std::clamp((qq - G.q[k - 1]) / std::max(1e-4f, G.q[k] - G.q[k - 1]), 0.0f, 1.0f);
					const RE::NiPoint3 cc = G.cen[k - 1] + (G.cen[k] - G.cen[k - 1]) * t;
					RE::NiPoint3 rel = q - cc;
					rel -= G.out * (rel * G.out);
					const float a = rel * G.u, b = rel * G.w;
					const float rho = std::sqrt(a * a + b * b);
					const float th = std::atan2(b, a);
					const float rs = WallAt(G.skin[k - 1], th) + (WallAt(G.skin[k], th) - WallAt(G.skin[k - 1], th)) * t;
					if (rs < 1.0f || rho < 1e-3f) continue;
					float pr = rho - (rs - kGuardGap);
					if (needAllow && a_d.SqrLength() < 1e-8f && a_s == 1.0f) G.allow[si] = std::max(0.0f, pr + 0.05f);
					if (G.inner && si < G.allow.size()) pr -= G.allow[si];
					if (pr > mp) {
						mp = pr;
						a_dir = rel / rho;
					}
				}
				return mp;
			};
			RE::NiPoint3 dir{};
			{
				RE::NiPoint3 d0{};
				G.rawNow = eval(RE::NiPoint3{}, 1.0f, d0);   // [12/01 23:35] the organ as it is, no correction
			}
			float cur = eval(G.d, G.s, dir);
			const float before = cur;
			if (cur > 0.0f) {
				RE::NiPoint3 d2 = G.d - dir * (cur + 0.1f);
				if (d2.Length() > kGuardMaxShift) d2 = d2 * (kGuardMaxShift / d2.Length());
				RE::NiPoint3 dir2{};
				const float e2 = eval(d2, G.s, dir2);
				if (e2 < cur - 0.01f) {
					G.d = d2, cur = e2;
				} else if (G.s > kGuardMinScale) {
					const float s2 = std::max(kGuardMinScale, G.s - 0.03f);
					const float e3 = eval(G.d, s2, dir2);
					if (e3 < cur - 0.01f) G.s = s2, cur = e3;
				}
				++G.corrected;
			} else if (cur < -0.6f && (G.d.SqrLength() > 1e-4f || G.s < 1.0f)) {
				const RE::NiPoint3 d2 = G.d * 0.94f;
				const float s2 = std::min(1.0f, G.s + 0.01f);
				RE::NiPoint3 dir2{};
				if (eval(d2, s2, dir2) <= -0.2f) G.d = d2, G.s = s2;
			}
			G.worstSeen = std::max(G.worstSeen, before);
			// [v32p] the 5 s window (Hollow.bOrganGuardWhole check): did anything stay past the skin while the body moved?
			{
				G.winMax = std::max(G.winMax, cur);
				G.winRaw = std::max(G.winRaw, G.rawNow);
				G.winPast += cur > 0.05f ? 1 : 0;
				++G.winFrames;
				G.winT += a_dt;
				if (G.winT >= 5.0f) {
					const bool mark = std::abs(G.age - 10.0f) < 2.6f || std::abs(G.age - 30.0f) < 2.6f || std::abs(G.age - 60.0f) < 2.6f;
					if ((G.winPast > 0 || mark) && G.winLogs < 40) {
						++G.winLogs;
						logger::info("[OrganGuard] {} +{:.0f}s last 5 s: past the {} after the guard {:.2f} u in {} of {} frames (uncorrected up to {:.1f} u) | shift {:.1f} u, scale {:.2f}",
							G.name, G.age, G.inner ? "inner wall" : "skin", std::max(0.0f, G.winMax), G.winPast, G.winFrames, std::max(0.0f, G.winRaw), G.d.Length(), G.s);
					}
					G.winMax = G.winRaw = -1e9f;
					G.winT = 0.0f;
					G.winPast = G.winFrames = 0;
				}
			}
			G.maxShift = std::max(G.maxShift, G.d.Length());
			G.minScale = std::min(G.minScale, G.s);
			if (G.d.SqrLength() > 1e-6f || G.s < 0.999f) {
				const RE::NiPoint3 dW = bw.rotate * (G.d * bs);
				for (auto& p : a_c.proxies) {
					auto& T = p.node->world;
					T.translate = c + (T.translate - c) * G.s + dW;
					T.scale *= G.s;
					// local too, so an engine update after us keeps it (the own local is restored before the next tick)
					const auto& pw = p.parent->world;
					const float ps = pw.scale != 0.0f ? pw.scale : 1.0f;
					p.node->local.rotate = pw.rotate.Transpose() * T.rotate;
					p.node->local.translate = pw.rotate.Transpose() * (T.translate - pw.translate) / ps;
					p.node->local.scale = T.scale / ps;
				}
			}
			if (G.logs < 4 && (G.age > 1.0f + 2.0f * G.logs)) {
				++G.logs;
				// [12/02 08:05] where the uncorrected organ passes the skin (depth share q of the measured rings, angle round the axis
				// from u toward w, organ radius vs skin radius) - the 12/01 23:58 uterus read 5 u past at keep <= 0.6
				std::string where;
				{
					struct W { float pr, qq, th, rho, rs; };
					std::vector<W> ws;
					for (const auto& p0 : P) {
						const RE::NiPoint3 q = InvXf(bw, p0);
						const float dep = (G.c0 - q) * G.out;
						const float qq = dep / std::max(1.0f, G.depth);
						if (dep <= 0.0f || qq > G.q.back()) continue;
						std::size_t k = 1;
						while (k + 1 < G.q.size() && G.q[k] < qq) ++k;
						const float t = std::clamp((qq - G.q[k - 1]) / std::max(1e-4f, G.q[k] - G.q[k - 1]), 0.0f, 1.0f);
						const RE::NiPoint3 cc = G.cen[k - 1] + (G.cen[k] - G.cen[k - 1]) * t;
						RE::NiPoint3 rel = q - cc;
						rel -= G.out * (rel * G.out);
						const float a = rel * G.u, b = rel * G.w;
						const float rho = std::sqrt(a * a + b * b);
						const float th = std::atan2(b, a);
						const float rs = WallAt(G.skin[k - 1], th) + (WallAt(G.skin[k], th) - WallAt(G.skin[k - 1], th)) * t;
						if (rs < 1.0f) continue;
						ws.push_back({ rho - (rs - kGuardGap), qq, th * 57.29578f, rho, rs });
					}
					std::sort(ws.begin(), ws.end(), [](const W& x, const W& y) { return x.pr > y.pr; });
					int over = 0;
					for (const auto& x : ws) over += x.pr > 0.0f ? 1 : 0;
					where = std::format(" | {} of {} samples past (rings to q {:.2f}):", over, ws.size(), G.q.back());
					for (std::size_t i = 0; i < std::min<std::size_t>(4, ws.size()); ++i) {
						where += std::format(" q{:.2f}/{:.0f}deg r{:.1f} vs skin {:.1f}", ws[i].qq, ws[i].th, ws[i].rho, ws[i].rs);
					}
				}
				float allowMax = 0.0f;
				int allowN = 0;
				for (float x : G.allow) allowMax = std::max(allowMax, x), allowN += x > 0.0f ? 1 : 0;
				if (G.inner) where += std::format(" | inner wall: {} samples past it at rest (up to {:.1f} u, kept there)", allowN, allowMax);
				logger::info("[OrganGuard] {} +{:.1f}s: worst beyond the {} {:.1f} u so far, now {:.1f} u | shift {:.1f} u (max {:.1f}), scale {:.2f} (min {:.2f}), {} frame(s) corrected{}",
					G.name, G.age, G.inner ? "inner wall" : "skin", G.worstSeen, cur, G.d.Length(), G.maxShift, G.s, G.minScale, G.corrected, where);
			}
		}
	}

	float OrganChains::LaneY(float a_z)
	{
		float X, y0, y1;
		CavityAt(a_z, X, y0, y1);
		return std::min(y0 + std::max(0.0f, Settings::Get().bowelLaneRoom), y1);
	}

	bool OrganChains::RopeInside(RE::FormID a_actor, bool a_upper, std::vector<std::pair<RE::NiPoint3, float>>& a_out) const
	{
		const_cast<OrganChains*>(this)->JoinRopes();   // [v34d] reads the loops' positions
		const std::string name = std::format("bowel {:08X} {}", a_actor, a_upper ? "upper" : "lower");
		const RopeSet* src = nullptr;
		for (const auto& r : _ropes) {
			if (r.name == name && r.started) src = &r;
		}
		if (!src) {
			for (const auto& d : _droppedRopes) {
				if (d.r.name == name && d.r.started && _clock - d.t < 2.0f) src = &d.r;
			}
		}
		if (!src) return false;
		for (const auto& n : src->nodes) {
			if (n.side == 1 || n.side == 3) a_out.emplace_back(n.x, n.r);
		}
		return true;
	}

	std::vector<OrganChains::RopeSet> OrganChains::TakeRopes(RE::FormID a_actor)
	{
		JoinRopes();   // no rope step may run while the list changes
		std::vector<RopeSet> out;
		for (auto it = _ropes.begin(); it != _ropes.end();) {
			auto a = it->actor.get();
			if (a && a->GetFormID() == a_actor) {
				out.push_back(std::move(*it));
				it = _ropes.erase(it);
			} else {
				++it;
			}
		}
		std::erase_if(_droppedRopes, [&](const Dropped& d) {
			auto a = d.r.actor.get();
			return a && a->GetFormID() == a_actor;
		});
		return out;
	}

	void OrganChains::JoinRopes()
	{
		if (_ropeBatch.valid()) {
			_ropeBatch.get();
		}
		for (auto& R : _ropes) {
			if (R.stepMs > 0.0) {
				if (R.stepAwake) {
					_perf.awakeMs += R.stepMs;
					++_perf.awake;
					_perf.nodesAwake += R.nodes.size();
				}
				R.stepMs = 0.0;
			}
			if (!R.outReady) {
				continue;
			}
			R.outReady = false;
			if (!R.root || R.outLocal.size() != R.nodes.size()) {
				continue;
			}
			{   // [v49h27] the root is no longer held (WeakNi.h): write only while it is still the actor's live 3D
				auto a = R.actor.get();
				if (!a || a->Get3D() != R.root.get()) {
					continue;
				}
			}
			const auto& rw = R.root->world;
			for (std::size_t i = 0; i < R.nodes.size(); ++i) {
				if (auto* node = R.nodes[i].node.get()) {
					node->local = R.outLocal[i];
					node->world = rw * R.outLocal[i];
				}
			}
		}
	}

	// [v49h4 12/08] the real ground under a rope (see RopeSet::groundZ): one ray every 0.25 s from just above the rope's highest loop
	// (or the body bone) straight down, actor bodies passed - the same ray the lumps and the blood pools use
	void OrganChains::RopeGround(RopeSet& R, float a_dt)
	{
		const auto& cfg = Settings::Get();
		if (!cfg.organRayFloor || !R.bodyBone || R.nodes.empty()) return;
		R.groundAge += a_dt;
		if (R.groundAge < 0.25f) return;
		R.groundAge = 0.0f;
		auto a = R.actor.get();
		if (!a) return;
		RE::NiPoint3 mid{};
		float top = R.bodyBone->world.translate.z;
		int n = 0;
		for (const auto& nd : R.nodes) {
			mid += nd.x;
			top = std::max(top, nd.x.z);
			++n;
		}
		mid = mid * (1.0f / static_cast<float>(n));
		RE::NiPoint3 hit{};
		std::string met;
		const RE::NiPoint3 from{ mid.x, mid.y, top + 12.0f };
		const bool ok = SceneUtil::FloorBelow(a->GetParentCell(), from, 800.0f, hit, R.groundLogs < 4 ? &met : nullptr, nullptr, true);
		if (R.groundLogs < 4 && (ok != R.groundOk || (ok && std::abs(hit.z - R.groundZ) > 8.0f))) {
			++R.groundLogs;
			float boneFloor = 1e9f;
			for (auto& b : R.floorBones) {
				if (b) boneFloor = std::min(boneFloor, b->world.translate.z - kFloorAboveSpine);
			}
			if (ok) {
				logger::info("[OrganRope] {} +{:.1f}s: real ground under the loops z {:.1f} (ray from z {:.1f}) | trunk-bone estimate {:.1f} = {:+.1f} u off | ray met: {}",
					R.name, R.age, hit.z, from.z, boneFloor, boneFloor - hit.z, met);
			} else {
				logger::info("[OrganRope] {} +{:.1f}s: no ground within 800 u under the loops - trunk-bone estimate {:.1f} used", R.name, R.age, boneFloor);
			}
		}
		R.groundOk = ok;
		if (ok) R.groundZ = hit.z;
	}

	void OrganChains::FillSnap(RopeSet& R)
	{
		const auto& cfg = Settings::Get();
		auto& S = R.snap;
		S.on = true;
		S.bodyWorld = R.bodyBone->world;
		S.rootWorld = R.root->world;
		S.floorZ.clear();
		for (auto& b : R.floorBones) {
			S.floorZ.push_back(b ? b->world.translate.z : 1.0e9f);
		}
		S.limbZ.clear();
		for (auto& [b, off] : R.limbFloor) {
			S.limbZ.push_back(b && b->parent ? b->world.translate.z : 1.0e9f);
		}
		if (R.skinProbe) {
			auto& SP = *R.skinProbe;
			S.probeWorld.resize(SP.bones.size());
			for (std::size_t i = 0; i < SP.bones.size(); ++i) {
				if (SP.bones[i].node) {
					S.probeWorld[i] = SP.bones[i].node->world;
				}
			}
		}
		S.haveUterus = false;
		if (!R.upper && (cfg.bowelUterusContact || cfg.bowelSettle > 0.0f || cfg.bowelUterusEvac)) {
			if (auto ua = R.actor.get()) {
				if (!S.us) {
					S.us = std::make_shared<Geo::UterusShape>();
				}
				S.haveUterus = Geo::GetUterusShape(ua->GetFormID(), *S.us);
			}
		}
		S.held = false;
		if (auto* pc = RE::PlayerCharacter::GetSingleton()) {
			auto g = pc->GetGrabbedRef();
			auto me = R.actor.get();
			S.held = g && me && g.get() == me.get();
		}
	}

	void OrganChains::Tick(float a_dt)
	{
		if (a_dt <= 0.0f) {
			return;
		}
		_clock += a_dt;
		JoinRopes();   // [v34d] last frame's rope steps: wait (normally long done) and write their bones
		struct RopeLaunch   // [v34g] runs last (declared before the chains' GuardRun, so destroyed after it - also on the early returns)
		{
			std::function<void()> go;
			~RopeLaunch()
			{
				if (go) {
					go();
				}
			}
		} ropeLaunch;
		std::erase_if(_droppedRopes, [&](const Dropped& d) { return _clock - d.t > 2.0f; });
		std::erase_if(_droppedChains, [&](const DroppedChain& d) { return _clock - d.t > 2.0f; });
		for (auto it = _ropes.begin(); it != _ropes.end();) {
			auto a = it->actor.get();
			auto* root3D = a ? a->Get3D() : nullptr;
			bool alive = a && !SceneUtil::Gone(a.get()) && root3D && root3D == it->root.get() && it->bodyBone && it->bodyBone->parent;   // [v49h44] Gone
			if (alive) {
				for (auto& n : it->nodes) {
					if (!n.node || !n.node->parent) {
						alive = false;
						break;
					}
				}
			}
			if (!alive) {
				logger::info("[OrganRope] {} dropped (actor / 3D / cut gone) after {:.1f}s, worst stretch x{:.3f}", it->name, it->age, it->maxStretch);
				if (it->started && a && !SceneUtil::Gone(a.get())) {   // [v49h44] a removed (disabled / deleted) half keeps nothing
					// kept for 2 s: a re-applied cut of the same half takes over this state (see RegisterRope)
					bool newer = false;
					for (auto& o : _ropes) newer |= (&o != &*it && o.name == it->name);
					if (!newer) {
						Dropped d{ _clock, std::move(*it) };
						d.r.root.reset();
						d.r.bodyBone.reset();
						d.r.floorBones.clear();
						for (auto& n : d.r.nodes) n.node.reset();
						_droppedRopes.push_back(std::move(d));
					}
				}
				it = _ropes.erase(it);
				continue;
			}
			++it;
		}
		// [12/04 v34a] the ropes are stepped side by side (user 09:04: the 10-fighter battle may cost 10 fps). Game 08:45: 13
		// awake ropes took 54 ms of every frame, one after the other, 3.3-6 ms each. A rope's step reads and writes only its own
		// state, the pose of its own half and the settings (no member of this class, no shared buffer - its scratch vectors are
		// thread_local), and the game's main thread waits here until all are done - nothing else changes the scene meanwhile.
		// The result of each rope is the same as before; only the order in time is gone. Hollow.bRopeThreads = 0: one by one.
		if (!_ropes.empty()) {
			struct RopeTime
			{
				double ms{ 0.0 };
				bool wasAwake{ false };
			};
			std::vector<RopeTime> times(_ropes.size());
			std::vector<std::size_t> order(_ropes.size());
			for (std::size_t i = 0; i < order.size(); ++i) {
				order[i] = i;
			}
			auto step = [&](std::size_t i) {
				const auto r0 = std::chrono::steady_clock::now();
				times[i].wasAwake = !_ropes[i].asleep;
				TickRope(_ropes[i], a_dt);
				times[i].ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - r0).count();
			};
			std::size_t awakeNow = 0;
			for (auto& r : _ropes) {
				awakeNow += r.asleep ? 0 : 1;
			}
			const auto w0 = std::chrono::steady_clock::now();
			// [12/04 v34o] user 20:17: carried by the player the spilled loops followed "stiffly, not smoothly as before". The async
			// step (v34d) writes the loops one frame late in the root's space; a carried half moves several u a frame, so the loops
			// trailed a frame behind the body. While the player holds any half with a rope, the ropes are stepped in this frame again.
			for (auto& r : _ropes) {
				RopeGround(r, a_dt);   // [v49h4] main thread, before any step of this frame reads it
			}
			bool ropeHeld = false;
			if (auto* pc = RE::PlayerCharacter::GetSingleton()) {
				if (auto g = pc->GetGrabbedRef()) {
					for (auto& r : _ropes) {
						auto me = r.actor.get();
						ropeHeld |= me && g.get() == me.get();
					}
				}
			}
			if (ropeHeld != _ropeHeldLogged) {
				_ropeHeldLogged = ropeHeld;
				logger::info("[OrganRope] player {} a half with organs - rope steps {}", ropeHeld ? "holds" : "let go of", ropeHeld ? "in the frame (no one-frame lag)" : "back beside the frame (async)");
			}
			if (Settings::Get().ropeAsync && !ropeHeld) {
				// [12/04 v34d] off the frame (user 09:55): the scene is copied for each rope here, the steps run on workers while
				// the game goes on with its frame, and JoinRopes() writes the bones at the start of the next Tick. The bones are
				// children of the half's root, so they ride with the body meanwhile; what comes one frame late is only the
				// loops' own motion. Nothing but JoinRopes / RegisterRope / RopeInside touches a rope while its step runs.
				for (auto& r : _ropes) {
					FillSnap(r);
				}
				const std::size_t n = _ropes.size();
				const float dtStep = a_dt;
				// [12/04 v34g perf] the batch starts at the END of this Tick (ropeLaunch below), after the chains and their guards:
				// the guards' parallel pass used to share the worker threads with ~60 ms of rope work and ran mostly on the main thread
				// (2-3 ms a frame in the 10-fighter battle). The ropes' inputs are the snapshots taken here, so the steps are the same.
				ropeLaunch.go = [this, n, dtStep]() {
				_ropeBatch = std::async(std::launch::async, [this, n, dtStep]() {
					std::vector<std::size_t> idx(n);
					for (std::size_t i = 0; i < n; ++i) {
						idx[i] = i;
					}
					std::for_each(std::execution::par, idx.begin(), idx.end(), [this, dtStep](std::size_t i) {
						auto& r = _ropes[i];
						const auto r0 = std::chrono::steady_clock::now();
						r.stepAwake = !r.asleep;
						TickRope(r, dtStep);
						r.stepMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - r0).count();
					});
				});
				};
				_perf.ropesMs += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - w0).count();
				_perf.ropes += n;
			} else {
				for (auto& r : _ropes) {
					r.snap.on = false;
				}
				if (Settings::Get().ropeThreads && awakeNow > 1) {
					std::for_each(std::execution::par, order.begin(), order.end(), step);
				} else {
					std::for_each(order.begin(), order.end(), step);
				}
				// ropesMs = the time the frame really waited (wall clock); awakeMs = the work of the awake ropes added up
				_perf.ropesMs += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - w0).count();
				for (std::size_t i = 0; i < times.size(); ++i) {
					++_perf.ropes;
					if (times[i].wasAwake) {
						_perf.awakeMs += times[i].ms;
						++_perf.awake;
						_perf.nodesAwake += _ropes[i].nodes.size();
					}
				}
			}
		}
		if (_chains.empty()) {
			return;
		}
		const auto c0 = std::chrono::steady_clock::now();
		struct ChainsTimer
		{
			PerfStats& p;
			std::chrono::steady_clock::time_point t;
			~ChainsTimer() { p.chainsMs += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t).count(); }
		} chainsTimer{ _perf, c0 };
		const auto& cfg = Settings::Get();
		const bool physics = cfg.organPhysics;
		const float jig = std::clamp(cfg.organJiggle, 0.0f, 3.0f);
		const float dt = std::min(a_dt, 1.0f / 20.0f);
		const float h = dt / kSubsteps;
		std::vector<Chain*> guardWork;
		guardWork.reserve(_chains.size());
		struct GuardRun
		{
			std::vector<Chain*>& work;
			PerfStats& perf;
			float dt;
			~GuardRun()
			{
				if (work.empty()) {
					return;
				}
				const auto g0 = std::chrono::steady_clock::now();
				const float d = dt;
				if (Settings::Get().ropeThreads && work.size() > 3) {
					std::for_each(std::execution::par, work.begin(), work.end(), [d](Chain* c) { TickGuard(*c, d); });
				} else {
					std::for_each(work.begin(), work.end(), [d](Chain* c) { TickGuard(*c, d); });
				}
				perf.guardMs += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - g0).count();
				perf.guards += work.size();
			}
		} guardRun{ guardWork, _perf, a_dt };
		// [v34k] whole organs of one half act on each other (vena cava, lesser omentum, no sinking into each other once out). Each one
		// reads the others as they were at the end of last frame and does its own half of every correction.
		struct OrgSnap
		{
			const Chain* self;
			RE::NiAVObject* root;
			int key;
			RE::NiPoint3 x, rest;
			float out;
		};
		std::vector<OrgSnap> orgSnap;
		RE::NiPointer<RE::TESObjectREFR> grabRef;   // [v34o] the half the player holds (organs stay awake and swinging)
		if (auto* pc = RE::PlayerCharacter::GetSingleton()) grabRef = pc->GetGrabbedRef();
		if (cfg.organLinks) {
			for (const auto& c : _chains) {
				if (c.organKey > 0 && !c.nodes.empty() && c.nodes[0].started && c.root) {
					orgSnap.push_back({ &c, c.root.get(), c.organKey, c.nodes[0].x, c.lastRest0, c.nodes[0].outLatch });
				}
			}
		}
		for (auto it = _chains.begin(); it != _chains.end();) {
			auto& c = *it;
			auto a = c.actor.get();
			auto* root3D = a ? a->Get3D() : nullptr;
			bool alive = a && !SceneUtil::Gone(a.get()) && root3D && root3D == c.root.get() && (!c.nodes.empty() || !c.proxies.empty());   // [v49h44] Gone
			if (alive) {
				for (auto& n : c.nodes) {
					if (!n.node || !n.node->parent || !n.ref) {
						alive = false;
						break;
					}
				}
				for (auto& p : c.proxies) {
					if (!p.node || !p.node->parent || !p.parent) {
						alive = false;
						break;
					}
				}
			}
			if (!alive) {
				logger::info("[OrganChain] {} dropped (actor / 3D / cut gone) after {:.1f}s, max lump travel {:.1f} u", c.name, c.age, c.maxTravel);
				if (a && c.age > 0.0f && !SceneUtil::Gone(a.get())) {   // [v49h44] a removed (disabled / deleted) half keeps nothing
					bool newer = false;
					for (auto& o : _chains) newer |= (&o != &c && o.name == c.name);
					if (!newer) {
						DroppedChain d{ _clock, std::move(c) };
						d.c.root.reset();
						d.c.planeBone.reset();
						d.c.floorBones.clear();
						for (auto& n : d.c.nodes) {
							n.ref.reset();
						}
						d.c.proxies.clear();
						d.c.guard.reset();
						_droppedChains.push_back(std::move(d));
					}
				}
				it = _chains.erase(it);
				continue;
			}
			++_perf.chains;
			_perf.chainNodes += c.nodes.size() + c.proxies.size();
			c.age += a_dt;
			if (c.organKey == 0) {
				c.organKey = -1;
				if (!c.nodes.empty() && c.nodes.size() == 1 && c.nodes[0].lump.forceSpill) {
					if (c.name.find("Organ_Heart") != std::string::npos) c.organKey = 1;
					else if (c.name.find("Organ_Liver") != std::string::npos) c.organKey = 2;
					else if (c.name.find("Organ_Stomach") != std::string::npos) c.organKey = 3;
				}
			}
			// [v34n] heart above the diaphragm: held in place (pericardium on the central tendon, great vessels) - no spill, no swing
			if (c.organKey == 1 && cfg.organHeartFixed && !c.nodes.empty() && c.nodes[0].dynamic) {
				for (auto& n : c.nodes) n.dynamic = false;
				logger::info("[OrganChain] {}: heart held in its place (above the diaphragm, pericardium / great vessels) - Hollow.bOrganHeartFixed", c.name);
			}
			// [v34p] liver / stomach likewise (user 20:21): placed just peeking out of the cut, no physics, nothing to shake
			if (c.organKey >= 2 && cfg.organUpperFixed && !c.nodes.empty() && c.nodes[0].dynamic) {
				for (auto& n : c.nodes) n.dynamic = false;
				logger::info("[OrganChain] {}: held in its place, just peeking out of the cut - Hollow.bOrganUpperFixed", c.name);
			}
			RE::NiPoint3 pN{ 0.0f, 0.0f, 0.0f };
			if (c.hasPlane && c.planeBone) {
				pN = c.planeBone->world.rotate * c.planeN;
			}
			const RE::NiPoint3 outward = pN * -c.keepSign;   // out of the half through the opening
			float floorZ = 1e9f;
			for (auto& b : c.floorBones) {
				if (b) {
					floorZ = std::min(floorZ, b->world.translate.z - kFloorAboveSpine);
				}
			}
			// rest places this frame
			std::vector<RE::NiPoint3> rest(c.nodes.size()), vRest(c.nodes.size());
			for (std::size_t i = 0; i < c.nodes.size(); ++i) {
				auto& n = c.nodes[i];
				rest[i] = Xf(n.ref->world, n.offset);
				if (!n.started || (rest[i] - n.restPrev).Length() > kSnap) {
					n.x = rest[i];
					n.v = n.started ? RE::NiPoint3{} : n.kick * jig;   // random kick once, at the split
					n.restPrev = rest[i];
					n.started = true;
				}
				vRest[i] = (rest[i] - n.restPrev) / dt;
				n.restPrev = rest[i];
			}
			// [12/04 v33v] the lumps' floor is the real ground under the organ, not "lowest trunk bone - 2.5 u" (game 21:38-21:46:
			// that estimate stood 11-15 u above the arena floor under a half propped on chest and arms - stomach / liver / heart
			// stopped in mid-air). One ray twice a second from just above the organ's place straight down; actor bodies are passed
			// (SceneUtil::FloorBelow, the ray the blood pool uses). No hit = the trunk-bone estimate as before.
			const float boneFloor = floorZ;
			if (cfg.organRayFloor && !c.nodes.empty()) {
				if (c.age - c.groundAge >= 0.5f) {
					c.groundAge = c.age;
					RE::NiPoint3 mid{ 0.0f, 0.0f, 0.0f };
					float top = -1e9f;
					for (const auto& r : rest) {
						mid += r;
						top = std::max(top, r.z);
					}
					mid = mid * (1.0f / static_cast<float>(rest.size()));
					RE::NiPoint3 hit{};
					const RE::NiPoint3 from{ mid.x, mid.y, (boneFloor < 1e8f ? std::max(top, boneFloor) : top) + 12.0f };
					std::string met;
					const bool ok = SceneUtil::FloorBelow(a->GetParentCell(), from, 400.0f, hit, c.groundLogs < 4 ? &met : nullptr, nullptr, true);
					if (ok != c.groundOk || (ok && std::abs(hit.z - c.groundZ) > 1.0f)) {
						if (c.groundLogs < 4) {
							++c.groundLogs;
							if (ok) {
								logger::info("[OrganChain] {} +{:.1f}s: real floor under the organ z {:.1f} (ray from z {:.1f}) | trunk-bone estimate {:.1f} = {:+.1f} u off | ray met: {}",
									c.name, c.age, hit.z, from.z, boneFloor, boneFloor - hit.z, met);
							} else {
								logger::info("[OrganChain] {} +{:.1f}s: no floor found under the organ within 400 u - trunk-bone estimate {:.1f} used", c.name, c.age, boneFloor);
							}
						}
					}
					c.groundOk = ok;
					if (ok) {
						c.groundZ = hit.z;
					}
				}
				if (c.groundOk) {
					floorZ = c.groundZ;
				}
			}
			// [v32o] user 16:34: once the organs have come out they lie still and only move when the body is moved. The lumps are
			// under-damped springs (zeta 0.2 x 0.6-1.3): on a lying body they kept swinging (and turning with their speed). Body still
			// (every rest place < 36 u/s = 0.6 u a tick at 60 fps, the ropes' rigid-carry range) for 0.3 s after fOrganCalmAfter ->
			// damped at fOrganCalmZeta (1 = critical: they come to rest without overshoot); any body motion -> their own damping again
			bool calmNow = false;
			// [v34o] a half the player holds is never "still": its organs keep their own swing (no calm damping, no sleep)
			const bool held = grabRef && a && grabRef.get() == a.get();
			{
				float vMax = 0.0f;
				for (const auto& vr : vRest) vMax = std::max(vMax, vr.Length());
				// [v49d 12/07] user 23:10: with plan B the liver / stomach may spill again (Hollow.bOrganUpperFixed 0). Their sleep (v34l: held
				// in the bone's space once the body is still - the same 'attach, let go with the body's speed' as the gut's plan B: an asleep
				// lump's velocity IS its rest place's, so it leaves with the body's own speed) woke on ONE frame over 36 u/s - a corpse in a
				// pile rocking against its neighbours. Plan B's rule instead: the rest places' speed smoothed over ~0.05 s against
				// fPlanBWakeSpeed, so a contact spike does not wake it; a grab or a real push (any speed held for a few frames) still does.
				float vTest = vMax, vLim = 36.0f;
				if (cfg.organPlanB) {
					const float k = 1.0f - std::exp(-a_dt / 0.05f);
					c.vSmooth += (vMax - c.vSmooth) * k;
					vTest = c.vSmooth;
					vLim = std::max(5.0f, cfg.planBWakeSpeed);
					if (vMax >= 36.0f && vTest < vLim && c.planBLogs < 3 && !c.nodes.empty() && c.nodes[0].lump.forceSpill) {
						++c.planBLogs;
						logger::info("[OrganChain] {} +{:.1f}s: plan B - a {:.0f} u/s spike of the body kept the organ at rest (smoothed {:.0f} < {:.0f} u/s)", c.name, c.age,
							vMax, vTest, vLim);
					}
				}
				c.stillT = (vTest < vLim && !held) ? c.stillT + a_dt : 0.0f;
				calmNow = cfg.organCalm && c.age >= cfg.organCalmAfter && c.stillT >= 0.3f;
				if (calmNow && !c.calmLogged && !c.nodes.empty()) {
					c.calmLogged = true;
					logger::info("[OrganChain] {} +{:.1f}s: body still - lumps damped at zeta {:.2f} (no more swinging on their own)", c.name, c.age, cfg.organCalmZeta);
				}
			}
			for (int s = 0; s < kSubsteps; ++s) {
				for (std::size_t i = 0; i < c.nodes.size(); ++i) {
					auto& n = c.nodes[i];
					if (!n.dynamic || !physics) {
						n.x = rest[i];
						n.v = vRest[i];
						continue;
					}
					if (n.asleep) {   // [v34l] held where it came to rest, in its bone's space
						n.x = Xf(n.ref->world, n.sleepOff);
						n.v = vRest[i];
						continue;
					}
					const auto& L = n.lump;
					const float out = std::clamp(-n.depth / 6.0f, 0.0f, 1.0f);
					const float near = L.forceSpill ? 1.0f : std::clamp(1.0f - n.depth / 10.0f, 0.0f, 1.0f);
					RE::NiPoint3 sdir = outward + n.spillJitter;
					const float sl = sdir.Length();
					if (sl > 1e-4f) sdir = sdir / sl;
					// [v9] whole organs: pulled to just beyond the opening (rest depth + spill), not a fixed few u
					const float pull = L.forceSpill ? (std::max(0.0f, n.depth) + L.spill * n.spillMul) * std::min(jig, 1.5f) : L.spill * n.spillMul * near * jig;
					const RE::NiPoint3 target = rest[i] + sdir * pull + n.sepOff;   // [v34k-4] sepOff: room from its partners
					// lumps hanging out of the cut are softer: they fall and pile up instead of standing out in body shape
					const float w = 2.0f * std::numbers::pi_v<float> * L.freq * n.freqMul * (1.0f - 0.45f * out);
					const float zeta = calmNow ? std::max(n.zeta, std::clamp(cfg.organCalmZeta, 0.1f, 3.0f)) : n.zeta;   // [v32o]
					RE::NiPoint3 acc = (target - n.x) * (w * w) - (n.v - vRest[i]) * (2.0f * zeta * w);
					// [12/03 v33u] a whole organ out of the cut is not held up any more (Settings.h organHangDrop)
					if (L.forceSpill && cfg.organHangDrop > 0.0f && outward.SqrLength() > 0.5f) {
						const float beyondNow = (n.x - rest[i]) * outward - n.depth;   // u beyond the opening, where it is now
						float hang = std::clamp(beyondNow / 2.0f, 0.0f, 1.0f);
						if (cfg.organOutLatch) {   // [v34k] once out it stays out (no in / out flicker at the rim)
							n.outLatch = std::max(n.outLatch, hang);
							hang = n.outLatch;
						}
						acc.z -= ((target - n.x).z * (w * w)) * hang;                  // the spring's vertical pull fades out
					}
					acc.z -= kGravity * L.grav;
					n.v += acc * h;
					n.x += n.v * h;
				}
				// gut neighbours: loose links (slack, no overlap)
				for (std::size_t k = 0; k < c.links.size(); ++k) {
					auto& A = c.nodes[c.links[k].first];
					auto& B = c.nodes[c.links[k].second];
					RE::NiPoint3 d = B.x - A.x;
					const float len = d.Length();
					if (len < 1e-4f) continue;
					const float lo = c.linkRest[k] * kLinkMin, hi = c.linkRest[k] * kLinkSlack;
					float corr = 0.0f;
					if (len > hi) corr = len - hi;
					else if (len < lo) corr = len - lo;
					if (corr == 0.0f) continue;
					const float wa = A.dynamic ? (B.dynamic ? 0.5f : 1.0f) : 0.0f;
					const float wb = B.dynamic ? (A.dynamic ? 0.5f : 1.0f) : 0.0f;
					const RE::NiPoint3 dn = d / len;
					A.x += dn * (corr * wa);
					B.x -= dn * (corr * wb);
				}
				// lumps push each other apart (scatter instead of one block)
				for (std::size_t i = 0; i < c.nodes.size(); ++i) {
					for (std::size_t j = i + 1; j < c.nodes.size(); ++j) {
						auto& A = c.nodes[i];
						auto& B = c.nodes[j];
						if (!A.dynamic && !B.dynamic) continue;
						RE::NiPoint3 d = B.x - A.x;
						const float len = d.Length();
						if (len >= kRepel || len < 1e-4f) continue;
						const float corr = (kRepel - len) * 0.5f;
						const RE::NiPoint3 dn = d / len;
						const float wa = A.dynamic ? (B.dynamic ? 0.5f : 1.0f) : 0.0f;
						const float wb = B.dynamic ? (A.dynamic ? 0.5f : 1.0f) : 0.0f;
						A.x -= dn * (corr * 2.0f * wa);
						B.x += dn * (corr * 2.0f * wb);
					}
				}
				// travel limit + floor
				for (std::size_t i = 0; i < c.nodes.size(); ++i) {
					auto& n = c.nodes[i];
					if (!n.dynamic || !physics || n.asleep) continue;
					const auto& L = n.lump;
					const float extra = n.depth < 0.0f ? std::min(L.maxOut, 3.0f + 0.6f * -n.depth) : 0.0f;
					const float mx = (L.maxIn + extra) * jig;
					if (L.forceSpill && outward.SqrLength() > 0.5f) {
						// [v7 21:20] whole organs (stomach / liver / heart, scenario 2) poked through the back / chest: they may only slide
						// along the cut normal toward the opening (0.3 u back .. mx out), sideways / front-back at most 0.5 u
						// [v9] the slide now reaches the opening and a little beyond (rest depth + maxIn); once out of the cut the organ
						// may sag sideways too (0.5 u inside, +0.8 u per u beyond the opening) and lies on the floor
						RE::NiPoint3 d = n.x - rest[i];
						float along = d * outward;
						RE::NiPoint3 perp = d - outward * along;
						const float reach = (std::max(0.0f, n.depth) + L.maxIn) * std::min(jig, 1.5f);
						// [12/04 v33w] game 02:49: the upper half stood propped on its arms, its opening looking DOWN (cut normal z 0.81):
						// stomach / liver / heart hung at z 6.9-13.4 over the floor at 0 - "down" was then the slide along the opening's
						// normal, which ended at `reach`. Once out, the slide goes on by fOrganHangDrop x how far down the opening looks
						// (the floor below stops it as before).
						float alongMax = reach;
						if (cfg.organHangDrop > 0.0f && outward.z < -0.1f) {
							const float outNow = std::min(along, reach) - n.depth;
							float outK = std::clamp(outNow / 2.0f, 0.0f, 1.0f);
							if (cfg.organOutLatch) outK = std::max(outK, n.outLatch);   // [v34k]
							alongMax = reach + std::clamp(cfg.organHangDrop, 0.0f, 60.0f) * outK * -outward.z;
						}
						along = std::clamp(along, -0.3f, alongMax);
						// [v34k] out for good: the cut face is a wall from outside - it slides down along the face instead of back in
						// [v34n] liver / stomach: their centre stays within the reach their ligaments give (see Settings organAnatomicHang)
						const float anatReach = (cfg.organAnatomicHang && c.organKey >= 2) ? std::max(0.5f, c.organKey == 2 ? cfg.liverReach : cfg.stomachReach) : -1.0f;
						const float wallAt = n.depth + std::max(0.0f, cfg.organOutWall);
						if (cfg.organOutLatch && n.outLatch >= 1.0f && (anatReach < 0.0f || wallAt < anatReach - 0.5f)) along = std::max(along, wallAt);
						// [12/03 v33u] the organ's rest place can itself lie beyond the opening now (fUpperOrganOut: depth < 0) - that part counts
						const float beyond = std::max(0.0f, along - (cfg.organHangDrop > 0.0f ? n.depth : std::max(0.0f, n.depth)));
						const float perpMax = 0.5f + L.sag * beyond;   // [v10] 0.8 -> 1.2: hangs / sways more once out ([12/01 15:10] per lump)
						if (cfg.organHangDrop > 0.0f) {
							// sideways as before; downwards it may fall fOrganHangDrop below its place once it is out (the floor stops it below)
							float dropK = std::clamp(beyond / 2.0f, 0.0f, 1.0f);
							if (cfg.organOutLatch) dropK = std::max(dropK, n.outLatch);   // [v34k]
							const float drop = perpMax + std::clamp(cfg.organHangDrop, 0.0f, 60.0f) * dropK;
							RE::NiPoint3 ph{ perp.x, perp.y, 0.0f };
							const float hl = ph.Length();
							if (hl > perpMax) ph = ph * (perpMax / hl);
							perp = RE::NiPoint3{ ph.x, ph.y, std::clamp(perp.z, -drop, perpMax) };
						} else {
							const float pl = perp.Length();
							if (pl > perpMax) perp = perp * (perpMax / pl);
						}
						RE::NiPoint3 nx = rest[i] + outward * along + perp;
						if (anatReach > 0.0f) {
							const RE::NiPoint3 dd = nx - rest[i];
							const float dl = dd.Length();
							if (dl > anatReach) nx = rest[i] + dd * (anatReach / dl);
						}
						if (nx.z < floorZ + kLumpRadius * 2.0f) nx.z = floorZ + kLumpRadius * 2.0f;   // whole organ: ~2 lump radii thick
						if ((nx - n.x).SqrLength() > 1e-8f) {
							const RE::NiPoint3 dir = nx - n.x;
							n.x = nx;
							const float dl = dir.Length();
							const RE::NiPoint3 dn = dir / dl;
							const float vo = (n.v - vRest[i]) * dn;
							if (vo < 0.0f) n.v -= dn * vo;
						}
						continue;
					}
					RE::NiPoint3 d = n.x - rest[i];
					const float dl = d.Length();
					if (dl > mx && dl > 1e-4f) {
						const RE::NiPoint3 dir = d / dl;
						n.x = rest[i] + dir * mx;
						const float vo = (n.v - vRest[i]) * dir;
						if (vo > 0.0f) n.v -= dir * vo;
					}
					if (n.x.z < floorZ + kLumpRadius) {
						n.x.z = floorZ + kLumpRadius;
						if (n.v.z < 0.0f) n.v.z = 0.0f;
						n.v.x *= 0.88f;
						n.v.y *= 0.88f;
					}
				}
				// [v34k] whole organ: tether to the opening point, the floor again (partners: once a frame, below)
				if (cfg.organLinks && physics && c.organKey > 0 && c.nodes[0].dynamic && outward.SqrLength() > 0.5f) {
					auto& n = c.nodes[0];
					auto moveTo = [&](const RE::NiPoint3& nx) {
						const RE::NiPoint3 dv = nx - n.x;
						const float dl = dv.Length();
						if (dl < 1e-5f) return;
						const RE::NiPoint3 dn = dv / dl;
						n.x = nx;
						const float vo = (n.v - vRest[0]) * dn;
						if (vo < 0.0f) n.v -= dn * vo;   // drop the velocity into the constraint
					};
					if (n.outLatch > 0.0f) {
						const float teth = c.organKey == 1 ? cfg.organTetherHeart : c.organKey == 2 ? cfg.organTetherLiver : cfg.organTetherStomach;
						const RE::NiPoint3 P = rest[0] + outward * std::max(0.0f, n.depth);
						const RE::NiPoint3 d = n.x - P;
						const float dl = d.Length();
						if (teth > 0.0f && dl > teth) {
							++c.jit.nTeth;
							c.jit.cTeth += dl - teth;
							moveTo(P + d * (teth / dl));
						}
					}
					if (n.x.z < floorZ + kLumpRadius * 2.0f) {
						n.x.z = floorZ + kLumpRadius * 2.0f;
						if (n.v.z < 0.0f) n.v.z = 0.0f;
					}
				}
			}
			// [v34k-2] partners once a frame, after the substeps: every organ reads the others as they were at the end of last frame,
			// so a correction repeated in each substep (and done by both sides) overshot - test 18:11: two organs alternated every
			// frame by 0.04 u (49 reversals / s). Once a frame, 0.4 of the gap each (0.8 when the partner is still inside) settles.
			if (cfg.organLinks && physics && c.organKey > 0 && c.nodes[0].dynamic && outward.SqrLength() > 0.5f && c.nodes[0].outLatch > 0.0f) {
				auto& n = c.nodes[0];
				static constexpr float kOrgR[4] = { 0.0f, 3.7f, 4.7f, 4.2f };   // median vertex distance from the centre (installed NIFs)
				// [v34k-3] A/B 18:4x (links off): the links alone kept 0.01-0.05 u of chatter on resting organs (median 0.001 -> 0.015 u /
				// frame). A gap within kTol of the limit is left alone and a correction stops kKeep short of it - once they rest, no
				// constraint is active any more, so nothing nudges them frame after frame.
				// [v34k-4] diag 19:0x: the per-frame pushes WERE the chatter - collide fired in 389 of 416 windows (~every frame, 0.11 u),
				// the springs pulled the organs back into each other, the push threw them out again. Now the partners only move where the
				// spring wants the organ to be (sepOff, sideways): it eases there and rests - nothing nudges it frame after frame.
				constexpr float kTol = 0.05f;
				RE::NiPoint3 push{ 0.0f, 0.0f, 0.0f };
				for (const auto& o : orgSnap) {
					if (o.self == &c || o.root != c.root.get() || o.key == c.organKey) continue;
					const float share = o.out > 0.0f ? 0.5f : 1.0f;   // a partner still inside does not move - this one makes all the room
					RE::NiPoint3 d = n.x - o.x;
					d.z = 0.0f;   // sideways only: they lie next to each other (height is the floor's / the hang's business)
					const float dl = d.Length();
					if (dl < 1e-3f) continue;
					const RE::NiPoint3 dn = d / dl;
					const int pair = c.organKey * o.key;   // 2 = heart-liver (vena cava), 6 = liver-stomach (lesser omentum)
					const float slack = pair == 2 ? cfg.organIvcSlack : pair == 6 ? cfg.organOmentumSlack : -1.0f;
					if (slack >= 0.0f) {
						RE::NiPoint3 rd = rest[0] - o.rest;
						rd.z = 0.0f;
						const float maxD = rd.Length() + slack;
						if (dl > maxD + kTol) {
							++c.jit.nLink;
							c.jit.cLink += (dl - maxD) * share;
							push -= dn * ((dl - maxD) * share);
						}
					}
					if (cfg.organCollide > 0.0f && n.outLatch >= 1.0f && o.out >= 1.0f) {
						const float minD = cfg.organCollide * (kOrgR[c.organKey] + kOrgR[o.key]);
						if (dl < minD - kTol) {
							++c.jit.nColl;
							c.jit.cColl += (minD - dl) * share;
							push += dn * ((minD - dl) * share);
						}
					}
				}
				n.sepOff += push * 0.25f;   // a quarter of the gap a frame: eases in over ~10 frames
				if (const float sl = n.sepOff.Length(); sl > 12.0f) n.sepOff = n.sepOff * (12.0f / sl);
				if (n.x.z < floorZ + kLumpRadius * 2.0f) {
					n.x.z = floorZ + kLumpRadius * 2.0f;
					if (n.v.z < 0.0f) n.v.z = 0.0f;
				}
			}
			// [v34l] sleep / wake of whole organs (see Settings organSleep)
			if (cfg.organSleep && physics) {
				for (auto& n : c.nodes) {
					if (!n.dynamic || !n.lump.forceSpill || !n.ref) continue;
					if (!calmNow) {
						n.asleep = false;
						n.quietT = 0.0f;
					} else if (!n.asleep) {
						const float step = (n.x - n.lastFrameX).Length();
						n.quietT = step < cfg.organSleepStep ? n.quietT + a_dt : 0.0f;
						if (n.quietT >= cfg.organSleepAfter) {
							n.asleep = true;
							n.sleepOff = InvXf(n.ref->world, n.x);
							if (c.sleepLogs < 1) {
								++c.sleepLogs;
								logger::info("[OrganChain] {} +{:.1f}s: organ at rest on a still body - held in its bone's space until the body moves", c.name, c.age);
							}
						}
					}
					n.lastFrameX = n.x;
				}
			}
			if (!c.nodes.empty()) c.lastRest0 = rest[0];
			// [v34j diag] jitter meter (Debug.bOrganJitterMeter): whole-organ lumps, 2 s windows from +3 s to +40 s
			if (cfg.organJitterMeter && c.age >= 3.0f && c.age <= 40.0f && !c.nodes.empty() && c.nodes[0].lump.forceSpill) {
				auto& J = c.jit;
				const std::size_t nn = c.nodes.size();
				if (J.lastX.size() != nn) {
					J.lastX.assign(nn, {});
					J.lastRest = rest;
					J.lastRel.assign(nn, {});
					J.lastStep.assign(nn, {});
					for (std::size_t i = 0; i < nn; ++i) {
						J.lastX[i] = c.nodes[i].x;
						J.lastRel[i] = c.nodes[i].x - rest[i];
					}
					J.t0 = c.age;
				} else {
					for (std::size_t i = 0; i < nn; ++i) {
						const RE::NiPoint3 rel = c.nodes[i].x - rest[i];
						const RE::NiPoint3 step = rel - J.lastRel[i];
						J.sumX += (c.nodes[i].x - J.lastX[i]).Length();
						J.sumRest += (rest[i] - J.lastRest[i]).Length();
						J.sumRel += step.Length();
						if (step.Length() > 0.02f && J.lastStep[i].Length() > 0.02f && step * J.lastStep[i] < 0.0f) ++J.flips;
						if (c.nodes[i].x.z <= floorZ + kLumpRadius * 2.0f + 0.01f) ++J.floorHits;
						J.lastStep[i] = step;
						J.lastRel[i] = rel;
						J.lastX[i] = c.nodes[i].x;
					}
					J.lastRest = rest;
					++J.frames;
					J.floorMin = std::min(J.floorMin, floorZ);
					J.floorMax = std::max(J.floorMax, floorZ);
					if (c.age - J.t0 >= 2.0f && J.frames > 0) {
						const double k = 1.0 / (static_cast<double>(J.frames) * static_cast<double>(nn));
						logger::info("[Jitter] {} +{:.0f}s ({} lump(s), {} frames{}): lump moves {:.3f} u/frame | its rest place (bone) {:.3f} | own motion vs rest {:.3f} | "
									 "own motion reversed {} times ({:.0f}/s) | swing tilt changes {:.4f} rad/frame | on the floor {:.0f}% of lump-frames | floor z {:.1f}..{:.1f}",
							c.name, c.age, nn, J.frames, calmNow ? ", calm" : "", J.sumX * k, J.sumRest * k, J.sumRel * k, J.flips, J.flips / (c.age - J.t0), J.sumSwing * k,
							J.floorHits * 100.0 * k, J.floorMin, J.floorMax);
						logger::info("[Jitter] {} +{:.0f}s corrections: tether {} ({:.2f} u), links {} ({:.2f} u), collide {} ({:.2f} u) | out {:.2f}",
							c.name, c.age, J.nTeth, J.cTeth, J.nLink, J.cLink, J.nColl, J.cColl, c.nodes[0].outLatch);
						const int keepLogs = J.logs + 1;
						J = Chain::Jit{};
						J.logs = keepLogs;
					}
				}
			}
			// write the bones: world + matching local under the actor root; lumps tilt (random lean + swing with their speed)
			const auto& rw = c.root->world;
			const float ramp = std::clamp(c.age / 0.6f, 0.0f, 1.0f);
			for (std::size_t i = 0; i < c.nodes.size(); ++i) {
				auto& n = c.nodes[i];
				RE::NiMatrix3 rot = n.ref->world.rotate * n.rotOffset;
				if (n.dynamic && physics) {
					const RE::NiPoint3 vr = n.v - vRest[i];
					const RE::NiPoint3 swingAxis{ -vr.y, vr.x, 0.0f };   // up x v
					// [v10] whole organs swing more (cap 0.45 -> 0.8 rad, gain x1.6)
					const float swing = (n.lump.forceSpill ? std::min(0.8f, vr.Length() * 0.013f) : std::min(0.45f, vr.Length() * 0.008f)) * n.lump.soft;
					rot = AxisAngle(swingAxis, swing) * AxisAngle(n.tiltAxis, n.tilt * ramp * jig) * rot;
					if (cfg.organJitterMeter && n.lump.forceSpill && c.jit.lastX.size() == c.nodes.size()) {   // [v34j diag] swing angle change per frame
						auto& J = c.jit;
						if (J.lastSwing.size() != c.nodes.size()) J.lastSwing.assign(c.nodes.size(), swing);
						J.sumSwing += std::abs(swing - J.lastSwing[i]);
						J.lastSwing[i] = swing;
					}
					c.maxTravel = std::max(c.maxTravel, (n.x - rest[i]).Length());
				}
				RE::NiTransform wt;
				wt.translate = n.x;
				wt.rotate = rot;
				wt.scale = n.ref->world.scale;
				n.node->world = wt;
				n.node->local.translate = InvXf(rw, n.x);
				n.node->local.rotate = rw.rotate.Transpose() * wt.rotate;
				n.node->local.scale = rw.scale != 0.0f ? wt.scale / rw.scale : 1.0f;
			}
			// proxies (spine bones of the hidden side / of whole-organ lumps) follow their parent this same frame
			// [12/01 15:10] also on chains with a jiggle lump (new organs): their proxies hang under the lump, the guard corrects them
			if (c.guard && c.guard->ok) {
				auto& G = *c.guard;
				if (G.baseLocal.empty()) {
					for (auto& p : c.proxies) G.baseLocal.push_back(p.node->local);
				} else if (G.baseLocal.size() == c.proxies.size()) {
					for (std::size_t i = 0; i < c.proxies.size(); ++i) c.proxies[i].node->local = G.baseLocal[i];
				}
			}
			for (auto& p : c.proxies) {
				p.node->world = p.parent->world * p.node->local;
			}
			if (c.guard && c.guard->ok) {
				// [12/04 v34b] the guard is the last thing done to a chain in a frame and touches only that chain (a free function,
				// no shared state) - all guards of the frame are stepped side by side after the loop. Game 09:14: 140 guards took
				// 4.3 ms of every frame, also long after everything lay still.
				guardWork.push_back(&c);
			}
			if (c.logs < 3 && c.age > 1.0f * (c.logs + 1)) {
				++c.logs;
				float lowest = 1e9f;
				for (auto& n : c.nodes) {
					lowest = std::min(lowest, n.x.z);
				}
				logger::info("[OrganChain] {} +{:.1f}s: lowest lump z {:.1f} (floor {:.1f} {}; trunk-bone estimate {:.1f}), max travel so far {:.1f} u", c.name, c.age,
					c.nodes.empty() ? 0.0f : lowest, floorZ, c.groundOk && cfg.organRayFloor ? "by ray" : "estimated", boneFloor, c.maxTravel);
			}
			++it;
		}
	}
	bool OrganChains::OpeningDir(RE::FormID a_actor, RE::NiPoint3& a_dir) const
	{
		const_cast<OrganChains*>(this)->JoinRopes();   // [v34d]
		for (const auto& R : _ropes) {
			auto a = R.actor.get();
			if (!a || a->GetFormID() != a_actor || !R.bodyBone || !R.wall.ok) {
				continue;
			}
			const auto& bw = R.bodyBone->world;
			const RE::NiPoint3 ow = Xf(bw, Xf(R.s2b, R.wall.c0 + R.wall.out)) - Xf(bw, Xf(R.s2b, R.wall.c0));
			const float l = ow.Length();
			if (l < 1e-4f) {
				continue;
			}
			a_dir = ow * (1.0f / l);
			return true;
		}
		return false;
	}


	// ---------------------------------------------------------------- [v49h38] organ places across a save load

	namespace
	{
		constexpr std::uint32_t kCarryMaxNodes = 4096;
		constexpr std::uint32_t kCarryMaxSets = 512;

		void PutStr(SKSE::SerializationInterface* a_i, const std::string& a_s)
		{
			const auto n = static_cast<std::uint32_t>(std::min<std::size_t>(a_s.size(), 255));
			a_i->WriteRecordData(n);
			if (n) a_i->WriteRecordData(a_s.data(), n);
		}
		void PutPt(SKSE::SerializationInterface* a_i, const RE::NiPoint3& a_p)
		{
			a_i->WriteRecordData(a_p.x);
			a_i->WriteRecordData(a_p.y);
			a_i->WriteRecordData(a_p.z);
		}
		// reads stop at the first short read (a cut record): ok goes false and stays false
		struct CarryReader
		{
			SKSE::SerializationInterface* i;
			bool ok{ true };
			template <class T>
			T Get()
			{
				T v{};
				if (ok && i->ReadRecordData(&v, sizeof(T)) != sizeof(T)) ok = false;
				return v;
			}
			RE::NiPoint3 Pt()
			{
				RE::NiPoint3 p;
				p.x = Get<float>();
				p.y = Get<float>();
				p.z = Get<float>();
				return p;
			}
			std::string Str()
			{
				const auto n = Get<std::uint32_t>();
				if (!ok || n > 255) {
					ok = false;
					return {};
				}
				std::string s(n, '\0');
				if (n && i->ReadRecordData(s.data(), n) != n) ok = false;
				return s;
			}
		};
		// the actor's FormID inside a rope / chain name ("bowel 0001A2B3 lower", "<organ> 0001A2B3") follows ResolveFormID
		std::string Rename(const std::string& a_name, RE::FormID a_old, RE::FormID a_new)
		{
			if (a_old == a_new) return a_name;
			const auto from = std::format("{:08X}", a_old);
			auto out = a_name;
			if (const auto at = out.find(from); at != std::string::npos) out.replace(at, from.size(), std::format("{:08X}", a_new));
			return out;
		}
	}

	void OrganChains::WriteSave(SKSE::SerializationInterface* a_intfc)
	{
		JoinRopes();   // no rope step may run while the places are read
		if (!a_intfc->OpenRecord('ORGS', 1)) {
			return;
		}
		std::vector<const RopeSet*> ropes;
		for (const auto& R : _ropes) {
			auto a = R.actor.get();
			if (a && R.started && R.bodyBone && !R.nodes.empty() && R.nodes.size() <= kCarryMaxNodes) ropes.push_back(&R);
		}
		std::vector<const Chain*> chains;
		for (const auto& c : _chains) {
			auto a = c.actor.get();
			if (a && c.age > 0.0f && !c.nodes.empty() && c.nodes.size() <= kCarryMaxNodes) chains.push_back(&c);
		}
		a_intfc->WriteRecordData(static_cast<std::uint32_t>(ropes.size()));
		std::size_t nodesOut = 0;
		for (const auto* pR : ropes) {
			const auto& R = *pR;
			const auto& bw = R.bodyBone->world;
			const bool sleepOk = R.asleep && R.sleepBody.size() == R.nodes.size();
			PutStr(a_intfc, R.name);
			a_intfc->WriteRecordData(static_cast<std::uint32_t>(R.actor.get()->GetFormID()));
			a_intfc->WriteRecordData(R.age);
			a_intfc->WriteRecordData(static_cast<std::int32_t>(R.mesFreed));
			a_intfc->WriteRecordData(static_cast<std::uint32_t>(R.nodes.size()));
			for (std::size_t i = 0; i < R.nodes.size(); ++i) {
				const auto& n = R.nodes[i];
				PutStr(a_intfc, n.name);
				PutPt(a_intfc, sleepOk ? R.sleepBody[i] : InvXf(R.s2b, InvXf(bw, n.xs)));   // where it is drawn, in the half's own body space
				PutPt(a_intfc, n.anchorBody);
				a_intfc->WriteRecordData(n.tear);
				a_intfc->WriteRecordData(n.side);
				a_intfc->WriteRecordData(static_cast<std::uint8_t>((n.anchored ? 1 : 0) | (n.mesFree ? 2 : 0)));
			}
			nodesOut += R.nodes.size();
			a_intfc->WriteRecordData(static_cast<std::uint32_t>(R.teths.size()));
			for (const auto& T : R.teths) {
				a_intfc->WriteRecordData(static_cast<std::uint32_t>(T.j));
				PutPt(a_intfc, T.rootBody);
				a_intfc->WriteRecordData(T.L);
			}
			a_intfc->WriteRecordData(static_cast<std::uint32_t>(R.lras.size()));
			for (const auto& L : R.lras) {
				a_intfc->WriteRecordData(static_cast<std::uint32_t>(L.j));
				a_intfc->WriteRecordData(static_cast<std::uint32_t>(L.a));
				a_intfc->WriteRecordData(L.d);
			}
		}
		a_intfc->WriteRecordData(static_cast<std::uint32_t>(chains.size()));
		for (const auto* pc : chains) {
			const auto& c = *pc;
			PutStr(a_intfc, c.name);
			a_intfc->WriteRecordData(static_cast<std::uint32_t>(c.actor.get()->GetFormID()));
			a_intfc->WriteRecordData(c.age);
			a_intfc->WriteRecordData(c.stillT);
			a_intfc->WriteRecordData(static_cast<std::uint8_t>(c.calmLogged ? 1 : 0));
			std::uint32_t n = 0;
			for (const auto& o : c.nodes) n += (o.node && o.ref) ? 1 : 0;
			a_intfc->WriteRecordData(n);
			for (const auto& o : c.nodes) {
				if (!o.node || !o.ref) continue;
				PutStr(a_intfc, o.node->name.c_str());
				PutPt(a_intfc, InvXf(o.ref->world, o.x));   // in the space of the bone it rests on (its sleep uses the same)
				PutPt(a_intfc, o.sepOff);
				a_intfc->WriteRecordData(o.outLatch);
			}
		}
		if (!ropes.empty() || !chains.empty()) {
			logger::info("[Save] organ places written to the co-save: {} bowel rope(s) ({} loops, body space), {} organ chain(s) (bone space)", ropes.size(), nodesOut,
				chains.size());
		}
	}

	void OrganChains::ReadSave(SKSE::SerializationInterface* a_intfc, std::uint32_t a_version)
	{
		ClearCarry();
		if (a_version != 1) {
			logger::warn("[Restore] organ places: record version {} unknown - skipped", a_version);
			return;
		}
		CarryReader r{ a_intfc };
		auto resolve = [&](RE::FormID a_old) {
			RE::FormID nw = 0;
			return a_intfc->ResolveFormID(a_old, nw) ? nw : RE::FormID(0);
		};
		const auto nR = r.Get<std::uint32_t>();
		int lost = 0;
		for (std::uint32_t k = 0; r.ok && k < nR && k < kCarryMaxSets; ++k) {
			CarryRope C;
			const auto name = r.Str();
			const auto oldId = r.Get<std::uint32_t>();
			C.age = r.Get<float>();
			C.mesFreed = r.Get<std::int32_t>();
			const auto nn = r.Get<std::uint32_t>();
			if (!r.ok || nn > kCarryMaxNodes) {
				r.ok = false;
				break;
			}
			C.nodes.resize(nn);
			for (auto& n : C.nodes) {
				n.name = r.Str();
				n.body = r.Pt();
				n.anchorBody = r.Pt();
				n.tear = r.Get<float>();
				n.side = r.Get<std::uint8_t>();
				const auto f = r.Get<std::uint8_t>();
				n.anchored = (f & 1) != 0;
				n.mesFree = (f & 2) != 0;
			}
			const auto nt = r.Get<std::uint32_t>();
			for (std::uint32_t i = 0; r.ok && i < nt && i < kCarryMaxNodes; ++i) {
				CarryRope::T t;
				t.j = r.Get<std::uint32_t>();
				t.root = r.Pt();
				t.L = r.Get<float>();
				C.teths.push_back(t);
			}
			const auto nl = r.Get<std::uint32_t>();
			for (std::uint32_t i = 0; r.ok && i < nl && i < kCarryMaxNodes * 4; ++i) {
				CarryRope::La l;
				l.j = r.Get<std::uint32_t>();
				l.a = r.Get<std::uint32_t>();
				l.d = r.Get<float>();
				C.lras.push_back(l);
			}
			if (!r.ok) break;
			if (const auto nw = resolve(oldId)) {
				_carryRopes[Rename(name, oldId, nw)] = std::move(C);
			} else {
				++lost;
			}
		}
		const auto nC = r.ok ? r.Get<std::uint32_t>() : 0u;
		for (std::uint32_t k = 0; r.ok && k < nC && k < kCarryMaxSets; ++k) {
			CarryChain C;
			const auto name = r.Str();
			const auto oldId = r.Get<std::uint32_t>();
			C.age = r.Get<float>();
			C.stillT = r.Get<float>();
			C.calmLogged = r.Get<std::uint8_t>() != 0;
			const auto nn = r.Get<std::uint32_t>();
			if (!r.ok || nn > kCarryMaxNodes) {
				r.ok = false;
				break;
			}
			C.nodes.resize(nn);
			for (auto& n : C.nodes) {
				n.bone = r.Str();
				n.off = r.Pt();
				n.sepOff = r.Pt();
				n.outLatch = r.Get<float>();
			}
			if (!r.ok) break;
			if (const auto nw = resolve(oldId)) {
				_carryChains[Rename(name, oldId, nw)] = std::move(C);
			} else {
				++lost;
			}
		}
		logger::info("[Restore] organ places read from the co-save: {} rope(s), {} chain(s){}{}", _carryRopes.size(), _carryChains.size(),
			lost ? std::format(", {} of actors no longer in the game", lost) : std::string(), r.ok ? "" : " - RECORD CUT SHORT, the rest skipped");
	}

	bool OrganChains::TakeCarry(RopeSet& R)
	{
		auto it = _carryRopes.find(R.name);
		if (it == _carryRopes.end()) {
			return false;
		}
		const CarryRope C = std::move(it->second);
		_carryRopes.erase(it);
		if (!Settings::Get().restoreOrgans || !R.bodyBone) {
			logger::info("[OrganRope] {}: organ places from the save not used ({})", R.name, R.bodyBone ? "Restore.bOrganPlaces off" : "no body bone");
			return false;
		}
		// saved node -> this set's node, by name (the same cut on the same body makes the same names)
		std::unordered_map<std::string, int> idx;
		for (int j = 0; j < static_cast<int>(C.nodes.size()); ++j) idx[C.nodes[j].name] = j;
		std::vector<int> map(R.nodes.size(), -1);
		for (int i = 0; i < static_cast<int>(R.nodes.size()); ++i) {
			auto f = idx.find(R.nodes[i].name);
			if (f == idx.end()) {
				logger::info("[OrganRope] {}: organ places from the save not used - loop '{}' is not in the save ({} saved, {} now)", R.name, R.nodes[i].name,
					C.nodes.size(), R.nodes.size());
				return false;
			}
			map[i] = f->second;
		}
		if (C.nodes.size() != R.nodes.size()) {
			logger::info("[OrganRope] {}: organ places from the save not used - {} loops saved, {} now", R.name, C.nodes.size(), R.nodes.size());
			return false;
		}
		std::vector<int> inv(C.nodes.size(), -1);
		for (int i = 0; i < static_cast<int>(map.size()); ++i) inv[map[i]] = i;
		const auto bw = R.bodyBone->world;
		const int N = static_cast<int>(R.nodes.size());
		R.sleepBody.resize(N);
		for (int i = 0; i < N; ++i) {
			auto& n = R.nodes[i];
			const auto& o = C.nodes[map[i]];
			n.anchored = o.anchored;
			n.anchorBody = o.anchorBody;
			n.tear = o.tear;
			n.side = o.side;
			n.mesFree = o.mesFree;
			R.sleepBody[i] = o.body;
			n.x = Xf(bw, Xf(R.s2b, n.anchored ? n.anchorBody : o.body));
			n.xp = n.x;
			n.xs = n.x;
		}
		R.teths.clear();
		for (const auto& T : C.teths) {
			if (T.j < inv.size() && inv[T.j] >= 0) R.teths.push_back({ inv[T.j], T.root, T.L });
		}
		R.lras.clear();
		for (const auto& L : C.lras) {
			if (L.j < inv.size() && L.a < inv.size() && inv[L.j] >= 0 && inv[L.a] >= 0) R.lras.push_back({ inv[L.j], inv[L.a], L.d });
		}
		// where it lay in the half's body space: no spill push (age past it). [v49h39] user 12/14 01:55: the loops of v49h38 stayed frozen
		// where they did not belong (log 01:46:34: a lower half's loops 19 u under the floor, ISLAND ASLEEP) - the half's ragdoll pose
		// is put back from the save now, and the rope starts AWAKE with no speed: what lies right stays put and falls asleep by itself,
		// what does not settles under gravity like any rope
		R.age = std::max(C.age, 30.0f);
		R.mesFreed = C.mesFreed;
		R.started = true;
		R.waitTicks = 0;
		R.asleep = false;
		R.sleeps = 0;
		R.restFreezes = 1;
		R.sleepPos = bw.translate;
		R.sleepRot = bw.rotate;
		R.bodyPrev = bw.translate;
		R.bodyRotPrev = bw.rotate;
		R.haveRotPrev = true;
		R.uterusAtSleep = -1.0f;   // the restored uterus shape is not a reason to wake
		R.carried = true;
		int out = 0;
		for (auto& n : R.nodes) out += (n.side == 0 || n.side == 2) ? 1 : 0;
		logger::info("[OrganRope] {} registered from the save: {} loops back where they lay ({} outside the half, {} tethers, {} LRA, saved age {:.0f}s) - awake, no speed",
			R.name, N, out, R.teths.size(), R.lras.size(), C.age);
		return true;
	}

	bool OrganChains::TakeCarry(Chain& a_c)
	{
		auto it = _carryChains.find(a_c.name);
		if (it == _carryChains.end()) {
			return false;
		}
		const CarryChain C = std::move(it->second);
		_carryChains.erase(it);
		if (!Settings::Get().restoreOrgans) {
			return false;
		}
		int got = 0;
		for (auto& n : a_c.nodes) {
			if (!n.node || !n.ref) continue;
			for (const auto& o : C.nodes) {
				if (o.bone != n.node->name.c_str()) continue;
				n.x = Xf(n.ref->world, o.off);
				n.v = RE::NiPoint3{};
				n.restPrev = Xf(n.ref->world, n.offset);   // its rest place this frame: no rest speed, no snap
				n.started = true;                           // no split kick
				n.outLatch = o.outLatch;
				n.sepOff = o.sepOff;
				++got;
				break;
			}
		}
		if (got == 0) {
			logger::info("[OrganChain] {}: organ places from the save not used - none of its {} lumps is in the save", a_c.name, a_c.nodes.size());
			return false;
		}
		a_c.age = std::max(C.age, 30.0f);
		a_c.stillT = C.stillT;
		a_c.calmLogged = C.calmLogged;
		logger::info("[OrganChain] {} registered from the save: {} of {} lumps back where they lay (saved age {:.0f}s)", a_c.name, got, a_c.nodes.size(), C.age);
		return true;
	}

}
