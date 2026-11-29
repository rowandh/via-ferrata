"""Run inside Unreal Editor Python before building /Game/Maps/Camaleno.

Imports the provenance-tracked source maps and builds ordinary cooked materials.
Existing assets are preserved so rerunning bootstrap does not erase art edits.
"""

from pathlib import Path
import unreal


ROOT = Path(unreal.Paths.project_dir()).resolve()
ASSETS = unreal.AssetToolsHelpers.get_asset_tools()
EDIT = unreal.MaterialEditingLibrary
LIBRARY = unreal.EditorAssetLibrary


def import_texture(relative_path, name, kind, *, folder="/Game/Textures"):
    destination = folder + "/" + name
    if LIBRARY.does_asset_exist(destination):
        return unreal.load_asset(destination)
    source = ROOT / relative_path
    if not source.is_file():
        raise FileNotFoundError(f"Missing source map: {source}. Restore the file described in research/assets.json.")
    task = unreal.AssetImportTask()
    task.set_editor_property("filename", str(source))
    task.set_editor_property("destination_path", folder)
    task.set_editor_property("destination_name", name)
    task.set_editor_property("automated", True)
    task.set_editor_property("replace_existing", False)
    task.set_editor_property("save", True)
    ASSETS.import_asset_tasks([task])
    texture = unreal.load_asset(destination)
    if not texture:
        raise RuntimeError(f"Unreal failed to import {source}")
    texture.set_editor_property("srgb", kind == "color")
    if kind == "normal":
        texture.set_editor_property("compression_settings", unreal.TextureCompressionSettings.TC_NORMALMAP)
        texture.set_editor_property("flip_green_channel", False)
    elif kind == "roughness":
        texture.set_editor_property("compression_settings", unreal.TextureCompressionSettings.TC_MASKS)
    LIBRARY.save_loaded_asset(texture)
    return texture


def material(name, two_sided=False, translucent=False, *, folder="/Game/Materials"):
    path = folder + "/" + name
    if LIBRARY.does_asset_exist(path):
        return None
    asset = ASSETS.create_asset(name, folder, unreal.Material, unreal.MaterialFactoryNew())
    if not asset:
        raise RuntimeError(f"Unable to create {path}")
    asset.set_editor_property("two_sided", two_sided)
    EDIT.set_base_material_usage(asset, unreal.MaterialUsage.MATUSAGE_INSTANCED_STATIC_MESHES, True)
    if translucent:
        asset.set_editor_property("blend_mode", unreal.BlendMode.BLEND_TRANSLUCENT)
        asset.set_editor_property("shading_model", unreal.MaterialShadingModel.MSM_UNLIT)
    return asset


def node(mat, cls, x, y, **properties):
    expression = EDIT.create_material_expression(mat, cls, x, y)
    for key, value in properties.items():
        expression.set_editor_property(key, value)
    return expression


def connect(source, target, pin, output=""):
    if not EDIT.connect_material_expressions(source, output, target, pin):
        raise RuntimeError(f"Cannot connect material pin {pin}")


def output(expression, property_name, pin=""):
    if not EDIT.connect_material_property(expression, pin, property_name):
        raise RuntimeError(f"Cannot connect material output {property_name}")


def scalar(mat, value, x=0, y=0):
    return node(mat, unreal.MaterialExpressionConstant, x, y, r=value)


def color(mat, value, x=0, y=0):
    return node(mat, unreal.MaterialExpressionConstant3Vector, x, y,
                constant=unreal.LinearColor(*value, 1.0))


def finish(mat):
    EDIT.recompile_material(mat)
    LIBRARY.save_loaded_asset(mat)


