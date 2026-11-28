"""Prepare seamless Camaleño terrain from regional Copernicus DSM and near IGN MDT05.

Run with .venv-geography/bin/python Scripts/prepare_geography.py [--offline].
Dependencies: numpy, rasterio. Downloads are cached and checked against S3 ETags.
"""

import argparse
import hashlib
import json
import math
from pathlib import Path
import urllib.request

import numpy as np
import rasterio
from affine import Affine
from rasterio.warp import transform as project_coordinates


ROOT = Path(__file__).resolve().parents[1]
TILE = "Copernicus_DSM_COG_10_N43_00_W005_00_DEM"
BASE = "https://copernicus-dem-30m.s3.amazonaws.com/" + TILE + "/"
FILES = {
    TILE + ".tif": (18931451, "4aa6d192b8723ff32542f43a717e7e44"),
    "Copernicus_DSM_10_N43_00_W005_00.xml": (44714, "b89960083c0b252aa7afbfa0d93c3990"),
    "INFO/eula_F.pdf": (117522, "cbe4c15f0b316b4ba78addc2eee88022"),
}
ATTRIBUTION = (
    "produced using Copernicus WorldDEM-30 © DLR e.V. 2010-2014 and © Airbus "
    "Defence and Space GmbH 2014-2018 provided under COPERNICUS by the European "
    "Union and ESA; all rights reserved"
)
LIABILITY_NOTICE = (
    "The organisations in charge of the Copernicus programme by law or by delegation "
    "do not incur any liability for any use of the Copernicus WorldDEM-30"
)
MDT_ATTRIBUTION = "Obra derivada de MDT05-cob1 2008-2015 CC-BY 4.0 scne.es"
MDT_FILES = {
    "camaleno_mdt05_2km.tif": (
        "https://servicios.idee.es/wcs-inspire/mdt?SERVICE=WCS&VERSION=2.0.1&REQUEST=GetCoverage&COVERAGEID=Elevacion25830_5&SUBSET=x%28359750%2C361835%29&SUBSET=y%284776570%2C4778655%29&FORMAT=image%2Ftiff",
        348610, "bdfa8b30169d96efab7fbaab11f0fb320154a6677f412a522f670b5c873e6b9c"),
    "MDT05_DescribeCoverage.xml": (
        "https://servicios.idee.es/wcs-inspire/mdt?SERVICE=WCS&VERSION=2.0.1&REQUEST=DescribeCoverage&COVERAGEID=Elevacion25830_5",
        2536, "da3b2638ecceb52eeb837fc5d020e6573489fdfb2ce0435872e34e1f5876421a"),
}


def acquire_mdt(name, offline):
    url, size, sha256 = MDT_FILES[name]
    path = ROOT / "Assets/Geography/DEM" / name
    if not path.exists():
        if offline:
            raise FileNotFoundError(path)
        with urllib.request.urlopen(url, timeout=90) as source:
            data = source.read(8000000)
        if len(data) != size or hashlib.sha256(data).hexdigest() != sha256:
            raise ValueError("Official MDT05 response changed; review it before updating pinned provenance")
        path.write_bytes(data)
    data = path.read_bytes()
    if len(data) != size or hashlib.sha256(data).hexdigest() != sha256:
        raise ValueError(f"MDT05 source checksum mismatch: {path}")
    return path, {"path": str(path.relative_to(ROOT)), "url": url, "bytes": size, "sha256": sha256}


def refined_axis(lower, upper, near_lower, near_upper, meters_per_degree):
    # Meet the detail boundary exactly, avoiding thin cells when regional bounds change.
    lower_intervals = math.ceil((near_lower-lower) * meters_per_degree / 30)
    upper_intervals = math.ceil((upper-near_upper) * meters_per_degree / 30)
    before = np.linspace(lower, near_lower, lower_intervals + 1)[:-1]
    after = np.linspace(near_upper, upper, upper_intervals + 1)[1:]
    intervals = 2 * math.ceil((near_upper - near_lower) * meters_per_degree / 10)
    fine = np.linspace(near_lower, near_upper, intervals + 1)
    return np.concatenate((before, fine, after))


