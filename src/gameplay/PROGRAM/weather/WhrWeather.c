#include "weather\WhrUtils.c" //кодировка UTF-8 Konstrush
#include "weather\WhrLightning.c"
#include "weather\WhrRain.c"
#include "weather\WhrSea.c"
#include "weather\WhrSky.c"
#include "weather\WhrSun.c"
#include "weather\WhrTornado.c"
#include "weather\WhrAstronomy.c"
#include "weather\WhrSeaPresets.c"

#define WIND_NORMAL_POWER		20.0

#define MAX_WEATHERS   34

object	Weather, WeatherParams, WhrCommonParams;
int		iNextWeatherNum = -1;
int		iCurWeatherNum = -1;
int		iBlendWeatherNum = -1;
int		iCurWeatherHour = -1;
bool	bCurWeatherStorm = false;
int		iTotalNumWeathers = 0;
string	sLightingPath = "day";
string	sLmLightingPath = "day";
int WhrAppearanceRetries = 0;
string	sInsideBack = "";
string	sNewExecuteLayer, sNewRealizeLayer;
string	sCurrentFog;
float	fWeatherDelta = 0.0;
float	fWeatherAngle, fWeatherSpeed;
float	fFogDensity;
int		iShadowDensity[2];
int		iPrevWeather = -1;
int		sunIsShine = true;
bool	bWeatherLoaded = false;
bool	bWeatherIsNight = false;
bool	bWeatherIsLight = false;
bool	bWeatherIsRain = false;
bool	bWeatherIsStorm = false;
int		iUpdateReducer = 0;	// evganat - уменьшение частоты изменения скорости ветра

object Weathers[MAX_WEATHERS];

extern int InitWeather();

#event_handler("EWhr_GetWindAngle", "Whr_GetWindAngle");
#event_handler("EWhr_GetWindSpeed", "Whr_GetWindSpeed");
#event_handler("EWhr_GetShadowDensity", "Whr_GetShadowDensity");
#event_handler("EWhr_GetFogDensity", "Whr_GetFogDensity");
#event_handler("WeatherTimeUpdate", "Whr_TimeUpdate" );
#event_handler("WhrAppearanceRetry", "Whr_RetryAppearance");

void SetNextWeather(string sWeatherID)
{
	// find weather
	iNextWeatherNum = -1; 
	for (int i=0; i<MAX_WEATHERS; i++)
	{
		if (!CheckAttribute(&Weathers[i], "id")) { continue; }
		if (Weathers[i].id == sWeatherID)
		{
			iNextWeatherNum = i;
			if (bBettaTestMode)
			{
				Trace("iNextWeatherNum = " + iNextWeatherNum);
				Log_SetStringToLog("ПОГОДА: " + Weathers[i].Lighting);
			}
			return;
		}
	}
}

void WeatherInit()
{
	//DeleteAttribute(&WeatherParams,"");

	if (LoadSegment("weather\WhrInit.c"))
	{
		iTotalNumWeathers = InitWeather();
		UnloadSegment("weather\WhrInit.c");
	}
}

void DeleteWeatherEnvironment()
{
	iBlendWeatherNum = -1;
	if (isEntity(&Weather))
	{
		DeleteClass(&Weather);
	}
	DeleteAttribute(&Weather,"");
	//WeatherParams.Tornado = false; // включает-выключает торнадо на суше Hirurg39
	//DeleteAttribute(&WeatherParams,"");

	WhrDeleteRainEnvironment();
	WhrDeleteSkyEnvironment();
	WhrDeleteSunGlowEnvironment();
	WhrDeleteLightningEnvironment();
	WhrDeleteTornadoEnvironment();
	WhrDeleteSeaEnvironment();
	WhrDeleteAstronomyEnvironment();

	bWeatherLoaded = false;
}

aref GetCurrentWeather()
{
	//Boyer fix for when iCurWeatherNum = -1...borrowed from function Whr_LoadNextWeather(int nPlus)
	if (iCurWeatherNum < 0)
		iCurWeatherNum = iTotalNumWeathers - 1;
	//End fix
	aref arWeather;
	makearef(arWeather,Weathers[iCurWeatherNum]);
	return arWeather;
}

