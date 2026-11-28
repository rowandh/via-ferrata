"""Generate Valdeón's terrain and woodland from the verified local IGN rasters.

Run with .venv-geography/bin/python Scripts/prepare_valdeon.py.
"""

import hashlib
import json
import math
import warnings

import numpy as np
import rasterio
from rasterio.enums import Resampling
from rasterio.errors import NotGeoreferencedWarning
from rasterio.warp import transform, transform_bounds

from prepare_geography import ROOT, bilinear, self_check
from prepare_pandillo import local_plane_drift, wgs84_scale
from prepare_vegetation import axis_index, box_mean, triangle_height, write_text_atomically


MANIFEST = ROOT / "research/valdeon-geography.json"
TERRAIN = ROOT / "Content/Geography/valdeon_terrain.json"
WOODLAND = TERRAIN.with_name("valdeon_trees.json")
SEED = 716329
# Approximate play-line waypoints keep tree crowns away from the compact cliff and bridge geometry.
ROUTE_VICINITIES_M = ((-2.45, -1.12), (31.8, 14.62), (46, 13), (54, 25.5), (72, 29),
                     (76.33, 37.11), (82.47, 66.37), (84.5, 89.6), (89.7, 105.1), (110, 113),
                     (141.5, 128), (180, 151), (226, 185), (253, 200), (279, 216), (296.5, 216),
                     (299, 237), (314, 258), (330, 295), (340, 311), (352, 345))
CARES_CLEARANCE_M = (-37, -103, 59, 129)
ROUTE_CLEARANCE_M = 19.0


def checked_source(record):
    path = ROOT / record["path"]
    with path.open("rb") as stream:
        digest = hashlib.file_digest(stream, "sha256").hexdigest()
    if path.stat().st_size != record["size_bytes"] or digest != record["sha256"]:
        raise ValueError(f"Valdeón source checksum or size mismatch: {path}")
    return path


def adaptive_axis(lower, upper, detail, component):
    valley = detail["valley_bounds_section_m"]
    course = detail["course_bounds_section_m"]
    crossings = detail["crossings_bounds_section_m"]
    high = component + 2
    knots = (lower, valley[component], course[component], crossings[component], 0.0,
             crossings[high], course[high], valley[high], upper)
    spacings = [detail[key] for key in ("regional_spacing_m", "valley_spacing_m",
                                         "course_spacing_m", "crossings_spacing_m")]
    if any(spacing <= 0 for spacing in spacings) or np.any(np.diff(knots) <= 0):
        raise ValueError("Valdeón tessellation extents must be nested around the datum")
    sections = []
    for lo, hi, spacing in zip(knots, knots[1:], spacings + spacings[::-1]):
        intervals = math.ceil((hi - lo) / spacing)
        sections.append(np.linspace(lo, hi, intervals + 1)[:-1])
    axis = np.concatenate((*sections, [upper]))
    if not 2 <= axis.size <= 1024:
        raise ValueError(f"Valdeón uses {axis.size} samples along one axis, beyond the native mesh limit")
    return axis


def read_elevation(path, record):
    with rasterio.open(path) as raster:
        actual = (raster.driver, raster.crs.to_epsg(), raster.dtypes, raster.res,
                  tuple(raster.bounds), raster.width, raster.height)
        expected = ("GTiff", 25830, ("int16",), tuple(record["pixel_spacing_m"]),
                    tuple(record["bounds_west_south_east_north_m"]), record["width"], record["height"])
        if actual != expected:
            raise ValueError(f"Elevation grid differs from the source manifest: {path}")
        pixels = raster.read(1, masked=True)
        if pixels.count() != pixels.size or [int(pixels.min()), int(pixels.max())] != record["elevation_range_m"]:
            raise ValueError(f"Invalid elevations in {path}")
        return np.asarray(pixels), raster.transform


