"""Build close flysch from verified CC0 rock scan maps."""

import json
from pathlib import Path
import runpy

import unreal


ROOT = Path(unreal.Paths.project_dir()).resolve()
MATERIALS = "/Game/Sorrosal/Materials"
TEXTURES = "/Game/Sorrosal/Textures"
GRAPH = runpy.run_path(str(ROOT / "Scripts/create_materials.py"))
node, connect, output = (GRAPH[key] for key in ("node", "connect", "output"))
PROPERTY = unreal.MaterialProperty
SAMPLERS = (unreal.MaterialSamplerType.SAMPLERTYPE_COLOR, unreal.MaterialSamplerType.SAMPLERTYPE_NORMAL,
            unreal.MaterialSamplerType.SAMPLERTYPE_MASKS)


def textures(asset_id, prefix):
    manifest = json.loads((ROOT / "research/assets.json").read_text())
    asset = next(asset for asset in manifest["assets"] if asset["id"] == asset_id)
    files = {source["channel"]: source["path"] for source in asset["files"]}
    return [GRAPH["import_texture"](files[channel], prefix + suffix, kind, folder=TEXTURES)
            for channel, suffix, kind in (("Diffuse", "_Color", "color"), ("nor_dx", "_Normal", "normal"),
                                          ("Rough", "_Roughness", "roughness"))]


def expression(mat, description, shader, fields, x, y, result=unreal.CustomMaterialOutputType.CMOT_FLOAT3):
    inputs = []
    for name, _, _ in fields:
        field = unreal.CustomInput()
        field.set_editor_property("input_name", name)
        inputs.append(field)
    result_node = node(mat, unreal.MaterialExpressionCustom, x, y, description=description, code=shader,
                       inputs=inputs, output_type=result)
    for name, source, pin in fields:
        connect(source, result_node, name, pin)
    return result_node


def build_flysch():
    mat = GRAPH["material"]("M_SorrosalFlysch", folder=MATERIALS)
    if mat is None:
        return
    mat.set_editor_property("tangent_space_normal", False)
    maps = textures("rock_face", "T_SorrosalRock")
    world = node(mat, unreal.MaterialExpressionWorldPosition, -1660, -170)
    normal = node(mat, unreal.MaterialExpressionVertexNormalWS, -1660, 70)
    strata = node(mat, unreal.MaterialExpressionVertexColor, -350, 180)
    wetness = node(mat, unreal.MaterialExpressionScalarParameter, -350, 410, parameter_name="Wetness", default_value=0.0)
    projection = expression(mat, "Rock scan in real centimetres", "return P / 240.0;", [("P", world, "")], -1440, -170)
    weights = expression(mat, "Blend planar projections", """
float3 w = pow(abs(normalize(N)), 4.0);
return w / max(dot(w, float3(1,1,1)), 0.0001);
""", [("N", normal, "")], -940, -360)
    axes = []
    for face, (r, g, b) in enumerate(((False, True, True), (True, False, True), (True, True, False))):
        row = 680 * face
        uv = node(mat, unreal.MaterialExpressionComponentMask, -1220, row, r=r, g=g, b=b, a=False)
        connect(projection, uv, "")
        axis_maps = []
        for index, (texture, sampler) in enumerate(zip(maps, SAMPLERS)):
            sample = node(mat, unreal.MaterialExpressionTextureSample, -960, row + 185 * index,
                          texture=texture, sampler_type=sampler)
            connect(uv, sample, "")
            axis_maps.append(sample)
        axes.append(axis_maps)

    def axis_inputs(index, pin="RGB"):
        return [(name, samples[index], pin) for name, samples in zip(("X", "Y", "Z"), axes)] + [("W", weights, "")]

    base = expression(mat, "Ochre sandstone and cool shale", """
float3 scan = X * W.x + Y * W.y + Z * W.z;
float gray = dot(scan, float3(0.2126, 0.7152, 0.0722));
float3 lithology = lerp(float3(0.79, 0.88, 0.94), float3(1.23, 1.04, 0.78), saturate(Strata.r));
float3 stone = lerp(gray.xxx, scan, 0.18) * lithology * lerp(0.85, 1.18, Strata.g);
return stone * lerp(1.10, 0.58, saturate(Wet + Strata.b * 0.52));
""", axis_inputs(0) + [("Strata", strata, ""), ("Wet", wetness, "")], 0, -180)
    projected_normal = expression(mat, "Whiteout detail against the rock surface", """
float3 n = normalize(N);
float3 nx = float3(n.x * X.z, n.y + X.x, n.z + X.y);
float3 ny = float3(n.x + Y.x, n.y * Y.z, n.z + Y.y);
float3 nz = float3(n.x + Z.x, n.y + Z.y, n.z * Z.z);
return normalize(nx * W.x + ny * W.y + nz * W.z);
""", axis_inputs(1) + [("N", normal, "")], 0, 130)
    rough = expression(mat, "Smoother exposed rock when wet", """
return lerp(lerp(0.56, 0.94, X * W.x + Y * W.y + Z * W.z), 0.28, saturate(Wet + Damp * 0.70));
""", axis_inputs(2, "R") + [("Wet", wetness, ""), ("Damp", strata, "B")], 0, 440, unreal.CustomMaterialOutputType.CMOT_FLOAT1)
    output(base, PROPERTY.MP_BASE_COLOR)
    output(projected_normal, PROPERTY.MP_NORMAL)
    output(rough, PROPERTY.MP_ROUGHNESS)
    GRAPH["finish"](mat)


if __name__ == "__main__":
    for folder in (MATERIALS, TEXTURES):
        unreal.EditorAssetLibrary.make_directory(folder)
    build_flysch()
