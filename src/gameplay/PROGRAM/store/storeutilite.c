#define PRICE_TYPE_BUY	0
#define PRICE_TYPE_SELL	1

#event_handler("NextDay","StoreDayUpdateStart");
#event_handler("EvStoreDayUpdate","StoreDayUpdate");

void Store_InitAirburst(ref pStore)
{
    int quantity = 120;
    if (CheckAttribute(pStore, "Goods.Bombs.Norm")) quantity = sti(pStore.Goods.Bombs.Norm) / 4;
    if (quantity < 40) quantity = 40;
    if (quantity > 120) quantity = 120;
    pStore.Goods.Airburst.TradeType = Store_AirburstTradeType(pStore);
    pStore.Goods.Airburst.NotUsed = false;
    if (pStore.Colony == "Pirates" && !GreatRecipe_Unlocked()) quantity = 0;
    pStore.Goods.Airburst.Quantity = quantity;
    pStore.Goods.Airburst.Norm = quantity;
    pStore.Goods.Airburst.RndPriceModify = 0.075;
    pStore.Goods.Airburst.NormPriceModify = 0.075;
}

void Store_EnsureAirburst(ref pStore)
{
    // Reconcile policy on saved rows without refilling or enabling their stock.
    if (CheckAttribute(pStore, "Goods.Airburst"))
    {
        pStore.Goods.Airburst.TradeType = Store_AirburstTradeType(pStore);
        if (pStore.Colony == "Pirates" && sti(pStore.Goods.Airburst.Quantity) > 200) pStore.Goods.Airburst.Quantity = 200;
        return;
    }
    if (!CheckAttribute(pStore, "Colony") || pStore.Colony == "none" || pStore.Colony == "") return;
    Store_InitAirburst(pStore);
}

int Store_AirburstTradeType(ref pStore)
{
    // Pirates is the canonical Bermuda colony, not every pirate settlement.
    if (CheckAttribute(pStore, "Colony") && pStore.Colony == "Pirates" && GreatRecipe_Unlocked()) return TRADE_TYPE_AMMUNITION;
    return TRADE_TYPE_CONTRABAND;
}

int Store_DartsTradeType(ref pStore)
{
    if (!CheckAttribute(pStore, "Colony")) return TRADE_TYPE_CONTRABAND;
    if (FindColony(pStore.Colony) < 0) return TRADE_TYPE_CONTRABAND;
    if (GetCityNation(pStore.Colony) == PIRATE) return TRADE_TYPE_AMMUNITION;
    return TRADE_TYPE_CONTRABAND;
}

void Store_InitDarts(ref pStore)
{
    int quantity = 400 + rand(200);
    pStore.Goods.Darts.TradeType = Store_DartsTradeType(pStore);
    pStore.Goods.Darts.NotUsed = false;
    pStore.Goods.Darts.Quantity = quantity;
    pStore.Goods.Darts.Norm = quantity;
    pStore.Goods.Darts.RndPriceModify = frnd() * 0.15;
    pStore.Goods.Darts.NormPriceModify = pStore.Goods.Darts.RndPriceModify;
}

void Store_EnsureDarts(ref pStore)
{
    // Policy follows current ownership; migration never refills or enables saved stock.
    if (CheckAttribute(pStore, "Goods.Darts"))
    {
        pStore.Goods.Darts.TradeType = Store_DartsTradeType(pStore);
        return;
    }
    if (!CheckAttribute(pStore, "Colony")) return;
    if (FindColony(pStore.Colony) < 0) return;
    Store_InitDarts(pStore);
}

bool Store_CanBuyGoods(ref pStore, int good)
{
    if (good == GOOD_AIRBURST) return Store_AirburstTradeType(pStore) == TRADE_TYPE_AMMUNITION;
    if (good == GOOD_DARTS)
    {
        Store_EnsureDarts(pStore);
        if (Store_DartsTradeType(pStore) != TRADE_TYPE_AMMUNITION) return false;
        if (CheckAttribute(pStore, "Goods.Darts.NotUsed") && sti(pStore.Goods.Darts.NotUsed)) return false;
        return true;
    }
    string name = Goods[good].Name;
    if (!CheckAttribute(pStore, "Goods." + name)) return false;
    if (CheckAttribute(pStore, "Colony") && pStore.Colony == "none" &&
        sti(pStore.Goods.(name).TradeType) == TRADE_TYPE_AMMUNITION) return false;
    return true;
}