def scanned_material(name, textures):
    mat = material(name)
    if not mat:
        return
    samples = {}
    for row, kind in enumerate(("color", "normal", "roughness")):
        sample = node(mat, unreal.MaterialExpressionTextureSample, -900, row * 250,
                      texture=textures[kind])
        if kind == "normal":
            sample.set_editor_property("sampler_type", unreal.MaterialSamplerType.SAMPLERTYPE_NORMAL)
        elif kind == "roughness":
            sample.set_editor_property("sampler_type", unreal.MaterialSamplerType.SAMPLERTYPE_MASKS)
        samples[kind] = sample
    tint = node(mat, unreal.MaterialExpressionVertexColor, -900, -220)
    multiplied = node(mat, unreal.MaterialExpressionMultiply, -620, 0)
    connect(samples["color"], multiplied, "A", "RGB")
    # VertexColor's first output is unnamed, unlike TextureSample's explicit RGB pin.
    connect(tint, multiplied, "B")

    wetness = node(mat, unreal.MaterialExpressionScalarParameter, -620, 650,
                   parameter_name="Wetness", default_value=0.0)
    darken = node(mat, unreal.MaterialExpressionMultiply, -390, -180)
    connect(multiplied, darken, "A")
    connect(scalar(mat, 0.60, -620, -180), darken, "B")
    base = node(mat, unreal.MaterialExpressionLinearInterpolate, -160, 0)
    connect(multiplied, base, "A")
    connect(darken, base, "B")
    connect(wetness, base, "Alpha")
    output(base, unreal.MaterialProperty.MP_BASE_COLOR)
    output(samples["normal"], unreal.MaterialProperty.MP_NORMAL, "RGB")
    roughness = node(mat, unreal.MaterialExpressionLinearInterpolate, -160, 420)
    connect(samples["roughness"], roughness, "A", "R")
    connect(scalar(mat, 0.22, -390, 520), roughness, "B")
    connect(wetness, roughness, "Alpha")
    output(roughness, unreal.MaterialProperty.MP_ROUGHNESS)
    finish(mat)


def solid_material(name, rgb, roughness, metallic=0.0, vertex_color=False):
    mat = material(name, two_sided=vertex_color)
    if not mat:
        return
    base = node(mat, unreal.MaterialExpressionVertexColor, -350, -100) if vertex_color else color(mat, rgb, -350, -100)
    output(base, unreal.MaterialProperty.MP_BASE_COLOR)
    output(scalar(mat, roughness, -350, 80), unreal.MaterialProperty.MP_ROUGHNESS)
    output(scalar(mat, metallic, -350, 240), unreal.MaterialProperty.MP_METALLIC)
    finish(mat)


def staple_steel_material():
    name = "M_StapleSteel"
    version = "VF.StapleSteelFinishVersion"
    mat = material(name)
    if mat is None:
        mat = unreal.load_asset("/Game/Materials/" + name)
        if LIBRARY.get_metadata_tag(mat, version) == "2":
            return
        EDIT.delete_all_material_expressions(mat)

    # The mesh supplies the weathered zinc tint and lower roughness at worn crowns.
    zinc = node(mat, unreal.MaterialExpressionVertexColor, -380, 0)
    output(zinc, unreal.MaterialProperty.MP_BASE_COLOR)
    output(zinc, unreal.MaterialProperty.MP_ROUGHNESS, "A")
    output(scalar(mat, 0.9, -380, 210), unreal.MaterialProperty.MP_METALLIC)
    LIBRARY.set_metadata_tag(mat, version, "2")
    finish(mat)


