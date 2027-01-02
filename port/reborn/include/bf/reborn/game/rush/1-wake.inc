R"places(
# Rush on Wake Island. History: December 1941, Japan lands and the US garrison holds. Here Japan starts on Wilkes Island and fights
# along the V to its other end: the Signal Station, the Beach, the Airfield, the AA Village, the Village in the north.
#
# Where the stations stand and where both sides start was marked by TekRantGaming in the game on 1 January 2027 (docs/r2d/rush.md, "The
# placing tool"): the first place of each side is the mark itself, the others lie around it. Nothing is put on the island: it is used as it is.
#
# The carrier that lies north of the island in Conquest lies west of it here, in the American one's place: its planes, its landing
# craft and its deck to start from are the attackers' for the whole round.
ship -621 0 19 266

# ---- 1: the Signal Station. Japan starts on Wilkes Island and comes over the bridge or through the water beside it. A stands in the big house of the camp, B in
# the post of sandbags behind the second house. The US starts on the road above the Beach.
base "Signal Station"
a -38.06 222.77 118.57 90
b -10.70 222.57 155.93 178
odds 0.5
attack -242.3 223.67 -3.8 42
attack -245.8 223.28 -3.6 42
attack -237.7 223.58 -6.2 42
attack -248.6 223.43 -7.1 42
attack -237.9 223.38 2.7 42
attack -242.2 223.98 -11.5 42
attack -245.6 222.93 3.6 42
attack -248.6 223.78 -11.5 42
attack -245.2 224.15 -14.1 42
attack -252.8 222.63 -3.0 42
attack -254.0 223.42 -9.2 42
attack -230.5 223.78 2.6 42
defend 119.5 227.95 195.3 274
defend 123.5 228.21 196.8 274
defend 119.3 227.41 201.9 274
defend 123.3 229.00 190.4 274
defend 113.9 228.30 187.7 274
defend 111.1 227.91 201.3 274
defend 123.6 227.86 204.6 274
defend 110.5 228.10 190.4 274
defend 128.8 228.06 200.1 274
defend 116.7 229.40 184.5 274
defend 107.3 228.36 200.9 274
defend 117.4 229.91 205.7 274
own 94a4b009 attack
ride tank attack -255.1 223.91 -18.4 45
own a8e17134 defend
ride tank defend 129 230.50 187 270
zone attack -806 14 -788 -58 -720 -105 -600 -132 -470 -160 -370 -186 -285 -178 -230 -128 -170 -60 -100 26 20 50 52 100 52 290 20 310 -40 300 -110 276 -170 214 -225 178 -300 196 -410 186 -520 172 -640 166 -740 142 -794 84
zone defend -78 110 -72 80 -30 60 30 50 100 80 160 120 196 150 210 200 200 260 160 300 110 318 50 310 0 280 -50 240 -78 190

# ---- 2: the Beach. A stands in the pillbox over the beach, B in the gun bunker down on the sand. Japan starts in the camp of the Signal Station,
# the US at the foot of the hill before the Airfield.
base "Beach"
retreat 40
a 80.55 225.50 213.80 176
b 131.51 218.87 239.19 171
odds 0.15
attack -17.4 222.57 137.8 67
attack -12.3 222.64 140.2 67
attack -22.9 222.62 135.3 67
attack -22.4 222.66 142.4 67
attack -15.2 222.62 131.0 67
attack -16.1 222.61 146.8 67
attack -14.9 222.62 127.8 67
attack -27.1 222.78 141.8 67
attack -20.1 222.91 148.0 67
attack -5.9 222.62 135.2 67
attack -29.6 222.60 137.1 67
attack -15.4 222.61 150.3 67
defend 235.1 233.90 233.6 272
defend 239.4 234.06 236.0 272
defend 232.5 233.90 238.8 272
defend 228.0 234.18 236.0 272
defend 233.8 234.06 226.0 272
defend 228.8 233.93 241.2 272
defend 243.6 233.51 242.6 272
defend 237.1 233.56 246.1 272
defend 223.3 234.48 240.6 272
defend 221.4 234.48 237.4 272
defend 251.1 233.66 240.7 272
own 9884235b attack
own 85dc0c8e attack
own 578c3f1f attack
own 1e6cf560 defend
own 1dbca3c9 defend
own 3b80604f defend
zone attack -806 14 -788 -58 -720 -105 -600 -132 -470 -160 -370 -186 -285 -178 -230 -128 -170 -60 -100 26 40 30 120 80 184 110 184 356 146 356 40 356 -40 322 -110 276 -170 214 -225 178 -300 196 -410 186 -520 172 -640 166 -740 142 -794 84
zone defend 42 120 100 90 170 90 230 84 300 70 370 84 410 140 424 220 410 300 360 350 300 362 240 350 180 340 120 345 70 318 42 290

