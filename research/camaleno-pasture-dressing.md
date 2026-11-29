# Camaleño roadside pasture crowns

The signed Review 30 vista shows an isolated dark green patch on the open slope west of the paved bend. The registered 2023 orthophoto resolves an individual crown there, centred around section `(−55.03, −63.53)` m east and south. Four nearby 2.5 m IGN vegetation cells report 5, 5, 6 and 6 m above ground. The nearest installed woodland crown enclosure was about 42 m from that centre. The fitted 5.14 m tree restores the volume seen in the source. [Pinned 2023 PNOA near image](geography-near.json) · [IGN height product](https://pnoa.ign.es/pnoa-lidar/modelo-digital-de-superficie-normalizado)

Five smaller, separately traced crowns have visibly green foliage and distinct outlines in the same image. Their modeled heights range from 0.68 to 0.91 m. All six use the existing CC0 broadleaf scan, with each stem planted into the rendered terrain. The instances preserve the ground shadows already visible in the aerial image. The crowns depict approximate shape and species. [Poly Haven scan](https://polyhaven.com/a/tree_small_02)

The signed fixed-camera receipt supplies 78° horizontal field of view, `−110°` yaw and `13°` pitch. The fitted bounds project to an estimated 6,308 visible pixels at ranges of 82–116 m. Of these, 5,588 pixels come from the main crown. Leaf gaps and native rendering affect final coverage. The fitted bounds clear the paved edge by at least 2.31 m, the reconstructed field boundary by 16.79 m, and previously placed crowns by 39.78 m. The build groups the six visual-only instances in `CamalenoPastureDressing` for a fixed-camera comparison. [Terrain source](geography-mdt05.json) · [Field boundary source](camaleno-field-boundary.md)

The local IGN crop is cached as `Assets/Geography/DEM/camaleno-pasture-mdsnv.tif`. The 36 × 48 tile uses EPSG:3042 and has 3,918 bytes. SHA-256 is `ee503efb2ab43ed04c56c3f37aa2b586bea66ce3bb0f36786a05d69e09994943`. The existing credit `Obra derivada de MDSNV 2008-2015 CC-BY 4.0 scne.es` applies. [Exact WCS request](https://wcs-mds.idee.es/mds?SERVICE=WCS&VERSION=2.0.1&REQUEST=GetCoverage&COVERAGEID=mdsn_v025&SUBSET=x%28360690%2C360780%29&SUBSET=y%284777640%2C4777760%29&FORMAT=image%2Ftiff) · [Official credit table](https://www.scne.es/tablaProductos.php)

The terrain material reuses the existing Forest Ground scan for fine grass and
soil detail inside the photographed pasture. `-VFAutoPlay=ascent -VFPastureCompare`
captures the finish and crowns independently at the same 1920 × 1080 camera pose.
The finish changes the sampled pasture by 12.3 levels per channel at the 90th
percentile on an 8-bit scale. The control region outside the pasture changes by
1.3 levels. The native replay completed Camaleño with five transfers and no falls.
[Current game view](../README.md#screenshots)
