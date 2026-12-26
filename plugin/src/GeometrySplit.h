#pragma once

// Realtime split of an actor's OWN rendered meshes (body, armor, clothes) along a bone-anchored plane.
//
// How it works (per skinned shape of ONE actor):
//   1. the shape's NiSkinPartition (shared by every actor using the same mesh) is deep-copied,
//   2. triangles whose centre lies on the removed side of the plane become degenerate in the COPY,
//   3. the copy gets its own GPU index buffer and is assigned to this actor's skin instance only.
// Vertices, bones and weights are untouched, so BodySlide shape, OBody/RaceMenu morphs, zap settings
// and CBPC/SMP bone physics all stay exactly as they were. Other actors keep the shared original.

namespace BSF::Geo
{
	enum class Keep
	{
		kUpper,
		kLower
	};

	struct PlaneParams
	{
		float fraction{ 0.6f };
		float tiltDeg{ 12.4f };
		float rollDeg{ 0.0f };
		float offset{ 0.0f };
		bool sagittal{ false };   // [12/05 v35a] the midline (left / right) split: roll 90, tilt 0 - see Splitter::Request
	};

	// "name#vertexCount" -> the victim's skin partition captured before cutting (used for the lower-half copy,
	// so it shows the victim's exact morphed shapes even when its own body preset differs)
	using SourceMap = std::unordered_map<std::string, RE::NiPointer<RE::NiSkinPartition>>;

	struct ShapeRecord
	{
		RE::NiPointer<RE::BSGeometry> geo;
		RE::NiPointer<RE::NiSkinPartition> original;  // what the shape had before (restore)
		RE::NiSkinPartition* applied{ nullptr };      // our partition (watchdog compares against it)
		RE::NiPointer<RE::NiSkinPartition> appliedRef;  // [12/03 v33n] ...kept alive: put back on the shape while a rebuilt one waits
		RE::NiPointer<RE::NiSkinPartition> pending;     // [12/03 v33n] the partition another mod put on the shape meanwhile (see Watch)
		bool wholeCulled{ false };
		std::uint32_t keptTris{ 0 };
		std::uint32_t totalTris{ 0 };
		std::string limbInfo;
		std::vector<std::uint8_t> cutLine;   // [v49h9] the applied partition's vertices on the cut line before the armour tuck moved them (gap fill)
	};

