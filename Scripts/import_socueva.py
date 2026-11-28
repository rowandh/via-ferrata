"""Import Socueva's aerial imagery, limestone and chapel materials in Unreal Editor.

Run after the shared Sorrosal Rock Face textures and Forest Ground maps are
available. The terrain uses UV0 for the Asón region and UV1 for the near image.
"""

import hashlib
import json
from pathlib import Path
import runpy

import unreal


ROOT = Path(unreal.Paths.project_dir()).resolve()
MANIFEST = ROOT / "research/socueva-geography.json"
MATERIALS = "/Game/Socueva/Materials"
TEXTURES = "/Game/Socueva/Textures"
REVISION = "1"
TERRAIN_REVISION = "2"
VERSION_TAG = "VF.SocuevaMaterialVersion"

GRAPH = runpy.run_path(str(ROOT / "Scripts/import_geography.py"))
ROCK = runpy.run_path(str(ROOT / "Scripts/import_valdeon.py"))
node, connect, output, scalar = (GRAPH[key] for key in ("node", "connect", "output", "scalar"))
expression = ROCK["expression"]
EDIT = unreal.MaterialEditingLibrary
LIBRARY = unreal.EditorAssetLibrary
PROPERTY = unreal.MaterialProperty
SAMPLERS = (unreal.MaterialSamplerType.SAMPLERTYPE_COLOR, unreal.MaterialSamplerType.SAMPLERTYPE_NORMAL,
            unreal.MaterialSamplerType.SAMPLERTYPE_MASKS)
GROUND_CREDIT = "Forest Ground 01 by Rob Tuytel, Poly Haven, CC0 1.0"