void CreateWeatherEnvironment()
{
    // Presets supply asset names and location metadata; native WEATHER owns conditions.
    if (isEntity(&Weather)) SendMessage(&Weather,"l",1464336389);
    int iHour = MakeInt(GetHour());
    int requestedPreset = iNextWeatherNum;
    iNextWeatherNum = -1;
    iCurWeatherHour = iHour;
    if (requestedPreset >= 0) iCurWeatherNum = requestedPreset;
    else iCurWeatherNum = FindWeatherByHour(iHour);
    if (iCurWeatherNum < 0) iCurWeatherNum = 0;
    iBlendWeatherNum = -1;
    sunIsShine = true;
    int locationIndex = FindLocation(pchar.location);
    int islandIndex = FindIsland(pchar.location);
    bool eventStorm = false;
    bool eventTornado = false;
    if (bSeaActive && CheckAttribute(&WeatherParams,"Storm")) eventStorm=sti(WeatherParams.Storm);
    if (bSeaActive && CheckAttribute(&WeatherParams,"Tornado")) eventTornado=sti(WeatherParams.Tornado);
    // A natural map front continues at the entered sea coordinates; it must not
    // become an independent five-minute whole-scene storm request.
    if (bSeaActive && !eventTornado && CheckAttribute(&worldMap,"nativeWeatherStorm") &&
        sti(worldMap.nativeWeatherStorm)) eventStorm=false;
    DeleteAttribute(&worldMap,"nativeWeatherStorm");
    if (locationIndex >= 0) {
        ref location = &Locations[locationIndex];
        if (CheckAttribute(location,"storm") || CheckAttribute(location,"alwaysStorm") || CheckAttribute(location,"alwaysStorm_2")) eventStorm=true;
        if (CheckAttribute(location,"tornado")) eventTornado=true;
        if (CheckAttribute(location,"QuestlockWeather")) requestedPreset=FindWeather(location.QuestlockWeather);
        if (CheckAttribute(location,"lockWeather") && location.lockWeather=="Inside") sunIsShine=false;
    } else {
        if (islandIndex >= 0) {
            ref island = &Islands[islandIndex];
            if (CheckAttribute(island,"storm") || CheckAttribute(island,"alwaysStorm")) eventStorm=true;
            if (CheckAttribute(island,"tornado")) eventTornado=true;
            if (CheckAttribute(island,"QuestlockWeather")) requestedPreset=FindWeather(island.QuestlockWeather);
        }
    }
    DeleteAttribute(&Weather,"");
    if (!isEntity(&Weather)) CreateEntity(&Weather,"Weather");
    if (!CheckAttribute(&WeatherParams,"NativeState")) WeatherParams.NativeState.version=0;
    Whr_BindSolarPalette();
    aref savedWeather; makearef(savedWeather,WeatherParams.NativeState);
    Whr_BindNativeState(savedWeather);
    // Leaving a quest location releases its lock; finite world-map events continue.
    SendMessage(&Weather,"l",1464336390);
    if (eventStorm || eventTornado) {
        Whr_RequestWeather(1.0,1.0,30.0,300.0,eventTornado,false);
        WeatherParams.Storm=false; WeatherParams.Tornado=false;
    }
    if (requestedPreset >= 0) Whr_RequestWeatherPreset(requestedPreset);
    // Clearable request flags are not the active native condition.
    bWeatherIsStorm = Whr_IsStorm();
    bCurWeatherStorm = bWeatherIsStorm;
    if (bSeaActive) bStorm = bWeatherIsStorm;
    aref aCurWeather = GetCurrentWeather();
    sLightingPath=Whr_GetString(aCurWeather,"Lighting");
    sLmLightingPath=Whr_GetString(aCurWeather,"LightingLm");
    sInsideBack=Whr_GetString(aCurWeather,"InsideBack");
    bWeatherIsNight=Whr_GetLong(aCurWeather,"Night");
    bWeatherIsLight=Whr_GetLong(aCurWeather,"Lights");
    sCurrentFog="Fog";
    Weather.Fog.Enable=sunIsShine;
    Weather.Time.time=GetTime();
    Weather.Time.speed=350.0;
    if (bSeaActive && !bAbordageStarted && iArcadeSails==1) Weather.Time.speed=250.0;
    Weather.Time.updatefrequence=12;
    Weather.isDone="";
    bool outside=sunIsShine && Whr_isRainEnable();
    if (bMainMenu) outside=true;
    SendMessage(&Weather,"ll",1464336388,outside);
    if (outside) WhrCreateRainEnvironment(); else ClearRainEnvironment();
    WhrCreateSunGlowEnvironment();
    WhrCreateLightningEnvironment();
    WhrCreateSkyEnvironment();
    WhrCreateSeaEnvironment();
    WhrCreateAstronomyEnvironment();
    Particles.windpower=Whr_GetWindSpeed()/WIND_NORMAL_POWER;
    Particles.winddirection.x=sin(Whr_GetWindAngle());
    Particles.winddirection.z=cos(Whr_GetWindAngle());
    bWeatherLoaded=true;
    if (bSeaActive && !bAbordageStarted && IsEntity(&Island)) {
        Island.LightingPath=GetLightingPath();
        Island.FogDensity=Whr_GetIslandHaze();
    }

}

