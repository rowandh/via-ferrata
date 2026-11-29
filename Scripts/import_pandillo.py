"""Prepare Pandillo's georeferenced and close-up materials in Unreal Editor."""

import hashlib
import json
from pathlib import Path
import runpy

import unreal


ROOT = Path(unreal.Paths.project_dir()).resolve()
SOURCE = "Assets/Geography/Pandillo/"
MATERIAL = "M_PandilloGeography"
MATERIALS = "/Game/Pandillo/Materials"
TEXTURES = "/Game/Pandillo/Textures"


def build_pandillo_cliff(helpers):
    library = unreal.EditorAssetLibrary
    edit = unreal.MaterialEditingLibrary
    tag = "VF.PandilloCliffVersion"
    version = "1"
    name = "M_PandilloCliff"
    stone_and_turf = tuple(
        tuple(unreal.load_asset(f"/Game/Textures/T_{prefix}_{suffix}") for suffix in ("BaseColor", "Normal"))
        for prefix in ("Limestone", "ForestGround"))
    if not all(texture for scans in stone_and_turf for texture in scans):
        unreal.log_warning("Pandillo cliff needs the prepared Poly Haven stone and forest ground scans")
        return
    mat = helpers["material"](name, folder=MATERIALS)
    if mat is None:
        mat = unreal.load_asset(MATERIALS + "/" + name)
        if not isinstance(mat, unreal.Material):
            raise RuntimeError(f"Invalid Pandillo cliff material {name}")
        if library.get_metadata_tag(mat, tag) == version:
            return
        for expression in list(edit.get_material_expressions(mat)):
            edit.delete_material_expression(mat, expression)
        if edit.get_num_material_expressions(mat) != 0:
            raise RuntimeError(f"Could not clear the old Pandillo cliff graph {name}")

    mat.set_editor_property("tangent_space_normal", False)
    node, connect, output = (helpers[key] for key in ("node", "connect", "output"))
    types = unreal.CustomMaterialOutputType
    props = unreal.MaterialProperty

    def expression(title, code, pins, output_type, x, y):
        inputs = []
        for pin, _, _ in pins:
            port = unreal.CustomInput()
            port.set_editor_property("input_name", pin)
            inputs.append(port)
        custom = node(mat, unreal.MaterialExpressionCustom, x, y, description=title, code=code,
                      output_type=output_type, inputs=inputs)
        for pin, source, source_pin in pins:
            connect(source, custom, pin, source_pin)
        return custom

    position = node(mat, unreal.MaterialExpressionWorldPosition, -1680, -220)
    geometry_normal = node(mat, unreal.MaterialExpressionVertexNormalWS, -1680, 0)
    paint = node(mat, unreal.MaterialExpressionVertexColor, -830, 1080)
    wetness = node(mat, unreal.MaterialExpressionScalarParameter, -830, 1280,
                   parameter_name="Wetness", default_value=0.0)
    weights = expression("Blend the surface projections", """
float3 w = pow(abs(normalize(N)), 6.0);
return w / max(dot(w, float3(1.0, 1.0, 1.0)), 0.0001);
""", [("N", geometry_normal, "")], types.CMOT_FLOAT3, -1230, -360)
    # Both scans use a 1.75 m authored repeat, near the old face's intended scale.
    # Signed U pairs the projection with a right-handed normal basis on either face.
    coordinate_code = (
        "float2((N.x < 0.0 ? -P.y : P.y), P.z) / 175.0 + float2(0.21, 0.43)",
        "float2((N.y < 0.0 ? P.x : -P.x), P.z) / 175.0 + float2(0.67, 0.18)",
        "float2((N.z < 0.0 ? -P.x : P.x), P.y) / 175.0 + float2(0.34, 0.57)",
    )
    samples = ([], [])
    for axis, code in enumerate(coordinate_code):
        label = "XYZ"[axis]
        y = 620 * axis
        uv = expression(f"{label} projection in world centimetres", f"return {code};",
                        [("P", position, ""), ("N", geometry_normal, "")], types.CMOT_FLOAT2, -1300, y)
        for row, (surface, textures) in enumerate(zip(("Stone", "Turf"), stone_and_turf)):
            for channel, (texture, kind) in enumerate(zip(textures, (
                    unreal.MaterialSamplerType.SAMPLERTYPE_COLOR, unreal.MaterialSamplerType.SAMPLERTYPE_NORMAL))):
                sample = node(mat, unreal.MaterialExpressionTextureSample, -1020 + 210 * channel,
                              y + 270 * row, texture=texture, sampler_type=kind)
                connect(uv, sample, "")
                samples[channel].append((surface + label, sample, "RGB"))

    common = [("Weights", weights, ""), ("Paint", paint, "")]
    base = expression("Painted stone and turf", """
float3 stone = StoneX * Weights.x + StoneY * Weights.y + StoneZ * Weights.z;
float3 turf = TurfX * Weights.x + TurfY * Weights.y + TurfZ * Weights.z;
float3 dry = lerp(turf * float3(0.65, 1.0, 0.45), stone * float3(0.86, 0.88, 0.88), Paint.r) * Paint.g;
return dry * lerp(1.0, lerp(0.76, 0.60, Paint.r), saturate(Wet));
""", samples[0] + common + [("Wet", wetness, "")], types.CMOT_FLOAT3, -240, 0)
    normal = expression("Reorient scan relief around the cliff normal", """
struct CliffRelief
{
    float3 InSurface(float3 normal, float3 direction, float3 relief)
    {
        float3 tangent = direction - normal * dot(direction, normal);
        tangent *= rsqrt(max(dot(tangent, tangent), 0.0001));
        float3 bitangent = cross(normal, tangent);
        return normal * relief.z + tangent * relief.x + bitangent * relief.y;
    }
};
CliffRelief projection;
float3 n = normalize(N);
float3 xAxis = float3(0.0, n.x < 0.0 ? -1.0 : 1.0, 0.0);
float3 yAxis = float3(n.y < 0.0 ? 1.0 : -1.0, 0.0, 0.0);
float3 zAxis = float3(n.z < 0.0 ? -1.0 : 1.0, 0.0, 0.0);
float3 x = projection.InSurface(n, xAxis, lerp(TurfX, StoneX, Paint.r));
float3 y = projection.InSurface(n, yAxis, lerp(TurfY, StoneY, Paint.r));
float3 z = projection.InSurface(n, zAxis, lerp(TurfZ, StoneZ, Paint.r));
return normalize(x * Weights.x + y * Weights.y + z * Weights.z);
""", samples[1] + common + [("N", geometry_normal, "")], types.CMOT_FLOAT3, -240, 330)
    roughness = expression("Stone sheds rain faster than turf", """
return lerp(0.88, lerp(0.56, 0.28, Stone), saturate(Wet));
""", [("Stone", paint, "R"), ("Wet", wetness, "")], types.CMOT_FLOAT1, -240, 650)
    output(base, props.MP_BASE_COLOR)
    output(normal, props.MP_NORMAL)
    output(roughness, props.MP_ROUGHNESS)
    library.set_metadata_tag(mat, "VF.SourceAttribution", "Rock Boulder Dry and Forest Ground 01 by Poly Haven, CC0 1.0")
    library.set_metadata_tag(mat, tag, version)
    helpers["finish"](mat)


