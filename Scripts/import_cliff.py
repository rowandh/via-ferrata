"""Import the licensed Quixel limestone scan; run in Unreal Editor Python.

Existing assets are preserved. A later Raw download becomes a separate mesh,
preferred automatically by FerrataScannedCliff, without overwriting artist edits.
"""
from pathlib import Path
import json
import runpy
import unreal

ROOT = Path(unreal.Paths.project_dir()).resolve()
SOURCE = ROOT / "Assets/Source/quarry_cliff"
DESTINATION = "/Game/Scans/QuarryCliff"
LIBRARY = unreal.EditorAssetLibrary
CAMALENO_STONE = "/Game/Materials/M_CamalenoClimbingStone"
STONE_FINISH = "CamalenoStoneFinish"
STONE_ROUGHNESS_OUTPUT = "StoneRoughness"


def add_micro_surface(mat, helpers):
    """Add subtle surface response, without altering the authored photographic color."""
    edit = unreal.MaterialEditingLibrary
    if "CliffMicroUVRepeat" in {str(n) for n in edit.get_scalar_parameter_names(mat)}:
        unreal.log("Cliff micro-surface branch exists; preserving its tuning.")
        return
    micro_normal = unreal.load_asset("/Game/Textures/T_Limestone_Normal")
    micro_roughness = unreal.load_asset("/Game/Textures/T_Limestone_Roughness")
    blend_function = unreal.load_asset(
        "/Engine/Functions/Engine_MaterialFunctions02/Utility/BlendAngleCorrectedNormals")
    if not micro_normal or not micro_roughness or not blend_function:
        raise RuntimeError("Cliff detail requires the prepared rock scan maps and engine normal-blend function")
    normal_property = unreal.MaterialProperty.MP_NORMAL
    rough_property = unreal.MaterialProperty.MP_ROUGHNESS
    primary_normal = edit.get_material_property_input_node(mat, normal_property)
    primary_roughness = edit.get_material_property_input_node(mat, rough_property)
    normal_pin = edit.get_material_property_input_node_output_name(mat, normal_property)
    rough_pin = edit.get_material_property_input_node_output_name(mat, rough_property)
    if not primary_normal or not primary_roughness:
        raise RuntimeError("Cliff primary normal/roughness graph is missing; refusing to replace it")
    node, connect = helpers["node"], helpers["connect"]
    scalar, color, output = helpers["scalar"], helpers["color"], helpers["output"]

    world = node(mat, unreal.MaterialExpressionWorldPosition, -1500, 1100)
    camera = node(mat, unreal.MaterialExpressionCameraPositionWS, -1500, 1280)
    distance = node(mat, unreal.MaterialExpressionDistance, -1270, 1100)
    connect(world, distance, "A")
    connect(camera, distance, "B")
    remaining = node(mat, unreal.MaterialExpressionSubtract, -1040, 1100)
    connect(scalar(mat, 250.0, -1270, 1450), remaining, "A")
    connect(distance, remaining, "B")
    fade = node(mat, unreal.MaterialExpressionDivide, -810, 1100)
    connect(remaining, fade, "A")
    connect(scalar(mat, 150.0, -1040, 1450), fade, "B")
    weight = node(mat, unreal.MaterialExpressionSaturate, -580, 1100)
    connect(fade, weight, "")

    uv = node(mat, unreal.MaterialExpressionTextureCoordinate, -1500, 1750, coordinate_index=0)
    # Raw UVs measured over the placed route average 243 px/m at 8192 pixels.
    # Repeating UV0 84 times gives ~0.40 m repeats (~0.34–0.52 m over local UV stretch).
    # shortcut: UV islands vary in density; this is art-directed microdetail, not recovered scan resolution.
    repeat = node(mat, unreal.MaterialExpressionScalarParameter, -1500, 1930,
                  parameter_name="CliffMicroUVRepeat", default_value=84.0)
    tiled = node(mat, unreal.MaterialExpressionMultiply, -1270, 1750)
    connect(uv, tiled, "A")
    connect(repeat, tiled, "B")
    detail_normal = node(mat, unreal.MaterialExpressionTextureSample, -1040, 1750,
                         texture=micro_normal, sampler_type=unreal.MaterialSamplerType.SAMPLERTYPE_NORMAL)
    detail_roughness = node(mat, unreal.MaterialExpressionTextureSample, -1040, 2300,
                            texture=micro_roughness, sampler_type=unreal.MaterialSamplerType.SAMPLERTYPE_MASKS)
    connect(tiled, detail_normal, "")
    connect(tiled, detail_roughness, "")

    strength = node(mat, unreal.MaterialExpressionScalarParameter, -580, 1450,
                    parameter_name="CliffMicroNormalStrength", default_value=0.18)
    normal_weight = node(mat, unreal.MaterialExpressionMultiply, -350, 1450)
    connect(weight, normal_weight, "A")
    connect(strength, normal_weight, "B")
    attenuated = node(mat, unreal.MaterialExpressionLinearInterpolate, -120, 1750)
    connect(color(mat, (0.0, 0.0, 1.0), -350, 1930), attenuated, "A")
    connect(detail_normal, attenuated, "B", "RGB")
    connect(normal_weight, attenuated, "Alpha")
    normalized_detail = node(mat, unreal.MaterialExpressionNormalize, 110, 1750)
    connect(attenuated, normalized_detail, "")
    blended = node(mat, unreal.MaterialExpressionMaterialFunctionCall, 340, 1750)
    if not blended.set_material_function(blend_function):
        raise RuntimeError("Could not initialize engine angle-corrected normal function")
    connect(primary_normal, blended, "BaseNormal", normal_pin)
    connect(normalized_detail, blended, "AdditionalNormal")
    normalized = node(mat, unreal.MaterialExpressionNormalize, 570, 1750)
    connect(blended, normalized, "")

    centered = node(mat, unreal.MaterialExpressionSubtract, -810, 2300)
    connect(detail_roughness, centered, "A", "R")
    # Linear mean measured from the source JPEG; zero-mean variation retains macro roughness.
    connect(scalar(mat, 0.6335, -1040, 2540), centered, "B")
    rough_weight = node(mat, unreal.MaterialExpressionMultiply, -580, 2300)
    connect(weight, rough_weight, "A")
    connect(scalar(mat, 0.25, -810, 2540), rough_weight, "B")
    variation = node(mat, unreal.MaterialExpressionMultiply, -350, 2300)
    connect(centered, variation, "A")
    connect(rough_weight, variation, "B")
    rough = node(mat, unreal.MaterialExpressionAdd, -120, 2300)
    connect(primary_roughness, rough, "A", rough_pin)
    connect(variation, rough, "B")
    bounded = node(mat, unreal.MaterialExpressionSaturate, 110, 2300)
    connect(rough, bounded, "")
    output(normalized, normal_property)
    output(bounded, rough_property)
    helpers["finish"](mat)
    unreal.log("Cliff micro-surface added: approximate 40cm scan repeat, 18% normal strength, 100–250cm fade; authored color unchanged.")


