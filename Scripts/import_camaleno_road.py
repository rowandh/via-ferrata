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


def texture_sample(mat, name, sampler, uv, x, y, **properties):
    texture = unreal.load_asset("/Game/Textures/" + name)
    if not texture:
        raise RuntimeError(f"Camaleño road source texture is missing: {name}")
    sample = node(mat, unreal.MaterialExpressionTextureSample, x, y, texture=texture,
                  sampler_type=sampler, **properties)
    connect(uv, sample, "")
    return sample


def build_road_material():
    mat = material("M_CamalenoRoad")
    if not mat:
        return
    mat.set_editor_property("blend_mode", unreal.BlendMode.BLEND_MASKED)
    detail_uv = node(mat, unreal.MaterialExpressionTextureCoordinate, -1580, 0, coordinate_index=0)
    photo_uv = node(mat, unreal.MaterialExpressionTextureCoordinate, -1580, 220, coordinate_index=1)
    photo = texture_sample(mat, "T_CamalenoPNOA_Near", SAMPLER.SAMPLERTYPE_COLOR, photo_uv, -1340, 0,
                           mip_value_mode=unreal.TextureMipValueMode.TMVM_MIP_LEVEL, const_mip_value=4,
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
float3 wornRoad = lerp(asphalt, gravel, Markings.r);
return lerp(wornRoad * lerp(1.0, lerp(.50, .68, Markings.r), Wet),
            paint * lerp(1.0, .82, Wet), paintCoverage);
""", [("Photo", photo, "RGB"), ("ScannedAggregate", aggregate, "RGB"),
      ("Markings", painted, ""), ("Wet", wet, "")], TYPE.CMOT_FLOAT3, -720, 130)
    normal = expression(mat, "Aggregate relief under worn paint", """
float relief = lerp(.24, .61, Markings.r) * lerp(1.0, .45, Markings.g);
return normalize(lerp(float3(0, 0, 1), DetailNormal, relief));
""", [("DetailNormal", normal_map, "RGB"), ("Markings", painted, "")],
                        TYPE.CMOT_FLOAT3, -720, 510)
    roughness = expression(mat, "Road sheen in rain", """
float dry = lerp(.86, .93, Markings.r) + .18 * (RoughnessScan - .64) - .22 * Markings.g;
float rainy = lerp(.36 + .10 * Markings.g, .57, Markings.r);
return saturate(lerp(dry, rainy, Wet));
""", [("RoughnessScan", roughness_map, "R"), ("Markings", painted, ""), ("Wet", wet, "")],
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
    unreal.EditorAssetLibrary.set_metadata_tag(mat, "VF.SourceAttribution",
        "Obra derivada de PNOA 2023 CC-BY 4.0 scne.es; Rock Boulder Dry, Poly Haven, CC0 1.0")
    finish(mat)


if __name__ == "__main__":
    build_road_material()