# Vertex alpha: earth .20, masonry .40, timber .60 and fired clay .80.
# Timber uses UV0.x along the beam and UV0.y across it, in centimetres.
CHAPEL_PBR = """
struct ChapelGrain
{
    float Hash(float3 p)
    {
        p = frac(p * float3(.1031,.11369,.13787));
        p += dot(p, p.yzx + 19.19);
        return frac((p.x + p.z) * p.y);
    }

    float Sample(float3 p)
    {
        float3 i = floor(p), f = frac(p);
        f = f * f * (3.0 - 2.0 * f);
        float4 a = float4(Hash(i), Hash(i + float3(1,0,0)),
                         Hash(i + float3(0,1,0)), Hash(i + float3(1,1,0)));
        float4 b = float4(Hash(i + float3(0,0,1)), Hash(i + float3(1,0,1)),
                         Hash(i + float3(0,1,1)), Hash(i + float3(1,1,1)));
        float4 h = lerp(a, b, f.z);
        return lerp(lerp(h.x,h.y,f.x), lerp(h.z,h.w,f.x), f.y);
    }
};
ChapelGrain grain;
float3 n = normalize(N);
float3 weights = pow(abs(n), 4.0);
weights /= max(dot(weights, float3(1,1,1)), .0001);
float3 luma = float3(.2126,.7152,.0722);
float3 stone = RockX * weights.x + RockY * weights.y + RockZ * weights.z;
float stoneLight = dot(stone,luma);
float stoneRough = dot(weights, float3(RoughX,RoughY,RoughZ));
float3 dip = weights.x * float3(0,NormalX.x,NormalX.y)
           + weights.y * float3(NormalY.x,0,NormalY.y)
           + weights.z * float3(NormalZ.x,NormalZ.y,0);
dip -= n * dot(n,dip);
float broad = grain.Sample(P / 59.0);
float mottled = grain.Sample(P / 10.5 + float3(19,2,7));
float seed = dot(Paint,luma);

float turf = smoothstep(-.027,.034,Paint.g - Paint.r + .016 * (broad - .5));
float3 soilTint = lerp(float3(.140,.101,.068), float3(.108,.139,.070), turf);
float soilContrast = clamp(.62 + 2.65 * dot(Earth,luma), .62, 1.63);
float3 soil = lerp(soilTint * soilContrast, Earth * float3(1.09,1.045,.83), .31 - .16 * turf);
soil *= lerp(.78,1.19,broad) * lerp(.92,1.09,mottled);
float3 groundDip = float3(EarthNormal.xy,0);
groundDip -= n * dot(n,groundDip);
float3 groundNormal = normalize(n + .69 * groundDip);

float mineral = smoothstep(.14,.43,seed);
float patina = smoothstep(.48,.87,broad) * smoothstep(.28,.80,mottled);
float3 limestone = lerp(stoneLight.xxx,stone,.40);
limestone = lerp(limestone,float3(.26,.246,.220),.21);
limestone *= lerp(.50,1.15,mineral) * lerp(.79,1.13,broad);
limestone = lerp(limestone, limestone * float3(.82,.93,.70), .34 * patina);
float3 stoneNormal = normalize(n + dip * lerp(.29,.67,mineral));

float2 fiberUV = WoodUV / float2(26.0,.62);
fiberUV.y += .60 * (grain.Sample(float3(WoodUV / float2(37.0,4.2),seed * 51.0)) - .5);
float footprint = max(fwidth(fiberUV.x), fwidth(fiberUV.y));
float fine = 1.0 - smoothstep(.46,1.85,footprint);
float fiber = grain.Sample(float3(fiberUV,seed * 30.0));
float growth = grain.Sample(float3(fiberUV * float2(.42,.26),seed * 41.0 + 3.0));
float timberWear = smoothstep(.24,.82,.47 * broad + .53 * growth);
float3 oak = lerp(float3(.084,.052,.030),float3(.177,.150,.114),timberWear);
oak *= lerp(.80,1.22,growth) * (1.0 + .48 * (fiber - .5) * fine);
oak *= lerp(.76,1.20,smoothstep(.075,.22,seed));
float grainHeight = .16 * fine * (fiber - .5) + .27 * (growth - .5);
float3 right = cross(ddy(P),n), up = cross(n,ddx(P));
float orientation = dot(ddx(P),right);
float3 woodDip = (right * ddx(grainHeight) + up * ddy(grainHeight))
               * sign(orientation) / max(.0001, abs(orientation));
float3 woodNormal = normalize(n - woodDip * min(1.0, .53 / max(.001,length(woodDip))));

float clayAge = smoothstep(.24,.84,.47 * broad + .32 * mottled + .21 * saturate(seed * 2.8));
float3 clay = lerp(float3(.222,.076,.037),float3(.330,.167,.096),clayAge);
clay *= lerp(.77,1.16,saturate(stoneLight * 2.7));
clay = lerp(clay, clay * float3(.86,.96,1.10), .30 * patina);
float3 clayNormal = normalize(n + .22 * dip);

float stoneClass = step(.30, Kind), woodClass = step(.50, Kind), clayClass = step(.70, Kind);
float3 result = lerp(lerp(lerp(soil,limestone,stoneClass),oak,woodClass),clay,clayClass);
float sandRoughness = lerp(.70,.975,EarthRoughness);
float mortarRoughness = lerp(.60,.95,stoneRough);
float woodRoughness = lerp(.77,.93,growth);
float clayRoughness = lerp(.62,.90,mottled);
float roughness = lerp(lerp(lerp(sandRoughness,mortarRoughness,stoneClass),woodRoughness,woodClass),
                       clayRoughness,clayClass);
SurfaceNormal = normalize(lerp(lerp(lerp(groundNormal,stoneNormal,stoneClass),woodNormal,woodClass),
                               clayNormal,clayClass));
return float4(saturate(result),roughness);
"""


def mix(material, first, second, weight, x, y, first_pin="", second_pin=""):
    result = node(material, unreal.MaterialExpressionLinearInterpolate, x, y)
    connect(first, result, "A", first_pin)
    connect(second, result, "B", second_pin)
    connect(weight, result, "Alpha")
    return result


def aerial_color(material, photos, near_extent_m):
    outer_uv, near_uv = (node(material, unreal.MaterialExpressionTextureCoordinate, -1810, i * 280,
                              coordinate_index=i) for i in range(2))
    clamped = node(material, unreal.MaterialExpressionSaturate, -1605, 280)
    connect(near_uv, clamped, "")
    outer = node(material, unreal.MaterialExpressionTextureSample, -1370, 0, texture=photos[0])
    close = node(material, unreal.MaterialExpressionTextureSample, -1370, 280, texture=photos[1])
    connect(outer_uv, outer, "")
    connect(clamped, close, "")
    width, height = near_extent_m
    weight = expression(material, "Geographic image overlap in metres", f"""
float2 edge = min(UV, 1.0 - UV) * float2({width:.4f},{height:.4f});
return smoothstep(0.0, 72.0, min(edge.x, edge.y));
""", [("UV", near_uv, "")], -1150, 520, unreal.CustomMaterialOutputType.CMOT_FLOAT1)
    return mix(material, outer, close, weight, -860, 260, "RGB", "RGB"), weight