def import_mesh(source, name, raw=False):
    destination = DESTINATION + "/" + name
    if LIBRARY.does_asset_exist(destination):
        return unreal.load_asset(destination)
    options = unreal.FbxImportUI()
    for key, value in {"import_mesh": True, "import_as_skeletal": False,
                       "import_materials": False, "import_textures": False,
                       "automated_import_should_detect_type": False,
                       "mesh_type_to_import": unreal.FBXImportType.FBXIT_STATIC_MESH}.items():
        options.set_editor_property(key, value)
    data = options.get_editor_property("static_mesh_import_data")
    for key, value in {"convert_scene": False, "convert_scene_unit": True,
                       "coordinate_system_policy": unreal.CoordinateSystemPolicy.KEEP_XYZ_AXES,
                       "combine_meshes": True, "auto_generate_collision": False,
                       "build_nanite": raw, "generate_lightmap_u_vs": False,
                       "normal_import_method": unreal.FBXNormalImportMethod.FBXNIM_IMPORT_NORMALS}.items():
        data.set_editor_property(key, value)
    task = unreal.AssetImportTask()
    for key, value in {"filename": str(source), "destination_path": DESTINATION,
                       "destination_name": name, "automated": True, "save": True,
                       "replace_existing": False, "factory": unreal.FbxFactory(),
                       "options": options}.items():
        task.set_editor_property(key, value)
    unreal.AssetToolsHelpers.get_asset_tools().import_asset_tasks([task])
    mesh = unreal.load_asset(destination)
    if not isinstance(mesh, unreal.StaticMesh):
        raise RuntimeError(f"Cliff import failed: {destination}")
    bounds = mesh.get_bounds().box_extent
    # Known source dimensions validate that importer axis conversion stayed disabled.
    if not (600 < bounds.x < 750 and 650 < bounds.y < 800 and 400 < bounds.z < 550):
        raise RuntimeError(f"Unexpected cliff axes/scale: {bounds}. Expected Y-up FBX in centimetres.")
    body = mesh.get_editor_property("body_setup")
    body.set_editor_property("collision_trace_flag", unreal.CollisionTraceFlag.CTF_USE_COMPLEX_AS_SIMPLE)
    body.set_editor_property("double_sided_geometry", True)
    mesh.set_material(0, unreal.load_asset("/Game/Materials/M_QuarryCliffRaw" if raw else "/Game/Materials/M_QuarryCliff"))
    LIBRARY.save_loaded_asset(mesh)
    return mesh