def build_terrain(manifest, sources):
    mdt05, mdt25, valley, near = manifest["downloaded_sources"]
    origin = manifest["origin_crs84"]
    grid = manifest["runtime_grid"]
    placement = manifest["section_to_geography"]
    if placement["yaw_degrees"] != 0 or placement["translation_cm"] != [0, 0, 0]:
        raise ValueError("Valdeón's section and geography use the same local frame")
    lon, lat = origin["longitude"], origin["latitude"]
    scale = wgs84_scale(lat)
    metres_x, metres_y = scale["longitude"], scale["latitude"]
    west, south, east, north = bounds = valley["bounds_crs84_west_south_east_north"]
    nw, ns, ne, nn = detail = near["bounds_crs84_west_south_east_north"]
    if not (west < nw < lon < ne < east and south < ns < lat < nn < north):
        raise ValueError("Near imagery and route datum must lie strictly inside the valley bounds")
    x_axis = adaptive_axis((west - lon) * metres_x, (east - lon) * metres_x, grid, 0)
    y_axis = adaptive_axis((lat - north) * metres_y, (lat - south) * metres_y, grid, 1)
    lons, lats = lon + x_axis / metres_x, lat - y_axis / metres_y
    lons[0], lons[-1], lats[0], lats[-1] = west, east, north, south
    column = int(np.flatnonzero(lons == lon).item())
    row = int(np.flatnonzero(lats == lat).item())
    longitude, latitude = np.meshgrid(lons, lats)
    easting, northing = transform("EPSG:4326", "EPSG:25830", longitude.ravel(), latitude.ravel())
    easting, northing = np.asarray(easting), np.asarray(northing)

    regional_data, regional_transform = read_elevation(sources[1], mdt25)
    heights = bilinear(regional_data, regional_transform, easting, northing)
    detailed_data, detailed_transform = read_elevation(sources[0], mdt05)
    left, bottom, right, top = source_bounds = mdt05["bounds_west_south_east_north_m"]
    edge_distance = np.minimum.reduce((easting - left, right - easting, northing - bottom, top - northing))
    # Stay inside sample centres and fade inward, where both DEMs can be sampled.
    half_cell = mdt05["pixel_spacing_m"][0] * .5
    blend_width = grid["detail_blend_width_m"]
    in_detail = edge_distance > half_cell
    detail_height = bilinear(detailed_data, detailed_transform, easting[in_detail], northing[in_detail])
    t = np.clip((edge_distance[in_detail] - half_cell) / blend_width, 0, 1)
    delta = detail_height - heights[in_detail]
    heights[in_detail] += delta * t * t * (3 - 2 * t)
    heights = np.round(heights.reshape(lats.size, lons.size), 3)
    if float(heights[row, column]) != origin["elevation_m"]:
        raise ValueError("The MDT05 surface no longer matches Valdeón's game datum")
    close = grid["crossings_bounds_section_m"]
    close_vertices = ((x_axis >= close[0]) & (x_axis <= close[2]))[None, :] & (
        (y_axis >= close[1]) & (y_axis <= close[3]))[:, None]
    if np.any(edge_distance.reshape(heights.shape)[close_vertices] < blend_width + half_cell):
        raise ValueError("The crossing terrain needs the full-resolution source")
    elevation_credit = "Obra derivada de " + mdt05["attribution"] + " y " + mdt25["attribution"]
    return {
        "schema_version": 2,
        "course": "valdeon",
        "width": int(lons.size), "height": int(lats.size),
        "row_order": "north_to_south",
        "longitude_samples": lons.tolist(), "latitude_samples": lats.tolist(),
        "bounds_crs84": bounds,
        "imagery_bounds_crs84": {"regional": bounds, "near": detail},
        "origin": origin,
        "origin_surface_elevation_m": origin["elevation_m"],
        "origin_grid_index": {"column": column, "row": row},
        "near_terrain": {
            "bounds_crs84": transform_bounds("EPSG:25830", "EPSG:4326", *source_bounds),
            "bounds_west_south_east_north_m": source_bounds,
            "source_spacing_m": 5, "edge_blend_m": blend_width,
            "attribution": "Obra derivada de " + mdt05["attribution"],
        },
        "meters_per_degree": scale,
        "heights_m": heights.ravel().tolist(),
        "horizontal_crs": "EPSG:4326",
        "vertical_crs": "IGN orthometric heights in metres",
        "world_axes": placement["axes"],
        "route_elevation_offset_m": 0,
        "attribution": elevation_credit,
        "source_manifest": str(MANIFEST.relative_to(ROOT)),
        "sources": [{key: record[key] for key in ("path", "size_bytes", "sha256")}
                    for record in manifest["downloaded_sources"]],
        "verification": {
            "sample_count": heights.size,
            "detail_sample_count": int(np.count_nonzero(t == 1.0)),
            "blended_sample_count": int(np.count_nonzero(t < 1.0)),
            "max_source_delta_in_blend_m": round(float(np.max(np.abs(delta[t < 1.0]))), 6),
            "max_near_azimuthal_equidistant_drift_m_on_5x5_check": round(local_plane_drift(detail, origin, scale), 6),
            "tessellation_note": grid["note"],
        },
    }


