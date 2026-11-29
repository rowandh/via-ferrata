#!/usr/bin/env python3
"""macOS build/run entry point. No global toolchain settings are modified."""
import argparse
import hashlib
import json
import os
import re
from pathlib import Path
import shutil
import struct
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]
PROJECT = ROOT / "ViaFerrata.uproject"


def run(command, use_xcode=True, **kwargs):
    print("Running:", " ".join(str(part) for part in command), flush=True)
    env = os.environ.copy()
    xcode = Path("/Applications/Xcode.app/Contents/Developer")
    if use_xcode and xcode.exists():
        env["DEVELOPER_DIR"] = str(xcode)
    subprocess.run([str(part) for part in command], cwd=ROOT, env=env, check=True, **kwargs)


def find_engine(explicit=None):
    requested = explicit or os.environ.get("UE_ROOT")
    candidates = [Path(requested).expanduser()] if requested else sorted(
        Path("/Users/Shared/Epic Games").glob("UE_5.*"), reverse=True)
    for candidate in candidates:
        if (candidate / "Engine/Build/BatchFiles/Mac/Build.sh").is_file():
            return candidate.resolve()
    raise RuntimeError("Unreal Engine not found. Install UE 5.8 with Epic Games Launcher, then pass "
                       "--engine '/Users/Shared/Epic Games/UE_5.8' or set UE_ROOT. "
                       "C++ simulation checks remain available with: python3 Scripts/project.py test")


def editor(engine, commandlet=False):
    binary = engine / "Engine/Binaries/Mac/UnrealEditor.app/Contents/MacOS/UnrealEditor"
    cmd = engine / "Engine/Binaries/Mac/UnrealEditor-Cmd"
    if commandlet and cmd.is_file():
        return cmd
    if not binary.is_file():
        raise RuntimeError(f"Unreal Editor executable missing: {binary}")
    return binary


def verify_assets():
    manifest = json.loads((ROOT / "research/assets.json").read_text())
    count = 0
    for asset in manifest["assets"]:
        for source in asset["files"]:
            path = ROOT / source["path"]
            if not path.is_file():
                raise RuntimeError(f"Source asset missing: {path}; original URL: {source['url']}")
            if path.stat().st_size != source["size"] or hashlib.sha256(path.read_bytes()).hexdigest() != source["sha256"]:
                raise RuntimeError(f"Source asset checksum mismatch: {path}")
            count += 1
    print(f"Verified {count} original source texture files.")