def wire_rope_material():
    name = "M_WireRope"
    version = "VF.WireRopeFinishVersion"
    mat = material(name)
    if mat is None:
        mat = unreal.load_asset("/Game/Materials/" + name)
        if LIBRARY.get_metadata_tag(mat, version) == "3":
            return
        baked_lay = EDIT.get_material_property_input_node(mat, unreal.MaterialProperty.MP_NORMAL)
        if baked_lay:
            EDIT.delete_material_expression(mat, baked_lay)

    variation = node(mat, unreal.MaterialExpressionVertexColor, -710, 0)
    tint = node(mat, unreal.MaterialExpressionLinearInterpolate, -470, 0)
    connect(color(mat, (0.39, 0.42, 0.44), -710, -190), tint, "A")
    connect(color(mat, (0.53, 0.55, 0.57), -710, -100), tint, "B")
    connect(variation, tint, "Alpha", "R")
    output(tint, unreal.MaterialProperty.MP_BASE_COLOR)
    roughness = node(mat, unreal.MaterialExpressionLinearInterpolate, -470, 230)
    connect(scalar(mat, 0.30, -710, 150), roughness, "A")
    connect(scalar(mat, 0.45, -710, 240), roughness, "B")
    connect(variation, roughness, "Alpha", "G")
    output(roughness, unreal.MaterialProperty.MP_ROUGHNESS)
    output(scalar(mat, 0.95, -470, 420), unreal.MaterialProperty.MP_METALLIC)
    # Long courses render the outside six strands in geometry. Add the smaller counterlay
    # to those strands only and fade its normal contribution when a pixel covers a wire.
    uv = node(mat, unreal.MaterialExpressionTextureCoordinate, -710, 520)
    phase_input = unreal.CustomInput()
    phase_input.set_editor_property("input_name", "WireUV")
    detail_input = unreal.CustomInput()
    detail_input.set_editor_property("input_name", "Detail")
    lay = node(mat, unreal.MaterialExpressionCustom, -455, 600,
               description="Fine wire detail on resolved strands",
               inputs=[phase_input, detail_input], output_type=unreal.CustomMaterialOutputType.CMOT_FLOAT3,
               code="""
float phase = WireUV.x / 2.1 + WireUV.y * 3.0;
float resolved = Detail * (1.0 - smoothstep(0.22, 0.75, fwidth(phase)));
float slope = resolved * sin(phase * 6.2831853);
return normalize(float3(0.15 * slope, 0.17 * slope, 1.0));
""")
    connect(uv, lay, "WireUV")
    connect(variation, lay, "Detail", "B")
    output(lay, unreal.MaterialProperty.MP_NORMAL)
    EDIT.delete_unused_expressions(mat)
    LIBRARY.set_metadata_tag(mat, version, "3")
    finish(mat)


def rope_material():
    mat = material("M_FerrataWebbing")
    if not mat:
        return
    uv = node(mat, unreal.MaterialExpressionTextureCoordinate, -900, 0)
    scale = node(mat, unreal.MaterialExpressionMultiply, -720, 0)
    connect(uv, scale, "A")
    connect(scalar(mat, 36.0, -900, 180), scale, "B")
    wave = node(mat, unreal.MaterialExpressionSine, -520, 0)
    connect(scale, wave, "")
    strand = node(mat, unreal.MaterialExpressionComponentMask, -350, 0, r=False, g=True, b=False, a=False)
    connect(wave, strand, "")
    absolute = node(mat, unreal.MaterialExpressionAbs, -180, 0)
    connect(strand, absolute, "")
    mix = node(mat, unreal.MaterialExpressionLinearInterpolate, 20, 0)
    connect(color(mat, (0.018, 0.023, 0.027), -180, 150), mix, "A")
    connect(color(mat, (0.072, 0.082, 0.087), -180, 300), mix, "B")
    connect(absolute, mix, "Alpha")
    output(mix, unreal.MaterialProperty.MP_BASE_COLOR)
    output(scalar(mat, 0.8, 20, 400), unreal.MaterialProperty.MP_ROUGHNESS)
    finish(mat)


