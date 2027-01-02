R"places(
# Rush on Guadalcanal. History: August 1942, US Marines come ashore and take the island from its Japanese garrison. Here they hold
# the airfield in the north west already and fight their way to the Japanese one at the other end.
#
# Where the stations stand and where both sides start was marked by TekRantGaming in the game on 1 January 2027 (docs/r2d/rush.md, "The
# placing tool"): four bases, and a fifth that was dropped. The first place of each side is the mark itself, the others lie around it. Nothing is put on the island.

# ---- 1: the two watch huts on the hills over the US airfield, a station in each. The US starts at the airfield, Japan at the beach house in
# the south.
base "Watchtowers"
a -309.81 197.42 -118.92 91
b -302.86 200.51 -52.80 91
odds 0
attack -342.8 181.70 -219.0 18
attack -336.0 181.75 -216.2 18
attack -340.8 181.76 -227.7 18
attack -350.6 181.86 -224.7 18
attack -331.4 181.75 -221.9 18
attack -340.2 181.73 -231.8 18
attack -345.4 181.73 -204.0 18
attack -358.3 181.86 -218.8 18
attack -333.3 181.75 -205.9 18
attack -326.7 181.75 -226.4 18
attack -357.8 181.76 -209.5 18
defend -300.0 175.15 51.9 199
defend -293.3 176.05 53.6 199
defend -294.9 176.31 47.2 199
defend -299.0 175.96 43.7 199
defend -305.5 174.81 41.9 199
defend -291.7 176.05 58.0 199
defend -295.9 174.85 63.7 199
defend -305.2 175.16 38.2 199
defend -299.2 176.36 39.4 199
defend -300.2 176.56 35.9 199
defend -295.8 174.15 73.3 199
defend -299.9 177.01 30.9 199
own 383b9c06 attack
own 91e650ba attack
own 207e0b53 attack
zone attack -420 0 -428 -60 -415 -130 -448 -215 -428 -285 -375 -350 -325 -405 -240 -440 -150 -405 -128 -335 -135 -250 -150 -190 -185 -140 -215 -90 -230 -40 -245 -12 -300 -6 -370 -2
zone defend -405 -130 -360 -150 -290 -152 -230 -140 -170 -100 -100 -84 -50 -84 24 -64 100 -54 158 -26 184 40 176 90 150 130 110 160 40 186 -40 196 -130 210 -210 190 -270 160 -330 100 -375 50 -400 -20

# ---- 2: the Ridge. A stands in the bunker on the hill, B in the foot of the watchtower on the ridge behind it. The US starts on the road under the first hills, Japan
# in the village.
base "Ridge"
retreat 37
a -136.71 201.61 -32.83 268
b -90.88 204.27 58.36 185
odds 0.15
attack -254.4 186.68 -121.5 55
attack -251.0 186.70 -125.1 55
attack -258.2 187.55 -121.8 55
attack -254.1 186.60 -115.2 55
attack -256.9 187.46 -127.3 55
attack -247.7 185.65 -118.8 55
attack -251.2 186.10 -113.5 55
attack -259.8 187.85 -115.5 55
attack -253.2 187.71 -129.8 55
attack -246.3 187.01 -127.6 55
attack -262.1 188.25 -118.6 55
attack -262.3 188.20 -126.7 55
defend 39.3 183.44 56.5 296
defend 39.9 183.52 52.0 296
defend 44.1 183.48 57.4 296
defend 43.5 183.51 50.3 296
defend 44.1 183.68 62.0 296
defend 36.7 183.51 49.3 296
defend 47.3 183.68 56.8 296
defend 35.7 183.48 64.7 296
defend 30.7 183.53 59.7 296
defend 30.3 183.58 53.0 296
defend 37.7 183.51 46.2 296
defend 50.2 183.45 54.8 296
own 383b9c06 attack
ride tank attack -237.7 184.45 -112.6 60
ride jeep defend 78.5 180.32 76.5 240
zone attack -420 0 -428 -60 -415 -130 -448 -215 -428 -285 -375 -350 -325 -405 -240 -440 -150 -405 -128 -335 -135 -250 -125 -190 -90 -142 -52 -100 -30 -66 -40 -20 -48 20 -52 50 -58 90 -90 120 -130 160 -130 210 -200 216 -262 196 -330 134 -385 52
zone defend -200 -60 -170 -75 -100 -84 -50 -84 24 -64 100 -54 158 -26 184 40 190 110 180 160 130 206 60 230 -60 234 -130 224 -200 206 -240 180 -250 120 -232 66 -205 0

