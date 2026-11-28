"""Generate the playable Peñarruscos terrain and paired Deva channel.

Run with .venv-geography/bin/python Scripts/prepare_deva.py. Uses the pinned
IGN files already staged in Assets/Geography/Penarruscos and the checked-in
centerline and bank observations. Neither Unreal nor a network is required.
"""

from hashlib import sha1, sha256
import json

import numpy as np

from prepare_geography import ROOT, bilinear
from prepare_penarruscos import MANIFEST, ROUTE_NODES, build_terrain, checked_photos, project, ray_clearance
from prepare_socueva import sample_surface
from prepare_valdeon import checked_source, encode, read_elevation
from prepare_vegetation import write_text_atomically


CONTROLS = ROOT / "research/penarruscos-deva.json"
OUTPUT = ROOT / "Content/Geography"
AUDIT = ROOT / "Saved/Geography/Penarruscos"


def read(path):
    return json.loads(path.read_text(encoding="utf-8"))


def rounded(values, digits=3):
    return np.round(values, digits).tolist()


def smooth_step(t):
    t = np.clip(t, 0, 1)
    return t * t * (3 - 2 * t)


def shape_curve(x, y, points):
    """Local cubic interpolation with shape-preserving interior tangents."""
    h = np.diff(x)
    slope = np.diff(y) / h
    tangent = np.zeros_like(y)
    tangent[0], tangent[-1] = slope[0], slope[-1]
    keep = (slope[:-1] * slope[1:]) > 0
    w1, w2 = 2 * h[1:] + h[:-1], h[1:] + 2 * h[:-1]
    tangent[1:-1][keep] = (w1[keep] + w2[keep]) / (
        w1[keep] / slope[:-1][keep] + w2[keep] / slope[1:][keep])
    index = np.clip(np.searchsorted(x, points, side="right") - 1, 0, x.size - 2)
    t = np.clip((points - x[index]) / h[index], 0, 1)
    return ((1 + 2 * t) * (1 - t) ** 2 * y[index]
            + t * (1 - t) ** 2 * h[index] * tangent[index]
            + t**2 * (3 - 2 * t) * y[index + 1]
            + t**2 * (t - 1) * h[index] * tangent[index + 1])


def trace_channel(controls, xy):
    anchors = np.array([xy(lon, lat) for _, lon, lat in controls["osm_centerline"]["nodes"]])
    along = np.r_[0., np.cumsum(np.linalg.norm(np.diff(anchors, axis=0), axis=1))]
    samples = np.linspace(0, along[-1], int(np.ceil(along[-1] / .85)) + 1)
    center = np.column_stack([shape_curve(along, values, samples) for values in anchors.T])
    observed = np.array([entry[:3] for entry in controls["observations"]])
    center[:, 0] += shape_curve(observed[:, 0], observed[:, 1], center[:, 1])
    half_width = .5 * shape_curve(observed[:, 0], observed[:, 2], center[:, 1])
    station = np.r_[0., np.cumsum(np.linalg.norm(np.diff(center, axis=0), axis=1))]
    heading = np.gradient(center[:, 0], station), np.gradient(center[:, 1], station)
    tangent = np.column_stack(heading) / np.hypot(*heading)[:, None]
    across = np.column_stack((tangent[:, 1], -tangent[:, 0]))
    curvature = np.linalg.norm(np.gradient(tangent, axis=0), axis=1) / np.gradient(station)
    # Narrow an inner turn when adjoining stations would otherwise cross.
    half_width = np.minimum(half_width, .77 / np.maximum(curvature, .00001))
    for _ in range(2):
        half_width = np.convolve(np.pad(half_width, (2, 2), mode="edge"), [.1, .2, .4, .2, .1], mode="valid")
    if half_width.min() < 1.2:
        raise ValueError("The traced channel turns too sharply to fit its bank profiles")
    return center, across, half_width, station


def monotone(values):
    masses, levels = [], []
    for value in values:
        masses.append(1)
        levels.append(value)
        while len(levels) > 1 and levels[-2] > levels[-1]:
            smaller, larger = masses.pop(), masses.pop()
            a, b = levels.pop(), levels.pop()
            masses.append(smaller + larger)
            levels.append((a * smaller + b * larger) / (smaller + larger))
    return np.repeat(levels, masses)