def add_micro_color(mat, helpers):
    """Add bounded neutral mineral grain after the existing authored color/wetness graph."""
    edit = unreal.MaterialEditingLibrary
    if "CliffMicroColorStrength" in {str(n) for n in edit.get_scalar_parameter_names(mat)}:
        unreal.log("Cliff micro-color branch exists; preserving its tuning.")
        return
    micro_color = unreal.load_asset("/Game/Textures/T_Limestone_BaseColor")
    micro_normal = unreal.load_asset("/Game/Textures/T_Limestone_Normal")
    if not micro_color or not micro_normal:
        raise RuntimeError("Cliff grain requires the prepared CC0 Rock Boulder Dry maps")
    tiled = None
    for expression in edit.get_material_expressions(mat):
        if isinstance(expression, unreal.MaterialExpressionTextureSample) and expression.get_editor_property("texture") == micro_normal:
            inputs = edit.get_inputs_for_material_expression(mat, expression)
            tiled = inputs[0] if inputs else None
            break
    if not tiled:
        raise RuntimeError("Cliff grain must share the existing micro-normal UV graph")
    base_property = unreal.MaterialProperty.MP_BASE_COLOR
    primary_color = edit.get_material_property_input_node(mat, base_property)
    primary_pin = edit.get_material_property_input_node_output_name(mat, base_property)
    if not primary_color:
        raise RuntimeError("Cliff authored base color graph is missing; refusing to replace it")
    node, connect, scalar, color, output = (helpers[n] for n in ("node", "connect", "scalar", "color", "output"))

    samples = []
    for index, bias in enumerate((0, 3)):
        sample = node(mat, unreal.MaterialExpressionTextureSample, -1500, 2900 + index * 270,
                      texture=micro_color, sampler_type=unreal.MaterialSamplerType.SAMPLERTYPE_COLOR,
                      mip_value_mode=unreal.TextureMipValueMode.TMVM_MIP_BIAS,
                      const_mip_value=bias, automatic_view_mip_bias=False)
        connect(tiled, sample, "")
        samples.append(sample)
    high_pass = node(mat, unreal.MaterialExpressionSubtract, -1220, 2900)
    connect(samples[0], high_pass, "A", "RGB")
    connect(samples[1], high_pass, "B", "RGB")
    luminance = node(mat, unreal.MaterialExpressionDotProduct, -980, 2900)
    connect(high_pass, luminance, "A")
    connect(color(mat, (0.2126, 0.7152, 0.0722), -1220, 3450), luminance, "B")
    bounded = node(mat, unreal.MaterialExpressionClamp, -740, 2900,
                   min_default=-0.15, max_default=0.15)
    connect(luminance, bounded, "")
    strength = node(mat, unreal.MaterialExpressionScalarParameter, -980, 3450,
                    parameter_name="CliffMicroColorStrength", default_value=1.0)
    safe_strength = node(mat, unreal.MaterialExpressionSaturate, -740, 3450)
    connect(strength, safe_strength, "")

    # Match the existing micro-normal/roughness fade exactly: full below1m, none beyond2.5m.
    world = node(mat, unreal.MaterialExpressionWorldPosition, -1500, 3800)
    camera = node(mat, unreal.MaterialExpressionCameraPositionWS, -1500, 3980)
    distance = node(mat, unreal.MaterialExpressionDistance, -1260, 3800)
    connect(world, distance, "A")
    connect(camera, distance, "B")
    remaining = node(mat, unreal.MaterialExpressionSubtract, -1020, 3800)
    connect(scalar(mat, 250.0, -1260, 4170), remaining, "A")
    connect(distance, remaining, "B")
    fade = node(mat, unreal.MaterialExpressionDivide, -780, 3800)
    connect(remaining, fade, "A")
    connect(scalar(mat, 150.0, -1020, 4170), fade, "B")
    weight = node(mat, unreal.MaterialExpressionSaturate, -540, 3800)
    connect(fade, weight, "")
    amount = node(mat, unreal.MaterialExpressionMultiply, -300, 3450)
    connect(safe_strength, amount, "A")
    connect(weight, amount, "B")
    variation = node(mat, unreal.MaterialExpressionMultiply, -60, 2900)
    connect(bounded, variation, "A")
    connect(amount, variation, "B")
    multiplier = node(mat, unreal.MaterialExpressionAdd, 180, 2900)
    connect(scalar(mat, 1.0, -60, 3190), multiplier, "A")
    connect(variation, multiplier, "B")
    detailed_color = node(mat, unreal.MaterialExpressionMultiply, 420, 2900)
    connect(primary_color, detailed_color, "A", primary_pin)
    connect(multiplier, detailed_color, "B")
    output(detailed_color, base_property)
    helpers["finish"](mat)
    unreal.log("Cliff micro-color added: shared micro UV, mip0-minus-mip3 luminance, multiplier0.85–1.15, 100–250cm fade. Strength0 restores authored color.")


