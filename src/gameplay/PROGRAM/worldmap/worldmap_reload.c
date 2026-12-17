

object wdmLoginToSea;
object wdm_fader;
bool wdmLockReload = false;

void wdmReloadToSea()
{
	//Если запрещена перегрузка, ничего не делаем
	if(wdmLockReload)
	{
		return;
	}
    // Preserve live NPC slots and ownership before the cold path empties them.
    if (WdmTryResidentSea()) return;
    string residentRejection = "unclassified";
    if (CheckAttribute(&wdmLoginToSea, "residentRejection")) residentRejection = wdmLoginToSea.residentRejection;
    string residentMissing = "";
    if (residentRejection == "scene-not-retained") residentMissing = Sea_ResidentMissingReason();
    if (Sea_ResidentSuspended()) Sea_ResidentDiscard();
	// расчёты ВМЛ -->
	EmptyAllFantomCharacter();
	PGG_DailyUpdate();
	Siege_DailyUpdate();//homo осады 05/11/06
	SaveCurrentQuestDateParam("WordMapEncounters_DailyUpdate"); //homo карта 25/03/07
	// расчёты <--
	
	wdmLockReload = true;
	//Обновим текст перегрузки
	SetReloadNextTipsImage();
	//Очищаем объект логина
	DeleteAttribute(&wdmLoginToSea, "");
	//Обновляем параметры
	worldMap.encounter.type = "";
	worldMap.playerShipUpdate = "";
	worldMap.info.updateinfo = "";
	//Добавляем группу игрока
	WdmAddPlayerGroup();
	//Добавляем энкоунтеры
	bool isShipEncounterType;
	isShipEncounterType = WdmAddEncountersData();
    GreatRecipe_MapAdmission(&wdmLoginToSea);
	//Отконектим все энкоунтеры от атрибутов и поставим в очередь удаления
	SendMessage(&worldMap, "l", MSG_WORLDMAP_CREATEENC_RELEASE);
	//Погодные эффекты
	WdmStormEncounter();
	//Удаляем атрибуты выделенных энкоунтеров
	worldMap.deleteUpdate = "";
	if (CheckAttribute(&worldMap, "directSail") && IsEntity(&SeaMapTransition) &&
		CheckAttribute(&SeaMapTransition, "seaOnly"))
	{
		// One retained sea frame owns both legs. The map is only the existing
		// descriptor/admission adapter; never start its reverse camera trip.
		WdmStartFade();
		ReloadProgressStart();
		Sea_DirectSailLogin(&wdmLoginToSea);
		ReloadProgressEnd();
		if (bSkipSeaLogin)
		{
			DeleteClass(&SeaMapTransition);
			DelEventHandler("Sea_MapTransitionDone", "Sea_MapTransitionDone");
			DeleteAttribute(&worldMap, "seaTransition");
			DeleteAttribute(&worldMap, "transitionReady");
			wdmLockReload = false;
			// The redirect owns its destination, controls and HUD.
		}
		return;
	}
	// The same native handoff owns both directions. Keep encounter admission
	// above this point, before the map is released.
	DeleteAttribute(&SeaMapTransition, "");
	SeaMapTransition.reverse = 1;
	SeaMapTransition.x = stf(worldMap.playerShipX);
	SeaMapTransition.y = 0.0;
	SeaMapTransition.z = stf(worldMap.playerShipZ);
	SeaMapTransition.mapYaw = 0.0;
	SeaMapTransition.shipHeading = stf(worldMap.playerShipAY);
	if (CheckAttribute(&worldMap, "wdmCameraAY")) SeaMapTransition.mapYaw = stf(worldMap.wdmCameraAY);
	CreateEntity(&SeaMapTransition, "SeaMapTransition");
	if (IsEntity(&SeaMapTransition))
	{
		Sea_TransitionTrace("cold-admission:" + residentRejection);
        if (residentMissing != "") Sea_TransitionTrace("resident-missing:" + residentMissing);
		SetEventHandler("Wdm_SeaTransitionCommit", "WdmSeaTransitionCommit", 0);
		SetEventHandler("Sea_MapTransitionDone", "Sea_MapTransitionDone", 0);
		return;
	}
	//Фейдер
	SetEventHandler("FaderEvent_StartFade", "WdmStartFade", 0);
	SetEventHandler("FaderEvent_EndFade", "WdmEndFade", 0);
	wdm_fader.thisWorldMapFader = "";
	CreateEntity(&wdm_fader, "fader");
	if(IsEntity(wdm_fader) == 0) Trace("Fader not created!!!");	
	float fadeOutTime = 0.5;
	SendMessage(&wdm_fader, "lfl", FADER_OUT, fadeOutTime, true);
	SendMessage(&wdm_fader, "l", FADER_STARTFRAME);
	//Установим картинку для фейдера
	string imageName = GetLoadingImage_Sea();
	if(isShipEncounterType)
	{
		imageName = "loading\battle_" + rand(2) + ".tga";
	}
	if(MakeInt(wdmLoginToSea.storm) != 0)
	{
		imageName = "loading\Storm.tga";
		/*if(MakeInt(wdmLoginToSea.tornado) != 0)
		{
			imageName = "loading\Twister.tga";
		}*/ // boal пусть будет одна
	}
	wdmLoginToSea.imageName = imageName;	
	//SendMessage(&wdm_fader, "ls", FADER_PICTURE0, "interfaces\card_desk.tga");
	SendMessage(&wdm_fader, "ls",FADER_PICTURE0, imageName);
}

