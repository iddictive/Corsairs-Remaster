#event_handler("frame","procUpdateControlKeyGroup");
#event_handler("ChrPeeTick", "ChrPeeTick");

int chrPeeGeneration = 0;
string chrPeeLocation = "";

void ChrPeeStart()
{
    if (FindLoadedLocation() < 0 || !IsEntity(pchar) || LAi_IsDead(pchar) ||
        !LAi_IsCharacterControl(pchar) || LAi_IsFightMode(pchar)) return;
    chrPeeGeneration++;
    chrPeeLocation = pchar.location;
    PostEvent("ChrPeeTick", 1, "ll", chrPeeGeneration, 0);
}

void ChrPeeTick()
{
    int generation = GetEventData();
    int step = GetEventData();
    if (generation != chrPeeGeneration || step >= 20 || FindLoadedLocation() < 0 ||
        !IsEntity(pchar) || LAi_IsDead(pchar) || !LAi_IsCharacterControl(pchar) ||
        LAi_IsFightMode(pchar) || pchar.location != chrPeeLocation || dialogRun ||
        sti(InterfaceStates.Launched)) return;
    float x, y, z, angle;
    if (!GetCharacterPos(pchar, &x, &y, &z) || !GetCharacterAy(pchar, &angle)) return;
    CreateParticleSystem("hero_stream", x + 0.23 * sin(angle), y + 0.85,
        z + 0.23 * cos(angle), 1.35, angle, 0.0, 1000);
    PostEvent("ChrPeeTick", 200, "ll", generation, step + 1);
}

// control flags
#define USE_AXIS_AS_BUTTON				1
#define USE_AXIS_AS_INVERSEBUTTON		2
#define INVERSE_CONTROL					4

string curKeyGroupName = "";
object objControlsState;
extern void ExternControlsInit(bool bFirst);

native int AddControlTreeNode(int nParent,string sBaseControl,string sOutControl,float fTimeOut);

void ControlsTreeInit()
{
	int n;

	// base controls: "ChrBlockBase","ChrAttackBase","ChrAltAttackBase"

	// out controls: *ChrBlock, ChrParry, *ChrAttackForce, *ChrAttackFast, *ChrAttackRound, *ChrAttackBreak,
	// ------------- ChrAttackFient

	/*n = AddControlTreeNode(-1,"ChrBlockBase","ChrBlock2",0.15);
	if( n!=-1 ) {
		AddControlTreeNode(n,"ChrAttackBase","ChrAttackRound2",0.0);
	}

	n = AddControlTreeNode(-1,"ChrAttackBase","ChrAttackForce2",0.0);

	n = AddControlTreeNode(-1,"ChrAltAttackBase","ChrAttackFast2",0.15);
	if( n!=-1 ) {
		AddControlTreeNode(n,"ChrAttackBase","ChrAttackBreak2",0.0);
	}*/
	n = AddControlTreeNode(-1,"ChrAttackChoseBase","",0.05);
	if( n!=-1 ) {
		AddControlTreeNode(n,"ChrAttackBase","ChrParry",0.0);
		AddControlTreeNode(n,"ChrAttackBreakBase","ChrAttackFient",0.0);
		AddControlTreeNode(n,"ChrAltAttackBase","ChrAttackRound",0.0);
	}

	n = AddControlTreeNode(-1,"ChrAttackBase","ChrAttackForce2",0.0);
	n = AddControlTreeNode(-1,"ChrAltAttackBase","ChrAttackFast2",0.0);
	n = AddControlTreeNode(-1,"ChrAttackBreakBase","ChrAttackBreak",0.0);
        n = AddControlTreeNode(-1,"ChrAttackFient1","ChrAttackFient",0.0);
	n = AddControlTreeNode(-1,"ChrParry1","ChrParry",0.0);
}

void ControlsInit(string sPlatformName,bool bFirst)
{
	DeleteAttribute(&objControlsState,"");

	string initFileName = "";
	
	
	initFileName = "controls\init_pc.c";

	if(initFileName=="")
	{
		trace("Can`t init controls because not right platform");
		return;
	}

	if(LoadSegment(initFileName))
	{
		ExternControlsInit(bFirst);
		UnloadSegment(initFileName);
	}
	else
	{
		trace("Can`t init controls because not loaded segment "+initFileName);
		return;
	}
}

