"""Prepare the Deva aerial imagery, pale limestone and La Hermida materials."""

import hashlib
import json
from pathlib import Path
import runpy

import unreal


ROOT = Path(unreal.Paths.project_dir()).resolve()
MATERIALS = "/Game/Penarruscos/Materials"
TEXTURES = "/Game/Penarruscos/Textures"
VERSION = "1"
TERRAIN_VERSION = "2"
LIMESTONE_VERSION = "2"
VERSION_TAG = "VF.PenarruscosMaterialVersion"

SOCUEVA = runpy.run_path(str(ROOT / "Scripts/import_socueva.py"))
GRAPH, ROCK = SOCUEVA["GRAPH"], SOCUEVA["ROCK"]
node, connect, output, scalar = (GRAPH[name] for name in ("node", "connect", "output", "scalar"))
expression, mix = SOCUEVA["expression"], SOCUEVA["mix"]
PROPERTY = unreal.MaterialProperty
OUTPUT = unreal.CustomMaterialOutputType
LIBRARY = unreal.EditorAssetLibrary
EDIT = unreal.MaterialEditingLibrary
GROUND_CREDIT = SOCUEVA["GROUND_CREDIT"]


VILLAGE_PBR = """
float3 n = normalize(N);
float masonry = step(.24, Kind) * (1.0 - step(.42, Kind));
float tile = step(.42, Kind) * (1.0 - step(.74, Kind));
float clay = tile * (1.0 - step(.585, Kind));
float pale = step(.74, Kind) * (1.0 - step(.90, Kind));
float glazed = step(.90, Kind);
float plaster = 1.0 - masonry - tile - pale - glazed;

float sourceLight = dot(Scan, float3(.2126,.7152,.0722));
float stableGrain = lerp(.82,1.20,Variance.x) * lerp(.93,1.08,Variance.y);
float porous = clamp(.78 + sourceLight * .65, .71, 1.19);
float3 pigment = Paint.rgb * lerp(1.0, stableGrain * porous, 1.0 - glazed);
pigment *= lerp(1.0, lerp(.76,1.08,sourceLight), masonry);

float columnWidth = lerp(29.0, 21.0, clay);
float courseLength = lerp(35.0, 34.0, clay);
float2 units = UV / float2(columnWidth,courseLength);
float footprint = max(fwidth(units.x),fwidth(units.y));
float readability = 1.0 - smoothstep(.28,1.35,footprint);
float shifted = units.x + .5 * fmod(abs(floor(units.y)),2.0) * (1.0 - clay);
float lane = frac(shifted);
float course = frac(units.y + .024 * (Variance.y-.5));
float lap = (1.0 - smoothstep(.012,.106,course)) * readability;
float slot = (1.0 - smoothstep(.017,.088,min(lane,1.0-lane))) * readability;
float rounding = (1.0 - cos(lane * 6.2831853)) * .5 * readability;
float tileTone = 1.0 - .16 * lap - .17 * slot + clay * .13 * (rounding - .5);
pigment *= lerp(1.0,tileTone,tile);
pigment *= lerp(1.0,.94 + .12 * sourceLight,pale);

float3 east = normalize(cross(abs(n.z) < .95 ? float3(0,0,1) : float3(0,1,0), n));
float3 along = cross(n,east);
float grainStrength = .28 * plaster + .63 * masonry + .25 * tile + .13 * pale;
float3 scanBump = grainStrength * (east * ScanNormal.x + along * ScanNormal.y);
float reliefCm = tile * (clay * .28 * rounding - .19 * lap - .08 * slot);
float3 rowX = cross(ddy(P),n), rowY = cross(n,ddx(P));
float determinant = dot(ddx(P),rowX);
float3 tileSlope = (rowX * ddx(reliefCm) + rowY * ddy(reliefCm)) *
                   sign(determinant) / max(.0001,abs(determinant));
tileSlope *= min(1.0,.52/max(.001,length(tileSlope)));
SurfaceNormal = normalize(n + scanBump - tileSlope);

float roughness = lerp(.76,.94,ScanRoughness);
roughness = lerp(roughness, .81 + .10 * Variance.y, masonry);
roughness = lerp(roughness, .68 + .17 * sourceLight, tile);
roughness = lerp(roughness, .27 + .13 * Variance.y, glazed);
return float4(saturate(pigment),roughness);
"""


