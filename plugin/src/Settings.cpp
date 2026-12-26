#include "Settings.h"

#include "IniFile.h"

#include <variant>

namespace BSF
{
	namespace
	{
		using Ptr = std::variant<bool*, float*, int*, std::uint32_t*, std::string*>;
		struct Bind
		{
			const char* key;
			Ptr ptr;
			bool tester;  // adjustable in the tester -> written to the tester INI
		};

		std::vector<Bind> Binds(Settings& s)
		{
			return {
				{ "General.bEnabled", &s.enabled, true },
				{ "General.bExcludePlayer", &s.excludePlayer, true },   // [v46c]
				{ "General.bExcludeFollowers", &s.excludeFollowers, true },   // [v46d]
				{ "PDA.bEnable", &s.pdaBridge, true },          // [v49h25]
				{ "PDA.bForceDeath", &s.pdaForceDeath, true },
				{ "PDA.bLowerScene", &s.pdaLowerScene, true },
				{ "PDA.bTagFilter", &s.pdaTagFilter, true },
				{ "PDA.bDropOrgans", &s.pdaDropOrgans, true },   // [v49h30]
				{ "PDA.bUpperPairOnly", &s.pdaUpperPairOnly, true },   // [v49h33]
				{ "PDA.bEndingHalves", &s.pdaEndingHalves, true },   // [v49h34]
				{ "PDA.bHorizStakeHookOnly", &s.pdaHorizStakeHookOnly, true },   // [v49h50]
				{ "PDA.bHorizStakeOnly", &s.pdaHorizStakeOnly, true },           // [v49h75]
				{ "PDA.bJoinLineage", &s.pdaJoinLineage, false },                // [v49h75]
				{ "PDA.bSagStakeOnly", &s.pdaSagStakeOnly, true },               // [v49h59]
				{ "Physics.bStripGuard", &s.stripGuardAll, true },               // [v49h60]
				{ "Restore.bKeepSplits", &s.restoreSplits, true },   // [v49h38]
				{ "Restore.bLostCopyAsCorpse", &s.restoreLostCopyAsCorpse, false },   // [v49h70]
				{ "Restore.bOrganPlaces", &s.restoreOrgans, true },
				{ "Restore.bPools", &s.restorePools, true },
				{ "Restore.fPoolGrowMult", &s.restorePoolGrow, true },
				{ "Restore.fDelay", &s.restoreDelay, true },
				{ "Restore.bStabs", &s.restoreStabs, true },
				{ "Restore.fPoseMaxMove", &s.restorePoseMaxMove, true },   // [v49h41]
				{ "General.bDebugLog", &s.debugLog, true },
				{ "Compat.bDisableEbtSpasm", &s.disableEbtSpasm, true },
				{ "General.bDryRun", &s.dryRun, true },

				{ "Trigger.fChance", &s.chance, true },
				{ "Trigger.bRequirePowerAttack", &s.requirePowerAttack, true },
				{ "Trigger.fHitWindowSec", &s.hitWindowSec, true },
				{ "Trigger.bPlayerAttackerOnly", &s.playerAttackerOnly, true },
				{ "Trigger.bDfRules", &s.dfRules, true },
				{ "Trigger.fDfPrecisionMult", &s.dfPrecisionMult, true },
				{ "Trigger.fDfChanceMult", &s.dfChanceMult, true },
				{ "Trigger.fDfTorsoPrecisionMult", &s.dfTorsoPrecisionMult, true },
				{ "Trigger.fDfTorsoChanceMult", &s.dfTorsoChanceMult, true },
				{ "Trigger.fDfTorsoBelow", &s.dfTorsoBelow, true },
				{ "Trigger.bDfTorsoMulti", &s.dfTorsoMulti, true },
				{ "Trigger.fDfDirectHit", &s.dfDirectHit, true },
				{ "Trigger.bDfBladeThroughArm", &s.dfBladeThroughArm, true },   // [v49h49g]
				{ "Trigger.fDfBladeReach", &s.dfBladeReach, true },
				{ "Trigger.fDfBladeTip", &s.dfBladeTip, true },
				{ "Trigger.fDfBladeTorsoRadius", &s.dfBladeTorsoRadius, true },
				{ "Trigger.fDfTorsoAbove", &s.dfTorsoAbove, true },

				{ "Cut.sAnchorBone", &s.anchorBone, false },
				{ "Cut.sTowardBone", &s.towardBone, false },
				{ "Cut.fAnchorFraction", &s.anchorFraction, true },
				{ "Cut.bInflatedCutRaise", &s.inflatedCutRaise, true },
				{ "Cut.fInflatedCutThreshold", &s.inflatedCutThreshold, true },
				{ "Cut.fInflatedCutRelThreshold", &s.inflatedCutRelThreshold, true },
				{ "Cut.fInflatedCutBreastBulge", &s.inflatedCutBreastBulge, true },
				{ "Cut.fInflatedCutBreastMargin", &s.inflatedCutBreastMargin, true },
				{ "Cut.fInflatedCutMargin", &s.inflatedCutMargin, true },
				{ "Cut.fInflatedCutMaxRaise", &s.inflatedCutMaxRaise, true },
				{ "Cut.fInflatedCutStrip", &s.inflatedCutStrip, true },
				{ "Cut.fTiltDeg", &s.tiltDeg, true },
				{ "Cut.fRollDeg", &s.rollDeg, true },
				{ "Cut.fOffset", &s.offset, true },
				{ "Cut.fRollFromSwing", &s.rollFromSwing, true },
				{ "Cut.fTiltJitter", &s.tiltJitter, true },
				{ "Cut.bUseVictimShapes", &s.useVictimShapes, true },
				{ "Cut.fWatchSeconds", &s.watchSeconds, false },
				{ "Cut.bOneCutPerFrame", &s.oneCutPerFrame, false },   // [v49h69]
				{ "Cut.fOneCutMaxWait", &s.oneCutMaxWait, false },     // [v49h69]
				{ "Cut.fOneCutJobMs", &s.oneCutJobMs, false },         // [v49h69]
				{ "Cut.fNewShapeSettle", &s.newShapeSettle, true },
				{ "Cut.bWatchSwapEveryTick", &s.watchSwapEveryTick, false },
				{ "Cut.bStickyRebuilt", &s.stickyRebuilt, true },             // [v49h66]
				{ "Cut.iStickyRebuiltStreak", &s.stickyRebuiltStreak, true },  // [v49h66]
				{ "Cut.fStickyRebuiltWindow", &s.stickyRebuiltWindow, true },  // [v49h66]
				{ "Cut.bKeepLimbs", &s.keepLimbs, true },
				{ "Cut.bOverlapEdge", &s.overlapEdge, true },
				{ "Cut.bSnapEdge", &s.snapEdge, true },
				{ "Cut.bRepairSeamPalettes", &s.repairSeamPalettes, true },
				{ "Halves.bSyncLoot", &s.syncLoot, true },
				{ "Halves.bLootFromLower", &s.lootFromLower, true },
				{ "Halves.bSilenceCopyVoice", &s.silenceCopyVoice, true },
				{ "Halves.bCorpseSplitSfx", &s.corpseSplitSfx, true },
				{ "Halves.fCorpseSplitSfxVolume", &s.corpseSplitSfxVolume, true },
				{ "Halves.bSplitSfxLive", &s.splitSfxLive, true },
				{ "Cut.bExtendPalette", &s.extendPalette, true },

				{ "Cap.bEnabled", &s.capEnabled, true },
				{ "Cap.sUpperModel", &s.capUpperModel, false },
				{ "Cap.sLowerModel", &s.capLowerModel, false },
				{ "Cap.sShapeName", &s.capShapeName, false },
				{ "Cap.fCavityDepth", &s.cavityDepth, true },
				{ "Cap.bAutoFit", &s.capAutoFit, true },
				{ "Cap.fFitMargin", &s.capFitMargin, true },
				{ "Cap.bContourFit", &s.capContourFit, true },
				{ "Physics.fLaunchMaxSpeed", &s.launchMaxSpeed, true },
				{ "Physics.fLaunchGuardSeconds", &s.launchGuardSeconds, true },
				{ "Gore.bCull", &s.goreCull, true },
				{ "Gore.fCollapseScale", &s.goreCollapseScale, true },
				{ "Gore.fCullWeight", &s.goreCullWeight, true },
				{ "Cap.fArmorMaxScale", &s.capArmorMaxScale, true },
				{ "Cap.fContourBand", &s.capContourBand, true },
				{ "Cap.fContourMaxRadius", &s.capContourMaxRadius, true },
				{ "Cap.iTexture", &s.capTexture, true },
				{ "Cap.sFleshDiffuse", &s.capFleshDiffuse, false },
				{ "Cap.sFleshNormal", &s.capFleshNormal, false },
				{ "Cap.fBulge", &s.capBulge, true },
				{ "Cap.fLipDepth", &s.capLipDepth, true },
				{ "Cap.fLumps", &s.capLumps, true },
				{ "Cap.fGapTolerance", &s.capGapTolerance, true },
				{ "Cap.bSpineBone", &s.capSpineBone, true },
				{ "Cap.fSpineRadius", &s.capSpineRadius, true },
				{ "Cap.fSpineProtrude", &s.capSpineProtrude, true },
				{ "Cap.bCopyBodyWeights", &s.capCopyBodyWeights, true },
				{ "Cap.bCopyBodyBind", &s.capCopyBodyBind, true },
				{ "Hollow.bEnabled", &s.hollowEnabled, true },
				{ "Hollow.bFemaleOnly", &s.hollowFemaleOnly, true },
				{ "Hollow.sUpperModel", &s.hollowUpperModel, false },
				{ "Hollow.sLowerModel", &s.hollowLowerModel, false },
				{ "Hollow.sShapeName", &s.hollowShapeName, false },
				{ "Hollow.fRimThickness", &s.hollowRimThickness, true },
				{ "Hollow.fDepthUpper", &s.hollowDepthUpper, true },
				{ "Hollow.fDepthLower", &s.hollowDepthLower, true },
				{ "Hollow.fGrowMax", &s.hollowGrowMax, true },
				{ "Hollow.fDeepInset", &s.hollowDeepInset, true },
				{ "Hollow.fMaxDepthUpper", &s.hollowMaxDepthUpper, true },
				{ "Hollow.fMaxDepthLower", &s.hollowMaxDepthLower, true },
				{ "Hollow.bBoneCaps", &s.hollowBoneCaps, true },
				{ "Hollow.fWallInset", &s.hollowWallInset, true },
				{ "Hollow.fCloseStart", &s.hollowCloseStart, true },
				{ "Hollow.fBoneMargin", &s.hollowBoneMargin, true },
				{ "Hollow.bFringe", &s.hollowFringe, true },
				{ "Hollow.bArmorSection", &s.hollowArmorSection, true },
				{ "Hollow.bArmorTuck", &s.hollowArmorTuck, true },
				{ "Hollow.fArmorTuckDepth", &s.hollowArmorTuckDepth, true },
				{ "Hollow.fArmorTuckFit", &s.hollowArmorTuckFit, true },
				{ "Hollow.bRefBody", &s.hollowRefBody, true },
				{ "Hollow.iRefBodyMinBins", &s.hollowRefBodyMinBins, true },
				{ "Hollow.bDeepNoLimbs", &s.hollowDeepNoLimbs, true },
				{ "Hollow.fLimbFadeStart", &s.hollowLimbFadeStart, true },
				{ "Hollow.fLimbFadeEnd", &s.hollowLimbFadeEnd, true },
				{ "Debug.bTraceMorphs", &s.traceMorphs, true },
				{ "Debug.bDumpRaceMeshes", &s.dumpRaceMeshes, true },
				{ "Debug.bPerfLog", &s.perfLog, true },
				{ "Debug.bFrameProbe", &s.frameProbe, false },   // [v49h29] frame-time recorder
				{ "Debug.fFrameProbeSeconds", &s.frameProbeSeconds, false },
				{ "Debug.bPreloadModels", &s.preloadModels, true },   // [v49h4]
				{ "Tester.sCreatureRaces", &s.testCreatureRaces, false },
				{ "Tester.sVictimRaces", &s.testVictimRaces, false },
				{ "Tester.bAttackAutoCam", &s.testAttackAutoCam, true },
				{ "Tester.iForceDeathCut", &s.testForceDeathCut, true },   // [v49h49r]
				{ "Tester.iForceDeathWho", &s.testForceDeathWho, true },   // [v49h49r]
				{ "Tester.sTestTerrainPieces", &s.testTerrainPieces, false },
				{ "Tester.sTestTerrainCatalogue", &s.testTerrainCatalogue, false },
				{ "Tester.fTestTerrainSink", &s.testTerrainSink, false },
				{ "Tester.fTestTerrainSpacing", &s.testTerrainSpacing, false },
				{ "Tester.iTestTerrainCount", &s.testTerrainCount, false },
				{ "Tester.fTestTerrainStand", &s.testTerrainStand, false },
				{ "Debug.bFrameFadeLock", &s.frameFadeLock, true },
				{ "Copy.bWeaponLandFix", &s.weaponLandFix, true },
				{ "Copy.bQuickLootLower", &s.quickLootLower, true },
				{ "Hollow.bNoBodyEstimate", &s.hollowNoBodyEstimate, true },
				{ "Hollow.fNoBodyRadiusMale", &s.hollowNoBodyRadiusMale, true },
				{ "Hollow.fNoBodyRadiusFemale", &s.hollowNoBodyRadiusFemale, true },
				{ "Hollow.sFringeUpperModel", &s.hollowFringeUpperModel, false },
				{ "Hollow.sFringeLowerModel", &s.hollowFringeLowerModel, false },
				{ "Hollow.sFringeShape", &s.hollowFringeShape, false },
				{ "Hollow.fFringeLength", &s.hollowFringeLength, true },
				{ "Hollow.fFringeLift", &s.hollowFringeLift, true },
				{ "Hollow.bSkinBlood", &s.skinBlood, true },
				{ "Hollow.sSkinBloodUpperModel", &s.skinBloodUpperModel, false },
				{ "Hollow.sSkinBloodLowerModel", &s.skinBloodLowerModel, false },
				{ "Hollow.sSkinBloodShape", &s.skinBloodShape, false },
				{ "Hollow.fSkinBloodLength", &s.skinBloodLength, true },
				{ "Hollow.fSkinBloodLift", &s.skinBloodLift, true },
				{ "Hollow.fLateralMax", &s.hollowLateralMax, true },
				{ "Hollow.fMinThickness", &s.hollowMinThickness, true },
				{ "Hollow.bNeckBone", &s.neckBone, true },
				{ "Cut.bHipSheathToLower", &s.hipSheathToLower, true },
				{ "Blood.bDfSpray", &s.dfSpray, true },
				{ "Blood.bLowerPool", &s.lowerPool, true },
				{ "Blood.bUpperPool", &s.upperPool, true },
				{ "Blood.fDfSprayLift", &s.dfSprayLift, true },
				{ "Blood.bStumpBlood", &s.stumpBlood, true },
				{ "Blood.fStumpBloodLength", &s.stumpBloodLength, true },
				{ "Blood.fStumpNeckLength", &s.stumpNeckLength, true },
				{ "Blood.fStumpBloodLift", &s.stumpBloodLift, true },
				{ "Blood.iLowerPoolSteps", &s.lowerPoolSteps, true },
				{ "Blood.fLowerPoolDelay", &s.lowerPoolDelay, true },
				{ "Blood.fLowerPoolPickLift", &s.lowerPoolPickLift, true },
				{ "Blood.iLowerPoolPoints", &s.lowerPoolPoints, true },
				{ "Blood.fLowerPoolOutward", &s.lowerPoolOutward, true },
				{ "Blood.fLowerPoolSpread", &s.lowerPoolSpread, true },
				{ "Blood.fLowerPoolInterval", &s.lowerPoolInterval, true },
				{ "Blood.iDfSprayPoints", &s.dfSprayPoints, true },
				{ "Blood.fDfSprayInit", &s.dfSprayInit, true },
				{ "Blood.fDfSprayInterval", &s.dfSprayInterval, true },
				{ "Blood.fDfSprayRing", &s.dfSprayRing, true },
				{ "Blood.fDfSprayCutRadius", &s.dfSprayCutRadius, true },
				{ "Blood.iDfSprayMaxPoints", &s.dfSprayMaxPoints, false },   // [v49h26] caps: not tester keys (the tester INI cannot undo them)
				{ "Blood.iDfSprayBudget", &s.dfSprayBudget, false },
				{ "Blood.fDfSprayMaxDistance", &s.dfSprayMaxDistance, false },
				{ "Blood.bDfSprayTrace", &s.dfSprayTrace, false },
				{ "Blood.iLowerPoolMaxSteps", &s.lowerPoolMaxSteps, false },
				{ "Sagittal.iBrainBleedMaxPoints", &s.brainBleedMaxPoints, false },
				{ "Blood.bDbfPool", &s.dbfPool, false },   // [v49h28] Dynamic Bloodpool Framework
				{ "Blood.sDbfProfile", &s.dbfProfile, false },
				{ "Blood.fDbfScale", &s.dbfScale, false },
				{ "Blood.fDbfDurationMult", &s.dbfDurationMult, false },
				{ "Blood.fDbfSpread", &s.dbfSpread, false },
				{ "Blood.fDbfStartOffset", &s.dbfStartOffset, true },   // [v49h50]
				{ "Blood.bDbfProbe", &s.dbfProbe, true },               // [v49h50]
				{ "Blood.iDbfPoolsPerCut", &s.dbfPoolsPerCut, false },
				{ "Blood.fDbfExtraScale", &s.dbfExtraScale, false },
				{ "Blood.fDbfMaxDistance", &s.dbfMaxDistance, false },
				{ "Blood.bDbfAlsoEbt", &s.dbfAlsoEbt, false },
				{ "Hollow.sNeckBoneModel", &s.neckBoneModel, false },
				{ "Hollow.sNeckBoneShape", &s.neckBoneShape, false },
				{ "Hollow.fNeckBoneSize", &s.neckBoneSize, true },
				{ "Hollow.fNeckBonePos", &s.neckBonePos, true },
				{ "Hollow.sBoneCapModel", &s.hollowBoneCapModel, false },
				{ "Hollow.sBoneCapShape", &s.hollowBoneCapShape, false },
				{ "Hollow.bBones", &s.hollowBones, true },
				{ "Hollow.sBonesModel", &s.hollowBonesModel, false },
				{ "Hollow.sBonesShape", &s.hollowBonesShape, false },
				{ "Hollow.fBonesRefRadius", &s.hollowBonesRefRadius, false },
				{ "Hollow.fBonesMinScale", &s.hollowBonesMinScale, true },
				{ "Hollow.fBonesMaxScale", &s.hollowBonesMaxScale, true },
				{ "Hollow.bBackMuscles", &s.hollowBackMuscles, true },
				{ "Hollow.sBackMusclesModel", &s.backMusclesModel, false },
				{ "Hollow.sBackMusclesShape", &s.backMusclesShape, false },
				{ "Hollow.sBackMuscleCapModel", &s.backMuscleCapModel, false },
				{ "Hollow.sBackMuscleCapShape", &s.backMuscleCapShape, false },
				{ "Hollow.bWallMuscles", &s.hollowWallMuscles, true },   // [v49h22]
				{ "Hollow.sWallMusclesModel", &s.wallMusclesModel, false },
				{ "Hollow.sWallMusclesShape", &s.wallMusclesShape, false },
				{ "Hollow.sWallMuscleCapModel", &s.wallMuscleCapModel, false },
				{ "Hollow.sWallMuscleCapShape", &s.wallMuscleCapShape, false },
				{ "Hollow.fWallFatFrac", &s.wallFatFrac, true },
				{ "Hollow.fWallFatMin", &s.wallFatMin, true },
				{ "Hollow.fWallFatMax", &s.wallFatMax, true },
				{ "Hollow.fWallMuscleMax", &s.wallMuscleMax, true },
				{ "Hollow.fWallRectusMax", &s.wallRectusMax, true },
				{ "Hollow.fWallInnerGap", &s.wallInnerGap, true },
				{ "Hollow.fWallMuscleBand", &s.wallMuscleBand, true },
				{ "Hollow.bWallMuscleWallWeights", &s.wallMuscleWallWeights, true },   // [v49h23]
				{ "Hollow.bArmorTuckSag", &s.hollowArmorTuckSag, true },   // [v49h23]
				{ "Sagittal.fArmorOrganMargin", &s.sagArmorOrganMargin, true },   // [v49h23]
				{ "Hollow.bOrganGuardInner", &s.organGuardInner, true },
				{ "Hollow.bAnatomicWall", &s.hollowAnatomicWall, true },
				{ "Hollow.bOrgans", &s.hollowOrgans, true },
				{ "Hollow.sOrganModels", &s.organModels, false },
				{ "Hollow.sOrganFemaleModels", &s.organFemaleModels, false },
				{ "Hollow.sOrganShape", &s.organShape, false },
				{ "Hollow.sOrganAutoModels", &s.organAutoModels, false },
				{ "Hollow.bOrganPhysics", &s.organPhysics, true },
				{ "Hollow.bRopeThreads", &s.ropeThreads, true },
				{ "Hollow.bRopeAsync", &s.ropeAsync, true },
				{ "Hollow.fOrganJiggle", &s.organJiggle, true },
				{ "Hollow.bOrganSkinGuard", &s.organSkinGuard, false },
				{ "Hollow.bOrganAutoPhysics", &s.organAutoPhysics, true },
				{ "Hollow.fRopeArmorShell", &s.ropeArmorShell, false },
				{ "Hollow.fRopeStallAge", &s.ropeStallAge, false },
				{ "Hollow.fRopeStallP95", &s.ropeStallP95, false },
				{ "Hollow.sOrganScenarioWeights", &s.organScenarioWeights, true },
				{ "Hollow.iOrganScenario", &s.organScenario, true },
				{ "Hollow.bSplitSiFull", &s.splitSiFull, true },
				{ "Inflation.bUterusShrinkWithBelly", &s.uterusShrinkWithBelly, true },
				{ "Inflation.fUterusShrinkFloor", &s.uterusShrinkFloor, true },

				{ "Blood.bOverlay", &s.bloodOverlay, true },
				{ "Blood.iWoundLevel", &s.woundLevel, true },
				{ "Blood.sUpperOverlay", &s.bloodUpperOverlay, false },
				{ "Blood.sLowerOverlay", &s.bloodLowerOverlay, false },
				{ "Blood.sFlatNormal", &s.bloodFlatNormal, false },
				{ "Blood.bNoRimAlpha", &s.bloodNoRimAlpha, true },
				{ "Blood.bOwnShader", &s.bloodOwnShader, true },
				{ "Blood.bSkinBloodOverlay", &s.skinBloodOverlay, true },
				{ "Blood.bSkinBloodPaint", &s.skinBloodPaint, true },
				{ "Blood.sSkinBloodPaintModel", &s.skinBloodPaintModel, false },
				{ "Blood.fSkinBloodPaintLength", &s.skinBloodPaintLength, true },
				{ "Blood.fSkinBloodPaintLift", &s.skinBloodPaintLift, true },
				{ "Blood.bHorizontalPaint", &s.cutPaintHoriz, true },             // [v49h49x]
				{ "Blood.fHorizEdgeBead", &s.paintEdgeBead, true },
				{ "Blood.fHorizEdgeBeadWidth", &s.paintEdgeBeadWidth, true },
				{ "Blood.fHorizEdgeCurl", &s.paintEdgeCurl, true },
				{ "Blood.fHorizPaintArmWeight", &s.paintArmWeight, true },
				{ "Blood.fHorizPaintLegWeight", &s.paintLegWeight, true },
				{ "Blood.fHorizPaintLength", &s.paintHorizLength, true },
				{ "Blood.sHorizPaintTexture", &s.paintHorizTexture, false },
				{ "Blood.sHorizPaintNormal", &s.paintHorizNormal, false },        // [v49h49y]
				{ "Blood.bHorizPaintRingCentre", &s.paintHorizRingCentre, true },
				{ "Blood.bPaintDump", &s.paintDump, true },   // [v49h66] default 0                          // [v49h49z]
				{ "Blood.bPaintDebugTexture", &s.paintDebugTexture, true },          // [v49h49z]
				{ "Blood.bTexSwapClear", &s.texSwapClear, true },                    // [v49h50]
				{ "Blood.bPaintArmour", &s.paintArmour, true },                      // [v49h50]
				{ "Blood.fPaintArmourMaxOff", &s.paintArmourMaxOff, true },          // [v49h50]
				{ "Hollow.fUnderSkinBand", &s.underSkinBand, true },                 // [v49h50]
				{ "Hollow.fUnderSkinInset", &s.underSkinInset, true },               // [v49h50]
				{ "Hollow.fUnderSkinMargin", &s.underSkinMargin, true },             // [v49h50]
				{ "Debug.bRestoreStretch", &s.restoreStretch, true },                // [v49h50]
				{ "Debug.bHangStack", &s.hangStack, true },                          // [v49h54]
				{ "Debug.bBendProbe", &s.bendProbe, true },                          // [v49h62]
				{ "Debug.bGenWatch", &s.genWatch, false },                          // [v49h71] not a tester key
				{ "Restore.bWatchCorpses", &s.watchCorpses, false },                // [v49h72]
				{ "Restore.bWaitAbsentVictims", &s.waitAbsentVictims, false },      // [v49h72]
				{ "Restore.bLiftSunkHalves", &s.liftSunkHalves, false },            // [v49h73]
				{ "Debug.bGraphSinks", &s.debugGraphSinks, true },                   // [v49h65]
				{ "Debug.bTreeCheck", &s.treeCheck, false },                        // [v49h67] not a tester key
				{ "Debug.fTreeCheckInterval", &s.treeCheckInterval, false },        // [v49h68]
				{ "Debug.bHangDump", &s.hangDump, false },                          // [v49h68]
				{ "PDA.bKeepGutFill", &s.pdaKeepGutFill, true },                     // [v49h54]
				{ "Organs.bGutFill", &s.gutFill, true },                             // [v49h50]
				{ "Organs.sGutFillModel", &s.gutFillModel, false },
				{ "Organs.sGutFillShape", &s.gutFillShape, false },
				{ "Organs.fGutFillTop", &s.gutFillTop, true },
				{ "Organs.fGutFillMargin", &s.gutFillMargin, true },
				{ "Organs.fGutFillFill", &s.gutFillFill, true },
				{ "Organs.fGutFillDropEdge", &s.gutFillDropEdge, true },
				{ "Blood.bNoCsTranslucency", &s.noCsTranslucency, true },            // [v49h49z]
				{ "Blood.sSkinBloodOvTexture", &s.skinBloodOvTexture, false },
				{ "Blood.iSkinBloodOvVariants", &s.skinBloodOvVariants, true },
				{ "Blood.fSkinBloodOvLength", &s.skinBloodOvLength, true },
				{ "Blood.fSkinBloodOvSpecular", &s.skinBloodOvSpecular, true },
				{ "Blood.bPdagxBleed", &s.pdagxBleed, true },
				{ "Blood.fPdagxBleedSeconds", &s.pdagxBleedSeconds, true },
				{ "Blood.sPdagxBleedEvent", &s.pdagxBleedEvent, false },

				{ "Physics.sUpperRagdollRoot", &s.upperRagdollRoot, false },
				{ "Physics.bDisableHiddenCollision", &s.disableHiddenCollision, true },
				{ "Physics.fHiddenMassDivisor", &s.hiddenMassDivisor, true },
				{ "Physics.fHiddenDamping", &s.hiddenDamping, true },
				{ "Physics.fHiddenMaxSpeed", &s.hiddenMaxSpeed, true },
				{ "Physics.bHiddenKeyframe", &s.hiddenKeyframe, true },
				{ "Physics.fHiddenKeyframeMassDivisor", &s.hiddenKeyframeMassDivisor, true },
				{ "Physics.fKeyframeRunawayUp", &s.keyframeRunawayUp, true },
				{ "Physics.fKeyframeRunawaySeconds", &s.keyframeRunawaySeconds, true },
				{ "Physics.fKeyframeGapGuard", &s.keyframeGapGuard, true },
				{ "Physics.fKeyframeGapSeconds", &s.keyframeGapSeconds, true },
				{ "Physics.bKeyframeOffWhenGrabbed", &s.keyframeOffWhenGrabbed, true },
				{ "Physics.bKeyframePassive", &s.keyframePassive, true },
				{ "Physics.fKeyframePassiveDamping", &s.keyframePassiveDamping, true },
				{ "Physics.fKeyframeDriftSpeed", &s.keyframeDriftSpeed, true },
				{ "Physics.fKeyframeDriftSeconds", &s.keyframeDriftSeconds, true },
				{ "Physics.fKeyframeDriftAfter", &s.keyframeDriftAfter, true },
				{ "Physics.bHiddenGhostAtRest", &s.hiddenGhostAtRest, true },
				{ "Physics.fHiddenGhostSpeed", &s.hiddenGhostSpeed, true },
				{ "Physics.fHiddenGhostStill", &s.hiddenGhostStill, true },
				{ "Physics.fHiddenGhostMinAge", &s.hiddenGhostMinAge, true },
				{ "Physics.fHiddenGhostDamping", &s.hiddenGhostDamping, true },
				{ "Physics.bScaleKicks", &s.scaleKicks, true },
				{ "Physics.fMaxSpasmUpSpeed", &s.maxSpasmUpSpeed, true },
				{ "Physics.bInheritMomentum", &s.inheritMomentum, true },
				{ "Physics.iJointMode", &s.jointMode, true },
				{ "Physics.bRequireSever", &s.requireSever, true },
				{ "Physics.bHalvesCollide", &s.halvesCollide, true },
				{ "Physics.fGuardSeconds", &s.guardSeconds, true },
				{ "Physics.fSeparationSpeed", &s.separationSpeed, true },
				{ "Physics.fApartSpeed", &s.apartSpeed, false },
				{ "Physics.fApartLowerScale", &s.apartLowerScale, false },
				{ "Physics.fApartMinGap", &s.apartMinGap, false },
				{ "Physics.fApartNudge", &s.apartNudge, false },
				{ "Physics.bHitPhysics", &s.hitPhysics, true },
				{ "Physics.bUsePrecision", &s.usePrecision, false },
				{ "Physics.fHitMaxLever", &s.hitMaxLever, false },
				{ "Physics.fHitMaxSpin", &s.hitMaxSpin, false },
				{ "Physics.fHitMaxSpeed", &s.hitMaxSpeed, false },
				{ "Physics.fHitDownMult", &s.hitDownMult, false },
				{ "Physics.bHitAxisLever", &s.hitAxisLever, true },
				{ "Physics.bHitNearestBone", &s.hitNearestBone, true },
				{ "Physics.bBlowMomentum", &s.blowMomentum, true },
				{ "Physics.fBlowArmMass", &s.blowArmMass, false },
				{ "Physics.fBlowWeaponShare", &s.blowWeaponShare, false },
				{ "Physics.fBlowKgPerWeight", &s.blowKgPerWeight, false },
				{ "Physics.fBlowDefaultSpeed", &s.blowDefaultSpeed, false },
				{ "Physics.fBlowMinSpeed", &s.blowMinSpeed, false },
				{ "Physics.fBlowMaxSpeed", &s.blowMaxSpeed, false },
				{ "Physics.fBlowCutShare", &s.blowCutShare, true },
				{ "Physics.fBlowStrength", &s.blowStrength, true },
				{ "Trigger.bSplitRanged", &s.splitRanged, true },
				{ "Trigger.bSplitMagic", &s.splitMagic, true },
				{ "Physics.fDeathPushSpeed", &s.deathPushSpeed, true },
				{ "Physics.bSkipDeathAnim", &s.skipDeathAnim, true },
				{ "Physics.bRagdollDeaths", &s.ragdollDeaths, true },           // [v49h48o]
				{ "Physics.bRagdollDeathPush", &s.ragdollDeathPush, true },     // [v49h48o]
				{ "Physics.bRagWatch", &s.ragWatch, true },                     // [v49h48p]
				{ "Debug.bCutGivenAwayLog", &s.cutGivenAwayLog, true },          // [v49h48r]
				{ "PDA.bHideBeheadedHead", &s.pdaHideBeheadedHead, true },        // [v49h48r]
				{ "PDA.bHeldMotionLog", &s.pdaHeldMotionLog, true },              // [v49h48r]
				{ "PDA.bHeldRemnantGuard", &s.pdaHeldRemnantGuard, true },        // [v49h48t]
				{ "PDA.bHeldUndoReset", &s.pdaHeldUndoReset, true },              // [v49h49j]
				{ "PDA.bHeldEquipPutBack", &s.pdaHeldEquipPutBack, true },        // [v49h49m]
				{ "PDA.bEventSequence", &s.pdaEventSeq, true },                   // [v49h49m]
				{ "PDA.bEndingWounds", &s.pdaEndingWounds, true },
				{ "PDA.bHoldDeadFace", &s.pdaHoldDeadFace, true },                // [v49h49x]
				{ "PDA.iEventStage", &s.pdaEventStage, true },
				{ "PDA.fEventDelay", &s.pdaEventDelay, false },
				{ "PDA.bHeldStripLower", &s.pdaHeldStripLower, true },            // [v49h49m]
				{ "PDA.bSagittalRejoin", &s.pdaSagRejoin, true },                 // [v49h49]
				{ "PDA.bSeamOverlay", &s.pdaSeamOverlay, true },                  // [v49h49v]
				{ "PDA.bSeamOverlayFace", &s.pdaSeamOverlayFace, true },          // [v49h49y]
				{ "PDA.bGutBodyRemovesBowel", &s.pdaGutBodyNoBowel, true },       // [v49h49v]
				{ "PDA.bKeepLowerEnabled", &s.pdaKeepLowerEnabled, true },        // [v49h49w]
				{ "PDA.bMoveMultiStake", &s.pdaMoveMultiStake, true },            // [v49h49w]
				{ "PDA.fMultiStakeAway", &s.pdaMultiStakeAway, true },            // [v49h49w]
				{ "PDA.bSagittalEventFirst", &s.pdaSagEventFirst, true },          // [v49h49t]
				{ "PDA.fSagittalJoinWait", &s.pdaSagJoinWait, true },              // [v49h49t]
				{ "PDA.bSeam", &s.pdaSeam, true },
				{ "PDA.fSeamWidth", &s.pdaSeamWidth, true },
				{ "PDA.fSeamLift", &s.pdaSeamLift, false },
				{ "PDA.fStitchSpacing", &s.pdaStitchSpacing, true },
				{ "PDA.fStitchScale", &s.pdaStitchScale, true },
				{ "PDA.fStitchThickness", &s.pdaStitchThickness, true },        // [v49h49y 2]
				{ "PDA.bSeamMeshThreads", &s.pdaSeamMeshThreads, true },
				{ "PDA.fSeamJoinGap", &s.pdaSeamJoinGap, false },
				{ "PDA.bSeamOverMouth", &s.pdaSeamOverMouth, true },
				{ "PDA.fSeamMouthClear", &s.pdaSeamMouthClear, false },
				{ "PDA.fSeamLipStitchClear", &s.pdaSeamLipStitchClear, false },   // [v49h49b]
				{ "PDA.bSeamUnderGenitals", &s.pdaSeamGenitalLines, true },    // [v49h49d]
				{ "PDA.fSeamUnderDepth", &s.pdaSeamUnderDepth, false },
				{ "PDA.bStitchLines", &s.pdaStitchLines, true },
				{ "PDA.fLineGap", &s.pdaLineGap, false },
				{ "PDA.fSceneLineEvery", &s.pdaSceneLineEvery, false },
				{ "Physics.bLayLower", &s.layLower, true },
				{ "Physics.fLayFirst", &s.layFirst, false },
				{ "Physics.fLayInterval", &s.layInterval, false },
				{ "Physics.fLayAngle", &s.layAngle, false },
				{ "Physics.fLaySpeed", &s.laySpeed, true },
				{ "Physics.fLaySpin", &s.laySpin, true },
				{ "Physics.fLayGrow", &s.layGrow, false },
				{ "Physics.fLayMaxSpeed", &s.layMaxSpeed, false },
				{ "Physics.iLayMaxPushes", &s.layMaxPushes, false },
				{ "Physics.bLayAtCut", &s.layAtCut, true },
				{ "Physics.fLayCutMinHeight", &s.layCutMinHeight, false },
				{ "Physics.fLayCutMaxSpin", &s.layCutMaxSpin, false },
				{ "Physics.iApartMaxNudges", &s.apartMaxNudges, false },
				{ "Physics.fApartWatchSeconds", &s.apartWatchSeconds, false },
				{ "Physics.fApartMaxGap", &s.apartMaxGap, false },
				{ "Physics.iHiddenLayer", &s.hiddenLayer, true },
				{ "Physics.fHiddenGravity", &s.hiddenGravity, true },
				{ "CutImpulse.bEnabled", &s.cutKick, true },
				{ "CutImpulse.fSpeed", &s.cutKickSpeed, true },
				{ "CutImpulse.fLowerScale", &s.cutKickLowerScale, true },
				{ "CutImpulse.fPowerMult", &s.cutKickPowerMult, true },
				{ "CutImpulse.fLift", &s.cutKickLift, true },
				{ "CutImpulse.fMaxSpin", &s.cutKickMaxSpin, true },
				{ "CutImpulse.fSpinSeconds", &s.cutKickSpinSeconds, true },
				{ "CutImpulse.sUpperBodies", &s.cutKickUpper, false },
				{ "CutImpulse.sLowerBodies", &s.cutKickLower, false },
				{ "CutImpulse.fMultOther", &s.cutKickMult[0], false },
				{ "CutImpulse.fMultSword", &s.cutKickMult[1], false },
				{ "CutImpulse.fMultAxe", &s.cutKickMult[2], false },
				{ "CutImpulse.fMultMace", &s.cutKickMult[3], false },
				{ "CutImpulse.fMultGreatsword", &s.cutKickMult[4], false },
				{ "CutImpulse.fMultBattleaxe", &s.cutKickMult[5], false },
				{ "CutImpulse.fMultDagger", &s.cutKickMult[6], false },

				{ "Copy.bCopyPose", &s.copyPose, true },
				{ "Copy.bPoseSkipPhysicsBones", &s.poseSkipPhysicsBones, true },
				{ "Copy.bMirrorOBodyPreset", &s.mirrorOBodyPreset, true },
				{ "Copy.bMirrorScale", &s.mirrorRefScale, true },
				{ "Inflation.bMirrorBodyMorphs", &s.mirrorBodyMorphs, true },
				{ "Inflation.fMorphSyncInterval", &s.morphSyncInterval, true },
				{ "Inflation.fMorphMinGap", &s.morphMinGap, true },
				{ "Inflation.bUpperBellyCalm", &s.upperBellyCalm, true },
				{ "Inflation.fUpperBellyKeep", &s.upperBellyKeep, true },
				{ "Inflation.fBellyMorphCap", &s.bellyMorphCap, true },
				{ "Inflation.fBellyNodeScaleCap", &s.bellyNodeScaleCap, true },
				{ "Inflation.bBellyCapAlways", &s.bellyCapAlways, true },
				{ "Inflation.sBellyMorphNames", &s.bellyMorphNames, false },
				{ "Inflation.sBellyIgnoreKeys", &s.bellyIgnoreKeys, false },
				{ "Inflation.iBellyCapMode", &s.bellyCapMode, true },
				{ "Inflation.fBellyCapScale", &s.bellyCapScale, true },
				{ "Inflation.fBellyCapFallback", &s.bellyCapFallback, true },
				{ "Inflation.fBellyCapSoftness", &s.bellyCapSoft, true },
				{ "Inflation.fBellyCapInterval", &s.bellyCapInterval, true },
				{ "Inflation.bBellyCapPlayer", &s.bellyCapPlayer, true },
				{ "Inflation.bBellyCapNPC", &s.bellyCapNPC, true },
				{ "Inflation.bBellyCapUterus", &s.bellyCapUterus, true },
				{ "Inflation.fBellyFollowUterus", &s.bellyFollowUterus, true },
				{ "Hollow.fBowelSettle", &s.bowelSettle, true },
				{ "Hollow.bBowelUterusContact", &s.bowelUterusContact, true },
				{ "Inflation.bUterusFollowWall", &s.uterusFollowWall, true },
				{ "Inflation.fUterusExpelRate", &s.uterusExpelRate, true },
				{ "Inflation.fUterusFollowWaveMul", &s.uterusFollowWaveMul, true },
				{ "Inflation.fBellyFollowStepGap", &s.bellyFollowStepGap, true },
				{ "Hollow.bUterusYieldBowel", &s.uterusYieldBowel, true },
				{ "Hollow.fUterusYieldGap", &s.uterusYieldGap, true },
				{ "Hollow.fUterusYieldSoft", &s.uterusYieldSoft, true },
				{ "Hollow.fUterusYieldMinScale", &s.uterusYieldMinScale, true },
				{ "Hollow.fUterusYieldFirstDepth", &s.uterusYieldFirstDepth, true },
				{ "Hollow.fUterusYieldMax", &s.uterusYieldMax, true },
				{ "Hollow.fUterusYieldRimKeep", &s.uterusYieldRimKeep, true },
				{ "Hollow.bBowelUterusEvac", &s.bowelUterusEvac, true },
				{ "Hollow.fBowelUterusEvacAcc", &s.bowelUterusEvacAcc, true },
				{ "Hollow.bBowelUterusLane", &s.bowelUterusLane, true },
				{ "Hollow.fBowelLaneRoom", &s.bowelLaneRoom, true },
				{ "Hollow.fBowelLaneOutAcc", &s.bowelLaneOutAcc, true },
				{ "Hollow.bBowelLaneWall", &s.bowelLaneWall, true },
				{ "Hollow.bBowelPushSpillOnly", &s.bowelPushSpillOnly, true },
				{ "Hollow.bBowelMesReleaseOut", &s.bowelMesReleaseOut, true },
				{ "Hollow.bBowelLraStraight", &s.bowelLraStraight, true },
				{ "Hollow.bBowelInelastic", &s.bowelInelastic, true },
				{ "Hollow.bBowelTetherYield", &s.bowelTetherYield, true },
				{ "Hollow.bBowelEdgeYield", &s.bowelEdgeYield, true },
				{ "Hollow.fBowelEdgeYieldStretch", &s.bowelEdgeYieldStretch, true },
				{ "Compat.bGuardDF", &s.guardDF, true },
				{ "Compat.bGuardNGD", &s.guardNGD, true },
				{ "Compat.bNgdKeepHalfOnFloor", &s.ngdKeepHalfOnFloor, true },
				{ "Sagittal.bTorsoFitSmooth", &s.torsoFitV40, true },
				{ "Hollow.bBowelFloorWins", &s.bowelFloorWins, true },
				{ "Hollow.fBowelSkinRadiusSI", &s.bowelSkinRadiusSI, true },
				{ "Hollow.fBowelSkinRadiusLI", &s.bowelSkinRadiusLI, true },
				{ "Hollow.bBowelCupDrape", &s.bowelCupDrape, true },
				{ "Hollow.fBowelCupUpright", &s.bowelCupUpright, true },
				{ "Hollow.fBowelCupDrapeDepth", &s.bowelCupDrapeDepth, true },
				{ "Hollow.bBowelCupDrapeGravity", &s.bowelCupDrapeGravity, true },
				{ "Hollow.fBowelCupDrapeReach", &s.bowelCupDrapeReach, true },
				{ "Hollow.bBowelHoldFootprintOnly", &s.bowelHoldFootprintOnly, true },
				{ "Hollow.fBowelSpillTouchDamp", &s.bowelSpillTouchDamp, true },
				{ "Hollow.bBowelFightMeter", &s.bowelFightMeter, true },
				{ "Hollow.bBowelTetherOverRim", &s.bowelTetherOverRim, true },
				{ "Hollow.bBowelCutFaceSolid", &s.bowelCutFaceSolid, true },
				{ "Hollow.bBowelRoundRim", &s.bowelRoundRim, true },
				{ "Hollow.bBowelSkinProbe", &s.bowelSkinProbe, true },
				{ "Hollow.bBowelSkinWall", &s.bowelSkinWall, true },
				{ "Hollow.fBowelSkinWallDepth", &s.bowelSkinWallDepth, true },
				{ "Hollow.bBowelSkinWallOut", &s.bowelSkinWallOut, true },
				{ "Hollow.iBowelSkinWallAnchorHops", &s.bowelSkinWallAnchorHops, true },
				{ "Hollow.bBowelContactGraphSkip", &s.bowelContactGraphSkip, true },
				{ "Hollow.bBowelOneBoundary", &s.bowelOneBoundary, true },
				{ "Hollow.fBowelHoldAbove", &s.bowelHoldAbove, true },
				{ "Hollow.bBowelRestFreeze", &s.bowelRestFreeze, true },
				{ "Hollow.fBowelRestAfter", &s.bowelRestAfter, true },
				{ "Hollow.fBowelRestStill", &s.bowelRestStill, true },
				{ "Hollow.fBowelRestMove", &s.bowelRestMove, true },
				{ "Hollow.fBowelRestTurn", &s.bowelRestTurn, true },
				{ "Hollow.bBowelSpillFree", &s.bowelSpillFree, true },
				{ "Hollow.fBowelSpillCarryMove", &s.bowelSpillCarryMove, true },
				{ "Hollow.fBowelSpillCarryTurn", &s.bowelSpillCarryTurn, true },
				{ "Hollow.fBowelSpillFreeAfter", &s.bowelSpillFreeAfter, true },
				{ "Hollow.fBowelWakeNet", &s.bowelWakeNet, true },
				{ "Hollow.fBowelWakeNetTurn", &s.bowelWakeNetTurn, true },
				{ "Sagittal.fChance", &s.sagittalChance, true },
				{ "Sagittal.bDropHelmet", &s.sagDropHelmet, true },
				{ "Sagittal.fHelmetDropLift", &s.sagHelmetDropLift, true },
				{ "Sagittal.fHelmetDropSide", &s.sagHelmetDropSide, true },
				{ "Sagittal.bHead", &s.sagittalHead, true },
				{ "Sagittal.sHeadModelF", &s.sagittalHeadModelF, false },
				{ "Sagittal.sHeadModelM", &s.sagittalHeadModelM, false },
				{ "Sagittal.sHeadModelRace", &s.sagittalHeadModelRace, false },
				{ "Sagittal.bTail", &s.sagittalTail, true },
				{ "Sagittal.sTailModel", &s.sagittalTailModel, false },
				{ "Sagittal.bTorso", &s.sagittalTorso, true },
				{ "Sagittal.sTorsoModelF", &s.sagittalTorsoModelF, false },
				{ "Sagittal.sTorsoModelM", &s.sagittalTorsoModelM, false },
				{ "Sagittal.bTorsoFit", &s.sagittalTorsoFit, true },
				{ "Sagittal.bOrgans", &s.sagittalOrgans, true },
				{ "Sagittal.sOrganModelF", &s.sagittalOrganModelF, false },
				{ "Sagittal.sOrganModelM", &s.sagittalOrganModelM, false },
				{ "Sagittal.bGravidUterus", &s.sagGravid, true },
				{ "Sagittal.sGravidModel", &s.sagGravidModel, false },
				{ "Sagittal.fGravidMinFill", &s.sagGravidMinFill, true },
				{ "Sagittal.fGravidTopZ", &s.sagGravidTopZ, true },
				{ "Sagittal.fGravidWallGap", &s.sagGravidWallGap, true },
				{ "Sagittal.bGravidOrganCap", &s.sagGravidOrganCap, true },
				{ "Sagittal.fGravidOrganGap", &s.sagGravidOrganGap, true },
				{ "Sagittal.bGravidMaskTorso", &s.sagGravidMaskTorso, true },
				{ "Sagittal.bHullContain", &s.sagHullContain, true },
				{ "Sagittal.bHullNoBreast", &s.sagHullNoBreast, true },
				{ "Sagittal.fHullMargin", &s.sagHullMargin, true },
				{ "Sagittal.bBowel", &s.sagittalBowel, true },
				{ "Sagittal.fOpenSpeed", &s.sagittalOpen, true },
				{ "Stab.bEnabled", &s.stabOn, true },
				{ "Stab.fChance", &s.stabChance, true },
				{ "Stab.bCorpseHits", &s.stabCorpse, true },
				{ "Stab.fDelay", &s.stabDelay, true },
				{ "Stab.fZ0", &s.stabZ0, true },
				{ "Stab.fZ1", &s.stabZ1, true },
				{ "Stab.fHalfWidth", &s.stabHalfWidth, true },
				{ "Stab.fLensFull", &s.stabLensFull, true },
				{ "Stab.fLensTip", &s.stabLensTip, true },
				{ "Stab.fHorizontalChance", &s.stabHzChance, true },
				{ "Stab.fHorizontalZ", &s.stabHzZ, true },
				{ "Stab.fHorizontalLength", &s.stabHzLength, true },
				{ "Stab.fHorizontalHalfWidth", &s.stabHzHalfWidth, true },
				{ "Stab.fLipDepth", &s.stabLipDepth, true },
				{ "Stab.sPocketModel", &s.stabPocketModel, false },
				{ "Stab.bBlood", &s.stabBlood, true },
				{ "Stab.fBloodLength", &s.stabBloodLength, true },
				{ "Stab.bSnapEdge", &s.stabSnapEdge, true },
				{ "Stab.fSnapMax", &s.stabSnapMax, true },
				{ "Stab.bPocket", &s.stabPocket, true },
				{ "Stab.fPocketDepth", &s.stabPocketDepth, true },
				{ "Stab.fPocketWiden", &s.stabPocketWiden, true },
				{ "Stab.fPocketMargin", &s.stabPocketMargin, true },
				{ "Stab.bCavity", &s.stabCavity, true },
				{ "Stab.bFringe", &s.stabFringe, true },
				{ "Stab.bSfx", &s.stabSfx, true },
				{ "Stab.fFringeLength", &s.stabFringeLength, true },
				{ "Stab.fCavityScale", &s.stabCavityScale, true },
				{ "Stab.bGut", &s.stabGut, true },
				{ "Stab.iSiLoop", &s.stabSiLoop, true },
				{ "Stab.iLiLoop", &s.stabLiLoop, true },
				{ "Stab.fGutGravity", &s.stabGutGravity, true },
				{ "Stab.fGutDamping", &s.stabGutDamping, true },
				{ "Stab.fGutFriction", &s.stabGutFriction, true },
				{ "Stab.fGutRadiusSi", &s.stabGutRadiusSi, true },
				{ "Stab.fGutRadiusLi", &s.stabGutRadiusLi, true },
				{ "Stab.fGutPush", &s.stabGutPush, true },
				{ "Stab.bBelly0", &s.stabBelly0, true },
				{ "Stab.iMax", &s.stabMax, true },
				{ "Stab.bJets", &s.stabJets, true },
				{ "Hollow.bBowelPlanB", &s.bowelPlanB, true },   // [v49]
				{ "Hollow.fPlanBSettle", &s.planBSettle, true },
				{ "Hollow.fPlanBStillSpeed", &s.planBStillSpeed, true },
				{ "Hollow.fPlanBStillTurn", &s.planBStillTurn, true },
				{ "Hollow.fPlanBWakeSpeed", &s.planBWakeSpeed, true },
				{ "Hollow.fPlanBWakeTurn", &s.planBWakeTurn, true },
				{ "Hollow.fPlanBTeleport", &s.planBTeleport, true },
				{ "Hollow.fPlanBMaxStretch", &s.planBMaxStretch, true },
				{ "Hollow.fPlanBInheritMax", &s.planBInheritMax, true },
				{ "Hollow.bPlanBRelDamp", &s.planBRelDamp, true },
				{ "Hollow.bPlanBMoveSoft", &s.planBMoveSoft, true },   // [v49h4]
				{ "Hollow.fPlanBMoveDampKeep", &s.planBMoveDampKeep, true },
				{ "Hollow.fPlanBMoveTouchKeep", &s.planBMoveTouchKeep, true },
				{ "Stab.bGutPlanB", &s.stabGutPlanB, true },
				{ "Stab.fGutSettleAfter", &s.stabGutSettleAfter, true },
				{ "Hollow.iFringeLook", &s.fringeLookMode, true },
				{ "Hollow.fFringeSpecWeak", &s.fringeSpecWeak, true },
				{ "Debug.bCopyCheck", &s.copyCheck, true },
				{ "Debug.bCopyCheckNote", &s.copyCheckNote, true },
				{ "Hollow.bTransSection", &s.transSection, true },   // [v49c]
				{ "Hollow.sTransSecUpperModel", &s.transSecUpperModel, false },
				{ "Hollow.sTransSecLowerModel", &s.transSecLowerModel, false },
				{ "Hollow.sTransSecLiverWedge", &s.transSecLiverWedge, false },
				{ "Hollow.sTransSecOrgans", &s.transSecOrgans, false },
				{ "Hollow.fTransSecFitMin", &s.transSecFitMin, true },
				{ "Hollow.fTransSecFitMax", &s.transSecFitMax, true },
				{ "Hollow.fTransSecMargin", &s.transSecMargin, true },
				{ "Hollow.bTransSecPlate", &s.transSecPlate, true },
				{ "Sagittal.bWallFit", &s.sagWallFit, true },
				{ "Sagittal.fWallThinMin", &s.sagWallThinMin, true },
				{ "Sagittal.bBellyFollow", &s.sagBellyFollow, true },
				{ "Sagittal.bBellyFrontToSkin", &s.sagBellyFrontToSkin, true },
				{ "Sagittal.fGravidWallThick", &s.sagGravidWallThick, true },
				{ "Sagittal.bInnerWall", &s.sagInnerWall, true },
				{ "Sagittal.sInnerWallModel", &s.sagInnerWallModel, false },
				{ "Sagittal.fInnerWallSide", &s.sagInnerWallSide, true },
				{ "Sagittal.fInnerWallLimb", &s.sagInnerWallLimb, true },
				{ "Sagittal.fInnerWallOverlap", &s.sagInnerWallOverlap, true },
				{ "Sagittal.fInnerWallGap", &s.sagInnerWallGap, true },
				{ "Sagittal.bInnerWallCaps", &s.sagInnerWallCaps, true },
				{ "Sagittal.fFitSlopeInflated", &s.sagFitSlopeInflated, true },
				{ "Sagittal.bOrganGrow", &s.sagOrganGrow, true },
				{ "Sagittal.fUterusTopZ", &s.sagUterusTopZ, true },
				{ "Sagittal.fStomachDropMax", &s.sagStomachDropMax, true },
				{ "Sagittal.bCumCoat", &s.sagCumCoat, true },
				{ "Sagittal.fCumCoatLift", &s.sagCumCoatLift, true },
				{ "Sagittal.bStomachSag", &s.sagStomachSag, true },
				{ "Sagittal.fStomachSagOut", &s.sagStomachSagOut, true },
				{ "Sagittal.fStomachSagSide", &s.sagStomachSagSide, true },
				{ "Sagittal.bBrainSag", &s.sagBrainSag, true },
				{ "Sagittal.fBrainSagOut", &s.sagBrainSagOut, true },
				{ "Sagittal.fBrainSagSide", &s.sagBrainSagSide, true },
				{ "Sagittal.fBrainSagBase", &s.sagBrainSagBase, true },
				{ "Sagittal.fBrainSagFreq", &s.sagBrainSagFreq, true },
				{ "Sagittal.fBrainSagDamp", &s.sagBrainSagDamp, true },
				{ "Sagittal.fBrainSagInertia", &s.sagBrainSagInertia, true },
				{ "Sagittal.bHeadFaceFit", &s.sagHeadFaceFit, true },
				{ "Sagittal.fHeadFaceFitMax", &s.sagHeadFaceFitMax, true },
				{ "Sagittal.fSagRate", &s.sagSagRate, true },
				{ "Sagittal.bBrainBleed", &s.sagBrainBleed, true },
				{ "Sagittal.iBrainBleedPoints", &s.sagBrainBleedPoints, true },
				{ "Sagittal.bHairStrict", &s.sagHairStrict, true },
				{ "Sagittal.fHairMargin", &s.sagHairMargin, true },
				{ "Sagittal.bSkinBlood", &s.sagSkinBlood, true },
				{ "Sagittal.fSkinBloodLength", &s.sagSkinBloodLength, true },
				{ "Sagittal.bPaintLikeHoriz", &s.sagPaintLikeHoriz, true },        // [v49h56]
				{ "Sagittal.bPaintArmour", &s.sagPaintArmour, true },              // [v49h56]
				{ "Sagittal.sPaintNormal", &s.sagPaintNormal, false },             // [v49h56]
				{ "Sagittal.fEdgeBead", &s.sagEdgeBead, true },
				{ "Sagittal.fEdgeBeadWidth", &s.sagEdgeBeadWidth, true },
				{ "Sagittal.fEdgeCurl", &s.sagEdgeCurl, true },
				{ "Sagittal.bFaceEdge", &s.sagFaceEdge, true },
				{ "Sagittal.fFaceEdgeLength", &s.sagFaceEdgeLength, true },
				{ "Sagittal.fFaceEdgeLift", &s.sagFaceEdgeLift, true },
				{ "CumFX.bEnabled", &s.cumJet, true },
				{ "CumFX.fMinFill", &s.cumJetMinFill, true },
				{ "CumFX.bMouth", &s.cumJetMouth, true },
				{ "CumFX.bVagina", &s.cumJetVagina, true },
				{ "CumFX.bAnus", &s.cumJetAnus, true },
				{ "CumFX.fMouthRadius", &s.cumJetMouthRadius, true },
				{ "CumFX.fVaginaRadius", &s.cumJetVaginaRadius, true },
				{ "CumFX.fAnusRadius", &s.cumJetAnusRadius, true },
				{ "CumFX.fMouthSpeed", &s.cumJetMouthSpeed, true },
				{ "CumFX.fVaginaSpeed", &s.cumJetVaginaSpeed, true },
				{ "CumFX.fAnusSpeed", &s.cumJetAnusSpeed, true },
				{ "CumFX.fFirstDelay", &s.cumJetFirstDelay, true },
				{ "CumFX.fPulsesMin", &s.cumJetPulsesMin, true },
				{ "CumFX.fPulsesMax", &s.cumJetPulsesMax, true },
				{ "CumFX.fGushTime", &s.cumJetGushTime, true },
				{ "CumFX.fPauseMin", &s.cumJetPauseMin, true },
				{ "CumFX.fPauseMax", &s.cumJetPauseMax, true },
				{ "CumFX.bSagittal", &s.cumJetSagittal, true },
				{ "CumFX.fSagRadius", &s.cumJetSagRadius, true },
				{ "CumFX.fSagSpeed", &s.cumJetSagSpeed, true },
				{ "CumFX.fSagTime", &s.cumJetSagTime, true },
				{ "CumFX.fSagDelay", &s.cumJetSagDelay, true },
				{ "CumFX.iSagRopes", &s.cumJetSagRopes, true },
				{ "CumFX.fGravity", &s.cumJetGravity, true },
				{ "CumFX.fDrag", &s.cumJetDrag, true },
				{ "CumFX.fLife", &s.cumJetLife, true },
				{ "CumFX.fFade", &s.cumJetFade, true },
				{ "CumFX.iMaxStreams", &s.cumJetMaxJobs, true },
				{ "CumFX.bUterusSpill", &s.cumJetSpill, true },
				{ "CumFX.fSpillRadius", &s.cumJetSpillRadius, true },
				{ "CumFX.fSpillSpeed", &s.cumJetSpillSpeed, true },
				{ "CumFX.fSpillTime", &s.cumJetSpillTime, true },
				{ "CumFX.fSpillPulsesMin", &s.cumJetSpillPulsesMin, true },
				{ "CumFX.fSpillPulsesMax", &s.cumJetSpillPulsesMax, true },
				{ "CumFX.bFloorDecal", &s.cumJetFloorDecal, true },
				{ "CumFX.iDecalsPerStream", &s.cumJetDecalsPerStream, true },
				{ "CumFX.fMouthY", &s.cumJetMouthY, true },
				{ "CumFX.fMouthZ", &s.cumJetMouthZ, true },
				{ "Sagittal.bBySwing", &s.sagittalBySwing, true },
				{ "Sagittal.fSwingVertical", &s.swingVertical, true },
				{ "Sagittal.fSwingMinSpeed", &s.swingMinSpeed, true },
				{ "Sagittal.bSwingLowerZones", &s.swingLowerZones, true },   // [v49h65b]
				{ "Sagittal.bBlockDF", &s.sagittalBlockDF, true },
				{ "Hollow.fBowelRestP95", &s.bowelRestP95, true },
				{ "Hollow.bOrganGuardWhole", &s.organGuardWhole, true },
				{ "Hollow.fBowelLowerMesMul", &s.bowelLowerMesMul, true },
				{ "Hollow.fBowelLowerPressEnd", &s.bowelLowerPressEnd, true },
				{ "Hollow.fBowelLowerPressMul", &s.bowelLowerPressMul, true },
				{ "Hollow.fBowelLowerColonPush", &s.bowelLowerColonPush, true },
				{ "Hollow.fBowelCalmDamp", &s.bowelCalmDamp, true },
				{ "Hollow.fBowelUterusWake", &s.bowelUterusWake, true },
				{ "Hollow.bBowelContactNoBounce", &s.bowelContactNoBounce, true },
				{ "Hollow.bOrganCalm", &s.organCalm, true },
				{ "Hollow.fOrganCalmAfter", &s.organCalmAfter, true },
				{ "Hollow.fOrganCalmZeta", &s.organCalmZeta, true },
				{ "Inflation.bOrganScale", &s.inflateOrgans, true },
				{ "Inflation.fStomachMaxScale", &s.stomachMaxScale, true },
				{ "Inflation.fUterusMaxScale", &s.uterusMaxScale, true },
				{ "Hollow.fUpperOrganOut", &s.upperOrganOut, false },
				{ "Hollow.fOrganHangDrop", &s.organHangDrop, false },
				{ "Hollow.bOrganOutLatch", &s.organOutLatch, false },
				{ "Hollow.bOrganLinks", &s.organLinks, false },
				{ "Hollow.bOrganSleep", &s.organSleep, false },
				{ "Hollow.bOrganUpperFixed", &s.organUpperFixed, true },   // [v49d] tester: new splits
				{ "Hollow.bOrganPlanB", &s.organPlanB, true },   // [v49d]
				{ "Sagittal.bGenitalCap", &s.sagGenitalCap, true },   // [v49e]
				{ "Sagittal.bArmorTuck", &s.sagArmorTuck, true },   // [v49h3]
				{ "Armor.bTrunkFold", &s.armorTrunkFold, false },   // [v49h30] armour plate of the trunk off the clavicle / arm
				{ "Armor.fTrunkFoldArmMax", &s.armorTrunkFoldArmMax, false },
				{ "Sagittal.bBrainTanGate", &s.sagBrainTanGate, true },   // [v49h4]
				{ "Sagittal.fGenitalRootOverlap", &s.sagGenitalRootOverlap, true },
				{ "Sagittal.iGenitalUvMode", &s.sagGenitalUvMode, true },
				{ "Sagittal.bGenitalBlood", &s.sagGenitalBlood, true },   // [v49h5]
				{ "Sagittal.bFitRefBody", &s.sagFitRefBody, true },
				{ "Sagittal.bArmorTuckRefBody", &s.sagArmorTuckRefBody, true },
				{ "Compat.bDfStumpFit", &s.dfStumpFit, true },   // [v49h6]
				{ "Sagittal.bSkullCavityTex", &s.skullCavityTex, true },
				{ "Sagittal.sSkullCavityDiffuse", &s.skullCavityDiffuse, false },
				{ "Sagittal.sSkullCavityNormal", &s.skullCavityNormal, false },
				{ "Compat.fDfStumpFitMin", &s.dfStumpFitMin, true },
				{ "Compat.fDfStumpFitLift", &s.dfStumpFitLift, true },
				{ "Hollow.bGapFill", &s.gapFill, true },
				{ "Hollow.fGapFillMin", &s.gapFillMin, true },
				{ "Hollow.fGapFillMax", &s.gapFillMax, true },
				{ "Hollow.fGapFillBand", &s.gapFillBand, true },   // [v49h9]
				{ "Hollow.bGapFillOpenRows", &s.gapFillOpenRows, true },
				{ "Hollow.fGapFillOpenSpan", &s.gapFillOpenSpan, true },
				{ "Hollow.bDuodenumCut", &s.duodenumCut, true },
				{ "Hollow.bDuodenumRemove", &s.duodenumRemove, true },
				{ "Hollow.bDuodenumRope", &s.duodenumRope, true },   // [v49h17]
				{ "Hollow.fDuodenumTether", &s.duodenumTether, true },
				{ "Hollow.fDuodenumHoldShift", &s.duodenumHoldShift, true },   // [v49h19]
				{ "Sagittal.bGenitalBestEar", &s.sagGenitalBestEar, true },
				{ "Sagittal.bGenitalAlphaTest", &s.sagGenitalAlphaTest, true },
				{ "Sagittal.bGenitalTrunkLook", &s.sagGenitalTrunkLook, true },
				{ "Sagittal.fBrainTanFree", &s.sagBrainTanFree, true },
				{ "Sagittal.fBrainTanMax", &s.sagBrainTanMax, true },
				{ "Sagittal.bBrainDrop", &s.sagBrainDrop, true },   // [v49h4] brain tears loose and falls
				{ "Sagittal.fBrainDropDown", &s.sagBrainDropDown, true },
				{ "Sagittal.fBrainDropHold", &s.sagBrainDropHold, true },
				{ "Sagittal.fBrainDropCreep", &s.sagBrainDropCreep, true },
				{ "Sagittal.fBrainDropTearOut", &s.sagBrainDropTearOut, true },
				{ "Sagittal.fBrainDropSpill", &s.sagBrainDropSpill, true },
				{ "Sagittal.fBrainDropPush", &s.sagBrainDropPush, true },
				{ "Sagittal.fBrainDropTurn", &s.sagBrainDropTurn, true },
				{ "Sagittal.fBrainDropBounce", &s.sagBrainDropBounce, true },
				{ "Sagittal.fBrainDropYank", &s.sagBrainDropYank, true },   // [v49h8]
				{ "Sagittal.fBrainDropYankDown", &s.sagBrainDropYankDown, true },
				{ "Sagittal.bSkullCavitySmooth", &s.skullCavitySmooth, true },
				{ "Sagittal.bFitRefBodyFirst", &s.sagFitRefBodyFirst, true },
				{ "Sagittal.bShareOutline", &s.sagShareOutline, true },             // [v49h63]
				{ "Sagittal.bHullRefBody", &s.sagHullRefBody, true },   // [v49h9]
				{ "Sagittal.fArmorTuckDepth", &s.sagArmorTuckDepth, true },
				{ "Sagittal.fArmorTuckMaxGap", &s.sagArmorTuckMaxGap, true },
				{ "Sagittal.fArmorTuckFade", &s.sagArmorTuckFade, true },   // [v49h9]
				{ "Sagittal.iArmorTuckSmooth", &s.sagArmorTuckSmooth, true },
				{ "Sagittal.bArmorWall", &s.sagArmorWall, true },   // [v49h10]
				{ "Sagittal.fArmorWallMaxPull", &s.sagArmorWallMaxPull, true },
				{ "Sagittal.bArmorWallPinCut", &s.sagArmorWallPinCut, true },   // [v49h11]
				{ "Hollow.bGapFillTwoSided", &s.gapFillTwoSided, true },
				{ "Hollow.bFarCap", &s.farCap, true },   // [v49h14]
				{ "Cut.bSeamSlotFromOwner", &s.seamSlotFromOwner, true },
				{ "Cut.fSeamStrayWeight", &s.seamStrayWeight, true },   // [v49h15]
				{ "Cut.bSeamGlobalTest", &s.seamGlobalTest, true },   // [v49h16]
				{ "Cut.bSeamFromPartitionTable", &s.seamFromPartitionTable, true },   // [v49h18]
				{ "Hollow.fFarCapMinLen", &s.farCapMinLen, true },
				{ "Hollow.bFarBackFace", &s.farBackFace, true },
				{ "Hollow.fFarBackFaceMinLen", &s.farBackFaceMinLen, true },
				{ "Hollow.fFarBackFaceDepth", &s.farBackFaceDepth, true },
				{ "Sagittal.fSkullCavitySkinMargin", &s.skullCavitySkinMargin, true },
				{ "Sagittal.fSkullCavitySlope", &s.skullCavitySlope, true },
				{ "Hollow.bArmorWall", &s.hollowArmorWall, true },
				{ "Hollow.fArmorWallFade", &s.hollowArmorWallFade, true },
				{ "Hollow.iArmorWallSmooth", &s.hollowArmorWallSmooth, true },
				{ "Cut.bHideNewDecals", &s.hideNewDecals, true },   // [v49h12]
				{ "Sagittal.bSkullCavityLip", &s.skullCavityLip, true },
				{ "Sagittal.sGenitalCapModel", &s.sagGenitalCapModel, false },
				{ "Hollow.bOrganSkinFollow", &s.organSkinFollow, true },
				{ "Hollow.bOrganSkinProbe", &s.organSkinProbe, true },
				{ "Hollow.fOrganSoftClearance", &s.organSoftClearance, true },
				{ "Hollow.fOrganSoftClearanceMargin", &s.organSoftClearanceMargin, true },
				{ "Hollow.bBowelWallFitsBind", &s.bowelWallFitsBind, true },
				{ "Hollow.bBowelIgnoreGrownOrganBins", &s.bowelIgnoreGrownOrganBins, true },
				{ "Hollow.bBowelRimTie", &s.bowelRimTie, true },
				{ "Hollow.fBowelPushLiftMax", &s.bowelPushLiftMax, true },
				{ "Hollow.bOrganPauseWithWorld", &s.organPauseWithWorld, true },
				{ "Inflation.bSgoGemDrop", &s.sgoGemDrop, true },
				{ "Inflation.fSgoGemDropDelay", &s.sgoGemDropDelay, true },
				{ "Inflation.bFlatHalves", &s.flatHalves, true },
				{ "Inflation.fContentsDelay", &s.contentsDelay, true },
				{ "Hollow.fOrganFollowNear", &s.organFollowNear, true },
				{ "Hollow.fOrganFollowFar", &s.organFollowFar, true },
				{ "Hollow.bOrganFollowArmor", &s.organFollowArmor, true },   // [v49h19]
				{ "Hollow.bOrganFollowArmorHorizontal", &s.organFollowArmorHorizontal, true },   // [v49h19]
				{ "Hollow.fOrganFollowArmorLimbWeight", &s.organFollowArmorLimbWeight, true },   // [v49h19]
				{ "Hollow.sOrganFollowFold", &s.organFollowFold, false },
				{ "Hollow.fUpperOrganPeek", &s.upperOrganPeek, false },
				{ "Hollow.bOrganHeartFixed", &s.organHeartFixed, false },
				{ "Hollow.bOrganAnatomicHang", &s.organAnatomicHang, false },
				{ "Hollow.fLiverReach", &s.liverReach, false },
				{ "Hollow.fStomachReach", &s.stomachReach, false },
				{ "Hollow.fOrganSleepStep", &s.organSleepStep, false },
				{ "Hollow.fOrganSleepAfter", &s.organSleepAfter, false },
				{ "Hollow.fOrganOutWall", &s.organOutWall, false },
				{ "Hollow.fOrganTetherHeart", &s.organTetherHeart, false },
				{ "Hollow.fOrganTetherLiver", &s.organTetherLiver, false },
				{ "Hollow.fOrganTetherStomach", &s.organTetherStomach, false },
				{ "Hollow.fOrganIvcSlack", &s.organIvcSlack, false },
				{ "Hollow.fOrganOmentumSlack", &s.organOmentumSlack, false },
				{ "Hollow.fOrganCollide", &s.organCollide, false },
				{ "Hollow.bOrganRayFloor", &s.organRayFloor, true },
				{ "Inflation.bStomachHang", &s.stomachHang, true },
				{ "Inflation.fStomachHangDepth", &s.stomachHangDepth, true },
				{ "Inflation.fStomachHangMax", &s.stomachHangMax, true },
				{ "Inflation.fUterusHangOut", &s.uterusHangOut, true },
				{ "Inflation.bUterusOpen", &s.uterusOpen, true },
				{ "Inflation.fUterusWall", &s.uterusWall, true },
				{ "Inflation.fUterusOpenLip", &s.uterusOpenLip, true },
				{ "Inflation.fUterusFluidDepth", &s.uterusFluidDepth, true },
				{ "Inflation.bUterusFluidLevel", &s.uterusFluidLevel, true },
				{ "Inflation.fUterusFluidUpdateHz", &s.uterusFluidUpdateHz, true },
				{ "Inflation.bUterusSpill", &s.uterusSpill, true },
				{ "Inflation.fUterusSpillCd", &s.uterusSpillCd, true },
				{ "Inflation.fUterusSpillParticlesPerLiter", &s.uterusSpillParticlesPerLiter, true },
				{ "Inflation.iUterusSpillMaxParticles", &s.uterusSpillMaxParticles, true },
				{ "Inflation.fUterusSpillInterval", &s.uterusSpillInterval, true },
				{ "Inflation.fUterusSpillLife", &s.uterusSpillLife, true },
				{ "Inflation.fUterusSpillFsAmount", &s.uterusSpillFsAmount, true },
				{ "Inflation.iUterusSpillMaxPerEmit", &s.uterusSpillMaxPerEmit, true },
				{ "Inflation.fUterusEdgeTuck", &s.uterusEdgeTuck, true },
				{ "Inflation.bUterusInnerWall", &s.uterusInnerWall, true },
				{ "Inflation.sUterusInnerDiffuse", &s.uterusInnerDiffuse, false },
				{ "Inflation.sUterusInnerNormal", &s.uterusInnerNormal, false },
				{ "Inflation.bUterusContract", &s.uterusContract, true },
				{ "Inflation.fUterusContractMin", &s.uterusContractMin, true },
				{ "Inflation.fUterusContractTau", &s.uterusContractTau, true },
				{ "Inflation.fUterusContractSnug", &s.uterusContractSnug, true },
				{ "Inflation.sUterusContractWaves", &s.uterusContractWaves, false },
				{ "Inflation.fUterusContractWaveLen", &s.uterusContractWaveLen, true },
				{ "Inflation.fUterusContractHz", &s.uterusContractHz, true },
				{ "Inflation.fUterusWallThickenPow", &s.uterusWallThickenPow, true },
				{ "Inflation.fUterusWallMax", &s.uterusWallMax, true },
				{ "Inflation.sUterusOpenWallModel", &s.uterusOpenWallModel, false },
				{ "Inflation.sUterusOpenFluidModel", &s.uterusOpenFluidModel, false },
				{ "Inflation.fCumOrganOpacity", &s.cumOrganOpacity, true },
				{ "Inflation.fWallCoatRadius", &s.wallCoatRadius, true },
				{ "Inflation.fCumOrganGlow", &s.cumOrganGlow, true },
				{ "Inflation.fCumCoatLift", &s.cumCoatLift, true },
				{ "Inflation.fFhuPool", &s.fhuPool, true },
				{ "Inflation.fFhuOralPool", &s.fhuOralPool, true },
				{ "Inflation.bColonFluid", &s.colonFluid, true },
				{ "Inflation.iColonFluidPulses", &s.colonFluidPulses, true },
				{ "Inflation.fColonFluidInterval", &s.colonFluidInterval, true },
				{ "Inflation.fColonFluidDelay", &s.colonFluidDelay, true },
				{ "Inflation.fColonFluidScale", &s.colonFluidScale, true },
				{ "Inflation.fColonFluidMin", &s.colonFluidMin, true },
				{ "Inflation.fColonSpoutOut", &s.colonSpoutOut, true },
				{ "Inflation.iColonFluidMode", &s.colonFluidMode, true },
				{ "Inflation.bUterusSpillV31b", &s.uterusSpillV31b, true },
				{ "Inflation.fUterusV31bAmount", &s.uterusV31bAmount, true },
				{ "Inflation.fUterusV31bRepeat", &s.uterusV31bRepeat, true },
				{ "Inflation.fUterusV31bSettle", &s.uterusV31bSettle, true },
				{ "Inflation.bColonFluidV31b", &s.colonFluidV31b, true },
				{ "Inflation.fColonV31bAmount", &s.colonV31bAmount, true },
				{ "Inflation.fColonV31bSpillHalfWidth", &s.colonV31bSpillHalfWidth, true },
				{ "Inflation.fV31bRunSeconds", &s.v31bRunSeconds, true },
				{ "Inflation.bV31bOneAtATime", &s.v31bOneAtATime, true },
				{ "Inflation.iFluidBudgetPerActor", &s.fluidBudgetPerActor, true },
				{ "Inflation.bFluidOneShot", &s.fluidOneShot, true },
				{ "Inflation.iFluidGlobalCap", &s.fluidGlobalCap, true },
				{ "Inflation.fFluidParticleLife", &s.fluidParticleLife, true },
				{ "Inflation.bFluidParticles", &s.fluidParticles, true },
				{ "Inflation.bFluidFloorDecal", &s.fluidFloorDecal, true },
				{ "Inflation.bFluidFloorBlobs", &s.fluidFloorBlobs, true },
				{ "Inflation.iFluidFloorBlobs", &s.fluidFloorBlobCount, true },
				{ "Inflation.fFluidFloorBlobRadius", &s.fluidFloorBlobRadius, true },
				{ "Inflation.fFluidFloorBlobGap", &s.fluidFloorBlobGap, true },
				{ "Inflation.fFluidFloorDownhill", &s.fluidFloorDownhill, true },
				{ "Inflation.iFluidFloorDecals", &s.fluidFloorDecals, true },
				{ "Inflation.fFluidFloorFirst", &s.fluidFloorFirst, true },
				{ "Inflation.fFluidFloorGap", &s.fluidFloorGap, true },
				{ "Inflation.fFluidFloorOut", &s.fluidFloorOut, true },
				{ "Inflation.fFluidFloorSpread", &s.fluidFloorSpread, true },
				{ "Inflation.iColonFluidMaxParticles", &s.colonFluidMaxParticles, true },
				{ "Inflation.fColonParticlesPerAmount", &s.colonParticlesPerAmount, true },
				{ "Copy.fSpawnDepth", &s.spawnDepth, false },
				{ "Copy.iMaxWaitFrames", &s.maxWaitFrames, false },
				{ "Copy.iDeathWaitFrames", &s.deathWaitFrames, false },
				{ "Cut.bReweightToHalf", &s.reweightToHalf, true },
				{ "Cut.bSagittalReweight", &s.sagittalReweight, true },
				{ "Cut.bCopyNodeScales", &s.copyNodeScales, true },
				{ "Copy.iEquipWaitTicks", &s.equipWaitTicks, true },
				{ "Copy.iEquipMinTicks", &s.equipMinTicks, true },
				{ "Copy.iStripWaitTicks", &s.stripWaitTicks, true },
				{ "Copy.iDressWaitTicks", &s.dressWaitTicks, true },
				{ "Gash.bOnDeath", &s.gashOnDeath, true },
				{ "Gash.iPoints", &s.gashPoints, true },
				{ "Gash.fPickRadius", &s.gashPickRadius, true },
				{ "Gash.fPickDepth", &s.gashPickDepth, true },
				{ "Copy.bSpreadAssemble", &s.spreadAssemble, false },
				{ "Copy.bCorpseBudget", &s.corpseBudget, false },
				{ "Copy.iCorpseClearHours", &s.corpseClearHours, false },   // [v49h74g]

				{ "Cleanup.fCleanupSeconds", &s.cleanupSeconds, true },
				{ "Cleanup.fMinPlayerDistance", &s.cleanupMinDistance, true },
				{ "Cleanup.iMaxActiveSplits", &s.maxActiveSplits, true },
				{ "Cleanup.bRemoveUpperHalf", &s.cleanupRemovesUpper, true },   // [v49h48l]
				{ "Cleanup.bLootPouch", &s.cleanupLootPouch, true },            // [v49h48l]
				{ "Cleanup.bKeepPersistentPairs", &s.cleanupKeepPersistentPairs, false },   // [v49h74]
				{ "Copy.bQuickLootNgdHead", &s.quickLootNgdHead, false },                   // [v49h74c]
				{ "Cleanup.sLootContainer", &s.lootContainer, true },           // [v49h48o]

				{ "Organs.bEnabled", &s.organsEnabled, false },
				{ "Organs.iCollisionLayer", &s.organLayer, false },
				{ "Organs.bNoSelfCollision", &s.organNoSelfCollision, false },
				{ "Organs.bSelfCollisionAfterGuard", &s.organSelfCollisionAfterGuard, false },
				{ "Organs.iGuardTicks", &s.organGuardTicks, false },
				{ "Organs.fGuardMaxSpeed", &s.organGuardMaxSpeed, false },
				{ "Organs.fMaxSpeed", &s.organMaxSpeed, false },
				{ "Organs.fMaxSpin", &s.organMaxSpin, false },
				{ "Organs.fAnchorStrength", &s.organAnchorStrength, false },
				{ "Organs.fHavokScale", &s.havokScale, false },

				{ "Debug.iForceSplitKey", &s.forceSplitKey, false },
				{ "Debug.bHud", &s.hud, true },
				{ "Debug.bFlightCsv", &s.flightCsv, true },
				{ "Debug.bSplitReports", &s.splitReports, true },
				{ "Debug.bOrganJitterMeter", &s.organJitterMeter, true },
				{ "Debug.iObserveKey", &s.observeKey, false },
				{ "Debug.iProbeKey", &s.probeKey, false },
				{ "Debug.iTurntableKey", &s.turntableKey, false },
				{ "Debug.fObserveDistance", &s.observeDistance, true },
			};
		}

