int g_nCurControlsMode = -1;
int g_ControlsLngFile = -1;

bool g_bToolTipStarted = false;

float 	fHUDRatio 	= 1.0;
int 	iHUDBase 	= screenscaling;
int 	newBase 	= screenscaling;

int metalGraphicsInitialFlags = 0;
int metalGraphicsInitialShadowQuality = 1;
int metalGraphicsDesktopWidth = 1920;
int metalGraphicsDesktopHeight = 1080;
int settingsTop = 0;

#define SETTINGS_ROW_COUNT 35
#define SETTINGS_VISIBLE_ROWS 18
#define SETTINGS_ROW_HEIGHT 25
#define SETTINGS_TOP 60

#define BI_LOW_RATIO 	0.25
#define BI_HI_RATIO 	4.0
#define BI_DIF_RATIO 	3.75

int CalcHUDBase(float fSlider, float MyScreen)
{
    float fRes = BI_DIF_RATIO * fSlider;
    float curBase = MyScreen / (BI_LOW_RATIO + fRes);

    return makeint(curBase + 0.5);
}

float CalcHUDSlider(float fRatio)
{
    float fRes = fRatio - BI_LOW_RATIO;
    fRes /= BI_DIF_RATIO;

    return fRes;
}

void InitInterface(string iniName)
{
	fHUDRatio = stf(Render.screen_y) / screenscaling;
    iHUDBase = makeint(screenscaling);
    newBase = iHUDBase;
	
	g_nCurControlsMode = -1;
	GameInterface.title = "titleOptions";
	g_ControlsLngFile = LanguageOpenFile("ControlsNames.txt");

	if( CheckAttribute(&InterfaceStates,"showGameMenuOnExit") && sti(InterfaceStates.showGameMenuOnExit) == true) {
		LoadGameOptions();
	} else {
		DeleteAttribute( &PlayerProfile, "name" );
		LoadGameOptions();
	}

	IReadVariableBeforeInit();
	SendMessage(&GameInterface,"ls",MSG_INTERFACE_INIT,iniName);
	IReadVariableAfterInit();

	SetControlsTabMode(1);

	SetEventHandler("exitCancel","ProcessCancelExit",0);
	SetEventHandler("InterfaceBreak","ProcessCancelExit",0);  // boal
	SetEventHandler("eTabControlPress","procTabChange",0);
	SetEventHandler("eventBtnAction","procBtnAction",0);
	SetEventHandler("eventKeyChange","procKeyChange",0);

	SetEventHandler("CheckButtonChange","procCheckBoxChange",0);
	SetEventHandler("eSlideChange","procSlideChange",0);

	SetEventHandler("evntKeyChoose","procKeyChoose",0);
	SetEventHandler("ShowInfo", "ShowInfo", 0);
	SetEventHandler("MouseRClickUP","HideInfo",0);

	SetEventHandler("evFaderFrame","FaderFrame",0);
	SetEventHandler("ievnt_command","ProcessMetalGraphicsCommand",0);
	SetEventHandler("OnTableClick","ClickMetalGraphicsRow",0);
	SetEventHandler("TableActivate","ActivateMetalGraphicsRow",0);
	SetEventHandler("SettingsPrevious","SettingsPrevious",0);
	SetEventHandler("SettingsNext","SettingsNext",0);
	SetEventHandler("SettingsScrollUp","SettingsScrollUp",0);
	SetEventHandler("SettingsScrollDown","SettingsScrollDown",0);
	SetEventHandler("ScrollPosChange","SettingsScrollPosition",0);
	SetEventHandler("ScrollTopChange","SettingsScrollStep",0);

	aref ar; makearef(ar,objControlsState.key_codes);
	SendMessage(&GameInterface,"lsla",MSG_INTERFACE_MSG_TO_NODE,"KEY_CHOOSER", 0,ar);
	
	// Hokkins: в движке добавили  эти настройки для оконного режима, нет смысла больше их блокировать -->
	
	/* if( sti(Render.full_screen)==0 )
	{
		SetSelectable("GAMMA_SLIDE",false);
		SetSelectable("BRIGHT_SLIDE",false);
		SetSelectable("CONTRAST_SLIDE",false);
	} */
	
	// Hokkins: <--

	float ftmp1 = -1.0;
	float ftmp2 = -1.0;
	float ftmp3 = -1.0;
	SendMessage(&sound,"leee",MSG_SOUND_GET_MASTER_VOLUME,&ftmp1,&ftmp2,&ftmp3);
	if( ftmp1==-1.0 && ftmp2==-1.0 && ftmp3==-1.0 )
	{
		SetSelectable("MUSIC_SLIDE",false);
		SetSelectable("SOUND_SLIDE",false);
		SetSelectable("DIALOG_SLIDE",false);
	}
	
	RefreshGlowSlide();
	
	fHUDRatio = stf(Render.screen_y) / screenscaling;
	float sl = CalcHUDSlider(fHUDRatio);
	SendMessage(&GameInterface,"lsll",MSG_INTERFACE_MSG_TO_NODE, "HUD_SLIDE", 2, makeint(sl * 100.0));
	GameInterface.nodes.hud_slide.value = sl;
	iHUDBase = CalcHUDBase(sl, stf(Render.screen_y));
	SetFormatedText("HUD_DESCRIP_TEXT","Размер интерфейса: " +  Render.screen_y + "  / " + newBase + " : " + fHUDRatio);
}

void ProcessCancelExit()
{
	LoadGameOptions();
	ProcessExit();
}

void ProcessOkExit()
{
	if(!PrepareMetalGraphicsOptions()) return;
	screenscaling = newBase;
	
	// Warship 07.07.09 Эффект свечения
	SetGlowParams(1.0, sti(InterfaceStates.GlowEffect), 2);

	// The stock saver owns the one option_sl load/unload for this callback.
	InterfaceStates.MetalGraphicsSaveSucceeded = false;
	SaveGameOptions();
	bool graphicsSaved = sti(InterfaceStates.MetalGraphicsSaveSucceeded);
	DeleteAttribute(&InterfaceStates,"MetalGraphicsSaveSucceeded");
	if(!graphicsSaved) {
		SetFormatedText("METAL_GRAPHICS_ERROR", XI_ConvertString("Metal Graphics Save Error"));
		return;
	}
	if(!ApplyMetalGraphicsOptions()) return;
	ProcessExit();
	Event("eventChangeOption");

	// change sea settings
	SetSeaGridStep(stf(InterfaceStates.SeaDetails));
	//Hokkins: перспектива на море
	SetPerspectiveSettings();
}

void ProcessExit()
{
	if( CheckAttribute(&InterfaceStates,"showGameMenuOnExit") && sti(InterfaceStates.showGameMenuOnExit) == true) {
		IDoExit(RC_INTERFACE_LAUNCH_GAMEMENU);
		return;
	}

	IDoExit(RC_INTERFACE_OPTIONSCREEN_EXIT);
	if( !CheckAttribute(&InterfaceStates,"InstantExit") || sti(InterfaceStates.InstantExit)==false ) {
		ReturnToMainMenu();
	}
}

void IDoExit(int exitCode)
{
	DelEventHandler("evntKeyChoose","procKeyChoose");
	DelEventHandler("eSlideChange","procSlideChange");
	DelEventHandler("CheckButtonChange","procCheckBoxChange");

	DelEventHandler("eventKeyChange","procKeyChange");
	DelEventHandler("eventBtnAction","procBtnAction");
	DelEventHandler("eTabControlPress","procTabChange");
	DelEventHandler("exitCancel","ProcessCancelExit");
	DelEventHandler("ShowInfo", "ShowInfo");
	DelEventHandler("MouseRClickUP","HideInfo");
	DelEventHandler("evFaderFrame","FaderFrame");
	DelEventHandler("ievnt_command","ProcessMetalGraphicsCommand");
	DelEventHandler("OnTableClick","ClickMetalGraphicsRow");
	DelEventHandler("TableActivate","ActivateMetalGraphicsRow");
	DelEventHandler("SettingsPrevious","SettingsPrevious");
	DelEventHandler("SettingsNext","SettingsNext");
	DelEventHandler("SettingsScrollUp","SettingsScrollUp");
	DelEventHandler("SettingsScrollDown","SettingsScrollDown");
	DelEventHandler("ScrollPosChange","SettingsScrollPosition");
	DelEventHandler("ScrollTopChange","SettingsScrollStep");
	DelEventHandler("InterfaceBreak","ProcessCancelExit");  // boal

	LanguageCloseFile( g_ControlsLngFile );

	interfaceResultCommand = exitCode;
	if( CheckAttribute(&InterfaceStates,"InstantExit") && sti(InterfaceStates.InstantExit)==true ) {
		EndCancelInterface(true);
	} else {
		EndCancelInterface(false);
	}
	ControlsMakeInvert();
}

void IReadVariableBeforeInit()
{
	GetSoundOptionsData();
	GetMouseOptionsData();
	GetVideoOptionsData();
	InitGraphicsSliderDefaults();
}

