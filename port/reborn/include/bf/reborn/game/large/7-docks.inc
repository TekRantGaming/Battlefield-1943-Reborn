R"places(
# Docks and boats of the three large islands. The idea: a ring of ferry landings, each known by
# its own small group of things at its foot (no lamps, no signs, no lone poles). Every shore that looks to the middle has one,
# in reach on foot of a flag, so who has taken that flag, or lost it, goes down to the water and finds a boat with its bow to the next fight. A few things
# with a use and no more: the large islands are the game's own. Two boats belong to each: one at two of the landings of Guadalcanal and of Iwo Jima, and Wake Island's
# are the game's own, at the two old jetties in its basin. The other landings are for who comes by boat.

# Guadalcanal, west shore: the ammunition landing below the Bunker on the hill, its boats look over to the strait island. The way climbs the green slope to the road;
# the grass is trodden down where it begins.
dock 341.2 -605 305 3 1
way 342 -605 358 -624 363 -623 373 -598 395 -598 415 -608 2
put box_medium 335.0 -605.6 305 -0.04
put box_medium_dark_e 335.7 -604.9 312 -0.04
put box_medium 335.3 -605.3 330 0.78
mark bare 340.6 -604.6 1.6 1.6 305
road path 1.6 341.4 -604.8 343.3 -606.7 346.2 -610.0 349.4 -613.8
keep 318 -590 26

# Guadalcanal, south shore: the Village's quay, the nearest flag to the middle basin. A fuel stop on the level sand at the foot of the deck, a rowing boat drawn up on the sand.
# The way goes west along the beach behind one line of sandbags with a corner at its end and in by the gate of the Village's fence.
dock 472 -396 325 3 1
way 472 -397 453 -404 451 -419 448 -424 447 -433 464 -440 2
put oildrumexplosive_t01v01_br_dy 474.9 -395.9 12
put oildrumexplosive_t01v01_br_dy 475.6 -396.15 80
put oildrumempty_t01v01_br_dy 475.4 -395.35 130
put oildrumempty_t01v01_br_dy 476.35 -395.8 200
put rowing_boat_t01v01 483.8 -388.3 66 -0.4 lean
put barriersandbag_1 464.5 -395.4 192 lean
put barriersandbag_1 462.1 -394.9 190 lean
put barriersandbagend 460.1 -395.6 95 lean
keep 456 -372 26
keep 478 -338 8
# the way over to Lighthouse Rock: no rock under the water or hanging in it
keep 452 -138 36

# Guadalcanal, south east shore: the landing below the upper bunker, for Lighthouse Rock. The beach is wide and open: a corner of sandbags with its boxes on
# one side of the way, for who lands as for who defends.
dock 643 -276 312 3 0
way 643 -277 664 -280 668 -284 699 -341 699 -351 692 -358 669 -359 2
put barriersandbag_1 647 -268.6 318 lean
put barriersandbagend 649.0 -268.3 48 lean
put box_medium 647.9 -269.7 320 -0.04
put box_medium_dark_e 647.2 -270.4 310 -0.04
keep 619 -254 26

# Wake Island, north shore of the east spike: the Village's landing towards the middle basin and Middle Island, half way along the spike's way. A fisherman's place: his boxes
# at the foot of the deck, his rowing boat drawn up beside them.
dock 11 145 233 3 0
way 11 145 -11 171 -31 215 -50 229 -56 231 -60 235 -60 245 -63 250 -77 260 2
put rowing_boat_t01v01 12.0 135.0 150 -0.38 lean
put box_medium 11.0 141.0 65 -0.06
put box_medium_dark_e 10.2 140.4 50 -0.06
put oildrumempty_t01v01_br_dy 10.6 139.5 20
keep -12 127 28

# Iwo Jima, south east shore: the supply landing below the lighthouse, outside the cliff. Its boats look down the strait to Middle Island and the strait island.
# Two ways lead up: the game's own worn track in the east, which one sees from the boats, and the gentle one in the west.
dock -242 -560 45 3 1
way -240 -557 -241.5 -553 -247 -552.2 -282 -528 2
way -240 -557 -237.5 -560 -234 -560.3 -230.8 -559.2 -227 -559 -220 -563 -218.6 -571 -220.5 -578 -220 -585 -218 -595 2
mark bare -238.7 -556.7 1.5 1.9 45
put box_medium -231.6 -557.3 45 -0.05
put box_medium_dark_e -231.0 -556.7 40 0.0
put box_medium -231.35 -557.05 70 0.75
put oildrumempty_t01v01_br_dy -232.15 -556.75 20 lean
put oildrumempty_t01v01_br_dy -232.4 -556.1 75 lean
keep -219 -537 28
keep -122 -586 8

# Iwo Jima, south shore: the Airfield's landing in its small bay, 120 m from the first houses, for who gets no plane. The Airfield's fuel stands on the bank beside the deck,
# the bows look straight to Middle Island. The game's own rocks are cover enough. The way goes in by the gap of the Airfield's wire fence.
dock -485 -256 80 3 1
way -487 -257 -489 -262 -497 -276 -508 -293 -512 -291 -516 -291 -524.2 -288.2 -530.2 -292.2 -533.2 -293 -551.2 -292.8 -554.2 -294.2 -560.2 -295 -564 -297.8 -564.8 -301 -564.6 -310 -566 -313.4 -569.4 -316 -576 -316 -583 -315 -593 -324.5 2
put oildrumexplosive_t01v01_br_dy -480.6 -263.0 15
put oildrumexplosive_t01v01_br_dy -479.9 -263.4 90
put oildrumempty_t01v01_br_dy -480.4 -263.8 200
put oildrumempty_t01v01_br_dy -481.2 -263.7 140
mark bare -480.5 -263.4 1.8 1.6 15
road path 1.8 -485.4 -256.1 -487 -257.9 -489 -262 -492.8 -268.6 -497 -276
keep -460 -252 28
)places"