void SetStoreGoods(ref _refStore,int _Goods,int _Quantity)
{
	string tmpstr = Goods[_Goods].name;
	_refStore.Goods.(tmpstr).Quantity = _Quantity;
}

void Store_RepriceGoodForStock(ref _refStore, int _Goods, int prevQty, int newQty)
{
	if (_Goods < 0 || _Goods >= GOODS_QUANTITY || prevQty == newQty) return;
	if (!CheckAttribute(_refStore, "Colony") || _refStore.Colony == "none" || _refStore.Colony == "") return;
	string tmpstr = Goods[_Goods].name;
	if (!CheckAttribute(_refStore, "Goods." + tmpstr)) return;
	aref refGoods;
	makearef(refGoods, _refStore.Goods.(tmpstr));
	if (!CheckAttribute(refGoods, "Norm") || !CheckAttribute(refGoods, "RndPriceModify")) return;
	float norm = stf(refGoods.Norm);
	if (norm <= 1.0) return;
	float deltaRatio = makefloat(prevQty - newQty) / norm;
	if (deltaRatio > 0.35) deltaRatio = 0.35;
	if (deltaRatio < -0.35) deltaRatio = -0.35;
	float curModify = stf(refGoods.RndPriceModify) + deltaRatio * 0.18;
	int tradeType = TRADE_TYPE_NORMAL;
	if (CheckAttribute(refGoods, "TradeType")) tradeType = sti(refGoods.TradeType);
	float fMaxModify = 0.5;
	float fMinModify = -0.3;
	if (tradeType == TRADE_TYPE_IMPORT) fMinModify = -0.4;
	if (tradeType == TRADE_TYPE_CONTRABAND)
	{
		fMaxModify = 0.3;
		fMinModify = -1.5;
	}
	if (curModify < fMinModify) curModify = fMinModify;
	if (curModify > fMaxModify) curModify = fMaxModify;
	refGoods.RndPriceModify = curModify;
}

void AddStoreGoods(ref _refStore,int _Goods,int _Quantity)
{
	aref refGoods;
	string tmpstr = Goods[_Goods].name;
	makearef(refGoods,_refStore.Goods.(tmpstr));
	int q = 0;
	if( CheckAttribute(refGoods,"Quantity") ) {q = sti(refGoods.Quantity);}
	int nextQ = q + _Quantity;
	refGoods.Quantity = nextQ;
	if (_Quantity > 0) Store_RepriceGoodForStock(_refStore, _Goods, q, nextQ);
}

void RemoveStoreGoods(ref _refStore,int _Goods,int _Quantity)
{
	aref refGoods;
	string tmpstr = Goods[_Goods].name;
	makearef(refGoods,_refStore.Goods.(tmpstr));
	int q = 0;
	if( CheckAttribute(refGoods,"Quantity") ) q = sti(refGoods.Quantity);
	int nextQ = 0;
	if(q >= _Quantity) {nextQ = q - _Quantity;}
	refGoods.Quantity = nextQ;
	if (_Quantity > 0) Store_RepriceGoodForStock(_refStore, _Goods, q, nextQ);
}