	struct ActorCut
	{
		RE::ActorHandle actor;
		RE::NiAVObject* root{ nullptr };  // 3D root the cut was applied to (pointer compare only)
		Keep keep{ Keep::kUpper };
		PlaneParams plane;
		std::shared_ptr<SourceMap> sources;
		// [v49h63] a midline split: the body outline at the cut plane measured on the copy's half (cut first, from the victim's clean
		// shapes) - the same curve for both halves; the victim's half takes it when its own cut shapes give too few rows (FitSagittalTorso)
		std::shared_ptr<std::vector<RE::NiPoint3>> sagOutline;
		std::vector<ShapeRecord> shapes;
		std::vector<RE::NiPointer<RE::NiAVObject>> added;  // caps + blood overlays attached by us
		Clock::time_point nextCheck;
		int reapplied{ 0 };
		int heldSwaps{ 0 };   // [12/03 v33n] rebuilt partitions kept off the screen until the re-cut
		// [12/02 07:55] user 07:49 photo: a lone hair mesh lying beside the lower half after a while. Log 07:45:06: the lower half's
		// hair ('_BDO__PHW69_Fc_inv', hidden whole on that half) was shown again by the game's biped update on every FILL HER UP leak
		// item equip / unequip, and the loop guard (12 re-applies per LIFETIME - the belly follow alone had used 6) had given up for
		// good -> the hair stayed. Now: a whole-hidden shape shown again is simply hidden again (no re-cut), and the guard counts
		// re-applies in a sliding window (a real loop), not over the corpse's whole life.
		std::vector<Clock::time_point> reapplyTimes;
		// [12/04 v34i perf] shapes that appeared after the cut (the copy's armour put on again piece by piece) are held hidden for a moment
		// so the pieces that follow join ONE re-cut instead of one re-cut each (10-fighter battle: 19 re-cuts of 15-25 ms for 9 splits)
		std::vector<RE::NiPointer<RE::BSGeometry>> heldNew;
		Clock::time_point heldSince{}, heldUntil{};
		Clock::time_point heavyWaitFrom{};   // [v49h69] this cut's regular check waits for a frame without another whole-half cut (since)
		bool transSecOn{ false };      // [v49c] this half shows the organ section (AttachTransSection): AttachOrgans leaves out the organs it holds
		bool liverPeekSet{ false };    // [v34p] the liver's outward shift at the upper cut - the gallbladder takes the same one
		float liverPeekShift{ 0.0f };
		bool reapplyPaused{ false };
		int recullLogs{ 0 };
		// [v49h66] user 12/22 22:25 (heavy frame drops in the field). Log 22:16-22:23: 'BDOR Kerketon' halves (FE328804 / FF0027E8)
		// had '00BDORKerketonArmorUB_1' / '..CloakDecB001' / 'VirtualBody' swapped for a fresh partition ~0.3 s after EVERY re-cut -
		// 145 full re-cuts of ~80 ms in 2 min (the loop guard let 16 through every 20 s: 5-6 s bursts at 23-35 fps, BSF 80 ms frames,
		// [Perf] 'cut watch' 18-20 ms a tick). A shape rebuilt again right after each of our re-cuts (iStickyRebuiltStreak times in a
		// row, each within fStickyRebuiltWindow s) keeps our cut: the rebuilt partition is dropped each time, the half is not re-cut
		std::string lastRebuiltName;
		Clock::time_point lastRebuiltAt{};
		int rebuiltStreak{ 0 };
		// [v49h68] user 12/23 07:32: one streak per shape name (rebuilt-at, count). The single streak above followed only the FIRST
		// rebuilt shape, so 9 armour pieces rebuilt together (log 07:11:32, 블러드아이 알버트, Kerketon) went sticky one after another:
		// 33 whole-half re-cuts in 8 s (17-20 fps). Same rule per shape (5 in a row, each within 0.75 s), counted side by side.
		std::unordered_map<std::string, std::pair<Clock::time_point, int>> rebuiltStreaks;
		std::unordered_set<std::string> stickyNames;
		int stickyHolds{ 0 };
		// [v49h66b] user 12/22 22:32 (nothing may be broken by this): the halves of a split player / follower (PDA strips, dresses and
		// animates them) are held back only by a rebuild that brings nothing new - the same triangles and vertex bytes as the
		// original or our cut; any other rebuild is cut again as before. Set every tick by the Splitter
		bool strictRebuilds{ false };
		int stickyRefusedLogs{ 0 };
		// [12/05 v43d] user 19:08 (photos 1/2: a sagittal half whose head shows the section on BOTH sides): [HeadCheck] lines at
		// +0.5 / 3 / 10 / 30 s after a sagittal cut - what of the face / hair is drawn, where, and the neck's stretch
		Clock::time_point headCheckT0{};
		int headChecks{ 0 };
		// [12/06 v45a] deep stab (Settings [Stab]): no plane - a lens-shaped slit down the belly's middle, its pocket and the gut loops
		// that come out of it (Apply branches to the stab path; Watch / Restore / RestoreForLoad treat it as any other cut)
		bool stab{ false };
		bool stabHoriz{ false };      // [v45b] user 19:03: the slit runs across the belly (else down it) - chosen when the stab is queued
		bool stabJetsDone{ false };   // the openings' CumFX gush once per stab (a re-apply does not start it again)
		struct StabSlit
		{
			bool ok{ false };
			bool horiz{ false };
			// reference skin space, on the frontal (x, z) plane: centre, half length along the slit, half width across it, lens exponent
			float cx{ 0.0f }, cz{ 0.0f }, L{ 0.0f }, hw{ 0.0f }, full{ 2.5f }, tip{ 1.8f }, yFront{ 0.0f };
			std::string bone;                          // trunk bone the slit is carried by (world placement)
			RE::NiTransform refToBone;                 // reference skin -> that bone
			RE::NiPoint3 mouth{}, out{ 0.0f, 1.0f, 0.0f };   // the slit's middle on the outermost surface, outward (reference skin)
			float cavityDepth{ 0.0f };                 // [v47a] the cavity's back wall under the mouth (u); 0 = no cavity (Stab.fPocketDepth)
		} stabSlit;
		std::string summary;
		std::string goreSig;  // [v0.8] limb bones a gore mod had collapsed when this cut was made
		// [12/01 23:20] the grown + pressed uterine body of this half's first cut (ref space, every vertex). The belly follows the
		// uterus' contraction (Inflation.fBellyFollowUterus) -> the copy's body is rebuilt and re-cut; re-pressing the uterus into the
		// smaller belly every time would shrink it on top of its own contraction (gap (1 - s) x wall radius however far the belly
		// falls) - the re-cut takes these positions instead.
		std::shared_ptr<std::vector<RE::NiPoint3>> uterusFrozenQ;
		// [11/29 10:40] clothes/armour without a body mesh inside (vanilla robes): the actor's own naked body model (its skin's
		// body nif, _0 / _1 by weight) is read for MEASURING the cut only - never drawn, never changed
		bool refBodyOn{ false };
		RE::NiPointer<RE::BSGeometry> refBody[2];
		float refBodyMix{ 0.0f };
		std::string refBodyInfo;
		// [v49h50] no body mesh worn at the cut (the own body model measured the hollow) -> the under-skin band; the extra skin shapes
		// of this half the horizontal blood paint covers besides the worn ones (the band)
		bool noBodyMesh{ false };
		std::vector<RE::NiPointer<RE::BSGeometry>> paintExtra;
		// [v5 11/29 20:20] organ scenario of this split (Splitter picks it once for both halves): 1 bowel upper, 2 bowel lower +
		// organ lumps, 3 small upper / large lower, 4 large upper / small lower; 0 = not set (= 1)
		int organScenario{ 0 };
		// [12/02 v32e] share of the belly the lower half still keeps (Splitter's belly follow, 1 = full): in the follow-wall mode the
		// uterus' grow target shrinks with it, so the emptied uterus is not pressed flat onto the deflated skin (game 09:30: x6.00,
		// 1189 of 1553 verts on the skin, the loops still inside squeezed through the flank)
		float uterusKeep{ 1.0f };
		// [v11 11/30] the hollow cut's measured wall in the reference skin space (AttachHollowDF) for the organ ropes: ring k at
		// c0 - out * depth * q[k], centre cen[k], inner wall in[k] / skin skin[k] per 48 bins from u toward w; bones = trunk bones'
		// skin-to-bone in that skin (the bridge into the rope's body space)
		struct HollowRings
		{
			bool ok{ false };
			RE::NiPoint3 c0, out, u, w;
			float depth{ 0.0f };
			std::vector<float> q;
			std::vector<RE::NiPoint3> cen;
			std::vector<std::array<float, 48>> in, skin;
			std::vector<std::array<float, 48>> shell;   // [11/30 16:10] outermost worn layer near the skin (armour) per ring
			std::vector<std::array<float, 48>> inGut;   // [v43q] sagittal: the inner wall before the grown organs' bins (the gut's wall; empty = in)
			std::vector<std::pair<std::string, RE::NiTransform>> bones;
		} hollow;
	};

