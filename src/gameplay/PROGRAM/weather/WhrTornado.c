object Tornado;
void WhrDeleteTornadoEnvironment()
{
    if (isEntity(&Tornado)) DeleteClass(&Tornado);
    DeleteAttribute(&Tornado,"");
}
void WhrStopWeatherTornado()
{
    if (CheckAttribute(&Tornado,"WeatherOwned")) WhrDeleteTornadoEnvironment();
}
void WhrCreateTornadoEnvironment()
{
    // Creation is requested by native meteorology, not by an hourly preset.
}
#event_handler("NativeWeatherTornado","Whr_NativeTornado");
void Whr_NativeTornado()
{
    float seconds=GetEventData();
    if (!bSeaActive || bAbordageStarted) return;
    if (isEntity(&Tornado)) return;
    Tornado.WeatherOwned = 1;
    Tornado.x=10000.0; Tornado.z=10000.0;
    CreateEntity(&Tornado,"Tornado");
    SendMessage(&Tornado,"f",seconds);
    LayerAddObject(SEA_EXECUTE,&Tornado,65535); LayerAddObject(SEA_REALIZE,&Tornado,65535);
}

bool Whr_DebugTornado()
{
    if (!bSeaActive || bAbordageStarted || !isEntity(&Sea) || isEntity(&worldMap)) return false;
    // Do not replace a real weather tornado or stack overlapping previews.
    if (isEntity(&Tornado))
    {
        Log_Info("Торнадо уже активно.");
        return false;
    }
    if (!CheckAttribute(pchar,"Ship.Pos.x") || !CheckAttribute(pchar,"Ship.Pos.z") ||
        !CheckAttribute(pchar,"Ship.Ang.y")) return false;
    DeleteAttribute(&Tornado,"WeatherOwned");
    Tornado.Preview = 1;
    Tornado.PreviewX = stf(pchar.Ship.Pos.x) + 850.0 * sin(stf(pchar.Ship.Ang.y));
    Tornado.PreviewZ = stf(pchar.Ship.Pos.z) + 850.0 * cos(stf(pchar.Ship.Ang.y));
    CreateEntity(&Tornado,"Tornado");
    if (!isEntity(&Tornado)) { DeleteAttribute(&Tornado,""); return false; }
    // Existing environment layers own normal expiry and cleanup.
    DeleteAttribute(&Tornado,"Preview");
    DeleteAttribute(&Tornado,"PreviewX");
    DeleteAttribute(&Tornado,"PreviewZ");
    SendMessage(&Tornado,"f",30.0);
    LayerAddObject(SEA_EXECUTE,&Tornado,65535);
    LayerAddObject(SEA_REALIZE,&Tornado,65535);
    return true;
}