def chalky_limestone(material, base, variation):
    return expression(material, "Pale weathering on Deva limestone", """
float luma = dot(Base, float3(.2126,.7152,.0722));
float contrast = max(.062, .245 + 1.53 * (luma - .245));
float warmth = smoothstep(.29,.77,.58*Variation.x + .42*Variation.y);
float3 limestone = contrast * lerp(float3(.86,.96,1.03),float3(1.16,1.055,.88),warmth);
limestone *= lerp(.87,1.13,Variation.x);
float chalking = smoothstep(.47,.88,Variation.y) * lerp(.14,.41,Variation.x);
float3 mineral = lerp(float3(.33,.342,.34),float3(.43,.395,.32),warmth);
return saturate(lerp(limestone,mineral,chalking) + .12 * (Base - luma.xxx));
""", [("Base", base, ""), ("Variation", variation, "")], -320, 1410)


def wire_limestone(material, rock):
    world, geometry_normal, variation, albedo, normal, roughness = ROCK["rock_response"](material, rock, terrain=False)
    stone = chalky_limestone(material, albedo, variation)
    eye = node(material, unreal.MaterialExpressionCameraPositionWS, -1720, 3700)
    detail_strength = expression(material, "Fine limestone only within visible reach", """
return 1.0 - smoothstep(550.0,1680.0,distance(P,Eye));
""", [("P", world, ""), ("Eye", eye, "")], -1460, 3700, OUTPUT.CMOT_FLOAT1)
    uv = expression(material, "Secondary limestone scan at 79 centimetres", """
float3 stone = float3(P.x + .09*P.z, P.y - .08*P.x, P.z + .06*P.y);
float3 warp = float3(Variation.x,Variation.y,Variation.x-Variation.y) * .24;
return stone / 79.0 + float3(2.35,6.01,9.62) + warp;
""", [("P", world, ""), ("Variation", variation, "")], -1460, 3950)
    triplanar = expression(material, "Project the limestone pores through ledges and ceilings", """
float3 w = pow(abs(normalize(N)),4.0);
return w / max(dot(w,float3(1,1,1)),.0001);
""", [("N", geometry_normal, "")], -1460, 4140)
    texture_fields = []
    for axis, (red, green, blue) in enumerate(((False, True, True), (True, False, True), (True, True, False))):
        y = 4360 + axis * 450
        plane = node(material, unreal.MaterialExpressionComponentMask, -1220, y, r=red, g=green, b=blue, a=False)
        connect(uv, plane, "")
        axis_name = "XYZ"[axis]
        texture_fields.append(SOCUEVA["scan_inputs"](material, rock[:2], plane,
                                                      ("Scan" + axis_name, "Normal" + axis_name), -1010, y))
    fields = [("Strength", detail_strength, ""), ("Weights", triplanar, "")]
    surface_color = expression(material, "Fine mineral colour from the secondary rock scan", """
float3 coarse = ScanX*Weights.x + ScanY*Weights.y + ScanZ*Weights.z;
float luma = dot(coarse,float3(.2126,.7152,.0722));
float contrast = clamp(.775 + 1.04*luma,.72,1.25);
return saturate(Base*lerp(1.0,contrast,Strength));
""", [("Base", stone, ""), *fields, *(layer[0] for layer in texture_fields)], -460, 3840)
    surface_normal = expression(material, "Large fractures and smaller limestone pores", """
float3 n = normalize(N);
float3 grains = Weights.x*float3(0,NormalX.x,NormalX.y) + Weights.y*float3(NormalY.x,0,NormalY.y)
              + Weights.z*float3(NormalZ.x,NormalZ.y,0);
grains -= n * dot(n,grains);
return normalize(lerp(n,Relief,.93) + Strength*.38*grains);
""", [("N", geometry_normal, ""), ("Relief", normal, ""), *fields,
        *(layer[1] for layer in texture_fields)], -460, 4160)
    output(surface_color, PROPERTY.MP_BASE_COLOR)
    output(surface_normal, PROPERTY.MP_NORMAL)
    output(roughness, PROPERTY.MP_ROUGHNESS)
    output(scalar(material, .18, 30, 1130), PROPERTY.MP_SPECULAR)


