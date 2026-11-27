
#include "seadogs.c"
int fakeRel;
int squad;
bool hasSea;
int QASquad(int s){if(s==0) return squad;return -1;}
bool QAHasSea(){return hasSea;}
int QARelation(){return fakeRel;}
int Run(){
 nMainCharacterIndex=0; squad=2;hasSea=true;
 object c;
 SetEventHandler("QAF","procGetPhonkFlagVisual",0);
 Event("QAF","a",&c); if(BI_phonkFlagVisual!=0)return 51;
 c.index=-1;Event("QAF","a",&c); if(BI_phonkFlagVisual!=0)return 52;
 c.index=0;Event("QAF","a",&c); if(BI_phonkFlagVisual!=1)return 53;
 c.index=2;fakeRel=RELATION_ENEMY;Event("QAF","a",&c); if(BI_phonkFlagVisual!=1)return 54;
 c.index=4;fakeRel=RELATION_FRIEND;Event("QAF","a",&c); if(BI_phonkFlagVisual!=4)return 55;
 fakeRel=RELATION_ENEMY;Event("QAF","a",&c); if(BI_phonkFlagVisual!=2)return 56;
 fakeRel=RELATION_NEUTRAL;Event("QAF","a",&c); if(BI_phonkFlagVisual!=3)return 57;
 hasSea=false;Event("QAF","a",&c); if(BI_phonkFlagVisual!=0)return 58;
 return 0;
}