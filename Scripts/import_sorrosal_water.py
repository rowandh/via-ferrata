"""Create the procedural Sorrosal water materials in Unreal Editor."""

from pathlib import Path
import runpy

import unreal


MATERIALS = "/Game/Sorrosal/Materials"
VERSION_TAG = "VF.SorrosalWaterVersion"
VERSION = "4"
EDIT = unreal.MaterialEditingLibrary
LIBRARY = unreal.EditorAssetLibrary


VALUE_NOISE = """
struct SorrosalNoise
{
    float Hash(float2 p)
    {
        float3 q = frac(float3(p.x, p.y, p.x) * float3(0.1031, 0.1030, 0.0973));
        q += dot(q, q.yzx + 33.33);
        return frac((q.x + q.y) * q.z);
    }

    float Value(float2 p)
    {
        float2 id = floor(p);
        float2 t = frac(p);
        t = t * t * (3.0 - 2.0 * t);
        return lerp(lerp(Hash(id), Hash(id + float2(1, 0)), t.x),
                    lerp(Hash(id + float2(0, 1)), Hash(id + 1.0), t.x), t.y);
    }
};
SorrosalNoise noise;
"""


FALL_COVERAGE = VALUE_NOISE + """
float t = FlowUV.y - Seconds;
float angle = FlowUV.x * 6.2831853 + 0.17 * sin(FlowUV.y * 5.8);
float2 around = float2(cos(angle), sin(angle));
float churn = noise.Value(5.0 * around + float2(0.0, t * 3.2));
float flecks = noise.Value(17.0 * around + float2(0.0, t * 12.0));
float fission = smoothstep(0.24, 0.56, HeightUV.x) * (1.0 - smoothstep(0.81, 0.99, HeightUV.x));
return saturate((0.64 * churn + 0.36 * flecks + 0.22 - 0.44 * fission) * 3.3);
"""


FALL_FOAM = VALUE_NOISE + """
// V carries time since the water crossed the lip, so a uniform translation
// in V accelerates in metres per second as the water falls.
float t = FlowUV.y - Seconds;
float angle = FlowUV.x * 6.2831853 + 0.17 * sin(FlowUV.y * 4.8);
float2 around = float2(cos(angle), sin(angle));
float2 fineUV = around * 13.0 + float2(0.0, t * 24.0);
float fineRange = 1.0 - smoothstep(0.60, 1.7, max(fwidth(fineUV.x), fwidth(fineUV.y)));
float broad = noise.Value(around * 5.5 + float2(0.0, t * 4.8));
float strands = lerp(0.5, noise.Value(fineUV), fineRange);
float coarse = noise.Value(around * 1.85 + float2(0.0, t * 2.5));
return saturate(0.38 + 0.42 * broad + 0.24 * strands + 0.25 * coarse + 0.20 * smoothstep(0.63, 0.97, HeightUV.x));
"""


FALL_NORMAL = VALUE_NOISE + """
float2 coord = float2(FlowUV.x * 36.0, (FlowUV.y - Seconds) * 13.0);
float bend = 1.0 - smoothstep(0.7, 2.4, max(fwidth(coord.x), fwidth(coord.y)));
float x = noise.Value(coord) - noise.Value(coord + float2(0.39, 0.10));
float y = noise.Value(coord * 0.64 + 0.23) - noise.Value(coord * 0.64 + float2(0.23, 0.62));
return normalize(float3(0.46 * bend * x, 0.32 * bend * y, 1.0));
"""


POOL_FOAM = VALUE_NOISE + """
float d = length(ImpactUV);
float2 flow = PoolUV * float2(1.8, 1.5) - float2(0.1, 1.48) * Seconds;
float grain = noise.Value(flow * 2.70);
float churn = noise.Value(flow * 0.80 + float2(-0.42, 0.37) * Seconds);
float pulse = sin(d * 8.2 - Seconds * 8.7 + 2.7 * churn) * 0.5 + 0.5;
float splash = exp(-d * 0.60) * (0.60 + 0.39 * pulse) * smoothstep(0.20, 0.70, 0.66 * churn + 0.34 * grain);
float riffles = smoothstep(0.39, 0.76, 0.59 * churn + 0.41 * grain) * (1.0 - 0.83 * Bank);
return saturate(lerp(splash, riffles, IsChannel));
"""


POOL_NORMAL = """
float dist = length(ImpactUV);
float pulse = cos(dist * 9.3 - Seconds * 7.8) * exp(-0.47 * dist) * (1.0 - IsChannel);
float2 along = float2(0.46, 0.89);
float2 crosswind = float2(0.89, -0.46);
float a = dot(PoolUV, along) * 5.0 - Seconds * 4.1;
float b = dot(PoolUV, crosswind) * 9.1 + Seconds * 4.3;
float c = dot(PoolUV, float2(-0.24, 0.97)) * 19.2 - Seconds * 7.0;
float2 fine = along * cos(a + 0.18 * sin(b)) * 0.054 + crosswind * cos(b) * 0.043;
fine += float2(-0.24, 0.97) * cos(c) * (0.064 - 0.05 * smoothstep(0.85, 2.8, fwidth(c)));
float2 radial = ImpactUV * rsqrt(max(dot(ImpactUV, ImpactUV), 0.06));
return normalize(float3(fine + radial * (pulse * 0.087), 1.0));
"""


