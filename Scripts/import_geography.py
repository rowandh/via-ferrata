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


def add_ground_detail(mat, near_image):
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
    finish(mat)
    unreal.log("Geography ground detail added: green mask, 1.5m scan repeat, fade from 100m to 200m.")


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

    def custom(label, code, inputs, output_type, x, y):
        fields = []
        for name, _, _ in inputs:
            field = unreal.CustomInput()
            field.set_editor_property("input_name", name)
            fields.append(field)
        expression = node(mat, unreal.MaterialExpressionCustom, x, y,
                          description=label, code=code, output_type=output_type, inputs=fields)
        for name, source, pin in inputs:
            connect(source, expression, name, pin)
        return expression

    world = node(mat, unreal.MaterialExpressionWorldPosition, -2600, 5700)
    geometry_normal = node(mat, unreal.MaterialExpressionVertexNormalWS, -2600, 5900)
    metres = node(mat, unreal.MaterialExpressionScalarParameter, -2600, 6100,
                  parameter_name="SectionRockMetres", default_value=2.0)
    uv = custom("Section rock physical scale", "return Position / max(Metres * 100.0, 1.0);",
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

    weights = custom("Section rock projection weights",
                     "float3 w = pow(abs(normalize(N)), 4.0); return w / max(dot(w, float3(1,1,1)), 0.0001);",
                     [("N", geometry_normal, "")], unreal.CustomMaterialOutputType.CMOT_FLOAT3, -1550, 5400)
    rock_outputs = []
    for kind, label in ((0, "color"), (2, "roughness")):
        rock_outputs.append(custom("Section rock " + label,
            "return X * W.x + Y * W.y + Z * W.z;",
            [("X", samples[0][kind], "RGB" if kind == 0 else "R"),
             ("Y", samples[1][kind], "RGB" if kind == 0 else "R"),
             ("Z", samples[2][kind], "RGB" if kind == 0 else "R"), ("W", weights, "")],
            unreal.CustomMaterialOutputType.CMOT_FLOAT3 if kind == 0 else unreal.CustomMaterialOutputType.CMOT_FLOAT1,
            -1300, 5700 + kind * 450))
    world_normal = custom("Section rock world normal", """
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
    mask = custom("Section rock bounded mask", """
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


def wire_orthophotos(mat, textures):
    """Use UV0 for the base image and one successive UV channel per detail image."""
    mat.set_editor_property("shading_model", unreal.MaterialShadingModel.MSM_DEFAULT_LIT)
    mat.set_editor_property("blend_mode", unreal.BlendMode.BLEND_OPAQUE)

    uv = node(mat, unreal.MaterialExpressionTextureCoordinate, -1500, -350, coordinate_index=0)
    base = node(mat, unreal.MaterialExpressionTextureSample, -1030, -350, texture=textures[0])
    connect(uv, base, "")
    base_pin = "RGB"
    for index, texture in enumerate(textures[1:], start=1):
        y = (index - 1) * 1400
        uv = node(mat, unreal.MaterialExpressionTextureCoordinate, -1500, y, coordinate_index=index)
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


def build_geography():
    library = unreal.EditorAssetLibrary
    for folder in ("/Game/Textures", "/Game/Materials"):
        library.make_directory(folder)
    textures = [prepare_orthophoto(source, name) for source, name in (
        ("Assets/Geography/camaleno_pnoa_region_12km_4k.jpg", "T_CamalenoPNOA_Region"),
        ("Assets/Geography/camaleno_pnoa_local_2km_4k.jpg", "T_CamalenoPNOA_Local"),
        ("Assets/Geography/camaleno_pnoa_near_500m_4k.jpg", "T_CamalenoPNOA_Near"),
    )]

    mat = material("M_CamalenoGeographyDetail")
    if not mat:
        existing = unreal.load_asset("/Game/Materials/M_CamalenoGeographyDetail")
        add_ground_detail(existing, textures[2])
        build_upper_rock_trial(existing)
        build_starting_ground(textures)
        return
    wire_orthophotos(mat, textures)
    finish(mat)
    add_ground_detail(mat, textures[2])
    build_upper_rock_trial(mat)
    build_starting_ground(textures)
    unreal.log("PNOA detail geography ready: regional UV0, local UV1 and near UV2, each detail layer clamped with a 0.02 edge blend.")


if __name__ == "__main__":
    build_geography()