void Whr_UpdateWeather()
{
	if (!isEntity(&Weather)) { return; }

//слишком много инитов
//	WeatherInit();

	CreateWeatherEnvironment();
	MoveWeatherToLayers(sti(sNewExecuteLayer), sti(sNewRealizeLayer));
	if (bSeaActive && !bAbordageStarted && IsEntity(&Sea))
	{
		aref currentWeather = GetCurrentWeather();
		doShipLightChange(currentWeather);
	}
}

void Whr_RefreshClockDisplay()
{
    if (IsEntity(&BattleInterface))
        BattleInterface.textinfo.Date.text = XI_convertString("Date:") + GetQuestBookData();
    if (IsEntity(&objLandInterface)) RefreshLandTime();
}

void Whr_LoadNextWeather(int nPlus)
{
	if (!isEntity(&Weather)) { return; }
	//WeatherInit();  //слишком много инитов

	iCurWeatherHour = MakeInt(GetHour());
	iCurWeatherNum = iCurWeatherNum + nPlus;

	if (iCurWeatherNum < 0)
	{
		iCurWeatherNum = iTotalNumWeathers - 1;
	}
	if (iCurWeatherNum >= iTotalNumWeathers)
	{
		iCurWeatherNum = 0;
	}

	if (CheckAttribute(&Weathers[iCurWeatherNum], "Skip")) 
	{ 
		if (sti(Weathers[iCurWeatherNum].skip)) 
		{ 
			Whr_LoadNextWeather(nPlus);
			return;
		}
	}
	Log_TestInfo("ПОГОДА: " + Weathers[iCurWeatherNum].id + " ОСВЕЩЕНИЕ: " + Weathers[iCurWeatherNum].Lighting);
	Log_TestInfo("Sun: HeightAngle: " + Weathers[iCurWeatherNum].Sun.HeightAngle);

	iNextWeatherNum = -1;
	int toggledWeather = iCurWeatherNum;
	bool toggledIsStorm = Whr_GetLong(&Weathers[toggledWeather], "Storm") != 0;
	if (!toggledIsStorm && CheckAttribute(&Weathers[toggledWeather], "Hour.Min")) {
		iCurWeatherHour = sti(Weathers[toggledWeather].Hour.Min);
		SetCurrentTime(iCurWeatherHour, 0);
	}
	bool liveSeaSmooth = bSeaActive && !bAbordageStarted && IsEntity(&Sea);
	if (toggledIsStorm && toggledWeather >= 0 && toggledWeather < MAX_WEATHERS) {
		iNextWeatherNum = toggledWeather;
		float toggledRain = Whr_GetFloat(&Weathers[toggledWeather], "Rain.NumDrops") / 5000.0;
		if (toggledRain < 0.75) toggledRain = 0.85;
		float toggledWind = Whr_GetFloat(&Weathers[toggledWeather], "Wind.Speed");
		if (toggledWind < 24.0) toggledWind = 25.0;
		float toggledDuration = -1.0;
		if (liveSeaSmooth) toggledDuration = 300.0;
		Whr_RequestWeather(toggledRain, 1.0, toggledWind, toggledDuration, Whr_GetLong(&Weathers[toggledWeather], "Tornado"), true);
	} else {
		// Release any locked storm/rain preset when stepping back to a normal hour.
		SendMessage(&Weather, "l", 1464336390);
		WhrStopWeatherTornado();
		if (liveSeaSmooth) {
			float stepHours = 1.0;
			if (nPlus < 0) stepHours = -1.0;
			SendMessage(&Weather, "lf", 1464336392, stepHours);
		}
	}
	if (liveSeaSmooth) {
		aref aLiveWeather = GetCurrentWeather();
		sLightingPath = Whr_GetString(aLiveWeather, "Lighting");
		sLmLightingPath = Whr_GetString(aLiveWeather, "LightingLm");
		sInsideBack = Whr_GetString(aLiveWeather, "InsideBack");
		if (toggledIsStorm) {
			bStorm = true;
			bWeatherIsStorm = true;
			bCurWeatherStorm = true;
		}
		Weather.Time.time = GetTime();
		if (IsEntity(&Sky)) {
			Sky.TimeUpdate = GetTime();
		}
		Whr_ApplySkyTint(GetTime());
		Whr_UpdateSunAppearance(iCurWeatherNum, -1, false);
		Whr_UpdateWeatherHour();
		Whr_RefreshClockDisplay();
		doShipLightChange(aLiveWeather);
		iNextWeatherNum = -1;
		return;
	}
	CreateWeatherEnvironment();
	MoveWeatherToLayers(sti(sNewExecuteLayer), sti(sNewRealizeLayer));

	aref	aCurWeather = GetCurrentWeather();
	Weather.Time.time = GetTime();
	Whr_RefreshClockDisplay();
	Whr_ApplySkyTint(GetTime());
	Whr_RefreshAppearance();
	if (bSeaActive && !bAbordageStarted && IsEntity(&Sea)) {
		doShipLightChange(aCurWeather);
	}
}