def test():
    import bisect
    import math

    terrain_bytes = (ROOT / "Content/Geography/camaleno_terrain.json").read_bytes()
    terrain = json.loads(terrain_bytes)
    provenance = json.loads((ROOT / "research/geography-dem.json").read_text())
    imagery = json.loads((ROOT / "research/geography-imagery.json").read_text())
    notices = (ROOT / "Content/Geography/THIRD_PARTY_NOTICES.txt").read_text()

    def require(condition, description):
        if not condition:
            raise RuntimeError("Geography check failed: " + description)

    require(terrain["schema_version"] == 2, "unsupported terrain schema")
    width, height = terrain["width"], terrain["height"]
    require(type(width) is int and type(height) is int and 2 <= width <= 1024 and 2 <= height <= 1024,
            "grid dimensions exceed runtime budget")
    heights = terrain["heights_m"]
    require(len(heights) == width * height, "height count does not match grid dimensions")
    require(all(type(value) in (int, float) and math.isfinite(value) for value in heights),
            "nonfinite or nonnumeric terrain elevation")
    require(terrain["row_order"] == "north_to_south", "incorrect image/grid row orientation")
    require(terrain["world_axes"] == {"x": "east", "y": "south", "z": "up"}, "incorrect world axes")
    require(terrain["bounds_crs84"] == imagery["images"][0]["bboxWestSouthEastNorth"],
            "terrain edges do not match regional imagery")
    west, south, east, north = terrain["bounds_crs84"]
    require(north == 43.22 and north > 43.1997, "northern ridge is outside extended terrain")
    longitudes, latitudes = terrain["longitude_samples"], terrain["latitude_samples"]
    require(len(longitudes) == width and len(latitudes) == height, "axis lengths differ from dimensions")
    require(all(math.isfinite(value) for value in longitudes + latitudes), "invalid sample axis")
    require(all(a < b for a, b in zip(longitudes, longitudes[1:]))
            and all(a > b for a, b in zip(latitudes, latitudes[1:])), "sample axes are not strictly ordered")
    require([longitudes[0], latitudes[-1], longitudes[-1], latitudes[0]] == [west, south, east, north],
            "variable grid edges differ from imagery bounds")
    nw, ns, ne, nn = terrain["near_terrain"]["bounds_crs84"]
    for samples, lower, upper, scale in ((longitudes, nw, ne, terrain["meters_per_degree"]["longitude"]),
                                         (list(reversed(latitudes)), ns, nn, terrain["meters_per_degree"]["latitude"])):
        spacings = [(b-a)*scale for a, b in zip(samples, samples[1:])]
        near_spacings = [(b-a)*scale for a, b in zip(samples, samples[1:]) if lower <= a < b <= upper]
        require(all(4.9 < step < 30.1 for step in spacings), "degenerate or overlarge terrain spacing")
        require(near_spacings and all(4.9 < step <= 5.01 for step in near_spacings), "near terrain lost 5 m sampling")
    origin = terrain["origin"]
    require(west < origin["longitude"] < east and south < origin["latitude"] < north,
            "origin lies outside terrain")
    require(all(origin[key] == imagery["origin"][key] for key in ("latitude", "longitude")),
            "terrain and imagery origins differ")
    origin_col = min(range(width), key=lambda index: abs(longitudes[index]-origin["longitude"]))
    origin_row = min(range(height), key=lambda index: abs(latitudes[index]-origin["latitude"]))
    require(abs(longitudes[origin_col]-origin["longitude"]) < 1e-10
            and abs(latitudes[origin_row]-origin["latitude"]) < 1e-10,
            "origin is not represented by sample coordinates")
    require(terrain["origin_grid_index"] == {"column": origin_col, "row": origin_row},
            "recorded origin index differs from geographic coordinate lookup")
    require(abs(heights[origin_row*width+origin_col]-terrain["origin_surface_elevation_m"]) <= 0.001,
            "origin sample differs from recorded surface")
    require(origin["elevation_m"] == terrain["origin_surface_elevation_m"] == 573.652,
            "MDT05 world reference differs from origin surface")
    require(terrain["regional_origin_elevation_m"] == 572.917, "prior Copernicus reference lost")
    require(abs((heights[origin_row*width+origin_col]-origin["elevation_m"]
                 -terrain["route_elevation_offset_m"])*100 + 150) < 0.001,
            "starting ground no longer aligns at -150 cm")
    require(terrain["route_elevation_offset_m"] == 1.5, "cliff base alignment offset changed without review")
    require(terrain["horizontal_crs"] == "EPSG:4326" and "EGM2008" in terrain["vertical_crs"],
            "unexpected coordinate reference system")
    require(all(math.isfinite(value) and 0 < value < 120000
                for value in terrain["meters_per_degree"].values()), "invalid coordinate scale")
    require(hashlib.sha256(terrain_bytes).hexdigest() == provenance["output_sha256"],
            "runtime grid differs from provenance checksum")
    require(terrain_bytes == (ROOT / "Assets/Geography/camaleno_terrain.json").read_bytes(),
            "runtime grid differs from prepared source grid")
    require({key: value for key, value in terrain.items() if key != "heights_m"} == provenance["grid"],
            "runtime metadata differs from provenance")
    ridge = json.loads((ROOT / "Content/Geography/camaleno_ridge.json").read_text())
    require(ridge["schema_version"] == 1 and ridge["base_terrain_sha1"] == hashlib.sha1(terrain_bytes).hexdigest(),
            "ridge grid was prepared against different base terrain")
    first_column, last_column = ridge["first_column"], ridge["last_column"]
    first_row, last_row = ridge["first_row"], ridge["last_row"]
    subdivisions = ridge["subdivisions"]
    require(all(type(value) is int for value in (first_column, last_column, first_row, last_row, subdivisions))
            and 0 < first_column < last_column < width - 1
            and 0 < first_row < last_row < height - 1 and subdivisions in (3, 6)
            and latitudes[last_row] > nn,
            "ridge cannot be stitched safely outside the near terrain")
    target_spacing = 30.0 / subdivisions
    ridge_x = longitudes[first_column:last_column + 1]
    ridge_y = latitudes[first_row:last_row + 1]
    ridge_dimensions = []
    for axis, samples in (("longitude", ridge_x), ("latitude", ridge_y)):
        meters_per_degree = terrain["meters_per_degree"][axis]
        cell_lengths = [abs(end - start) * meters_per_degree for start, end in zip(samples, samples[1:])]
        ridge_dimensions.append(1 + sum(max(1, math.floor(length / target_spacing + 0.5)) for length in cell_lengths))
    ridge_heights = ridge["heights_m"]
    require(len(ridge_heights) == math.prod(ridge_dimensions)
            and all(type(value) in (int, float) and math.isfinite(value) and 0 < value < 3000 for value in ridge_heights),
            "ridge height samples are missing or do not match the stitched grid")
    for source in provenance["source_files"] + imagery["images"]:
        data = (ROOT / source["path"]).read_bytes()
        require(len(data) == source["bytes"] and hashlib.sha256(data).hexdigest() == source["sha256"],
                "source checksum mismatch: " + source["path"])
    for source in imagery["images"]:
        dx, rotate_y, rotate_x, dy, first_x, first_y = map(float, (ROOT / source["worldFile"]).read_text().splitlines())
        image_width, image_height = source["pixels"]
        expected = source["bboxWestSouthEastNorth"]
        actual = [first_x-dx/2, first_y+dy*(image_height-0.5),
                  first_x+dx*(image_width-0.5), first_y-dy/2]
        require(dx > 0 and dy < 0 and rotate_x == rotate_y == 0
                and all(abs(a-b) < 1e-9 for a, b in zip(actual, expected)),
                "image worldfile no longer matches geographic bounds: " + source["worldFile"])
    mdt = json.loads((ROOT / "research/geography-mdt05.json").read_text())
    require(mdt["output_sha256"] == provenance["output_sha256"] and mdt["source_grid"]["resolution_m"] == [5, 5],
            "MDT05 provenance does not match runtime terrain")
    license_source = mdt["archived_license"]
    require(hashlib.sha256((ROOT / license_source["path"]).read_bytes()).hexdigest() == license_source["sha256"],
            "archived IGN license checksum differs")
    vegetation_bytes = (ROOT / "Content/Geography/camaleno_trees.json").read_bytes()
    vegetation = json.loads(vegetation_bytes)
    tree_provenance = json.loads((ROOT / "research/geography-vegetation.json").read_text())
    require(tree_provenance["sha256"] == hashlib.sha256(vegetation_bytes).hexdigest()
            and tree_provenance["source_terrain_sha256"] == provenance["output_sha256"],
            "trees were not regenerated against current terrain")
    southward = [-value for value in latitudes]
    for tree in vegetation["trees"]:
        lon = origin["longitude"] + tree["x"] / (100 * terrain["meters_per_degree"]["longitude"])
        lat = origin["latitude"] - tree["y"] / (100 * terrain["meters_per_degree"]["latitude"])
        col, row = bisect.bisect_right(longitudes, lon)-1, bisect.bisect_right(southward, -lat)-1
        require(0 <= col < width-1 and 0 <= row < height-1, "tree outside terrain")
        fx = (lon-longitudes[col]) / (longitudes[col+1]-longitudes[col])
        fy = (latitudes[row]-lat) / (latitudes[row]-latitudes[row+1])
        a, b = heights[row*width+col:row*width+col+2]
        d, c = heights[(row+1)*width+col:(row+1)*width+col+2]
        surface = a+(b-a)*fx+(c-b)*fy if fy <= fx else a+(c-d)*fx+(d-a)*fy
        require(abs(tree["z"]-(surface-origin["elevation_m"]-terrain["route_elevation_offset_m"])*100) < 0.1,
                "tree root differs from rendered terrain triangle")
    for required_notice in (terrain["attribution"], terrain["liability_notice"], imagery["attribution"],
                            terrain["near_terrain"]["attribution"],
                            imagery["licenseUrl"], imagery["ccLicenseUrl"],
                            "https://www.fab.com/listings/c47f6376-20c4-4631-a6d6-82f626652691",
                            "https://www.fab.com/eula"):
        require(required_notice in notices, "packaged attribution or license notice missing")
    print(f"Verified {width}×{height} terrain samples, georeferencing, source provenance and packaged notices.")
    test_core()
    verify_assets()


