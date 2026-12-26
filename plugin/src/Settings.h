#pragma once

namespace BSF
{
	struct Settings
	{
		// [General]
		bool enabled{ true };
		// [v46c] user 21:27: General.bExcludePlayer - this mod never cuts the player (horizontal / midline split, deep stab) while it is
		// on (default). No compatibility patch with death-ending mods such as PDA (Player Death Aftermath) yet. Replaces
		// Trigger.bAllowPlayerVictim (read once as a fallback when an INI still has only the old key). The tester's own player buttons
		// (self test, bandit test on the player) are deliberate and still run.
		bool excludePlayer{ true };
		// [v46d] user 22:19: General.bExcludeFollowers - the same for the player's followers (teammates / CurrentFollowerFaction), same reason
		// (death-ending / follower mods). Only THIS mod's cuts are held back: Dismembering Framework's limb cuts and Next-Gen's decapitation
		// stay untouched (no blade-path verdict, no DF hold-back for an excluded actor). The tester's forced buttons still run.
		bool excludeFollowers{ true };
		// [v49h25] user 12/10 18:49 / 20:31 / 20:43: Player Death Aftermath (PDA) compatibility for the horizontal split of the player /
		// a follower (only matters with bExcludePlayer / bExcludeFollowers off). From the moment PDA's scene is about to start (its
		// PDA_IsRunning global -> 1) the two halves are held for PDA: this mod's own physics guards leave them, the lower half is not
		// cleaned up, and PDA gets it as a body of its own (like its severed head): its own SexLab scene with PDA's necro functions.
		bool pdaBridge{ true };            // PDA.bEnable
		// the bandit event always goes on as a death, the same verdict PDA gives a beheaded player: no execution / sell / revive choice.
		// PDA asks those only in its curator mode - the mode is switched on for the bandit event alone (value kept in the co-save,
		// given back when PDA is over or at the next load) and the menus PDA / PDAGX show are answered by this mod (rape scene, stake)
		bool pdaForceDeath{ true };        // PDA.bForceDeath
		bool pdaLowerScene{ true };        // PDA.bLowerScene: the lower half gets its own necro scene each time PDA starts one for the upper
		bool pdaTagFilter{ true };         // PDA.bTagFilter: upper half oral-only animations, lower half vaginal / anal only (no oral)
		// [v49h48r] user 12/18 07:40: the upper half's animations the player plays awake (blowjob etc.) fail - only these tags (in this
		// order) are tried for a split upper half; none fits -> its scene is skipped (PDA.sUpperPassiveTags)
		// [v49h48t] user 12/18 09:41: Necro animations allowed again for the upper half (after the passive tags)
		std::vector<std::string> pdaUpperPassiveTags{ "Sleeping", "Unconscious", "Dead", "Necro" };
		bool pdaHideBeheadedHead{ true };   // [v49h48r] PDA.bHideBeheadedHead: an upper half wearing PDA's neck-stump item hides its own head
		bool pdaHeldMotionLog{ true };      // [v49h48r] PDA.bHeldMotionLog: [PDAHeld] node speeds / shake of a held upper half each 1 s (log only)
		bool pdaEndingWounds{ true };       // [v49h49m] PDA.bEndingWounds: PDAGX's wounds (texture + shape) on the halves in PDA's stake ending
		// [v49h49x] user 21:29 / 21:40: in the stake ending the player's own head (not beheaded) blinked like a living face - PDA's death
		// expression (its MCM's MfgExpression / MfgModifierStrength / MfgPhonemeStrength, PDA.ApplyDeadExpression) must stay on the face for
		// good. Mfg Fix (andrelo1 source, BSFaceGenAnimationData::KeyframesUpdateHook) rebuilds the final face every update: blink + eye
		// wander first, then the console / SetModifier values (modifierKeyFrame) merged over it only where they are NOT 0 - an eye left at 0
		// blinks, and anything that resets those keyframes (SexLab's reset, a Reset() call) drops PDA's face. PDA.bHoldDeadFace: this mod
		// keeps PDA's own values on the player's face every frame while it is dead (the eyes at least 0.002 so Mfg Fix's blink and eye
		// movement never show through a dead face)
		bool pdaHoldDeadFace{ true };
		bool pdaEventSeq{ true };           // [v49h49m] PDA.bEventSequence: bandit's lines -> our window -> organs (BodySplitFramework_PDAEvent.txt)
		int pdaEventStage{ 11 };            // [v49h49m] PDA.iEventStage: pdaBanditQuest stage that starts it (11 = PDA has stripped the player)
		float pdaEventDelay{ 1.0f };        // [v49h49m] PDA.fEventDelay: s from that stage to the first line
		bool stripGuardAll{ true };   // [v49h60] Physics.bStripGuard: the equip event's same-frame undo of an engine ragdoll reset for every split pair (was: held pairs only)
		bool pdaHeldEquipPutBack{ true };   // [v49h49m] PDA.bHeldEquipPutBack: the remnant is put back inside the equip event (before the next physics step)
		bool pdaHeldStripLower{ true };     // [v49h49m] PDA.bHeldStripLower: what PDA strips off the dead player comes off the lower half too
		bool pdaHeldUndoReset{ true };      // [v49h49j] PDA.bHeldUndoReset: an engine reset of a held half's ragdoll (stripping) is undone for its visible bodies too
		bool pdaHeldRemnantGuard{ true };   // [v49h48t] PDA.bHeldRemnantGuard: the hidden remnant's runaway clamp + light-mass guard stay on while PDA holds a pair (ragdoll only)
		std::vector<std::string> pdaExcludeAnims{ "toast necromancy" };   // [v49h35] PDA.sExcludeAnims: SexLab animation names (lower case) never given to either split half (soul gem insertion)
		// [v49h49p] PDA.sDropOrgans: organs taken out in the bandit event (BSF_Organ_<name>, lower case) - user 17:16: every organ but the
		// uterus. The bowel always goes (it is a rope); the uterus / vagina / ovaries, the diaphragm, the psoas and the great vessels stay.
		std::vector<std::string> pdaDropOrganList{ "stomach", "liver", "gallbladder", "heart", "lung", "trachea", "esophagus", "kidney", "spleen", "pancreas",
			"bladder", "rectum" };
		// [v49h49q] PDA.sDeleteOrgans: organs taken away (hidden, not dropped) at the same moment - user 17:31: the diaphragm
		std::vector<std::string> pdaDeleteOrganList{ "diaphragm" };   // [v49h54] gut fill taken off the list again (PDA.bKeepGutFill)
		bool pdaKeepGutFill{ false };   // [v49h55] PDA.bKeepGutFill: 1 = the gut fill stays in the lower half through the PDA emptying. 0 (default) = taken away there (user 14:29). User 15:49: "15:39 #1" meant the lower half not on its stake (a misreading here) - the gut fill was right
		std::vector<std::string> pdaUpperExcludeAnims{ "toast neck fuck" };  // [v49h32] PDA.sUpperExcludeAnims: SexLab animation names (lower case) never given to a split upper half (made for a severed head)
		bool pdaUpperPairOnly{ true };     // [v49h33] PDA.bUpperPairOnly: the split upper half gets 1:1 scenes only (PDA_GroupChance held at 0, 3+ actor animations left out)
		bool pdaSagStakeOnly{ true };   // [v49h59] PDA.bSagStakeOnly: a midline split (the sewn body) - the ending menu offers the stake only (user 16:45)
		bool pdaHorizStakeHookOnly{ true };   // [v49h50] PDA.bHorizStakeHookOnly: a horizontal split's ending menu offers stake / hook only
		// [v49h75] PDA.bHorizStakeOnly (user 12/25 22:04 "상하반신 분할때 pda 엔딩 연출도 그냥 꼬챙이 하나만 선택할수 있게"): a horizontal split's
		// ending menu offers the stake only (the midline split's rule, PDA.bSagStakeOnly). Off: PDA.bHorizStakeHookOnly decides as before
		bool pdaHorizStakeOnly{ true };
		// [v49h75] PDA.bJoinLineage: the player's / a follower's shapes keep their own clean data from the first cut (per shape object), and
		// the PDA join gives every shape it back in place - also a shape another mod rebuilt from our cut and one the snapshot key misses
		bool pdaJoinLineage{ true };
		bool pdaEndingHalves{ true };      // [v49h34] PDA.bEndingHalves: stake ending keeps the halves apart (PDAGX: upper half = its bisect upper, no limbs; lower half on its own stake)
		// [v49h38] user 12/13 16:29: split corpses must stay split across a save load (they came back whole / were gone). The co-save keeps
		// each split (victim + lower-half copy, the cut plane, organ scenario), the organs' places in their half's own body / bone space
		// and the stabbed corpses; after the load both halves are cut again where they lie once their 3D, graph and ragdoll are built.
		bool restoreSplits{ true };        // Restore.bKeepSplits
		bool restoreLostCopyAsCorpse{ true };   // [v49h70] Restore.bLostCopyAsCorpse: a split whose lower-half copy is gone after a load is cut again as a corpse (not left whole)
		bool restoreOrgans{ true };        // Restore.bOrganPlaces: bowel loops / organs back where they lay (else they spill out again)
		bool restorePools{ true };         // Restore.bPools: the floor pool laid once more, in its settled shape (pools are not saved)
		float restorePoolGrow{ 0.02f };    // Restore.fPoolGrowMult: DBF growth time multiplier for that pool (0.02 = there at once)
		float restoreDelay{ 1.0f };        // Restore.fDelay: s after both halves' 3D / graph / ragdoll are built before the cut
		bool restoreStabs{ true };         // Restore.bStabs: stabbed corpses keep their slit too
		float restorePoseMaxMove{ 0.0f };    // Restore.fPoseMaxMove: [v49h41] saved pose put back only when no visible body is farther (u, 0 = no limit - v49h42 default)
		// [v49h49] user 12/18 17:31: PDA with a midsagittal (left / right) split of the player / a follower - the two halves are joined back
		// into one body (the copy goes, the player's own body is whole again), the physics organs (brain half, bowel, stomach half) fall to
		// the ground as at the horizontal bridge, and the join is a sewn wound from the head down the whole body (Toast's 'Guro Body Stitch'
		// thread, our incision ribbon) laid on the real midline of the actor's own body + head. PDA then runs its scenes on one body.
		bool pdaSagRejoin{ true };         // PDA.bSagittalRejoin
		// [v49h49t] user 18:14: the midline split gets the bandit's lines -> our window -> the organs out, at the same stage as the horizontal
		// split (its own text: BodySplitFramework_PDAEvent_Sagittal.txt). PDA.bSagittalEventFirst: the halves are joined + sewn only after
		// our window is closed (the organs fall then); PDA.fSagittalJoinWait: s the halves wait for PDA's bandit event to start at all
		bool pdaSagEventFirst{ true };
		float pdaSagJoinWait{ 20.0f };
		bool pdaSeam{ true };              // PDA.bSeam: the sewn wound on the joined body (BSF_SeamWound.nif + BSF_SeamStitches.nif)
		bool pdaSeamOverlay{ true };       // [v49h49v] PDA.bSeamOverlay: the body's seam painted as a body overlay (3BA UV) instead of a mesh - user 19:45
		bool pdaSeamOverlayFace{ true };   // [v49h49y] PDA.bSeamOverlayFace: the face's seam painted too (Face [Ovl#] = BSF_SeamHead.dds, High Poly Head faces) - user 22:36
		bool pdaGutBodyNoBowel{ true };    // [v49h49v] PDA.bGutBodyRemovesBowel: PDA Addon's 'Guro Belly Cut 2' / 'Guro Intestines' on the body -> the dropped bowel goes
		bool pdaKeepLowerEnabled{ true };  // [v49h49w] PDA.bKeepLowerEnabled: a held lower copy disabled by another script (PDA's CreateSeveredHead with Next-Gen
		                                   // Decapitations disables every actor of the victim's base within 1000 u) is enabled again - user 20:42
		bool pdaMoveMultiStake{ true };    // [v49h49w] PDA.bMoveMultiStake: PDA's multi-stake (Toast DM pack, heads of player + followers) spawned on the
		                                   // player's own body is moved aside before the heads are mounted - its collision lifted the body into the air
		float pdaMultiStakeAway{ 150.0f }; // [v49h49w] PDA.fMultiStakeAway: how far (u)
		float pdaSeamWidth{ 0.8f };        // PDA.fSeamWidth: u, the incision ribbon's whole width (soft edges) - [v49h49c] narrower: the threads reach past it onto the skin
		float pdaSeamLift{ 0.06f };        // PDA.fSeamLift: u above the skin
		float pdaStitchSpacing{ 1.4f };    // PDA.fStitchSpacing: u between two stitches along the seam ([v49h49y 2] user 23:15 "더 촘촘하게": 2.2 -> 1.4)
		float pdaStitchThickness{ 1.8f };  // [v49h49y 2] PDA.fStitchThickness: the thread's thickness x this (user 23:15 "더 굵게"; 1 = 0.11 u across)
		bool pdaSeamMeshThreads{ true };   // [v49h49y 2] PDA.bSeamMeshThreads: the painted seam's threads are mesh threads (0 = none on the painted part)
		float pdaStitchScale{ 1.0f };      // PDA.fStitchScale: Toast's thread size x this
		float pdaSeamJoinGap{ 2.5f };      // PDA.fSeamJoinGap: u - pieces of the midline closer than this are one seam (body <-> head at the neck)
		bool pdaSeamOverMouth{ true };     // PDA.bSeamOverMouth: 1 = the seam runs over the lips too (user 12/18 17:58); 0 = the lips are left free
		float pdaSeamLipStitchClear{ 1.6f };   // PDA.fSeamLipStitchClear: u above / below the line between the lips without the regular threads - one thread sits on each lip instead (bSeamOverMouth = 1)
		bool pdaSeamGenitalLines{ true };  // PDA.bSeamUnderGenitals: [v49h49d] the seam runs on straight under the genitals (they cover it; it shows where the skin shows); 0 = it stops beside them
		float pdaSeamUnderDepth{ 0.15f };  // PDA.fSeamUnderDepth: u under a genital shape's surface for the covered part of the seam
		float pdaSeamMouthClear{ 1.4f };   // PDA.fSeamMouthClear: u above / below the mouth's middle left free (the lips) when bSeamOverMouth = 0
		bool pdaStitchLines{ true };       // PDA.bStitchLines: the lines of BodySplitFramework_PDAStitch.txt shown during PDA (notifications)
		float pdaLineGap{ 4.5f };          // PDA.fLineGap: s between two lines of one group ([봉합] / [엔딩])
		float pdaSceneLineEvery{ 35.0f };  // PDA.fSceneLineEvery: s between two [장면] lines while PDA's bandit event runs
		bool pdaDropOrgans{ true };        // [v49h30] PDA.bDropOrgans: bowel + stomach / liver come off the halves and fall to the ground (Geo::DropOrgans)
		bool debugLog{ true };
		bool disableEbtSpasm{ true };  // Compat.bDisableEbtSpasm: EBT death spasm (ApplyHavokImpulse on every body) off - it launched split halves
		bool flightCsv{ false };  // Debug.bFlightCsv: per-frame record of the first 15 s of each split (2-3 MB per split)
		float newShapeSettle{ 0.15f };   // [v34i] Cut.fNewShapeSettle: s a new shape waits (hidden) for the next ones before the re-cut, 0 = re-cut at once
		bool splitReports{ false };
		bool organJitterMeter{ false };   // [v34j] Debug.bOrganJitterMeter: [Jitter] lines for the whole-organ lumps (heart / stomach / liver ...)  // [v34g] Debug.bSplitReports: per-split diagnostics ([Limbs]/[Loose]/[Stretch]/[Look]/[Fade] lines, flight snapshots / [Kick] / [Flight] LAUNCH)
		bool dryRun{ false };  // log decisions only, never split

		// [Trigger]
		float chance{ 100.0f };
		bool requirePowerAttack{ true };
		std::vector<std::string> attackEventFilter{ "left", "right", "inplace" };  // substrings of the attack event, empty = any
		float hitWindowSec{ 0.4f };
		bool playerAttackerOnly{ false };
		std::vector<std::string> weaponTypes{ "1hsword", "1haxe", "2hsword", "2haxe" };
		std::vector<std::string> excludeKeywords;
		// [v0.8] Dismembering Framework rules (DFRule.cpp): the torso is one more limb in DF's hit-position competition;
		// DF's weapon/attacker rules + chances apply. The legacy filters above (power attack, swing, weapon list, player only)
		// are then not used.
		bool dfRules{ true };
		std::vector<std::string> torsoNodes{ "NPC Spine [Spn0]", "NPC Spine1 [Spn1]", "NPC Spine2 [Spn2]" };
		std::vector<std::string> dfLimbNodes{ "NPC R Forearm [RLar]", "NPC L Forearm [LLar]", "NPC R Calf [RClf]", "NPC L Calf [LClf]", "NPC Neck [Neck]" };
		float dfPrecisionMult{ 1.0f };  // [+] x DF's fPrecision (test aid; 1 = DF exactly)
		float dfChanceMult{ 1.0f };     // [+] x DF's chance (test aid; 1 = DF exactly)
		float dfTorsoPrecisionMult{ 1.8f };  // [+ 11/28] torso radius = DF precision x this, measured to the spine line
		float dfTorsoChanceMult{ 1.0f };     // [+ 11/28] torso split chance x this (DF's own limb chances untouched)
		bool dfTorsoMulti{ true };    // [v0.8] DF multi-cut rule for the torso with every weapon class (see DFRule.cpp)
		float dfDirectHit{ 10.0f };   // a limb node this close to the hit = the blow landed on that limb (torso stays whole)
		bool dfBladeThroughArm{ true };   // [v49h49g] Trigger.bDfBladeThroughArm: a horizontal blow on an arm whose way on reaches the trunk cuts the trunk
		float dfBladeReach{ 45.0f };      // [v49h49g] Trigger.fDfBladeReach: u of the blade's way on from the contact that are followed
		float dfBladeTip{ 40.0f };        // [v49h49g] Trigger.fDfBladeTip: u of blade beyond the contact (toward the tip) that sweep along
		float dfBladeTorsoRadius{ 18.0f };   // [v49h49g] Trigger.fDfBladeTorsoRadius: that way within this many u (across) of the spine line = into the trunk
		float dfTorsoBelow{ 15.0f };         // torso height: the hit, projected on the spine axis, from this far below Spine
		float dfTorsoAbove{ 8.0f };          //   ... to this far above Spine2

		// [Cut]  realtime split plane, defined on the skeleton's bind pose (measured from Toast "Guro Bisect Horiz" meshes)
		std::string anchorBone{ "NPC Spine1 [Spn1]" };
		std::string towardBone{ "NPC Spine2 [Spn2]" };
		float anchorFraction{ 0.60f };  // 0 = anchor bone, 1 = toward bone. Toast cut: Spine1 + 60 % to Spine2 (z 87.3 on 3BA)
		float tiltDeg{ 12.4f };         // front lower than back (Toast: dz/dy = -0.22)
		float rollDeg{ 0.0f };          // left/right tilt
		float offset{ 0.0f };           // game units along the plane normal
		// [12/01 13:30] belly swelling at the cut (FHU / SGO / any RaceMenu morph) -> the plane moves up past it (Geo::InflatedCutRaise)
		bool inflatedCutRaise{ false };     // Cut.bInflatedCutRaise ([12/01 14:29] user: back to the old cut - off by default, kept as an option)
		float inflatedCutThreshold{ 0.5f }; // Cut.fInflatedCutThreshold (u): forward displacement that counts as swollen
		float inflatedCutRelThreshold{ 0.15f };  // [12/01 13:55] Cut.fInflatedCutRelThreshold: ... and at least this share of the peak
		float inflatedCutBreastBulge{ 0.8f };    // [12/01 14:05] Cut.fInflatedCutBreastBulge (u): breast mound = lateral front this far ahead of the midline
		float inflatedCutBreastMargin{ 1.0f };   // [12/01 14:05] Cut.fInflatedCutBreastMargin (u): the plane stays this far under the breasts
		float inflatedCutMargin{ 1.0f };    // Cut.fInflatedCutMargin (u) above the last swollen slab
		float inflatedCutMaxRaise{ 14.0f }; // Cut.fInflatedCutMaxRaise (u)
		float inflatedCutStrip{ 2.5f };     // Cut.fInflatedCutStrip (u): half width of the front midline strip that is measured
		float rollFromSwing{ 6.0f };    // [EXTRA] extra roll from the swing direction (left / right attack)
		float tiltJitter{ 0.0f };       // [EXTRA] random +- degrees per split
		bool useVictimShapes{ true };   // the lower-half copy shows the victim's own (BodySlide / OBody morphed) shapes
		float watchSeconds{ 0.25f };    // re-check interval of the cut (other mods may rebuild the mesh)
		bool oneCutPerFrame{ true };    // [v49h69] Cut.bOneCutPerFrame: at most one whole-half cut a frame (re-cuts / restore cuts wait for a later frame)
		float oneCutMaxWait{ 1.0f };    // [v49h69] Cut.fOneCutMaxWait: longest such wait (s); after it the cut goes ahead even in a busy frame
		float oneCutJobMs{ 8.0f };      // [v49h69] Cut.fOneCutJobMs: a split-job step of this many ms counts as the frame's big cut
		bool  watchSwapEveryTick{ true };   // [12/03 v33n] Cut.bWatchSwapEveryTick: a rebuilt (uncut) skin partition is seen every tick, not every fWatchSeconds
		bool  stickyRebuilt{ true };        // [v49h66] Cut.bStickyRebuilt: a shape rebuilt again right after every re-cut keeps our cut (no endless re-cuts)
		int   stickyRebuiltStreak{ 5 };     // [v49h66] Cut.iStickyRebuiltStreak: that many rebuilds of the same shape in a row ...
		float stickyRebuiltWindow{ 0.75f }; // [v49h66] Cut.fStickyRebuiltWindow (s): ... each this soon after the one before
		// Only the TORSO is cut by the plane. Vertices mostly weighted to these bones always stay with their half,
		// so hanging arms / hands stay on the upper half and legs on the lower half whatever the pose.
		bool keepLimbs{ true };
		bool overlapEdge{ true };  // [+] triangles crossing the cut stay on both halves (no jagged gaps)
		bool snapEdge{ true };
		bool repairSeamPalettes{ true };
		// [v0.9 13:50] lower half (copy): underwear shapes inside the body mesh (HIMBO 'Briefs', vanilla 'MaleUnderwear') are hidden
		std::vector<std::string> hideOnLower{ "briefs", "underwear" };
		// [v49h49p] Halves.sRigidKeepWhole: unskinned pieces (name, lower case, part of it) never hidden by their centre - PDA's stake
		// (user 17:16 photo: the upper half lost its 'woodenskewer' on the ending's re-cut, its centre lay below the cut)
		std::vector<std::string> rigidKeepWhole{ "woodenskewer", "pdagx_bloodcoat" };
		bool syncLoot{ true };            // [13:50] looting either half takes the item off BOTH halves (copy mirrors the victim's worn armor)
		bool lootFromLower{ true };       // [13:50] activating the lower half opens the victim's (upper half's) inventory
		bool silenceCopyVoice{ true };    // [13:50] the lower-half copy is killed silently (no death line from a corpse split)
		bool corpseSplitSfx{ true };      // [13:50] corpse split plays Dismembering Framework's dismember sound instead
		float corpseSplitSfxVolume{ 1.0f };
		bool splitSfxLive{ true };       // [02:47] the same DF dismember sound on live kills too (DF itself plays none for a torso cut)
		std::vector<std::string> goreItemPlugins{ "dismember", "guro" };  // [13:50] stump items mirrored between the halves  // [v0.9 13:10] HIMBO seam partitions (34/38) get the bones their shared wrist/calf vertices use
		bool extendPalette{ true };  // [v0.9] a partition without any bone of the kept half gets the kept anchor bone added (no stretched slivers)     // [v0.9] ...and their far corners are slid along the edges onto the cut plane (clean rim exactly on the plane)
		std::vector<std::string> upperBoneKeys{ "clavicle", "upperarm", "forearm", "hand", "finger", "thumb", "neck", "head", "shield", "weapon", "magic" };
		std::vector<std::string> lowerBoneKeys{ "thigh", "calf", "foot", "toe", "knee" };