void IReadVariableAfterInit()
{
	GetMetalGraphicsData();
	metalGraphicsInitialFlags = MetalGraphicsFlags();
	metalGraphicsInitialShadowQuality = sti(InterfaceStates.MetalShadowQuality);
	InitSettingsRows();
	GetHerbOptionsData();
	GetControlsStatesData();
	
	int nEnabledSimpleSea = 0;
	if( CheckAttribute(&InterfaceStates,"SimpleSea") ) 
	{
		nEnabledSimpleSea = sti(InterfaceStates.SimpleSea);
	}
	SendMessage(&GameInterface,"lslll",MSG_INTERFACE_MSG_TO_NODE,"SIMPLESEA_CHECKBOX", 2, 1, nEnabledSimpleSea );

	int nShowBattleMode = 0;
	if( CheckAttribute(&InterfaceStates,"ShowBattleMode") ) {
		nShowBattleMode = sti(InterfaceStates.ShowBattleMode);
	}
	SendMessage(&GameInterface,"lslll",MSG_INTERFACE_MSG_TO_NODE,"BATTLE_MODE_CHECKBOX", 2, 1, nShowBattleMode );
	
	int nSkipStartVideo = 0;
	if( CheckAttribute(&InterfaceStates,"SkipStartVideo") ) {
		nSkipStartVideo = sti(InterfaceStates.SkipStartVideo);
	}
	SendMessage(&GameInterface,"lslll",MSG_INTERFACE_MSG_TO_NODE,"SKIPVIDEO_CHECKBOX", 2, 1, nSkipStartVideo );
	
	int nEnabledShipMarks = 1;
	if( CheckAttribute(&InterfaceStates,"EnabledShipMarks") ) {
		nEnabledShipMarks = sti(InterfaceStates.EnabledShipMarks);
	}
	SendMessage(&GameInterface,"lslll",MSG_INTERFACE_MSG_TO_NODE,"SHIPMARK_CHECKBOX", 2, 1, nEnabledShipMarks );

	int nEnabledAutoSaveMode = 1;
	if( CheckAttribute(&InterfaceStates,"EnabledAutoSaveMode") ) {
		nEnabledAutoSaveMode = sti(InterfaceStates.EnabledAutoSaveMode);
	}
	SendMessage(&GameInterface,"lslll",MSG_INTERFACE_MSG_TO_NODE,"AUTOSAVE_CHECKBOX", 2, 1, nEnabledAutoSaveMode );
}

void SetControlsTabMode(int nMode)
{
	int nColor1 = argb(255,196,196,196);
	int nColor2 = nColor1;
	int nColor3 = nColor1;
	int nColor4 = nColor1;

	string sPic1 = "TabSelected";
	string sPic2 = sPic1;
	string sPic3 = sPic1;
	string sPic4 = sPic1;

	switch( nMode )
	{
	case 1: // море от первого лица
		sPic1 = "TabDeSelected";
		nColor1 = argb(255,255,255,255);
	break;
	case 2: // режим путешествий на земле
		sPic2 = "TabDeSelected";
		nColor2 = argb(255,255,255,255);
	break;
	case 3: // море от 3-го лица
		sPic3 = "TabDeSelected";
		nColor3 = argb(255,255,255,255);
	break;
	case 4: // режим боя на земле
		sPic4 = "TabDeSelected";
		nColor4 = argb(255,255,255,255);
	break;
	}

	SetNewGroupPicture("TABBTN_SAILING_1ST", "TABS", sPic1);
	SetNewGroupPicture("TABBTN_PRIMARY_LAND", "TABS", sPic2);
	SetNewGroupPicture("TABBTN_SAILING_3RD", "TABS", sPic3);
	SetNewGroupPicture("TABBTN_FIGHT_MODE", "TABS", sPic4);
	SendMessage(&GameInterface,"lslll",MSG_INTERFACE_MSG_TO_NODE,"TABSTR_SAILING_1ST", 8,0,nColor1);
	SendMessage(&GameInterface,"lslll",MSG_INTERFACE_MSG_TO_NODE,"TABSTR_PRIMARY_LAND", 8,0,nColor2);
	SendMessage(&GameInterface,"lslll",MSG_INTERFACE_MSG_TO_NODE,"TABSTR_SAILING_3RD", 8,0,nColor3);
	SendMessage(&GameInterface,"lslll",MSG_INTERFACE_MSG_TO_NODE,"TABSTR_FIGHT_MODE", 8,0,nColor4);

	FillControlsList(nMode);
}

void procTabChange()
{
	int iComIndex = GetEventData();
	string sNodName = GetEventData();

	if( sNodName == "TABBTN_SAILING_1ST" ) {
		SetControlsTabMode( 1 );
		return;
	}
	if( sNodName == "TABBTN_PRIMARY_LAND" ) {
		SetControlsTabMode( 2 );
		return;
	}
	if( sNodName == "TABBTN_SAILING_3RD" ) {
		SetControlsTabMode( 3 );
		return;
	}
	if( sNodName == "TABBTN_FIGHT_MODE" ) {
		SetControlsTabMode( 4 );
		return;
	}
}

void procBtnAction()
{
	int iComIndex = GetEventData();
	string sNodName = GetEventData();

	if( sNodName == "BTN_OK" ) {
		if( iComIndex==ACTION_ACTIVATE || iComIndex==ACTION_MOUSECLICK ) {
			ProcessOkExit();
		}
		return;
	}
	if( sNodName == "BTN_CONTROLS_DEFAULT" ) {
		RestoreDefaultKeys();
		return;
	}
	if( sNodName == "BTN_GRAPHICS_DEFAULT" ) {
		if( iComIndex==ACTION_ACTIVATE || iComIndex==ACTION_MOUSECLICK ) RestoreGraphicsDefaults();
		return;
	}

}

void procCheckBoxChange()
{
	string sNodName = GetEventData();
	int nBtnIndex = GetEventData();
	int bBtnState = GetEventData();

	if( sNodName == "HERB_CHECKBOX" ) {
		if( bBtnState==true ) {
			switch( nBtnIndex ) {
			case 1: iGrassQuality=3; break;
			case 2: iGrassQuality=2; break;
			case 3: iGrassQuality=1; break;
			case 4: iGrassQuality=0; break;
			}
		}
		return;
	}
	
	if( sNodName == "ALWAYS_RUN_CHECKBOX" ) 
	{
		{ // always run
			SetAlwaysRun( bBtnState );
		}
	}
	
	if( sNodName == "INVERT_MOUSE_CHECKBOX" ) 
	{
		{ // invert mouse
			InterfaceStates.InvertCameras = bBtnState;
		}
	}
	
	if( sNodName == "SIMPLESEA_CHECKBOX" ) 
	{
		{ // Show battle mode border
			InterfaceStates.SimpleSea = bBtnState;
		}
	}
	
	if( sNodName == "BATTLE_MODE_CHECKBOX" ) 
	{
		{ // Show battle mode border
			InterfaceStates.ShowBattleMode = bBtnState;
		}
	}
	
	if( sNodName == "SKIPVIDEO_CHECKBOX" ) 
	{
		{ // Skip Start Video
			InterfaceStates.SkipStartVideo = bBtnState;
		}
	}
	
	if( sNodName == "SHIPMARK_CHECKBOX" ) 
	{
		{ // Show battle mode border
			InterfaceStates.EnabledShipMarks = bBtnState;
		}
	}
	
	if( sNodName == "AUTOSAVE_CHECKBOX" ) 
	{
		{ // Show battle mode border
			InterfaceStates.EnabledAutoSaveMode = bBtnState;
		}
	}
	if( sNodName == "METAL_DYNAMIC_LIGHTING_CHECKBOX" ) InterfaceStates.MetalDynamicLighting = bBtnState;
	if( sNodName == "METAL_SHADOW_QUALITY_RADIO" && bBtnState ) InterfaceStates.MetalShadowQuality = nBtnIndex - 1;
	if( sNodName == "METAL_MODERN_WATER_CHECKBOX" ) InterfaceStates.MetalModernWater = bBtnState;
	if( sNodName == "METAL_MODERN_LIGHTING_CHECKBOX" ) InterfaceStates.MetalModernLighting = bBtnState;
	if( sNodName == "METAL_CINEMATIC_CHECKBOX" ) InterfaceStates.MetalCinematic = bBtnState;
	if( sNodName == "METAL_LIGHT_SHAFTS_CHECKBOX" ) InterfaceStates.MetalLightShafts = bBtnState;
	if( sNodName == "METAL_DYNAMIC_SKY_CHECKBOX" ) InterfaceStates.MetalDynamicSky = bBtnState;
	if( sNodName == "METAL_VSYNC_CHECKBOX" ) InterfaceStates.MetalVSync = bBtnState;
	if( sNodName == "METAL_FULLSCREEN_CHECKBOX" ) {
		InterfaceStates.MetalFullScreen = bBtnState;
		if(!bBtnState && sti(InterfaceStates.MetalResolution)==5) InterfaceStates.MetalResolution = 4;
		GetMetalGraphicsData();
	}
}

