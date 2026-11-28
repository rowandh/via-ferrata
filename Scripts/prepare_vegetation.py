"""Derive approximate woodland instances from PNOA imagery and the rendered terrain.

Run: .venv-geography/bin/python Scripts/prepare_vegetation.py
No downloads or Unreal dependencies. These are not surveyed individual trees.
"""

import hashlib
import json
import math
from pathlib import Path
import tempfile

import numpy as np
import rasterio
from rasterio.enums import Resampling
from rasterio.windows import Window

ROOT = Path(__file__).resolve().parents[1]


def write_text_atomically(target, text):
    # The running game may read this file during regeneration.
    with tempfile.NamedTemporaryFile(mode="w", encoding="utf-8", dir=target.parent,
                                     prefix=target.name+".", suffix=".tmp", delete=False) as output:
        temporary = Path(output.name)
        output.write(text)
    try:
        temporary.replace(target)
    finally:
        temporary.unlink(missing_ok=True)


def box_mean(values, radius):
    padded = np.pad(values, radius, mode="edge").astype(np.float64)
    summed = np.pad(padded, ((1, 0), (1, 0))).cumsum(0).cumsum(1)
    diameter = radius * 2 + 1
    return (summed[diameter:, diameter:] - summed[:-diameter, diameter:]
            - summed[diameter:, :-diameter] + summed[:-diameter, :-diameter]) / diameter**2


def triangle_height(grid, column, row):
    x, y = np.floor(column).astype(int), np.floor(row).astype(int)
    fx, fy = column - x, row - y
    a, b, c, d = grid[y, x], grid[y, x+1], grid[y+1, x+1], grid[y+1, x]
    # Match FerrataEnvironment's NW-to-SE mesh diagonal, not a different raw DEM surface.
    return np.where(fy <= fx, a + (b-a)*fx + (c-b)*fy, a + (c-d)*fx + (d-a)*fy)


def axis_index(samples, values):
    samples = np.asarray(samples)
    indices = np.searchsorted(samples, values, side="right") - 1
    if np.any(indices < 0) or np.any(indices >= len(samples) - 1):
        raise ValueError("Vegetation is outside terrain sample axes")
    return indices + (values-samples[indices]) / (samples[indices+1]-samples[indices])


def outer_density(radius):
    return max(0.0, min(1.0, (1800.0-radius) / 300.0))


def outer_spacing(radius):
    return 11.0 + 13.0*max(0.0, min(1.0, (radius-700.0)/450.0))


