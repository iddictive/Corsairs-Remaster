# Sea lighting and frame pacing, local Mac, 23 November 2026

The ordinary played **Corsairs Iddictive Remaster.app** received eight script files
by the standard selective gameplay transaction. Its separately verified native
executable stayed at SHA-256
`07431960b86f1ca1f4ad60b73a28bc567f62d7a49effc8efd9a69162bf5855ff`.
A post-install launch through the installed executable and installed scripts
loaded the copied 07:36 save, passed the three focused checks, rendered 500 sea
frames and exited normally. Both delivery reports were zero pending; the full
app passed `codesign --verify --deep --strict`. All 16 player save/config files
matched their starting hashes. This is a local working-tree patch, not a release
or a Git push.

## What changed

- At sea, twilight and night gain a cool ambient fill and matching atmospheric
  colour through the existing native hourly palette. Direct sun, authored storm
  colours, UI and lantern emission are not globally brightened.
- Choosing a wave preset no longer writes a grey tint over the hourly panorama
  and turns it black at 02:00. Two visits to an hour no longer author different
  sky colours simply because of the time of entry.
- Atlas shorelines and their mirrored models both use the native fog value.
  Loading each of the three sea scenes previously logged 54 missing-island-density
  script errors; the same check now logs zero.
- Sky tint is evaluated when its input clock advances, initially and at calendar
  updates, instead of searching the weather table every frame for the same colour.
  Native panorama rotation remains continuous.
- Sun, moon and lens textures are no longer regenerated at every calendar tick.
  A changed preset, half-hour slot, date, location, storm, sky visibility or
  scripted shore-moon condition refreshes them; creating the entity forces refresh.
- The wind/wave material is prepared once per scene, preserving the alternate
  cabin/location entry points, storm-water override, wave amplitudes, geometry,
  draw distance and simulation. No quality setting was changed.
- The same sea quick-action hint no longer resets the native icon and text every
  frame. Rebuilding the HUD republishes the current action even when the name is
  unchanged. An inactive coordinate quest no longer enqueues an empty event.

## Evidence and limits

[Raw frame intervals](frame-times.csv) and [per-run summaries](measurements.json):
Apple M5 Max, 2056×1329, windowed at the player's rendering resolution. VSync on,
120 FPS cap, no upscaling or MSAA, modern water/lighting and existing shadows.
The complete executable (above), PROGRAM, resources and saved cameras were used.
Each run used its own copied SAVE/options/INI and its own userdata directory. The
development build was used only for the separate hidden image/counter replay;
it did **not** replace the installed executable.

The primary comparison is Puerto Rico at 07:36 with an existing saved native
weather state. Order A/B/B/A, two full launches per version; 500 consecutive
loaded, non-transition sea frames per launch; first 100 excluded. A temporary
startup root requested the normal `evntLoad` event, logged the engine's real
(integer millisecond) delta once per sea frame and exited. Selected candidate
scripts were projected with the canonical runtime encoding; everything else
resolved to the installed app. No test hook was delivered. The measure is
game-loop cadence with VSync, not GPU command duration or compositor scan-out.

| 800 measured frames per version | Before | After |
|---|---:|---:|
| Median | 11 ms | 11 ms |
| 95th / 99th percentile, nearest rank | 21 / 27 ms | 19 / 26 ms |
| Frames at or above 20 ms | 44 | 36 |
| Mean frame time | 12.46 ms | 12.23 ms |
| FPS from total elapsed time | 80.27 | 81.77 |

This is a modest improvement to the tail on this save; the common frame did
not get faster. In the fixed-delta full-PROGRAM replay the median script
instruction count fell from 15,946.5 to 14,177 per frame; that is not an FPS
number. Older night and afternoon saves were also replayed. They create a new
native-weather seed on load, so their per-run timings and different ship
movements are secondary evidence, not a controlled claim of a larger gain.

[Night: before on the left, after on the right](night-before-after.png) uses the
actual Metal render target 270 loaded frames into each full-game replay of the
22:05 save. Both panels have the same scale; neither was relit in post. The
separate capture driver does not measure on-screen presentation timing. Daylight
at Martinique and [the fixed-weather dawn at Puerto Rico](dawn-before-after.png)
were also inspected. The focused
interactive-state replay republished the Moor hint after HUD rebuild, retained
the sun texture state on an unchanged tick and rebuilt it when forced, and
delivered a real active coordinate event. Private saves and raw gameplay logs
are not included.

Combat, all display modes, and other hardware are not covered by these replays.