void Darts_InitControls()
{
    if (CheckAttribute(&objControlsState, "keygroups.Sailing3Pers.hk_charge6")) return;
    CI_CreateAndSetControls("Sailing3Pers", "hk_charge6", CI_GetKeyCode("KEY_6"), 0, true);
    MapControlToGroup("hk_charge6", "Sailing1Pers");
    MapControlToGroup("hk_charge6", "BattleInterfaceControls");
}

void DartView_InitControls()
{
    if (!CheckAttribute(&objControlsState, "keygroups.Sailing3Pers.DartImpactCamera") ||
        objControlsState.keygroups.Sailing3Pers.DartImpactCamera == "KEY_9")
        CI_CreateAndSetControls("Sailing3Pers", "DartImpactCamera", CI_GetKeyCode("KEY_9"), 0, true);
    MapControlToGroup("DartImpactCamera", "Sailing1Pers");
    MapControlToGroup("DartImpactCamera", "BattleInterfaceControls");
    // The follow camera also overlays the deck view, where the ordinary hull
    // orbit controls stay locked. Do not re-enable those or change fire input.
    CI_CreateAndSetControls("Sailing1Pers", "Phonk_FollowZoomIn", CI_GetKeyCode("VK_MWHEEL_UP"), 0, false);
    CI_CreateAndSetControls("Sailing1Pers", "Phonk_FollowZoomOut", CI_GetKeyCode("VK_MWHEEL_DOWN"), 0, false);
    DoControlInvisible("Sailing1Pers", "Phonk_FollowZoomIn");
    DoControlInvisible("Sailing1Pers", "Phonk_FollowZoomOut");
}

void Roundhouse_InitControls()
{
    if (!CheckAttribute(&objControlsState, "keygroups.FightModeControls.ChrRoundhouse"))
        CI_CreateAndSetControls("FightModeControls", "ChrRoundhouse", CI_GetKeyCode("KEY_K"), 0, true);
    if (!CheckAttribute(&objControlsState, "keygroups.FightModeControls.ChrRoundhouseJump"))
        CI_CreateAndSetControls("FightModeControls", "ChrRoundhouseJump", CI_GetKeyCode("KEY_L"), 0, true);
}

void DeckWalk_DefaultShipKeys()
{
    CI_CreateAndSetControls("Sailing1Pers", "Ship_TurnLeft1", CI_GetKeyCode("VK_LEFT"), 0, true);
    CI_CreateAndSetControls("Sailing1Pers", "Ship_TurnRight1", CI_GetKeyCode("VK_RIGHT"), 0, true);
    CI_CreateAndSetControls("Sailing1Pers", "Ship_SailUp1", CI_GetKeyCode("VK_UP"), 0, true);
    CI_CreateAndSetControls("Sailing1Pers", "Ship_SailDown1", CI_GetKeyCode("VK_DOWN"), 0, true);
    DeleteAttribute(&objControlsState, "keygroups.Sailing1Pers.Ship_TurnLeft");
    DeleteAttribute(&objControlsState, "keygroups.Sailing1Pers.Ship_TurnRight");
    DeleteAttribute(&objControlsState, "keygroups.Sailing1Pers.Ship_SailUp");
    DeleteAttribute(&objControlsState, "keygroups.Sailing1Pers.Ship_SailDown");
    DeleteAttribute(&objControlsState, "keygroups.Sailing1Pers.DeckCamera_Forward");
    DeleteAttribute(&objControlsState, "keygroups.Sailing1Pers.DeckCamera_Backward");
    DeleteAttribute(&objControlsState, "keygroups.Sailing1Pers.ShipCamera_Forward");
    DeleteAttribute(&objControlsState, "keygroups.Sailing1Pers.ShipCamera_Backward");
}

void RebuildControlsRegistry()
{
    aref arControls;
    int i;
    makearef(arControls, objControlsState.map.controls);
    for (i = 0; i < GetAttributesNum(arControls); i++)
    {
        aref arControl = GetAttributeN(arControls, i);
        string controlName = GetAttributeName(arControl);
        objControlsState.map.controls.(controlName) = CreateControl(controlName);
    }
}

