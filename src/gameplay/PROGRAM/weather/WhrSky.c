#event_handler("frame", "UpdateSky");

object Sky;

float fPrevCameraAX = 0;

void WhrDeleteSkyEnvironment()
{
	if(isEntity(&Sky))
	{
		DeleteClass(&Sky);
	}
	
	DeleteAttribute(&Sky, "");
}

void WhrCreateSkyEnvironment()
{
	aref aCurWeather = GetCurrentWeather();
	aref aSky;
	makearef(aSky, aCurWeather.Sky);

	DeleteAttribute(&Sky, "")
	if(!isEntity(&Sky))
	{
		CreateEntity(&Sky, "Sky");
		if(bSeaActive)
		{
			LayerAddObject(SEA_REFLECTION,&Sky,1);
		}
        else
		{
			LayerAddObject(SEA_REFLECTION,&Sky,11);
		}
	}

	FillSkyDir(&Sky);
	//Sky.Dir = Whr_GetString(aSky, "Dir");

	Sky.Color = Whr_GetColor(aSky, "Color");
	Sky.RotateSpeed = Whr_GetFloat(aSky, "Rotate"); // Warship 02.06.09 - ротация неба ниже
	Sky.Angle = Whr_GetFloat(aSky, "Angle");
	Sky.Size = Whr_GetFloat(aSky, "Size");
	Sky.FogHeight = Whr_GetFloat(aCurWeather, "Fog.Height");
	
	  if(bSeaActive) 
	{
        Sky.Size = Whr_GetFloat(aSky, "Size");
        Sky.techSky = "Sky";
        Sky.techSkyBlend = "SkyBlend";
        Sky.techskyAlpha = "skyblend_alpha";
        Sky.techSkyFog = "SkyFog";
	}
	/* else
	{
         Sky.Size = 2048; 
	    Sky.techSky = "SkyLand";
        Sky.techSkyBlend = "SkyBlendLand";
        Sky.techskyAlpha = "skyblend_alphaLand";
        Sky.techSkyFog = "SkyFogLand";
	}  //// *//////======>> Hirurg39 убрал прозрачную текстуру в небе при торнадо на суше

	Sky.isDone = "";
    Whr_ApplySkyTint(GetTime());
}

// Warship 02.06.09 - апдейт параметров неба (например, скорость ротации в зависимости от силы ветра)
void UpdateSky()
{
    if (!isEntity(&Sky) || !isEntity(&Weather)) return;
    float timeScale = 1.0 + TimeScaleCounter * 0.25;
    if (timeScale <= 2.0) timeScale = 1.0;
    else timeScale = timeScale * 0.5;

    // The engine rotates the panorama continuously. Sub-pixel wind changes
    // need not dispatch a script attribute notification to the native entity.
    float speed = Whr_GetWindSpeed() / (4000.0 * timeScale);
    if (!CheckAttribute(&Sky, "RotateSpeed") || abs(speed - stf(Sky.RotateSpeed)) > 0.000001)
        Sky.RotateSpeed = speed;
}

// The calendar sends this very clock at five-game-minute intervals. Re-evaluating
// the same preset and packed tint on each rendered frame gave no new colour.
void Whr_ApplySkyTint(float clockHour)
{
    if (!isEntity(&Sky) || iCurWeatherNum < 0) return;
    aref currentWeather = GetCurrentWeather();
    int color = Whr_GetColor(currentWeather, "Sky.Color");
    int nextWeather = FindBlendWeather(iCurWeatherNum);
    if (nextWeather >= 0)
        color = Whr_BlendColor(clockHour - MakeInt(clockHour), color,
                               Whr_GetColor(&Weathers[nextWeather], "Sky.Color"));
    Sky.Color = color;
}

void FillSkyDir(aref aSky)
{
	int i;
	string satr;
	aref aCurWeather = GetCurrentWeather();
	string sDir;

	DeleteAttribute(aSky,"Dir");
	// Native WEATHER still owns time. Authored panoramas must retain the
	// original full-day blend even when no script weather blend is active.
	{
		for (i=0;i<MAX_WEATHERS;i++)
		{
			if (!CheckAttribute(&Weathers[i], "Hour")) {continue;}
			if (CheckAttribute(&Weathers[i], "Skip") && sti(Weathers[i].Skip)==true) {continue;}
			if (CheckAttribute(&Weathers[i], "Storm")&& sti(Weathers[i].Storm)==true) {continue;}

			satr = "d" + sti(Weathers[i].Hour.Min);
			if( satr=="d24" ) {continue;}
			
			sDir = Weathers[i].Sky.Dir;
			// Rain.ThisDay belongs to the retired script forecast. Replacing
			// night slots with its single daytime storm image breaks the clock.
			aSky.Dir.(satr) = sDir;
		}
		aSky.Dir = GetTime();
	}
}

void MoveSkyToLayers(int sExecuteLayer, int sRealizeLayer)
{
	LayerDelObject(EXECUTE,&Sky);
	LayerDelObject(REALIZE,&Sky);
	LayerDelObject(SEA_EXECUTE,&Sky);
	LayerDelObject(SEA_REALIZE,&Sky);
	
    LayerAddObject(sExecuteLayer,&Sky,2);
    LayerAddObject(sRealizeLayer,&Sky,3);
}