void procSlideChange()
{
	string sNodeName = GetEventData();
	int nVal = GetEventData();
	float fVal = GetEventData();

	if( sNodeName=="GAMMA_SLIDE" || sNodeName=="BRIGHT_SLIDE" || sNodeName=="CONTRAST_SLIDE" ) 
	{
		ChangeVideoColor();
		return;
	}
	
	// Warship 07.07.09 Эффект свечения
	if(sNodeName == "GLOW_SLIDE")
	{
		// Slider events are queued; a reset can supersede the event's old value.
		InterfaceStates.GlowEffect = stf(GameInterface.nodes.GLOW_SLIDE.value)*250;
		return;
	}
	
	if( sNodeName == "SEA_DETAILS_SLIDE" ) 
	{
		ChangeSeaDetail();
		return;
	}
	
	// Hokkins: настройки камеры -->
	if( sNodeName == "SEA_CAM_PERSP_SLIDE" ) 
	{
		ChangePerspDetail();
		return;
	}
	
	if( sNodeName == "LAND_CAM_RAD_SLIDE" ) 
	{
		ChangeRadDetail();
		return;
	}
	//Hokkins: настройки камеры <--
	
	if( sNodeName == "HUD_SLIDE" ) {
		ChangeHUDDetail();
		return;
	}
	
	if( sNodeName=="MUSIC_SLIDE" || sNodeName=="SOUND_SLIDE" || sNodeName=="DIALOG_SLIDE" ) 
	{
		ChangeSoundSetting();
		return;
	}
	
	if( sNodeName=="VMOUSE_SENSITIVITY_SLIDE" || sNodeName=="HMOUSE_SENSITIVITY_SLIDE" )
	{
		ChangeMouseSensitivity();
	}
}

void ChangeMouseSensitivity()
{
	InterfaceStates.mouse.x_sens = stf(GameInterface.nodes.hmouse_sensitivity_slide.value);
	InterfaceStates.mouse.y_sens = stf(GameInterface.nodes.vmouse_sensitivity_slide.value);
	SetRealMouseSensitivity();
}

void ChangeVideoColor()
{
	float fCurContrast = stf(GameInterface.nodes.contrast_slide.value);
	float fCurGamma = stf(GameInterface.nodes.GAMMA_SLIDE.value);
	float fCurBright = stf(GameInterface.nodes.BRIGHT_SLIDE.value);

	float fContrast = ConvertContrast(fCurContrast,false);
	float fGamma = ConvertGamma(fCurGamma,false);
	float fBright = ConvertBright(fCurBright,false);

	if( !CheckAttribute(&InterfaceStates,"video.contrast") ||
		(stf(InterfaceStates.video.contrast)!=fContrast) ||
		(stf(InterfaceStates.video.gamma)!=fGamma) ||
		(stf(InterfaceStates.video.brightness)!=fBright) ) {
			InterfaceStates.video.contrast = fContrast;
			InterfaceStates.video.gamma = fGamma;
			InterfaceStates.video.brightness = fBright;
			XI_SetColorCorrection(fContrast,fGamma,fBright);
	}
}

void ChangeSeaDetail()
{
	float fCurSeaDetail = stf(GameInterface.nodes.sea_details_slide.value);
	float fSeaDetail = ConvertSeaDetails(fCurSeaDetail,false);
	if( !CheckAttribute(&InterfaceStates,"SeaDetails") ||
		(stf(InterfaceStates.SeaDetails)!=fSeaDetail) ) {
			InterfaceStates.SeaDetails = fSeaDetail;
	}
}

//Hokkins: настройки камеры -->
void ChangePerspDetail()
{
    float fCurPerspDetail = stf(GameInterface.nodes.sea_cam_persp_slide.value);
	float fPerspDetail = ConvertPerspDetails(fCurPerspDetail,false);
	if( !CheckAttribute(&InterfaceStates,"PerspDetails") ||
		(stf(InterfaceStates.PerspDetails)!=fPerspDetail) ) {
			InterfaceStates.PerspDetails = fPerspDetail;
			float fCamPersp = CalcSeaPerspective();
            string sMsg = "#"+ FloatToString(fCamPersp, 3);
	}
}

void ChangeRadDetail()
{
    float fCurPerspDetail = stf(GameInterface.nodes.land_cam_rad_slide.value);
	float fPerspDetail = ConvertRadDetails(fCurPerspDetail,false);
	if( !CheckAttribute(&InterfaceStates,"RadDetails") ||
		(stf(InterfaceStates.RadDetails)!=fPerspDetail) ) {
			InterfaceStates.RadDetails = fPerspDetail;
			float fCamPersp = CalcLandRadius();
            string sMsg = "#"+ FloatToString(fCamPersp, 1);
            SendMessage(&GameInterface,"lslls",MSG_INTERFACE_MSG_TO_NODE, "TITLES_STR", 1, 24, sMsg);
            if(IsEntity(&locCamera))
            {
                SendMessage(&locCamera, "lf", MSG_CAMERA_SET_RADIUS, fCamPersp);
            }
	}
}
//Hokkins: настройки камеры <--

void ChangeSoundSetting()
{
	float fMusic = stf(GameInterface.nodes.music_slide.value);
	float fSound = stf(GameInterface.nodes.sound_slide.value);
	float fDialog = stf(GameInterface.nodes.dialog_slide.value);
	SendMessage(&sound,"lfff", MSG_SOUND_SET_MASTER_VOLUME, fSound,	fMusic,	fDialog);
}

void FillControlsList(int nMode)
{
	int n,qC,idx;
	string groupName;
	aref arGrp, arC;

	if( nMode == g_nCurControlsMode ) {return;}
	g_nCurControlsMode = nMode;
	DeleteAttribute(&GameInterface,"controls_list");
	GameInterface.controls_list.select = 0;

	groupName = GetGroupNameByMode(nMode);
	if( CheckAttribute(&objControlsState,"keygroups."+groupName) ) {
		makearef(arGrp,objControlsState.keygroups.(groupName));
		qC = GetAttributesNum(arGrp);
		idx = 0;
		for( n=0; n<qC; n++ ) {
			arC = GetAttributeN(arGrp,n);
			if( false==CheckAttribute(arC,"invisible") || arC.invisible!="1" ) {
			//if( CheckAttribute(arC,"remapping") && arC.remapping=="1" ) {
				if( AddToControlsList( idx, GetAttributeName(arC), GetAttributeValue(arC), CheckAttribute(arC,"remapping") && arC.remapping=="1" ) ) {
					idx++;
				}
			}
		}
	}
	SendMessage( &GameInterface, "lsl", MSG_INTERFACE_MSG_TO_NODE, "CONTROLS_LIST", 0 );
}

bool AddToControlsList(int row, string sControl, string sKey, bool bRemapable)
{
	string rowname = "tr" + (row+1);
	GameInterface.controls_list.(rowname).userdata.remapable = bRemapable;
	GameInterface.controls_list.(rowname).userdata.control = sControl;
	GameInterface.controls_list.(rowname).userdata.key = sKey;
	GameInterface.controls_list.(rowname).td2.str = LanguageConvertString(g_ControlsLngFile,sControl);
	if( GameInterface.controls_list.(rowname).td2.str == "" ) {
		trace("Warning!!! " + sControl + " hav`t translate value");
	}
	if( !bRemapable ) { // выделение контролок которые нельзя поменять
		GameInterface.controls_list.(rowname).td2.color = argb(255,128,128,128);
	}
	if( CheckAttribute(&objControlsState,"key_codes."+sKey+".img") ) {
		GameInterface.controls_list.(rowname).td1.fontidx = 0;
		GameInterface.controls_list.(rowname).td1.textoffset = "2,-1";
		GameInterface.controls_list.(rowname).td1.scale = 0.5;
		GameInterface.controls_list.(rowname).td1.str = objControlsState.key_codes.(sKey).img;
	}
	return true;
}

string GetGroupNameByMode(int nMode)
{
	switch( nMode ) {
	case 1: return "Sailing1Pers"; break;
	case 2: return "PrimaryLand"; break;
	case 3: return "Sailing3Pers"; break;
	case 4: return "FightModeControls"; break;
	}
	return "unknown";
}

void GetSoundOptionsData()
{
	float fCurMusic = 0.5;
	float fCurSound = 0.5;
	float fCurDialog = 0.5;
	SendMessage(&sound,"leee",MSG_SOUND_GET_MASTER_VOLUME,&fCurSound,&fCurMusic,&fCurDialog);
	GameInterface.nodes.music_slide.value = fCurMusic;
	GameInterface.nodes.sound_slide.value = fCurSound;
	GameInterface.nodes.dialog_slide.value = fCurDialog;
}

void GetMouseOptionsData()
{
	float fCurXSens = 0.5;
	float fCurYSens = 0.5;
	if( CheckAttribute(&InterfaceStates,"mouse.x_sens") ) {fCurXSens=stf(InterfaceStates.mouse.x_sens);}
	if( CheckAttribute(&InterfaceStates,"mouse.y_sens") ) {fCurYSens=stf(InterfaceStates.mouse.y_sens);}
	if(fCurXSens<0.0) fCurXSens = 0.0;
	if(fCurXSens>1.0) fCurXSens = 1.0;
	if(fCurYSens<0.0) fCurYSens = 0.0;
	if(fCurYSens>1.0) fCurYSens = 1.0;
	GameInterface.nodes.hmouse_sensitivity_slide.value = fCurXSens;
	GameInterface.nodes.vmouse_sensitivity_slide.value = fCurYSens;
}

