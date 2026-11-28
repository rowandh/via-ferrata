"""Import Valdeón's PNOA imagery and pale limestone materials in Unreal Editor.

Run after the Sorrosal Rock Face texture import. The terrain uses UV0 for the
valley and UV1 for the climbing spur. Rock detail uses world-space projection.
"""

import hashlib
import json
from pathlib import Path
import runpy

import unreal


ROOT = Path(unreal.Paths.project_dir()).resolve()
MATERIALS = "/Game/Valdeon/Materials"
TEXTURES = "/Game/Valdeon/Textures"
ROCK_TEXTURES = "/Game/Sorrosal/Textures/T_SorrosalRock_"
REVISION = "3"
VERSION_TAG = "VF.ValdeonMaterialVersion"
ROCK_CREDIT = "Rock Face by Greg Zaal and Dario Barresi, Poly Haven, CC0 1.0"

GRAPH = runpy.run_path(str(ROOT / "Scripts/import_geography.py"))
expression = runpy.run_path(str(ROOT / "Scripts/import_sorrosal_rock.py"))["expression"]
node, connect, output, color, scalar = (GRAPH[key] for key in ("node", "connect", "output", "color", "scalar"))
EDIT = unreal.MaterialEditingLibrary
LIBRARY = unreal.EditorAssetLibrary
PROPERTY = unreal.MaterialProperty


def rock_response(mat, textures, *, terrain):
    world = node(mat, unreal.MaterialExpressionWorldPosition, -1720, 1600)
    normal = node(mat, unreal.MaterialExpressionVertexNormalWS, -1720, 1820)
    variation = expression(mat, "Stone colour at terrace and patch scale", """
struct StoneVariation
{
    float Hash(float3 cell)
    {
        float3 q = frac(cell * float3(.1031, .1137, .0973));
        q += dot(q, q.yzx + 31.37);
        return frac((q.x + q.y) * q.z);
    }

    float Sample(float3 p)
    {
        float3 cell = floor(p);
        float3 w = frac(p);
        w = w * w * (3.0 - 2.0 * w);
        float4 lo = float4(Hash(cell), Hash(cell + float3(1,0,0)),
                           Hash(cell + float3(0,1,0)), Hash(cell + float3(1,1,0)));
        float4 hi = float4(Hash(cell + float3(0,0,1)), Hash(cell + float3(1,0,1)),
                           Hash(cell + float3(0,1,1)), Hash(cell + float3(1,1,1)));
        float4 h = lerp(lo, hi, w.z);
        return lerp(lerp(h.x,h.y,w.x), lerp(h.z,h.w,w.x), w.y);
    }
};
StoneVariation noise;
float3 stone = float3(P.x + .24 * P.z, P.y - .18 * P.x, P.z + .16 * P.y);
return float2(noise.Sample(stone / 1250.0), noise.Sample(stone / 315.0 + float3(13,17,5)));
""", [("P", world, "")], -1480, 1370, unreal.CustomMaterialOutputType.CMOT_FLOAT2)
    projection = expression(mat, "Rock Face scan in centimetres", """
float3 warp = float3(24.0 * (Variation.x - .5), 30.0 * (Variation.y - .5),
                     21.0 * (Variation.x + Variation.y - 1.0));
return (P + warp) / 240.0;
""", [("P", world, ""), ("Variation", variation, "")], -1460, 1600)
    # On the terrain the mask only reveals rock on slopes, where two wall projections suffice.
    weight = expression(mat, "Slope-aligned projection weights", """
float3 w = pow(abs(normalize(N)), 4.0);
w.z *= UseTop;
return w / max(dot(w, float3(1,1,1)), 0.0001);
""", [("N", normal, ""), ("UseTop", scalar(mat, 0.0 if terrain else 1.0, -1710, 2040), "")], -1470, 1830)
    sampler_types = (unreal.MaterialSamplerType.SAMPLERTYPE_COLOR, unreal.MaterialSamplerType.SAMPLERTYPE_NORMAL,
                     unreal.MaterialSamplerType.SAMPLERTYPE_MASKS)
    masks = ((False, True, True), (True, False, True), (True, True, False))
    if terrain:
        textures, masks = textures[:2], masks[:2]
    planes = []
    for axis, (r, g, b) in enumerate(masks):
        row = 2220 + axis * 790
        uv = node(mat, unreal.MaterialExpressionComponentMask, -1230, row, r=r, g=g, b=b, a=False)
        connect(projection, uv, "")
        samples = []
        for index, (texture, sampler) in enumerate(zip(textures, sampler_types)):
            sample = node(mat, unreal.MaterialExpressionTextureSample, -995, row + 240 * index,
                          texture=texture, sampler_type=sampler)
            connect(uv, sample, "")
            samples.append(sample)
        planes.append(samples)
    if terrain:
        flat = color(mat, (0, 0, 1), -1150, 3900)
        planes.append([flat, flat])
    authored_paint = node(mat, unreal.MaterialExpressionVertexColor, -950, 1620)
    wet = node(mat, unreal.MaterialExpressionScalarParameter, -950, 1820, parameter_name="Wetness", default_value=0.0)

    def projection_inputs(index, pin):
        return [(axis, samples[index], pin if not terrain or axis != "Z" else "")
                for axis, samples in zip(("X", "Y", "Z"), planes)] + [("W", weight, "")]

    # Unpainted white mesh vertices preserve the default dry, pale scan response.
    paint = expression(mat, "Rock patina, occlusion and dampness", """
float painted = 1.0 - step(2.999, dot(Paint.rgb, float3(1,1,1)));
return float3(lerp(0.40, saturate(Paint.r), painted),
              lerp(1.00, saturate(Paint.g), painted),
              saturate(Wet + Paint.b * painted * 0.60));
""", [("Paint", authored_paint, ""), ("Wet", wet, "")], -700, 1690)
    base = expression(mat, "Pale weathered limestone", """
float3 scan = X * W.x + Y * W.y + Z * W.z;
float gray = dot(scan, float3(.2126, .7152, .0722));
float3 limestone = lerp(lerp(gray.xxx, scan, .38), float3(.49,.48,.45), .16);
float warmth = saturate(.48 * Patina.r + .52 * Variation.x);
float3 tint = lerp(float3(.91,.97,1.03), float3(1.21,1.09,.90), warmth);
float tone = .73 + .34 * Variation.x + .16 * Variation.y;
return saturate(limestone * tint * tone * lerp(.58,1.03,Patina.g) * lerp(1.0,.64,Patina.b));
""", projection_inputs(0, "RGB") + [("Variation", variation, ""), ("Patina", paint, "")], -420, 2200)
    relief = expression(mat, "Rock scan normal in world space", """
float3 n = normalize(N);
float3 nx = float3(n.x * X.z, n.y + .78 * X.x, n.z + .78 * X.y);
float3 ny = float3(n.x + .78 * Y.x, n.y * Y.z, n.z + .78 * Y.y);
float3 nz = float3(n.x + .78 * Z.x, n.y + .78 * Z.y, n.z * Z.z);
float3 blended = nx * W.x + ny * W.y + nz * W.z;
float magnitude2 = dot(blended, blended);
return magnitude2 > .000001 ? blended * rsqrt(max(magnitude2, .000001)) : n;
""", projection_inputs(1, "RGB") + [("N", normal, "")], -420, 2520)
    rough_inputs = [("Patina", paint, "")]
    rough_dry = ".79"
    if not terrain:
        rough_dry = "lerp(.54,.95,X * W.x + Y * W.y + Z * W.z)"
        rough_inputs += projection_inputs(2, "R")
    rough = expression(mat, "Limestone roughness with rain response", f"return lerp({rough_dry}, .31, Patina.b);",
                       rough_inputs, -420, 2840, unreal.CustomMaterialOutputType.CMOT_FLOAT1)
    return world, normal, variation, base, relief, rough


