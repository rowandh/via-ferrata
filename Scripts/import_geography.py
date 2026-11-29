"""Import the licensed PNOA orthophotos and build the georeferenced terrain material.

UV0 covers the regional image, UV1 the local image and UV2 the near image.
Detail UVs extend outside [0, 1] on outer terrain. Bounds are recorded in
research/geography-imagery.json and geography-near.json. Run inside Unreal Editor Python.
"""

from pathlib import Path
import runpy
import hashlib
import json

import unreal


HELPERS = runpy.run_path(str(Path(__file__).with_name("create_materials.py")),
                         run_name="via_ferrata_material_helpers")
import_texture = HELPERS["import_texture"]
material = HELPERS["material"]
node = HELPERS["node"]
connect = HELPERS["connect"]
output = HELPERS["output"]
scalar = HELPERS["scalar"]
finish = HELPERS["finish"]
color = HELPERS["color"]

FOREGROUND_MATERIAL = "M_CamalenoForeground"
FOREGROUND_VERSION = "6"
FOREGROUND_TAG = "VF.CamalenoForegroundVersion"
FOREGROUND_SOURCE_TAG = "VF.NearImageSHA256"


def import_geographic_texture(source, name, *, folder="/Game/Textures"):
    # Geographic bounds and pixels must change together; preserving stale imagery shifts landmarks.
    path = Path(unreal.Paths.project_dir()).resolve() / source
    digest = hashlib.sha256(path.read_bytes()).hexdigest()
    destination = folder + "/" + name
    library = unreal.EditorAssetLibrary
    texture = unreal.load_asset(destination) if library.does_asset_exist(destination) else None
    if texture and library.get_metadata_tag(texture, "VF.SourceSHA256") != digest:
        task = unreal.AssetImportTask()
        for key, value in {"filename": str(path), "destination_path": folder,
                           "destination_name": name, "automated": True, "save": True,
                           "replace_existing": True, "replace_existing_settings": False,
                           "factory": unreal.TextureFactory()}.items():
            task.set_editor_property(key, value)
        unreal.AssetToolsHelpers.get_asset_tools().import_asset_tasks([task])
        if destination not in {str(item).split(".")[0] for item in task.imported_object_paths}:
            raise RuntimeError("Geographic texture reimport did not report success: " + destination)
        texture = unreal.load_asset(destination)
    elif not texture:
        texture = import_texture(source, name, "color", folder=folder)
    if not isinstance(texture, unreal.Texture2D):
        raise RuntimeError("Geographic image is not a texture: " + destination)
    library.set_metadata_tag(texture, "VF.SourceSHA256", digest)
    return texture


def prepare_orthophoto(source, name, attribution=None, *, folder="/Game/Textures"):
    texture = import_geographic_texture(source, name, folder=folder)
    texture.set_editor_property("max_texture_size", 4096)
    texture.set_editor_property("lod_bias", 0)
    texture.set_editor_property("srgb", True)
    texture.set_editor_property("address_x", unreal.TextureAddress.TA_CLAMP)
    texture.set_editor_property("address_y", unreal.TextureAddress.TA_CLAMP)
    library = unreal.EditorAssetLibrary
    if attribution is not None:
        library.set_metadata_tag(texture, "VF.SourceAttribution", attribution)
    library.save_loaded_asset(texture)
    return texture


def custom_expression(mat, label, code, inputs, output_type, x, y, *, extra_outputs=()):
    fields = []
    for name, _, _ in inputs:
        field = unreal.CustomInput()
        field.set_editor_property("input_name", name)
        fields.append(field)
    options = {}
    if extra_outputs:
        outputs = []
        for name, kind in extra_outputs:
            field = unreal.CustomOutput()
            field.set_editor_property("output_name", name)
            field.set_editor_property("output_type", kind)
            outputs.append(field)
        options["additional_outputs"] = outputs
    expression = node(mat, unreal.MaterialExpressionCustom, x, y,
                      description=label, code=code, output_type=output_type, inputs=fields, **options)
    for name, source, pin in inputs:
        connect(source, expression, name, pin)
    return expression


def add_ground_detail(mat, near_image, *, save=True):
    """Add only surface response; the licensed geographic base color stays intact."""
    parameter = "GroundDetailMetres"
    if parameter in {str(name) for name in unreal.MaterialEditingLibrary.get_scalar_parameter_names(mat)}:
        unreal.log("Geography ground-detail branch exists; preserving its tuning.")
        return
    normal_texture = unreal.load_asset("/Game/Textures/T_ForestGround_Normal")
    roughness_texture = unreal.load_asset("/Game/Textures/T_ForestGround_Roughness")
    if not normal_texture or not roughness_texture:
        raise RuntimeError("Forest Ground normal/roughness maps must be prepared before geography")

    # The near orthophoto classifies green pixels, rather than painting detail over roads.
    near_uv = node(mat, unreal.MaterialExpressionTextureCoordinate, -1700, 3400, coordinate_index=2)
    photo = node(mat, unreal.MaterialExpressionTextureSample, -1490, 3400, texture=near_image)
    connect(near_uv, photo, "")
    red_blue = node(mat, unreal.MaterialExpressionMax, -1270, 3400)
    connect(photo, red_blue, "A", "R")
    connect(photo, red_blue, "B", "B")
    floor = node(mat, unreal.MaterialExpressionAdd, -1050, 3400)
    connect(red_blue, floor, "A")
    connect(scalar(mat, 0.005, -1270, 3550), floor, "B")
    green_ratio = node(mat, unreal.MaterialExpressionDivide, -830, 3400)
    connect(photo, green_ratio, "A", "G")
    connect(floor, green_ratio, "B")
    threshold = node(mat, unreal.MaterialExpressionSubtract, -610, 3400)
    connect(green_ratio, threshold, "A")
    connect(scalar(mat, 1.12, -830, 3550), threshold, "B")
    gain = node(mat, unreal.MaterialExpressionMultiply, -390, 3400)
    connect(threshold, gain, "A")
    connect(scalar(mat, 3.0, -610, 3550), gain, "B")
    green_mask = node(mat, unreal.MaterialExpressionSaturate, -170, 3400)
    connect(gain, green_mask, "")

    world = node(mat, unreal.MaterialExpressionWorldPosition, -1700, 3900)
    camera = node(mat, unreal.MaterialExpressionCameraPositionWS, -1700, 4070)
    distance = node(mat, unreal.MaterialExpressionDistance, -1480, 3900)
    connect(world, distance, "A")
    connect(camera, distance, "B")
    remaining = node(mat, unreal.MaterialExpressionSubtract, -1260, 3900)
    connect(scalar(mat, 20000.0, -1480, 4070), remaining, "A")
    connect(distance, remaining, "B")
    fade = node(mat, unreal.MaterialExpressionDivide, -1040, 3900)
    connect(remaining, fade, "A")
    connect(scalar(mat, 10000.0, -1260, 4070), fade, "B")
    distance_mask = node(mat, unreal.MaterialExpressionSaturate, -820, 3900)
    connect(fade, distance_mask, "")
    blend = node(mat, unreal.MaterialExpressionMultiply, 60, 3650)
    connect(green_mask, blend, "A")
    connect(distance_mask, blend, "B")

    # One scan repeat is 1.5 metres, independent of the orthophoto footprint.
    metres = node(mat, unreal.MaterialExpressionScalarParameter, -1700, 4570,
                  parameter_name=parameter, default_value=1.5)
    centimetres = node(mat, unreal.MaterialExpressionMultiply, -1480, 4570)
    connect(metres, centimetres, "A")
    connect(scalar(mat, 100.0, -1700, 4740), centimetres, "B")
    xy = node(mat, unreal.MaterialExpressionComponentMask, -1480, 4380,
              r=True, g=True, b=False, a=False)
    connect(world, xy, "")
    uv = node(mat, unreal.MaterialExpressionDivide, -1260, 4380)
    connect(xy, uv, "A")
    connect(centimetres, uv, "B")
    normal = node(mat, unreal.MaterialExpressionTextureSample, -1040, 4380,
                  texture=normal_texture, sampler_type=unreal.MaterialSamplerType.SAMPLERTYPE_NORMAL)
    roughness = node(mat, unreal.MaterialExpressionTextureSample, -1040, 4780,
                     texture=roughness_texture, sampler_type=unreal.MaterialSamplerType.SAMPLERTYPE_MASKS)
    connect(uv, normal, "")
    connect(uv, roughness, "")

    strength = node(mat, unreal.MaterialExpressionMultiply, 280, 3880)
    connect(blend, strength, "A")
    connect(scalar(mat, 0.5, 60, 4050), strength, "B")
    normal_mix = node(mat, unreal.MaterialExpressionLinearInterpolate, 500, 4200)
    connect(color(mat, (0.0, 0.0, 1.0), 280, 4380), normal_mix, "A")
    connect(normal, normal_mix, "B", "RGB")
    connect(strength, normal_mix, "Alpha")
    normalized = node(mat, unreal.MaterialExpressionNormalize, 720, 4200)
    connect(normal_mix, normalized, "")
    output(normalized, unreal.MaterialProperty.MP_NORMAL)
    roughness_mix = node(mat, unreal.MaterialExpressionLinearInterpolate, 500, 4780)
    connect(scalar(mat, 0.9, 280, 4950), roughness_mix, "A")
    connect(roughness, roughness_mix, "B", "R")
    connect(blend, roughness_mix, "Alpha")
    output(roughness_mix, unreal.MaterialProperty.MP_ROUGHNESS)
    if save:
        finish(mat)
        unreal.log("Geography ground detail added: green mask, 1.5m scan repeat, fade from 100m to 200m.")
    return uv, normal, roughness


