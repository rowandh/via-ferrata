"""Generate Pandillo terrain from the staged IGN sources, entirely offline.

Run with .venv-geography/bin/python Scripts/prepare_pandillo.py.
The v2 grid is written to both the preview source and the playable geography folder.
"""

import hashlib
import json
import math

import numpy as np
import rasterio
from rasterio.warp import transform as project_coordinates

from prepare_geography import ROOT, bilinear, self_check


MANIFEST = ROOT / "research/pandillo-geography.json"
OUTPUT = ROOT / "Assets/Generated/Pandillo/pandillo_terrain.json"
PLAYABLE = ROOT / "Content/Geography"
SPACING_M = 5


def axis_with_origin(lo, origin, hi, metres_per_degree):
    # The datum is a vertex, while all intervals stay within the source spacing.
    low_count = math.ceil((origin - lo) * metres_per_degree / SPACING_M)
    high_count = math.ceil((hi - origin) * metres_per_degree / SPACING_M)
    return np.concatenate((np.linspace(lo, origin, low_count + 1)[:-1],
                           np.linspace(origin, hi, high_count + 1)))


def wgs84_scale(latitude):
    phi = math.radians(latitude)
    eccentricity_squared = 6.6943799901413165e-3
    denominator = math.sqrt(1 - eccentricity_squared * math.sin(phi)**2)
    return {
        "latitude": math.pi / 180 * 6378137 * (1 - eccentricity_squared) / denominator**3,
        "longitude": math.pi / 180 * 6378137 * math.cos(phi) / denominator,
    }


def checked_source(record):
    path = ROOT / record["path"]
    data = path.read_bytes()
    if len(data) != record["size_bytes"] or hashlib.sha256(data).hexdigest() != record["sha256"]:
        raise ValueError(f"Pandillo source checksum or size mismatch: {path}")
    return path