def build_pandillo_ground(helpers, textures):
    maps = [unreal.load_asset("/Game/Textures/T_ForestGround_" + suffix)
            for suffix in ("BaseColor", "Normal", "Roughness")]
    if not all(maps):
        unreal.log_warning("Pandillo turnout material needs the Forest Ground scans from the project prepare step")
        return
    mat = helpers["material"]("M_PandilloGround", folder=MATERIALS)
    if mat is None:
        return

    helpers["wire_orthophotos"](mat, textures)
    node, connect, output = (helpers[key] for key in ("node", "connect", "output"))
    scalar, color = (helpers[key] for key in ("scalar", "color"))
    world = node(mat, unreal.MaterialExpressionWorldPosition, -1580, 1500)
    plane = node(mat, unreal.MaterialExpressionComponentMask, -1360, 1500, r=True, g=True, b=False, a=False)
    connect(world, plane, "")
    uv = node(mat, unreal.MaterialExpressionMultiply, -1140, 1500)
    connect(plane, uv, "A")
    connect(scalar(mat, 1.0 / 120.0, -1360, 1640), uv, "B")
    coverage = node(mat, unreal.MaterialExpressionVertexColor, -870, 1500)
    properties = (unreal.MaterialProperty.MP_BASE_COLOR, unreal.MaterialProperty.MP_NORMAL,
                  unreal.MaterialProperty.MP_ROUGHNESS)
    samplers = (unreal.MaterialSamplerType.SAMPLERTYPE_COLOR, unreal.MaterialSamplerType.SAMPLERTYPE_NORMAL,
                unreal.MaterialSamplerType.SAMPLERTYPE_MASKS)
    edit = unreal.MaterialEditingLibrary
    for row, (prop, texture, sampler, channel) in enumerate(zip(properties, maps, samplers, ("RGB", "RGB", "R"))):
        y = 1820 + 300 * row
        base = edit.get_material_property_input_node(mat, prop)
        base_pin = edit.get_material_property_input_node_output_name(mat, prop) if base else ""
        if prop == unreal.MaterialProperty.MP_NORMAL:
            base = color(mat, (0.0, 0.0, 1.0), -620, y + 160)
        sample = node(mat, unreal.MaterialExpressionTextureSample, -870, y, texture=texture, sampler_type=sampler)
        connect(uv, sample, "")
        if prop == unreal.MaterialProperty.MP_BASE_COLOR:
            tinted = node(mat, unreal.MaterialExpressionMultiply, -620, y)
            connect(sample, tinted, "A", channel)
            connect(color(mat, (0.66, 0.75, 0.59), -870, y + 170), tinted, "B")
            sample, channel = tinted, ""
        blend = node(mat, unreal.MaterialExpressionLinearInterpolate, -360, y)
        connect(base, blend, "A", base_pin)
        connect(sample, blend, "B", channel)
        connect(coverage, blend, "Alpha", "A")
        output(blend, prop)
    helpers["finish"](mat)


