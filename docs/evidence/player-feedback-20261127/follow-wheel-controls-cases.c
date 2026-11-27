// Execute the actual control registration and group lock functions in the Script VM.
#include "seadogs.c"
bool forwardLocked, backwardLocked;
bool spectatorInLocked, spectatorOutLocked;
int wheelUpCode, wheelDownCode;
int QARegister(string name)
{
    if (name == "Phonk_FollowZoomIn") return 91;
    if (name == "Phonk_FollowZoomOut") return 92;
    return 90;
}
void QAMap(int control, int code)
{
    if (control == 91) wheelUpCode = code;
    if (control == 92) wheelDownCode = code;
}
void QAFlags(int control, int flags) {}
void QALock(string name, bool locked)
{
    if (name == "ShipCamera_Forward") forwardLocked = locked;
    if (name == "ShipCamera_Backward") backwardLocked = locked;
    if (name == "Phonk_FollowZoomIn") spectatorInLocked = locked;
    if (name == "Phonk_FollowZoomOut") spectatorOutLocked = locked;
}
int Run()
{
    objControlsState.key_codes.VK_MWHEEL_UP = 258;
    objControlsState.key_codes.VK_MWHEEL_DOWN = 259;
    objControlsState.key_codes.KEY_F = 70;
    objControlsState.key_codes.KEY_G = 71;
    objControlsState.keygroups.Sailing3Pers.DartImpactCamera = "KEY_9";
    objControlsState.keygroups.Sailing3Pers.DartImpactCamera.state = 0;
    objControlsState.keygroups.Sailing3Pers.ShipCamera_Forward = "KEY_F";
    objControlsState.keygroups.Sailing3Pers.ShipCamera_Backward = "KEY_G";
    DartView_InitControls();
    if (wheelUpCode != 258 || wheelDownCode != 259) return 41;
    if (!sti(objControlsState.keygroups.Sailing1Pers.Phonk_FollowZoomIn.invisible) ||
        !sti(objControlsState.keygroups.Sailing1Pers.Phonk_FollowZoomOut.invisible)) return 42;
    if (objControlsState.keygroups.Sailing1Pers.DartImpactCamera != "KEY_9") return 43;
    FreezeGroupControls("Sailing3Pers", true);
    FreezeGroupControls("Sailing1Pers", false);
    if (!forwardLocked || !backwardLocked || spectatorInLocked || spectatorOutLocked) return 44;
    FreezeGroupControls("Sailing1Pers", true);
    FreezeGroupControls("Sailing3Pers", false);
    if (forwardLocked || backwardLocked || !spectatorInLocked || !spectatorOutLocked) return 45;
    if (objControlsState.keygroups.Sailing3Pers.ShipCamera_Forward != "KEY_F" ||
        objControlsState.keygroups.Sailing3Pers.ShipCamera_Backward != "KEY_G") return 46;
    if (CheckAttribute(&objControlsState, "keygroups.Sailing1Pers.ShipCamera_Forward") ||
        CheckAttribute(&objControlsState, "keygroups.Sailing1Pers.ShipCamera_Backward")) return 47;
    return 0;
}
