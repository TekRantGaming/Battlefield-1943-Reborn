R"places(
# IDEA: each fleet is one harbour on its own side of the map, Japan's in the west, the US's in the south east: three ships in a shallow bow, the middle one
# set back, all bows to the middle; and from each harbour three lanes, each marked by one gate of buoys, lead its boats into the fight. A mark lies
# beside a gate, so that it reads from the decks and is not taken for the border's row of buoys: a cape with palms, a palm islet and a rock ledge for Japan's, two rock stacks for the US's.
# Ways are measured on the ground of this layout from where the boats lie, 82 m behind the ship's middle, round all land and shallows with 12 m to spare.
# Mean way of a fleet's boats to Middle Island: Japan 1136 m, US 1097 m. Nearest two ships of the two fleets: 1546 m.
# The boats start at the stern and look aft, so each ship keeps 105 m or more from there to the border for the turn.
# The large buoys of the three islands are not where drawmap.py shows them: the level sets them on the border at 1010 m.

# Japan's fleet. Neighbours 275 and 280 m.
# Northern ship: about 970 m to Middle Island, 110 m clear of the shallows of the Listening Post.
carrier japan 0 -830 190 112
# Middle ship: 310 m to Wake Airfield's beach, 1120 m to Middle Island.
carrier japan 1 -832 465 121
# Southern ship: 450 m to Wake Airfield's beach, that is its target; 1350 m to Middle Island.
carrier japan 2 -845 745 139

# The US's fleet, the same bow. Neighbours 271 and 308 m, first to third 567 m.
# Northern ship: 910 m to Middle Island, 440 m to Lighthouse Rock, 550 m to Guadalcanal's south dock.
carrier us 0 760 231 253
# Middle ship: 1095 m to Middle Island, 565 m to Lighthouse Rock. Its take off passes the lighthouse and the Bofors 115 m to the side.
carrier us 1 790 500 225
# Southern ship: 730 m to Lighthouse Rock, 980 m to Wake's east spike: so far back that Wake North Base is as far for the US as for Japan. Its take off passes the Bofors 277 m to the side.
carrier us 2 700 795 235

# The gates: two buoys 39 to 56 m apart across the lane, a boat goes between them. Every buoy is set with `-2.8 sea`: its foot is 2.8 m under water, as the
# game's own swim, whatever becomes of the sea floor below. It needs 3 m of water or more.
# Japan's middle lane, where the ways of all three ships come together between the west island and Wake: to Middle Island. Mark: palms on the west island's east cape.
raise -462 22 5 1.3 26
raise -462 22 14 -1.4 44
put palmtree_02 -464.4 22.2 120
put palmtree_03 -463.8 31.5 240
put palmtreesmall_01 -462.6 19.6 0
put mebush_01 -464.7 20.5 80
put mebush_01 -465.0 30.7 190
put boulder_10 -471.7 27.6 150 -1.9
keep -424 65 32
put buoylarge_t01v01_static -412.6 80.4 130 -2.8 sea
put buoylarge_t01v01_static -436 49 185 -2.8 sea
# Japan's northern lane, round the west island: to Iwo Jima's south coast. Mark: a palm islet, one tall palm on it.
raise -717 -66 4 1.3 26
raise -723 -73 2.5 0.9 16
raise -717 -66 14 -1.4 44
put palmtree_01 -718.6 -67.4 57
put palmtreesmall_01 -721.2 -70.6 177
put palmtreesmall_01 -716.4 -69.6 297
put mebush_01 -720.0 -68.6 137
put mebush_01 -722.8 -72.4 247
put boulder_10 -717.6 -54.8 207 -1.3
put boulder_10 -728.8 -67.6 112 -1.9
keep -676 -42 32
put buoylarge_t01v01_static -659 -32 150 -2.8 sea
put buoylarge_t01v01_static -692.8 -52.0 205 -2.8 sea
# Japan's southern lane: to the beach of Wake Airfield, the target of the southern ship. Mark: a rock ledge.
raise -712 540 9 -1.4 44
raise -712 540 3 -0.5 9
put boulder_10 -716.3 535.5 144 -1.6
put boulder_10 -716.0 545.9 274 -2.2
put boulder_10 -709 541 30 -1.6
keep -681 572 32
put buoylarge_t01v01_static -663.2 588.1 138 -2.8 sea
put buoylarge_t01v01_static -698.8 555.9 193 -2.8 sea
# The US's middle lane, between Lighthouse Rock and Guadalcanal's rocks: to Middle Island, for the northern and the middle ship. Mark: a rock stack,
# off the take off line of the northern ship.
raise 403 157 13 -1.2 48
raise 408.7 149.2 2.6 -0.6 9
put boulder_10 403.0 157.0 60 -0.9
put boulder_10 407.3 159.5 160 -1.9
put boulder_10 395.0 148.9 120 -0.9
put boulder_10 393.9 166.8 260 -1.6
keep 437 98 36
put buoylarge_t01v01_static 451.0 73.8 240 -2.8 sea
put buoylarge_t01v01_static 423.0 122.2 295 -2.8 sea
# The US's southern lane, round the south of Lighthouse Rock: to Wake's east spike. Mark: a rock stack.
raise 382 388 13 -1.2 48
raise 374.5 394.1 2.6 -0.6 9
put boulder_10 382.0 388.0 225 -0.9
put boulder_10 378.5 384.5 325 -1.9
put boulder_10 387.7 397.9 285 -0.9
put boulder_10 393.3 380.9 65 -1.6
keep 345 425 32
put buoylarge_t01v01_static 362.0 408.0 225 -2.8 sea
put buoylarge_t01v01_static 328.0 442.0 280 -2.8 sea
# The US's northern lane, the narrows between Guadalcanal and its eastern rock, 35 m of deep water: to the south dock. The two rocks are its marks.
keep 672 28 32
put buoylarge_t01v01_static 696.0 28.0 180 -2.8 sea
put buoylarge_t01v01_static 648.0 28.0 235 -2.8 sea
# Random rocks taken out: all lie just under the water, where nobody sees them and boats strike them.
keep 254 -324 2
keep 250 290 2
keep 462 -124 14
keep -332 682 8
)places"
