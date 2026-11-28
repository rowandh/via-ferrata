# Camaleño hardware references

## Staples

The operator’s close-up shows a raised diagonal pattern on the steel at the lower left. A first-hand route photograph shows that pattern continuing around the curved returns of a rounded U-shaped staple. These photographs establish the profile and visible texture. [Picos Xtreme route](https://picosxtreme.com/actividades/via-ferrata-camaleno/) · [Operator photograph](https://picosxtreme.com/wp-content/uploads/2024/02/actividad-via-ferrata-camaleno.jpg) · [Deandar route account](https://deandar.com/en/ferratas/via-ferrata-camaleno-llanos) · [Deandar photograph](https://deandar.com/jpg/ferratas/camaleno-llanos/9.jpg)

Raumer documents comparable bent ribbed staples in 200, 300 and 400 mm widths. Its 300 mm example is marked 16 mm nominal diameter and 18 mm at the ribs. The manufacturer reference informs the shallow relief and rounded bends. Camaleño’s supplier and individual staple dimensions remain unverified. [Raumer model catalogue](https://www.raumerclimbing.com/en/products/vie-ferrate/stemples-and-handrails/) · [Raumer 324 photograph](https://www.raumerclimbing.com/wf/upl/065/324_gradino_per_via_ferrata_raumer_270x300_d.16_m.jpg)

The mesh uses raised diagonals with short flat crests and rounded flanks. The ribs repeat every 1.2 cm and the bar diameter ranges from 18 mm at the root to 20 mm at the crest. Twenty-one bars have a 32 cm straight grip. One narrows to 28 cm where the wall breaks. The wrists follow the yaw of each bar. Each steel placement has one staple, including the loose one, and the rock and missing placements stay clear of steel.

The game’s 22 bars project 12.5–21.6 cm at the sampled points across the visible scan. Each leg is fitted independently, and its tip extends at least 7.4 cm beyond the sampled Raw and High surfaces. The game checks both legs against the collision mesh before applying the fit. These dimensions match the game’s quarry scan. The installed dimensions at Camaleño remain unverified. [Placement data](../Content/Geography/camaleno_hardware.json) · [Quarry source](cliff.json)

## Wire rope and clips

The game uses a 12 mm galvanized wire rope profile based on a right-hand 7×7 product sold for via ferrata systems. Six modeled strands wind around the core. The finer wires are visible in the strand normals at close range. The 8.4 cm outer lay pitch is an art choice. The rope construction installed at Camaleño remains unverified. [Raumer 12 mm galvanized rope](https://www.raumerclimbing.com/en/products/vie-ferrate/wire-ropes/galvanized-cable-3/)

The rendered rope and clip constraint share the same centerline and radius. A slack clip migrates toward the lowest point its lanyard can reach. Under load it rotates toward the harness while staying around the cable. The solver keeps the clips ordered on each span and eases rotation near vertical cable.

During a transfer, the glove turns the clip so the wire can pass through the hinged gate. The nose, gate and sleeve use the same dimensions for the rendered clip and the clearance check. The game checks the centerline pieces near the seating point before it changes the protection state. On release, the free hook starts its swing from the position where the glove lets go. The native `transfer` replay measures the crossing against the rendered metal and checks falls on either side of gate closure.

Seven anchors fit the rock independently of the staples. The six wire spans clear the visible and collision cliff meshes, including at the traverse entrance and upper stop. The simulation uses each fitted cable anchor height when determining how far a protected fall travels.
