"""Create the Picos cloud instance from the installed, included engine material.

Run in Unreal Editor Python. Parameter names/values are recorded for reproducible
art tuning; the engine asset itself is never modified.
"""
from pathlib import Path
import json
import unreal

ROOT = Path(unreal.Paths.project_dir()).resolve()
EDIT = unreal.MaterialEditingLibrary
PARENT = "/Engine/EngineSky/VolumetricClouds/m_SimpleVolumetricCloud_Inst"
DESTINATION = "/Game/Materials/MI_PicosClouds"


def parameters(material):
    result = {"scalars": {}, "vectors": {}, "textures": {}, "switches": {}}
    for name in EDIT.get_scalar_parameter_names(material):
        result["scalars"][str(name)] = EDIT.get_material_instance_scalar_parameter_value(material, name)
    for name in EDIT.get_vector_parameter_names(material):
        value = EDIT.get_material_instance_vector_parameter_value(material, name)
        result["vectors"][str(name)] = [value.r, value.g, value.b, value.a]
    for name in EDIT.get_texture_parameter_names(material):
        value = EDIT.get_material_instance_texture_parameter_value(material, name)
        result["textures"][str(name)] = value.get_path_name() if value else None
    for name in EDIT.get_static_switch_parameter_names(material):
        result["switches"][str(name)] = EDIT.get_material_instance_static_switch_parameter_value(material, name)
    return result


def prepare():
    parent = unreal.load_asset(PARENT)
    if not isinstance(parent, unreal.MaterialInstanceConstant):
        raise RuntimeError("Installed engine cloud material is missing")
    defaults = parameters(parent)
    library = unreal.EditorAssetLibrary
    instance = unreal.load_asset(DESTINATION) if library.does_asset_exist(DESTINATION) else None
    if not instance:
        instance = unreal.AssetToolsHelpers.get_asset_tools().create_asset(
            "MI_PicosClouds", "/Game/Materials", unreal.MaterialInstanceConstant,
            unreal.MaterialInstanceConstantFactoryNew())
        if not instance:
            raise RuntimeError("Could not create Picos cloud material instance")
        EDIT.set_material_instance_parent(instance, parent)

    # The engine default spans 256 km and subtracts 0.2 coverage. Use regional
    # formations with visible volume; keep the original height profile and 3D noise.
    overrides = {"Layout_CloudGlobalScale": 32.0,
                 "Cloud_GlobalCoverage": -0.08,
                 "Cloud_GlobalDensity": 0.008}
    for name, value in overrides.items():
        if name not in defaults["scalars"]:
            raise RuntimeError(f"Engine cloud parameter changed: {name}")
        # UE 5.8 setters apply the change but unconditionally return false.
        EDIT.set_material_instance_scalar_parameter_value(instance, name, value)
        actual = EDIT.get_material_instance_scalar_parameter_value(instance, name)
        if abs(actual - value) > 0.00001:
            raise RuntimeError(f"Could not set cloud parameter: {name}")

    # The stock geographic mask has black borders that can blank the origin.
    # Its detailed cloud-pattern texture and volumetric erosion still create gaps.
    mask_name = "Layout_GlobalCloudMask"
    white = unreal.load_asset("/Engine/EngineResources/WhiteSquareTexture")
    if mask_name not in defaults["textures"] or not white:
        raise RuntimeError("Engine cloud mask resources changed")
    EDIT.set_material_instance_texture_parameter_value(instance, mask_name, white)
    actual_mask = EDIT.get_material_instance_texture_parameter_value(instance, mask_name)
    if not actual_mask or actual_mask.get_path_name() != white.get_path_name():
        raise RuntimeError("Could not replace geographic cloud mask")
    EDIT.update_material_instance(instance)
    library.save_loaded_asset(instance)
    result = {"parent": PARENT, "defaults": defaults,
              "instance": DESTINATION, "tuned": parameters(instance),
              "note": "Art-directed cloud coverage, not live weather. Verify in native panorama."}
    path = ROOT / "Saved/cloud-material-parameters.json"
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(result, indent=2))
    unreal.log("VIA FERRATA: cloud material parameters: " + json.dumps(result))


if __name__ == "__main__":
    prepare()