def wire_geography(material, photos, extent, rock, ground):
    photo, near = SOCUEVA["aerial_color"](material, photos, extent)
    world, normal, variation, rock_base, rock_normal, rock_roughness = ROCK["rock_response"](material, rock, terrain=True)
    slope = expression(material, "Distinguish the limestone escarpment from pasture", """
float west = length((P.xy - float2(-5450,-4250))/float2(11250,9750));
float east = length((P.xy - float2(14300,-13600))/float2(14100,16500));
float close = 1.0-smoothstep(.47,1.20,min(west,east));
float grade = 1.0 - abs(normalize(N).z);
float canopy = smoothstep(1.09,1.37,Photo.g / max(.013,Photo.r));
return close * smoothstep(.36,.70,grade + .055*(Variation.y-.5)) *
       lerp(1.0,.25,canopy * (1.0 - smoothstep(.63,.89,grade)));
""", [("P", world, ""), ("N", normal, ""), ("Photo", photo, ""), ("Variation", variation, "")],
        -740, 1230, OUTPUT.CMOT_FLOAT1)
    camera = node(material, unreal.MaterialExpressionCameraPositionWS, -1730, 850)
    turf = expression(material, "Retain aerial colour on close pasture", """
float green = smoothstep(1.025,1.23,Photo.g/max(Photo.r,.013)) *
              smoothstep(.74,1.015,Photo.g/max(Photo.b,.013));
float slope = smoothstep(.32,.72,abs(normalize(N).z));
return Near * green * slope * (1.0 - smoothstep(3700.0,20500.0,distance(Eye,P)));
""", [("Photo", photo, ""), ("N", normal, ""), ("P", world, ""), ("Eye", camera, ""), ("Near", near, "")],
        -750, 780, OUTPUT.CMOT_FLOAT1)
    toe_coverage = expression(material, "Worn ground and scree at the route toe", """
float2 toe = (P.xy-float2(200,135))/float2(3380,2790);
float foreground = (1.0 - smoothstep(.52,1.35,length(toe))) *
                   (1.0 - smoothstep(960.0,1960.0,abs(P.z + 100.0))) *
                   (1.0 - smoothstep(4650.0,8450.0,distance(P,Eye)));
float ground = smoothstep(.23,.72,abs(normalize(N).z));
float green = smoothstep(.014,.081,Photo.g-Photo.r);
float blueShade = smoothstep(.012,.064,Photo.b-Photo.r) * .51;
float cover = saturate(max(green,blueShade) + .30*(Variation.x-.5));
float offTrack = abs(P.y - .43*P.x-40.0 + 56.0*(Variation.y-.5));
float wear = (1.0 - smoothstep(48.0,153.0,offTrack)) *
             smoothstep(-278.0,65.0,P.x) * (1.0-smoothstep(665.0,1340.0,P.x));
return float3(foreground*ground,cover,wear);
""", [("P", world, ""), ("Eye", camera, ""), ("N", normal, ""), ("Photo", photo, ""),
        ("Variation", variation, "")], -750, 1030)
    ground_strength = expression(material, "Keep relief across shaded ground near the toe", "return max(Turf,Toe.x);",
                                 [("Turf", turf, ""), ("Toe", toe_coverage, "")], -500, 1150,
                                 OUTPUT.CMOT_FLOAT1)
    uv = expression(material, "Valley-floor plant litter at 1.18 metres",
                    "return P.xy / 118.0 + (Variation - .5)*.31;",
                    [("P", world, ""), ("Variation", variation, "")],
                    -1470, 920, OUTPUT.CMOT_FLOAT2)
    scan = SOCUEVA["scan_inputs"](material, ground, uv, ("Scan", "Relief", "Roughness"), -1240, 920)
    offset_uv = expression(material, "Litter from a second direction at 2.16 metres", """
float2 alignment = float2(dot(P,float3(.78,.63,.43)),dot(P,float3(-.63,.78,.14)));
return alignment/216.0 + float2(.42,.14) + .28*Variation.yx;
""", [("P", world, ""), ("Variation", variation, "")], -1470, 1510, OUTPUT.CMOT_FLOAT2)
    offset_scan = node(material, unreal.MaterialExpressionTextureSample, -1240, 1510, texture=ground[0])
    connect(offset_uv, offset_scan, "")
    floor_color = expression(material, "Local soil, fallen leaves and pale scree", """
float3 weights=float3(.2126,.7152,.0722);
float luma = lerp(dot(Scan,weights),dot(OffsetScan,weights),.34);
float contrast = clamp(2.65*(luma-.245) + .12*(Variation.y-.5),-.31,.38);
float3 aerial = Photo*(1.0 + Turf*contrast);
float green = saturate(.88*Toe.y - .67*Toe.z + .21*(Variation.x-.5));
float chalk = smoothstep(.14,.47,dot(Photo,weights)) * (1.0 - .77*green);
float3 dirt = lerp(float3(.142,.106,.064),float3(.263,.234,.182),chalk*.79);
float3 leafLitter = lerp(float3(.087,.122,.055),float3(.104,.145,.069),Variation.y);
float3 ground = lerp(dirt,leafLitter,green) * (1.0 + contrast);
return saturate(lerp(aerial,ground,Toe.x*.94));
""", [("Photo", photo, ""), scan[0], ("OffsetScan", offset_scan, "RGB"), ("Variation", variation, ""),
        ("Turf", turf, ""), ("Toe", toe_coverage, "")], -360, 660)
    floor_normal = expression(material, "Matte grass and soil relief", """
float3 n = normalize(N);
float3 bump=float3(Relief.xy,0);
return normalize(n + Strength*.81*(bump-n*dot(n,bump)));
""", [("N", normal, ""), scan[1], ("Strength", ground_strength, "")], -350, 915)
    floor_roughness = expression(material, "Matte grass and soil roughness",
                                  "return lerp(.90,lerp(.903,.994,Roughness),Strength);",
                                  [scan[2], ("Strength", ground_strength, "")], -350, 1260, OUTPUT.CMOT_FLOAT1)
    stone_color = chalky_limestone(material, rock_base, variation)
    inputs = ((PROPERTY.MP_BASE_COLOR, floor_color, stone_color), (PROPERTY.MP_NORMAL, floor_normal, rock_normal),
              (PROPERTY.MP_ROUGHNESS, floor_roughness, rock_roughness))
    for i, (prop, floor, cliff) in enumerate(inputs):
        output(mix(material, floor, cliff, slope, 220, 520 + 280 * i), prop)
    output(scalar(material, .15, 220, 1420), PROPERTY.MP_SPECULAR)


