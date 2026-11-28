"""Build Socueva’s terrain, woodland and meadow from the four pinned IGN inputs.

Run with .venv-geography/bin/python Scripts/prepare_socueva.py.
Authored rock and chapel geometry fit the published terrain at runtime.
"""

from hashlib import sha256
import json
import math
import warnings

import numpy as np
import rasterio
from rasterio.enums import Resampling
from rasterio.errors import NotGeoreferencedWarning
from rasterio.warp import transform

from prepare_geography import ROOT, bilinear, self_check
from prepare_valdeon import build_terrain, checked_source, crown_mask, encode, photo_extent, read_elevation
from prepare_vegetation import axis_index, box_mean, triangle_height, write_text_atomically

OUTPUT = ROOT / "Content/Geography"
AUDIT = ROOT / "Saved/Geography/Socueva/production-verification.json"
MANIFEST = ROOT / "research/socueva-geography.json"


GRID = {
    "regional_spacing_m": 27,
    "valley_bounds_section_m": [-660, -680, 660, 390],
    "valley_spacing_m": 10,
    "course_bounds_section_m": [-360, -108, 110, 225],
    "course_spacing_m": 1.65,
    "crossings_bounds_section_m": [-70, -65, 53, 66],
    "crossings_spacing_m": .8,
    "detail_blend_width_m": 150,
    "note": "The denser local grid covers the first wall, chapel shelf and Buzulucueva approach. Heights use the source rasters with a regional blend. Close cliffs and the chapel recess use separate fitted geometry.",
}

# Placement centre lines sampled from the authored route's boot positions. Their
# margins leave room for the limestone walls, approach treads and rim shelves.
FIRST_WALL_M = ((5.05, 3.52), (-4.94, -3.88), (-6.67, -6.80), (-5.96, -9.51), (-8.78, -7.90),
                (-13.90, -11.98), (-19.85, -14.89), (-20.09, -16.34), (-25.16, -13.85),
                (-26.24, -16.59), (-31.23, -18.04), (-39.90, -9.58), (-46.95, -4.82))
MEADOW_PATH_M = ((-47.50, -4.50), (-53.00, -1.20), (-60.50, .50), (-67.00, 4.00),
                 (-72.50, 10.40), (-76.40, 17.00), (-81.45, 28.65))
SECOND_WALL_M = ((-81.04, 28.88), (-110.60, 20.41), (-109.81, 21.28), (-113.93, 19.41), (-116.93, 16.72),
                 (-122.17, 14.81), (-125.38, 9.06), (-127.36, 10.31), (-126.86, 7.13), (-129.29, 7.00),
                 (-131.12, 8.18))
UPPER_PATH_M = ((-131.60, 8.40), (-143.30, 19.50), (-164.80, 36.80), (-176.30, 48.50), (-183.20, 60.70),
                (-192.00, 69.60), (-215.10, 79.60), (-236.00, 93.70))
FINAL_WALL_M = ((-236.82, 94.06), (-237.91, 95.09), (-242.06, 95.65), (-241.61, 98.70), (-247.27, 100.08))
FINISH_PATH_M = ((-247.90, 100.50), (-264.50, 114.60), (-281.16, 126.88))
ROUTE_VICINITIES_M = FIRST_WALL_M + MEADOW_PATH_M + SECOND_WALL_M + UPPER_PATH_M + FINAL_WALL_M + FINISH_PATH_M
ROCK_TREAD_M = (FIRST_WALL_M, SECOND_WALL_M, FINAL_WALL_M)
TREE_CLEARANCE_M = 15.0
GRASS_CLEARANCE_M = 2.7
GRASS_ROCK_CLEARANCE_M = 6.5
GRASS_RADIUS_M = 350.0
CHAPEL_ORIGIN_M = (29.07, -53.68)
CHAPEL_UV_BOUNDS_M = (-19.5, -5.1, 19.5, 24.5)
CHAPEL_OUTWARD = (.891006524, .453990500)
SEED = 487253


def sample_surface(terrain):
    """Return the same triangle interpolation used for the native grid."""
    longitude = np.asarray(terrain["longitude_samples"])
    southward = -np.asarray(terrain["latitude_samples"])
    values = np.asarray(terrain["heights_m"]).reshape(terrain["height"], terrain["width"])
    origin, scale = terrain["origin"], terrain["meters_per_degree"]

    def xy(lon, lat):
        return ((lon - origin["longitude"]) * scale["longitude"],
                (origin["latitude"] - lat) * scale["latitude"])

    def lonlat(x, y):
        return origin["longitude"] + x / scale["longitude"], origin["latitude"] - y / scale["latitude"]

    def surface(x, y):
        lon, lat = lonlat(x, y)
        cols, rows = axis_index(longitude, lon), axis_index(southward, -lat)
        return triangle_height(values, cols, rows)

    return xy, lonlat, surface


