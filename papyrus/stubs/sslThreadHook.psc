Scriptname sslThreadHook extends ReferenceAlias
{compile stub only (BodySplitFramework PDA bridge) - the game uses SexLab's own sslThreadHook.pex}

Event OnPlayerLoadGame()
EndEvent
Bool Function CanRunHook(Actor[] _ActorList, String[] _TagList)
	return False
EndFunction
Bool Function AnimationStarting(sslThreadModel Thread)
	return False
EndFunction
Bool Function AnimationPrepare(sslThreadController Thread)
	return False
EndFunction
Bool Function StageStart(sslThreadController Thread)
	return False
EndFunction
Bool Function StageEnd(sslThreadController Thread)
	return False
EndFunction
Bool Function AnimationEnding(sslThreadController Thread)
	return False
EndFunction
Bool Function AnimationEnd(sslThreadController Thread)
	return False
EndFunction
