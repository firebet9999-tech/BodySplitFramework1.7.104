// ==================================================================== [v49h49] the sewn seam of a midsagittal split joined back for PDA
// user 12/18 17:31: "세로 분할에도 적용되게 패치를 하자. 세로 분할시 분활된 바디를 하나로 합쳐서 진행 ... 합쳐진 부분에 대해서 꿰맨 자국으로 표현
// ... Toast guro 모드 쪽에 이런 꿰맨 상처에 대한 매쉬 ... 머리로부터 이어져서 아래쪽까지 전부 쭉 이어진 꿰맨 자국으로 자연스럽게 이어져야해".
// ToastGuroOutfits has the thread ('Guro Body Stitch' / 'Guro Neck Stitch': 54-vertex arched threads on Dragonborn's bonemold lacing
// texture) but only a short belly cut and a neck ring, nothing that runs head to foot - and a fixed BodySlide mesh would not follow an
// actor's own body / head / race. So the seam is laid at run time on the actor's OWN midline:
//  - the sagittal plane (the same x = 0 the cut used: bind-pose midline of the body skin, the head bone's own x = 0 for FaceGen parts)
//    is cut through the triangles of the naked body skin and the FaceGen face -> crossing points on the mesh edges (each knows its two
//    vertices and where between them it lies: position, normal and skin weights are taken from them);
//  - the crossings are chained along shared edges, pieces shorter than 4 u (the mouth's inside) dropped, pieces whose ends lie closer
//    than PDA.fSeamJoinGap joined (body <-> face at the neck): crown - forehead - nose - lips - chin - throat - chest - belly - pubis, and
//    the back from the buttock cleft up the spine and the nape over the crown (the 3BA body is open at the crotch: the seam stops at the
//    pubis in front and the cleft behind - the genitals / anus are left free, PDA's scenes use them);
//  - the mouth: lips and chin move by FaceGen morphs (speech, the open mouth of oral scenes), not by bones - a skinned seam would float
//    off them, so by default it stops PDA.fSeamMouthClear round the mouth (PDA.bSeamOverMouth = 1 draws it across);
//  - BSF_SeamWound.nif (an incision ribbon, soft alpha edges, BSF_SeamWound_d/_n.dds) is laid along the seam; BSF_SeamStitches.nif (200
//    copies of Toast's thread) puts one thread every PDA.fStitchSpacing u across it, each in the seam's frame (x across, y out, z along);
//  - both are skinned with the weights of the mesh vertices under them (the thread: the weights at its middle, so it never tears).
// Nodes 'BSF_SeamWound' / 'BSF_SeamStitches' under the actor's 3D root (RemoveSeam / HasSeam find them by name).
namespace BSF::Geo
{
	namespace
	{
		constexpr std::uint32_t kSeamCols = 640;           // tools gen_seam.py COLS
		constexpr std::uint32_t kSeamRows = 4;             // ROWS
		constexpr std::uint32_t kStitchUnits = 200;        // UNITS
		constexpr std::uint32_t kStitchUnitVerts = 54;     // Toast's thread
		constexpr const char* kSeamWoundModel = "BodySplitFramework\\BSF_SeamWound.nif";
		constexpr const char* kSeamStitchModel = "BodySplitFramework\\BSF_SeamStitches.nif";
		constexpr const char* kSeamWoundNode = "BSF_SeamWound";
		constexpr const char* kSeamStitchNode = "BSF_SeamStitches";

#include "SeamRefX.inl"
		struct SeamSrc
		{
			RE::BSGeometry* g{ nullptr };
			RE::NiSkinInstance* sk{ nullptr };
			RE::NiSkinPartition* part{ nullptr };
			const std::uint8_t* raw{ nullptr };
			VertexLayout lay{};
			BoneDecoder dec{};
			RE::NiTransform toRef{};
			std::vector<RE::NiPoint3> P;          // skin space
			std::vector<std::int32_t> slotOf;     // skin bone -> template slot
			bool face{ false };
			int genital{ 0 };   // [v49h49c] 1 vagina / vulva (no thread on it), 2 anus
			// [v49h49y 2] painted shapes: the midline is the REFERENCE mesh's x = 0 (the painted line), not the live plane
			const std::pair<std::uint16_t, float>* refX{ nullptr };
			std::size_t refXn{ 0 };
		};

		struct SeamNode
		{
			int src{ 0 };
			std::uint32_t va{ 0 }, vb{ 0 };
			float s{ 0.0f };
			RE::NiPoint3 p{}, n{};
			int nb[2]{ -1, -1 };
		};

		using SlotWeights = std::array<std::pair<float, int>, 4>;

		SlotWeights TopSlots(const std::array<float, 96>& a_acc, int a_count, int a_fallback)
		{
			SlotWeights top{};
			for (auto& t : top) t = { 0.0f, a_fallback };
			for (int s2 = 0; s2 < 96 && s2 < a_count; ++s2) {
				if (a_acc[s2] <= top[3].first) continue;
				top[3] = { a_acc[s2], s2 };
				for (int j = 3; j > 0 && top[j].first > top[j - 1].first; --j) std::swap(top[j], top[j - 1]);
			}
			float ws = top[0].first + top[1].first + top[2].first + top[3].first;
			if (ws <= 1e-5f) {
				top[0] = { 1.0f, a_fallback };
				top[1] = top[2] = top[3] = { 0.0f, a_fallback };
				ws = 1.0f;
			}
			for (auto& t : top) t.first /= ws;
			return top;
		}

		void AccVertex(const SeamSrc& a_s, std::uint32_t a_v, float a_w, std::array<float, 96>& a_acc, int a_headSlot)
		{
			if (!a_s.raw || !a_s.dec.ok) {   // a face without readable weights: all on the head
				if (a_headSlot >= 0 && a_headSlot < 96) a_acc[a_headSlot] += a_w;
				return;
			}
			const std::uint32_t nb = a_s.sk->skinData->bones;
			for (int k = 0; k < 4; ++k) {
				const auto bi = a_s.dec.Bone(a_s.raw, a_s.lay, a_v, k);
				const float w = a_s.dec.Weight(a_s.raw, a_s.lay, a_v, k);
				if (bi < 0 || static_cast<std::uint32_t>(bi) >= nb || w <= 0.0f) continue;
				const auto s2 = a_s.slotOf[bi];
				if (s2 >= 0 && s2 < 96) a_acc[s2] += w * a_w;
			}
		}

		// any shared bone maps one skin space of the actor into another (the same bind pose holds for all its skins)
		std::optional<RE::NiTransform> SeamToRef(RE::NiSkinInstance* a_a, RE::NiSkinInstance* a_ref)
		{
			if (auto t = SkinToRef(a_a, a_ref)) return t;
			if (!a_a || !a_ref || !a_a->skinData || !a_ref->skinData || !a_a->bones || !a_ref->bones) return std::nullopt;
			for (std::uint32_t i = 0; i < a_a->skinData->bones; ++i) {
				for (std::uint32_t j = 0; j < a_ref->skinData->bones; ++j) {
					if (a_a->bones[i] && a_a->bones[i] == a_ref->bones[j]) {
						return Inverse(a_ref->skinData->boneData[j].skinToBone) * a_a->skinData->boneData[i].skinToBone;
					}
				}
			}
			return std::nullopt;
		}

		bool UnderFaceGen(RE::NiAVObject* a_o)
		{
			for (auto* p = a_o ? a_o->parent : nullptr; p; p = p->parent) {
				if (auto* r = p->GetRTTI(); r && r->name && std::strcmp(r->name, "BSFaceGenNiNode") == 0) return true;
			}
			return false;
		}

		std::uint32_t VertCount(RE::BSGeometry* a_g, RE::NiSkinPartition* a_part)
		{
			if (auto* dyn = AsDynamic(a_g)) return dyn->GetDynamicTrishapeRuntimeData().dataSize / 16;
			return a_part ? a_part->vertexCount : 0;
		}

		// the naked body skin (largest skin shape with the anchor bone, not an overlay, not ours) and the FaceGen face (largest skinned
		// shape under BSFaceGenNiNode on the head bone that is not hair / eyes / brows / mouth parts); the mouth parts' middle (ref space)
		struct SeamShapes
		{
			RE::BSGeometry* body{ nullptr };
			RE::BSGeometry* face{ nullptr };
			std::vector<RE::BSGeometry*> mouth;
			std::vector<RE::BSGeometry*> genital;   // [v49h49c] 3BA_Vagina / 3BA_Anus (the crotch: the seam runs on between the openings)
		};
		SeamShapes FindSeamShapes(RE::NiAVObject* a_root)
		{
			SeamShapes out;
			std::uint32_t bestB = 0, bestF = 0;
			auto& cfg = Settings::Get();
			// [v49h49u] user 18:50 (photo: the seam ran over the hair, none on the face - log 18:41 "face 'GinkoSims_G54_Mix_HL'"): the face was
			// "the largest FaceGen shape that is not named hair / eyes / ..." and a hair head part named otherwise (GinkoSims_G54_Mix_HL) won.
			// The actor's own head parts say which shape is what: the FaceGen shapes carry the head parts' editor IDs - the face part (type
			// Face) is taken by name, every other part (hair, eyes, brows, scars, extra parts) is never the face.
			std::string faceName;
			std::unordered_set<std::string> notFace;
			if (auto* ref = a_root ? a_root->GetUserData() : nullptr) {
				if (auto* act = ref->As<RE::Actor>(); act && act->GetActorBase()) {
					auto* npc = act->GetActorBase();
					std::function<void(RE::BGSHeadPart*)> addPart = [&](RE::BGSHeadPart* a_hp) {
						if (!a_hp) return;
						const char* ed = a_hp->GetFormEditorID();
						const std::string en = ToLower(ed ? ed : "");
						if (!en.empty()) {
							if (a_hp->type.get() == RE::BGSHeadPart::HeadPartType::kFace) {
								if (faceName.empty()) faceName = en;
							} else {
								notFace.insert(en);
							}
						}
						for (auto* x : a_hp->extraParts) addPart(x);
					};
					for (std::int8_t i = 0; npc->headParts && i < npc->numHeadParts; ++i) addPart(npc->headParts[i]);
					if (faceName.empty()) addPart(npc->GetCurrentHeadPartByType(RE::BGSHeadPart::HeadPartType::kFace));
					if (auto* hair = npc->GetCurrentHeadPartByType(RE::BGSHeadPart::HeadPartType::kHair)) addPart(hair);
				}
			}
			bool faceByName = false;
			RE::BSVisit::TraverseScenegraphGeometries(a_root, [&](RE::BSGeometry* g) {
				auto* sk = Skin(g);
				if (!g || !sk || !sk->skinData || !sk->skinPartition || g->GetAppCulled()) return RE::BSVisit::BSVisitControl::kContinue;
				const std::string nm = ToLower(g->name.c_str());
				if (nm.rfind("bsf", 0) == 0 || nm.rfind("aa:", 0) == 0) return RE::BSVisit::BSVisitControl::kContinue;
				const std::uint32_t nv = VertCount(g, sk->skinPartition.get());
				if (UnderFaceGen(g)) {
					if (nm.find("mouth") != std::string::npos || nm.find("teeth") != std::string::npos || nm.find("tongue") != std::string::npos) {
						out.mouth.push_back(g);
						return RE::BSVisit::BSVisitControl::kContinue;
					}
					static constexpr const char* kNot[] = { "hair", "eye", "brow", "beard", "scar", "lash", "virtual", "ground", "tail", "horn", "ear" };
					if (std::any_of(std::begin(kNot), std::end(kNot), [&](const char* k) { return nm.find(k) != std::string::npos; })) {
						return RE::BSVisit::BSVisitControl::kContinue;
					}
					if (notFace.contains(nm) && nm != faceName) return RE::BSVisit::BSVisitControl::kContinue;   // [v49h49u] hair / eyes / ...
					if (!faceName.empty() && nm == faceName && BoneIndex(sk, "NPC Head [Head]") >= 0) {
						out.face = g;   // [v49h49u] the face head part itself
						faceByName = true;
						return RE::BSVisit::BSVisitControl::kContinue;
					}
					if (!faceByName && BoneIndex(sk, "NPC Head [Head]") >= 0 && nv > bestF) {
						bestF = nv;
						out.face = g;
					}
					return RE::BSVisit::BSVisitControl::kContinue;
				}
				if (!IsBodyOverlay(g) && (nm.find("vagina") != std::string::npos || nm.find("anus") != std::string::npos || nm.find("labia") != std::string::npos ||
											 nm.find("pussy") != std::string::npos)) {
					out.genital.push_back(g);
					return RE::BSVisit::BSVisitControl::kContinue;
				}
				if (!IsBodyOverlay(g) && IsSkinShape(g) && BoneIndex(sk, cfg.anchorBone) >= 0 && nv > bestB) {
					bestB = nv;
					out.body = g;
				}
				return RE::BSVisit::BSVisitControl::kContinue;
			});
			return out;
		}

