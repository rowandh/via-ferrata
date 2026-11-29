"""Prepare the road overlay from the pinned PNOA crop and the existing CC0 aggregate maps."""

from pathlib import Path
import runpy

import unreal


ROOT = Path(unreal.Paths.project_dir()).resolve()
GRAPH = runpy.run_path(str(ROOT / "Scripts/import_geography.py"))
node, connect, output, material, finish, expression = (
    GRAPH[name] for name in ("node", "connect", "output", "material", "finish", "custom_expression")
)
SAMPLER = unreal.MaterialSamplerType
PROPS = unreal.MaterialProperty
TYPE = unreal.CustomMaterialOutputType
ROAD_NAME = "M_CamalenoRoad"
ROAD_VERSION = "3"
ROAD_TAG = "VF.CamalenoRoadVersion"
ATTRIBUTION = "Obra derivada de PNOA 2023 CC-BY 4.0 scne.es; Rock Boulder Dry, Poly Haven, CC0 1.0"


def texture_sample(mat, name, sampler, uv, x, y, **properties):
    texture = unreal.load_asset("/Game/Textures/" + name)
    if not texture:
        raise RuntimeError(f"Camaleño road source texture is missing: {name}")
    sample = node(mat, unreal.MaterialExpressionTextureSample, x, y, texture=texture,
                  sampler_type=sampler, **properties)
    connect(uv, sample, "")
    return sample