void ControlsInitFixedShortcuts()
{
	CI_CreateAndSetControls("", "BOAL_Control", CI_GetKeyCode("VK_F11"), 0, false);
	CI_CreateAndSetControls("", "BOAL_Control2", CI_GetKeyCode("VK_F12"), 0, false);
	CI_CreateAndSetControls("", "BOAL_SetCamera", CI_GetKeyCode("VK_F10"), 0, false);
	CI_CreateAndSetControls("", "BOAL_ControF5", CI_GetKeyCode("VK_F5"), 0, false);
	CI_CreateAndSetControls("", "BOAL_ControF7", CI_GetKeyCode("VK_F7"), 0, false);
	CI_CreateAndSetControls("", "BOAL_ControlDebug", CI_GetKeyCode("VK_INSERT"), 0, false);
	CI_CreateAndSetControls("", "TeleportActive", CI_GetKeyCode("VK_F4"), 0, false);
	CI_CreateAndSetControls("", "WhrPrevWeather", CI_GetKeyCode("VK_L_BREAKE"), 0, false);
	CI_CreateAndSetControls("", "WhrNextWeather", CI_GetKeyCode("VK_R_BREAKE"), 0, false);
}

void RestoreKeysFromOptions(aref arControlsRoot)
{
	aref arRootKey,arKey;
	int nGroupQ,nKeyQ, i,j, state,ctrlCode,keyCode;
	string ctrlName,grName;

	// Savegames persist numeric script IDs, but the engine registry is rebuilt by name.
	RebuildControlsRegistry();
	nGroupQ = GetAttributesNum(arControlsRoot);

	for(i=0; i<nGroupQ; i++)
	{
		arRootKey = GetAttributeN(arControlsRoot,i);
		grName = GetAttributeName(arRootKey);
		nKeyQ = GetAttributesNum(arRootKey);
		for(j=0; j<nKeyQ; j++)
		{
			arKey = GetAttributeN(arRootKey,j);
			state = 0;
			if(CheckAttribute(arKey,"state"))
			{
				state = sti(arKey.state);
			}

			ctrlName = GetAttributeName(arKey);
			if (ctrlName == "ChrRoundhouseJump" && GetAttributeValue(arKey) == "")
			{
				keyCode = -1;
				state = -1;
			}
			else keyCode = CI_GetKeyCode(GetAttributeValue(arKey));
			// Legacy deck ship names share global bindings with the outside view.
			if (grName == "sailing1pers" && (ctrlName == "Ship_TurnLeft" || ctrlName == "Ship_TurnRight" || ctrlName == "Ship_SailUp" || ctrlName == "Ship_SailDown" || ctrlName == "DeckCamera_Forward" || ctrlName == "DeckCamera_Backward" || ctrlName == "ShipCamera_Forward" || ctrlName == "ShipCamera_Backward" || ctrlName == "DeckWalk_Forward" || ctrlName == "DeckWalk_Backward" || ctrlName == "DeckWalk_Left" || ctrlName == "DeckWalk_Right" || ctrlName == "DeckWalk_Run"))
			{
				continue;
			}
			CI_CreateAndSetControls( grName, ctrlName, keyCode, state, true );
		}
	}

	// Old profiles used WASD for the ship on deck. Migrate only once.
	if (!CheckAttribute(arControlsRoot, "sailing1pers.Ship_TurnLeft1"))
	{
		DeckWalk_DefaultShipKeys();
	}
	// The registry was rebuilt above; refresh the deck group's numeric IDs from canonical land controls.
	MapControlToGroup("ChrForward", "Sailing1Pers");
	MapControlToGroup("ChrBackward", "Sailing1Pers");
	MapControlToGroup("ChrStrafeLeft", "Sailing1Pers");
	MapControlToGroup("ChrStrafeRight", "Sailing1Pers");
	MapControlToGroup("ChrRun", "Sailing1Pers");
	// Refresh the fixed aim binding even for profiles saved before it existed.
	CI_CreateAndSetControls("Sailing1Pers", "DeckAimZoom", CI_GetKeyCode("VK_RBUTTON"), 0, false);
	// Older profiles can already use L in combat. Keep that mapping and leave
	// the new action unassigned until the player chooses a free key.
	if (!CheckAttribute(arControlsRoot, "FightModeControls.ChrRoundhouseJump"))
	{
		int jumpKey = CI_GetKeyCode("KEY_L");
		aref fightControls, fightControl;
		makearef(fightControls, objControlsState.keygroups.FightModeControls);
		for (i = 0; i < GetAttributesNum(fightControls); i++)
		{
			fightControl = GetAttributeN(fightControls, i);
			if (GetAttributeName(fightControl) != "ChrRoundhouseJump" && GetAttributeValue(fightControl) == "KEY_L")
			{
				jumpKey = -1;
				break;
			}
		}
		int jumpState = 0;
		if (jumpKey < 0) jumpState = -1;
		CI_CreateAndSetControls("FightModeControls", "ChrRoundhouseJump", jumpKey, jumpState, true);
	}
	Roundhouse_InitControls();
	// Existing saves may already use P for another land action.
	if (!CheckAttribute(arControlsRoot, "PrimaryLand.ChrPee"))
	{
		int peeKey = CI_GetKeyCode("KEY_P");
		aref landControls, landControl;
		makearef(landControls, objControlsState.keygroups.PrimaryLand);
		for (i = 0; i < GetAttributesNum(landControls); i++)
		{
			landControl = GetAttributeN(landControls, i);
			if (GetAttributeName(landControl) != "ChrPee" && GetAttributeValue(landControl) == "KEY_P") peeKey = -1;
		}
		int peeState = 0;
		if (peeKey < 0) peeState = -1;
		CI_CreateAndSetControls("PrimaryLand", "ChrPee", peeKey, peeState, true);
	}
	// A SAVE can contain the flight key even if its options file predates it.
	// Rebuilding the native registry gives a name an ID, not a key mapping.
	SeaPhonk_FlightControl(true);
	// Older profiles have no deck-camera entries; reconsider defaults after
	// restoring their other bindings, but never replace a saved assignment.
	if (!CheckAttribute(arControlsRoot, "Sailing1Pers.Phonk_DeckCameraUp"))
		SeaPhonk_DeckCameraControl("Phonk_DeckCameraUp", "KEY_Z", true);
	if (!CheckAttribute(arControlsRoot, "Sailing1Pers.Phonk_DeckCameraDown"))
		SeaPhonk_DeckCameraControl("Phonk_DeckCameraDown", "KEY_X", true);
	DartView_InitControls();
	ControlsInitFixedShortcuts();
	RunControlsContainers();
}