		bool SeamSource(RE::BSGeometry* a_g, RE::NiSkinInstance* a_ref, bool a_face, SeamSrc& a_out, std::string& a_why)
		{
			a_out.g = a_g;
			a_out.sk = Skin(a_g);
			a_out.part = a_out.sk ? a_out.sk->skinPartition.get() : nullptr;
			a_out.face = a_face;
			if (!a_out.part || a_out.part->numPartitions == 0) {
				a_why = "no partition";
				return false;
			}
			const auto t = SeamToRef(a_out.sk, a_ref);
			if (!t) {
				a_why = "no bone shared with the body";
				return false;
			}
			a_out.toRef = *t;
			a_out.raw = RawVerts(a_out.part);
			if (a_out.raw) {
				a_out.lay = Layout(a_out.part->partitions[0].vertexDesc);
				a_out.dec = DecodeBones(a_out.sk, a_out.part);
			}
			if (auto* dyn = AsDynamic(a_g)) {
				auto& rd = dyn->GetDynamicTrishapeRuntimeData();
				const auto* v4 = static_cast<const float*>(rd.dynamicData);
				const std::uint32_t nv = rd.dataSize / 16;
				if (!v4 || nv == 0) {
					a_why = "dynamic shape without data";
					return false;
				}
				a_out.P.resize(nv);
				for (std::uint32_t i = 0; i < nv; ++i) a_out.P[i] = RE::NiPoint3(v4[i * 4], v4[i * 4 + 1], v4[i * 4 + 2]);
			} else {
				if (!a_out.raw) {
					a_why = "no CPU vertices";
					return false;
				}
				a_out.P.resize(a_out.part->vertexCount);
				for (std::uint32_t i = 0; i < a_out.part->vertexCount; ++i) a_out.P[i] = ReadPos(a_out.raw, a_out.lay, i);
			}
			return true;
		}

		// the midline plane of a source in its own skin space (the cut's rule, ShapePlane: the head bone's own x = 0 for head parts)
		bool SeamPlane(const SeamSrc& a_s, Plane& a_pl)
		{
			if (const int hb = BoneIndex(a_s.sk, "NPC Head [Head]"); a_s.face && hb >= 0) {
				const auto boneToSkin = Inverse(a_s.sk->skinData->boneData[hb].skinToBone);
				a_pl.o = g_sagHead.ok ? boneToSkin * g_sagHead.o : boneToSkin.translate;
				a_pl.n = Normalized(boneToSkin.rotate * (g_sagHead.ok ? g_sagHead.n : P3(1.0f, 0.0f, 0.0f)));
				return true;
			}
			PlaneParams pp;
			pp.sagittal = true;
			return ShapePlane(a_s.sk, pp, std::nullopt, a_pl);
		}

		void SeamCrossings(SeamSrc& a_s, int a_srcIdx, std::vector<SeamNode>& a_nodes, std::unordered_map<std::uint64_t, int>& a_key,
			std::vector<std::array<int, 2>>& a_segs)
		{
			Plane pl;
			if (!SeamPlane(a_s, pl)) return;
			const std::uint32_t nv = static_cast<std::uint32_t>(a_s.P.size());
			std::vector<float> d(nv);
			for (std::uint32_t i = 0; i < nv; ++i) d[i] = pl.D(a_s.P[i]);
			// [v49h49y 2] user 23:15 (mesh threads over the painted line): the crossings of the reference mesh's x = 0 - the very edges the
			// painted texture's line was drawn on (gen_overlay_px.py) - at the live (morphed / posed-bind) positions. The vertices near the
			// midline take their reference x (sign agreed with the live plane); the rest keep the live distance (far from the line)
			if (a_s.refX && a_s.refXn > 0) {
				int agree = 0, disagree = 0;
				for (std::size_t k = 0; k < a_s.refXn; ++k) {
					const auto [i, x] = a_s.refX[k];
					if (i >= nv || std::abs(x) < 0.3f) continue;
					((x > 0.0f) == (d[i] > 0.0f) ? agree : disagree)++;
				}
				const float sg = disagree > agree ? -1.0f : 1.0f;
				for (std::size_t k = 0; k < a_s.refXn; ++k) {
					const auto [i, x] = a_s.refX[k];
					if (i < nv) d[i] = x * sg;
				}
			}
			auto node = [&](std::uint32_t a, std::uint32_t b, const RE::NiPoint3& a_triN) {
				const std::uint32_t lo = std::min(a, b), hi = std::max(a, b);
				const std::uint64_t key = (static_cast<std::uint64_t>(a_srcIdx) << 48) | (static_cast<std::uint64_t>(lo) << 24) | hi;
				auto it = a_key.find(key);
				if (it != a_key.end()) {
					a_nodes[it->second].n += a_triN;
					return it->second;
				}
				SeamNode n;
				n.src = a_srcIdx;
				n.va = lo;
				n.vb = hi;
				const float dl = d[lo], dh = d[hi];
				n.s = std::clamp(dl / (dl - dh), 0.0f, 1.0f);
				n.p = a_s.toRef * (a_s.P[lo] + (a_s.P[hi] - a_s.P[lo]) * n.s);
				n.n = a_triN;
				const int id = static_cast<int>(a_nodes.size());
				a_nodes.push_back(n);
				a_key.emplace(key, id);
				return id;
			};
			for (std::uint32_t pi = 0; pi < a_s.part->numPartitions; ++pi) {
				const auto& p = a_s.part->partitions[pi];
				if (!p.triList || p.strips != 0) continue;
				for (std::uint32_t k = 0; k < p.triangles; ++k) {
					const std::uint16_t* t = p.triList + k * 3;
					if (t[0] >= nv || t[1] >= nv || t[2] >= nv || t[0] == t[1] || t[1] == t[2]) continue;
					const bool s0 = d[t[0]] < 0.0f, s1 = d[t[1]] < 0.0f, s2 = d[t[2]] < 0.0f;
					if (s0 == s1 && s1 == s2) continue;
					const RE::NiPoint3 A = a_s.toRef * a_s.P[t[0]], B = a_s.toRef * a_s.P[t[1]], C = a_s.toRef * a_s.P[t[2]];
					const RE::NiPoint3 tn = (B - A).Cross(C - A);
					int ids[2];
					int c = 0;
					if (s0 != s1 && c < 2) ids[c++] = node(t[0], t[1], tn);
					if (s1 != s2 && c < 2) ids[c++] = node(t[1], t[2], tn);
					if (s2 != s0 && c < 2) ids[c++] = node(t[2], t[0], tn);
					if (c == 2 && ids[0] != ids[1]) a_segs.push_back({ ids[0], ids[1] });
				}
			}
		}

		struct SeamPath
		{
			std::vector<int> ids;
			std::vector<std::uint8_t> gapAfter;   // 1: a hole between ids[i] and ids[i+1] (joined across it, nothing drawn there)
			float len{ 0.0f };
		};

		std::vector<SeamPath> ChainSeam(std::vector<SeamNode>& a_nodes, const std::vector<std::array<int, 2>>& a_segs)
		{
			std::vector<std::vector<int>> adj(a_nodes.size());
			for (const auto& s : a_segs) {
				adj[s[0]].push_back(s[1]);
				adj[s[1]].push_back(s[0]);
			}
			std::vector<std::uint8_t> used(a_nodes.size(), 0);
			std::vector<SeamPath> out;
			auto walk = [&](int a_start) {
				SeamPath P;
				int prev = -1, cur = a_start;
				while (cur >= 0 && !used[cur]) {
					used[cur] = 1;
					P.ids.push_back(cur);
					int next = -1;
					for (int nb : adj[cur]) {
						if (nb != prev && !used[nb]) {
							next = nb;
							break;
						}
					}
					prev = cur;
					cur = next;
				}
				return P;
			};
			for (std::size_t i = 0; i < a_nodes.size(); ++i) {   // open chains from their ends first
				if (!used[i] && adj[i].size() == 1) out.push_back(walk(static_cast<int>(i)));
			}
			for (std::size_t i = 0; i < a_nodes.size(); ++i) {   // closed loops (and leftovers of branching)
				if (!used[i] && !adj[i].empty()) out.push_back(walk(static_cast<int>(i)));
			}
			for (auto& P : out) {
				P.gapAfter.assign(P.ids.size(), 0);
				for (std::size_t k = 1; k < P.ids.size(); ++k) P.len += a_nodes[P.ids[k]].p.GetDistance(a_nodes[P.ids[k - 1]].p);
			}
			return out;
		}

		// joins the pieces end to end where their ends are close (the neck between body and face, small breaks)
		void JoinSeam(std::vector<SeamPath>& a_paths, const std::vector<SeamNode>& a_nodes, float a_gap)
		{
			for (bool joined = true; joined;) {
				joined = false;
				float best = a_gap;
				int bi = -1, bj = -1, be = 0;
				for (int i = 0; i < static_cast<int>(a_paths.size()); ++i) {
					for (int j = 0; j < static_cast<int>(a_paths.size()); ++j) {
						if (i == j || a_paths[i].ids.empty() || a_paths[j].ids.empty()) continue;
						// e: 0 = i.back -> j.front, 1 = i.back -> j.back, 2 = i.front -> j.front, 3 = i.front -> j.back
						const RE::NiPoint3 ie[2] = { a_nodes[a_paths[i].ids.back()].p, a_nodes[a_paths[i].ids.front()].p };
						const RE::NiPoint3 je[2] = { a_nodes[a_paths[j].ids.front()].p, a_nodes[a_paths[j].ids.back()].p };
						for (int e = 0; e < 4; ++e) {
							const float dd = ie[e / 2].GetDistance(je[e % 2]);
							if (dd < best) {
								best = dd;
								bi = i, bj = j, be = e;
							}
						}
					}
				}
				if (bi < 0) break;
				auto A = std::move(a_paths[bi]);
				auto B = std::move(a_paths[bj]);
				auto rev = [](SeamPath& p) {
					std::reverse(p.ids.begin(), p.ids.end());
					if (p.gapAfter.size() > 1) {
						std::vector<std::uint8_t> g(p.gapAfter.size(), 0);
						for (std::size_t k = 0; k + 1 < p.gapAfter.size(); ++k) g[p.gapAfter.size() - 2 - k] = p.gapAfter[k];
						p.gapAfter = g;
					}
				};
				if (be >= 2) rev(A);         // the joining end of A at its back
				if (be % 2 == 1) rev(B);     // the joining end of B at its front
				const float jd = a_nodes[A.ids.back()].p.GetDistance(a_nodes[B.ids.front()].p);
				A.gapAfter.back() = jd > 0.25f ? 1 : 0;
				A.ids.insert(A.ids.end(), B.ids.begin(), B.ids.end());
				A.gapAfter.insert(A.gapAfter.end(), B.gapAfter.begin(), B.gapAfter.end());
				A.len += B.len + jd;
				const int hi = std::max(bi, bj), lo = std::min(bi, bj);
				a_paths.erase(a_paths.begin() + hi);
				a_paths.erase(a_paths.begin() + lo);
				a_paths.push_back(std::move(A));
				joined = true;
			}
		}

