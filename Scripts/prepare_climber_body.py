#!/usr/bin/env python3
"""Prepare locally sourced CC0 climbing clothes as a textured GLB.

Run with the project geography environment, which already supplies NumPy.
The verified donor is read-only. Derived art stays under Assets/Generated.
"""

from collections import defaultdict
from copy import deepcopy
import hashlib
import heapq
import json
from pathlib import Path
import struct

import numpy as np


ROOT = Path(__file__).resolve().parents[1]
DONOR = ROOT / "Assets/Source/torso_donor/daniel-man.glb"
OUT = ROOT / "Assets/Generated/ClimberBody"
DONOR_SHA256 = "3e68ffc55382bd01e8a3ae52c3f22cdbd24d68e3e72ce6a21a5233903992d230"
WAIST_SEED_TOP_M = 1.292
ARMHOLE_WEIGHT = 2.0
WELD_SCALE = 100_000
WAIST_HEIGHT_M = 0.968
SHOULDER_HEIGHT_M = 1.385


def open_donor():
    source = DONOR.read_bytes()
    assert hashlib.sha256(source).hexdigest() == DONOR_SHA256
    assert struct.unpack_from("<4sII", source) == (b"glTF", 2, len(source))
    json_size, kind = struct.unpack_from("<I4s", source, 12)
    assert kind == b"JSON"
    document = json.loads(source[20 : 20 + json_size])
    binary_size, kind = struct.unpack_from("<I4s", source, 20 + json_size)
    assert kind == b"BIN\x00" and len(source) == 28 + json_size + binary_size
    return document, memoryview(source)[28 + json_size :]


def blob(document, binary, index):
    view = document["bufferViews"][index]
    assert view["buffer"] == 0
    start = view.get("byteOffset", 0)
    return binary[start : start + view["byteLength"]]


def read_accessor(document, binary, index):
    accessor = document["accessors"][index]
    view = document["bufferViews"][accessor["bufferView"]]
    dtype = np.dtype({5123: "<u2", 5125: "<u4", 5126: "<f4"}[accessor["componentType"]])
    width = {"SCALAR": 1, "VEC2": 2, "VEC3": 3}[accessor["type"]]
    assert "sparse" not in accessor and not accessor.get("normalized", False)
    return np.ndarray(
        (accessor["count"], width),
        dtype=dtype,
        buffer=blob(document, binary, accessor["bufferView"]),
        offset=accessor.get("byteOffset", 0),
        strides=(view.get("byteStride", width * dtype.itemsize), dtype.itemsize),
    )


def weld(points):
    _, first, inverse = np.unique(
        np.rint(points * WELD_SCALE).astype(np.int64),
        axis=0,
        return_index=True,
        return_inverse=True,
    )
    return points[first], inverse


def undirected_edges(faces, counts=False):
    edges = np.sort(np.concatenate((faces[:, [0, 1]], faces[:, [1, 2]], faces[:, [2, 0]])), axis=1)
    return np.unique(edges, axis=0, return_counts=counts)


def connect(vertices, edges):
    parent = np.arange(vertices)

    def root(vertex):
        while parent[vertex] != vertex:
            parent[vertex] = parent[parent[vertex]]
            vertex = parent[vertex]
        return vertex

    for a, b in edges:
        root_a, root_b = root(a), root(b)
        if root_a != root_b:
            parent[max(root_a, root_b)] = min(root_a, root_b)
    return np.array([root(i) for i in range(vertices)])


def distances(points, edges, seeds):
    graph = defaultdict(list)
    length = np.linalg.norm(points[edges[:, 0]] - points[edges[:, 1]], axis=1)
    for (a, b), gap in zip(edges, length):
        graph[a].append((b, gap))
        graph[b].append((a, gap))
    frontier = [(0.0, int(vertex)) for vertex in sorted(seeds)]
    heapq.heapify(frontier)
    distance = np.full(len(points), np.inf)
    distance[seeds] = 0
    while frontier:
        step, a = heapq.heappop(frontier)
        if step > distance[a]:
            continue
        for b, gap in graph[a]:
            candidate = step + gap
            if candidate < distance[b]:
                distance[b] = candidate
                heapq.heappush(frontier, (candidate, int(b)))
    return distance


