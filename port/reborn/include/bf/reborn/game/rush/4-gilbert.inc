R"places(
# Rush on the Gilbert Islands, the sea map: our five small islands of Large Conquest, nearer to each other. History: November 1943,
# the United States takes the atolls of Tarawa and Makin, one small island after the other. Here it goes from the west to the east:
# the Listening Post, the Salvage Camp, the Middle Island, over the bridge or through the ford to the Supply Depot, and the Lighthouse Rock.
# In these notes west is -x and north is -z. The compass in the game shows both the other way round.
#
# Both carriers lie where the sea's own text has them (rush/4-gilbert-ground.inc), each with its planes and its landing craft, and
# each side can start from its own for the whole round.
kind wall objects/objects/barriersandbag_1/barriersandbag_1
kind bag objects/objects/barriersandbagcorner_1/barriersandbagcorner_1
kind end objects/objects/barriersandbagend/barriersandbagend
kind table objects/objects/gardentable/gardentable
kind pallet objects/street_objects/pallet_t01v01_br_dy/pallet_t01v01_br_dy
kind tire objects/objects/tire/tire
ship -790 0 150 90
ship defend 760 0 -170 270

kind box objects/objects/box_medium/box_medium
kind box2 objects/objects/box_medium/box_medium_dark_e
kind ind_vehicle_shed objects/architecture/industry/ind_vehicle_shed_t01v01/ind_vehicle_shed_t01v01
kind gas objects/objects/gascylinder_large/gascylinder_large
kind drum objects/street_objects/oildrumempty_t01v01_br_dy/oildrumempty_t01v01_br_dy

# ---- 1: the Listening Post. By boat from the reef to the west beach, the north end of the road or the coves in the south west and south.
# A in the crew's house over the west beach, the easy one. B in the radio operator's hut inside the wire of the mast, up on the hill, the
# harder one: the wire has a gap in the west, the north and the east, and the hut is open to the west only. The defenders come from the
# north east, behind the boulder. The attackers' border leaves out their starts, the bay in the east and the cove in the south east.
base "Listening Post"
a -442.6 220.11 105.7 14
b -394 229.87 157.3 270
odds 0.67
attack -601 216.91 106 85
attack -603 216.98 112 85
attack -604 217.00 118 90
attack -603 216.98 124 90
attack -601 216.91 130 90
attack -599 216.98 118 85
attack -602 217.00 116 90
attack -602 217.00 120 90
attack -599 216.97 115 85
attack -599 216.97 121 85
attack -605 217.00 115 90
attack -605 217.00 121 90
defend -362 218.84 115 325
defend -359 218.95 115 320
defend -362 219.33 118 315
defend -359 219.32 118 315
defend -356 219.42 118 315
defend -356 219.15 115 315
defend -365 218.74 112 300
defend -362 218.8 112 310
defend -353 218.3 109 320
defend -362 219.75 121 315
defend -354 217.49 106 325
defend -362 220.40 124 315
ride boat attack -569 215 99 90
ride boat attack -576 215 109 90
ride boat attack -577 215 118.5 90
ride boat attack -576 215 128 90
ride boat attack -572 215 138 90
ride jeep defend -364 216.54 96 300
ride boat defend -318 215 117 75
ride boat defend -320 215 107.5 90
ride boat defend -320 215 98 85
zone attack -960 150 -950 66 -900 4 -810 -30 -690 -26 -570 -6 -500 0 -470 14 -444 40 -424 66 -408 92 -400 114 -406 128 -398 137 -384 141 -376 150 -376 168 -384 190 -376 220 -340 262 -400 292 -540 300 -680 296 -800 330 -900 296 -950 234
zone defend -512 30 -440 -20 -330 -40 -200 -60 -110 -140 -50 -260 0 -340 100 -404 200 -430 330 -426 460 -410 600 -400 740 -390 860 -350 930 -280 950 -190 930 -90 860 -20 740 10 600 30 500 80 420 140 320 190 200 230 60 270 -60 296 -200 290 -340 280 -440 262 -512 220
# field: the empty gun pit over the west beach, open to the sea. The gun is gone, its sandbags are cover for the first wave
put wall -459.5 220.35 107.1 99
put bag -460.6 219.85 104.6 99
put bag -460 220.7 109.8 9
# post A: in the crew's house over the west beach, in the corner of the north room. Nothing added
# end
# post B: in the radio operator's hut inside the wire of the mast. One wall behind the west gap, one between the foot of the mast and the
# hut: it hides who kneels at the station from the north gap and the ridge
put wall -404.6 229.80 158 90
put wall -397.4 229.80 155 180
# end

