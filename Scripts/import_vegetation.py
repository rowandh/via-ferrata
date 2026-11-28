"""Import Poly Haven's CC0 broadleaf tree and its authored 2K maps in UE5.8."""
from pathlib import Path
import json
import runpy
import unreal

ROOT = Path(unreal.Paths.project_dir()).resolve()
SOURCE = ROOT / "Assets/Source/tree_small_02"
DESTINATION = "/Game/Scans/Vegetation"
LIBRARY = unreal.EditorAssetLibrary
EDIT = unreal.MaterialEditingLibrary
ASSETS = unreal.AssetToolsHelpers.get_asset_tools()


def texture(filename, name, kind):
    path = DESTINATION + "/" + name
    tex = unreal.load_asset(path) if LIBRARY.does_asset_exist(path) else None
    if not tex:
        source = SOURCE / "textures" / filename
        if not source.is_file():
            raise FileNotFoundError(source)
        task = unreal.AssetImportTask()
        for key, value in {"filename": str(source), "destination_path": DESTINATION,
                           "destination_name": name, "automated": True,
                           "replace_existing": False, "save": True}.items():
            task.set_editor_property(key, value)
        ASSETS.import_asset_tasks([task])
        tex = unreal.load_asset(path)
    if not isinstance(tex, unreal.Texture2D):
        raise RuntimeError(f"Vegetation texture import failed: {path}")
    tex.set_editor_property("srgb", kind == "color")
    tex.set_editor_property("max_texture_size", 2048)
    if kind == "normal":
        tex.set_editor_property("compression_settings", unreal.TextureCompressionSettings.TC_NORMALMAP)
        # Official FBX bundle contains OpenGL normals; Unreal expects DirectX green.
        tex.set_editor_property("flip_green_channel", True)
    elif kind == "mask":
        tex.set_editor_property("compression_settings", unreal.TextureCompressionSettings.TC_MASKS)
    LIBRARY.save_loaded_asset(tex)
    return tex


def add_leaf_transmission_control(mat, helpers):
    """Wrap the current transmission input once, without rebuilding leaf artwork."""
    parameter_name = "LeafTransmissionScale"
    property_name = unreal.MaterialProperty.MP_SUBSURFACE_COLOR
    current = EDIT.get_material_property_input_node(mat, property_name)
    current_pin = EDIT.get_material_property_input_node_output_name(mat, property_name)
    if current is None:
        raise RuntimeError("Leaf subsurface input is missing; refusing to invent a replacement")
    parameters = [expression for expression in EDIT.get_material_expressions(mat)
                  if isinstance(expression, unreal.MaterialExpressionScalarParameter)
                  and str(expression.get_editor_property("parameter_name")) == parameter_name]
    if len(parameters) > 1:
        raise RuntimeError("Duplicate LeafTransmissionScale parameters; preserving material for review")
    parameter = parameters[0] if parameters else None
    if parameter is not None:
        # Also preserve an artist's intervening clamp/multiply nodes. Merely finding
        # a parameter in the material is insufficient: it must drive this input.
        pending, visited = [current], set()
        while pending:
            expression = pending.pop()
            if expression == parameter:
                unreal.log("Leaf transmission control already connected; preserving its tuning.")
                return
            key = expression.get_path_name()
            if key in visited:
                continue
            visited.add(key)
            pending.extend(item for item in EDIT.get_inputs_for_material_expression(mat, expression)
                           if item is not None)
    else:
        parameter = helpers["node"](mat, unreal.MaterialExpressionScalarParameter, -400, 1280,
                                    parameter_name=parameter_name, default_value=0.35,
                                    desc="VF.LeafTransmission.Scale")
    multiplier = helpers["node"](mat, unreal.MaterialExpressionMultiply, -120, 1080,
                                 desc="VF.LeafTransmission.Output")
    helpers["connect"](current, multiplier, "A", current_pin)
    helpers["connect"](parameter, multiplier, "B")
    helpers["output"](multiplier, property_name)
    unreal.log("Leaf transmission control connected: default0.35;1.0 restores the prior subsurface input.")


