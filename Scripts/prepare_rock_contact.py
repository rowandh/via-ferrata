"""Keep the original scan triangles around Camaleño's natural handholds.

Run with .venv-geography/bin/python. Triangles use the original FBX axes and
centimetres so the game can apply the imported cliff's transform at runtime.
"""

import struct
from tempfile import NamedTemporaryFile

import numpy as np

from prepare_cliff_transition import RAW, ROOT, read_fbx_arrays, to_section


# The patches cover both gloves on natural holds 8, 11, 12, 13, 16, and 22.
PATCH_CENTERS = [(47, 491), (-18, 616), (-71, 609), (-126, 590), (-184, 733), (-121, 1183)]


def main():
    mesh = read_fbx_arrays(RAW)
    vertices = mesh["Vertices"].reshape(-1, 3)
    encoded = mesh["PolygonVertexIndex"].reshape(-1, 3)
    triangles = np.where(encoded < 0, -encoded - 1, encoded)
    section = to_section(vertices)
    patches = []
    for start in range(0, len(triangles), 100_000):
        indices = triangles[start:start + 100_000]
        yz = section[indices][:, :, 1:]
        lower, upper = yz.min(axis=1), yz.max(axis=1)
        keep = np.zeros(len(indices), dtype=bool)
        for y, z in PATCH_CENTERS:
            keep |= (lower <= [y + 36, z + 19]).all(axis=1) & (upper >= [y - 36, z - 33]).all(axis=1)
        patches.append(indices[keep])

    triangles = vertices[np.concatenate(patches)].astype("<f4")
    output = ROOT / "Content/Geography/camaleno_hand_rock.bin"
    with NamedTemporaryFile(dir=output.parent, prefix=output.name + ".", delete=False) as temporary:
        generated = output.parent / temporary.name
        temporary.write(struct.pack("<4sI", b"VFR1", len(triangles)))
        temporary.write(triangles.tobytes())
    generated.replace(output)
    print(f"{len(triangles)} scan triangles written to {output}")


if __name__ == "__main__":
    main()