def limestone_color(material, base, variation):
    return expression(material, "Pale Urgonian limestone and ochre patina", """
float warm = smoothstep(.49,.85,Variation.y) * lerp(.47,1.0,Variation.x);
float3 stone = lerp(float3(.97,1.025,1.055), float3(1.16,1.045,.85), warm);
float3 contrasted = max(0.0, .23 + (Base - .23) * 1.16);
return saturate(contrasted * stone * lerp(.94,1.08,Variation.x));
""", [("Base", base, ""), ("Variation", variation, "")], -210, 2160)


def wire_limestone(material, rock):
    _, _, variation, base, normal, roughness = ROCK["rock_response"](material, rock, terrain=False)
    output(limestone_color(material, base, variation), PROPERTY.MP_BASE_COLOR)
    output(normal, PROPERTY.MP_NORMAL)
    output(roughness, PROPERTY.MP_ROUGHNESS)


def wire_terrain(material, photos, rock, ground, near_extent_m):
    photo, overlap = aerial_color(material, photos, near_extent_m)
    world, face, variance, rock_base, relief, rock_rough = ROCK["rock_response"](material, rock, terrain=True)
    camera = node(material, unreal.MaterialExpressionCameraPositionWS, -1730, 720)
    vegetation = expression(material, "Meadow colour and slope mask", """
float green = smoothstep(1.025,1.24,Photo.g / max(Photo.r,.013));
float leaves = smoothstep(.76,1.015,Photo.g / max(Photo.b,.013));
float facing = smoothstep(.31,.70,abs(normalize(N).z));
float range = 1.0 - smoothstep(3800.0,22700.0,distance(P,Eye));
return green * leaves * facing * range * Near;
""", [("Photo", photo, ""), ("N", face, ""), ("P", world, ""), ("Eye", camera, ""),
        ("Near", overlap, "")], -620, 740, unreal.CustomMaterialOutputType.CMOT_FLOAT1)
    rock_weight = expression(material, "Blend exposed scarp without painting the pasture", """
float lower = length((P.xy - float2(-1450,-920)) / float2(3650,3320));
float upper = length((P.xy - float2(-10700,1800)) / float2(4120,3400));
float shelter = length((P.xy - float2(2940,-5400)) / float2(3100,2660));
float vicinity = 1.0 - smoothstep(.49,1.14,min(lower,min(upper,shelter)));
float vertical = 1.0 - abs(normalize(N).z);
float cliff = smoothstep(.41,.78,vertical + .058 * (Variation.y - .5));
float cover = smoothstep(1.12,1.42,Photo.g / max(Photo.r,.012));
cover *= smoothstep(.67,.97,Photo.g / max(Photo.b,.012));
return vicinity * cliff * lerp(1.0,.27,cover * (1.0 - smoothstep(.62,.87,vertical)));
""", [("P", world, ""), ("N", face, ""), ("Variation", variance, ""), ("Photo", photo, "")], -620, 1030,
        unreal.CustomMaterialOutputType.CMOT_FLOAT1)
    turf_uv = expression(material, "Ground scan at 142 centimetres", """
return P.xy / 142.0 + .28 * (Variation - .5);
""", [("P", world, ""), ("Variation", variance, "")], -1440, 760, unreal.CustomMaterialOutputType.CMOT_FLOAT2)
    second_uv = expression(material, "Offset ground grain across the slope", """
float2 across = float2(dot(P,float3(.78,.63,.36)),dot(P,float3(-.63,.78,.16)));
return across / 217.0 + float2(.37,.23) - .21 * Variation.yx;
""", [("P", world, ""), ("Variation", variance, "")], -1440, 1310, unreal.CustomMaterialOutputType.CMOT_FLOAT2)
    scan = scan_inputs(material, ground, turf_uv, ("Scan", "Detail", "ScanRoughness"), -1210, 740)
    second = node(material, unreal.MaterialExpressionTextureSample, -1210, 1310, texture=ground[0],
                  sampler_type=unreal.MaterialSamplerType.SAMPLERTYPE_COLOR)
    connect(second_uv, second, "")
    ground_normal = expression(material, "Meadow relief along the local ground", """
float3 n = normalize(N);
float3 bump = float3(Detail.xy,0);
bump -= n * dot(n,bump);
return normalize(n + .66 * Strength * bump);
""", [("N", face, ""), scan[1], ("Strength", vegetation, "")], -330, 740)
    ground_color = expression(material, "Preserve aerial hue and add scanned ground luminance", """
float3 linearLuma = float3(.2126,.7152,.0722);
float split = lerp(.51,.74,Variation.x);
float luma = lerp(dot(Second,linearLuma),dot(Scan,linearLuma),split);
float contrast = clamp(2.65 * (luma - .245) + .086 * (Variation.y - .5), -.30,.36);
return saturate(Photo * (1.0 + Strength * contrast));
""", [("Photo", photo, ""), scan[0], ("Second", second, "RGB"), ("Variation", variance, ""),
        ("Strength", vegetation, "")], -330, 470)
    ground_rough = expression(material, "Matte leaf litter and turf", """
return lerp(.89,lerp(.88,.98,ScanRoughness),Strength);
""", [scan[2], ("Strength", vegetation, "")], -330, 1150, unreal.CustomMaterialOutputType.CMOT_FLOAT1)
    stone = limestone_color(material, rock_base, variance)
    for i, (prop, base, texture) in enumerate(((PROPERTY.MP_BASE_COLOR, ground_color, stone),
                                              (PROPERTY.MP_NORMAL, ground_normal, relief),
                                              (PROPERTY.MP_ROUGHNESS, ground_rough, rock_rough))):
        output(mix(material, base, texture, rock_weight, 180, 550 + i * 310), prop)
    specular = expression(material, "Low reflection on nearby vegetation", "return .17 - .085 * Ground * (1.0 - Stone);",
                          [("Ground", vegetation, ""), ("Stone", rock_weight, "")], 180, 1520,
                          unreal.CustomMaterialOutputType.CMOT_FLOAT1)
    output(specular, PROPERTY.MP_SPECULAR)


