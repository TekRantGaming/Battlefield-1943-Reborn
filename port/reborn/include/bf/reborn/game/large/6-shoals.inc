R"places(
# What breaks up the water between the islands. One idea: stepping stones. Each crossing has ONE low sandbar half way, a rest for a swimmer (no boats
# start there: they belong to the islands with a flag); a few rock stacks are cover on the way; the freighter that broke in two in the middle basin
# is what everyone steers by. Lanes of 40 m or more round each, buoys in pairs show the five gates. Nothing in the empty south east.
# Each bar has a sign of its own: Halfway Bar is a hook with palms, Strait Bar a heap of rock, West Bar bald sand with one tall palm.
# Nearer than 60 m to a large island no shoal is laid (its sea floor stays as it is): keep each raise, radius and blend, clear of that line or it ends in a wall.
# HALFWAY BAR, Iwo Jima to Middle Island: a thin hook of palms, open to Middle Island, the back towards Iwo Jima.
raise -160 -260 4 1.1 22
raise -159 -273 5 1.4 24
raise -154 -286 5 1.4 24
raise -143 -296 4 1.1 22
raise -131 -297 3 0.8 20
raise -152 -280 17 -1.2 20
# the landing beach inside the hook: a low foot and an even slope, else it is so steep that rock shows through the sand
raise -145 -275 4 -0.3 10
raise -147 -263 3 -0.3 10
raise -155 -251.5 3 -0.4 9
smooth -147 -274 9 6
smooth -150 -262 8 7
smooth -158 -254 6 5
smooth -147 -286 6 4
paint sand -146 -274 5 14 15 4
paint sand -150 -261 5 8 20 3
paint sand -159 -253 6 4 0 3
put palmtree_01 -157 -283 20
put palmtree_03 -153 -288 140
put palmtree_02 -152 -283 255
put palmtreesmall_01 -155.5 -286 75
put mebush_01 -155 -282 10
put mebush_01 -151.5 -286 130
put mebush_01 -157.5 -285.5 220
put palmtree_02 -161 -265 300
put palmtree_03 -158 -262 95
put mebush_01 -160 -262.5 40
put palmtree_01 -141 -296.5 190
put palmtreesmall_01 -138.5 -295.5 330
put mebush_01 -140 -294.5 260
put boulder_13 -146 -292 35 -0.15
put boulder_13 -134 -296.5 110 -0.1
put boulder_02 -159 -273.5 169 -0.7
put boulder_11 -161.5 -269.5 60 -0.05
put palm_plant -154 -279.5 200
put rowing_boat_t01v01 -152.7 -273.7 320 -0.5 lean
way -161 -255 -165 -265 -164.5 -280 -160.5 -290 -149 -299 -139 -300.5 2
# The Broken Tooth off the north end of Middle Island: one tall tooth and a low ridge behind it, cover for boats on the way to the strait.
raise -88 -372 14 -1.6 32
raise -80.3 -376.8 2.6 -0.6 9
raise -84.4 -368 2.6 -0.6 9
put boulder_10 -87.9 -374.3 55 -0.9
put boulder_10 -83.8 -371.4 155 -1.9
put boulder_10 -84.4 -368 120 -0.58
put boulder_10 -82.5 -359.5 240 -2.03
put boulder_10 -90.5 -383 350 -2.08
# STRAIT BAR, Middle Island to Guadalcanal: the rest on the longest crossing, a heap of rock with a strip of sand round it and a few palms in its lee.
raise 154 -233 6 1.0 28
raise 160 -216 8 1.4 28
raise 157 -199 5 0.9 28
raise 159 -216 17 -1.2 22
raise 160 -252 8 -1.6 34
put boulder_10 155.5 -228 60 -1.85
put boulder_10 160 -224.5 200 -3.28
put boulder_10 164.5 -216 330 -4.08
put boulder_10 160 -214 145 -3.4
put boulder_10 158 -201 20 -3.88
put palmtree_02 159.5 -209 200
put palmtree_01 162.5 -208 15
put palmtreesmall_01 160.5 -206 310
put mebush_01 158.2 -207.4 170
put mebush_01 154 -223 50
put mebush_01 163.5 -221.2 260
put palm_plant 160 -206.5 285
put palmtreesmall_01 152.5 -235 30
put mebush_01 154 -234 90
put boulder_12 166.5 -211 250 -0.15
put boulder_10 161 -250 70 -0.88
put boulder_10 154 -257 195 -1.88
way 154 -240 149.5 -232 149.5 -215 151.5 -206 152 -196 2
# THE WRECK, centre of the middle basin: a freighter broken in two. Its bow sits on a bar, its stern has swung away in the water and leaves 12 m
# of open water between the torn ends for a swimmer; the bar behind the hull can be reached from the north, the east and through that gap.
raise 140 -54 8 1.3 38
raise 155 -39 7 1.1 38
raise 126 -34 12 -0.5 40
raise 110 15 24 -4.8 40
# low humps that break the straight edge of the shoal
raise 168 -61 3 -1.6 13
raise 157 -71 2 -2.2 12
scene 502.52 -321.76 3 110 15 25
scene 524.06 -359.5 3 126 -33.5 0
put palmtree_02 144 -57 160
put palmtree_01 138 -59 20
put palmtreesmall_01 142 -60.5 280
put mebush_01 141 -57.5 60
put mebush_01 145 -59.5 190
put palmtree_03 155 -39 45
put palmtree_01 158 -36 230
put mebush_01 156.5 -37.5 120
put boulder_10 149.5 -50 75 -3.67
put boulder_02 160 -45 210 -0.68
# her cargo, thrown out on the lee side of the hull
put box_medium 141.6 -41.2 15
put box_medium 142.6 -41.7 22
put box_medium_dark_e 141.8 -42.3 40
put pallet_t01v01_br_dy 143.2 -43.2 25 0.08
put oildrumempty_t01v01_br_dy 143.6 -41.2 0
put pileplanks_t03v01_br 144.6 -38.6 110
put oildrumempty_t01v01_br_dy 144.3 -41.8 40
put boulder_13 133 -56 65 -0.1
put boulder_11 162.5 -41 10 -0.05
way 135 -51 141 -48 150 -42 152 -33 2
# The Sisters between the wreck and the rock of Guadalcanal: two tall stones leaning on each other and two low ones apart, the last cover before the beach.
raise 156 -122 13 -1.6 32
# a foot of sand for the tallest, it stood on its narrow end
raise 152.5 -124.5 2.6 -0.6 9
put boulder_10 152.5 -124.5 310 -1.35
put boulder_10 156.5 -121.5 95 -1.5
put boulder_10 169.5 -114 20 -1.95
put boulder_10 147 -115.5 200 -3.02
# THE LOST PIER, Wake Island to Lighthouse Rock: a small landing place, its pier with one bay missing (a jump).
raise 178 132 8 1.4 32
raise 191 143 6 1.1 32
raise 183 137 17 -1.2 22
raise 172 108 9 -3 26
# low humps that break the straight edges of the shoal
raise 203 127 3 -1.5 14
raise 196 110 2 -2.2 12
raise 160 150 3 -1.6 14
put jettysmall_3 174.2 117.9 195 -2.39
put jettysmall_2 174.11 117.56 195 -2.17
put jettysmall_1 173.5 115.29 195 -1.46
put palmtree_01 179 137.5 70
put palmtree_02 183 139 190
put palmtree_03 176 135 310
put palmtreesmall_01 181 141 20
put mebush_01 177.5 139 110
put mebush_01 184.5 137 240
put palmtree_03 191 144 150
put mebush_01 189 144.5 15
put box_medium 180.5 127.5 20
put box_medium_dark_e 181.4 127.95 35
put oildrumempty_t01v01_br_dy 179.9 126.8 0
put boulder_02 171.5 130 40 -0.7
put boulder_10 188 131.5 115 -3.88
put boulder_11 195 139 300 -0.05
put boulder_11 172.5 136 120 -0.05
way 177 124.5 177.3 129 182.5 133 184.8 137.5 186.5 141 186 147.5 2
# WEST BAR, Iwo Jima to Wake Island: bald sand, long and low across the crossing; one tall palm with a young one at its foot.
raise -358 -137 6 1.0 36
raise -341 -131 8 1.4 36
raise -325 -132 5 0.9 36
raise -341 -132 19 -1.2 42
# level sand under the big stone, it lay across the edge of the hump
raise -330.5 -131.5 4 1.4 14
smooth -342 -143 9 10
smooth -334 -141 6 8
put palmtree_03 -341 -130 80
put palmtreesmall_01 -343 -128.5 145
put mebush_01 -340 -128.5 20
put mebush_01 -342.5 -131 265
put boulder_02 -330.5 -131.5 265 -0.7
put boulder_10 -353 -133 25 -4.27
put boulder_11 -349 -131 240 -0.25
put rowing_boat_t01v01 -336 -125 200 -0.45 lean
put pileplanks_t01v01_br -336.4 -126.2 200
put pileplanks_t01v01_br -336.5 -126.6 204
way -365 -133 -360 -125.5 -345 -122 -333 -119.5 -322 -128 2
# Rock stack north of Wake Island's west spike: screens the bar and marks the bend to the basin.
raise -248 -166 13 -1.6 28
put boulder_10 -248.0 -166.0 310 -0.9
put boulder_10 -251.8 -162.8 50 -1.9
put boulder_10 -240 -170.5 140 -0.48
put boulder_10 -236 -174.5 30 -2.51
# The Sentry, Iwo Jima to the west island: breaks the long view down the strait between Iwo Jima and Wake Island.
raise -422 -96 13 -1.6 26
raise -419.9 -84 2.6 -0.6 9
put boulder_10 -422.0 -96.0 140 -0.9
put boulder_10 -418.8 -99.8 240 -1.9
put boulder_10 -413.5 -104 0 -1
put boulder_10 -437 -89 310 -1.55
# the shelf under the stranded freighter's stern (Salvage Camp) ended in a cut edge: its foot runs out softly into the deep
raise 206 -661 5 -4.6 18
smooth 206 -658 14 8
# Buoys, always two and two: a boat that goes between them meets no rock and no sand.
# between Halfway Bar and the Broken Tooth
put buoylarge_t01v01_static -128 -322 75 -2.8 sea
put buoylarge_t01v01_static -101 -352 200 -2.8 sea
# between Middle Island and the west spike of Wake Island, across the channel
put buoylarge_t01v01_static -99 -100 10 -2.8 sea
put buoylarge_t01v01_static -136 -64 232 -2.8 sea
# between Strait Bar and the Sisters
put buoylarge_t01v01_static 163 -176 60 -2.8 sea
put buoylarge_t01v01_static 163 -142 330 -2.8 sea
# between Middle Island and the bow of the freighter
put buoylarge_t01v01_static 82 -84 130 -2.8 sea
put buoylarge_t01v01_static 114 -57 15 -2.8 sea
# between the freighter's stern and the lost pier
put buoylarge_t01v01_static 117 55 95 -2.8 sea
put buoylarge_t01v01_static 124 90 280 -2.8 sea
)places"
