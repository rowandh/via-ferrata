"""Build and audit a native terrain draft for Peñarruscos from the staged IGN rasters.

Run with .venv-geography/bin/python Scripts/prepare_penarruscos.py.
"""

from hashlib import sha256
import json
import math
import warnings

import numpy as np
import rasterio
from rasterio.errors import NotGeoreferencedWarning
from rasterio.warp import transform, transform_bounds

from prepare_geography import ROOT, bilinear, self_check
from prepare_socueva import sample_surface
from prepare_valdeon import adaptive_axis, checked_source, encode, photo_extent, read_elevation
from prepare_vegetation import write_text_atomically


MANIFEST = ROOT / "research/penarruscos-geography.json"
OUTPUT = ROOT / "Saved/Geography/Penarruscos"
GRID = {
    "regional_spacing_m": 32.0,
    "valley_bounds_section_m": [-660.0, -625.0, 820.0, 620.0],
    "valley_spacing_m": 10.0,
    "course_bounds_section_m": [-225.0, -210.0, 187.0, 152.0],
    "course_spacing_m": 2.8,
    "crossings_bounds_section_m": [-128.0, -91.0, 88.0, 51.0],
    "crossings_spacing_m": 0.95,
    "detail_blend_width_m": 150.0,
}
ROUTE_NODES = (
    "OSM K6 toe", "GPX toe", "OSM K6 last", "GPX finish marker",
    "GPX high shoulder waypoint", "Cuerda/saddle candidate on GPX",
)
DEVA_NODES = (
    "Downstream Deva bend", "Deva near El Milar", "Nearest Deva centerline", "Upstream Deva bend",
)
# Local test stations in metres. Only the endpoints use documented comparison locations.
# The interior stations test clearance for an independently authored wall and traverse.
WALL_ENVELOPE = (
    ("toe", 0.0, 0.0, 0.0),
    ("lower overhang nose", 3.0, -4.0, 16.0),
    ("recovery before the traverse", -10.0, -16.0, 35.0),
    ("end of the left traverse", -18.0, -10.0, 36.0),
    ("dihedral", -30.0, -22.0, 50.0),
    ("upper rib", -60.0, -38.0, 71.0),
    ("provisional shoulder", -97.735, -57.715, 78.919),
)


def project(longitude, latitude):
    east, north = transform("EPSG:4326", "EPSG:25830", longitude, latitude)
    return np.asarray(east), np.asarray(north)


def numbers(values):
    return [round(float(value), 3) for value in values]


def checked_photos(records, paths, origin, scale):
    output = {}
    for label, record, path in zip(("regional", "near"), records, paths):
        with warnings.catch_warnings():
            # CRS84 footprints are carried by the pinned WMS requests.
            warnings.simplefilter("ignore", NotGeoreferencedWarning)
            with rasterio.open(path) as photo:
                expected = ("JPEG", 3, record["width"], record["height"])
                if (photo.driver, photo.count, photo.width, photo.height) != expected:
                    raise ValueError(f"Orthophoto differs from the Peñarruscos manifest: {path}")
        left, top, right, bottom = photo_extent(record, origin["longitude"], origin["latitude"], scale)
        output[label] = {
            "bounds_crs84": record["bounds_crs84_west_south_east_north"],
            "bounds_section_m": numbers((left, top, right, bottom)),
            "output_spacing_m": numbers(((right - left) / record["width"], (bottom - top) / record["height"])),
        }
    return output


