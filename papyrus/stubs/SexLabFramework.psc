Scriptname SexLabFramework extends Quest
{compile stub only}
sslAnimationSlots Property AnimSlots Auto   ; v49h75
Bool Function IsActorActive(Actor ActorRef)
	return False
EndFunction
sslBaseAnimation[] Function GetAnimationsByTags(Int ActorCount, String Tags, String TagSuppress = "", Bool RequireAll = True)
	return None
EndFunction
Int Function FindActorController(Actor ActorRef)
	return -1
EndFunction
Int Function StartSex(Actor[] Positions, sslBaseAnimation[] Anims, Actor Victim = None, ObjectReference CenterOn = None, Bool AllowBed = True, String Hook = "")
	return -1
EndFunction
sslThreadController Function GetController(Int tid)
	return None
EndFunction
sslBaseAnimation Function GetAnimationByName(String FindName)
	return None
EndFunction