		// [Cap]  cut surface: Toast's "Mid Cut" cap, bent into a hollow bowl (cavity)
		bool capEnabled{ true };
		std::string capUpperModel{ "guro\\Guro Bisect Horiz Upper_1.nif" };  // cap facing down, for the upper half
		std::string capLowerModel{ "guro\\Guro Bisect Horiz Lower_1.nif" };  // cap facing up, for the lower half
		std::string capShapeName{ "Mid Cut" };
		float cavityDepth{ 6.0f };  // game units the middle of the cap sinks into the body (0 = flat cap)
		bool capAutoFit{ true };    // [EXTRA] scale the cap to the real body width at the cut
		float capFitMargin{ 1.03f };
		// [v0.8] gore-mod limb cuts (Dismembering Framework scales the cut limb's bone to -0.01): triangles weighted to such a
		// bone are dropped from our cut shapes (no flat skin planks), and the cut is redone when a bone collapses later
		bool goreCull{ true };
		float goreCollapseScale{ 0.5f };
		float goreCullWeight{ 0.05f };
		std::vector<std::string> goreBones{ "NPC L Forearm [LLar]", "NPC R Forearm [RLar]", "NPC L Calf [LClf]", "NPC R Calf [RClf]",
			"NPC L UpperArm [LUar]", "NPC R UpperArm [RUar]", "NPC L Thigh [LThg]", "NPC R Thigh [RThg]", "NPC Neck [Neck]", "NPC Head [Head]" };
		bool capContourFit{ true };        // [v0.8] cap rim follows the measured cut outline (body + armour) angle by angle
		float capArmorMaxScale{ 1.45f };   // armour may widen the outline up to this x the body
		float capContourBand{ 1.5f };      // vertices this close to the cut plane make the outline
		float capContourMaxRadius{ 45.0f };
		int capTexture{ 0 };        // 0 = Toast/NGD original (NeckGoreCap), 1 = BodySplit CutFlesh texture
		std::string capFleshDiffuse{ "textures\\BodySplitFramework\\Organs\\CutFlesh_d.dds" };
		std::string capFleshNormal{ "textures\\BodySplitFramework\\Organs\\CutFlesh_n.dds" };
		// [v0.9 11/28] DF-style 3D cut surface (BSF_Cap*.nif: dense flesh disc + vertebra, DF gore atlas)
		float capBulge{ 0.10f };        // flesh bulges out of the cut by this x the mean radius (centre)
		float capLipDepth{ 0.035f };    // retracted groove just inside the skin rim (x radius)
		float capLumps{ 0.03f };        // muscle lumps (x radius)
		float capGapTolerance{ 2.5f };  // outline grows from the body outward through layers closer than this (units); looser flaps are not covered
		bool capSpineBone{ true };      // vertebra sticking out of the flesh at the spine
		float capSpineRadius{ 0.12f };  // x mean radius (clamped 1.2 .. 2.6 units)
		float capSpineProtrude{ 0.5f }; // x spine radius above the flesh
		bool capCopyBodyWeights{ true };// rim vertices take the skin weights of the body at the cut (deform together with it)
		bool capCopyBodyBind{ true };   // cap bind pose = the body's own (male / female skeletons)

		// [Hollow]  [2nd phase 11/28] female torso cut opened like ToastGuroOutfits "Guro Custom 1 / Body Cut 2": thin flesh rim,
		// a cavity lined with the Body Cut 2 interior texture, and the "Guro Skeleton" spine / ribs / pelvis inside (no arms / legs).
		// Males keep the DF-style cap above.
		bool hollowEnabled{ true };
		bool hollowFemaleOnly{ false };  // [04:29] men get the same hollow cut
		std::string hollowUpperModel{ "BodySplitFramework\\Cap\\BSF_HollowUpper.nif" };
		std::string hollowLowerModel{ "BodySplitFramework\\Cap\\BSF_HollowLower.nif" };
		std::string hollowShapeName{ "BSF Hollow" };
		float hollowRimThickness{ 0.9f };  // [21:00] was 0.6: room for the skin / fat / muscle layers of the rim texture  // flesh rim width in game units (cavity wall sits this far inside the skin)
		float hollowDepthUpper{ 2.4f };    // cavity depth into the upper half, x mean cut radius
		float hollowDepthLower{ 2.0f };    // ...into the lower half
		float hollowGrowMax{ 3.0f };  // [19:23] the wall follows the skin (own weights) - widening no longer limited in practice      // deeper cavity rings may widen at most this x the cut outline (keeps it out of breasts / buttocks)
		float hollowDeepInset{ 0.0f };     // [fix 18:12] extra inset of the deep wall (ragdoll bending / breast physics move the skin)
		float hollowMaxDepthUpper{ 36.0f };// [fix 18:12] hard limit in units (armour never stretches the cavity up to the neck)
		float hollowMaxDepthLower{ 32.0f };
		float hollowWallInset{ 0.45f };   // [19:23] wall this far under the skin (bones keep >= 1.0: they stand in front of it)
		float hollowCloseStart{ 0.85f };  // [19:23] the cup closes over the last 15 % of its depth (behind the bone ends)
		float hollowBoneMargin{ 1.5f };   // [19:23] the cup reaches this far beyond the last bone of the half
		bool hollowArmorSection{ false };  // [04:08] armour touching the body: its own cut section (its textures), skin edge on the body
		// [06:16 user: the band looked bad (red teeth on a PBR cuirass) - close it the way the limb cuts do] the armour's own open
		// edge is pulled in onto the body outline over this depth from the cut: no armour thickness / gap shows, nothing added
		bool hollowArmorTuck{ true };
		float hollowArmorTuckDepth{ 7.0f };  // units into the half over which the armour folds in (full at the cut line)
		float hollowArmorTuckFit{ 1.0f };    // target radius = body outline x this
		bool hollowRefBody{ true };  // [11/29] no body mesh: measure the actor's own naked body model (skin ARMA nif) instead
		int hollowRefBodyMinBins{ 40 };  // [11/29] worn body found in fewer of the 48 directions round the cut -> own body model too
		bool hollowDeepNoLimbs{ true };     // [11/29] deep cup vertices: arm / leg bone weights moved to the central bone (no tearing)
		float hollowLimbFadeStart{ 0.22f };  // depth (0 = rim, 1 = bottom) where limb weights start to be moved
		float hollowLimbFadeEnd{ 0.47f };    // depth from where no limb weight is left
		bool quickLootLower{ true };  // [16:45 user] QuickLoot EE on the lower half: its crosshair event shows the victim (the copy's activation stays blocked)
		bool weaponLandFix{ true };  // [16:10] held weapon left on a non-colliding layer (DF forearm cut) -> DeadBip so it lands instead of falling forever
		bool frameFadeLock{ true };  // [14:55] BSFadeNode OnVisible hook: active halves drawn with node fade 1.0 every frame + engine-fade source log
		bool traceMorphs{ true };
		bool  dumpRaceMeshes{ true };     // Debug.bDumpRaceMeshes [v43d] Khajiit / Argonian / Erin head + tail meshes -> SKSE\BSF_RaceDump at game start
		// [12/03 v33o] user 16:05: "make the terrain ourselves - bumpy soil ground in the test arena" (outdoors hostile NPCs would
		// get in the way). The tester piles up the game's own statics (rock piles / dirt mounds / rubble: found by their model file
		// name, nothing new is shipped) round the arena's test spot; they are temporary references of the test and are deleted again.
		std::string testTerrainPieces{ "rockpilel01,dirtmound01,rockpilem01,rubblepile01,rockpilel02,dirtmound02,rockpilem02" };  // Tester.sTestTerrainPieces
		// [12/03 v33r] user 18:25 / 18:38: later tests with melee / bow / crossbow / magic / creature kills. The creature is the first
		// non-unique Skyrim.esm NPC whose race has one of these editor IDs (lower case); every creature spawn takes the next one.
		std::string testCreatureRaces{ "wolfrace,draugrrace,sabrecatrace,bearbrownrace,frostbitespiderrace" };   // Tester.sCreatureRaces
		std::string testVictimRaces{ "" };   // Tester.sVictimRaces [v43d] only NPCs of races whose editor ID holds one of these words (empty = all playable)
		// [+ 12/04 v33v] game 21:38-21:46: the death camera looked away from the body, so the recordings missed how the halves
		// fell. In the player hit tests the observation camera's overview shot (both halves) starts as soon as the split is done.
		bool testAttackAutoCam{ true };   // Tester.bAttackAutoCam
		// [v49h49r] user 17:55: a death by an enemy's blow always splits the chosen way (whatever the blow's direction, chance or DF's rules).
		// Tester.iForceDeathCut: 0 off, 1 split (the blow decides the plane), 2 horizontal, 3 midline (left / right), 4 deep stab down,
		// 5 deep stab across, 6 one of 2..5 at random. Tester.iForceDeathWho: 0 the player, 1 NPCs, 2 both. The killer stays the killer
		// (user's choice: PDA and other death mods go on as in a real fight).
		int testForceDeathCut{ 0 };
		int testForceDeathWho{ 0 };
		std::string testTerrainCatalogue{ "rockpile,dirtmound,rubblepile,dirtcliff,dirtslope,mudmound,dirtpile,rubble" };          // Tester.sTestTerrainCatalogue
		float testTerrainSink{ 0.35f };      // Tester.fTestTerrainSink: share of a piece's height sunk into the floor
		float testTerrainSpacing{ 0.55f };   // Tester.fTestTerrainSpacing: ring radius = this x the pieces' mean width
		int   testTerrainCount{ 7 };         // Tester.iTestTerrainCount: 1 in the middle + the rest in a ring
		float testTerrainStand{ 0.5f };      // Tester.fTestTerrainStand: where the test happens, share of the ring radius towards ring piece 1
		bool preloadModels{ true };   // [v49h4] Debug.bPreloadModels: the NIFs earlier cuts read are read in at the main menu (first-split stutter)
		bool frameProbe{ true };          // [v49h29] Debug.bFrameProbe: [Frame] line for 3 s after each split and each blood pool (FrameProbe.h)
		float frameProbeSeconds{ 3.0f };  // [v49h29] Debug.fFrameProbeSeconds: window length
		bool perfLog{ true };  // [11/30 15:40] [Perf] main-thread cost of our tick every 5 s while something is active  // [13:30] diagnostics: RaceMenu body-morph names on victim / copy at 0.3, 1, 2 s after the copy spawns
		bool hollowNoBodyEstimate{ true };   // [04:29] armour without a body mesh inside: body outline estimated from these radii
		float hollowNoBodyRadiusMale{ 8.0f };  // measured at the cut: HIMBO 7.2-8.5
		float hollowNoBodyRadiusFemale{ 7.2f };  // 3BA 7.0-7.4
		bool hollowFringe{ true };        // [19:23] DF-style blood-drip finish of the skin edge at the cut
		std::string hollowFringeUpperModel{ "BodySplitFramework\\Cap\\BSF_FringeUpper.nif" };
		std::string hollowFringeLowerModel{ "BodySplitFramework\\Cap\\BSF_FringeLower.nif" };
		std::string hollowFringeShape{ "BSF Fringe" };
		float hollowFringeLength{ 3.2f };  // how far the drips run over the skin (units)
		float hollowFringeLift{ 0.04f };   // above the skin (no z-fighting)
		// [11/30 14:40 user: the blood on the outer skin along the cut is weak] a second, longer blood band on the skin from the cut
		// line into the half (coat / runs / smears / spatter, coloured from DF's own gore blood - tools/tex/gen_skinblood.py),
		// built exactly like the drip fringe (follows the skin cross-section ring by ring), under the fringe
		bool skinBlood{ false };  // [15:30] replaced by the skin blood OVERLAY (below) - the band lay buried after RaceMenu morph swaps
		std::string skinBloodUpperModel{ "BodySplitFramework\\Cap\\BSF_SkinBloodUpper.nif" };
		std::string skinBloodLowerModel{ "BodySplitFramework\\Cap\\BSF_SkinBloodLower.nif" };
		std::string skinBloodShape{ "BSF SkinBlood" };
		float skinBloodLength{ 9.0f };  // how far the blood band reaches over the skin (units)
		float skinBloodLift{ 0.15f };   // [15:20 test] 0.02 lay buried in the GPU-skinned body (invisible); 0.15 + decal depth bias
		float hollowLateralMax{ 1.0f };    // [fix 20:10] cavity axis stays within this of the body midline (never runs into one thigh)
		float hollowMinThickness{ 2.0f };  // [fix 20:10] body needed around the axis to go on deeper (crotch / shoulders: stop)
		// [22:34] hip weapon nodes (sheaths / sheathed weapons at the waist): their pieces go to the lower half
		std::vector<std::string> hipWeaponNodes{ "weaponsword", "weapondagger", "weaponaxe", "weaponmace" };
		bool hipSheathToLower{ true };
		// [22:34] Dismembering Framework's own limb bleeding on both cut faces (its blood-spray spells, its schedule)
		// [23:18] blood pool under the lower half too (the copy never gets EBT's death pool): EBT's own pool impact sets
		bool lowerPool{ true };
		int lowerPoolSteps{ 16 };        // growing (animated) pool impacts, 0.1 s apart - like EBT's BloodPoolAni
		float lowerPoolDelay{ 1.5f };    // seconds after the split (EBT waits 1.5 s too)
		float lowerPoolPickLift{ 4.0f };  // [02:47] the pool's pick starts this far above the floor found under the half
		// [05:50 test: the 17 pool decals WERE made (67-72u, on the floor, not culled) but all on one spot under the pelvis - the half
		// lay on top of them. The pool now spreads out of the OPEN END: points along the cut face's outward direction on the floor.
		int lowerPoolPoints{ 3 };          // pool spots, from the cut end outwards
		float lowerPoolOutward{ 10.0f };   // first spot this far out from the floor under the cut face
		float lowerPoolSpread{ 22.0f };    // next spots this much further out
		float lowerPoolInterval{ 0.06f };  // seconds between pool impacts
		bool dfSpray{ true };
		int dfSprayPoints{ 5 };          // emitters per cut face: centre + a ring
		float dfSprayInit{ 40.0f };      // DF's InitBloodCount (dflimbrefbasescript default 40): 29 sprays in 13.5 s per emitter
		float dfSprayInterval{ 1.0f };   // DF's BloodInterval
		float dfSprayRing{ 0.55f };      // ring emitters at this x the cut radius from the centre
		float dfSprayCutRadius{ 6.5f };  // cut radius (units)
		// [11/30 18:20] Blood.fDfSprayLift: the sprays start this far OUT of the cut face (inside it they met the half's own body)
		float dfSprayLift{ 3.0f };
		// [v49h26] user 12/10 22:27 / 22:37 (friend's report: crashes with a blood-spray mod in the field; the user's guess: too much
		// blood after a split). Measured 12/10 16:08-16:11: ONE split = 580 DF spray projectiles (5 emitters per cut face, + 6 sinus
		// emitters on a sagittal cut, each launching spray + trace) - DF itself sends ~29 sprays for one limb - and each lower / upper
		// pool = 16 growing + 3 still EBT pool impacts (51 floor decals in 2 s). These caps hold whatever the INI / the tester INI says
		// (the tester INI stores every tester key, so the old keys alone could not lower the amounts). Other blood mods add their own.
		int   dfSprayMaxPoints{ 2 };       // Blood.iDfSprayMaxPoints: emitters per cut face at most (min with iDfSprayPoints)
		int   dfSprayBudget{ 16 };         // Blood.iDfSprayBudget: DF sprays per second for ALL splits together (0 = no limit); over it a
		                                   //   spray is dropped (its emitter still runs down on DF's schedule)
		float dfSprayMaxDistance{ 3000.0f }; // Blood.fDfSprayMaxDistance (u): no spray from a half farther from the player (0 = off)
		bool  dfSprayTrace{ false };       // Blood.bDfSprayTrace: also launch DF's trace projectile with each spray (was always on)
		int   brainBleedMaxPoints{ 1 };    // Sagittal.iBrainBleedMaxPoints: sinus emitters per head half at most
		int   lowerPoolMaxSteps{ 6 };      // Blood.iLowerPoolMaxSteps: growing pool impacts per half at most (min with iLowerPoolSteps)
		// [11/30 18:20] Blood.bUpperPool: the directional pool out of the open end (as under the lower half) under the upper half too
		bool upperPool{ true };
		// [v49h28] user 12/10 22:52 / 23:31: Dynamic Bloodpool Framework pools (DBFLink.h) in place of the EBT impact pools when DBF
		// is installed. The pool source is the first floor spot out of the open end (Blood.fLowerPoolOutward), the spread direction
		// the cut's outward direction on the floor. Profile BSF_Cut = the 3 "Angular" (edge-pivot, one-sided) variants of Sanguine
		// Symphony's DBF profile (its textures: Sanguine Symphony must be installed), shipped as SKSE\DynamicBloodpoolFramework\BSF_Cut.json.
		bool  dbfPool{ true };                // Blood.bDbfPool: use DBF when it is there (no DBF / unknown profile -> EBT pools)
		std::string dbfProfile{ "BSF_Cut" };  // Blood.sDbfProfile: DBF ProfileID, at most 15 characters (see DBFLink.h)
		float dbfScale{ 1.0f };               // Blood.fDbfScale: size multiplier of the pool (profile size: radius 40u)
		float dbfDurationMult{ -1.0f };       // Blood.fDbfDurationMult: spread-time multiplier (<= 0 = the profile's)
		float dbfStartOffset{ 2.0f };   // [v49h50] Blood.fDbfStartOffset: the main DBF pool starts this far out from the floor under the cut (-1 = fLowerPoolOutward, old)
		bool dbfProbe{ true };          // [v49h50] Blood.bDbfProbe: [DBF #] reach by direction + what stopped it, once each pool has stopped
		float dbfSpread{ -1.0f };             // Blood.fDbfSpread: random turn +/- degrees (< 0 = DBF's own fRandomRotationDeg, 20)
		int   dbfPoolsPerCut{ 1 };            // [+] Blood.iDbfPoolsPerCut: pools per cut face (1-3); the extra ones on the next spots out
		float dbfExtraScale{ 0.6f };          // [+] Blood.fDbfExtraScale: size of those extra pools against the first
		float dbfMaxDistance{ 4000.0f };      // [+] Blood.fDbfMaxDistance (u): no pool for a split farther from the player (0 = off)
		bool  dbfAlsoEbt{ false };            // [+] Blood.bDbfAlsoEbt: play the EBT impact pools as well
		// [11/30 21:05] Blood.bStumpBlood: the skin blood band (BSF_SkinBlood.dds) also around Dismembering Framework limb stumps
		// (AA:<limb>:Gore - forearm / calf) and the decapitation neck stump (NeckGore), from the rim of the cut up the limb
		bool stumpBlood{ true };
		float stumpBloodLength{ 5.0f };   // limbs: how far the band reaches from the rim up the limb (units)
		float stumpNeckLength{ 4.0f };    // neck stump
		float stumpBloodLift{ 0.12f };    // above the measured skin (user 21:01: 0.3 looked lifted off the body)
		bool neckBone{ true };             // [20:10] cervical vertebra section on the decapitation neck stump (NGD / vanilla NeckGore)
		std::string neckBoneModel{ "BodySplitFramework\\Interior\\BSF_NeckBone.nif" };
		std::string neckBoneShape{ "BSF NeckBone" };
		float neckBoneSize{ 0.38f };       // disc radius = this x half the neck depth (front-back) - Toast neck: r 1.05 = 3 cm vertebra
		float neckBonePos{ 0.40f };        // disc centre from the back of the neck (0) to the front (1)
		std::string hollowBoneCapModel{ "BodySplitFramework\\Interior\\BSF_BoneCap.nif" };
		std::string hollowBoneCapShape{ "BSF BoneCap" };
		bool hollowBoneCaps{ true };       // [fix 18:12] cut bone ends (spine, ribs) closed with a cap in the bone texture
		bool hollowBones{ true };
		std::string hollowBonesModel{ "BodySplitFramework\\Interior\\BSF_Bones.nif" };
		std::string hollowBonesShape{ "BSF Bones" };
		float hollowBonesRefRadius{ 6.96f };  // mean body radius at the cut of the preset the bones were built for (BodySlide output)
		float hollowBonesMinScale{ 0.75f };   // slimmer bodies: bones shrink around the spine axis (never poke through the skin)
		float hollowBonesMaxScale{ 1.10f };
		// [v49h 12/08] user 05:59 / 06:20: the back muscles of the v49g prototype in the game - erector spinae beside the spine (BodyParts3D,
		// one clean tube per side, rigid on the spine bones), cut and capped the same way as the bones (CapBoneEnds, muscle-section atlas)
		bool hollowBackMuscles{ false };
		std::string backMusclesModel{ "BodySplitFramework\\Interior\\BSF_BackMuscles.nif" };
		std::string backMusclesShape{ "BSF BackMuscles" };
		std::string backMuscleCapModel{ "BodySplitFramework\\Interior\\BSF_BackMuscleCap.nif" };
		std::string backMuscleCapShape{ "BSF BackMuscleCap" };
		// [v49h22 12/10] user 15:06: the abdominal wall muscles (rectus abdominis, external / internal oblique, transversus abdominis) as 3D
		// slabs, cut and capped like the back muscles; placed between this body's measured cavity wall and its skin minus the fat
		bool hollowWallMuscles{ true };       // Hollow.bWallMuscles
		std::string wallMusclesModel{ "BodySplitFramework\\Interior\\BSF_WallMuscles.nif" };
		std::string wallMusclesShape{ "BSF WallMuscles" };
		std::string wallMuscleCapModel{ "BodySplitFramework\\Interior\\BSF_WallMuscleCap.nif" };
		std::string wallMuscleCapShape{ "BSF WallMuscleCap" };
		float wallFatFrac{ 0.35f };           // Hollow.fWallFatFrac: subcutaneous fat = this share of the wall (skin -> cavity wall)
		float wallFatMin{ 0.15f };            // Hollow.fWallFatMin (u)
		float wallFatMax{ 0.9f };             // Hollow.fWallFatMax (u)
		float wallMuscleMax{ 1.25f };         // Hollow.fWallMuscleMax (u): the three lateral layers together at most this thick
		float wallRectusMax{ 0.75f };         // Hollow.fWallRectusMax (u): rectus abdominis at most this thick
		float wallInnerGap{ 0.06f };          // Hollow.fWallInnerGap (u): the deepest layer stays this far outside the cavity wall
		float wallMuscleBand{ 6.0f };         // Hollow.fWallMuscleBand (u): kept this far either side of the cut
		bool  wallMuscleWallWeights{ true };  // [v49h23] Hollow.bWallMuscleWallWeights: the muscles take the cavity wall's own weights (move as one)
		bool  hollowArmorTuckSag{ true };     // [v49h23] Hollow.bArmorTuckSag: the sagittal contact tuck (SagArmorTuck) on the horizontal halves too
		float sagArmorOrganMargin{ 1.2f };    // [v49h23] Sagittal.fArmorOrganMargin (u): organs under the skin this far when a cuirass covers the trunk
		// [v49h] user 05:59: organs seemed to move through the belly / back / chest wall. The organ guard measured the half's SKIN, so an organ
		// could sink into the wall (skin, fat, muscle) and still count as inside. On: the cavity's INNER wall (hollow rings 'in'); a sample that
		// already lay further out at rest may stay where it was but not go further (log 12/08 05:16: stomach 2.1 u / liver 1.4 u past the skin)
		bool organGuardInner{ false };
		// [v49h2] user 07:05 "still looks empty": the body wall at the cut by direction (thick at the back: erector spinae, quadratus
		// lumborum, psoas, spine; 1-2 u elsewhere), measured from BodyParts3D in 3BA - instead of fRimThickness all round
		bool hollowAnatomicWall{ false };
		// [11/29 18:30] organs (tools/organs_v2.py): one skinned shape per material, attached inside the hollow cut and cut by the same plane
		bool hollowOrgans{ true };
		std::string organModels{ "BodySplitFramework\\Organs\\BSF_Organ_Lung.nif, BodySplitFramework\\Organs\\BSF_Organ_Trachea.nif, BodySplitFramework\\Organs\\BSF_Organ_Heart.nif, BodySplitFramework\\Organs\\BSF_Organ_Vessel.nif, BodySplitFramework\\Organs\\BSF_Organ_VesselDark.nif, BodySplitFramework\\Organs\\BSF_Organ_Esophagus.nif, BodySplitFramework\\Organs\\BSF_Organ_Stomach.nif, BodySplitFramework\\Organs\\BSF_Organ_Liver.nif, BodySplitFramework\\Organs\\BSF_Organ_Gallbladder.nif, BodySplitFramework\\Organs\\BSF_Organ_SmallIntestine.nif, BodySplitFramework\\Organs\\BSF_Organ_SmallIntestine2.nif, BodySplitFramework\\Organs\\BSF_Organ_LargeIntestine.nif" };
		std::string organFemaleModels{ "BodySplitFramework\\Organs\\BSF_OrganF_Uterus.nif, BodySplitFramework\\Organs\\BSF_OrganF_Vagina.nif, BodySplitFramework\\Organs\\BSF_OrganF_Ovary.nif" };
		std::string organShape{ "BSF Organ" };
		// [12/01 13:55] Hollow.sOrganAutoModels: organs placed in whichever half holds their centre (kidneys, spleen, pancreas, bladder,
		// rectum, psoas; the diaphragm upper only) - tools/organs_extra.py
		std::string organAutoModels{ "" };
		// [v4 11/29 19:50] intestine lumps (mesentery clusters): spring physics on/off, travel + spill scale
		bool organPhysics{ true };
		bool ropeAsync{ true };      // [v34d] Hollow.bRopeAsync: rope steps run beside the frame, their bones are written one frame later
		bool ropeThreads{ true };    // [v34a] Hollow.bRopeThreads: awake bowel ropes are stepped on several threads at once (same result per rope)
		float organJiggle{ 1.0f };
		bool organAutoPhysics{ true };   // [12/01 15:10] Hollow.bOrganAutoPhysics: the sOrganAutoModels organs get a jiggle lump each (OrganChain)
		bool organSkinGuard{ true };   // [v12 11/30] Hollow.bOrganSkinGuard: whole organs kept inside the half's skin every frame
		// [11/30 16:10] Hollow.fRopeArmorShell: the bowel ropes' outer wall also clears worn layers (armour, clothes) lying up to this far
		// outside the body skin of each ring (0 = body skin only, the v11 wall)
		float ropeArmorShell{ 5.0f };
		// [11/30 16:20 perf] Hollow.fRopeStallAge / fRopeStallP95: a rope older than this (s) whose loops tremble below this speed
		// (95th percentile, u/s) while its half lies still sleeps after 1.5 s (0 = off, only the 4 u/s island sleep)
		float ropeStallAge{ 15.0f };
		float ropeStallP95{ 12.0f };
		// [v5 11/29 20:20] where the bowel goes, random per split: weights of scenario 1 (upper) / 2 (lower + organ lumps) / 3 (split
		// between the halves - small or large intestine on top at random); iOrganScenario 1..3 forces one, 0 = random
		std::string organScenarioWeights{ "1, 1, 1" };
		int organScenario{ 0 };
		// [11/30 18:20] Hollow.bSplitSiFull: scenario 3 (small intestine in BOTH halves) gives each half the whole small-intestine
		// rope (both NIFs, 139 nodes) instead of one part each (71) - user 18:07: more small intestine in that option
		bool splitSiFull{ true };
		// [12/02 v32e] Inflation.bUterusShrinkWithBelly / fUterusShrinkFloor: follow-wall mode - the uterus' grow target x the belly share the
		// lower half keeps (never below the floor share)
		bool uterusShrinkWithBelly{ true };
		float uterusShrinkFloor{ 0.2f };