void InitGraphicsSliderDefaults()
{
	object defaults;
	PrepareDefaultVideoOption(&defaults);
	GameInterface.nodes.GAMMA_SLIDE.defaultValue = ConvertGamma(stf(defaults.video.gamma),true);
	GameInterface.nodes.BRIGHT_SLIDE.defaultValue = ConvertBright(stf(defaults.video.brightness),true);
	GameInterface.nodes.CONTRAST_SLIDE.defaultValue = ConvertContrast(stf(defaults.video.contrast),true);
	GameInterface.nodes.GLOW_SLIDE.defaultValue = stf(defaults.GlowEffect) / 250.0;
	GameInterface.nodes.SEA_DETAILS_SLIDE.defaultValue = ConvertSeaDetails(stf(defaults.seadetails),true);
}

void SetGraphicsSliderValue(string sNode, float fValue)
{
	if(fValue < 0.0) fValue = 0.0;
	if(fValue > 1.0) fValue = 1.0;
	GameInterface.nodes.(sNode).value = fValue;
	// Programmatic refresh does not emit eSlideChange.
	SendMessage(&GameInterface,"lslf",MSG_INTERFACE_MSG_TO_NODE,sNode,3,fValue);
}

void RefreshGlowSlide()
{
	if(!CheckAttribute(&InterfaceStates,"GlowEffect")) InterfaceStates.GlowEffect = 50;
	SetGraphicsSliderValue("GLOW_SLIDE", stf(InterfaceStates.GlowEffect) / 250.0);
}

void RestoreGraphicsDefaults()
{
	object defaults;
	PrepareDefaultVideoOption(&defaults);
	PrepareDefaultMetalGraphics(&defaults);

	// Reset the rendered picture; keep the user's display and sync choices.
	SetMetalRenderingFeatures(&defaults, LegacyMetalAntialiasingMode(&defaults));
	InterfaceStates.video.contrast = defaults.video.contrast;
	InterfaceStates.video.gamma = defaults.video.gamma;
	InterfaceStates.video.brightness = defaults.video.brightness;
	InterfaceStates.GlowEffect = defaults.GlowEffect;
	InterfaceStates.SeaDetails = defaults.seadetails;
	iGrassQuality = sti(defaults.video.grassquantity);
	RefreshVideoSliders();
	RefreshGlowSlide();
	GetHerbOptionsData();
	GetMetalGraphicsData();
	SetFormatedText("METAL_GRAPHICS_ERROR", "");
}

void RefreshVideoSliders()
{
	float fC = 1.0;
	float fG = 1.0;
	float fB = 0.0;
	float fD = 1.0;

	if( CheckAttribute(&InterfaceStates,"video.contrast") ) {
		fC = stf(InterfaceStates.video.contrast);
	}
	
	if( CheckAttribute(&InterfaceStates,"video.gamma") ) {
		fG = stf(InterfaceStates.video.gamma);
	}
	
	if( CheckAttribute(&InterfaceStates,"video.brightness") ) {
		fB = stf(InterfaceStates.video.brightness);
	}

	if( CheckAttribute(&InterfaceStates,"SeaDetails") ) {
		fD = stf(InterfaceStates.SeaDetails);
	}
	SetGraphicsSliderValue("CONTRAST_SLIDE",ConvertContrast(fC,true));
	SetGraphicsSliderValue("GAMMA_SLIDE",ConvertGamma(fG,true));
	SetGraphicsSliderValue("BRIGHT_SLIDE",ConvertBright(fB,true));
	SetGraphicsSliderValue("SEA_DETAILS_SLIDE",ConvertSeaDetails(fD,true));
	XI_SetColorCorrection(fC,fG,fB);
}

void GetVideoOptionsData()
{
	RefreshVideoSliders();
	float fPerspDetails = 0.0;
	float fRad = 0.0;
	// Hokkins: настройки камеры -->
	if( CheckAttribute(&InterfaceStates,"PerspDetails") ) {
		fPerspDetails = stf(InterfaceStates.PerspDetails);
	}
	
	if( CheckAttribute(&InterfaceStates,"RadDetails") ) {
		fRad = stf(InterfaceStates.RadDetails);
	}

	if(fPerspDetails<0.0) fPerspDetails = 0.0;
	if(fPerspDetails>1.0) fPerspDetails = 1.0;
	
	if(fRad<0.0) fRad = 0.0;
	if(fRad>1.0) fRad = 1.0;

	GameInterface.nodes.SEA_CAM_PERSP_SLIDE.value = fPerspDetails;
	GameInterface.nodes.LAND_CAM_RAD_SLIDE.value = fRad;
	SendMessage(&GameInterface,"lslf",MSG_INTERFACE_MSG_TO_NODE,"SEA_CAM_PERSP_SLIDE", 0, fPerspDetails);
	SendMessage(&GameInterface,"lslf",MSG_INTERFACE_MSG_TO_NODE,"LAND_CAM_RAD_SLIDE", 0, fRad);
	//Hokkins: настройки камеры <--
}

float ConvertContrast(float fContrast, bool Real2Slider)
{ // контрастность от 0.75 до 1.25
	if(Real2Slider) {
		return fContrast*2.0-1.5;
	}
	return fContrast*0.5+0.75;
}

float ConvertGamma(float fGamma, bool Real2Slider)
{ // гамма от 0.5 до 2.0
	if(Real2Slider)
	{
		if(fGamma<=1.0) {return fGamma-0.5;}
		return fGamma*0.5;
	}
	if(fGamma<=0.5) {return fGamma+0.5;}
	return fGamma*2.0;
}

float ConvertBright(float fBright, bool Real2Slider)
{
	if(Real2Slider) {
		return (fBright+50.0)/100.0;
	}
	return fBright*100-50;
}

float ConvertSeaDetails(float fDetails, bool Real2Slider)
{
	return fDetails;
}

void GetHerbOptionsData()
{
	int nSelBtn = 0;
	switch( iGrassQuality ) {
	case 0: nSelBtn=4; break;
	case 1: nSelBtn=3; break;
	case 2: nSelBtn=2; break;
	case 3: nSelBtn=1; break;
	}
	SendMessage(&GameInterface,"lslll",MSG_INTERFACE_MSG_TO_NODE,"HERB_CHECKBOX", 2, nSelBtn, true );
}

void GetControlsStatesData()
{
	int nAlwaysRun = 0;
	if( CheckAttribute(&InterfaceStates,"alwaysrun") ) {
		nAlwaysRun = sti(InterfaceStates.alwaysrun);
	}
	int nInvertCam = 0;
	if( CheckAttribute(&InterfaceStates,"InvertCameras") ) {
		nInvertCam = sti(InterfaceStates.InvertCameras);
	}
	SendMessage(&GameInterface,"lslll",MSG_INTERFACE_MSG_TO_NODE,"ALWAYS_RUN_CHECKBOX", 2, 1, nAlwaysRun );
	SendMessage(&GameInterface,"lslll",MSG_INTERFACE_MSG_TO_NODE,"INVERT_MOUSE_CHECKBOX", 2, 1, nInvertCam );
}

void SetSettingsRow(int nRow, string sControl)
{
	string sRow = "r" + nRow;
	GameInterface.settings_rows.(sRow).control = sControl;
}

void InitSettingsRows()
{
	settingsTop = 0;
	SetSettingsRow(0, "");
	SetSettingsRow(1, "GAMMA_SLIDE");
	SetSettingsRow(2, "BRIGHT_SLIDE");
	SetSettingsRow(3, "CONTRAST_SLIDE");
	SetSettingsRow(4, "GLOW_SLIDE");
	SetSettingsRow(5, "SEA_DETAILS_SLIDE");
	SetSettingsRow(6, "");
	SetSettingsRow(7, "METAL_FULLSCREEN_CHECKBOX");
	SetSettingsRow(8, "");
	SetSettingsRow(9, "METAL_RESOLUTION_PICKER");
	SetSettingsRow(10, "METAL_VSYNC_CHECKBOX");
	SetSettingsRow(11, "METAL_ANTIALIASING_PICKER");
	SetSettingsRow(12, "METAL_UPSCALING_PICKER");
	SetSettingsRow(13, "METAL_DYNAMIC_LIGHTING_CHECKBOX");
	SetSettingsRow(14, "METAL_SHADOW_QUALITY_PICKER");
	SetSettingsRow(15, "METAL_MODERN_LIGHTING_CHECKBOX");
	SetSettingsRow(16, "METAL_LIGHT_SHAFTS_CHECKBOX");
	SetSettingsRow(17, "METAL_DYNAMIC_SKY_CHECKBOX");
	SetSettingsRow(18, "METAL_CINEMATIC_CHECKBOX");
	SetSettingsRow(19, "METAL_MODERN_WATER_CHECKBOX");
	SetSettingsRow(20, "METAL_PARTICLE_BUDGET_PICKER");
	SetSettingsRow(21, "");
	SetSettingsRow(22, "SEA_CAM_PERSP_SLIDE");
	SetSettingsRow(23, "LAND_CAM_RAD_SLIDE");
	SetSettingsRow(24, "");
	SetSettingsRow(25, "HERB_CHECKBOX");
	SetSettingsRow(26, "");
	SetSettingsRow(27, "MUSIC_SLIDE");
	SetSettingsRow(28, "SOUND_SLIDE");
	SetSettingsRow(29, "DIALOG_SLIDE");
	SetSettingsRow(30, "");
	SetSettingsRow(31, "SIMPLESEA_CHECKBOX");
	SetSettingsRow(32, "AUTOSAVE_CHECKBOX");
	SetSettingsRow(33, "BATTLE_MODE_CHECKBOX");
	SetSettingsRow(34, "SHIPMARK_CHECKBOX");
	ScrollSettings(0);
}