def terrain_checks(terrain, manifest, paths):
    w, h = terrain["width"], terrain["height"]
    west, south, east, north = terrain["bounds_crs84"]
    lons, lats = np.asarray(terrain["longitude_samples"]), np.asarray(terrain["latitude_samples"])
    values = np.asarray(terrain["heights_m"]).reshape(h, w)
    xy, lonlat, surface = sample_surface(terrain)
    x, y = xy(lons, lats)
    if (len(lons), len(lats), lons[0], lons[-1], lats[0], lats[-1]) != (w, h, west, east, north, south):
        raise ValueError("The Socueva runtime grid differs from its PNOA extent")
    if np.any(np.diff(x) <= 0) or np.any(np.diff(y) <= 0) or not np.isfinite(values).all():
        raise ValueError("The Socueva grid requires ordered east/south axes and finite elevations")
    origin = terrain["origin"]
    column, row = (terrain["origin_grid_index"][axis] for axis in ("column", "row"))
    if not (x[column] == 0 and y[row] == 0 and values[row, column] == origin["elevation_m"] == 437.633):
        raise ValueError("The verified Socueva datum must be a vertex on the grid")

    recorded_stations = {
        "first_wall_toe": (origin["longitude"], origin["latitude"]),
        "mapped_fork_vicinity": (-3.6144758, 43.2656251),
        "first_wall_crest": (-3.6147638, 43.2657105),
        "chapel_raster_roof_vicinity": (-3.6140031927151055, 43.266024010364674),
        "buzulucueva_path_bend": (-3.6178242, 43.2643987),
        "buzulucueva_meadow": (-3.6177631, 43.2657385),
    }
    fits = {"interwall_grass_fit": (-67, 4), "second_wall_foot_fit": (-82, 29), "second_wall_crest_fit": (-128, 12),
            "upper_ledge_fit": (-205, 75)}
    recorded_stations.update({tag: lonlat(*point) for tag, point in fits.items()})
    skyline_stations = {
        "pena_rocias_skyline": (-3.5760948099402166, 43.25426753494363),
        "mortillano_station_ground": (-(3 + 34 / 60 + 51.93223 / 3600), 43 + 14 / 60 + 28.59927 / 3600),
    }
    reports = {}
    for index, stations in enumerate((recorded_stations, skyline_stations)):
        source = manifest["downloaded_sources"][index]
        samples, geotransform = read_elevation(paths[index], source)
        lons_at_points, lats_at_points = map(np.asarray, zip(*stations.values()))
        eastings, northings = transform("EPSG:4326", source["horizontal_crs"], lons_at_points, lats_at_points)
        source_h = bilinear(samples, geotransform, np.asarray(eastings), np.asarray(northings))
        at_x, at_y = xy(lons_at_points, lats_at_points)
        mesh_h = surface(at_x, at_y)
        error = np.abs(source_h - mesh_h)
        limit = 1.0 if index == 0 else 12.0
        if np.max(error) > limit:
            raise ValueError(f"Socueva mesh shifts a {source['product']} landmark by {np.max(error):.2f} m")
        reports.update({tag: {"section_xy_m": [round(float(px), 3), round(float(py), 3)],
                              "source_elevation_m": round(float(source_z), 3),
                              "mesh_elevation_m": round(float(mesh_z), 3),
                              "mesh_source_difference_m": round(float(err), 3)}
                        for tag, px, py, source_z, mesh_z, err in zip(stations, at_x, at_y, source_h, mesh_h, error)})
    return {
        "axes_spacing_m": {"east": [round(float(np.diff(x).min()), 4), round(float(np.diff(x).max()), 4)],
                           "south": [round(float(np.diff(y).min()), 4), round(float(np.diff(y).max()), 4)]},
        "bounds_section_m": [round(float(v), 3) for v in (x[0], y[0], x[-1], y[-1])],
        "elevation_range_m": [round(float(values.min()), 3), round(float(values.max()), 3)],
        "landmarks": reports,
    }