		// [Blood]  PDAGX bisect wound overlay drawn on top of the body skin near the cut
		bool bloodOverlay{ true };
		int woundLevel{ 2 };  // 1..3 (PDAGX w1 / w2 / w3)
		std::string bloodUpperOverlay{ "textures\\PDAGX\\overlays\\body_wounds_bisect_up_a_w{}_down.dds" };
		std::string bloodLowerOverlay{ "textures\\PDAGX\\overlays\\body_wounds_bisect_lo_a_w{}_down.dds" };
		std::string bloodFlatNormal{ "textures\\PDAGX\\objects\\flat_n.dds" };
		// [11/30 14:40] Community Shaders' Extended Translucency rewrites the alpha of every alpha-BLENDED skinned mesh (user preset:
		// Rim Edge, reduction 1.0 -> alpha = 1 - dot(view, normal): gone when seen face-on). Our blended blood (BSF_Blood overlay,
		// BSF_SkinBlood band) is tagged with CS's own per-mesh switch NiIntegerExtraData "AnisotropicAlphaMaterial" = 4 (Disabled)
		bool bloodNoRimAlpha{ true };
		// [11/30 15:30 user: blood straight on the torso skin along the cut, one even colour, less symmetric, more] a copy of the body
		// skin with UVs from the cut onto an annulus texture (one of N layouts, random turn / mirror per cut)
		bool bloodOwnShader{ true };  // [15:45] body-copy overlays get their own (DF lighting) shader instead of the body's skin shader
		bool skinBloodOverlay{ true };
		std::string skinBloodOvTexture{ "textures\\BodySplitFramework\\Blood\\BSF_SkinBloodOv_{}.dds" };
		int skinBloodOvVariants{ 3 };
		float skinBloodOvLength{ 12.0f };  // how far the blood reaches from the cut over the skin (units)
		float skinBloodOvSpecular{ 0.35f };  // [15:55] specular strength of the overlay (DF gore shader 1.0 read pink on skin)
		// [12/01 13:30] Blood.bSkinBloodPaint: the DF-style band painted on a copy of the skin itself (see AttachSkinBloodOverlay a_paint)
		bool skinBloodPaint{ false };   // [12/01 14:29] off: user wants the old cut finish back (DF band + fringe)
		// [v49h49x] user 12/19 21:01-21:04: the horizontal cut's skin blood (DF band + drip fringe, separate meshes laid ring by ring 0.12 / 0.04 u
		// off the skin) went under the skin when the body bent / swelled. Blood.bHorizontalPaint: the horizontal cut's band is painted on a copy
		// of the skin itself (AttachSkinBloodOverlay a_paint, as the sagittal cut since 12/05) with the sagittal's raised edge / curl, arms and
		// legs left to Dismembering Framework (bone weights); the two old bands are still built and only taken off once the paint is on (if it
		// lays nothing, the old bands stay). 0 = exactly the old finish.
		bool cutPaintHoriz{ true };
		float paintEdgeBead{ 0.12f };      // Blood.fHorizEdgeBead (u): the cut edge raised off the skin (sagittal: Sagittal.fEdgeBead)
		float paintEdgeBeadWidth{ 0.6f };  // Blood.fHorizEdgeBeadWidth (u)
		float paintEdgeCurl{ 0.18f };      // Blood.fHorizEdgeCurl (u): the cut line curled in over the section's border
		float paintArmWeight{ 0.35f };     // Blood.fHorizPaintArmWeight: a vertex this much on arm / hand bones is not painted (DF's)
		float paintLegWeight{ 0.6f };      // Blood.fHorizPaintLegWeight: ... on thigh / calf / foot bones (the hip skin is shared with the pelvis)
		// [v49h49x 2] user 21:18 photo: the paint covered the belly up to the breasts with white swirls and stair-step holes by the breast.
		// Its length (the 12/01 7 u: the old band was mostly buried, so this much never showed), a calmed texture of its own (the coat's DF
		// marbling read as white streaks once lit), the torso-ring test off for it (it took the breasts for off-torso skin: 9158 vertices,
		// whose triangles pulled the annulus' empty centre in) - the arm / leg bone test does the limbs
		float paintHorizLength{ 3.5f };    // Blood.fHorizPaintLength (u)
		std::string paintHorizTexture{ "textures\\BodySplitFramework\\Blood\\BSF_SkinBloodPaintH.dds" };   // Blood.sHorizPaintTexture
		// [v49h49y] user 22:41 "인게임에선 혈흔 텍스쳐가 저렇게 적용이 안돼 (소용돌이)": two causes found. (1) The copy kept the 3BA body's
		// MODEL-space normal map (femalebody_1_msn.dds) under the annulus UVs - the lighting read the normals of the shoulders / arms / feet
		// that sit at those UVs in the body's map (pale arcs). The horizontal paint now has a normal map of its own laid on the same annulus
		// (radial outward normals, R = x, G = z, B = y as fitted on the 3BA mesh vs its msn, r 0.99). (2) The angle round the body was taken
		// about the hollow's centre line at each depth (the upper half's is bent: log "axis bent 8.0") - the drips leaned / fanned where it
		// bends; the preview took one centre for the whole band. The paint now turns about the cut ring's own centre (fixed for the band)
		// and measures the angle in the skin's own x / y (the normal map's frame), no random turn / mirror.
		std::string paintHorizNormal{ "textures\\BodySplitFramework\\Blood\\BSF_SkinBloodPaintH_msn.dds" };   // Blood.sHorizPaintNormal ("" = the body's own, old)
		bool paintHorizRingCentre{ true };   // Blood.bHorizPaintRingCentre (false = the hollow's bent centre line, old)
		bool paintDump{ false };   // [v49h66] off (a debug dump: ~1 MB files written in the frame at every paint, + a thread each) | [v49h49z] Blood.bPaintDump: the horizontal paint copy written out (SKSE log folder, BodySplitFramework_PaintDump0..5) for the offline check
		// [v49h50] Blood.bTexSwapClear: SetTextures clears the copied material's loaded textures before the new set is loaded (po3's way).
		// 0 = the old swap (it never took: the template's textures stayed) - for an A/B only
		bool texSwapClear{ true };
		// [v49h50] user 13:19: Blood.bPaintArmour - the horizontal paint also on the worn layers the cut went through (a vertex more than
		// Blood.fPaintArmourMaxOff u out of the skin ring stays bare)
		bool paintArmour{ true };
		float paintArmourMaxOff{ 6.0f };
		// [v49h50] Hollow.fUnderSkinBand: a cuirass modelled without the body - the own body model's skin as a band this far from the cut
		// under it (0 = off); Hollow.fUnderSkinInset: that band a hair inside the body's outline away from the cut line
		// [v49h50] Organs.bGutFill: Toast's intestines (BodySlide-built Guro Intestines) packed under the lower half's cut, apart from the
		// bowel ropes; Organs.sGutFillModel / sGutFillShape, fGutFillTop (u under the cut), fGutFillMargin (u inside the inner wall),
		// fGutFillFill (share of the opening its top outline reaches), fGutFillDropEdge (triangles with a longer edge left out: the strip)
		bool gutFill{ true };
		std::string gutFillModel{ "guro\\Guro Intestines_1.nif" };
		std::string gutFillShape{ "Intestines" };
		float gutFillTop{ -1.5f };   // [v49h54] user 15:05 "너무 안쪽에 있는것 같아. 좀더 밖으로": was 0.6 under the cut, now 1.5 out of it
		float gutFillMargin{ 0.2f };
		float gutFillFill{ 0.97f };
		float gutFillDropEdge{ 3.5f };
		bool bendProbe{ true };   // [v49h62] Debug.bBendProbe: [Bend] lines - trunk bend of each midline half (skeleton / bodies / drawn skin)
		bool genWatch{ true };    // [v49h71] Debug.bGenWatch: [GenWatch] lines - male genital bones of each split copy vs CBPC's cached rest pose (measured only)
		// [v49h72] Restore.bWatchCorpses: an upper half kept after its lower half was cleaned up (or cut again after a load) is watched
		// like a live half - a new naked body (unequip) / rebuilt shape is cut again, a new 3D in this session goes through the restore
		// path (ragdoll severed, cut where it lies). Restore.bWaitAbsentVictims: a placed (non-FF) victim not in memory (its cell
		// unloaded, the game let the reference go) is waited for and cut again as a corpse when it comes back, not given up
		bool watchCorpses{ true };
		bool waitAbsentVictims{ true };
		// [v49h73] Restore.bLiftSunkHalves: a half more than 15 u under the floor right before its restore cut is lifted above it whole
		bool liftSunkHalves{ true };
		float treeCheckInterval{ 0.5f };   // [v49h68] Debug.fTreeCheckInterval: seconds between two [TreeCheck] walks (one actor each; was 0.1 in v49h67)
		bool hangDump{ true };   // [v49h68] Debug.bHangDump: a freeze of 20 s+ with the game window in front writes one small dump of every thread's stack (once a session)
		bool treeCheck{ true };   // [v49h67] Debug.bTreeCheck: [TreeCheck] - read-only check of the 3D trees of this mod's actors (and other dead actors nearby) for broken child pointers
		bool debugGraphSinks{ true };   // [v49h65] Debug.bGraphSinks: [Life] lines list each kept half's behaviour-graph event sinks + their module (read only)
		bool hangStack{ true };   // [v49h54] Debug.bHangStack: on a [Hang], sample the main thread's call stack (module+offset) + open menus + focus
		bool restoreStretch{ true };   // [v49h50] Debug.bRestoreStretch: [Stretch R#] on the halves a save load brought back (+3 / +10 s)
		float underSkinMargin{ 0.4f };   // [v49h50] Hollow.fUnderSkinMargin: the band kept this far inside the worn layers' shell
		float underSkinBand{ 8.0f };
		float underSkinInset{ 0.15f };
		// [v49h50] the intact-body paint test (tester): band length (u) of the annulus laid around a ring on an uncut body
		float paintTestLength{ 14.0f };
		bool paintDebugTexture{ false };   // [v49h49z] Blood.bPaintDebugTexture: the painted blood (horizontal + sagittal) shows a UV test card instead
		bool noCsTranslucency{ true };   // [v49h49z] Blood.bNoCsTranslucency: every mesh of this mod opts out of Community Shaders' Extended Translucency (AnisotropicAlphaMaterial = 0)
		std::string skinBloodPaintModel{ "BodySplitFramework\\Cap\\BSF_SkinBloodPaintTpl.nif" };
		float skinBloodPaintLength{ 7.0f };  // Blood.fSkinBloodPaintLength (u) from the cut line into the half
		float skinBloodPaintLift{ 0.06f };   // [12/01 14:05] Blood.fSkinBloodPaintLift (u) off the skin (the alpha-tested copy lost the depth test at 0)
		std::vector<std::string> bodyTextureKeys{ "body" };
		// [12/05 v43f] user 22:11: the Erin race's body wears textures\actors\Erin\femalebody.dds - outside actors\character it was
		// never taken for skin (log 21:52-21:55: every Erin sagittal half 'painted skin blood x0', left half 'fit: skipped (0 body
		// points)'). Blood.sSkinTextureRoots: diffuse folders whose body textures count as skin (any one of them).
		std::vector<std::string> skinTextureRoots{ "actors\\character", "actors\\erin" };
		// [+] PDAGX Blood Fluid (if installed): both cut surfaces bleed real fluid blood, and PDAGX lays floor
		// blood where it lands - so BOTH halves get their own pool. Uses PDAGX's public mod event only.
		bool pdagxBleed{ true };
		float pdagxBleedSeconds{ 0.0f };  // 0 = PDAGX's own setting
		std::string pdagxBleedEvent{ "PDAGX_Bleed_Body" };  // a shape is "skin" when its diffuse path contains actors\character and one of these