def build_upper_rock_trial(source_material):
    """Clone accepted geography; only the opt-in section selects this experiment."""
    edit, library = unreal.MaterialEditingLibrary, unreal.EditorAssetLibrary
    destination = "/Game/Materials/M_CamalenoUpperRockTrial"
    parameter_name = "SectionRockStrength"
    mat = unreal.load_asset(destination) if library.does_asset_exist(destination) else None
    if mat:
        if (library.get_metadata_tag(mat, "VF.UpperRockTrialVersion") == "1" and
                parameter_name in {str(n) for n in edit.get_scalar_parameter_names(mat)}):
            unreal.log("Upper-section rock trial exists; preserving its material tuning.")
            return
        raise RuntimeError("Existing upper-rock trial has no completion parameter; inspect before repairing")

    properties = (unreal.MaterialProperty.MP_BASE_COLOR, unreal.MaterialProperty.MP_NORMAL,
                  unreal.MaterialProperty.MP_ROUGHNESS)
    if any(edit.get_material_property_input_node(source_material, p) is None for p in properties):
        raise RuntimeError("Geography PBR inputs missing; refusing to replace unrelated artwork")
    root = Path(unreal.Paths.project_dir()).resolve()
    source_file = root / "Content/Materials/M_CamalenoGeographyDetail.uasset"
    baseline_digest = hashlib.sha256(source_file.read_bytes()).hexdigest()
    mat = library.duplicate_asset(source_material.get_path_name().split(".")[0], destination)
    if not isinstance(mat, unreal.Material):
        raise RuntimeError("Could not duplicate the accepted geography material")
    originals = [(edit.get_material_property_input_node(mat, p),
                  edit.get_material_property_input_node_output_name(mat, p)) for p in properties]
    library.set_metadata_tag(mat, "VF.GeographyBaselineSHA256", baseline_digest)

    world = node(mat, unreal.MaterialExpressionWorldPosition, -2600, 5700)
    geometry_normal = node(mat, unreal.MaterialExpressionVertexNormalWS, -2600, 5900)
    metres = node(mat, unreal.MaterialExpressionScalarParameter, -2600, 6100,
                  parameter_name="SectionRockMetres", default_value=2.0)
    uv = custom_expression(mat, "Section rock physical scale", "return Position / max(Metres * 100.0, 1.0);",
                [("Position", world, ""), ("Metres", metres, "")],
                unreal.CustomMaterialOutputType.CMOT_FLOAT3, -2350, 5700)

    textures = [unreal.load_asset("/Game/Textures/T_Limestone_" + suffix)
                for suffix in ("BaseColor", "Normal", "Roughness")]
    if any(texture is None for texture in textures):
        raise RuntimeError("Existing limestone PBR maps must be prepared before upper-rock trial")
    samples = []
    # Three orthogonal planes: YZ, XZ, XY. Normal samples use Unreal's normal decoder.
    for axis, mask in enumerate(((False, True, True), (True, False, True), (True, True, False))):
        plane = node(mat, unreal.MaterialExpressionComponentMask, -2100, 5700 + axis * 900,
                     r=mask[0], g=mask[1], b=mask[2], a=False)
        connect(uv, plane, "")
        projected = []
        for kind, texture in enumerate(textures):
            sample = node(mat, unreal.MaterialExpressionTextureSample, -1850, 5700 + axis * 900 + kind * 260,
                          texture=texture, sampler_type=(unreal.MaterialSamplerType.SAMPLERTYPE_COLOR,
                          unreal.MaterialSamplerType.SAMPLERTYPE_NORMAL,
                          unreal.MaterialSamplerType.SAMPLERTYPE_MASKS)[kind])
            connect(plane, sample, "")
            projected.append(sample)
        samples.append(projected)

    weights = custom_expression(mat, "Section rock projection weights",
                     "float3 w = pow(abs(normalize(N)), 4.0); return w / max(dot(w, float3(1,1,1)), 0.0001);",
                     [("N", geometry_normal, "")], unreal.CustomMaterialOutputType.CMOT_FLOAT3, -1550, 5400)
    rock_outputs = []
    for kind, label in ((0, "color"), (2, "roughness")):
        rock_outputs.append(custom_expression(mat, "Section rock " + label,
            "return X * W.x + Y * W.y + Z * W.z;",
            [("X", samples[0][kind], "RGB" if kind == 0 else "R"),
             ("Y", samples[1][kind], "RGB" if kind == 0 else "R"),
             ("Z", samples[2][kind], "RGB" if kind == 0 else "R"), ("W", weights, "")],
            unreal.CustomMaterialOutputType.CMOT_FLOAT3 if kind == 0 else unreal.CustomMaterialOutputType.CMOT_FLOAT1,
            -1300, 5700 + kind * 450))
    world_normal = custom_expression(mat, "Section rock world normal", """
float3 n = normalize(N);
// Whiteout each projection against the geometry: flat normal maps return N exactly.
float3 nx = float3(n.x * X.z, n.y + X.x, n.z + X.y);
float3 ny = float3(n.x + Y.x, n.y * Y.z, n.z + Y.y);
float3 nz = float3(n.x + Z.x, n.y + Z.y, n.z * Z.z);
return normalize(nx * W.x + ny * W.y + nz * W.z);
""", [("X", samples[0][1], "RGB"), ("Y", samples[1][1], "RGB"),
       ("Z", samples[2][1], "RGB"), ("W", weights, ""), ("N", geometry_normal, "")],
        unreal.CustomMaterialOutputType.CMOT_FLOAT3, -1300, 6150)
    tangent_normal = node(mat, unreal.MaterialExpressionTransform, -1050, 6150,
        transform_source_type=unreal.MaterialVectorCoordTransformSource.TRANSFORMSOURCE_WORLD,
        transform_type=unreal.MaterialVectorCoordTransform.TRANSFORM_TANGENT)
    connect(world_normal, tangent_normal, "")

    strength = node(mat, unreal.MaterialExpressionScalarParameter, -1300, 7200,
                    parameter_name=parameter_name, default_value=0.0)
    mask = custom_expression(mat, "Section rock bounded mask", """
float slope = 1.0 - smoothstep(0.3746066, 0.5735764, abs(normalize(N).z));
float region_weight = 1.0 - smoothstep(3500.0, 4500.0, length(Position - float3(0,0,400)));
float green = smoothstep(1.05, 1.25, Photo.g / max(max(Photo.r, Photo.b), 0.005));
return saturate(Strength) * slope * region_weight * (1.0 - green);
""", [("N", geometry_normal, ""), ("Position", world, ""),
       ("Photo", originals[0][0], originals[0][1]), ("Strength", strength, "")],
        unreal.CustomMaterialOutputType.CMOT_FLOAT1, -1000, 7150)
    for index, replacement in enumerate((rock_outputs[0], tangent_normal, rock_outputs[1])):
        blended = node(mat, unreal.MaterialExpressionLinearInterpolate, -550, 5700 + index * 450)
        connect(originals[index][0], blended, "A", originals[index][1])
        connect(replacement, blended, "B")
        connect(mask, blended, "Alpha")
        output(blended, properties[index])
    library.set_metadata_tag(mat, "VF.UpperRockTrialVersion", "1")
    finish(mat)
    report = {"material": destination, "baseline_sha256": baseline_digest,
              "default_strength": 0.0, "repeat_m": 2.0, "full_radius_m": 35,
              "outer_radius_m": 45, "center_section_cm": [0, 0, 400],
              "slope_fade_degrees": [55, 68], "green_ratio_fade": [1.05, 1.25],
              "native_validation": "Pending: shader compile, mask coverage, seams, color match, frame pacing."}
    (root / "Saved/upper-rock-material-result.json").write_text(json.dumps(report, indent=2) + "\n")
    unreal.log("Created separate upper-section rock trial; accepted geography material unchanged.")