float Whr_BlendFloat(float fBlend, float f1, float f2)
{
	float f = f1 + fBlend * (f2-f1);
	return f;
}

int Whr_BlendLong(float fBlend, int i1, int i2)
{
	int i = makeint(i1 + fBlend * (i2-i1));
	return i;
}

int Whr_BlendColor(float fBlend, int col1, int col2)
{
	int a1 = shr(and(col1,4278190080), 24); // get alpha 1
	int a2 = shr(and(col2,4278190080), 24); // get alpha 2
	int r1 = shr(and(col1,16711680), 16); // get red color 1
	int r2 = shr(and(col2,16711680), 16); // get red color 2

	int g1 = shr(and(col1,65280), 8); // get green color 1
	int g2 = shr(and(col2,65280), 8); // get green color 2

	int b1 = and(col1,255); // get blue color 1
	int b2 = and(col2,255); // get blue color 2

	int r = r1 + MakeInt(fBlend * (r2-r1));
	int g = g1 + MakeInt(fBlend * (g2-g1));
	int b = b1 + MakeInt(fBlend * (b2-b1));
	int a = a1 + MakeInt(fBlend * (a2-a1));

	return argb(0,r,g,b);
}

void Whr_TimeUpdate()
{

    float fTime=GetEventData();
    int oldHour=sti(Environment.date.hour);
    int hour=MakeInt(fTime);
    Environment.time=fTime;
    Environment.date.hour=hour;
    Environment.date.min=MakeInt((fTime-hour)*60);
    Environment.date.sec=MakeInt(((fTime-hour)*60-sti(Environment.date.min))*60);
    worldMap.date.hour=hour; worldMap.date.min=Environment.date.min;
    if (hour<oldHour) { AddDataToCurrent(0,0,1); Weather.Time.time=GetTime(); }
    Whr_RefreshClockDisplay();
    if (hour!=oldHour) {
        iCurWeatherNum=FindWeatherByHour(hour);
        if (iCurWeatherNum<0) iCurWeatherNum=0;
        Whr_UpdateWeatherHour();
    }
    // Calendar and asset animation only. No weather target, rain or wind writes.
    Sky.TimeUpdate=fTime;
    Whr_ApplySkyTint(fTime);
    Whr_UpdateSunAppearance(iCurWeatherNum, -1, false);

}

#event_handler("eChangeDayNight", "eChangeDayNight");

void Whr_UpdateWeatherHour()
{
	bool bOldIsDay = Whr_IsDay();
	bool oldLights = bWeatherIsLight;

	bWeatherIsLight = Whr_GetLong(&Weathers[iCurWeatherNum],"Lights");
	bWeatherIsNight = Whr_GetLong(&Weathers[iCurWeatherNum],"Night");
	WhrAppearanceRetries = 0;
	Whr_RefreshAppearance();

	
	aref aCurWeather = GetCurrentWeather();
	aref aStars;
	makearef(aStars, aCurWeather.Stars);
	FillStars(aStars);
	Astronomy.isDone = true;
	Astronomy.TimeUpdate = 1;

	if( Whr_IsDay() != bOldIsDay )
	{ // меняем источники освещения
		Whr_ChangeDayNight();
		Whr_RefreshSoundWeather(Whr_IsRain(), Whr_IsStorm());
		Event("eChangeDayNight");
 	}
 	if (bSeaActive && !bAbordageStarted)
	{
	    bool isSeaEnt = false;
	    if (IsEntity(&Sea))
            isSeaEnt = true;
        Whr_WindChange();
        // Native profiles follow wind continuously; refresh moving island limits.
        if (isSeaEnt) {
            WhrUpdateNativeSeaCap();
            WhrBindNativeSeaProfiles();
        }
        if(oldLights != bWeatherIsLight && isSeaEnt) {
            doShipLightChange(aCurWeather);
        }
 	}
}

