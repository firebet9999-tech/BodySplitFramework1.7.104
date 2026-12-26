Scriptname pdaUtilityScript extends Quest
{compile stub only (BodySplitFramework v49h34) - the game uses Player Death Aftermath's own pdaUtilityScript.pex}
Function ImpaleActor(Actor victim, String specificAnimation = "", Bool FadeOut = true, Bool FadeIn = true)
EndFunction
; v49h75 (BSF_PDAHook.StandForStake)
Function ResurrectActor(Actor victim)
EndFunction
; v49h49x (BSF_PDAHook.DeadFace)
Int[] Function GetDeathExpression()
	return None
EndFunction
Int[] Function GetDeathModifier()
	return None
EndFunction
Int[] Function GetDeathPhoneme()
	return None
EndFunction
GlobalVariable Property PDA_EnableDeathExpression Auto