def line_distance(x, y, waypoints):
    best = np.full(x.shape, np.inf)
    for (ax, ay), (bx, by) in zip(waypoints, waypoints[1:]):
        dx, dy = bx - ax, by - ay
        t = np.clip(((x - ax) * dx + (y - ay) * dy) / (dx * dx + dy * dy), 0, 1)
        best = np.minimum(best, np.hypot(x - ax - dx * t, y - ay - dy * t))
    return best


def outside_chapel(x, y, margin):
    # Match the chapel mesh's oriented cut, including its east-facing apron taper.
    dx, dy = x - CHAPEL_ORIGIN_M[0], y - CHAPEL_ORIGIN_M[1]
    east, south = CHAPEL_OUTWARD
    u, v = -south * dx + east * dy, east * dx + south * dy
    u0, v0, u1, v1 = CHAPEL_UV_BOUNDS_M
    return (u < u0 - margin) | (u > u1 + margin) | (v < v0 - margin) | (v > v1 + margin)


def photo_samples(field, extent, x, y):
    left, top, right, bottom = extent
    rows = np.clip(((y - top) / (bottom - top) * field.shape[0]).astype(int), 0, field.shape[0] - 1)
    cols = np.clip(((x - left) / (right - left) * field.shape[1]).astype(int), 0, field.shape[1] - 1)
    return field[rows, cols]


def near_cover(path, record):
    crowns = crown_mask(path, record, 2048, 9)
    with warnings.catch_warnings():
        warnings.simplefilter("ignore", NotGeoreferencedWarning)
        with rasterio.open(path) as image:
            red, green, blue = image.read(out_shape=(3, 2048, 2048),
                                         resampling=Resampling.average).astype(np.float32)
    light = (red + green + blue) / 3
    # Open karst and closely grazed fields can have the same green as a crown.
    # Shadows at the scale of crowns favour the wooded folds and hedgerows.
    shade = (light < 73) & (green > red + 5) & (green > blue * .85)
    shade_coverage = np.clip((box_mean(shade, 11) - .075) / .24, 0, 1)
    forest = crowns * (.18 + .82 * shade_coverage)
    pasture = (green > red + 7) & (green > blue * 1.08) & (light > 69) & (light < 174)
    return forest, pasture & ~crowns, box_mean(pasture, 5)


def local_slope(surface, x, y):
    return .5 * np.hypot(surface(x + 1, y) - surface(x - 1, y), surface(x, y + 1) - surface(x, y - 1))


def checked_roots(entries, surface, datum, sink_cm=0.0):
    positions = [np.asarray([item[axis] for item in entries]) / 100 for axis in ("x", "y", "z")]
    x, y, z = positions
    err = float(np.max(np.abs((surface(x, y) - datum - z) * 100 - sink_cm)))
    if err > .00501:
        raise ValueError(f"Socueva plant root deviates {err:.5f} cm from native grid triangulation")
    return x, y, round(err, 7)


