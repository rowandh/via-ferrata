# Via Ferrata

A native Unreal Engine 5 C++/Blueprint project for a first-person via ferrata game.
The first course is an authored Camaleño section with about 15.5 m of ascent,
22 steel staples, six rock grips, one missing staple, and five cable transfers.
About six metres up, a 2.18 m leftward traverse runs across bare rock before
the route rises again.
Completing Camaleño unlocks Pandillo, a 31.45 m game adaptation of the two walls,
connecting shelf and descent at Vega de Pas. Completing Pandillo unlocks Sorrosal,
a 97 m adaptation of the flysch wall, waterfall ladders, irrigation tunnel and
cable bridge near Broto. Each course records its own best time. The Northern
Spain selector lists six courses. Finishing Sorrosal opens Valdeón, with two
suspended bridges, a K4 overhang, and a final ridge above the Cares.
Finishing Valdeón unlocks Socueva’s direct K5 line on the first of three
limestone walls, linked by meadows above the Asón valley. Socueva opens
Peñarruscos, the K6 overhangs, split-foot traverse and saddle above La Hermida.
[Pandillo layout](research/pandillo-playable.md) · [Sorrosal layout](research/sorrosal-playable.md) · [Valdeón layout](research/valdeon-playable.md) · [Socueva layout](research/socueva-playable.md) · [Peñarruscos layout](research/penarruscos-playable.md)

The Camaleño scene combines real elevation and PNOA aerial imagery with a
licensed limestone scan, more than 7,000 trees, over 4,000 grass tufts and rigged
climbing gloves. Fine fissures catch the light at arm’s length through a
world-scaled layer from a free rock scan. Limestone scree and gravel follow the
terrain below. [Cliff sources](research/cliff.json)
A separate 600 m aerial tile adds detail to the hillside across the valley.
On the western slope, 200 fitted crowns follow IGN vegetation heights and the
2023 aerial imagery. In clear weather, cooler limestone ridges sit behind the
sunlit pasture and woods. [Canopy sources and placement](research/camaleno-valley-canopy.md)
Beyond the woodland, a 3.18 × 2.94 km ridge patch uses IGN ground elevations
to resolve the rock faces and peaks. The patch meets the regional terrain at
the existing grid edges. [Ridge source and mesh](research/camaleno-ridge.md)
The foreground road follows the aerial survey's lane edges and markings, with
weathered asphalt, exposed aggregate, and worn paint.
The uphill pasture has dry grass and soil detail, with a fitted tree and five
low shrubs where the aerial image and elevation survey show vegetation.
[Pasture placement and native comparison](research/camaleno-pasture-dressing.md)
Low scrub and seven broadleaf trees fitted to the PNOA aerial grow between the
road and the worn track.
A low field boundary follows a line visible in the aerial survey. The heights
and stone shapes are authored. [Field boundary placement](research/camaleno-field-boundary.md)
Flight Simulator 2020 is the visual reference. Close ground and kit have their
own geometry and textures. The soft aerial terrain and authored foot poses
remain limiting in long look-downs.

## Screenshots