		// [Physics]
		// Ragdoll bodies under this bone belong to the upper half (skeleton: COM=pelvis, Spine, Spine1, Spine2, Neck, Head,
		// arms, legs). Spine1 sits on the cut, so it goes with the upper half - never collides twice.
		std::string upperRagdollRoot{ "NPC Spine1 [Spn1]" };
		bool disableHiddenCollision{ true };
		bool inheritMomentum{ true };  // [+] the lower half keeps the hit's momentum (it is spawned at rest)
		// hidden remnant this many times lighter. 1000 made the joints twist; 20 blew up in 2 of 6 arena runs (flight recorder
		// 16:59:45: hidden pelvis/thigh at 15000-36000 u/s dragging the visible upper half into the air) - constraint chains
		// with a wide mass range do not converge (Havok "mass ratio convergence problem"; Unity: 10x already jitters) -> 4
		float hiddenMassDivisor{ 1.0f };  // [fix 19:20] 1 = original mass: ApplyHavokImpulse (EBT spasm) hits EVERY body, a /4 body jumps 4x
		float hiddenDamping{ -1.0f };     // [v0.7] -1 = original damping (a normal corpse part). Old: 2.0 (weightless remnant bled energy)
		// [fix] hidden bodies faster than this (u/s) get the visible half's velocity; 0 = always (every frame).
		// Enhanced Blood Textures "spasm" (zbloodnpc.pex: ApplyHavokImpulse(+-0.3,+-0.3,0.8..1, Spasm) on the dead victim,
		// up to 7x7 times) kicks EVERY ragdoll body - also the weightless hidden ones, which then dragged the upper half up.
		// [12/02 v32e] Physics.bHiddenGhostAtRest ...: once a half lies still (visible bodies < fHiddenGhostSpeed u/s for fHiddenGhostStill s,
		// not before fHiddenGhostMinAge s) its hidden remnant collides with nothing, loses gravity and is damped (fHiddenGhostDamping)
		bool hiddenKeyframe{ true };   // [12/02 v32f] Physics.bHiddenKeyframe: the hidden remnant follows the cut's visible body rigidly
		// [v32k] test 10: the keyframed remnant at full mass + the joint at the cut fed each other (upper half to z 1096, 700-1450 u/s)
		float hiddenKeyframeMassDivisor{ 50.0f };  // Physics.fHiddenKeyframeMassDivisor: remnant this many times lighter while keyframed
		float keyframeRunawayUp{ 350.0f };          // Physics.fKeyframeRunawayUp: anchor rising faster (u/s) ...
		float keyframeRunawaySeconds{ 0.15f };      // Physics.fKeyframeRunawaySeconds: ... this long -> keyframe off for that half
		// [v32p] user 22:32 (dragged the upper half: it flew about on its own and stuck in a wall). Log 22:21-22:28 split #2: the upper
		// half's keyframed hidden remnant stayed 41-52 u from its target for 7 minutes (lower half 2.2-2.6 u, split #1 2.5-8.4 u) -
		// the remnant pulled against the visible body the whole time, the grab added the rest.
		float keyframeGapGuard{ 25.0f };            // Physics.fKeyframeGapGuard (u): remnant further than this from its target ...
		float keyframeGapSeconds{ 1.0f };           // Physics.fKeyframeGapSeconds: ... this long -> keyframe off for that half (0 = off)
		bool  keyframeOffWhenGrabbed{ true };       // Physics.bKeyframeOffWhenGrabbed: the player grabs a half -> its keyframe off for good
		// [12/02 v32r] user 23:12 (video 23:00: the upper half flew about by itself). The velocity-driven remnant is a motor on the visible
		// half (SceneUtil.h RagdollBackup::keyPassive). Passive remnant = light, non-colliding, gravity-free, damped, velocity never written.
		bool  keyframePassive{ true };              // Physics.bKeyframePassive
		float keyframePassiveDamping{ 4.0f };       // Physics.fKeyframePassiveDamping: the remnant's linear / angular damping
		// [+] drift guard: the visible body at the cut keeps sliding sideways faster than fKeyframeDriftSpeed (u/s) for fKeyframeDriftSeconds,
		// not before fKeyframeDriftAfter s -> that half drops the keyframe (the normal hidden remnant that settled the 23:00 run in 2 s)
		float keyframeDriftSpeed{ 150.0f };         // Physics.fKeyframeDriftSpeed (0 = guard off; the travel is still logged)
		float keyframeDriftSeconds{ 2.0f };         // Physics.fKeyframeDriftSeconds
		float keyframeDriftAfter{ 6.0f };           // Physics.fKeyframeDriftAfter
		bool hiddenGhostAtRest{ false };
		float hiddenGhostSpeed{ 12.0f };
		float hiddenGhostStill{ 1.0f };
		float hiddenGhostMinAge{ 2.5f };
		float hiddenGhostDamping{ 4.0f };
		float hiddenMaxSpeed{ 300.0f };  // [fix 20:30] runaway clamp only (0 = follow every frame: froze the hidden pelvis -> torso stood upright)
		bool scaleKicks{ false };
		float maxSpasmUpSpeed{ 250.0f };  // [fix 18:45] u/s a split half may rise right after an outside impulse (0 = no limit)  // [fix] outside impulses on the upper half (EBT spasm) at whole-corpse strength
		int jointMode{ 0 };              // 0 = joint stays + light ghost remnant (stable), 1 = cut once, 2 = cut + re-cut (experimental)
		bool requireSever{ true };       // jointMode 1/2: no joint could be cut -> the split is undone
		bool halvesCollide{ true };      // the halves collide with each other (they can never lie inside each other)
		float guardSeconds{ 8.0f };      // re-check the physics split this long (some engine code resets layers)
		float separationSpeed{ 90.0f };  // game units/s the halves drift apart along the spine at the cut
		// [v0.7 11/27] hidden remnant = an invisible but real corpse part: collides with the world only (static/terrain - never
		// actors, weapons, projectiles, the other half), keeps its gravity and damping. Before (layer 15 NonCollidable, gravity 0)
		// it sank through the floor (pose CSV: hidden pelvis -9..-15, calves -45..-52) and the joints propped the visible
		// torso upright on that invisible pedestal (head 32-44 above the floor instead of 10-15).
		int hiddenLayer{ -1 };          // Physics.iHiddenLayer: -1 = auto (picked from the game's collision matrix), 15 = old (no collision)
		float hiddenGravity{ 1.0f };    // Physics.fHiddenGravity: x original gravity factor (old: 0)
		// [v0.7] cut impulse (Dismembering Framework style: HitData.hitDirection * weapon strength) on the bodies AT the cut only
		// [+ 11/29 23:25 user test] extra impulse that pushes the two halves APART (upper along the blow, lower against it, near-cut
		// bodies only - same mechanism as the cut impulse, stronger). Runtime only (tester menu), 0 = off. User: on some NPCs the
		// halves lay too close together -> the bowel was pinched between them / did not spill.
		float testSepBoost{ 0.0f };
		// [+ 11/30 12:20 user: upper half often lands on top of the lower half] flight CSV #12-#14: the cut impulse pushes BOTH
		// halves the same way (upper 100 %, lower 60 %) and fSeparationSpeed runs along the spine (vertical on a standing body:
		// upper up, lower down); ground friction stops every body within 0.15-0.6 s, so the halves ended up ~20-35 u apart
		// horizontally = on top of each other. Death-animation mods (Underdog / Random / Female Death Animation replace
		// deathanimationa.hkx) collapse the body in place before the split, so there is no sideways momentum to inherit either.
		float apartSpeed{ 220.0f };        // Physics.fApartSpeed: u/s, whole visible half, horizontal, upper +dir / lower -dir (0 = off)
		float apartLowerScale{ 0.7f };     // Physics.fApartLowerScale: share for the lower half (heavier, stands on its feet)
		float apartMinGap{ 40.0f };        // Physics.fApartMinGap: u, horizontal distance between the two halves' centres of mass
		float apartNudge{ 140.0f };        // Physics.fApartNudge: u/s per nudge while the halves are closer than fApartMinGap
		int apartMaxNudges{ 8 };           // Physics.iApartMaxNudges
		float apartWatchSeconds{ 1.5f };   // Physics.fApartWatchSeconds: nudges only while the halves are still falling / sliding
		float apartMaxGap{ 90.0f };        // Physics.fApartMaxGap: u, farther apart than this while still sliding apart -> braked (12:48 test: 466 u)
		// [12/03 v33q] user 18:25: "in the real game the lower half hardly ever stands - the killing hit pushes it over. So the hit
		// has to knock the character down for certain, yet not so hard that it looks wrong" + "from now on the lying state is the
		// baseline". Logs v33l..v33p: 9 splits whose lower half stood with its opening up - the bowel never came to rest; 5 that
		// lay - it slept in 4. After the cut impulse the lower half's opening is watched; while it still points up and the half
		// is not already falling, its cut end is tipped over along the blow - gently first, a little more each time.
		// [12/04 v33w] hit physics (Splitter.cpp "hit physics"): the blow as one impulse at its real point; each piece answers as
		// a rigid body. With it on, the hand-made turns below (bLayLower, bLayAtCut) are off by default.
		bool  hitPhysics{ true };        // Physics.bHitPhysics
		bool  usePrecision{ true };      // Physics.bUsePrecision: Precision's post-hit callback as the feed (contact point + weapon velocity)
		float hitMaxLever{ 45.0f };      // Physics.fHitMaxLever: u, the blow counts at most this far from a piece's centre of mass
		float hitMaxSpin{ 6.0f };        // Physics.fHitMaxSpin: rad/s limit of the turn a blow gives a piece
		float hitMaxSpeed{ 450.0f };     // Physics.fHitMaxSpeed: u/s limit of the change of any one body
		float hitDownMult{ 0.5f };       // Physics.fHitDownMult: share of a blow's downward part that counts
		// [12/04 v33y] the blow counts on each piece's long axis (no spin about that axis), and its point rides on the
		// ragdoll bone nearest to the contact instead of the anchor bone (SceneUtil.h ApplyRigidImpulse a_lever 2)
		bool  hitAxisLever{ true };      // Physics.bHitAxisLever
		bool  hitNearestBone{ true };    // Physics.bHitNearestBone
		// [12/04 v33z] the blow as momentum (user 08:13: "a real physical collision for melee weapons").
		//   J = (fBlowArmMass + fBlowWeaponShare x weapon weight x fBlowKgPerWeight) x blade speed at the contact x fBlowStrength
		//   - blade speed: Precision's contact velocity (the weapon collider's point velocity; its source: ContactListener.cpp).
		//     Below fBlowMinSpeed it is not a blade speed (Precision falls back to the attacker's own body velocity when the
		//     weapon body reports none - game 07:56: 17-212 u/s, flat, exactly attacker -> victim) -> fBlowDefaultSpeed.
		//     Default 986 u/s = 14.09 m/s, the fastest longsword point velocity measured with inertial sensors (Merkert 2019,
		//     Univ. Bielefeld); this mod list's power attacks measured 1039 / 1246 / 1719 u/s (games 03:28, 07:53, 03:42).
		//   - arm: 2.9 kg, the effective mass of a punch (Walilko, Viano, Bir 2005, Br J Sports Med 39:710).
		//   - weapon: about half a sword's mass acts in the impact (ARMA, "Fight-Book Clues to Quality and Build"); a weight
		//     unit is read as a pound (0.45 kg) - an assumption, the game defines no unit.
		//   (1 - fBlowCutShare) of J acts on the whole body at the contact (every split death, real or forced), fBlowCutShare
		//   when the body parts: half on each cut face. The sum is J - no speed is handed out per half any more.
		bool  blowMomentum{ true };      // Physics.bBlowMomentum (0 = the budgets before: fCutKickSpeed x listed mass, fDeathPushSpeed)
		float blowArmMass{ 2.9f };       // Physics.fBlowArmMass (kg)
		float blowWeaponShare{ 0.5f };   // Physics.fBlowWeaponShare
		float blowKgPerWeight{ 0.45f };  // Physics.fBlowKgPerWeight
		float blowDefaultSpeed{ 986.0f };  // Physics.fBlowDefaultSpeed (u/s)
		float blowMinSpeed{ 400.0f };    // Physics.fBlowMinSpeed (u/s)
		float blowMaxSpeed{ 2000.0f };   // Physics.fBlowMaxSpeed (u/s)
		float blowCutShare{ 0.5f };      // Physics.fBlowCutShare
		float blowStrength{ 1.0f };      // Physics.fBlowStrength (1 = the estimate above)
		// [user 08:13] bows, crossbows and magic do not split a body (no physical ground for it) - kept as options for later
		bool  splitRanged{ false };      // Trigger.bSplitRanged
		bool  splitMagic{ false };       // Trigger.bSplitMagic
		// forced kills only (tester): the push on the whole body at its death. A real kill is pushed by the game itself; what that
		// push is gets logged at every cut ("[HitPhys] ... at the cut: ... moving") - this value is to be set from those numbers.
		float deathPushSpeed{ 150.0f };  // Physics.fDeathPushSpeed (u/s x whole-body mass; 0 = none)
		// [v49h48o] user 12/17 05:31: the death animation mods (Random Death Animation 100AnimDeath.esp + Underdog / Female Death
		// Animation, OAR / DAR) -> Physics.bRagdollDeaths: every NPC death (not the player) takes the game's own Ragdoll death idle;
		// Physics.bRagdollDeathPush: a melee kill that is not split pushes the body along the blow (the split deaths' blow momentum)
		// [v49h48p] user 12/17 06:16: default OFF - arena run 05:54 (on): all 3 split halves slid ~4000 u and a midline half kept
		// crawling for minutes; run 06:01 (off): 6 splits 0-10 u. Physics.bRagWatch logs what a dead actor's graph is told / does
		bool  ragdollDeaths{ false };
		bool  ragdollDeathPush{ true };
		bool  ragWatch{ true };          // Physics.bRagWatch: [RagWatch] per dead NPC - graph events in / out, 3D, ragdoll / knock state, idle
		bool  cutGivenAwayLog{ true };   // [v49h48r] Debug.bCutGivenAwayLog: per cut shape, the triangles on its side dropped anyway + their bones (log only)
		bool  skipDeathAnim{ true };     // Physics.bSkipDeathAnim: a death that is split goes straight to its ragdoll (choice A, user 03:11)
		bool  layLower{ false };         // Physics.bLayLower ([12/04 v33w] default off: replaced by the hit physics)
		float layFirst{ 1.0f };          // Physics.fLayFirst: s after the split before the first look (the hit's own fall happens first)
		float layInterval{ 0.6f };       // Physics.fLayInterval: s between looks
		float layAngle{ 65.0f };         // Physics.fLayAngle: deg between the opening and straight up from which the half counts as lying
		float laySpeed{ 110.0f };        // Physics.fLaySpeed: u/s given to the cut end by the first tip (game 18:11: 150 u/s + 5 rad/s laid it in one push)
		float laySpin{ 3.5f };           // Physics.fLaySpin: rad/s of the first tip
		float layGrow{ 1.3f };           // Physics.fLayGrow: each further tip is this much stronger
		float layMaxSpeed{ 220.0f };     // Physics.fLayMaxSpeed: no tip is stronger than this (spin is capped at 6.5 rad/s)
		int   layMaxPushes{ 2 };         // Physics.iLayMaxPushes ([12/04 v33v] 5 -> 2: a half that sits flat is not rocked five times)
		// [12/04 v33v] game 21:38-21:46 (v33u): the whole-half turn 1.6 s after the split laid the lower half down while it was
		// still on its knees (wolf: pelvis 24-29 u above its feet, 28 -> 99 deg with one turn) and did nothing once it sat flat
		// between its legs (guard sword: pelvis 11-13 u above its feet, 21 -> 38 deg after five turns). At the split frame itself
		// the half still stands ([Apart] lower centre z 32-43 in five splits) and the cut impulse moved only its pelvis + spine
		// stub - the legs stayed and folded under it. Physics.bLayAtCut: at the cut the standing lower half falls like a pole
		// about its feet along the blow - the pelvis keeps the cut impulse's speed (nothing is added to it), thighs / calves /
		// feet get the share of their height above the feet, all with the same spin (pelvis speed / pelvis height).
		bool  layAtCut{ false };         // Physics.bLayAtCut ([12/04 v33w] default off: replaced by the hit physics)
		float layCutMinHeight{ 40.0f };  // Physics.fLayCutMinHeight: u the pelvis must be above the half's lowest leg bone to count as standing
		float layCutMaxSpin{ 4.5f };     // Physics.fLayCutMaxSpin: rad/s cap of that fall (211 u/s at a 66 u high pelvis = 3.2)
		bool cutKick{ true };
		float cutKickSpeed{ 260.0f };       // u/s given to the near-cut bodies of the upper half (one-handed sword, normal attack)
		float cutKickLowerScale{ 0.6f };    // lower half gets this share (it stands on its feet, heavier)
		float cutKickPowerMult{ 1.35f };    // power attack
		float cutKickLift{ 0.15f };         // upward part (x speed) so the half does not drag on the floor
		float cutKickMaxSpin{ 9.0f };       // rad/s: visible bodies of both halves are kept below this for fCutKickSpinSeconds (0 = off)
		float cutKickSpinSeconds{ 0.6f };
		float launchMaxSpeed{ 700.0f };     // [v0.8] Physics.fLaunchMaxSpeed: u/s cap for the visible bodies of both halves (0 = off)
		float launchGuardSeconds{ 1.5f };   // Physics.fLaunchGuardSeconds
		std::string cutKickUpper{ "NPC Spine1 [Spn1]:0.6,NPC Spine2 [Spn2]:0.4" };  // body:weight - only bodies next to the cut
		std::string cutKickLower{ "NPC Spine [Spn0]:0.5,NPC Pelvis [Pelv]:0.5" };
		float cutKickMult[7]{ 1.0f, 1.0f, 1.1f, 1.2f, 1.2f, 1.35f, 0.85f };  // other, 1h sword, 1h axe, mace, 2h sword, 2h axe/hammer, dagger

