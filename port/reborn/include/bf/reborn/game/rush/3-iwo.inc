R"places(
# Rush on Iwo Jima. History: February 1945, US Marines land on the beach and fight for the island that Japan has dug itself into.
# Here they start on the beach and fight from the airfield over Motoyama and the lighthouse to Mount Suribachi, where the flag went up.
#
# Where the stations stand and where both sides start was marked by TekRantGaming in the game on 1 January 2027 (docs/r2d/rush.md, "The
# placing tool"): four bases. The first place of each side is the mark itself, the others lie around it. Nothing is put on the island.
#
# The American carrier stays where it is, off the beach: its planes, its landing craft and its deck to start from are the
# attackers' for the whole round.
ship -431 0 137 44

# ---- 1: the Airfield. A stands in the bunker at the two towers over the beach, B in the hangar. The US starts on the beach, Japan behind the warehouse.
base "Airfield"
a -56.88 21.13 25.45 0
b -5.51 20.95 81.03 269
odds 0.45
attack -150.9 8.58 17.2 85
attack -153.0 8.17 23.7 85
attack -156.3 8.07 25.8 85
attack -144.4 9.77 25.4 85
attack -145.8 9.57 6.8 85
attack -162.0 6.52 17.8 85
attack -140.1 10.77 14.9 85
attack -139.5 10.67 19.1 85
attack -144.3 9.62 29.5 85
attack -147.7 8.92 1.5 85
attack -163.9 6.35 20.4 85
attack -161.8 6.42 9.0 85
defend 81.2 21.80 54.4 268
defend 84.3 22.85 52.7 268
defend 79.8 20.80 61.4 268
defend 86.9 23.30 50.4 268
defend 88.6 23.20 53.3 268
defend 71.4 20.80 53.8 268
defend 69.4 20.80 60.5 268
defend 92.2 22.50 63.3 268
defend 87.6 23.30 42.9 268
defend 95.6 22.96 62.3 268
defend 68.8 20.80 65.9 268
defend 82.8 20.93 36.6 268
own a7a5b480 attack
ride tank attack -162.6 6.27 -4.4 85
own 95892485 defend
own a13b2407 defend
own f4f18223 defend
zone attack -640 60 -590 -30 -500 -80 -400 -104 -300 -112 -215 -104 -150 -95 -118 -60 -60 -46 -20 -42 46 -42 46 126 -128 124 -170 178 -230 236 -330 276 -440 290 -550 260 -620 180
zone defend -92 -50 -92 60 -74 112 -40 140 150 134 150 40 110 -24 60 -44 -20 -62

# ---- 2: Motoyama. A stands between the two houses, B in the post on the hill west of them. The US starts at the end of the runway, Japan on the road
# to the lighthouse.
base "Motoyama"
retreat 39
a -59.13 20.74 -113.17 315
b -125.15 21.61 -83.62 26
odds 0.05
attack -48.1 20.72 -9.0 182
attack -44.8 21.08 -9.7 182
attack -54.0 21.13 -15.8 182
attack -39.9 20.87 -4.2 182
attack -56.4 21.63 -9.7 182
attack -38.3 21.12 -8.3 182
attack -39.5 21.63 -15.6 182
attack -54.9 20.92 1.3 182
attack -35.9 21.43 -10.9 182
attack -34.6 20.82 -4.3 182
attack -34.1 20.97 -7.9 182
attack -58.5 22.73 -12.4 182
defend -144.5 19.14 -177.7 24
defend -147.6 19.08 -178.7 24
defend -148.8 19.03 -175.5 24
defend -140.1 18.48 -180.0 24
defend -136.8 18.39 -181.5 24
defend -140.9 19.43 -167.5 24
defend -146.9 17.88 -186.8 24
defend -136.7 19.39 -168.8 24
defend -154.3 18.58 -184.9 24
defend -133.0 19.39 -168.2 24
defend -135.2 19.39 -162.9 24
defend -129.8 19.49 -167.9 24
own 95892485 attack
ride tank attack -22 20.66 -8 187
own 451f269d attack
ride jeep defend -80 16.17 -162 0
zone attack -640 60 -590 -30 -500 -80 -400 -104 -300 -112 -215 -104 -172 -138 -20 -138 64 -104 64 -64 110 6 130 60 124 124 60 128 -40 124 -128 124 -170 178 -230 236 -330 276 -440 290 -550 260 -620 180
zone defend -190 -60 -150 -54 -60 -50 0 -60 44 -100 44 -150 -60 -236 -130 -266 -226 -266 -244 -190 -206 -114