		void LoadFile(Settings& s, const Ini& a_ini)
		{
			// [v46c] the old switch (Trigger.bAllowPlayerVictim, the opposite meaning) only where the new one is not written yet
			{
				std::string nw, old;
				a_ini.Get("General.bExcludePlayer", nw);
				a_ini.Get("Trigger.bAllowPlayerVictim", old);
				if (nw.empty() && !old.empty()) {
					bool allow = false;
					a_ini.Get("Trigger.bAllowPlayerVictim", allow);
					s.excludePlayer = !allow;
				}
			}
			for (auto& b : Binds(s)) {
				std::visit([&](auto* p) { a_ini.Get(b.key, *p); }, b.ptr);
			}
			a_ini.GetList("Trigger.sAttackEventFilter", s.attackEventFilter, true);
			a_ini.GetList("Trigger.sWeaponTypes", s.weaponTypes, true);
			a_ini.GetList("Stab.sWeaponClasses", s.stabWeapons, true);
			a_ini.GetList("Trigger.sExcludeKeywords", s.excludeKeywords, false);
			a_ini.GetList("Trigger.sTorsoNodes", s.torsoNodes, false);
			a_ini.GetList("Gore.sBones", s.goreBones, false);
			a_ini.GetList("Trigger.sDfLimbNodes", s.dfLimbNodes, false);
			a_ini.GetList("Blood.sBodyTextureKeys", s.bodyTextureKeys, true);
			a_ini.GetList("Blood.sSkinTextureRoots", s.skinTextureRoots, true);
			a_ini.GetList("Cut.sUpperBoneKeys", s.upperBoneKeys, true);
			a_ini.GetList("Cut.sLowerBoneKeys", s.lowerBoneKeys, true);
			a_ini.GetList("Cut.sHipWeaponNodes", s.hipWeaponNodes, true);
			a_ini.GetList("Halves.sHideOnLower", s.hideOnLower, true);
			a_ini.GetList("Halves.sRigidKeepWhole", s.rigidKeepWhole, true);   // [v49h49p]
			a_ini.GetList("PDA.sDropOrgans", s.pdaDropOrganList, true);   // [v49h49p]
			a_ini.GetList("PDA.sDeleteOrgans", s.pdaDeleteOrganList, true);   // [v49h49q]
			a_ini.GetList("Halves.sGoreItemPlugins", s.goreItemPlugins, true);
			a_ini.GetList("PDA.sUpperExcludeAnims", s.pdaUpperExcludeAnims, true);   // [v49h32]
			a_ini.GetList("PDA.sExcludeAnims", s.pdaExcludeAnims, true);   // [v49h35]
			a_ini.GetList("PDA.sUpperPassiveTags", s.pdaUpperPassiveTags, false);   // [v49h48r] tags as SexLab writes them
		}
	}

