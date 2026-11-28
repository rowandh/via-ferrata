"""Import the Pandillo orthophotos and terrain material in Unreal Editor Python."""

import hashlib
import json
from pathlib import Path
import runpy

import unreal


ROOT = Path(unreal.Paths.project_dir()).resolve()
SOURCE = "Assets/Geography/Pandillo/"
MATERIAL = "M_PandilloGeography"
MATERIALS = "/Game/Pandillo/Materials"
TEXTURES = "/Game/Pandillo/Textures"


def build_pandillo_geography():
    manifest = json.loads((ROOT / "research/pandillo-geography.json").read_text(encoding="utf-8"))
    records = {source["path"]: source for source in manifest["downloaded_sources"]}
    images = (
        (SOURCE + "PNOA_2023_Pandillo_valley.jpg", "T_PandilloPNOA_Valley"),
        (SOURCE + "PNOA_2023_Pandillo_wall_vicinity.jpg", "T_PandilloPNOA_WallVicinity"),
    )
    for source, _ in images:
        record = records[source]
        data = (ROOT / source).read_bytes()
        if len(data) != record["size_bytes"] or hashlib.sha256(data).hexdigest() != record["sha256"]:
            raise ValueError(f"Pandillo orthophoto differs from its recorded source: {source}")

    helpers = runpy.run_path(str(Path(__file__).with_name("import_geography.py")))
    library = unreal.EditorAssetLibrary
    for folder in (MATERIALS, TEXTURES):
        library.make_directory(folder)
    textures = [helpers["prepare_orthophoto"](source, name, records[source]["attribution"], folder=TEXTURES)
                for source, name in images]

    destination = MATERIALS + "/" + MATERIAL
    material = helpers["material"](MATERIAL, folder=MATERIALS)
    if material is None:
        existing = unreal.load_asset(destination)
        if (not isinstance(existing, unreal.Material)
                or library.get_metadata_tag(existing, "VF.PandilloGeographyVersion") != "1"
                or unreal.MaterialEditingLibrary.get_material_property_input_node(
                    existing, unreal.MaterialProperty.MP_BASE_COLOR) is None):
            raise RuntimeError(f"Existing {destination} is not a completed Pandillo import")
        unreal.log(f"Pandillo geography already prepared: {existing.get_path_name()}")
        return

    helpers["wire_orthophotos"](material, textures)
    library.set_metadata_tag(material, "VF.PandilloGeographyVersion", "1")
    library.set_metadata_tag(material, "VF.SourceAttribution", "Obra derivada de " + records[images[0][0]]["attribution"])
    library.set_metadata_tag(material, "VF.TerrainSourceAttribution",
                             "Obra derivada de " + records[SOURCE + "MDT05_Pandillo_5m.tif"]["attribution"])
    helpers["finish"](material)
    unreal.log(f"Pandillo geography ready: {material.get_path_name()} (valley UV0, wall vicinity UV1)")


if __name__ == "__main__":
    build_pandillo_geography()