void WdmStartFade()
{
	PauseAllSounds();
	//Delete EventHandler
	DelEventHandler("FaderEvent_StartFade", "WdmStartFade");
	//Delete entity
	worldMap.playerShipUpdate = "";
	if (IsEntity(&worldMap)) worldMap.deleteUpdate = "";
	DeleteClass(&worldMap);
	worldMap.isLoaded = "false";
	DeleteWmInterface();
    if (!Sea_ResidentSuspended()) SeaTraffic_Stop();
}

void WdmSeaTransitionCommit()
{
	DelEventHandler("Wdm_SeaTransitionCommit", "WdmSeaTransitionCommit");
	Sea_TransitionTrace("map-release:begin");
	WdmStartFade();
	Sea_TransitionTrace("map-release:end");
	WdmEndFade();
	Sea_TransitionTrace("sea-return:end");
}

void WdmEndFade()
{
	if (IsEntity(&SeaMapTransition) && CheckAttribute(&SeaMapTransition, "reverse"))
	{
		DelEventHandler("FaderEvent_EndFade", "WdmEndFade");
        bool resumed = false;
        if (CheckAttribute(&wdmLoginToSea, "residentResume")) resumed = Sea_ResidentResume(&wdmLoginToSea);
        if (!resumed)
        {
            Sea_TransitionTrace("cold-sea-login:begin");
            if (Sea_ResidentSuspended()) DeleteSeaEnvironment();
		    ReloadProgressStart();
		    Sea_DirectSailLogin(&wdmLoginToSea);
		    ReloadProgressEnd();
            Sea_TransitionTrace("cold-sea-login:end");
        }
		if (bSkipSeaLogin || !bSeaActive)
		{
			DeleteClass(&SeaMapTransition);
			DelEventHandler("Sea_MapTransitionDone", "Sea_MapTransitionDone");
			wdmLockReload = false;
			// A quest redirect owns its resulting scene, controls and HUD.
		}
		return;
	}
	int a = GetEventData();
	aref reload_fader = GetEventData();
	//Delete EventHandler
	DelEventHandler("FaderEvent_EndFade", "WdmEndFade");
	//Switch to sea
	ReloadProgressStart();	
	Sea_DirectSailLogin(&wdmLoginToSea);
	LayerAddObject(SEA_REALIZE, &reload_fader, -1);
	ReloadProgressEnd();
}

bool WdmRejectResidentSea(string reason)
{
    wdmLoginToSea.residentRejection = reason;
    return false;
}

bool WdmTryResidentSea()
{
    if (!Sea_ResidentSuspended()) return WdmRejectResidentSea("scene-not-retained");
    if (!IsEntity(&worldMap)) return WdmRejectResidentSea("map-inactive");
    worldMap.playerShipUpdate = "";
    // Descriptors are admitted into the retained scene by the same importer
    // as a cold login. Selection/weather alone must not tear that scene down.
    DeleteAttribute(&wdmLoginToSea, "");
    wdmLoginToSea.residentResume = 1;
    WdmAddPlayerGroup();
    PGG_DailyUpdate();
    Siege_DailyUpdate();
    SaveCurrentQuestDateParam("WordMapEncounters_DailyUpdate");
    wdmLockReload = true;
    DeleteAttribute(&SeaMapTransition, "");
    SeaMapTransition.reverse = 1;
    SeaMapTransition.x = stf(worldMap.playerShipX);
    SeaMapTransition.y = 0.0;
    SeaMapTransition.z = stf(worldMap.playerShipZ);
    SeaMapTransition.shipHeading = stf(worldMap.playerShipAY);
    if (CheckAttribute(&worldMap, "wdmCameraAY")) SeaMapTransition.mapYaw = stf(worldMap.wdmCameraAY);
    CreateEntity(&SeaMapTransition, "SeaMapTransition");
    if (!IsEntity(&SeaMapTransition))
    {
        wdmLockReload = false;
        DeleteAttribute(&wdmLoginToSea, "residentResume");
        return WdmRejectResidentSea("transition-create-failed");
    }
    WdmAddEncountersData();
    GreatRecipe_MapAdmission(&wdmLoginToSea);
    WdmStormEncounter();
    SendMessage(&worldMap, "l", MSG_WORLDMAP_CREATEENC_RELEASE);
    SetEventHandler("Wdm_SeaTransitionCommit", "WdmSeaTransitionCommit", 0);
    SetEventHandler("Sea_MapTransitionDone", "Sea_MapTransitionDone", 0);
    return true;
}

