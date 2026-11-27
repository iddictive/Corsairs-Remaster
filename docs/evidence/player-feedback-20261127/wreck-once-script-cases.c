// Driver for the real Script VM. The runner intercepts only scheduling and VFX output.
#include "seadogs.c"

int initialBursts, initialParticles, delayedReports, delayedParticles, scheduled;
string reportedAlias;

void QASerious(float x, float y, float z) { initialBursts++; }
void QABoom(float x, float y, float z, string alias) { delayedReports++; reportedAlias = alias; }
void QANext(string evt, int ms, string format, int index) { scheduled++; }
int QAClass(ref ignored) { return 1; }
void QAParticle(string name, float x, float y, float z, float nx, float ny, float nz, int lifetime)
{
    if (name == "blast_inv") initialParticles++;
    if (name == "blast") delayedParticles++;
}

void QAPlace(int index, float height)
{
    Characters[index].index = index;
    Characters[index].Ship.Pos.x = 1;
    Characters[index].Ship.Pos.y = height;
    Characters[index].Ship.Pos.z = 1;
    Characters[index].Ship.BoxSize.x = 1;
    Characters[index].Ship.BoxSize.y = 1;
    Characters[index].Ship.BoxSize.z = 1;
    Characters[index].Ship.Ang.y = 0;
}

int Run()
{
    nMainCharacterIndex = 0;
    bSeaActive = true;
    bSeaReloadStarted = false;
    bAbordageStarted = false;
    InterfaceStates.Launched = 0;
    SetEventHandler("QA_WRECK_ONCE", "Ship_DetonateSmall", 0);
    QAPlace(0, 1.0);
    QAPlace(1, 1.0);
    QAPlace(2, -3.0);

    // Preserve the originating event and initial multi-emitter appearance.
    Ship_Detonate(&Characters[0], true, false);
    if (initialBursts != 1 || initialParticles < 1 || scheduled != 1 || delayedReports != 0) return 40;
    Characters[0].Ship.Sink.Speed.y = 0.27;
    Characters[1].Ship.Sink.Speed.y = 0.25;
    Characters[2].Ship.Sink.Speed.y = 0.28;
    Event("QA_WRECK_ONCE", "l", 0);
    if (delayedReports != 1 || delayedParticles != 1 || reportedAlias != "ship_wreck_aftershock") return 41;
    Event("QA_WRECK_ONCE", "l", 0);
    Event("QA_WRECK_ONCE", "l", 0);
    if (delayedReports != 1 || delayedParticles != 1 || scheduled != 1) return 42;

    // Two distinct wrecks may still each emit one accent; the gate is local to the hull.
    Event("QA_WRECK_ONCE", "l", 1);
    if (delayedReports != 2 || delayedParticles != 2 || scheduled != 1) return 43;
    Event("QA_WRECK_ONCE", "l", 2);
    QAPlace(2, 1.0);
    Event("QA_WRECK_ONCE", "l", 2);
    if (delayedReports != 2 || delayedParticles != 2 || scheduled != 1) return 44;

    // The same reset used by the live ship mount prevents a stale callback on a reused index.
    DeleteAttribute(&Characters[1], "Ship.Sink");
    Event("QA_WRECK_ONCE", "l", 1);
    if (delayedReports != 2) return 45;
    Characters[1].Ship.Sink.Speed.y = 0.25;
    bSeaReloadStarted = true;
    Event("QA_WRECK_ONCE", "l", 1);
    if (delayedReports != 2) return 46;
    bSeaReloadStarted = false;
    InterfaceStates.Launched = 1;
    Event("QA_WRECK_ONCE", "l", 1);
    if (delayedReports != 2) return 47;
    InterfaceStates.Launched = 0;
    Event("QA_WRECK_ONCE", "l", 1);
    if (delayedReports != 3 || delayedParticles != 3 || scheduled != 1) return 48;

    // An intentionally immediate-only authored burst does not start an aftershock.
    Ship_Detonate(&Characters[0], false, false);
    if (initialBursts != 2 || scheduled != 1 || delayedReports != 3) return 49;
    return 0;
}