		// per-vertex writer for a cloned template partition (layout as AttachStabFringe writes it)
		struct TplWriter
		{
			std::uint8_t* raw{ nullptr };
			VertexLayout lay{};
			RE::NiSkinPartition::Partition* fp{ nullptr };
			std::uint32_t nOff{ 0 }, uvOff{ 0 }, sOff{ 0 };
			bool cpuW{ false };
			RE::NiTransform fromRef{};
			void Write(std::uint32_t a_g, const RE::NiPoint3& a_pRef, RE::NiPoint3 a_nRef, RE::NiPoint3 a_tRef, float a_u, float a_v, const SlotWeights& a_w) const
			{
				RE::NiPoint3 nIn = Normalized(fromRef.rotate * Normalized(a_nRef));
				RE::NiPoint3 tg = fromRef.rotate * a_tRef;
				tg = Normalized(tg - nIn * (nIn * tg));
				if (tg.SqrLength() < 0.5f) {
					const RE::NiPoint3 up = std::abs(nIn.z) < 0.9f ? RE::NiPoint3(0.0f, 0.0f, 1.0f) : RE::NiPoint3(0.0f, 1.0f, 0.0f);
					tg = Normalized(up.Cross(nIn));
				}
				const RE::NiPoint3 bt = nIn.Cross(tg);
				auto* vb = raw + static_cast<std::size_t>(a_g) * lay.size;
				WritePos(raw, lay, a_g, fromRef * a_pRef);
				if (lay.full) std::memcpy(vb + lay.posOffset + 12, &bt.x, 4);
				const std::uint16_t h2[2]{ FloatToHalf(a_u), FloatToHalf(a_v) };
				std::memcpy(vb + uvOff, h2, 4);
				vb[nOff] = ToB8(nIn.x), vb[nOff + 1] = ToB8(nIn.y), vb[nOff + 2] = ToB8(nIn.z), vb[nOff + 3] = ToB8(bt.y);
				vb[nOff + 4] = ToB8(tg.x), vb[nOff + 5] = ToB8(tg.y), vb[nOff + 6] = ToB8(tg.z), vb[nOff + 7] = ToB8(bt.z);
				auto* sk8 = vb + sOff;
				for (int k = 0; k < 4; ++k) {
					const float w = a_w[k].first;
					const std::uint16_t hw = FloatToHalf(w);
					std::memcpy(sk8 + 2 * k, &hw, 2);
					sk8[8 + k] = static_cast<std::uint8_t>(w > 0.0f ? a_w[k].second : 0);
					if (cpuW && a_g < fp->vertices) {
						fp->weights[a_g * fp->bonesPerVertex + k] = w;
						fp->bonePalette[a_g * fp->bonesPerVertex + k] = sk8[8 + k];
					}
				}
			}
		};

		// clone + rebind + deep-copied partition of a template shape; the writer set up for it
		struct TplClone
		{
			RE::NiPointer<RE::NiAVObject> hold;
			RE::BSGeometry* geo{ nullptr };
			RE::NiSkinInstance* sk{ nullptr };
			RE::NiPointer<RE::NiSkinPartition> part;
			TplWriter w;
			std::vector<RE::NiPoint3> tplPos, tplNrm;   // the template's own positions / normals (skin space) before we write
			std::string why;
		};
		bool CloneTemplate(const char* a_model, RE::NiAVObject* a_root, RE::NiSkinInstance* a_ref, const char* a_name, TplClone& a_c)
		{
			using V = RE::BSGraphics::Vertex;
			auto* m = Model(a_model);
			RE::BSGeometry* tshape = nullptr;
			if (m) {
				RE::BSVisit::TraverseScenegraphGeometries(m, [&](RE::BSGeometry* g) {
					tshape = g;
					return RE::BSVisit::BSVisitControl::kStop;
				});
			}
			auto* obj = tshape && Skin(tshape) && Skin(tshape)->skinPartition ? tshape->Clone() : nullptr;
			a_c.hold = RE::NiPointer<RE::NiAVObject>(obj);
			a_c.geo = obj ? obj->AsGeometry() : nullptr;
			if (!a_c.geo) {
				a_c.why = std::format("template missing (meshes\\{})", a_model);
				return false;
			}
			a_c.geo->name = a_name;
			if (!Rebind(a_c.geo, a_root)) {
				a_c.why = "template bones not on the actor";
				return false;
			}
			a_c.sk = Skin(a_c.geo);
			std::string why;
			a_c.part = DeepCopy(a_c.sk->skinPartition.get(), why);
			auto* raw = a_c.part ? const_cast<std::uint8_t*>(RawVerts(a_c.part.get())) : nullptr;
			const auto toRef = a_c.sk && a_ref ? SeamToRef(a_c.sk, a_ref) : std::nullopt;   // [v49h49u] SkinToRef first, else any shared bone (head only)
			if (!raw || !toRef || a_c.part->numPartitions != 1 || !a_c.part->partitions[0].triList || !a_c.sk->skinData) {
				a_c.why = "template partition (" + why + ")";
				return false;
			}
			auto& fp = a_c.part->partitions[0];
			const auto& desc = fp.vertexDesc;
			if (!desc.HasFlag(V::VF_NORMAL) || !desc.HasFlag(V::VF_TANGENT) || !desc.HasFlag(V::VF_SKINNED) || !desc.HasFlag(V::VF_UV)) {
				a_c.why = "template layout";
				return false;
			}
			a_c.w.raw = raw;
			a_c.w.lay = Layout(desc);
			a_c.w.fp = &fp;
			a_c.w.nOff = desc.GetAttributeOffset(V::VA_NORMAL);
			a_c.w.uvOff = desc.GetAttributeOffset(V::VA_TEXCOORD0);
			a_c.w.sOff = desc.GetAttributeOffset(V::VA_SKINNING);
			a_c.w.cpuW = fp.weights && fp.bonePalette && fp.bonesPerVertex >= 4;
			a_c.w.fromRef = Inverse(*toRef);
			const std::uint32_t nv = a_c.part->vertexCount;
			a_c.tplPos.resize(nv);
			a_c.tplNrm.resize(nv);
			for (std::uint32_t i = 0; i < nv; ++i) {
				a_c.tplPos[i] = ReadPos(raw, a_c.w.lay, i);
				const auto* vb = raw + static_cast<std::size_t>(i) * a_c.w.lay.size + a_c.w.nOff;
				auto un = [](std::uint8_t b) { return static_cast<float>(b) / 127.5f - 1.0f; };
				a_c.tplNrm[i] = RE::NiPoint3(un(vb[0]), un(vb[1]), un(vb[2]));
			}
			return true;
		}

		bool FinishTemplate(TplClone& a_c, RE::NiNode* a_rootNode, const std::vector<std::array<std::uint32_t, 3>>& a_tris)
		{
			auto& fp = a_c.part->partitions[0];
			for (std::uint32_t k = 0; k < fp.triangles; ++k) {
				auto* t = fp.triList + k * 3;
				if (k < a_tris.size()) {
					t[0] = static_cast<std::uint16_t>(a_tris[k][0]);
					t[1] = static_cast<std::uint16_t>(a_tris[k][1]);
					t[2] = static_cast<std::uint16_t>(a_tris[k][2]);
				} else {
					t[0] = t[1] = t[2] = 0;
				}
			}
			if (!UploadVertices(a_c.part.get(), a_c.w.lay) || !UploadIndices(a_c.part.get())) {
				a_c.why = "upload failed";
				return false;
			}
			a_c.sk->skinPartition = a_c.part;
			if (auto* lsp = netimmerse_cast<RE::BSLightingShaderProperty*>(a_c.geo->GetGeometryRuntimeData().properties[RE::BSGeometry::States::kEffect].get())) {
				lsp->SetFlags(RE::BSShaderProperty::EShaderPropertyFlag8::kSkinned, true);
			}
			a_rootNode->AttachChild(a_c.geo, true);
			Refresh(a_c.geo);
			return true;
		}
	}

	int RemoveSeam(RE::NiAVObject* a_root)
	{
		auto* rn = a_root ? a_root->AsNode() : nullptr;
		if (!rn) return 0;
		int n = 0;
		for (const char* nm : { kSeamWoundNode, kSeamStitchNode }) {
			while (auto* o = rn->GetObjectByName(RE::BSFixedString(nm))) {
				RE::NiPointer<RE::NiAVObject> keep(o);
				if (!o->parent) break;
				o->parent->DetachChild(o);
				++n;
			}
		}
		return n;
	}

	bool HasSeam(RE::NiAVObject* a_root, RE::BSGeometry** a_builtOn)
	{
		auto* rn = a_root ? a_root->AsNode() : nullptr;
		if (!rn) return false;
		const bool has = rn->GetObjectByName(RE::BSFixedString(kSeamWoundNode)) || rn->GetObjectByName(RE::BSFixedString(kSeamStitchNode));
		if (a_builtOn) *a_builtOn = FindSeamShapes(a_root).body;
		return has;
	}