void CI_CreateContainer( string groupName, string containerName, float containerVal )
{
	objControlsContainer.(containerName) = containerVal;
	CI_CreateAndSetControls(groupName, containerName, -1, 0, false);
	DoControlInvisible(groupName, containerName);
}

void AddToContainer(string groupName, string containerName, string controlName, int KeyCode, int controlState, bool inverse )
{
	float fVal = objControlsContainer.(containerName);
	string keyName = CI_GetKeyName(KeyCode);
	if( CheckAttribute(&objControlsState,"key_codes."+keyName+".stick") &&
		sti(objControlsState.key_codes.(keyName).stick)==true )
	{
		fVal /= 15.0;
	}
	if(inverse) fVal = -fVal;
	objControlsContainer.(containerName).(controlName) = fVal;
	CI_CreateAndSetControls(groupName, controlName, KeyCode, controlState, false);
	DoControlInvisible(groupName, controlName);
}

void DoControlInvisible(string groupName, string controlName)
{
	if( CheckAttribute(&objControlsState,"keygroups."+groupName+"."+controlName) )
	{
		objControlsState.keygroups.(groupName).(controlName).invisible = true;
	}
}

string CI_CreateAndSetControls( string groupName, string controlName, int keyCode, int controlState, bool bRemappingEnable )
{
	if(controlName=="") return "";
	string retString = "";

	// CreateControl is name-idempotent; never trust a numeric ID restored from a save.
	int cntrlCode = CreateControl(controlName);
	objControlsState.map.controls.(controlName) = cntrlCode;

	if(keyCode>=0)
	{	string keyName = "key_" + keyCode;
		objControlsState.map.keys.(keyName) = controlName;
	}
	MapControl(cntrlCode,keyCode);

	if(keyCode<0 && controlState==0)
	{	controlState = USE_AXIS_AS_BUTTON;
	}

	if(controlState!=-1)
	{	SetControlFlags(cntrlCode,controlState);
	}
	else
	{	controlState=0;
	}

	if(groupName!="")
	{
		if( CheckAttribute(&objControlsState,"keygroups."+groupName+"."+controlName) )
		{	retString = objControlsState.keygroups.(groupName).(controlName);
		}
		else
		{	objControlsState.keygroups.(groupName).(controlName) = "";
		}
		SetControlsByKey(controlName,CI_GetKeyName(keyCode),controlState);
		objControlsState.keygroups.(groupName).(controlName).remapping = bRemappingEnable;
	}

	return retString;
}