	std::shared_ptr<SourceMap> CaptureSources(RE::NiAVObject* a_root);

	// [12/01 09:50] in-session reload drew only the kept half of the player's body: another mod (RaceMenu body morphs) builds
	// the body's next skin partition from a copy it made of OUR cut partition while the split was live, so the cut triangles
	// (degenerated) came back after the load in a brand-new partition (log 09:34: 3BA 'degenerate 13048' fresh, pre-load and
	// after the load). The victim's clean triangle lists are kept per actor / shape before the first cut, and partitions that
	// carry more degenerate triangles than that are given the clean triangles back (pre-load restore + after the load).
	// [v49h39] a_keepVerts: the clean vertex data too (weights / palettes / positions) - the player always, split / stabbed NPCs since v49h39
	void SnapshotClean(RE::Actor* a_actor, RE::NiAVObject* a_root, bool a_keepVerts = false);
	// [v49h39] a_keyActor: whose snapshot to use (a lower-half copy is healed from its victim's clean data: same meshes)
	std::string HealActor(RE::Actor* a_actor, RE::NiAVObject* a_root, RE::Actor* a_keyActor = nullptr);
	// [v49h75] the clean triangles / vertex data of each shape this actor's cut ever took, kept per shape OBJECT (not per mesh layout like
	// SnapshotClean) from the first cut until the halves are joined - see LineageTake in GeometrySplit.cpp. a_id 0 = every actor (save load)
	void ForgetLineage(RE::FormID a_id);

