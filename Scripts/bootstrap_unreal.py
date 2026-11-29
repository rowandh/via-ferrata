"""Create editable Unreal materials, Blueprint subclasses and the playable maps.

Run through project.py prepare after compiling the editor target. Existing art and
maps are preserved; source asset creation is deliberately repeatable.
"""
import json
from pathlib import Path
import runpy
import unreal

ROOT = Path(unreal.Paths.project_dir()).resolve()
STATUS = ROOT / "Saved" / "bootstrap-result.json"


def blueprint(name, parent_path):
    path = "/Game/Blueprints/" + name
    if unreal.EditorAssetLibrary.does_asset_exist(path):
        return unreal.EditorAssetLibrary.load_blueprint_class(path), False
    parent = unreal.load_class(None, parent_path)
    if parent is None:
        raise RuntimeError(f"Compiled class missing: {parent_path}. Build ViaFerrataEditor first.")
    factory = unreal.BlueprintFactory()
    factory.set_editor_property("parent_class", parent)
    asset = unreal.AssetToolsHelpers.get_asset_tools().create_asset(
        name, "/Game/Blueprints", unreal.Blueprint, factory)
    if not asset:
        raise RuntimeError(f"Failed to create {path}")
    unreal.BlueprintEditorLibrary.compile_blueprint(asset)
    unreal.EditorAssetLibrary.save_loaded_asset(asset)
    generated = unreal.EditorAssetLibrary.load_blueprint_class(path)
    if not generated:
        raise RuntimeError(f"Blueprint failed to compile: {path}")
    return generated, True