def wire_village(material, rock):
    world = node(material, unreal.MaterialExpressionWorldPosition, -1730, 360)
    normal = node(material, unreal.MaterialExpressionVertexNormalWS, -1730, 530)
    paint = node(material, unreal.MaterialExpressionVertexColor, -1730, 180)
    uv = node(material, unreal.MaterialExpressionTextureCoordinate, -1730, 0)
    coarse_uv = expression(material, "Offsets for facade weathering", "return UV/512.0 + float2(P.z,P.x)/2900.0;",
                           [("UV", uv, ""), ("P", world, "")], -1470, 580, OUTPUT.CMOT_FLOAT2)
    coarse = node(material, unreal.MaterialExpressionTextureSample, -1230, 580, texture=rock[0])
    connect(coarse_uv, coarse, "")
    variation = expression(material, "Broad plaster and roof patina", "return smoothstep(.07,.44,Patch.rg);",
                           [("Patch", coarse, "RGB")], -1010, 620, OUTPUT.CMOT_FLOAT2)
    scan_uv = expression(material, "Plaster grain and weathered stone at real scale", """
float size = lerp(38.0,88.0,step(.24,Kind) * (1.0 - step(.42,Kind)));
return UV / size + .21 * Variation;
""", [("UV", uv, ""), ("Kind", paint, "A"), ("Variation", variation, "")], -1470, 0, OUTPUT.CMOT_FLOAT2)
    textures = SOCUEVA["scan_inputs"](material, rock, scan_uv, ("Scan", "ScanNormal", "ScanRoughness"), -1240, 0)
    inputs = [("P", world, ""), ("N", normal, ""), ("UV", uv, ""), ("Paint", paint, ""),
              ("Kind", paint, "A"), ("Variance", variation, ""), *textures]
    ports = []
    for name, _, _ in inputs:
        port = unreal.CustomInput()
        port.set_editor_property("input_name", name)
        ports.append(port)
    relief = unreal.CustomOutput()
    relief.set_editor_property("output_name", "SurfaceNormal")
    relief.set_editor_property("output_type", OUTPUT.CMOT_FLOAT3)
    response = node(material, unreal.MaterialExpressionCustom, -630, 0, description="La Hermida exterior finishes",
                    code=VILLAGE_PBR, inputs=ports, additional_outputs=[relief], output_type=OUTPUT.CMOT_FLOAT4)
    for name, source, pin in inputs:
        connect(source, response, name, pin)
    for i, (prop, color) in enumerate(((PROPERTY.MP_BASE_COLOR, True), (PROPERTY.MP_ROUGHNESS, False))):
        channel = node(material, unreal.MaterialExpressionComponentMask, -90, 250*i,
                       r=color, g=color, b=color, a=not color)
        connect(response, channel, "")
        output(channel, prop)
    output(response, PROPERTY.MP_NORMAL, "SurfaceNormal")
    glass = expression(material, "Reflection in glazed openings", "return lerp(.23,.54,step(.90,Kind));",
                       [("Kind", paint, "A")], -90, 550, OUTPUT.CMOT_FLOAT1)
    output(glass, PROPERTY.MP_SPECULAR)


