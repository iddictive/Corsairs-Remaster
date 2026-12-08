object	AIBalls;
aref	Grapes, Knippels, Balls, Bombs;

void Ball_CreateNavalEffect(string name, float x, float y, float z, float rx, float ry, float rz, int lifetime, int category)
{
	if (!CreateParticleEntity()) return;
	SendMessage(&Particles, "lsffffffll", PS_CREATE_NAVAL_EFFECT, name, x, y, z, rx, ry, rz, lifetime, category);
}

// ------------------- Current Ball Info -------------------
// AIBalls.CurrentBallType = GOOD_BALLS, GOOD_KNIPPELS, ... etc
// AIBalls.CurrentBallCannonType = CANNON_TYPE_CULVERINE_LBS8, CANNON_TYPE_CULVERINE_LBS12, ... etc
// AIBalls.CurrentBallDistance = distance from start
// AIBalls.CurrentMaxBallDistance = max distance for balls

void DeleteBallsEnvironment()
{
	DeleteClass(&AIBalls);

	DelEventHandler(BALL_WATER_HIT, "Ball_WaterHitEvent");
	DelEventHandler(BALL_ISLAND_HIT, "Ball_IslandHit");
	DelEventHandler(BALL_FLY_UPDATE, "Ball_OnFlyUpdate");
	DelEventHandler(BALL_FORT_HIT, "Ball_FortHit");
	DelEventHandler(BALL_FLY_NEAR_CAMERA, "Ball_FlyNearCamera");
	DelEventHandler("Ball_AirburstExplosion", "Ball_AirburstExplosion");
	DelEventHandler("Ball_BombExplosion", "Ball_BombExplosion");
	DelEventHandler("Ball_BombWaterContact", "Ball_BombWaterContact");
	DelEventHandler("Ball_AirburstFxReady", "Ball_AirburstFxReady");
	DelEventHandler("Ball_AirburstSailDistance", "Ball_AirburstSailDistance");
}

void CreateBallsEnvironment()
{
	CreateEntity(&AIBalls, "AIBalls");
	LayerAddObject(SEA_EXECUTE, &AIBalls, -1);
	LayerAddObject(SEA_REALIZE, &AIBalls, 65532);

	AIBalls.CurrentBallCannonType = -1;
	AIBalls.CurrentBallDistance = 0.0;
	AIBalls.CurrentMaxBallDistance = 0.0;
	AIBalls.BallFlySoundDistance = 15.0;
	AIBalls.AirburstFxBusy = false;
	AIBalls.CurrentAirburstDetonated = false;
	AIBalls.CurrentAirburstDistance = 0.0;
	AIBalls.BombBlastRadius = 2.5;
	AIBalls.CurrentBombBlastDistance = -1.0;
	AIBalls.CurrentBallHeated = false;

	AIBalls.SpeedMultiply = 2.0; // Солидная баллистическая скорость полета
	AIBalls.Texture = "AllBalls.tga";
	AIBalls.DartTexture = "BALLS\\dart.tga";
	AIBalls.DartSize = 0.4;
	AIBalls.SubTexX = 2;
	AIBalls.SubTexY = 2;

	makearef(Grapes,AIBalls.Balls.Grapes);
	makearef(Knippels,AIBalls.Balls.Knippels);
	makearef(Balls,AIBalls.Balls.Balls);
	makearef(Bombs,AIBalls.Balls.Bombs);

	// Bombs
	Bombs.SubTexIndex = 0;		Bombs.Size = 0.3;		Bombs.GoodIndex = GOOD_BOMBS;
	Bombs.Particle = "Bomb_Smoke";

	// Grapes
	Grapes.SubTexIndex = 2;		Grapes.Size = 0.085;		Grapes.GoodIndex = GOOD_GRAPES;
	Grapes.Particle = "Grapes_Tracer";

	// Balls
	Balls.SubTexIndex = 2;		Balls.Size = 0.2;		Balls.GoodIndex = GOOD_BALLS;
	Balls.Particle = "Balls_Tracer";
	// Knippels
	Knippels.SubTexIndex = 3;	Knippels.Size = 0.24;	Knippels.GoodIndex = GOOD_KNIPPELS;
	Knippels.Particle = "Knippels_Tracer";

	AIBalls.isDone = 1;

	// cheat - fire from camera
	AIBalls.FireBallFromCamera = true;

	SetEventHandler(BALL_WATER_HIT, "Ball_WaterHitEvent", 0);
	SetEventHandler(BALL_ISLAND_HIT, "Ball_IslandHit", 0);
	SetEventHandler(BALL_FLY_UPDATE, "Ball_OnFlyUpdate", 0);
	SetEventHandler(BALL_FORT_HIT, "Ball_FortHit", 0);
	SetEventHandler(BALL_FLY_NEAR_CAMERA, "Ball_FlyNearCamera", 0);
	SetEventHandler("Ball_AirburstExplosion", "Ball_AirburstExplosion", 0);
	SetEventHandler("Ball_BombExplosion", "Ball_BombExplosion", 0);
	SetEventHandler("Ball_BombWaterContact", "Ball_BombWaterContact", 0);
	SetEventHandler("Ball_AirburstFxReady", "Ball_AirburstFxReady", 0);
	SetEventHandler("Ball_AirburstSailDistance", "Ball_AirburstSailDistance", 0);
}