def make_material(part, helpers):
    name = "M_TreeSmall02_" + part.title()
    path = DESTINATION + "/" + name
    mat = unreal.load_asset(path) if LIBRARY.does_asset_exist(path) else None
    if not mat:
        mat = ASSETS.create_asset(name, DESTINATION, unreal.Material, unreal.MaterialFactoryNew())
        if not mat:
            raise RuntimeError(f"Cannot create {path}")
        node, connect, output, scalar = (helpers[x] for x in ("node", "connect", "output", "scalar"))
        mat.set_editor_property("two_sided", True)
        if part == "leaves":
            mat.set_editor_property("blend_mode", unreal.BlendMode.BLEND_MASKED)
            mat.set_editor_property("opacity_mask_clip_value", 0.33)
            mat.set_editor_property("shading_model", unreal.MaterialShadingModel.MSM_TWO_SIDED_FOLIAGE)
        prefix = "tree_small_02_" + ({"branches": "branch_", "leaves": "leaves_", "trunk": ""}[part])
        extension = "png" if part != "trunk" else "exr"
        maps = {
            "color": (prefix + "diff_2k." + ("jpg" if part == "trunk" else "png"), "color"),
            "normal": (prefix + "nor_gl_2k." + extension, "normal"),
            "roughness": (prefix + "rough_2k." + extension, "mask"),
        }
        if part == "leaves":
            maps["alpha"] = (prefix + "alpha_2k.png", "mask")
        # glTF confirms branch detail uses UV1, with U*3 and V*0.6.
        # Its V offset 0.4 compensates glTF's flipped V; FBX/Unreal needs no offset.
        uv = node(mat, unreal.MaterialExpressionTextureCoordinate, -1200, -180,
                  coordinate_index=1 if part == "branches" else 0,
                  u_tiling=3.0 if part == "branches" else 1.0,
                  v_tiling=0.6 if part == "branches" else 1.0)
        samples = {}
        for index, (kind, (filename, texture_kind)) in enumerate(maps.items()):
            tex = texture(filename, "T_TreeSmall02_" + part.title() + "_" + kind.title(), texture_kind)
            sample = node(mat, unreal.MaterialExpressionTextureSample, -900, index * 240, texture=tex)
            sample.set_editor_property("sampler_type", {
                "color": unreal.MaterialSamplerType.SAMPLERTYPE_COLOR,
                "normal": unreal.MaterialSamplerType.SAMPLERTYPE_NORMAL,
                "mask": unreal.MaterialSamplerType.SAMPLERTYPE_MASKS,
            }[texture_kind])
            connect(uv, sample, "")
            samples[kind] = sample
        output(samples["color"], unreal.MaterialProperty.MP_BASE_COLOR, "RGB")
        output(samples["normal"], unreal.MaterialProperty.MP_NORMAL, "RGB")
        output(samples["roughness"], unreal.MaterialProperty.MP_ROUGHNESS, "R")
        output(scalar(mat, 0.2, -400, 800), unreal.MaterialProperty.MP_SPECULAR)
        if part == "leaves":
            output(samples["alpha"], unreal.MaterialProperty.MP_OPACITY_MASK, "R")
            output(samples["color"], unreal.MaterialProperty.MP_SUBSURFACE_COLOR, "RGB")
    if part == "leaves":
        add_leaf_transmission_control(mat, helpers)
    # Explicitly repair usage flags on existing assets as well as initial import.
    for usage in (unreal.MaterialUsage.MATUSAGE_NANITE, unreal.MaterialUsage.MATUSAGE_INSTANCED_STATIC_MESHES):
        EDIT.set_base_material_usage(mat, usage, True)
    EDIT.recompile_material(mat)
    LIBRARY.save_loaded_asset(mat)
    return mat


