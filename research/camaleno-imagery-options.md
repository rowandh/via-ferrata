# Camaleño imagery options

Checked on 29 November 2026 around 43.1382° N, 4.7117° W. The source investigation focused on free imagery suitable for redistribution with the game.

**Best verified source remains PNOA 2023 at a 15 cm orthophoto grid.** The existing 500 m near image already oversamples it. A higher-resolution capture can improve the middle distance currently using the 2 km image, but cannot repair close meadow blur or provide vertical cliff geometry.

## Existing captures and actual source detail

The stamped [regional/local manifest](geography-imagery.json) and [near manifest](geography-near.json) retain exact URLs, bounds and SHA-256 hashes. All are 4096² official IGN WMS JPEG renderings:

| Capture | Ground extent | Output pixel spacing | Consequence |
|---|---|---|---|
| Regional | 12.01 × 15.06 km | 2.932 × 3.676 m | Loses source detail, although distant terrain often occupies several metres per screen pixel. |
| Local | 2.00 × 2.00 km | 0.488 × 0.489 m | About 3.26 times coarser linearly than the source ortho grid. |
| Near | 500 × 500 m | 0.122 × 0.122 m | Already oversamples the 0.15 m product; increasing output dimensions cannot create detail. |

Live IGN `OI.MosaicElement` GetFeatureInfo at the requested point returns `Fecha=2023-08`, `Resolucion=0.15`; the exact request and response are archived in [Saved probes](../Saved/Geography/CamalenoImageryOptions/metadata-requests.json). Important correction to older manifest wording: the official Cantabria lot lists **18 cm flight GSD**, **15 cm orthophoto pixels**, flown **7–9 August 2023**. Neither is a guarantee of independently resolved 15 cm features. The page's old publication forecasts are not used as current availability evidence. [IGN lot table](https://pnoa.ign.es/pnoa-imagen/productos-disponibles)