def wire_orthophotos(mat, textures, *, midfield=None):
    """Blend nested orthophotos, optionally registering the Camaleño midfield crop to UV2."""
    mat.set_editor_property("shading_model", unreal.MaterialShadingModel.MSM_DEFAULT_LIT)
    mat.set_editor_property("blend_mode", unreal.BlendMode.BLEND_OPAQUE)

    uv = node(mat, unreal.MaterialExpressionTextureCoordinate, -1500, -350, coordinate_index=0)
    base = node(mat, unreal.MaterialExpressionTextureSample, -1030, -350, texture=textures[0])
    connect(uv, base, "")
    base_pin = "RGB"
    layers = [(texture, channel, None) for channel, texture in enumerate(textures[1:], start=1)]
    if midfield is not None:
        texture, scale, offset = midfield
        layers.insert(1, (texture, 2, (scale, offset)))
    for row, (texture, channel, registration) in enumerate(layers):
        y = row * 1400
        uv = node(mat, unreal.MaterialExpressionTextureCoordinate, -1750, y, coordinate_index=channel)
        if registration is not None:
            scale, offset = registration
            uv = custom_expression(mat, "Midfield image registered against the near crop",
                                   f"return NearUV * float2({scale[0]:.9f},{scale[1]:.9f}) + "
                                   f"float2({offset[0]:.9f},{offset[1]:.9f});", [("NearUV", uv, "")],
                                   unreal.CustomMaterialOutputType.CMOT_FLOAT2, -1500, y)
        clamped = node(mat, unreal.MaterialExpressionSaturate, -1260, y)
        connect(uv, clamped, "")
        detail = node(mat, unreal.MaterialExpressionTextureSample, -1030, y, texture=texture)
        connect(clamped, detail, "")

        # min(u, 1-u, v, 1-v) is negative outside this image's footprint.
        axes = []
        for axis in range(2):
            coord = node(mat, unreal.MaterialExpressionComponentMask, -1260, y + 350 + axis * 400,
                         r=axis == 0, g=axis == 1, b=False, a=False)
            connect(uv, coord, "")
            opposite = node(mat, unreal.MaterialExpressionOneMinus, -1030, y + 450 + axis * 400)
            connect(coord, opposite, "")
            nearest = node(mat, unreal.MaterialExpressionMin, -790, y + 350 + axis * 400)
            connect(coord, nearest, "A")
            connect(opposite, nearest, "B")
            axes.append(nearest)
        distance = node(mat, unreal.MaterialExpressionMin, -550, y + 450)
        connect(axes[0], distance, "A")
        connect(axes[1], distance, "B")
        fade = node(mat, unreal.MaterialExpressionMultiply, -320, y + 450)
        connect(distance, fade, "A")
        connect(scalar(mat, 1.0 / 0.02, -550, y + 680), fade, "B")
        alpha = node(mat, unreal.MaterialExpressionSaturate, -100, y + 450)
        connect(fade, alpha, "")
        if registration is not None:
            strength = node(mat, unreal.MaterialExpressionScalarParameter, -105, y + 660,
                            parameter_name="MidfieldStrength", default_value=1.0)
            weighted = custom_expression(mat, "Independent midfield image strength",
                                         "return Coverage * saturate(Strength);",
                                         [("Coverage", alpha, ""), ("Strength", strength, "")],
                                         unreal.CustomMaterialOutputType.CMOT_FLOAT1, 150, y + 450)
            alpha = weighted

        blended = node(mat, unreal.MaterialExpressionLinearInterpolate, 150, y)
        connect(base, blended, "A", base_pin)
        connect(detail, blended, "B", "RGB")
        connect(alpha, blended, "Alpha")
        base, base_pin = blended, ""
    output(base, unreal.MaterialProperty.MP_BASE_COLOR)
    output(scalar(mat, 0.9, 150, 150), unreal.MaterialProperty.MP_ROUGHNESS)
    output(scalar(mat, 0.1, 150, 300), unreal.MaterialProperty.MP_SPECULAR)