def scan_inputs(material, textures, uv, fields, x, y):
    inputs = []
    for index, (texture, sampler, field, channel) in enumerate(zip(textures, SAMPLERS, fields, ("RGB", "RGB", "R"))):
        sample = node(material, unreal.MaterialExpressionTextureSample, x, y + index * 195,
                      sampler_type=sampler, texture=texture)
        connect(uv, sample, "")
        inputs.append((field, sample, channel))
    return inputs


def wire_chapel(material, rock, ground):
    world = node(material, unreal.MaterialExpressionWorldPosition, -1680, 0)
    face = node(material, unreal.MaterialExpressionVertexNormalWS, -1680, 160)
    paint = node(material, unreal.MaterialExpressionVertexColor, -1680, 330)
    beam = node(material, unreal.MaterialExpressionTextureCoordinate, -1680, 500)
    inputs = [("P", world, ""), ("N", face, ""), ("Paint", paint, ""), ("Kind", paint, "A"), ("WoodUV", beam, "")]
    stone_uv = expression(material, "Masonry scan across its three planes", "return P / 82.0;",
                          [("P", world, "")], -1450, 780)
    for axis, (r, g, b) in enumerate(((False, True, True), (True, False, True), (True, True, False))):
        y = 745 + axis * 610
        uv = node(material, unreal.MaterialExpressionComponentMask, -1220, y, r=r, g=g, b=b, a=False)
        connect(stone_uv, uv, "")
        fields = [part + "XYZ"[axis] for part in ("Rock", "Normal", "Rough")]
        inputs.extend(scan_inputs(material, rock, uv, fields, -1030, y))
    earth_uv = expression(material, "Earth scan at 126 centimetres", "return P.xy / 126.0;", [("P", world, "")],
                          -1220, 2575, unreal.CustomMaterialOutputType.CMOT_FLOAT2)
    inputs.extend(scan_inputs(material, ground, earth_uv, ("Earth", "EarthNormal", "EarthRoughness"), -1030, 2575))

    parameters = []
    for name, _, _ in inputs:
        entry = unreal.CustomInput()
        entry.set_editor_property("input_name", name)
        parameters.append(entry)
    surface = unreal.CustomOutput()
    surface.set_editor_property("output_name", "SurfaceNormal")
    surface.set_editor_property("output_type", unreal.CustomMaterialOutputType.CMOT_FLOAT3)
    body = node(material, unreal.MaterialExpressionCustom, -670, 300, description="San Juan chapel materials",
                code=CHAPEL_PBR, inputs=parameters, additional_outputs=[surface],
                output_type=unreal.CustomMaterialOutputType.CMOT_FLOAT4)
    for name, source, pin in inputs:
        connect(source, body, name, pin)
    for prop, color_mask, y in ((PROPERTY.MP_BASE_COLOR, True, 300), (PROPERTY.MP_ROUGHNESS, False, 580)):
        packed = node(material, unreal.MaterialExpressionComponentMask, -190, y,
                      r=color_mask, g=color_mask, b=color_mask, a=not color_mask)
        connect(body, packed, "")
        output(packed, prop)
    output(body, PROPERTY.MP_NORMAL, "SurfaceNormal")
    output(scalar(material, .24, -190, 845), PROPERTY.MP_SPECULAR)