void ScrollSettings(int nTop)
{
	if(nTop < 0) nTop = 0;
	if(nTop > SETTINGS_ROW_COUNT - SETTINGS_VISIBLE_ROWS) nTop = SETTINGS_ROW_COUNT - SETTINGS_VISIBLE_ROWS;
	settingsTop = nTop;
	for(int nRow = 0; nRow < SETTINGS_ROW_COUNT; nRow++) {
		string sWindow = "SETTINGS_ROW_" + nRow;
		bool visible = nRow >= settingsTop && nRow < settingsTop + SETTINGS_VISIBLE_ROWS;
		int offset = SETTINGS_TOP + (nRow - settingsTop) * SETTINGS_ROW_HEIGHT;
		SendMessage(&GameInterface,"lsllllll",MSG_INTERFACE_MSG_TO_NODE,sWindow,-1,4,0,offset,0,offset);
		XI_WindowShow(sWindow,visible);
		XI_WindowDisable(sWindow,!visible);
	}
	float position = settingsTop * 1.0 / (SETTINGS_ROW_COUNT - SETTINGS_VISIBLE_ROWS);
	SendMessage(&GameInterface,"lsf",MSG_INTERFACE_SET_SCROLLER,"OPTIONS_SCROLL",position);
}

void SettingsScrollPosition()
{
	float position = GetEventData();
	string sNode = GetEventData();
	if(sNode != "OPTIONS_SCROLL") return;
	ScrollSettings(makeint(position * (SETTINGS_ROW_COUNT - SETTINGS_VISIBLE_ROWS) + 0.5));
}

void SettingsScrollStep()
{
	int direction = GetEventData();
	if(GetCurrentNode() == "OPTIONS_SCROLL") ScrollSettings(settingsTop + direction);
}

void SettingsScrollUp() { ScrollSettings(settingsTop - 1); }
void SettingsScrollDown() { ScrollSettings(settingsTop + 1); }

void NavigateSettings(int direction)
{
	string sNode = GetCurrentNode();
	int nCurrent = -1;
	for(int n = 0; n < SETTINGS_ROW_COUNT; n++) {
		string sRow = "r" + n;
		if(GameInterface.settings_rows.(sRow).control == sNode) nCurrent = n;
	}
	if(nCurrent < 0) return;
	int nNext = nCurrent + direction;
	while(nNext >= 0 && nNext < SETTINGS_ROW_COUNT) {
		string sNextRow = "r" + nNext;
		string sNext = GameInterface.settings_rows.(sNextRow).control;
		if(sNext != "") {
			if(nNext < settingsTop) ScrollSettings(nNext);
			if(nNext >= settingsTop + SETTINGS_VISIBLE_ROWS) ScrollSettings(nNext - SETTINGS_VISIBLE_ROWS + 1);
			SetCurrentNode(sNext);
			return;
		}
		nNext = nNext + direction;
	}
	SetCurrentNode("BTN_OK");
}

void SettingsPrevious() { NavigateSettings(-1); }
void SettingsNext() { NavigateSettings(1); }

void ResolveMetalResolution(ref result, int nResolution)
{
	int nBaseWidth = sti(InterfaceStates.MetalResolutionWidth);
	int nBaseHeight = sti(InterfaceStates.MetalResolutionHeight);
	int nDisplayWidth = metalGraphicsDesktopWidth;
	int nDisplayHeight = metalGraphicsDesktopHeight;
	if(nBaseWidth < 320 || nBaseHeight < 200) { nBaseWidth = 1920; nBaseHeight = 1080; }
	if(nDisplayWidth < 320 || nDisplayHeight < 200) { nDisplayWidth = nBaseWidth; nDisplayHeight = nBaseHeight; }
	result.width = nBaseWidth;
	result.height = nBaseHeight;
	result.desktop = 0;
	if(nResolution==0) result.width = 1280;
	if(nResolution==1) result.width = 1600;
	if(nResolution==2) result.width = 1920;
	if(nResolution==3) result.width = 2560;
	if(nResolution>=0 && nResolution<=3) result.height = makeint((sti(result.width) * nDisplayHeight + nDisplayWidth / 2) / nDisplayWidth);
	if(nResolution==5) {
		result.width = nDisplayWidth;
		result.height = nDisplayHeight;
		if(sti(InterfaceStates.MetalFullScreen)) result.desktop = 1;
	}
}

string FormatMetalAspect(int nWidth, int nHeight)
{
	int nA = nWidth;
	int nB = nHeight;
	int nRemainder;
	while(nB > 0) {
		nRemainder = nA % nB;
		nA = nB;
		nB = nRemainder;
	}
	if(nA > 0 && nWidth / nA <= 32 && nHeight / nA <= 32) return "" + nWidth / nA + ":" + nHeight / nA;
	int nAspect = makeint((nWidth * 100 + nHeight / 2) / nHeight);
	int nWhole = makeint(nAspect / 100);
	int nFraction = nAspect % 100;
	string sAspect = "" + nWhole + ".";
	if(nFraction < 10) sAspect = sAspect + "0";
	return sAspect + nFraction + ":1";
}

string FormatMetalResolution()
{
	object resolved;
	int nResolution = sti(InterfaceStates.MetalResolution);
	string sPrefix = "";
	if(nResolution < 0 || nResolution > 5) { nResolution = 2; InterfaceStates.MetalResolution = 2; }
	ResolveMetalResolution(&resolved, nResolution);
	if(nResolution==4) sPrefix = XI_ConvertString("Resolution Current") + ": ";
	if(nResolution==5) sPrefix = XI_ConvertString("Resolution Desktop") + ": ";
	return sPrefix + resolved.width + " x " + resolved.height + "  (" + FormatMetalAspect(sti(resolved.width),sti(resolved.height)) + ")";
}

string MetalGraphicsShadowLabel()
{
	int nQuality = sti(InterfaceStates.MetalShadowQuality);
	if(nQuality==0) return XI_ConvertString("Shadow Quality Low");
	if(nQuality==2) return XI_ConvertString("Shadow Quality High");
	return XI_ConvertString("Shadow Quality Medium");
}

string MetalGraphicsParticleBudgetLabel()
{
	int budget = sti(InterfaceStates.MetalParticleBudget);
	if(budget==0) return "4096";
	if(budget==2) return "16384";
	if(budget==3) return XI_ConvertString("Particle Budget Unlimited");
	return "8192";
}

string MetalGraphicsUpscalingLabel()
{
	int mode = sti(InterfaceStates.MetalUpscaling);
	if(mode==1) return XI_ConvertString("MetalFX Quality");
	if(mode==2) return XI_ConvertString("MetalFX Balanced");
	if(mode==3) return XI_ConvertString("MetalFX Performance");
	return XI_ConvertString("MetalFX Off");
}

string MetalGraphicsAntialiasingLabel()
{
	int mode = sti(InterfaceStates.MetalAntialiasingMode);
	if(mode==1) return "FXAA";
	if(mode==2) return "MSAA 4x";
	if(mode==3) return "MSAA 4x + FXAA";
	return XI_ConvertString("MetalFX Off");
}

void SetMetalGraphicsCheckbox(string sNode, int enabled)
{
	SendMessage(&GameInterface,"lslll",MSG_INTERFACE_MSG_TO_NODE,sNode,2,1,enabled);
}