void QuitFromWorldMap()
{
	//Fade out
	SetEventHandler("FaderEvent_StartFade", "WdmStartFade", 0);
	SetEventHandler("FaderEvent_EndFade", "WdmEndFadeA", 0);
	wdm_fader.thisWorldMapFader = "";
	CreateEntity(&wdm_fader, "fader");
	if(IsEntity(wdm_fader) == 0) Trace("Fader not created!!!");	
	float fadeOutTime = 0.5;
	SendMessage(&wdm_fader, "lfl", FADER_OUT, fadeOutTime, true);
	SendMessage(&wdm_fader, "l", FADER_STARTFRAME);
}

void WdmEndFadeA()
{
	//Delete EventHandler
	DelEventHandler("FaderEvent_EndFade", "WdmEndFadeA");
	//Switch to sea
	Event("QuitFromWorldMap");

}

// VANO function: return sea coordinates
void WdmPrepareMapForAbordage(aref arPos)
{
	//Координаты игрока на карте
	float psX = MakeFloat(worldMap.playerShipX);
	float psZ = MakeFloat(worldMap.playerShipZ);
	//Учитываем остров
	if(worldMap.island != WDM_NONE_ISLAND)
	{
		//Island
		wdmLoginToSea.island = worldMap.island;
		float ix = MakeFloat(worldMap.island.x);
		float iz = MakeFloat(worldMap.island.z);
		int scale = GetSeaToMapScale();
		arPos.x = (psX - ix)*scale;
		arPos.z = (psZ - iz)*scale;
		arPos.y = worldMap.playerShipAY;
		worldMap.zeroX = ix;
		worldMap.zeroZ = iz;
	}else{
		//no Island
		wdmLoginToSea.island = "";
		//Player ship
		arPos.x = 0;
		arPos.z = 0;
		arPos.y = worldMap.playerShipAY;
		worldMap.zeroX = worldMap.playerShipX;
		worldMap.zeroZ = worldMap.playerShipZ;
	}
}

object wdmTargetAtlasFrame;

bool WdmResolveTargetAtlasFrame()
{
    if (CheckAttribute(&wdmTargetAtlasFrame, "ready"))
    {
        return sti(wdmTargetAtlasFrame.ready) != 0;
    }
    DeleteAttribute(&wdmTargetAtlasFrame, "");
    wdmTargetAtlasFrame.ready = 0;
    if (CheckAttribute(&wdmLoginToSea, "residentResume") && Sea_HasAtlasFrame())
    {
        aref liveToSea, dstToSea;
        makearef(liveToSea, AISea.worldFrame.atlas_to_sea);
        makearef(dstToSea, wdmTargetAtlasFrame.atlas_to_sea);
        CopyAttributes(dstToSea, liveToSea);
        wdmTargetAtlasFrame.scale = stf(AISea.worldFrame.scale);
        wdmTargetAtlasFrame.ready = 1;
        return true;
    }
    aref resources;
    if (!GetEntity(&resources, "WdmStaticResources"))
    {
        CreateEntity(&SeaIslandResources, "WdmStaticResources");
        if (!GetEntity(&resources, "WdmStaticResources")) return false;
    }
    object preview;
    preview.zeroX = stf(worldMap.zeroX);
    preview.zeroZ = stf(worldMap.zeroZ);
    preview.scale = GetSeaToMapScale();
    preview.version = 1;
    string anchor = "";
    if (CheckAttribute(&wdmLoginToSea, "island"))
    {
        int anchorIndex = FindIsland(wdmLoginToSea.island);
        if (anchorIndex != -1) anchor = Islands[anchorIndex].id;
    }
    if (!SendMessage(resources, "sas", "SeaAtlasFrame", &preview, anchor)) return false;
    if (!CheckAttribute(&preview, "version") || sti(preview.version) != 2 || !CheckAttribute(&preview, "atlas_to_sea.a")) return false;
    aref previewToSea, savedToSea;
    makearef(previewToSea, preview.atlas_to_sea);
    makearef(savedToSea, wdmTargetAtlasFrame.atlas_to_sea);
    CopyAttributes(savedToSea, previewToSea);
    wdmTargetAtlasFrame.scale = stf(preview.scale);
    wdmTargetAtlasFrame.ready = 1;
    return true;
}