void SetControlsByKey(string controlName, string keyName, int state)
{
	int i,nGQ;
	aref arKGRoot, arKG;

	makearef(arKGRoot,objControlsState.keygroups);
	nGQ = GetAttributesNum(arKGRoot);

	for(i=0; i<nGQ; i++)
	{
		arKG = GetAttributeN(arKGRoot,i);
		if( CheckAttribute(arKG,controlName) )
		{	arKG.(controlName) = keyName;
			arKG.(controlName).state = state;
		}
	}
}

void MapControlToGroup(string controlName,string groupName)
{
	// Найдем использование контрола
	int i,nRootSize;
	aref arRoot,arGroup;

	makearef(arRoot,objControlsState.keygroups);
	nRootSize = GetAttributesNum(arRoot);

	for(i=0; i<nRootSize; i++)
	{
		arGroup = GetAttributeN(arRoot,i);
		if( CheckAttribute(arGroup,controlName) )
		{
			objControlsState.keygroups.(groupName).(controlName) = arGroup.(controlName);
			objControlsState.keygroups.(groupName).(controlName).state = arGroup.(controlName).state;
			if( CheckAttribute(arGroup,controlName+".invisible") ) {
				objControlsState.keygroups.(groupName).(controlName).invisible = arGroup.(controlName).invisible;
			}
			if( CheckAttribute(arGroup,controlName+".remapping") ) {
				objControlsState.keygroups.(groupName).(controlName).remapping = arGroup.(controlName).remapping;
			}
			return;
		}
	}
}

int CI_GetKeyCode(string keyName)
{
	if( CheckAttribute(&objControlsState,"key_codes."+keyName) )
	{	return sti(objControlsState.key_codes.(keyName));
	}

	trace("Can`t key named as: " + keyName);
	return -1;
}

string CI_GetKeyName(int code)
{
	aref arKeys,arCur;
	makearef(arKeys,objControlsState.key_codes);
	int nq = GetAttributesNum(arKeys);

	for(int i=0; i<nq; i++)
	{
		arCur = GetAttributeN(arKeys,i);
		if( sti(GetAttributeValue(arCur)) == code )
		{	return GetAttributeName(arCur);
		}
	}

	return "";
}

int ControlNameToCode(string cname)
{
	if( CheckAttribute(&objControlsState,"map.controls."+cname) )
	{	return sti(objControlsState.map.controls.(cname));
	}
	return -1;
}

void procUpdateControlKeyGroup()
{
	string newCurGroup = GetCurControlGroup();
	if(curKeyGroupName==newCurGroup) return;

	FreezeGroupControls(curKeyGroupName,true);
	FreezeGroupControls(newCurGroup,false);
	curKeyGroupName = newCurGroup;
}

string GetCurControlGroup()
{
	if( IsEntity(&aviVideoObj) ) return "VideoPlayer";
	//if( bRunHelpChooser ) return "HelpChooser";

	if( sti(InterfaceStates.Launched) == true ) return "MainInterface";

	if( DialogRun ) return "DialogControls";

	if(IsEntity(&worldMap))
	{
		if( CheckAttribute(&BattleInterface,"ComState") && sti(BattleInterface.ComState) != 0 )
			return "BattleInterfaceControls";
		return "WorldMapControls";
	}

	if(bSeaActive && !bAbordageStarted)
	{
		if( CheckAttribute(&BattleInterface,"ComState") && sti(BattleInterface.ComState) != 0 )
			return "BattleInterfaceControls";

		if( SeaCameras.Camera == "SeaDeckCamera" )	{ return "Sailing1Pers"; }
		else { return "Sailing3Pers"; }
	}

	if( CheckAttribute(&objLandInterface,"ComState") && sti(objLandInterface.ComState) != 0 )
		return "BattleInterfaceControls";

	ref mchref = GetMainCharacter();
	if( SendMessage(mchref,"ls",MSG_CHARACTER_EX_MSG,"IsFightMode") != 0 )
		return "FightModeControls";

	return "PrimaryLand";
}