def trim_sleeves(attributes, faces, welded, inverse):
    # Below this height the welded jacket separates into chest and two sleeves.
    # Seed each section before cutting near the natural armholes.
    topology = inverse[faces]
    edges = undirected_edges(topology)
    vertices = np.unique(topology)
    low = welded[:, 1] < WAIST_SEED_TOP_M
    low_vertices = vertices[low[vertices]]
    low_labels = connect(len(welded), edges[low[edges].all(axis=1)])
    lower_pieces = [low_vertices[low_labels[low_vertices] == label] for label in np.unique(low_labels[low_vertices])]
    if len(lower_pieces) != 3:
        raise ValueError('Donor jacket must have a waist and two sleeves at the trim height')
    waist = max(lower_pieces, key=len)
    sleeves = [piece for piece in lower_pieces if piece is not waist]
    assert np.prod([welded[piece, 0].mean() for piece in sleeves]) < 0
    assert all(1000 < len(piece) < 1150 for piece in sleeves)

    center = -0.011 - (welded[vertices, 1] - 1.24) * 0.04
    central = vertices[np.abs(welded[vertices, 0] - center) < 0.145]
    remove = np.concatenate(sleeves)
    keep = np.setdiff1d(np.union1d(central, waist), remove)
    near_torso = distances(welded, edges, keep)
    near_sleeve = distances(welded, edges, remove)
    signed = np.zeros(len(welded))
    signed[vertices] = near_sleeve[vertices] - ARMHOLE_WEIGHT * near_torso[vertices]
    assert np.all(signed[waist] > 0) and np.all(signed[remove] < 0)
    signed = signed[inverse]

    # Interpolate every geometric cut in the original UV chart. Original
    # triangles wholly inside the retained area retain their source samples.
    out = []
    for face in faces:
        polygon = []
        for a, b in zip(face, np.roll(face, -1)):
            sa, sb = signed[a], signed[b]
            if sa >= 0:
                polygon.append(attributes[a])
            if sa * sb < 0:
                weight = sa / (sa - sb)
                polygon.append(attributes[a] * (1 - weight) + attributes[b] * weight)
        for index in range(1, len(polygon) - 1):
            out.append([polygon[0], polygon[index], polygon[index + 1]])
    return np.asarray(out, dtype=np.float64)


def garment_triangles(document, binary, node_name):
    node = next(node for node in document["nodes"] if node["name"] == node_name)
    primitive, = document["meshes"][node["mesh"]]["primitives"]
    samples = np.column_stack([
        read_accessor(document, binary, primitive["attributes"][semantic])
        for semantic in ("POSITION", "TEXCOORD_0", "NORMAL")
    ]).astype(np.float64)
    faces = read_accessor(document, binary, primitive["indices"]).reshape(-1, 3)
    return samples, faces, primitive["material"]


def crop_height(triangles, height, sign):
    clipped = []
    for triangle in triangles:
        edge = []
        for a, b in zip(triangle, np.roll(triangle, -1, axis=0)):
            da, db = sign * (a[1] - height), sign * (b[1] - height)
            if da >= 0:
                edge.append(a)
            if da * db < 0:
                edge.append((a * db - b * da) / (db - da))
        clipped.extend((edge[0], edge[i], edge[i + 1]) for i in range(1, len(edge) - 1))
    return np.asarray(clipped)