int GetStoreGoodsQuantity(ref _refStore,int _Goods)
{
	if (_Goods == GOOD_AIRBURST) Store_EnsureAirburst(_refStore);
	if (_Goods == GOOD_DARTS) Store_EnsureDarts(_refStore);
	string tmpstr = Goods[_Goods].name;
	int q = 0;
	if( CheckAttribute(_refStore,"Goods."+tmpstr) )
		q = sti(_refStore.Goods.(tmpstr).Quantity);
	return q;
}
int GetStoreGoodsPrice(ref _refStore, int _Goods, int _PriceType, ref chref, int _qty)
{
	float _TradeSkill = GetSummonSkillFromNameToOld(chref,SKILL_COMMERCE); // 0..10.0
	aref refGoods;
	string tmpstr = Goods[_Goods].name;
	int basePrice = MakeInt(Goods[_Goods].Cost);
	if (!CheckAttribute(_refStore,"Goods."+tmpstr) ) return 0;
	makearef(refGoods,_refStore.Goods.(tmpstr));
 	int tradeType = MakeInt(refGoods.TradeType);

	float tradeModify = 1.0;

	switch (tradeType)
	{
		case TRADE_TYPE_NORMAL:
			tradeModify = 0.85 + stf(refGoods.RndPriceModify); //0.85
			break;
		case TRADE_TYPE_EXPORT:
			tradeModify = 0.55 + stf(refGoods.RndPriceModify); //0.55
			break;
		case TRADE_TYPE_IMPORT:
			tradeModify = 1.2 + stf(refGoods.RndPriceModify); //1.2
			break;
		case TRADE_TYPE_CONTRABAND:
			tradeModify = 2.4 + stf(refGoods.RndPriceModify); //2.4
			break;
		case TRADE_TYPE_AMMUNITION:
			//return basePrice; делаю все тоже, что и для нормального товара, а тип нужен, чтоб на корабле не скупали лишнее.
			tradeModify = 0.85 + stf(refGoods.RndPriceModify);
			break;  
		case TRADE_TYPE_CANNONS:
			tradeModify = 0.85 + stf(refGoods.RndPriceModify); //0.8
			break;	
	}

	float skillModify;
	if(_PriceType==PRICE_TYPE_BUY)
	{
		skillModify = 1.46 - _TradeSkill*0.019; // boal 20.01.2004
		if(tradeType == TRADE_TYPE_CANNONS) skillModify *= 3.0;
		if(CheckOfficersPerk(chref,"AdvancedCommerce"))	{ skillModify -= 0.2; }
		else
		{
			if(CheckOfficersPerk(chref,"BasicCommerce"))	{ skillModify -= 0.1; }
		}
	}
	else
	{
		skillModify = 0.69 + _TradeSkill*0.019; // boal
		if(tradeType == TRADE_TYPE_CANNONS) skillModify /= 3.0;
		if(CheckOfficersPerk(chref,"AdvancedCommerce"))	skillModify += 0.05;
	}

	// boal 23.01.2004 -->
	if (MakeInt(basePrice*tradeModify*skillModify + 0.5) < 1) return 1;
	// boal 23.01.2004 <--
    return WdmRecoveryQuote(refGoods, basePrice, tradeModify, skillModify, _qty);
}

// Finite per-hull player ledger shared by fleet orders and observer freight.
// The caller owns eligibility/contraband policy, statistics and elapsed time.
int Store_TradePlayerShip(ref captain, ref store, int good, int quantity, bool buy, int reserve)
{
    if (quantity < 1 || good < 0 || good >= GOODS_QUANTITY) return 0;
    int units = sti(Goods[good].Units);
    if (units < 1 || stf(Goods[good].Weight) <= 0.0) return 0;
    int current = GetCargoGoods(captain, good);
    int priceType = PRICE_TYPE_SELL;
    if (buy) priceType = PRICE_TYPE_BUY;
    int price = GetStoreGoodsPrice(store, good, priceType, pchar, 1);
    if (price < 1) return 0;
    if (!buy)
    {
        if (quantity > current) quantity = current;
        float exactProceeds = price * 1.0 * quantity / units;
        if (exactProceeds < 1.0 || exactProceeds >= 2000000001.0 - sti(pchar.Money)) return 0;
        int proceeds = makeint(exactProceeds);
        if (!RemoveCharacterGoodsSelf(captain, good, quantity)) return 0;
        AddStoreGoods(store, good, quantity);
        AddMoneyToCharacter(pchar, proceeds);
        return quantity;
    }
    int stock = GetStoreGoodsQuantity(store, good);
    if (quantity > stock) quantity = stock;
    int room = GetGoodQuantityByWeight(good, GetCargoFreeSpace(captain));
    if (quantity > room) quantity = room;
    int budget = sti(pchar.Money) - reserve;
    if (budget <= 0) return 0;
    if (price * 1.0 * quantity / units > budget)
        quantity = makeint(budget * 1.0 * units / price);
    if (quantity < 1) return 0;
    float exactCost = price * 1.0 * quantity / units;
    int cost = makeint(exactCost);
    if (cost < exactCost) cost++;
    if (cost < 1 || cost > budget) return 0;
    AddCharacterGoodsSimple(captain, good, quantity);
    if (GetCargoGoods(captain, good) != current + quantity)
    {
        SetCharacterGoods(captain, good, current);
        Trace("Store_TradePlayerShip: cargo rejected; cash and store retained");
        return 0;
    }
    RemoveStoreGoods(store, good, quantity);
    AddMoneyToCharacter(pchar, -cost);
    return quantity;
}