def fit_water(center, across, width, station, lonlat, elevation):
    transverse = np.linspace(-.63, .63, 9)[None, :] * width[:, None]
    bed = center[:, None, :] + across[:, None, :] * transverse[:, :, None]
    lon, lat = lonlat(*bed.reshape(-1, 2).T)
    east, north = project(lon, lat)
    source = bilinear(*elevation, east, north).reshape(transverse.shape)
    estimate = np.quantile(source, .30, axis=1) + .16
    window = np.lib.stride_tricks.sliding_window_view(np.pad(estimate, 8, mode="edge"), 17)
    median = np.median(window, axis=1)
    floor_grade = .00012 * station
    level = monotone(median - floor_grade) + floor_grade
    weight = np.r_[np.arange(1, 10), np.arange(8, 0, -1)]
    smoothed = np.convolve(np.pad(level, 8, mode="edge"), weight / weight.sum(), mode="valid")
    return source[:, 4], smoothed


def refine_axis(axis, low, high, spacing):
    sections = []
    for a, b in zip(axis[:-1], axis[1:]):
        divisions = max(1, int(np.ceil((b - a) / spacing))) if b >= low and a <= high else 1
        sections.append(np.linspace(a, b, divisions + 1)[:-1])
    return np.concatenate((*sections, axis[-1:]))


def make_terrain(terrain, base_sha256, center, across, width, station, level, xy, lonlat, mesh):
    axes = xy(np.asarray(terrain["longitude_samples"]), np.asarray(terrain["latitude_samples"]))
    banks = np.concatenate((center - across * width[:, None], center + across * width[:, None]))
    lows, highs = banks.min(axis=0) - 7, banks.max(axis=0) + 7
    x, y = (refine_axis(axis, low, high, 2.0) for axis, low, high in zip(axes, lows, highs))
    if max(x.size, y.size) > 1024:
        raise ValueError("The Deva-adaptive terrain exceeds the native grid limit")
    # Avoid a floating-point lon/lat round trip beyond the inclusive outer axes.
    xs, ys = (np.clip(axis, axis[0] + 1e-7, axis[-1] - 1e-7) for axis in (x, y))
    heights = mesh(xs[None, :], ys[:, None])
    pristine = heights.copy()
    closest = np.full(heights.shape, np.inf)
    cut_z = heights.copy()
    for i, (a, b) in enumerate(zip(center[:-1], center[1:])):
        d = b - a
        pad = max(width[i], width[i + 1]) + 4.5
        bounds = np.array([a, b])
        ix0, ix1 = np.searchsorted(x, [bounds[:, 0].min() - pad, bounds[:, 0].max() + pad])
        iy0, iy1 = np.searchsorted(y, [bounds[:, 1].min() - pad, bounds[:, 1].max() + pad])
        region = np.s_[iy0:iy1, ix0:ix1]
        dx, dy = x[None, ix0:ix1] - a[0], y[iy0:iy1, None] - a[1]
        t = np.clip((dx * d[0] + dy * d[1]) / np.dot(d, d), 0, 1)
        distance = np.hypot(dx - t * d[0], dy - t * d[1])
        better = distance < closest[region]
        if not np.any(better):
            continue
        w = width[i] + (width[i + 1] - width[i]) * t
        z = level[i] + (level[i + 1] - level[i]) * t
        travel = station[i] + (station[i + 1] - station[i]) * t
        outside = distance - w
        end = smooth_step(travel / 10) * smooth_step((station[-1] - travel) / 10)
        depth = .26 + .88 * np.clip(1 - distance / w, 0, 1) ** .72
        below = np.minimum(pristine[region], z - depth)
        dry = np.maximum(pristine[region], np.minimum(z + .15 + .23 * np.maximum(outside, 0), pristine[region] + 1.5))
        bank_blend = smooth_step((outside + .12) / .65)
        desired = below * (1 - bank_blend) + dry * bank_blend
        weight = end * (1 - smooth_step(outside / 3.5))
        fitted = pristine[region] + weight * (desired - pristine[region])
        cut_z[region][better] = fitted[better]
        closest[region][better] = distance[better]
    lons, lats = lonlat(x, y)
    west, south, east, north = terrain["bounds_crs84"]
    lons[0], lons[-1], lats[0], lats[-1] = west, east, north, south
    cut_z = np.round(cut_z, 3)
    change = cut_z - np.round(pristine, 3)
    deep_row, deep_col = np.unravel_index(np.argmin(change), change.shape)
    skyline_window = (y >= -240) & (y <= 155)
    candidate = dict(terrain, width=int(x.size), height=int(y.size),
                     longitude_samples=lons.tolist(), latitude_samples=lats.tolist(),
                     origin_grid_index={"column": int(np.flatnonzero(x == 0).item()),
                                        "row": int(np.flatnonzero(y == 0).item())},
                     heights_m=cut_z.ravel().tolist())
    candidate["verification"] = {
        "status": "Local Deva draft",
        "preview_grid_spacing_m": 2.0,
        "edited_vertices": int(np.count_nonzero(np.abs(change) > .0005)),
        "cut_m": round(float(max(0, -change.min())), 3),
        "deepest_cut_east_south_m": rounded([x[deep_col], y[deep_row]]),
        "cut_m_near_visible_reach": round(float(max(0, -change[skyline_window].min())), 3),
        "fill_m": round(float(max(0, change.max())), 3),
        "affected_extent_section_m": rounded(np.r_[lows, highs]),
        "base_sha256": base_sha256,
        "attribution": "Obra derivada de PNOA 2023, MDT05-cob1 y MDT25-cob1. CC BY 4.0 scne.es. © OpenStreetMap contributors.",
    }
    return candidate


