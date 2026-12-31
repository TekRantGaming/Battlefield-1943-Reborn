R"places(
# the bridge from Middle Island to the supply island: one span of 41 m, its road 5.6 m over the sea, 4.8 m free for boats over a channel 19 m wide
raise 118 -330 34 -1.6 14
flat 118.0 -329.2 22 34 19 -1.6 14
flat 112.1 -343.0 4.5 25 109 -1.0 5
flat 96.7 -318.7 5.8 8.5 109 5.45 4.5
flat 137.4 -332.7 5.8 6.5 109 5.45 4.5
flat 86.4 -315.1 3.6 1.3 109 5.08 4
flat 84.2 -314.4 3.6 1.3 109 4.71 4
flat 82.0 -313.6 3.6 1.3 109 4.34 4
flat 79.7 -312.8 3.6 1.3 109 3.97 4
flat 77.5 -312.0 3.6 1.3 109 3.61 4
flat 75.2 -311.3 3.6 1.3 109 3.24 4
flat 73.0 -310.5 3.6 1.3 109 2.87 4
flat 70.7 -309.7 3.6 1.3 109 2.50 4
flat 145.9 -335.6 3.6 1.3 109 5.02 4
flat 148.4 -336.5 3.6 1.3 109 4.59 4
flat 150.8 -337.3 3.6 1.3 109 4.17 4
flat 153.2 -338.1 3.6 1.3 109 3.74 4
flat 155.6 -339.0 3.6 1.3 109 3.31 4
flat 158.0 -339.8 3.6 1.3 109 2.88 4
flat 160.4 -340.6 3.6 1.3 109 2.46 4
flat 162.9 -341.4 3.6 1.3 109 2.03 4
flat 165.3 -342.3 3.6 1.3 109 1.60 4
# the way round it, for when the bridge is blown up: a ramp to the beach on the north side of both ends and a ford of 1.0 m, as at Wake Island (a jeep is lost
# from 1.1 m on, a tank from about 1.7 m; a landing boat needs 0.85 m)
bed 7 5 68.5 -310.0 70.6 -319.2 76.9 -328.8 89.4 -335.2 112.1 -343.0 134.8 -350.8 148.4 -354.4 157.9 -351.4 166.5 -344.8
put com_bridge_t07 118.00 -326.00 19 -1.80 sea
keep 106 -360 13
keep 112 -343 13
keep 118 -326 13
keep 124 -309 13
keep 130 -292 13
way 70.7 -309.7 101.9 -320.5 4
way 134.1 -331.5 165.3 -342.3 4
road dirt 4 63 -307.8 70.7 -309.7 100.5 -320.0
road dirt 4 135.5 -332.0 157 -339.5 163.5 -342.5
# the ford's ruts end on dry sand, never in the water
road dirt 4 66 -309 69.5 -314 70.6 -319.2 74 -325
road dirt 4 153.5 -353.4 157.9 -351.4 163 -348 167.5 -347
# green shoulders beside the ruts, sand over the seam of the ground pictures at x = 96 and earth where the ruts meet the planks
paint green 87 -320.2 1.6 13 109 2
paint green 90 -311.6 1.6 13 109 2
paint sand 96.5 -318.6 2.6 5.5 109 1.5
paint dirt 101 -320.1 3.2 4 109 1
paint dirt 136.5 -332.4 2.6 4.5 109 1
mark bare 100 -319.8 3.2 5 109
mark bare 136.5 -332.4 3 4.5 109
# rocks at the foot of the ramp, clear of the ford
put boulder_11 86 -324.5 40 -0.3 lean
put boulder_15 88 -325.3 160 -0.3 lean
way 68.5 -310.0 70.6 -319.2 76.9 -328.8 89.4 -335.2 4
way 134.8 -350.8 148.4 -354.4 157.9 -351.4 166.5 -344.8 4
)places"