// обратное преобразование цены в RndPriceModify
float GetStoreGoodsRndPriceModify(ref _refStore, int _Goods, int _PriceType, ref chref, int _price)
{
    float skillModify;
	float _TradeSkill = GetSummonSkillFromNameToOld(chref,SKILL_COMMERCE);
	aref refGoods;
	string tmpstr = Goods[_Goods].name;
	int basePrice = MakeInt(Goods[_Goods].Cost);
	if (!CheckAttribute(_refStore,"Goods."+tmpstr) ) return 0;
	makearef(refGoods,_refStore.Goods.(tmpstr));
 	int tradeType = MakeInt(refGoods.TradeType);

	float tradeModify = 1.0;

    if(_PriceType==PRICE_TYPE_BUY)
	{
		skillModify = 1.46 - _TradeSkill*0.019;
		if(CheckOfficersPerk(chref,"AdvancedCommerce"))	{ skillModify -= 0.2; }
		else
		{
			if(CheckOfficersPerk(chref,"BasicCommerce"))	{ skillModify -= 0.1; }
		}
	}
	else
	{
		skillModify = 0.69 + _TradeSkill*0.019;
		if(CheckOfficersPerk(chref,"AdvancedCommerce"))	skillModify += 0.05;
	}
	tradeModify = makefloat(_price) / (basePrice*skillModify);
	
	switch (tradeType)
	{
		case TRADE_TYPE_NORMAL:
			tradeModify = tradeModify - 0.85;
			break;
		case TRADE_TYPE_EXPORT:
			tradeModify = tradeModify - 0.55; //0.55;
			break;
		case TRADE_TYPE_IMPORT:
			tradeModify = tradeModify - 1.2; //1.2;
			break;
		case TRADE_TYPE_CONTRABAND:
			tradeModify = tradeModify - 2.4; //2.4;
			break;
		case TRADE_TYPE_AMMUNITION:
			tradeModify = tradeModify - 0.85;
			break;
		case TRADE_TYPE_CANNONS:
			tradeModify = tradeModify - 0.85;
			break;	
	}
	 // может быть минусом, а что делать :(
    return tradeModify;
}
// <--
string GetStoreGoodsType(ref _refStore,int _Goods)
{
	string tmpstr = Goods[_Goods].name;
	int tradeType = TRADE_TYPE_NORMAL;
	if( CheckAttribute(_refStore,"Goods."+tmpstr) ) {
		tradeType = sti(_refStore.Goods.(tmpstr).TradeType);
	}

	switch(tradeType)
	{
	case TRADE_TYPE_NORMAL:
		return TRADE_TYPE_NORMAL_NAME;
		break;
	case TRADE_TYPE_EXPORT:
		return TRADE_TYPE_EXPORT_NAME;
		break;
	case TRADE_TYPE_IMPORT:
		return TRADE_TYPE_IMPORT_NAME;
		break;
	case TRADE_TYPE_CONTRABAND:
		return TRADE_TYPE_CONTRABAND_NAME;
		break;
	case TRADE_TYPE_AMMUNITION:
		return TRADE_TYPE_AMMUNITION_NAME;
		break;
	case TRADE_TYPE_CANNONS:   //new boal
		return TRADE_TYPE_CANNONS_NAME;
		break;		
	}
	Trace("Missing trade type");
	return TRADE_TYPE_NORMAL_NAME;
}