		// [Copy]
		bool copyPose{ true };
		// [v49h48n] Copy.bPoseSkipPhysicsBones: CopyPose leaves the bones a bone-physics mod (CBPC) moves on their own (scrotum, SOS
		// Genitals01-06, breasts, butt, belly, thighs, labia...) at the copy's own rest pose - see SceneUtil::CopyPose
		bool poseSkipPhysicsBones{ true };
		// [11/30 23:30] belly inflation (FILL HER UP / Soul Gem Oven 4) - see Inflation.h
		bool mirrorBodyMorphs{ true };     // Inflation.bMirrorBodyMorphs: every RaceMenu body morph victim -> lower copy, kept in step
		float morphSyncInterval{ 0.5f };   // Inflation.fMorphSyncInterval (s): how often the victim's morphs are compared
		float morphMinGap{ 1.0f };         // Inflation.fMorphMinGap (s): at most one copy rebuild per this many seconds
		// [+ 12/01 14:35] belly governor (user 14:29: "instead of moving the cut, calm the belly on the upper half, or cap how far the
		// belly inflates"). Our own RaceMenu morph key (Inflation::kGovKey) adds a negative amount to each belly morph - FHU / SGO4 keep
		// their own values untouched; NPC Belly node scale is scaled back directly. See Inflation::GovernBelly.
		bool upperBellyCalm{ true };        // Inflation.bUpperBellyCalm: the upper half (victim) of a split keeps only part of its belly
		float upperBellyKeep{ 0.0f };       // Inflation.fUpperBellyKeep: share of the belly the upper half keeps (0 flat .. 1 unchanged)
		float bellyMorphCap{ 0.0f };        // Inflation.fBellyMorphCap: cap of each belly morph total (all keys), 0 = no cap
		float bellyNodeScaleCap{ 0.0f };    // Inflation.fBellyNodeScaleCap: cap of the NPC Belly node scale, 0 = no cap
		bool bellyCapAlways{ false };       // Inflation.bBellyCapAlways: the caps also hold on living actors near the player, not only split halves (v43n: off - the stand-alone BellyInflationCap mod does it)
		std::string bellyMorphNames;        // Inflation.sBellyMorphNames: comma list, empty = every morph whose name has "Belly" or "Pregnan"
		std::string bellyIgnoreKeys{ "OBody,RaceMenu,BodyGen" };  // Inflation.sBellyIgnoreKeys: morph keys (body shape, not inflation) left alone - part of the key, any case
		// [+ v43m 12/06 01:19] user: FILL HER UP + Soul Gem Oven both at max -> the belly far too big; stop it at a set size - Soul Gem
		// Oven's max-level belly, or a value of one's own. Only our key (Inflation::kGovKey) is written; see Inflation::MorphCap.
		int bellyCapMode{ 0 };              // Inflation.iBellyCapMode: 0 off (v43n: the stand-alone BellyInflationCap mod), 1 = SGO4's max-level belly (its JSON) x fBellyCapScale, 2 = fBellyMorphCap
		float bellyCapScale{ 1.0f };        // Inflation.fBellyCapScale: mode 1 - share of SGO4's max-level belly allowed (1 = exactly it)
		float bellyCapFallback{ 1.0f };     // Inflation.fBellyCapFallback: mode 1 without SGO4 / its JSON unreadable
		float bellyCapSoft{ 0.0f };         // Inflation.fBellyCapSoftness: 0 = hard stop at the cap; 0.2 = eases in from 80% of it
		float bellyCapInterval{ 0.25f };    // Inflation.fBellyCapInterval (s): how often living actors are checked
		bool bellyCapPlayer{ true };        // Inflation.bBellyCapPlayer
		bool bellyCapNPC{ true };           // Inflation.bBellyCapNPC
		bool bellyCapUterus{ true };        // Inflation.bBellyCapUterus: our cut uterus grows only as far as the capped belly
		// [12/01 23:20] user 23:07: fill the gap round the contracted uterus (ideas 1 + 2)
		float bellyFollowUterus{ 0.0f };    // [v43i] user 12/06 00:12: the lower half keeps its belly (0) - Inflation.fBellyFollowUterus: share of the uterus' contraction the lower half's belly falls with (0 = off)
		float bowelSettle{ 0.0f };   // [12/02 08:10] 0: the uterus gives way instead (was 260)        // Hollow.fBowelSettle (u/s2): loops still inside the lower half sink onto the contracted uterus (0 = off)
		bool bowelUterusContact{ false };   // [12/02 08:10] off: pushed out of the uterus the loops went through the skin (user 07:47)    // Hollow.bBowelUterusContact: loops lie on the opened uterus instead of passing through it
		// [12/01 23:50] user 23:41/23:46: the belly falls as the contents leave (as if FHU / SGO4 emptied), the uterus follows the belly
		bool uterusFollowWall{ true };      // Inflation.bUterusFollowWall: no recoil of its own, pressed into the belly at every re-cut
		float uterusExpelRate{ 600.0f };    // Inflation.fUterusExpelRate (mL/s): contents pressed out of the opened uterus
		float uterusFollowWaveMul{ 0.3f };  // Inflation.fUterusFollowWaveMul: the contraction waves that are left (share)
		// [12/02 08:10] user 07:44 (the belly fell in ~5 s): one 0.1 step of the lower belly per this many seconds at most (0 = no pace)
		float bellyFollowStepGap{ 1.2f };   // Inflation.fBellyFollowStepGap
		// [12/02 08:10] user 07:47: the uterus gives way to the bowel (design compromise) - pressed in, its surface is moulded round the
		// loops still inside the half (live rope at a re-cut, the bowel's rest bones at the first cut), so the two never overlap and the
		// loops are no longer pushed into the skin by it
		bool uterusYieldBowel{ true };      // Hollow.bUterusYieldBowel
		float uterusYieldGap{ 0.8f };       // Hollow.fUterusYieldGap (u): room kept between a loop and the uterus' surface
		float uterusYieldSoft{ 2.5f };      // Hollow.fUterusYieldSoft (u): width of the rounded edge of each dent
		float uterusYieldMinScale{ 0.45f }; // Hollow.fUterusYieldMinScale: the uterus never dents below this share of its pressed radius
		float uterusYieldFirstDepth{ 10.0f }; // Hollow.fUterusYieldFirstDepth (u): first cut - only rest bones this deep stay inside (the rest spill)
		// [12/02 08:20] game 08:05 (scenario 2, 41-92 loops inside): uncapped the uterus fell back up to 12.5 u, to x0.45, off the cut
		// plane - not opened, no contents surface, the belly governor lost the fill and blew the belly up again. "A little": capped, and
		// the band under the opening is kept so it still opens; the loops still inside it go out through the opening instead
		float uterusYieldMax{ 3.0f };       // Hollow.fUterusYieldMax (u): the most a vertex is pulled in
		float uterusYieldRimKeep{ 4.0f };   // Hollow.fUterusYieldRimKeep (u): no yield this close under the cut plane (full from 2x deeper)
		bool bowelUterusEvac{ true };       // Hollow.bBowelUterusEvac: loops inside the opened uterus are pushed out through the opening (not to the skin)
		float bowelUterusEvacAcc{ 420.0f }; // Hollow.fBowelUterusEvacAcc (u/s2)
		// [12/02 v32e] user 10:13 (bowel in both halves): a design compromise in the lower half - the grown uterus keeps to the front of a
		// line fBowelLaneRoom in front of the cavity's back wall (body space, the 3BA cavity table), the loops still inside keep behind it
		// and are pressed up out of the opening (fBowelLaneOutAcc, small intestine; colon x0.35) - the gravid uterus displaces the bowel
		// up and aside (Springer 'Maternal Anatomical and Physiological Adaption to Pregnancy'; 3rd-trimester MRI: lateral / superior)
		bool bowelUterusLane{ true };
		float bowelLaneRoom{ 5.4f };
		float bowelLaneOutAcc{ 220.0f };
		// [12/05 v37] user 14:00 (loops wriggle too much - "make them a string with no force"). Log 13:41-13:59: 7/7 upper ropes settled
		// (p95 < 10 u/s, asleep in 10-30 s), 5/7 lower ropes kept wriggling with the body perfectly still (FF00272B: 270 s, p95 up to 208 u/s)
		// - only the lower half has the lane. Twin (tools/rope_twin_v37.cpp, 6 seeds x 3 tilts): lane wall + lasting lane / evac pushes
		// = wriggling 164-240 of 240 s; tethers + LRA + ileocaecal edge removed (the "spring" idea) = still 120-240 s; lane wall off +
		// pushes ending with the spill = 0-1 of 240 s. A lasting push switched by where the loop is (inside / in the uterus) and a lane
		// that holds less room than the bowel needs are energy pumps: in a cup the loops are pushed up, fall back, are pushed again.
		bool bowelLaneWall{ false };        // [v37] Hollow.bBowelLaneWall: the loops kept behind the lane line (0 = whole cavity; the uterus still keeps to the front)
		bool bowelPushSpillOnly{ true };    // [v37] Hollow.bBowelPushSpillOnly: lane / uterus pushes fade out with the spill (fBowelLowerPressEnd) - after it gravity only
		// [12/05 v39] user 14:51: the spilled loops must hang limp, not keep wriggling. Fight meter 14:41-14:42 (body still): the
		// ileocaecal junction stuck at the rim (BSF_SI_138 on the cut face, its tether pulling it into the body, the caecum hanging
		// outside the skin: edges <-> wall 0.15, edges <-> tethers 0.13 u per node per substep, 98 % cancelling), gut-length limits
		// measured over the rim, and boundary pushes made into speed (edges <-> contacts 0.01-0.04, contacts <-> cavity up to 0.14).
		bool bowelMesReleaseOut{ true };    // [v39] Hollow.bBowelMesReleaseOut: a loop that came out of the half is no longer held by its mesentery
		bool bowelLraStraight{ true };      // [v39] Hollow.bBowelLraStraight: gut-length limits as straight lines (always met when every segment is at its length)
		bool bowelInelastic{ true };        // [v39] Hollow.bBowelInelastic: walls / contacts / floor make no speed away from themselves (restitution 0)
		bool bowelTetherYield{ true };      // [v43l] Hollow.bBowelTetherYield: mesentery / long-range limits never pull a loop back into a boundary that just pushed it (needs bBowelInelastic)
		bool bowelEdgeYield{ false };       // [v43o, off v43p: game 12/06 10:46 stretch now x1.13-1.19 at +10 s (v39 x1.00-1.07), 220 u/s] [v43o] Hollow.bBowelEdgeYield: gut segments (edges / bends) never pull a loop back into a wall / loop that just pushed it - the other end takes it
		float bowelEdgeYieldStretch{ 1.15f };   // [v43o] Hollow.fBowelEdgeYieldStretch: beyond this stretch of a segment the segment wins again (no gaps)
		// [12/05 v40] guards inside DF / Next-Gen Decapitations (ModGuards.cpp, in memory only): no dismemberment / decapitation of a half
		// of a midline split, no Next-Gen decapitation of a split copy
		bool guardDF{ true };      // Compat.bGuardDF
		bool guardNGD{ true };     // Compat.bGuardNGD
		bool ngdKeepHalfOnFloor{ true };   // [v40c] Compat.bNgdKeepHalfOnFloor: Next-Gen on a split half - give back the floor layer of every body it moved except head / neck
		bool torsoFitV40{ true };  // Sagittal.bTorsoFitSmooth: [v40] continuous, smoothed row fit of the trunk section (0 = v36 binned fit)
		bool bowelFloorWins{ true };  // Hollow.bBowelFloorWins: [v40] at the ground the floor decides - the cut's walls never push a loop into it
		float bowelSkinRadiusSI{ 1.45f };  // [v32l] Hollow.fBowelSkinRadiusSI: drawn tube radius kept outside the skin (NIF p90 1.40)
		float bowelSkinRadiusLI{ 2.75f };  // [v32l] Hollow.fBowelSkinRadiusLI (NIF p99 2.71)
		bool  bowelCupDrape{ true };       // [v32m] Hollow.bBowelCupDrape: a half standing like a cup keeps its overflow draped over the rim
		float bowelCupUpright{ 0.6f };     // [v32m] Hollow.fBowelCupUpright: opening direction's up component counted as 'standing' (0.6 = within 53 deg)
		float bowelCupDrapeDepth{ 4.0f };  // [v32m] Hollow.fBowelCupDrapeDepth (u): how far an outside loop may hang below the rim
		// [12/03 v32s] user 04:06 (photo, lower half on its side, opening up 0.78): the overflow piled beside the cut 'as if against a glass wall,
		// parallel to the cut face' instead of falling. Log 23:25 split #2: lowest loop outside the rim z 15.8 = 10.9 u from the rim (the leash
		// length 10), floor 6.9, mesentery / gut-length not taut -> the leash held it. The leash was a sphere around the rim edge, and the
		// cup also lifted loops back along the half's own axis - both pull toward the cut plane, not against gravity.
		// Gravity drape: the leash only limits the SIDEWAYS (world horizontal) distance from the rim edge; downward a loop hangs freely
		// (gravity / floor decide), the axis lifts are off. The loops still lie over the rim (the drape) and hang straight down from it.
		bool  bowelCupDrapeGravity{ true };   // Hollow.bBowelCupDrapeGravity (0 = v32m-q leash)
		float bowelCupDrapeReach{ 10.0f };    // Hollow.fBowelCupDrapeReach (u): sideways distance from the nearest rim point
		// [v32s b] user 04:41 (photo, standing lower half: the overflow sticks out sideways at the rim's height instead of hanging down over
		// it). Code: the v9c 'wound edge' hold cancels motion INTO the half within the opening band (2 u above .. 3 u below the cut plane)
		// for EVERY node - also loops beside the rim, outside the opening. A loop falling past the rim on the outside moves 'into the half'
		// along the axis -> held: a shelf at the cut plane, unbounded sideways (log 04:35: outside loops at most 2.0 u below the rim).
		// The hold is meant for the opening (the siphon back into the half): only nodes inside the rim's footprint are held now.
		bool  bowelHoldFootprintOnly{ true }; // Hollow.bBowelHoldFootprintOnly (0 = every node, as before)
		float bowelHoldAbove{ 0.0f };         // [v32s d] Hollow.fBowelHoldAbove (u): the opening-band hold reaches this far above the cut plane (2 = as before)
		bool  bowelOneBoundary{ true };       // [v33b] Hollow.bBowelOneBoundary: the measured wall alone where it exists (0 = cavity table everywhere too)
		bool  bowelContactGraphSkip{ true };  // [v33c] Hollow.bBowelContactGraphSkip: no contact between nodes within 2 edges (incl. the ileocaecal edge)
		bool  bowelCutFaceSolid{ true };      // [v33d] Hollow.bBowelCutFaceSolid: the flesh band of the cut is a surface loops rest on (0 = midpoint rule)
		bool  bowelTetherOverRim{ true };     // [v33e] Hollow.bBowelTetherOverRim: an outside loop's mesentery / gut length runs over the rim (0 = straight line)
		bool  bowelSkinProbe{ false };   // [v34b] diagnostics (measures and logs pokes; the skin wall itself is bBowelSkinWall): off by default
		bool  bowelSkinWall{ true };          // [v33h] Hollow.bBowelSkinWall: inside loops below the opening band stay inside the half's real (CPU-skinned) skin
		float bowelSkinWallDepth{ 4.0f };
		bool  bowelSkinWallOut{ true };
		int   bowelSkinWallAnchorHops{ 3 };   // [v33j] Hollow.iBowelSkinWallAnchorHops: loops this many edges from an anchor (rectum to the anus) keep the rings only       // [v33i] Hollow.bBowelSkinWallOut: outside loops below the cut plane stay on the real skin     // [v33h] Hollow.fBowelSkinWallDepth: from this depth below the opening (u)         // [+ v33g] Hollow.bBowelSkinProbe: log the drawn bowel tubes against the half's real (CPU-skinned) skin
		bool  bowelRoundRim{ true };          // [v33g] Hollow.bBowelRoundRim: above the cut plane a loop keeps its radius from the cut face and its edges (rounded rim, no step at the plane)
		bool  bowelFightMeter{ false };  /* [v34b] diagnostics: off by default (measuring costs frame time) */        // [v33a] Hollow.bBowelFightMeter: log which constraints fight while the body is still
		float bowelSpillTouchDamp{ 0.98f };   // [v32s c] Hollow.fBowelSpillTouchDamp: speed kept per substep by a spilled loop touching others (0.5 = as before)
		// [v32o] user 16:34 (video: loops wriggle on their own long after they spilled): once spilled the organs lie still and move only
		// when the body is moved from outside (picked up / knocked over). Log 16:17-16:18: body still (moved 0.00 u, wakes 0) yet the
		// ropes stayed AWAKE 40-55 s, p95 up to 161 u/s, fastest node at the 220 u/s clamp - the island / stall sleeps never came
		// because both need the rope unstretched (x1.10 / x1.15) and it lay at x1.06-1.24 (constraints pulling against each other).
		bool  bowelRestFreeze{ true };     // Hollow.bBowelRestFreeze: freeze a rope whose body lies still (no stretch / speed condition)
		float bowelRestAfter{ 8.0f };      // Hollow.fBowelRestAfter (s): not before this age (the spill: push to 3-4 s, pressure to 8 s)
		float bowelRestStill{ 1.0f };      // Hollow.fBowelRestStill (s): body bone still (rigid-carry range, <= 0.6 u / 1.5 deg a tick)
		float bowelRestMove{ 0.2f };       // [v32p] Hollow.fBowelRestMove (u a tick): body this still counts for the freeze (22:28 a slow drag at
		// [v34r] user 21:02 (own test): the loops 'stay stiff, then follow ~0.7 s late after a harder move'. Code: every tick the body moved
		// <= 0.6 u and <= 1.5 deg (36 u/s, 90 deg/s at 60 fps = every slow drag) carried ALL free loops rigidly with it (v8 jitter carry),
		// above that 85 % of the translation (no rotation) was teleported into them; an asleep rope only woke on > 0.6 u in ONE tick.
		bool  bowelSpillFree{ true };       // Hollow.bBowelSpillFree: loops OUTSIDE the half (beyond the cut / outside the skin) get no rigid carry
		float bowelSpillCarryMove{ 0.15f }; // Hollow.fBowelSpillCarryMove (u a tick): outside loops still fully carried up to this (corpse jitter,
		float bowelSpillCarryTurn{ 0.3f };  //   twin: 0.15 u / 0.3 deg), fading to none at 0.6 u / 1.5 deg / Hollow.fBowelSpillCarryTurn (deg)
		float bowelSpillFreeAfter{ 4.0f };  // Hollow.fBowelSpillFreeAfter (s): not during the split's own spill (falling halves, see OrganChain)
		float bowelWakeNet{ 1.0f };         // Hollow.fBowelWakeNet (u): an asleep rope wakes once its body is this far from where it fell asleep
		float bowelWakeNetTurn{ 3.0f };     // Hollow.fBowelWakeNetTurn (deg): ... or turned this much (slow drags never passed the per-tick test)
		// [12/05 v35a] sagittal split (left / right halves down the midline, like an anatomical model)
		float sagittalChance{ 0.0f };      // Sagittal.fChance: share of splits that cut down the midline (0..1; the tester can force it)
		// [v49h24 12/10 18:49] user: a helmet cut down the middle does not stay on the head - on a midline split the victim's headgear
		// (helmet / hood / hat / circlet) is taken off and dropped at the head before the cut, so it falls to the ground
		bool  sagDropHelmet{ true };       // Sagittal.bDropHelmet
		float sagHelmetDropLift{ 6.0f };   // Sagittal.fHelmetDropLift (u): above the head node, so it does not start inside the head
		float sagHelmetDropSide{ 3.0f };   // Sagittal.fHelmetDropSide (u): sideways, off the cut line (two pieces go to both sides)
		bool  sagittalHead{ true };        // Sagittal.bHead: the head section mesh (BodyParts3D, real anatomy) on each half
		std::string sagittalHeadModelF{ "BodySplitFramework\\Sagittal\\BSF_SagHeadF_{side}.nif" };   // Sagittal.sHeadModelF ({side} = XNeg / XPos)
		std::string sagittalHeadModelM{ "BodySplitFramework\\Sagittal\\BSF_SagHeadM_{side}.nif" };   // Sagittal.sHeadModelM ([v46a] the male head: Nord male head outline, male neck rig)
		// [12/05 v43d] user 19:37: beast races. {race} = K (Khajiit) / A (Argonian) / E (Erin), {sex} = F / M - tried first, the human
		// head (sHeadModelF / M) when that file is not there
		std::string sagittalHeadModelRace{ "BodySplitFramework\\Sagittal\\BSF_SagHead{race}{sex}_{side}.nif" };   // Sagittal.sHeadModelRace
		bool  sagittalTail{ true };        // Sagittal.bTail: the tail's own section (Khajiit = cat tail, Argonian = lizard tail)
		std::string sagittalTailModel{ "BodySplitFramework\\Sagittal\\BSF_SagTail{race}{sex}_{side}.nif" };   // Sagittal.sTailModel
		// [12/05 v36] the trunk section (BodyParts3D warped onto the 3BA body + the mod's own uterus / vagina) on each half
		bool  sagittalTorso{ true };       // Sagittal.bTorso
		std::string sagittalTorsoModelF{ "BodySplitFramework\\Sagittal\\BSF_SagTorsoF_{side}.nif" };   // Sagittal.sTorsoModelF
		std::string sagittalTorsoModelM{ "BodySplitFramework\\Sagittal\\BSF_SagTorsoM_{side}.nif" };   // Sagittal.sTorsoModelM ([v46a] HIMBO male trunk, male pelvis)
		bool  sagittalTorsoFit{ true };    // Sagittal.bTorsoFit: the section is fitted to this body's own outline at the cut (OBody / weight)
		bool  sagittalOrgans{ true };      // [v41] Sagittal.bOrgans: the mod's own organ meshes cut in half in the trunk section's cavity
		std::string sagittalOrganModelF{ "BodySplitFramework\\Sagittal\\BSF_SagOrgansF_{side}.nif" };   // Sagittal.sOrganModelF
		std::string sagittalOrganModelM{ "BodySplitFramework\\Sagittal\\BSF_SagOrgansM_{side}.nif" };   // [v46a] Sagittal.sOrganModelM (male organ halves: prostate / seminal vesicles, no uterus)
		// [12/05 v43f] user 22:11: the sagittal FHU / SGO uterus is a distended (gravid) uterus half built from the fill (cervix, body
		// along the uterine axis up to a fundal height set by the fill, under the abdominal wall, off the spine, myometrium + cavity
		// cut face) instead of the small uterus blown up round its cervix (it read alien and the trunk section's painted uterus
		// showed through it - 'double')
		bool        sagGravid{ true };          // Sagittal.bGravidUterus
		std::string sagGravidModel{ "BodySplitFramework\\Sagittal\\BSF_SagGravidTpl.nif" };   // Sagittal.sGravidModel
		float       sagGravidMinFill{ 0.05f };  // Sagittal.fGravidMinFill: below this fill the small uterus half stays
		float       sagGravidTopZ{ 95.0f };     // Sagittal.fGravidTopZ: fundus at most (body z, xiphoid ~96)
		bool        sagGravidOrganCap{ true };  // [v43u] Sagittal.bGravidOrganCap: the gravid uterus stays under the upper abdominal organs and out of every other organ
		float       sagGravidOrganGap{ 0.6f };  // [v43u] Sagittal.fGravidOrganGap (u)
		bool        sagGravidMaskTorso{ true }; // [v43u] Sagittal.bGravidMaskTorso: the trunk section's painted small uterus is dropped under the gravid face
		float       sagGravidWallGap{ 0.7f };   // Sagittal.fGravidWallGap (u): abdominal wall in front of it
		// [12/05 v43h] user 23:11: organ halves through the side skin of a swollen belly - every organ half (and the gravid uterus)
		// held inside this body's own shell read from its skin vertices (width and depth per row), fHullMargin u inside the skin
		bool        sagHullContain{ true };     // Sagittal.bHullContain
		bool        sagHullNoBreast{ true };    // [v43r] Sagittal.bHullNoBreast: the shell the organ halves are held in leaves the breasts out (chest wall instead)
		float       sagHullMargin{ 0.5f };      // Sagittal.fHullMargin (u)
		bool  sagittalBowel{ true };       // [v41] Sagittal.bBowel: small / large intestine ropes spill out of both halves (as after a horizontal cut)
		float sagittalOpen{ 45.0f };       // Sagittal.fOpenSpeed (u/s): the halves part sideways at the split (0 = they fall together)
		// [12/05 v43] user 17:46: the left / right halves follow FILL HER UP / Soul Gem Oven like the upper / lower ones (belly swelling
		// shown, no pooled contents inside), the bowel wall fitted to the real body, stomach / brain sag, sinus bleeding
		bool  sagWallFit{ true };          // Sagittal.bWallFit: the bowel ropes' wall rings follow this body (same row fit as the section, belly included)
		float sagWallThinMin{ 0.4f };      // Sagittal.fWallThinMin: a stretched belly wall thins (x ref skin radius / new radius), never below this share
		bool  sagBellyFrontToSkin{ true }; // [v43v] Sagittal.bBellyFrontToSkin: on a swollen belly the section's front is held at least at the measured skin
		float sagGravidWallThick{ 0.8f };  // [v43v] Sagittal.fGravidWallThick (u): the gravid uterus' wall on the cut face at full size
		// [12/06 v44a] user 15:07 (1)(2): the hollow trunk - the section keeps its body wall only, behind it an inner wall (this body's
		// own skin moved inward); organs and the gravid uterus are held inside that wall
		bool        sagInnerWall{ false };      // Sagittal.bInnerWall ([v44b] user 16:39: off - the mod's own sections as made)
		std::string sagInnerWallModel{ "BodySplitFramework\\Sagittal\\BSF_SagInnerWallTpl.nif" };   // Sagittal.sInnerWallModel (shader / texture carrier)
		float       sagInnerWallSide{ 1.4f };   // Sagittal.fInnerWallSide (u): the wall's thickness at the flanks (front / back: measured on the section)
		float       sagInnerWallLimb{ 0.4f };   // Sagittal.fInnerWallLimb (u): the thin lining inside the arms / legs
		float       sagInnerWallOverlap{ 0.45f };   // Sagittal.fInnerWallOverlap (u): at the cut the wall ends this far inside the section's wall band
		float       sagInnerWallGap{ 0.15f };   // Sagittal.fInnerWallGap (u): organs / the gravid uterus keep this off the inner wall
		bool        sagInnerWallCaps{ true };   // Sagittal.bInnerWallCaps: the wall's open edges (neck, wrists, ankles) closed
		bool  sagBellyFollow{ true };      // Sagittal.bBellyFollow: both halves keep the whole belly (no upper-half calm), the section follows it past x1.45
		float sagFitSlopeInflated{ 2.5f }; // Sagittal.fFitSlopeInflated: row-to-row limit of the section fit (u) when the belly is swollen (else 1.2)
		bool  sagOrganGrow{ true };        // Sagittal.bOrganGrow: the stomach (FHU oral) / uterus (FHU vaginal + SGO4) halves grow like the horizontal cut's
		float sagUterusTopZ{ 100.0f };     // Sagittal.fUterusTopZ: highest point (body z) a grown uterus half reaches
		float sagStomachDropMax{ 3.0f };   // Sagittal.fStomachDropMax: how far (u) a grown stomach half may reach below its own bottom
		bool  sagCumCoat{ true };          // Sagittal.bCumCoat: the white FHU coat on the stomach / uterus halves' cut faces (OrganCumWall<stage>.dds)
		float sagCumCoatLift{ 0.05f };     // Sagittal.fCumCoatLift: the coat this far (u) in front of the cut face
		bool  sagStomachSag{ true };       // Sagittal.bStomachSag: the stomach half sags with gravity (kinematic, no collision)
		float sagStomachSagOut{ 2.0f };    // Sagittal.fStomachSagOut: most it comes out of the cut face (u) when the face looks down
		float sagStomachSagSide{ 0.8f };   // Sagittal.fStomachSagSide: most it slides along the face (u)
		bool  sagBrainSag{ true };         // Sagittal.bBrainSag: the brain half sags with gravity (no CSF buoyancy left)
		float sagBrainSagOut{ 3.5f };      // Sagittal.fBrainSagOut  [v43d] user 19:08: ~5 cm out (3.5 u = 5 cm at 1 u = 14.15 mm)
		float sagBrainSagBase{ 0.8f };     // Sagittal.fBrainSagBase [v43d] out of the cut whatever way it faces (the swollen brain spills over)
		float sagBrainSagFreq{ 1.1f };     // Sagittal.fBrainSagFreq [v43d] spring (Hz) - the brain wobbles as it slides, 0 = old 1st-order lag
		float sagBrainSagDamp{ 0.35f };    // Sagittal.fBrainSagDamp [v43d] damping ratio of that spring
		float sagBrainSagInertia{ 0.5f };  // Sagittal.fBrainSagInertia [v43d] share of the head's own acceleration it lags behind
		// [12/05 v43f] user 22:11 (Erin's face vs its section): the head section is stretched at the cut onto the actor's real face outline
		bool  sagHeadFaceFit{ true };      // Sagittal.bHeadFaceFit
		float sagHeadFaceFitMax{ 2.5f };   // Sagittal.fHeadFaceFitMax (u): the outline moves at most this far
		float sagBrainSagSide{ 0.35f };    // Sagittal.fBrainSagSide
		// [v49h4 12/08] user 12:05: the brain moves only out through the cut while it is still in the skull (no swing through scalp / ears)
		bool  sagBrainTanGate{ true };     // Sagittal.bBrainTanGate
		float sagBrainTanFree{ 2.0f };     // Sagittal.fBrainTanFree (u): out of the cut this far before it may slide along the face at all
		float sagBrainTanMax{ 1.5f };      // Sagittal.fBrainTanMax (u): along the face at most this, reached at 2 x fBrainTanFree out
		// [v49h4 12/08] user 12:05: a brain that has spilled far out tears loose and falls to the ground as a piece of its own - it stays
		// where it fell when the body is moved. Torn loose when the cut face has looked down by fBrainDropDown (cos of the angle) or more
		// for fBrainDropHold s with the brain out by fBrainDropSpill of its full spill (or held by the floor). Falls with g = 686.6 u/s2
		// (9.81 m/s2 at Havok's 1 u = 1.42875 cm), turns onto its flat cut face (the most stable rest) and barely bounces: brain tissue is
		// ultrasoft (shear modulus ~1-2 kPa, Budday et al. 2015 J Mech Behav Biomed Mater 46:318; Budday et al. 2020 review)
		bool  sagBrainDrop{ true };        // Sagittal.bBrainDrop
		float sagBrainDropDown{ 0.6f };    // Sagittal.fBrainDropDown: cut face looking down at least this much (cos: 0.6 = within 53 deg of straight down)
		float sagBrainDropHold{ 0.15f };   // Sagittal.fBrainDropHold (s): at fBrainDropTearOut this long ([v49h4 13:40] was 1.2 s at 70 % of 3.5 u; [v49h8] 0.3)
		float sagBrainDropCreep{ 5.0f };   // Sagittal.fBrainDropCreep (u/s): how fast it keeps sliding out while the cut looks down ([v49h8] was 1.0)
		float sagBrainDropYank{ 1.5f };    // [v49h8] Sagittal.fBrainDropYank: u of stretch per second per u a yank pulls it past its reach (shaken / hit)
		float sagBrainDropYankDown{ 0.2f };// [v49h8] Sagittal.fBrainDropYankDown: while yanked it tears with the face looking down only this much
		float sagBrainDropTearOut{ 8.0f }; // Sagittal.fBrainDropTearOut (u): out of the cut this far -> torn (the half-brain itself is 5 u thick)
		float sagBrainDropSpill{ 0.7f };   // Sagittal.fBrainDropSpill: share of its full spill out of the cut
		float sagBrainDropPush{ 25.0f };   // Sagittal.fBrainDropPush (u/s): how fast it slips out of the cut as it tears loose
		float sagBrainDropTurn{ 3.0f };    // Sagittal.fBrainDropTurn (rad/s): how fast it turns onto its cut face
		float sagBrainDropBounce{ 0.08f }; // Sagittal.fBrainDropBounce: share of the landing speed it bounces back with
		float sagSagRate{ 1.5f };          // Sagittal.fSagRate: 1/s - how fast a sag follows a new gravity direction (first order, no overshoot)
		bool  sagBrainBleed{ true };       // Sagittal.bBrainBleed: DF blood spray along the opened superior sagittal sinus of both head halves
		int   sagBrainBleedPoints{ 3 };    // Sagittal.iBrainBleedPoints
		// [12/05 v43b] user 18:26: the sagittal cut's edges finished like the horizontal cut's (DF style)
		bool  sagHairStrict{ true };       // Sagittal.bHairStrict: hair keeps only its own side's cards (no tufts across the cut)
		float sagHairMargin{ 0.15f };      // Sagittal.fHairMargin (u behind the plane)
		bool  sagSkinBlood{ true };        // Sagittal.bSkinBlood: the DF-format blood band painted on the skin along the cut (as [Blood] bSkinBloodPaint)
		// [v49h56] user 12/20 15:40 "세로 분할도 혈흔 텍스쳐를 적용하는 패치 ... 상하체 분할처럼": the midline cut's paint as the horizontal one -
		// its calmed texture (Blood.sHorizPaintTexture), laid by arc length round the midline outline, its own normal map, armour too
		bool sagPaintLikeHoriz{ true };    // Sagittal.bPaintLikeHoriz
		bool sagPaintArmour{ true };       // Sagittal.bPaintArmour (with Blood.bPaintArmour / fPaintArmourMaxOff)
		std::string sagPaintNormal{ "textures\\BodySplitFramework\\Blood\\BSF_SkinBloodPaintS_msn.dds" };   // Sagittal.sPaintNormal
		float sagSkinBloodLength{ 3.5f };  // Sagittal.fSkinBloodLength: how far (u) it reaches from the cut over the skin
		// [12/05 v43f] user 22:11: "the blood finish hides under the skin on other body shapes - a 3D finish along the section that looks
		// cut on any body": the painted copy IS this body (same vertices / skinning), so its last fEdgeBeadWidth u from the cut swell
		// out along the skin's own normal (a raised torn edge, fEdgeBead at the cut line) and the cut line itself curls fEdgeCurl u
		// in over the section's border (seen from the cut side, not only edge-on)
		float sagEdgeBead{ 0.12f };        // Sagittal.fEdgeBead (u)
		float sagEdgeBeadWidth{ 0.6f };    // Sagittal.fEdgeBeadWidth (u)
		float sagEdgeCurl{ 0.18f };        // Sagittal.fEdgeCurl (u)
		// [v43n 12/06 08:18] user: the face's cut edge has no finish - the skin blood band laid on the face along the cut (head bone)
		bool  sagFaceEdge{ true };         // Sagittal.bFaceEdge
		float sagFaceEdgeLength{ 1.6f };   // Sagittal.fFaceEdgeLength (u): how far it reaches from the cut over the face
		float sagFaceEdgeLift{ 0.08f };    // Sagittal.fFaceEdgeLift (u): above the face skin
		// [12/05 v35b] user 10:38: the split must follow the blow - a VERTICAL swing that goes in at the head / neck / chest cuts down
		// the midline (and Dismembering Framework's head-only cut is held back for that hit), a horizontal one cuts across as before
		bool  sagittalBySwing{ true };     // Sagittal.bBySwing: classify every melee blow by the weapon's measured path
		float swingVertical{ 0.65f };      // Sagittal.fSwingVertical: |v.up| / |v| of the blade at the contact that counts as vertical (cos ~49 deg)
		float swingMinSpeed{ 120.0f };     // Sagittal.fSwingMinSpeed (u/s): slower blade = no direction (a push, a thrust ending)
		bool  swingLowerZones{ true };     // [v49h65b] Sagittal.bSwingLowerZones: a vertical blow on the belly / legs cuts down the midline too
		bool  sagittalBlockDF{ true };     // Sagittal.bBlockDF: DF's dismemberment is switched off for exactly the hit that cuts down the midline
		float bowelRestTurn{ 0.5f };       //        <= 0.6 u a tick counted as 'lying still' and froze the loops mid-swing) / Hollow.fBowelRestTurn (deg)
		float bowelRestP95{ 25.0f };       // Hollow.fBowelRestP95 (u/s): freeze once 95 % of the nodes are slower (or after 3x fBowelRestStill)
		float bowelCalmDamp{ 0.90f };      // Hollow.fBowelCalmDamp: velocity kept per substep while counting the still time (1 = off)
		float bowelUterusWake{ 0.10f };    // Hollow.fBowelUterusWake: uterus scale change since the freeze that wakes the rope (0 = old 0.01 a tick)
		bool  bowelContactNoBounce{ true };// Hollow.bBowelContactNoBounce: loop-loop overlap fixed without making speed (pre-stabilisation)
		float bowelLowerMesMul{ 1.5f };    // [v32q] Hollow.fBowelLowerMesMul: lower half's mesentery tethers this much longer (loops hang further out)
		float bowelLowerPressEnd{ 12.0f }; // [v32q] Hollow.fBowelLowerPressEnd (s): lower half's lasting pressure out of the opening ends here (upper 8)
		float bowelLowerPressMul{ 1.5f };  // [v32q] Hollow.fBowelLowerPressMul: ... this much stronger (350 u/s2 x)
		float bowelLowerColonPush{ 1.6f }; // [v32q] Hollow.fBowelLowerColonPush: lower half's colon pushed like the small intestine (was 1.0; half the pressure)
		bool  organGuardWhole{ true };     // [v32p] Hollow.bOrganGuardWhole: the skin guard also on the whole organs that slide out (stomach,
		                                   //        liver + gallbladder, heart) - they were left out and pushed through the side (video 15:15)
		bool  organCalm{ true };           // Hollow.bOrganCalm: whole-organ / jiggle lumps critically damped once their body lies still
		float organCalmAfter{ 4.0f };      // Hollow.fOrganCalmAfter (s): not before this age (the split kick / spill)
		float organCalmZeta{ 1.0f };       // Hollow.fOrganCalmZeta: damping ratio then (1 = critical: no overshoot, no wobble)

