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

    build_pandillo_ground(helpers, textures)
    build_pandillo_waterfall(helpers)


if __name__ == "__main__":
    build_pandillo_geography()
