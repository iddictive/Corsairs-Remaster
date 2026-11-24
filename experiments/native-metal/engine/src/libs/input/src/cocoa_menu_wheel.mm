#import <AppKit/AppKit.h>
#include "menu_wheel.hpp"

namespace storm
{
int CocoaMenuWheelRows(MenuWheelGesture &gesture, int fallback, float sdlY, uint32_t timestamp)
{
    // SDL2 calls the event watch synchronously inside -scrollWheel:. Its
    // public wheel event drops AppKit's precise-device and momentum flags.
    if (![NSThread isMainThread]) return fallback;
    NSEvent *event = NSApp.currentEvent;
    if (event.type != NSEventTypeScrollWheel) return fallback;
    if (!event.hasPreciseScrollingDeltas)
    {
        gesture = {};
        return static_cast<int>(sdlY); // SDL's Cocoa backend emits whole detents.
    }
    if (event.momentumPhase != NSEventPhaseNone ||
        (event.phase & (NSEventPhaseEnded | NSEventPhaseCancelled)))
    {
        gesture = {};
        return 0;
    }
    return gesture.direct(static_cast<float>(event.scrollingDeltaY), timestamp,
                          (event.phase & NSEventPhaseBegan) != 0);
}
} // namespace storm
