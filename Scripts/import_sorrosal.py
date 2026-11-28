"""Import the verified Sorrosal orthophotos and terrain material in Unreal Editor."""

import hashlib
import json
from pathlib import Path
import runpy

import unreal


ROOT = Path(unreal.Paths.project_dir()).resolve()
MATERIALS = "/Game/Sorrosal/Materials"
TEXTURES = "/Game/Sorrosal/Textures"
NAME = "M_SorrosalGeography"
VERSION = "VF.SorrosalGeographyVersion"


def add_ground_response(mat, photo, helpers):
    normal = unreal.load_asset("/Game/Textures/T_ForestGround_Normal")
    roughness = unreal.load_asset("/Game/Textures/T_ForestGround_Roughness")
    if not (normal and roughness):
        raise RuntimeError("Sorrosal ground detail needs the prepared Forest Ground maps")

    node, connect, output = (helpers[key] for key in ("node", "connect", "output"))
    scalar, color = (helpers[key] for key in ("scalar", "color"))
    near_uv = node(mat, unreal.MaterialExpressionTextureCoordinate, -1540, 1500, coordinate_index=1)
    near_texel = node(mat, unreal.MaterialExpressionTextureSample, -1320, 1500, texture=photo)
    connect(near_uv, near_texel, "")
    world = node(mat, unreal.MaterialExpressionWorldPosition, -1540, 1840)
    camera = node(mat, unreal.MaterialExpressionCameraPositionWS, -1540, 2000)
    distance = node(mat, unreal.MaterialExpressionDistance, -1310, 1840)
    connect(world, distance, "A")
    connect(camera, distance, "B")
    inputs = []
    for name in ("NearUV", "AerialColor", "DistanceCm"):
        expression_input = unreal.CustomInput()
        expression_input.set_editor_property("input_name", name)
        inputs.append(expression_input)
    mask = node(mat, unreal.MaterialExpressionCustom, -1060, 1610, inputs=inputs,
                description="Close foliage relief", output_type=unreal.CustomMaterialOutputType.CMOT_FLOAT1, code="""
float footprint = min(min(NearUV.x, NearUV.y), min(1.0 - NearUV.x, 1.0 - NearUV.y));
float green = AerialColor.g / max(max(AerialColor.r, AerialColor.b), 0.01);
float turf = smoothstep(1.05, 1.46, green);
float close = 1.0 - smoothstep(4500.0, 12000.0, DistanceCm);
return turf * close * saturate(footprint * 50.0);
""")
    for source, socket, channel in ((near_uv, "NearUV", ""), (near_texel, "AerialColor", "RGB"),
                                    (distance, "DistanceCm", "")):
        connect(source, mask, socket, channel)

    xy = node(mat, unreal.MaterialExpressionComponentMask, -1320, 2240, r=True, g=True, b=False, a=False)
    connect(world, xy, "")
    uv = node(mat, unreal.MaterialExpressionMultiply, -1060, 2240)
    connect(xy, uv, "A")
    connect(scalar(mat, 1.0 / 135.0, -1280, 2360), uv, "B")
    for row, (texture, sampler, channel, prop) in enumerate((
            (normal, unreal.MaterialSamplerType.SAMPLERTYPE_NORMAL, "RGB", unreal.MaterialProperty.MP_NORMAL),
            (roughness, unreal.MaterialSamplerType.SAMPLERTYPE_MASKS, "R", unreal.MaterialProperty.MP_ROUGHNESS))):
        y = 2510 + 270 * row
        sampled = node(mat, unreal.MaterialExpressionTextureSample, -790, y, texture=texture, sampler_type=sampler)
        connect(uv, sampled, "")
        weight = node(mat, unreal.MaterialExpressionMultiply, -560, y - 160)
        connect(mask, weight, "A")
        connect(scalar(mat, .55 if row == 0 else .75, -790, y - 180), weight, "B")
        blend = node(mat, unreal.MaterialExpressionLinearInterpolate, -310, y)
        connect(color(mat, (0, 0, 1), -560, y) if row == 0 else scalar(mat, .9, -560, y), blend, "A")
        connect(sampled, blend, "B", channel)
        connect(weight, blend, "Alpha")
        output(blend, prop)
    unreal.MaterialEditingLibrary.delete_unused_expressions(mat)