# ---- 2: the Salvage Camp. From the cape of the Listening Post by boat. A stands in the lower beach house by the loop road: the harder one,
# the defenders start nearer to it. B stands in a workshop for salvaged vehicles on the north hill, behind the flak gun: the easier one. The workshop
# is ours: its wide side is open to the east, to the track; a small door in its back wall looks west, to the gully by which the attackers come up.
# Over water the defenders need longer to fall back: a run to the shore, then a swim or a boat. Their boats lie south of the big wreck, where
# they stand, and the attackers' boats for base 3 north of it, where those start: whoever swims from the wrong side ends at its hull.
base "Salvage Camp"
retreat 45
a -146.88 221.45 145.88 270
b -169.4 225.97 89.4 270
odds 1.25
attack -333 216.30 151 105
attack -337 216.25 151 105
attack -341 216.24 151 105
attack -329 216.28 151 105
attack -325 216.13 151 105
attack -337 216.24 147 100
attack -341 216.27 147 100
attack -329 216.11 147 100
attack -333 216.28 155 100
attack -337 216.27 155 100
attack -341 216.16 155 100
attack -329 216.30 155 100
defend -111 215.70 113 274
defend -106 215.69 120 293
defend -102.5 215.41 121 285
defend -106 215.69 123.5 285
defend -109 215.74 123.5 275
defend -105.5 215.67 116.6 274
defend -118 215.98 123 260
defend -118 215.75 120 262
defend -108 215.70 112.2 274
defend -105 215.79 109 274
defend -105 215.67 112.4 272
defend -102 215.53 110 272
ride boat attack -311 215 140 115
ride boat attack -310 215 147.5 90
ride boat attack -312 215 155 90
ride boat attack -316 215 164 90
ride jeep defend -102 215.78 100 277
ride boat defend -89 215 128 105
ride boat defend -82 215 120 90
ride boat defend -75 215 112 88
zone attack -960 150 -950 66 -900 4 -810 -30 -690 -26 -570 -6 -480 0 -404 -14 -300 -30 -190 5 -112 15 -60 45 -40 70 -96 80 -146 92 -146 112 -136 132 -122 148 -84 186 -70 226 -110 256 -200 270 -300 262 -400 292 -540 300 -680 296 -800 330 -900 296 -950 234
zone defend -280 20 -250 -20 -180 -50 -110 -140 -50 -260 0 -340 100 -404 200 -430 330 -426 460 -410 600 -400 740 -390 860 -350 930 -280 950 -190 930 -90 860 -20 740 10 600 30 500 80 420 140 320 190 200 230 60 270 -60 296 -180 290 -260 262 -284 200
# post A: the lower beach house. One wall before the road for those who come from the west, one on the open ground north of the house,
# and one south of it, from which a defender watches the short way up from the south landing.
put wall -161.5 221.92 135.5 80
put wall -146.2 221.50 135.8 180
put wall -141.5 221.12 159.4 180
# two boxes before the island's own gun nest over the west landing: it keeps the landing and the road, but does not reach the attackers' start
put box -186 223.56 133.96 5
put box2 -186 224.36 133.96 15
# two boxes, one on the other, fill the corner by the east door, so that no one man there holds both ways in
put box -144.0 221.35 144.0 10
put box2 -144.0 222.15 144.0 25
# end
# post B: the workshop and what lies in it along its walls, two walls before its open side against the hill in the east. Boxes at its back wall stand between the flak gun
# and the small door, one wall on the yard in the west shields the last steps to that door from the south, one the way up from the north beach.
put ind_vehicle_shed -169.6 225.96 89.4 90
put table -168.8 225.99 85.3 90
put box -170.4 225.96 85.3 6
put gas -171.5 225.96 85.1 40
put gas -171.85 225.96 85.25 0
put pallet -167.8 226.00 93.2 4
put box -167.8 226.11 93.2 12
put tire -169.9 225.97 93.6 20
put tire -169.85 226.09 93.55 70
put box -173.1 225.97 86.6 6
put box2 -173.1 226.77 86.6 22
put drum -173.3 225.98 87.7 40
put wall -162.6 226.09 90 90
put wall -163.4 226.29 85.4 60
put wall -176.3 225.72 93.8 180
put wall -162.5 227.08 70.5 100
# end