void WdmAddPlayerGroup()
{
	DeleteAttribute(&wdmTargetAtlasFrame, "");
	//Координаты игрока на карте
	float psX = MakeFloat(worldMap.playerShipX);
	float psZ = MakeFloat(worldMap.playerShipZ);
	//Учитываем остров
	if(worldMap.island != WDM_NONE_ISLAND)
	{
		//Island
		wdmLoginToSea.island = worldMap.island;
		float ix = MakeFloat(worldMap.island.x);
		float iz = MakeFloat(worldMap.island.z);
		int scale = GetSeaToMapScale();
		wdmLoginToSea.playerGroup.x = (psX - ix)*scale;
		wdmLoginToSea.playerGroup.z = (psZ - iz)*scale;
		wdmLoginToSea.playerGroup.ay = worldMap.playerShipAY;
		worldMap.zeroX = ix;
		worldMap.zeroZ = iz;
	}else{
		//no Island
		wdmLoginToSea.island = "";
		//Player ship
		wdmLoginToSea.playerGroup.x = 0;
		wdmLoginToSea.playerGroup.z = 0;
		wdmLoginToSea.playerGroup.ay = worldMap.playerShipAY;
		worldMap.zeroX = worldMap.playerShipX;
		worldMap.zeroZ = worldMap.playerShipZ;
	}
    if (WdmResolveTargetAtlasFrame())
    {
        aref atlasToSea; makearef(atlasToSea, wdmTargetAtlasFrame.atlas_to_sea);
        float atlasScale = stf(wdmTargetAtlasFrame.scale);
        wdmLoginToSea.playerGroup.x = Sea_FramePointX(atlasToSea, psX * atlasScale, psZ * atlasScale);
        wdmLoginToSea.playerGroup.z = Sea_FramePointZ(atlasToSea, psX * atlasScale, psZ * atlasScale);
        wdmLoginToSea.playerGroup.ay = stf(worldMap.playerShipAY) + atan2(stf(atlasToSea.b), stf(atlasToSea.d));
    }
}

bool WdmEncounterUsesAuthoredAdmission()
{
	string path = "encounters." + worldMap.encounter.id;
	if (!CheckAttribute(&worldMap, path)) return true;
	if (CheckAttribute(&worldMap, path + ".quest") || CheckAttribute(&worldMap, path + ".qID") ||
		CheckAttribute(&worldMap, path + ".encdata.qID")) return true;
	return CheckAttribute(&worldMap, path + ".encdata.RealEncounterType") &&
		sti(worldMap.(path).encdata.RealEncounterType) == ENCOUNTER_TYPE_ALONE;
}

bool WdmEncounterInSeaRange(float playerX, float playerZ)
{
	if (MakeInt(worldMap.encounter.select) != 0) return true;
	if (CheckAttribute(pchar, "SkipEshipIndex") && CheckAttribute(&worldMap, "encounter.cur") &&
		sti(worldMap.encounter.cur) == sti(pchar.SkipEshipIndex)) return false;
	float dx = MakeFloat(worldMap.encounter.x) - playerX;
	float dz = MakeFloat(worldMap.encounter.z) - playerZ;
	float dist2 = dx * dx + dz * dz;
	if (WdmEncounterUsesAuthoredAdmission()) return dist2 <= 34.0 * 34.0;
	return dist2 <= 48.0 * 48.0;
}