def extend_woodland(terrain, imagery, local_trees):
    """Independent RNG and source crop keep the original 700m layout unchanged."""
    source = next(item for item in imagery["images"] if "region" in item["name"])
    photo_path = ROOT / source["path"]
    assert hashlib.sha256(photo_path.read_bytes()).hexdigest() == source["sha256"]
    west, south, east, north = source["bboxWestSouthEastNorth"]
    origin, meters = terrain["origin"], terrain["meters_per_degree"]
    with rasterio.open(photo_path) as dataset:
        # Crop original pixels; regional imagery has a different, non-square ground footprint.
        lon0, lon1 = origin["longitude"]-1900/meters["longitude"], origin["longitude"]+1900/meters["longitude"]
        lat0, lat1 = origin["latitude"]-1900/meters["latitude"], origin["latitude"]+1900/meters["latitude"]
        col0 = math.floor((lon0-west)/(east-west)*dataset.width)
        col1 = math.ceil((lon1-west)/(east-west)*dataset.width)
        row0 = math.floor((north-lat1)/(north-south)*dataset.height)
        row1 = math.ceil((north-lat0)/(north-south)*dataset.height)
        assert 0 <= col0 < col1 <= dataset.width and 0 <= row0 < row1 <= dataset.height
        rgb = dataset.read(window=Window(col0, row0, col1-col0, row1-row0)).transpose(1, 2, 0)
        longitude_step, latitude_step = (east-west)/dataset.width, (north-south)/dataset.height
    crop_west, crop_north = west+col0*longitude_step, north-row0*latitude_step
    dx, dy = longitude_step*meters["longitude"], latitude_step*meters["latitude"]
    radius = max(1, round(9 / math.sqrt(dx*dy)))
    red, green, blue = rgb.astype(np.float32).transpose(2, 0, 1)
    brightness = (red+green+blue)/3
    green_pixels = ((green-red >= 8) & (green > red*1.12) & (green >= blue*0.97)
                    & (green > 35) & (green < 135) & (brightness < 120))
    coverage = box_mean(green_pixels, radius)
    mean = box_mean(brightness, radius)
    texture = np.sqrt(np.maximum(0, box_mean(brightness**2, radius)-mean**2))
    # Require the candidate's own pixel to qualify too, excluding roads through woodland.
    woodland = green_pixels & (coverage >= .72) & (texture >= 6) & (mean < 110)

    cell_size = 7.0
    occupied = {}
    def remember(x, y):
        key = (math.floor(x/cell_size), math.floor(y/cell_size))
        occupied.setdefault(key, []).append((x, y))
    def clear(x, y):
        cx, cy = math.floor(x/cell_size), math.floor(y/cell_size)
        return all((x-px)**2+(y-py)**2 >= cell_size**2
                   for ix in range(cx-1, cx+2) for iy in range(cy-1, cy+2)
                   for px, py in occupied.get((ix, iy), ()))
    for tree in local_trees:
        remember(tree["x"]/100, tree["y"]/100)
    rng = np.random.default_rng(87144)
    candidates = []
    seam_rejections = 0
    for y_base in np.arange(-1800, 1801, 10):
        for x_base in np.arange(-1800, 1801, 10):
            x, y = round(float(x_base+rng.uniform(-1.5, 1.5)), 4), round(float(y_base+rng.uniform(-1.5, 1.5)), 4)
            distance = math.hypot(x, y)
            probability = (10.0/outer_spacing(distance))**2 * outer_density(distance)
            if not 700 < distance < 1800 or rng.random() >= probability:
                continue
            lon = origin["longitude"]+x/meters["longitude"]
            lat = origin["latitude"]-y/meters["latitude"]
            col, row = math.floor((lon-crop_west)/longitude_step), math.floor((crop_north-lat)/latitude_step)
            if not woodland[row, col]:
                continue
            if not clear(x, y):
                seam_rejections += 1
                continue
            candidates.append((x, y, lon, lat, col, row))
            remember(x, y)
    uncapped_count = len(candidates)
    if len(candidates) > 3000:
        # Weighted sampling protects the seam without spending almost the whole
        # budget there. The smooth radial weight retains some distant woodland.
        distances = np.asarray([math.hypot(c[0], c[1]) for c in candidates])
        t = np.clip((distances-700)/450, 0, 1)
        weights = 1+7*(1-t*t*(3-2*t))
        priorities = -np.log(np.maximum(rng.random(len(candidates)), 1e-12))/weights
        selected = np.argsort(priorities, kind="stable")[:3000]
        candidates = [candidates[i] for i in sorted(selected)]
    if not candidates:
        raise RuntimeError("No outer woodland candidates; inspect regional crop and thresholds")
    coordinates = np.asarray(candidates)
    grid = np.asarray(terrain["heights_m"]).reshape(terrain["height"], terrain["width"])
    elevations = triangle_height(grid, axis_index(terrain["longitude_samples"], coordinates[:, 2]),
                                axis_index(-np.asarray(terrain["latitude_samples"]), -coordinates[:, 3]))
    trees = [{"x": round(c[0]*100, 2), "y": round(c[1]*100, 2),
              "z": round((float(z)-origin["elevation_m"]-terrain["route_elevation_offset_m"])*100, 2),
              "scale": round(float(rng.uniform(2, 3.5)), 4), "yaw": round(float(rng.uniform(0, 360)), 3)}
             for c, z in zip(candidates, elevations)]
    assert len(trees) <= 3000
    assert all(700 < math.hypot(t["x"], t["y"])/100 < 1800 for t in trees)
    assert all(woodland[c[5], c[4]] and green_pixels[c[5], c[4]] for c in candidates)
    assert all(abs(t["z"]-(float(z)-origin["elevation_m"]-terrain["route_elevation_offset_m"])*100) <= .0051
               for t, z in zip(trees, elevations))
    # Recheck final, rounded positions against the local trees and each other.
    occupied.clear()
    for tree in local_trees:
        remember(tree["x"]/100, tree["y"]/100)
    for tree in trees:
        x, y = tree["x"]/100, tree["y"]/100
        assert clear(x, y)
        remember(x, y)
    assert all(all(math.isfinite(value) for value in tree.values()) for tree in trees)

    overlay = rgb.copy()
    overlay[woodland] = (overlay[woodland]*.5+np.array([20, 180, 40])*.5).astype(np.uint8)
    for tree, mark in [(t, [255, 210, 30]) for t in local_trees] + [(t, [50, 225, 255]) for t in trees]:
        lon, lat = origin["longitude"]+tree["x"]/(100*meters["longitude"]), origin["latitude"]-tree["y"]/(100*meters["latitude"])
        col, row = int((lon-crop_west)/longitude_step), int((crop_north-lat)/latitude_step)
        overlay[max(0, row-1):row+2, col] = mark
        overlay[row, max(0, col-1):col+2] = mark
    preview = ROOT / "Assets/Geography/camaleno_vegetation_outer_mask_preview.png"
    with rasterio.open(preview, "w", driver="PNG", width=rgb.shape[1]*2, height=rgb.shape[0], count=3, dtype="uint8") as out:
        out.write(np.concatenate((rgb, overlay), axis=1).transpose(2, 0, 1))
    metadata = {"tree_count": len(trees), "source_image": source, "seed": 87144,
                "inner_radius_m": 700, "outer_radius_m": 1800, "taper_start_m": 1500,
                "density_probability": "(10 / (11+13*clamp((radius_m-700)/450,0,1)))^2 * clamp((1800-radius_m)/300,0,1)",
                "candidate_spacing_m": 10, "candidate_jitter_m": 1.5, "maximum_instances": 3000,
                "equivalent_spacing_before_cap_m": {"at700m": 11, "at1150m_and_beyond": 24},
                "uncapped_tree_count": uncapped_count,
                "budget_selection": "Deterministic weighted sampling without replacement: smallest -log(uniformRandom)/(1+7*(1-smoothstep(clamp((radius-700)/450,0,1)))) priorities. Smooth weight8 at700m to1 at1150m protects the seam while retaining distant woodland; the cap reduces achieved density below the uncapped spacing profile.",
                "regional_pixel_size_m": [dx, dy], "classification_window_pixels": 2*radius+1,
                "classification_window_m": [(2*radius+1)*dx, (2*radius+1)*dy],
                "classification": "Same green/dark/texture thresholds as local woodland, plus qualifying center pixel; native regional pixels in a 3.8km crop.",
                "minimum_cross_ring_spacing_m": 7, "seam_rejections": seam_rejections,
                "radial_counts": {f"{lo}-{hi}": sum(lo <= math.hypot(t['x'], t['y'])/100 < hi for t in trees)
                                  for lo, hi in ((700, 800), (800, 900), (900, 1000), (1000, 1150), (1150, 1500), (1500, 1650), (1650, 1800))},
                "preview": str(preview.relative_to(ROOT)),
                "preview_key": "Left: original regional imagery crop. Right: qualifying mask green; unchanged local trees yellow; new outer trees cyan."}
    return trees, metadata