SPRAY_OPACITY = VALUE_NOISE + """
float age = frac(Seed + Seconds * lerp(0.72, 1.32, Speed));
float2 p = SpriteUV * 2.0 - 1.0;
p.x += (age - 0.4) * p.y * (SecondarySeed - 0.5) * 0.85;
float softEdge = saturate(1.0 - dot(p, p));
float fleck = noise.Value(SpriteUV * float2(4.5, 6.0) + float2(Seed, 1.5 * age) * 7.0);
float spray = smoothstep(0.04, 0.17, age) * (1.0 - smoothstep(0.43, 0.98, age));
return softEdge * softEdge * spray * lerp(0.032, 0.235, smoothstep(0.23, 0.72, fleck));
"""


SPRAY_DRIFT = """
float age = frac(Seed + Seconds * lerp(0.72, 1.32, Speed));
float tt = age * (1.2 - 0.20 * age);
float rise = 72.0 * sin(age * 1.70) * (0.84 + 0.32 * Seed);
return float3(Drift * tt, lerp(-210.0 * age * age, rise, FromImpact));
"""


def generated_material(helpers, name, *, two_sided=False, translucent=False, unique_output=None):
    material = helpers["material"](name, two_sided=two_sided, translucent=translucent, folder=MATERIALS)
    if material is not None:
        return material
    material = unreal.load_asset(MATERIALS + "/" + name)
    expressions = list(EDIT.get_material_expressions(material))
    valid_output = unique_output is None or sum(isinstance(node, unique_output) for node in expressions) == 1
    if LIBRARY.get_metadata_tag(material, VERSION_TAG) == VERSION and valid_output:
        return None
    # UE's bulk delete walks the same array it mutates. Use a snapshot so no
    # expression survives a regeneration, including singleton shader outputs.
    for expression in expressions:
        EDIT.delete_material_expression(material, expression)
    if EDIT.get_num_material_expressions(material) != 0:
        raise RuntimeError(f"Unable to clear generated water graph {name}")
    return material


def custom(helpers, material, title, output_type, code, inputs, *, x, y):
    ports = []
    for name, _, _ in inputs:
        port = unreal.CustomInput()
        port.set_editor_property("input_name", name)
        ports.append(port)
    shader = helpers["node"](material, unreal.MaterialExpressionCustom, x, y,
        description=title, output_type=output_type, inputs=ports, code=code)
    for name, source, pin in inputs:
        helpers["connect"](source, shader, name, pin)
    return shader


def finish(helpers, material):
    LIBRARY.set_metadata_tag(material, VERSION_TAG, VERSION)
    helpers["finish"](material)


def mix(helpers, material, values, alpha, y):
    node, connect = helpers["node"], helpers["connect"]
    interpolation = node(material, unreal.MaterialExpressionLinearInterpolate, -420, y)
    constant = helpers["scalar"] if isinstance(values[0], (int, float)) else helpers["color"]
    connect(constant(material, values[0], -670, y - 65), interpolation, "A")
    connect(constant(material, values[1], -670, y + 65), interpolation, "B")
    connect(alpha, interpolation, "Alpha")
    return interpolation


def build_falling_water(helpers):
    material = generated_material(helpers, "M_SorrosalFall", two_sided=True)
    if material is None:
        return
    material.set_editor_property("blend_mode", unreal.BlendMode.BLEND_MASKED)
    material.set_editor_property("opacity_mask_clip_value", 0.48)
    node, output = helpers["node"], helpers["output"]
    types = unreal.CustomMaterialOutputType
    properties = unreal.MaterialProperty
    uv0 = node(material, unreal.MaterialExpressionTextureCoordinate, -1480, 0)
    uv1 = node(material, unreal.MaterialExpressionTextureCoordinate, -1480, 180, coordinate_index=1)
    time = node(material, unreal.MaterialExpressionTime, -1480, 360)
    inputs = (("FlowUV", uv0, ""), ("HeightUV", uv1, ""), ("Seconds", time, ""))
    coverage = custom(helpers, material, "Turbulent sheet edges", types.CMOT_FLOAT1, FALL_COVERAGE, inputs, x=-1120, y=0)
    foam = custom(helpers, material, "Gravity-advected foam", types.CMOT_FLOAT1, FALL_FOAM, inputs, x=-1120, y=250)
    normal = custom(helpers, material, "Water crest normals", types.CMOT_FLOAT3, FALL_NORMAL,
        (inputs[0], inputs[2]), x=-1120, y=525)
    output(coverage, properties.MP_OPACITY_MASK)
    output(normal, properties.MP_NORMAL)
    output(mix(helpers, material, ((0.072, 0.16, 0.19), (0.78, 0.84, 0.85)), foam, 0), properties.MP_BASE_COLOR)
    output(mix(helpers, material, (0.14, 0.54), foam, 250), properties.MP_ROUGHNESS)
    # The localized fill retains foamed water detail inside the shadowed gorge.
    output(mix(helpers, material, ((0.055, 0.075, 0.090), (1.72, 1.85, 1.90)), foam, 500), properties.MP_EMISSIVE_COLOR)
    output(helpers["scalar"](material, 0.31, -420, 740), properties.MP_SPECULAR)
    finish(helpers, material)