bool WdmTrafficSelectedBattleMember(int current, int count)
{
	if (!wdmSetCurrentShipData(current)) return false;
	string path = "encounters." + worldMap.encounter.id;
	bool included = false;
	if (!WdmEncounterUsesAuthoredAdmission() && CheckAttribute(&worldMap, path + ".trafficBattleRoot"))
	{
		aref encounter; makearef(encounter, worldMap.(path));
		string root = encounter.trafficBattleRoot;
		if (root != "" && WdmTrafficIsOrdinary(encounter))
		{
			for (int member = 0; member < count; member++)
			{
					if (member == current || !wdmSetCurrentShipData(member)) continue;
					if (!sti(worldMap.encounter.select) || WdmEncounterUsesAuthoredAdmission()) continue;
					string memberPath = "encounters." + worldMap.encounter.id;
					if (!CheckAttribute(&worldMap, memberPath + ".trafficBattleRoot")) continue;
					aref candidate; makearef(candidate, worldMap.(memberPath));
					if (candidate.trafficBattleRoot == root && WdmTrafficIsOrdinary(candidate)) included = true;
			}
		}
	}
	wdmSetCurrentShipData(current);
	return included;
}

bool WdmTrafficBattleInSeaRange(int current, int count, float playerX, float playerZ)
{
	string path = "encounters." + worldMap.encounter.id;
	if (!CheckAttribute(&worldMap, path + ".trafficBattleRoot") || WdmEncounterUsesAuthoredAdmission()) return false;
	aref encounter; makearef(encounter, worldMap.(path));
	if (!WdmTrafficIsOrdinary(encounter)) return false;
	if (WdmTrafficSelectedBattleMember(current, count)) return true;
	string root = worldMap.(path).trafficBattleRoot;
	string rootPath = "encounters." + root;
	string escort = "";
	if (CheckAttribute(&worldMap, rootPath + ".trafficEscort")) escort = worldMap.(rootPath).trafficEscort;
	bool included = false;
	for (int member = 0; member < count; member++)
	{
		if (!wdmSetCurrentShipData(member)) continue;
		if (worldMap.encounter.id == root || worldMap.encounter.id == escort)
		{
			string memberPath = "encounters." + worldMap.encounter.id;
			if (WdmEncounterUsesAuthoredAdmission()) continue;
			aref candidate; makearef(candidate, worldMap.(memberPath));
			if (WdmTrafficIsOrdinary(candidate) && WdmEncounterInSeaRange(playerX, playerZ)) included = true;
		}
	}
	wdmSetCurrentShipData(current);
	return included;
}