def adjust_starting_soil(mat):
    edit = unreal.MaterialEditingLibrary
    scale_name = "SoilAlbedoScale"
    if scale_name in {str(name) for name in edit.get_scalar_parameter_names(mat)}:
        return
    blend = edit.get_material_property_input_node(mat, unreal.MaterialProperty.MP_BASE_COLOR)
    inputs = edit.get_inputs_for_material_expression(mat, blend) if blend else []
    if not isinstance(blend, unreal.MaterialExpressionLinearInterpolate) or len(inputs) != 3 or \
            not isinstance(inputs[1], unreal.MaterialExpressionTextureSample):
        raise RuntimeError("Starting ground color blend is incomplete")
    multiplier = node(mat, unreal.MaterialExpressionScalarParameter, -1100, 5750,
                      parameter_name=scale_name, default_value=0.40)
    soil = node(mat, unreal.MaterialExpressionMultiply, -660, 5250)
    connect(inputs[1], soil, "A", "RGB")
    connect(multiplier, soil, "B")
    connect(soil, blend, "B")
    finish(mat)


def build_starting_ground(textures):
    """Blend the fine forest-floor scan into the footprint's georeferenced color."""
    maps = [unreal.load_asset("/Game/Textures/T_ForestGround_" + suffix)
            for suffix in ("BaseColor", "Normal", "Roughness")]
    if not all(maps):
        raise RuntimeError("Starting ground needs the existing Forest Ground scans")
    mat = material("M_CamalenoStartingGround")
    if not mat:
        adjust_starting_soil(unreal.load_asset("/Game/Materials/M_CamalenoStartingGround"))
        return
    wire_orthophotos(mat, textures)
    add_ground_detail(mat, textures[2])

    world = node(mat, unreal.MaterialExpressionWorldPosition, -1550, 5200)
    plane = node(mat, unreal.MaterialExpressionComponentMask, -1340, 5200, r=True, g=True, b=False, a=False)
    connect(world, plane, "")
    uv = node(mat, unreal.MaterialExpressionMultiply, -1130, 5200)
    connect(plane, uv, "A")
    connect(scalar(mat, 1.0 / 115.0, -1350, 5340), uv, "B")
    coverage = node(mat, unreal.MaterialExpressionVertexColor, -880, 5200)
    props = (unreal.MaterialProperty.MP_BASE_COLOR, unreal.MaterialProperty.MP_NORMAL,
             unreal.MaterialProperty.MP_ROUGHNESS)
    samplers = (unreal.MaterialSamplerType.SAMPLERTYPE_COLOR, unreal.MaterialSamplerType.SAMPLERTYPE_NORMAL,
                unreal.MaterialSamplerType.SAMPLERTYPE_MASKS)
    edit = unreal.MaterialEditingLibrary
    for row, (prop, texture, sampler, channel) in enumerate(zip(props, maps, samplers, ("RGB", "RGB", "R"))):
        y = 5410 + 300 * row
        original = edit.get_material_property_input_node(mat, prop)
        original_pin = edit.get_material_property_input_node_output_name(mat, prop)
        sample = node(mat, unreal.MaterialExpressionTextureSample, -880, y, texture=texture, sampler_type=sampler)
        connect(uv, sample, "")
        blend = node(mat, unreal.MaterialExpressionLinearInterpolate, -540, y)
        connect(original, blend, "A", original_pin)
        connect(sample, blend, "B", channel)
        connect(coverage, blend, "Alpha", "A")
        output(blend, prop)
    adjust_starting_soil(mat)