def main():
    assert np.allclose(box_mean(np.ones((5, 5)), 2), 1)
    test_grid = np.array([[0., 0.], [0., 10.]])
    assert np.allclose(triangle_height(test_grid, np.array([0.75, 0.25]), np.array([0.25, 0.75])), [2.5, 2.5])
    assert np.allclose(axis_index([0, 5, 35], np.array([2.5, 5, 20])), [0.5, 1, 1.5])
    assert outer_density(700) == outer_density(1500) == 1
    assert outer_density(1650) == .5 and outer_density(1800) == outer_density(1900) == 0
    assert outer_spacing(700) == 11 and outer_spacing(925) == 17.5 and outer_spacing(1150) == outer_spacing(1800) == 24
    terrain = json.loads((ROOT / "Content/Geography/camaleno_terrain.json").read_text())
    imagery = json.loads((ROOT / "research/geography-imagery.json").read_text())
    source = next(item for item in imagery["images"] if "local" in item["name"])
    photo_path = ROOT / source["path"]
    assert hashlib.sha256(photo_path.read_bytes()).hexdigest() == source["sha256"]
    west, south, east, north = source["bboxWestSouthEastNorth"]
    origin = terrain["origin"]
    meters = terrain["meters_per_degree"]
    resolution = 1024
    with rasterio.open(photo_path) as dataset:
        rgb = dataset.read(out_shape=(3, resolution, resolution), resampling=Resampling.average).transpose(1, 2, 0)
    red, green, blue = rgb.astype(np.float32).transpose(2, 0, 1)
    brightness = (red + green + blue) / 3
    # Dense green, dark, textured neighborhoods reject most dry fields, roads and bare rock.
    green_pixels = ((green - red >= 8) & (green > red * 1.12) & (green >= blue * 0.97)
                    & (green > 35) & (green < 135) & (brightness < 120))
    coverage = box_mean(green_pixels, 4)
    local_mean = box_mean(brightness, 4)
    texture = np.sqrt(np.maximum(0, box_mean(brightness**2, 4) - local_mean**2))
    woodland = (coverage >= 0.72) & (texture >= 6) & (local_mean < 110)
    rng = np.random.default_rng(87143)
    candidates = []
    for y_base in np.arange(-690, 691, 10):
        for x_base in np.arange(-690, 691, 10):
            x, y = x_base + rng.uniform(-1.5, 1.5), y_base + rng.uniform(-1.5, 1.5)
            if not 15 <= math.hypot(x, y) <= 700:
                continue
            lon = origin["longitude"] + x / meters["longitude"]
            lat = origin["latitude"] - y / meters["latitude"]
            col = int((lon - west) / (east - west) * resolution)
            row = int((north - lat) / (north - south) * resolution)
            if 0 <= col < resolution and 0 <= row < resolution and woodland[row, col]:
                candidates.append((x, y, lon, lat, col, row))
    # Keep a bounded sparse representation of the actual woodland footprint.
    if len(candidates) > 4000:
        selection = sorted(rng.choice(len(candidates), 4000, replace=False))
        candidates = [candidates[index] for index in selection]
    if not candidates:
        raise RuntimeError("No woodland candidates; inspect the image/mask before changing thresholds")
    coordinates = np.asarray(candidates)
    grid = np.asarray(terrain["heights_m"]).reshape(terrain["height"], terrain["width"])
    column = axis_index(terrain["longitude_samples"], coordinates[:, 2])
    row = axis_index(-np.asarray(terrain["latitude_samples"]), -coordinates[:, 3])
    heights = triangle_height(grid, column, row)
    trees = []
    for candidate, elevation in zip(candidates, heights):
        x, y, _, _, _, _ = candidate
        trees.append({"x": round(x * 100, 2), "y": round(y * 100, 2),
                      "z": round((float(elevation) - origin["elevation_m"] - terrain["route_elevation_offset_m"]) * 100, 2),
                      "scale": round(float(rng.uniform(2, 3.5)), 4),
                      "yaw": round(float(rng.uniform(0, 360)), 3)})
    xy = np.asarray([[tree["x"], tree["y"]] for tree in trees]) / 100
    minimum_spacing = min(float(np.linalg.norm(xy[index+1:] - point, axis=1).min())
                          for index, point in enumerate(xy[:-1])) if len(xy) > 1 else 0
    assert minimum_spacing >= 6.999
    assert len(trees) <= 4000 and all(2 <= tree["scale"] <= 3.5 for tree in trees)
    assert all(14.999 <= np.linalg.norm(point) <= 700.001 for point in xy)
    assert all(all(math.isfinite(value) for value in tree.values()) for tree in trees)
    assert all(abs(tree["z"] - (float(elevation) - origin["elevation_m"]
                              - terrain["route_elevation_offset_m"]) * 100) <= 0.0051
               for tree, elevation in zip(trees, heights))
    local_count = len(trees)
    local_hash = hashlib.sha256(json.dumps(trees, separators=(",", ":"), sort_keys=True).encode()).hexdigest()
    outer_trees, outer_metadata = extend_woodland(terrain, imagery, trees)
    trees.extend(outer_trees)
    assert hashlib.sha256(json.dumps(trees[:local_count], separators=(",", ":"), sort_keys=True).encode()).hexdigest() == local_hash
    all_xy = np.asarray([[tree["x"], tree["y"]] for tree in trees])/100
    minimum_spacing = min(minimum_spacing,
        min(float(np.linalg.norm(all_xy[:i]-all_xy[i], axis=1).min()) for i in range(local_count, len(trees))))
    assert minimum_spacing >= 7 and len(trees) <= 7000
    report = {
        "schema_version": 1,
        "placement": "PNOA-derived approximate woodland; not surveyed individual trees",
        "origin": origin, "world_axes": {"x": "east", "y": "south", "z": "up"},
        "position_units": "centimeters", "yaw_units": "degrees",
        "route_elevation_offset_m": terrain["route_elevation_offset_m"],
        "canopy_height_correction_m": 0, "authored_tree_height_m": 4.6,
        "trees": trees,
    }
    target = ROOT / "Content/Geography/camaleno_trees.json"
    encoded = json.dumps(report, separators=(",", ":"), ensure_ascii=False, allow_nan=False) + "\n"
    write_text_atomically(target, encoded)
    overlay = rgb.copy()
    overlay[woodland] = (overlay[woodland].astype(float) * 0.5 + np.array([20, 180, 40]) * 0.5).astype(np.uint8)
    for _, _, _, _, col, row in candidates:
        overlay[max(0, row-2):row+3, col] = [255, 210, 30]
        overlay[row, max(0, col-2):col+3] = [255, 210, 30]
    preview = ROOT / "Assets/Geography/camaleno_vegetation_mask_preview.png"
    with rasterio.open(preview, "w", driver="PNG", width=resolution * 2, height=resolution,
                       count=3, dtype="uint8") as output:
        output.write(np.concatenate((rgb, overlay), axis=1).transpose(2, 0, 1))
    provenance = {
        "output": str(target.relative_to(ROOT)), "sha256": hashlib.sha256(encoded.encode()).hexdigest(),
        "tree_count": len(trees), "local_tree_count": local_count, "local_trees_sha256": local_hash,
        "outer_ring": outer_metadata, "source_image": source,
        "source_dem": "Content/Geography/camaleno_terrain.json",
        "source_dem_provenance": "research/geography-dem.json",
        "seed": 87143, "radius_m": 1800, "local_radius_m": 700, "route_exclusion_radius_m": 15,
        "local_candidate_spacing_m": 10, "local_candidate_jitter_m": 1.5,
        "maximum_instances": 7000, "local_maximum_instances": 4000,
        "minimum_instance_spacing_m": minimum_spacing,
        "classification": "1024px mean-resampled PNOA RGB: G-R>=8, G>1.12R, G>=0.97B, 35<G<135, meanRGB<120. A 9x9 neighborhood requires >=72% qualifying pixels, brightness standard deviation >=6, neighborhood brightness <110.",
        "placement": report["placement"],
        "source_terrain_sha256": hashlib.sha256((ROOT / "Content/Geography/camaleno_terrain.json").read_bytes()).hexdigest(),
        "height_formula_cm": "(rendered_terrain_triangle_m - origin_elevation_m - route_elevation_offset_m)*100",
        "height_sampling": "Piecewise-linear interpolation of variable longitude/latitude axes and the NW-to-SE triangle diagonal, matching FerrataEnvironment Terrain.Quad.",
        "canopy_height_correction_m": 0,
        "checks": ["Triangle interpolation checked on both sides of NW-SE diagonal", "Variable-spacing axis lookup checked", "All tree roots match rendered terrain height within 0.0051 cm encoding tolerance", "Minimum spacing, radius and finite coordinates validated", "Local layout hash unchanged after extension", "Outer ring independently seeded, capped at 3000 and tapered from 1500 to 1800 m", "All outer tree center pixels and surrounding neighborhoods pass woodland classification", "Rounded placement preserves at least 7m spacing across ring seam"],
        "route_elevation_offset_m": terrain["route_elevation_offset_m"],
        "tree_height_range_m": [9.2, 16.1],
        "preview": str(preview.relative_to(ROOT)),
        "preview_key": "Local 700m layout: left source aerial image, right green woodland mask and yellow centers. Outer ring preview is recorded separately.",
        "limitations": [
            "Color/texture classification is approximate and can confuse shrubs, orchard foliage, shaded fields or forest edges; it does not identify species or individual trees.",
            "Roots sit on the visible near MDT05 ground-terrain triangles, with no canopy subtraction. Tree positions/sizes are inferred from imagery, not surveyed; source terrain is 5 m with integer-metre elevations and does not resolve roots or microrelief.",
            "The outer ring extends onto regional Copernicus DSM terrain, which can include existing canopy height. Roots match the rendered surface but cannot be claimed to match surveyed ground beneath trees.",
            "Tree species/size and yaw are illustrative; this is sparse woodland infill over real imagery, not a forest inventory.",
            "Roads, light rocks and dry fields are largely rejected by color; no surveyed road, water or building exclusion polygons are available. Very dark blue-shadowed woodland is deliberately omitted to reduce river/shadow false positives.",
        ],
        "attribution": imagery["attribution"], "license_url": imagery["ccLicenseUrl"],
    }
    write_text_atomically(ROOT / "research/geography-vegetation.json",
                          json.dumps(provenance, indent=2, ensure_ascii=False) + "\n")
    print(json.dumps({"trees": len(trees), "unchanged_local_trees": local_count, "outer_trees": len(outer_trees),
                      "minimum_spacing_m": minimum_spacing, "output": str(target), "preview": str(preview),
                      "outer_preview": outer_metadata["preview"]}, indent=2))


if __name__ == "__main__":
    main()
