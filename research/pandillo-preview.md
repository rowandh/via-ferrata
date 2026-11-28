# Pandillo terrain preview

These two camera poses use the generated Pandillo v2 terrain without a section rotation or translation. World axes are X east, Y south and Z up. The preview datum is the approximate lower mapped route vertex at `43.1500244, -3.7089064` and `638.155 m` elevation. Both camera eyes sit `1.80 m` above the generated terrain. The mapped trace is flagged for verification by OpenStreetMap contributors. [Source files, checksums and credits](pandillo-geography.json) · [OpenStreetMap way](https://www.openstreetmap.org/way/1270601320)

| Preview | Unreal location (cm) | `FRotator(Pitch, Yaw, Roll)` | Horizontal FOV | Eye elevation |
| --- | --- | --- | --- | --- |
| Outward across Aguasal toward Pandillo | `(-2800, -3600, 5319.869)` | `(-24.000, 130.000, 0)` | `90°` | `691.354 m` |
| Back toward the mapped wall from the south | `(-3200, 12600, -1875.349)` | `(16.721, -83.077, 0)` | `55°` | `619.402 m` |

Set the preview camera aspect ratio to `16:9`. The outward pose frames the nearby slope, valley floor, arroyo and both named localities. The wall pose frames the lower mapped toe, the visible steep band and the mapped upper endpoint. Terrain hides most of the higher shoulder from the wall pose. Vegetation and authored rock geometry may change foreground visibility.

## Native preview

Stage the recorded Pandillo files and prepare the Unreal project with the [local asset setup](asset-setup.md). Run the following from the project root with the geography virtual environment installed.

```sh
.venv-geography/bin/python Scripts/prepare_pandillo.py
.venv-geography/bin/python Scripts/prepare_pandillo_woodland.py
python3 Scripts/project.py build
python3 Scripts/project.py preview-pandillo
```

`preview-pandillo` builds the local `/Game/Pandillo/PandilloTerrainPreview` map from the recorded camera poses, imports the two attributed PNOA images, and writes `outward.png` and `wall.png` in `Saved/TerrainPreviews/Pandillo`. The capture checks that each camera is 180 cm above the Unreal collision mesh. The playable Pandillo section uses the same terrain and woods with an authored near face, turnout and waterfall. The preparation scripts write both the inspection copies and the copies used by the game under `Content/Geography`.

The captured `1920 × 1080` views both passed that height check. The outward vista uses 337 roots inferred from the visible southwest woodland, with the same triangle interpolation as the terrain mesh. The wall view keeps trees out of the climbing face. The 5 m elevation and overhead imagery round off the steep rock and stretch its texture, so the wall needs finer survey data or a fitted rock face before course authoring.

## Checks for the first captures

Positions below are local metres. Multiply by `100` for Unreal world positions. Screen coordinates are percentages from the left/top, before adding a HUD. The clearance column measures the minimum vertical gap between the sightline and terrain up to 2 m before its target.

| View | Reference | Target X, Y, Z (m) | Screen X, Y (%) | Clearance (m) |
| --- | --- | --- | --- | --- |
| Outward | Foreground slope | `(-45.00, 55.00, -38.437)` | `29.5, 90.8` | `0.86` |
| Outward | Valley floor | `(-54.00, 72.00, -40.602)` | `30.8, 81.2` | `1.41` |
| Outward | Arroyo terrain sample | `(-252.45, 128.92, -61.714)` | `61.2, 48.5` | `0.33` |
| Outward | Aguasal marker | `(-342.96, 199.77, -12.295)` | `61.9, 27.4` | `1.80` |
| Outward | Pandillo marker | `(-1117.55, 441.91, -120.452)` | `75.2, 26.6` | `1.80` |
| Wall | Lower mapped toe | `(0, 0, 0)` | `62.4, 75.4` | `1.80` |
| Wall | West mid-face | `(-21, -13, 20.688)` | `46.1, 52.7` | `1.80` |
| Wall | East mid-face | `(0, -13, 19.639)` | `59.8, 54.7` | `1.80` |
| Wall | Mapped upper endpoint | `(-34.25, -26.95, 36.665)` | `37.7, 40.0` | `1.69` |

All listed rays were clear to their targets on the generated terrain. The locality markers were sampled at ground plus `1.50 m`. A `9 × 9` frustum test found terrain before the edge on all rays in the bottom seven rows for both poses, with 77 of 81 hits outward and 65 of 81 facing the wall. The outward bottom-right ray meets the foreground within `3.64 m`, so check that grass and other dressing preserve the view there. Capture both poses on bare terrain and compare projected markers before adding vegetation. Inspect the visible skyline in both native captures.

## Native 5 m source corners for cliff fitting

These are direct pixel centres from the staged `MDT05_Pandillo_5m.tif`, using zero-based raster indices and EPSG:25830 metres. Converted XYZ values are in the same preview frame as the cameras. The last column is the generated terrain surface at the corresponding XY. Use that Z to place preview markers or join the rendered terrain.

| Patch and corner | Source row, col | EPSG:25830 easting, northing (m) | Measured elevation (m) | Local measured X, Y, Z (m) | Rendered Z (m) |
| --- | --- | --- | --- | --- | --- |
| Steep band NW | `398, 311` | `442347.5, 4777737.5` | `668` | `-11.551, -18.558, 29.845` | `30.059` |
| Steep band NE | `398, 312` | `442352.5, 4777737.5` | `668` | `-6.549, -18.600, 29.845` | `29.845` |
| Steep band SE | `399, 312` | `442352.5, 4777732.5` | `659` | `-6.507, -13.599, 20.845` | `21.386` |
| Steep band SW | `399, 311` | `442347.5, 4777732.5` | `659` | `-11.509, -13.556, 20.845` | `21.668` |
| Upper shoulder NW | `391, 306` | `442322.5, 4777772.5` | `700` | `-36.856, -53.358, 61.845` | `61.413` |
| Upper shoulder NE | `391, 307` | `442327.5, 4777772.5` | `700` | `-31.854, -53.400, 61.845` | `61.870` |
| Upper shoulder SE | `392, 307` | `442327.5, 4777767.5` | `699` | `-31.812, -48.398, 60.845` | `60.302` |
| Upper shoulder SW | `392, 306` | `442322.5, 4777767.5` | `699` | `-36.813, -48.356, 60.845` | `59.949` |

The steep band rises `9 m` north across `5 m` of source grid, an average `60.95°` slope with local inward yaw about `-90.49°`. The upper shoulder rises `1 m` over `5 m`, about `11.31°`. All four steep band corners are visible from the wall pose. Three upper shoulder corners are behind terrain from that pose. These cells describe broad surface shape. They leave actual ledge dimensions, footholds and hardware placement unresolved.

The calculations used `Assets/Generated/Pandillo/pandillo_terrain.json` (SHA-256 `da22343795403fe03efa3495b4339e94d5c680a20fcd9bc59c83f55963851df9`) and the same NW–SE mesh diagonal as `AFerrataEnvironment::BuildGeography`. Ray clearance was checked at every grid edge and triangle diagonal crossing, where the linear clearance can change slope. A separate dense comparison agreed within `0.025 m` on 100 seeded local rays. [IGN MDT05 source record](https://datos.gob.es/es/catalogo/e0dat0002-wcs-de-modelos-digitales-del-terreno-de-espana1)