def build_terrain(manifest, elevations, photos):
    mdt05, mdt25 = manifest["downloaded_sources"][:2]
    origin = manifest["origin_crs84"]
    placement = manifest["section_to_geography"]
    if placement["yaw_degrees"] != 0 or placement["translation_cm"] != [0, 0, 0]:
        raise ValueError("Peñarruscos terrain uses the identity section transform")
    scale = placement["metres_per_degree_at_origin"]
    lon, lat = origin["longitude"], origin["latitude"]
    west, south, east, north = bounds = photos["regional"]["bounds_crs84"]
    near = photos["near"]["bounds_crs84"]
    x = adaptive_axis((west - lon) * scale["longitude"], (east - lon) * scale["longitude"], GRID, 0)
    y = adaptive_axis((lat - north) * scale["latitude"], (lat - south) * scale["latitude"], GRID, 1)
    lons, lats = lon + x / scale["longitude"], lat - y / scale["latitude"]
    lons[0], lons[-1], lats[0], lats[-1] = west, east, north, south
    column, row = int(np.flatnonzero(x == 0).item()), int(np.flatnonzero(y == 0).item())
    longitude, latitude = np.meshgrid(lons, lats)
    eastings, northings = project(longitude.ravel(), latitude.ravel())

    # The WMS corners are inside the raster footprint. A few sit in its outer
    # half-cell. Extend only their nearest sample centres to retain exact UV bounds.
    left, bottom, right, top = mdt25["bounds_west_south_east_north_m"]
    edge = np.minimum.reduce((eastings - left, right - eastings, northings - bottom, top - northings))
    if np.any(edge < 0):
        raise ValueError("Regional Peñarruscos imagery extends beyond the elevation footprint")
    half_cell = mdt25["pixel_spacing_m"][0] * .5 + 1e-6
    sample_east = np.clip(eastings, left + half_cell, right - half_cell)
    sample_north = np.clip(northings, bottom + half_cell, top - half_cell)
    regional = bilinear(*elevations[1], sample_east, sample_north)
    extension = np.hypot(eastings - sample_east, northings - sample_north)

    left, bottom, right, top = source_bounds = mdt05["bounds_west_south_east_north_m"]
    edge = np.minimum.reduce((eastings - left, right - eastings, northings - bottom, top - northings))
    half_cell = mdt05["pixel_spacing_m"][0] * .5
    blend = GRID["detail_blend_width_m"]
    fine = edge > half_cell
    t = np.clip((edge[fine] - half_cell) / blend, 0, 1)
    detailed = bilinear(*elevations[0], eastings[fine], northings[fine])
    regional[fine] += (detailed - regional[fine]) * t * t * (3 - 2 * t)
    heights = np.round(regional.reshape(y.size, x.size), decimals=3)
    close = GRID["crossings_bounds_section_m"]
    crossing = ((x >= close[0]) & (x <= close[2]))[None, :] & ((y >= close[1]) & (y <= close[3]))[:, None]
    if heights[row, column] != origin["elevation_m"] or np.any(edge.reshape(heights.shape)[crossing] < blend + half_cell):
        raise ValueError("The detailed Peñarruscos grid failed the datum or full-detail check")
    return {
        "schema_version": 2,
        "course": "penarruscos",
        "width": int(x.size),
        "height": int(y.size),
        "row_order": "north_to_south",
        "longitude_samples": lons.tolist(),
        "latitude_samples": lats.tolist(),
        "bounds_crs84": bounds,
        "imagery_bounds_crs84": {"regional": bounds, "near": near},
        "origin": origin,
        "origin_surface_elevation_m": origin["elevation_m"],
        "origin_grid_index": {"column": column, "row": row},
        "near_terrain": {
            "bounds_crs84": transform_bounds("EPSG:25830", "EPSG:4326", *source_bounds),
            "bounds_west_south_east_north_m": source_bounds,
            "source_spacing_m": mdt05["pixel_spacing_m"][0],
            "edge_blend_m": blend,
            "attribution": "Obra derivada de " + mdt05["attribution"],
        },
        "meters_per_degree": scale,
        "heights_m": heights.ravel().tolist(),
        "horizontal_crs": "EPSG:4326",
        "vertical_crs": "IGN orthometric heights in metres",
        "world_axes": placement["axes"],
        "route_elevation_offset_m": 0,
        "attribution": "Obra derivada de " + " y ".join(
            dict.fromkeys(record["attribution"] for record in manifest["downloaded_sources"])),
        "source_manifest": str(MANIFEST.relative_to(ROOT)),
        "sources": [{key: record[key] for key in ("path", "size_bytes", "sha256")}
                    for record in manifest["downloaded_sources"]],
        "verification": {
            "grid_settings": GRID,
            "grid_section_bounds_m": numbers((x[0], y[0], x[-1], y[-1])),
            "spacing_range_m": {"east": numbers((np.diff(x).min(), np.diff(x).max())),
                                "south": numbers((np.diff(y).min(), np.diff(y).max()))},
            "elevation_range_m": numbers((heights.min(), heights.max())),
            "sample_count": int(heights.size),
            "regional_outer_half_cell_samples": int(np.count_nonzero(extension)),
            "maximum_regional_outer_half_cell_extension_m": round(float(extension.max()), 3),
        },
    }