def crown_mask(path, info, resolution, radius):
    with warnings.catch_warnings():
        # JPEG projection and bounds come from the pinned WMS request.
        warnings.simplefilter("ignore", NotGeoreferencedWarning)
        with rasterio.open(path) as image:
            if (image.driver, image.count, image.width, image.height) != ("JPEG", 3, info["width"], info["height"]):
                raise ValueError(f"Orthophoto differs from the source manifest: {path}")
            red, green, blue = image.read(out_shape=(3, resolution, resolution),
                                         resampling=Resampling.average).astype(np.float32)
    light = (red + green + blue) / 3
    leafy = (green > red + 6) & (green > red * 1.09) & (green >= blue * .97) & (green > 35) & (light < 138)
    local_light = box_mean(light, radius)
    contrast = np.sqrt(np.maximum(0, box_mean(light**2, radius) - local_light**2))
    sunlit_crowns = leafy & (box_mean(leafy, radius) > .51) & (local_light < 113) & (contrast > 6.8)
    # The wooded folds are blue in shade. Exclude smooth dark rock and water
    # by looking for medium contrast at canopy scale, alongside the vegetation channel test.
    shade_leaf = (green > red + 5) & (green >= blue * .765) & (green > 29) & (light < 96)
    shade_texture = contrast / np.maximum(local_light, 1)
    shaded_crowns = (shade_leaf & (box_mean(shade_leaf, radius) > .57) & (local_light < 84)
                     & (shade_texture > .115) & (shade_texture < .248))
    return sunlit_crowns | shaded_crowns


def route_distance(x, y):
    distance = np.full(x.shape, np.inf)
    for (ax, ay), (bx, by) in zip(ROUTE_VICINITIES_M, ROUTE_VICINITIES_M[1:]):
        dx, dy = bx - ax, by - ay
        along = np.clip(((x - ax) * dx + (y - ay) * dy) / (dx * dx + dy * dy), 0, 1)
        distance = np.minimum(distance, np.hypot(x - ax - along * dx, y - ay - along * dy))
    return distance


def photo_extent(info, lon, lat, scale):
    west, south, east, north = info["bounds_crs84_west_south_east_north"]
    return ((west - lon) * scale["longitude"], (lat - north) * scale["latitude"],
            (east - lon) * scale["longitude"], (lat - south) * scale["latitude"])


