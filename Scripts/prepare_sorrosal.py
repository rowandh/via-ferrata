"""Generate Sorrosal's georeferenced terrain and woodland from local IGN inputs.

Run with .venv-geography/bin/python. Source requests and checksums live in
research/sorrosal-geography.json. This script never fetches or edits originals.
"""

import hashlib
import json
import math
import warnings

import numpy as np
import rasterio
from rasterio.enums import Resampling
from rasterio.errors import NotGeoreferencedWarning

from prepare_geography import ROOT, self_check
from prepare_pandillo import local_plane_drift, sample_mdt, wgs84_scale
from prepare_vegetation import axis_index, box_mean, triangle_height, write_text_atomically


MANIFEST = ROOT / "research/sorrosal-geography.json"
TERRAIN = ROOT / "Content/Geography/sorrosal_terrain.json"
WOODLAND = TERRAIN.with_name("sorrosal_trees.json")
SEED = 951437


def verified_file(record):
    path = ROOT / record["path"]
    data = path.read_bytes()
    if len(data) != record["size_bytes"] or hashlib.sha256(data).hexdigest() != record["sha256"]:
        raise ValueError(f"Sorrosal input differs from its source record: {path}")
    return path


def grid_axis(minimum, origin, maximum, lower_m, upper_m, metres_per_degree, fine, broad):
    a, b = origin + lower_m / metres_per_degree, origin + upper_m / metres_per_degree
    if not minimum < a < origin < b < maximum:
        raise ValueError("Sorrosal gorge tessellation lies outside the source imagery")
    knots = (minimum, a, origin, b, maximum)
    sections = []
    for lo, hi, spacing in zip(knots, knots[1:], (broad, fine, fine, broad)):
        segments = math.ceil((hi - lo) * metres_per_degree / spacing)
        sections.append(np.linspace(lo, hi, segments + 1)[:-1])
    return np.concatenate((*sections, [maximum]))


def build_terrain(manifest, sources):
    mdt, valley, near = manifest["downloaded_sources"]
    west, south, east, north = bounds = valley["bounds_crs84_west_south_east_north"]
    detail = near["bounds_crs84_west_south_east_north"]
    origin = dict(manifest["origin_crs84"])
    lon, lat = origin["longitude"], origin["latitude"]
    if not (west < detail[0] < lon < detail[2] < east and south < detail[1] < lat < detail[3] < north):
        raise ValueError("Near imagery and datum must lie inside the regional image")
    scale = wgs84_scale(lat)
    grid = manifest["runtime_grid"]
    min_x, min_y, max_x, max_y = grid["gorge_bounds_section_m"]
    fine, broad = grid["gorge_tessellation_spacing_m"], grid["regional_spacing_m"]
    # Section X runs west and Y runs north. The generated raster has north-to-south rows.
    lons = grid_axis(west, lon, east, -max_x, -min_x, scale["longitude"], fine, broad)
    lats = grid_axis(south, lat, north, min_y, max_y, scale["latitude"], fine, broad)[::-1]
    if not (2 <= lons.size <= 1024 and 2 <= lats.size <= 1024):
        raise ValueError("Sorrosal terrain grid exceeds the native mesh size limit")
    col, row = int(np.flatnonzero(lons == lon).item()), int(np.flatnonzero(lats == lat).item())
    heights, edge_count, border_shift = sample_mdt(sources[0], *np.meshgrid(lons, lats))
    heights = np.round(heights, 3)
    if float(heights[row, col]) != origin["elevation_m"]:
        raise ValueError("The real base elevation has changed. Recheck the authored canyon registration.")
    attribution = "Obra derivada de " + mdt["attribution"]
    return {
        "schema_version": 2,
        "course": "sorrosal",
        "width": int(lons.size), "height": int(lats.size),
        "row_order": "north_to_south",
        "longitude_samples": lons.tolist(), "latitude_samples": lats.tolist(),
        "bounds_crs84": bounds,
        "imagery_bounds_crs84": {"regional": bounds, "near": detail},
        "origin": origin,
        "origin_surface_elevation_m": origin["elevation_m"],
        "origin_grid_index": {"column": col, "row": row},
        "near_terrain": {"bounds_crs84": detail, "source_spacing_m": 5, "edge_blend_m": 0,
                         "attribution": attribution},
        "meters_per_degree": scale,
        "heights_m": heights.ravel().tolist(),
        "horizontal_crs": "EPSG:4326",
        "vertical_crs": "IGN MDT05 orthometric heights in metres",
        "world_axes": {"x": "east", "y": "south", "z": "up"},
        "route_elevation_offset_m": 0,
        "attribution": attribution,
        "source_manifest": str(MANIFEST.relative_to(ROOT)),
        "sources": [{key: record[key] for key in ("path", "size_bytes", "sha256")} for record in (mdt, valley, near)],
        "verification": {
            "sample_count": heights.size,
            "edge_support_sample_count": edge_count,
            "max_edge_support_shift_m": round(border_shift, 6),
            "max_near_azimuthal_equidistant_drift_m_on_5x5_check": round(local_plane_drift(detail, origin, scale), 6),
            "tessellation_note": grid["note"],
            "runtime_note": "The original surface is retained here. The game fits local gorge geometry around the played route.",
        },
    }


