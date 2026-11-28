# Via Ferrata — Camaleño

A native Unreal Engine 5 C++/Blueprint project for a first-person via ferrata game.
The first milestone is a 15.6 m authored Camaleño section with 24 steel staples,
four rock grips, one missing staple, and five cable transfers. About six metres
up, a 2.17 m leftward traverse runs across bare rock before the route rises again.
The six-course Northern
Spain campaign remains the full goal; only Camaleño is implemented.

**Current state:** Unreal Engine 5.8 is installed and the native project compiles.
Rendered ascent, protected fall, fatal release, loose rung, wind, rockfall and insect
playbacks have passed. The user rejected the initial procedural graphics;
Flight Simulator 2020 is the landscape realism reference, with free assets only.
The current revision replaces invented mountains with real elevation and PNOA
aerial imagery, and replaces the climbing wall with a licensed limestone scan.
The scene now includes 6,940 three-dimensional trees and authored rigged gloves
that keep their own grips between reaches, plus 1,180 small grass tufts within 80 m. The grass
adds subtle nearby ground detail; soft aerial terrain remains conspicuous.
Woodland now extends to 1.8 km with a sparse, tapered
outer ring derived from the aerial imagery. Regional terrain and imagery extend north to cover
the visible ridge; nearby terrain retains its 5 m sampling.
Native screenshots are reviewed during development; this does not yet meet the
agreed cinematic quality target. Procedural hand posing still needs refinement.

## Local macOS review build

Open `Builds/Mac-Review9/ViaFerrata.app`. Earlier review apps are preserved. This is a self-contained, locally signed
Development build; it does not launch the Unreal Editor. Press Enter twice to
start Camaleño. Controls are listed below. Review9 fixes controller look speed
across frame rates and adds controller pause/back. Packaged checks passed all
ten configured-input tests, movement, clipping, protected recovery and fatal
unprotected ground impact, with clean exits. Evidence is in
`Saved/PackagedPlaytests/Review9` and `research/input.json`. Review8's calibrated
thumb-to-gate contact, reduced leaf backlighting and gentle valley haze remain.
The new cliff-to-terrain join is still an unaccepted, opt-in experiment; Review9
keeps the established default scenery.
Review7 retains the full ascent with defended insects and native plus packaged
ignored-insect checks. Review6 retains both-hand
clip-contact, movement, protected-fall and fatal-fall evidence. Earlier wind,
loose-rung, rockfall and misstep checks remain in Review4. The
movement check includes protected fall/recovery and repeated clipping during a
reach. Earlier packaged fatal ground-impact evidence is preserved under
`Saved/PackagedPlaytests/fatal`; simulation fall checks also pass this revision.
These are scripted native playbacks, not a manual feel assessment or visual
sign-off. The section remains a review build below the agreed cinematic target.
The camera setback keeps held and next rung centers at least
50 pixels below the top edge at 1080p at both the early and midpoint test holds.
The ascent playback also captures nearby grass using a temporary review camera
at the player's eye position; that capture checks rendering, not mouse input.

## Setup on macOS

The public repository includes source, import tools, the attributed Camaleño
terrain and the arcade font. Run `python3 Scripts/project.py test-core` with
Python and clang++ to check the climbing simulation without Unreal or the art.

The native build uses licensed source downloads. See [asset setup](research/asset-setup.md)
for the files and manifests the importer expects. The local review app and the
downloaded or imported meshes and textures are kept outside Git.

Install Unreal Engine 5.8 and the full Xcode toolchain. The examples use the Epic
Games Launcher install path. From this directory, run:

```sh
python3 Scripts/project.py doctor --engine '/Users/Shared/Epic Games/UE_5.8'
python3 Scripts/project.py test
python3 Scripts/project.py build
python3 Scripts/project.py prepare
python3 Scripts/project.py play
```

Every command also accepts `--engine /path/to/UE_5.8`; alternatively set `UE_ROOT`.
The runner uses the full Xcode developer directory for Unreal commands without
changing the system-wide `xcode-select` setting. Standalone simulation tests use
the currently selected command-line compiler.

`prepare` imports the geographic imagery, cliff, trees and rigged arms, creates
materials and editable
`BP_CamalenoEnvironment`, `BP_CamalenoClimber`, and `BP_CamalenoGameMode` subclasses,
and saves `/Game/Maps/Camaleno`. Existing generated art and maps are preserved on
subsequent runs. It does not download assets or run Python in the shipping game.
Open `ViaFerrata.uproject` after preparation to edit the project in Unreal.

## Controls

| Input | Action |
| --- | --- |
| Enter | Choose region/course, resume, or retry after a result |
| W / S | Move up or down where the route runs vertically. Browse courses in the menu. |
| A / D | Traverse left or right where the route crosses the wall. Elsewhere, shift weight for a reach or rockfall dodge. |
| Mouse | Look around, including down and back toward the valley |
| Q / E | Detach or reattach the left / right carabiner |
| Space | Brace against wind, or tuck your face during an insect swarm; hold still afterward |
| R | Recover after a protected fall arrests |
| X | Deliberately release the hold; fatal if both clips are detached |
| F / V | Inspect clipping gear / look toward the valley; moving ends the preset gear glance |
| Escape | Pause; from pause/results return to courses |