// Prepare every resident consumer before publishing either path. An unreadable
// palette retains the previous appearance across the entire resident scene.
bool Whr_RefreshAppearance()
{
    aref appearanceWeather = GetCurrentWeather();
    string path = Whr_GetString(appearanceWeather, "Lighting");
    bool appearanceDay = Whr_IsDay();
    bool ready = true;
    int prepared;
    int locationIndex = FindLoadedLocation();
    if (IsEntity(&Island))
    {
        prepared = SendMessage(&Island, "lsl", MSG_MODEL_PREPARE_ENVIRONMENT_LIGHTING, path, appearanceDay);
        if (!prepared) ready = false;
    }
    if (IsEntity(&IslandReflModel))
    {
        prepared = SendMessage(&IslandReflModel, "lsl", MSG_MODEL_PREPARE_ENVIRONMENT_LIGHTING, path, appearanceDay);
        if (!prepared) ready = false;
    }
    for (int appearanceIndex = 0; appearanceIndex < MAX_ISLANDS; appearanceIndex++)
    {
        if (IsEntity(&SeaIslandReflections[appearanceIndex]))
        {
            prepared = SendMessage(&SeaIslandReflections[appearanceIndex], "lsl", MSG_MODEL_PREPARE_ENVIRONMENT_LIGHTING, path, appearanceDay);
            if (!prepared) ready = false;
        }
    }
    if (locationIndex >= 0)
    {
        prepared = SendMessage(&Locations[locationIndex], "lsl", MSG_MODEL_PREPARE_ENVIRONMENT_LIGHTING, path, appearanceDay);
        if (!prepared) ready = false;
    }
    int action = MSG_MODEL_CANCEL_ENVIRONMENT_LIGHTING;
    if (ready) action = MSG_MODEL_COMMIT_ENVIRONMENT_LIGHTING;
    if (IsEntity(&Island)) SendMessage(&Island, "l", action);
    if (IsEntity(&IslandReflModel)) SendMessage(&IslandReflModel, "l", action);
    for (appearanceIndex = 0; appearanceIndex < MAX_ISLANDS; appearanceIndex++)
        if (IsEntity(&SeaIslandReflections[appearanceIndex])) SendMessage(&SeaIslandReflections[appearanceIndex], "l", action);
    if (locationIndex >= 0) SendMessage(&Locations[locationIndex], "l", action);
    if (ready)
    {
        sLightingPath = path;
        sLmLightingPath = Whr_GetString(appearanceWeather, "LightingLm");
        WhrAppearanceRetries = 0;
    }
    else if (WhrAppearanceRetries < 5)
    {
        WhrAppearanceRetries++;
        PostEvent("WhrAppearanceRetry", 1000);
    }
    return ready;
}

void Whr_RetryAppearance()
{
    Whr_RefreshAppearance();
}

void doShipLightChange(ref aCurWeather)
{
    int j, iCharIdx;

    ref rChar;
    Sea.Lights = aCurWeather.Lights;
    for(j = 0; j < iNumShips; j++)
	{
        iCharIdx = Ships[j];
        if (iCharIdx < 0 || iCharIdx >= TOTAL_CHARACTERS) continue;
        rChar = GetCharacter(Ships[j]);
        // Ship_SetLightsOff clears only Lights. Don't undo a captain's
        // blackout when rebuilding the same night or loading a scene.
        if (!CheckAttribute(rChar, "Ship.LanternOverride") && sti(Sea.Lights) && CheckAttribute(rChar, "Ship.Lights") && CheckAttribute(rChar, "Ship.Flares"))
        {
            if (!sti(rChar.Ship.Lights) && sti(rChar.Ship.Flares)) continue;
        }
        Ship_SetLightsAndFlares(rChar);
        SendMessage(rChar, "ll", MSG_SHIP_LIGHTSRESET, sti(rChar.Ship.Lights));
    }
}

void Whr_ChangeDayNight()
{
	int loadLocationIndex = FindLoadedLocation();
	if( loadLocationIndex >= 0 )
	{
		LocationSetLights(&Locations[loadLocationIndex]);
		if( Whr_IsDay() )
		{
			SendMessage( &Locations[loadLocationIndex], "ls", MSG_LOCATION_EX_MSG, "DelFlys" );
		}
	}
}

int FindWeatherByHour(int nHour)
{
	for (int n=0; n<MAX_WEATHERS; n++)
	{
		if (!CheckAttribute(&Weathers[n], "hour")) {continue;}
		if (CheckAttribute(&Weathers[n], "skip") && sti(Weathers[n].skip)==true) {continue;}
		if (CheckAttribute(&Weathers[n], "Storm") && sti(Weathers[n].Storm)==true) {continue;}

		if( sti(Weathers[n].hour.min) == nHour ) {return n;}
	}
	return -1;
}