bool GetStoreGoodsUsed(ref _refStore,int _Goods)
{
	string tmpstr = Goods[_Goods].name;
	if( !CheckAttribute(_refStore,"Goods."+tmpstr) ) return false;
	if( sti(_refStore.Goods.(tmpstr).NotUsed)==true ) return false;
	if( sti(_refStore.Goods.(tmpstr).TradeType) == TRADE_TYPE_CONTRABAND )
	{	if( !CheckOfficersPerk(GetMainCharacter(),"Trustworthy") ) return false;
	}
	return true;
}

void SetStoresTradeUsed(int StoreNum,int GoodsNum,bool goodsUsed)
{
	string tmpstr = Goods[GoodsNum].Name;
	Stores[StoreNum].Goods.(tmpstr).NotUsed = !goodsUsed;
}

int storeDayUpdateCnt = -1;
int storeDayUpdateSteps = 1;
void StoreDayUpdateStart()
{	
	if(storeDayUpdateCnt >= 0) return;
	storeDayUpdateSteps = 1;
	if (CheckAttribute(&Stores[SHIP_STORE], "MarketUpdate.control_year"))
	{
		storeDayUpdateSteps = GetNpcQuestPastDayParam(&Stores[SHIP_STORE], "MarketUpdate");
		if (storeDayUpdateSteps < 0) storeDayUpdateSteps = 0;
	}
	SaveCurrentNpcQuestDateParam(&Stores[SHIP_STORE], "MarketUpdate");
	if (storeDayUpdateSteps == 0) return;
	storeDayUpdateCnt = 0;
	PostEvent("EvStoreDayUpdate", 30);
	Event("EvSituationsUpdate", "l", 0);   // прочие суточные события вызываются ровно один раз
}

void StoreDayUpdate()
{
	if(storeDayUpdateCnt >= 0)
	{
		for (int marketStep = 0; marketStep < storeDayUpdateSteps; marketStep++)
		{
			UpdateStore(&Stores[storeDayUpdateCnt], storeDayUpdateSteps - marketStep - 1);
		}
		storeDayUpdateCnt++;
		if(storeDayUpdateCnt >= STORE_QUANTITY) storeDayUpdateCnt = -1;
		PostEvent("EvStoreDayUpdate", 30);
	}
}

void UpdateStore(ref pStore, int recoveryOffset)
{
	Store_EnsureAirburst(pStore);
	Store_EnsureDarts(pStore);
	int recoveryColony = WdmRecoveryStoreColony(pStore);
	if (!WdmRecoveryAdmitDay(recoveryColony, recoveryOffset)) return;
    GreatRecipe_StoreDaily(pStore, recoveryOffset);
	aref gref, curref;
	makearef(gref, pStore.Goods);
	int delta, oldQty;
	string tmpstr, nsale;
    float rateInc = 0.0;
    
	for(int i=0; i<GOODS_QUANTITY; i++)
	{
		tmpstr = Goods[i].name;
        if (i == GOOD_AIRBURST && pStore.Colony == "Pirates") continue;
		if (!CheckAttribute(gref,tmpstr) ) continue;		
		makearef(curref, gref.(tmpstr));
        // пересмотр системы 24.01.08. Новая - "круги на воде"
        oldQty = sti(curref.Quantity);
        delta = makeint((oldQty - sti(curref.Norm))/7);
        curref.Quantity = oldQty - delta + (rand(2) - 1)*rand(sti(sti(curref.Norm)/100));

		if( sti(pStore.Goods.(tmpstr).TradeType) == TRADE_TYPE_CANNONS )
		{
			curref.Quantity = oldQty - delta + (rand(2) - 1)*rand(sti(sti(curref.Norm) * 3/100));

		}
        
        curref.Quantity = WdmRecoveryRefill(recoveryColony, i, oldQty, sti(curref.Quantity), recoveryOffset);
        if (sti(curref.Quantity) < 0) curref.Quantity = 0;
		if(stf(curref.Norm) > 0.0)
		{
			rateInc = stf(curref.Quantity) / stf(curref.Norm);
		}	
        
		if (abs(rateInc - 1) < 0.015 )
		{  // нормализация время от времени
		    curref.RndPriceModify = curref.NormPriceModify;
		}
		else
		{
			curref.RndPriceModify = AddPriceModify(stf(curref.RndPriceModify), sti(curref.TradeType), rateInc);
		}
	}
	WdmRecoveryFortDay(recoveryColony, pStore, recoveryOffset);
	WdmEconomyDailyTick(recoveryColony);
}