bool WdmAddEncountersData()
{
	bool isShipEncounter = false;
	//Удалим все существующие записи об морских энкоунтерах
	ReleaseMapEncounters();
	//Количество корабельных энкоунтеров в карте
	int numEncounters = wdmGetNumberShipEncounters();
	//Позиция игрока на карте
	float mpsX = MakeFloat(worldMap.playerShipX);
	float mpsZ = MakeFloat(worldMap.playerShipZ);
	//Позиция игрока в мире
	float wpsX = MakeFloat(wdmLoginToSea.playerGroup.x);
	float wpsZ = MakeFloat(wdmLoginToSea.playerGroup.z);
	//Перебираем все энкоунтеры карты
	for(int i = 0; i < numEncounters; i++)
	{
		//Получим информацию о данном энкоунтере
		if(wdmSetCurrentShipData(i))
		{
			if (GreatRecipe_MapImportBlocked(worldMap.encounter.id)) continue;
			bool includeEncounter = WdmEncounterInSeaRange(mpsX, mpsZ);
			if (!includeEncounter) includeEncounter = WdmTrafficBattleInSeaRange(i, numEncounters, mpsX, mpsZ);
			int pairedEncounter = MakeInt(worldMap.encounter.attack);
			string pairedSeaGroup = "";
			if (!WdmEncounterUsesAuthoredAdmission() && pairedEncounter >= 0 && pairedEncounter < numEncounters && pairedEncounter != i)
			{
				if (wdmSetCurrentShipData(pairedEncounter))
				{
					// Ordinary battle expansion never adopts an authored encounter.
					if (!WdmEncounterUsesAuthoredAdmission())
					{
						if (WdmEncounterInSeaRange(mpsX, mpsZ)) includeEncounter = true;
						pairedSeaGroup = "egroup__wdm_" + worldMap.encounter.id;
					}
				}
				if (!wdmSetCurrentShipData(i)) continue;
			}
			if (!includeEncounter) continue;
			string rawEncID = worldMap.encounter.id;
			if(rawEncID == "") continue;
			string encStringID = "encounters." + rawEncID + ".encdata";
			if(CheckAttribute(&worldMap, encStringID) == 0) continue;

			bool engaged = MakeInt(worldMap.encounter.select) != 0;
			if (!engaged && WdmTrafficSelectedBattleMember(i, numEncounters)) engaged = true;
			float encX = MakeFloat(worldMap.encounter.x);
			float encZ = MakeFloat(worldMap.encounter.z);
			float encAY = stf(worldMap.encounter.ay);
			float mapDist = sqrt((encX - mpsX) * (encX - mpsX) + (encZ - mpsZ) * (encZ - mpsZ));
			bool forceAdmit = engaged;
			if (mapDist <= 38.0) forceAdmit = true;

			string actorDescriptorPath = "encounters." + rawEncID;
			aref existingDescriptor; makearef(existingDescriptor, worldMap.(actorDescriptorPath));
			if (forceAdmit) existingDescriptor.trafficForceAdmit = 1;

			if (SeaTraffic_HasOriginalGroup(existingDescriptor))
			{
				float resScale = GetSeaFrameScale();
				float resDX = (encX - mpsX) * resScale;
				float resDZ = (encZ - mpsZ) * resScale;
				float resAY = encAY;
				if (WdmResolveTargetAtlasFrame())
				{
					aref resFrame; makearef(resFrame, wdmTargetAtlasFrame.atlas_to_sea);
					float rotResX = stf(resFrame.a)*resDX + stf(resFrame.b)*resDZ;
					float rotResZ = stf(resFrame.c)*resDX + stf(resFrame.d)*resDZ;
					resDX = rotResX;
					resDZ = rotResZ;
					resAY = encAY + atan2(stf(resFrame.b), stf(resFrame.d));
				}
				if (engaged)
				{
					float resDist = sqrt(resDX * resDX + resDZ * resDZ);
					if (resDist < 1.0)
					{
						float pAY = stf(wdmLoginToSea.playerGroup.ay);
						resDX = 1050.0 * sin(pAY);
						resDZ = 1050.0 * cos(pAY);
					}
					else
					{
						float clampedRes = resDist;
						if (clampedRes < 820.0) clampedRes = 820.0;
						if (clampedRes > 1580.0) clampedRes = 1580.0;
						resDX = resDX * (clampedRes / resDist);
						resDZ = resDZ * (clampedRes / resDist);
					}
				}
				wdmLoginToSea.engagedResident.(rawEncID).group = existingDescriptor.trafficActorGroup;
				wdmLoginToSea.engagedResident.(rawEncID).fleetID = rawEncID;
				wdmLoginToSea.engagedResident.(rawEncID).x = wpsX + resDX;
				wdmLoginToSea.engagedResident.(rawEncID).z = wpsZ + resDZ;
				wdmLoginToSea.engagedResident.(rawEncID).ay = resAY;
				wdmLoginToSea.engagedResident.(rawEncID).engaged = engaged;
				isShipEncounter = true;
				continue;
			}

			int mapEncSlot = FindFreeMapEncounterSlot();
			if(mapEncSlot < 0) continue;
			ref mapEncSlotRef = GetMapEncounterRef(mapEncSlot);
			aref encDataForSlot;
			makearef(encDataForSlot, worldMap.(encStringID));
			CopyAttributes(mapEncSlotRef, encDataForSlot);
			// CopyAttributes replaces the slot, including its occupancy flag.
			// Reserve it before the next encounter asks the same allocator.
			mapEncSlotRef.bUse = true;
			aref trafficDescriptor;
			string trafficDescriptorPath = "encounters." + rawEncID;
			makearef(trafficDescriptor, worldMap.(trafficDescriptorPath));
			if (forceAdmit) trafficDescriptor.trafficForceAdmit = 1;
			bool fleetSeaImported = WdmFleetSeaImport(mapEncSlotRef, trafficDescriptor, rawEncID);
			// Map generation reuses temporary slots (egroup__0/1). Give every
			// ordinary imported fleet its own identity before allocating another slot.
			if (!CheckAttribute(mapEncSlotRef, "qID") && sti(mapEncSlotRef.RealEncounterType) != ENCOUNTER_TYPE_ALONE)
			{
				mapEncSlotRef.GroupName = "egroup__wdm_" + rawEncID;
				string trafficPath = "encounters." + rawEncID;
				if (CheckAttribute(&worldMap, trafficPath + ".trafficCondition") && !CheckAttribute(&worldMap, trafficPath + ".quest"))
					mapEncSlotRef.trafficCondition = worldMap.(trafficPath).trafficCondition;
				if (pairedSeaGroup != "" && !CheckAttribute(&worldMap, trafficPath + ".quest"))
				{
					mapEncSlotRef.Task = AITASK_ATTACK;
					mapEncSlotRef.Task.Target = pairedSeaGroup;
					DeleteAttribute(mapEncSlotRef, "Task.Pos");
				}
				else
				{
					if (CheckAttribute(&worldMap, trafficPath + ".trafficRole") && !CheckAttribute(&worldMap, trafficPath + ".quest"))
					{
						mapEncSlotRef.Task = AITASK_MOVE;
						DeleteAttribute(mapEncSlotRef, "Task.Target");
						float gotoDX = (stf(worldMap.(trafficPath).gotoX) - mpsX) * GetSeaFrameScale();
						float gotoDZ = (stf(worldMap.(trafficPath).gotoZ) - mpsZ) * GetSeaFrameScale();
						if (WdmResolveTargetAtlasFrame())
						{
							aref gotoFrame; makearef(gotoFrame, wdmTargetAtlasFrame.atlas_to_sea);
							float rotGotoX = stf(gotoFrame.a)*gotoDX + stf(gotoFrame.b)*gotoDZ;
							float rotGotoZ = stf(gotoFrame.c)*gotoDX + stf(gotoFrame.d)*gotoDZ;
							gotoDX = rotGotoX;
							gotoDZ = rotGotoZ;
						}
						mapEncSlotRef.Task.Pos.x = wpsX + gotoDX;
						mapEncSlotRef.Task.Pos.z = wpsZ + gotoDZ;
					}
				}
			}
			if (fleetSeaImported)
			{
				float routeHeading = encAY;
				if (WdmResolveTargetAtlasFrame())
				{
					aref headingFrame; makearef(headingFrame, wdmTargetAtlasFrame.atlas_to_sea);
					routeHeading = routeHeading + atan2(stf(headingFrame.b), stf(headingFrame.d));
				}
				mapEncSlotRef.trafficRouteX = wpsX + 10000.0 * sin(routeHeading);
				mapEncSlotRef.trafficRouteZ = wpsZ + 10000.0 * cos(routeHeading);
				if (CheckAttribute(trafficDescriptor, "gotoX") && CheckAttribute(trafficDescriptor, "gotoZ"))
				{
					float routeDX = (stf(trafficDescriptor.gotoX) - mpsX) * GetSeaFrameScale();
					float routeDZ = (stf(trafficDescriptor.gotoZ) - mpsZ) * GetSeaFrameScale();
					if (WdmResolveTargetAtlasFrame())
					{
						aref routeFrame; makearef(routeFrame, wdmTargetAtlasFrame.atlas_to_sea);
						float rotRouteX = stf(routeFrame.a)*routeDX + stf(routeFrame.b)*routeDZ;
						float rotRouteZ = stf(routeFrame.c)*routeDX + stf(routeFrame.d)*routeDZ;
						routeDX = rotRouteX;
						routeDZ = rotRouteZ;
					}
					mapEncSlotRef.trafficRouteX = wpsX + routeDX;
					mapEncSlotRef.trafficRouteZ = wpsZ + routeDZ;
				}
				if (engaged && pairedSeaGroup == "" && CheckAttribute(mapEncSlotRef, "Nation") &&
					GetNationRelation2MainCharacter(sti(mapEncSlotRef.Nation)) == RELATION_ENEMY)
				{
					if (sti(mapEncSlotRef.trafficRole) != 1 && mapEncSlotRef.trafficIntent != "escape")
					{
						mapEncSlotRef.trafficIntent = "chase";
						mapEncSlotRef.trafficTargetPlayer = 1;
						trafficDescriptor.trafficIntent = "chase";
						trafficDescriptor.trafficTargetPlayer = 1;
					}
				}
				WdmFleetSeaImportTask(mapEncSlotRef, pairedSeaGroup);
			}
			//Отмечаем свершение корабельного энкоунтера
			isShipEncounter = true;
			//Описываем его параметры
			string grp; grp = "group" + i;
			float encounterScale = WDM_MAP_ENCOUNTERS_TO_SEA_SCALE;
			if (fleetSeaImported) encounterScale = GetSeaFrameScale();
			float seaDX = (encX - mpsX) * encounterScale;
			float seaDZ = (encZ - mpsZ) * encounterScale;
			float seaAY = encAY;
            if (WdmResolveTargetAtlasFrame())
            {
                // Preserve authored encounter spacing, rotating its offset
                // through the target atlas frame rather than changing origins.
                aref frame; makearef(frame, wdmTargetAtlasFrame.atlas_to_sea);
                float rotDX = stf(frame.a)*seaDX + stf(frame.b)*seaDZ;
                float rotDZ = stf(frame.c)*seaDX + stf(frame.d)*seaDZ;
                seaDX = rotDX;
                seaDZ = rotDZ;
                seaAY = encAY + atan2(stf(frame.b), stf(frame.d));
            }
			if (engaged)
			{
				float seaDist = sqrt(seaDX * seaDX + seaDZ * seaDZ);
				if (seaDist < 1.0)
				{
					float playerHeading = stf(wdmLoginToSea.playerGroup.ay);
					seaDX = 1050.0 * sin(playerHeading);
					seaDZ = 1050.0 * cos(playerHeading);
				}
				else
				{
					float minEngage = 820.0;
					float maxEngage = 1580.0;
					if (pairedEncounter >= 0 && pairedEncounter != i)
					{
						if (i > pairedEncounter)
						{
							minEngage = 1280.0;
							maxEngage = 1980.0;
						}
					}
					float clampedDist = seaDist;
					if (clampedDist < minEngage) clampedDist = minEngage;
					if (clampedDist > maxEngage) clampedDist = maxEngage;
					seaDX = seaDX * (clampedDist / seaDist);
					seaDZ = seaDZ * (clampedDist / seaDist);
				}
			}
			wdmLoginToSea.encounters.(grp).x = wpsX + seaDX;
			wdmLoginToSea.encounters.(grp).z = wpsZ + seaDZ;
			wdmLoginToSea.encounters.(grp).ay = seaAY;
			wdmLoginToSea.encounters.(grp).engaged = engaged;
			wdmLoginToSea.encounters.(grp).forceAdmit = forceAdmit;
			wdmLoginToSea.encounters.(grp).type = mapEncSlot;
			wdmLoginToSea.encounters.(grp).id = rawEncID;
			//Помечаем энкоунтера на удаление
			encStringID = "encounters." + rawEncID;
			if(!fleetSeaImported && CheckAttribute(&worldMap, encStringID + ".quest") == 0)
			{			
				worldMap.(encStringID).needDelete = "Reload delete non quest encounter";
			}
		}
	}
	WdmFleetSeaResolveImportTasks(&wdmLoginToSea);
	return isShipEncounter;
}

