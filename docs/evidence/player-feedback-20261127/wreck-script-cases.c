
#include "seadogs.c"
int aftershockReports;
int wreckParticles;
int wreckSchedules;
string actualAlias;
void QABoom(float x,float y,float z,string alias){aftershockReports++; actualAlias=alias;}
int QAClass(ref ignored){ return 1; }
void QANext(string evt,int ms,string format,int index){wreckSchedules++;}
void QAParticle(string n,float x,float y,float z,float nx,float ny,float nz,int t){wreckParticles++;}
int Run(){
    nMainCharacterIndex=0; Characters[0].index=0;
    Characters[0].Ship.Pos.x=1; Characters[0].Ship.Pos.z=1;
    Characters[0].Ship.BoxSize.x=1; Characters[0].Ship.BoxSize.y=1; Characters[0].Ship.BoxSize.z=1;
    Characters[0].Ship.Ang.y=0;
    InterfaceStates.Launched=0; bSeaActive=true; bSeaReloadStarted=false; bAbordageStarted=false;
    SetEventHandler("QA_WRECK","Ship_DetonateSmall",0);
    Event("QA_WRECK","l",0);
    Characters[0].Ship.Pos.y=-3; Event("QA_WRECK","l",0);
    Characters[0].Ship.Pos.y=-8; Event("QA_WRECK","l",0);
    Characters[0].Ship.Pos.y=1; bSeaReloadStarted=true; Event("QA_WRECK","l",0);
    bSeaReloadStarted=false; bSeaActive=false; Event("QA_WRECK","l",0);
    bSeaActive=true; bAbordageStarted=true; Event("QA_WRECK","l",0);
    bAbordageStarted=false; InterfaceStates.Launched=1; Event("QA_WRECK","l",0);
    if(wreckSchedules!=0 || wreckParticles!=0 || aftershockReports!=0) return 41;
    InterfaceStates.Launched=0; Event("QA_WRECK","l",0);
    if(wreckSchedules!=1 || wreckParticles!=1 || aftershockReports!=1 || actualAlias!="ship_wreck_aftershock") return 42;
    Characters[0].Ship.Pos.y=-4; Event("QA_WRECK","l",0);
    if(wreckSchedules!=1 || wreckParticles!=1 || aftershockReports!=1) return 43;
    return 0;
}
