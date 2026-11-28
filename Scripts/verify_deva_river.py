"""Check the exact portable C++ river mesh against the shipped terrain triangles.

Run with .venv-geography/bin/python Scripts/verify_deva_river.py.
"""

from hashlib import sha1, sha256
from pathlib import Path
from tempfile import TemporaryDirectory
import json
import subprocess

import numpy as np

from prepare_deva import AUDIT, CONTROLS, OUTPUT, ROOT, look_back, read, reference_rows
from prepare_socueva import sample_surface
from prepare_vegetation import write_text_atomically


def mesh_from_cpp(rows):
    values = [[*row["center_xy_cm"], row["z_cm"], *row["edges_xy_cm"][0], *row["edges_xy_cm"][1],
               row["distance_upstream_cm"]] for row in rows]
    fixture = str(len(values)) + "\n" + "\n".join(" ".join(map(str, row)) for row in values) + "\n"
    with TemporaryDirectory(dir=AUDIT, prefix="river-audit-") as work:
        cli = str(Path(work) / "deva-mesh")
        subprocess.run(["clang++", "-std=c++20", "-O2", "-Wall", "-Wextra", "-Werror", "-pedantic",
                        "-I", str(ROOT / "Source/ViaFerrata/Public"),
                        str(ROOT / "Tests/penarruscos_river_mesh_audit.cpp"), "-o", cli], check=True)
        result = subprocess.run([cli], input=fixture, capture_output=True, text=True, check=True)
    header, *lines = result.stdout.splitlines()
    vertices, triangles = map(int, header.split())
    data = np.asarray([tuple(map(float, line.split())) for line in lines[:vertices]])
    indices = np.asarray([tuple(map(int, line.split())) for line in lines[vertices:]])
    assert indices.shape == (triangles, 3)
    return data, indices


def main():
    terrain_file = OUTPUT / "penarruscos_terrain.json"
    channel_file = OUTPUT / "penarruscos_deva.json"
    terrain_bytes, channel_bytes = terrain_file.read_bytes(), channel_file.read_bytes()
    controls, terrain, channel = read(CONTROLS), json.loads(terrain_bytes), json.loads(channel_bytes)
    terrain_sha256, terrain_sha1 = sha256(terrain_bytes).hexdigest(), sha1(terrain_bytes).hexdigest()
    assert terrain_sha256 == channel["terrain_sha256"] == controls["output_sha256"][terrain_file.name]
    assert terrain_sha1 == channel["terrain_sha1"]
    assert sha256(channel_bytes).hexdigest() == controls["output_sha256"][channel_file.name]
    AUDIT.mkdir(parents=True, exist_ok=True)
    rows = channel["rows"]
    data, indices = mesh_from_cpp(rows)
    _, _, ground = sample_surface(terrain)
    points = data[:, :3] * .01
    extent = points[indices]
    datum = terrain["origin"]["elevation_m"]
    weights = np.array([(u / 8, v / 8, (8 - u - v) / 8) for u in range(9) for v in range(9 - u)])
    probes = weights[None] @ extent
    depth = datum + probes[:, :, 2] - ground(probes[:, :, 0], probes[:, :, 1])
    assert depth.min() > 0

    stream = data.reshape(len(rows), -1, data.shape[1])
    phase = stream[:, 0, 4]
    station = np.array([row["distance_upstream_cm"] for row in rows]) * .01
    speed_axis = (1.48 / 1.5) * np.diff(station) / -np.diff(phase)
    assert np.all(np.diff(phase) < 0) and speed_axis.min() >= .6599 and speed_axis.max() <= 1.6501
    assert np.all(stream[:, 0, 5] > stream[:, stream.shape[1] // 2, 5])
    assert np.all(stream[:, -1, 5] > stream[:, stream.shape[1] // 2, 5])

    sights = look_back(reference_rows(rows), ground, controls["lookout_section_m"], datum)
    margins = {label: item["min_ground_clearance_m"] for label, item in sights.items()}
    assert min(margins[name] for name in ("El Milar bend", "At the village", "Upper village")) > .9

    result = {
        "terrain_sha256": terrain_sha256,
        "terrain_sha1": terrain_sha1,
        "compiled_portable_mesh_vertices": int(data.shape[0]),
        "compiled_portable_mesh_triangles": int(indices.shape[0]),
        "ground_probes": int(depth.size),
        "minimum_clearance_cm": round(float(depth.min()) * 100, 4),
        "nominal_flow_speed_range_mps": np.round([speed_axis.min(), speed_axis.max()], 4).tolist(),
        "triangle_winding": "positive in Unreal's front-facing convention",
        "lookout_section_m": controls["lookout_section_m"],
        "lookout_clearance_m": margins,
    }
    text = json.dumps(result, ensure_ascii=False, indent=2) + "\n"
    write_text_atomically(AUDIT / "deva-native-mesh-audit.json", text)
    print(text, end="")


if __name__ == "__main__":
    main()
