"""Import three separately rooted Poly Haven CC0 grass tufts, with authored maps."""
import hashlib
import json
from pathlib import Path
import runpy
import unreal

ROOT = Path(unreal.Paths.project_dir()).resolve()
SOURCE = ROOT / "Assets/Source/grass_medium_01"
DEST = "/Game/Scans/Grass"
LIB = unreal.EditorAssetLibrary
EDIT = unreal.MaterialEditingLibrary
ASSETS = unreal.AssetToolsHelpers.get_asset_tools()
VARIANTS = {"A": ("small_a", 14.0426675), "B": ("mid_b", 17.7721569), "C": ("tall_a", 32.2546391)}


def texture(suffix, extension, kind):
    name = "T_GrassMedium01_" + suffix
    path = DEST + "/" + name
    tex = unreal.load_asset(path)
    if not tex:
        task = unreal.AssetImportTask()
        for key, value in {"filename": str(SOURCE / "textures" / f"grass_medium_01_{suffix}_2k.{extension}"),
                           "destination_path": DEST, "destination_name": name, "automated": True,
                           "replace_existing": False, "save": True}.items():
            task.set_editor_property(key, value)
        ASSETS.import_asset_tasks([task])
        tex = unreal.load_asset(path)
    if not isinstance(tex, unreal.Texture2D):
        raise RuntimeError("Grass texture import failed: " + path)
    tex.set_editor_property("srgb", kind == "color")
    tex.set_editor_property("max_texture_size", 2048)
    if kind == "normal":
        tex.set_editor_property("compression_settings", unreal.TextureCompressionSettings.TC_NORMALMAP)
        tex.set_editor_property("flip_green_channel", True)
    elif kind == "mask":
        tex.set_editor_property("compression_settings", unreal.TextureCompressionSettings.TC_MASKS)
    LIB.save_loaded_asset(tex)
    return tex


def material():
    path = DEST + "/M_GrassMedium01"
    mat = unreal.load_asset(path)
    if not mat:
        helpers = runpy.run_path(str(ROOT / "Scripts/create_materials.py"))
        node, connect, output, scalar = (helpers[key] for key in ("node", "connect", "output", "scalar"))
        mat = ASSETS.create_asset("M_GrassMedium01", DEST, unreal.Material, unreal.MaterialFactoryNew())
        if not mat:
            raise RuntimeError("Cannot create grass material")
        mat.set_editor_property("two_sided", True)
        mat.set_editor_property("blend_mode", unreal.BlendMode.BLEND_MASKED)
        mat.set_editor_property("opacity_mask_clip_value", .33)
        mat.set_editor_property("shading_model", unreal.MaterialShadingModel.MSM_TWO_SIDED_FOLIAGE)
        samples = {}
        for index, (suffix, extension, kind) in enumerate((
                ("diff", "jpg", "color"), ("nor_gl", "exr", "normal"),
                ("rough", "exr", "mask"), ("alpha", "png", "mask"))):
            sample = node(mat, unreal.MaterialExpressionTextureSample, -700, index * 220,
                          texture=texture(suffix, extension, kind))
            sample.set_editor_property("sampler_type", {
                "color": unreal.MaterialSamplerType.SAMPLERTYPE_COLOR,
                "normal": unreal.MaterialSamplerType.SAMPLERTYPE_NORMAL,
                "mask": unreal.MaterialSamplerType.SAMPLERTYPE_MASKS}[kind])
            samples[suffix] = sample
        output(samples["diff"], unreal.MaterialProperty.MP_BASE_COLOR, "RGB")
        output(samples["diff"], unreal.MaterialProperty.MP_SUBSURFACE_COLOR, "RGB")
        output(samples["nor_gl"], unreal.MaterialProperty.MP_NORMAL, "RGB")
        output(samples["rough"], unreal.MaterialProperty.MP_ROUGHNESS, "R")
        output(scalar(mat, .1, -300, 900), unreal.MaterialProperty.MP_SPECULAR)
        fade = node(mat, unreal.MaterialExpressionPerInstanceFadeAmount, -700, 900)
        alpha = node(mat, unreal.MaterialExpressionMultiply, -250, 660)
        connect(samples["alpha"], alpha, "A", "R")
        connect(fade, alpha, "B")
        output(alpha, unreal.MaterialProperty.MP_OPACITY_MASK)
    EDIT.set_base_material_usage(mat, unreal.MaterialUsage.MATUSAGE_INSTANCED_STATIC_MESHES, True)
    EDIT.recompile_material(mat)
    LIB.save_loaded_asset(mat)
    return mat


