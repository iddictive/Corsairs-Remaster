# Corsairs Active Backlog

Canonical local backlog index (`~2 KB` active queue).
Do **not** dump completed logs or long historical readbacks here.
- **Active items:** [active/](active/) (`1 file = 1 task`, update frontmatter `status` in place; move to `archive/` once upon final closure).
- **Frozen Nov–03 Dec historical ledger:** [2026-11-tasks-ledger.md](archive/2026-11-tasks-ledger.md) (1,339 lines — read only when auditing pre-Dec04 baseline history).
- **VFX / Audio domain handoff:** [destruction-atmosphere-handoff.md](../destruction-atmosphere-handoff.md#handoff-20261129).

## Open Queue

| ID | Area | Status | Summary / Next Action | File |
| --- | --- | --- | --- | --- |
| `WRECK-01` | Ship / Ordnance | `backlog` | Allow shooting/demasting/splitting sinking wrecks until submerged; keep split halves optional (`CP-01` nuclear sink already fixed in `2d55da0c`) | [WRECK-01](active/WRECK-01-wreck-destruction-and-split.md) |
| `VFX-SPRAY-01` | Metal VFX | `backlog` | Lightweight realistic GPU vertical water plumes/splashes on missile & cluster impacts | [VFX-SPRAY-01](active/VFX-SPRAY-01-water-plume-splashes.md) |
| `SUB-01` | Ordnance / Submarine | `backlog` | Underwater SLBM launch bubbles, slower hydro climb + water-entry fuze threshold, plunge drag & submerged blast | [SUB-01](active/SUB-01-underwater-missiles-and-water-fuze.md) |
| `VFX-QUALITY-01` | Visual FX | `verify` | Generic particle cap, retained lights and faster haze installed; menu and remaining visual continuity still need live verification | [VFX-QUALITY-01](active/VFX-QUALITY-01-visual-effect-budget.md) |
| `VISUAL-COMPARE-01` | Graphics QA | `backlog` | Match camera passes in original and Metal; blocked on a verified original source | [VISUAL-COMPARE-01](active/VISUAL-COMPARE-01-original-remaster.md) |
| `CW-02` | Sea Renderer | `verify` | Calm wave lattice installed; verify grazing sheen and moving grid bands | [CW-02](active/CW-02-water-grid-mosaic-and-angle-shine.md) |
| `ISLAND-01` | Island Geom / Light | `backlog` | Fix jagged polygon faceting and abrupt adjacent dark/bright triangle shadows on islands | [ISLAND-01](active/ISLAND-01-island-smoothing-and-facet-lighting.md) |
| `DEVX-01` | DevX / Tooling | `backlog` | Rework `run.sh` into fast cached CLI (`build`/`install`/`launch`) without raw JSON/probe output spam | [DEVX-01](active/DEVX-01-clean-fast-run-sh.md) |
| `EX-01` | Ordnance Submodule | `backlog` | Extract explosion/shock/fire/smoke math into standalone submodule like `ballistic-missiles` with spatial smoke coalescence | [EX-01](active/EX-01-explosions-smoke-submodule.md) |
| `CW-01` | Sea Shader | `verify` | Displaced wake installed; verify crest coverage on turns, shore reflections and pacing | [CW-01](active/CW-01-water-ripples-realism.md) |
| `HARPOON-01` | Ordnance Physics | `backlog` | Fix infinite rope stretch; implement true tension/towing while flying | [HARPOON-01](active/HARPOON-01-tow-rope-physics.md) |
| `LASER-01` | Weapon / Ship | `backlog` | Complete real beam damage & engaging mechanics before re-enabling weapon slot | [LASER-01](active/LASER-01-weapon-damage-and-mechanics.md) |
| `PERF-01` (`CQ-01`) | Perf / Profiling | `in-progress` | Capture paired 5s CPU+GPU+audio heavy-battle profile (`Logs/perf-capture-latest.md`) and eliminate combat frame hitches | [PERF-01](active/PERF-01-combat-fps-and-profiling.md) |
| `CV-01..04` | VFX Continuity | `backlog` | Night smoke and flash lighting, plume detail, repeated impact patterns and trail continuity | [CV-01..04](active/CV-01-04-combat-vfx-continuity.md) |
| `CA-01..02` | Audio / Mix | `backlog` | Sonic boom weight, salvo masking and phase sync | [CA-01..02](active/CA-01-02-combat-audio-mix.md) |
| `CP-01` | Hull State VFX | `verify` | Nuclear fire/sinking landed (`2d55da0c`); verify live vs dummy sinking hull transitions cleanly without lingering afloat | [CP-01](active/CP-01-sinking-wreck-and-dummy-states.md) |
| `CU-01` | UI / Camera | `verify` | Verify live HUD mode label readability and follow-camera distance retention (`Z`/`X`) on clean + saved profiles | [CU-01](active/CU-01-camera-hud-defaults.md) |

## Maintenance Rules
- Completed same-chat bugfixes need no backlog file here; record durable cross-chat items only.
- On closure: record `completion`, `change`, `artifact`, `verified` in item frontmatter, remove the row from this table, and move the file once to `docs/backlog/archive/`.
