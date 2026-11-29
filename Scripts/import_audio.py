"""Import pinned ambience WAVs, standalone or through bootstrap_unreal.py."""

import hashlib
import json
from pathlib import Path
import wave
import unreal

ROOT = Path(unreal.Paths.project_dir()).resolve()
DESTINATION = "/Game/Audio/Ambient"
LIBRARY = unreal.EditorAssetLibrary
SOURCE_HASH_TAG = "VF.AudioSourceSHA256"


def verify_wav(item):
    source = ROOT / item["path"]
    if not source.is_file():
        raise FileNotFoundError(f"Run python3 Scripts/prepare_audio.py first. Missing {source}")
    if hashlib.sha256(source.read_bytes()).hexdigest() != item["derivedSha256"]:
        raise RuntimeError(f"WAV checksum mismatch: {source}")
    with wave.open(str(source), "rb") as reader:
        if (reader.getframerate() != 48000 or reader.getsampwidth() != 2
                or reader.getnchannels() != item["channels"]
                or reader.getnframes() != round(item["preparation"]["durationSeconds"] * 48000)):
            raise RuntimeError(f"Audio format or frame count mismatch: {source}")
    return source


def import_sound(item, source):
    path = item["assetPath"]
    digest = item["derivedSha256"]
    asset = unreal.load_asset(path) if LIBRARY.does_asset_exist(path) else None
    if asset is not None and not isinstance(asset, unreal.SoundWave):
        raise RuntimeError(f"Expected an existing SoundWave at {path}")
    if asset is None or LIBRARY.get_metadata_tag(asset, SOURCE_HASH_TAG) != digest:
        factory = unreal.SoundFactory()
        factory.set_editor_property("auto_create_cue", False)
        task = unreal.AssetImportTask()
        for key, value in {
            "filename": str(source),
            "destination_path": DESTINATION,
            "destination_name": path.rsplit("/", 1)[1],
            "automated": True,
            "replace_existing": True,
            "save": False,
            "factory": factory,
        }.items():
            task.set_editor_property(key, value)
        unreal.AssetToolsHelpers.get_asset_tools().import_asset_tasks([task])
        imported = task.get_objects()
        if (len(imported) != 1 or not isinstance(imported[0], unreal.SoundWave)
                or imported[0].get_path_name().split(".")[0] != path):
            raise RuntimeError(f"SoundWave import failed: {path}")
        asset = imported[0]

    imported_channels = asset.get_editor_property("num_channels")
    imported_duration = asset.get_editor_property("duration")
    if (imported_channels != item["channels"]
            or abs(imported_duration - item["preparation"]["durationSeconds"]) > 0.02):
        raise RuntimeError(f"Unexpected imported format at {path}: "
                           f"{imported_channels} channels, {imported_duration} seconds")

    properties = {
        "looping": True,
        "volume": 1.0,
        "loading_behavior": unreal.SoundWaveLoadingBehavior.FORCE_INLINE,
        "virtualization_mode": unreal.VirtualizationMode.PLAY_WHEN_SILENT,
    }
    for key, value in properties.items():
        if asset.get_editor_property(key) != value:
            asset.set_editor_property(key, value)
        if asset.get_editor_property(key) != value:
            raise RuntimeError(f"Could not set {key} on {path}")

    compression = unreal.SoundAssetCompressionType.PCM
    if asset.get_editor_property("sound_asset_compression_type") != compression:
        asset.set_sound_asset_compression_type(compression)
    if asset.get_sound_asset_compression_type() != compression:
        raise RuntimeError(f"Could not set PCM on {path}")

    for tag, value in {
        SOURCE_HASH_TAG: digest,
        "VF.AudioLicense": item["source"]["license"],
        "VF.AudioSourceURL": item["source"]["pageUrl"],
    }.items():
        if LIBRARY.get_metadata_tag(asset, tag) != value:
            LIBRARY.set_metadata_tag(asset, tag, value)
    if not LIBRARY.save_loaded_asset(asset):
        raise RuntimeError(f"Could not save {path}")

    return {
        "path": path,
        "channels": imported_channels,
        "durationSeconds": imported_duration,
        "looping": True,
        "sourceSha256": digest,
        "compression": "PCM",
        "loading": "ForceInline",
        "virtualization": "PlayWhenSilent",
    }


def prepare():
    status = ROOT / "Saved/audio-import-result.json"
    status.unlink(missing_ok=True)
    sounds = json.loads((ROOT / "research/audio.json").read_text())["sounds"]
    verified = [(item, verify_wav(item)) for item in sounds]
    if not LIBRARY.does_directory_exist(DESTINATION) and not LIBRARY.make_directory(DESTINATION):
        raise RuntimeError(f"Could not create {DESTINATION}")
    results = [import_sound(item, source) for item, source in verified]
    status.parent.mkdir(parents=True, exist_ok=True)
    status.write_text(json.dumps({"imported": True, "sounds": results}, indent=2) + "\n")
    unreal.log("VIA FERRATA: verified three natural ambience SoundWaves.")
    return results


if __name__ == "__main__":
    prepare()