# ---- 3: the Radio Bunker. A stands in the sandbags at the bunker on the east shore, B in the watch hut on the hill over it. The US starts at the village, Japan on the road before
# its airfield.
base "Radio Bunker"
retreat 73
a 107.91 181.43 138.00 308
b 95.45 203.72 200.87 303
odds 0.15
attack 6.8 184.55 75.3 36
attack 9.1 184.84 78.8 36
attack 9.0 184.35 68.8 36
attack 12.3 183.85 67.5 36
attack 6.3 185.39 85.5 36
attack -2.1 184.75 67.2 36
attack 19.7 184.34 82.4 36
attack 0.7 186.54 84.8 36
attack 15.8 184.84 87.6 36
attack 3.2 184.15 60.4 36
attack -3.2 186.69 81.9 36
attack 16.3 183.65 64.2 36
defend 140.8 190.83 299.8 181
defend 143.0 190.68 303.6 181
defend 145.2 191.18 298.8 181
defend 136.2 191.23 298.6 181
defend 135.7 191.23 294.0 181
defend 146.2 191.08 293.7 181
defend 139.9 190.43 307.7 181
defend 141.2 190.73 290.8 181
defend 136.0 190.63 307.7 181
defend 145.5 191.06 311.7 181
defend 141.9 190.36 313.9 181
defend 134.7 190.51 313.2 181
own 383b9c06 attack
ride tank attack 18 184.76 98 45
ride jeep attack -2 185.28 74 65
ride jeep defend 137.5 183.50 215.5 0
own 54780ecd defend
zone attack -420 0 -428 -60 -415 -130 -448 -215 -428 -285 -375 -350 -325 -405 -240 -440 -150 -405 -128 -335 -135 -250 -125 -190 -90 -142 -52 -100 24 -64 100 -54 158 -26 184 40 180 100 160 170 135 215 110 245 60 252 0 246 -60 240 -110 236 -200 216 -262 196 -330 134 -385 52
zone defend 50 104 104 90 160 90 196 120 236 196 290 270 322 350 322 430 290 480 240 500 160 478 90 450 30 400 -20 340 -60 290 -20 200 30 150

# ---- 4: the Axis Base, the last stand. A stands in the sandbag post on the hill before the base, B in the sandbags at the radar bunker over the hangar. The US starts at
# the Radio Bunker, Japan on the runway by the factory.
base "Axis Base"
retreat 36
a 162.38 193.73 298.23 1
b 147.75 202.70 355.06 44
odds 0.45
attack 73.6 203.43 210.5 49
attack 70.6 202.82 208.3 49
attack 77.8 203.20 208.9 49
attack 69.3 203.07 211.4 49
attack 74.3 203.10 205.9 49
attack 72.8 203.47 216.3 49
attack 81.3 203.15 210.5 49
attack 66.5 203.42 217.1 49
attack 83.4 203.40 213.8 49
attack 69.3 201.82 204.0 49
attack 84.5 203.10 210.3 49
attack 75.7 203.05 221.7 49
defend 201.6 190.07 435.4 237
defend 199.2 190.12 432.0 237
defend 206.8 190.35 435.2 237
defend 201.5 190.02 442.9 237
defend 204.0 190.10 428.1 237
defend 201.5 190.11 425.9 237
defend 191.7 190.07 436.0 237
defend 209.6 190.35 430.4 237
defend 218.5 190.02 441.6 237
defend 215.4 189.97 449.4 237
defend 216.4 184.75 422.1 237
defend 222.4 183.10 424.2 237
own 383b9c06 attack
ride tank attack 123.3 183.60 192.8 30
own 9e0da6b9 defend
own 02035d6b defend
zone attack -420 0 -428 -60 -415 -130 -448 -215 -428 -285 -375 -350 -325 -405 -240 -440 -150 -405 -128 -335 -135 -250 -125 -190 -90 -142 -52 -100 24 -64 100 -54 158 -26 184 50 196 120 236 196 284 280 292 330 285 385 250 392 200 392 160 392 120 400 100 420 60 410 20 385 -20 350 -60 290 -110 236 -200 216 -262 196 -330 134 -385 52
zone defend 0 300 40 280 80 262 130 262 205 262 260 270 308 330 326 380 322 450 296 500 250 524 190 500 130 470 70 440 24 400 0 350

)places"
