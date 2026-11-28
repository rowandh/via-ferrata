"""Prepare the Pandillo terrain level with its two georeferenced inspection cameras."""

import json
from pathlib import Path
import runpy

import unreal


ROOT = Path(unreal.Paths.project_dir()).resolve()
MAP = "/Game/Pandillo/PandilloTerrainPreview"


def place(actors, actor_class, tag, position, rotation):
    matches = [actor for actor in actors.get_all_level_actors()
               if tag in [str(name) for name in actor.tags]]
    if len(matches) > 1:
        raise RuntimeError(f"Pandillo preview has duplicate actors tagged {tag}")
    actor = matches[0] if matches else actors.spawn_actor_from_class(actor_class, position, rotation)
    if not isinstance(actor, actor_class):
        raise RuntimeError(f"Could not place {tag} in the Pandillo preview")
    actor.tags = [unreal.Name(tag)]
    actor.set_actor_label(tag)
    actor.set_actor_location_and_rotation(position, rotation, False, True)
    return actor


def prepare():
    runpy.run_path(str(ROOT / "Scripts/import_pandillo.py"), run_name="__main__")
    library = unreal.EditorAssetLibrary
    level = unreal.get_editor_subsystem(unreal.LevelEditorSubsystem)
    if library.does_asset_exist(MAP):
        loaded = level.load_level(MAP)
    else:
        loaded = level.new_level(MAP)
    if not loaded:
        raise RuntimeError(f"Could not open {MAP}")
    world = unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem).get_editor_world()
    world.get_world_settings().set_editor_property("default_game_mode", unreal.FerrataTerrainPreviewMode)
    actors = unreal.get_editor_subsystem(unreal.EditorActorSubsystem)
    terrain = place(actors, unreal.FerrataEnvironment, "Pandillo terrain", unreal.Vector(), unreal.Rotator())
    terrain.set_editor_property("terrain_preview_only", True)
    terrain.set_editor_property("geography_filename", "pandillo_terrain.json")
    material = unreal.load_asset("/Game/Pandillo/Materials/M_PandilloGeography")
    if not material:
        raise RuntimeError("Pandillo preview terrain material is missing")
    terrain.set_editor_property("terrain_material", material)
    manifest = json.loads((ROOT / "research/pandillo-geography.json").read_text(encoding="utf-8"))
    for view in manifest["preview_cameras"]:
        camera = place(actors, unreal.CameraActor, view["tag"], unreal.Vector(*view["position_cm"]),
                       unreal.Rotator(pitch=view["pitch"], yaw=view["yaw"]))
        component = camera.get_editor_property("camera_component")
        component.set_editor_property("aspect_ratio", 16 / 9)
        component.set_editor_property("constrain_aspect_ratio", True)
        component.set_editor_property("field_of_view", view["horizontal_fov"])
    if not level.save_current_level():
        raise RuntimeError(f"Could not save {MAP}")
    unreal.log("Pandillo terrain preview prepared.")


prepare()
