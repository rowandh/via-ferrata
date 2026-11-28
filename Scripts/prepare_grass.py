"""Place bounded illustrative grass on green PNOA pixels and rendered terrain.

Run with .venv-geography/bin/python Scripts/prepare_grass.py. No Unreal jobs.
"""
import hashlib
import json
import math
from pathlib import Path

import numpy as np
import rasterio

from prepare_vegetation import axis_index, triangle_height, write_text_atomically

ROOT = Path(__file__).resolve().parents[1]
SEED = 87145
RADIUS = 80.0
LIMIT = 3000


def generate():
    source = json.loads((ROOT / "research/geography-near.json").read_text())
    terrain_path = ROOT / "Content/Geography/camaleno_terrain.json"
    terrain = json.loads(terrain_path.read_text())
    photo_path = ROOT / source["path"]
    assert hashlib.sha256(photo_path.read_bytes()).hexdigest() == source["sha256"]
    origin, meters = terrain["origin"], terrain["meters_per_degree"]
    west, south, east, north = source["bboxWestSouthEastNorth"]
    with rasterio.open(photo_path) as dataset:
        rgb = dataset.read().transpose(1, 2, 0)
    height, width = rgb.shape[:2]
    dx, dy = (east-west)*meters["longitude"]/width, (north-south)*meters["latitude"]/height
    red, green, blue = rgb.astype(np.float32).transpose(2, 0, 1)
    brightness = (red+green+blue)/3
    green_pixel = ((green-red >= 4) & (green > 1.06*red) & (green > 1.04*blue)
                   & (brightness > 45) & (brightness < 185))
    # Every pixel in a one-metre square must qualify: a conservative edge buffer
    # rejects narrow vegetation adjacent to roads, instead of sampling only the center.
    rx, ry = math.ceil(.5/dx), math.ceil(.5/dy)
    mask = green_pixel.copy()
    for offset in range(-rx, rx+1):
        mask &= np.roll(green_pixel, offset, axis=1)
    horizontal = mask.copy()
    for offset in range(-ry, ry+1):
        mask &= np.roll(horizontal, offset, axis=0)
    mask[:ry] = mask[-ry:] = False
    mask[:, :rx] = mask[:, -rx:] = False

    elevations = np.asarray(terrain["heights_m"]).reshape(terrain["height"], terrain["width"])
    def ground(x, y):
        longitude = origin["longitude"]+np.asarray(x)/meters["longitude"]
        latitude = origin["latitude"]-np.asarray(y)/meters["latitude"]
        return triangle_height(elevations, axis_index(terrain["longitude_samples"], longitude),
                               axis_index(-np.asarray(terrain["latitude_samples"]), -latitude))

    rng = np.random.default_rng(SEED)
    candidates = []
    for y0 in np.arange(-RADIUS, RADIUS+.1, .5):
        for x0 in np.arange(-RADIUS, RADIUS+.1, .5):
            x, y = x0+rng.uniform(-.12, .12), y0+rng.uniform(-.12, .12)
            distance = math.hypot(x, y)
            if not 4 <= distance < RADIUS:
                continue
            probability = max(0., min(1., (RADIUS-distance)/(RADIUS-30)))
            if rng.random() >= probability:
                continue
            longitude = origin["longitude"]+x/meters["longitude"]
            latitude = origin["latitude"]-y/meters["latitude"]
            col, row = int((longitude-west)/(east-west)*width), int((north-latitude)/(north-south)*height)
            if not (0 <= row < height and 0 <= col < width and mask[row, col]):
                continue
            # Root position is rounded before elevation lookup, so JSON roots fit
            # precisely the same NW-SE terrain triangles as runtime geography.
            candidates.append((round(float(x), 4), round(float(y), 4), col, row))
    if not candidates:
        raise RuntimeError("No grass candidates pass the conservative near-image mask")
    coordinates = np.asarray(candidates)
    x, y = coordinates[:, 0], coordinates[:, 1]
    z = ground(x, y)
    # Centred half-metre differences also conservatively average triangle-edge slopes.
    gradient_x = ground(x+.25, y)-ground(x-.25, y)
    gradient_y = ground(x, y+.25)-ground(x, y-.25)
    slopes = np.degrees(np.arctan(np.hypot(gradient_x, gradient_y)/.5))
    eligible = np.flatnonzero(slopes <= 40)
    uncapped = len(eligible)
    if uncapped > LIMIT:
        # Reserve the finite budget for nearby visible-sized tufts, not distant specks.
        distances = np.hypot(x[eligible], y[eligible])
        weights = 1/(1+(distances/30)**2)
        priorities = -np.log(np.maximum(rng.random(uncapped), 1e-12))/weights
        eligible = np.sort(eligible[np.argsort(priorities, kind="stable")[:LIMIT]])
    base = origin["elevation_m"]+terrain["route_elevation_offset_m"]
    instances = [{"x": round(float(x[i])*100, 2), "y": round(float(y[i])*100, 2),
                  "z": round((float(z[i])-base)*100-1, 2),
                  "yaw": round(float(rng.uniform(0, 360)), 3),
                  "scale": round(float(rng.uniform(.8, 1.25)), 4), "variant": int(rng.integers(0, 3))}
                 for i in eligible]
    assert 0 < len(instances) <= LIMIT
    assert all(4 <= math.hypot(t["x"], t["y"])/100 < RADIUS for t in instances)
    assert all(all(math.isfinite(v) for v in t.values()) and t["variant"] in (0, 1, 2) for t in instances)
    for t, i in zip(instances, eligible):
        assert mask[candidates[i][3], candidates[i][2]] and slopes[i] <= 40
        assert abs(t["z"]-((float(ground(t["x"]/100, t["y"]/100))-base)*100-1)) <= .0051
    xy = np.asarray([[t["x"], t["y"]] for t in instances])/100
    minimum_spacing = min(float(np.linalg.norm(xy[:i]-xy[i], axis=1).min()) for i in range(1, len(xy))) if len(xy)>1 else 0
    assert len(xy) == 1 or minimum_spacing >= .25

    output = ROOT / "Content/Geography/grass.json"
    data = {"schema_version": 1, "position_units": "centimeters", "yaw_units": "degrees",
            "world_axes": {"x": "east", "y": "south", "z": "up"}, "root_sink_cm": 1,
            "instances": instances}
    encoded = json.dumps(data, separators=(",", ":"), allow_nan=False)+"\n"
    write_text_atomically(output, encoded)

    # A native-pixel crop of the actual placement area makes roads/rock reviewable.
    cx = int((origin["longitude"]-west)/(east-west)*width)
    cy = int((north-origin["latitude"])/(north-south)*height)
    half_x, half_y = math.ceil((RADIUS+5)/dx), math.ceil((RADIUS+5)/dy)
    left, top = cx-half_x, cy-half_y
    crop = rgb[top:cy+half_y, left:cx+half_x].copy()
    overlay = crop.copy()
    local_mask = mask[top:cy+half_y, left:cx+half_x]
    overlay[local_mask] = (overlay[local_mask]*.55+np.array([20,180,40])*.45).astype(np.uint8)
    for i in eligible:
        col, row = candidates[i][2]-left, candidates[i][3]-top
        overlay[max(0,row-1):row+2, max(0,col-1):col+2] = [255,205,20]
    preview = ROOT / "Assets/Geography/camaleno_grass_mask_preview.png"
    image = np.concatenate((crop, overlay), axis=1)
    with rasterio.open(preview, "w", driver="PNG", width=image.shape[1], height=image.shape[0], count=3, dtype="uint8") as dst:
        dst.write(image.transpose(2,0,1))
    report = {"output": str(output.relative_to(ROOT)), "sha256": hashlib.sha256(encoded.encode()).hexdigest(),
              "source": source, "terrain_sha256": hashlib.sha256(terrain_path.read_bytes()).hexdigest(),
              "asset_provenance": "research/grass.json",
              "seed": SEED, "count": len(instances), "eligible_before_cap": uncapped,
              "radius_m": RADIUS, "approach_exclusion_radius_m": 4, "maximum_slope_degrees": 40,
              "root_sink_cm": 1, "minimum_spacing_m": minimum_spacing,
              "candidate_grid_m": .5, "candidate_jitter_m": .12,
              "density": "Full to30m, linearly fades tozero at80m; cap weighted by1/(1+(distance/30)^2).",
              "classification": "Native PNOA pixels: G-R>=4, G>1.06R, G>1.04B,45<meanRGB<185; every pixel within a~1m square must qualify.",
              "radial_counts": {f"{lo}-{hi}": sum(lo <= math.hypot(t['x'],t['y'])/100 < hi for t in instances) for lo,hi in ((4,20),(20,40),(40,60),(60,80))},
              "in_vista_azimuth_count": sum(abs((math.degrees(math.atan2(t["y"],t["x"]))+110+180)%360-180) <= 39 for t in instances),
              "vista_azimuth_note": "Approximate horizontal sector only: origin,yaw-110,FOV78. Does not account for view pitch, terrain/cliff occlusion or precise camera offset.",
              "suggested_ground_review_camera": {"yaw_degrees": -110, "pitch_degrees": -30,
                                                 "position": "Existing player camera at early row4 or midpoint; no fly-camera relocation",
                                                 "offline_projection_note": "Approximate origin camera atZ1.5m projects495 tuft centers (280 within40m); atZ8m projects501 (280 within40m). Ignores occlusion and exact fitted hold depth; native inspection required."},
              "variants": {"0": "SM_GrassMedium01_A", "1": "SM_GrassMedium01_B", "2": "SM_GrassMedium01_C"},
              "scale_range": [.8,1.25], "preview": str(preview.relative_to(ROOT)),
              "checks": ["Source image SHA256", "Finite coordinates and variant bounds", "4–80m radius and40degree slope", "Roots within0.0051cm of rendered terrain minus1cm", "Every root passes eroded green mask", "At least25cm between centers"],
              "limitations": ["RGB cannot distinguish grass from shrubs/tree crowns; illustrative ground cover, not surveyed plants.",
                              "Conservative mask avoids gray roads and bare rock but cannot guarantee semantic exclusion; dry tan fields deliberately remain bare.",
                              "Terrain has5m source spacing and does not resolve grass-scale microrelief. Vertical tufts are sunk1cm rather than aligned flat to slopes.",
                              "Small tufts are near-ground detail for looking down or near the start, not a skyline-vista improvement. Approximate midpoint upward vista framing contained only3 projected centers in the first80m dataset; exact runtime camera/occlusion may differ.",
                              "No runtime occlusion or projected-size guarantee; native ground-facing inspection is required."],
              "attribution": source["attribution"], "license_url": source["ccLicenseUrl"]}
    write_text_atomically(ROOT / "research/grass-placement.json", json.dumps(report, indent=2)+"\n")
    print(json.dumps({k:report[k] for k in ("count","eligible_before_cap","radial_counts","minimum_spacing_m","preview")},indent=2))


if __name__ == "__main__":
    generate()