def test_core():
    compiler = shutil.which("clang++")
    if not compiler:
        raise RuntimeError("clang++ not found. Install Xcode command-line tools.")
    output = ROOT / "Saved/Tests/climb_simulation_test"
    output.parent.mkdir(parents=True, exist_ok=True)
    run([compiler, "-std=c++17", "-Wall", "-Wextra", "-Werror", "-pedantic",
         "-I", ROOT / "Source/ViaFerrata/Public",
         ROOT / "Source/ViaFerrata/Private/ClimbSimulation.cpp",
         ROOT / "Tests/climb_simulation_test.cpp", "-o", output], use_xcode=False)
    run([output], use_xcode=False)
    cut_output = ROOT / "Saved/Tests/terrain_cut_test"
    run([compiler, "-std=c++17", "-Wall", "-Wextra", "-Werror", "-pedantic",
         "-I", ROOT / "Source/ViaFerrata/Public", ROOT / "Tests/terrain_cut_test.cpp",
         "-o", cut_output], use_xcode=False)
    run([cut_output], use_xcode=False)


def build(engine):
    run(["/bin/bash", engine / "Engine/Build/BatchFiles/Mac/Build.sh",
         "ViaFerrataEditor", "Mac", "Development", PROJECT, "-WaitMutex", "-NoHotReloadFromIDE"])


