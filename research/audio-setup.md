# Natural ambient audio setup

The manifest records the SoundBible originals, license terms, SHA-256 hashes, and loop settings. [Audio manifest](audio.json) [Recording credits](audio-credits.md)

On macOS, run preparation from the repository root. It uses Python's standard library and the system Core Audio converter.

```sh
python3 Scripts/prepare_audio.py
```

On a fresh checkout, add `--restore-sources` to download missing originals from the pinned source URLs. The script checks their hashes before saving them to `Assets/Audio/Source`. To recover a changed local original, move it aside and run `python3 Scripts/prepare_audio.py --restore-sources`. Preparation writes the three WAVs to `Assets/Audio` after all three pass their pinned derivative hashes. Byte reproduction depends on the Core Audio resampler version.

Each loop uses 48 kHz, signed 16-bit PCM and a two-second equal-power crossfade. Preparation downmixes the two water recordings to mono for spatial playback, removes DC, caps peaks at −6 dBFS, and checks for clipping and large sample jumps at the loop boundary. Measurements are in `Saved/audio-prepare-result.json`.

| SoundWave | Duration | Channels | RMS dBFS | Peak dBFS |
| --- | ---: | ---: | ---: | ---: |
| SW_MountainAir | 60 s | Stereo | −30.23 | −6.00 |
| SW_River | 22 s | Mono | −23.75 | −6.00 |
| SW_Waterfall | 36 s | Mono | −20.00 | −7.27 |

After building the editor target, `python3 Scripts/project.py prepare` imports and verifies all three SoundWaves in `/Game/Audio/Ambient`. For an audio-only import, run the same Unreal script directly with the local UE 5.8 editor. Adjust `UE_ROOT` if needed.

```sh
UE_ROOT='/Users/Shared/Epic Games/UE_5.8'
mkdir -p Saved/Logs
"$UE_ROOT/Engine/Binaries/Mac/UnrealEditor-Cmd" "$PWD/ViaFerrata.uproject" \
  -unattended -nosplash -NullRHI "-abslog=$PWD/Saved/Logs/Prepare-Audio.log" \
  "-ExecutePythonScript=$PWD/Scripts/import_audio.py"
cat Saved/audio-import-result.json
```

The importer verifies all WAVs before writing any SoundWave. It uses the saved source hash to reuse a matching SoundWave and checks the returned asset on import or reimport. It verifies the duration, channels, looping, unity gain, PCM, Force Inline loading, and Play When Silent virtualization before reporting success. PCM preserves the prepared waveform and keeps about 17.1 MB of source audio for the three loops. Play When Silent keeps the loops advancing through the runtime fades.

`Config/DefaultGame.ini` includes these assets in cooking because the runtime loads them by path. The native mixer captures in the playtest reports provide playback evidence for the exact tested build.