def build_woodland(terrain, terrain_hash, source_records, regional_path, near_forest):
    _, _, surface = sample_surface(terrain)
    origin, scale = terrain["origin"], terrain["meters_per_degree"]
    lon, lat, base = (origin[k] for k in ("longitude", "latitude", "elevation_m"))
    valley, near = source_records[2:]
    outer_extent, near_extent = (photo_extent(photo, lon, lat, scale) for photo in (valley, near))
    outer_forest = crown_mask(regional_path, valley, 2048, 2)
    rng = np.random.default_rng(SEED)
    # One jittered lattice spans both photographs. Smooth weights avoid an instance seam
    # where the near coverage and the regional ortho meet.
    step, radius, center_x = 9.25, 1940.0, -95.0
    axis = np.arange(-radius, radius, step)
    grid_x, grid_y = np.meshgrid(axis + center_x, axis)
    x = np.round(grid_x.ravel() + rng.uniform(-2.80, 2.80, grid_x.size), 4)
    y = np.round(grid_y.ravel() + rng.uniform(-2.80, 2.80, grid_y.size), 4)
    nw, nn, ne, ns = near_extent
    distance_to_edge = np.minimum.reduce((x - nw, ne - x, y - nn, ns - y))
    t = np.clip(distance_to_edge / 72, 0, 1)
    detail = t * t * (3 - 2 * t)
    region_crowns = photo_samples(outer_forest, outer_extent, x, y).astype(float)
    near_crowns = photo_samples(near_forest, near_extent, x, y).astype(float)
    crown = region_crowns * (1 - detail) + near_crowns * detail
    far = np.clip((np.hypot(x - center_x, y) - 440) / (radius - 440), 0, 1)
    density = 1 - far * far * (3 - 2 * far)
    clear = outside_chapel(x, y, 6.0) & (line_distance(x, y, ROUTE_VICINITIES_M) >= TREE_CLEARANCE_M)
    keep = (rng.random(x.size) < crown * density) & clear
    x, y, density = x[keep], y[keep], density[keep]
    eligible = np.flatnonzero(local_slope(surface, x, y) < math.tan(math.radians(52)))
    if eligible.size > 2650:
        odds = -np.log(np.maximum(rng.random(eligible.size), 1e-12)) / (.22 + .78 * density[eligible])
        eligible = np.sort(eligible[np.argsort(odds, kind="stable")[:2650]])
    x, y = x[eligible], y[eligible]
    z = surface(x, y) - base
    size, yaw = rng.uniform(1.35, 2.75, x.size), rng.uniform(0, 360, x.size)
    trees = [{"x": round(float(a * 100), 2), "y": round(float(b * 100), 2), "z": round(float(c * 100), 2),
              "scale": round(float(s), 4), "yaw": round(float(r), 3)}
             for a, b, c, s, r in zip(x, y, z, size, yaw)]
    if len(trees) < 700:
        raise ValueError(f"Socueva woodland is unexpectedly sparse: {len(trees)}")
    x, y, error_cm = checked_roots(trees, surface, base)
    nearest_route = float(line_distance(x, y, ROUTE_VICINITIES_M).min())
    if nearest_route < TREE_CLEARANCE_M or not outside_chapel(x, y, 6.0).all():
        raise ValueError("A Socueva woodland root overlaps the authored climb or chapel")
    near_count = int(np.count_nonzero((x > nw) & (x < ne) & (y > nn) & (y < ns)))
    return {
        "schema_version": 1,
        "course": "socueva",
        "origin": origin,
        "world_axes": terrain["world_axes"],
        "position_units": "centimeters",
        "yaw_units": "degrees",
        "source_terrain_sha256": terrain_hash,
        "source_images": terrain["sources"][2:],
        "attribution": "Obra derivada de " + near["attribution"],
        "mesh_asset": "/Game/Scans/Vegetation/SM_TreeSmall02.SM_TreeSmall02",
        "placement": "A shared candidate lattice uses smoothly mixed PNOA crown evidence in the imagery overlap. Trees thin gradually beyond the Socueva slope.",
        "seed": SEED,
        "checks": {"counts": {"near": near_count, "regional": len(trees) - near_count},
                   "max_root_error_cm": error_cm, "nearest_route_vicinity_m": round(nearest_route, 3),
                   "chapel_margin_m": 6.0, "photo_overlap_m": 72},
        "trees": trees,
    }