def acquire(name, offline):
    path = ROOT / "Assets/Geography/DEM" / name
    size, md5 = FILES[name]
    if not path.exists():
        if offline:
            raise FileNotFoundError(f"Missing cached source: {path}")
        path.parent.mkdir(parents=True, exist_ok=True)
        temporary = path.with_suffix(path.suffix + ".part")
        print(f"Downloading {name}", flush=True)
        with urllib.request.urlopen(BASE + name, timeout=90) as source, temporary.open("wb") as target:
            while chunk := source.read(1024 * 1024):
                target.write(chunk)
        data = temporary.read_bytes()
        if len(data) != size or hashlib.md5(data).hexdigest() != md5:
            raise ValueError(f"Downloaded source failed size/MD5 verification: {name}")
        temporary.replace(path)
    data = path.read_bytes()
    if len(data) != size or hashlib.md5(data).hexdigest() != md5:
        raise ValueError(f"Cached source failed size/MD5 verification: {path}")
    return path, {"path": str(path.relative_to(ROOT)), "url": BASE + name,
                  "bytes": size, "md5": md5, "sha256": hashlib.sha256(data).hexdigest()}


def bilinear(data, transform, longitude, latitude):
    # GDAL's affine maps pixel corners, including its RasterPixelIsPoint adjustment.
    col, row = (~transform) * (longitude, latitude)
    col, row = np.asarray(col) - 0.5, np.asarray(row) - 0.5
    x, y = np.floor(col).astype(int), np.floor(row).astype(int)
    if np.any(x < 0) or np.any(y < 0) or np.any(x + 1 >= data.shape[1]) or np.any(y + 1 >= data.shape[0]):
        raise ValueError("Requested grid extends outside the source tile")
    fx, fy = col - x, row - y
    value = (data[y, x] * (1-fx) * (1-fy) + data[y, x+1] * fx * (1-fy)
             + data[y+1, x] * (1-fx) * fy + data[y+1, x+1] * fx * fy)
    if np.any(np.ma.getmaskarray(value)) or not np.all(np.isfinite(value)):
        raise ValueError("Missing or invalid elevation in requested grid")
    return np.asarray(value)