def wire_camaleno_foreground(mat, textures, near, forest_color, rock, *, midfield=None):
    properties = unreal.MaterialProperty
    edit = unreal.MaterialEditingLibrary
    types = unreal.CustomMaterialOutputType
    samplers = unreal.MaterialSamplerType
    wire_orthophotos(mat, textures, midfield=midfield)
    forest_uv, forest_normal, forest_roughness = add_ground_detail(mat, textures[2], save=False)
    base_outputs = (properties.MP_BASE_COLOR, properties.MP_NORMAL,
                    properties.MP_ROUGHNESS)
    base = [(edit.get_material_property_input_node(mat, prop),
             edit.get_material_property_input_node_output_name(mat, prop)) for prop in base_outputs]

    world = node(mat, unreal.MaterialExpressionWorldPosition, -2050, 5300)
    eye = node(mat, unreal.MaterialExpressionCameraPositionWS, -2050, 5470)
    normal = node(mat, unreal.MaterialExpressionVertexNormalWS, -2050, 5640)
    paint = node(mat, unreal.MaterialExpressionVertexColor, -2050, 5810)
    strength = node(mat, unreal.MaterialExpressionScalarParameter, -2050, 5980,
                    parameter_name="ForegroundStrength", default_value=1.0)
    cover = node(mat, unreal.MaterialExpressionScalarParameter, -2050, 6200,
                 parameter_name="StartingGroundCoverage", default_value=0.0)
    uv2 = node(mat, unreal.MaterialExpressionTextureCoordinate, -2050, 6460, coordinate_index=near["uvChannel"])
    west, south, east, north = near["bboxWestSouthEastNorth"]
    origin_u = (near["origin"]["longitude"] - west) / (east - west)
    origin_v = (north - near["origin"]["latitude"]) / (north - south)
    width_m = near["pixels"][0] * near["outputMetersPerPixel"]["east"]
    height_m = near["pixels"][1] * near["outputMetersPerPixel"]["south"]
    site = custom_expression(mat, "Metres east and south of the Camaleño PNOA origin",
        f"return (UV-float2({origin_u:.9f},{origin_v:.9f}))*float2({width_m:.7f},{height_m:.7f});",
        [("UV", uv2, "")], types.CMOT_FLOAT2, -1800, 6460)
    vista_strength = node(mat, unreal.MaterialExpressionScalarParameter, -1510, 5480,
                          parameter_name="VistaPhotometricStrength", default_value=1.0)
    # The sunlit orthoimagery already contains daylight. Reduce its brighter diffuse values
    # before relighting, after the registered photographs have blended across their bounds.
    vista_photo = custom_expression(mat, "Broad valley photograph reflectance", """
float luma = dot(Photo,float3(.2126,.7152,.0722));
// Begin the fade beyond the paved junction and rebuilt ground.
float distant = smoothstep(100.0,230.0,length(Site));
float reduction = .46*luma/(luma+.14);
return Photo*(1.0-reduction*distant*saturate(Strength));
""", [("Photo", *base[0]), ("Site", site, ""), ("Strength", vista_strength, "")],
        types.CMOT_FLOAT3, -1190, 5300)
    macro_photo = node(mat, unreal.MaterialExpressionTextureSample, -1790, 6740, texture=textures[2],
                       mip_value_mode=unreal.TextureMipValueMode.TMVM_MIP_LEVEL, const_mip_value=5,
                       automatic_view_mip_bias=False)
    connect(uv2, macro_photo, "")
    variation = custom_expression(mat, "Meadow variation at two metre-scale frequencies", """
struct ValueNoise
{
    float Hash(float2 Q)
    {
        float3 h = frac(Q.xyx * float3(.1031,.11369,.13787));
        h += dot(h,h.yzx + 19.19);
        return frac((h.x+h.y)*h.z);
    }
    float Sample(float2 Q)
    {
        float2 i = floor(Q);
        float2 f = frac(Q);
        f = f*f*(3.0-2.0*f);
        return lerp(lerp(Hash(i),Hash(i+float2(1,0)),f.x),
                    lerp(Hash(i+float2(0,1)),Hash(i+float2(1,1)),f.x),f.y);
    }
};
ValueNoise noise;
return float2(noise.Sample(Site/4.7 + float2(33,57)),
              noise.Sample(Site/12.6 + float2(90,26)));
""", [("Site", site, "")], types.CMOT_FLOAT2, -1500, 6230)
    surface = custom_expression(mat, "Camaleño gravel track and open hillside masks", """
float x = Site.x, y = Site.y;
// The curved eastern edge of the paved junction, measured from its painted PNOA curb.
float pavedEdge = -22.0 + .152*max(y+45.0,0.0) + .264*max(y+31.0,0.0)
                + .045*max(y+23.0,0.0) + .174*max(-y-48.0,0.0);
float beyondRoad = smoothstep(.45,2.25,x-pavedEdge);
float north = max(-y,0.0);
// Approximate gravel-track centerline between the visible bends in the same crop.
float trailX = -1.55 + .455*north - .295*min(north,12.0) + .18*max(y,0.0);
float across = x - trailX;
float trail = 1.0-smoothstep(1.05,2.28,abs(across + .58*(Variation.x-.5)));
float starter = saturate(Coverage) * saturate(Overlay);
trail = max(trail,.85*starter);

float nearRange = 1.0-smoothstep(28.0,61.0,distance(P,Eye)*.01);
float zone = smoothstep(-58.0,-40.0,y)*(1.0-smoothstep(15.0,26.0,y))
           * (1.0-smoothstep(16.5,29.5,x));
float woodland = smoothstep(5.0,15.0,across) * smoothstep(10.0,24.0,x);
float crop = smoothstep(0.0,.02,min(min(UV.x,UV.y),1.0-max(UV.x,UV.y)));
float blend = beyondRoad * nearRange * zone * (1.0-woodland) * crop * saturate(Strength);

float green = smoothstep(-.008,.077,Macro.g-max(Macro.r,.83*Macro.b));
float litTone = dot(Macro,float3(.2126,.7152,.0722));
float nearTrees = 1.0-smoothstep(.030,.193,litTone);
float openWest = 1.0-smoothstep(.65,7.0,across);
float level = abs(normalize(N).z);
float turf = saturate(.21 + .30*openWest + .31*green - .22*nearTrees
                    + .31*(Variation.x-.5));
float scree = saturate((1.0-openWest) * (.12+.40*(1.0-green))
                     + .63*(1.0-smoothstep(.63,.92,level)) + .28*(Variation.y-.5));
return float4(blend,turf,trail,scree);
""", [("Site", site, ""), ("P", world, ""), ("Eye", eye, ""), ("N", normal, ""),
      ("UV", uv2, ""), ("Macro", macro_photo, "RGB"), ("Variation", variation, ""),
      ("Coverage", paint, "A"), ("Overlay", cover, ""), ("Strength", strength, "")],
        types.CMOT_FLOAT4, -1200, 5990)

    litter_uv = custom_expression(mat, "Forest litter clusters at 3.45 metres", """
float2 turned = float2(dot(P.xy,float2(.78,.625)),dot(P.xy,float2(-.625,.78)));
return turned/345.0 + float2(.37,.71) + .26*(Variation.yx-.5);
""", [("P", world, ""), ("Variation", variation, "")], types.CMOT_FLOAT2, -1770, 7280)
    stone_uv = custom_expression(mat, "Weathered limestone at 78 centimetres", """
float2 turned = float2(dot(P.xy,float2(.936,.352)),dot(P.xy,float2(-.352,.936)));
return turned/78.0 + float2(.63,.21) + .31*(Variation-.5);
""", [("P", world, ""), ("Variation", variation, "")], types.CMOT_FLOAT2, -1770, 7620)
    slope_strength = node(mat, unreal.MaterialExpressionScalarParameter, -1770, 7900,
                          parameter_name="CamalenoSlopeRelief", default_value=1.0)
    slope_uv = custom_expression(mat, "Opposite hillside and upper limestone scales", """
float reach = length(Site);
// The original foreground blend ends well inside this switch. The two slope scales
// meet in the interval where the slope mask falls to zero.
if (reach <= 210.0) return NearUV;
float repeat = reach < 1850.0 ? 24.0 : 96.0;
float2 turned = float2(dot(Site,float2(.936,.352)),dot(Site,float2(-.352,.936)));
float2 tiles = turned/repeat;
float altitude = P.z*.01;
return tiles + .14 * sin(tiles.yx*.209 + altitude*float2(.014,-.017));
""", [("Site", site, ""), ("P", world, ""), ("NearUV", stone_uv, "")],
        types.CMOT_FLOAT2, -1650, 7890)
    slope = custom_expression(mat, "PNOA-exposed steep terrain mask", """
float reach = length(Site);
float footprint = max(length(ddx(Site)),length(ddy(Site)));
if (reach <= 220.0 || P.z <= 4000.0 || Strength <= 0.0) return 0.0;
float luma = dot(Photo,float3(.2126,.7152,.0722));
float span = max(max(Photo.r,Photo.g),Photo.b)-min(min(Photo.r,Photo.g),Photo.b);
float green = (Photo.g-Photo.r)/(luma+.06);
float exposed = smoothstep(.12,.28,luma)*(1.0-smoothstep(.14,.33,span/(luma+.06)))
                *(1.0-smoothstep(.025,.13,green));
float steepness = 1.0-smoothstep(.64,.915,abs(normalize(N).z));
float hillside = smoothstep(40.0,85.0,P.z*.01)*smoothstep(220.0,430.0,reach);
float band = 1.0-smoothstep(1300.0,1750.0,reach)+smoothstep(1950.0,2500.0,reach);
float resolvable = 1.0-(reach < 1850.0 ? smoothstep(1.8,4.0,footprint)
                                       : smoothstep(5.8,12.0,footprint));
return saturate(Strength)*exposed*steepness*hillside*band*resolvable;
""", [("Site", site, ""), ("P", world, ""), ("N", normal, ""), ("Photo", *base[0]),
      ("Strength", slope_strength, "")], types.CMOT_FLOAT1, -1040, 7800)
    layers = []
    for row, (texture, sampler, uv) in enumerate((
            (forest_color, samplers.SAMPLERTYPE_COLOR, forest_uv),
            (forest_color, samplers.SAMPLERTYPE_COLOR, litter_uv),
            (rock[0], samplers.SAMPLERTYPE_COLOR, stone_uv),
            (rock[1], samplers.SAMPLERTYPE_NORMAL, slope_uv),
            (rock[2], samplers.SAMPLERTYPE_MASKS, slope_uv))):
        sample = node(mat, unreal.MaterialExpressionTextureSample, -1450, 7050 + 285*row,
                      texture=texture, sampler_type=sampler)
        connect(uv, sample, "")
        layers.append(sample)
    litter, broad, stone, stone_normal, stone_roughness = layers

    base_color = custom_expression(mat, "Scanned litter, pasture soil and calcareous gravel", """
float3 weights = float3(.2126,.7152,.0722);
float litterLight = dot(Forest,weights);
float tuftLight = dot(Broad,weights);
float forestContrast = clamp(2.65*(litterLight-.238)+1.80*(tuftLight-.241),-.43,.52);
float3 soil = lerp(float3(.136,.097,.061),float3(.197,.149,.095),Variation.y);
float3 turf = lerp(float3(.083,.126,.047),float3(.165,.163,.077),Variation.y);
float tuft = saturate(1.42*Kind.y + 1.38*(tuftLight-.24));
float3 forest = lerp(soil,turf,tuft)*(1.0+forestContrast);
forest += .13*(Forest-litterLight.xxx)*(1.0-.7*tuft);

float rockLight = dot(Limestone,weights);
float gravelContrast = clamp(1.62*(rockLight-.343)+.60*(litterLight-.238),-.42,.52);
float3 gravel = lerp(float3(.197,.160,.119),float3(.309,.265,.196),Variation.x);
gravel *= 1.0 + gravelContrast;
float3 stone = lerp(float3(.83,.85,.84),float3(.97,.90,.77),Variation.y)
             * clamp(.79*rockLight,.082,.48);
float3 rebuilt = lerp(forest,stone,Kind.w);
rebuilt = lerp(rebuilt,gravel,Kind.z);
// Keep subdued geographic field tone while removing baked tree silhouettes from the floor.
return saturate(lerp(Photo,rebuilt,Kind.x*.94));
""", [("Photo", vista_photo, ""), ("Forest", litter, "RGB"), ("Broad", broad, "RGB"),
      ("Limestone", stone, "RGB"), ("Kind", surface, ""), ("Variation", variation, "")],
        types.CMOT_FLOAT3, -730, 5690)
    surface_normal = custom_expression(mat, "Turf and gravel relief in terrain tangent space", """
float2 gravel = float2(.936*Stone.x-.352*Stone.y,.352*Stone.x+.936*Stone.y);
float rock = max(.75*Kind.z,Kind.w);
float2 bump = lerp(Forest.xy*.76,gravel*.61,rock);
float3 original = normalize(lerp(Previous,normalize(float3(bump,1.0)),Kind.x*.97));
if (Slope <= 0.0) return original;
float2 facets = gravel * min(1.48,.28/max(length(gravel),.001));
return normalize(float3(original.xy + Slope*facets,original.z));
""", [("Previous", *base[1]), ("Forest", forest_normal, "RGB"), ("Stone", stone_normal, "RGB"),
      ("Kind", surface, ""), ("Slope", slope, "")], types.CMOT_FLOAT3, -730, 6200)
    roughness = custom_expression(mat, "Matte soil and weathered limestone roughness", """
float rock = max(.67*Kind.z,Kind.w);
float rough = lerp(.875+.116*Forest,.786+.157*Stone,rock);
return lerp(lerp(Previous,rough,Kind.x),.82+.15*Stone,Slope*.51);
""", [("Previous", *base[2]), ("Forest", forest_roughness, "R"), ("Stone", stone_roughness, "R"),
      ("Kind", surface, ""), ("Slope", slope, "")], types.CMOT_FLOAT1, -730, 6540)
    toe_strength = node(mat, unreal.MaterialExpressionScalarParameter, -600, 7180,
                        parameter_name="CamalenoToeFinish", default_value=1.0)
    toe = custom_expression(mat, "Compacted earth and embedded limestone fragments", """
struct Fragment
{
    float Coverage;
    float Seat;
    float Tone;
    float2 Slope;
};
struct Fragments
{
    float3 Hash(float2 Cell)
    {
        float3 h = frac(Cell.xyx*float3(.1031,.11369,.13787));
        h += dot(h,h.yzx+19.19);
        return frac((h.xxy+h.yzz)*h.zyx);
    }
    float Patches(float2 Q)
    {
        float2 cell = floor(Q);
        float2 f = frac(Q);
        f = f*f*(3.0-2.0*f);
        return lerp(lerp(Hash(cell).x,Hash(cell+float2(1,0)).x,f.x),
                    lerp(Hash(cell+float2(0,1)).x,Hash(cell+float2(1,1)).x,f.x),f.y);
    }
    Fragment Sample(float2 Q, float Density, float Footprint, float Grain)
    {
        float3 seed = Hash(floor(Q));
        float shape = frac(dot(seed,float3(4.13,6.79,12.17)));
        float tone = frac(dot(seed,float3(8.67,15.31,4.63)));
        float2 center = (seed.xy-.5)*.32;
        float2 p = frac(Q)-.5-center;
        float sine, cosine;
        sincos(seed.z*6.2831853,sine,cosine);
        float2 sides = float2(dot(p,float2(cosine,sine)),dot(p,float2(-sine,cosine)));
        sides.y *= lerp(1.03,2.25,seed.x*seed.x);
        sides.x += (tone-.5)*.56*sides.y;
        float rounded = length(sides);
        float broken = max(-1.18*sides.y,max(.98*sides.x+.52*sides.y,-.84*sides.x+.74*sides.y));
        float edge = lerp(rounded,max(1.22*broken,.70*rounded),smoothstep(.12,.89,shape));
        edge = max(.82*length(p),edge*(1.0+.58*Grain));
        float limit = (.49-max(abs(center.x),abs(center.y)))*.82;
        float radius = min(lerp(.105,.337,seed.y),limit*.83);
        float aa = min(clamp(.54*Footprint,.012,.062),limit-radius);
        float presence = smoothstep(1.0-Density-.06,1.0-Density+.06,frac(dot(seed,float3(3.91,7.13,13.21))));
        float visible = presence*(1.0-smoothstep(.12,.30,Footprint));
        float coverage = 1.0-smoothstep(radius-aa,radius+aa,edge);
        float crown = 1.0-smoothstep(radius*.25,radius*1.04,edge);
        float rim = 1.0-smoothstep(radius*.70,min(radius*1.25,limit),edge);
        Fragment grit;
        grit.Coverage = coverage*visible;
        grit.Seat = rim*(1.0-crown)*visible;
        grit.Tone = lerp(.68,1.14,tone)*lerp(.78,1.12,crown);
        float bevel = smoothstep(radius*.18,radius*.80,edge)*grit.Coverage;
        grit.Slope = p*rsqrt(max(dot(p,p),.002))*bevel;
        return grit;
    }
};
float apron = 1.0-smoothstep(5.2,10.6,length(Site+float2(.42,0.0)));
float close = 1.0-smoothstep(11.0,19.0,distance(P,Eye)*.01);
float weight = Kind.x*apron*close*saturate(Strength);
float footprint = max(length(ddx(Site)),length(ddy(Site)));
ToeNormal = PreviousNormal;
ToeRoughness = PreviousRoughness;
[branch] if (weight <= 0.0) return PreviousColor;

// The packed walking surface retains finer grit; larger chips collect at its verge.
Fragments scatter;
float3 luminance = float3(.2126,.7152,.0722);
float litter = dot(Forest,luminance);
float duff = dot(Broad,luminance);
float rock = dot(Stone,luminance);
float bed = scatter.Patches(Site/.81+float2(54.3,8.7));
float pocket = scatter.Patches(Site/.43+float2(22.1,92.4));
float2 drift = float2(bed,pocket)-.5;
float2 coarseUV = float2(dot(Site,float2(.86,.51)),dot(Site,float2(-.51,.86)))/.28+.78*drift;
float2 fineUV = float2(dot(Site,float2(.95,-.312)),dot(Site,float2(.312,.95)))/.069+.95*drift.yx;
float coarseDensity = lerp(.70,.44,Kind.z)*lerp(.55,1.23,pocket);
float grain = clamp(.66*(rock-.343)+.44*(litter-.26),-.18,.18);
Fragment coarse = scatter.Sample(coarseUV+float2(43.3,71.7),coarseDensity,footprint/.28,grain);
Fragment grit = scatter.Sample(fineUV+float2(68.1,36.2),lerp(.54,.75,Kind.z),footprint/.069,grain);
float chips = max(coarse.Coverage,.81*grit.Coverage);
float2 coarseSlope = float2(.86*coarse.Slope.x-.51*coarse.Slope.y,.51*coarse.Slope.x+.86*coarse.Slope.y);
float2 fineSlope = float2(.95*grit.Slope.x+.312*grit.Slope.y,-.312*grit.Slope.x+.95*grit.Slope.y);

// Darker compressed earth shows between low patches of weathered mineral dust.
float dust = smoothstep(.19,.83,.74*bed+.26*saturate(.49+1.7*(duff-.27)+.29*(Variation.x-.5)));
float soilRelief = 1.0+clamp(1.89*(litter-.29)+.82*(duff-.27)+.55*(rock-.343),-.42,.37);
float3 soil = lerp(float3(.083,.067,.050),float3(.147,.132,.111),dust);
float3 turf = lerp(float3(.083,.106,.047),float3(.132,.136,.067),Variation.y);
float moss = .73*Kind.y*(1.0-Kind.z);
soil = lerp(soil,turf,moss)*soilRelief*(1.0+.06*Kind.z)+.16*(Forest-float3(litter,litter,litter));
float3 mineral = clamp(.37*rock+.018,.060,.194)*float3(1.029,1.002,.895);
mineral += .17*(Stone-float3(rock,rock,rock));
float seat = max(.28*coarse.Seat,.13*grit.Seat);
float3 rebuilt = lerp((1.0-seat)*soil,mineral*grit.Tone,.73*grit.Coverage);
rebuilt = lerp(rebuilt,mineral*coarse.Tone,coarse.Coverage);

float2 rockBump = float2(.936*StoneNormal.x-.352*StoneNormal.y,.352*StoneNormal.x+.936*StoneNormal.y);
float2 bump = lerp(.89*ForestNormal.xy,.89*rockBump,chips)+.58*coarseSlope+.24*fineSlope*(1.0-coarse.Coverage);
ToeNormal = lerp(PreviousNormal,normalize(float3(bump,1.0)),weight);
float dryRoughness = lerp(.882+.102*ForestRoughness,.789+.138*StoneRoughness,chips);
ToeRoughness = lerp(PreviousRoughness,dryRoughness,weight);
return lerp(PreviousColor,saturate(rebuilt),weight);
""", [("PreviousColor", base_color, ""), ("PreviousNormal", surface_normal, ""),
      ("PreviousRoughness", roughness, ""), ("Kind", surface, ""), ("Site", site, ""),
      ("P", world, ""), ("Eye", eye, ""), ("Strength", toe_strength, ""), ("Variation", variation, ""),
      ("Forest", litter, "RGB"), ("Broad", broad, "RGB"), ("Stone", stone, "RGB"),
      ("ForestNormal", forest_normal, "RGB"), ("StoneNormal", stone_normal, "RGB"),
      ("ForestRoughness", forest_roughness, "R"), ("StoneRoughness", stone_roughness, "R")],
        types.CMOT_FLOAT3, 0, 6000,
        extra_outputs=(("ToeNormal", types.CMOT_FLOAT3), ("ToeRoughness", types.CMOT_FLOAT1)))
    pasture_strength = node(mat, unreal.MaterialExpressionScalarParameter, -490, 8620,
                            parameter_name="CamalenoPastureFinish", default_value=1.0)
    pasture = custom_expression(mat, "Dry pasture west of the Camaleño highway", """
PastureNormal = PreviousNormal;
PastureRoughness = PreviousRoughness;
float2 dx = ddx(Site), dy = ddy(Site);
float footprint = sqrt(max(dot(dx,dx),dot(dy,dy)));
[branch] if (Strength <= 0.0 || Site.x <= -85.0 || Site.x >= -44.0 || Site.y <= -133.0 || Site.y >= -38.0)
    return PreviousColor;

// Traces on the pinned PNOA crop, inset from the field boundary and highway shoulder.
float x = Site.x, y = Site.y;
float fieldSide = -55.0 - .34*(y+133.0) - .33*max(y+91.0,0.0)
                + .415*max(y+78.0,0.0) + .255*max(y+58.0,0.0);
float roadSide = -44.0 - .16*max(y+114.0,0.0) - .012*max(y+93.0,0.0)
               + .21*max(y+65.0,0.0) + .065*max(y+49.0,0.0);
float boundary = smoothstep(0.0,3.4,min(x-fieldSide,roadSide-x));
float ends = smoothstep(-133.0,-120.0,y)*(1.0-smoothstep(-48.0,-38.0,y));
float resolvable = 1.0-smoothstep(.23,.60,footprint);

float3 luma = float3(.2126,.7152,.0722);
float sourceLight = dot(Photo,luma);
float localLight = dot(Macro,luma);
float green = (Photo.g-Photo.r)/(sourceLight+.06);
float shade = smoothstep(.087,.206,sourceLight)*smoothstep(.57,.90,(sourceLight+.020)/(localLight+.020));
float dryCover = 1.0-smoothstep(.018,.137,green);
float weight = boundary*ends*resolvable*shade*dryCover*saturate(Strength);
[branch] if (weight <= 0.0) return PreviousColor;

// Use the existing 1.5 m and 3.45 m scan repeats at their filtered screen footprints.
float grain = clamp(2.7*(dot(Forest,luma)-.251),-.22,.22);
float clumps = clamp(2.7*(dot(Broad,luma)-.251),-.24,.24);
float density = dot(Variation-.5,float2(.25,.15));
float contrast = clamp(.62*grain+.91*clumps+density,-.24,.24);
float2 normal = ForestNormal.xy;
float2 relief = normal*min(.56,.21/max(length(normal),.001));
PastureNormal = normalize(float3(PreviousNormal.xy+weight*relief,PreviousNormal.z));
PastureRoughness = lerp(PreviousRoughness,.86+.127*ForestRoughness,weight*.78);
return saturate(PreviousColor*(1.0+weight*contrast));
""", [("PreviousColor", toe, ""), ("PreviousNormal", toe, "ToeNormal"),
      ("PreviousRoughness", toe, "ToeRoughness"), ("Site", site, ""), ("Photo", *base[0]),
      ("Macro", macro_photo, "RGB"), ("Forest", litter, "RGB"), ("Broad", broad, "RGB"),
      ("ForestNormal", forest_normal, "RGB"), ("ForestRoughness", forest_roughness, "R"),
      ("Variation", variation, ""), ("Strength", pasture_strength, "")], types.CMOT_FLOAT3, 330, 6700,
        extra_outputs=(("PastureNormal", types.CMOT_FLOAT3), ("PastureRoughness", types.CMOT_FLOAT1)))
    output(pasture, properties.MP_BASE_COLOR)
    output(pasture, properties.MP_NORMAL, "PastureNormal")
    output(pasture, properties.MP_ROUGHNESS, "PastureRoughness")