def prepare_camaleno_stone(helpers):
    """Derive the playable wall finish from the prepared Raw material graph."""
    edit = unreal.MaterialEditingLibrary
    mat = (unreal.load_asset(CAMALENO_STONE) if LIBRARY.does_asset_exist(CAMALENO_STONE)
           else LIBRARY.duplicate_asset("/Game/Materials/M_QuarryCliffRaw", CAMALENO_STONE))
    if not isinstance(mat, unreal.Material):
        raise RuntimeError("Could not load or derive the Camaleño climbing stone material")

    color_property = unreal.MaterialProperty.MP_BASE_COLOR
    rough_property = unreal.MaterialProperty.MP_ROUGHNESS
    base = edit.get_material_property_input_node(mat, color_property)
    rough = edit.get_material_property_input_node(mat, rough_property)
    base_pin = edit.get_material_property_input_node_output_name(mat, color_property)
    rough_pin = edit.get_material_property_input_node_output_name(mat, rough_property)
    if STONE_FINISH in {str(name) for name in edit.get_scalar_parameter_names(mat)}:
        if (isinstance(base, unreal.MaterialExpressionCustom) and base == rough
                and rough_pin == STONE_ROUGHNESS_OUTPUT):
            return
        raise RuntimeError("Camaleño climbing stone graph is incomplete")

    # The Raw graph multiplies its weathered scan color by the existing distance-faded grain.
    inputs = edit.get_inputs_for_material_expression(mat, base) if base else []
    if (not isinstance(base, unreal.MaterialExpressionMultiply) or len(inputs) != 2
            or not isinstance(inputs[1], unreal.MaterialExpressionAdd) or not rough):
        raise RuntimeError("Camaleño climbing stone requires the prepared Raw micro-grain graph")
    wetness = next((expression for expression in edit.get_material_expressions(mat)
                    if isinstance(expression, unreal.MaterialExpressionScalarParameter)
                    and str(expression.get_editor_property("parameter_name")) == "Wetness"), None)
    if not wetness:
        raise RuntimeError("Camaleño climbing stone requires the Raw Wetness parameter")

    node, connect, output = (helpers[name] for name in ("node", "connect", "output"))
    strength = node(mat, unreal.MaterialExpressionScalarParameter, 260, 3590,
                    parameter_name=STONE_FINISH, default_value=1.0)
    sources = (("ScanColor", base, base_pin), ("ScanRoughness", rough, rough_pin),
               ("Grain", inputs[1], ""), ("Wet", wetness, ""), ("Finish", strength, ""))
    ports = []
    for name, _, _ in sources:
        port = unreal.CustomInput()
        port.set_editor_property("input_name", name)
        ports.append(port)
    types = unreal.CustomMaterialOutputType
    stone_roughness = unreal.CustomOutput()
    stone_roughness.set_editor_property("output_name", STONE_ROUGHNESS_OUTPUT)
    stone_roughness.set_editor_property("output_type", types.CMOT_FLOAT1)
    # The operator photos show neutral limestone with warmer buff patches. Preserve scan
    # luminance across that palette, then bring out the existing close-up mineral grain.
    stone = node(mat, unreal.MaterialExpressionCustom, 700, 2900,
                 description="Weathered limestone and buff mineral patches", code="""
float y = dot(ScanColor,float3(.2126,.7152,.0722));
float warmth = (ScanColor.r-ScanColor.b)/max(y,.001);
float buff = smoothstep(.72,1.10,warmth);
float correction = smoothstep(.12,.36,warmth)*lerp(.54,.29,buff);
float3 mineral = lerp(ScanColor,y*float3(.985,1.0,1.044),correction);
float grain = Grain-1.0;
mineral *= 1.0+lerp(.42,.26,buff)*grain;

float strength = saturate(Finish);
float dryDelta = lerp(-.088,-.040,buff)-.23*grain;
float rough = saturate(ScanRoughness+(1.0-saturate(Wet))*dryDelta);
StoneRoughness = lerp(ScanRoughness,rough,strength);
return lerp(ScanColor,saturate(mineral),strength);
""", inputs=ports, output_type=types.CMOT_FLOAT3, additional_outputs=[stone_roughness])
    for name, source, pin in sources:
        connect(source, stone, name, pin)
    output(stone, color_property)
    output(stone, rough_property, STONE_ROUGHNESS_OUTPUT)
    helpers["finish"](mat)


