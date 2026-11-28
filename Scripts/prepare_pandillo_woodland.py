"""Place a bounded Pandillo grove from the verified near orthophoto, offline.

Run with .venv-geography/bin/python after prepare_pandillo.py. The trees give
the photographed woodland volume in the preview; their positions are illustrative.
"""

import hashlib
import json
import math

import numpy as np
import rasterio
from rasterio.enums import Resampling

from prepare_pandillo import MANIFEST, OUTPUT as TERRAIN, PLAYABLE, checked_source
from prepare_vegetation import ROOT, axis_index, box_mean, triangle_height, write_text_atomically


OUTPUT = TERRAIN.with_name("pandillo_trees.json")
SEED = 87146
TREE_HEIGHT = 4.56
TREE_RADIUS = 3.4  # Bound from the root enclosing the imported tree through any yaw.
MAX_TREES = 400
GROVE = ((-311, 3), (-214, 3), (-128, 24), (-82, 39), (-63, 73), (-62, 104),
         (-78, 136), (-41, 176), (-45, 276), (-311, 276))


def inside_polygon(x, y, polygon):
    inside = False
    for (ax, ay), (bx, by) in zip(polygon, polygon[1:] + polygon[:1]):
        if (ay > y) != (by > y) and x < ax + (bx - ax) * (y - ay) / (by - ay):
            inside = not inside
    return inside


def preview_views(cameras):
    views = {}
    for camera in cameras:
        pitch, yaw = np.radians([camera["pitch"], camera["yaw"]])
        forward = np.array([np.cos(pitch) * np.cos(yaw), np.cos(pitch) * np.sin(yaw), np.sin(pitch)])
        right = np.array([-np.sin(yaw), np.cos(yaw), 0.0])
        width = math.tan(math.radians(camera["horizontal_fov"] / 2))
        views[camera["tag"]] = (np.asarray(camera["position_cm"]) / 100,
                                np.array([forward, right, np.cross(forward, right)]), width, width * 9 / 16)
    return views["Outward"], views["Wall"]


def in_view(point, radius, view):
    eye, basis, width, height = view
    depth, side, up = basis @ (point - eye)
    return (depth + radius > 0 and abs(side) <= depth * width + radius * math.hypot(1, width)
            and abs(up) <= depth * height + radius * math.hypot(1, height))