float Ball_AirburstPower(float distance)
{
	if (distance <= 2.0) return 1.0;
	if (distance >= 8.0) return 0.0;
	float remaining = (8.0 - distance) / 6.0;
	return remaining * remaining;
}

float Ball_BombBlastPower(float distance)
{
	float radius = stf(AIBalls.BombBlastRadius);
	if (distance >= radius || radius <= 0.0) return 0.0;
	if (distance <= 0.0) return 1.0;
	float remaining = (radius - distance) / radius;
	return remaining * remaining;
}

void Ball_AirburstSailDistance()
{
	float distance = GetEventData();
	if (sti(AIBalls.CurrentBallType) == GOOD_AIRBURST && sti(AIBalls.CurrentAirburstDetonated))
		AIBalls.CurrentAirburstDistance = distance;
}

void Ball_AirburstFxReady()
{
	AIBalls.AirburstFxBusy = false;
}

void Ball_AirburstExplosion()
{
	int owner = GetEventData();
	float x = GetEventData();
	float y = GetEventData();
	float z = GetEventData();
	bool waterContact = GetEventData();
	// The native owner coalesces overlapping visual bursts, not blast damage.
	if (!sti(AIBalls.AirburstVisualLimited))
	{
		Ball_CreateNavalEffect("blast_inv", x, y, z, 0.9553166, 0.7853982, 0.0, 0, 3);
		Ball_CreateNavalEffect("blast_inv", x, y, z, 0.9553166, -2.3561945, 0.0, 0, 4);
		Ball_CreateNavalEffect("blast_inv", x, y, z, 2.1862760, 2.3561945, 0.0, 0, 5);
		Ball_CreateNavalEffect("blast_inv", x, y, z, 2.1862760, -0.7853982, 0.0, 0, 6);
	}
	// Audio stays bounded during dense broadsides.
	if (!waterContact && !sti(AIBalls.AirburstFxBusy))
	{
		AIBalls.AirburstFxBusy = true;
		PostEvent("Ball_AirburstFxReady", 120);
		Play3DSound("ship_explosion", x, y, z);
	}
}

string Ball_AcousticRound(int ammo)
{
	if (ammo == GOOD_BOMBS || ammo == GOOD_AIRBURST) return "bomb";
	if (ammo == GOOD_GRAPES) return "grape";
	if (ammo == GOOD_KNIPPELS) return "chain";
	return "round";
}

void Ball_FlyNearCamera()
{
	float x = GetEventData();
	float y = GetEventData();
	float z = GetEventData();

	Play3DSound("naval_pass_" + Ball_AcousticRound(sti(AIBalls.CurrentBallType)), x, y, z);
}

int ballNumber;

float Ball_GetHeightMultiply(aref aCharacter)
{
	int iCannonType = sti(aCharacter.Ship.Cannons.Type);
	ref rCannon = GetCannonByType(iCannonType);
	float fCannonHeightMultiply = stf(rCannon.HeightMultiply);

	int iChargeType = sti(aCharacter.Ship.Cannons.Charge.Type);
	if (CheckAttribute(&Goods[iChargeType], "HeightMultiply"))
		return fCannonHeightMultiply * stf(Goods[iChargeType].HeightMultiply);
	if (iChargeType != GOOD_KNIPPELS)
	{
		fCannonHeightMultiply *= 0.70; // Красивая навесная дуга вместо плоского луча
	}
	else
	{
		fCannonHeightMultiply *= 0.85; // Книппели идут еще более выразительной дугой по мачтам
	}
	return fCannonHeightMultiply;
}