float AddPriceModify(float curModify, int tradeType, float rateInc)
{
	float fMaxModify = 0.5;
	float fMinModify = -0.3;
	float delta = rand(7)/1000.0; //0.005*frnd();
	
	switch(tradeType)
	{
		case TRADE_TYPE_IMPORT:
		     fMinModify = -0.4;
             break;

		case TRADE_TYPE_CONTRABAND:
		     fMaxModify = 0.3;
		     fMinModify = -1.5;
             break;
	}
	if (rateInc <= 0.965)
	{
		curModify += delta;
	}
	else
	{
		if (rateInc >= 1.035)
        {
			curModify -= delta;
		}
		/*else
		{
		    if (rateInc >= 1.005)
		    {
		        curModify += delta;
		    }
		    else
		    {
		        if (rateInc <= 0.995)
			    {
			        curModify -= delta;
			    }
		    }
		} */
	}

	if(curModify < fMinModify)
	    curModify = fMinModify;

	if(curModify > fMaxModify)
        curModify = fMaxModify;

	return curModify;
}

int GetProductGoods(int tradeType,bool bLarge, int _i)
{
	// boal 27.01.2004 -->
    int rate = 1;
    if ((_i==GOOD_GOLD) || (_i==GOOD_SILVER) || (_i==GOOD_WEAPON) || (_i==GOOD_MEDICAMENT))//|| i==GOOD_FOOD
	{
	   rate = 6;
	}
	// boal 27.01.2004 <--
    if (!bLarge)
	{
	    rate = rate * 2;
	}
    switch(tradeType)
	{
		// boal 25.01.2004 -->
        case TRADE_TYPE_NORMAL:		return makeint((20 + rand(10)*10) / rate);	break;
        case TRADE_TYPE_AMMUNITION:	return makeint((20 + rand(10)*10) / rate);	break;
		case TRADE_TYPE_EXPORT:		return makeint( (20 + rand(10)*10) / rate);	break;
		case TRADE_TYPE_IMPORT:		return makeint( (10+ rand(6)*10) / rate);	break;
		case TRADE_TYPE_CONTRABAND: return rand(20);	break;
		case TRADE_TYPE_CANNONS:    return rand(15);	break;
		// boal 25.01.2004 <--
	}

	return 0;
}

int GetConsumeGoods(int tradeType,bool bLarge, int _i)
{
	// boal 27.01.2004 -->
    int rate = 1;
    if ((_i==GOOD_GOLD) || (_i==GOOD_SILVER) || (_i==GOOD_WEAPON) || (_i==GOOD_MEDICAMENT))//|| i==GOOD_FOOD
	{
	   rate = 6;
	}
	// boal 27.01.2004 <--
	if (!bLarge)
	{
	    rate = rate * 2;
	}
	switch(tradeType)
	{
		// boal 25.01.2004 -->
        case TRADE_TYPE_NORMAL:		return makeint((20 + rand(10)*10) / rate);	break;
        case TRADE_TYPE_AMMUNITION:		return makeint((20 + rand(10)*10) / rate);	break;
		case TRADE_TYPE_EXPORT:		return makeint((10 + rand(6)*10) / rate);	break;
		case TRADE_TYPE_IMPORT:		return makeint((20+rand(10)*10) / rate);	break;
		case TRADE_TYPE_CONTRABAND: return 50+rand(100);	break;
		case TRADE_TYPE_CANNONS: return rand(14);	break;
		// boal 25.01.2004 <--
	}

	return 0;
}