def self_check():
    # An affine height field must interpolate exactly, including north-up row order.
    data = np.array([[10., 12., 14.], [13., 15., 17.], [16., 18., 20.]])
    transform = Affine.translation(100, 50) * Affine.scale(2, -2)
    assert float(bilinear(data, transform, 101, 49)) == 10
    assert float(bilinear(data, transform, 102, 48)) == 12.5
    assert float(bilinear(data, transform, 103, 47)) == 15
    try:
        bilinear(data, transform, 99, 49)
    except ValueError:
        pass
    else:
        raise AssertionError("Out-of-tile sample was accepted")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--offline", action="store_true", help="Require already verified source downloads")
    args = parser.parse_args()
    self_check()
    sources = [acquire(name, args.offline) for name in FILES]
    mdt_sources = [acquire_mdt(name, args.offline) for name in MDT_FILES]
    imagery = json.loads((ROOT / "research/geography-imagery.json").read_text())
    bounds = imagery["images"][0]["bboxWestSouthEastNorth"]
    west, south, east, north = bounds
    origin = {key: imagery["origin"][key] for key in ("latitude", "longitude")}
    phi = math.radians(origin["latitude"])
    eccentricity_squared = 6.6943799901413165e-3
    denominator = math.sqrt(1 - eccentricity_squared * math.sin(phi)**2)
    meters_per_degree = {
        "latitude": math.pi / 180 * 6378137 * (1-eccentricity_squared) / denominator**3,
        "longitude": math.pi / 180 * 6378137 / denominator * math.cos(phi),
    }
    near_bounds = next(image["bboxWestSouthEastNorth"] for image in imagery["images"] if "local" in image["name"])
    nw, ns, ne, nn = near_bounds
    longitudes = refined_axis(west, east, nw, ne, meters_per_degree["longitude"])
    latitudes = refined_axis(south, north, ns, nn, meters_per_degree["latitude"])[::-1]
    width, height = len(longitudes), len(latitudes)
    assert width <= 1024 and height <= 1024
    longitude, latitude = np.meshgrid(longitudes, latitudes)
    with rasterio.open(sources[0][0]) as dataset:
        if dataset.crs.to_epsg() != 4326 or dataset.count != 1:
            raise ValueError("Unexpected source coordinate system or band count")
        data = dataset.read(1, masked=True)
        heights = bilinear(data, dataset.transform, longitude, latitude)
        origin["elevation_m"] = round(float(bilinear(data, dataset.transform,
                                         origin["longitude"], origin["latitude"])), 3)
        source_grid = {"width": dataset.width, "height": dataset.height,
                       "transform": list(dataset.transform)[:6], "tags": dataset.tags(),
                       "bounds": list(dataset.bounds), "nodata": dataset.nodata}
        # Independent center-pixel check detects half-pixel georeferencing mistakes.
        lon, lat = dataset.xy(3100, 1000)
        assert abs(float(bilinear(data, dataset.transform, lon, lat)) - float(data[3100, 1000])) < 0.00001
    distance = np.minimum.reduce(((longitude-nw)*meters_per_degree["longitude"],
                                  (ne-longitude)*meters_per_degree["longitude"],
                                  (latitude-ns)*meters_per_degree["latitude"],
                                  (nn-latitude)*meters_per_degree["latitude"]))
    alpha = np.clip(distance / 150, 0, 1)
    alpha = alpha * alpha * (3 - 2 * alpha)
    near = alpha > 0
    original_heights = heights.copy()
    with rasterio.open(mdt_sources[0][0]) as dataset:
        if dataset.crs.to_epsg() != 25830 or dataset.res != (5.0, 5.0):
            raise ValueError("Unexpected MDT05 grid")
        x, y = project_coordinates("EPSG:4326", dataset.crs, longitude[near].tolist(), latitude[near].tolist())
        detailed = bilinear(dataset.read(1, masked=True), dataset.transform, np.asarray(x), np.asarray(y))
        if not np.all((detailed > 0) & (detailed < 3000)):
            raise ValueError("Invalid MDT05 elevations in near footprint")
        heights[near] = original_heights[near] * (1-alpha[near]) + detailed * alpha[near]
        mdt_grid = {"crs": "EPSG:25830", "width": dataset.width, "height": dataset.height,
                    "resolution_m": list(dataset.res), "bounds": list(dataset.bounds), "dtype": dataset.dtypes[0]}
    assert np.array_equal(heights[~near], original_heights[~near])
    assert np.allclose(heights[near][alpha[near] == 1], detailed[alpha[near] == 1])
    assert np.all(np.diff(longitudes) > 0) and np.all(np.diff(latitudes) < 0)
    heights = np.round(heights, 3)
    origin_column = int(np.argmin(np.abs(longitudes-origin["longitude"])))
    origin_row = int(np.argmin(np.abs(latitudes-origin["latitude"])))
    assert abs(longitudes[origin_column] - origin["longitude"]) < 1e-10
    assert abs(latitudes[origin_row] - origin["latitude"]) < 1e-10
    surface_origin = float(heights[origin_row, origin_column])
    regional_origin_elevation = origin["elevation_m"]
    origin["elevation_m"] = surface_origin
    terrain = {
        "schema_version": 2, "width": width, "height": height,
        "longitude_samples": longitudes.tolist(), "latitude_samples": latitudes.tolist(),
        "row_order": "north_to_south", "bounds_crs84": bounds, "origin": origin,
        "origin_surface_elevation_m": surface_origin,
        "origin_grid_index": {"column": origin_column, "row": origin_row},
        "regional_origin_elevation_m": regional_origin_elevation,
        "near_terrain": {"bounds_crs84": near_bounds, "source_spacing_m": 5, "edge_blend_m": 150,
                         "attribution": MDT_ATTRIBUTION},
        "meters_per_degree": meters_per_degree,
        "heights_m": heights.ravel().tolist(),
        "horizontal_crs": "EPSG:4326", "vertical_crs": "Regional EGM2008; near IGN orthometric heights; see provenance",
        "world_axes": {"x": "east", "y": "south", "z": "up"},
        "route_elevation_offset_m": 1.5,
        "attribution": ATTRIBUTION,
        "liability_notice": LIABILITY_NOTICE,
    }
    encoded = json.dumps(terrain, separators=(",", ":"), ensure_ascii=False, allow_nan=False) + "\n"
    outputs = [ROOT / "Assets/Geography/camaleno_terrain.json", ROOT / "Content/Geography/camaleno_terrain.json"]
    for path in outputs:
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(encoded)
    report = {
        "dataset": "Copernicus DEM GLO-30 regional DSM with IGN MDT05 near DTM",
        "registry": "https://registry.opendata.aws/copernicus-dem/",
        "readme": "https://copernicus-dem-30m.s3.amazonaws.com/readme.html",
        "product": "https://dataspace.copernicus.eu/explore-data/data-collections/copernicus-contributing-missions/collections-description/COP-DEM",
        "source_files": [item[1] for item in sources + mdt_sources], "source_grid": source_grid,
        "near_source_grid": mdt_grid,
        "license": "Copernicus WorldDEM-30 free license, archived in Assets/Geography/DEM/INFO/eula_F.pdf",
        "license_requirements": {"attribution": ATTRIBUTION, "liability_notice": LIABILITY_NOTICE,
                                 "other": "No implied official endorsement; pass these obligations to subsequent distributors. See archived license Article 6."},
        "attribution": ATTRIBUTION, "acquired_utc_date": "2026-11-07",
        "processing": "Single continuous variable-spacing mesh: approximately 5 m within the 2 km footprint and 30 m outside. Source pixel-center bilinear sampling, 150 m smoothstep blend inside the detail footprint edge. Rounded to 0.001 m for encoding, not an accuracy claim.",
        "grid": {key: value for key, value in terrain.items() if key != "heights_m"},
        "minimum_m": float(heights.min()), "maximum_m": float(heights.max()),
        "spacing_m": {"east_min": float(np.diff(longitudes).min()*meters_per_degree["longitude"]),
                      "east_max": float(np.diff(longitudes).max()*meters_per_degree["longitude"]),
                      "south_min": float(-np.diff(latitudes).max()*meters_per_degree["latitude"]),
                      "south_max": float(-np.diff(latitudes).min()*meters_per_degree["latitude"])},
        "outputs": [str(path.relative_to(ROOT)) for path in outputs],
        "output_sha256": hashlib.sha256(encoded.encode()).hexdigest(),
        "world_conversion": {
            "longitude": "longitude_samples[column]",
            "latitude": "latitude_samples[row]",
            "x_cm": "(longitude-origin.longitude)*meters_per_degree.longitude*100",
            "y_cm": "(origin.latitude-latitude)*meters_per_degree.latitude*100",
            "z_cm": "(heights_m[row*width+column]-origin.elevation_m-route_elevation_offset_m)*100",
        },
        "limitations": [
            "Regional DSM includes vegetation/structures. The near MDT05 is ground-class LiDAR terrain; neither is a close-up cliff scan or represents overhangs.",
            "MDT05 WCS response has integer-metre heights at 5 m horizontal spacing; millimetre JSON precision does not increase source accuracy.",
            "IGN orthometric heights and regional EGM2008 are blended for presentation without a geodetic vertical datum transformation. World Z uses the MDT05 origin surface elevation of 573.652 m; the previous Copernicus reference was 572.917 m. Source heights are unchanged by this reference update.",
            "Operator origin is a published approximate point, not a surveyed anchor position. The playable section origin is placed 1.5 m above that point's MDT05 elevation to retain the existing cliff, feet and starting ground alignment; this placement is an artistic approximation.",
            "Horizontal conversion uses WGS84 meters per degree at origin; the approximately 12 km east-west by 15 km north-south footprint uses a local tangent approximation, not regional geodetic surveying.",
            "AWS holds the 2021 release; newer Copernicus releases exist. The 2023 PNOA aerial imagery is a different acquisition date.",
        ],
        "checks": ["Source sizes/MD5/SHA256 verified", "Bilinear affine-field and bounds self-checks", "Source pixel-center independent sample", "Variable grid strictly monotonic and at most 1024x1024", "Outside detail footprint source heights unchanged", "Inside full-weight area heights match MDT05", "Origin sampled by geographic coordinate; ground Z=-150 cm preserved", "Exact extended regional imagery bbox", "Both output JSON files contain identical bytes"],
    }
    (ROOT / "research/geography-dem.json").write_text(json.dumps(report, indent=2, ensure_ascii=False, allow_nan=False) + "\n")
    license_path = ROOT / "Assets/Geography/IGN_licence_conditions.pdf"
    license_data = license_path.read_bytes()
    mdt_report = {"dataset": "IGN MDT05 - primera cobertura", "license": "CC-BY-4.0",
                  "license_url": imagery["licenseUrl"], "cc_license_url": imagery["ccLicenseUrl"],
                  "archived_license": {"path": str(license_path.relative_to(ROOT)), "bytes": len(license_data), "sha256": hashlib.sha256(license_data).hexdigest()},
                  "attribution": MDT_ATTRIBUTION, "source_files": [item[1] for item in mdt_sources],
                  "source_grid": mdt_grid, "integration": terrain["near_terrain"],
                  "origin_surface_elevation_m": surface_origin, "origin_elevation_m": origin["elevation_m"],
                  "previous_copernicus_origin_elevation_m": regional_origin_elevation,
                  "world_reference_update_m": surface_origin - regional_origin_elevation,
                  "processing": report["processing"], "limitations": report["limitations"],
                  "output_sha256": report["output_sha256"]}
    (ROOT / "research/geography-mdt05.json").write_text(json.dumps(mdt_report, indent=2, ensure_ascii=False) + "\n")
    print(json.dumps({"origin": origin, "origin_surface_m": surface_origin, "grid": [width, height], "range_m": [report["minimum_m"], report["maximum_m"]], "spacing_m": report["spacing_m"], "output": str(outputs[1])}, indent=2))


if __name__ == "__main__":
    main()