float Ball_GetAccuracy(aref aCharacter)
{
	float fGunSkill = stf(aCharacter.TmpSkill.Accuracy);
	if (CheckCharacterPerk(aCharacter, "GunProfessional")) { fGunSkill = fGunSkill + 0.12; }
	if (CheckCharacterPerk(aCharacter, "LongRangeShoot"))  { fGunSkill = fGunSkill + 0.06; }
	if (fGunSkill > 1.25) { fGunSkill = 1.25; }
    // Ammunition scales gunner precision before conversion to random scatter.
    float ammoAccuracy = stf(Goods[sti(aCharacter.Ship.Cannons.Charge.Type)].Accuracy);
    if (ammoAccuracy < 0.0) ammoAccuracy = 0.0;
    fGunSkill *= ammoAccuracy / 100.0;
	float fAccuracy = 1.2 - fGunSkill;
	if (iArcadeSails == 1) { fAccuracy = fAccuracy - 0.10; }
	if (fAccuracy < 0.05)  { fAccuracy = 0.05; }
	if (fAccuracy > 1.20)  { fAccuracy = 1.20; }
	return fAccuracy;
}

// Full widths of the three independent launch errors, shared with native aim.
float Ball_GetDispersion(float accuracy, int component)
{
	if (component == 0) return Bring2Range(0.5, 1.2, 0.2, 1.2, accuracy) * Degree2Radian(12.0) * 0.5;
	if (component == 1)
	{
		// A fixed 2.5x would halve bomb/knippel broadside hit rates. Keep
		// their existing vertical scatter; trade more range error at mastery.
		float mastery = 0.05 / accuracy;
		return accuracy * Degree2Radian(15.0) * (1.05 + 1.45 * mastery * mastery);
	}
	return accuracy * 10.0 * Degree2Radian(12.0);
}

// Dispatch the muzzle report before native projectile and particle callbacks.
void Ball_PlayMuzzleReport(aref aCharacter, ref rCannon, float fX, float fY, float fZ)
{
	// The emplacement uses the same projectile type as a ship, not the same acoustic source.
	if (sti(RealShips[sti(aCharacter.Ship.Type)].BaseType) == SHIP_FORT) Play3DSound("fort_cannon_fire", fX, fY, fZ);
	else
	{
		string shotCue = "cannon_fire";
		if (CheckAttribute(rCannon, "Sound") && rCannon.Sound != "") shotCue = rCannon.Sound;
		if (sti(aCharacter.Index) == GetMainCharacterIndex()) shotCue = "player_" + shotCue;
		Play3DSound(shotCue, fX, fY, fZ);
	}
	string detail = "naval_muzzle_" + Ball_AcousticRound(sti(aCharacter.Ship.Cannons.Charge.Type));
	if (sti(aCharacter.Index) == GetMainCharacterIndex()) detail = "player_" + detail;
	Play3DSound(detail, fX, fY, fZ);
}