def prepare_material(name, build, credits, *, revision=REVISION):
    material = GRAPH["material"](name, folder=MATERIALS)
    if material is None:
        path = MATERIALS + "/" + name
        material = unreal.load_asset(path)
        if not isinstance(material, unreal.Material):
            raise RuntimeError(f"Cannot prepare Socueva material at {path}")
        version = LIBRARY.get_metadata_tag(material, VERSION_TAG)
        if version not in (revision, REVISION, "building"):
            raise RuntimeError(f"Unexpected asset at the Socueva generated path {path}")
        required = (PROPERTY.MP_BASE_COLOR, PROPERTY.MP_NORMAL, PROPERTY.MP_ROUGHNESS)
        if version == revision and all(EDIT.get_material_property_input_node(material, p) for p in required):
            return
        for old_expression in list(EDIT.get_material_expressions(material)):
            EDIT.delete_material_expression(material, old_expression)
    LIBRARY.set_metadata_tag(material, VERSION_TAG, "building")
    material.set_editor_property("tangent_space_normal", False)
    build(material)
    for tag, credit in credits.items():
        LIBRARY.set_metadata_tag(material, tag, credit)
    LIBRARY.set_metadata_tag(material, VERSION_TAG, revision)
    GRAPH["finish"](material)


def build_socueva_geography():
    details = json.loads(MANIFEST.read_text(encoding="utf-8"))
    mdt05, mdt25, region, near = details["downloaded_sources"]
    imagery = ((region, "T_SocuevaPNOA_Ason"), (near, "T_SocuevaPNOA_Near"))
    for record, _ in imagery:
        data = (ROOT / record["path"]).read_bytes()
        if len(data) != record["size_bytes"] or hashlib.sha256(data).hexdigest() != record["sha256"]:
            raise ValueError(f"Socueva orthophoto differs from the pinned source: {record['path']}")
    rock = [unreal.load_asset(ROCK["ROCK_TEXTURES"] + part) for part in ("Color", "Normal", "Roughness")]
    ground = [unreal.load_asset("/Game/Textures/T_ForestGround_" + part) for part in ("BaseColor", "Normal", "Roughness")]
    if not all(isinstance(texture, unreal.Texture2D) for texture in rock + ground):
        raise RuntimeError("Prepare the shared Rock Face and Forest Ground textures before Socueva")

    for folder in (MATERIALS, TEXTURES):
        LIBRARY.make_directory(folder)
    photos = [GRAPH["prepare_orthophoto"](record["path"], name, record["attribution"], folder=TEXTURES)
              for record, name in imagery]
    west, south, east, north = near["bounds_crs84_west_south_east_north"]
    near_extent_m = ((east - west) * 81188.950410, (north - south) * 111097.911580)
    prepare_material("M_SocuevaLimestone", lambda mat: wire_limestone(mat, rock),
                     {"VF.SourceAttribution": ROCK["ROCK_CREDIT"]})
    prepare_material("M_SocuevaGeography", lambda mat: wire_terrain(mat, photos, rock, ground, near_extent_m), {
        "VF.SourceAttribution": "Obra derivada de " + region["attribution"],
        "VF.TerrainSourceAttribution": "Obra derivada de " + mdt05["attribution"] + " y " + mdt25["attribution"],
        "VF.RockSourceAttribution": ROCK["ROCK_CREDIT"],
        "VF.GroundSourceAttribution": GROUND_CREDIT,
    }, revision=TERRAIN_REVISION)
    prepare_material("M_SocuevaChapelDetails", lambda mat: wire_chapel(mat, rock, ground), {
        "VF.RockSourceAttribution": ROCK["ROCK_CREDIT"], "VF.GroundSourceAttribution": GROUND_CREDIT,
    })
    unreal.log("Socueva geography, limestone and chapel detail materials ready")


if __name__ == "__main__":
    build_socueva_geography()
