// Disposable test driver: expand the old/new expected labels, and bind the seams described in README.md.
#include "interface/debuger.c"
string actualInfo;
string actualSpawn;
string actualNotice;
void QANode(string n,bool enabled) {}
void QAInfo(string n,string line) {if(n=="DEBUGER_INFO") actualInfo=line;}
void QASpawn(string line) {actualSpawn=line;}
void QANotice(string line) {actualNotice=line;}
void QATable(string n) {}
int Run() {
 nMainCharacterIndex=0; makeref(pchar, Characters[0]);
 bSeaActive=true; bAbordageStarted=false; InterfaceStates.Launched=0;
 Sea.Phonk.Active=1; Sea.Phonk.Weapon=7; Sea.Phonk.MissileType=0;
 Sea.Phonk.MissileWarhead=PHONK_WARHEAD_THERMOBARIC;
 PhonkMissileSettings=true; PhonkMissileSection=1;
 SetEventHandler("QAPick","PhonkMissile_TableClick",0);
 SetEventHandler("QACycle","ProcessControls",0);
 Event("QAPick","sl","PHONK_MISSILES",5);
 if(sti(Sea.Phonk.MissileWarhead)!=PHONK_WARHEAD_TANDEM) return 71;
 if(GameInterface.PHONK_MISSILES.tr6.td1.str != "__TITLE__ [выбрана]") return 72;
 if(GameInterface.PHONK_MISSILES.tr5.td1.str != "Термобарическая" || GameInterface.PHONK_MISSILES.tr7.td1.str != "Случайная" || CheckAttribute(&GameInterface,"PHONK_MISSILES.tr8")) return 73;
 if(strcut(actualInfo,0,strlen("Выбрана: __LOWER__")-1)!="Выбрана: __LOWER__") return 74;
 GetCurrentCharge();
 if(BattleInterface.textinfo.Ammo.text != "8: Кинжал (__LOWER__)") return 75;
 PhonkMissileSection=3; pchar.SeaPhonk.Spawn.Custom=0; pchar.SeaPhonk.Spawn.ShipClass=1; pchar.SeaPhonk.Spawn.MissileType=0; pchar.SeaPhonk.Spawn.Distance=0; pchar.SeaPhonk.Spawn.Warhead=PHONK_WARHEAD_TANDEM;
 PhonkMissile_Refresh();
 if(actualSpawn!="#БЧ: __LOWER__") return 76;
 Sea.Phonk.MissileWarhead=PHONK_WARHEAD_THERMOBARIC;
 Event("QACycle","s","Phonk_NuclearPower");
 if(actualNotice!="Боеголовка: __LOWER__" || sti(Sea.Phonk.MissileWarhead)!=PHONK_WARHEAD_TANDEM) return 77;
 Event("QACycle","s","Phonk_NuclearPower");
 if(actualNotice!="Боеголовка: случайная" || sti(Sea.Phonk.MissileWarhead)!=5) return 78;
 GetCurrentCharge();
 if(BattleInterface.textinfo.Ammo.text != "8: Кинжал (случайная)") return 79;
 return 0;
}