def sample_mdt(terrain_path, longitude, latitude):
    with rasterio.open(terrain_path) as source:
        if source.crs.to_epsg() != 25830 or source.res != (SPACING_M, SPACING_M) or source.count != 1:
            raise ValueError("Expected a one-band EPSG:25830 raster at 5 m")
        values = source.read(1, masked=True)
        if values.count() != values.size or not np.all(np.isfinite(values)):
            raise ValueError("Source has missing or invalid elevations")
        centre_x, centre_y = source.xy(source.height // 2, source.width // 2)
        assert abs(float(bilinear(values, source.transform, centre_x, centre_y))
                   - float(values[source.height // 2, source.width // 2])) < 1e-7

        x, y = project_coordinates("EPSG:4326", source.crs, longitude.ravel().tolist(), latitude.ravel().tolist())
        columns, rows = (~source.transform) * (np.asarray(x), np.asarray(y))
        if (columns.min() < 0 or columns.max() > source.width or rows.min() < 0 or rows.max() > source.height):
            raise ValueError("Requested imagery bounds extend beyond the source raster footprint")
        # The ortho includes two corners between the last cell centre and its outer edge.
        # Clamp to the edge centre only inside that half-cell instead of extrapolating data.
        cx = np.clip(columns, 0.5 + 1e-7, source.width - 0.5 - 1e-7)
        cy = np.clip(rows, 0.5 + 1e-7, source.height - 0.5 - 1e-7)
        offset = np.hypot(cx - columns, cy - rows) * SPACING_M
        if offset.max() > SPACING_M / 2:
            raise ValueError("Requested grid needs more than half-cell edge support")
        x, y = source.transform * (cx, cy)
        heights = bilinear(values, source.transform, x, y).reshape(longitude.shape)
        if heights.min() < values.min() - 1e-8 or heights.max() > values.max() + 1e-8:
            raise ValueError("Terrain interpolation created heights outside the source range")
        return heights, int(np.count_nonzero(offset > 1e-5)), float(offset.max())


def local_plane_drift(bounds, origin, scale):
    west, south, east, north = bounds
    longitude, latitude = np.meshgrid(np.linspace(west, east, 5), np.linspace(south, north, 5))
    lon, lat = longitude.ravel(), latitude.ravel()
    ref = (f"+proj=aeqd +lat_0={origin['latitude']} +lon_0={origin['longitude']}"
           " +datum=WGS84 +units=m +no_defs")
    x, y_north = project_coordinates("EPSG:4326", ref, lon.tolist(), lat.tolist())
    easting = (lon - origin["longitude"]) * scale["longitude"]
    northing = (lat - origin["latitude"]) * scale["latitude"]
    drift = float(np.hypot(easting - np.asarray(x), northing - np.asarray(y_north)).max())
    if drift > 1:
        raise ValueError(f"The local metre-per-degree approximation drifts {drift:.3f} m")
    return drift


def main():
    self_check()
    manifest = json.loads(MANIFEST.read_text(encoding="utf-8"))
    mdt, valley, near = manifest["downloaded_sources"]
    terrain_path = checked_source(mdt)
    for image in (valley, near):
        checked_source(image)
    region = valley["bounds_crs84_west_south_east_north"]
    near_region = near["bounds_crs84_west_south_east_north"]
    west, south, east, north = region
    nw, ns, ne, nn = near_region
    origin = {
        "longitude": -3.7089064,
        "latitude": 43.1500244,
        "source": manifest["route_reference"]["openstreetmap"]["way"],
        "precision_note": "Approximate lower mapped route vertex for the preview datum. First staple and anchor positions are unsurveyed.",
    }
    lon, lat = origin["longitude"], origin["latitude"]
    if not (west < nw < lon < ne < east and south < ns < lat < nn < north):
        raise ValueError("Near imagery and route datum must lie strictly inside the valley bounds")
    scale = wgs84_scale(lat)
    lons = axis_with_origin(west, lon, east, scale["longitude"])
    lats = axis_with_origin(south, lat, north, scale["latitude"])[::-1]
    if not (2 <= lons.size <= 1024 and 2 <= lats.size <= 1024 and
            np.all((np.diff(lons) > 0) & (np.diff(lons) * scale["longitude"] <= SPACING_M + 1e-7)) and
            np.all((np.diff(lats) < 0) & (-np.diff(lats) * scale["latitude"] <= SPACING_M + 1e-7))):
        raise ValueError("Invalid world axis order, grid spacing, or runtime size")
    col = int(np.flatnonzero(lons == lon).item())
    row = int(np.flatnonzero(lats == lat).item())
    heights, clamped_count, border_shift = sample_mdt(terrain_path, *np.meshgrid(lons, lats))
    heights = np.round(heights, 3)
    origin["elevation_m"] = float(heights[row, col])
    attribution = "Obra derivada de " + mdt["attribution"]
    output = {
        "schema_version": 2,
        "course": "pandillo",
        "width": int(lons.size), "height": int(lats.size),
        "row_order": "north_to_south",
        "longitude_samples": lons.tolist(), "latitude_samples": lats.tolist(),
        "bounds_crs84": region,
        "imagery_bounds_crs84": {"regional": region, "near": near_region},
        "origin": origin,
        "origin_surface_elevation_m": origin["elevation_m"],
        "origin_grid_index": {"column": col, "row": row},
        "near_terrain": {"bounds_crs84": near_region, "source_spacing_m": SPACING_M, "edge_blend_m": 0,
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
            "edge_support_sample_count": clamped_count,
            "max_edge_support_shift_m": round(border_shift, 6),
            "max_local_azimuthal_equidistant_drift_m_on_5x5_check": round(local_plane_drift(region, origin, scale), 6),
            "limitations": "Five-metre source spacing and integer source heights. Bilinear sampling and decimal encoding add no measured cliff detail.",
        },
    }
    encoded = (json.dumps(output, ensure_ascii=False, separators=(",", ":"), allow_nan=False) + "\n").encode("utf-8")
    for destination in (OUTPUT, PLAYABLE / OUTPUT.name):
        destination.parent.mkdir(parents=True, exist_ok=True)
        if not destination.exists() or destination.read_bytes() != encoded:
            temporary = destination.with_suffix(".json.part")
            temporary.write_bytes(encoded)
            temporary.replace(destination)
    print(json.dumps({"path": str(OUTPUT.relative_to(ROOT)), "grid": [lons.size, lats.size],
                      "origin": origin, "sha256": hashlib.sha256(encoded).hexdigest(), **output["verification"]}, indent=2))


if __name__ == "__main__":
    main()
