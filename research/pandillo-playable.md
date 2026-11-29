# Playable Pandillo section

Vega de Pas records 195 m of equipped route and 140 m of gain, built by Monte Zalama. The opening notice specifies a 10 mm safety cable and 16 mm rungs. Cantabria Activa describes Pandillo as K2–K3. [Municipal opening notice](https://vegadepas.com/vega-de-pas-ya-tiene-en-marcha-via-ferrata/) · [Cantabria Activa route description](https://www.cantabriactiva.com/actividades-multiaventura/vias-ferratas-en-cantabria/ferrata-familiar-pandillo)

Two outings document the transition from the first wall to a cable-protected traverse, a steeper second wall, and the descent over steep ground toward the return path. Their photo sequences informed the change in wall angle, the shelf and the turn at the crest. The Aguasal waterfall belongs to the wider landscape. [Scully Mountains outing and photos](https://es.wikiloc.com/rutas-via-ferrata/via-ferrata-pandillo-cascada-de-aguasal-99834998) · [Pandillo and Aguasal outing and photos](https://es.wikiloc.com/rutas-via-ferrata/ferrata-de-pandillo-y-cascada-de-aguasal-o-churron-de-agualto-130621833)

## Game layout

The game compresses the equipped line to 31.45 m, with an 18.19 m rise from the first hold to the highest. The route sits on a hillside that rises to the north in the local IGN terrain frame. A 5 m elevation grid gives the hillside shape and an approximately 61° slope across the lower band. The close cliff, exact hand and foot placements, and cable anchors are authored at climbing scale. The mesh, placements and collision queries share the same face geometry. [Terrain fit and elevations](pandillo-preview.md#native-5-m-source-corners-for-cliff-fitting) · [Authored layout](../Source/ViaFerrata/Public/FerrataPandilloLayout.h)

| Section | Hold indices | Length | Movement |
| --- | --- | --- | --- |
| Lower wall | 0–12 | 8.72 m | An inward-leaning pitch with a staggered single line of steel. |
| Linking shelf | 12–21 | 6.41 m | Cross west along the cable through mostly natural placements. |
| Upper wall | 21–33 | 10.00 m | Climb a shallow overhang with longer reaches and breaks in the steel. |
| Crest | 33–35 | 1.38 m | Step west around the shoulder. |
| Descent | 35–41 | 4.94 m | Follow the cable down rock placements on the shoulder. |

There are 24 staples and 18 natural grip positions. Consecutive staples in the steel groups are 68–92 cm apart along the fitted face. The longest move is 97 cm on the descent. Twelve anchors keep a continuous cable across the traverse and descent. Wet holds and a deliberately loose staple are game conditions.

The wall combines Poly Haven's Rock Boulder Dry and Forest Ground 01 scans at
a 1.75 m repeat. The material projects them in world space from three
directions, keeping the stone grain at the same scale across the steep face,
shelf and return. Authored surface paint marks where turf gathers, and rain
darkens the stone and increases its sheen. [Scan attribution](assets.json)
Diffuse sky light reveals more of the woodland on the shaded bank, where the
intervening ridges block direct sun.

## Placement checks

The portable C++ simulation completed the route with both clips attached at the finish in calm, wind, rockfall, insects, wet and tremor runs. Sampling the fitted cable gave a minimum clearance of 27.8 cm from the mesh and 14.7 cm from exposed staple steel. Both grips are visible from the authored stance at each position in straight-line mesh checks. These checks cover the layout and simulation. The macOS replay covers in-engine clipping and camera behavior.