def harness_fabric_material():
    mat = material("M_HarnessFabric")
    if not mat:
        return
    uv = node(mat, unreal.MaterialExpressionTextureCoordinate, -740, -140)
    coordinates = unreal.CustomInput()
    coordinates.set_editor_property("input_name", "ClothUV")
    weave = node(mat, unreal.MaterialExpressionCustom, -470, -140,
                 description="Fine weave for cloth measured in centimeters",
                 output_type=unreal.CustomMaterialOutputType.CMOT_FLOAT3, inputs=[coordinates], code="""
float2 phase = ClothUV * float2(106.81, 87.96);
float fade = 1.0 - smoothstep(0.9, 2.9, max(fwidth(phase.x), fwidth(phase.y)));
float warp = sin(phase.x) * (0.66 + 0.34 * cos(phase.y * 0.5));
float weft = sin(phase.y) * (0.66 + 0.34 * cos(phase.x * 0.5));
return normalize(float3(-0.18 * fade * float2(warp, weft), 1.0));
""")
    connect(uv, weave, "ClothUV")
    output(weave, unreal.MaterialProperty.MP_NORMAL)
    tint = node(mat, unreal.MaterialExpressionVertexColor, -470, 140)
    output(tint, unreal.MaterialProperty.MP_BASE_COLOR)
    output(scalar(mat, 0.81, -470, 360), unreal.MaterialProperty.MP_ROUGHNESS)
    finish(mat)


def mountain_material(rock, forest):
    mat = material("M_PicosMountain")
    if not mat:
        return
    vertex = node(mat, unreal.MaterialExpressionVertexColor, -1100, -300)
    colors = []
    normals = []
    for row, (textures, tint) in enumerate(((forest, (0.65, 1.0, 0.45)),
                                            (rock, (0.86, 0.88, 0.88)))):
        sample = node(mat, unreal.MaterialExpressionTextureSample, -1100, row * 330,
                      texture=textures["color"])
        tinted = node(mat, unreal.MaterialExpressionMultiply, -800, row * 330)
        connect(sample, tinted, "A", "RGB")
        connect(color(mat, tint, -1100, row * 330 + 150), tinted, "B")
        colors.append(tinted)
        normals.append(node(mat, unreal.MaterialExpressionTextureSample, -800, 800 + row * 220,
                            texture=textures["normal"], sampler_type=unreal.MaterialSamplerType.SAMPLERTYPE_NORMAL))
    base = node(mat, unreal.MaterialExpressionLinearInterpolate, -480, 0)
    connect(colors[0], base, "A")
    connect(colors[1], base, "B")
    connect(vertex, base, "Alpha", "R")
    varied = node(mat, unreal.MaterialExpressionMultiply, -200, 0)
    connect(base, varied, "A")
    connect(vertex, varied, "B", "G")
    output(varied, unreal.MaterialProperty.MP_BASE_COLOR)
    normal = node(mat, unreal.MaterialExpressionLinearInterpolate, -480, 700)
    connect(normals[0], normal, "A", "RGB")
    connect(normals[1], normal, "B", "RGB")
    connect(vertex, normal, "Alpha", "R")
    normalized = node(mat, unreal.MaterialExpressionNormalize, -200, 700)
    connect(normal, normalized, "")
    output(normalized, unreal.MaterialProperty.MP_NORMAL)
    output(scalar(mat, 0.88, -200, 900), unreal.MaterialProperty.MP_ROUGHNESS)
    finish(mat)