	void Settings::Load()
	{
		const Ini main(kMainIni);
		if (main.Loaded()) {
			LoadFile(*this, main);
		} else {
			logger::warn("INI not found - using defaults");
		}
		// [EXTRA] values saved from the in-game tester override the main INI (the main INI and its comments stay untouched)
		const Ini tester(kTesterIni);
		if (tester.Loaded()) {
			LoadFile(*this, tester);
			logger::info("tester INI applied ({})", kTesterIni);
		}
		woundLevel = std::clamp(woundLevel, 1, 3);
		anchorFraction = std::clamp(anchorFraction, -1.0f, 2.0f);
		organAnchorStrength = std::clamp(organAnchorStrength, 0.05f, 1.0f);
		logger::info("INI: enabled={} excludePlayer={} excludeFollowers={} dryRun={} chance={} power={} | cut {}+{:.2f}->{} tilt={:.1f} roll={:.1f} off={:.1f} | cap={} depth={:.1f} blood={} w{}",
			enabled, excludePlayer, excludeFollowers, dryRun, chance, requirePowerAttack, anchorBone, anchorFraction, towardBone, tiltDeg, rollDeg, offset, capEnabled,
			cavityDepth, bloodOverlay, woundLevel);
	}

	void Settings::ReloadTestTerrain()
	{
		const Ini main(kMainIni);
		if (!main.Loaded()) {
			logger::warn("[Terrain] INI not found - terrain settings unchanged");
			return;
		}
		main.Get("Tester.sCreatureRaces", testCreatureRaces);
		main.Get("Tester.sVictimRaces", testVictimRaces);
		main.Get("Tester.sTestTerrainPieces", testTerrainPieces);
		main.Get("Tester.sTestTerrainCatalogue", testTerrainCatalogue);
		main.Get("Tester.fTestTerrainSink", testTerrainSink);
		main.Get("Tester.fTestTerrainSpacing", testTerrainSpacing);
		main.Get("Tester.iTestTerrainCount", testTerrainCount);
		main.Get("Tester.fTestTerrainStand", testTerrainStand);
		logger::info("[Terrain] settings read again: pieces '{}' | count {} sink {:.2f} spacing {:.2f} | catalogue '{}'", testTerrainPieces, testTerrainCount, testTerrainSink,
			testTerrainSpacing, testTerrainCatalogue);
	}