def fit_wet_edges(center, across, width, level, ground):
    offsets = np.linspace(0, 1, 41)[None, :] * width[:, None]
    edges = []
    for side in (-1, 1):
        xy = center[:, None] + side * across[:, None] * offsets[:, :, None]
        clearance = level[:, None] - ground(xy[:, :, 0], xy[:, :, 1])
        wet = np.cumprod(clearance > .025, axis=1).sum(axis=1)
        last = np.maximum(0, wet - 1)
        edges.append(offsets[np.arange(offsets.shape[0]), last])
    edges = np.stack(edges, axis=1)
    # Shared water rows also need clearance between their actual ends. A ground
    # triangle can peak between two sections even when both boundary rows pass.
    along = np.arange(1, 8)[None, :, None] / 8
    between_centers = center[:-1, None] * (1 - along) + center[1:, None] * along
    between_level = level[:-1, None] * (1 - along[:, :, 0]) + level[1:, None] * along[:, :, 0]
    across_fractions = np.linspace(0, 1, 41)[None, None, :, None]
    for column, side in enumerate((-1, 1)):
        for _ in range(4):
            bank = center + side * across * edges[:, column, None]
            span = bank[:-1, None] * (1 - along) + bank[1:, None] * along - between_centers
            checks = between_centers[:, :, None] + span[:, :, None] * across_fractions
            clearance = between_level[:, :, None] - ground(checks[:, :, :, 0], checks[:, :, :, 1])
            wet = np.cumprod(clearance > .041, axis=2).sum(axis=2)
            scale_between_rows = np.clip((wet.min(axis=1) - 1) / 40, 0, 1)
            scale = np.minimum(np.r_[1, scale_between_rows], np.r_[scale_between_rows, 1])
            edges[:, column] *= scale
            if scale.min() == 1:
                break
    return edges


def water_geometry(center, across, photo_half, rendered_half, station, level, ground, datum):
    enabled = (station >= 11) & (station <= station[-1] - 11)
    center, across, photo_half, rendered_half, station, level = (
        values[enabled] for values in (center, across, photo_half, rendered_half, station, level))
    left = center - across * rendered_half[:, :1]
    right = center + across * rendered_half[:, 1:]
    borders = np.stack((left, right), axis=1)
    cells = np.concatenate((borders[:-1], borders[1:, ::-1]), axis=1)
    d1 = cells[:, 1] - cells[:, 0]
    d2 = cells[:, 2] - cells[:, 0]
    d3 = cells[:, 3] - cells[:, 0]
    first = d1[:, 0] * d2[:, 1] - d1[:, 1] * d2[:, 0]
    second = d2[:, 0] * d3[:, 1] - d2[:, 1] * d3[:, 0]
    # Use the same diagonal and affine Z interpolation as the native mesh.
    u, v = np.linspace(0, 1, 9)[None, :, None, None], np.linspace(0, 1, 25)[None, None, :, None]
    a, b, c, d = (cells[:, i, None, None, :] for i in range(4))
    sample = np.where(v >= u, a * (1 - v) + b * (v - u) + c * u, a * (1 - u) + c * v + d * (u - v))
    z = level[:-1, None, None] * (1 - u[:, :, :, 0]) + level[1:, None, None] * u[:, :, :, 0]
    clearance = z - ground(sample[:, :, :, 0], sample[:, :, :, 1])
    if np.any(first * second <= 0) or np.any(first * first[0] <= 0):
        raise ValueError("An oriented water quad is folded or degenerate")
    if np.any(np.diff(level) < -.000001):
        raise ValueError("A water surface row rises downstream")
    rows = []
    for p, l, r, s, water, w, cut in zip(center, left, right, station, level, photo_half, rendered_half):
        rows.append({
            "center_xy_cm": rounded(p * 100, 2),
            "edges_xy_cm": rounded(np.stack((l, r)) * 100, 2),
            "z_cm": round(float((water - datum) * 100), 2),
            "distance_upstream_cm": round(float((s - station[0]) * 100), 2),
            "photo_width_m": round(float(w * 2), 3),
            "wet_width_m": round(float(cut.sum()), 3),
        })
    return rows, {
        "minimum_sampled_mesh_clearance_m": round(float(clearance.min()), 4),
        "sampled_intersections_over_3cm": int(np.count_nonzero(clearance < -.03)),
        "native_triangle_ground_probes": int(clearance.size),
        "profile_orthometric_m": rounded(level[[0,-1]]),
        "length_m": round(float(station[-1] - station[0]), 3),
        "width_range_m": rounded([rendered_half.sum(axis=1).min(), rendered_half.sum(axis=1).max()]),
    }