# ---- 3: the Airfield. A stands in the factory hall, B in the crew house beside the runway. Japan starts on the hill behind the Beach, the US on the road
# that leads south over the ridge.
base "Airfield"
retreat 50
a 277.69 233.74 216.00 359
b 313.05 233.60 145.54 88
odds 0.45
attack 156.4 231.54 212.0 71
attack 153.8 231.44 215.2 71
attack 162.1 232.68 212.6 71
attack 162.9 232.28 206.4 71
attack 163.2 232.71 217.7 71
attack 165.7 232.63 214.9 71
attack 165.1 233.01 220.3 71
attack 169.7 232.83 210.6 71
attack 157.2 232.18 197.1 71
attack 170.4 232.84 217.2 71
attack 143.8 228.69 209.8 71
attack 171.0 234.08 206.9 71
defend 256.3 234.46 9.3 23
defend 258.6 234.58 6.2 23
defend 259.4 234.67 12.2 23
defend 252.1 234.40 6.9 23
defend 249.0 233.25 10.6 23
defend 248.2 233.60 5.8 23
defend 256.7 233.87 20.8 23
defend 246.6 233.55 -0.4 23
defend 259.8 235.33 -4.2 23
defend 258.0 233.91 25.2 23
defend 251.6 232.72 24.8 23
defend 267.5 237.86 17.4 23
own a8e17134 attack
ride tank attack 142 231.24 189 80
ride jeep attack 128 228.00 201 75
ride tank defend 255.5 234.70 -14 0
ride jeep defend 276 234.71 32 0
own 3b80604f defend
zone attack -806 14 -788 -58 -720 -105 -600 -132 -470 -160 -370 -186 -285 -178 -230 -128 -170 -60 -100 26 60 30 190 84 300 86 400 86 440 180 440 260 420 350 360 420 270 440 170 410 80 366 -40 322 -110 276 -170 214 -225 178 -300 196 -410 186 -520 172 -640 166 -740 142 -794 84
zone defend 224 300 224 110 204 60 200 -50 300 -60 345 -40 372 26 408 90 426 240 404 310 350 354 290 362 240 340

# ---- 4: the AA Village. A stands in the pillbox on the ridge, B in the first house of the village. Japan starts at the towers of the Airfield, the US west
# of the village.
base "AA Village"
retreat 55
a 240.54 235.20 -43.91 358
b 262.48 225.94 -133.68 269
odds 0.7
attack 313.5 233.40 130.4 180
attack 317.1 233.58 131.5 180
attack 309.2 233.47 127.6 180
attack 308.1 233.72 131.4 180
attack 320.4 233.78 131.5 180
attack 313.6 233.53 118.0 180
attack 300.6 233.72 128.2 180
attack 315.4 233.47 114.8 180
attack 301.2 233.46 140.2 180
attack 327.7 233.38 140.2 180
attack 326.6 233.28 119.0 180
attack 298.1 233.72 122.8 180
defend 143.7 226.45 -130.7 100
defend 140.5 226.59 -128.6 100
defend 137.3 226.49 -128.1 100
defend 143.9 226.74 -123.8 100
defend 151.4 226.84 -130.2 100
defend 139.5 226.74 -121.5 100
defend 154.7 226.49 -131.3 100
defend 153.7 226.69 -126.8 100
defend 159.2 226.38 -132.8 100
defend 134.0 225.99 -117.7 100
defend 157.4 227.55 -141.2 100
defend 151.4 229.54 -119.6 100
ride tank attack 323.5 233.34 166 180
own 1dbca3c9 attack
own eb4631cc attack
own 3b80604f attack
own 4f5ba7e1 defend
ride tank defend 173.8 225.93 -155.0 95
zone attack -806 14 -788 -58 -720 -105 -600 -132 -470 -160 -370 -186 -285 -178 -230 -128 -170 -60 -100 26 60 30 194 20 194 -60 194 -235 290 -242 330 -210 345 -110 372 0 412 90 440 180 440 260 420 350 360 420 270 440 170 410 80 366 -40 322 -110 276 -170 214 -225 178 -300 196 -410 186 -520 172 -640 166 -740 142 -794 84
zone defend 92 -66 112 -58 190 -50 196 10 340 10 345 -110 328 -200 290 -236 230 -232 160 -222 100 -200 88 -140

# ---- 5: the Village in the north, the last stand, over the next bridge or through the water beside it. A stands in the house at the road, B in the middle one.
# Japan starts where the US started before, the US in the wood on the far end of the island.
base "Village"
retreat 62
a 46.47 225.80 -168.49 316
b 10.97 226.25 -156.97 270
odds 0.3
attack 166.8 226.29 -136.2 286
attack 170.9 226.03 -133.6 286
attack 166.8 226.78 -141.6 286
attack 170.9 226.55 -141.2 286
attack 160.3 226.48 -133.4 286
attack 160.3 226.88 -139.1 286
attack 161.9 226.68 -143.4 286
attack 177.4 226.08 -137.7 286
attack 177.9 225.93 -133.3 286
attack 155.8 226.53 -131.6 286
attack 157.4 227.55 -141.2 286
attack 178.9 226.18 -142.0 286
defend -86.9 222.81 -269.7 51
defend -81.6 222.55 -265.0 51
defend -87.5 222.10 -263.5 51
defend -88.3 222.44 -278.0 51
defend -78.3 222.55 -263.5 51
defend -89.6 222.34 -281.1 51
defend -78.3 220.99 -273.2 51
defend -82.0 220.79 -277.4 51
defend -75.3 222.40 -262.3 51
defend -92.4 222.39 -284.0 51
defend -72.9 221.63 -266.5 51
defend -96.1 219.80 -263.1 51
own 4f5ba7e1 attack
ride tank attack 203.2 225.79 -144.9 270
own ee5c4586 defend
own a89c1189 defend
own 95d651c5 defend
zone attack -806 14 -788 -58 -720 -105 -600 -132 -470 -160 -370 -186 -285 -178 -230 -128 -170 -60 -100 26 -20 10 -52 -70 -48 -200 -40 -262 70 -262 130 -235 290 -242 330 -210 345 -110 372 0 412 90 440 180 440 260 420 350 360 420 270 440 170 410 80 366 -40 322 -110 276 -170 214 -225 178 -300 196 -410 186 -520 172 -640 166 -740 142 -794 84
zone defend 68 -100 68 -235 20 -262 -60 -310 -110 -350 -170 -340 -190 -300 -150 -250 -90 -215 -66 -170 -64 -100 -10 -88
)places"