	// [v49h49g] the tester file's text for the current values (SaveTester writes it; the tester's auto-save compares it each frame)
	std::string Settings::TesterSnapshot() const
	{
		auto& self = const_cast<Settings&>(*this);
		std::map<std::string, std::vector<std::pair<std::string, std::string>>> sections;
		for (auto& b : Binds(self)) {
			if (!b.tester) {
				continue;
			}
			std::string key = b.key;
			const auto dot = key.find('.');
			std::string value = std::visit([](auto* p) -> std::string {
				using T = std::remove_pointer_t<decltype(p)>;
				if constexpr (std::is_same_v<T, bool>) {
					return *p ? "1" : "0";
				} else if constexpr (std::is_same_v<T, std::string>) {
					return *p;
				} else if constexpr (std::is_same_v<T, float>) {
					return std::format("{:.3f}", *p);
				} else {
					return std::to_string(*p);
				}
			}, b.ptr);
			sections[key.substr(0, dot)].push_back({ key.substr(dot + 1), value });
		}
		std::string out;
		out += "; BodySplit Framework - values saved from the in-game tester (SKSE Menu Framework).\n";
		out += "; They override BodySplitFramework.ini. Delete this file to go back to the main INI.\n";
		out += "; [v49h49g] written by itself whenever a value is changed in the tester (no button needed).\n";
		for (auto& [sec, items] : sections) {
			out += "\n[" + sec + "]\n";
			for (auto& [k, v] : items) {
				out += k + " = " + v + "\n";
			}
		}
		return out;
	}

	bool Settings::SaveTester() const
	{
		const std::string text = TesterSnapshot();
		std::ofstream f(kTesterIni, std::ios::trunc);
		if (!f) {
			logger::error("could not write {}", kTesterIni);
			return false;
		}
		f << text;
		logger::info("tester values saved to {}", kTesterIni);
		return true;
	}
}