LOOKOUT_TARGETS = (("El Milar bend", -173.4), ("Near the K6 toe", -31.35),
                   ("At the village", 49.0), ("Upper village", 149.0))


def reference_rows(rows):
    return {label: min(rows, key=lambda row: abs(row["center_xy_cm"][1] / 100 - y))
            for label, y in LOOKOUT_TARGETS}


def look_back(stations, ground, lookout_section_m, datum):
    eye = np.array(lookout_section_m) + [0, 0, datum]
    result = {}
    for label, row in stations.items():
        x0, y0 = np.array(row["center_xy_cm"]) / 100
        target = np.array([x0, y0, row["z_cm"] / 100 + datum + .03])
        dx, dy, dz = target - eye
        span = np.hypot(dx, dy)
        distances = np.arange(2, span - 2, .75)
        margin = ray_clearance(eye, target, ground, distances)
        low = int(np.argmin(margin))
        result[label] = {
            "target_east_south_orthometric_m": rounded(target),
            "yaw_pitch_degrees": rounded(np.degrees([np.arctan2(dy, dx), np.arctan2(dz, span)])),
            "range_m": round(float(span), 3),
            "min_ground_clearance_m": round(float(margin[low]), 3),
            "min_clearance_range_m": round(float(distances[low]), 3),
        }
    return result


def bank_profiles(stations, original, candidate, datum):
    result = {}
    fractions = np.array([-1.6, -1.25, -1.0, -.65, -.33, 0., .33, .65, 1., 1.25, 1.6])
    for label, row in stations.items():
        center = np.array(row["center_xy_cm"]) / 100
        sides = np.array(row["edges_xy_cm"]) / 100 - center
        positions = center + np.where(fractions[:, None] < 0, sides[0], sides[1]) * np.abs(fractions[:, None])
        distance = np.linalg.norm(positions - center, axis=1) * np.sign(fractions)
        old_z = original(*positions.T)
        new_z = candidate(*positions.T)
        water_z = row["z_cm"] / 100 + datum
        result[label] = {
            "negative_positive_wet_edge_m": rounded(distance[[2, 8]]),
            "offset_m": rounded(distance),
            "original_ground_minus_water_m": rounded(old_z - water_z),
            "fitted_ground_minus_water_m": rounded(new_z - water_z),
            "terrain_delta_m": rounded(new_z - old_z),
        }
    return result