void Ball_AddBall(aref aCharacter, float fX, float fY, float fZ, float fSpeedV0, float fDirAng, float fHeightAng, float fCannonDirAng, float fMaxFireDistance, float fAngle)
{
	int iCannonType = sti(aCharacter.Ship.Cannons.Type);
	ref rCannon = GetCannonByType(iCannonType);
	Ball_PlayMuzzleReport(aCharacter, rCannon, fX, fY, fZ);
	float fCannonHeightMultiply = Ball_GetHeightMultiply(aCharacter);

	EntityUpdate(0);
	AIBalls.CannonType = iCannonType;
	AIBalls.x = fX;
	AIBalls.y = fY;
	AIBalls.z = fZ;
	AIBalls.CharacterIndex    = aCharacter.Index;
	AIBalls.Type = Goods[sti(aCharacter.Ship.Cannons.Charge.Type)].Name;

	AIBalls.HeightMultiply    = fCannonHeightMultiply;
	AIBalls.SizeMultiply      = rCannon.SizeMultiply;
	AIBalls.TimeSpeedMultiply = rCannon.TimeSpeedMultiply;
	ref shotAmmo = GetGoodByType(sti(aCharacter.Ship.Cannons.Charge.Type));
	if (CheckAttribute(shotAmmo, "TimeSpeedMultiply"))
		AIBalls.TimeSpeedMultiply = stf(rCannon.TimeSpeedMultiply) * stf(shotAmmo.TimeSpeedMultiply);
	AIBalls.MaxFireDistance   = fMaxFireDistance;
	AIBalls.RawAng = fAngle;
	if (sti(aCharacter.Ship.Cannons.Charge.Type) == GOOD_DARTS) AIBalls.RawAng = 0.0;
	
	//float fDamage2Cannons = 100.0;

	float fAccuracy = Ball_GetAccuracy(aCharacter);

	float fCannons = stf(aCharacter.TmpSkill.Cannons)*10;

	fCannons = 15.0 + MOD_SKILL_ENEMY_RATE - fCannons;

	if (fCannons > 0.0 && !Cannon_HasDebugUnlimitedAmmo(aCharacter) && RealShips[sti(aCharacter.ship.type)].BaseName != "fort") // fix
	{
		if (fCannons > rand(100))
		{
            fCannons = (rand(4) + 2.0*(1.65 - stf(aCharacter.TmpSkill.Cannons))) * 10;
			SendMessage(&AISea, "laffff", AI_MESSAGE_CANNONS_BOOM_CHECK, aCharacter, fCannons, fx, fy, fz);  // fDamage2Cannons  там много делителей, потому много
		}
	}

	AIBalls.Dir = fDirAng + Ball_GetDispersion(fAccuracy, 0) * (frnd() - 0.5);
	AIBalls.SpdV0 = fSpeedV0 + Ball_GetDispersion(fAccuracy, 2) * (frnd() - 0.5);
	AIBalls.Ang = fHeightAng + Ball_GetDispersion(fAccuracy, 1) * (frnd() - 0.5);

	AIBalls.Event = "";
	if (sti(aCharacter.Ship.Cannons.Charge.Type) == GOOD_DARTS)
	{
		AIBalls.Type = "Balls";
		AIBalls.Event = "@dart:" + GOOD_DARTS;
	}
	if (sti(aCharacter.Ship.Cannons.Charge.Type) == GOOD_BALLS && CheckAttribute(aCharacter, "TmpPerks.HeatedShot") && sti(aCharacter.TmpPerks.HeatedShot) && rand(4) == 0)
		AIBalls.Event = "@heated-shot";
	if (sti(aCharacter.Ship.Cannons.Charge.Type) == GOOD_AIRBURST)
	{
		// Preserve the four native lanes and the existing in-flight save codec.
		AIBalls.Type = "Bombs";
		AIBalls.Event = "@airburst:" + GOOD_AIRBURST;
	}

	int debugSalvo = 1;
	if (globalSGMode && sti(aCharacter.index) == GetMainCharacterIndex()) debugSalvo = 6;
	if (sti(aCharacter.Ship.Cannons.Charge.Type) == GOOD_GRAPES)
	{
		float baseDir = stf(AIBalls.Dir);
		float baseAng = stf(AIBalls.Ang);
		float baseSpd = stf(AIBalls.SpdV0);
		float baseSize = stf(AIBalls.SizeMultiply);
		AIBalls.SizeMultiply = baseSize * 0.72;

		int iPellets = 6 * debugSalvo;
		for (int ig = 0; ig < iPellets; ig++)
		{
			// Стратифицированный веерный сноп картечи по азимуту и возвышению
			float slot = (ig % 6) - 2.5;
			AIBalls.Dir = baseDir + slot * 0.028 + (frnd() - 0.5) * 0.028;
			AIBalls.Ang = baseAng + (frnd() - 0.5) * 0.095;
			AIBalls.SpdV0 = baseSpd * (0.90 + frnd() * 0.20);

			EntityUpdate(1);
			AIBalls.Add = "";
		}
	}
	else
	{
		float baseDirShot = stf(AIBalls.Dir);
		float baseAngShot = stf(AIBalls.Ang);
		for (int shot = 0; shot < debugSalvo; shot++)
		{
			if (shot > 0) {
				AIBalls.Dir = baseDirShot + (frnd() - 0.5) * 0.035;
				AIBalls.Ang = baseAngShot + (frnd() - 0.5) * 0.025;
			}
			EntityUpdate(1);
			AIBalls.Add = "";
		}
	}

	string sParticleName = "cancloud_fire";		// if (sti(aCharacter.ship.type) < SHIP_CORVETTE)

	if (iCannonType == CANNON_TYPE_CANNON_LBS48)
		{ sParticleName = "Bombard"; }
	else
	{
		if (sti(aCharacter.ship.type) >= SHIP_CORVETTE)	{ sParticleName = "cancloud_fire_big"; }
	}
	//if (rand(1) == 0) // boal оптимизация дыма
	Ball_CreateNavalEffect(sParticleName, fX, fY, fZ, -fHeightAng - (fCannonHeightMultiply - 1.0) * 0.1, fDirAng, 0.0, 5, 1);
}