def add_gorge_rock(mat, helpers):
    maps = [unreal.load_asset(TEXTURES + "/T_SorrosalRock_" + suffix) for suffix in ("Color", "Roughness", "Normal")]
    if not all(maps):
        raise RuntimeError("Sorrosal geography needs the prepared Sorrosal rock textures")
    node, connect, output = (helpers[key] for key in ("node", "connect", "output"))
    rock = runpy.run_path(str(Path(__file__).with_name("import_sorrosal_rock.py")))
    expression = rock["expression"]
    world = node(mat, unreal.MaterialExpressionWorldPosition, -1750, 3300)
    normal = node(mat, unreal.MaterialExpressionVertexNormalWS, -1750, 3550)
    projection = expression(mat, "Gorge rock mapping in centimetres", """
float3 bend = 25.0 * sin(P.zxy * float3(.006, .008, .005));
return (P + bend) / 240.0;
""",
                            [("P", world, "")], -1510, 3300)
    edit = unreal.MaterialEditingLibrary
    aerial = edit.get_material_property_input_node(mat, unreal.MaterialProperty.MP_BASE_COLOR)
    aerial_pin = edit.get_material_property_input_node_output_name(mat, unreal.MaterialProperty.MP_BASE_COLOR)
    mask = expression(mat, "Replace stretched aerial shadows along the steep gorge", """
float across = min(P.x + 6650.0, 14800.0 - P.x);
float along = min(P.y + 4300.0, 18200.0 - P.y);
float area = smoothstep(0.0, 3100.0, min(across, along));
float steepness = 1.0 - abs(normalize(N).z);
float overexposedChannel = (min(Photo.g, Photo.b) / max(Photo.r, .016));
float cyan = smoothstep(1.01, 1.14, overexposedChannel);
return area * max(smoothstep(0.06, 0.38, steepness), cyan * smoothstep(.005, .10, steepness));
""", [("P", world, ""), ("N", normal, ""), ("Photo", aerial, aerial_pin)], -1290, 3700,
        unreal.CustomMaterialOutputType.CMOT_FLOAT1)
    weights = expression(mat, "Triplanar gorge slope blend", """
float3 w = pow(abs(normalize(N)), 4.0);
return w / max(dot(w, float3(1,1,1)), 0.0001);
""", [("N", normal, "")], -1290, 3430)
    stone_samples = []
    for i, (r, g, b) in enumerate(((False, True, True), (True, False, True), (True, True, False))):
        y = 4010 + 745 * i
        uv = node(mat, unreal.MaterialExpressionComponentMask, -1260, y, r=r, g=g, b=b, a=False)
        connect(projection, uv, "")
        samples = []
        for j, (texture, sampler) in enumerate(zip(maps, (unreal.MaterialSamplerType.SAMPLERTYPE_COLOR,
                                                          unreal.MaterialSamplerType.SAMPLERTYPE_MASKS,
                                                          unreal.MaterialSamplerType.SAMPLERTYPE_NORMAL))):
            sample = node(mat, unreal.MaterialExpressionTextureSample, -990, y + 245 * j,
                          texture=texture, sampler_type=sampler)
            connect(uv, sample, "")
            samples.append(sample)
        stone_samples.append(samples)

    outputs = (
            (unreal.MaterialProperty.MP_BASE_COLOR, "RGB", """
float3 scan = X*W.x + Y*W.y + Z*W.z;
float gray = dot(scan, float3(0.2126, 0.7152, 0.0722));
float h = P.z + .15 * P.x + 330.0 * sin(P.y * .00091) + 155.0 * sin((P.x + P.y) * .0016);
float beds = .61 * sin(h * .014) + .28 * sin(h * .041 + sin(P.x * .007)) + .11 * sin(h * .119);
return lerp(gray.xxx, scan, 0.21) * lerp(float3(.85,.9,.94), float3(1.11,1.01,.88), saturate(.5+.47*beds));
""", unreal.CustomMaterialOutputType.CMOT_FLOAT3),
            (unreal.MaterialProperty.MP_ROUGHNESS, "R",
             "return clamp(X*W.x + Y*W.y + Z*W.z, 0.43, 0.95);", unreal.CustomMaterialOutputType.CMOT_FLOAT1),
            (unreal.MaterialProperty.MP_NORMAL, "RGB", """
float3 n = normalize(N);
float3 nx = float3(n.x * X.z, n.y + .58 * X.x, n.z + .58 * X.y);
float3 ny = float3(n.x + .58 * Y.x, n.y * Y.z, n.z + .58 * Y.y);
float3 nz = float3(n.x + .58 * Z.x, n.y + .58 * Z.y, n.z * Z.z);
return normalize(nx * W.x + ny * W.y + nz * W.z);
""", unreal.CustomMaterialOutputType.CMOT_FLOAT3),
    )
    for i, (prop, pin, code, shape) in enumerate(outputs):
        source = edit.get_material_property_input_node(mat, prop)
        channel = edit.get_material_property_input_node_output_name(mat, prop)
        fields = [(key, samples[i], pin) for key, samples in zip(("X", "Y", "Z"), stone_samples)] + [("W", weights, "")]
        if i == 0:
            fields.append(("P", world, ""))
        if i == 2:
            fields.append(("N", normal, ""))
        y = 3600 + 425 * i
        stone = expression(mat, "Exposed Sorrosal sediment", code, fields, -420, y, shape)
        if prop == unreal.MaterialProperty.MP_NORMAL:
            tangent = node(mat, unreal.MaterialExpressionTransform, -275, y,
                           transform_source_type=unreal.MaterialVectorCoordTransformSource.TRANSFORMSOURCE_WORLD,
                           transform_type=unreal.MaterialVectorCoordTransform.TRANSFORM_TANGENT)
            connect(stone, tangent, "")
            stone = tangent
        blend = node(mat, unreal.MaterialExpressionLinearInterpolate, -120, y)
        connect(source, blend, "A", channel)
        connect(stone, blend, "B")
        connect(mask, blend, "Alpha")
        output(blend, prop)