int FindBlendWeather(int iWeatherNum)
{
	// чтоб вырубить return -1;
	if( iWeatherNum<0 || iWeatherNum>=MAX_WEATHERS ) {return -1;}

	if( !CheckAttribute(&Weathers[iWeatherNum], "hour") ) {return -1;}
	if( CheckAttribute(&Weathers[iWeatherNum],"Storm") && sti(Weathers[iWeatherNum].Storm)==true ) {return -1;}
	if( CheckAttribute(&Weathers[iWeatherNum],"skip") && sti(Weathers[iWeatherNum].skip)==true ) {return -1;}

	int nBlendWeatherHour = sti(Weathers[iWeatherNum].hour.min) + 1;
	if( nBlendWeatherHour>=24 ) {nBlendWeatherHour = 0;}

	return FindWeatherByHour(nBlendWeatherHour);
}

void CreateWeather(int sExecuteLayer, int sRealizeLayer)
{
	CreateWeatherEnvironment();
	MoveWeatherToLayers(sExecuteLayer, sRealizeLayer);
}

void DeleteWeather()
{
	DeleteWeatherEnvironment();
}

void MoveWeatherToLayers(int sExecuteLayer, int sRealizeLayer)
{
	LayerDelObject(EXECUTE,&Weather);
	LayerDelObject(REALIZE,&Weather);
	LayerDelObject(SEA_EXECUTE,&Weather);
	LayerDelObject(SEA_REALIZE,&Weather);

	sNewExecuteLayer = sExecuteLayer;
	sNewRealizeLayer = sRealizeLayer;

	LayerAddObject(sExecuteLayer,&Weather,1000000);
	LayerAddObject(sRealizeLayer,&Weather,65530);

	MoveRainToLayers(sExecuteLayer, sRealizeLayer);
	MoveLightningToLayers(sExecuteLayer, sRealizeLayer);
	MoveSkyToLayers(sExecuteLayer, sRealizeLayer);
	MoveSunGlowToLayers(sExecuteLayer, sRealizeLayer);
	MoveAstronomyToLayers(sExecuteLayer, sRealizeLayer);
}

float Whr_GetFogDensity() { return Whr_NativeValue(4); }

// Atlas island bodies and their mirrored models must see the same atmosphere.
// The retired Weather.Fog.IslandDensity script attribute is not populated by
// native weather; older saves may still carry an unrelated value.
float Whr_GetIslandHaze()
{
    if (isEntity(&Weather)) return Whr_GetFogDensity();
    int preset = iCurWeatherNum;
    if (preset < 0 || preset >= MAX_WEATHERS) preset = FindWeatherByHour(MakeInt(GetTime()));
    if (preset >= 0 && CheckAttribute(&Weathers[preset], "Fog.IslandDensity"))
        return stf(Weathers[preset].Fog.IslandDensity);
    return 0.0;
}


float Whr_GetWindAngle() { return Whr_NativeValue(0); }

float Whr_GetWindSpeed() { return Whr_NativeValue(1); }

ref Whr_GetShadowDensity()
{
	aref	aCurWeather = GetCurrentWeather();

	iShadowDensity[0] = argb(255,96,96,96);
	iShadowDensity[1] = argb(255,96,96,64);

	if (bWeatherLoaded)
	{
		iShadowDensity[0] = Whr_GetColor(aCurWeather,"Shadow.Density.Head");
		iShadowDensity[1] = Whr_GetColor(aCurWeather,"Shadow.Density.Foot");
	}
	
	return &iShadowDensity;
}

string	Whr_GetCurrentFog() { return sCurrentFog; }

string	Whr_GetInsideBack() { return sInsideBack; }
string	GetLightingPath()	
{
/*navy -->
	if (CheckAttribute(&WeatherParams, "Rain") && sti(WeatherParams.Rain))
	{
		return Whr_GetRainyLightningPath();
	}
navy <--*/
	return sLightingPath; 
}
string	GetLmLightingPath() 
{ 
/*navy -->
	if (CheckAttribute(&WeatherParams, "Rain") && sti(WeatherParams.Rain))
	{
		return "storm";
	}
navy <--*/
	return sLmLightingPath; 
}

bool	Whr_IsDay() { return !bWeatherIsNight; }
bool	Whr_IsNight() { return bWeatherIsNight; }
bool	Whr_IsLight() { return bWeatherIsLight; }
bool	Whr_IsRain() { return Whr_NativeValue(2)>0.03; }
bool	Whr_IsStorm() { return Whr_NativeValue(3)>0.5; }

int FindWeather(string sWeatherID)
{
	for (int i=0;i<MAX_WEATHERS;i++)
	{
		if (!CheckAttribute(&Weathers[i], "id")) 
		{ 
			continue; 
		}
		if(Weathers[i].id == sWeatherID)
		{
			return i;
		}
	}
	return -1;
}

