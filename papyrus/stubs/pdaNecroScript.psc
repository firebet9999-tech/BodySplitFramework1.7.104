Scriptname pdaNecroScript extends Quest
{compile stub only - Player Death Aftermath's own pdaNecroScript.pex is used in game (its sources: Player Death Aftermath\Source)}
Actor[] Function PrepareActors(Actor victim, Bool WithGroup, Bool WithExtra, ReferenceAlias[] PotentialAggressors, ReferenceAlias[] Extra, String Tags, String Excludes, Bool AllowFemale = false)
	return None
EndFunction
Bool Function startNecro(Actor[] sexActors, String Tags, String Excludes, Bool KillAfter = true, Bool DisableBedUse = true)
	return False
EndFunction