# ---- 3: the Middle Island. By boat from the beach by the wreck. A in the first house of the village, B in the last one, the whole street
# between them. The defenders come up from the beach under the cliff in the east, and the attackers' border keeps boats away from that beach.
# The defenders' ground begins in the water half way to the Middle Island, 50 m from the attackers' beach: who falls back from base 2 swims there
# or takes a boat.
base "Middle Island"
retreat 40
a -48.5 222.22 -30.0 319
b 5.38 223.9 -103.88 139
odds 0.85
attack -113 215.84 73 150
attack -116 216.02 71 150
attack -115 215.84 76 150
attack -112 215.82 77 150
attack -113 215.85 80 140
attack -118 216.22 74 150
attack -116 215.87 79 150
attack -110 215.79 74 150
attack -118 216.04 77 150
attack -115 215.90 82 140
attack -111 215.63 71 150
attack -118 215.93 81 140
defend 9.5 215.82 -63 270
defend 12.5 215.40 -63 270
defend 12.5 215.44 -66 270
defend 9.5 216.01 -66 270
defend 11 215.61 -69 270
defend 14 215.27 -69 270
defend 15.5 215.15 -66 270
defend 6.5 216.90 -64.5 270
defend 6.5 216.53 -61.5 270
defend 9.5 215.56 -60 270
ride boat attack -115 215 54 150
ride boat attack -121 215 48 150
ride boat attack -95 215 62 135
ride boat attack -88 215 65 135
ride tank defend 1 215.66 -52.5 250
ride boat defend 59 215 -97 105
zone attack -960 150 -950 66 -900 4 -810 -30 -690 -26 -570 -6 -480 0 -404 -14 -300 -30 -190 -10 -112 -60 -40 -150 40 -240 104 -225 120 -160 120 -110 80 -110 62 -130 50 -140 36 -130 24 -107 16 -90 -4 -82 -12 -72 -14 -66 -24 -56 -31 -42 -31 -32 -27 -20 -27 0 10 32 40 90 -20 170 -70 226 -110 256 -200 270 -300 262 -400 292 -540 300 -680 296 -800 330 -900 296 -950 234
zone defend -108 10 -126 -22 -118 -76 -60 -180 0 -330 100 -404 200 -430 330 -426 460 -410 600 -400 740 -390 860 -350 930 -280 950 -190 930 -90 860 -20 740 10 600 30 500 80 420 140 340 170 240 160 120 130 20 100 -10 126 -28 118 -34 92 -48 62 -72 34
# field: the old gun pit over the south west beach. Its gun is gone, it looked straight at the attackers' start
put wall -82.3 221.42 -6.1 351
put bag -79.6 221.78 -6.4 351
put bag -84.7 221.10 -7.4 261
# the edge of the main road over the north west beach, for those who climb up there
put wall -31.4 222.57 -83.4 229
put end -29.7 222.33 -85.5 217
# the street from A to B: the yard behind the first house, the west side of the road, and the last cover
# across from the front of B. The road stays free for the tank.
put wall -45.4 222.04 -43.3 139
put wall -22.5 222.78 -94.4 133
put wall -13.6 223.46 -102.4 229
put bag -11.4 223.51 -104.8 229
# post A
# end
# post B: a bare store, no table as in the first house. Two boxes in the south corner and one in the north corner, so that no one man holds both
# doors. The two outside stand before the island's own gun, which looked down on the defenders' start
put box 1.46 223.72 -94.38 229
put box2 2.12 223.72 -94.99 236
put box 4.7 223.81 -107.6 229
put box 12.6 222.90 -98.5 5
put box2 12.6 223.70 -98.5 15
# end