		bool inflateOrgans{ true };        // Inflation.bOrganScale: stomach (FHU oral) / uterus (FHU vaginal + SGO4 belly) grow
		float stomachMaxScale{ 1.8f };  // [12/01 15:10] user 15:03: a little smaller (was 2.2)     // Inflation.fStomachMaxScale: linear size at a full oral pool ([12/01] user 04:01: bigger - was 1.59 = 1 L -> 4 L)
		// [12/03 v33t] user 20:58: "on the upper half the stomach / liver / heart should come out of the cut somewhat more". Game 20:52:
		// their centres rest 3.3 / 5.2 / 11.3 u inside the upper half. Hollow.fUpperOrganOut (u): the upper half's stomach, liver (+ its
		// gallbladder) and heart are placed this much further out along the cut's outward normal (on top of the stomach's own hang).
		float upperOrganOut{ 4.0f };
		// [12/03 v33u] user 21:21: "the upper half's stomach, liver and heart look as if they float in the air instead of lying on
		// the floor". Their spring held them at the height of the opening (1.8 Hz against gravity = 4.7 u of sag at most) and the
		// travel limit let them drop 0.5 u + 0.6..1.2 u per u beyond the opening. Hollow.fOrganHangDrop (u): a whole organ that
		// is out of the cut is no longer held up - the spring's vertical part fades out over the first 2 u beyond the opening and
		// it may fall this far below its place (its ligaments / vessels as the tether), down to the floor. 0 = as before.
		float organHangDrop{ 40.0f };   // [12/04 v33v] 18 -> 40: the real floor (below) is what stops it now
		// [12/04 v34k] user 17:23 upper-half heart / stomach / liver shook ("덜덜덜"). Meter v34j: 3 of 27 whole organs never came to
		// rest on still bodies (0.15-0.45 u a frame, 10-30 reversals / s). Cause (same solver in a simulator): an organ just past the rim
		// of an opening that looks sideways / up counted as out -> its spring let go of it -> it fell back through the opening -> in ->
		// spring on -> out ... Once out it now STAYS out (latched) and the cut face is a wall for it from outside (bOrganOutLatch)
		bool organOutLatch{ true };        // Hollow.bOrganOutLatch
		float organOutWall{ 1.0f };        // Hollow.fOrganOutWall: u beyond the opening plane its centre keeps once out
		// anatomy as physics (user 17:23 / 17:34: physics and look first, anatomy may give way): tethers to the opening point
		// (heart: great vessels + pericardium, liver: coronary / triangular ligaments, stomach: oesophagus + duodenum), heart-liver
		// (inferior vena cava), liver-stomach (lesser omentum) at most this much further apart than at rest, and organs that are out
		// do not sink into each other
		// [v34l] final run 19:31 (latch only): a few organs on still bodies (bone 0.000) still chattered 0.02-0.05 u a frame with the
		// swing tilt following it (0.02-0.03 rad / frame). Organs that stay quiet (each frame < fOrganSleepStep) for fOrganSleepAfter s on a
		// still body are held in their bone's space - as the bowel ropes sleep - and wake the moment the body moves again
		// [v34n] user 20:01: anatomy decides how far the upper half's organs may sink out of the cut (1 u = 1.43 cm):
		// heart (and lungs) sit above the diaphragm - held by the pericardium fused to the diaphragm's central tendon and to the roots
		// of the great vessels - so they stay where they are (no spill, no swing). Liver: hung from the diaphragm by the coronary /
		// triangular ligaments (primary support); posture moves it at most 39 mm in a whole body (Beillas 2009) -> its centre stays
		// within fLiverReach of its place. Stomach: the cardia is fixed on the oesophagus, the greater curvature sags (gastroptosis:
		// below the iliac crests standing) -> its centre within fStomachReach. Both replace the old 40 u drop (fOrganHangDrop) for them.
		bool organHeartFixed{ true };      // Hollow.bOrganHeartFixed
		bool organAnatomicHang{ true };    // Hollow.bOrganAnatomicHang
		float liverReach{ 4.0f };          // Hollow.fLiverReach (u from its place, ~5.7 cm)
		float stomachReach{ 7.0f };        // Hollow.fStomachReach (u, ~10 cm)
		// [v34p] user 20:21: liver and stomach need no physics either - "just seen a little at the cut" is the anatomical picture
		// (both hang from the diaphragm / oesophagus and sit right under it). They stay in place like the heart, and are placed so
		// their outermost point lies fUpperOrganPeek u beyond the upper cut (< 0 = the old fUpperOrganOut shift). The heart keeps its
		// anatomical place (no outward shift) while bOrganHeartFixed is on.
		bool organUpperFixed{ true };      // Hollow.bOrganUpperFixed
		bool organPlanB{ false };
		// [v49e] midsagittal split: the SOS genitals' own cut face (GeometrySplit AttachGenitalCaps)
		bool sagGenitalCap{ false };       // Sagittal.bGenitalCap
		// [v49h3] sagittal armour tuck (user photo 12/08 09:34: armour halves stood off the body along the cut)
		int   sagGenitalUvMode{ 1 };   // [v49h4] Sagittal.iGenitalUvMode: 1 = section-frame UVs (atlas v2), 0 = the old strip / disc
		float sagGenitalRootOverlap{ 2.0f };   // [v49h4] Sagittal.fGenitalRootOverlap (u): the genital section reaches this far under the body section (no sliver)
		// [v49h5 12/08] user 13:40 (SOS section "colours run apart from the trunk's, the joint is poorly finished, the edge has no blood"):
		// [v49h5 12/08] user 15:09: the see-through layer between armour and body (both cuts) closed on the cut plane (GeometrySplit AttachGapFill)
		bool  gapFill{ true };             // Hollow.bGapFill
		float gapFillMin{ 0.2f };          // Hollow.fGapFillMin (u): a worn layer closer than this to the section needs nothing
		float gapFillMax{ 4.5f };          // Hollow.fGapFillMax (u): nothing is filled further out than this (a cloak hanging away)
		float gapFillBand{ 1.0f };         // [v49h9] Hollow.fGapFillBand (u): an open edge of a worn layer within this of the plane is its cut edge (the tuck moves it off a little)
		bool  gapFillOpenRows{ true };     // Hollow.bGapFillOpenRows: sagittal rows with no section (between the legs): armour front to back
		float gapFillOpenSpan{ 14.0f };    // Hollow.fGapFillOpenSpan (u): ... at most this wide
		// [v49h6 12/08] DF's stump skin pieces (vanilla male shape) laid onto the actor's own arm / leg (HIMBO: they stood 1-2 u off - "thick layer")
		bool  skullCavityTex{ true };      // [v49h6] Sagittal.bSkullCavityTex: the brain socket's own texture (dura / inner table) - seen once the brain falls out
		bool  skullCavitySmooth{ true };   // [v49h8] Sagittal.bSkullCavitySmooth: the socket's shape (a cast of the brain - gyri, corpus callosum) becomes a smooth empty cavity
		bool  sagHullRefBody{ true };      // [v49h9] Sagittal.bHullRefBody: the organs' body shell from the naked body model when the worn body is cut away
		bool  sagShareOutline{ true };     // [v49h63] Sagittal.bShareOutline: the victim's half takes the trunk outline the copy's half measured (same body, same plane)
		bool  sagFitRefBodyFirst{ true };  // [v49h8] Sagittal.bFitRefBodyFirst: with the worn body cut away, the naked body model before RaceMenu's overlay copies
		std::string skullCavityDiffuse{ "textures\\BodySplitFramework\\Sagittal\\SagSkullCavity_d.dds" };   // Sagittal.sSkullCavityDiffuse
		std::string skullCavityNormal{ "textures\\BodySplitFramework\\Sagittal\\SagSkullCavity_n.dds" };    // Sagittal.sSkullCavityNormal
		bool  dfStumpFit{ true };          // Compat.bDfStumpFit
		float dfStumpFitMin{ 0.35f };      // Compat.fDfStumpFitMin (u): a piece standing off less than this (median) is left as it is
		float dfStumpFitLift{ 0.1f };      // Compat.fDfStumpFitLift (u): laid this far over the body's skin
		bool  sagArmorTuckRefBody{ true }; // [v49h5] Sagittal.bArmorTuckRefBody: tuck onto the naked body model where the worn body was cut away
		bool  sagFitRefBody{ true };       // [v49h5] Sagittal.bFitRefBody: the trunk section is fitted to the actor's naked body model when the worn body was cut away under armour
		bool  duodenumRemove{ true };      // [v49h5 15:23] Hollow.bDuodenumRemove: user "just remove the duodenum" - all of it, both cuts
		bool  duodenumRope{ true };        // [v49h17 12/10] Hollow.bDuodenumRope: the duodenum on its rope bones (BSF_SI_D0..D3), joined stomach -> jejunum
		float duodenumHoldShift{ 0.5f };   // [v49h19] Hollow.fDuodenumHoldShift (u): a duodenum node is held only if its target lies this close to its bind position
		float duodenumTether{ 0.6f };      // [v49h17] Hollow.fDuodenumTether (u): how far a duodenum node may leave where it lies (retroperitoneal)
		bool  duodenumCut{ true };         // [v49h5] Hollow.bDuodenumCut: the spine-bound duodenum in BSF_Organ_SmallIntestine.nif is cut at a horizontal cut
		bool  sagGenitalBlood{ true };     // Sagittal.bGenitalBlood: the painted blood band on the SOS mesh's cut edge as on the body's
		bool  sagGenitalBestEar{ true };   // Sagittal.bGenitalBestEar: cap triangles run across the shaft (no sheet when SOS raises it)
		bool  sagGenitalAlphaTest{ true }; // Sagittal.bGenitalAlphaTest: atlas alpha 0 over the body section's holes (organ halves show)
		bool  sagGenitalTrunkLook{ true }; // Sagittal.bGenitalTrunkLook: the trunk section's specular / gloss / rim on the cap
		bool sagArmorTuck{ false };          // Sagittal.bArmorTuck
		// [v49h30] user 12/11 03:02 (Markarth guard, the same as the earlier video): grab a half and shake it - the armour plate swings on
		// its own, the organs stay where they are, so at some angles the armour seems not to be there. Armour / clothing vertices of the
		// trunk that hang on the half's own clavicle (and a little on the upper arm) follow the arm's ragdoll bodies; the organs follow
		// the trunk (skin follow folds those bones to Spine2). A cuirass is rigid on the torso: those weights go to NPC Spine2.
		bool armorTrunkFold{ true };         // Armor.bTrunkFold
		float armorTrunkFoldArmMax{ 0.35f }; // Armor.fTrunkFoldArmMax: a vertex with at most this much weight on the upper arm / forearm / hand
		                                     // chain has that part folded too (more = a pauldron / sleeve: it keeps following the arm)
		float sagArmorTuckDepth{ 4.0f };     // Sagittal.fArmorTuckDepth: from the plane into the half  [v49h4 3 -> 4: the deeper gaps fold over more depth]
		float sagArmorTuckMaxGap{ 5.0f };    // Sagittal.fArmorTuckMaxGap: armour further off the skin than this stays as it is
		float sagArmorTuckFade{ 2.0f };      // [v49h9] Sagittal.fArmorTuckFade: past fArmorTuckMaxGap the move fades out over this many u (was: stops)
		bool  sagArmorWall{ true };          // [v49h10] Sagittal.bArmorWall: pull the armour onto the reference wall (sections' rim + the body's surface, slice by slice)
		float sagArmorWallMaxPull{ 8.0f };   // [v49h10] Sagittal.fArmorWallMaxPull (u): the farthest an armour vertex is pulled onto the wall
		// [v49h11 12/09] user 15:36 / 15:39
		bool  sagArmorWallPinCut{ true };    // Sagittal.bArmorWallPinCut: the cut-line vertices keep their full move to the wall (smoothing only spreads it inward)
		bool  gapFillTwoSided{ true };       // Hollow.bGapFillTwoSided: the seal ribbon is drawn from both sides (its own shader copy only)
		// [v49h14 12/10] user 03:02 / 03:10: armour pieces far from the body (horns, spikes, plates, cloth) - see AttachGapFill
		bool  seamFromPartitionTable{ true };   // Cut.bSeamFromPartitionTable: [v49h18] an unresolved seam vertex of one partition takes that partition's own per-vertex table
		bool  seamGlobalTest{ true };        // Cut.bSeamGlobalTest: [v49h16] unresolved seam slots tested as skin bone indices (bind distance) before they are dropped
		float seamStrayWeight{ 0.15f };      // Cut.fSeamStrayWeight: [v49h15] a seam weight on a slot nothing names, up to this, goes to the vertex's own bone (0 = drop the triangle)
		bool  seamSlotFromOwner{ true };     // Cut.bSeamSlotFromOwner: a seam slot nothing earlier fills is taken from the vertex's own partition(s)
		bool  farCap{ true };                // Hollow.bFarCap: a closed far loop of the cut edge (a horn's cross-section) gets a lid on the plane
		float farCapMinLen{ 1.0f };          // Hollow.fFarCapMinLen (u): shorter loops (rivets, studs) are left as they are
		bool  farBackFace{ true };           // Hollow.bFarBackFace: far cut edges left open -> a back-face copy of the layer near the plane
		float farBackFaceMinLen{ 2.0f };     // Hollow.fFarBackFaceMinLen (u): open far edge needed in one layer before its back face is made
		float farBackFaceDepth{ 15.0f };     // Hollow.fFarBackFaceDepth (u): triangles of the layer within this distance of the plane get a back face
		float skullCavitySkinMargin{ 0.7f }; // Sagittal.fSkullCavitySkinMargin (u): the cavity stays this far inside the actor's own head skin (skull + scalp)
		float skullCavitySlope{ 1.2f };      // Sagittal.fSkullCavitySlope: steepest cavity wall (depth change per u across) - no stretched texture strips
		bool  hollowArmorWall{ true };       // Hollow.bArmorWall: horizontal cut - the armour is pulled onto the body's own outline slice by slice (reference wall)
		float hollowArmorWallFade{ 2.0f };   // Hollow.fArmorWallFade (u): past the old far limit the pull fades out over this (was: stopped - spikes)
		int   hollowArmorWallSmooth{ 4 };    // Hollow.iArmorWallSmooth: smoothing passes of the horizontal wall pull (cut line pinned)
		// [v49h12 12/09] user 16:42
		bool  hideNewDecals{ true };         // Cut.bHideNewDecals: blood decals that appear on a cut half after the cut are hidden (no full re-cut of that half)
		bool  skullCavityLip{ true };        // Sagittal.bSkullCavityLip: the skull cavity's rim is closed up to the cut plane (lip), drawn from both sides
		int   sagArmorTuckSmooth{ 4 };       // [v49h9] Sagittal.iArmorTuckSmooth: passes evening the moves over the mesh (no spikes between neighbours)
		// [v49h4 12/08] 2.5 -> 5.0: user photo 12:05 (fur cuirass, sagittal: the armour stood off the body, see-through gap) - log 11:4x
		// '_Cuirass_1: 145 verts moved, 1767 left alone (over 2.5 u off the skin)'. The horizontal tuck folds the SAME cuirass whole
		// (1739 verts) with its limit 1.35 x the worn outline + 2 u = ~4.6 u over a 7.3 u body radius; 5 u keeps that and leaves the
		// pieces that stand further off (horns, pauldron rims, capes) alone
		std::string sagGenitalCapModel{ "BodySplitFramework\\Sagittal\\BSF_SagGenitalCut.nif" };   // Sagittal.sGenitalCapModel (template: texture set)          // [v49d] Hollow.bOrganPlanB: whole organs (liver / stomach / heart lumps) wake on the smoothed body speed (fPlanBWakeSpeed)
		// [v43n 12/06 08:13] organs move with the skin over them (Geo::SkinFollowOrgan): skin weights of the nearest visible skin
		// vertices on every organ vertex closer than fOrganFollowFar (all of them nearer than fOrganFollowNear), blended into the
		// organ's 4 bone slots, each slot a blend of body bones recomputed every frame. Horizontal: organs without a lump; sagittal: all.
		float organSoftClearance{ 5.0f };       // [v43s] Hollow.fOrganSoftClearance: u of extra depth per unit of soft-part (breast / arm) weight on the skin over an organ (measured up to 4.9 u)
		float organSoftClearanceMargin{ 0.8f }; // [v43s] Hollow.fOrganSoftClearanceMargin: u, plus this
		bool organSkinProbe{ false };   // [v43t] off by default (diagnostics: one more nearest-skin search per organ vertex at the cut)       // [v43s] Hollow.bOrganSkinProbe: diagnostics - the skin-following organ halves measured against the half's real (CPU-skinned) skin, [OrganSkinProbe] lines
		bool organSkinFollow{ true };      // Hollow.bOrganSkinFollow [v43p off, v43q on again: with it off the uterus / stomach came out through the belly again (user 11:31)]
		float bowelPushLiftMax{ 0.5f };   // [v43q] Hollow.fBowelPushLiftMax: the evisceration pushes lift a loop at most this x gravity (upward cut)
		bool bowelRimTie{ true };   // [v43q] Hollow.bBowelRimTie: a loop tied to an inside loop under the opening rests on the rim instead of being outside
		bool bowelIgnoreGrownOrganBins{ true };   // [v43q] Hollow.bBowelIgnoreGrownOrganBins: the gut keeps the body's own inner wall (no grown-organ bins)
		bool bowelWallFitsBind{ false };   // [v43p, off v43q: not enough - 11:15 still inner wall 100 %] Hollow.bBowelWallFitsBind: an inner-wall bin never closer to the axis than a loop resting in it needs
		float organFollowNear{ 1.5f };     // Hollow.fOrganFollowNear (u)
		bool  organFollowArmor{ true };            // [v49h19] Hollow.bOrganFollowArmor: no skin showing on a sagittal half -> organs follow the armour over the trunk
		bool  organFollowArmorHorizontal{ false }; // [v49h19] Hollow.bOrganFollowArmorHorizontal: the same on horizontal halves
		float organFollowArmorLimbWeight{ 0.25f }; // [v49h19] Hollow.fOrganFollowArmorLimbWeight: armour vertices with more limb / skirt / physics weight are left out
		float organFollowFar{ 6.0f };      // Hollow.fOrganFollowFar (u)
		std::string organFollowFold{ "Breast,Butt,Clavicle,UpperArm,Forearm,Hand,Finger,Thumb" };   // [v43o] Hollow.sOrganFollowFold: soft parts / limbs outside the trunk wall - their weight goes to the trunk bone above
		float upperOrganPeek{ 1.0f };      // Hollow.fUpperOrganPeek (u)
		bool organSleep{ true };           // Hollow.bOrganSleep
		float organSleepStep{ 0.15f };     // Hollow.fOrganSleepStep (u a frame)
		float organSleepAfter{ 0.5f };     // Hollow.fOrganSleepAfter (s)
		bool organLinks{ false };          // Hollow.bOrganLinks (v34k 19:20: off by default - kept resting organs chattering 0.01-0.05 u)
		float organTetherHeart{ 22.0f };   // Hollow.fOrganTetherHeart (u from the opening point)
		float organTetherLiver{ 22.0f };   // Hollow.fOrganTetherLiver
		float organTetherStomach{ 24.0f }; // Hollow.fOrganTetherStomach
		float organIvcSlack{ 2.0f };       // Hollow.fOrganIvcSlack (heart-liver)
		float organOmentumSlack{ 6.0f };   // Hollow.fOrganOmentumSlack (liver-stomach)
		float organCollide{ 0.8f };        // Hollow.fOrganCollide: out organs keep this share of (radius A + radius B) apart, 0 = off
		// [12/04 v33v] game 21:38-21:46: the organs still hung in the air. Their floor was "lowest trunk bone - 2.5 u" (11.4-15.2)
		// while the blood pool's ray found the arena floor at z 0 under the same half in all three splits; the upper half lay propped
		// on chest and arms (cut end at z 15-17) and stomach / liver / heart stopped at z 13.8-17.6. Hollow.bOrganRayFloor: the
		// organ lumps' floor is the real ground under them (SceneUtil::FloorBelow, actor bodies passed, looked up twice a second);
		// the trunk-bone estimate is used only where the ray finds nothing.
		bool organRayFloor{ true };
		bool stomachHang{ true };          // [12/01] Inflation.bStomachHang: the stomach hangs further out of the cut, so it can grow without the trunk
		float stomachHangDepth{ 0.5f };    // Inflation.fStomachHangDepth: its centre this far (u) inside the cut (about half of it out)
		float stomachHangMax{ 6.0f };     // [12/01 08:30] Inflation.fStomachHangMax: how much further (u) a still-overflowing stomach may slide out before it is shrunk
		// [12/01 stage 1] opened uterus: cut open on the cut plane, the wall shown as a section ring, the contents' surface inside
		bool uterusOpen{ true };            // Inflation.bUterusOpen
		float uterusWall{ 0.7f };           // Inflation.fUterusWall: wall thickness (u) - term myometrium 10-16 mm (PMC10584964), 1 u = 1.43 cm
		float uterusOpenLip{ 0.0f };        // Inflation.fUterusOpenLip: the rim may stand this far (u) out of the cut plane
		float uterusFluidDepth{ 1.0f };     // Inflation.fUterusFluidDepth: the contents' surface this far (u) below the rim
		// [12/01 stage 2] contents of the opened uterus: gravity-level surface + spill handed to FluidSuite
		bool uterusFluidLevel{ true };            // Inflation.bUterusFluidLevel
		float uterusFluidUpdateHz{ 15.0f };       // Inflation.fUterusFluidUpdateHz: surface rebuilds per second at most (only when it moved)
		bool uterusSpill{ true };                 // Inflation.bUterusSpill
		float uterusSpillCd{ 0.6f };              // Inflation.fUterusSpillCd: weir discharge coefficient (sharp-crested ~0.6)
		float uterusSpillParticlesPerLiter{ 150.0f };  // Inflation.fUterusSpillParticlesPerLiter
		int uterusSpillMaxParticles{ 300 };       // Inflation.iUterusSpillMaxParticles: FluidSuite particles of ours alive at once
		float uterusSpillInterval{ 0.15f };        // Inflation.fUterusSpillInterval: seconds between hand-overs
		float uterusSpillLife{ 30.0f };           // Inflation.fUterusSpillLife: FluidSuite particle lifetime (its [Fluid] Lifetime)
		float uterusSpillFsAmount{ 1.5f };        // Inflation.fUterusSpillFsAmount: FluidSuite [Semen] Amount (1.0 = 40 particles x this)
		int uterusSpillMaxPerEmit{ 24 };          // [12/01 12:30] Inflation.iUterusSpillMaxPerEmit: at most this many particles a hand-over (a stream, not one burst)
		// [12/01 12:30] gap finish: the contents' outline = the surface plane x the inner wall's triangles, tucked into the wall
		float uterusEdgeTuck{ 0.15f };            // Inflation.fUterusEdgeTuck (u)
		bool uterusInnerWall{ true };             // Inflation.bUterusInnerWall: the uterus copied fUterusWall inward (decidua) - real wall thickness
		std::string uterusInnerDiffuse{ "textures\\BodySplitFramework\\Organs\\BSF_UterusDecidua.dds" };
		std::string uterusInnerNormal{ "textures\\BodySplitFramework\\Organs\\BSF_UterusDecidua_n.dds" };
		// [12/01 12:30] contraction of the opened uterus as its contents leave (muscle volume kept: the wall thickens 1/s^2 -
		// Buhimschi 2003 AJOG 188(2): fundal myometrium 8.5 mm before labour, 27-42 mm right after delivery)
		bool uterusContract{ true };              // Inflation.bUterusContract
		float uterusContractMin{ 0.58f };         // Inflation.fUterusContractMin: smallest linear size (x the grown size); wall 0.9u -> 2.7u = 3.8 cm
		float uterusContractTau{ 3.0f };          // Inflation.fUterusContractTau (s): elastic recoil time constant
		float uterusContractSnug{ 0.9f };         // Inflation.fUterusContractSnug: the cavity closes until the contents fill this share of it
		std::string uterusContractWaves{ "6:0.08,20:0.05,40:0.03" };   // Inflation.sUterusContractWaves: time(s):depth of the fading contractions
		float uterusContractWaveLen{ 8.0f };      // Inflation.fUterusContractWaveLen (s)
		float uterusContractHz{ 10.0f };          // Inflation.fUterusContractHz: shape rewrites per second at most
		float uterusWallThickenPow{ 1.0f };       // [12/01 13:30] Inflation.fUterusWallThickenPow: wall ~ 1/s^pow as it closes (2 = muscle volume kept)
		float uterusWallMax{ 1.3f };              // [12/01 13:30] Inflation.fUterusWallMax (u): thickest the wall gets (0 = no ceiling)
		std::string uterusOpenWallModel{ "BodySplitFramework\\Organs\\BSF_UterusOpenWall.nif" };
		std::string uterusOpenFluidModel{ "BodySplitFramework\\Organs\\BSF_UterusOpenFluid.nif" };
		float uterusHangOut{ 3.0f };       // [12/01] Inflation.fUterusHangOut: the grown uterine body may bulge this far (u) out of the lower cut
		float wallCoatRadius{ 6.0f };
		float cumCoatLift{ 0.12f };       // [12/01 05:45] Inflation.fCumCoatLift: the organ coat lies this far off the organ (own copy)
		float cumOrganGlow{ 0.45f };       // [12/01] Inflation.fCumOrganGlow: the coat's own glow (the organs under it glow 0.3)      // [12/01] Inflation.fWallCoatRadius: the white patch on the lower half's inner wall round each ovary (u)
		float cumOrganOpacity{ 1.0f };     // [12/01] Inflation.fCumOrganOpacity: white FHU coat on the stomach / uterus (0 = off)
		float uterusMaxScale{ 4.0f };      // Inflation.fUterusMaxScale: linear size at a full pool (7.5 cm -> 30 cm at term = x4)
		float fhuPool{ 6.0f };             // Inflation.fFhuPool: FHU vaginal/anal pool if its MCM value cannot be read (FHU default 6)
		float fhuOralPool{ 2.0f };         // Inflation.fFhuOralPool: FHU oral pool fallback (FHU default 2)
		bool colonFluid{ true };           // Inflation.bColonFluid: FHU anal fill spills from the lower half's cut through FluidSuite
		int colonFluidPulses{ 3 };         // Inflation.iColonFluidPulses
		float colonFluidInterval{ 1.0f };  // Inflation.fColonFluidInterval (s) between pulses (GFO waits 1.0 s after a shot)
		float colonFluidDelay{ 0.6f };     // Inflation.fColonFluidDelay (s) after the halves are placed
		float colonFluidScale{ 1.0f };     // Inflation.fColonFluidScale: x GFO's own amount
		float colonFluidMin{ 0.01f };      // Inflation.fColonFluidMin: smallest anal fill that spills (GFO MinimumExcess 0.01)
		float colonSpoutOut{ 0.5f };       // [00:15] Inflation.fColonSpoutOut: the spout this far (u) outside the lower cut
		int colonFluidMaxParticles{ 300 };  // [12/01 12:30] Inflation.iColonFluidMaxParticles: all pulses together (OSF log 11:49: pulses 36.1 / 24.1 -> 1444 / 963 particles)
		float colonParticlesPerAmount{ 40.0f };   // Inflation.fColonParticlesPerAmount: GFO opening API particles per amount (OSF log 11:49: 36.11 -> 1444, 24.07 -> 963 = 40)
		// [12/02 v32] user 08:15/08:21: the FluidSuite fork's v31b vomit for our fluid - (1) the uterus contents over its lowest rim point
		// (the v31b mouth cup, its crest on the spout node, v31b's own spillway), (2) the colon out of the anus (the ini anus cup with
		// the spillway half width adjusted: offline solver 79-90 % of the crest filled at v31b's pour; MRI anal distension in healthy
		// women: max diameter 2.2-2.5 cm -> 0.85 u). One run = v31b's 5 gushes (0.5 s pour, 1.4 s rest)
		bool  uterusSpillV31b{ true };      // Inflation.bUterusSpillV31b (0 = the old particle hand-over)
		float uterusV31bAmount{ 6.6f };     // Inflation.fUterusV31bAmount: as the v31b run's request (cup 1 6.6)
		float uterusV31bRepeat{ 9.5f };     // Inflation.fUterusV31bRepeat (s): next run while the contents still pour (8.1 s run + 1.4 s rest)
		float uterusV31bSettle{ 0.3f };     // Inflation.fUterusV31bSettle (s): the spout must stay put this long (no jump) before a run starts
		bool  colonFluidV31b{ true };       // Inflation.bColonFluidV31b (0 = GFO's own pulses)
		float colonV31bAmount{ 6.6f };      // Inflation.fColonV31bAmount
		float colonV31bSpillHalfWidth{ 0.85f };  // Inflation.fColonV31bSpillHalfWidth (u)
		float v31bRunSeconds{ 8.1f };       // Inflation.fV31bRunSeconds: one run's length (5 x 0.5 s + 4 x 1.4 s)
		bool  v31bOneAtATime{ true };       // Inflation.bV31bOneAtATime: a run waits while another of the same half still pours (frame rate)
		// [12/03 v33m] user 13:19: "the frame drop is too much - compromise on the fluid: every actor pours the same fixed amount once and is
		// done (e.g. if 3000 particles is where it drops, 1000 each), then paint a white fluid texture on the floor like the blood".
		// Measured (FluidSuite [perf], 12:33-12:48 runs, 5 splits): fluid 9.5 ms a frame at 720 particles alive, 13.5 at 1200, 13.0 at
		// 1440, then 22.9 at 1680 and 35-38 at 1920-2400 (game 51-57 fps up to 1440, 39 at 1680, 21-24 above) -> the cliff is past 1440.
		// One v31b run of FluidSuite Cup = 1200 particles at amount 6.6 (FluidManager::StartV31b: share = amount / 6.6).
		int   fluidBudgetPerActor{ 1200 };  // Inflation.iFluidBudgetPerActor: particles one split actor pours, shared equally by its fluid sites (0 = off)
		bool  fluidOneShot{ true };         // Inflation.bFluidOneShot: each site (uterus, colon) pours once per actor and is done
		int   fluidGlobalCap{ 1440 };       // [+] Inflation.iFluidGlobalCap: particles alive over ALL split actors; a run over it is cut down / skipped (0 = off)
		float fluidParticleLife{ 42.0f };   // Inflation.fFluidParticleLife (s): a run's particles count as alive this long (12:46 run: 8 s pour + ~33 s)
		// [12/03 v33n] user 14:19: "take the fluid physics engine out and test with the white fluid texture only" - 0 = no FluidSuite
		// particles at all: each site only marks its run and the floor gets its white pool decals (sooner: no pour to wait for)
		bool  fluidParticles{ false };      // Inflation.bFluidParticles - [v43h] user 23:53: FluidSuite not used (frame rate), 3D CumFX instead
		bool  fluidFloorDecal{ true };      // Inflation.bFluidFloorDecal: white pool decals on the floor under each fluid site (0 = none)
		// [12/03 v33o] user 15:44 / 16:05: the white pool must sit on the surface itself on bumpy / sloped ground, whatever the
		// direction. The engine decal already is the floor's own triangles (log 14:55: 'Decal Node < SERuinsRmFloor01', box 72x72x600)
		// but ONE decal belongs to ONE mesh: the 46-54 u pool was cut off straight at a floor seam (game 14:55). Blobs: the pool is
		// made of iFluidFloorBlobs small soft decals, each with its own floor ray and its own surface normal - a blob cut at a seam
		// is continued by the blobs that landed on the next mesh, and a small decal stretches far less over a bump.
		bool  fluidFloorBlobs{ true };      // Inflation.bFluidFloorBlobs (0 = the three large decals of v33m)
		int   fluidFloorBlobCount{ 14 };    // Inflation.iFluidFloorBlobs: per site (1 centre + 5 + 8 round it)
		float fluidFloorBlobRadius{ 22.0f };  // Inflation.fFluidFloorBlobRadius (u): the pool's radius
		float fluidFloorBlobGap{ 0.14f };   // Inflation.fFluidFloorBlobGap (s between blobs: the pool grows from its centre)
		float fluidFloorDownhill{ 1.0f };   // [+] Inflation.fFluidFloorDownhill: on a slope the pool is drawn out downhill (0 = round everywhere)
		int   fluidFloorDecals{ 3 };        // Inflation.iFluidFloorDecals: per site (the last one is the large pool)
		float fluidFloorFirst{ 3.0f };      // Inflation.fFluidFloorFirst (s after the site's run started)
		float fluidFloorGap{ 2.5f };        // Inflation.fFluidFloorGap (s between a site's decals)
		float fluidFloorOut{ 6.0f };        // Inflation.fFluidFloorOut (u): the first decal this far out of the opening, along the floor
		float fluidFloorSpread{ 7.0f };     // Inflation.fFluidFloorSpread (u): the later ones this far round it
		int colonFluidMode{ 2 };           // Inflation.iColonFluidMode: [12/01] 2 = GFO anal emission from the anus itself, 1 = at a rim put on the cut, 0 = named-node API
		bool mirrorOBodyPreset{ true };  // [+ 11/29 13:00] the lower-half copy gets the victim's OBody preset (see OBodyLink.h)
		// [12/05 v43h] the copy is placed with the victim's own reference scale (PlaceObjectAtMe gives 1.0) - the two halves the
		// same size; set before the copy's 3D / ragdoll is built
		bool mirrorRefScale{ true };     // Copy.bMirrorScale
		float spawnDepth{ 3000.0f };
		int maxWaitFrames{ 180 };
		int deathWaitFrames{ 120 };
		// [12/06 v44b] user 16:39: the halves of a split are FLAT whatever FILL HER UP / Soul Gem Oven did - the belly governor takes the swelling
		// off both halves (horizontal and sagittal alike) before they are captured, the sections / organs are the mod's own meshes as made
		// (no organ growth, no gravid uterus, no inflated cut raise); the fill only comes out: 3D CumFX from the openings, the white floor
		// texture under the vagina / anus (FHU), Soul Gem Fragments (SGO)
		bool flatHalves{ true };          // Inflation.bFlatHalves
		float contentsDelay{ 1.0f };      // Inflation.fContentsDelay (s after the split): the vaginal fill's floor texture
		bool sgoGemDrop{ true };          // [+ v43r] Inflation.bSgoGemDrop: Soul Gem Oven gems -> Soul Gem Fragments out of the cut
		float sgoGemDropDelay{ 0.6f };    // [+ v43r] Inflation.fSgoGemDropDelay (s after the split)
		bool organPauseWithWorld{ true };   // [v43q] Hollow.bOrganPauseWithWorld: organ / gut physics does not step while the world is frozen or paused
		bool copyNodeScales{ true };     // [v43q] Cut.bCopyNodeScales: the copy takes the victim's skeleton node scales (player RaceMenu height)
		bool sagittalReweight{ true };   // [v43q] Cut.bSagittalReweight: sagittal halves too - no weight on the other side's (hidden) limb chains
		bool reweightToHalf{ true };  // [+] kept vertices follow only their own half's bones (no stretching at the cut)  // [+] frames to wait for the game's own death before giving up (nothing changed)
		int equipWaitTicks{ 6 };
		// [v49h48n A] user 12/17 04:23: the whole victim showed 0.44-0.62 s before the split. Copy.iEquipWaitTicks is now the MOST the copy waits
		// for its armour 3D: it is assembled as soon as every piece it wears is drawn (ArmorDrawn), at the earliest Copy.iEquipMinTicks
		int equipMinTicks{ 1 };
		int stripWaitTicks{ 1 };   // Copy.iStripWaitTicks: hands emptied -> inventory cleared (was 2; the hands are re-checked every tick anyway)
		int dressWaitTicks{ 1 };   // Copy.iDressWaitTicks: inventory cleared -> armour equipped (was 3; the 12/04 21:29 crash needed the SAME tick)
		// [v49h48n B] Gash.*: the killing weapon's impact (blood burst + decal + flesh sound) round the cut line the moment the victim dies
		bool gashOnDeath{ true };
		int gashPoints{ 4 };
		float gashPickRadius{ 45.0f };   // u from the cut's centre where each pick starts (outside the body)
		float gashPickDepth{ 25.0f };    // how far past the centre a pick reaches
		// [11/30 17:50 perf] Copy.bSpreadAssemble: cut the lower half (copy) in one tick, the upper half + placing the copy in the
		// next - both cuts in one frame were a 190..590 ms freeze per split in the 10-actor brawl ([Perf] log 15:40)
		bool spreadAssemble{ true };
		// [11/30 18:55] Copy.bCorpseBudget: the engine's excess-corpse culling (GMST iRemoveExcessDead[Complex][TotalActor]Count,
		// vanilla 15/20 and 3/20, one corpse every fRemoveExcessDeadTime 10 s) faded out and disabled our lower halves in the
		// 10-actor brawl (WhoFades #15/#16 10 s apart, #27/#28 30 s apart). A split corpse is one corpse in two pieces: the four
		// counts are raised by the number of live lower halves while they exist (runtime only - GMSTs are not saved)
		bool corpseBudget{ true };
		// [v49h74g] Copy.iCorpseClearHours: user 12/25 21:25 - after 24 game hours of sleep every split corpse was gone (21:11:35: on the
		// cell's load the engine deleted the victims - Albert FE328804 'DELETED' at the loading screen's close - with no unequip / script
		// trace before it). The engine clears corpses after GMST iHoursToClearCorpses (24 game hours by default). It is raised to this
		// value at startup (never lowered: a load order that keeps corpses longer stays as it is); 0 = leave the game's value
		int corpseClearHours{ 48 };