def prepare(engine):
    verify_assets()
    prepare_grass_source()
    prepare_rock_contacts()
    status = ROOT / "Saved/bootstrap-result.json"
    status.unlink(missing_ok=True)
    logs = ROOT / "Saved/Logs"
    logs.mkdir(parents=True, exist_ok=True)
    run([editor(engine, True), PROJECT, "-unattended", "-nosplash", "-NullRHI",
         "-abslog=" + str(logs / "Prepare.log"),
         "-ExecutePythonScript=" + str(ROOT / "Scripts/bootstrap_unreal.py")])
    if not status.is_file() or not json.loads(status.read_text()).get("prepared"):
        raise RuntimeError("Unreal content preparation did not report success. Inspect Saved/Logs.")
    print("Prepared playable maps, Blueprint subclasses and materials.")


def prepare_grass_source():
    manifest = json.loads((ROOT / "research/grass.json").read_text())
    derived = next(file for file in manifest["files"] if "derived_from" in file)
    destination = ROOT / derived["path"]
    if destination.is_file():
        return  # The Unreal importer verifies its pinned checksum.
    centering = manifest["centering"]
    source = ROOT / derived["derived_from"]
    contents = bytearray(source.read_bytes())
    if hashlib.sha256(contents).hexdigest() != centering["source_sha256"]:
        raise RuntimeError(f"Cannot center grass mesh with unverified bytes: {source}")
    for offsets in centering["numeric_field_byte_offsets"].values():
        for offset in offsets:
            struct.pack_into("<d", contents, offset, 0.0)
    if hashlib.sha256(contents).hexdigest() != derived["sha256"]:
        raise RuntimeError("Centered grass mesh does not match the pinned derivative")
    temporary = destination.with_suffix(".fbx.part")
    temporary.write_bytes(contents)
    temporary.replace(destination)


def prepare_rock_contacts():
    source = ROOT / "Assets/Source/quarry_cliff/raw/Quarry_Cliff_ubhvccfda_Raw.fbx"
    if not source.is_file():
        return
    generator = ROOT / "Scripts/prepare_rock_contact.py"
    destination = ROOT / "Content/Geography/camaleno_hand_rock.bin"
    if destination.is_file() and destination.stat().st_mtime >= max(source.stat().st_mtime, generator.stat().st_mtime):
        return
    geography_python = ROOT / ".venv-geography/bin/python"
    run([geography_python if geography_python.is_file() else sys.executable, generator], use_xcode=False)


def require_map(name="Camaleno"):
    if not (ROOT / "Content/Maps" / f"{name}.umap").is_file():
        raise RuntimeError(f"{name} map has not been generated. Run build and then prepare first.")


