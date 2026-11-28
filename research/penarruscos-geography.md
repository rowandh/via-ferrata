# Peñarruscos geography

## Start, spur and upper terrain

The K6 line climbs the pale limestone immediately behind the white apartment buildings at the north entrance to La Hermida. The annotated installation photograph, first-hand approach photos and IGN’s September 2023 orthophoto agree on the cliff and built landmarks. The mapped K6 toe is 9.4 m from the published GPX toe and south of the separate Escalera al Cielo line. The installation panel gives 160 m of climbing. The opening-season account estimates 90 m of rise. [Installation panel](https://deandar.com/jpg/ferratas/penarruscos/21.jpg) · [First-hand approach and saddle photos](https://gsm.org.es/actividades/ferratas/via-ferrata-los-penarruscos-k6/) · [Opening-season ascent](https://ferratashierroyroca.blogspot.com/2018/11/via-ferrata-penarruscos.html) · [Mapped K6 line](https://www.openstreetmap.org/way/1306992227) · [Adjacent mapped K3 line](https://www.openstreetmap.org/way/1306992228)

Use the mapped K6 toe at `43.2554665° N, 4.6162684° W, 111.095 m` orthometric as the geography datum. Use the identity transform and east/south/up axes. For decimal-degree coordinates, `X = (longitude + 4.6162684) × 81202.337586`, `Y = (43.2554665 − latitude) × 111097.715169` and `Z = orthometric height − 111.095` give metres. Multiply by 100 for Unreal. [Mapped K6 toe](https://www.openstreetmap.org/way/1306992227) · [IGN terrain source](https://datos.gob.es/es/catalogo/e0dat0002-wcs-de-modelos-digitales-del-terreno-de-espana1)

| Comparison point | X m east | Y m south | MDT05 ground m | Rise from datum m |
| --- | ---: | ---: | ---: | ---: |
| First mapped K6 vertex | 0.00 | 0.00 | 111.10 | 0.00 |
| Published GPX toe | 9.18 | 1.85 | 108.99 | −2.11 |
| Last mapped K6 vertex | −6.72 | −31.07 | 125.37 | 14.27 |
| GPX point labelled finish | −32.60 | −23.97 | 138.32 | 27.22 |
| Higher shoulder along the continuing GPX trace | −97.74 | −57.72 | 190.01 | 78.92 |
| Bend near the higher shoulder | −103.83 | −63.94 | 189.22 | 78.12 |
| Nearest mapped Deva centreline | 72.06 | −31.36 | 96.00 | −15.10 |

The first two finish references disagree in plan and both sample much lower terrain than the reported climb would imply. The continuing GPX follows the slope northwest to nearly 190 m. MDT25 also gives about 189 m along that upper shoulder. The datasets establish the footprint and relief available for the authored ending. The rocky saddle photograph establishes the character of the finish. The exact top anchor, path through the adjoining ribs and transition to the return line remain unverified. Fit the K6 wall as a separate overhanging limestone mass with its toe and crest against measured terrain. Use shaped local geometry for the Espatarrado corner and the saddle. [Published GPX and markers](https://deandar.com/gps/ferratas/penarruscos.gpx) · [First-hand saddle and return](https://gsm.org.es/actividades/ferratas/via-ferrata-los-penarruscos-k6/) · [Opening-season dimensions](https://ferratashierroyroca.blogspot.com/2018/11/via-ferrata-penarruscos.html)

## Deva and skyline

The N-621 and the Deva lie immediately downslope to the east. The nearest mapped river centreline is 79 m from the toe and about 15 m below it in MDT05. The north spur, white roofs, small meadows and river bend make distinct landmarks in the imagery. Opposite them, limestone gullies and ribs rise into the eastern gorge wall. The higher regional relief reaches 2,229 m within the staged DEM. [Mapped Deva](https://www.openstreetmap.org/way/37079599) · [IGME gorge geology and photos](https://info.igme.es/ielig/LIGInfo.aspx?codigo=CA068) · [First-hand view down the wall](https://deandar.com/jpg/ferratas/penarruscos/8.jpg)

A terrain ray from the provisional upper shoulder at `43.255986° N, 4.617472° W`, with an eye 1.74 m above the 190.01 m ground sample, puts the village about 250 m away at yaw `+34.5°` and pitch `−19.8°`. The line to the village narrowly clears the local shoulder in the 5 m model. The near Deva line is almost tangent to that slope. The river bend near El Milar is clearer at yaw `−38°`, 187 m away. The next major downstream bend is hidden by the nearby rock. The Mirador de Santa Catalina ridge is 3.96 km away at yaw `+25.3°` and pitch `+7.8°` and clears the intervening terrain in the combined detail and regional model. The 25 m profile at yaw `+60°` reaches a visible ridge roughly 1.65 km away and 1,023 m high. Begin preview framing near yaw `+23°` and pitch `−10°` once the authored finish and tree cover are in place. [Mirador de Santa Catalina and geomorphology](https://www.valledelnansa.org/mirador/mirador-de-santa-catalina) · [Mapped lookout](https://www.openstreetmap.org/node/12745385362) · [Mapped Deva and El Milar bend](https://www.openstreetmap.org/way/37079599)

To reproduce the height and visibility checks, project the manifest’s WGS84 comparison points into EPSG:25830 and bilinearly sample the source cell centres. Along each line from the shoulder eye to the target, compare terrain against the interpolated line height. The lines start sampling 23 m from the shoulder, exclude the last 15 m and use a target 1 m above sampled ground. Use 5 m steps locally and 25 m steps for the Santa Catalina line, sampling MDT05 where covered and MDT25 beyond the detail extent. A separate 25 m skyline profile starts 50 m from the shoulder and keeps the maximum elevation angle out to 6.2 km within the raster. The results describe ground visibility at the provisional camera.

## Pinned source inputs

| Source | Bounds west, south, east, north | Dimensions |
| --- | --- | --- |
| IGN MDT05 detailed elevation | `366420, 4787800, 371160, 4793445` in EPSG:25830 | 948 × 1129 at 5 m |
| IGN MDT25 regional elevation | `362275, 4783700, 375525, 4797100` in EPSG:25830 | 530 × 536 at 25 m |
| PNOA Deva skyline | `−4.695, 43.196, −4.535, 43.314` in CRS84 | 4096 × 4096 RGB |
| PNOA Peñarruscos near | `−4.6225, 43.252, −4.6087, 43.2606` in CRS84 | 4096 × 4096 RGB |

The four raw files are under ignored `Assets/Geography/Penarruscos/`. The manifest records the exact GET requests, file sizes, SHA-256 hashes, dimensions and credits. All 39,952 samples from an independent smaller MDT05 request match the production grid. Nine PNOA mosaic queries per image returned September 2023 at 0.25 m across the near image, and September 2023 at 0.25 m and August 2023 at 0.15 m across the regional image. The near output pixel spacing is about 0.274 × 0.233 m, with the footprint taken from the WMS request. [Queries and file hashes](penarruscos-geography.json) · [IGN elevation service](https://datos.gob.es/es/catalogo/e0dat0002-wcs-de-modelos-digitales-del-terreno-de-espana1) · [PNOA web services](https://pnoa.ign.es/pnoa-imagen/visualizadores-y-servicios-web)

The official grid puts the site in MTN25 `0056-2` (Panes). The provisional 0.5 m index tile `MDT50CM-ETRS89-H30-0056-6-4-COB3-V1.tif` covers the complete near orthophoto and both upper comparison points. Its footprint is verified from the official auxiliary index. The 0.5 m raster remains unstaged. [IGN Panes sheet](https://www.ign.es/web/catalogo-cartoteca/resources/html/048105.html) · [CNIG 0.5 m catalogue](https://centrodedescargas.cnig.es/CentroDescargas/modelo-digital-terreno-mdt50cm) · [Official tile index](https://centrodedescargas.cnig.es/CentroDescargas/documentos/Informacion_Auxiliar_MDT50cm.zip)

Credit derived work with `Obra derivada de` and `PNOA 2023 CC-BY 4.0 scne.es`, `MDT05-cob1 2008-2015 CC-BY 4.0 scne.es` and `MDT25-cob1 2008-2015 CC-BY 4.0 scne.es`. Retain attribution for the OSM comparison geometry. The route photographs are visual references for independently authored climbing geometry. [IGN licence](https://www.ign.es/resources/licencia/Condiciones_licenciaUso_IGN.pdf) · [SCNE credits](https://www.scne.es/tablaProductos.php) · [OpenStreetMap copyright](https://www.openstreetmap.org/copyright)

## Terrain and fitted features

Run `.venv-geography/bin/python Scripts/prepare_penarruscos.py` with the pinned
files to regenerate the 769 × 692 mesh and verification report under
`Saved/Geography/Penarruscos/`. The grid reaches 0.95 m spacing around the toe,
overhang, traverse and upper shoulder. Heights across 2,158 samples in the
climbing corridor differ from the reprojected 5 m source by at most 7.3 cm.
All six reference nodes reproduce the source within 0.32 mm.

A candidate lookout 2.5 m east and 0.5 m south of the provisional shoulder
clears the river bend, village, El Milar and Santa Catalina sightlines by at
least 0.369 m in the initial ground-only model. The production 936 × 996 grid
adds exact paired river-bank conformance. The cliff, village, woodland and river
are fitted to its rendered triangles. [Paired Deva terrain and channel](penarruscos-deva.json) · [Playable line](penarruscos-playable.md)