def crown_texture(path, info, resolution):
    with warnings.catch_warnings():
        # JPEG has no embedded CRS. Its CRS84 bounds are fixed by the WMS request.
        warnings.simplefilter("ignore", NotGeoreferencedWarning)
        with rasterio.open(path) as image:
            if (image.driver, image.count, image.width, image.height) != ("JPEG", 3, info["width"], info["height"]):
                raise ValueError(f"Unexpected Sorrosal orthophoto format: {path}")
            red, green, blue = image.read(out_shape=(3, resolution, resolution),
                                          resampling=Resampling.average).astype(np.float32)
    brightness = (red + green + blue) / 3
    foliage = (green > red + 5) & (green > red * 1.08) & (green > blue * .98) & (brightness < 136) & (green > 35)
    local_light = box_mean(brightness, 8)
    contrast = np.sqrt(np.maximum(0, box_mean(brightness**2, 8) - local_light**2))
    return foliage & (box_mean(foliage, 8) > .47) & (contrast > 8) & (box_mean(brightness < 65, 8) > .065)


def build_woodland(terrain, terrain_digest, manifest, sources):
    origin, scale = terrain["origin"], terrain["meters_per_degree"]
    lon0, lat0 = origin["longitude"], origin["latitude"]
    metres_x, metres_y = scale["longitude"], scale["latitude"]
    grid = np.asarray(terrain["heights_m"]).reshape(terrain["height"], terrain["width"])
    lons, southward = terrain["longitude_samples"], -np.asarray(terrain["latitude_samples"])
    base_height = origin["elevation_m"] + terrain["route_elevation_offset_m"]

    def terrain_surface(x, y):
        columns = axis_index(lons, lon0 + x / metres_x)
        rows = axis_index(southward, -lat0 + y / metres_y)
        return triangle_height(grid, columns, rows) - base_height

    rng = np.random.default_rng(SEED)
    trees = []
    tree_counts = {}
    for key, photo, path, step, resolution, budget in (
            ("near", manifest["downloaded_sources"][2], sources[2], 9.0, 1024, 930),
            ("regional", manifest["downloaded_sources"][1], sources[1], 22.0, 2048, 2050)):
        west, south, east, north = photo["bounds_crs84_west_south_east_north"]
        mask = crown_texture(path, photo, resolution)
        min_x, max_x = (west - lon0) * metres_x, (east - lon0) * metres_x
        min_y, max_y = (lat0 - north) * metres_y, (lat0 - south) * metres_y
        x, y = np.meshgrid(np.arange(min_x + 4.0, max_x - 4.0, step),
                           np.arange(min_y + 4.0, max_y - 4.0, step))
        x = (x + rng.uniform(-1.25, 1.25, x.shape)).ravel()
        y = (y + rng.uniform(-1.25, 1.25, y.shape)).ravel()
        cols = ((x - min_x) / (max_x - min_x) * resolution).astype(int)
        rows = ((y - min_y) / (max_y - min_y) * resolution).astype(int)
        valid = mask[rows, cols]
        if key == "near":
            # Keep the whole locally authored gorge clear, including the paths, canyon and any edited terrain.
            gx0, gy0, gx1, gy1 = manifest["runtime_grid"]["gorge_bounds_section_m"]
            valid &= (-x < gx0 - 12) | (-x > gx1 + 12) | (-y < gy0 - 12) | (-y > gy1 + 12)
        else:
            nw, ns, ne, nn = terrain["imagery_bounds_crs84"]["near"]
            margin = 15
            valid &= (np.hypot(x, y) < 1800) & (
                (x < (nw - lon0) * metres_x - margin) | (x > (ne - lon0) * metres_x + margin)
                | (y < (lat0 - nn) * metres_y - margin) | (y > (lat0 - ns) * metres_y + margin))
        x, y = x[valid], y[valid]
        slope = np.hypot((terrain_surface(x + 1, y) - terrain_surface(x - 1, y)) * .5,
                         (terrain_surface(x, y + 1) - terrain_surface(x, y - 1)) * .5)
        suitable = np.flatnonzero(slope < math.tan(math.radians(55)))
        if suitable.size > budget:
            suitable = np.sort(rng.choice(suitable, budget, replace=False))
        x, y = x[suitable], y[suitable]
        z = terrain_surface(x, y)
        sizes = rng.uniform(1.35, 2.8, x.size)
        headings = rng.uniform(0, 360, x.size)
        trees.extend({"x": round(float(tx) * 100, 2), "y": round(float(ty) * 100, 2),
                      "z": round(float(tz) * 100, 2), "scale": round(float(size), 4), "yaw": round(float(yaw), 3)}
                     for tx, ty, tz, size, yaw in zip(x, y, z, sizes, headings))
        tree_counts[key] = x.size

    if tree_counts["near"] < 100 or tree_counts["regional"] < 500:
        raise ValueError(f"Sorrosal source woodland classification is unexpectedly sparse: {tree_counts}")
    x, y, z = (np.array([tree[axis] for tree in trees]) / 100 for axis in ("x", "y", "z"))
    max_ground_error = float(np.max(np.abs(terrain_surface(x, y) - z)))
    if max_ground_error > .0002:
        raise ValueError("Sorrosal tree roots differ from the rendered terrain triangles")
    return {
        "schema_version": 1,
        "course": "sorrosal",
        "origin": origin,
        "world_axes": terrain["world_axes"],
        "position_units": "centimeters",
        "yaw_units": "degrees",
        "source_terrain_sha256": terrain_digest,
        "source_images": [terrain["sources"][2], terrain["sources"][1]],
        "attribution": "Obra derivada de " + manifest["downloaded_sources"][2]["attribution"],
        "mesh_asset": "/Game/Scans/Vegetation/SM_TreeSmall02.SM_TreeSmall02",
        "placement": "Illustrative woodland. Camera-facing steep walls, settlements and the authored gorge stay clear.",
        "seed": SEED,
        "checks": {"counts": tree_counts, "max_root_error_cm": round(max_ground_error * 100, 7)},
        "trees": trees,
    }


def encode(data):
    return json.dumps(data, ensure_ascii=False, separators=(",", ":"), allow_nan=False) + "\n"


def main():
    self_check()
    manifest = json.loads(MANIFEST.read_text(encoding="utf-8"))
    paths = [verified_file(record) for record in manifest["downloaded_sources"]]
    terrain = build_terrain(manifest, paths)
    terrain_text = encode(terrain)
    digest = hashlib.sha256(terrain_text.encode("utf-8")).hexdigest()
    woodland = build_woodland(terrain, digest, manifest, paths)
    for path, content in ((TERRAIN, terrain_text), (WOODLAND, encode(woodland))):
        if not path.exists() or path.read_text(encoding="utf-8") != content:
            write_text_atomically(path, content)
    print(json.dumps({"grid": [terrain["width"], terrain["height"]], "terrain_sha256": digest,
                      "origin": terrain["origin"], "geography_checks": terrain["verification"],
                      "woodland_checks": woodland["checks"]}, indent=2))


if __name__ == "__main__":
    main()