def build_camaleno_foreground(textures, near, *, midfield=None, midfield_digest="none"):
    library, edit = unreal.EditorAssetLibrary, unreal.MaterialEditingLibrary
    path = "/Game/Materials/" + FOREGROUND_MATERIAL
    inputs = (unreal.MaterialProperty.MP_BASE_COLOR, unreal.MaterialProperty.MP_NORMAL,
              unreal.MaterialProperty.MP_ROUGHNESS, unreal.MaterialProperty.MP_SPECULAR)
    mat = unreal.load_asset(path) if library.does_asset_exist(path) else None
    if mat is not None:
        if not isinstance(mat, unreal.Material):
            raise RuntimeError("Expected generated Camaleño foreground material at " + path)
        revision = library.get_metadata_tag(mat, FOREGROUND_TAG)
        if revision not in ("building", "1", "2", "3", "4", "5", FOREGROUND_VERSION):
            raise RuntimeError("Existing Camaleño foreground has an unrecognized generator version")
        parameters = {str(p) for p in edit.get_scalar_parameter_names(mat)}
        expected_parameters = {"ForegroundStrength", "StartingGroundCoverage", "VistaPhotometricStrength",
                               "CamalenoToeFinish", "CamalenoSlopeRelief", "CamalenoPastureFinish"}
        if midfield is not None:
            expected_parameters.add("MidfieldStrength")
        if (revision == FOREGROUND_VERSION and
                library.get_metadata_tag(mat, FOREGROUND_SOURCE_TAG) == near["sha256"] and
                library.get_metadata_tag(mat, "VF.MidfieldImageSHA256") == midfield_digest and
                expected_parameters <= parameters and
                all(edit.get_material_property_input_node(mat, prop) for prop in inputs)):
            return

    forest_color = unreal.load_asset("/Game/Textures/T_ForestGround_BaseColor")
    rock = [unreal.load_asset("/Game/Textures/T_Limestone_" + channel)
            for channel in ("BaseColor", "Normal", "Roughness")]
    if not all(isinstance(texture, unreal.Texture2D) for texture in (forest_color, *rock)):
        raise RuntimeError("Camaleño foreground needs the existing Forest Ground and Rock Boulder Dry scans")
    if mat is None:
        mat = material(FOREGROUND_MATERIAL)
    else:
        # Unreal mutates its expression array as each connection is removed.
        for expression in list(edit.get_material_expressions(mat)):
            edit.delete_material_expression(mat, expression)
    library.set_metadata_tag(mat, FOREGROUND_TAG, "building")
    wire_camaleno_foreground(mat, textures, near, forest_color, rock, midfield=midfield)
    for tag, value in {
            FOREGROUND_SOURCE_TAG: near["sha256"],
            "VF.SourceAttribution": near["attribution"],
            "VF.GroundSourceAttribution": "Forest Ground 01 by Rob Tuytel / Poly Haven / CC0",
            "VF.RockSourceAttribution": "Rock Boulder Dry by Dimitrios Savva and Rico Cilliers / Poly Haven / CC0",
            "VF.MidfieldImageSHA256": midfield_digest,
            FOREGROUND_TAG: FOREGROUND_VERSION}.items():
        library.set_metadata_tag(mat, tag, value)
    finish(mat)
    unreal.log("Camaleño foreground ready with registered gravel, turf and limestone detail.")