	// [12/06 v45a] deep stab: the slit's middle and its outward direction in the world now (false = no stab / the 3D is gone)
	bool StabMouthWorld(const ActorCut& a_cut, RE::NiPoint3& a_at, RE::NiPoint3& a_out);

	// Cut every shape of the actor, attach the cap and the blood overlay. Returns false when nothing could be cut.
	bool Apply(ActorCut& a_cut);

	// Put the original partitions back and remove what we attached (tester preview / cleanup).
	void Restore(ActorCut& a_cut);
	std::string PurgeStale(RE::Actor* a_actor, RE::NiAVObject* a_root);   // [v49h41] orphaned BSF_* nodes out of a 3D (before a cut)
	std::string RestoreForLoad(ActorCut& a_cut);  // [12/01] pre-load: originals back even over another mod's later swap, reported
	std::string RestoreForJoin(ActorCut& a_cut);  // [v49h64b] PDA join: the face like a load, the body as Restore

	// [v49h69] user 12/24 18:23 (A): one whole-half cut a frame. Log 12/24 17:46-18:09: the 5 worst frames (470-586 ms) were a load's
	// restore cuts and Dismembering Framework's limb collapses right after them (a second whole-half re-cut of the same corpses), all
	// in one tick. Apply() marks the tick; the regular Watch check of another cut and a restore cut wait for a later tick (our cut stays
	// on screen meanwhile, HoldSwaps), at most Cut.fOneCutMaxWait. Nothing is skipped: the same cuts run, spread over frames.
	void BeginHeavyTick();                  // start of Splitter::Tick (also writes the [OneCut] summary every 30 s)
	bool HeavyBusy();                       // a whole-half cut (or a heavy split-job step) ran in this tick
	void MarkHeavy();
	bool HeavyDefer(Clock::time_point& a_since, Clock::time_point a_now);   // true = wait for a later tick (counts it); resets a_since when it goes ahead

	// Re-apply when another mod rebuilt the meshes (RaceMenu morph update, 3D reload). Cheap when nothing changed.
	void Watch(ActorCut& a_cut);
	int  HoldSwaps(ActorCut& a_cut);   // [12/03 v33n] a partition another mod just put on a cut shape is kept off the screen (see Watch)
	void TickUterusFluid(float a_dt);   // [12/01 stage 2] gravity-level contents surface + spill of opened uteri
	void DumpRaceMeshes();   // [12/05 v43d] user 19:37: Khajiit / Argonian / Erin head + tail meshes as the game loads them -> SKSE\BSF_RaceDump
	void TickSkinFollow(float a_dt);    // [v43n] organs that move with the skin over them (horizontal and sagittal)
	void PreloadModels();   // [v49h4] the NIFs earlier cuts read, read in at the main menu (Debug.bPreloadModels)
	void TickSagittalSag(float a_dt);   // [12/05 v43] stomach / brain halves of a midsagittal split sag with gravity (kinematic)
	// [v46b] before a save is loaded: drop every reference this module holds on actors' 3D (skin-follow slots, sagging halves,
	// uterus contents) - see Splitter::OnPreLoadGame
	std::string ReleaseForLoad();
	std::size_t HoldCount();   // [v49h44] skin-follow + sagging halves + uterus contents still holding an actor's 3D (keeps the tick running)

	// [v0.9] does the actor show a torso at all? (a visible skinned shape bound to both cut anchor bones). Gore mods spawn
	// limb-only copies of a dead NPC (DF: same name + space, nothing worn) - those are never split.
	bool HasTorsoMesh(RE::NiAVObject* a_root, std::string& a_why);