def build_sorrosal_geography():
    manifest = json.loads((ROOT / "research/sorrosal-geography.json").read_text(encoding="utf-8"))
    terrain, valley, gorge = manifest["downloaded_sources"]
    imagery = ((valley, "T_SorrosalPNOA_Valley"), (gorge, "T_SorrosalPNOA_Gorge"))
    for info, _ in imagery:
        data = (ROOT / info["path"]).read_bytes()
        if len(data) != info["size_bytes"] or hashlib.sha256(data).hexdigest() != info["sha256"]:
            raise ValueError(f"Sorrosal orthophoto differs from its source record: {info['path']}")
    helpers = runpy.run_path(str(Path(__file__).with_name("import_geography.py")))
    library = unreal.EditorAssetLibrary
    for folder in (MATERIALS, TEXTURES):
        library.make_directory(folder)
    textures = [helpers["prepare_orthophoto"](info["path"], name, info["attribution"], folder=TEXTURES)
                for info, name in imagery]

    mat = helpers["material"](NAME, folder=MATERIALS)
    if mat is None:
        mat = unreal.load_asset(MATERIALS + "/" + NAME)
        revision = library.get_metadata_tag(mat, VERSION)
        if (not isinstance(mat, unreal.Material)
                or revision not in ("1", "2", "3")
                or unreal.MaterialEditingLibrary.get_material_property_input_node(
                    mat, unreal.MaterialProperty.MP_BASE_COLOR) is None):
            raise RuntimeError("Existing Sorrosal geography material is incomplete")
        if revision == "3":
            return
        unreal.MaterialEditingLibrary.delete_all_material_expressions(mat)
    helpers["wire_orthophotos"](mat, textures)
    add_ground_response(mat, textures[1], helpers)
    add_gorge_rock(mat, helpers)
    library.set_metadata_tag(mat, VERSION, "3")
    library.set_metadata_tag(mat, "VF.SourceAttribution", "Obra derivada de " + valley["attribution"])
    library.set_metadata_tag(mat, "VF.TerrainSourceAttribution", "Obra derivada de " + terrain["attribution"])
    helpers["finish"](mat)
    unreal.log(f"Sorrosal geography ready: {mat.get_path_name()} (valley UV0, gorge UV1)")


if __name__ == "__main__":
    build_sorrosal_geography()