def preview_pandillo(engine):
    terrain = ROOT / "Assets/Generated/Pandillo/pandillo_terrain.json"
    if not terrain.is_file():
        raise RuntimeError("Prepare the verified terrain with .venv-geography/bin/python Scripts/prepare_pandillo.py first.")
    destination = ROOT / "Saved/Geography" / terrain.name
    destination.parent.mkdir(parents=True, exist_ok=True)
    shutil.copyfile(terrain, destination)
    woodland = terrain.with_name("pandillo_trees.json")
    staged_woodland = destination.with_name(woodland.name)
    if woodland.is_file():
        if json.loads(woodland.read_text())["source_terrain_sha256"] != hashlib.sha256(terrain.read_bytes()).hexdigest():
            raise RuntimeError("Pandillo woodland predates the terrain grid. Run Scripts/prepare_pandillo_woodland.py again.")
        shutil.copyfile(woodland, staged_woodland)
    else:
        staged_woodland.unlink(missing_ok=True)
    logs = ROOT / "Saved/Logs"
    logs.mkdir(parents=True, exist_ok=True)
    preparation_log = logs / "Prepare-PandilloPreview.log"
    preparation_log.unlink(missing_ok=True)
    run([editor(engine, True), PROJECT, "-unattended", "-nosplash", "-NullRHI",
         "-abslog=" + str(preparation_log), "-ExecutePythonScript=" + str(ROOT / "Scripts/preview_pandillo.py")], timeout=300)
    if "Pandillo terrain preview prepared." not in preparation_log.read_text(errors="replace"):
        raise RuntimeError(f"Pandillo preview preparation failed. Inspect {preparation_log}")

    output = ROOT / "Saved/TerrainPreviews/Pandillo"
    captures = [output / name for name in ("outward.png", "wall.png")]
    for path in captures:
        path.unlink(missing_ok=True)
    runtime_log = logs / "Preview-Pandillo.log"
    runtime_log.unlink(missing_ok=True)
    run([editor(engine), PROJECT, "/Game/Pandillo/PandilloTerrainPreview", "-game", "-windowed",
         "-ResX=1600", "-ResY=900", "-nosplash", "-unattended", "-VFPreviewCapture", "-ExecCmds=r.SetRes 1920x1080w",
         "-abslog=" + str(runtime_log)], timeout=240)
    log = runtime_log.read_text(errors="replace")
    if (not all(path.is_file() and path.stat().st_size > 0 for path in captures) or
            log.count("cm above rendered terrain") != len(captures) or
            re.search(r"LogOutputDevice: Error:|Fatal error:|Assertion failed:", log)):
        raise RuntimeError(f"Native Pandillo preview checks failed. Inspect {runtime_log}")
    print(f"Captured two verified terrain views in {output}")