def prepare():
    source = SOURCE / "tree_small_02_2k.fbx"
    if not source.is_file():
        raise FileNotFoundError(f"Restore the CC0 source from research/vegetation.json: {source}")
    LIBRARY.make_directory(DESTINATION)
    helpers = runpy.run_path(str(ROOT / "Scripts/create_materials.py"))
    materials = {part: make_material(part, helpers) for part in ("branches", "leaves", "trunk")}
    path = DESTINATION + "/SM_TreeSmall02"
    mesh = unreal.load_asset(path) if LIBRARY.does_asset_exist(path) else None
    if not mesh:
        options = unreal.FbxImportUI()
        for key, value in {"import_mesh": True, "import_as_skeletal": False,
                           "import_materials": False, "import_textures": False,
                           "automated_import_should_detect_type": False,
                           "mesh_type_to_import": unreal.FBXImportType.FBXIT_STATIC_MESH}.items():
            options.set_editor_property(key, value)
        data = options.get_editor_property("static_mesh_import_data")
        # Source FBX declares Y up and centimetres. Convert to Unreal Z up.
        for key, value in {"convert_scene": True, "convert_scene_unit": True,
                           "coordinate_system_policy": unreal.CoordinateSystemPolicy.MATCH_UP_FORWARD_AXES,
                           "combine_meshes": True, "auto_generate_collision": False,
                           "build_nanite": True, "generate_lightmap_u_vs": False,
                           "normal_import_method": unreal.FBXNormalImportMethod.FBXNIM_IMPORT_NORMALS}.items():
            data.set_editor_property(key, value)
        task = unreal.AssetImportTask()
        for key, value in {"filename": str(source), "destination_path": DESTINATION,
                           "destination_name": "SM_TreeSmall02", "automated": True,
                           "save": True, "replace_existing": False,
                           "factory": unreal.FbxFactory(), "options": options}.items():
            task.set_editor_property(key, value)
        ASSETS.import_asset_tasks([task])
        mesh = unreal.load_asset(path)
    if not isinstance(mesh, unreal.StaticMesh):
        raise RuntimeError(f"Vegetation mesh import failed: {path}")
    height = mesh.get_bounds().box_extent.z * 2
    if not 440 < height < 480:
        raise RuntimeError(f"Tree height {height}cm; expected 455.7cm after Y-up to Z-up conversion")
    slots = mesh.get_editor_property("static_materials")
    assigned = []
    for index, slot in enumerate(slots):
        slot_name = str(slot.get_editor_property("imported_material_slot_name")).lower()
        matches = [part for part in materials if part in slot_name]
        if len(matches) != 1:
            raise RuntimeError(f"Unknown authored tree material slot: {slot_name}")
        mesh.set_material(index, materials[matches[0]])
        assigned.append(slot_name)
    if len(assigned) != 3:
        raise RuntimeError(f"Expected branches/leaves/trunk slots: {assigned}")
    settings = mesh.get_editor_property("nanite_settings")
    settings.set_editor_property("enabled", True)
    settings.set_editor_property("shape_preservation", unreal.NaniteShapePreservation.PRESERVE_AREA)
    unreal.get_editor_subsystem(unreal.StaticMeshEditorSubsystem).set_nanite_settings(mesh, settings, True)
    LIBRARY.save_loaded_asset(mesh)
    bounds = mesh.get_bounds()
    result = {"mesh": mesh.get_path_name(), "height_cm": height, "source": str(source),
              "materials": {key: mat.get_path_name() for key, mat in materials.items()},
              "source_slots": assigned, "nanite": True, "placement": "Z-up, uniform scale 1 = 4.56m tree",
              "bounds_origin_cm": [bounds.origin.x, bounds.origin.y, bounds.origin.z],
              "bounds_extent_cm": [bounds.box_extent.x, bounds.box_extent.y, bounds.box_extent.z]}
    status = ROOT / "Saved/vegetation-import-result.json"
    status.parent.mkdir(parents=True, exist_ok=True)
    status.write_text(json.dumps(result, indent=2) + "\n")
    unreal.log("VIA FERRATA: CC0 broadleaf tree imported: " + mesh.get_path_name())


if __name__ == "__main__":
    prepare()