def prepare_camaleno_midfield(root, near):
    manifest = root / "research/geography-midfield.json"
    if not manifest.is_file():
        return None, "none"
    record = json.loads(manifest.read_text(encoding="utf-8"))
    digest = record["sha256"]
    source = root / record["path"]
    name = "T_CamalenoPNOA_Midfield"
    library = unreal.EditorAssetLibrary
    destination = "/Game/Textures/" + name
    texture = unreal.load_asset(destination) if library.does_asset_exist(destination) else None
    if source.is_file():
        raw = source.read_bytes()
        if len(raw) != record["bytes"] or hashlib.sha256(raw).hexdigest() != digest:
            raise RuntimeError("Unverified Camaleño midfield orthophoto")
    if not (isinstance(texture, unreal.Texture2D) and library.get_metadata_tag(texture, "VF.SourceSHA256") == digest):
        if not source.is_file():
            return None, "none"
        texture = prepare_orthophoto(record["path"], name, record["attribution"])
    west, south, east, north = record["bboxWestSouthEastNorth"]
    near_west, near_south, near_east, near_north = near["bboxWestSouthEastNorth"]
    scale = ((near_east-near_west)/(east-west), (near_north-near_south)/(north-south))
    offset = ((near_west-west)/(east-west), (north-near_north)/(north-south))
    return (texture, scale, offset), digest