	// [v49h49u] a_headOnly: the face alone (PDA's severed head on the stake: the seam goes with the head - user 18:50)
	// [v49h49v] a_bodyByOverlay: the body's own part of the seam is the overlay texture (BSF_PDAHook: Body [Ovl#] = BSF_SeamBody.dds) - only
	// the face and the genital shapes get the mesh seam
	std::string AttachSeam(RE::Actor* a_actor, RE::BSGeometry** a_builtOn, bool a_headOnly, bool a_bodyByOverlay, bool a_faceByOverlay)
	{
		auto& cfg = Settings::Get();
		auto* root = a_actor ? SceneUtil::Body3D(a_actor) : nullptr;
		auto* rootNode = root ? root->AsNode() : nullptr;
		if (!rootNode) return "no 3D";
		RemoveSeam(root);
		const auto shapes = FindSeamShapes(root);
		RE::BSGeometry* baseShape = a_headOnly ? shapes.face : shapes.body;
		if (a_builtOn) *a_builtOn = baseShape;
		if (!baseShape) return a_headOnly ? "no face shape on the head" : "no naked body skin on the actor (worn armour?) - waits for it";
		auto* ref = Skin(baseShape);
		std::vector<SeamSrc> src;
		std::string why;
		if (!a_headOnly) {
			SeamSrc b;
			if (!SeamSource(shapes.body, ref, false, b, why)) return "body: " + why;
			if (a_bodyByOverlay && cfg.pdaSeamMeshThreads) b.refX = kRefXBody, b.refXn = std::size(kRefXBody);   // [v49h49y 2]
			src.push_back(std::move(b));
		}
		std::string faceNote = "no face";
		int faceIdx = -1;
		if (shapes.face) {
			SeamSrc f;
			if (SeamSource(shapes.face, ref, true, f, why)) {
				if (a_faceByOverlay && cfg.pdaSeamMeshThreads) f.refX = kRefXHead, f.refXn = std::size(kRefXHead);   // [v49h49y 2]
				faceNote = std::format("face '{}'", shapes.face->name.c_str());
				faceIdx = static_cast<int>(src.size());
				src.push_back(std::move(f));
			} else {
				faceNote = "face: " + why;
			}
		}
		if (a_headOnly && src.empty()) return faceNote;
		// [v49h49c] user 18:49 "아래쪽(애널과 질 입구 사이) 쪽도": the 3BA body is open at the crotch, the vulva and the anus are shapes of
		// their own - their outside surface carries the seam on between the openings (the perineum); their canals are left out below
		int genitalSrc = 0;
		for (auto* gg : a_headOnly ? std::vector<RE::BSGeometry*>{} : shapes.genital) {
			SeamSrc gs;
			std::string w2;
			if (!SeamSource(gg, ref, false, gs, w2)) continue;
			const std::string gn = ToLower(gg->name.c_str());
			gs.genital = gn.find("anus") != std::string::npos ? 2 : 1;
			src.push_back(std::move(gs));
			++genitalSrc;
		}
		// the mouth's middle in the body's frame (teeth / tongue parts): the lips lie in front of it at its height
		RE::NiPoint3 mouthC{};
		bool mouthOk = false;
		{
			RE::NiPoint3 c{};
			std::size_t n = 0;
			for (auto* mg : shapes.mouth) {
				SeamSrc m;
				std::string w2;
				if (!SeamSource(mg, ref, true, m, w2) || m.P.empty()) continue;
				for (const auto& q : m.P) c += m.toRef * q;
				n += m.P.size();
			}
			if (n > 0) {
				mouthC = c / static_cast<float>(n);
				mouthOk = true;
			}
		}
		// the templates (their bones on this actor) and every source bone -> a template slot
		TplClone W, S;
		if (!CloneTemplate(kSeamWoundModel, root, ref, kSeamWoundNode, W)) return "wound: " + W.why;
		const bool stitches = cfg.pdaStitchSpacing > 0.2f;
		if (stitches && !CloneTemplate(kSeamStitchModel, root, ref, kSeamStitchNode, S)) return "stitches: " + S.why;
		const std::uint32_t fnb = W.sk->skinData->bones;
		int spineSlot = 0, headSlot = -1;
		for (std::uint32_t i = 0; i < fnb; ++i) {
			const std::string_view bn = W.sk->bones[i] ? W.sk->bones[i]->name.c_str() : "";
			if (bn == cfg.anchorBone) spineSlot = static_cast<int>(i);
			if (bn == "NPC Head [Head]") headSlot = static_cast<int>(i);
		}
		for (auto& s : src) {
			const std::uint32_t nb = s.sk->skinData->bones;
			s.slotOf.assign(nb, -1);
			for (std::uint32_t b = 0; b < nb; ++b) {
				RE::NiAVObject* n = s.sk->bones[b];
				for (int up = 0; n && up < 16 && s.slotOf[b] < 0; ++up, n = n->parent) {
					for (std::uint32_t i = 0; i < fnb; ++i) {
						if (W.sk->bones[i] == n) {
							s.slotOf[b] = static_cast<std::int32_t>(i);
							break;
						}
					}
				}
				if (s.slotOf[b] < 0) s.slotOf[b] = spineSlot;
			}
		}
		// the stitch template shares the wound template's bone list (gen_seam.py BONES) - checked, not assumed
		if (stitches) {
			bool same = S.sk->skinData->bones == fnb;
			for (std::uint32_t i = 0; same && i < fnb; ++i) same = S.sk->bones[i] == W.sk->bones[i];
			if (!same) return "stitches: bone list differs from the wound's";
		}
		// crossings -> chains -> one seam
		std::vector<SeamNode> nodes;
		std::unordered_map<std::uint64_t, int> keys;
		std::vector<std::array<int, 2>> segs;
		for (int i = 0; i < static_cast<int>(src.size()); ++i) SeamCrossings(src[i], i, nodes, keys, segs);
		if (nodes.size() < 8) return std::format("the midline plane crosses {} edges only ({})", nodes.size(), faceNote);
		// outward normals: the triangle normals of a skin point out of the body - one source wound the other way turns as a whole
		bool bodyFlipped = false;
		for (int si = 0; si < static_cast<int>(src.size()); ++si) {
			if (src[si].genital) {   // the canals turn the vote: the same author's winding as the body's
				if (bodyFlipped) {
					for (auto& q : nodes) if (q.src == si) q.n = q.n * -1.0f;
				}
				continue;
			}
			RE::NiPoint3 c{};
			int n = 0;
			for (auto& q : nodes) if (q.src == si) c += q.p, ++n;
			if (!n) continue;
			c = c / static_cast<float>(n);
			int out = 0, in = 0;
			for (auto& q : nodes) {
				if (q.src != si) continue;
				const RE::NiPoint3 r(0.0f, q.p.y - c.y, q.p.z - c.z);   // away from the shape's middle within the midline plane
				((q.n * r) >= 0.0f ? out : in)++;
			}
			if (in > out) {
				for (auto& q : nodes) if (q.src == si) q.n = q.n * -1.0f;
				if (si == 0) bodyFlipped = true;
			}
		}
		// [v49h49c] the genital shapes: only their outside surface - a crossing whose outward normal (in the midline plane) runs into another
		// crossing segment within 8 u looks into a canal (vagina / anus walls), and the canal's deep end lies far above the shape's lowest point
		std::vector<std::uint8_t> dropNode(nodes.size(), 0);
		int genitalKept = 0, genitalDropped = 0;
		float canalY = 0.0f;
		bool canalOk = false;
		if (genitalSrc > 0) {
			float zLow = 1e9f;
			for (auto& q : nodes) if (src[q.src].genital) zLow = std::min(zLow, q.p.z);
			auto hits = [&](int a_id) {
				const auto& q = nodes[a_id];
				float dy = q.n.y, dz = q.n.z;
				const float l = std::sqrt(dy * dy + dz * dz);
				if (l < 1e-4f) return false;
				dy /= l, dz /= l;
				const float oy = q.p.y + dy * 0.05f, oz = q.p.z + dz * 0.05f;
				for (const auto& sg : segs) {
					if (sg[0] == a_id || sg[1] == a_id) continue;
					const auto& A = nodes[sg[0]].p;
					const auto& B = nodes[sg[1]].p;
					const float ey = B.y - A.y, ez = B.z - A.z;
					const float den = dy * ez - dz * ey;
					if (std::abs(den) < 1e-7f) continue;
					const float wy = A.y - oy, wz = A.z - oz;
					const float t = (wy * ez - wz * ey) / den;    // along the ray
					const float u = (wy * dz - wz * dy) / den;    // along the segment
					if (t > 0.0f && t < 8.0f && u >= 0.0f && u <= 1.0f) return true;
				}
				return false;
			};
			for (int i = 0; i < static_cast<int>(nodes.size()); ++i) {
				if (!src[nodes[i].src].genital) continue;
				if (nodes[i].p.z > zLow + 2.0f || hits(i)) {
					dropNode[i] = 1;
					++genitalDropped;
				} else {
					++genitalKept;
				}
			}
			std::erase_if(segs, [&](const std::array<int, 2>& sg) { return dropNode[sg[0]] || dropNode[sg[1]]; });
			// the vaginal canal's middle (front <-> back): the vulva lies in front of it (left free: no ribbon, no thread - it would sew the
			// opening shut and float over the cleft between the labia), the perineum behind it carries the seam on to the anus
			float cy = 0.0f;
			int cn = 0;
			for (int i = 0; i < static_cast<int>(nodes.size()); ++i) {
				if (dropNode[i] && src[nodes[i].src].genital == 1) cy += nodes[i].p.y, ++cn;
			}
			if (cn > 0) canalY = cy / static_cast<float>(cn), canalOk = true;
		}
		for (auto& q : nodes) {
			q.n.x = 0.0f;   // in the midline plane (the seam lies across x)
			q.n = q.n.Length() > 1e-4f ? Normalized(q.n) : P3(0.0f, 1.0f, 0.0f);
		}
		auto paths = ChainSeam(nodes, segs);
		// the mouth's inside (face pieces under 4 u), stray bits; the crotch's short pieces between the openings stay (2-3 u of perineum)
		std::erase_if(paths, [&](const SeamPath& p) { return p.ids.size() < 3 || p.len < (src[nodes[p.ids.front()].src].face ? 4.0f : 0.8f); });
		JoinSeam(paths, nodes, std::clamp(cfg.pdaSeamJoinGap, 0.3f, 8.0f));
		std::erase_if(paths, [](const SeamPath& p) { return p.len < 10.0f; });
		if (paths.empty()) return "no midline piece long enough";
		float total = 0.0f;
		for (auto& p : paths) total += p.len;
		// columns along every path; a column is drawn unless a hole / the mouth is near
		constexpr int kLineCols = 96;   // [v49h49d] kept free for the seam under the genitals (ribbon columns at 0.1 u over the vulva / anus)
		const float ds = std::max(0.3f, total / static_cast<float>(kSeamCols - 4 * paths.size() - 8 - kLineCols));
		// [v49h49y 2] user 23:15: the painted threads did not show - the painted shapes keep the ribbon in the texture and get the MESH
		// threads (black, thicker, closer) along the same line (their crossings are the reference x = 0: SeamSrc.refX)
		const bool threadsOnPaint = cfg.pdaSeamMeshThreads && (a_bodyByOverlay || a_faceByOverlay) && !a_headOnly;
		struct Col
		{
			RE::NiPoint3 p, n, t;
			float arc{ 0.0f };
			int node{ 0 };
			bool draw{ true };
			bool stitch{ true };   // a thread may sit here (not on the lips' line when the seam runs over the mouth)
			bool runStart{ false };
			bool ovl{ false };     // [v49h49w] left to the body's overlay texture (not a hole: its neighbours are not cleared)
			// [v49h49d] under the genitals: rows laid one by one (positions / normals / weights / u of their own); mid false: no middle band;
			// mir: a joining column of a main path that runs the other way (its rows mirrored)
			bool mid{ true };
			bool mir{ false };
			bool rowsSet{ false };
			std::array<RE::NiPoint3, kSeamRows> rp{}, rn{};
			std::array<SlotWeights, kSeamRows> rw{};
			std::array<float, kSeamRows> ru{};
			std::array<bool, kSeamRows> skin{ true, true, true, true };   // a row on the skin (false: under a genital shape)
		};
		std::vector<std::vector<Col>> cols(paths.size());
		const float mouthClear = cfg.pdaSeamOverMouth ? 0.0f : std::clamp(cfg.pdaSeamMouthClear, 0.0f, 10.0f);
		int mouthCut = 0;
		for (std::size_t pi = 0; pi < paths.size(); ++pi) {
			const auto& P = paths[pi];
			std::vector<float> arc(P.ids.size(), 0.0f);
			for (std::size_t k = 1; k < P.ids.size(); ++k) arc[k] = arc[k - 1] + nodes[P.ids[k]].p.GetDistance(nodes[P.ids[k - 1]].p);
			const int nc = std::max(2, static_cast<int>(std::floor(P.len / ds)) + 1);
			std::size_t seg = 0;
			for (int c = 0; c < nc; ++c) {
				const float a = std::min(P.len, static_cast<float>(c) * ds);
				while (seg + 2 < P.ids.size() && arc[seg + 1] < a) ++seg;
				const float sl = std::max(1e-5f, arc[seg + 1] - arc[seg]);
				const float f = std::clamp((a - arc[seg]) / sl, 0.0f, 1.0f);
				const auto& A = nodes[P.ids[seg]];
				const auto& B = nodes[P.ids[seg + 1]];
				Col col;
				col.p = A.p + (B.p - A.p) * f;
				col.n = Normalized(A.n * (1.0f - f) + B.n * f);
				col.t = Normalized(B.p - A.p);
				col.arc = a;
				col.node = f < 0.5f ? P.ids[seg] : P.ids[seg + 1];
				col.draw = !P.gapAfter[seg];
				// [v49h49w] user 20:42 (the throat): the face's mesh seam and the body's painted one did not meet - the join between the face
				// piece and the body piece (the head's neck lies over the body's neck top) counted as a hole, nothing was laid over it and the
				// face's last 0.5 u were cleared. With the body painted the join is no hole: the face's line runs to its own end, the body's
				// paint (BSF_SeamBody.dds, no fade at the neck) goes on under the head's neck edge
				if (a_bodyByOverlay && !a_headOnly && P.gapAfter[seg] && (A.src == 0) != (B.src == 0) &&
					(src[A.src].face || src[B.src].face)) {
					col.ovl = true;
					col.stitch = false;
				}
				// the lips: in front of the mouth parts, within fSeamMouthClear above / below their middle (the chin and the nose stay - an
				// open jaw sinks the chin under the seam's line rather than leaving it in the air; the lips would leave it in the opening)
				if (mouthOk && mouthClear > 0.0f && std::abs(col.p.z - mouthC.z) < mouthClear && col.p.y > mouthC.y - 0.5f) {
					col.draw = false;
					++mouthCut;
				}
				// [v49h49v] user 19:45: on the body the seam is painted (overlay) - one line on the sternum between the breasts (the mesh seam
				// followed the morphed breasts' touching skin: two lines when they part) and it moves / swells with the skin (the mesh seam sank
				// under the belly / the nape when they morphed). Its mesh columns on the body are left out.
				if (a_bodyByOverlay && !a_headOnly && nodes[col.node].src == 0) {
					col.draw = false;
					col.stitch = threadsOnPaint;   // [v49h49y 2] the mesh threads over the painted line
					col.ovl = true;
				}
				// [v49h49y] the face painted as well (Face [Ovl#] = BSF_SeamHead.dds): its mesh columns are left out like the body's
				if (a_faceByOverlay && src[nodes[col.node].src].face) {
					col.draw = false;
					col.stitch = threadsOnPaint;
					col.ovl = true;
				}
				// [v49h49c] the vulva (in front of the canal) left free; the perineum behind it gets ribbon and threads
				if (src[nodes[col.node].src].genital == 1 && (!canalOk || col.p.y > canalY)) {
					col.draw = false;
					col.stitch = false;
				}
				cols[pi].push_back(col);
			}
			// a hole also clears its neighbourhood (0.5 u) so the ribbon ends do not hang over it
			auto& C = cols[pi];
			std::vector<std::uint8_t> nd(C.size(), 0);
			for (std::size_t k = 0; k < C.size(); ++k) {
				if (C[k].draw || C[k].ovl) continue;
				for (std::size_t j = 0; j < C.size(); ++j) {
					if (std::abs(C[j].arc - C[k].arc) < 0.5f) nd[j] = 1;
				}
			}
			for (std::size_t k = 0; k < C.size(); ++k) if (nd[k]) C[k].draw = false;
		}
		// [v49h49d] the column normals averaged over 0.9 u along each path (the crossings' normals are noisy at the openings' rims - the
		// ribbon twisted at the perineum); the face's columns keep theirs (the lips' fold is real)
		for (auto& C : cols) {
			std::vector<RE::NiPoint3> nn(C.size());
			for (std::size_t k = 0; k < C.size(); ++k) {
				nn[k] = C[k].n;
				if (src[nodes[C[k].node].src].face) continue;
				RE::NiPoint3 m{};
				for (std::size_t j = k; j-- > 0 && C[k].arc - C[j].arc <= 0.45f;) {
					if (!src[nodes[C[j].node].src].face) m += C[j].n;
				}
				for (std::size_t j = k; j < C.size() && C[j].arc - C[k].arc <= 0.45f; ++j) {
					if (!src[nodes[C[j].node].src].face) m += C[j].n;
				}
				if (m.Length() > 1e-4f) nn[k] = Normalized(m);
			}
			for (std::size_t k = 0; k < C.size(); ++k) C[k].n = nn[k];
		}
		// [v49h49c] user 18:49: the lips - the line between them (the face's midline lies deepest there, in front of the mouth parts) keeps
		// no thread in fSeamLipStitchClear u above / below it; one thread sits on each lip, at the lip's most forward point
		std::vector<std::pair<std::size_t, std::size_t>> lipStitch;   // (path, column)
		float lipLine = 0.0f;
		bool lipOk = false;
		if (mouthOk && cfg.pdaSeamOverMouth && faceIdx >= 0) {
			float bestY = 1e9f;
			for (std::size_t pi = 0; pi < cols.size(); ++pi) {
				for (const auto& c : cols[pi]) {
					if (nodes[c.node].src != faceIdx || c.p.y < mouthC.y - 0.5f || std::abs(c.p.z - mouthC.z) > 1.2f) continue;
					if (c.p.y < bestY) bestY = c.p.y, lipLine = c.p.z, lipOk = true;
				}
			}
			if (lipOk) {
				const float clear = std::clamp(cfg.pdaSeamLipStitchClear, 0.3f, 4.0f);
				std::pair<std::size_t, std::size_t> up{ SIZE_MAX, 0 }, lo{ SIZE_MAX, 0 };
				float upY = -1e9f, loY = -1e9f;
				for (std::size_t pi = 0; pi < cols.size(); ++pi) {
					for (std::size_t k = 0; k < cols[pi].size(); ++k) {
						auto& c = cols[pi][k];
						if (nodes[c.node].src != faceIdx || c.p.y < mouthC.y - 0.5f) continue;
						const float dz = c.p.z - lipLine;
						if (std::abs(dz) < clear) {
							c.stitch = false;
							++mouthCut;
						}
						if (!c.draw) continue;
						if (dz > 0.15f && dz < 1.6f && c.p.y > upY) upY = c.p.y, up = { pi, k };
						if (dz < -0.15f && dz > -1.8f && c.p.y > loY) loY = c.p.y, lo = { pi, k };
					}
				}
				if (up.first != SIZE_MAX) lipStitch.push_back(up);
				if (lo.first != SIZE_MAX) lipStitch.push_back(lo);
			}
		}
		// weights of a column: its crossing's two vertices
		auto colWeights = [&](const Col& a_c) {
			std::array<float, 96> acc{};
			const auto& n = nodes[a_c.node];
			const auto& s = src[n.src];
			AccVertex(s, n.va, 1.0f - n.s, acc, headSlot);
			AccVertex(s, n.vb, n.s, acc, headSlot);
			return TopSlots(acc, static_cast<int>(fnb), (n.src == 0 && !a_headOnly) ? spineSlot : (headSlot >= 0 ? headSlot : spineSlot));
		};
		// ---- the wound ribbon
		const float half = std::clamp(cfg.pdaSeamWidth, 0.2f, 6.0f) * 0.5f;
		const float lift = std::clamp(cfg.pdaSeamLift, 0.0f, 0.5f);
		constexpr float kTexLen = 16.0f;   // u of seam per texture repeat (512 px)
		// ---- [v49h49d] user 19:16 "생식기가 없다고 생각을 해봐? 그러면 자연스럽게 1자로 쭉 내려오는 형태로 꿰맨 자국이 생길거 아니야? 그 상태로 그
		// 꿰맨 자국 위에 생식기 텍스쳐를 덮어 씌운다고 생각해봐 ... 생식기 메쉬나 그건 그대로 냅둬야해": over the vulva the seam runs straight on
		// as if the genitals were not there and they cover it - from the pubis' ribbon end to the perineum's ribbon start, along the
		// vulva's midline, every row of the ribbon is cast onto the surface under it (body skin / genital shape triangles): a row landing
		// on the skin lies on it; a row landing on a genital shape goes fSeamUnderDepth under it (never above the midline's own surface),
		// so the genital shape hides it - the seam shows only where the skin shows, its end shaped by the genitals' outline. A band whose
		// corners all lie under the genitals is not drawn (it would show through the openings); no thread where any row is covered. The
		// rows carry the weights of the triangles under them (the labia bones: what lies under the labia moves with them). The genital
		// shapes themselves are not touched.
		std::string lineNote = !cfg.pdaSeamGenitalLines ? std::string(", under the genitals: off") : std::string();
		if (cfg.pdaSeamGenitalLines && genitalSrc > 0) {
			// the triangles and vertices round the genital shapes (body skin + genital shapes; ref space)
			struct RTri
			{
				RE::NiPoint3 a, b, c;
				int s;
				std::uint32_t v[3];
			};
			std::vector<RTri> rt;
			bool any = false;
			RE::NiPoint3 bbLo{}, bbHi{};
			for (const auto& SS : src) {
				if (SS.genital == 0) continue;
				for (const auto& v : SS.P) {
					const RE::NiPoint3 q = SS.toRef * v;
					if (!any) bbLo = bbHi = q, any = true;
					bbLo = { std::min(bbLo.x, q.x), std::min(bbLo.y, q.y), std::min(bbLo.z, q.z) };
					bbHi = { std::max(bbHi.x, q.x), std::max(bbHi.y, q.y), std::max(bbHi.z, q.z) };
				}
			}
			bbLo -= RE::NiPoint3(4.0f, 4.0f, 4.0f), bbHi += RE::NiPoint3(4.0f, 4.0f, 4.0f);
			for (int si = 0; any && si < static_cast<int>(src.size()); ++si) {
				auto& SS = src[si];
				if (SS.face) continue;
				const std::uint32_t nv = static_cast<std::uint32_t>(SS.P.size());
				for (std::uint32_t pi = 0; pi < SS.part->numPartitions; ++pi) {
					const auto& pp = SS.part->partitions[pi];
					if (!pp.triList || pp.strips != 0) continue;
					for (std::uint32_t k = 0; k < pp.triangles; ++k) {
						const std::uint16_t* t = pp.triList + k * 3;
						if (t[0] >= nv || t[1] >= nv || t[2] >= nv) continue;
						RTri T{ SS.toRef * SS.P[t[0]], SS.toRef * SS.P[t[1]], SS.toRef * SS.P[t[2]], si, { t[0], t[1], t[2] } };
						const RE::NiPoint3 m = (T.a + T.b + T.c) / 3.0f;
						if (m.x < bbLo.x || m.y < bbLo.y || m.z < bbLo.z || m.x > bbHi.x || m.y > bbHi.y || m.z > bbHi.z) continue;
						rt.push_back(T);
					}
				}
			}
			auto triWeights = [&](const RTri& T, float bu, float bv) {
				std::array<float, 96> acc{};
				AccVertex(src[T.s], T.v[0], 1.0f - bu - bv, acc, headSlot);
				AccVertex(src[T.s], T.v[1], bu, acc, headSlot);
				AccVertex(src[T.s], T.v[2], bv, acc, headSlot);
				return TopSlots(acc, static_cast<int>(fnb), spineSlot);
			};
			struct RHit
			{
				RE::NiPoint3 p, n;
				SlotWeights w{};
				int s{ 0 };
				bool ok{ false };
			};
			auto cast = [&](const RE::NiPoint3& o, const RE::NiPoint3& d) {
				RHit h;
				float best = 1e9f, bu = 0.0f, bv = 0.0f;
				const RTri* bt = nullptr;
				for (const auto& T : rt) {
					const RE::NiPoint3 e1 = T.b - T.a, e2 = T.c - T.a, hv = d.Cross(e2);
					const float a = e1 * hv;
					if (std::abs(a) < 1e-9f) continue;
					const float f = 1.0f / a;
					const RE::NiPoint3 sv = o - T.a;
					const float u = f * (sv * hv);
					if (u < 0.0f || u > 1.0f) continue;
					const RE::NiPoint3 q = sv.Cross(e1);
					const float v = f * (d * q);
					if (v < 0.0f || u + v > 1.0f) continue;
					const float t = f * (e2 * q);
					if (t > 1e-4f && t < best) best = t, bu = u, bv = v, bt = &T;
				}
				if (!bt) return h;
				h.ok = true;
				h.s = bt->s;
				h.p = o + d * best;
				h.n = Normalized((bt->b - bt->a).Cross(bt->c - bt->a));
				h.w = triWeights(*bt, bu, bv);
				return h;
			};
			// the nearest vertex round a point (its source, its weights): the anus' cleft - which surface a row lies on
			auto nearest = [&](const RE::NiPoint3& q, int& s, SlotWeights& w) {
				float best = 1e9f;
				const RTri* bt = nullptr;
				int bk = 0;
				for (const auto& T : rt) {
					const RE::NiPoint3* V3[3] = { &T.a, &T.b, &T.c };
					for (int k = 0; k < 3; ++k) {
						if (const float d = V3[k]->GetSquaredDistance(q); d < best) best = d, bt = &T, bk = k;
					}
				}
				if (!bt) return false;
				s = bt->s;
				w = triWeights(*bt, bk == 1 ? 1.0f : 0.0f, bk == 2 ? 1.0f : 0.0f);
				return true;
			};
			const float under = std::clamp(cfg.pdaSeamUnderDepth, 0.02f, 1.0f);
			int laid = 0, budget = kLineCols;
			std::string parts;
			// the seam laid on from ca to cb along a backbone; flat: in a cleft (the anus), the ribbon flat on its floor like the main one
			// and a row whose nearest surface is a genital shape goes under it; otherwise every row is cast onto the surface under it
			auto layUnder = [&](Col ca, Col cb, std::vector<RE::NiPoint3> BP, std::vector<RE::NiPoint3> BN, bool flat, const char* label) {
				std::vector<float> ba(BP.size(), 0.0f);
				for (std::size_t i = 1; i < BP.size(); ++i) ba[i] = ba[i - 1] + BP[i].GetDistance(BP[i - 1]);
				const float L = ba.back();
				if (L < 0.05f || BP.size() < 2) return;
				{
					std::vector<RE::NiPoint3> sm(BN.size());
					for (std::size_t i = 0; i < BN.size(); ++i) {
						RE::NiPoint3 m{};
						for (std::size_t j = 0; j < BN.size(); ++j) if (std::abs(ba[j] - ba[i]) < 0.75f) m += BN[j];
						sm[i] = m.Length() > 1e-4f ? Normalized(m) : BN[i];
					}
					BN = sm;
				}
				auto at = [&](float a, RE::NiPoint3& p, RE::NiPoint3& n) {
					a = std::clamp(a, 0.0f, L);
					std::size_t j = 0;
					while (j + 2 < ba.size() && ba[j + 1] < a) ++j;
					const float f = std::clamp((a - ba[j]) / std::max(1e-5f, ba[j + 1] - ba[j]), 0.0f, 1.0f);
					p = BP[j] + (BP[j + 1] - BP[j]) * f;
					n = Normalized(BN[j] * (1.0f - f) + BN[j + 1] * f);
				};
				const int nS = std::clamp(static_cast<int>(std::ceil(L / 0.1f)), 3, budget - 3);
				if (nS < 3) return;
				std::vector<Col> E;
				const auto caW = colWeights(ca);
				int onSkin = 0, covered = 0;
				for (int i = 1; i < nS; ++i) {
					const float a = L * static_cast<float>(i) / static_cast<float>(nS);
					RE::NiPoint3 p, n, p0, p1, nd;
					at(a, p, n);
					at(a - 0.05f, p0, nd);
					at(a + 0.05f, p1, nd);
					const RE::NiPoint3 t = Normalized(p1 - p0);
					const RE::NiPoint3 side = Normalized(n.Cross(t));
					Col e;
					e.p = p, e.n = n, e.t = t, e.arc = a, e.node = ca.node;
					e.draw = true, e.mid = true, e.rowsSet = true;
					bool all = true;
					for (std::uint32_t r = 0; r < kSeamRows; ++r) {
						const float ar = (static_cast<float>(r) / static_cast<float>(kSeamRows - 1)) * 2.0f - 1.0f;
						const float x = ar * half;
						e.ru[r] = static_cast<float>(r) / static_cast<float>(kSeamRows - 1);
						bool skin = false;
						if (flat) {
							const RE::NiPoint3 q = p + side * x + n * (lift * (1.0f + 0.6f * std::abs(ar)));
							int s = 0;
							SlotWeights w{};
							if (nearest(q, s, w) && src[s].genital == 0) {
								e.rp[r] = q, e.rn[r] = n, e.rw[r] = w, skin = true;
							} else {
								e.rp[r] = p + side * x - n * under, e.rn[r] = n, e.rw[r] = s >= 0 && w[0].first > 0.0f ? w : caW;
							}
						} else {
							const auto hh = cast(p + side * x + n * 2.5f, n * -1.0f);
							if (hh.ok && src[hh.s].genital == 0) {   // the skin: on it
								const RE::NiPoint3 hn = hh.n * n < 0.0f ? hh.n * -1.0f : hh.n;
								e.rp[r] = hh.p + hn * lift, e.rn[r] = hn, e.rw[r] = hh.w, skin = true;
							} else {   // a genital shape over it: under it, below the midline's own surface
								RE::NiPoint3 q = (hh.ok ? hh.p : p + side * x) - n * under;
								const float dep = (q - p) * n;
								if (dep > -0.1f) q = q - n * (dep + 0.1f);
								e.rp[r] = q, e.rn[r] = n, e.rw[r] = hh.ok ? hh.w : caW;
							}
						}
						e.skin[r] = skin;
						if (skin) ++onSkin;
						else ++covered, all = false;
					}
					e.stitch = all;
					E.push_back(e);
				}
				// the joins: the main ribbon's own end columns (same vertices: no seam); one that runs the other way is mirrored
				const RE::NiPoint3 tAB = Normalized(cb.p - ca.p);
				ca.stitch = cb.stitch = false;
				ca.draw = cb.draw = true;
				if (ca.t * tAB < 0.0f) ca.t = ca.t * -1.0f, ca.mir = true;
				if (cb.t * tAB < 0.0f) cb.t = cb.t * -1.0f, cb.mir = true;
				ca.arc = 0.0f, cb.arc = L;
				E.insert(E.begin(), ca);
				E.push_back(cb);
				budget -= static_cast<int>(E.size());
				++laid;
				parts += std::format("{}{} {:.1f} u ({}/{} rows covered)", parts.empty() ? "" : ", ", label, L, covered, onSkin + covered);
				cols.push_back(std::move(E));
			};
			// the vulva: from the pubis' ribbon end along the vulva's midline (front to back) to the perineum's ribbon start
			if (canalOk) {
				std::vector<std::pair<std::size_t, std::size_t>> V;
				float zLowV = 1e9f;
				for (std::size_t pi = 0; pi < cols.size(); ++pi) {
					for (std::size_t k = 0; k < cols[pi].size(); ++k) {
						const auto& c = cols[pi][k];
						if (src[nodes[c.node].src].genital == 1 && c.p.y > canalY) {
							V.push_back({ pi, k });
							zLowV = std::min(zLowV, c.p.z);
						}
					}
				}
				std::sort(V.begin(), V.end(), [&](const auto& a, const auto& b) { return cols[a.first][a.second].p.y > cols[b.first][b.second].p.y; });
				std::pair<std::size_t, std::size_t> A{ SIZE_MAX, 0 }, B{ SIZE_MAX, 0 };
				if (!V.empty()) {
					const RE::NiPoint3 pf = cols[V.front().first][V.front().second].p, pb = cols[V.back().first][V.back().second].p;
					float dA = 4.0f, dB = 4.0f;
					for (std::size_t pi = 0; pi < cols.size(); ++pi) {
						for (std::size_t k = 0; k < cols[pi].size(); ++k) {
							const auto& c = cols[pi][k];
							if (!c.draw || c.p.z > zLowV + 4.0f) continue;
							if (c.p.y > canalY) {
								if (const float d = c.p.GetDistance(pf); d < dA) dA = d, A = { pi, k };
							} else {
								if (const float d = c.p.GetDistance(pb); d < dB) dB = d, B = { pi, k };
							}
						}
					}
				}
				if (A.first != SIZE_MAX && B.first != SIZE_MAX) {
					const Col ca = cols[A.first][A.second], cb = cols[B.first][B.second];
					std::vector<RE::NiPoint3> BP{ ca.p }, BN{ ca.n };
					for (const auto& [pi, k] : V) BP.push_back(cols[pi][k].p), BN.push_back(cols[pi][k].n);
					BP.push_back(cb.p), BN.push_back(cb.n);
					layUnder(ca, cb, BP, BN, false, "vulva");
				} else if (!V.empty()) {
					parts += "vulva: no ribbon end beside it";
				}
			}
			// the anus: a run of undrawn columns (the body's hole there) beside the anus shape, between drawn ones (not the path's ends)
			std::vector<RE::NiPoint3> AV;
			for (const auto& SS : src) {
				if (SS.genital != 2) continue;
				for (const auto& v : SS.P) AV.push_back(SS.toRef * v);
			}
			// (the runs gathered first: laying them adds paths to cols)
			std::vector<std::tuple<std::size_t, std::size_t, std::size_t>> runs;
			const std::size_t nMain = cols.size() - static_cast<std::size_t>(laid);
			for (std::size_t pi = 0; !AV.empty() && pi < nMain; ++pi) {
				const auto& C = cols[pi];
				std::size_t k = 0;
				while (k < C.size()) {
					if (C[k].draw) {
						++k;
						continue;
					}
					const std::size_t k0 = k;
					while (k < C.size() && !C[k].draw) ++k;
					const std::size_t k1 = k - 1;
					if (k0 == 0 || k >= C.size() || C[k1].arc - C[k0].arc > 6.0f) continue;
					float dmin = 1e9f;
					for (std::size_t j = k0; j <= k1; ++j) {
						for (const auto& q : AV) dmin = std::min(dmin, q.GetSquaredDistance(C[j].p));
					}
					if (dmin <= 1.5f * 1.5f) runs.push_back({ pi, k0, k1 });
				}
			}
			for (const auto& [pi, k0, k1] : runs) {
				std::vector<RE::NiPoint3> BP, BN;
				for (std::size_t j = k0 - 1; j <= k1 + 1; ++j) BP.push_back(cols[pi][j].p), BN.push_back(cols[pi][j].n);
				const Col ca = cols[pi][k0 - 1], cb = cols[pi][k1 + 1];
				layUnder(ca, cb, BP, BN, true, "anus");
			}
			lineNote = laid ? std::format(", under the genitals: {} ({} triangles)", parts, rt.size())
			                : std::format(", under the genitals: nothing laid{}{}", parts.empty() ? "" : " - ", parts);
		}
		std::vector<std::array<std::uint32_t, 3>> wt;
		std::uint32_t g = 0;
		std::uint32_t drawnCols = 0;
		for (auto& C : cols) {
			for (std::size_t k = 0; k < C.size() && g + kSeamRows <= kSeamCols * kSeamRows; ++k) {
				const auto& c = C[k];
				const RE::NiPoint3 side = Normalized(c.n.Cross(c.t));
				const auto w = colWeights(c);
				for (std::uint32_t r = 0; r < kSeamRows; ++r) {
					if (c.rowsSet) {   // [v49h49d] a column under the genitals: its rows laid one by one (lift already in)
						W.w.Write(g + r, c.rp[r], c.rn[r], c.t, c.ru[r], c.arc / kTexLen, c.rw[r]);
						continue;
					}
					float a = (static_cast<float>(r) / static_cast<float>(kSeamRows - 1)) * 2.0f - 1.0f;
					float u = static_cast<float>(r) / static_cast<float>(kSeamRows - 1);
					if (c.mir) a = -a, u = 1.0f - u;   // [v49h49d] a join of a path running the other way: the same vertices as its own end
					const float l = lift * (1.0f + 0.6f * std::abs(a));   // the edges a little higher (the skin curves away under them)
					W.w.Write(g + r, c.p + side * (a * half) + c.n * l, c.n, c.t, u, c.arc / kTexLen, w);
				}
				if (k > 0 && c.draw && C[k - 1].draw) {
					for (std::uint32_t r = 0; r + 1 < kSeamRows; ++r) {
						if (r == 1 && !(c.mid && C[k - 1].mid)) continue;
						// [v49h49d] a band lying wholly under the genitals is left out (it would show through their openings)
						if (!(c.skin[r] || c.skin[r + 1] || C[k - 1].skin[r] || C[k - 1].skin[r + 1])) continue;
						const std::uint32_t a0 = g - kSeamRows + r, b0 = g - kSeamRows + r + 1, a1 = g + r, b1 = g + r + 1;
						// faces out of the skin (along the column normal)
						const RE::NiPoint3 e1 = C[k].p - C[k - 1].p;
						const RE::NiPoint3 e2 = Normalized(c.n.Cross(c.t));
						const bool flip = (e2.Cross(e1) * c.n) < 0.0f;
						if (!flip) {
							wt.push_back({ a0, b0, b1 });
							wt.push_back({ a0, b1, a1 });
						} else {
							wt.push_back({ a0, b1, b0 });
							wt.push_back({ a0, a1, b1 });
						}
					}
					++drawnCols;
				}
				g += kSeamRows;
			}
		}
		for (std::uint32_t r = g; r < W.part->vertexCount; ++r) {   // the rest collapse onto the first (no triangle uses them)
			std::memcpy(W.w.raw + static_cast<std::size_t>(r) * W.w.lay.size, W.w.raw, W.w.lay.size);
		}
		if (!FinishTemplate(W, rootNode, wt)) return "wound: " + W.why;
		// ---- the stitches: one every fStitchSpacing u on the drawn stretches (half a spacing in from each end of a stretch)
		std::uint32_t units = 0;
		if (stitches) {
			const float sp = std::clamp(cfg.pdaStitchSpacing, 0.6f, 20.0f);
			const float sc = std::clamp(cfg.pdaStitchScale, 0.2f, 4.0f);
			std::vector<std::array<std::uint32_t, 3>> st;
			// the template's own triangles of unit 0 (every unit has the same ones, offset by kStitchUnitVerts)
			std::vector<std::array<std::uint32_t, 3>> unitTris;
			{
				const auto& fp = S.part->partitions[0];
				for (std::uint32_t k = 0; k < fp.triangles; ++k) {
					const auto* t = fp.triList + k * 3;
					if (t[0] < kStitchUnitVerts && t[1] < kStitchUnitVerts && t[2] < kStitchUnitVerts) unitTris.push_back({ t[0], t[1], t[2] });
				}
			}
			const auto& fp = S.part->partitions[0];
			auto uvOf = [&](std::uint32_t a_i) {
				const auto* vb = S.w.raw + static_cast<std::size_t>(a_i) * S.w.lay.size + S.w.uvOff;
				std::uint16_t h[2];
				std::memcpy(h, vb, 4);
				return std::array<float, 2>{ HalfToFloat(h[0]), HalfToFloat(h[1]) };
			};
			std::vector<std::array<float, 2>> unitUV(kStitchUnitVerts);
			for (std::uint32_t i = 0; i < kStitchUnitVerts; ++i) unitUV[i] = uvOf(i);
			// [v49h49y 2] user 23:15 "실의 굵기도 좀더 굵게": the tube's radius x PDA.fStitchThickness about each of its 6 rings' centres
			// (make_unit.py: 6 rings x 9 sides) - its length across the seam and its arch stay
			const float thick = std::clamp(cfg.pdaStitchThickness, 0.3f, 4.0f);
			std::array<RE::NiPoint3, kStitchUnitVerts / 9> ringC{};
			for (std::uint32_t r = 0; r < kStitchUnitVerts / 9; ++r) {
				RE::NiPoint3 c{};
				for (std::uint32_t k2 = 0; k2 < 9; ++k2) c += S.tplPos[r * 9 + k2];
				ringC[r] = c / 9.0f;
			}
			auto putStitch = [&](const Col& c) {
				if (units >= kStitchUnits) return;
				const RE::NiPoint3 X = Normalized(c.n.Cross(c.t));   // (X, n, t) right-handed: X x n = t
				const RE::NiPoint3 Y = c.n, Z = c.t;
				const auto w = colWeights(c);
				const std::uint32_t base = units * kStitchUnitVerts;
				for (std::uint32_t i = 0; i < kStitchUnitVerts; ++i) {
					const auto& rc = ringC[std::min<std::uint32_t>(i / 9, kStitchUnitVerts / 9 - 1)];
					const RE::NiPoint3 u = rc + (S.tplPos[i] - rc) * thick;
					const auto& un = S.tplNrm[i];
					const RE::NiPoint3 p = c.p + X * (u.x * sc) + Y * (u.y * sc + lift) + Z * (u.z * sc);
					const RE::NiPoint3 nn = X * un.x + Y * un.y + Z * un.z;
					S.w.Write(base + i, p, nn, X, unitUV[i][0], unitUV[i][1], w);
				}
				for (const auto& t : unitTris) st.push_back({ base + t[0], base + t[1], base + t[2] });
				++units;
			};
			for (const auto& [pi, k] : lipStitch) putStitch(cols[pi][k]);   // [v49h49c] one on each lip
			for (auto& C : cols) {
				std::size_t k = 0;
				while (k < C.size() && units < kStitchUnits) {
					auto sew = [&](const Col& a_c) { return a_c.draw || (threadsOnPaint && a_c.ovl); };   // [v49h49y 2]
					if (!sew(C[k])) {
						++k;
						continue;
					}
					std::size_t e = k;
					while (e + 1 < C.size() && sew(C[e + 1])) ++e;
					const float a0 = C[k].arc, a1 = C[e].arc;
					const float len = a1 - a0;
					const int n = len > sp * 0.6f ? std::max(1, static_cast<int>(std::floor(len / sp))) : 0;
					const float step = n > 0 ? len / static_cast<float>(n) : 0.0f;
					for (int q = 0; q < n && units < kStitchUnits; ++q) {
						const float a = a0 + step * (static_cast<float>(q) + 0.5f);
						std::size_t j = k;
						while (j < e && C[j + 1].arc < a) ++j;
						if (!C[j].stitch) continue;   // the lips' line / the vulva
						putStitch(C[j]);
					}
					k = e + 1;
				}
			}
			for (std::uint32_t r = units * kStitchUnitVerts; r < S.part->vertexCount; ++r) {
				std::memcpy(S.w.raw + static_cast<std::size_t>(r) * S.w.lay.size, S.w.raw, S.w.lay.size);
			}
			(void)fp;
			if (!FinishTemplate(S, rootNode, st)) return "stitches: " + S.why;
		}
		std::string pieces;
		for (auto& p : paths) {
			int gaps = 0;
			for (auto gq : p.gapAfter) gaps += gq;
			pieces += std::format(" {:.0f} u ({} holes)", p.len, gaps);
		}
		return std::string(a_bodyByOverlay ? "[body: overlay texture] " : "") + (a_faceByOverlay ? "[face: overlay texture] " : "") + std::format("seam laid: body '{}' + {} + {} genital shape(s) (outside {} / canal {} points) | {} crossing points, {} piece(s):{} | ribbon {} columns "
						   "({:.2f} u apart, {} drawn), {} stitches ({} on the lips{}){}{}",
			a_headOnly ? "(none - head only)" : shapes.body->name.c_str(), faceNote, genitalSrc, genitalKept, genitalDropped, nodes.size(), paths.size(), pieces, g / kSeamRows, ds, drawnCols, units,
			lipStitch.size(), lipOk ? std::format(", lip line z {:.1f}", lipLine) : std::string(", no lip line"),
			mouthOk ? (mouthClear > 0.0f ? std::format(", {} columns left free round the mouth", mouthCut)
			                             : std::format(", over the mouth ({} columns on the lips' line without a thread)", mouthCut))
			        : std::string(", no mouth part found"),
			lineNote);
	}