def prepare():
    high = SOURCE / "Quarry_Cliff_ubhvccfda_High.fbx"
    if not high.is_file():
        raise FileNotFoundError(f"Restore the Fab download recorded in research/cliff.json: {high}")
    helpers = runpy.run_path(str(ROOT / "Scripts/create_materials.py"))
    textures = {}
    for kind, suffix in (("color", "BaseColor"), ("normal", "Normal"), ("roughness", "Roughness")):
        path = SOURCE / f"Quarry_Cliff_ubhvccfda_High_4K_{suffix}.jpg"
        textures[kind] = helpers["import_texture"](str(path.relative_to(ROOT)), "T_QuarryCliff_" + suffix, kind)
    helpers["scanned_material"]("M_QuarryCliff", textures)
    LIBRARY.make_directory(DESTINATION)
    mesh = import_mesh(high, "SM_QuarryCliffHigh")
    raw_files = sorted(SOURCE.rglob("*Raw*.fbx"))
    if raw_files:
        textures = {}
        for kind, suffix in (("color", "BaseColor"), ("normal", "Normal"), ("roughness", "Roughness")):
            path = raw_files[0].parent / f"Quarry_Cliff_ubhvccfda_Raw_8K_{suffix}.jpg"
            textures[kind] = helpers["import_texture"](str(path.relative_to(ROOT)), "T_QuarryCliffRaw_" + suffix, kind)
        helpers["scanned_material"]("M_QuarryCliffRaw", textures)
        # Usage repair is deliberately applied to existing materials as well as new imports.
        material = unreal.load_asset("/Game/Materials/M_QuarryCliffRaw")
        add_micro_surface(material, helpers)
        add_micro_color(material, helpers)
        unreal.MaterialEditingLibrary.set_base_material_usage(material, unreal.MaterialUsage.MATUSAGE_NANITE, True)
        unreal.MaterialEditingLibrary.recompile_material(material)
        LIBRARY.save_loaded_asset(material)
        prepare_camaleno_stone(helpers)
        mesh = import_mesh(raw_files[0], "SM_QuarryCliffRaw", raw=True)
    result = {"mesh": mesh.get_path_name(), "source": str(SOURCE),
              "placement": {"translation_cm": [650, 350, -112], "uniform_scale": 1.4,
                            "world_axes_from_fbx": ["-Z", "X", "Y"]}}
    status = ROOT / "Saved/cliff-import-result.json"
    status.parent.mkdir(parents=True, exist_ok=True)
    status.write_text(json.dumps(result, indent=2))
    unreal.log("VIA FERRATA: scanned cliff imported: " + mesh.get_path_name())


if __name__ == "__main__":
    prepare()