def play(engine, scenario=None):
    local_maps = {"sorrosal-section": "Sorrosal", "valdeon-preview": "Valdeon",
                  "valdeon-falls": "Valdeon", "valdeon-section": "Valdeon", "socueva-unlock": "Valdeon",
                  "socueva-preview": "Socueva", "socueva-wet": "Socueva", "socueva-section": "Socueva",
                  "penarruscos-unlock": "Socueva", "penarruscos-preview": "Penarruscos",
                  "penarruscos-section": "Penarruscos", "penarruscos-wet": "Penarruscos"}
    map_name = local_maps.get(scenario, "Camaleno")
    require_map(map_name)
    logs = ROOT / "Saved/Logs"
    logs.mkdir(parents=True, exist_ok=True)
    command = [editor(engine), PROJECT, f"/Game/Maps/{map_name}", "-game", "-windowed",
               "-ResX=1600", "-ResY=900", "-nosplash", "-log",
               "-abslog=" + str(logs / ("Playtest-" + scenario + ".log" if scenario else "Play.log"))]
    if scenario:
        directory = ROOT / "Saved/Playtests" / scenario
        directory.mkdir(parents=True, exist_ok=True)
        result = directory / "result.json"
        result.unlink(missing_ok=True)
        # Preserve old screenshots under a separate name; only new captures count.
        previous = directory / "previous"
        previous.mkdir(exist_ok=True)
        for png in directory.glob("*.png"):
            png.replace(previous / png.name)
        command += ["-VFAutoPlay=" + scenario, "-unattended", "-ExecCmds=r.SetRes 1920x1080w"]
        full_route = scenario in {"valdeon-section", "socueva-unlock", "socueva-section", "socueva-wet"}
        timeout = 4500 if scenario == "campaign" else 1800 if scenario == "penarruscos-unlock" else 1350 if full_route else 600
        run(command, timeout=timeout)
        runtime_log = (logs / ("Playtest-" + scenario + ".log")).read_text(errors="replace")
        errors = r"LogOutputDevice: Error:|Fatal error:|Assertion failed:|Failed to compile Material for platform|will use default material"
        if re.search(errors, runtime_log, re.IGNORECASE):
            raise RuntimeError("Unreal reported a runtime error or material fallback. Inspect Saved/Logs/Playtest-" + scenario + ".log")
        if (scenario == "quit" and not result.is_file() and "quit_from_pause_pressed" in runtime_log
                and (directory / "04_pause_quit.png").is_file()):
            print("The configured Quit input closed the paused game. The pause screen capture is in", directory)
            return
        if not result.is_file():
            raise RuntimeError(f"No native playtest report: {result}")
        report = json.loads(result.read_bytes())
        if not report.get("passed"):
            raise RuntimeError(f"Native playtest failed: {report.get('summary', 'no summary')}. See {result}")
        captures = list(directory.glob("*.png"))
        if not captures:
            raise RuntimeError("Gameplay report passed but no rendered screenshot was captured.")
        print(f"Native scripted playtest passed. Inspect captures in {directory}; visual quality still requires review.")
    else:
        run(command)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("command", choices=["doctor", "test", "test-core", "build", "prepare", "play", "playtest",
                                            "preview-pandillo", "package"])
    parser.add_argument("--engine", help="UE installation root containing Engine/")
    parser.add_argument("--archive-dir", type=Path, default=ROOT / "Builds/Mac",
                        help="Output folder for package; use a new folder to preserve an open review build")
    parser.add_argument("--scenario", choices=["ascent", "protected", "fatal", "misstep", "loose", "wind", "rockfall",
                                               "insects", "movement", "wet", "hardware", "clip-weight", "transfer", "quit", "tremor", "pandillo",
                                               "sorrosal", "sorrosal-section", "valdeon", "valdeon-preview", "campaign",
                                               "valdeon-falls", "valdeon-section", "socueva-unlock", "socueva-preview",
                                               "socueva-wet", "socueva-section", "penarruscos-unlock", "penarruscos-preview",
                                               "penarruscos-section", "penarruscos-wet"], default="ascent")
    args = parser.parse_args()
    if args.command == "test-core":
        test_core()
        return
    if args.command == "test":
        test()
        return
    engine = find_engine(args.engine)
    if args.command == "doctor":
        print(f"Engine: {engine}\nEditor: {editor(engine)}")
        run(["/usr/bin/xcodebuild", "-version"])
        print("Compiler/SDK compatibility must also pass Unreal's build checks.")
    elif args.command == "build": build(engine)
    elif args.command == "prepare": prepare(engine)
    elif args.command == "play": play(engine)
    elif args.command == "playtest": play(engine, args.scenario)
    elif args.command == "preview-pandillo": preview_pandillo(engine)
    else:
        require_map()
        require_map("Pandillo")
        require_map("Sorrosal")
        require_map("Valdeon")
        require_map("Socueva")
        require_map("Penarruscos")
        archive = args.archive_dir.expanduser().resolve()
        run(["/bin/bash", engine / "Engine/Build/BatchFiles/RunUAT.sh", "BuildCookRun",
             "-project=" + str(PROJECT), "-noP4", "-platform=Mac", "-clientconfig=Development",
             "-build", "-cook", "-stage", "-pak", "-package", "-archive",
             "-archivedirectory=" + str(archive)])
        app = archive / "ViaFerrata.app"
        paks = app / "Contents/UE/ViaFerrata/Content/Paks"
        if not (app / "Contents/MacOS/ViaFerrata").is_file() or not any(paks.glob("*.pak")):
            raise RuntimeError("Archive is missing its executable or cooked game data; packaging is incomplete.")
        shutil.copyfile(ROOT / "Content/Geography/THIRD_PARTY_NOTICES.txt", archive / "THIRD_PARTY_NOTICES.txt")
        print(f"Self-contained macOS review app: {app}")


if __name__ == "__main__":
    try:
        main()
    except (RuntimeError, subprocess.CalledProcessError, subprocess.TimeoutExpired, OSError) as error:
        print(f"ERROR: {error}", file=sys.stderr)
        sys.exit(1)