	// [v49h49v] the painted body seam (BSF_SeamBody.dds) is drawn in the 3BA body's UV map (its midline is u = 0.5): a female 3BA body
	// (18436 vertices) takes it; any other body (a male body, another body mod) keeps the mesh seam
	bool SeamOverlayBody(RE::Actor* a_actor)
	{
		if (!a_actor || !Settings::Get().pdaSeamOverlay) return false;
		auto* base = a_actor->GetActorBase();
		if (!base || base->GetSex() != RE::SEX::kFemale) return false;
		auto* root = SceneUtil::Body3D(a_actor);
		if (!root) return false;
		const auto shapes = FindSeamShapes(root);
		auto* sk = shapes.body ? Skin(shapes.body) : nullptr;
		return sk && sk->skinPartition && VertCount(shapes.body, sk->skinPartition.get()) == 18436;
	}

	// [v49h49y] user 22:36 "머리 부분도 몸통에 적용한것과 동일하게": the head's seam painted too - BSF_SeamHead.dds is drawn in the High Poly
	// Head UV map (femalehead.nif, 3832 vertices; the face's midline is u 0.484, the back of the head lies on the u = 0 / 1 border). A face
	// built on it is told by its vertex count AND the UVs of 7 of its vertices (the reference nif's own); any other head keeps the mesh seam
	bool FaceIsHph(RE::BSGeometry* a_face, std::string* a_why)
	{
		using V = RE::BSGraphics::Vertex;
		auto* sk = a_face ? Skin(a_face) : nullptr;
		auto* part = sk ? sk->skinPartition.get() : nullptr;
		if (!part || part->numPartitions == 0) {
			if (a_why) *a_why = "no face skin";
			return false;
		}
		const auto nv = VertCount(a_face, part);
		if (nv != 3832) {
			if (a_why) *a_why = std::format("face has {} vertices (High Poly Head: 3832)", nv);
			return false;
		}
		const auto& desc = part->partitions[0].vertexDesc;
		const auto* raw = RawVerts(part);
		if (!raw || !desc.HasFlag(V::VF_UV) || part->vertexCount < 3832) {
			if (a_why) *a_why = "face UVs not readable";
			return false;
		}
		const auto lay = Layout(desc);
		const auto uvOff = desc.GetAttributeOffset(V::VA_TEXCOORD0);
		static constexpr struct { std::uint32_t i; float u, v; } kRef[] = {
			{ 0, 0.114990f, 0.989746f }, { 500, 0.337158f, 0.652832f }, { 1000, 0.172974f, 0.113953f }, { 1777, 0.895508f, 0.883301f },
			{ 2500, 0.971191f, 0.389160f }, { 3300, 0.691406f, 0.685059f }, { 3831, 0.412354f, 0.597656f }
		};
		for (const auto& r : kRef) {
			std::uint16_t h[2];
			std::memcpy(h, raw + static_cast<std::size_t>(r.i) * lay.size + uvOff, 4);
			const float u = HalfToFloat(h[0]), v = HalfToFloat(h[1]);
			if (std::abs(u - r.u) > 0.003f || std::abs(v - r.v) > 0.003f) {
				if (a_why) *a_why = std::format("3832 vertices but not the High Poly Head UV map (vertex {}: {:.3f} {:.3f}, HPH {:.3f} {:.3f})", r.i, u, v, r.u, r.v);
				return false;
			}
		}
		return true;
	}