def lining_triangles():
    # Closed softshell underneath the jacket opening and the cropped collar.
    # Ring centres and radii are measured relative to the body waist in metres.
    contours = [
        (-.041, .166, .007, .119),
        (-.028, .174, .007, .132),
        (.009, .174, .004, .135),
        (.079, .169, .012, .135),
        (.167, .181, .007, .140),
        (.248, .186, .004, .143),
        (.336, .194, -.002, .143),
        (.390, .191, -.007, .134),
        (.421, .157, -.012, .112),
        (.439, .093, -.014, .075),
    ]
    sides = 32
    angles = np.arange(sides) * (2 * np.pi / sides)
    points = np.vstack([
        np.column_stack((np.cos(angles) * half_width, np.full(sides, z), centre + np.sin(angles) * radius))
        for z, half_width, centre, radius in contours
    ] + [np.array([[0, contours[0][0], contours[0][2]], [0, .444, contours[-1][2]]])])
    faces = []
    for row in range(len(contours) - 1):
        for i in range(sides):
            a, b = row * sides + i, row * sides + (i + 1) % sides
            faces.extend(((a, a + sides, b + sides), (a, b + sides, b)))
    top = (len(contours) - 1) * sides
    for i in range(sides):
        next_side = (i + 1) % sides
        faces.extend(((len(points) - 2, i, next_side), (len(points) - 1, top + next_side, top + i)))
    faces = np.asarray(faces)
    _, uses = undirected_edges(faces, counts=True)
    assert np.all(uses == 2)
    samples = points[faces]
    face_normals = np.cross(samples[:, 1] - samples[:, 0], samples[:, 2] - samples[:, 0])
    normals = np.zeros_like(points)
    for corner in range(3):
        np.add.at(normals, faces[:, corner], face_normals)
    normals /= np.linalg.norm(normals, axis=1, keepdims=True)
    x, y, z = points.T
    # Same unpatterned jacket swatch as the donor yoke, from the back panel.
    uv = np.column_stack((.128 + .22 * x, .375 + .14 * z + .05 * y))
    return np.column_stack((points, uv, normals))[faces]


def recenter(triangles):
    result = triangles.copy()
    result[:, :, :3] -= np.array([-.0149, WAIST_HEIGHT_M, .0153])
    return result


def encode_body(document, binary, pieces):
    data = bytearray()
    views, accessors, materials, textures, images, samplers = [], [], [], [], [], []

    def view(bytes_to_add, target=None):
        data.extend(b"\0" * (-len(data) % 4))
        item = {"buffer": 0, "byteOffset": len(data), "byteLength": len(bytes_to_add)}
        if target:
            item["target"] = target
        views.append(item)
        data.extend(bytes_to_add)
        return len(views) - 1

    def accessor(array, kind, component, target, position=False):
        value = dict(bufferView=view(np.ascontiguousarray(array).tobytes(), target),
                     componentType=component, count=len(array), type=kind)
        if position:
            value.update(min=array.min(axis=0).tolist(), max=array.max(axis=0).tolist())
        accessors.append(value)
        return len(accessors) - 1

    def add_material(source_index, name, tint):
        material = deepcopy(document["materials"][source_index])
        material["name"] = name
        pbr = material["pbrMetallicRoughness"]
        pbr["baseColorFactor"] = [*tint, 1.0]
        pbr["roughnessFactor"] = .88
        for slot in (pbr["baseColorTexture"], material["normalTexture"]):
            source_texture = document["textures"][slot["index"]]
            source_image = document["images"][source_texture["source"]]
            image = {**source_image, "bufferView": view(blob(document, binary, source_image["bufferView"]))}
            images.append(image)
            texture = {"source": len(images) - 1}
            if "sampler" in source_texture:
                samplers.append(document["samplers"][source_texture["sampler"]])
                texture["sampler"] = len(samplers) - 1
            textures.append(texture)
            slot["index"] = len(textures) - 1
        materials.append(material)

    primitives = []
    for triangles, source, name, tint in pieces:
        flat = triangles.reshape(-1, 8).astype("<f4")
        vertices, indices = np.unique(flat, axis=0, return_inverse=True)
        positions, uv, normals = vertices[:, :3], vertices[:, 3:5], vertices[:, 5:].copy()
        normals /= np.linalg.norm(normals, axis=1, keepdims=True)
        assert len(vertices) < 65536 and np.isfinite(vertices).all()
        add_material(source, name, tint)
        primitives.append({
            "attributes": {
                "POSITION": accessor(positions, "VEC3", 5126, 34962, True),
                "NORMAL": accessor(normals, "VEC3", 5126, 34962),
                "TEXCOORD_0": accessor(uv, "VEC2", 5126, 34962),
            },
            "indices": accessor(indices.astype("<u2"), "SCALAR", 5123, 34963),
            "material": len(materials) - 1,
        })
    data.extend(b"\0" * (-len(data) % 4))
    document = {
        "asset": {
            "version": "2.0",
            "generator": "Via Ferrata climber clothes",
            "copyright": "Innerscene Daniel donor. CC0-1.0. Cropped jacket, trousers and boots.",
        },
        "scene": 0,
        "scenes": [{"nodes": [0]}],
        "nodes": [{"mesh": 0, "name": "ClimberBody"}],
        "meshes": [{"name": "ClimberBody", "primitives": primitives}],
        "materials": materials,
        "textures": textures,
        "images": images,
        "samplers": samplers,
        "accessors": accessors,
        "bufferViews": views,
        "buffers": [{"byteLength": len(data)}],
    }
    header = json.dumps(document, separators=(",", ":")).encode()
    header += b" " * (-len(header) % 4)
    return b"".join((
        struct.pack("<4sII", b"glTF", 2, 28 + len(header) + len(data)),
        struct.pack("<I4s", len(header), b"JSON"),
        header,
        struct.pack("<I4s", len(data), b"BIN\0"),
        data,
    ))