void FreezeGroupControls(string grName, bool bFreeze)
{
	if(grName=="")
	{
		AllControlsFreeze(bFreeze);
		return;
	}
	if( !CheckAttribute(&objControlsState,"keygroups."+grName) ) return;

	int i,nq;
	aref arKeyRoot, arKey;

	makearef(arKeyRoot,objControlsState.keygroups.(grName));
	nq = GetAttributesNum(arKeyRoot);
	for(i=0; i<nq; i++)
	{
		arKey = GetAttributeN(arKeyRoot,i);
		LockControl(GetAttributeName(arKey),bFreeze);
	}
}

void AllControlsFreeze(bool bFreeze)
{
	int i,ngq, j,ncq;
	aref arRoot,arGroup;

	makearef(arRoot,objControlsState.keygroups);
	ngq = GetAttributesNum(arRoot);

	for(i=0; i<ngq; i++)
	{
		arGroup = GetAttributeN(arRoot,i);
		ncq = GetAttributesNum(arGroup);
		for(j=0; j<ncq; j++)
		{
			LockControl(GetAttributeName(GetAttributeN(arGroup,j)),bFreeze);
		}
	}
}

object objControlsContainer;
void RunControlsContainers()
{
	//CreateEntity(&objControlsContainer,"controls_container");
	//LayerAddObject(INTERFACE_EXECUTE,&objControlsContainer,1);
}

void ControlsMakeInvert()
{
	int bInvert;
	bool bAllInvert = false;
	if( CheckAttribute(&InterfaceStates,"InvertCameras") && sti(InterfaceStates.InvertCameras)==true ) {
		bAllInvert = true;
	}

	aref arRoot, arCur;
	makearef(arRoot,objControlsState.Inverting);
	int q = GetAttributesNum(arRoot);
	for(int n=0; n<q; n++)
	{
		arCur = GetAttributeN(arRoot,n);
		if(bAllInvert) {bInvert = !sti(GetAttributeValue(arCur));}
		else {bInvert = sti(GetAttributeValue(arCur));}
		XI_ControlMakeInvert( GetAttributeName(arCur), bInvert );
	}

	if( CheckAttribute(&InterfaceStates,"alwaysrun") && sti(InterfaceStates.alwaysrun)==false ) {
		CI_CreateAndSetControls( "PrimaryLand", "ChrRun", CI_GetKeyCode("VK_SHIFT"), USE_AXIS_AS_BUTTON + INVERSE_CONTROL, true );
	} else {
		CI_CreateAndSetControls( "PrimaryLand", "ChrRun", CI_GetKeyCode("VK_SHIFT"), USE_AXIS_AS_BUTTON, true );
	}
}

void SetControlForInverting(string controlName, bool invertState)
{
	objControlsState.Inverting.(controlName) = invertState;
}

void SetRealMouseSensitivity()
{
	float fRealMouseXSens = 1.0;
	float fRealMouseYSens = 1.0;

	float fx = 0.5;
	float fy = 0.5;
	if( CheckAttribute(InterfaceStates,"mouse.x_sens") )
		fx = stf(InterfaceStates.mouse.x_sens);
	if( CheckAttribute(InterfaceStates,"mouse.y_sens") )
		fy = stf(InterfaceStates.mouse.y_sens);

	if(fx<=0.5) {fRealMouseXSens = 0.5 + fx;}
	else {fRealMouseXSens = fx*2.0;}
	if(fy<=0.5) {fRealMouseYSens = 0.5 + fy;}
	else {fRealMouseYSens = fy*2.0;}

	XI_SetMouseSensitivity( fRealMouseXSens, fRealMouseYSens );
}

//Hokkins: настройки камеры -->
float ConvertPerspDetails(float fDetails, bool Real2Slider)
{
	return fDetails;
}

float ConvertRadDetails(float fDetails, bool Real2Slider)
{
	return fDetails;
}
//Hokkins: настройки камеры <--