def prepare(name, connect_graph, credits, *, revision=VERSION):
    material = GRAPH["material"](name, folder=MATERIALS)
    if material is None:
        path = f"{MATERIALS}/{name}"
        material = unreal.load_asset(path)
        if not isinstance(material, unreal.Material):
            raise RuntimeError(f"Expected generated Peñarruscos material at {path}")
        version = LIBRARY.get_metadata_tag(material, VERSION_TAG)
        if version not in ("building", VERSION, revision):
            raise RuntimeError(f"Unexpected material at {path}")
        required = (PROPERTY.MP_BASE_COLOR, PROPERTY.MP_NORMAL, PROPERTY.MP_ROUGHNESS)
        if version == revision and all(EDIT.get_material_property_input_node(material, prop) for prop in required):
            return
        for old in list(EDIT.get_material_expressions(material)):
            EDIT.delete_material_expression(material, old)
    LIBRARY.set_metadata_tag(material, VERSION_TAG, "building")
    material.set_editor_property("tangent_space_normal", False)
    connect_graph(material)
    for key, value in credits.items():
        LIBRARY.set_metadata_tag(material, key, value)
    LIBRARY.set_metadata_tag(material, VERSION_TAG, revision)
    GRAPH["finish"](material)


def prepare_image(record, name):
    asset = unreal.load_asset(f"{TEXTURES}/{name}")
    if (isinstance(asset, unreal.Texture2D) and
            LIBRARY.get_metadata_tag(asset, "VF.SourceSHA256") == record["sha256"] and
            LIBRARY.get_metadata_tag(asset, "VF.SourceAttribution") == record["attribution"]):
        return asset
    return GRAPH["prepare_orthophoto"](record["path"], name, record["attribution"], folder=TEXTURES)


def build():
    details = json.loads((ROOT / "research/penarruscos-geography.json").read_text(encoding="utf-8"))
    mdt05, mdt25, regional, local = details["downloaded_sources"]
    images = ((regional, "T_PenarruscosPNOA_Deva"), (local, "T_PenarruscosPNOA_Near"))
    for record, _ in images:
        data = (ROOT / record["path"]).read_bytes()
        if len(data) != record["size_bytes"] or hashlib.sha256(data).hexdigest() != record["sha256"]:
            raise ValueError(f"Unverified Peñarruscos orthophoto {record['path']}")
    rock = [unreal.load_asset(ROCK["ROCK_TEXTURES"] + suffix) for suffix in ("Color", "Normal", "Roughness")]
    ground = [unreal.load_asset("/Game/Textures/T_ForestGround_" + suffix) for suffix in ("BaseColor", "Normal", "Roughness")]
    if not all(isinstance(texture, unreal.Texture2D) for texture in rock + ground):
        raise RuntimeError("Prepare Rock Face and Forest Ground before Peñarruscos")
    for folder in (MATERIALS, TEXTURES):
        LIBRARY.make_directory(folder)
    photos = [prepare_image(record, name) for record, name in images]
    west, south, east, north = local["bounds_crs84_west_south_east_north"]
    scale = details["section_to_geography"]["metres_per_degree_at_origin"]
    extent = ((east - west) * scale["longitude"], (north - south) * scale["latitude"])
    prepare("M_PenarruscosLimestone", lambda material: wire_limestone(material, rock),
            {"VF.SourceAttribution": ROCK["ROCK_CREDIT"]}, revision=LIMESTONE_VERSION)
    prepare("M_PenarruscosGeography", lambda material: wire_geography(material, photos, extent, rock, ground), {
        "VF.SourceAttribution": "Obra derivada de " + regional["attribution"],
        "VF.TerrainSourceAttribution": "Obra derivada de " + mdt05["attribution"] + " y " + mdt25["attribution"],
        "VF.RockSourceAttribution": ROCK["ROCK_CREDIT"],
        "VF.GroundSourceAttribution": GROUND_CREDIT,
    }, revision=TERRAIN_VERSION)
    prepare("M_PenarruscosVillage", lambda material: wire_village(material, rock), {
        "VF.SourceAttribution": ROCK["ROCK_CREDIT"],
        "VF.FootprintAttribution": "Obra derivada de BTN Continua CC-BY 4.0 ign.es",
        "VF.HeightAttribution": "Obra derivada de MDSNE 2008-2015 CC-BY 4.0 scne.es",
    })
    unreal.log("Peñarruscos geography, limestone and La Hermida materials ready")


if __name__ == "__main__":
    build()