def build_meadow(terrain, terrain_hash, near_record, pasture, pasture_density):
    _, _, surface = sample_surface(terrain)
    origin, scale = terrain["origin"], terrain["meters_per_degree"]
    bounds = photo_extent(near_record, origin["longitude"], origin["latitude"], scale)
    rng = np.random.default_rng(SEED + 91)
    west, north = np.min(ROUTE_VICINITIES_M, axis=0) - 98
    east, south = np.max(ROUTE_VICINITIES_M, axis=0) + 98
    grid_x, grid_y = np.meshgrid(np.arange(west, east, 2.50), np.arange(north, south, 2.50))
    x = np.round(grid_x.ravel() + rng.uniform(-1.20, 1.20, grid_x.size), 4)
    y = np.round(grid_y.ravel() + rng.uniform(-1.20, 1.20, grid_y.size), 4)
    density = photo_samples(pasture_density, bounds, x, y)
    cover = photo_samples(pasture, bounds, x, y)
    distance = line_distance(x, y, ROUTE_VICINITIES_M)
    radius = np.hypot(x, y)
    # Taper individual tufts across the last part of the close ground cover.
    taper = np.maximum(np.clip((distance - 35) / 58, 0, 1), np.clip((radius - 313) / 37, 0, 1))
    density = np.clip((density - .36) / .50, 0, 1) * (1 - taper * taper * (3 - 2 * taper))
    clear = outside_chapel(x, y, 2.0) & (distance >= GRASS_CLEARANCE_M)
    for tread in ROCK_TREAD_M:
        clear &= line_distance(x, y, tread) >= GRASS_ROCK_CLEARANCE_M
    keep = cover & (rng.random(x.size) < density) & clear & (radius <= GRASS_RADIUS_M)
    x, y = x[keep], y[keep]
    eligible = np.flatnonzero(local_slope(surface, x, y) < math.tan(math.radians(43)))
    if eligible.size > 3650:
        eligible = np.sort(rng.choice(eligible, 3650, replace=False))
    x, y = x[eligible], y[eligible]
    if x.size < 200:
        raise ValueError("Check the PNOA meadow threshold for Socueva")
    sink_cm = 1.0
    z = surface(x, y) - origin["elevation_m"] - sink_cm / 100
    size, yaw = rng.triangular(.53, .87, 1.49, x.size), rng.uniform(0, 360, x.size)
    variants = rng.integers(0, 3, x.size)
    instances = [{"x": round(float(a * 100), 2), "y": round(float(b * 100), 2), "z": round(float(c * 100), 2),
                  "scale": round(float(s), 4), "yaw": round(float(r), 3), "variant": int(v)}
                 for a, b, c, s, r, v in zip(x, y, z, size, yaw, variants)]
    x, y, error_cm = checked_roots(instances, surface, origin["elevation_m"], sink_cm)
    nearest_tread = min(float(line_distance(x, y, tread).min()) for tread in ROCK_TREAD_M)
    nearest_route = float(line_distance(x, y, ROUTE_VICINITIES_M).min())
    radius = float(np.hypot(x, y).max())
    if (nearest_tread < GRASS_ROCK_CLEARANCE_M or nearest_route < GRASS_CLEARANCE_M or
            radius > GRASS_RADIUS_M or not outside_chapel(x, y, 2.0).all()):
        raise ValueError("A Socueva grass cluster overlaps the rock route or chapel apron")
    return {
        "schema_version": 1, "course": "socueva",
        "position_units": "centimeters", "yaw_units": "degrees", "world_axes": terrain["world_axes"],
        "root_sink_cm": sink_cm, "source_terrain_sha256": terrain_hash, "asset_provenance": "research/grass.json",
        "source_image": terrain["sources"][3], "attribution": "Obra derivada de " + near_record["attribution"],
        "checks": {"count": len(instances), "max_root_error_cm": error_cm,
                   "nearest_authored_rock_m": round(nearest_tread, 3), "nearest_route_vicinity_m": round(nearest_route, 3),
                   "maximum_radius_m": round(radius, 3), "chapel_margin_m": 2.0},
        "instances": instances,
    }


def main():
    self_check()
    manifest = json.loads(MANIFEST.read_text(encoding="utf-8"))
    manifest["runtime_grid"] = GRID
    sources = manifest["downloaded_sources"]
    paths = [checked_source(record) for record in sources]
    terrain = build_terrain(manifest, paths)
    terrain.update(course="socueva", source_manifest=str(MANIFEST.relative_to(ROOT)))
    terrain["verification"].update(terrain_checks(terrain, manifest, paths))
    terrain_text = encode(terrain)
    terrain_hash = sha256(terrain_text.encode("utf-8")).hexdigest()
    near_forest, pasture, pasture_density = near_cover(paths[3], sources[3])
    woodland = build_woodland(terrain, terrain_hash, sources, paths[2], near_forest)
    grass = build_meadow(terrain, terrain_hash, sources[3], pasture, pasture_density)
    woodland_text = encode(woodland)
    grass_text = encode(grass)
    outputs = ((OUTPUT / "socueva_terrain.json", terrain_text), (OUTPUT / "socueva_trees.json", woodland_text),
               (OUTPUT / "socueva_grass.json", grass_text))
    report = json.dumps({
        "grid": [terrain["width"], terrain["height"]],
        "outputs": [{"path": str(path.relative_to(ROOT)), "bytes": len(data.encode("utf-8")),
                     "sha256": sha256(data.encode("utf-8")).hexdigest()} for path, data in outputs],
        "geography": terrain["verification"],
        "woodland": woodland["checks"],
        "grass": grass["checks"],
    }, indent=2) + "\n"
    AUDIT.parent.mkdir(parents=True, exist_ok=True)
    for path, data in (*outputs, (AUDIT, report)):
        if not path.exists() or path.read_text(encoding="utf-8") != data:
            write_text_atomically(path, data)
    print(report, end="")


if __name__ == "__main__":
    main()
