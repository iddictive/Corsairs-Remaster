# Recorded combat audio

These are production game aliases, not claims about the sound or range of real weapons. In particular, the in-game Oreshnik launch uses creditable NASA launch audio and the impact uses a historical cannon recording and firework Foley. No recording of that named weapon is claimed.

| In-game event | Routing and source |
| --- | --- |
| Launch | Variant-specific launch aliases; the retained launcher recordings for the lighter variants, two alternate clean NASA takes for the heavy preset. The close Kalibr launch uses the softened recorded take at a lower authored gain. |
| Ignition, powered flight, pass-by | Separate ignition report and continuously tracked 3D motor; recorded NASA loops replace procedural noise. Defensive motors use the same crossfaded recordings with a quieter mix and their own four-voice sub-limit within the existing 16. Pass-bys use their own recorded launch tail or cloth Foley. |
| Sonic accent, separation, interception and miss | Short recorded accents instead of playing the same heavy surface blast. An airborne intercept no longer triggers a second generic hull explosion. Self-destruct stays quieter than a hit. |
| Land/hull impact and open-water impact | Variant-specific direct samples; wet blast is attenuated without taking a dry-hit slot. A separate actual splash is mixed in at close range. Payload fragments use the small-water pair, never a carrier-sized rumble. |
| Distant boom | Real recorded low tails crossfade in after the direct attack, keep spatial position, and decay to silence under the existing game-world audio model. |
| Naval calibre / projectile extra layers | Eight muzzle takes edited from recorded historical cannon/fireworks and eight short pass takes edited from recorded cloth Foley. Other stock environmental/legacy cannon layers are not recertified by this pass. |
| Stylized laser | Recorded short fireworks Foley, edited for the game. |

Raw recording identity, author, usage terms, exact download URLs and edits for each new or replaced asset are in `src/assets/audio/manifest.json`. See the [NPS recording](https://www.nps.gov/media/video/view.htm?id=DB7AEB35-BF0F-7EB9-6F868E162D3061DE), [NASA's historical sound library](https://www.nasa.gov/historical-sounds/), [Rudmer Rotteveel](https://freesound.org/people/Rudmer_Rotteveel/sounds/336009/), [qubodup](https://freesound.org/people/qubodup/sounds/840512/), [harrietniamh](https://freesound.org/people/harrietniamh/sounds/400351/), [nilbul](https://freesound.org/people/nilbul/sounds/404829/) and [nknverpacker](https://freesound.org/people/nknverpacker/sounds/563860/). The Freesound inputs here are publisher-served high-quality previews, not claimed as original production masters.

Check: `python3 tools/check_recorded_combat_audio.py` verifies alias resolution, recording hashes and actual PCM. To reproduce the edited samples with FFmpeg, use `python3 tools/prepare_recorded_combat_audio.py --sources` and pass an input directory with those exact bytes. The C++ audio voice probe covers the smooth distance fade and confirms that launches, wet/dry impacts, splashes, intercepts and self-destructs do not share one limiter.

## Post-install spectrum and handoff check

The baseline is the actual installation with engine SHA-256 beginning `41571410`, not a previous probe. `tools/audit_combat_spectrum.py --installed --out baseline.json` resolves the installed aliases and PCM (including legacy artillery and water). `--against baseline.json` checks the candidate against it. Windows are 50 ms active RMS; P50 is the median body and P95 is the upper attack, not the single-sample peak. The multiband measurements separate 35–180 Hz, 180–450 Hz and 2–6 kHz. Report level is projected through game distance and wet/dry curves, not a headphone loudness measurement.

- Keep the original Shtorm launch, direct/underwater routes and heavy flight loop as an unchanged reference. No global bass gain.
- Give Kalibr its own recorded moving loop and back off launch-to-motor ducking; the shorter recorded ignition no longer masks the much quieter trace and then ends abruptly. `python3 tools/check_kalibr_audio_handoff.py` checks all three ignition times at 30 and 350 game metres, through both one-shot endings. Max 100 ms drop is required to be at most 7 dB and sustained presence at least 10 dB above the old floor.
- Remaster the problematic hit and fly-by variants for repeatable body rather than the biggest impulse. Same-preset P50 take spread must be under 7 dB. The heavy impact gets more body with P95 still below −17 dBFS (near, before spatial summing). Water keeps the separate splash and gets a softer top end, with greater body at medium game distance.
- Replace only the overs-prone main cannon banks; retain working heavy/fort takes and existing game ranges. Cap the audited direct single-shot peak below −1.5 dBFS before mix summing. Leave the legacy water effects as distinct restrained events, not duplicate cannon reports.

## Post-output impact replay after `6bc34cf8`

The headless replay used the signed install's production SoundService archive and actual installed aliases and WAVs. It drove the ordinary `MSG_SOUND_PLAY` entry and read stereo PCM from miniaudio. Fixed camera, FX at 23%, identical sea reflection, and no unrelated background loop. Distances were 65, 1,050 and 18,000 game metres when supported. This is a controlled output comparison, not a live battle or subjective headphone review.

The dry/hull/land missile route chooses each typed impact alias; large water contacts use that alias's wet path. The four main rocket families retain low-frequency energy once matched to the same attack. No common high-pass or alias fallback was reproduced. The specific issues and changes were:

- **Heavy impact alternate take:** a recorded warning whistle belonged before the hit, not after the game's hit event. Crop it at the recorded pressure transient. The first 110 ms gained 27 dB of relative 35–180 Hz body on land and 26 dB wet at 65 m with peak change under 0.2 dB; the later body/attack generally stayed at the same level.
- **Small payload water contact:** this was just a stone splash; blend a short, low-filtered field recording under it, not a second blast cue. At 65 m the two takes gained 24 and 35 dB in the measured 220–620 ms LF body from a very quiet baseline, while peaks stayed below −47 dBFS at the fixture's FX level. The distance fade still leaves this small contact essentially inaudible at 1,050 m rather than making a single child sound like its carrier.
- **Solid shell into hull:** retain three full-bodied stock planking takes and their spatial route, with a gentler falloff. The six old takes ranged to −23 dB of body relative to their attack; the three retained takes stayed within −9 to −6 dB. The land, shell-bomb, fort and ship explosion aliases were not remixed.
- The 12 Shtorm dry/wet/mid/far observations remained identical. No native engine, acoustic bus, weather, projectile logic, or save change in this pass.

**30 Nov 2026 update:** `phonk_ordnance.cpp` now emits world contact Foley on true `interceptionFragment` hull/land/water hits (never on timeout or duplicate branches), `audio_voice_policy.h` / `sound_service.cpp` enforce bounded voice limits, rear-hemisphere continuity, pause/time-scale=0 mute/reset, and `check_recorded_combat_audio.py` + `audio-voice-policy-probe` pass after the final engine build (`729502bf…`). Full live-battle subjective mix acceptance remains open with the player.