def build_woodland(terrain, terrain_digest, manifest, sources):
    origin, scale = terrain["origin"], terrain["meters_per_degree"]
    lon, lat = origin["longitude"], origin["latitude"]
    longitude = np.asarray(terrain["longitude_samples"])
    southward = -np.asarray(terrain["latitude_samples"])
    grid = np.asarray(terrain["heights_m"]).reshape(terrain["height"], terrain["width"])
    valley, near = manifest["downloaded_sources"][2:]

    def surface(x, y):
        columns = axis_index(longitude, lon + x / scale["longitude"])
        rows = axis_index(southward, -lat + y / scale["latitude"])
        return triangle_height(grid, columns, rows) - origin["elevation_m"]

    trees, counts = [], {}
    extent_near = photo_extent(near, lon, lat, scale)
    for layer, photo, path, step, radius, budget in (
            ("near", near, sources[3], 8.0, 9, 1050),
            ("regional", valley, sources[2], 21.0, 2, 1650)):
        resolution = 2048
        mask = crown_mask(path, photo, resolution, radius)
        x0, y0, x1, y1 = photo_extent(photo, lon, lat, scale)
        radius_limit = 1780.0
        x, y = np.meshgrid(np.arange(max(x0 + 4, -radius_limit), min(x1 - 4, radius_limit), step),
                           np.arange(max(y0 + 4, -radius_limit), min(y1 - 4, radius_limit), step))
        rng = np.random.default_rng(SEED + (layer == "regional"))
        x = (x + rng.uniform(-1.5, 1.5, x.shape)).ravel()
        y = (y + rng.uniform(-1.5, 1.5, y.shape)).ravel()
        columns = ((x - x0) / (x1 - x0) * resolution).astype(int)
        rows = ((y - y0) / (y1 - y0) * resolution).astype(int)
        candidates = mask[rows, columns] & (np.hypot(x, y) < radius_limit)
        if layer == "regional":
            x0, y0, x1, y1 = extent_near
            candidates &= (x < x0 - 8) | (x > x1 + 8) | (y < y0 - 8) | (y > y1 + 8)
        x, y = x[candidates], y[candidates]
        gx0, gy0, gx1, gy1 = CARES_CLEARANCE_M
        clear = ((x < gx0) | (x > gx1) | (y < gy0) | (y > gy1)) & (route_distance(x, y) >= ROUTE_CLEARANCE_M)
        slope = np.hypot((surface(x + 1, y) - surface(x - 1, y)) * .5,
                         (surface(x, y + 1) - surface(x, y - 1)) * .5)
        suitable = np.flatnonzero(clear & (slope < math.tan(math.radians(53))))
        if suitable.size > budget:
            suitable = np.sort(rng.choice(suitable, budget, replace=False))
        x, y = x[suitable], y[suitable]
        height = surface(x, y)
        size = rng.uniform(1.4, 2.85, x.size)
        yaw = rng.uniform(0, 360, x.size)
        trees.extend({"x": round(float(px * 100), 2), "y": round(float(py * 100), 2),
                      "z": round(float(z * 100), 2), "scale": round(float(s), 4), "yaw": round(float(a), 3)}
                     for px, py, z, s, a in zip(x, y, height, size, yaw))
        counts[layer] = x.size

    if counts["near"] < 160 or counts["regional"] < 400:
        raise ValueError(f"Check Valdeón's sparse woodland classification: {counts}")
    x, y, z = (np.asarray([tree[axis] for tree in trees]) / 100 for axis in ("x", "y", "z"))
    root_error_cm = float(np.max(np.abs(surface(x, y) - z)) * 100)
    nearest_route_m = float(np.min(route_distance(x, y)))
    if root_error_cm > .02 or nearest_route_m < ROUTE_CLEARANCE_M - .001:
        raise ValueError("Valdeón's woodland roots or route clearance differ from the authored grid")
    return {
        "schema_version": 1,
        "course": "valdeon",
        "origin": origin,
        "world_axes": terrain["world_axes"],
        "position_units": "centimeters",
        "yaw_units": "degrees",
        "source_terrain_sha256": terrain_digest,
        "source_images": terrain["sources"][2:],
        "attribution": "Obra derivada de " + near["attribution"],
        "mesh_asset": "/Game/Scans/Vegetation/SM_TreeSmall02.SM_TreeSmall02",
        "placement": "Photo-guided canopy with a clear channel and clearance around the mapped climbing spur.",
        "seed": SEED,
        "checks": {"counts": counts, "max_root_error_cm": round(root_error_cm, 7),
                   "nearest_route_clearance_m": round(nearest_route_m, 3), "cares_clearance_m": CARES_CLEARANCE_M},
        "trees": trees,
    }


def encode(data):
    return json.dumps(data, ensure_ascii=False, separators=(",", ":"), allow_nan=False) + "\n"


def main():
    self_check()
    manifest = json.loads(MANIFEST.read_text(encoding="utf-8"))
    sources = [checked_source(record) for record in manifest["downloaded_sources"]]
    terrain = build_terrain(manifest, sources)
    terrain_text = encode(terrain)
    digest = hashlib.sha256(terrain_text.encode("utf-8")).hexdigest()
    woodland = build_woodland(terrain, digest, manifest, sources)
    for path, encoded in ((TERRAIN, terrain_text), (WOODLAND, encode(woodland))):
        if not path.exists() or path.read_text(encoding="utf-8") != encoded:
            write_text_atomically(path, encoded)
    print(json.dumps({"grid": [terrain["width"], terrain["height"]], "terrain_sha256": digest,
                      "geometry": terrain["verification"], "woodland": woodland["checks"]}, indent=2))


if __name__ == "__main__":
    main()