void Whr_RefreshSoundWeather(bool rain, bool storm)
{
    // No gameplay ambience belongs to menu/transition or world-map weather.
    if ((!bSeaActive && !bLandInterfaceStart) || IsEntity(&worldMap)) return;
    Sound_RefreshWeatherScheme(rain && Whr_isRainEnable(), Whr_IsNight(), storm);
}

string Whr_GetRainyLightningPath()
{
	//trace("__GET__COL__");
	return "storm1";
}
//navy <--

// boal -->
void Whr_WindChange()
{
    // Existing callers now refresh their consumer snapshot, never generate wind.
    fWeatherAngle=Whr_GetWindAngle(); fWeatherSpeed=Whr_GetWindSpeed();
}

bool Whr_isRainEnable()
{
	int locationIndex=FindLocation(pchar.location);
	if (locationIndex>=0) {
		ref location=&Locations[locationIndex];
		if (CheckAttribute(location,"environment.weather.rain") && !sti(location.environment.weather.rain)) return false;
		if (CheckAttribute(location,"lockWeather") && location.lockWeather=="Inside") return false;
		if (CheckAttribute(location,"type")) {
			if (location.type=="residence" || location.type=="tavern" || location.type=="house" || location.type=="shop" || location.type=="shipyard" || location.type=="church" || location.type=="cave") return false;
		}
	}
	return true;
}
// boal <--
float Whr_NativeValue(int field)
{
    float value=0.0;
    if (isEntity(&Weather)) SendMessage(&Weather,"lle",1464336386,field,&value);
    return value;
}
void Whr_RequestWeather(float rain, float storm, float wind, float seconds, bool tornado, bool locked)
{
    if (!tornado) WhrStopWeatherTornado();
    if (isEntity(&Weather)) SendMessage(&Weather,"lffffll",1464336387,rain,storm,wind,seconds,tornado,locked);
}
void Whr_RequestWeatherPreset(int index)
{
    float rain=Whr_GetFloat(&Weathers[index],"Rain.NumDrops")/5000.0;
    float storm=0.0;
    float wind=Whr_GetFloat(&Weathers[index],"Wind.Speed");
    if (Whr_GetLong(&Weathers[index],"Storm")) {
        storm=1.0;
        if (wind < 24.0) wind = 25.0;
    }
    Whr_RequestWeather(rain,storm,wind,-1.0,Whr_GetLong(&Weathers[index],"Tornado"),true);
}
#event_handler("NativeWeatherChanged","Whr_NativeChanged");
void Whr_NativeChanged()
{
    bool rain=GetEventData();
    bool storm=GetEventData();
    if (!storm && bWeatherIsStorm) WhrStopWeatherTornado();
    bWeatherIsRain=rain; bWeatherIsStorm=storm; bCurWeatherStorm=storm;
    if (bSeaActive) {
        bStorm=storm;
        if (isEntity(&Sea)) WhrUpdateNativeSeaCap();
    }
    Whr_RefreshSoundWeather(rain, storm);
}

void Whr_BindMapWeather()
{
    if (isEntity(&Weather)) SendMessage(&Weather,"l",1464336389);
    if (!isEntity(&Weather)) CreateEntity(&Weather,"Weather");
    if (!CheckAttribute(&WeatherParams,"NativeState")) WeatherParams.NativeState.version=0;
    Whr_BindSolarPalette();
    aref savedWeather; makearef(savedWeather,WeatherParams.NativeState);
    Whr_BindNativeState(savedWeather);
    // A location's quest lock ends when leaving it for the global map.
    SendMessage(&Weather,"l",1464336390);
    SendMessage(&Weather,"ll",1464336388,false);
    Weather.Time.speed=0.0;
    LayerAddObject(EXECUTE,&Weather,1000000);
}