IGN and SCNE coproduced products use CC BY 4.0, including derivatives, with visible attribution. Retain `Obra derivada de PNOA 2023 CC-BY 4.0 scne.es`, license link and modification provenance. [IGN license](https://www.ign.es/resources/licencia/Condiciones_licenciaUso_IGN.pdf)

## Alternatives checked

| Source | Actual coverage / resolution evidence | Decision |
|---|---|---|
| IGN PNOA 10 | Official product is 10 cm in selected urban/coastal areas. The live historic service lists six PNOA10 layers; requesting all six over Camaleño returned a valid, entirely transparent RGBA raster. | No coverage verified here; do not promise a 10 cm replacement. [Product](https://pnoa.ign.es/web/portal/pnoa-imagen/ortofotos-pnoa-10), [service](https://www.ign.es/wms/pnoa-historico?SERVICE=WMS&VERSION=1.3.0&REQUEST=GetCapabilities). |
| Cantabria 2023 source/WCS | Intersecting source footprint is `PNOA_2023_CANT_18-15cm_OF-Rig_comp_hu30_h05_0081_4-2`, `LowPS=0.15`. Provider explicitly distinguishes rendered map GSD/radiometry from original WCS pixels. | Original COG/WCS might avoid JPEG and server resampling, but is the same sampling class. Exact original-file delivery was not acquired; no proven visual gain. [Service description](https://geoservicios.cantabria.es/inspire/rest/services/Ortofoto_2023/MapServer?f=pjson). |
| Cantabria 2025 | Live intersecting sheet `2025_OF-Exp_ETRS89_HU30_h05_0081-4-2`, `LowPS=0.20`; service explicitly states 20 cm and sole regional production. | Newer does not mean sharper. Cached 0.132 m map tiles are rendered levels, not 13.2 cm source pixels. [Service](https://geoservicios.cantabria.es/inspire/rest/services/Ortofoto_2025/MapServer?f=pjson). |
| Cantabria service named 2026 | Live sheet `2026_h05_0081-4-2`, `LowPS=0.15`, but service description still says PNOA 2023. | Flight date and provenance are **unverified**, despite the service name. Even its stated grid is no finer than existing imagery. [Conflicting metadata](https://geoservicios.cantabria.es/inspire/rest/services/Ortofoto_2026/MapServer?f=pjson). |

For regional-only imagery, commercial redistribution permission was not established. The published Cantabria decree distinguishes commercial authorization from noncommercial use; do not transfer IGN's CC BY terms automatically to newer sole-region products. This is an unresolved product-specific permission check, not a claim that regional data cannot be licensed. [Decreto 87/2013, articles 2–4](https://boc.cantabria.es/boces/verAnuncioAction.do?idAnuBlob=260596)

National aerial [flight frames](https://pnoa.ign.es/web/portal/pnoa-imagen/fotogramas-pnoa) are photogrammetric inputs requiring calibration/rectification, not verified close-flight cliff footage or centimetre-scale wall textures. No redistributable local close-flight imagery was established in this bounded official-source search.

Exact point queries, responses, hashes and the PNOA10 transparent test are in [coverage probes](../Saved/Geography/CamalenoImageryOptions/coverage-requests.json). Source footprints distinguish Category 1 originals from overview records. No guessed file identifiers or blocked delivery endpoints were bypassed.

## Where another 15 cm capture can help

The offline [ray study](../Saved/Geography/CamalenoImageryOptions/view_coverage.json) uses the pinned terrain, archived midpoint eye, 78° horizontal FOV and 1920×1080 target. It traces a 240×135 grid with current outward orientation (yaw −110°, pitch +13°) and meadow orientation (−110°, −30°). Source regions use actual geographic bounds and material edge fades. [Directional analysis](../Saved/Geography/CamalenoImageryOptions/directional_coverage.json) uses both singular values of the screen-to-ground derivative: a maximum-only footprint conceals stretching in the other direction.

| View | Stable terrain currently using local 2 km image | Its distance p10 / median / p90 | Fraction of that subset where 15 cm resolves current directional magnification |
|---|---:|---:|---:|
| Outward | 38.4% (18.9% of all frame rays) | 457 / 563 / 855 m | 77.9% |
| Meadow | 2.0% (1.9% of all frame rays) | 260 / 379 / 499 m | 96.0% |

These are sampling opportunities, **not measured native visual improvement**. They exclude cliff/vegetation/UI occlusion, atmosphere, mip selection, anisotropic filtering and TAA. Coarse ray stepping can miss narrow distant silhouettes. The eye is archived rather than a new native capture. At the outward local-region median, ground footprints are approximately 0.373 m and 0.953 m in the two principal directions; 0.489 m source pixels stretch in the finer direction, while 0.15 m provides headroom.

A 600 m square at world X −400…200 m, Y −800…−200 m covers **93.9% of outward** and **100% of meadow** qualifying local-image samples: approximately **13.8% / 1.8% of total frame rays**, respectively. Its exact CRS:84 bounds are `[-4.7166275645881415,43.14027125399608,-4.70925271770593,43.14567201598433]`. One 4096² capture is 0.1465 m per output pixel; a full 2 km refresh at this spacing would need roughly sixteen such images and is not justified by these views alone.

Conversely, **98.0% of stable meadow samples already use the near image**. The separate [close-ground audit](../Saved/Geography/CamalenoImageryAudit/screen_footprint.json) estimates a 3.6 cm median maximum-axis footprint within 45 m: a 15 cm source texel spans about 4.17 screen pixels even by that conservative metric; 10 cm would still be magnified in 94.1% of those samples. This is terrain-only geometric evidence, not a GPU measurement.

## Imported material

The importer blends the optional 600 m tile over the local image and under the existing 500 m near image. It checks the pinned bytes and geographic bounds before importing it. The foreground material adds CC0 ground textures to the measured gravel and grass areas. Rendered scree and grass sit on the same elevations used by the climbing scene.


All five live center and corner metadata samples returned August 2023 at a 0.15 m grid. After area-averaging onto the old local grid, the mean RGB differences were +0.030, −0.033 and +0.045 on the 0–255 scale. The rendered macOS replay completed Camaleño with five transfers and zero falls. Matching captures show finer field boundaries on the far hillside and grounded rocks, gravel detail, and clearer shadowing in the close look-down. [Pinned source and measurements](geography-midfield.json)