def build_pandillo_waterfall(helpers):
    mat = helpers["material"]("M_PandilloWaterfall", two_sided=True, folder=MATERIALS)
    if mat is None:
        return
    mat.set_editor_property("blend_mode", unreal.BlendMode.BLEND_MASKED)
    mat.set_editor_property("shading_model", unreal.MaterialShadingModel.MSM_UNLIT)
    node, connect, output = (helpers[key] for key in ("node", "connect", "output"))
    uv = node(mat, unreal.MaterialExpressionTextureCoordinate, -870, 0)
    time = node(mat, unreal.MaterialExpressionTime, -870, 200)
    channels = (
        ("Foam and water movement", unreal.CustomMaterialOutputType.CMOT_FLOAT3,
         unreal.MaterialProperty.MP_EMISSIVE_COLOR, """
float flow = StreamUV.y * 92.0 - Seconds * 9.0;
float lanes = StreamUV.x * 18.0;
float textureFade = 1.0 - smoothstep(0.8, 3.2, max(fwidth(lanes), fwidth(flow)));
float streak = sin(flow + 2.7 * sin(lanes)) * cos(0.37 * flow + 1.5 * lanes);
float whitewater = 0.73 + 0.16 * streak * textureFade + 0.12 * sin(StreamUV.y * 42.0);
return whitewater * float3(0.86, 0.91, 0.94);
"""),
        ("Uneven banks and spreading base", unreal.CustomMaterialOutputType.CMOT_FLOAT1,
         unreal.MaterialProperty.MP_OPACITY_MASK, """
float centre = 0.5 + 0.065 * sin(StreamUV.y * 22.0);
float width = 0.29 + 0.12 * smoothstep(0.74, 0.96, StreamUV.y);
float spray = 0.065 * sin(StreamUV.y * 117.0 - Seconds * 4.0) * sin(StreamUV.x * 10.0);
float edge = (width + spray - abs(StreamUV.x - centre)) * 14.0;
float endpoint = min(StreamUV.y * 48.0, (1.0 - StreamUV.y) * 18.0);
return saturate(edge) * saturate(endpoint);
"""),
    )
    for row, (description, output_type, target, code) in enumerate(channels):
        inputs = []
        for name in ("StreamUV", "Seconds"):
            value = unreal.CustomInput()
            value.set_editor_property("input_name", name)
            inputs.append(value)
        shader = node(mat, unreal.MaterialExpressionCustom, -530, 250 * row, description=description,
                      output_type=output_type, inputs=inputs, code=code)
        connect(uv, shader, "StreamUV")
        connect(time, shader, "Seconds")
        output(shader, target)
    helpers["finish"](mat)