	// [+ v0.9] measurement: CPU-skinned check of every visible shape - stretched / collapsed triangles and the bones behind them
	std::vector<std::string> StretchReport(RE::NiAVObject* a_root);

	// [20:10] cervical vertebra section on a decapitation neck stump (neck gore shape) of this 3D. a_present = already there.
	bool AttachNeckBone(RE::NiAVObject* a_root, bool& a_present, std::string& a_info);
	// [11/30 21:05] skin blood band around Dismembering Framework limb stumps (AA:<limb>:Gore) and the neck stump (NeckGore):
	// makes the missing ones (once per stump name in a_skip) and keeps every band culled with its stump. Returns bands made.
	int SyncStumpBlood(RE::NiAVObject* a_root, std::set<std::string>& a_skip, std::vector<std::string>& a_log);

	// [22:34] clone the victim's hip sheaths (WeaponSword / Dagger / Axe / Mace pieces) onto the copy (lower half)
	int MoveHipSheaths(RE::NiAVObject* a_victim3D, RE::NiAVObject* a_copy3D, std::string& a_info);

	// [22:34] the cut plane in the world (normal pointing into the upper half)
	bool WorldCut(RE::NiAVObject* a_root, const PlaneParams& a_p, RE::NiPoint3& a_o, RE::NiPoint3& a_n);

	// [EXTRA] tester diagnostics: one line per skinned shape (vertices, partitions, raw data present, bones found)
	std::vector<std::string> Inspect(RE::Actor* a_actor);
	float InflatedCutRaise(RE::Actor* a_actor, const PlaneParams& a_p, std::string& a_info);

	// [v49h62] user 18:08 "장비 벗기기 전에도 v 자로 접혔었는데 한쪽 반신만": the drawn body skin of a midline half ('3BA'), measured,
	// never changed - the vertices on the cut edge (front and back), one per height band from the pelvis to the neck, skinned on the CPU
	// with the bones the renderer uses. The bend of each edge (degrees between segments) now and at the bind: a fold of the skin itself
	// (weights / bones) shows here while the skeleton chain (SceneUtil::SpineBendReport) stays straight, and the other way round.
	struct SkinBendProbe
	{
		bool tried{ false };
		bool ok{ false };
		std::string why;
		// identity only - nothing is held (no reference kept: a shape's / partition's life is never changed by the probe); the shape is
		// found again in the half's 3D at every call and read only when it is still this one with this partition
		const void* geo{ nullptr };
		const void* part{ nullptr };
		std::vector<std::int32_t> edge[2];     // vertex per band, -1 = none (0 = +y edge, 1 = -y edge)
		std::vector<std::int16_t> vpart[2];    // its partition
		std::vector<float> bindDeg[2];         // bend at the interior points at the bind
		std::vector<float> bandZ;
		bool local{ true };
		float xCut{ 0.0f };
		int rim{ 0 };
		int repicks{ 0 };
		std::string geoName;
	};
	// a_maxDeg: the largest change of an edge's bend against the bind (deg), a_maxZ: the skin height (bind z) where
	std::string SkinBendReport(RE::NiAVObject* a_root, bool a_rightHalf, SkinBendProbe& a_p, float& a_maxDeg, float& a_maxZ);

