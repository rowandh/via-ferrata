"""Import the textured, offline-prepared CC0 body into Unreal."""

import hashlib
import json
from pathlib import Path

import unreal


ROOT = Path(unreal.Paths.project_dir()).resolve()
SOURCE = ROOT / "Assets/Generated/ClimberBody"
DESTINATION = "/Game/Scans/ClimberBody"
MESH_NAME = "SM_ClimberBody"
MESH_PATH = f"{DESTINATION}/{MESH_NAME}"
DONOR_SHA256 = "3e68ffc55382bd01e8a3ae52c3f22cdbd24d68e3e72ce6a21a5233903992d230"
DONOR_URL = "https://www.innerscene.com/tools/library/3d-parts/daniel-3d-person-standing-casual-f788af5a"


def prepare():
    library = unreal.EditorAssetLibrary
    metadata = json.loads((SOURCE / "body-manifest.json").read_text())
    source = SOURCE / "ClimberBody.glb"
    digest = hashlib.sha256(source.read_bytes()).hexdigest()
    if metadata["sha256"] != digest or metadata["source_sha256"] != DONOR_SHA256 or metadata["license"] != "CC0-1.0":
        raise RuntimeError("Climber clothes provenance does not match the prepared GLB")

    if library.does_asset_exist(MESH_PATH):
        mesh = unreal.load_asset(MESH_PATH)
        if library.get_metadata_tag(mesh, "VF.SourceSHA256") != digest:
            raise RuntimeError(f"Existing clothes mesh uses a different source at {MESH_PATH}")
    else:
        library.make_directory(DESTINATION)
        task = unreal.AssetImportTask()
        task.filename = str(source)
        task.destination_path = DESTINATION
        task.destination_name = MESH_NAME
        task.automated = True
        task.replace_existing = False
        task.save = True
        unreal.AssetToolsHelpers.get_asset_tools().import_asset_tasks([task])
        meshes = [asset for asset in task.get_objects() if isinstance(asset, unreal.StaticMesh)]
        if len(meshes) != 1:
            raise RuntimeError(f"Expected one clothes mesh, imported {len(meshes)}")
        mesh, = meshes
        if mesh.get_path_name().split(".")[0] != MESH_PATH:
            if not library.rename_asset(mesh.get_path_name(), MESH_PATH):
                raise RuntimeError(f"Could not name clothes mesh {MESH_NAME}")

    if not isinstance(mesh, unreal.StaticMesh):
        raise RuntimeError(f"Climber clothes static mesh unavailable at {MESH_PATH}")
    bounds = mesh.get_bounds().box_extent
    dimensions = [bounds.x * 2, bounds.y * 2, bounds.z * 2]
    lo, hi = metadata["gltf_bounds_m"]
    expected = [(hi[i] - lo[i]) * 100.0 for i in (0, 2, 1)]
    if any(abs(result - ref) > 0.5 for result, ref in zip(dimensions, expected)):
        raise RuntimeError(f"Clothes imported with unexpected axes or scale: {dimensions}, expected {expected}")
    if len(mesh.get_editor_property("static_materials")) != 2:
        raise RuntimeError("Expected authored material slots for cloth and boots")

    mesh.set_editor_property("allow_cpu_access", True)
    settings = mesh.get_editor_property("nanite_settings")
    settings.set_editor_property("enabled", False)
    unreal.get_editor_subsystem(unreal.StaticMeshEditorSubsystem).set_nanite_settings(mesh, settings, True)
    library.set_metadata_tag(mesh, "VF.SourceSHA256", digest)
    library.set_metadata_tag(mesh, "VF.SourceURL", DONOR_URL)
    library.set_metadata_tag(mesh, "VF.License", "CC0-1.0")
    if not library.save_loaded_asset(mesh):
        raise RuntimeError(f"Failed to save {MESH_PATH}")
    unreal.log(f"VIA FERRATA: textured climber clothes imported with retained CPU geometry at {MESH_PATH}")


if __name__ == "__main__":
    prepare()