void Whr_GetMapPosition(ref position)
{
    position.x=0.0; position.z=0.0;
    if (CheckAttribute(&worldMap,"playerShipX")) position.x=stf(worldMap.playerShipX);
    if (CheckAttribute(&worldMap,"playerShipZ")) position.z=stf(worldMap.playerShipZ);
    if (bSeaActive && !isEntity(&worldMap) && CheckAttribute(&worldMap,"zeroX") &&
        CheckAttribute(&worldMap,"zeroZ") && CheckAttribute(pchar,"Ship.Pos.x") && CheckAttribute(pchar,"Ship.Pos.z")) {
        float scale=wdmMapToSeaScale();
        position.x=stf(worldMap.zeroX)+stf(pchar.Ship.Pos.x)/scale;
        position.z=stf(worldMap.zeroZ)+stf(pchar.Ship.Pos.z)/scale;
    }
    if (bSeaActive || isEntity(&worldMap)) return;
    // Land scenes sample their chart location, not the last offshore ship pose.
    string islandId=pchar.location;
    string chartLocation=pchar.location;
    int locationIndex=FindLocation(pchar.location);
    if (locationIndex>=0) {
        ref location=&Locations[locationIndex];
        if (CheckAttribute(location,"islandId")) islandId=location.islandId;
        if (CheckAttribute(location,"townsack")) chartLocation=location.townsack+"_town";
    }
    islandId=GetIslandByArealName(islandId);
    if (!CheckAttribute(&worldMap,"islands."+islandId)) return;
    aref chart; makearef(chart,worldMap.islands.(islandId));
    if (CheckAttribute(chart,pchar.location+".position")) chartLocation=pchar.location;
    if (CheckAttribute(chart,chartLocation+".position.x") && CheckAttribute(chart,chartLocation+".position.z")) {
        position.x=stf(chart.(chartLocation).position.x);
        position.z=stf(chart.(chartLocation).position.z);
    } else if (CheckAttribute(chart,"position.x") && CheckAttribute(chart,"position.z")) {
        position.x=stf(chart.position.x); position.z=stf(chart.position.z);
    }
}

void Whr_BindNativeState(aref savedWeather)
{
    object position; Whr_GetMapPosition(&position);
    SendMessage(&Weather,"lalllfff",1464336385,savedWeather,GetDataMonth(),GetDataYear(),GetDataDay(),GetTime(),stf(position.x),stf(position.z));
}

void Whr_UpdateWeatherPosition()
{
    if (!isEntity(&Weather)) return;
    object position; Whr_GetMapPosition(&position);
    SendMessage(&Weather,"lff",1464336391,stf(position.x),stf(position.z));
    if (bSeaActive && !bAbordageStarted && isEntity(&Sea)) WhrUpdateNativeSeaCap();
}

// Clear tropical nights retain black silhouettes and warm local lanterns.
// Add skylight only to fog and ambient; the sun, storms, interiors and authored
// daytime colours are not globally exposed. Native WEATHER blends the knots.
float Whr_NightFill(int hour)
{
    if (hour >= 23 || hour <= 4) return 1.0;
    switch (hour) {
        case 5: return 0.84; break;
        case 6: return 0.46; break;
        case 7: return 0.14; break;
        case 19: return 0.08; break;
        case 20: return 0.42; break;
        case 21: return 0.83; break;
        case 22: return 1.0; break;
    }
    return 0.0;
}

int Whr_AddSkylight(int color, float weight, int red, int green, int blue)
{
    if (weight <= 0.0) return color;
    int r = and(shr(color,16),255);
    int g = and(shr(color,8),255);
    int b = and(color,255);
    return argb(0, r + MakeInt((255-r) * weight * red / 255.0),
                   g + MakeInt((255-g) * weight * green / 255.0),
                   b + MakeInt((255-b) * weight * blue / 255.0));
}

void Whr_BindSolarPalette()
{
    // Native WEATHER blends the shipped hourly and storm colors with one parcel.
    bool seaNightFill = bSeaActive && !bAbordageStarted && !bCabinStarted && sunIsShine;
    for (int hour=0;hour<24;hour++) {
        int index=FindWeatherByHour(hour);
        if (index<0) index=0;
        string key="h"+hour;
        float fill = 0.0;
        if (seaNightFill) fill = Whr_NightFill(hour);
        WeatherParams.NativeState.palette.(key).fog=Whr_AddSkylight(Whr_GetColor(&Weathers[index],"Fog.Color"), fill, 11, 24, 39);
        WeatherParams.NativeState.palette.(key).ambient=Whr_AddSkylight(Whr_GetColor(&Weathers[index],"Sun.Ambient"), fill, 8, 24, 45);
        WeatherParams.NativeState.palette.(key).sun=Whr_GetColor(&Weathers[index],"Sun.Color");
    }
    for (int stormIndex=0;stormIndex<4;stormIndex++) {
        int stormPreset=FindWeather("Storm0"+(stormIndex+1));
        string stormKey="storm"+stormIndex;
        if (stormPreset<0) {
            DeleteAttribute(&WeatherParams,"NativeState.palette."+stormKey);
            continue;
        }
        WeatherParams.NativeState.palette.(stormKey).fog=Whr_GetColor(&Weathers[stormPreset],"Fog.Color");
        WeatherParams.NativeState.palette.(stormKey).ambient=Whr_GetColor(&Weathers[stormPreset],"Sun.Ambient");
        WeatherParams.NativeState.palette.(stormKey).sun=Whr_GetColor(&Weathers[stormPreset],"Sun.Color");
    }
}