	// [v49h49z] RaceMenu's overlay copies carrying our painted seam (Body / Face [Ovl#] with BSF_Seam*.dds): out of Community Shaders'
	// Extended Translucency too (NoCsTranslucency) - skee makes them anew on every 3D rebuild, so this runs with the seam's tick
	int TagSeamOverlays(RE::Actor* a_actor)
	{
		auto* root = a_actor ? SceneUtil::Body3D(a_actor) : nullptr;
		if (!root || !Settings::Get().noCsTranslucency) return 0;
		static const RE::BSFixedString kKey("AnisotropicAlphaMaterial");
		int n = 0;
		RE::BSVisit::TraverseScenegraphGeometries(root, [&](RE::BSGeometry* g) {
			const std::string_view nm = g ? g->name.c_str() : "";
			if (nm.find("[Ovl") == std::string_view::npos || g->GetExtraData(kKey)) return RE::BSVisit::BSVisitControl::kContinue;
			auto* lsp = netimmerse_cast<RE::BSLightingShaderProperty*>(g->GetGeometryRuntimeData().properties[RE::BSGeometry::States::kEffect].get());
			auto* mat = lsp ? static_cast<RE::BSLightingShaderMaterialBase*>(lsp->material) : nullptr;
			const char* d = mat && mat->textureSet ? mat->textureSet->GetTexturePath(RE::BSTextureSet::Texture::kDiffuse) : nullptr;
			if (d && ToLower(d).find("bsf_seam") != std::string::npos) {
				NoCsTranslucency(g);
				++n;
			}
			return RE::BSVisit::BSVisitControl::kContinue;
		});
		return n;
	}