def main():
    document, binary = open_donor()
    attributes, faces, cloth_material = garment_triangles(document, binary, "man_body.male_casualsuit05")
    welded, inverse = weld(attributes[:, :3])
    welded_faces = inverse[faces]
    components = connect(len(welded), undirected_edges(welded_faces))
    labels = components[welded_faces[:, 0]]
    ids, sizes = np.unique(labels, return_counts=True)
    jacket_id, pants_id = ids[np.argsort(-sizes)[:2]]
    assert (sum(labels == jacket_id), sum(labels == pants_id)) == (12800, 6848)
    jacket = trim_sleeves(attributes, faces[labels == jacket_id], welded, inverse)
    jacket = crop_height(crop_height(jacket, SHOULDER_HEIGHT_M + .027, -1), .925, 1)
    jacket = recenter(jacket)
    lining = lining_triangles()
    # Preserve the donor trousers and shoes as one consistent lower-body fit.
    pants = recenter(crop_height(attributes[faces[labels == pants_id]], WAIST_HEIGHT_M + .014, -1))
    shoe_attributes, shoe_faces, boot_material = garment_triangles(document, binary, "man_body.shoes01")
    boots = recenter(shoe_attributes[shoe_faces])
    outfit = np.concatenate((jacket, lining, pants))

    OUT.mkdir(parents=True, exist_ok=True)
    asset = OUT / "ClimberBody.glb"
    asset.write_bytes(encode_body(document, binary, [
        (outfit, cloth_material, "Climber Cloth", (.74, .77, .73)),
        (boots, boot_material, "Climber Boots", (.75, .73, .69)),
    ]))
    points = np.concatenate((outfit, boots))[:, :, :3].reshape(-1, 3)
    result = {
        "asset": asset.name,
        "sha256": hashlib.sha256(asset.read_bytes()).hexdigest(),
        "source_sha256": DONOR_SHA256,
        "license": "CC0-1.0",
        "waist_source_height_m": WAIST_HEIGHT_M,
        "local_shoulder_height_cm": 100 * (SHOULDER_HEIGHT_M - WAIST_HEIGHT_M),
        "gltf_bounds_m": [points.min(axis=0).tolist(), points.max(axis=0).tolist()],
        "triangles": dict(jacket=len(jacket), lining=len(lining), trousers=len(pants), boots=len(boots)),
    }
    (OUT / "body-manifest.json").write_text(json.dumps(result, indent=2) + "\n")
    print(json.dumps(result, indent=2))


if __name__ == "__main__":
    main()
