"""Resample the pinned IGN ridge tile onto the deployed Camaleño terrain axes.

Run with .venv-geography/bin/python. Requires numpy and rasterio.
The output contains absolute orthometric elevations before the runtime edge fade.
"""

import argparse
import hashlib
import json
from pathlib import Path

import numpy as np
import rasterio
from rasterio.warp import transform

from prepare_geography import bilinear
from prepare_vegetation import write_text_atomically


ROOT = Path(__file__).resolve().parents[1]
BASE_TERRAIN = ROOT / "Content/Geography/camaleno_terrain.json"
SOURCE = ROOT / "Assets/Geography/DEM/camaleno-distant-ridge-mdt05.tif"
OUTPUT = ROOT / "Content/Geography/camaleno_ridge.json"
SOURCE_SHA256 = "47314f5892659bc4763e321770b42ddccef8fea3f40da262fef193d1e75fd964"
BASE_SHA1 = "9a8cb675b1fc65b7a1a34daf6b8b8141abe91197"
SOURCE_BOUNDS = (358080.0, 4780670.0, 361335.0, 4783730.0)


def load_source(path):
    if hashlib.sha256(path.read_bytes()).hexdigest() != SOURCE_SHA256:
        raise ValueError("Camaleño ridge source digest differs from the pinned IGN response")
    return rasterio.open(path)


def check_raster(tile):
    if (tile.count != 1 or tile.crs.to_epsg() != 25830 or tuple(tile.bounds) != SOURCE_BOUNDS
            or (tile.width, tile.height) != (651, 612) or tile.res != (5.0, 5.0)):
        raise ValueError("Unexpected IGN ridge grid or coordinate system")


def projected_axes(tile, longitude, latitude):
    lon, lat = np.meshgrid(longitude, latitude)
    east, north = transform("EPSG:4326", tile.crs, lon.ravel(), lat.ravel())
    return np.reshape(east, lon.shape), np.reshape(north, lat.shape)


def largest_rectangle(tile, longitude, latitude, meters_per_degree):
    east, north = projected_axes(tile, longitude, latitude)
    column, row = (~tile.transform) * (east, north)
    # Bilinear resampling needs support from the centres of four source pixels.
    valid = ((column >= .5) & (column < tile.width - .5)
             & (row >= .5) & (row < tile.height - .5))
    rows = np.flatnonzero(valid.any(axis=1))
    best_area, best = 0.0, None
    for first_row in rows:
        columns = valid[first_row].copy()
        for last_row in range(first_row + 1, rows[-1] + 1):
            columns &= valid[last_row]
            indices = np.flatnonzero(columns)
            if indices.size < 2:
                break
            depth = (latitude[first_row] - latitude[last_row]) * meters_per_degree["latitude"]
            for span in np.split(indices, np.flatnonzero(np.diff(indices) != 1) + 1):
                first_column, last_column = int(span[0]), int(span[-1])
                width = (longitude[last_column] - longitude[first_column]) * meters_per_degree["longitude"]
                area = depth * width
                if area > best_area:
                    best_area = area
                    best = first_column, last_column, int(first_row), int(last_row)
    if best is None:
        raise ValueError("The IGN tile does not contain a complete Camaleño terrain cell")
    return best


def subdivide(axis, meters_per_degree, subdivisions):
    target_m = 30.0 / subdivisions
    meters = np.abs(np.diff(axis)) * meters_per_degree
    splits = np.maximum(1, np.floor(meters / target_m + .5).astype(int))
    return np.concatenate([np.linspace(a, b, split, endpoint=False)
                           for a, b, split in zip(axis, axis[1:], splits)]
                          + [axis[-1:]])


def sample_rectangle(tile, terrain, rectangle, subdivisions):
    first_column, last_column, first_row, last_row = rectangle
    scale = terrain["meters_per_degree"]
    longitude = np.array(terrain["longitude_samples"][first_column:last_column + 1])
    latitude = np.array(terrain["latitude_samples"][first_row:last_row + 1])
    fine_longitude = subdivide(longitude, scale["longitude"], subdivisions)
    fine_latitude = subdivide(latitude, scale["latitude"], subdivisions)
    east, north = projected_axes(tile, fine_longitude, fine_latitude)
    heights = bilinear(tile.read(1, masked=True), tile.transform, east, north)
    return fine_longitude, fine_latitude, heights


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--source", type=Path, default=SOURCE, help="Local copy of the pinned IGN WCS GeoTIFF")
    parser.add_argument("--output", type=Path, default=OUTPUT, help="Destination patch JSON")
    parser.add_argument("--subdivisions", choices=(3, 6), type=int, default=3,
                        help="Number of intervals per nominal 30 m cell")
    options = parser.parse_args()
    base = BASE_TERRAIN.read_bytes()
    digest = hashlib.sha1(base).hexdigest()
    if digest != BASE_SHA1:
        raise ValueError("Camaleño base terrain changed. Recheck ridge registration before resampling.")
    terrain = json.loads(base)
    with load_source(options.source) as tile:
        check_raster(tile)
        rectangle = largest_rectangle(tile, np.asarray(terrain["longitude_samples"]),
                                      np.asarray(terrain["latitude_samples"]), terrain["meters_per_degree"])
        _, _, heights = sample_rectangle(tile, terrain, rectangle, options.subdivisions)

    first_column, last_column, first_row, last_row = rectangle
    result = {
        "schema_version": 1,
        "base_terrain_sha1": digest,
        "first_column": first_column,
        "last_column": last_column,
        "first_row": first_row,
        "last_row": last_row,
        "subdivisions": options.subdivisions,
        "heights_m": np.round(heights, 3).ravel().tolist(),
    }
    write_text_atomically(options.output, json.dumps(result, separators=(",", ":"), allow_nan=False) + "\n")
    print(f"{options.output} contains {heights.shape[1]} by {heights.shape[0]} height samples")


if __name__ == "__main__":
    main()