def main():
    manifest = read(MANIFEST)
    controls = read(CONTROLS)
    all_sources = manifest["downloaded_sources"]
    sources = [checked_source(record) for record in all_sources]
    if all_sources[3]["sha256"] != controls["imagery_sha256"]:
        raise ValueError("The near Peñarruscos orthophoto differs from the Deva bank reference")
    elevations = [read_elevation(path, record) for path, record in zip(sources[:2], all_sources[:2])]
    scale = manifest["section_to_geography"]["metres_per_degree_at_origin"]
    photos = checked_photos(all_sources[2:], sources[2:], manifest["origin_crs84"], scale)
    base = build_terrain(manifest, elevations, photos)
    base_sha256 = sha256(encode(base).encode("utf-8")).hexdigest()
    if base_sha256 != controls["base_terrain_sha256"]:
        raise ValueError("The rebuilt Peñarruscos elevation grid differs from the base used to fit the Deva")
    xy, lonlat, terrain_surface = sample_surface(base)
    center, normal, width, station = trace_channel(controls, xy)
    source_ground, level = fit_water(center, normal, width, station, lonlat, elevations[0])
    terrain = make_terrain(base, base_sha256, center, normal, width, station, level, xy, lonlat, terrain_surface)
    _, _, ground = sample_surface(terrain)
    actual_width = fit_wet_edges(center, normal, width, level, ground)
    datum = base["origin"]["elevation_m"]
    rows, water_checks = water_geometry(center, normal, width, actual_width, station, level, ground, datum)
    if water_checks["sampled_intersections_over_3cm"]:
        raise ValueError("The native water probes intersect the candidate terrain")
    comparison = manifest["route_reference"]["waypoints"]
    nodes = np.asarray([xy(*comparison[label]["crs84_lon_lat"]) for label in ROUTE_NODES])
    route_delta = float(np.max(np.abs(terrain_surface(*nodes.T) - ground(*nodes.T))))
    if route_delta > .01:
        raise ValueError("Deva grid refinement shifted a K6 comparison node by more than 1 cm")
    landmarks = reference_rows(rows)
    array = np.asarray([row["center_xy_cm"] for row in rows]) / 100
    lookout = controls["lookout_section_m"]
    near_landmark = min(np.linalg.norm(array - lookout[:2], axis=1))
    terrain_text = encode(terrain)
    terrain_bytes = terrain_text.encode("utf-8")
    channel = {
        "schema_version": 1,
        "axes_cm": ["east", "south", "up"],
        "origin": base["origin"],
        "row_order": "downstream_to_upstream",
        "edge_order": "negative_positive_across_relative_to_upstream",
        "quad_triangles": [[0, 2, 1], [0, 3, 2]],
        "quad_order": ["downstream_negative", "downstream_positive", "upstream_positive", "upstream_negative"],
        "terrain_sha256": sha256(terrain_bytes).hexdigest(),
        "terrain_sha1": sha1(terrain_bytes).hexdigest(),
        "attribution": terrain["verification"]["attribution"],
        "rows": rows,
    }
    outputs = {"penarruscos_terrain.json": terrain_text, "penarruscos_deva.json": encode(channel)}
    output_hashes = {name: sha256(data.encode("utf-8")).hexdigest() for name, data in outputs.items()}
    if output_hashes != controls["output_sha256"]:
        raise ValueError(f"Rebuilt Peñarruscos terrain/Deva assets differ from the pinned outputs: {output_hashes}")
    osm = controls["osm_centerline"]
    report = {
        "basis": "September 2023 PNOA wetted-band interpretation and an archived mapped centerline. "
                 "Water elevations are an authored smooth fit to nearby MDT05 probes.",
        "staged_sources": [{key: record[key] for key in ("path", "sha256")} for record in all_sources],
        "osm_centerline": {key: osm[key] for key in ("way", "version", "snapshot_sha256", "source_url", "license")},
        "candidate_grid": [terrain["width"], terrain["height"]],
        "terrain_edits": terrain["verification"],
        "water_mesh": water_checks,
        "maximum_water_fit_offset_from_center_mdt05_m": round(float(np.max(np.abs(level - source_ground))), 3),
        "maximum_k6_reference_ground_change_m": round(route_delta, 6),
        "near_lookout_plan_distance_to_channel_m": round(float(near_landmark), 3),
        "bank_profiles": bank_profiles(landmarks, terrain_surface, ground, datum),
        "lookout_section_m": lookout,
        "lookback_water_targets": look_back(landmarks, ground, lookout, datum),
        "outputs": output_hashes,
    }
    OUTPUT.mkdir(parents=True, exist_ok=True)
    for name, data in outputs.items():
        target = OUTPUT / name
        if not target.exists() or target.read_bytes() != data.encode("utf-8"):
            write_text_atomically(target, data)
    AUDIT.mkdir(parents=True, exist_ok=True)
    write_text_atomically(AUDIT / "deva-production-verification.json",
                          json.dumps(report, indent=2, ensure_ascii=False, allow_nan=False) + "\n")
    print(json.dumps({"grid": report["candidate_grid"], "water": water_checks,
                      "lookout": report["lookback_water_targets"]}, indent=2))


if __name__ == "__main__":
    main()
