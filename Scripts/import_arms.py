"""Import DJMaesen's CC Attribution rigged gloves, preserving the authored skeleton."""
from pathlib import Path
import json
import runpy
import unreal

ROOT = Path(unreal.Paths.project_dir()).resolve()
SOURCE = ROOT / "Assets/Source/arms"
DESTINATION = "/Game/Scans/Arms"
LIBRARY = unreal.EditorAssetLibrary
EDIT = unreal.MaterialEditingLibrary
ASSETS = unreal.AssetToolsHelpers.get_asset_tools()


def texture(filename, suffix, kind):
    name = "T_ClimberArms_" + suffix
    path = DESTINATION + "/" + name
    tex = unreal.load_asset(path) if LIBRARY.does_asset_exist(path) else None
    if not tex:
        task = unreal.AssetImportTask()
        for key, value in {"filename": str(SOURCE / "textures" / filename),
                           "destination_path": DESTINATION, "destination_name": name,
                           "automated": True, "replace_existing": False, "save": True}.items():
            task.set_editor_property(key, value)
        ASSETS.import_asset_tasks([task])
        tex = unreal.load_asset(path)
    if not isinstance(tex, unreal.Texture2D):
        raise RuntimeError(f"Arm texture import failed: {path}")
    tex.set_editor_property("srgb", kind == "color")
    if kind == "normal":
        tex.set_editor_property("compression_settings", unreal.TextureCompressionSettings.TC_NORMALMAP)
        # Source armnormal is tangent-space; retain original green until native lighting inspection.
        tex.set_editor_property("flip_green_channel", False)
    elif kind == "mask":
        tex.set_editor_property("compression_settings", unreal.TextureCompressionSettings.TC_MASKS)
    LIBRARY.save_loaded_asset(tex)
    return tex


def prepare():
    status = ROOT / "Saved/arms-import-result.json"
    status.unlink(missing_ok=True)
    source = SOURCE / "source/fpsarms.fbx"
    if not source.is_file():
        raise FileNotFoundError(source)
    LIBRARY.make_directory(DESTINATION)
    material_path = DESTINATION + "/M_ClimberArms"
    material = unreal.load_asset(material_path) if LIBRARY.does_asset_exist(material_path) else None
    if not material:
        helpers = runpy.run_path(str(ROOT / "Scripts/create_materials.py"))
        material = ASSETS.create_asset("M_ClimberArms", DESTINATION, unreal.Material, unreal.MaterialFactoryNew())
        if not material:
            raise RuntimeError("Could not create authored glove material")
        maps = (
            ("armColor.png", "BaseColor", "color", unreal.MaterialProperty.MP_BASE_COLOR, "RGB"),
            ("armnormal.png", "Normal", "normal", unreal.MaterialProperty.MP_NORMAL, "RGB"),
            ("armRoughness.png", "Roughness", "mask", unreal.MaterialProperty.MP_ROUGHNESS, "R"),
            ("armAO.png", "AO", "mask", unreal.MaterialProperty.MP_AMBIENT_OCCLUSION, "R"),
        )
        for index, (filename, suffix, kind, output, pin) in enumerate(maps):
            tex = texture(filename, suffix, kind)
            sample = helpers["node"](material, unreal.MaterialExpressionTextureSample,
                                     -600, index * 200, texture=tex)
            sample.set_editor_property("sampler_type", {
                "color": unreal.MaterialSamplerType.SAMPLERTYPE_COLOR,
                "normal": unreal.MaterialSamplerType.SAMPLERTYPE_NORMAL,
                "mask": unreal.MaterialSamplerType.SAMPLERTYPE_MASKS}[kind])
            helpers["output"](sample, output, pin)
    EDIT.set_base_material_usage(material, unreal.MaterialUsage.MATUSAGE_SKELETAL_MESH, True)
    EDIT.recompile_material(material)
    LIBRARY.save_loaded_asset(material)
    mesh_path = DESTINATION + "/SK_ClimberArms"
    mesh = unreal.load_asset(mesh_path) if LIBRARY.does_asset_exist(mesh_path) else None
    if not mesh:
        options = unreal.FbxImportUI()
        for key, value in {"import_mesh": True, "import_as_skeletal": True,
                           "import_materials": False, "import_textures": False,
                           "import_animations": False, "create_physics_asset": False,
                           "automated_import_should_detect_type": False,
                           "mesh_type_to_import": unreal.FBXImportType.FBXIT_SKELETAL_MESH}.items():
            options.set_editor_property(key, value)
        data = options.get_editor_property("skeletal_mesh_import_data")
        for key, value in {"convert_scene": True, "convert_scene_unit": True,
                           "coordinate_system_policy": unreal.CoordinateSystemPolicy.MATCH_UP_FORWARD_AXES,
                           "normal_import_method": unreal.FBXNormalImportMethod.FBXNIM_IMPORT_NORMALS,
                           "use_t0_as_ref_pose": False, "update_skeleton_reference_pose": False}.items():
            data.set_editor_property(key, value)
        task = unreal.AssetImportTask()
        for key, value in {"filename": str(source), "destination_path": DESTINATION,
                           "destination_name": "SK_ClimberArms", "automated": True,
                           "save": True, "replace_existing": False,
                           "factory": unreal.FbxFactory(), "options": options}.items():
            task.set_editor_property(key, value)
        ASSETS.import_asset_tasks([task])
        mesh = unreal.load_asset(mesh_path)
    if not isinstance(mesh, unreal.SkeletalMesh):
        raise RuntimeError(f"Skeletal arm import failed: {mesh_path}")
    slots = mesh.get_editor_property("materials")
    if not slots:
        raise RuntimeError("Imported arms have no material slot")
    for slot in slots:
        slot.set_editor_property("material_interface", material)
    mesh.set_editor_property("materials", slots)
    # UE5.8 removed reflected LODInfo; this editor UFUNCTION sets every LOD and calls PostEditChange.
    skeletal_editor = unreal.get_editor_subsystem(unreal.SkeletalMeshEditorSubsystem)
    lod_count = skeletal_editor.get_lod_count(mesh)
    if lod_count < 1:
        raise RuntimeError("Imported arms have no LOD for CPU thumb-pad contact")
    skeletal_editor.set_allow_cpu_access(mesh, True)
    if not LIBRARY.save_loaded_asset(mesh):
        raise RuntimeError("Could not save arms with CPU-access configuration")
    result = {"mesh": mesh.get_path_name(), "material": material.get_path_name(),
              "cpu_access_requested": True, "cpu_access_lod_count": lod_count,
              "cpu_access_api": "SkeletalMeshEditorSubsystem.set_allow_cpu_access",
              "cpu_access_verification": "Setter and asset save completed; runtime thumb-pad cache verifies retained buffers independently.",
              "skeleton": mesh.get_editor_property("skeleton").get_path_name(),
              "source": str(source), "pose_driver": "UFerrataClimberArms",
              "expected_bones": ["chest", "L_arm", "L_elbow", "L_wrist", "R_arm", "R_elbow", "R_wrist"],
              "notes": "Native pose driver validates bones and solves arm/finger poses. No source animation curves exist."}
    status.parent.mkdir(parents=True, exist_ok=True)
    status.write_text(json.dumps(result, indent=2) + "\n")
    unreal.log("VIA FERRATA: authored rigged gloves imported: " + mesh.get_path_name())


if __name__ == "__main__":
    prepare()