def prepare():
    provenance = json.loads((ROOT / "research/grass.json").read_text())
    for entry in provenance["files"]:
        path = ROOT / entry["path"]
        if not path.is_file() or hashlib.sha256(path.read_bytes()).hexdigest() != entry["sha256"]:
            raise RuntimeError("Grass source checksum mismatch: " + str(path))
    LIB.make_directory(DEST)
    mat = material()
    paths = {variant: DEST + "/SM_GrassMedium01_" + variant for variant in VARIANTS}
    if not all(LIB.does_asset_exist(path) for path in paths.values()):
        options = unreal.FbxImportUI()
        for key, value in {"import_mesh": True, "import_as_skeletal": False,
                           "import_materials": False, "import_textures": False,
                           "override_full_name": False, "automated_import_should_detect_type": False,
                           "mesh_type_to_import": unreal.FBXImportType.FBXIT_STATIC_MESH}.items():
            options.set_editor_property(key, value)
        data = options.get_editor_property("static_mesh_import_data")
        for key, value in {"convert_scene": True, "convert_scene_unit": True,
                           "coordinate_system_policy": unreal.CoordinateSystemPolicy.MATCH_UP_FORWARD_AXES,
                           "combine_meshes": False, "import_mesh_lo_ds": False,
                           "transform_vertex_to_absolute": True, "bake_pivot_in_vertex": False,
                           "auto_generate_collision": False, "build_nanite": False,
                           "generate_lightmap_u_vs": False,
                           "normal_import_method": unreal.FBXNormalImportMethod.FBXNIM_IMPORT_NORMALS}.items():
            data.set_editor_property(key, value)
        task = unreal.AssetImportTask()
        for key, value in {"filename": str(SOURCE / "grass_medium_01_centered_2k.fbx"),
                           "destination_path": DEST + "/SourceTufts", "automated": True,
                           "save": True, "replace_existing": True,
                           "factory": unreal.FbxFactory(), "options": options}.items():
            task.set_editor_property(key, value)
        ASSETS.import_asset_tasks([task])
        imported = [unreal.load_asset(path) for path in task.get_editor_property("imported_object_paths")]
        meshes = [asset for asset in imported if isinstance(asset, unreal.StaticMesh)]
        if len(meshes) != 17:
            raise RuntimeError(f"Expected17 separate source tufts, got{len(meshes)}; refusing merged collection")
        for variant, (source_name, _) in VARIANTS.items():
            if LIB.does_asset_exist(paths[variant]):
                continue
            matches = [mesh for mesh in meshes if f"grass_medium_01_{source_name}" in mesh.get_name()]
            if len(matches) != 1 or not LIB.rename_asset(matches[0].get_path_name(), paths[variant]):
                raise RuntimeError("Cannot select unique grass tuft: " + source_name)
    result = {"material": mat.get_path_name(), "variants": {}, "nanite": False,
              "lods": "Downloaded FBX contains LOD0 only; no authored lower LODs claimed.",
              "fade": "PerInstanceFadeAmount multiplies alpha; runtime supplies start/end cull distances."}
    for variant, (source_name, expected_height) in VARIANTS.items():
        mesh = unreal.load_asset(paths[variant])
        if not isinstance(mesh, unreal.StaticMesh):
            raise RuntimeError("Missing selected tuft: " + paths[variant])
        bounds = mesh.get_bounds()
        height = bounds.box_extent.z * 2
        if abs(height - expected_height) > 1 or abs(bounds.origin.x) > 5 or abs(bounds.origin.y) > 5:
            raise RuntimeError(f"Unexpected grass{variant} bounds: height{height}, origin{bounds.origin}; check source axes/pivot")
        if len(mesh.get_editor_property("static_materials")) != 1:
            raise RuntimeError("Expected single authored grass material")
        mesh.set_material(0, mat)
        settings = mesh.get_editor_property("nanite_settings")
        settings.set_editor_property("enabled", False)
        unreal.get_editor_subsystem(unreal.StaticMeshEditorSubsystem).set_nanite_settings(mesh, settings, True)
        LIB.save_loaded_asset(mesh)
        result["variants"][variant] = {"mesh": mesh.get_path_name(), "source_tuft": source_name,
            "dimensions_cm": [bounds.box_extent.x * 2, bounds.box_extent.y * 2, height],
            "origin_cm": [bounds.origin.x, bounds.origin.y, bounds.origin.z]}
    (ROOT / "Saved/grass-import-result.json").write_text(json.dumps(result, indent=2) + "\n")
    unreal.log("VIA FERRATA: three individual CC0 meadow grass tufts imported.")


if __name__ == "__main__":
    prepare()