		// [Cleanup]
		float cleanupSeconds{ 300.0f };
		float cleanupMinDistance{ 4000.0f };  // a lower half is never removed while the player is closer than this
		int maxActiveSplits{ 8 };
		// [v49h48l] user 12/16 19:18: a split cleaned up leaves no lone upper half behind - the NPC's upper half goes with its lower
		// half (quest / unique / persistent NPCs keep both halves instead), and what the corpse still carried can be taken from a
		// satchel left where it lay
		bool cleanupRemovesUpper{ true };
		bool cleanupLootPouch{ true };
		// [v49h74] Cleanup.bKeepPersistentPairs: a split whose upper half is a persistent reference placed by a plugin (it cannot be taken away
		// safely) is kept whole - both halves - instead of losing its lower half only (user 12/25 14:51: lone upper halves)
		bool cleanupKeepPersistentPairs{ true };
		// [v49h74c] Copy.bQuickLootNgdHead: QuickLoot on Next-Gen Decapitations' severed head shows its body's inventory (as the head's activation does)
		bool quickLootNgdHead{ true };
		// [v49h48o] user 12/17 05:31: the satchel looked out of place - the game's own vegetable sacks (Skyrim.esm MiscSack*, food inside)
		// in its place. Cleanup.sLootContainer = "plugin|form id" of a container; empty or not found = the old satchel search.
		// Default: MiscSackLargeFlat01_NoRespawn (a large sack lying on the floor, no respawn)
		std::string lootContainer{ "Skyrim.esm|10E883" };