def river_material():
    mat = material("M_River")
    if not mat:
        return
    output(color(mat, (0.018, 0.065, 0.073), -300, -300), unreal.MaterialProperty.MP_BASE_COLOR)
    output(scalar(mat, 0.13, -300, -180), unreal.MaterialProperty.MP_ROUGHNESS)
    output(scalar(mat, 0.65, -300, -60), unreal.MaterialProperty.MP_SPECULAR)
    uv = node(mat, unreal.MaterialExpressionTextureCoordinate, -1250, 200)
    time = node(mat, unreal.MaterialExpressionTime, -1250, 600)
    waves = []
    for axis in range(2):
        coord = node(mat, unreal.MaterialExpressionComponentMask, -1050, 200 + axis * 400,
                     r=axis == 0, g=axis == 1, b=False, a=False)
        connect(uv, coord, "")
        frequency = node(mat, unreal.MaterialExpressionMultiply, -850, 200 + axis * 400)
        connect(coord, frequency, "A")
        connect(scalar(mat, 3.0 + axis, -1050, 320 + axis * 400), frequency, "B")
        speed = node(mat, unreal.MaterialExpressionMultiply, -850, 350 + axis * 400)
        connect(time, speed, "A")
        connect(scalar(mat, 0.10 if axis == 0 else -0.14, -1050, 450 + axis * 400), speed, "B")
        phase = node(mat, unreal.MaterialExpressionAdd, -650, 200 + axis * 400)
        connect(frequency, phase, "A")
        connect(speed, phase, "B")
        wave = node(mat, unreal.MaterialExpressionSine, -450, 200 + axis * 400)
        connect(phase, wave, "")
        strength = node(mat, unreal.MaterialExpressionMultiply, -250, 200 + axis * 400)
        connect(wave, strength, "A")
        connect(scalar(mat, 0.055, -450, 340 + axis * 400), strength, "B")
        waves.append(strength)
    xy = node(mat, unreal.MaterialExpressionAppendVector, -20, 400)
    connect(waves[0], xy, "A")
    connect(waves[1], xy, "B")
    xyz = node(mat, unreal.MaterialExpressionAppendVector, 180, 400)
    connect(xy, xyz, "A")
    connect(scalar(mat, 1.0, -20, 650), xyz, "B")
    normal = node(mat, unreal.MaterialExpressionNormalize, 380, 400)
    connect(xyz, normal, "")
    output(normal, unreal.MaterialProperty.MP_NORMAL)
    finish(mat)


def build_materials():
    for folder in ("/Game/Textures", "/Game/Materials"):
        LIBRARY.make_directory(folder)
    maps = {}
    for asset, prefix, resolution in (("rock_boulder_dry", "T_Limestone", "4k"),
                                      ("forrest_ground_01", "T_ForestGround", "2k")):
        textures = {}
        for kind, suffix, destination in (("color", "diff", "BaseColor"),
                                          ("normal", "nor_dx", "Normal"),
                                          ("roughness", "rough", "Roughness")):
            path = f"Assets/Source/{asset}/{asset}_{suffix}_{resolution}.jpg"
            textures[kind] = import_texture(path, f"{prefix}_{destination}", kind)
        maps[asset] = textures
    scanned_material("M_Limestone", maps["rock_boulder_dry"])
    scanned_material("M_Terrain", maps["forrest_ground_01"])
    mountain_material(maps["rock_boulder_dry"], maps["forrest_ground_01"])
    river_material()
    solid_material("M_Steel", (0.56, 0.59, 0.61), 0.22, 0.9)
    staple_steel_material()
    wire_rope_material()
    solid_material("M_Rust", (0.30, 0.085, 0.025), 0.88, 0.15)
    solid_material("M_Glove", (0.025, 0.030, 0.033), 0.8)
    solid_material("M_ClimbingGlove", (0.10, 0.14, 0.12), 0.72)
    solid_material("M_FerrataLeftClip", (0.38, 0.57, 0.022), 0.28, 0.72)
    solid_material("M_FerrataRightClip", (0.48, 0.59, 0.032), 0.29, 0.72)
    solid_material("M_Vegetation", (0.2, 0.3, 0.1), 0.92, vertex_color=True)
    rope_material()
    harness_fabric_material()
    rain = material("M_Rain", translucent=True)
    if rain:
        output(color(rain, (0.32, 0.40, 0.47), -300, 0), unreal.MaterialProperty.MP_EMISSIVE_COLOR)
        output(scalar(rain, 0.22, -300, 180), unreal.MaterialProperty.MP_OPACITY)
        finish(rain)
    unreal.log("Camaleno materials ready: scanned rock/ground, wetness, steel, rope, harness, glove, vegetation and rain.")


if __name__ == "__main__":
    build_materials()