def prepare():
    runpy.run_path(str(ROOT / "Scripts/create_materials.py"), run_name="__main__")
    runpy.run_path(str(ROOT / "Scripts/import_audio.py"), run_name="__main__")
    runpy.run_path(str(ROOT / "Scripts/import_geography.py"), run_name="__main__")
    runpy.run_path(str(ROOT / "Scripts/import_camaleno_road.py"), run_name="__main__")
    runpy.run_path(str(ROOT / "Scripts/import_sorrosal_rock.py"), run_name="__main__")
    runpy.run_path(str(ROOT / "Scripts/import_cliff.py"), run_name="__main__")
    runpy.run_path(str(ROOT / "Scripts/import_vegetation.py"), run_name="__main__")
    runpy.run_path(str(ROOT / "Scripts/import_grass.py"), run_name="__main__")
    runpy.run_path(str(ROOT / "Scripts/import_arms.py"), run_name="__main__")
    runpy.run_path(str(ROOT / "Scripts/import_pandillo.py"), run_name="__main__")
    runpy.run_path(str(ROOT / "Scripts/import_sorrosal.py"), run_name="__main__")
    runpy.run_path(str(ROOT / "Scripts/import_sorrosal_water.py"), run_name="__main__")
    runpy.run_path(str(ROOT / "Scripts/import_valdeon.py"), run_name="__main__")
    runpy.run_path(str(ROOT / "Scripts/import_valdeon_bridges.py"), run_name="__main__")
    runpy.run_path(str(ROOT / "Scripts/import_socueva.py"), run_name="__main__")
    runpy.run_path(str(ROOT / "Scripts/import_penarruscos.py"), run_name="__main__")
    if (ROOT / "Assets/Generated/ClimberBody/body-manifest.json").is_file():
        runpy.run_path(str(ROOT / "Scripts/import_climber_body.py"), run_name="__main__")
    runpy.run_path(str(ROOT / "Scripts/tune_clouds.py"), run_name="__main__")
    for folder in ("/Game/Maps", "/Game/Blueprints"):
        unreal.EditorAssetLibrary.make_directory(folder)
    environment, new_environment = blueprint("BP_CamalenoEnvironment", "/Script/ViaFerrata.FerrataEnvironment")
    pawn, new_pawn = blueprint("BP_CamalenoClimber", "/Script/ViaFerrata.FerrataPawn")
    mode, new_mode = blueprint("BP_CamalenoGameMode", "/Script/ViaFerrata.FerrataGameMode")
    if new_environment:
        environment_defaults = unreal.get_default_object(environment)
        for property_name, material_name in (("limestone_material", "M_Limestone"),
                                             ("terrain_material", "M_Terrain"),
                                             ("steel_material", "M_Steel"),
                                             ("rust_material", "M_Rust")):
            environment_defaults.set_editor_property(property_name, unreal.load_asset("/Game/Materials/" + material_name))
    if new_pawn:
        unreal.get_default_object(pawn).set_editor_property("environment_class", environment)
    if new_mode:
        unreal.get_default_object(mode).set_editor_property("default_pawn_class", pawn)
    for name in ("BP_CamalenoEnvironment", "BP_CamalenoClimber", "BP_CamalenoGameMode"):
        unreal.EditorAssetLibrary.save_asset("/Game/Blueprints/" + name)

    level = unreal.get_editor_subsystem(unreal.LevelEditorSubsystem)
    maps = ["/Game/Maps/" + name for name in (
        "Camaleno", "Pandillo", "Sorrosal", "Valdeon", "Socueva", "Penarruscos"
    )]
    for map_path in maps:
        if unreal.EditorAssetLibrary.does_asset_exist(map_path):
            continue
        if not level.new_level(map_path):
            raise RuntimeError(f"Could not create {map_path}")
        world = unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem).get_editor_world()
        world.get_world_settings().set_editor_property("default_game_mode", mode)
        if not level.save_current_level():
            raise RuntimeError(f"Could not save {map_path}")
    unreal.EditorAssetLibrary.save_directory("/Game", only_if_is_dirty=True, recursive=True)
    required = [*maps, "/Game/Materials/M_Limestone", "/Game/Materials/M_Terrain", "/Game/Materials/M_CamalenoForeground",
                "/Game/Materials/M_Steel", "/Game/Materials/M_StapleSteel", "/Game/Materials/M_WireRope",
                "/Game/Materials/M_FerrataWebbing", "/Game/Materials/M_FerrataLeftClip", "/Game/Materials/M_FerrataRightClip",
                "/Game/Materials/M_Glove", "/Game/Pandillo/Materials/M_PandilloGeography",
                "/Game/Sorrosal/Materials/M_SorrosalGeography", "/Game/Sorrosal/Materials/M_SorrosalFlysch",
                "/Game/Sorrosal/Materials/M_SorrosalFall", "/Game/Sorrosal/Materials/M_SorrosalWaterSurface",
                "/Game/Sorrosal/Materials/M_SorrosalSpray", "/Game/Valdeon/Materials/M_ValdeonGeography",
                "/Game/Valdeon/Materials/M_ValdeonLimestone", "/Game/Materials/M_ValdeonBridgeTimber",
                "/Game/Socueva/Materials/M_SocuevaGeography", "/Game/Socueva/Materials/M_SocuevaLimestone",
                "/Game/Socueva/Materials/M_SocuevaChapelDetails",
                "/Game/Penarruscos/Materials/M_PenarruscosGeography",
                "/Game/Penarruscos/Materials/M_PenarruscosLimestone",
                "/Game/Penarruscos/Materials/M_PenarruscosVillage"]
    required.extend("/Game/Audio/Ambient/SW_" + name for name in ("MountainAir", "River", "Waterfall"))
    for path in required:
        if not unreal.EditorAssetLibrary.does_asset_exist(path):
            raise RuntimeError(f"Required content missing after bootstrap: {path}")
    return {"prepared": True, "map": maps[0], "maps": maps, "blueprints": 3,
            "note": "Content creation only; native rendering and gameplay still require play-testing."}


try:
    result = prepare()
except Exception as error:
    STATUS.parent.mkdir(parents=True, exist_ok=True)
    STATUS.write_text(json.dumps({"prepared": False, "error": str(error)}, indent=2))
    unreal.log_error(str(error))
    raise
else:
    STATUS.parent.mkdir(parents=True, exist_ok=True)
    STATUS.write_text(json.dumps(result, indent=2))
    unreal.log("VIA FERRATA: all six Northern Spain maps prepared.")