def build_geography():
    library = unreal.EditorAssetLibrary
    for folder in ("/Game/Textures", "/Game/Materials"):
        library.make_directory(folder)
    root = Path(unreal.Paths.project_dir()).resolve()
    near = json.loads((root / "research/geography-near.json").read_text(encoding="utf-8"))
    raw = (root / near["path"]).read_bytes()
    if len(raw) != near["bytes"] or hashlib.sha256(raw).hexdigest() != near["sha256"]:
        raise RuntimeError("Camaleño foreground requires the verified PNOA near crop")
    textures = [prepare_orthophoto(source, name, attribution) for source, name, attribution in (
        ("Assets/Geography/camaleno_pnoa_region_12km_4k.jpg", "T_CamalenoPNOA_Region", None),
        ("Assets/Geography/camaleno_pnoa_local_2km_4k.jpg", "T_CamalenoPNOA_Local", None),
        (near["path"], near["texture"], near["attribution"]),
    )]

    mat = material("M_CamalenoGeographyDetail")
    if mat is None:
        mat = unreal.load_asset("/Game/Materials/M_CamalenoGeographyDetail")
    else:
        wire_orthophotos(mat, textures)
        finish(mat)
    add_ground_detail(mat, textures[2])
    build_upper_rock_trial(mat)
    build_starting_ground(textures)
    midfield, digest = prepare_camaleno_midfield(root, near)
    build_camaleno_foreground(textures, near, midfield=midfield, midfield_digest=digest)
    unreal.log("PNOA detail geography ready: regional UV0, local UV1 and near UV2, each detail layer clamped with a 0.02 edge blend.")


if __name__ == "__main__":
    build_geography()