# ---- 4: the Supply Depot. Over the bridge, through the ford beside it, or by boat to the dock and the beaches. A stands in the big
# storeroom on the plateau, at its back wall: the wide gate and a door in the east lead in. It is
# the harder one. B stands in the boat house at the dock below, with a door to the dock and an open side to the beach, the easier one.
# The attackers start at the west end of the bridge, in the hollow north of the tank's lane, where the depot sees little of them. The
# defenders start in two groups in the east of the plateau, where they do not look down on the bridge, and their border ends before
# the head of the bridge.
base "Supply Depot"
retreat 60
a 191.6 226.41 -273.0 0
b 170.85 216.78 -173.36 150
defend 225 225.47 -203 265
defend 222 225.47 -202.5 265
defend 228 225.47 -202.5 265
defend 222 225.47 -205.5 265
defend 225 225.47 -206 265
defend 228 225.47 -205.5 265
defend 225 226.23 -217.5 240
defend 231 226.40 -217.5 240
defend 225 226.17 -220.5 240
defend 228 226.31 -220.5 240
defend 231 226.22 -220.5 240
attack 70 217.07 -188 110
attack 76 216.05 -194 110
attack 76 216.53 -191 110
attack 73 216.25 -194 110
attack 73 217.00 -188 110
attack 70 216.77 -191 110
attack 70 217.32 -185 110
attack 67 216.88 -191 110
attack 67 217.35 -185 110
attack 64 216.82 -191 110
attack 64 217.15 -188 110
odds 1.00
ride tank attack 68 217.52 -179 110
ride jeep attack 74 217.75 -175 130
ride boat attack 66 215 -221 100
ride boat attack 48 215 -218.5 120
ride boat attack 74 215 -116 85
ride boat attack 66 215 -108 85
ride boat attack 90 215 -127 75
ride jeep defend 222 226.23 -224 284
ride boat defend 264 215 -193 15
zone attack -960 150 -950 66 -900 4 -810 -30 -690 -26 -570 -6 -480 0 -404 -14 -300 -30 -190 -10 -112 -60 -40 -150 40 -240 100 -335 214 -340 214 -250 203 -226 203 -184 212 -168 214 -150 240 -110 210 -60 140 -10 60 20 40 90 -20 170 -70 226 -110 256 -200 270 -300 262 -400 292 -540 300 -680 296 -800 330 -900 296 -950 234
zone defend 150 -100 152 -205 150 -216 140 -236 110 -266 100 -340 100 -404 200 -430 330 -426 460 -410 600 -400 740 -390 860 -350 930 -280 950 -190 930 -90 860 -20 740 10 600 30 500 80 420 140 360 130 280 70 210 10 130 -60
# post A: crates that hide who arms from the gate, a row of crates that hides him from the west half of the room, two drums toward the
# east door, a crate as a step up to the porch, two walls in the yard, the western one against the tank on the head of the bridge
put box 190.6 226.36 -269.7 4
put box2 191.45 226.36 -269.65 352
put box 190.65 227.16 -269.7 356
put box2 191.45 227.16 -269.7 8
put box 188.1 226.36 -273.6 4
put box2 188.1 226.36 -272.7 355
put box 188.1 226.36 -271.8 8
put box2 188.1 226.36 -270.9 2
put box 188.1 227.16 -272.6 6
put box2 188.1 227.16 -271.75 357
put box 188.1 227.16 -270.9 5
put drum 194.4 226.36 -271.8 20
put drum 194.4 226.36 -272.5 70
put box 195 225.30 -263.7 2
put wall 187 225.30 -258.6 5
put wall 183.2 225.28 -260.2 325
# the ways up: two pieces on the bridge, both at its south side so that the tank drives past in one line, the head of the bridge, the
# bend above the ford, the road from the dock
put end 110.6 220.68 -193.3 109
put end 124.8 220.68 -198.2 109
put wall 140.5 220.38 -210 107
put end 143.5 220.32 -202.8 107
put end 172 220.74 -240.5 150
put wall 187.6 222.65 -232 175
# end
# post B: the dock side and the beach side of the boat house
put wall 163.6 216.86 -178.48 105
put wall 177.5 216.66 -174 90
# end