void GetMetalGraphicsData()
{
	RefreshMetalDesktopSize();
	SetMetalGraphicsCheckbox("METAL_FULLSCREEN_CHECKBOX",sti(InterfaceStates.MetalFullScreen));
	SetMetalGraphicsCheckbox("METAL_VSYNC_CHECKBOX",sti(InterfaceStates.MetalVSync));
	SetMetalGraphicsCheckbox("METAL_DYNAMIC_LIGHTING_CHECKBOX",sti(InterfaceStates.MetalDynamicLighting));
	SetMetalGraphicsCheckbox("METAL_MODERN_LIGHTING_CHECKBOX",sti(InterfaceStates.MetalModernLighting));
	SetMetalGraphicsCheckbox("METAL_LIGHT_SHAFTS_CHECKBOX",sti(InterfaceStates.MetalLightShafts));
	SetMetalGraphicsCheckbox("METAL_DYNAMIC_SKY_CHECKBOX",sti(InterfaceStates.MetalDynamicSky));
	SetMetalGraphicsCheckbox("METAL_CINEMATIC_CHECKBOX",sti(InterfaceStates.MetalCinematic));
	SetMetalGraphicsCheckbox("METAL_MODERN_WATER_CHECKBOX",sti(InterfaceStates.MetalModernWater));
	GameInterface.METAL_RESOLUTION_PICKER.select = 1;
	GameInterface.METAL_RESOLUTION_PICKER.tr1.td1.str = "<  " + FormatMetalResolution() + "  >";
	GameInterface.METAL_RESOLUTION_PICKER.tr1.td1.align = "center";
	GameInterface.METAL_SHADOW_QUALITY_PICKER.select = 1;
	GameInterface.METAL_SHADOW_QUALITY_PICKER.tr1.td1.str = XI_ConvertString("Metal Shadow Quality");
	GameInterface.METAL_SHADOW_QUALITY_PICKER.tr1.td2.str = "<  " + MetalGraphicsShadowLabel() + "  >";
	GameInterface.METAL_SHADOW_QUALITY_PICKER.tr1.td2.align = "center";
	GameInterface.METAL_PARTICLE_BUDGET_PICKER.select = 1;
	GameInterface.METAL_PARTICLE_BUDGET_PICKER.tr1.td1.str = XI_ConvertString("Particle Limit");
	GameInterface.METAL_PARTICLE_BUDGET_PICKER.tr1.td2.str = "<  " + MetalGraphicsParticleBudgetLabel() + "  >";
	GameInterface.METAL_PARTICLE_BUDGET_PICKER.tr1.td2.align = "center";
	GameInterface.METAL_UPSCALING_PICKER.select = 1;
	GameInterface.METAL_UPSCALING_PICKER.tr1.td1.str = XI_ConvertString("MetalFX");
	GameInterface.METAL_UPSCALING_PICKER.tr1.td2.str = "<  " + MetalGraphicsUpscalingLabel() + "  >";
	GameInterface.METAL_UPSCALING_PICKER.tr1.td2.align = "center";
	GameInterface.METAL_ANTIALIASING_PICKER.select = 1;
	GameInterface.METAL_ANTIALIASING_PICKER.tr1.td1.str = XI_ConvertString("Metal Antialiasing");
	GameInterface.METAL_ANTIALIASING_PICKER.tr1.td2.str = "<  " + MetalGraphicsAntialiasingLabel() + "  >";
	GameInterface.METAL_ANTIALIASING_PICKER.tr1.td2.align = "center";
	SendMessage(&GameInterface,"lsl",MSG_INTERFACE_MSG_TO_NODE,"METAL_RESOLUTION_PICKER",0);
	SendMessage(&GameInterface,"lsl",MSG_INTERFACE_MSG_TO_NODE,"METAL_SHADOW_QUALITY_PICKER",0);
	SendMessage(&GameInterface,"lsl",MSG_INTERFACE_MSG_TO_NODE,"METAL_PARTICLE_BUDGET_PICKER",0);
	SendMessage(&GameInterface,"lsl",MSG_INTERFACE_MSG_TO_NODE,"METAL_UPSCALING_PICKER",0);
	SendMessage(&GameInterface,"lsl",MSG_INTERFACE_MSG_TO_NODE,"METAL_ANTIALIASING_PICKER",0);
}

void ChangeMetalGraphicsPicker(string sNode, int direction)
{
	if(sNode == "METAL_RESOLUTION_PICKER") {
		int last = 4;
		if(sti(InterfaceStates.MetalFullScreen)) last = 5;
		int resolution = sti(InterfaceStates.MetalResolution) + direction;
		if(resolution < 0) resolution = last;
		if(resolution > last) resolution = 0;
		InterfaceStates.MetalResolution = resolution;
	}
	if(sNode == "METAL_SHADOW_QUALITY_PICKER") {
		int quality = sti(InterfaceStates.MetalShadowQuality) + direction;
		if(quality < 0) quality = 2;
		if(quality > 2) quality = 0;
		InterfaceStates.MetalShadowQuality = quality;
	}
	if(sNode == "METAL_PARTICLE_BUDGET_PICKER") {
		int budget = sti(InterfaceStates.MetalParticleBudget) + direction;
		if(budget < 0) budget = 3;
		if(budget > 3) budget = 0;
		InterfaceStates.MetalParticleBudget = budget;
	}
	if(sNode == "METAL_UPSCALING_PICKER") {
		int mode = sti(InterfaceStates.MetalUpscaling) + direction;
		if(mode < 0) mode = 3;
		if(mode > 3) mode = 0;
		InterfaceStates.MetalUpscaling = mode;
	}
	if(sNode == "METAL_ANTIALIASING_PICKER") {
		int antialiasingMode = sti(InterfaceStates.MetalAntialiasingMode) + direction;
		if(antialiasingMode < 0) antialiasingMode = 3;
		if(antialiasingMode > 3) antialiasingMode = 0;
		InterfaceStates.MetalAntialiasingMode = antialiasingMode;
	}
	GetMetalGraphicsData();
}

void ProcessMetalGraphicsCommand()
{
	string sCommand = GetEventData();
	string sNode = GetEventData();
	if(sNode != "METAL_RESOLUTION_PICKER" && sNode != "METAL_SHADOW_QUALITY_PICKER" && sNode != "METAL_PARTICLE_BUDGET_PICKER" && sNode != "METAL_UPSCALING_PICKER" && sNode != "METAL_ANTIALIASING_PICKER") return;
	if(sCommand=="leftstep" || sCommand=="speedleft") ChangeMetalGraphicsPicker(sNode,-1);
	if(sCommand=="rightstep" || sCommand=="speedright") ChangeMetalGraphicsPicker(sNode,1);
}

void ClickMetalGraphicsRow()
{
	string sNode = GetEventData();
	int nRow = GetEventData();
	int nColumn = GetEventData();
	if(sNode == "METAL_RESOLUTION_PICKER" || sNode == "METAL_SHADOW_QUALITY_PICKER" || sNode == "METAL_PARTICLE_BUDGET_PICKER" || sNode == "METAL_UPSCALING_PICKER" || sNode == "METAL_ANTIALIASING_PICKER") ChangeMetalGraphicsPicker(sNode,1);
}

void ActivateMetalGraphicsRow()
{
	string sNode = GetEventData();
	int nRow = GetEventData();
	if(sNode == "METAL_RESOLUTION_PICKER" || sNode == "METAL_SHADOW_QUALITY_PICKER" || sNode == "METAL_PARTICLE_BUDGET_PICKER" || sNode == "METAL_UPSCALING_PICKER" || sNode == "METAL_ANTIALIASING_PICKER") ChangeMetalGraphicsPicker(sNode,1);
}

int MetalGraphicsFlags()
{
	int flagsMask = 0;
	if(sti(InterfaceStates.MetalDynamicLighting)) flagsMask = flagsMask + 1;
	if(sti(InterfaceStates.MetalModernWater)) flagsMask = flagsMask + 2;
	if(sti(InterfaceStates.MetalModernLighting)) flagsMask = flagsMask + 4;
	if(sti(InterfaceStates.MetalCinematic)) flagsMask = flagsMask + 8;
	if(sti(InterfaceStates.MetalLightShafts)) flagsMask = flagsMask + 16;
	if(sti(InterfaceStates.MetalDynamicSky)) flagsMask = flagsMask + 32;
	if(sti(InterfaceStates.MetalAntialiasingMode)) flagsMask = flagsMask + 64;
	flagsMask = flagsMask + sti(InterfaceStates.MetalUpscaling) * 128;
	flagsMask = flagsMask + sti(InterfaceStates.MetalAntialiasingMode) * 512;
	return flagsMask;
}

bool PrepareMetalGraphicsOptions()
{
	int resolution = sti(InterfaceStates.MetalResolution);
	string upscaling = InterfaceStates.MetalUpscaling;
	string antialiasing = InterfaceStates.MetalAntialiasingMode;
	if(resolution < 0 || resolution > 5 || (upscaling != "0" && upscaling != "1" && upscaling != "2" && upscaling != "3") || (antialiasing != "0" && antialiasing != "1" && antialiasing != "2" && antialiasing != "3")) {
		SetFormatedText("METAL_GRAPHICS_ERROR", XI_ConvertString("Metal Graphics Apply Error"));
		return false;
	}
	if(!sti(InterfaceStates.MetalFullScreen) && resolution==5) InterfaceStates.MetalResolution = 4;
	InterfaceStates.MetalDisplayWidth = metalGraphicsDesktopWidth;
	InterfaceStates.MetalDisplayHeight = metalGraphicsDesktopHeight;
	return true;
}

bool ApplyMetalGraphicsOptions()
{
	int flagsMask = MetalGraphicsFlags();
	int quality = sti(InterfaceStates.MetalShadowQuality);
	if(flagsMask != metalGraphicsInitialFlags || quality != metalGraphicsInitialShadowQuality) {
		// Consume the preceding frame's result before queuing a new request.
		SendMessage(&GameInterface,"l",45065);
		// Display geometry and VSync are applied by the normal launcher on restart.
		int queued = SendMessage(&GameInterface,"lllllll",45062,flagsMask,quality,sti(Render.full_screen),sti(Render.screen_x),sti(Render.screen_y),0);
		if(queued != 3) {
			SetFormatedText("METAL_GRAPHICS_ERROR", XI_ConvertString("Metal Graphics Apply Error"));
			return false;
		}
	}
	return true;
}

