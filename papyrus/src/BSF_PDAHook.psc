Scriptname BSF_PDAHook extends sslThreadHook
{BodySplitFramework - Player Death Aftermath (PDA) bridge on the player alias of BSF_PDABridgeQuest (history: the ; notes below)}
; v49h49j (12/19 00:39 crash): this history was the script's doc string - the game's .pex loader crashed reading it once it passed
; 4,096 bytes (crash log: SkyrimSE.exe+12515D4 under BSScript::CompiledScriptLoader, string length 0x10A4 = 4,260). Kept as comments now.
; BodySplitFramework v49h25 - Player Death Aftermath (PDA) bridge, on the player alias of BSF_PDABridgeQuest.
; A SexLab Utility Plus thread hook (sslThreadHook, the same kind PDAGX uses): SexLab calls AnimationStarting at the very start
; of every thread, before the actors are placed. Only threads with a split half that the DLL holds for PDA are touched
; (CanRunHook asks the DLL once per actor): the upper half gets oral-only animations, the lower half vaginal / anal only.
; Each time PDA starts a scene for the upper half, the lower half gets one of its own 3 s later through PDA's own functions
; (pdaNecroScript.PrepareActors / startNecro, excluded tag "Oral") - the way PDA runs its severed head ("Anal,Vaginal").
; Nothing of PDA is changed: its scripts are only called.
; v49h31: animations tagged "Necro" come first for both halves (PDA's list, then a SexLab search); only when none fits does
; the old choice (any fitting animation) remain. The lower half is no longer skipped when it only shares the player's base
; record's AnimatingFaction - only a real SexLab thread (FindActorController) counts as "still in a scene".
; v49h32 (user 12/11 10:54-10:55): the upper half takes "Sleeping" animations instead of "Necro" ones, never the animations
; named in INI PDA.sUpperExcludeAnims (Toast Neck Fuck - made for a severed-head body), and avoids Necro ones in its fallback.
; v49h33 (user 12/11 11:59): the upper half gets no animation for 3 or more actors, nor one tagged as a group scene.
; v49h35 (user 12/11 13:00): animations named in PDA.sExcludeAnims (Toast Necromancy - the black soul gem goes in) are left
; out for both halves; the chosen list is written to the log with every animation's tags (tag check).
; v49h34 (user 12/11 12:15): the stake ending keeps the halves apart. PDAGX picked its "four limbs" body (Mid Quad + four limbs
; on the ground) for the split player because Dismembering Framework had cut a limb (PDAGX_Main.StakeDismember: cut != 0 ->
; CutLimbs). Each upper half is now put in PDAGX's ledger as its bisect upper half (LED_BISECT, the flag PDAGX's own waist
; bisect sets): PDAGX then puts no gore body on it (CanReplaceBody) and treats it as head + upper body (PartsOf). The lower half
; goes on its own stake next to it, the way PDAGX's own "lower half on a stake" option does it (PDAGX_Main.RunStakedLower:
; MarkDone + RegisterLower, PDA's ImpaleActor with pose 1Toast5, blood). Only PDA's / PDAGX's functions are called.
; v49h48r (user 12/18 07:40): the upper half only gets animations tagged as played asleep / unconscious / dead (INI
; PDA.sUpperPassiveTags, default Sleeping, Unconscious, Dead) - the old fallback to any oral animation gave it ones the player
; plays awake (Toast Ghost, blowjobs). None fits -> the upper half's scene is skipped.
; v49h48t (user 12/18 09:41): Necro animations allowed again for the upper half (the 4th tag of PDA.sUpperPassiveTags). Pick no
; longer reads a Utility.CreateBoolArray it never filled: SKSE leaves that array's values random (UESP, CreateBoolArray talk page),
; so animations Fits had refused went through ('Toast Necromancy' first at 09:30:22 although AnyExcluded said true). The tester's
; animation preview (BSF_AnimPreview): the upper half's candidate list played one by one on two NPCs in a SexLab scene.
; v49h49f (user 12/18 22:42, log 22:38:00-05): the player's upper half had no fitting animation (the BSF upper variant was not
; registered in that save) - its scene was skipped, PDA killed the player at once (pdaNecroScript.startNecro: failed start ->
; KillActor), its OnDying went on to the ending (it waits only for PDA's own severed head) and the ending cut off the lower half's
; and the followers' scenes (begun 3 s later). Now a skipped scene of the player's upper half holds PDA's OnDying (PDA_IgnoreDeath 1
; - PDA's own switch for it) until the lower half and the followers are out of their scenes, then calls PDA's OnDying itself (its
; death count, aftermath, ending - PDA's code). On load the log / a notice say when the BSF upper variant is not registered.
; v49h49i (user 12/19 00:20): an upper half that lost its head too (Next-Gen at the split, or a neck-stump item) gets no scene - the head
; (PDA's own) and the lower half get theirs; PDA's ending waits for them.
; v49h75 (user 12/25 22:04: the upper half's pair and a follower's pair only stood there; the staked lower half lay on the ground):
;  - the BSF upper variant started at FB_Molag_BJ_Vengance_A1_S3 / A2_S3 - '+' lines of FNIS_FunnyBizMolag_List.txt, continuations of
;    the 's FB_Molag_BJ_Vengance_A1_S1' / A2_S1 sequence, which the graph only reaches from the stage before them (both actors stood).
;    Its Necro / Oral / Aggressive tags also put it into PDA's own Necro searches: the unsplit follower's scene got it (Papyrus log
;    22:0x: Thread[1] 00091918 + 000E5F76 'BSF Molag BJ Vengance S3'). New variant 'BSF Upper Molag BJ': stages S1..S6 from the
;    sequence's start, S1 / S2 1 s each, tags 'BSF,BSFUpperHalf' only (nothing else finds it); the upper half takes it by name.
;    The old one is unregistered from SexLab on load (SexLab's own sslAnimationSlots.UnregisterAnimation).
;  - v49h76 (user 12/25 22:46: "판도라 다시 돌리고 그런 건 상관없으니 이 방식으로" - the animation from its 3rd stage, no S1 / S2):
;    our own FNIS animation mod 'BSFUpper' (meshes/actors/character/animations/BSFUpper: S3..S6 of Molag_BJ_Vengance copied, a new
;    's' sequence that starts at S3 - the line form every SLAL pack uses) and 'BSF Upper Molag BJ S3' in the SLAL pack. It plays only
;    once its events are in the behavior graph (FNIS_BSFUpper_Behavior.hkx + a Pandora run) - HasAnimEvent asks the actor's graph;
;    until then 'BSF Upper Molag BJ' (from S1) is used, so the upper half never gets an animation its graph cannot start.
;  - StakeLower: our lower half is a dead copy. PDA's ImpaleActor (NPC branch) runs ResurrectActor (PushActorAway + 'getupend', no wait)
;    and sends the pose 0.2 s later - into a body still knocked down - then kills it where it lies. PDAGX's own staked lower half is a
;    living actor that skips that. So the copy is calmed, revived with PDA's own ResurrectActor and the pose comes only once it stands
;    (knock state 0, as PDA itself waits for the player), each step written to the log ([RagWatch] on the copy too).

; ---- natives in BodySplitFramework.dll (PDABridge.cpp)
Int Function HalfRole(Actor akActor) Global Native     ; 0 = not ours, 1 = upper half held for PDA, 2 = lower half held for PDA
Actor Function LowerOf(Actor akUpper) Global Native     ; the lower-half copy of a held upper half
Function Note(String asLine) Global Native              ; a [PDA] line in BodySplitFramework.log
Bool Function LowerScenes() Global Native               ; INI PDA.bLowerScene
Bool Function TagFilter() Global Native                 ; INI PDA.bTagFilter
Actor[] Function HeldUppers() Global Native               ; v49h34: the upper halves held for PDA now
Bool Function EndingHalves() Global Native               ; v49h34: INI PDA.bEndingHalves
Function MarkStaked(Actor akLower) Global Native         ; v49h34: this lower half is on its own stake - the DLL keeps it (no clean-up / guards)
Bool Function UpperPairOnly() Global Native             ; v49h33: INI PDA.bUpperPairOnly (upper half: 1:1 only)
Bool Function Beheaded(Actor akActor) Global Native      ; v49h49i: this half's head is off (Next-Gen / a neck-stump item)
Function ApplyWounds(Actor akActor, Int aiSide, Int aiSet) Global Native   ; v49h49m: PDAGX's sculpted wounds on a split half (1 upper / 2 lower, set 1..3)
Bool Function EndingWounds() Global Native              ; v49h49m: INI PDA.bEndingWounds
Bool Function HoldDeadFace(Actor akActor, Int[] aiExpr, Int[] aiMod, Int[] aiPho, Bool abMouthOpen) Global Native   ; v49h49x: INI PDA.bHoldDeadFace
Bool Function AnyExcluded(String asName) Global Native   ; v49h35: INI PDA.sExcludeAnims (both halves: soul gem insertion ...)
Bool Function UpperExcluded(String asName) Global Native ; v49h32: INI PDA.sUpperExcludeAnims (head-stump animations kept off the upper half)
String[] Function UpperPassiveTags() Global Native       ; v49h48r: INI PDA.sUpperPassiveTags (the only tags tried for an upper half)
Actor[] Function PreviewActors() Global Native           ; v49h48t: the tester's preview actors (female, male)
Function PreviewSet(Int aiIdx, Int aiTotal, String asName, String asTags) Global Native   ; v49h48t: the tester's preview line
Bool Function HasAnimEvent(Actor akActor, String asEvent) Global Native   ; v49h76: this event is in the actor's behavior graph (its root's event names)
Function Watch(Actor akActor, String asWhy) Global Native   ; v49h75: [RagWatch] on this NPC (graph events in / out, knock / life, tilt) - log only

Actor[] pendingUpper    ; upper halves whose lower half gets its scene at the next update
Actor heldUpper         ; v49h49f: the player's upper half whose scene was skipped - PDA's OnDying held for its lower half
Float heldSince
Bool holdingDeath
String Property UpperVariant = "BSF Upper Molag BJ" AutoReadOnly   ; v49h75 (was v49h49f's "BSF Molag BJ Vengance S3"): SLAnims/json/BSF_UpperVariants.json
String Property UpperVariantID = "BSF_UpperMolagBJ" AutoReadOnly  ; v49h49l: its SLAL id ("id" in the JSON)
String Property OldUpperVariant = "BSF Molag BJ Vengance S3" AutoReadOnly   ; v49h75: unregistered on load (started mid-sequence, Necro-tagged)
String Property UpperVariantS3 = "BSF Upper Molag BJ S3" AutoReadOnly   ; v49h76: from the 3rd stage (own FNIS mod BSFUpper)
String Property UpperVariantS3ID = "BSF_UpperMolagBJS3" AutoReadOnly
String Property UpperS3EventA1 = "BSFU_MolagBJ_A1_S1" AutoReadOnly   ; v49h76: its first events (FNIS_BSFUpper_List.txt)
String Property UpperS3EventA2 = "BSFU_MolagBJ_A2_S1" AutoReadOnly
String Property UpperVariantPack = "BodySplit Upper Variants" AutoReadOnly ; v49h49l: its SLAL category ("name" in the JSON)
Int upperReg        ; v49h49l: 1 = register the BSF upper variant through SLAL at upperRegAt, 2..5 = see whether SexLab has it
Bool dropOld        ; v49h75: the old upper variant is still registered in this save - unregistered at the next update
Float upperRegAt
sslBaseAnimation[] previewList   ; v49h48t: the upper half's candidate animations (tester preview)
Int previewIdx

Event OnPlayerLoadGame()
	Parent.OnPlayerLoadGame()   ; sslThreadHook: (re)registers this hook with SexLab (its OnInit calls this too)
	RegisterForModEvent("BSF_PDAStake", "OnBsfStake")   ; v49h34: sent by the DLL when it answers the stake ending's menu
	RegisterForModEvent("BSF_PDAEndingClosed", "OnBsfEndingClosed")   ; v49h54: the bandit ending menu closed (the choice is read from PDAGX)
	RegisterForModEvent("BSF_AnimPreview", "OnAnimPreview")   ; v49h48t: the tester's animation preview
	RegisterForModEvent("BSF_PDASeamOverlay", "OnBsfSeamOverlay")   ; v49h49v: the body's seam painted (sent by the DLL at the join)
	Note("SexLab thread hook registered (BSF_PDAHook on BSF_PDABridgeQuest)")
	; v49h49f: SLAL registers its packs per save - a save from before the registration has no BSF upper variant
	SexLabFramework SL = SexLabUtil.GetAPI()
	; v49h49l (user 12/19 00:45, test 00:42:49): the upper half was killed again just before its scene - nothing fitted (the BSF upper
	; variant was still not registered in that save), the scene was skipped and PDA's failed start killed it (KillActor). Now this
	; script registers it by itself, 5 s after the load (SexLab / SLAL done with their own load), the way SLAL's MCM does it.
	If SL && (!SL.GetAnimationByName(UpperVariant) || !SL.GetAnimationByName(UpperVariantS3))
		Note("BSF upper-half variants '" + UpperVariant + "' / '" + UpperVariantS3 + "' are not both registered with SexLab in this save - registering them through SL Anim Loader in 5 s (what its MCM does)")
		upperReg = 1
		upperRegAt = Utility.GetCurrentRealTime() + 5.0
		RegisterForSingleUpdate(5.0)
	Else
		upperReg = 0
	EndIf
	dropOld = SL && SL.GetAnimationByName(OldUpperVariant)   ; v49h75
	If dropOld
		Note("old BSF upper variant '" + OldUpperVariant + "' is registered in this save (PDA's Necro searches pick it) - unregistered in 5 s")
		RegisterForSingleUpdate(5.0)
	EndIf
	If holdingDeath   ; a save from inside a held event: PDA must not stay stuck (real time restarts with each game launch)
		heldSince = Utility.GetCurrentRealTime() - 12.0
		RegisterForSingleUpdate(2.0)
	EndIf
EndEvent

Bool Function CanRunHook(Actor[] _ActorList, String[] _TagList)
	If !_ActorList
		return False
	EndIf
	Int i = _ActorList.Length
	While i > 0
		i -= 1
		If _ActorList[i] && HalfRole(_ActorList[i]) > 0
			return True
		EndIf
	EndWhile
	return False
EndFunction

Bool Function AnimationStarting(sslThreadModel Thread)
	Actor half = Thread.VictimRef
	Int role = 0
	If half
		role = HalfRole(half)
	EndIf
	If role == 0
		Actor[] pos = Thread.Positions
		Int i = 0
		While i < pos.Length && role == 0
			If pos[i]
				role = HalfRole(pos[i])
				If role > 0
					half = pos[i]
				EndIf
			EndIf
			i += 1
		EndWhile
	EndIf
	If role == 0
		return False
	EndIf
	String what = "upper half"
	If role == 2
		what = "lower half"
	EndIf
	If role == 1 && LowerScenes()
		QueueLower(half)
	EndIf
	; v49h49i (user 12/19 00:20): split and beheaded at once - the upper half has no head (no mouth): no scene of its own, PDA's severed
	; head and the lower half get theirs (PDA's OnDying waits for its head, this script for the lower half)
	If role == 1 && Beheaded(half)
		Note("SexLab thread " + Thread + ": upper half " + half + " - beheaded as well (no head on it): its scene is skipped, PDA's severed head and the lower half get theirs")
		HoldDeathForLower(half)
		Thread.Initialize()
		return True
	EndIf
	If !TagFilter()
		Note("SexLab thread " + Thread + ": " + what + " " + half + " - tag filter off (PDA.bTagFilter), PDA's animations kept")
		return True
	EndIf
	Int count = Thread.ActorCount
	sslBaseAnimation[] list = Thread.GetForcedAnimations()
	If list.Length == 0
		list = Thread.GetAnimations()
	EndIf
	Int had = list.Length
	SexLabFramework SL = SexLabUtil.GetAPI()
	sslBaseAnimation[] keep
	String src = ""
	If role == 1
		; v49h48r (user 12/18 07:40): the upper half failed with animations the player plays awake ('Toast Ghost', the FlufyFox
		; blowjobs - picked by the old fallback to any oral animation). Only animations with one of PDA.sUpperPassiveTags (in that
		; order: Sleeping, Unconscious, Dead) are tried, from PDA's list and then a SexLab search; none fits -> the upper half's
		; scene is skipped (the 12/10 rule). v49h48t: Necro allowed again (user 12/18 09:41, the 4th tag).
		String[] passive = UpperPassiveTags()
		keep = sslUtility.AnimationArray(0)
		src = "no passive (sleeping / unconscious) animation"
		; v49h75: the BSF upper variant by its name first (its tags no longer let any search find it) - what PDA's list gave every
		; upper half until now ('BSF Molag BJ Vengance S3', the only one of PDA's list that fitted), started at its sequence's start
		If SL
			; v49h76: the variant from the 3rd stage when its FNIS events are in this half's graph (Pandora run with BSFUpper), else from S1
			sslBaseAnimation uv = None
			String uvWhy = ""
			Bool s3Graph = HasAnimEvent(half, UpperS3EventA1) && HasAnimEvent(half, UpperS3EventA2)
			If s3Graph
				uv = SL.GetAnimationByName(UpperVariantS3)
				If !uv
					uvWhy = " ('" + UpperVariantS3 + "' not registered with SexLab yet - from S1)"
				EndIf
			Else
				uvWhy = " (" + UpperS3EventA1 + " not in the behavior graph - FNIS_BSFUpper_Behavior.hkx / Pandora not run yet - from S1)"
			EndIf
			If !uv
				uv = SL.GetAnimationByName(UpperVariant)
			EndIf
			If uv && uv.PositionCount == count && !AnyExcluded(uv.Name)
				keep = sslUtility.AnimationArray(1)
				keep[0] = uv
				src = "the BSF upper variant (by name)" + uvWhy
			EndIf
		EndIf
		Int pi = 0
		While keep.Length == 0 && passive && pi < passive.Length
			If passive[pi] != ""
				keep = Pick(list, role, count, passive[pi], "")   ; v49h48t: Necro allowed (user 12/18 09:41)
				src = "PDA's list, " + passive[pi]
				If keep.Length == 0 && SL
					keep = Pick(SL.GetAnimationsByTags(count, passive[pi] + ",Oral", "Vaginal,Anal", True), role, count, passive[pi], "")
					src = "SexLab search, " + passive[pi] + " (none of PDA's " + had + " fit)"
				EndIf
			EndIf
			pi += 1
		EndWhile
		If keep.Length == 0
			src = "no animation tagged " + JoinTags(passive) + " fits " + count + " actors - animations played awake are not used for an upper half"
		EndIf
	Else
		; v49h31: the lower half takes "Necro" animations first (PDA's own Necro tags), then any vaginal / anal one
		String want = "Necro"
		keep = Pick(list, role, count, want, "")
		src = "PDA's list, " + want
		If keep.Length == 0 && SL
			keep = Pick(SL.GetAnimationsByTags(count, "Necro", "Oral", True), role, count, want, "")
			src = "SexLab search, " + want + " (none of PDA's " + had + " fit)"
		EndIf
		If keep.Length == 0
			keep = Pick(list, role, count, "", "")
			src = "PDA's list, no " + want + " animation fits " + count + " actors"
		EndIf
		If keep.Length == 0 && SL
			keep = Pick(SL.GetAnimationsByTags(count, "Vaginal,Anal", "Oral", False), role, count, "", "")
			src = "SexLab search, no " + want + " animation fits " + count + " actors (none of PDA's " + had + " fit)"
		EndIf
	EndIf
	If keep.Length == 0
		; user 12/10: no fitting animation -> this half's scene is skipped. Initialize() is SexLab's own clean-up (its FATAL path):
		; StartThread then finds no actor and returns None, and PDA goes on as after any failed scene.
		Note("SexLab thread " + Thread + ": " + what + " " + half + " - no fitting animation for " + count + " actors (" + src + ") - scene skipped")
		If role == 1
			HoldDeathForLower(half)   ; v49h49f: before PDA's KillActor (right after this failed start)
		EndIf
		Thread.Initialize()
		return True
	EndIf
	Thread.SetForcedAnimations(keep)
	Thread.SetAnimations(keep)
	Note("SexLab thread " + Thread + ": " + what + " " + half + " - " + keep.Length + " animation(s) from " + src + ", first '" + keep[0].Name + "'")
	; v49h75: what each NPC of this scene's graph is sent and takes ([RagWatch] in BodySplitFramework.log; the player is not watched)
	Actor[] wpos = Thread.Positions
	Int wi = 0
	While wpos && wi < wpos.Length
		If wpos[wi] && wpos[wi] != Game.GetPlayer()
			Watch(wpos[wi], "PDA scene (" + what + "): " + keep[0].Name)
		EndIf
		wi += 1
	EndWhile
	; v49h35 tag check: what SexLab itself says about each animation handed over (its own tags, not the SLAL files)
	Int k = 0
	While k < keep.Length && k < 12
		Note("   " + what + " #" + k + " " + TagLine(keep[k]))
		k += 1
	EndWhile
	return True
EndFunction

; upper half: oral and neither vaginal nor anal, and not named in PDA.sUpperExcludeAnims - lower half: vaginal or anal and not oral.
; want: a tag the animation must have ("" = none); avoid: a tag it must not have ("" = none)
Bool Function Fits(sslBaseAnimation a, Int role, String want, String avoid)
	; v49h35: the tags are read once from SexLab's own list of the animation (GetTags) and looked up there
	If AnyExcluded(a.Name)
		return False
	EndIf
	String[] t = a.GetTags()
	If !t
		return False
	EndIf
	If want != "" && t.Find(want) < 0
		return False
	EndIf
	If avoid != "" && t.Find(avoid) >= 0
		return False
	EndIf
	Bool oral = t.Find("Oral") >= 0
	Bool vag = t.Find("Vaginal") >= 0
	Bool anal = t.Find("Anal") >= 0
	If role == 1
		If UpperPairOnly() && (a.PositionCount > 2 || IsGroupTags(t))
			return False
		EndIf
		return oral && !vag && !anal && !UpperExcluded(a.Name)
	EndIf
	return (vag || anal) && !oral
EndFunction

; v49h48r: "A / B / C" for the log
String Function JoinTags(String[] t)
	String s = ""
	Int i = 0
	While t && i < t.Length
		If t[i] != ""
			If s != ""
				s += " / "
			EndIf
			s += t[i]
		EndIf
		i += 1
	EndWhile
	return s
EndFunction

; v49h35: "'name' (positions n) [tag, tag, ...]" from SexLab's own data of the animation
String Function TagLine(sslBaseAnimation a)
	If !a
		return "(none)"
	EndIf
	String[] t = a.GetTags()
	String s = ""
	Int i = 0
	While t && i < t.Length
		If t[i] != ""
			If s != ""
				s += ","
			EndIf
			s += t[i]
		EndIf
		i += 1
	EndWhile
	return "'" + a.Name + "' (positions " + a.PositionCount + ") [" + s + "]"
EndFunction

; v49h33: SexLab's group-scene tags (any of them = an animation made for 3 or more)
Bool Function IsGroupTags(String[] t)
	return t.Find("Threesome") >= 0 || t.Find("Foursome") >= 0 || t.Find("Fivesome") >= 0 || t.Find("Group") >= 0 || t.Find("Gangbang") >= 0 || t.Find("Orgy") >= 0 || t.Find("FMM") >= 0 || t.Find("MMF") >= 0 || t.Find("FFM") >= 0 || t.Find("MFF") >= 0 || t.Find("MMMF") >= 0 || t.Find("FMMM") >= 0
EndFunction

sslBaseAnimation[] Function Pick(sslBaseAnimation[] list, Int role, Int count, String want, String avoid)
	Int len = list.Length
	If len == 0
		return sslUtility.AnimationArray(0)
	EndIf
	; v49h48t: every element is written here - SKSE leaves a new Bool array's values random (fill ignored)
	Bool[] ok = Utility.CreateBoolArray(len, False)
	Int n = 0
	Int i = 0
	While i < len
		sslBaseAnimation a = list[i]
		Bool fit = a && a.PositionCount == count && Fits(a, role, want, avoid)
		ok[i] = fit
		If fit
			n += 1
		EndIf
		i += 1
	EndWhile
	sslBaseAnimation[] out = sslUtility.AnimationArray(n)
	Int k = 0
	i = 0
	While i < len && k < n
		If ok[i]
			out[k] = list[i]
			k += 1
		EndIf
		i += 1
	EndWhile
	return out
EndFunction

Function QueueLower(Actor akUpper)
	If !pendingUpper
		pendingUpper = new Actor[8]
	EndIf
	If pendingUpper.Find(akUpper) < 0
		Int slot = pendingUpper.Find(None)
		If slot >= 0
			pendingUpper[slot] = akUpper
		EndIf
	EndIf
	RegisterForSingleUpdate(3.0)   ; PDA starts its severed head's scene 3 s after the body's (pdaBanditPlayerScript.StartBanditNecro)
EndFunction

Event OnUpdate()
	If dropOld
		DropOldVariant()
	EndIf
	If upperReg > 0
		UpperRegStep()
	EndIf
	If pendingUpper
		Int i = 0
		While i < pendingUpper.Length
			Actor up = pendingUpper[i]
			pendingUpper[i] = None
			If up
				StartLower(up)
			EndIf
			i += 1
		EndWhile
	EndIf
	If holdingDeath
		CheckHeldDeath()
	EndIf
EndEvent

; ---- v49h75: the old upper variant out of SexLab - SexLab's own call (sslAnimationSlots.UnregisterAnimation: frees the slot, clears
; SexLab's animation / tag caches), with the registrar SexLab itself stored on the animation (sslBaseObject.Registry)
Function DropOldVariant()
	dropOld = False
	SexLabFramework SL = SexLabUtil.GetAPI()
	If !SL
		return
	EndIf
	sslBaseAnimation old = SL.GetAnimationByName(OldUpperVariant)
	If !old
		return
	EndIf
	String reg = old.Registry
	sslAnimationSlots slots = SL.AnimSlots
	Bool ok = slots && reg != "" && slots.UnregisterAnimation(reg)
	If ok
		Note("old BSF upper variant '" + OldUpperVariant + "' unregistered from SexLab (registrar '" + reg + "')")
	Else
		Note("old BSF upper variant '" + OldUpperVariant + "' could NOT be unregistered (registrar '" + reg + "', slots " + slots + ") - SLAL MCM: unregister it by hand")
	EndIf
EndFunction

; ---- v49h49l: the BSF upper variant registered through SL Anim Loader, as its MCM does: OnConfigOpen -> slalData.reloadData() (reads
; Data/SLAnims/json), the animation's toggle -> JMap.setInt(slalData.getEnableState(), id, 1), the page's "Register" button ->
; slalLoader.registerCategoryAnimations(page) (SLAnimLoader.esp 0x284D 'SLAnimLoader', script slalLoader - read from its .pex).
; SexLab fills the slot through a mod event, so whether it came is looked at 3 s later (up to 4 times).
Function UpperRegStep()
	Float now = Utility.GetCurrentRealTime()
	If now < upperRegAt
		RegisterForSingleUpdate(upperRegAt - now + 0.1)
		return
	EndIf
	SexLabFramework SL = SexLabUtil.GetAPI()
	If SL && SL.GetAnimationByName(UpperVariant) && SL.GetAnimationByName(UpperVariantS3)
		If upperReg > 1
			Note("BSF upper-half variants '" + UpperVariant + "' / '" + UpperVariantS3 + "' are registered with SexLab now (SL Anim Loader, pack '" + UpperVariantPack + "')")
		EndIf
		upperReg = 0
		return
	EndIf
	If upperReg == 1
		upperReg = 2
		slalLoader ld = Game.GetFormFromFile(0x0000284D, "SLAnimLoader.esp") as slalLoader
		If !ld
			Note("BSF upper-half variant: SL Anim Loader (SLAnimLoader.esp) not found - not registered; an upper half without a fitting animation gets no scene")
			Debug.Notification("BodySplit: upper-half animation not registered (SL Anim Loader missing)")
			upperReg = 0
			return
		EndIf
		If slalData.getAnimInfo(UpperVariantID) == 0 || slalData.getAnimInfo(UpperVariantS3ID) == 0
			slalData.reloadData()
		EndIf
		If slalData.getAnimInfo(UpperVariantID) == 0
			Note("BSF upper-half variant: SL Anim Loader did not find '" + UpperVariantID + "' in Data/SLAnims/json (BSF_UpperVariants.json) - not registered")
			Debug.Notification("BodySplit: upper-half animation JSON not found (SLAnims/json)")
			upperReg = 0
			return
		EndIf
		JMap.setInt(slalData.getEnableState(), UpperVariantID, 1)
		If slalData.getAnimInfo(UpperVariantS3ID) != 0
			JMap.setInt(slalData.getEnableState(), UpperVariantS3ID, 1)   ; v49h76
		Else
			Note("BSF upper-half variant: '" + UpperVariantS3ID + "' not in Data/SLAnims/json - only '" + UpperVariant + "' registered")
		EndIf
		Int n = ld.registerCategoryAnimations(UpperVariantPack)
		Note("BSF upper-half variant: SL Anim Loader asked to register pack '" + UpperVariantPack + "' (its toggle on) - it started " + n + " registration(s)")
	ElseIf upperReg >= 5
		Note("BSF upper-half variants '" + UpperVariant + "' / '" + UpperVariantS3 + "' are still not both in SexLab after the registration - an upper half without a fitting animation gets no scene (SLAL MCM: register 'BodySplit Upper Variants' by hand)")
		Debug.Notification("BodySplit: upper-half animation not registered (SL Anim Loader MCM)")
		upperReg = 0
		return
	Else
		upperReg += 1
	EndIf
	upperRegAt = now + 3.0
	RegisterForSingleUpdate(3.0)
EndFunction

; ---- v49h49f: a skipped scene of the player's upper half - PDA's OnDying waits for the lower half's and the followers' scenes
; (PDA's OnDying runs only while PDA_IgnoreDeath is 0: PDA's own switch, set by it at the start of each OnDying)
Function HoldDeathForLower(Actor akUpper)
	pdaBanditPlayerScript ps = BanditPlayer()
	If !ps || !ps.PDA_IgnoreDeath || akUpper != Game.GetPlayer() || holdingDeath
		return
	EndIf
	ps.PDA_IgnoreDeath.SetValue(1)
	holdingDeath = True
	heldUpper = akUpper
	heldSince = Utility.GetCurrentRealTime()
	Note("upper half " + akUpper + ": scene skipped - PDA's death count / ending held (PDA_IgnoreDeath 1) until its lower half and the followers are out of their scenes")
	; the lower half's scene was queued 3 s ahead (QueueLower); the check runs once that update has started it
EndFunction

Function CheckHeldDeath()
	Float waited = Utility.GetCurrentRealTime() - heldSince
	pdaBanditPlayerScript ps = BanditPlayer()
	SexLabFramework SL = SexLabUtil.GetAPI()
	String busy = ""
	If SL && heldUpper
		Actor lo = LowerOf(heldUpper)
		If lo && SL.FindActorController(lo) >= 0
			busy = "lower half " + lo
		EndIf
	EndIf
	If SL && ps && ps.Followers
		Int f = 0
		While f < ps.Followers.Length
			Actor fa = None
			If ps.Followers[f]
				fa = ps.Followers[f].GetActorRef()
			EndIf
			If fa && SL.FindActorController(fa) >= 0
				If busy != ""
					busy += ", "
				EndIf
				busy += "follower " + fa
			EndIf
			f += 1
		EndWhile
	EndIf
	; the lower half starts 3 s after the skip, PDA's followers 3 s apart after it: 12 s before "nobody in a scene" counts
	If ps && waited < 300.0 && (busy != "" || waited < 12.0)
		RegisterForSingleUpdate(2.0)
		return
	EndIf
	holdingDeath = False
	heldUpper = None
	If !ps
		Note("held PDA death: PDA's bandit event is gone (" + (waited as Int) + " s) - nothing to go on with")
		return
	EndIf
	String why = "their scenes are over"
	If waited >= 300.0
		why = "300 s passed (" + busy + " still in a scene)"
	EndIf
	Note("held PDA death: " + why + " after " + (waited as Int) + " s - PDA's own OnDying called (its death count, aftermath, ending)")
	ps.PDA_IgnoreDeath.SetValue(0)
	ps.OnDying(None)
EndFunction

Function StartLower(Actor akUpper)
	Actor lo = LowerOf(akUpper)
	If !lo
		Note("lower half of " + akUpper + ": none held (copy gone) - no scene")
		return
	EndIf
	SexLabFramework SL = SexLabUtil.GetAPI()
	; v49h31: IsActorActive is only "in SexLab's AnimatingFaction". The lower half is a copy of the same base record as the
	; upper half (for the player: the player's own NPC record), and at 10:31:20 (user log 12/11) it read as active 3 s after
	; the player's scene began although it was in no thread. Only a real thread counts now; SexLab's own ValidateActor
	; removes such a stale faction entry itself ("Was in AnimatingFaction but not in a thread").
	If SL
		Int tid = SL.FindActorController(lo)
		If tid >= 0
			Note("lower half " + lo + " is in SexLab thread " + tid + " - this round skipped")
			return
		EndIf
		If SL.IsActorActive(lo)
			Note("lower half " + lo + ": in SexLab's AnimatingFaction but in no thread (shared base record) - going on, SexLab clears it")
		EndIf
	EndIf
	pdaBanditPlayerScript ps = BanditPlayer()
	If !ps || !ps.necroScript || !ps.MCMScript
		Note("lower half " + lo + ": PDA's bandit event is not running - its own scenes exist only there (as PDA's severed head)")
		return
	EndIf
	String tags = ps.MCMScript.GetNecroTags()
	Actor[] acts = ps.necroScript.PrepareActors(lo, False, False, ps.Bandits, ps.Followers, tags, ps.MCMScript.GetNecroTagsEx())
	If !acts || acts.Length < 2 || !acts[1]
		Note("lower half " + lo + ": no free bandit for a scene this round")
		return
	EndIf
	Bool ok = ps.necroScript.startNecro(acts, tags, "Oral")
	String upState = ""
	If SL
		upState = ", upper half in thread " + SL.FindActorController(akUpper) + ", lower half in thread " + SL.FindActorController(lo)
	EndIf
	Note("lower half " + lo + ": PDA scene with " + acts[1] + " (" + acts.Length + " actors, tags '" + tags + "', excluded 'Oral') -> " + ok + upState)
EndFunction

pdaBanditPlayerScript Function BanditPlayer()
	Quest q = Game.GetFormFromFile(0x0000AF72, "Player Death Aftermath.esp") as Quest
	If !q || !q.IsRunning()
		return None
	EndIf
	Int n = q.GetNumAliases()
	Int i = 0
	While i < n
		pdaBanditPlayerScript s = q.GetNthAlias(i) as pdaBanditPlayerScript
		If s
			return s
		EndIf
		i += 1
	EndWhile
	return None
EndFunction

; ============================================================ v49h34 stake ending: the halves stay apart
Int Property LED_BISECT = 512 AutoReadOnly   ; PDAGX_Main.LED_BISECT
Bool stakeBusy

Event OnBsfStake(String asEventName, String asArg, Float afNum, Form akSender)
	HalvesEnding(PDAGX_Hooks.Main(), True)
EndEvent

; v49h54 (user 12/20 15:39: the upper half ended with PDAGX's arms-cut body and FEET lay on the ground): log 15:33:46 - the DLL never
; caught the stake button (its message-box callback watch did not fire), so no BSF_PDAStake: PDAGX treated the split player as a whole
; body ("gore: both arms (DMF cut=1)", "gore: feet"). The choice is now read from PDAGX itself once the ending menu closes:
; PDAGX_Main.OnEndingMenu / OnDecapMenu set ForcedStyle() right after their Show() returns (1 stake, 2 hook; 0 = sell / hang / revive).
; Stake: as before (upper half = PDAGX's bisect upper half, lower half on its own stake). Hook: the upper half is PDAGX's bisect upper
; half too (PDAGX then hooks it by the chest, no gore body, no limbs on the ground); the lower half stays where it lies, kept by the DLL.
Event OnBsfEndingClosed(String asEventName, String asArg, Float afNum, Form akSender)
	PDAGX_Main m = PDAGX_Hooks.Main()
	If !m
		Note("ending menu closed - Player Death Aftermath Addon (PDAGX) not loaded: PDA's own ending")
		return
	EndIf
	Utility.Wait(0.5)     ; PDAGX's menu function sets its answer right after Show() returns (the next VM frame)
	Int st = m.ForcedStyle()
	If st == 1
		Note("ending menu closed: PDAGX's answer = stake (ForcedStyle 1) - the halves stay apart")
		HalvesEnding(m, True)
	ElseIf st == 2
		Note("ending menu closed: PDAGX's answer = hook (ForcedStyle 2) - upper half = PDAGX's bisect upper half, lower half stays on the ground")
		HalvesEnding(m, False)
	Else
		Note("ending menu closed: PDAGX's answer " + st + " (not stake / hook) - nothing done")
	EndIf
EndEvent

Function HalvesEnding(PDAGX_Main m, Bool abStakeLower)
	If stakeBusy || !EndingHalves()
		return
	EndIf
	stakeBusy = True
	Actor[] ups = HeldUppers()
	Int n = 0
	If ups
		n = ups.Length
	EndIf
	; 1) right away (PDA impales the body only after its black-out): PDAGX must see each upper half as its bisect upper half
	Int i = 0
	While i < n
		Actor u1 = ups[i]
		If u1 && LowerOf(u1)
			MarkStaked(LowerOf(u1))   ; before PDA lets go of the pair: the DLL keeps this lower half (no clean-up)
		EndIf
		If u1 && m
			If Math.LogicalAnd(m.LedgerGet(u1), LED_BISECT) == 0
				m.LedgerAdd(u1, LED_BISECT)
			EndIf
			Note("stake ending: upper half " + u1 + " marked as PDAGX's bisect upper half (ledger " + m.LedgerGet(u1) + ") - no gore body, no limbs on the ground")
		ElseIf u1
			Note("stake ending: upper half " + u1 + " - Player Death Aftermath Addon (PDAGX) not loaded, PDA's own ending")
		EndIf
		i += 1
	EndWhile
	; 2) each lower half on its own stake, once its upper half is on PDA's stake (the hook ending: it stays where it lies)
	i = 0
	If !abStakeLower
		i = n
	EndIf
	While i < n
		Actor u2 = ups[i]
		Actor l2 = None
		If u2
			l2 = LowerOf(u2)
		EndIf
		If u2 && l2
			StakeLower(m, u2, l2)
		EndIf
		i += 1
	EndWhile
	stakeBusy = False
EndFunction

Function StakeLower(PDAGX_Main m, Actor up, Actor lo)
	; PDA impales the body after its black-out; PDAGX marks it done in that same call (OnImpale -> MarkDone)
	Float t0 = Utility.GetCurrentRealTime()
	If m
		While !m.RecentlyDone(up) && Utility.GetCurrentRealTime() - t0 < 120.0
			Utility.Wait(0.5)
		EndWhile
		If !m.RecentlyDone(up)
			Note("stake ending: upper half " + up + " was not impaled within 120 s - its lower half " + lo + " stays where it is")
			return
		EndIf
	Else
		Utility.Wait(20.0)
	EndIf
	Utility.Wait(2.0)     ; PDA's pose + PDAGX's body setup of the upper half first (as PDAGX's own staked lower half waits)
	DeadFace(up)          ; v49h49x: the player's own head on the stake - PDA's death expression held for good
	; v49h49m (user 12/19 15:58): PDAGX's stab / slash wounds on our halves too - one of its 3 wound sets for both halves, the texture by
	; PDAGX's own BodyOverlay (its look: tint, no glow), the shape (sculpted into PDAGX's wounded Toast bisect halves) by the DLL
	Int woundSet = Utility.RandomInt(1, 3)
	WoundHalf(m, up, 1, woundSet)
	Quest q = Game.GetFormFromFile(0x00000D62, "Player Death Aftermath.esp") as Quest
	pdaUtilityScript pda = q as pdaUtilityScript
	If !pda || !lo.Is3DLoaded()
		Note("stake ending: lower half " + lo + " - PDA's utility script or its 3D missing, not staked")
		return
	EndIf
	If m
		m.MarkDone(lo)          ; PDA's impale hooks must not treat the half as a new victim (as PDAGX does for its own)
		m.RegisterLower(lo)     ; PDAGX: lower body only (PartsOf 2)
		m.NoteLower(lo, up)
	EndIf
	Watch(lo, "PDA stake: lower half")   ; v49h75: its graph / knock / life / tilt from here on ([RagWatch])
	; v49h75: a body that stands - as PDAGX's own staked lower half (a living actor: ImpaleActor skips ResurrectActor and the pose lands)
	StandForStake(pda, lo)
	; beside the upper half's stake: the place PDAGX_Main.RunStakedLower uses
	Float az = up.GetAngleZ()
	lo.MoveTo(up, Math.Cos(az) * 110.0 - Math.Sin(az) * 20.0, -Math.Sin(az) * 110.0 - Math.Cos(az) * 20.0, 0.0, False)
	lo.SetAngle(0.0, 0.0, az)
	Utility.Wait(0.2)
	Note("stake ending: lower half " + lo + " before ImpaleActor: dead " + lo.IsDead() + ", knock state " + PO3_SKSEFunctions.GetActorKnockState(lo))
	pda.ImpaleActor(lo, "1Toast5", False, False)
	Utility.Wait(0.5)
	lo.SetDontMove(True)
	If m
		m.PieceBlood(lo)
		m.Bleed(lo, "body")
	EndIf
	WoundHalf(m, lo, 2, woundSet)
	Note("stake ending: lower half " + lo + " on its own stake (pose 1Toast5) beside upper half " + up + " (" + ((Utility.GetCurrentRealTime() - t0) as Int) + " s)")
EndFunction

; v49h75: our lower half is a dead copy - PDA's ImpaleActor would revive it (ResurrectActor) and send the pose 0.2 s later while the body is
; still knocked down. Here: calmed like PDAGX's CalmCopy (PO3 PreventActorDetection / PreventActorDetecting, Aggression 0, StopCombat),
; revived by PDA's own ResurrectActor, and waited for until it stands (knock state 0 - PDA's own wait for the player), at most 8 s
Function StandForStake(pdaUtilityScript pda, Actor lo)
	Float t0 = Utility.GetCurrentRealTime()
	PO3_SKSEFunctions.PreventActorDetection(lo)
	PO3_SKSEFunctions.PreventActorDetecting(lo)
	lo.SetActorValue("Aggression", 0.0)
	lo.StopCombat()
	Bool wasDead = lo.IsDead()
	If wasDead
		pda.ResurrectActor(lo)
	EndIf
	Int ks = PO3_SKSEFunctions.GetActorKnockState(lo)
	While (lo.IsDead() || ks != 0) && Utility.GetCurrentRealTime() - t0 < 8.0
		Utility.Wait(0.25)
		ks = PO3_SKSEFunctions.GetActorKnockState(lo)
	EndWhile
	lo.SetDontMove(True)
	Note("stake ending: lower half " + lo + " - dead before " + wasDead + ", after PDA's ResurrectActor: dead " + lo.IsDead() + ", knock state " + ks + " (0 = standing) after " + ((Utility.GetCurrentRealTime() - t0) as Int) + " s")
EndFunction

; v49h49m: PDAGX's wound set aiSet ("bisect_up_a" / "bisect_lo_a" = its Toast "Guro Bisect Horiz Upper / Lower" wounds) on one half
Function WoundHalf(PDAGX_Main m, Actor a, Int aiSide, Int aiSet)
	If !m || !a || !EndingWounds()
		return
	EndIf
	String fam = "bisect_up_a"
	If aiSide == 2
		fam = "bisect_lo_a"
	EndIf
	String tex = "body_wounds_" + fam + "_w" + aiSet + "_down.dds"
	If m.OvlExists(tex)
		m.BodyOverlay(a, tex)
		If m.OvlExists("hands_wounds_" + fam + "_w" + aiSet + "_down.dds")
			m.HandOverlay(a, "hands_wounds_" + fam + "_w" + aiSet + "_down.dds")
		EndIf
		If m.OvlExists("feet_wounds_" + fam + "_w" + aiSet + "_down.dds")
			m.FeetOverlay(a, "feet_wounds_" + fam + "_w" + aiSet + "_down.dds")
		EndIf
		ApplyWounds(a, aiSide, aiSet)
		Note("stake ending: PDAGX wounds set " + aiSet + " on " + a + " (" + tex + " + the sculpted shape)")
	Else
		Note("stake ending: PDAGX's wound texture " + tex + " not found - no wounds on " + a)
	EndIf
EndFunction

; ---- v49h49v (user 12/19 19:45): the sewn body's seam painted on the skin - a RaceMenu body overlay (the 3BA UV map's midline), so it
; stays one line on the sternum between the breasts and moves / swells with the skin. NiOverride keeps it in RaceMenu's co-save.
String Property SeamOverlayTex = "BodySplitFramework\\Seam\\BSF_SeamBody.dds" AutoReadOnly

Event OnBsfSeamOverlay(String asEventName, String asArg, Float afNum, Form akSender)
	; v49h49y: afNum 0 / 1 = the body (BSF_SeamBody.dds), 2 = the body and the face (BSF_SeamHead.dds, High Poly Head UV), 3 = the face alone
	Actor a = akSender as Actor
	If !a
		return
	EndIf
	Int what = afNum as Int
	NiOverride.AddOverlays(a)
	If what != 3
		PutSeamOverlay(a, "Body", NiOverride.GetNumBodyOverlays(), SeamOverlayTex)
	EndIf
	If what >= 2
		PutSeamOverlay(a, "Face", NiOverride.GetNumFaceOverlays(), SeamHeadTex)
	EndIf
EndEvent

String Property SeamHeadTex = "BodySplitFramework\\Seam\\BSF_SeamHead.dds" AutoReadOnly

Function PutSeamOverlay(Actor a, String part, Int n, String tex)
	Bool fem = a.GetLeveledActorBase().GetSex() == 1
	If n <= 0
		Note("seam overlay: " + part + " overlays are off (skee64.ini [Overlays/" + part + "] iNumOverlays = 0)")
		return
	EndIf
	Int i = 0
	Int freeSlot = -1
	While i < n
		String cur = NiOverride.GetNodeOverrideString(a, fem, part + " [Ovl" + i + "]", 9, 0)
		If cur == tex
			Note("seam overlay already on " + a + " (" + part + " [Ovl" + i + "])")
			LookSeamOverlay(a, fem, part + " [Ovl" + i + "]")   ; v49h49y: the lighting values of this version on an old slot too
			return
		EndIf
		If freeSlot < 0 && (cur == "" || cur == "actors\\character\\overlays\\default.dds" || cur == "Actors\\Character\\Overlays\\Default.dds")
			freeSlot = i
		EndIf
		i += 1
	EndWhile
	If freeSlot < 0
		Note("seam overlay: no free " + part + " overlay slot on " + a + " (" + n + " slots - raise iNumOverlays under [Overlays/" + part + "] in skee64.ini)")
		return
	EndIf
	String useNode = part + " [Ovl" + freeSlot + "]"
	NiOverride.AddNodeOverrideString(a, fem, useNode, 9, 0, tex, true)
	LookSeamOverlay(a, fem, useNode)
	Note("seam overlay: " + tex + " -> " + useNode + " on " + a)
EndFunction

; v49h49y (user 22:36 photo: the painted body seam bright orange with pale threads, the face's mesh seam dark): the overlay took the skin's
; soft lighting / rim light (lighting effect 1 / 2) - PDAGX's blood overlays had the same glow and switch both off (PDAGX_Main.SetOverlay,
; v1.1.4). Body and face overlays get the same values, so the two halves of the line look alike.
Function LookSeamOverlay(Actor a, Bool fem, String useNode)
	NiOverride.AddNodeOverrideInt(a, fem, useNode, 7, -1, 0xFFFFFF, true)    ; tint: none (the texture's own colours)
	NiOverride.AddNodeOverrideFloat(a, fem, useNode, 8, -1, 1.0, true)       ; alpha
	NiOverride.AddNodeOverrideInt(a, fem, useNode, 0, -1, 0, true)           ; emissive colour: black (an overlay can inherit the skin's)
	NiOverride.AddNodeOverrideFloat(a, fem, useNode, 1, -1, 0.0, true)       ; emissive: off
	NiOverride.AddNodeOverrideFloat(a, fem, useNode, 2, -1, 30.0, true)      ; glossiness
	NiOverride.AddNodeOverrideFloat(a, fem, useNode, 3, -1, 0.35, true)      ; specular
	NiOverride.AddNodeOverrideFloat(a, fem, useNode, 4, -1, 0.0, true)       ; lighting effect 1 (soft lighting): off
	NiOverride.AddNodeOverrideFloat(a, fem, useNode, 5, -1, 0.0, true)       ; lighting effect 2 (rim light): off
EndFunction

; ---- v49h48t (user 12/18 09:41): the tester's preview of the upper half's candidate animations, one by one in 3D

Event OnAnimPreview(String asEventName, String asArg, Float afNum, Form akSender)
	SexLabFramework SL = SexLabUtil.GetAPI()
	If !SL
		Note("Preview: SexLab not found")
		return
	EndIf
	If asArg == "stop"
		StopPreview(SL)
		PreviewSet(0, 0, "stopped", "")
		Note("Preview: stopped")
		return
	EndIf
	If asArg == "start" || !previewList
		previewList = BuildPreview(SL)
		previewIdx = 0
		Note("Preview: " + previewList.Length + " candidate animation(s) for a split upper half (tags " + JoinTags(UpperPassiveTags()) + ", oral, no vaginal / anal, 2 actors, excluded names left out)")
		Int k = 0
		While k < previewList.Length
			Note("   preview #" + (k + 1) + " " + TagLine(previewList[k]))
			k += 1
		EndWhile
	ElseIf asArg == "next"
		previewIdx += 1
	ElseIf asArg == "prev"
		previewIdx -= 1
	ElseIf asArg == "goto"
		previewIdx = (afNum as Int) - 1
	EndIf
	If previewList.Length == 0
		PreviewSet(0, 0, "no candidate animation", "")
		Debug.Notification("BSF preview: no candidate animation")
		return
	EndIf
	If previewIdx >= previewList.Length
		previewIdx = 0
	ElseIf previewIdx < 0
		previewIdx = previewList.Length - 1
	EndIf
	PlayPreview(SL)
EndEvent

sslBaseAnimation[] Function BuildPreview(SexLabFramework SL)
	sslBaseAnimation[] acc = new sslBaseAnimation[128]
	Int n = 0
	String[] tags = UpperPassiveTags()
	Int ti = 0
	While tags && ti < tags.Length
		If tags[ti] != ""
			sslBaseAnimation[] found = SL.GetAnimationsByTags(2, tags[ti] + ",Oral", "Vaginal,Anal", True)
			Int j = 0
			While found && j < found.Length && n < 128
				sslBaseAnimation a = found[j]
				If a && acc.Find(a) < 0 && a.PositionCount == 2 && Fits(a, 1, tags[ti], "")
					acc[n] = a
					n += 1
				EndIf
				j += 1
			EndWhile
		EndIf
		ti += 1
	EndWhile
	sslBaseAnimation[] out = sslUtility.AnimationArray(n)
	Int i = 0
	While i < n
		out[i] = acc[i]
		i += 1
	EndWhile
	return out
EndFunction

Function StopPreview(SexLabFramework SL)
	Actor[] acts = PreviewActors()
	Int i = 0
	While acts && i < acts.Length
		If acts[i]
			Int tid = SL.FindActorController(acts[i])
			If tid >= 0
				sslThreadController c = SL.GetController(tid)
				If c
					c.EndAnimation(True)
				EndIf
			EndIf
		EndIf
		i += 1
	EndWhile
	Float waited = 0.0
	While acts && acts.Length >= 2 && waited < 8.0 && ((acts[0] && SL.IsActorActive(acts[0])) || (acts[1] && SL.IsActorActive(acts[1])))
		Utility.Wait(0.5)
		waited += 0.5
	EndWhile
EndFunction

Function PlayPreview(SexLabFramework SL)
	Actor[] acts = PreviewActors()
	If !acts || acts.Length < 2 || !acts[0] || !acts[1]
		Note("Preview: the preview actors are gone - press start again")
		PreviewSet(0, 0, "no preview actors - press start again", "")
		return
	EndIf
	StopPreview(SL)
	Utility.Wait(1.0)
	sslBaseAnimation a = previewList[previewIdx]
	sslBaseAnimation[] one = sslUtility.AnimationArray(1)
	one[0] = a
	Actor[] pos = new Actor[2]
	pos[0] = acts[0]
	pos[1] = acts[1]
	Int tid = SL.StartSex(pos, one, acts[0], None, False, "")
	PreviewSet(previewIdx + 1, previewList.Length, a.Name, JoinTags(a.GetTags()))
	Note("Preview " + (previewIdx + 1) + "/" + previewList.Length + " " + TagLine(a) + " -> SexLab thread " + tid)
	Debug.Notification("BSF preview " + (previewIdx + 1) + "/" + previewList.Length + ": " + a.Name)
EndFunction

; v49h49x user 12/19 21:29 / 21:40: PDA's death expression must stay on the player's dead face for good (it blinked like a living face).
; PDA's own values (its MCM's death expression: GetDeathExpression / Modifier / Phoneme, as ApplyDeadExpression sets them) + its 1Toast
; rule (the mouth open on the stake) go to the DLL, which keeps them on the face every frame while the player is dead (PDA.bHoldDeadFace).
Function DeadFace(Actor a, Bool abNote = True)
	If !a || a != Game.GetPlayer() || Beheaded(a)    ; beheaded: the face is on PDA's severed-head copy (an NPC: no blink)
		return
	EndIf
	Quest q = Game.GetFormFromFile(0x00000D62, "Player Death Aftermath.esp") as Quest
	pdaUtilityScript pda = q as pdaUtilityScript
	If !pda
		return
	EndIf
	If pda.PDA_EnableDeathExpression && pda.PDA_EnableDeathExpression.GetValue() != 1
		If abNote
			Note("stake ending: PDA's death expression is off in its MCM - the player's face left alone")
		EndIf
		return
	EndIf
	If HoldDeadFace(a, pda.GetDeathExpression(), pda.GetDeathModifier(), pda.GetDeathPhoneme(), True) && abNote
		Note("stake ending: PDA's death expression held on the player's face (PDA.bHoldDeadFace)")
	EndIf
EndFunction