Gamepad D-pad, shoulders, bottom/left face buttons, right stick and Start provide
the main climb, clip, brace/recovery, look and confirm actions. Controller feel
and complete menu navigation still require hardware validation.

At each anchor, transfer one carabiner to the next cable segment, then the other.
Follow the route direction shown in the HUD. Normal framing follows the route
until you take over with the mouse or right stick.
At a missing staple, follow the prompt to lean and then make the longer reach
with W or S. An ordinary reach into a gap slips. Leave the loose staple promptly
and rest on sound steel to regain grip. You can stand and climb with both hooks
free. An actual fall is fatal when both hooks are detached.

Seventy percent of Camaleño attempts are calm. Each of the remaining attempts
has one condition: crosswind, a rockfall, insects, or wet rock. Brace for wind,
lean away from falling stone, and tuck your face for insects. A long reach on
wet rock needs at least 45% grip. The climb is an authored game adaptation of
Camaleño, with fictional equipment damage and encounters. [Route research](research/route-layout.md)
links the first-hand and official references for the direction, traverse and rock holds.
Attachment changes immediately on Q/E and is shown as Clipped or Detached.
The glove performs a 0.60-second reach, carry and return; during carry it follows
the carabiner spine while the gate opens and closes. Repeated input retargets
from the displayed pose. Imported thumb-pad skin follows the gate sleeve during
carry. Six native and packaged probes check a maximum 5 mm gap and 2 mm sampled
penetration; Review8 measured at most 1.26 mm gap and no sampled penetration.
This is not a full-hand collision proof, and the right palm obscures the gate
in the preset inspection view.

The two hooks slide and pivot on the rendered cable. A detached hook drops
under gravity and swings from its lanyard. The lanyard joins the harness to
the actual hook eye and straightens under load during an arrest. This visual
simulation follows the climbing rules and does not decide who survives a fall.

## Checks and native play-testing

```sh
# Engine-independent simulation checks and source texture hashes:
python3 Scripts/project.py test

# After build and prepare, actual rendered Unreal playbacks:
python3 Scripts/project.py playtest --scenario movement
python3 Scripts/project.py playtest --scenario ascent
python3 Scripts/project.py playtest --scenario protected
python3 Scripts/project.py playtest --scenario fatal
python3 Scripts/project.py playtest --scenario misstep
python3 Scripts/project.py playtest --scenario loose
python3 Scripts/project.py playtest --scenario wind
python3 Scripts/project.py playtest --scenario rockfall
python3 Scripts/project.py playtest --scenario insects
python3 Scripts/project.py playtest --scenario wet

# Isolated editor/PIE save migration and ordinary summit-write checks:
python3 Scripts/test_progress_migration.py --run

# Development macOS package after successful native validation:
python3 Scripts/project.py package
```

The revised section uses `ViaFerrataProgressV2`. If no V2 save exists, legacy
completion status carries forward, while the old best time is excluded because
the climb now has twice as many moves. The original save remains untouched.
Legacy fallback, V2 precedence, playback isolation, and normal summit saving have
passed in isolated native editor sessions with clean exits. Evidence is retained
in `Saved/PackagedPlaytests/Review4/save-compatibility.json`.
Review7 also verifies an ordinary summit save with `--null-rhi` (real PIE game
logic and save serialization, GPU rendering disabled). A rendered full-ascent
fixture saved correctly but hit a UE5.8 `GameViewport.IsUnique()` assertion
during editor teardown; a rendered startup-only control exited cleanly. The
long-session editor issue remains unresolved; the standalone app exited cleanly.
Evidence is in `Saved/PackagedPlaytests/Review7/save-nullrhi.json` and
`save-check-failed/result.json`. The null renderer is test isolation, not a fix
for the editor assertion.

Native scenarios drive the same Pawn commands used by the input bindings and
record state/action logs, `result.json`, and real PNG captures under
`Saved/Playtests/<scenario>/`. They do not read or write player progression saves.
The movement scenario samples skinned hand bones against the actual staple bars
through split stances, reversal, rapid steps, clipping during a reach, recovery
and restart. It also checks both gloves against the moving gates. Rendered rope
checks cover the two endpoints, cable seating, free hang, and tension after an
arrest. The fatal scenario stands and climbs with both hooks free before a later
missing-staple fall. A separate rain scenario tests a rested and a fatigued reach.
A playback pass checks its scenario, not input-device ergonomics, frame pacing, visual quality
or whether climbing feels enjoyable. Inspect captured frames and play manually
as well. Native passes are recorded under `Saved/Playtests`; passing these does
not establish that the user's cinematic visual target has been achieved.