void RefreshMetalDesktopSize()
{
	int fallbackWidth = sti(InterfaceStates.MetalDisplayWidth);
	int fallbackHeight = sti(InterfaceStates.MetalDisplayHeight);
	if(fallbackWidth < 320 || fallbackHeight < 200) {
		fallbackWidth = sti(InterfaceStates.MetalResolutionWidth);
		fallbackHeight = sti(InterfaceStates.MetalResolutionHeight);
	}
	if(fallbackWidth < 320 || fallbackHeight < 200) { fallbackWidth = 1920; fallbackHeight = 1080; }
	metalGraphicsDesktopWidth = fallbackWidth;
	metalGraphicsDesktopHeight = fallbackHeight;
	int displayWidth = SendMessage(&GameInterface,"l",45063);
	int displayHeight = SendMessage(&GameInterface,"l",45064);
	if(displayWidth >= 320 && displayHeight >= 200) {
		metalGraphicsDesktopWidth = displayWidth;
		metalGraphicsDesktopHeight = displayHeight;
	}
}

void SetAlwaysRun(bool bRun)
{
	InterfaceStates.alwaysrun = bRun;
}

void procKeyChange()
{
	//FillControlsList();
	string srow = "tr" + GameInterface.controls_list.select;
	if( !CheckAttribute(&GameInterface,"controls_list."+srow) ) {return;}
	if( sti(GameInterface.controls_list.(srow).userdata.remapable)!=1 ) {return;}
	ChooseOtherControl();
}

void ChooseOtherControl()
{
	XI_WindowDisable("MAIN_WINDOW",true);
	XI_WindowShow("CHANGEKEY_WINDOW",true);
	SetCurrentNode("KEY_CHOOSER");
	string srow = "tr" + GameInterface.controls_list.select;
	SetFormatedText("CHANGEKEY_TEXT", XI_ConvertString("Press any key"));
	AddLineToFormatedText("CHANGEKEY_TEXT", " ");
	AddLineToFormatedText("CHANGEKEY_TEXT", GameInterface.controls_list.(srow).td2.str);
	AddLineToFormatedText("CHANGEKEY_TEXT", " ");
	AddLineToFormatedText("CHANGEKEY_TEXT", XI_ConvertString("KeyAlreadyUsed"));
	SendMessage(&GameInterface,"lslll",MSG_INTERFACE_MSG_TO_NODE,"CHANGEKEY_TEXT", 8, 0, argb(255,255,128,128) );
	SendMessage(&GameInterface,"lslll",MSG_INTERFACE_MSG_TO_NODE,"CHANGEKEY_TEXT", 8, 4, argb(0,255,64,64) );
	SendMessage(&GameInterface,"lsl",MSG_INTERFACE_MSG_TO_NODE,"CHANGEKEY_TEXT", 5);
}

int glob_retVal;
ref procKeyChoose()
{
	int keyIdx = GetEventData();
	int stickUp = GetEventData();

	glob_retVal = false;

	if (keyIdx == 7) {
		ReturnFromReassign();
		glob_retVal = true;
		return &glob_retVal;
	}

	if( DoMapToOtherKey(keyIdx,stickUp) )
	{
		ReturnFromReassign();
		glob_retVal = true;
	}

	return &glob_retVal;
}

void ReturnFromReassign()
{
	XI_WindowShow("CHANGEKEY_WINDOW",false);
	XI_WindowDisable("MAIN_WINDOW",false);
	SetCurrentNode("CONTROLS_LIST");
}

bool DoMapToOtherKey(int keyIdx,int stickUp)
{
	string srow = "tr" + GameInterface.controls_list.select;
	string groupName = GetGroupNameByMode( g_nCurControlsMode );
	string sControl = GameInterface.controls_list.(srow).userdata.control;
	string sKey = GameInterface.controls_list.(srow).userdata.key;


	aref arControlGroup;
	aref arKeyRoot,arKey;
	string tmpstr;
	int keyCode;

	if( stickUp )
	{
		//SetStickNotAvailable();
		return false;
	}

	makearef(arControlGroup,objControlsState.keygroups.(groupName));
	makearef(arKeyRoot,objControlsState.key_codes);
	arKey = GetAttributeN(arKeyRoot,keyIdx);
	keyCode = sti(GetAttributeValue(arKey));

	// check for not allowed keys
	if( //keyCode==sti(objControlsState.key_codes.VK_F1) ||
		keyCode==sti(objControlsState.key_codes.VK_F2) ||
		//keyCode==sti(objControlsState.key_codes.VK_F3) ||
		//keyCode==sti(objControlsState.key_codes.VK_F4) ||
		//keyCode==sti(objControlsState.key_codes.VK_F5) ||
		keyCode==sti(objControlsState.key_codes.VK_F6) ||
		//keyCode==sti(objControlsState.key_codes.VK_F7) ||
		keyCode==sti(objControlsState.key_codes.VK_F8) ||
		keyCode==sti(objControlsState.key_codes.VK_F9) )
	{
		return false;
	}

	if( CheckAttribute(arKey,"stick") && sti(arKey.stick)==true ) return false;

	if( KeyAlreadyUsed(groupName, sControl, GetAttributeName(arKey)) )
	{
		SetKeyChooseWarning( XI_ConvertString("KeyAlreadyUsed") );
		return false;
	}

	tmpstr = arControlGroup.(sControl);
	if( CheckAttribute(arKeyRoot,tmpstr+".stick") && sti(arKeyRoot.(tmpstr).stick)==true ) return false;

	int state = 0;
	if(CheckAttribute(arControlGroup,sControl+".state"))
	{	state = sti(arControlGroup.(sControl).state);	}

	CI_CreateAndSetControls( groupName,sControl,keyCode, state, true );
	GameInterface.controls_list.(srow).userdata.key = arKey;
	GameInterface.controls_list.(srow).td1.str = arKey.img;
	SendMessage( &GameInterface, "lsl", MSG_INTERFACE_MSG_TO_NODE, "CONTROLS_LIST", 0 );
	return true;
}

void RestoreDefaultKeys()
{
	SetMouseToDefault();
	ControlsInit(GetTargetPlatform(),false);

	int nMode = g_nCurControlsMode;
	g_nCurControlsMode = -1;
	FillControlsList(nMode);
}

void SetMouseToDefault()
{
	InterfaceStates.InvertCameras = false;
	InterfaceStates.mouse.x_sens = 0.5;
	InterfaceStates.mouse.y_sens = 0.5;

	SetRealMouseSensitivity();
	SetAlwaysRun(true);

	GetControlsStatesData();
	SendMessage(&GameInterface,"lslf",MSG_INTERFACE_MSG_TO_NODE,"VMOUSE_SENSITIVITY_SLIDE", 0,stf(InterfaceStates.mouse.y_sens));
	SendMessage(&GameInterface,"lslf",MSG_INTERFACE_MSG_TO_NODE,"HMOUSE_SENSITIVITY_SLIDE", 0,stf(InterfaceStates.mouse.x_sens));
}