	// [12/01 23:20] user 23:07 (fill the gap round the contracted uterus): the opened uterus of an actor's half, as it is now.
	// Template space of its contents surface: M -> world; outer surface radius per direction round cen at full size (rad), the
	// current linear size sz round cT. PushOut moves a world point out of the current outer surface (+ margin), at most maxStep.
	struct UterusShape
	{
		static constexpr int kAz = 32, kEl = 16;
		bool ok{ false };
		RE::NiTransform M, Minv;
		RE::NiPoint3 cT, cen, cutP, outN, axU, axW;
		std::array<float, kAz * kEl> rad{};
		float sz{ 1.0f }, sMinSeen{ 1.0f };
		float fillFrac{ 1.0f };   // contents left / first contents
		RE::NiPoint3 centreW;   // world: the outer surface's centre at the current size
		float boundW{ 0.0f };   // world: a radius round centreW that holds the whole outer surface
		bool PushOut(RE::NiPoint3& a_x, float a_margin, float a_maxStep) const;
	};
	bool GetUterusShape(RE::FormID a_actor, UterusShape& a_out);
	float UterusContraction(RE::FormID a_actor);
	bool UterusFill(RE::FormID a_actor, double& a_fillMl, double& a_fill0Ml);   // [12/01 23:50] contents now / at first (mL)   // smallest size the opened uterus has reached (carried over a re-cut), -1 = none  // [12/01 13:30] belly swelling at the cut -> plane up (u)
	int ApplyFringeLook(RE::NiAVObject* a_root, int a_mode, bool a_hidden);   // [v49 test build] bug 3: tester band look on bands already made
	// [v49h30] PDA: the halves' bowel ropes + stomach / liver / gallbladder handed to the world and dropped to the ground (see the end of
	// GeometrySplit.cpp); re-cuts of those actors leave them out
	std::string DropOrgans(RE::Actor* a_actor, bool a_sagittal = false);
	// [v49h49] PDA + midsagittal split: the halves joined back, a sewn seam on the actor's own midline (Seam.inl)
	std::string AttachSeam(RE::Actor* a_actor, RE::BSGeometry** a_builtOn = nullptr, bool a_headOnly = false, bool a_bodyByOverlay = false, bool a_faceByOverlay = false);   // [v49h49u] head only: PDA's severed head
	const char* BeheadedBy(RE::Actor* a_actor);          // [v49h48r] the neck-stump item PDA reads as "beheaded", else nullptr
	int HideBeheadedHead(RE::Actor* a_actor);            // [v49h49u] FaceGen head parts + hair on the head hidden (shapes hidden now)
	RE::Actor* FindSeveredHead(RE::Actor* a_victim);     // [v49h49u] PDA's severed-head copy of this actor (wears Guro Head Alt)
	int RemoveSeam(RE::NiAVObject* a_root);
	bool HasSeam(RE::NiAVObject* a_root, RE::BSGeometry** a_builtOn = nullptr);
	std::string ReleaseSagForRejoin(RE::Actor* a_actor);
	bool OrgansDropped(RE::FormID a_actor);
	void LinkDroppedOrgans(RE::FormID a_from, RE::FormID a_to);   // [v49h49v] a joined copy's drops belong to its victim
	std::vector<RE::FormID> DroppedOrganActors();                  // [v49h49v] actors whose dropped bowel still lies on the ground
	int RemoveDroppedBowel(RE::FormID a_actor);                    // [v49h49v] that bowel taken away (number of meshes)
	bool SeamOverlayBody(RE::Actor* a_actor);
	bool SeamOverlayFace(RE::Actor* a_actor, std::string* a_why = nullptr);
	int TagSeamOverlays(RE::Actor* a_actor);   // [v49h49z] our seam's RaceMenu overlays out of CS Extended Translucency   // [v49h49y] the face seam can be the HPH face overlay texture                      // [v49h49v] the body seam can be the 3BA overlay texture
	// [v49h49m] Player Death Aftermath Addon's (PDAGX) sculpted wounds on a split half's 3BA body (BodySplitFramework_Wounds.bin, made from
	// PDAGX's own BodySlide data: its wounded Toast bisect halves minus Toast's originals). a_side 1 = upper, 2 = lower; a_set 1..3.
	// Remembered per actor and laid again after every re-cut of it (ReapplyWounds, from Apply).
	std::string SetWounds(ActorCut& a_cut, int a_side, int a_set);
	// [v49h50] the intact-body paint test (tester): a_side 0 = band down, 1 = up, -1 = clear
	std::string PaintTestIntact(RE::Actor* a_actor, int a_side);
	int ClearPaintTests();
	std::string ReapplyWounds(ActorCut& a_cut, RE::Actor* a_actor);
	void ForgetWounds(RE::FormID a_actor);   // 0 = all
	void TickDroppedOrgans(float a_dt);
	void ClearDroppedOrgans(const char* a_why);
	bool DroppedOrgansAwake();   // still falling (keeps Splitter::Tick running)
}