# ---- 5: the Lighthouse Rock, the last stand. By boat alone. A in the beach house on the top, the easier one. B in the keeper's yard at the
# foot of the lighthouse, the hard one: sandbags on three sides, the tower at its back. The defenders come from the lee of the north ridge.
base "Lighthouse Rock"
retreat 45
a 331.4 228.72 -45.2 274
b 374.5 219.47 3.0 290
odds 1.00
attack 254 216.69 -213 20
attack 257 216.69 -214 20
attack 253 216.69 -210 25
attack 257 216.69 -211 20
attack 254 216.80 -217 20
attack 257 216.82 -217 20
attack 252 216.69 -215 20
attack 252 217.03 -219 20
attack 255 217.17 -220 20
attack 260 216.54 -215 20
attack 250 216.71 -210 25
attack 255 216.53 -208 25
defend 371 216.59 -56 345
defend 371 216.71 -59 10
defend 374 216.22 -53 330
defend 368 216.97 -59 15
defend 368 217.01 -62 25
defend 371 216.77 -62 15
defend 374 216.36 -56 340
defend 365 217.00 -62 40
defend 377 215.92 -55 340
defend 374 216.89 -50 320
ride boat attack 272 215 -214 16
ride boat attack 272 215 -228 30
ride boat attack 257 215 -175 5
ride boat attack 250.5 215 -167.5 10
zone attack -960 150 -950 66 -900 4 -810 -30 -690 -26 -570 -6 -480 0 -404 -14 -300 -30 -190 -10 -112 -60 -40 -150 40 -240 100 -330 200 -365 285 -330 330 -210 346 -110 343 -84 345 -62 350 -36 353 -32 360 -26.5 369 -26.5 376 -26.5 402 -26.5 402 30 380 60 330 70 250 75 200 30 150 -20 60 20 40 90 -20 170 -70 226 -110 256 -200 270 -300 262 -400 292 -540 300 -680 296 -800 330 -900 296 -950 234
zone defend 236 -100 250 -130 310 -150 400 -200 560 -280 700 -330 830 -330 920 -270 944 -180 920 -90 850 -20 740 10 600 30 500 80 420 140 330 130 260 100 236 70
# field: one wall on the climb from the west beach, one over the south cove, three on the neck to the lighthouse (against the north ridge twice, against the yard once)
put wall 297 225.02 -33 90
put wall 336.9 226.23 7.6 30
put wall 370.5 219.75 -15.8 10
put wall 367 219.99 -19 315
put wall 366.5 219.91 -12.5 10
# post A
# end
# post B: sandbags in the west, north and south with gaps between, one piece more in the yard against fire from the north
put wall 370.9 219.09 2.3 90
put end 373.9 219.46 -0.15 0
put end 371.6 219.54 -2.6 0
put wall 377.2 219.47 5.6 0
# end
)places"