	bool SeamOverlayFace(RE::Actor* a_actor, std::string* a_why)
	{
		if (!a_actor || !Settings::Get().pdaSeamOverlay || !Settings::Get().pdaSeamOverlayFace) {
			if (a_why) *a_why = "PDA.bSeamOverlayFace off";
			return false;
		}
		auto* root = SceneUtil::Body3D(a_actor);
		if (!root) {
			if (a_why) *a_why = "no 3D";
			return false;
		}
		const auto shapes = FindSeamShapes(root);
		if (!shapes.face) {
			if (a_why) *a_why = "no face shape";
			return false;
		}
		return FaceIsHph(shapes.face, a_why);
	}

	// [v49h49u] user 18:50 (photo: the stake ending of a joined body - the head on PDA's stake AND still on the sewn body): PDA's ending
	// beheads the body by a copy of the actor (pdaUtilityScript.CreateSeveredHead: the copy wears Guro Head Alt, the body Guro Neck Alt)
	// and the joined body kept drawing its own head. Its FaceGen head parts and the hair on the head are hidden (the horizontal upper
	// half's rule, v49h48r); the neck stump stays.
	int HideBeheadedHead(RE::Actor* a_actor)
	{
		auto* root = a_actor ? SceneUtil::Body3D(a_actor) : nullptr;
		if (!root) return 0;
		auto* faceNode = a_actor->GetFaceNodeSkinned();
		int n = 0;
		RE::BSVisit::TraverseScenegraphGeometries(root, [&](RE::BSGeometry* g) {
			if (!g || IsOurs(g) || g->GetAppCulled()) return RE::BSVisit::BSVisitControl::kContinue;
			if ((faceNode && IsUnderNode(g, faceNode)) || IsHairOnHead(g, Skin(g))) {
				g->SetAppCulled(true);
				++n;
			}
			return RE::BSVisit::BSVisitControl::kContinue;
		});
		return n;
	}

