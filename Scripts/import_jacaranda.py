"""Explicit, isolated CC0 canopy experiment; never called by normal bootstrap.

Run inside UE Editor only when requested. No accepted tree assets are changed.
"""
from pathlib import Path
import hashlib
import json
import runpy
import unreal

ROOT = Path(unreal.Paths.project_dir()).resolve()
SOURCE = ROOT / "Assets/Source/jacaranda_tree"
DESTINATION = "/Game/Scans/CanopyTrial"
LIBRARY = unreal.EditorAssetLibrary
EDIT = unreal.MaterialEditingLibrary
ASSETS = unreal.AssetToolsHelpers.get_asset_tools()


def texture(part, suffix, kind):
    name = f"T_Jacaranda_{part.title()}_{suffix}"
    path = DESTINATION + "/" + name
    tex = unreal.load_asset(path) if LIBRARY.does_asset_exist(path) else None
    if not tex:
        task = unreal.AssetImportTask()
        for key, value in {"filename": str(SOURCE / "textures" / f"jacaranda_tree_{part}_{suffix}_2k.png"),
                           "destination_path": DESTINATION, "destination_name": name,
                           "automated": True, "replace_existing": False, "save": True}.items():
            task.set_editor_property(key, value)
        ASSETS.import_asset_tasks([task])
        tex = unreal.load_asset(path)
    if not isinstance(tex, unreal.Texture2D):
        raise RuntimeError("Jacaranda texture missing: " + path)
    tex.set_editor_property("srgb", kind == "color")
    tex.set_editor_property("max_texture_size", 2048)
    if kind == "normal":
        tex.set_editor_property("compression_settings", unreal.TextureCompressionSettings.TC_NORMALMAP)
        tex.set_editor_property("flip_green_channel", True)
    elif kind == "mask":
        tex.set_editor_property("compression_settings", unreal.TextureCompressionSettings.TC_MASKS)
    LIBRARY.save_loaded_asset(tex)
    return tex


def make_material(part, helpers):
    name = "M_Jacaranda_" + part.title()
    path = DESTINATION + "/" + name
    mat = unreal.load_asset(path) if LIBRARY.does_asset_exist(path) else None
    if not mat:
        mat = ASSETS.create_asset(name, DESTINATION, unreal.Material, unreal.MaterialFactoryNew())
        if not mat:
            raise RuntimeError("Cannot create " + path)
        node, connect, output, scalar = (helpers[k] for k in ("node", "connect", "output", "scalar"))
        mat.set_editor_property("two_sided", True)
        mat.set_editor_property("shading_model", unreal.MaterialShadingModel.MSM_DEFAULT_LIT)
        mat.set_editor_property("blend_mode", unreal.BlendMode.BLEND_OPAQUE)
        if part == "leaves":
            mat.set_editor_property("blend_mode", unreal.BlendMode.BLEND_MASKED)
            mat.set_editor_property("opacity_mask_clip_value", 0.33)
            mat.set_editor_property("shading_model", unreal.MaterialShadingModel.MSM_TWO_SIDED_FOLIAGE)
        # This model's official glTF uses UV0 without texture transforms for all slots.
        uv = node(mat, unreal.MaterialExpressionTextureCoordinate, -1100, 0, coordinate_index=0)
        maps = [("diff", "color"), ("nor_gl", "normal"), ("rough", "mask")]
        if part == "leaves":
            maps.append(("alpha", "mask"))
        samples = {}
        for index, (suffix, kind) in enumerate(maps):
            sample = node(mat, unreal.MaterialExpressionTextureSample, -850, index * 230,
                          texture=texture(part, suffix, kind), sampler_type={
                              "color": unreal.MaterialSamplerType.SAMPLERTYPE_COLOR,
                              "normal": unreal.MaterialSamplerType.SAMPLERTYPE_NORMAL,
                              "mask": unreal.MaterialSamplerType.SAMPLERTYPE_MASKS}[kind])
            connect(uv, sample, "")
            samples[suffix] = sample
        output(samples["diff"], unreal.MaterialProperty.MP_BASE_COLOR, "RGB")
        output(samples["nor_gl"], unreal.MaterialProperty.MP_NORMAL, "RGB")
        output(samples["rough"], unreal.MaterialProperty.MP_ROUGHNESS, "R")
        output(scalar(mat, 0.2, -350, 800), unreal.MaterialProperty.MP_SPECULAR)
        if part == "leaves":
            # Source alpha PNG's RGB is the mask; its A channel is nearly opaque.
            output(samples["alpha"], unreal.MaterialProperty.MP_OPACITY_MASK, "R")
            transmission = node(mat, unreal.MaterialExpressionMultiply, -350, 1000)
            connect(samples["diff"], transmission, "A", "RGB")
            connect(scalar(mat, 0.35, -600, 1100), transmission, "B")
            output(transmission, unreal.MaterialProperty.MP_SUBSURFACE_COLOR)
    for usage in (unreal.MaterialUsage.MATUSAGE_NANITE, unreal.MaterialUsage.MATUSAGE_INSTANCED_STATIC_MESHES):
        EDIT.set_base_material_usage(mat, usage, True)
    EDIT.recompile_material(mat)
    LIBRARY.save_loaded_asset(mat)
    return mat