def landmark_audit(points, elevation_sources, xy, surface):
    checks = {}
    for label, point in points.items():
        lon, lat = point["crs84_lon_lat"]
        x, y = xy(lon, lat)
        source_index = int(point["mdt05_m"] is None)
        reference = point["mdt25_m"] if source_index else point["mdt05_m"]
        e, n = project([lon], [lat])
        source = float(bilinear(*elevation_sources[source_index], e, n).item())
        if abs(source - reference) > .002:
            raise ValueError(f"Source ground no longer matches the documented {label} comparison")
        mesh = float(surface(x, y))
        checks[label] = {
            "section_east_south_m": numbers((x, y)),
            "source": "MDT25" if source_index else "MDT05",
            "source_m": round(source, 3),
            "native_triangle_m": round(mesh, 3),
            "regrid_delta_m": round(mesh - source, 6),
        }
    return checks


def ray_clearance(eye, target, surface, distances):
    dx, dy, dz = target - eye
    t = distances / math.hypot(dx, dy)
    return eye[2] + dz * t - surface(eye[0] + dx * t, eye[1] + dy * t)


def nearby_lookout(eye, targets, eye_height, surface):
    reference = ("Village street center", "Nearest Deva centerline", "Deva near El Milar", "Mirador de Santa Catalina")
    offsets = sorted(((math.hypot(x, y), x, y) for x in np.arange(-5, 5.1, .5)
                      for y in np.arange(-5, 5.1, .5) if math.hypot(x, y) <= 5))
    for _, dx, dy in offsets:
        px, py = eye[:2] + (dx, dy)
        candidate = np.array([px, py, float(surface(px, py)) + eye_height])
        margins = {}
        for label in reference:
            target = targets[label]
            span = np.linalg.norm(target[:2] - candidate[:2])
            step = 1 if span < 1000 else 12.5
            distances = np.concatenate((np.arange(2, 23, .5), np.arange(23, span - 15, step)))
            margins[label] = float(ray_clearance(candidate, target, surface, distances).min())
        if min(margins.values()) >= .35:
            return {
                "offset_east_south_m": numbers((dx, dy)),
                "eye_east_south_orthometric_m": numbers(candidate),
                "sampled_clearances_m": {label: round(value, 3) for label, value in margins.items()},
            }
    return None