void FillShipStore( ref chr)
{
	ref pRef = &stores[SHIP_STORE];
	// boal все лишнее убрал, просто сбросить RndPriceModify   в 1 и все, тк иначе затаривание будет
	int iQuantity = 0;
	string goodName;
	
	for(int i = 0; i<GOODS_QUANTITY; i++)
	{
		iQuantity = GetCargoGoods(chr, i); 
		SetStoreGoods(pref, i, iQuantity);

		goodName = Goods[i].name;
		pRef.Goods.(goodName).RndPriceModify = 1.0;
	}
}

int FindStore(string sColony)
{
	for(int i = 0; i < STORE_QUANTITY; i++)
	{
		if (Stores[i].colony == sColony)
		{
			return i;
		}
	}
	return -1;
}

void CheckForGoodsSpoil(aref chr)
{
	int iGoodsQ = 0;
	for(int i = 0; i < GOODS_QUANTITY; i++)
	{
		iGoodsQ = GetCargoGoods(chr, i);
		if(iGoodsQ > 0)
		{
			if(CheckAttribute(&Goods[i], "AfraidWater"))
			{
				if(sti(Goods[i].AfraidWater) > 0)
				{
					iGoodsQ = iGoodsQ - sti(Goods[i].AfraidWater);
					if(iGoodsQ < 0)
					{
						iGoodsQ = 0;
					}
					SetCharacterGoods(chr, i, iGoodsQ);
				}
			}
		}
	}
}

int GetStoreFreeSpace(object refStore)
{
	int iGoodsQ = 0;
	int iWeight = 0;
	for(int i = 0; i < GOODS_QUANTITY; i++)
	{
		iGoodsQ = GetStoreGoodsQuantity(refStore, i);
		iWeight = iWeight + iGoodsQ * stf(Goods[i].weight);
	}
	return iWeight;
}

// boal -->
string GetGoodsNameAlt(int idx)
{
    string ret;
    int iSeaGoods = LanguageOpenFile("ShipEatGood.txt");
    ret = LanguageConvertString(iSeaGoods, "seg_" + Goods[idx].Name);
    LanguageCloseFile(iSeaGoods);

    return ret;
}
// запоминаем цены в ГГ
void SetPriceListByStoreMan(ref rchar)   //rchar - это колония
{
    ref refStore, nulChr;
    string attr1, sGoods;
    int i, tradeType;
    string tmpstr;
    aref   refGoods;

    nulChr = &NullCharacter;

    if (sti(rchar.StoreNum) >= 0)
    {
        refStore = &stores[sti(rchar.StoreNum)];

        attr1 = rchar.id; // ветка, где храним цены
        for (i = 0; i < GOODS_QUANTITY; i++)
        {
            sGoods = "Gidx" + i;

        	tmpstr = Goods[i].name;
        	tradeType = 0;
        	if (CheckAttribute(refStore,"Goods."+tmpstr))
        	{
        	   makearef(refGoods, refStore.Goods.(tmpstr));
         	   tradeType = MakeInt(refGoods.TradeType);
         	}
            nulChr.PriceList.(attr1).(sGoods).tradeType = tradeType; // тип торговли
            //attr2  = "Buy" + i;
            nulChr.PriceList.(attr1).(sGoods).Buy  = GetStoreGoodsPrice(refStore, i, PRICE_TYPE_BUY, pchar, 1);
            if (tradeType == TRADE_TYPE_CONTRABAND && !bBettaTestMode)
            {
                nulChr.PriceList.(attr1).(sGoods).Buy  = "???";
            }
            //attr2  = "Sell" + i;
            nulChr.PriceList.(attr1).(sGoods).Sell = GetStoreGoodsPrice(refStore, i, PRICE_TYPE_SELL, pchar, 1);
            if (tradeType == TRADE_TYPE_CONTRABAND && !bBettaTestMode)
            {
                nulChr.PriceList.(attr1).(sGoods).Sell  = "???";
            }
            //attr2  = "Qty" + i;
            nulChr.PriceList.(attr1).(sGoods).Qty  = GetStoreGoodsQuantity(refStore, i);
            if (tradeType == TRADE_TYPE_CONTRABAND && !bBettaTestMode)
            {
                nulChr.PriceList.(attr1).(sGoods).Qty  = "???";
            }
        }
        nulChr.PriceList.(attr1).AltDate = GetQuestBookDataDigit();
    }
}
// нулим магазин при захвате города эскадрой
void SetNull2StoreMan(ref rchar)
{
    ref refStore;
    int i;
    string tmpstr

    if (sti(rchar.StoreNum) >= 0)
    {
        refStore = &stores[sti(rchar.StoreNum)];

        for (i = 0; i < GOODS_QUANTITY; i++)
        {
            tmpstr = Goods[i].name;
        	if( CheckAttribute(refStore,"Goods."+tmpstr) )
        	{
        		refStore.Goods.(tmpstr).Quantity = 0;
            }
        }
    }
}
// делим колво товара - остаток для грабежа rchar - это колония
void SetNull2StoreManPart(ref rchar, float part)
{
    ref refStore;
    int i;
    string tmpstr

    if (sti(rchar.StoreNum) >= 0)
    {
        refStore = &stores[sti(rchar.StoreNum)];

        for (i = 0; i < GOODS_QUANTITY; i++)
        {
            tmpstr = Goods[i].name;
        	if (CheckAttribute(refStore,"Goods."+tmpstr) )
        	{
        		refStore.Goods.(tmpstr).Quantity = makeint(sti(refStore.Goods.(tmpstr).Quantity) / part);
            }
        }
    }
}