# ---- 3: the Lighthouse. A stands at the lighthouse on the rock, B at the bunker over the west shore. The US starts in Motoyama, Japan at the foot of
# the mountain.
base "Lighthouse"
retreat 30
a -124.87 19.43 -214.35 316
b -206.24 11.67 -175.18 137
odds 1.0
attack -67.2 20.78 -101.5 281
attack -68.1 20.80 -95.7 281
attack -73.1 20.80 -99.9 281
attack -61.7 20.80 -104.3 281
attack -67.2 20.80 -108.7 281
attack -73.8 20.80 -106.4 281
attack -69.0 20.87 -111.6 281
attack -63.9 20.80 -89.7 281
attack -74.6 20.80 -91.7 281
attack -80.6 20.85 -99.1 281
attack -70.0 20.80 -87.4 281
attack -67.5 20.86 -85.2 281
defend -223.1 13.15 -253.8 47
defend -214.8 13.24 -251.7 47
defend -215.8 13.20 -248.3 47
defend -216.0 13.30 -262.7 47
defend -211.3 13.39 -259.4 47
defend -232.6 13.65 -244.7 47
defend -217.7 13.40 -267.3 47
defend -230.4 14.40 -265.0 47
defend -224.4 13.66 -239.0 47
defend -227.2 14.20 -267.2 47
defend -236.9 14.50 -257.1 47
defend -221.3 13.50 -270.0 47
own 95892485 attack
ride tank attack -88.2 21.04 -103.3 281
ride jeep attack -141 25.85 -120 220
zone attack -640 60 -590 -30 -500 -80 -400 -104 -300 -112 -215 -104 -250 -140 -232 -178 -218 -190 -203 -212 -185 -236 -150 -242 -88 -238 -40 -174 64 -104 64 -64 110 6 130 60 124 124 60 128 -40 124 -128 124 -170 178 -230 236 -330 276 -440 290 -550 260 -620 180
zone defend -252 -128 -190 -147 -130 -157 -88 -174 -98 -244 -160 -294 -240 -334 -306 -304 -306 -200

# ---- 4: Mount Suribachi, the last stand. A stands in the house at the dock under the mountain, B halfway up at the trench. The US starts below the
# lighthouse, Japan on the summit.
base "Mount Suribachi"
retreat 38
a -256.51 7.37 -218.89 134
b -243.13 21.15 -296.28 137
odds 0.8
attack -155.4 15.55 -212.3 292
attack -158.5 15.82 -210.1 292
attack -165.6 15.87 -213.2 292
attack -170.7 15.61 -210.9 292
attack -150.8 16.87 -195.0 292
attack -178.7 15.21 -207.3 292
attack -148.2 17.12 -191.6 292
attack -181.3 14.85 -213.2 292
attack -168.8 16.71 -189.6 292
attack -146.1 17.62 -189.0 292
attack -180.5 15.86 -198.1 292
attack -159.8 17.73 -187.1 292
defend -299.9 35.39 -323.3 83
defend -302.3 35.73 -319.4 83
defend -300.9 35.48 -331.0 83
defend -291.3 35.40 -326.0 83
defend -302.9 35.91 -315.8 83
defend -294.8 35.51 -315.8 83
defend -308.1 35.63 -327.3 83
defend -293.5 35.33 -333.4 83
defend -305.5 35.75 -312.7 83
defend -311.1 35.48 -329.9 83
defend -312.7 35.68 -324.6 83
defend -297.7 35.60 -309.3 83
own 95892485 attack
own d0e27b93 defend
ride tank attack -180 15.26 -226 230
zone attack -640 60 -590 -30 -500 -80 -400 -104 -300 -112 -215 -104 -340 -180 -300 -262 -270 -285 -267 -352 -258 -380 -236 -380 -212 -352 -180 -304 -88 -238 -40 -174 64 -104 64 -64 110 6 130 60 124 124 60 128 -40 124 -128 124 -170 178 -230 236 -330 276 -440 290 -550 260 -620 180
zone defend -236 -180 -205 -200 -200 -260 -205 -330 -222 -360 -240 -410 -290 -436 -350 -430 -400 -400 -420 -340 -410 -290 -370 -240 -326 -195 -290 -175

)places"
