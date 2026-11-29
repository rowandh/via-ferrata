# Camaleño distant ridge

The northern ridge uses first-coverage IGN MDT05 ground elevations where the long Camaleño vista previously used regional Copernicus GLO-30 surface heights. The 651 × 612 WCS tile has 5 m spacing in EPSG:25830 and 798,096 bytes. Its SHA-256 is `47314f5892659bc4763e321770b42ddccef8fea3f40da262fef193d1e75fd964`. The near control used 12,388 archived terrain rays and agreed with the previous IGN source to 0.28 m at the 90th percentile. The regional control used 911 rays and agreed with GLO-30 to 1.65 m at the same percentile. [Pinned ridge GeoTIFF request](https://servicios.idee.es/wcs-inspire/mdt?SERVICE=WCS&VERSION=2.0.1&REQUEST=GetCoverage&COVERAGEID=Elevacion25830_5&SUBSET=x%28358080%2C361335%29&SUBSET=y%284780670%2C4783730%29&FORMAT=image%2Ftiff) · [Near IGN source and credits](geography-mdt05.json)

The patch covers inclusive columns 108–451 and rows 101–199 of the base terrain. This is the largest rectangle by physical area on complete base cell boundaries supported by the source tile's bilinear pixel centres. It covers 3.18 × 2.94 km. Its closest edge is 3.097 km north of the route, beyond the fitted woodland. The file holds absolute orthometric elevations in row-major order, rounded to a millimetre for encoding. Runtime fitting applies a 125 m edge blend. [Pinned base terrain](../Content/Geography/camaleno_terrain.json) · [Production ridge data](../Content/Geography/camaleno_ridge.json)

The subdivision count gives the target spacing for a nominal 30 m cell. Each actual interval uses `max(1, floor(length_m / (30.0 / subdivisions) + 0.5))` equal steps on its geographic axis. The 284 existing 5 m east-west intervals remain at their original spacing.

| Subdivisions | Nominal spacing | Grid | Patch triangles | Skyline error vs continuous IGN, p90 |
| --- | --- | --- | --- | --- |
| 3 | 10 m | 462 × 295 | 270,440 | 0.41 px |
| 6 | 5 m | 639 × 589 | 748,718 | 0.15 px |

The exact Review 29 row-14 vista placed 508 screen columns on either the previous or revised ridge skyline. The two refinement levels differed by 0.30 px at the 90th percentile and by at least 1 px in one column. A further comparison at 906 archived surface points found a 0.25 px difference at the same percentile. The continuous IGN skyline moved by at least 2 px over 423 columns compared with the previous terrain, with a maximum change of 27.39 px. Production uses three subdivisions. These are geometry projections with a modeled edge blend. Rendered vegetation and materials affect the final frame.

The native `-VFAutoPlay=ascent -VFRidgeBenchmark` replay captures the ridge from
the normal midpoint stance. `-VFBaselineRidge` uses the original terrain at the
same fixed camera. Both runs completed Camaleño with five cable transfers and
no falls. All three near collision probes returned identical heights. The
95th-percentile frame interval over the fixed eight-second window rose from
30.56 ms to 31.30 ms on the review Mac. The ridge capture is in the [README gallery](../README.md#screenshots).

Camaleño uses an aerial perspective distance scale of 2.6 in clear weather,
blending to 1.0 in rain. In a matched clear-day view, the limestone region at a
median distance of 4.49 km gained 11 levels of blue minus red on the 8-bit
display. The nearby pasture and open sky each changed by one level. The fixed
view measured 31.62 and 31.86 ms at the 95th percentile across the two settings.

Save the verified WCS download as `Assets/Geography/DEM/camaleno-distant-ridge-mdt05.tif` and regenerate with `.venv-geography/bin/python Scripts/prepare_camaleno_ridge.py`. The generator checks both source and base terrain hashes before exporting. The production output SHA-256 is `8b00246160c9b41bfb1dc9bb7fef3cbeeffa44981a1c970c9e0ab4519e169039`. The existing credit `Obra derivada de MDT05-cob1 2008-2015 CC-BY 4.0 scne.es` covers this tile. [SCNE attribution table](https://www.scne.es/tablaProductos.php)