def wire_limestone(mat, rock):
    _, _, _, base, normal, roughness = rock_response(mat, rock, terrain=False)
    output(base, PROPERTY.MP_BASE_COLOR)
    output(normal, PROPERTY.MP_NORMAL)
    output(roughness, PROPERTY.MP_ROUGHNESS)


def wire_geography(mat, photos, rock):
    GRAPH["wire_orthophotos"](mat, photos)
    photo = EDIT.get_material_property_input_node(mat, PROPERTY.MP_BASE_COLOR)
    photo_pin = EDIT.get_material_property_input_node_output_name(mat, PROPERTY.MP_BASE_COLOR)
    world, face, variation, base, relief, roughness = rock_response(mat, rock, terrain=True)
    mask = expression(mat, "Expose stone on steep sections of the climbing spur", """
float across = min(P.x + 8400.0, 46800.0 - P.x);
float along = min(P.y + 9900.0, 44400.0 - P.y);
float area = smoothstep(0.0, 5200.0, min(across, along));
float slope = 1.0 - abs(normalize(N).z);
float riverX = 1340.0 + .10 * P.y;
float riverLength = smoothstep(-9300.0,-6800.0,P.y) * (1.0 - smoothstep(7400.0,10000.0,P.y));
float cut = riverLength * (1.0 - smoothstep(1260.0, 2320.0, abs(P.x - riverX)));
float green = smoothstep(1.06, 1.37, Photo.g / max(Photo.r, .012));
float foliage = green * smoothstep(.52, .91, Photo.g / max(Photo.b, .012));
float cover = foliage * (1.0 - .86 * cut) * (1.0 - smoothstep(.58,.90,slope));
float brokenEdge = .07 * (Variation.y - .5);
float exposed = smoothstep(.34, .72, slope + .085 * cut + brokenEdge);
float portal = smoothstep(-900.0, -180.0, P.x) * (1.0 - smoothstep(5100.0, 7200.0, P.x));
portal *= smoothstep(-4900.0, -2200.0, P.y) * (1.0 - smoothstep(2600.0, 5900.0, P.y));
float cold = smoothstep(1.015, 1.17, max(Photo.b, min(Photo.g, Photo.b) * 1.04) / max(Photo.r, .012));
float bright = smoothstep(.26, .50, dot(Photo, float3(.2126, .7152, .0722)));
float stretched = portal * max(cold, bright * (1.0 - foliage)) * smoothstep(.015, .14, slope);
float gorgeFloor = cut * (1.0 - smoothstep(-1850.0, -600.0, P.z));
return max(area * exposed * (1.0 - .77 * cover), max(stretched, gorgeFloor));
""", [("P", world, ""), ("N", face, ""), ("Photo", photo, photo_pin), ("Variation", variation, "")], -560, 1400,
        unreal.CustomMaterialOutputType.CMOT_FLOAT1)
    baseline_roughness = EDIT.get_material_property_input_node(mat, PROPERTY.MP_ROUGHNESS)
    for index, (prop, original, pin, stone) in enumerate((
            (PROPERTY.MP_BASE_COLOR, photo, photo_pin, base),
            (PROPERTY.MP_NORMAL, face, "", relief),
            (PROPERTY.MP_ROUGHNESS, baseline_roughness, "", roughness))):
        mix = node(mat, unreal.MaterialExpressionLinearInterpolate, -120, 2200 + 320 * index)
        connect(original, mix, "A", pin)
        connect(stone, mix, "B")
        connect(mask, mix, "Alpha")
        output(mix, prop)