The standalone tests cover ascent, clip transfers in both directions, anchor
limits, mixed-segment protection, missteps, stamina, wind, rockfall, insects, loose holds,
arrest/recovery, death, invalid input boundaries, and frame-size consistency.
Strict clang and UndefinedBehaviorSanitizer checks have passed. AddressSanitizer
could not be validated because both this test and a trivial host baseline stalled.

## Source and assets

- `Source/ViaFerrata/Public/ClimbSimulation.h` and its implementation own climbing
  decisions without Unreal dependencies.
- `FerrataPawn` connects those rules to input, camera, gear, sound and local saves.
- `FerrataEnvironment` builds route hardware, limestone surfaces, terrain,
  atmosphere and weather; `FerrataHUD` renders the arcade interface.
- `Scripts/bootstrap_unreal.py` and `create_materials.py` create editor content.
- `research/routes.json` records the six real routes and source references.
- `research/assets.json` records texture authors, licenses, URLs and checksums.

Rock Boulder Dry and Forest Ground 01 textures are by Poly Haven contributors,
released under [CC0](https://polyhaven.com/license). Sources are retained unchanged
in `Assets/Source`. They are general scans, not surveys of Camaleño.

## Geographic and scan assets

PNOA 2023 aerial images are from IGN, CC BY 4.0; runtime terrain uses the
Copernicus GLO-30 digital surface model outside the climb, blended with official
5 m IGN MDT05 terrain across the nearest 2 km. Provenance and derived-work credits are
in `research/geography-imagery.json` and `research/geography-dem.json`.
The geographic reference is the operator's route-location marker, not surveyed
anchor coordinates. The playable section starts 1.5 m above that marker's
terrain elevation so the scanned rock base meets the approach terrain. X points east, Y south; the vista faces the real Picos ridges.

The Quixel Quarry Cliff is a free scanned Swedish limestone asset acquired from
Fab under its Standard License with the user's approval. It supplies realistic
rock geometry, not a scan of the Camaleño route. Source files may be shared only
as permitted by that license; do not publish the raw asset in a public repository.

The first-person arms are by DJMaesen (CC BY 4.0); trees are Tree Small 02 by
Rico Cilliers / Poly Haven (CC0). Attribution, source hashes and acquisition
metadata are in `research/arms.json`, `research/vegetation.json` and the packaged
`Content/Geography/THIRD_PARTY_NOTICES.txt`.
Grass Medium 01 is by Rico Cilliers and Rob Tuytel / Poly Haven (CC0).
`research/grass.json` records source and import checks; `research/grass-placement.json`
records the conservative imagery mask, terrain roots and limitations. Grass is
an approximate vegetation placement, not a botanical survey.

Developer-only visual experiments remain disabled by default. `-VFUpperSection`
tests a higher authored location, scan extensions and a separate local rock
material; native ascent passes, but visible seams and flat terrain prevented
acceptance. `-VFBroadCanopy` tests one CC0 Poly Haven Jacaranda, with
`-VFBroadCanopyCount=8` selecting eight existing rooted sites. Import and native
checks passed; the placement gave modest visual benefit and increased median
fixed-view tick time from 22.34 to 23.48 ms in one comparison. It is not promoted
and is an approximate canopy choice, not a claim of local species. Evidence is
in `Saved/ArtComparisons/CanopyTrial/comparison.json` and
`research/section-placement.json`. These experiments are not visual sign-off.

## Remaining work for the first milestone

- Refine the scanned cliff, vegetation transitions, lighting and mountain detail
  against the agreed cinematic reference. The regional 30 m terrain model, whole-metre MDT05 source heights and baked aerial
  shadows remain visible limitations. Close rock now has a bounded neutral
  grain layer from the existing CC0 texture; it does not restore missing scan
  resolution, and grazing-angle motion still needs a visual check.
- Refine idle clipping-gear framing, right-hand gate visibility and climbing poses.
  The transfer now has a visible grip/carry phase with both-hand skinned thumb-pad
  contact and generated gate opening/closure checks. Coverage is limited to the
  distal pad during carry; proximal fingers/palm and unsampled poses are not proven
  free of intersections. Thumb motion is recorded, without a calibrated continuity bound.
  Movement now returns from preset gear inspection to the normal view. Neutral
  ascent/descent captures expose remaining low-screen hand and clip framing.
  Smaller vertical spacing and a 60 cm camera setback bring held and next rungs
  into the normal view at the tested early and midpoint holds. Native captures
  and projected grip centers verify those cases; variable rock depth elsewhere,
  HUD overlap and lateral reach still need review.
- Refine the density transition between local and outer woodland, and add more
  varied close vegetation and physical environmental detail. The aerial woodland
  mask is approximate; it is not a surveyed road or building exclusion map.
- Check frame pacing and manual controls; scripted scenarios do not measure feel.
- Reach the agreed visual quality before calling the section polished. Local
  Development packages are review builds, not a completed release.

The other five courses, campaign unlock progression and natural-disaster
encounters remain subsequent work toward the full game. The five courses are
explicitly locked/in development in the selector, and are not represented as playable.
