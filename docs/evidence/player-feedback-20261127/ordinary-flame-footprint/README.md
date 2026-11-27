# Ordinary flame footprint rehearsal

This evidence is a source-level candidate, not the application or a shipping change.
It extracts the exact animated ordinary shader material, transpiles only its
Metal vector syntax to Clang extended vectors and compares the two implementations
on a fixed synthetic camera/depth matrix. No SDL, Metal, game executable,
launcher, player sessions, or game simulation participate.

The candidate clamps the decorative fire’s geometry and fine folds in its own
world-space visual footprint. It does not clamp the camera, shared event,
ordinary soot field or separate large decorative plume. The current output is
unchanged when the original material is already within the authored visual bounds.
Normal/Performance receipt, nearby hull occlusion and apparent motion still
need their independent Metal checks. The probe does not identify either feature
in the owner’s screenshot or determine a reason any contact notification is absent.

Run from repository root with Clang and Python 3:

```sh
proof=docs/evidence/player-feedback-20261127/ordinary-flame-footprint
tmp=$(mktemp -d)
git show b0acf89:experiments/native-metal/cluster_impact_render.hpp > "$tmp/before.hpp"
patch -s -f -o "$tmp/candidate.hpp" "$tmp/before.hpp" < "$proof/candidate.patch"
python3 "$proof/check.py" "$tmp/before.hpp" "$tmp/candidate.hpp"
```

Verified: 180 environment/footprint/phase cases × 5,888 camera rays. All
108 normal-footprint or smoke-only cases were byte-identical. In all twelve
oversized-fire cases (both media, three distances, two large synthetic
art footprints) the hot area was smaller but still visible. The medium-view
first oversized case went 2,618→531 water and 2,412→698 land (~0.138 s).
The measurements are a color/opacity witness in CPU arithmetic, not pixels
from the shipped GPU or suggestions about any real-world device.
