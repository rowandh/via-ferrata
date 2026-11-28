# Local source assets

The game uses the following sources. Stage original files at the paths in the
linked manifests, with the listed revisions and checksums. Each license applies
to its own asset. Keep `Content/Geography/THIRD_PARTY_NOTICES.txt` and the font
license with the game.

- The [texture manifest](assets.json) identifies the Poly Haven rock and ground maps.
- The [cliff manifest](cliff.json) identifies the free Quarry Cliff listing on Fab,
  including the Raw and High meshes and texture maps used by the importer. Obtain
  these through Fab under the listing's terms and stage the indicated files.
- The [arm manifest](arms.json) links the original Sketchfab archive and lists the
  FBX and four texture files to extract from it.
- The [climber body manifest](climber-body.json) records the CC0 Innerscene source. Save its original
  `daniel-man.glb` to `Assets/Source/torso_donor/daniel-man.glb` and run
  `python3 Scripts/prepare_climber_body.py` with NumPy installed before `prepare`.
  The script checks the pinned source hash and extracts the clothing and footwear.
  [Innerscene source and license](https://www.innerscene.com/tools/library/3d-parts/daniel-3d-person-standing-casual-f788af5a)
- The [tree manifest](vegetation.json) and [grass manifest](grass.json) list the
  free Poly Haven models, textures and byte checks. The `prepare` command centers
  the grass source using the pinned original and verifies the resulting file.
- The [imagery manifest](geography-imagery.json), [near image manifest](geography-near.json)
  and [north-facing midfield tile](geography-midfield.json) record the exact requests,
  sizes and geographic bounds for Camaleño. The current imagery service can
  return a newer mosaic. Keep the pinned images with their world files for a
  byte-for-byte rebuild, or verify the new imagery and regenerate placements.
- The [elevation manifest](geography-dem.json) and [near elevation manifest](geography-mdt05.json)
  record the GeoTIFFs and attribution. `Scripts/prepare_geography.py` recreates the
  source copy of the derived terrain from pinned inputs using NumPy and Rasterio.
  The runtime copy is tracked in `Content/Geography`.
- The [Pandillo manifest](pandillo-geography.json) gives public download queries
  for the second course's 5 m elevation and 4K imagery. The [terrain preview](pandillo-preview.md)
  includes commands to reproduce the native captures.
- The [Sorrosal manifest](sorrosal-geography.json) gives the IGN MDT05 download and
  2024 PNOA imagery queries for Broto. The `.venv-geography/bin/python Scripts/prepare_sorrosal.py`
  command regenerates Sorrosal's attributed terrain and woodland from the local inputs.
  The Poly Haven texture manifest includes the free rock scan used for close flysch.
- The [Valdeón manifest](valdeon-geography.json) records the local 5 m and 25 m IGN
  grids and both 2023 PNOA images. Run `.venv-geography/bin/python Scripts/prepare_valdeon.py`
  to regenerate the attributed terrain and woodland. The importer shares the existing
  rock textures and generates the bridge timber material.
- The [Socueva manifest](socueva-geography.json) pins the 5 m and 25 m IGN grids
  and both 2023 PNOA images around the Asón valley. Run
  `.venv-geography/bin/python Scripts/prepare_socueva.py` to rebuild the terrain,
  woodland and grass. The Unreal importer uses the shared CC0 Forest Ground and
  Rock Face scans. The chapel and its limestone shelter are original meshes.
- The [Peñarruscos manifest](penarruscos-geography.json) pins both IGN elevation
  grids and 2023 PNOA images. Run `.venv-geography/bin/python Scripts/prepare_deva.py`
  to reproduce the exact runtime terrain and river. The [Deva controls](penarruscos-deva.json)
  describe the channel and open map data. Run
  `.venv-geography/bin/python Scripts/prepare_penarruscos_village.py` with the
  [pinned BTN and LiDAR-derived inputs](../Scripts/penarruscos_village_sources.json)
  to reproduce the village and woodland fit.

After staging the inputs, `python3 Scripts/project.py test` checks the originals
and geography. `python3 Scripts/project.py prepare` imports the content and
generates all six Northern Spain maps and the Blueprint defaults. Archive or ship a cooked game
according to the asset licenses and keep source downloads out of Git.