def build_water_surface(helpers):
    water_output = unreal.MaterialExpressionSingleLayerWaterMaterialOutput
    material = generated_material(helpers, "M_SorrosalWaterSurface", unique_output=water_output)
    if material is None:
        return
    material.set_editor_property("shading_model", unreal.MaterialShadingModel.MSM_SINGLE_LAYER_WATER)
    node, connect, output = helpers["node"], helpers["connect"], helpers["output"]
    types = unreal.CustomMaterialOutputType
    properties = unreal.MaterialProperty
    uv0 = node(material, unreal.MaterialExpressionTextureCoordinate, -1400, 0)
    uv1 = node(material, unreal.MaterialExpressionTextureCoordinate, -1400, 170, coordinate_index=1)
    time = node(material, unreal.MaterialExpressionTime, -1400, 340)
    tint = node(material, unreal.MaterialExpressionVertexColor, -1400, 490)
    inputs = (("PoolUV", uv0, ""), ("ImpactUV", uv1, ""), ("Seconds", time, ""), ("IsChannel", tint, "R"))
    foam = custom(helpers, material, "Plunge and current foam", types.CMOT_FLOAT1, POOL_FOAM,
        (*inputs, ("Bank", tint, "G")), x=-1120, y=0)
    normal = custom(helpers, material, "Wave normals", types.CMOT_FLOAT3, POOL_NORMAL, inputs, x=-1120, y=265)
    output(normal, properties.MP_NORMAL)
    output(mix(helpers, material, ((0.012, 0.054, 0.056), (0.76, 0.84, 0.80)), foam, 0), properties.MP_BASE_COLOR)
    output(mix(helpers, material, (0.105, 0.65), foam, 235), properties.MP_ROUGHNESS)
    output(mix(helpers, material, (0.082, 0.92), foam, 465), properties.MP_OPACITY)
    output(helpers["scalar"](material, 0.255, -420, 690), properties.MP_SPECULAR)

    water = node(material, water_output, -300, 860)
    color = helpers["color"]
    connect(color(material, (0.00052, 0.00168, 0.00148), -630, 825), water, "ScatteringCoefficients")
    connect(color(material, (0.019, 0.0044, 0.0058), -630, 970), water, "AbsorptionCoefficients")
    connect(helpers["scalar"](material, 0.24, -630, 1115), water, "PhaseG")
    if sum(isinstance(expression, water_output) for expression in EDIT.get_material_expressions(material)) != 1:
        raise RuntimeError("Sorrosal pools require exactly one Single Layer Water output")
    finish(helpers, material)


def build_spray(helpers):
    material = generated_material(helpers, "M_SorrosalSpray", two_sided=True, translucent=True)
    if material is None:
        return
    node, connect, output = helpers["node"], helpers["connect"], helpers["output"]
    types = unreal.CustomMaterialOutputType
    properties = unreal.MaterialProperty
    uv0 = node(material, unreal.MaterialExpressionTextureCoordinate, -1320, 180)
    uv1 = node(material, unreal.MaterialExpressionTextureCoordinate, -1320, 370, coordinate_index=1)
    tint = node(material, unreal.MaterialExpressionVertexColor, -1320, 0)
    time = node(material, unreal.MaterialExpressionTime, -1320, 550)
    common = (("Seed", tint, "R"), ("Speed", tint, "G"), ("Seconds", time, ""))
    opacity = custom(helpers, material, "Soft spray envelope", types.CMOT_FLOAT1, SPRAY_OPACITY,
        (*common, ("SecondarySeed", tint, "B"), ("SpriteUV", uv0, "")), x=-900, y=0)
    drift = custom(helpers, material, "Rising and spreading mist", types.CMOT_FLOAT3, SPRAY_DRIFT,
        (*common, ("Drift", uv1, ""), ("FromImpact", tint, "A")), x=-900, y=370)
    vertex_fade = node(material, unreal.MaterialExpressionDepthFade, -480, 0, fade_distance_default=77.0)
    connect(opacity, vertex_fade, "Opacity")
    output(vertex_fade, properties.MP_OPACITY)
    output(drift, properties.MP_WORLD_POSITION_OFFSET)
    output(helpers["color"](material, (0.91, 1.0, 1.06), -480, 195), properties.MP_EMISSIVE_COLOR)
    finish(helpers, material)


def main():
    helpers = runpy.run_path(str(Path(__file__).with_name("create_materials.py")))
    LIBRARY.make_directory(MATERIALS)
    build_falling_water(helpers)
    build_water_surface(helpers)
    build_spray(helpers)
    unreal.log("Sorrosal water materials ready: gravity-driven sheets, refractive pools and spray")


if __name__ == "__main__":
    main()