![Camaleño's limestone ridge and wooded valley from the middle of the climb](docs/screenshots/camaleno-ridge.jpg)

| On the route | Views from the climb |
| --- | --- |
| ![First-person view with the left carabiner clipped to the cable and the right glove holding the detached carabiner](docs/screenshots/camaleno-clip-transfer.jpg)<br>**Camaleño** · The right clip stays in the glove through the transfer. | ![Limestone peaks and wooded slopes seen from the final ridge at Valdeón](docs/screenshots/valdeon-ridge.jpg)<br>**Valdeón** · The Picos de Europa from the final ridge. |
| ![A gloved hand grips a single steel staple beside the safety cable on a rough cliff](docs/screenshots/pandillo-traverse.jpg)<br>**Pandillo** · Working left across the rocky shelf. | ![Weathered stone in the foreground and wooded slopes across the Pandillo valley](docs/screenshots/pandillo-valley.jpg)<br>**Pandillo** · Looking out from the crest. |
| ![First-person view across Sorrosal's suspended foot cable toward its bolted bank supports](docs/screenshots/sorrosal-suspension-bridge.jpg)<br>**Sorrosal** · Crossing the gorge beside the waterfall. | ![Green fields and the mountain across the Asón valley below Socueva](docs/screenshots/socueva-ason-valley.jpg)<br>**Socueva** · Looking across the Asón valley from the upper slope. |

## Local macOS review build

Open `Builds/Mac-Review41/ViaFerrata.app` and press Enter twice to start Camaleño.
This is a self-contained, locally signed Development build. From a prepared
checkout, create the app with `python3 Scripts/project.py package --archive-dir Builds/Mac-Review41`.

At the foot of Camaleño, rock shoulders fitted to the scanned wall meet the
worn approach. The gear view shows compacted earth and embedded limestone
chips below the first anchors. The boots plant independently on lower staples
and on fitted rock contacts along the traverse. [Camaleño route photographs](https://picosxtreme.com/actividades/via-ferrata-camaleno/)

Each thumb curls back under the staple when its hand plants. During a transfer,
the hand cups the carabiner spine and the thumb follows the gate. The hand moves
clear before reaching back for the staple. When the gate latches, the clip
settles against the steel under its weight.
The thumb curls in early to clear the lanyard when picking up a free clip.
As the glove settles around the clip's spine, the game checks the skinned
glove against the wire, clips and lanyards.
Rockfall and aftershocks send limestone fragments tumbling and breaking on
impact. Rain lowers clouds over the ridgeline and darkens the rock. At Sorrosal,
both waterfall drops widen in the rain and send more spray over their pools.
Recorded wind grows stronger on exposed rock. River and waterfall sounds come
from their positions in the scene. The Sorrosal tunnel muffles the outside
water and brings up the trickle flowing inside. [Audio credits](research/audio-credits.md)
Peñarruscos completes the six-course circuit with 230 moves past
72 individually fitted staples, the Espatarrado traverse and the Deva valley.
Press V to look out and F to inspect the clips. When a clip is detached,
the gear view frames the glove holding it and the slack in its webbing.
[Peñarruscos sources](research/penarruscos-playable.md) · [Hardware references](research/camaleno-hardware.md)

## Setup on macOS

The public repository includes source, import tools, the playable courses' attributed
terrain and the arcade font. Run `python3 Scripts/project.py test-core` with
Python and clang++ to check the climbing simulation without Unreal or the art.

The native build uses licensed source downloads. See [asset setup](research/asset-setup.md)
for the files and manifests the importer expects. The local review app and the
downloaded or imported meshes and textures are kept outside Git.

Install Unreal Engine 5.8 and the full Xcode toolchain. The examples use the Epic
Games Launcher install path. From this directory, run:

```sh
python3 Scripts/project.py doctor --engine '/Users/Shared/Epic Games/UE_5.8'
python3 Scripts/prepare_audio.py --restore-sources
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
and saves `/Game/Maps/Camaleno`, `/Game/Maps/Pandillo`, `/Game/Maps/Sorrosal`,
`/Game/Maps/Valdeon`, `/Game/Maps/Socueva` and `/Game/Maps/Penarruscos`.
Preparation imports from local files. The packaged game runs all six maps without Python.
When the original Quarry Cliff FBX is present, `prepare` uses NumPy to sample the
scan around Camaleño’s handholds. It uses `.venv-geography/bin/python` if installed.
Open `ViaFerrata.uproject` after preparation to edit the project in Unreal.

## Controls

| Input | Action |
| --- | --- |
| Enter | Choose region/course, resume, or retry after a result |
| W / S | Climb or descend on the wall. Walk forward or back on footpaths and crossings. Hold to walk through the Valdeón, Socueva and Peñarruscos walking sections. Browse courses in the menu. |
| A / D | Traverse left or right where the route crosses the wall. Elsewhere, shift weight for a reach or rockfall dodge. |
| Mouse | Look around, including down and back toward the valley |
| Q / E | Detach or reattach the left / right carabiner |
| Space | Brace against wind or shaking, or tuck your face during an insect swarm |
| R | Recover after a protected fall arrests |
| X | Deliberately release the hold; fatal if both clips are detached |
| F / V | Follow the clips / look toward the valley. Climbing or manual look ends the gear view. |
| Escape | Pause; from pause/results return to courses |
| F10 / right face button | Quit from pause, results, or either selection screen |

Use the gamepad D-pad to climb, shoulders to clip, bottom face button to brace,
left face button to recover, and top face button to inspect the gear. The right
stick looks around and presses to show the vista. Press the left stick to release
the hold. Start confirms and Select opens the menu. Controller feel still
requires a hands-on pass.

At each anchor, detach and reattach one carabiner to the next cable segment,
then repeat with the other. Wait until the first gate closes to confirm protection.
Follow the route direction shown in the HUD. Normal framing follows the route
until you take over with the mouse or right stick.
At a missing staple, follow the prompt to lean and then make the longer reach
with W or S. An ordinary reach into a gap slips. Leave the loose staple promptly
and rest on sound steel to regain grip. You can stand and climb with both hooks
free. An actual fall is fatal when both hooks are detached.

Seventy percent of Camaleño attempts are calm. Each of the remaining attempts
has one condition. Wind, insects and wet rock each occur in 7.5% of attempts.
Rockfall occurs in 6.5% and a tremor occurs in 1%. Brace through the shaking
and the aftershock. A long reach on wet rock needs at least 45% grip. The climb
is an authored game adaptation of Camaleño, with fictional equipment damage and
encounters. [Route research](research/route-layout.md)
links the first-hand and official references for the direction, traverse and rock holds.
Q and E queue clip operations. One hand transfers its clip at a time, keeping
the other hand on the route. Detaching takes about 0.6 seconds. Reattaching
takes about 0.75 seconds so the hand can lift the clip to the cable. The HUD
shows the current attachment and marks pending motion. Detachment registers
when the wire clears the gate. Attachment registers when the gate closes around
the wire. The glove follows the clip spine and its thumb follows the gate sleeve.

The carabiners are modeled on Edelrid’s OneTouch II, with a lime basket, slotted
gate, separate squeeze lever and captive webbing eye. The clips bear on the wire
and slide under gravity and lanyard tension.
Friction slows them until they reach an anchor fitting or the other clip.
Each transfer threads the gate around a fixed point on the wire. The glove
keeps hold of a detached clip until it latches again. Elastic webbing runs from
each clip to the swivel and energy-absorber pouch at the harness. It hangs slack
when unloaded and pulls taut in a fall arrest. [Kit references](research/via-ferrata-kit.md)

The wall cables pass through forged eyes and clamps. Bridge foot cables,
handlines and lifelines terminate in rock or supported portal fittings.
[Cable and bridge references](research/cable-fittings.md)

## Checks and native play-testing

```sh
# Engine-independent simulation checks and source texture hashes:
python3 Scripts/project.py test

# After build and prepare, actual rendered Unreal playbacks:
python3 Scripts/project.py playtest --scenario transfer
python3 Scripts/project.py playtest --scenario quit
python3 Scripts/project.py playtest --scenario movement
python3 Scripts/project.py playtest --scenario clip-weight
python3 Scripts/project.py playtest --scenario ascent
python3 Scripts/project.py playtest --scenario protected
python3 Scripts/project.py playtest --scenario fatal
python3 Scripts/project.py playtest --scenario misstep
python3 Scripts/project.py playtest --scenario loose
python3 Scripts/project.py playtest --scenario wind
python3 Scripts/project.py playtest --scenario rockfall
python3 Scripts/project.py playtest --scenario insects
python3 Scripts/project.py playtest --scenario tremor
python3 Scripts/project.py playtest --scenario wet
python3 Scripts/project.py playtest --scenario hardware
python3 Scripts/project.py playtest --scenario pandillo
python3 Scripts/project.py playtest --scenario sorrosal
python3 Scripts/project.py playtest --scenario valdeon
python3 Scripts/project.py playtest --scenario valdeon-section
python3 Scripts/project.py playtest --scenario valdeon-falls
python3 Scripts/project.py playtest --scenario socueva-preview
python3 Scripts/project.py playtest --scenario socueva-section
python3 Scripts/project.py playtest --scenario socueva-wet
python3 Scripts/project.py playtest --scenario socueva-unlock
python3 Scripts/project.py playtest --scenario penarruscos-preview
python3 Scripts/project.py playtest --scenario penarruscos-section
python3 Scripts/project.py playtest --scenario penarruscos-wet
python3 Scripts/project.py playtest --scenario penarruscos-unlock
python3 Scripts/project.py playtest --scenario campaign

# Isolated editor/PIE save migration and ordinary summit-write checks:
python3 Scripts/test_progress_migration.py --run

# Development macOS package after successful native validation:
python3 Scripts/project.py package
```

When launching the game executable directly, add `-VFTransferFrames` to
`-VFAutoPlay=transfer` to capture both clip transfers from the player's gear view.
Add `-VFPandilloRightClip` to `-VFAutoPlay=pandillo` to check that the right glove
keeps hold of its clip while the left clip stays on the incoming wire.
Add `-VFRecordAmbience` to `-VFAutoPlay=ascent` or
`-VFAutoPlay=sorrosal-section` to save four-second recordings of the game's
audio mix at fixed positions on the climb. For a background recording run,
include `-ExecCmds="au.DisableAppVolume 1"` to keep the game mix active.

The campaign replay starts with a fresh isolated profile and climbs all six
courses through the arcade menu using the configured keyboard bindings. Its
report records rendered gate crossings and the completion time for each course.

Progress uses `ViaFerrataProgressV2`, including each course's best time and the
completions that unlock the next five courses. If no V2 save exists, the legacy Camaleño
completion carries forward. Times from the original, shorter climb are ineligible.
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
checks cover the two endpoints, cable seating, a held clip, and tension after an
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
  The camera frames the current and next grips as the route changes direction.
  Captures at early and midpoint holds verify the wider framing. A closer head
  position during the traverse hides most of the sleeve ends while the harness
  stays fixed at the body. Looking steeply down still exposes the missing torso.
- Refine the density transition between local and outer woodland, and add more
  varied close vegetation and physical environmental detail. The aerial woodland
  mask is approximate; it is not a surveyed road or building exclusion map.
- Check frame pacing and manual controls; scripted scenarios do not measure feel.
- Reach the agreed visual quality before calling the section polished. Local
  Development packages are review builds, not a completed release.