def main():
    terrain_bytes = TERRAIN.read_bytes()
    terrain = json.loads(terrain_bytes)
    manifest = json.loads(MANIFEST.read_text(encoding="utf-8"))
    photo = next(source for source in manifest["downloaded_sources"] if source["path"].endswith("wall_vicinity.jpg"))
    west, south, east, north = photo["bounds_crs84_west_south_east_north"]
    if terrain["course"] != "pandillo" or terrain["imagery_bounds_crs84"]["near"] != [west, south, east, north]:
        raise ValueError("Pandillo near imagery and terrain are not registered to the same source bounds")
    photo_path = checked_source(photo)
    origin = terrain["origin"]
    lon0, lat0 = origin["longitude"], origin["latitude"]
    metres_x, metres_y = (terrain["meters_per_degree"][axis] for axis in ("longitude", "latitude"))
    datum = origin["elevation_m"] + terrain["route_elevation_offset_m"]
    grid = np.asarray(terrain["heights_m"]).reshape(terrain["height"], terrain["width"])
    longitudes = terrain["longitude_samples"]
    southward = -np.asarray(terrain["latitude_samples"])

    def surface(x, y):
        cols = axis_index(longitudes, lon0 + x / metres_x)
        rows = axis_index(southward, -lat0 + y / metres_y)
        return triangle_height(grid, cols, rows) - datum

    resolution = 1024
    with rasterio.open(photo_path) as image:
        if (image.driver, image.count, image.width, image.height) != ("JPEG", 3, photo["width"], photo["height"]):
            raise ValueError("Pandillo near image no longer matches its recorded format")
        red, green, blue = image.read(out_shape=(3, resolution, resolution), resampling=Resampling.average).astype(np.float32)
    light = (red + green + blue) / 3
    leafy = (green >= red + 6) & (green > red * 1.10) & (green >= blue * .93) & (green > 37) & (green < 141) & (light < 129)
    coverage = box_mean(leafy, 8)
    local_mean = box_mean(light, 8)
    contrast = np.sqrt(np.maximum(0, box_mean(light**2, 8) - local_mean**2))
    crown_mask = leafy & (coverage >= .48) & (local_mean < 104) & (contrast > 12) & (box_mean(light < 58, 8) >= .08)

    outward, wall = preview_views(manifest["preview_cameras"])
    # The published OSM trace is only a vicinity reference. A wide buffer
    # also protects the approximate ledge and approach beside the mapped wall.
    route_west, route_south, route_east, route_north = manifest["route_reference"]["openstreetmap"]["bounds_crs84_west_south_east_north"]
    route_box = np.array([(route_west - lon0) * metres_x, (lat0 - route_north) * metres_y,
                          (route_east - lon0) * metres_x, (lat0 - route_south) * metres_y])
    rng = np.random.default_rng(SEED)
    trees, sites = [], []
    rejections = {"image": 0, "slope": 0, "route_or_view": 0}
    visible_crowns = 0
    nearest_route_clearance, nearest_camera_clearance = math.inf, math.inf
    for row_y in np.arange(6, 277, 9.5):
        for cell_x in np.arange(-310, -41, 9.5):
            x, y = np.round((np.array([cell_x, row_y]) + rng.uniform(-1.25, 1.25, 2)) * 10000) / 10000
            if not inside_polygon(x, y, GROVE):
                continue
            col = int((lon0 + x / metres_x - west) / (east - west) * resolution)
            row = int((north - (lat0 - y / metres_y)) / (north - south) * resolution)
            if not (0 <= row < resolution and 0 <= col < resolution and crown_mask[row, col]):
                rejections["image"] += 1
                continue
            h = float(surface(x, y))
            slope = math.hypot(float(surface(x+1, y)-surface(x-1, y)) / 2,
                               float(surface(x, y+1)-surface(x, y-1)) / 2)
            if slope > math.tan(math.radians(53)):
                rejections["slope"] += 1
                continue

            scale = round(float(rng.uniform(1.55, 2.45)), 4)
            radius = TREE_RADIUS * scale
            route_distance = math.hypot(max(route_box[0]-x, x-route_box[2], 0), max(route_box[1]-y, y-route_box[3], 0))
            camera_distance = min(math.hypot(x - view[0][0], y - view[0][1]) for view in (outward, wall))
            center = np.array([x, y, h + .5 * TREE_HEIGHT * scale])
            envelope = math.hypot(radius, .5 * TREE_HEIGHT * scale + .1)
            eye_to_tree = center - outward[0]
            along = outward[1][0] @ eye_to_tree
            obscures_center = along > 0 and np.linalg.norm(eye_to_tree - along * outward[1][0]) <= envelope + 1.5
            if (route_distance < 26 + radius or camera_distance < 25 + radius or obscures_center
                    or in_view(center, envelope, wall) or not in_view(center, envelope, outward)):
                rejections["route_or_view"] += 1
                continue

            trees.append(dict(x=round(x * 100, 2), y=round(y * 100, 2), z=round(h * 100, 2),
                              scale=scale, yaw=round(float(rng.uniform(0, 360)), 3)))
            sites.append((row, col))
            nearest_route_clearance = min(nearest_route_clearance, route_distance - radius)
            nearest_camera_clearance = min(nearest_camera_clearance, camera_distance - radius)
            crown = center + [0, 0, TREE_HEIGHT * scale * .29]
            ray = outward[0] + (crown - outward[0]) * np.linspace(0, 1, 128)[:, None]
            visible_crowns += int(in_view(crown, 0, outward) and np.all(ray[:, 2] > surface(ray[:, 0], ray[:, 1])))

    if not 40 <= len(trees) <= MAX_TREES or visible_crowns < 20:
        raise ValueError(f"Pandillo grove exceeds its scene budget or is too sparse: {len(trees)} roots, {visible_crowns} visible crowns")
    xy = np.asarray([(tree["x"], tree["y"]) for tree in trees]) / 100
    z = np.asarray([tree["z"] for tree in trees])
    root_error = float(np.max(np.abs(surface(xy[:, 0], xy[:, 1]) * 100 - z)))
    minimum_spacing = min(float(np.linalg.norm(xy[index+1:] - point, axis=1).min())
                          for index, point in enumerate(xy[:-1]))
    if root_error > .0051 or minimum_spacing < 6.999 or not all(crown_mask[row, col] for row, col in sites):
        raise ValueError("Pandillo grove failed triangle roots, spacing or photographed crown checks")

    checks = {"tree_count": len(trees), "visible_crown_samples_outward": visible_crowns,
              "source_crown_mask_overlap": 1.0, "max_root_error_cm": round(root_error, 6),
              "minimum_tree_spacing_m": round(minimum_spacing, 3),
              "min_route_clearance_to_tree_bounds_m": round(nearest_route_clearance, 3),
              "min_camera_clearance_to_tree_bounds_m": round(nearest_camera_clearance, 3),
              "outward_center_ray_clear": True, "wall_frustum_clear": True, "rejections": rejections}
    output = {"schema_version": 1, "course": "pandillo", "origin": origin, "world_axes": terrain["world_axes"],
              "position_units": "centimeters", "yaw_units": "degrees", "source_image": photo,
              "source_terrain_sha256": hashlib.sha256(terrain_bytes).hexdigest(),
              "attribution": "Obra derivada de " + photo["attribution"],
              "mesh_asset": "/Game/Scans/Vegetation/SM_TreeSmall02.SM_TreeSmall02",
              "placement": "Illustrative grove restricted to the southwest photographed woodland band, not a tree survey.",
              "seed": SEED, "maximum_instances": MAX_TREES, "checks": checks, "trees": trees}
    encoded = json.dumps(output, ensure_ascii=False, separators=(",", ":"), allow_nan=False) + "\n"
    for destination in (OUTPUT, PLAYABLE / OUTPUT.name):
        destination.parent.mkdir(parents=True, exist_ok=True)
        if not destination.exists() or destination.read_text(encoding="utf-8") != encoded:
            write_text_atomically(destination, encoded)
    print(json.dumps({"path": str(OUTPUT.relative_to(ROOT)), "sha256": hashlib.sha256(encoded.encode()).hexdigest(),
                      **checks}, indent=2))


if __name__ == "__main__":
    main()