def build_pandillo_geography():
    manifest = json.loads((ROOT / "research/pandillo-geography.json").read_text(encoding="utf-8"))
    records = {source["path"]: source for source in manifest["downloaded_sources"]}
    images = (
        (SOURCE + "PNOA_2023_Pandillo_valley.jpg", "T_PandilloPNOA_Valley"),
        (SOURCE + "PNOA_2023_Pandillo_wall_vicinity.jpg", "T_PandilloPNOA_WallVicinity"),
    )
    for source, _ in images:
        record = records[source]
        data = (ROOT / source).read_bytes()
        if len(data) != record["size_bytes"] or hashlib.sha256(data).hexdigest() != record["sha256"]:
            raise ValueError(f"Pandillo orthophoto differs from its recorded source: {source}")

    helpers = runpy.run_path(str(Path(__file__).with_name("import_geography.py")))
    library = unreal.EditorAssetLibrary
    for folder in (MATERIALS, TEXTURES):
        library.make_directory(folder)
    textures = [helpers["prepare_orthophoto"](source, name, records[source]["attribution"], folder=TEXTURES)
                for source, name in images]

    destination = MATERIALS + "/" + MATERIAL
    material = helpers["material"](MATERIAL, folder=MATERIALS)
    if material is None:
        existing = unreal.load_asset(destination)
        if (not isinstance(existing, unreal.Material)
                or library.get_metadata_tag(existing, "VF.PandilloGeographyVersion") != "1"
                or unreal.MaterialEditingLibrary.get_material_property_input_node(
                    existing, unreal.MaterialProperty.MP_BASE_COLOR) is None):
            raise RuntimeError(f"Existing {destination} is not a completed Pandillo import")
        unreal.log(f"Pandillo geography already prepared: {existing.get_path_name()}")
    else:
        helpers["wire_orthophotos"](material, textures)
        library.set_metadata_tag(material, "VF.PandilloGeographyVersion", "1")
        library.set_metadata_tag(material, "VF.SourceAttribution", "Obra derivada de " + records[images[0][0]]["attribution"])
        library.set_metadata_tag(material, "VF.TerrainSourceAttribution",
                                 "Obra derivada de " + records[SOURCE + "MDT05_Pandillo_5m.tif"]["attribution"])
        helpers["finish"](material)
        unreal.log(f"Pandillo geography ready: {material.get_path_name()} (valley UV0, wall vicinity UV1)")

    build_pandillo_cliff(helpers)
    build_pandillo_ground(helpers, textures)
    build_pandillo_waterfall(helpers)


if __name__ == "__main__":
    build_pandillo_geography()