def prepare():
    provenance = json.loads((SOURCE / "acquisition.json").read_text())
    for record in provenance["files"]:
        path = ROOT / record["path"]
        if not path.is_file() or hashlib.sha256(path.read_bytes()).hexdigest() != record["sha256"]:
            raise RuntimeError("Jacaranda source checksum mismatch: " + str(path))
    LIBRARY.make_directory(DESTINATION)
    helpers = runpy.run_path(str(ROOT / "Scripts/create_materials.py"), run_name="jacaranda_material_helpers")
    materials = {part: make_material(part, helpers) for part in ("branches", "trunk", "leaves")}
    path = DESTINATION + "/SM_JacarandaTrial"
    mesh = unreal.load_asset(path) if LIBRARY.does_asset_exist(path) else None
    if not mesh:
        options = unreal.FbxImportUI()
        for key, value in {"import_mesh": True, "import_as_skeletal": False, "import_materials": False,
                           "import_textures": False, "automated_import_should_detect_type": False,
                           "mesh_type_to_import": unreal.FBXImportType.FBXIT_STATIC_MESH}.items():
            options.set_editor_property(key, value)
        data = options.get_editor_property("static_mesh_import_data")
        for key, value in {"convert_scene": True, "convert_scene_unit": True,
                           "coordinate_system_policy": unreal.CoordinateSystemPolicy.MATCH_UP_FORWARD_AXES,
                           "combine_meshes": True, "auto_generate_collision": False,
                           "build_nanite": True, "generate_lightmap_u_vs": False,
                           "normal_import_method": unreal.FBXNormalImportMethod.FBXNIM_IMPORT_NORMALS}.items():
            data.set_editor_property(key, value)
        task = unreal.AssetImportTask()
        for key, value in {"filename": str(SOURCE / "jacaranda_tree_2k.fbx"),
                           "destination_path": DESTINATION, "destination_name": "SM_JacarandaTrial",
                           "automated": True, "save": True, "replace_existing": False,
                           "factory": unreal.FbxFactory(), "options": options}.items():
            task.set_editor_property(key, value)
        ASSETS.import_asset_tasks([task])
        mesh = unreal.load_asset(path)
    if not isinstance(mesh, unreal.StaticMesh):
        raise RuntimeError("Jacaranda mesh import failed")
    bounds = mesh.get_bounds()
    height = bounds.box_extent.z * 2
    width = max(bounds.box_extent.x, bounds.box_extent.y) * 2
    if not (1800 < height < 2100 and 2200 < width < 2700):
        raise RuntimeError(f"Jacaranda axes/scale unexpected: height={height} width={width}cm")
    assigned = []
    for index, slot in enumerate(mesh.get_editor_property("static_materials")):
        name = str(slot.get_editor_property("imported_material_slot_name")).lower()
        matches = [part for part in materials if part in name]
        if len(matches) != 1:
            raise RuntimeError("Unknown Jacaranda material slot: " + name)
        mesh.set_material(index, materials[matches[0]])
        assigned.append(matches[0])
    if sorted(assigned) != sorted(materials):
        raise RuntimeError("Jacaranda must have exactly three authored slots: " + str(assigned))
    settings = mesh.get_editor_property("nanite_settings")
    settings.set_editor_property("enabled", True)
    settings.set_editor_property("shape_preservation", unreal.NaniteShapePreservation.PRESERVE_AREA)
    unreal.get_editor_subsystem(unreal.StaticMeshEditorSubsystem).set_nanite_settings(mesh, settings, True)
    LIBRARY.save_loaded_asset(mesh)
    result = {"verified": True, "mesh": mesh.get_path_name(), "height_cm": height, "width_cm": width,
              "bounds_origin_cm": [bounds.origin.x, bounds.origin.y, bounds.origin.z],
              "source_slots": assigned, "nanite": True, "preserve_area": True,
              "materials": {k: v.get_path_name() for k, v in materials.items()},
              "lod0_render_triangles": mesh.get_num_triangles(0),
              "triangle_note": "Render/fallback count with Nanite; source glTF independently has3863832triangles.",
              "visual_and_performance_verification": "Pending one-tree native inspection; no claim of local species."}
    status = ROOT / "Saved/jacaranda-import-result.json"
    status.parent.mkdir(parents=True, exist_ok=True)
    status.write_text(json.dumps(result, indent=2) + "\n")
    unreal.log("VIA FERRATA: Jacaranda experiment imported; next stage is -VFBroadCanopy single-tree inspection.")


if __name__ == "__main__":
    prepare()