def prepare_material(name, build, credits):
    material = GRAPH["material"](name, folder=MATERIALS)
    if material is None:
        path = MATERIALS + "/" + name
        material = unreal.load_asset(path)
        if not isinstance(material, unreal.Material):
            raise RuntimeError(f"Unexpected asset at the generated material path {path}")
        revision = LIBRARY.get_metadata_tag(material, VERSION_TAG)
        if revision not in ("1", "2", REVISION, "building"):
            raise RuntimeError(f"Unexpected asset at the generated material path {path}")
        required = (PROPERTY.MP_BASE_COLOR, PROPERTY.MP_NORMAL, PROPERTY.MP_ROUGHNESS)
        if revision == REVISION and all(EDIT.get_material_property_input_node(material, p) for p in required):
            return
        for old_expression in list(EDIT.get_material_expressions(material)):
            EDIT.delete_material_expression(material, old_expression)
    LIBRARY.set_metadata_tag(material, VERSION_TAG, "building")
    material.set_editor_property("tangent_space_normal", False)
    build(material)
    for tag, attribution in credits.items():
        LIBRARY.set_metadata_tag(material, tag, attribution)
    LIBRARY.set_metadata_tag(material, VERSION_TAG, REVISION)
    GRAPH["finish"](material)


def build_valdeon_geography():
    manifest = json.loads((ROOT / "research/valdeon-geography.json").read_text(encoding="utf-8"))
    mdt05, mdt25, valley, near = manifest["downloaded_sources"]
    imagery = ((valley, "T_ValdeonPNOA_Valley"), (near, "T_ValdeonPNOA_Near"))
    for record, _ in imagery:
        data = (ROOT / record["path"]).read_bytes()
        if len(data) != record["size_bytes"] or hashlib.sha256(data).hexdigest() != record["sha256"]:
            raise ValueError(f"Valdeón orthophoto differs from the pinned source: {record['path']}")
    rock = [unreal.load_asset(ROCK_TEXTURES + suffix) for suffix in ("Color", "Normal", "Roughness")]
    if not all(isinstance(texture, unreal.Texture2D) for texture in rock):
        raise RuntimeError("Valdeón needs the shared Rock Face maps created by Scripts/import_sorrosal_rock.py")
    for folder in (MATERIALS, TEXTURES):
        LIBRARY.make_directory(folder)
    photos = [GRAPH["prepare_orthophoto"](record["path"], name, record["attribution"], folder=TEXTURES)
              for record, name in imagery]
    prepare_material("M_ValdeonLimestone", lambda mat: wire_limestone(mat, rock),
                     {"VF.SourceAttribution": ROCK_CREDIT})
    prepare_material("M_ValdeonGeography", lambda mat: wire_geography(mat, photos, rock), {
        "VF.SourceAttribution": "Obra derivada de " + valley["attribution"],
        "VF.TerrainSourceAttribution": "Obra derivada de " + mdt05["attribution"] + " y " + mdt25["attribution"],
        "VF.RockSourceAttribution": ROCK_CREDIT,
    })
    unreal.log("Valdeón geography and limestone ready (valley UV0, spur UV1, shared Rock Face texture maps)")


if __name__ == "__main__":
    build_valdeon_geography()