def build_road_material():
    library, edit = unreal.EditorAssetLibrary, unreal.MaterialEditingLibrary
    mat = material(ROAD_NAME)
    if not mat:
        mat = unreal.load_asset("/Game/Materials/" + ROAD_NAME)
        if not isinstance(mat, unreal.Material):
            raise RuntimeError("Expected the generated Camaleño road material")
        revision = library.get_metadata_tag(mat, ROAD_TAG)
        parameters = {str(name) for name in edit.get_scalar_parameter_names(mat)}
        if revision == ROAD_VERSION and {"Wetness", "CamalenoRoadFinish"} <= parameters and all(
                edit.get_material_property_input_node(mat, prop)
                for prop in (PROPS.MP_BASE_COLOR, PROPS.MP_NORMAL, PROPS.MP_ROUGHNESS, PROPS.MP_OPACITY_MASK)):
            return
        original = not revision and "Wetness" in parameters and library.get_metadata_tag(mat, "VF.SourceAttribution") == ATTRIBUTION
        if not original and revision not in ("building", "2", ROAD_VERSION):
            raise RuntimeError("Camaleño road material has an unrecognized generator version")
        for item in list(edit.get_material_expressions(mat)):
            edit.delete_material_expression(mat, item)
    library.set_metadata_tag(mat, ROAD_TAG, "building")
    mat.set_editor_property("blend_mode", unreal.BlendMode.BLEND_MASKED)
    detail_uv = node(mat, unreal.MaterialExpressionTextureCoordinate, -1580, 0, coordinate_index=0)
    photo_uv = node(mat, unreal.MaterialExpressionTextureCoordinate, -1580, 220, coordinate_index=1)
    photo = texture_sample(mat, "T_CamalenoPNOA_Near", SAMPLER.SAMPLERTYPE_COLOR, photo_uv, -1340, 0,
                           mip_value_mode=unreal.TextureMipValueMode.TMVM_MIP_LEVEL, const_mip_value=4,
                           automatic_view_mip_bias=False)
    wear_photo = texture_sample(mat, "T_CamalenoPNOA_Near", SAMPLER.SAMPLERTYPE_COLOR, photo_uv, -1660, 485,
                                mip_value_mode=unreal.TextureMipValueMode.TMVM_MIP_LEVEL, const_mip_value=2,
                                automatic_view_mip_bias=False)
    aggregate = texture_sample(mat, "T_Limestone_BaseColor", SAMPLER.SAMPLERTYPE_COLOR,
                                detail_uv, -1340, 260)
    normal_map = texture_sample(mat, "T_Limestone_Normal", SAMPLER.SAMPLERTYPE_NORMAL,
                                 detail_uv, -1340, 540)
    roughness_map = texture_sample(mat, "T_Limestone_Roughness", SAMPLER.SAMPLERTYPE_MASKS,
                                    detail_uv, -1340, 830)
    painted = node(mat, unreal.MaterialExpressionVertexColor, -1340, 1100)
    wet = node(mat, unreal.MaterialExpressionScalarParameter, -1340, 1390,
               parameter_name="Wetness", default_value=0.0)
    strength = node(mat, unreal.MaterialExpressionScalarParameter, -1340, 1560,
                    parameter_name="CamalenoRoadFinish", default_value=1.0)
    wear = expression(mat, "Registered pavement wear and shoulder finish fade", """
const float3 luminance = float3(.2126, .7152, .0722);
float broad = dot(Photo, luminance);
// Sample the road surface at ~0.49 m against its ~1.95 m local mean. Retain dark
// traffic bands and repairs without transferring the aerial's bright lane markings.
float localDrop = (broad - dot(WearPhoto, luminance)) / max(broad, .12);
float traffic = smoothstep(.017, .184, localDrop);
return float2(saturate(Strength) * smoothstep(.32, .94, Coverage), traffic);
""", [("Photo", photo, "RGB"), ("WearPhoto", wear_photo, "RGB"),
      ("Coverage", painted, "A"), ("Strength", strength, "")], TYPE.CMOT_FLOAT2, -1060, 1150)

    base = expression(mat, "Worn pavement, shoulder and paint", """
const float3 luminance = float3(.2126, .7152, .0722);
float grains = dot(ScannedAggregate, luminance);
float airphoto = dot(Photo, luminance);
// Broad photographed variation keeps the established surroundings and shade at the seam.
float shade = lerp(.60, 1.07, smoothstep(.10, .46, airphoto));
float3 asphalt = float3(.374, .363, .342) * (.86 + .34 * grains) * shade;
float3 gravel = float3(.367, .323, .267) * (.77 + .48 * grains) * shade;
float3 paint = float3(.82, .80, .74) * (.76 + .29 * grains) * shade;
float paintCoverage = Markings.g * (.83 + .16 * smoothstep(.21, .48, grains));
float pavementWet = lerp(1.0, lerp(.50, .68, Markings.r), Wet);
float paintWet = lerp(1.0, .82, Wet);
float3 original = lerp(lerp(asphalt, gravel, Markings.r) * pavementWet, paint * paintWet, paintCoverage);

// The UV0 tile covers 68 cm. The existing stone scan supplies the mineral grains.
float mineral = clamp(grains - .343, -.20, .18);
float3 binder = float3(.273, .288, .294) * (1.0 + .84 * mineral) * (1.0 - .14 * Wear.y) * shade;
float3 fines = float3(.305, .273, .225) * (1.0 + 1.04 * mineral) * shade;
float3 stripe = float3(.848, .838, .797) * (.79 + .21 * grains) * shade;
float stripeCoverage = Markings.g * (.86 + .13 * smoothstep(.21, .48, grains));
float3 refined = lerp(lerp(binder, fines, Markings.r) * pavementWet, stripe * paintWet, stripeCoverage);
return lerp(original, refined, Wear.x);
""", [("Photo", photo, "RGB"), ("ScannedAggregate", aggregate, "RGB"),
      ("Markings", painted, ""), ("Wet", wet, ""), ("Wear", wear, "")], TYPE.CMOT_FLOAT3, -720, 130)
    normal = expression(mat, "Aggregate relief under worn paint", """
float relief = lerp(.24, .61, Markings.r) * lerp(1.0, .45, Markings.g);
float aggregate = lerp(.42 * (1.0 - .24 * Wear.y), .69, Markings.r) * lerp(1.0, .48, Markings.g);
return normalize(lerp(float3(0, 0, 1), DetailNormal, lerp(relief, aggregate, Wear.x)));
""", [("DetailNormal", normal_map, "RGB"), ("Markings", painted, ""), ("Wear", wear, "")],
                        TYPE.CMOT_FLOAT3, -720, 510)
    roughness = expression(mat, "Road sheen in rain", """
float dry = lerp(.86, .93, Markings.r) + .18 * (RoughnessScan - .64) - .22 * Markings.g;
float weathered = lerp(.84 - .055 * Wear.y, .94, Markings.r) + .25 * (RoughnessScan - .64) - .17 * Markings.g;
float rainy = lerp(.36 + .10 * Markings.g, .57, Markings.r);
return saturate(lerp(lerp(dry, weathered, Wear.x), rainy, Wet));
""", [("RoughnessScan", roughness_map, "R"), ("Markings", painted, ""), ("Wet", wet, ""), ("Wear", wear, "")],
                           TYPE.CMOT_FLOAT1, -720, 820)
    feather = node(mat, unreal.MaterialExpressionMaterialFunctionCall, -720, 1110)
    dither = unreal.load_asset("/Engine/Functions/Engine_MaterialFunctions02/Utility/DitherTemporalAA")
    if not dither or not feather.set_material_function(dither):
        raise RuntimeError("Camaleño road shoulder requires the engine temporal dither function")
    connect(painted, feather, "Alpha Threshold", "A")

    output(base, PROPS.MP_BASE_COLOR)
    output(normal, PROPS.MP_NORMAL)
    output(roughness, PROPS.MP_ROUGHNESS)
    output(feather, PROPS.MP_OPACITY_MASK)
    library.set_metadata_tag(mat, "VF.SourceAttribution", ATTRIBUTION)
    library.set_metadata_tag(mat, ROAD_TAG, ROAD_VERSION)
    finish(mat)


if __name__ == "__main__":
    build_road_material()
