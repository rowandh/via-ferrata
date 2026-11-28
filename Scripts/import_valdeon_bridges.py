"""Generate the Valdeón timber material from original procedural grain."""

from pathlib import Path
import runpy

import unreal


NAME = "M_ValdeonBridgeTimber"
VERSION_TAG = "VF.ValdeonBridgeTimber"
VERSION = "2"


TIMBER = """
struct Wood
{
    float Hash(float2 p)
    {
        float3 q = frac(float3(p.x, p.y, p.x) * float3(0.1031, 0.1030, 0.0973));
        q += dot(q, q.yzx + 33.33);
        return frac((q.x + q.y) * q.z);
    }
    float Value(float2 p)
    {
        float2 i = floor(p);
        float2 t = frac(p);
        t = t * t * (3.0 - 2.0 * t);
        return lerp(lerp(Hash(i), Hash(i + float2(1, 0)), t.x),
                    lerp(Hash(i + float2(0, 1)), Hash(i + 1.0), t.x), t.y);
    }
};
Wood wood;
float seed = floor(BoardData.r * 255.0 + 0.5);
float tint = wood.Hash(float2(seed, 2.7));
float2 offset = seed * float2(0.83, 2.67);
float waviness = (wood.Value(BoardUV * float2(2.9, 2.3) + offset) - 0.5) * 0.27;
waviness += (wood.Value(BoardUV * float2(9.7, 4.5) + offset * 1.13) - 0.5) * 0.036;
float across = BoardUV.y + waviness;
float2 knotCenter = float2(0.09 + 0.82 * wood.Hash(float2(seed, 4.7)),
                          0.14 + 0.72 * wood.Hash(float2(seed, 6.1)));
float2 knotOffset = BoardUV - knotCenter;
knotOffset.y += knotOffset.x * (2.3 * tint - 1.15) + waviness * 0.36;
float knotTaper = lerp(7.0, 17.0, smoothstep(-0.13, 0.10, knotOffset.x));
float knotDistance = length(knotOffset * float2(knotTaper, 6.8));
float knotChance = smoothstep(0.73, 0.88, wood.Hash(float2(seed, 5.1))) * (1.0 - BoardData.g);
across += knotChance * knotOffset.y * 1.38 * exp(-2.7 * knotDistance);

// Low-frequency fibers carry the timber at a grazing angle as the finer pores mip out.
float2 coarseUV = float2(2.8 * BoardUV.x, 11.0 * across) + offset;
float coarse = wood.Value(coarseUV);
float2 fiberUV = float2(12.4 * BoardUV.x, 37.0 * across) + offset * 1.91;
float fiberFilter = 1.0 - smoothstep(0.65, 2.5, max(fwidth(fiberUV.x), fwidth(fiberUV.y)));
float fiber = wood.Value(fiberUV);
float2 poreUV = float2(39.0 * BoardUV.x, 181.0 * across) - offset;
float poreFilter = 1.0 - smoothstep(0.65, 2.5, max(fwidth(poreUV.x), fwidth(poreUV.y)));
float pore = wood.Value(poreUV);
float stain = wood.Value(BoardUV * float2(7.3, 5.6) - offset);
float split = smoothstep(0.78, 0.96, fiber) * smoothstep(0.43, 0.81, stain) * fiberFilter;
float knot = knotChance * (1.0 - smoothstep(0.16, 0.97, knotDistance)) * (0.075 + 0.17 * fiber);

float footpath = (1.0 - smoothstep(0.13, 0.40, abs(BoardUV.x - 0.5))) * BoardData.b;
float edge = smoothstep(0.34, 0.56, abs(BoardUV.y - 0.5));
float silvering = saturate(0.25 + 0.42 * tint + 0.41 * stain + 0.16 * footpath - 0.12 * edge);
float3 base = lerp(float3(0.205, 0.140, 0.081), float3(0.342, 0.309, 0.248), silvering);
float contrast = 0.64 + 0.58 * coarse - 0.23 * edge - 0.24 * split - knot;
contrast += 0.28 * (fiber - 0.5) * fiberFilter + 0.19 * (pore - 0.5) * poreFilter;
float endStain = 0.76 + 0.24 * stain;
float3 color = base * contrast * lerp(1.0, endStain, BoardData.g);

float ridge = wood.Value(coarseUV + float2(0.0, 0.36)) - coarse;
float micro = (wood.Value(poreUV + float2(0.0, 0.46)) - pore) * poreFilter;
GrainNormal = normalize(float3(0.03 * (stain - 0.5), 0.37 * ridge + 0.34 * micro, 1.0));
return float4(color, 0.86 + 0.10 * coarse - 0.12 * footpath);
"""


def main():
    graph = runpy.run_path(str(Path(__file__).with_name("create_materials.py")))
    edit, library = unreal.MaterialEditingLibrary, unreal.EditorAssetLibrary
    material = graph["material"](NAME)
    if material is None:
        material = unreal.load_asset("/Game/Materials/" + NAME)
        if library.get_metadata_tag(material, VERSION_TAG) == VERSION:
            return
        for expression in list(edit.get_material_expressions(material)):
            edit.delete_material_expression(material, expression)
        if edit.get_num_material_expressions(material) != 0:
            raise RuntimeError(f"Unable to clear generated graph {NAME}")

    node, connect, output = graph["node"], graph["connect"], graph["output"]
    types, properties = unreal.CustomMaterialOutputType, unreal.MaterialProperty
    uv = node(material, unreal.MaterialExpressionTextureCoordinate, -860, 0)
    seed = node(material, unreal.MaterialExpressionVertexColor, -860, 210)
    inputs = []
    for name in ("BoardUV", "BoardData"):
        port = unreal.CustomInput()
        port.set_editor_property("input_name", name)
        inputs.append(port)
    normal = unreal.CustomOutput()
    normal.set_editor_property("output_name", "GrainNormal")
    normal.set_editor_property("output_type", types.CMOT_FLOAT3)
    timber = node(material, unreal.MaterialExpressionCustom, -620, 100,
                  description="Weathered timber grain", code=TIMBER, output_type=types.CMOT_FLOAT4,
                  inputs=inputs, additional_outputs=[normal])
    connect(uv, timber, "BoardUV")
    connect(seed, timber, "BoardData")
    color = node(material, unreal.MaterialExpressionComponentMask, -320, 0, r=True, g=True, b=True, a=False)
    roughness = node(material, unreal.MaterialExpressionComponentMask, -320, 230, r=False, g=False, b=False, a=True)
    connect(timber, color, "")
    connect(timber, roughness, "")
    output(color, properties.MP_BASE_COLOR)
    output(roughness, properties.MP_ROUGHNESS)
    output(timber, properties.MP_NORMAL, "GrainNormal")
    library.set_metadata_tag(material, VERSION_TAG, VERSION)
    graph["finish"](material)


if __name__ == "__main__":
    main()
