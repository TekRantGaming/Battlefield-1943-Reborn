R"places(
# Gilbert Islands, the sea map of Rush: what it has beyond our five small islands. The islands themselves are the files
# of Large Conquest (game/large), each moved as a whole; which one lies where is said in large_layout.h, make_gilbert.
# The words are those of docs/r2d/large-map.md. All places here are the sea map's own.

# The deploy screen's map, and what the level itself looks at.
view -56 -65 5200
eye -330 95 -430 -40 0 -20

# The carriers: one a side, the American in the west, the Japanese in the east.
carrier us 0 -790 150 90
carrier japan 0 760 -170 270

# THE REEF, where the first landing starts: a hook of sand west of the Listening Post, its bay open to it, its back to the American carrier.
# The sand goes on under water as a wide shoal, as it does round the other islands. At its two ends rocks lie in the surf.
raise -602 118 42 -10 64
raise -596 111 28 -3.2 24
raise -609 125 26 -3.4 26
raise -604 118 20 -1.2 14
raise -606 118 8 2.0 14
raise -604 108 7.5 1.9 14
raise -604 128 7.5 1.9 14
raise -598 99 6 1.6 13
raise -598 136.5 6 1.5 13
raise -589.5 94 4.5 1.1 12
raise -589.5 142 4 0.9 12
raise -581 92.5 3 0.5 10
raise -578 149 3 0.3 9
smooth -601 118 16 5
put boulder_11 -584.5 88.6 70 -0.35 lean
put boulder_13 -587.4 89.6 15 -0.3 lean
put boulder_10 -577 86.5 124 -3.7
put boulder_13 -584 146.4 100 -0.35 lean
put boulder_10 -573.5 154 60 -3.8
put boulder_10 -620.5 109 200 -3.7
put boulder_11 -618.5 113.5 20 -0.3 lean
put palmtree_01 -611 112 20
put palmtree_03 -612 116.5 140
put palmtree_02 -611 123.5 255
put palmtreesmall_01 -610 108.5 75
put mebush_01 -610 114 10
put mebush_01 -611.5 119.5 130
put mebush_01 -609.5 126.5 220
put palmtree_02 -603 98 300
put palmtree_01 -597 94.5 60
put palmtreesmall_01 -599.5 95.5 170
put mebush_01 -604.5 100.5 40
put mebush_01 -594 95.8 200
put palmtree_01 -603.5 139 190
put palmtree_03 -596.5 140.5 20
put mebush_01 -600.5 140.8 260
put mebush_01 -605.8 135.5 330
# the load that is still to go aboard, by the way from the camp to the boats
put box_medium -593 113.5 12 -0.08
put box_medium -592.6 112.5 40 -0.08
put box_medium -592.9 113.1 25 0.72
put box_medium -592 126 80 -0.08
put oildrumempty_t01v01_br_dy -591.2 126.7 0 -0.06

# THE STRAIT at the bridge. The ford is a hand higher than in Large Conquest: bots walk through 0.9 m of water and swim through more, and a landing
# boat needs 0.85 m. The corner between the ramp and the rocks under the terrace is filled up: whoever came ashore there could not get out of it.
flat 112.1 -215 4.2 25.5 109 -0.87 3
raise 151 -200 1.6 3.4 2.6
# the cove north of the ramp, where the ford comes out: a level place for what was brought ashore there, station A among it
flat 152.8 -229.9 2.7 5.2 72 0.55 2.2
# rocks where the cliff under the terrace ends: the shore between it and the dock is too narrow for two boats, their crews got wedged there. Boats
# land on the open beach on the other side of the dock, before the boat house, where station B is.
put boulder_10 153 -185 35 -3.6
put boulder_10 152.5 -178.5 160 -3.9
put boulder_13 149.5 -174 80 -0.3 lean

# Two things of the islands that lay across the way here. At the Lighthouse Rock a gate in the fence between the two stations: everybody who ran from
# one to the other had to jump it. At the Salvage Camp the rowing boat before the boat house: it lies at the water's edge, the way beside the house is free.
without 312.82 -50.67 0.3 fencecattle_00deg
without -109.5 124.2 0.6 rowing_boat_t01v01
put rowing_boat_t01v01 -109 129.6 80 -0.4 lean

# Two stations stand where grass grows: whoever set up a post there has trodden it down.
paint dirt -31 -83 2.5 2.5 230 1
paint dirt 317 -72 2.5 2.5 200 1

# BUOYS, always two and two, 39 to 47 m apart: a boat that goes between them has at least 4 m of water. One gate stands before the first
# beach, one or two in each strait beside the way of the landing boats, and one in the bay south of the bridge.
put buoylarge_t01v01_static -540 96 70 -2.8 sea
put buoylarge_t01v01_static -546 140 215 -2.8 sea
put buoylarge_t01v01_static -275 72 130 -2.8 sea
put buoylarge_t01v01_static -243 38 285 -2.8 sea
put buoylarge_t01v01_static -288 212 20 -2.8 sea
put buoylarge_t01v01_static -246 226 165 -2.8 sea
put buoylarge_t01v01_static -152 -6 95 -2.8 sea
put buoylarge_t01v01_static -122 -40 250 -2.8 sea
put buoylarge_t01v01_static -54 66 310 -2.8 sea
put buoylarge_t01v01_static -30 34 55 -2.8 sea
put buoylarge_t01v01_static 122 -104 180 -2.8 sea
put buoylarge_t01v01_static 163 -98 335 -2.8 sea
put buoylarge_t01v01_static 212 -108 80 -2.8 sea
put buoylarge_t01v01_static 238 -78 225 -2.8 sea
put buoylarge_t01v01_static 300 -142 145 -2.8 sea
put buoylarge_t01v01_static 338 -152 300 -2.8 sea
put buoylarge_t01v01_static 300 40 40 -2.8 sea
put buoylarge_t01v01_static 330 72 190 -2.8 sea
)places"
