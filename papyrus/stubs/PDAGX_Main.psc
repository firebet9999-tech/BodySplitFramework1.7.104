Scriptname PDAGX_Main extends Quest
{compile stub only (BodySplitFramework v49h34) - the game uses Player Death Aftermath Addon's own PDAGX_Main.pex; only these
 signatures are read (copied from its Source\Scripts\PDAGX_Main.psc)}
Int Function LedgerGet(Actor a)
	return 0
EndFunction
Function LedgerAdd(Actor a, Int flag)
EndFunction
Bool Function RecentlyDone(Actor a)
	return False
EndFunction
Function MarkDone(Actor a)
EndFunction
Function RegisterLower(Actor p)
EndFunction
Function NoteLower(ObjectReference piece, Actor src)
EndFunction
Function PieceBlood(Actor p, String tex = "")
EndFunction
Function Bleed(Actor a, String what)
EndFunction
Function BodyOverlay(Actor v, String file)
EndFunction
Function HandOverlay(Actor v, String file)
EndFunction
Function FeetOverlay(Actor v, String file)
EndFunction
Bool Function OvlExists(String file)
	return False
EndFunction
Int Function ForcedStyle()
	{v49h54: 1 stake, 2 hook (set by PDAGX's ending menus right after Show() returns)}
	return 0
EndFunction
