# Changelog

## 2026-12-07 · local Mac patch

- Hull contact foam stays visible along the waterline across waves and the ship wake remains visible in storms.
- Raindrops now fall continuously instead of hanging in midair.
- Mountains and ships cast sun shadows onto the water, removing direct sun glare inside shaded lagoons.
- Removed the bright haze band along the stormy horizon.
- Evening islands keep natural terrain contrast instead of washing out.
- Eliminated white anti-aliasing halos around thin rigging and sails.

## 2026-11-27 · local Mac patch

- Ordinary hits on shore and water now have a brief contact flash, moving flames and a separate rising smoke cloud. They no longer pull the scenery inward.
- Oversized fire no longer fills the view as easily. The smoke keeps its size, and decorative haze and distortion fade sooner over water without changing how the sea moves.
- If the primary effect cannot be shown at a confirmed water contact on the surface-effect route, the game now uses the normal splash.
- The separate large effect on water or land starts at the point of contact and grows into one connected plume.
- Common impact shaders begin preparing when the sea loads instead of compiling during the first hit.
- An already-destroyed ship returns to normal sinking if its active flight state stalls. Living ships still retry their interrupted motion.
- The game’s advanced selector now starts at level 1 for a fresh profile. Existing choices stay as saved.
- Fixed a source of intermittent gaps in the existing trail without changing its look.
- The follow camera remembers your Z/X or wheel zoom when switching objects or returning to the view in the same sea scene. Ordinary ship controls keep their bindings.
- Modern impact effects no longer fall back to old sprites just because an unrelated sprite atlas is unavailable.
- Sinking ships no longer keep exploding. The initial burst and one brief follow-up remain while the wreck is above water.
- «Кумулятивная» no longer draws a second flying object. It shows a short flame at contact instead. The selector and battle HUD use the same mode name.
- The spectator camera follows the moving group instead of jumping straight to the impact point.
- Friendly ships outside your squad use a separate harbor flag; your own ships keep their existing colors.
- Submerged wrecks stop generating aftershocks. Nearby wreck sounds no longer stack with the same-position explosion, and distant aftershocks fade sooner.

## Experimental Metal build — 2026-09-30

### Distribution

- Published the standalone Apple Silicon / macOS app, public source and pinned build inputs.
- Added the Google Drive app download to the release and project case.
- Player saves and settings remain outside the replaceable application.

### Startup and menu

- Replaced the shell app entry point with a native relocatable launcher.
- Signed nested runtime dependencies and the complete application bundle.
- Corrected the duplicated interface texture path that hid the custom main-menu logo.
- Adjusted social-button text placement, removed the duplicate lower banner, and made the existing version label open the project case.

### Included source

- Native Metal rendering and the reviewed engine/gameplay patch stack.
- Existing rendering and gameplay work is described in the project case and source; this entry does not claim every patch was first implemented on this date.
- The content baseline remains GPK 1.3.2 AT + ReConstruction 1.4.1.

### Validation

Native archive extraction, relocated launcher staging, dependency closure and strict app signature checks passed. The player reached the menu, sea, deck and prison scenes after the startup correction. Broader gameplay and cross-machine validation remain open.