void WdmStormEncounter()
{
    if (CheckAttribute(&worldMap, "stormId") && worldMap.stormId != "")
    {
        string tsunamiPath = "encounters." + worldMap.stormId;
        if (CheckAttribute(&worldMap, tsunamiPath + ".tsunamiSeverity"))
        {
            wdmLoginToSea.TsunamiSeverity = stf(worldMap.(tsunamiPath).tsunamiSeverity);
            if (CheckAttribute(&worldMap, tsunamiPath + ".tsunamiImpactSeverity"))
                wdmLoginToSea.TsunamiSeverity = stf(worldMap.(tsunamiPath).tsunamiImpactSeverity);
            if (CheckAttribute(&worldMap, tsunamiPath + ".tsunamiImpactDirectionX") &&
                CheckAttribute(&worldMap, tsunamiPath + ".tsunamiImpactDirectionZ"))
            {
                wdmLoginToSea.TsunamiDirectionX = stf(worldMap.(tsunamiPath).tsunamiImpactDirectionX);
                wdmLoginToSea.TsunamiDirectionZ = stf(worldMap.(tsunamiPath).tsunamiImpactDirectionZ);
                if (WdmResolveTargetAtlasFrame())
                {
                    aref frame; makearef(frame, wdmTargetAtlasFrame.atlas_to_sea);
                    float dx = stf(wdmLoginToSea.TsunamiDirectionX);
                    float dz = stf(wdmLoginToSea.TsunamiDirectionZ);
                    wdmLoginToSea.TsunamiDirectionX = stf(frame.a)*dx + stf(frame.b)*dz;
                    wdmLoginToSea.TsunamiDirectionZ = stf(frame.c)*dx + stf(frame.d)*dz;
                }
            }
            // A travelling wave is not hurricane/tornado weather or ongoing damage.
            wdmLoginToSea.storm = 0;
            wdmLoginToSea.tornado = 0;
            worldMap.(tsunamiPath).needDelete = "Reload consume tsunami";
            return;
        }
    }
	wdmLoginToSea.storm = worldMap.playerInStorm;
	if(MakeInt(wdmLoginToSea.storm) != 0)
	{
		wdmLoginToSea.tornado = worldMap.stormWhithTornado;
	}else{
		wdmLoginToSea.tornado = "0";
	}

	//wdmLoginToSea.tornado = "1";

	if(CheckAttribute(&worldMap, "stormId") != 0)
	{
		if(worldMap.stormId != "")
		{
			string encStringID = worldMap.stormId;
			encStringID = "encounters." + encStringID;
			worldMap.(encStringID).needDelete = "Reload delete storm";
		}
	}	
}