void ShowInfo()
{
	g_bToolTipStarted = true;
	string sHeader = "TEST";
	string sNode = GetCurrentNode();

	string sText1, sText2, sText3, sPicture, sGroup, sGroupPicture;
	sPicture = "none";
	sGroup = "none";
	sGroupPicture = "none";

	switch (sNode)
	{
		case "BTN_GRAPHICS_DEFAULT":
			sHeader = XI_ConvertString("Metal Restore Graphics Defaults");
			sText1 = XI_ConvertString("Metal Restore Graphics Defaults Help");
		break;
		case "METAL_FULLSCREEN_CHECKBOX":
			sHeader = XI_ConvertString("Metal Fullscreen");
			sText1 = XI_ConvertString("Metal Fullscreen Help");
		break;
		case "METAL_RESOLUTION_PICKER":
			sHeader = XI_ConvertString("Resolution");
			sText1 = XI_ConvertString("Metal Resolution Help");
		break;
		case "METAL_VSYNC_CHECKBOX":
			sHeader = XI_ConvertString("Metal VSync");
			sText1 = XI_ConvertString("Metal VSync Help");
		break;
		case "METAL_ANTIALIASING_PICKER":
			sHeader = XI_ConvertString("Metal Antialiasing");
			sText1 = XI_ConvertString("Metal Antialiasing Help");
		break;
		case "METAL_UPSCALING_PICKER":
			sHeader = XI_ConvertString("MetalFX");
			sText1 = XI_ConvertString("MetalFX Help");
		break;
		case "METAL_DYNAMIC_LIGHTING_CHECKBOX":
			sHeader = XI_ConvertString("Metal Dynamic Shadows");
			sText1 = XI_ConvertString("Metal Dynamic Shadows Help");
		break;
		case "METAL_PARTICLE_BUDGET_PICKER":
			sHeader = XI_ConvertString("Particle Limit");
			sText1 = XI_ConvertString("Particle Limit Help");
		break;
		case "METAL_SHADOW_QUALITY_PICKER":
			sHeader = XI_ConvertString("Metal Shadow Quality");
			sText1 = XI_ConvertString("Metal Shadow Quality Help");
		break;
		case "METAL_MODERN_LIGHTING_CHECKBOX":
			sHeader = XI_ConvertString("Metal Modern Lighting");
			sText1 = XI_ConvertString("Metal Modern Lighting Help");
		break;
		case "METAL_LIGHT_SHAFTS_CHECKBOX":
			sHeader = XI_ConvertString("Metal Light Shafts");
			sText1 = XI_ConvertString("Metal Light Shafts Help");
		break;
		case "METAL_DYNAMIC_SKY_CHECKBOX":
			sHeader = XI_ConvertString("Metal Dynamic Sky");
			sText1 = XI_ConvertString("Metal Dynamic Sky Help");
		break;
		case "METAL_CINEMATIC_CHECKBOX":
			sHeader = XI_ConvertString("Metal Cinematic Interior");
			sText1 = XI_ConvertString("Metal Cinematic Interior Help");
		break;
		case "METAL_MODERN_WATER_CHECKBOX":
			sHeader = XI_ConvertString("Metal Modern Water");
			sText1 = XI_ConvertString("Metal Modern Water Help");
		break;
		case "GAMMA_SLIDE":
			sHeader = XI_ConvertString("gamma");
			sText1 = XI_ConvertString("gamma_descr");
			sText2 = XI_ConvertString("Metal Slider Default Help");
		break;
		case "BRIGHT_SLIDE":
			sHeader = XI_ConvertString("Brightness");
			sText1 = XI_ConvertString("brightness_descr");
			sText2 = XI_ConvertString("Metal Slider Default Help");
		break;
		case "CONTRAST_SLIDE":
			sHeader = XI_ConvertString("Contrast");
			sText1 = XI_ConvertString("Contrast_descr");
			sText2 = XI_ConvertString("Metal Slider Default Help");
		break;
		
		case "GLOW_SLIDE":
			sHeader = XI_ConvertString("Glow");
			sText1 = XI_ConvertString("Glow_descr");
			sText2 = XI_ConvertString("Metal Slider Default Help");
			sText3 = XI_ConvertString("PostProcessOnly");
		break;
		
		case "SEA_DETAILS_SLIDE":
			sHeader = XI_ConvertString("Sea Detail");
			sText1 = XI_ConvertString("Sea Detail_descr");
			sText2 = XI_ConvertString("Metal Slider Default Help");
			sText3 = XI_ConvertString("NeedToExitFromSea");
		break;
		
		case "SEA_CAM_PERSP_SLIDE":
			sHeader = XI_ConvertString("SeaCameraPerspective");
			sText1 = XI_ConvertString("SeaCameraPerspective_descr1");
		break;
		
		case "LAND_CAM_RAD_SLIDE":
			sHeader = XI_ConvertString("LandCameraRadius");
			sText1 = XI_ConvertString("LandCameraRadius_descr1");
		break;

		case "HERB_CHECKBOX":
			sHeader = XI_ConvertString("Herb Quantity");
			sText1 = XI_ConvertString("Herb Quantity_descr");
			sText2 = XI_ConvertString("ItCanRedusePerfomance");
			//sText3 = XI_ConvertString("NeedToExitFromSea");
		break;

		case "MUSIC_SLIDE":
			sHeader = XI_ConvertString("Music Volume");
			sText1 = XI_ConvertString("Music Volume_descr");
		break;

		case "SOUND_SLIDE":
			sHeader = XI_ConvertString("Sound Volume");
			sText1 = XI_ConvertString("Sound Volume_descr");
		break;

		case "DIALOG_SLIDE":
			sHeader = XI_ConvertString("Dialog Volume");
			sText1 = XI_ConvertString("Dialog Volume_descr");
		break;
		
		case "HUD_SLIDE":
			sHeader = XI_ConvertString("HUD_SLIDE");
			sText1 = XI_ConvertString("HUD_SLIDE_descr");
		break;

		case "ALWAYS_RUN_CHECKBOX":
			sHeader = XI_ConvertString("Always Run");
			sText1 = XI_ConvertString("Always Run_descr");
		break;

		case "INVERT_MOUSE_CHECKBOX":
			sHeader = XI_ConvertString("Invert Vertical Mouse Control");
			sText1 = XI_ConvertString("Invert Vertical Mouse Control_descr");
		break;

		case "VMOUSE_SENSITIVITY_SLIDE":
			sHeader = XI_ConvertString("Vertical Mouse Sensitivity");
			sText1 = XI_ConvertString("Vertical Mouse Sensitivity_descr");
		break;

		case "HMOUSE_SENSITIVITY_SLIDE":
			sHeader = XI_ConvertString("Horizontal Mouse Sensitivity");
			sText1 = XI_ConvertString("Horizontal Mouse Sensitivity_descr");
		break;
		
		case "SIMPLESEA_CHECKBOX":
			sHeader = XI_ConvertString("SimpleSea Mode");
			sText1 = XI_ConvertString("SimpleSea Mode_descr");
		break;

		case "BATTLE_MODE_CHECKBOX":
			sHeader = XI_ConvertString("Show battle mode");
			sText1 = XI_ConvertString("Show battle mode_descr");
		break;
		
		case "SKIPVIDEO_CHECKBOX":
			sHeader = XI_ConvertString("SkipStartVideo");
			sText1 = XI_ConvertString("SkipStartVideo_descr");
		break;
		
		case "SHIPMARK_CHECKBOX":
			sHeader = XI_ConvertString("ShipMark Mode");
			sText1 = XI_ConvertString("ShipMark Mode_descr");
		break;

		case "AUTOSAVE_CHECKBOX":
			sHeader = XI_ConvertString("AutoSave Mode");
			sText1 = XI_ConvertString("AutoSave Mode_descr");
		break;
	}

	CreateTooltip("#" + sHeader, sText1, argb(255,255,255,255), sText2, argb(255,255,192,192), sText3, argb(255,255,255,255), "", argb(255,255,255,255), sPicture, sGroup, sGroupPicture, 64, 64);
}

void HideInfo()
{
	if( g_bToolTipStarted ) {
		g_bToolTipStarted = false;
		CloseTooltip();
		SetCurrentNode("OK_BUTTON");
	}
}

bool KeyAlreadyUsed(string sGrpName, string sControl, string sKey)
{
	if( !CheckAttribute(&objControlsState,"keygroups."+sGrpName+"."+sControl) ) {return false;}
	if( objControlsState.keygroups.(sGrpName).(sControl) == sKey ) {return false;}

	bool bAlreadyUsed = false;
	int n,q, i,grp;
	aref arGrp,arCntrl, arGrpList;

	// проверка на совпадение в той же группе
	makearef(arGrp,objControlsState.keygroups.(sGrpName));
	q = GetAttributesNum(arGrp);
	for(n=0; n<q; n++)
	{
		arCntrl = GetAttributeN(arGrp,n);
		if( GetAttributeValue(arCntrl) == sKey ) {
			bAlreadyUsed = true;
			break;
		}
	}

	if( bAlreadyUsed ) {return bAlreadyUsed;}

	// найдем группу в которой эта контролка также отображается
	makearef(arGrpList, objControlsState.keygroups);
	grp = GetAttributesNum(arGrpList);
	for( i=0; i<grp; i++ )
	{
		arGrp = GetAttributeN(arGrpList,i);
		if( !CheckAttribute(arGrp,sControl) ) {continue;}

		q = GetAttributesNum(arGrp);
		for(n=0; n<q; n++)
		{
			arCntrl = GetAttributeN(arGrp,n);
			if( GetAttributeValue(arCntrl) == sKey ) {
				bAlreadyUsed = true;
				break;
			}
		}
		if( bAlreadyUsed ) {break;}
	}

	return bAlreadyUsed;
}

void SetKeyChooseWarning( string sWarningText )
{
	SendMessage(&GameInterface,"lslle",MSG_INTERFACE_MSG_TO_NODE,"CHANGEKEY_TEXT", 10, 4, &sWarningText );
	SendMessage( &GameInterface,"lsl",MSG_INTERFACE_MSG_TO_NODE,"CHANGEKEY_TEXT", 5 );
	SendMessage(&GameInterface,"lslll",MSG_INTERFACE_MSG_TO_NODE,"CHANGEKEY_TEXT", 8, 4, argb(255,255,64,64) );
	PostEvent("evFaderFrame",700,"lll",500,0,50);
}

void FaderFrame()
{
	int nTotalTime = GetEventData();
	int nCurTime = GetEventData();
	int nDeltaTime = GetEventData();

	nCurTime = nCurTime + nDeltaTime;
	if( nCurTime>nTotalTime ) {nCurTime=nTotalTime;}

	int nAlpha = 255*(nTotalTime-nCurTime) / nTotalTime;
	SendMessage(&GameInterface,"lslll",MSG_INTERFACE_MSG_TO_NODE,"CHANGEKEY_TEXT", 8, 4, argb(nAlpha,255,64,64) );

	if( nCurTime<nTotalTime ) {
		PostEvent("evFaderFrame",nDeltaTime,"lll",nTotalTime,nCurTime,nDeltaTime);
	}
}

void ChangeHUDDetail()
{
    float sl = stf(GameInterface.nodes.hud_slide.value);
	newBase = CalcHUDBase(sl, stf(Render.screen_y));
	if( newBase != iHUDBase)
	{
        fHUDRatio = stf(Render.screen_y) / newBase;
		//SetFormatedText("HUD_DESCRIP_TEXT", "Размер интерфейса: " + Render.screen_y + " / " + newBase + " : " + fHUDRatio;
		SetFormatedText("HUD_DESCRIP_TEXT", "Размер интерфейса: " + Render.screen_y + " / " + newBase + " : " + stf(sti(fHUDRatio * 100)) / 100);
	}
}