// нулим ростовщиков
void SetNull2Deposit(string _city)
{
    if (CheckAttribute(Pchar, "quest.Deposits." + _city))
    {
        Log_Info("Все вклады у ростовщика в городе " + GetCityName(_city) + " пропали.");
        DeleteAttribute(Pchar, "quest.Deposits." + _city);
    }
}

// утилиты работы со складом --> ugeen  28.01.10
void SetStorageGoods(ref _refStore,int _Goods,int _Quantity)
{
	string tmpstr = Goods[_Goods].name;
	_refStore.Storage.Goods.(tmpstr).Quantity = _Quantity;
}

void AddStorageGoods(ref _refStore,int _Goods,int _Quantity)
{
	aref refGoods;
	string tmpstr = Goods[_Goods].name;
	makearef(refGoods,_refStore.Storage.Goods.(tmpstr));
	int q = 0;
	if( CheckAttribute(refGoods,"Quantity") ) {q = sti(refGoods.Quantity);}
	refGoods.Quantity = q +_Quantity;
}

void RemoveStorageGoods(ref _refStore,int _Goods,int _Quantity)
{
	aref refGoods;
	string tmpstr = Goods[_Goods].name;
	makearef(refGoods,_refStore.Storage.Goods.(tmpstr));
	int q = 0;
	if( CheckAttribute(refGoods,"Quantity") ) q = sti(refGoods.Quantity);
	if(q<_Quantity) {refGoods.Quantity = 0;}
	else {refGoods.Quantity = q - _Quantity;}
}

int GetStorageGoodsQuantity(ref _refStore,int _Goods)
{
	aref refGoods;
	string tmpstr = Goods[_Goods].name;
	makearef(refGoods,_refStore.Storage.Goods.(tmpstr));
	int q = 0;
	if( CheckAttribute(_refStore,"Storage.Goods."+tmpstr) && CheckAttribute(refGoods,"Quantity"))
	{
		q = sti(_refStore.Storage.Goods.(tmpstr).Quantity);
	}	
	return q;
}

int GetStorageUsedWeight(object refStore)
{
	int iGoodsQ = 0;
	int iWeight = 0;
	for(int i = 0; i < GOODS_QUANTITY; i++)
	{
		iGoodsQ = GetStorageGoodsQuantity(refStore, i);
		iWeight = iWeight + GetGoodWeightByType(i, iGoodsQ)
	}
	return iWeight;
}

int GetStorage(string sColony)
{
	for(int i = 0; i < STORE_QUANTITY; i++)
	{
		if (Stores[i].colony == sColony)
		{
			return i;
		}
	}
	return -1;
}
// <-- ugeen