void Ball_BombExplosion()
{
	float x = GetEventData();
	float y = GetEventData();
	float z = GetEventData();
	int surface = GetEventData();
	Ball_CreateNavalEffect("blast_inv", x, y, z, 0.0, 0.0, 0.0, 0, 10);
	if (surface != 0) Play3DSound("bomb2bort", x, y, z);
}

void Ball_RenderWaterSplash(int iCharacterIndex, float x, float y, float z)
{
	if (iCharacterIndex < 0 || sti(AIBalls.CurrentAirburstFragment))
	{
		Ball_CreateNavalEffect("splash", x, y, z, 0.0, 0.0, 0.0, 5, 2);
	}
	else if (sti(AIBalls.CurrentBallCannonType) >= 0)
	{
		ref rCannon = GetCannonByType(sti(AIBalls.CurrentBallCannonType));
		if (sti(rCannon.BigBall)) { Ball_CreateNavalEffect("splash_big", x, y, z, 0.0, 0.0, 0.0, 5, 2); }
		else                     { Ball_CreateNavalEffect("splash", x, y, z, 0.0, 0.0, 0.0, 5, 2); }
	}
	else
	{
		Ball_CreateNavalEffect("splash", x, y, z, 0.0, 0.0, 0.0, 5, 2);
	}
}

void Ball_BombWaterContact()
{
	int owner = GetEventData();
	float x = GetEventData();
	float y = GetEventData();
	float z = GetEventData();
	bool detonated = GetEventData();
	Ball_RenderWaterSplash(owner, x, y, z);
	// Give the resolved contact exactly one sound, even for a shell that duds.
	if (detonated) Play3DSound("bomb_water_impact", x, y, z);
	else Play3DSound("ball_splash", x, y, z);
}

void Ball_WaterHitEvent()
{
	int	iCharacterIndex;
	float	x, y, z;

	iCharacterIndex = GetEventData();
	x = GetEventData();
	y = GetEventData();
	z = GetEventData();

	Ball_RenderWaterSplash(iCharacterIndex, x, y, z);
	string splashAlias = "ball_splash";
	if (iCharacterIndex < 0 || sti(AIBalls.CurrentAirburstFragment)) splashAlias = "debris_splash";
	else
	{
		string ammo = Ball_AcousticRound(sti(AIBalls.CurrentBallType));
		if (ammo == "grape" || ammo == "chain") splashAlias = "naval_water_" + ammo;
	}
	Play3DSound(splashAlias, x, y, z);
}

string Ball_GroundReport()
{
	string ammo = Ball_AcousticRound(sti(AIBalls.CurrentBallType));
	if (ammo == "grape" || ammo == "chain") return "naval_ground_" + ammo;
	return "ball_land_hit"; // A detonated bomb separately contributes its blast.
}

void Ball_FortHit()
{
	int		iCharacterIndex;
	float	x, y, z;

	iCharacterIndex = GetEventData();

	x = GetEventData();
	y = GetEventData();
	z = GetEventData();

	// Каменные форты не должны выбивать деревянные доски (blast содержит wood-эмиттер)
	if (rand(4) == 1)
	{
		Ball_CreateNavalEffect("blast_inv", x, y, z, 0.0, 0.0, 0.0, 0, 10);
	}
	Play3DSound(Ball_GroundReport(), x, y, z);
	SendMessage(&AIFort, "llfff", AI_MESSAGE_FORT_HIT, iCharacterIndex, x, y, z);
}

void Ball_IslandHit()
{
	int	iCharacterIndex;
	float	x, y, z;

	iCharacterIndex = GetEventData();
	x = GetEventData();
	y = GetEventData();
	z = GetEventData();

	Ball_CreateNavalEffect("blast_inv", x, y, z, 0.0, 0.0, 0.0, 0, 10);
	Play3DSound(Ball_GroundReport(), x, y, z);
}

void Ball_OnFlyUpdate()
{
	int charIndex = GetEventData();
	int ballAlive = GetEventData();
	float x = GetEventData();
	float y = GetEventData();
	float z = GetEventData();
	float lx = GetEventData();
	float ly = GetEventData();
	float lz = GetEventData();
	SendMessage(&SeaOperator, "lalffffff", MSG_SEA_OPERATOR_BALL_UPDATE, &Characters[charIndex], ballAlive, x, y, z, lx, ly, lz);
}