		// [Organs]  (needs the organ rig nifs - off until they exist)
		bool organsEnabled{ false };
		int organLayer{ 19 };
		bool organNoSelfCollision{ true };
		bool organSelfCollisionAfterGuard{ true };
		int organGuardTicks{ 20 };
		float organGuardMaxSpeed{ 60.0f };
		float organMaxSpeed{ 900.0f };
		float organMaxSpin{ 20.0f };
		float organAnchorStrength{ 0.6f };
		float havokScale{ 0.0142875f };


		// [CumFX] [12/05 v43g] user 22:33: 3D CumFX's goo rope from the openings of a FILL HER UP-filled split body (CumJet.h)
		bool  cumJet{ true };               // CumFX.bEnabled (needs 3D CumFX installed)
		float cumJetMinFill{ 0.3f };        // CumFX.fMinFill: an opening gushes from this FHU fill (pool fraction) on
		bool  cumJetMouth{ true };          // CumFX.bMouth / bVagina / bAnus: horizontal cut - which openings
		bool  cumJetVagina{ true };
		bool  cumJetAnus{ true };
		float cumJetMouthRadius{ 0.55f };   // CumFX.fMouthRadius / fVaginaRadius / fAnusRadius (u): the stream's thickness
		float cumJetVaginaRadius{ 0.42f };
		float cumJetAnusRadius{ 0.34f };
		float cumJetMouthSpeed{ 55.0f };    // CumFX.fMouthSpeed / fVaginaSpeed / fAnusSpeed (u/s at a gulp's start)
		float cumJetVaginaSpeed{ 70.0f };
		float cumJetAnusSpeed{ 65.0f };
		float cumJetFirstDelay{ 0.8f };     // CumFX.fFirstDelay (s after the cut)
		float cumJetPulsesMin{ 3.0f };      // CumFX.fPulsesMin / fPulsesMax: gulps at a low / a full pool
		float cumJetPulsesMax{ 6.0f };
		float cumJetGushTime{ 0.45f };      // CumFX.fGushTime (s one gulp gushes)
		float cumJetPauseMin{ 0.55f };      // CumFX.fPauseMin / fPauseMax (s of rest between gulps)
		float cumJetPauseMax{ 1.2f };
		bool  cumJetSagittal{ true };       // CumFX.bSagittal: midline cut - stomach / uterus / rectum cut faces, one short thick burst
		float cumJetSagRadius{ 1.3f };      // CumFX.fSagRadius (u), fSagSpeed (u/s), fSagTime (s), fSagDelay (s after the cut)
		float cumJetSagSpeed{ 55.0f };
		float cumJetSagTime{ 1.1f };
		float cumJetSagDelay{ 1.5f };
		int   cumJetSagRopes{ 3 };       // [v43l] CumFX.iSagRopes: ropes side by side in the one burst
		float cumJetGravity{ 1.0f };        // CumFX.fGravity (x 9.8 m/s^2), fDrag (1/s air drag)
		float cumJetDrag{ 0.6f };
		float cumJetLife{ 5.0f };           // CumFX.fLife (s a rope lies after it stopped), fFade (s it fades over)
		float cumJetFade{ 1.5f };
		int   cumJetMaxJobs{ 24 };          // CumFX.iMaxStreams: streams at once (the oldest gives way)
		// [v43h] user 23:53: FluidSuite is not used - 3D CumFX shows what it did. Horizontal cut: the opened uterus pours over the lower
		// half's cut rim (from the uterus' spout on the rim) in a few thick, slow gulps; every rope that lands leaves the white floor texture
		bool  cumJetSpill{ true };          // CumFX.bUterusSpill
		float cumJetSpillRadius{ 0.85f };   // CumFX.fSpillRadius (u), fSpillSpeed (u/s), fSpillTime (s a gulp), fSpillPulsesMin / Max
		float cumJetSpillSpeed{ 16.0f };
		float cumJetSpillTime{ 0.9f };
		float cumJetSpillPulsesMin{ 2.0f };
		float cumJetSpillPulsesMax{ 4.0f };
		bool  cumJetFloorDecal{ true };     // CumFX.bFloorDecal: white floor texture where a rope lands (BodySplitFramework.esp blob sets)
		int   cumJetDecalsPerStream{ 3 };   // CumFX.iDecalsPerStream
		float cumJetMouthY{ 8.9f };         // CumFX.fMouthY / fMouthZ: the mouth in the head bone's frame when no mouth mesh is found
		float cumJetMouthZ{ -1.9f };

		// [12/06 v45a] [Stab] deep stab (user 17:29 / 18:05): a dagger / bare-hand killing blow does not cut the body in two (no blade of
		// that size goes through a trunk) - a short vertical wound down the middle of the belly opens instead (lens-shaped slit over the
		// small / large intestine, a pocket of the cavity texture behind it) and loops of OUR small / large intestine meshes come out
		// through it (rope physics: gravity, the body's own skin, the floor). The belly goes to 0 and the contents drop as on a split.
		bool  stabOn{ true };              // Stab.bEnabled
		std::vector<std::string> stabWeapons{ "dagger", "handtohand" };   // Stab.sWeaponClasses (DFRule classes, lower case)
		float stabChance{ 100.0f };        // Stab.fChance (%)
		bool  stabCorpse{ false };         // Stab.bCorpseHits: a dagger blow on a corpse opens one too
		float stabDelay{ 0.4f };           // Stab.fDelay (s): after the death (the belly's RaceMenu rebuild first)
		float stabZ0{ 0.094f };            // Stab.fZ0 / fZ1: the slit's ends on Pelvis -> Spine2 (bind z, 0..1) - 3BA: z 71 .. 86
		float stabZ1{ 0.765f };
		float stabHalfWidth{ 3.6f };       // Stab.fHalfWidth (u): the slit's widest point (middle) - [v45b] user 19:03 "벌어진 틈새를 더 넓게": was 2.4
		// [v45b 19:16] user: "너무 둥글둥글 - 끝과 끝은 더 샤프하게, 곡선은 부드럽게": the lens' half width = fHalfWidth x (1 - |s|^full)^tip, s = -1..1
		// along it. full > 2 keeps the middle open, tip > 1 draws both ends out to a fine point (no corner: the side's slope runs to 0)
		float stabLensFull{ 2.5f };        // Stab.fLensFull ([v45b 19:21] user "조금 더 날카롭게": 2.2 -> 2.5)
		float stabLensTip{ 1.8f };         // Stab.fLensTip (2.2 / 1.35 -> 2.5 / 1.8)
		// [v45b] user 19:03: two kinds - down (vertical) and across (horizontal, smaller)
		float stabHzChance{ 0.5f };        // Stab.fHorizontalChance (0..1): share of the stabs that open ACROSS the belly
		float stabHzZ{ 0.40f };            // Stab.fHorizontalZ: height of the across slit on Pelvis -> Spine2 (3BA: z 77.8)
		float stabHzLength{ 12.0f };       // Stab.fHorizontalLength (u): its whole length (the down slit: fZ0..fZ1 = 15 u)
		float stabHzHalfWidth{ 2.9f };     // Stab.fHorizontalHalfWidth (u)
		std::string stabPocketModel{ "BodySplitFramework\\Cap\\BSF_StabPocketTpl.nif" };   // [v45b] Stab.sPocketModel: BSF_Cavity.dds (the hollow cut's skin / fat / muscle rim + cavity)
		float stabLipDepth{ 1.4f };        // [v45b] Stab.fLipDepth (u): the wound's wall with the skin / fat / muscle layers (the hollow cut's rim)
		bool  stabBlood{ true };           // [v45b] Stab.bBlood: the wound's finish - the painted blood band on the skin round it (the cut's own)
		float stabBloodLength{ 1.8f };     // Stab.fBloodLength (u) from the wound's edge
		bool  stabSnapEdge{ true };        // Stab.bSnapEdge: the skin's edge vertices slide onto the lens (no saw-tooth), at most fSnapMax
		float stabSnapMax{ 0.9f };         // Stab.fSnapMax (u)
		bool  stabPocket{ true };          // Stab.bPocket: the wound's pocket (cavity texture) behind the slit
		float stabPocketDepth{ 9.0f };     // Stab.fPocketDepth (u) from the outermost surface
		float stabPocketWiden{ 1.7f };     // Stab.fPocketWiden: the pocket's width inside x the rim's
		float stabPocketMargin{ 0.9f };    // Stab.fPocketMargin (u): the rim lies this far past the slit, just under the surface
		bool  stabSfx{ true };             // [v47d] Stab.bSfx: DF's dismember sound when the slit opens (volume: Halves.fCorpseSplitSfxVolume)
		bool  stabFringe{ true };          // [v47b] Stab.bFringe: DF-style finish of the wound's edge (DF gore disc's blood drips on the skin, like Hollow.bFringe)
		float stabFringeLength{ 2.4f };    // [v47b] Stab.fFringeLength (u): how far the drips run out over the skin from the edge
		bool  stabCavity{ true };          // [v47a] Stab.bCavity: behind the wall the hollow abdominal cavity (the midsagittal halves' inner wall) instead of a closed pocket
		float stabCavityScale{ 0.92f };    // [v47a] Stab.fCavityScale: the cavity's size x the body-fitted one (under 1 = a margin inside the body wall)
		bool  stabGut{ true };             // Stab.bGut: loops of the small / large intestine come out through the slit
		int   stabSiLoop{ 18 };            // Stab.iSiLoop: free rope nodes of the small-intestine loop (0 = none)
		int   stabLiLoop{ 5 };             // Stab.iLiLoop: free rope nodes of the large-intestine (transverse colon) loop (0 = none)
		float stabGutGravity{ 1.0f };      // Stab.fGutGravity (x 9.8 m/s2)
		float stabGutDamping{ 0.985f };    // Stab.fGutDamping (velocity kept per 1/120 s)
		float stabGutFriction{ 0.55f };    // Stab.fGutFriction (tangential speed kept on a contact)
		float stabGutRadiusSi{ 0.95f };    // Stab.fGutRadiusSi / Li (u): tube radius for contacts
		float stabGutRadiusLi{ 1.5f };
		float stabGutPush{ 6.0f };         // Stab.fGutPush (u/s): the first push out of the wound (abdominal pressure)
		bool  stabBelly0{ true };          // Stab.bBelly0: the belly to 0 (FHU / SGO4 morphs), contents drop as on a split
		int   stabMax{ 16 };               // Stab.iMax: stabbed corpses kept opened (the oldest is closed again past this)
		bool  stabJets{ true };            // Stab.bJets: the 3D CumFX gush from the openings (as the flat halves)

		// [v49 test build 12/07] plan B for the spilled gut (user 12/07 20:20-20:59): the loops fall and settle with physics, are attached to
		// the body once it has lain still for fPlanBSettle (no constraint fight left to wriggle), and are let go the very frame the body is
		// grabbed or moves - with the body's own speed, so they swing out from where they were instead of being dragged after it.
		bool  bowelPlanB{ false };         // Hollow.bBowelPlanB (0 = the v48 behaviour exactly)
		float planBSettle{ 3.0f };         // Hollow.fPlanBSettle (s): the body still this long (after the spill: upper 8 s, lower fBowelLowerPressEnd) -> attached
		float planBStillSpeed{ 8.0f };     // Hollow.fPlanBStillSpeed (u/s): body bone slower than this (smoothed over 0.05 s) counts as still - a pile creeping does
		float planBStillTurn{ 15.0f };     // Hollow.fPlanBStillTurn (deg/s)
		float planBWakeSpeed{ 35.0f };     // Hollow.fPlanBWakeSpeed (u/s): an attached gut is let go once its body moves faster (same at any frame rate)
		float planBWakeTurn{ 60.0f };      // Hollow.fPlanBWakeTurn (deg/s)
		float planBTeleport{ 60.0f };      // Hollow.fPlanBTeleport (u in one frame): more is a teleport (door / MoveTo) - the gut keeps its pose
		float planBMaxStretch{ 1.25f };    // Hollow.fPlanBMaxStretch: not attached while stretched more (unless twice fPlanBSettle has passed)
		float planBInheritMax{ 1500.0f };  // Hollow.fPlanBInheritMax (u/s): the body speed a woken loop takes over, at most
		bool  planBRelDamp{ true };        // Hollow.bPlanBRelDamp: while the body moves, contact damping / the speed clamp act on the speed RELATIVE to the body
		// [v49h4 12/08] user 12:05 (held half: the hanging loops came along stiffly) - see OrganChain moveSoft. Per second, any frame rate
		bool  planBMoveSoft{ true };       // Hollow.bPlanBMoveSoft: while the body moves, loops OUTSIDE the half swing / trail freely
		float planBMoveDampKeep{ 0.3f };   // Hollow.fPlanBMoveDampKeep: world speed an outside loop keeps after 1 s (before: 0.985 a substep = 0.027 at 60 fps)
		float planBMoveTouchKeep{ 0.3f };  // Hollow.fPlanBMoveTouchKeep: speed against the body a touching outside loop keeps after 1 s (before: 0.5 a substep)
		bool  stabGutPlanB{ false };       // Stab.bGutPlanB: the same for the deep stab's loops
		float stabGutSettleAfter{ 4.0f };  // Stab.fGutSettleAfter (s): not attached before this age (the loops fall out first)
		// [v49 test build] bug 3 (friend's video 12/07 20:32): the horizontal cut's DF drip band (Hollow.bFringe) glared white at some angles and
		// vanished / showed through at some distances. Test switches for NEW cuts (the tester also applies them to the bands already made)
		int   fringeLookMode{ 0 };         // Hollow.iFringeLook: 0 as the template (DF gore, specular 1), 1 weak specular (fFringeSpecWeak), 2 no specular
		float fringeSpecWeak{ 0.25f };     // Hollow.fFringeSpecWeak: specular scale of mode 1
		bool  fringeHidden{ false };       // tester only: the bands are drawn / culled (A/B on the same body)
		// [v49 test build] bugs 1 / 2: the copy's looks vs the victim's ([CopyCheck] lines) and every Next-Gen call ([ModGuard] lines)
		bool  copyCheck{ true };           // Debug.bCopyCheck
		bool  copyCheckNote{ true };       // Debug.bCopyCheckNote: an on-screen note when the copy came out with another sex / race
		// [v49c test build 12/07] user 22:21 / 22:24: the horizontal cut's faces made of the mod's own organ meshes cut on the plane (fixed to the
		// trunk, no collision with the bowel ropes), built by Tools/v49_transverse/trans_section.py - see GeometrySplit AttachTransSection
		bool  transSection{ false };       // Hollow.bTransSection
		std::string transSecUpperModel{ "BodySplitFramework\\Transverse\\BSF_TransSectionUpper.nif" };   // Hollow.sTransSecUpperModel
		std::string transSecLowerModel{ "BodySplitFramework\\Transverse\\BSF_TransSectionLower.nif" };   // Hollow.sTransSecLowerModel
		std::string transSecLiverWedge{ "BodySplitFramework\\Organs\\BSF_Organ_LiverLowerWedge.nif" };   // Hollow.sTransSecLiverWedge ("" = no wedge)
		std::string transSecOrgans{ "Liver,Gallbladder,Stomach,Spleen,Pancreas,Kidney,Psoas" };       // Hollow.sTransSecOrgans: whole organs the section replaces
		float transSecFitMin{ 0.6f };      // Hollow.fTransSecFitMin: smallest radial scale onto this body's ring
		float transSecFitMax{ 1.6f };      // Hollow.fTransSecFitMax
		float transSecMargin{ 0.0f };      // Hollow.fTransSecMargin (u): the outline this much inside the measured inner wall
		bool  transSecPlate{ true };       // Hollow.bTransSecPlate: the upper half's plate (the trunk's section between the organs)

		// [Debug]
		std::uint32_t forceSplitKey{ 0xC7 };  // DirectInput scan code (0xC7 = Home). 0 = off
		bool hud{ false };                    // [EXTRA] short HUD line after each split - [v46d] user 22:20: off by default (a test aid)
		std::uint32_t turntableKey{ 0xC9 };   // [+ v0.9] PageUp: slow turn around both halves with the limbs shaken. 0 = off
		std::uint32_t probeKey{ 0xD1 };       // [+ v0.9] PageDown: hide the last split's meshes one at a time (find a broken mesh). 0 = off
		std::uint32_t observeKey{ 0xCF };     // [EXTRA] End: free camera around the last split (next angle each press). 0 = off
		float observeDistance{ 70.0f };

		static Settings& Get()
		{
			static Settings s;
			return s;
		}

		void Load();
		void ReloadTestTerrain();  // [+ v33o] the Tester.*TestTerrain* keys again from the main INI (pieces can be changed without a restart)
		bool SaveTester() const;  // [EXTRA] writes BodySplitFramework_Tester.ini (values changed in the tester)
		std::string TesterSnapshot() const;   // [v49h49g] that file's text for the current values (the tester's auto-save)

		static constexpr const char* kMainIni = "Data/SKSE/Plugins/BodySplitFramework.ini";
		static constexpr const char* kTesterIni = "Data/SKSE/Plugins/BodySplitFramework_Tester.ini";
	};
}