	// [v49h49u] PDA's severed head of this actor: a copy of it (same base) wearing Guro Head Alt (ToastGuroOutfits / GuroOutfits 0x0FDA69)
	RE::Actor* FindSeveredHead(RE::Actor* a_victim)
	{
		auto* dh = RE::TESDataHandler::GetSingleton();
		auto* tes = RE::TES::GetSingleton();
		if (!a_victim || !dh || !tes) return nullptr;
		std::vector<RE::TESObjectARMO*> heads;
		for (const char* plugin : { "ToastGuroOutfits.esp", "GuroOutfits.esp" }) {
			if (auto* arm = dh->LookupForm<RE::TESObjectARMO>(0x0FDA69, plugin)) heads.push_back(arm);
		}
		if (heads.empty()) return nullptr;
		auto* base = a_victim->GetActorBase();
		RE::Actor* found = nullptr;
		tes->ForEachReferenceInRange(a_victim, 6000.0f, [&](RE::TESObjectREFR* a_ref) {
			auto* a = a_ref ? a_ref->As<RE::Actor>() : nullptr;
			if (!a || a == a_victim || a->IsDisabled() || a->GetActorBase() != base) return RE::BSContainer::ForEachResult::kContinue;
			for (auto* h : heads) {
				if (a->GetWornArmor(h->GetFormID())) {
					found = a;
					return RE::BSContainer::ForEachResult::kStop;
				}
			}
			return RE::BSContainer::ForEachResult::kContinue;
		});
		return found;
	}

	// the sagittal halves' organs with physics before the halves are joined: the half-brains are torn loose (they fall onto their flat
	// cut face on the floor - BrainFallStep - and their mesh leaves the actor's 3D so the join's restore does not take it)
	std::string ReleaseSagForRejoin(RE::Actor* a_actor)
	{
		if (!a_actor) return "no actor";
		auto* cellRoot = CellRoot(a_actor);
		int torn = 0, moved = 0, keptOnHead = 0, frozen = 0;
		std::lock_guard lk(g_sagSagLock);
		for (auto& s : g_sagSag) {
			auto a = s.actor.get();
			if (!a || a.get() != a_actor || s.what != "brain") continue;
			if (s.drop == 0) {
				s.canDrop = true;
				if (BrainTearLoose(s, a_actor, RE::NiPoint3{})) {
					s.dropWhy = "PDA: the halves are joined";
					++torn;
				}
			}
			auto* bone = s.nodes.empty() ? nullptr : s.nodes.front().first.get();
			if (!bone || !cellRoot) continue;
			// every geometry skinned to the brain bone leaves the actor for the cell root (world kept)
			std::vector<RE::BSGeometry*> geos;
			if (auto* root = SceneUtil::Body3D(a_actor)) {
				RE::BSVisit::TraverseScenegraphGeometries(root, [&](RE::BSGeometry* g) {
					if (auto* sk = Skin(g); sk && sk->skinData && sk->bones) {
						for (std::uint32_t i = 0; i < sk->skinData->bones; ++i) {
							if (sk->bones[i] == bone) {
								geos.push_back(g);
								break;
							}
						}
					}
					return RE::BSVisit::BSVisitControl::kContinue;
				});
			}
			for (auto* g : geos) {
				// [v49h49z] user 23:59 (photo: the brain on the ground pulled into a long red spike): the head NIF's other two shapes - the
				// head section relief 'BSF_SagHead' and the brain's socket 'BSF_SagBrainSocket' - carry the brain bone in their bone list too
				// (the socket slides with it), so they were moved to the cell as well: half their vertices on the brain lying on the floor,
				// the rest on the head bone of the body PDA moves / of the copy that is deleted - stretched across. Only the half-brain
				// itself leaves the actor; the relief and the socket stay with the head (the join's restore takes them off)
				const std::string_view gn = g->name.c_str();
				if (gn == "BSF_SagHead" || gn == "BSF_SagBrainSocket") {
					++keptOnHead;
					continue;
				}
				RE::NiPointer<RE::NiAVObject> keep(g);
				const RE::NiTransform w = g->world;
				if (g->parent) g->parent->DetachChild(g);
				g->local = Inverse(cellRoot->world) * w;
				g->world = w;
				cellRoot->AttachChild(g, true);
				if (auto* sk = Skin(g)) {
					sk->rootParent = cellRoot;
					// [v49h49z] every other bone the half-brain names (the head's, the copy's) is frozen where it is now: a node of our own in
					// the cell - nothing of the actor / the copy (deleted after the join) moves or frees under it any more
					for (std::uint32_t i = 0; sk->skinData && sk->bones && i < sk->skinData->bones; ++i) {
						auto* b = sk->bones[i];
						if (!b || b == bone) continue;
						auto* snap = RE::NiNode::Create(0);
						if (!snap) continue;
						snap->name = "BSF_FrozenBone";
						snap->local = Inverse(cellRoot->world) * b->world;
						cellRoot->AttachChild(snap, true);
						snap->world = b->world;
						sk->bones[i] = snap;
						if (sk->boneWorldTransforms) sk->boneWorldTransforms[i] = &snap->world;
						++frozen;
					}
				}
				s.geo = keep;
				// [v49h61] user 17:45 "한쪽 뇌만 드랍이 되고 나머지는 드롭이 안되는데": log 17:40:41 - both half-brains were moved to the cell,
				// then the join's restore took the player's own cut additions off (DetachAdded) - the half-brain among them, from wherever
				// it hung (the cell) - and only the copy's half-brain stayed on the floor. A moved half-brain is a dropped object now
				// (g_dropObjs: DetachAdded leaves those where they are, as the dropped organs)
				g_dropObjs.insert(g);
				++moved;
			}
		}
		return std::format("{} half-brain(s) torn loose, {} mesh(es) moved to the cell ({} other bone(s) frozen there), {} head mesh(es) left on the head", torn, moved, frozen, keptOnHead);
	}
}