def view_audit(reference, points, xy, surface):
    eye_x, eye_y = xy(*points[reference["observer_waypoint"]]["crs84_lon_lat"])
    eye_z = float(surface(eye_x, eye_y)) + reference["eye_height_above_ground_m"]
    eye = np.array([eye_x, eye_y, eye_z])
    views, targets = {}, {}
    for label, original in reference["waypoints"].items():
        x, y = xy(*points[label]["crs84_lon_lat"])
        target_z = float(surface(x, y)) + reference["sightline_target_height_above_ground_m"]
        target = targets[label] = np.array([x, y, target_z])
        dx, dy, dz = target - eye
        span = math.hypot(dx, dy)
        end = span - reference["excluded_at_target_m"]
        step = reference["near_step_m" if span < 1000.0 else "far_step_m"]
        s = np.arange(reference["minimum_range_m"], end, step)
        margin = ray_clearance(eye, target, surface, s)
        near = np.arange(2.0, reference["minimum_range_m"], .5)
        nearby_margin = ray_clearance(eye, target, surface, near)
        views[label] = {
            "range_m": round(span, 3),
            "yaw_degrees": round(math.degrees(math.atan2(dy, dx)), 3),
            "pitch_degrees_with_target_offset": round(math.degrees(math.atan2(dz, span)), 3),
            "clearance_m_at_published_sampling": round(float(margin.min()), 3),
            "published_source_clearance_m": original["minimum_clearance_m"],
            "clearance_m_in_first_23m_after_2m": round(float(nearby_margin.min()), 3),
        }
    distances = np.arange(50.0, 6200.1, 25.0)
    heading = math.radians(60)
    ridge = surface(eye_x + distances * math.cos(heading), eye_y + distances * math.sin(heading))
    angles = np.degrees(np.arctan2(ridge - eye_z, distances))
    index = int(np.argmax(angles))
    return {
        "from_high_shoulder_east_south_orthometric_m": numbers((eye_x, eye_y, eye_z)),
        "view_rays": views,
        "nearby_lookout_with_35cm_ground_clearance": nearby_lookout(
            eye, targets, reference["eye_height_above_ground_m"], surface),
        "skyline_at_yaw_60_degrees": {
            "range_m": float(distances[index]), "orthometric_m": round(float(ridge[index]), 3),
            "elevation_angle_degrees": round(float(angles[index]), 3),
        },
    }


def cliff_audit(surface, lonlat, detailed_elevation, datum):
    toward_valley = (0.86, 0.51)
    stations = []
    for label, x, y, rise in WALL_ENVELOPE:
        window = float(surface(x, y))
        out_x, out_y = x + .65 * toward_valley[0], y + .65 * toward_valley[1]
        behind_x, behind_y = x - 5.0 * toward_valley[0], y - 5.0 * toward_valley[1]
        along = [surface(x + toward_valley[0] * delta, y + toward_valley[1] * delta) for delta in (-1, 1)]
        stations.append({
            "station": label,
            "test_east_south_up_m": numbers((x, y, rise)),
            "rise_above_heightfield_m": round(datum + rise - window, 3),
            "clearance_at_outward_stance_m": round(datum + rise - float(surface(out_x, out_y)), 3),
            "rise_above_ground_5m_inboard_m": round(datum + rise - float(surface(behind_x, behind_y)), 3),
            "slope_facing_valley_degrees": round(math.degrees(math.atan2(float(along[0] - along[1]), 2.0)), 2),
        })
    locations = np.asarray([row[1:] for row in WALL_ENVELOPE])
    parts = [np.linspace(a, b, math.ceil(np.linalg.norm(b - a)) + 1) for a, b in zip(locations, locations[1:])]
    route = np.concatenate(parts)
    x, y, rise = route.T
    clearance = datum + rise - surface(x + .65 * toward_valley[0], y + .65 * toward_valley[1])
    worst = int(np.argmin(clearance))
    offsets = np.linspace(-6.0, 6.0, 13)
    px = x[:, None] + toward_valley[0] * offsets[None, :]
    py = y[:, None] + toward_valley[1] * offsets[None, :]
    lon, lat = lonlat(px.ravel(), py.ravel())
    east, north = project(lon, lat)
    error = np.abs(surface(px, py).ravel() - bilinear(*detailed_elevation, east, north))
    maximum_error_index = int(np.argmax(error))
    return {
        "status": "Test envelope for the shaped wall. Recheck clearance against the authored route and mesh.",
        "outward_east_south": toward_valley,
        "samples": int(route.shape[0]),
        "minimum_stance_clearance_m": round(float(clearance[worst]), 3),
        "minimum_clearance_section_m": numbers(route[worst]),
        "max_candidate_excavation_for_25cm_stance_margin_m": round(max(0.0, .25 - float(clearance[worst])), 3),
        "corridor_regrid_errors": {
            "samples_within_6m_of_test_line": int(error.size),
            "maximum_m": round(float(error[maximum_error_index]), 3),
            "maximum_at_east_south_m": numbers((px.ravel()[maximum_error_index], py.ravel()[maximum_error_index])),
            "95th_percentile_m": round(float(np.quantile(error, .95)), 3),
        },
        "stations": stations,
    }


def river_audit(points, xy, surface):
    center = np.asarray([xy(*points[label]["crs84_lon_lat"]) for label in DEVA_NODES])
    profiles = []
    for i, label in enumerate(DEVA_NODES):
        x, y = center[i]
        dx, dy = center[min(i + 1, len(center) - 1)] - center[max(i - 1, 0)]
        span = math.hypot(dx, dy)
        offsets = np.arange(-30.0, 30.1, .5)
        height = surface(x + dy / span * offsets, y - dx / span * offsets)
        ground = float(height[60])
        wet = height <= ground + .25
        negative_bank = np.flatnonzero(~wet[:60])
        positive_bank = np.flatnonzero(~wet[61:]) + 61
        near_bank = offsets[negative_bank[-1] + 1 if negative_bank.size else 0]
        far_bank = offsets[positive_bank[0] - 1 if positive_bank.size else offsets.size - 1]
        profiles.append({
            "station": label,
            "section_east_south_m": numbers((x, y)),
            "cross_section_direction_east_south": numbers((dy / span, -dx / span)),
            "center_ground_m": round(ground, 3),
            "test_surface_m": round(ground + .25, 3),
            "contiguous_half_meter_probe_span_m": round(float(far_bank - near_bank), 3),
            "cross_section_ground_5m_offsets_m": numbers(height[::10]),
        })
    return {
        "status": "Cross sections test an authored water plane 25 cm above each centerline ground sample. "
                  "Trace the banks in the imagery and fit a continuous water surface before applying cuts.",
        "profiles": profiles,
    }


def main():
    self_check()
    manifest = json.loads(MANIFEST.read_text(encoding="utf-8"))
    records = manifest["downloaded_sources"]
    paths = [checked_source(record) for record in records]
    elevations = [read_elevation(path, record) for path, record in zip(paths[:2], records[:2])]
    scale = manifest["section_to_geography"]["metres_per_degree_at_origin"]
    photos = checked_photos(records[2:], paths[2:], manifest["origin_crs84"], scale)
    terrain = build_terrain(manifest, elevations, photos)
    xy, lonlat, surface = sample_surface(terrain)
    points = manifest["route_reference"]["waypoints"]
    landmarks = landmark_audit(points, elevations, xy, surface)
    max_route_error = max(abs(landmarks[label]["regrid_delta_m"]) for label in ROUTE_NODES)
    if max_route_error > .50:
        raise ValueError(f"Peñarruscos terrain shifts a route comparison point by {max_route_error:.3f} m")

    terrain_text = encode(terrain)
    terrain_path = OUTPUT / "penarruscos_terrain.json"
    report = {
        "grid": [terrain["width"], terrain["height"]],
        "terrain": {"path": str(terrain_path.relative_to(ROOT)),
                    "bytes": len(terrain_text.encode("utf-8")),
                    "sha256": sha256(terrain_text.encode("utf-8")).hexdigest()},
        "sources": terrain["sources"],
        "grid_verification": terrain["verification"],
        "imagery": photos,
        "maximum_route_node_regrid_error_m": max_route_error,
        "landmarks": landmarks,
        "visibility": view_audit(manifest["terrain_view_check"], points, xy, surface),
        "cliff_clearance": cliff_audit(surface, lonlat, elevations[0], terrain["origin"]["elevation_m"]),
        "deva": river_audit(points, xy, surface),
    }
    OUTPUT.mkdir(parents=True, exist_ok=True)
    write_text_atomically(terrain_path, terrain_text)
    write_text_atomically(OUTPUT / "terrain-verification.json", json.dumps(report, ensure_ascii=False, indent=2, allow_nan=False) + "\n")
    print(f"Prepared {terrain['width']} × {terrain['height']} terrain with {max_route_error * 1000:.2f} mm maximum route-node regrid error.")


if __name__ == "__main__":
    main()
