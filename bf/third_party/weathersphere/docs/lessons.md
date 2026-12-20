# Lessons from integrating WeatherSphere

These are pitfalls found while bringing WeatherSphere's rain, snow, lightning and surface weather into Battlefield
1943 Reborn. Most came from the owner's feedback. Each has:
- the **symptom** as a player sees it;
- the **cause**;
- the **rule** that prevents it in any engine;
- the decision in Battlefield 1943 Reborn's `docs/decisions.md` with the detail (D numbers).

A new lesson is added here whenever a fix comes from user feedback.

## Particles

### Streaks stretched on the screen
- **Symptom:** drips and rain looked painted on the screen when looking steeply down ("the run-offs look on-screen
  from this angle").
- **Cause:** a streak was a quad in the world along its velocity, turned to the eye. Near the eye, looking along the
  fall, its near end spread over the view.
- **Rule:** draw a streak between its two ends, each projected, as wide in pixels as it is at its middle. When its
  ends are closer on the screen than it is wide (seen end on), draw a round drop.
- **Detail:** D469.

### The lightning bolt tied to the camera
- **Symptom:** the bolt read as drawn on the screen ("Lightning should also be in-world, not screen-space").
- **Cause:** a camera-up billboard follows the view. Turning the card to the eye from one point only twists a long bolt
  near the eye. One depth for the whole card cuts it all at once and lets its foot show in front of the ground. The test
  strike placed itself straight ahead every 1.2 s, so it followed the camera.
- **Rule:** hang the bolt on its own world axis, the strike's way down. Make it an axial billboard turned to the eye at
  each of its ends: side = normalize(cross(axis, eye - end)). Depth-test it at each pixel by its own depth. Dim it
  by the fog along its distance. Test it with a strike held at a fixed world place while the camera turns.
- **Detail:** D472 (and D439 for its height).

### Drips from the wrong place
- **Symptom:**
  - drips streamed down the whole flank of a davit's arm;
  - drips showed over the top of a carrier's deck ("showing from the wrong side of the object");
  - a bunker's slit got none.
- **Cause:** a cover map's step (0.5 m texels) only says an edge is somewhere in the texel. The drip started on the
  high side of the step, at the top's height, inside the deck's footprint, or ran down any tall side. A lip test that
  needed 1.2 m of air under it missed a 0.4 m slit.
- **Rule:** water drops free only from a lip, the lowest edge of what juts out, with open air under it.
  - Find the real edge in the view's depth along the step's way out.
  - Go down just inside it to its underside.
  - Start the drip a few centimetres out past the edge, in the open air, under the lip. Never start it over the top it
    drips from.
  - Ask for only a short gap of air under the lip (a quarter metre).
  - A tall side gives no drips: its water is the wall's film.
- **Detail:** D466, D471, D476.

### Particles not depth-tested
- **Symptom:**
  - rain and snow passed through roofs and walls;
  - drips showed in front of what should hide them.
- **Cause:** particles were drawn over the finished view without a test against the scene's depth. Or one depth was
  used for a whole sprite. Or they were stopped only by a coarse cover map.
- **Rule:** hide every world particle at each pixel by its own depth along the view's axis. End falling particles
  where a step crosses the scene's depth near the eye, and use the cover map only off the view.
- **Detail:** D468, D472, D476.

### Impact parts with their own rates
- **Symptom:** splashes' parts fired off out of step ("some of the layers are firing off faster than others").
- **Cause:** the crown, its droplets, the wet spot and the ring were separate emitters with separate rates.
- **Rule:** one impact is one event. Its crown, droplets, spot and ring are born together from it, at its place.
- **Detail:** D459.

### Splashes as fireworks or dust motes
- **Symptom:**
  - impacts looked like "speedy fireworks";
  - bounce droplets hung like "large dust particles".
- **Cause:** lives were shortened, opacity and rims raised, and droplets drawn soft and lit as if glowing.
- **Rule:** keep the measured lifetimes, speeds and opacity (AtmosphereKit impact_splash). Draw splashes as clear water
  with a thin bright rim, lit by the scene's light.
- **Detail:** D454, D463.

### Pixel-size floors that inflate distant particles
- **Symptom:** far droplets and splashes looked too big and hung in the air.
- **Cause:** a floor of one pixel or more on each sprite made distant ones far larger than they are.
- **Rule:** at most a half-pixel floor. Below it, make the sprite fainter by the square root of its share, not
  larger, so particles keep their relative size at every distance.
- **Detail:** D454.

### Sprites that bleed into the next cell, or a darkener painted with the fog
- **Symptom:** the owner, of a soft grey rectangle of stacked bands on a dark carrier deck in a storm: "Why are these
  rain impact sprites showing up?"
- **Cause:** a sprite sheet sampled with plain filtering and full mips lets the filter and the lower mips reach the
  neighbouring cells, and the wet-spot sprite (a darkener, colour 0) was blended with the fog colour mixed in, so in a
  dense storm it drew as a pale fog-grey patch instead of a slightly darker one.
- **Rule:**
  - Sample a sheet's cell only inside it: the mip from the quad's own coordinates, held to where the cell is still a
    few texels wide, and the coordinates kept half a texel of that mip inside the cell.
  - A sprite that only darkens keeps the fog in front of it: write no colour, only `alpha * (1 - fog)`.
  - Drop a far sprite rather than inflate it to a minimum pixel size with a low mip.
- **Detail:** D478.

### A crown drawn facing the camera
- **Symptom:** the owner: "The sprite crown of the impact splash looks either rotated 90-degrees to the right, or in a
  direction other than splashing away from the direction of impact."
- **Cause:** a splash crown (a sprite with an up) was drawn on a quad facing the eye, its up the view's up, so looking
  down or rolling the view laid it sideways.
- **Rule:**
  - Draw an asymmetric sprite that belongs to a surface as an axial billboard about the surface's normal.
  - Mirror it for variety; never rotate it.
  - Fade it when it is seen along its axis.
  - Find which emitter draws a fault by turning each one off in turn before changing any.
- **Detail:** D478, D483.

### One implementation per effect at a time
- **Symptom:** the owner: "We shouldn't have any of our older effects layered in with the imported AtmosphereKit
  effects."
- **Cause:** a new effect was added behind its own switch, but the older one it replaced kept drawing in the same
  place (the fog pass's rain rings on the sea under the kit's rings).
- **Rule:** when an effect is replaced, the new one's switch also turns the old one off where the new one draws; the
  old one is only the new switch's off state, never drawn with it. Audit every pair when adding one. Exceptions are the
  user's explicit choices (there, the old one is the default and the new one stays off).
- **Detail:** D479.

### Falling water drawn as grey or white sprites
- **Symptom:** the owner: "The run-off droplets might be a little too big, and a little too opaque. Can we get rain and
  run-off to have more of a reflectiveness and transparency, like the current wetness shader on the camera?"
- **Cause:** the particle pass had no copy of the scene, so drips were drawn as lit sprites, widened (three sizes) and
  made more opaque to be seen at all.
- **Rule:** draw falling water as clear water: a low body alpha, a thin Fresnel rim of the sky and a small glint; keep
  its own tint low and its size the measured one. (D480 also bent the view behind each drop through it; D487 dropped
  that, see "Refraction through thin falling water".)
- Use one function for every water sprite (rain, drips, droplets, crowns, splashes), each giving only its thickness,
  so their looks cannot drift apart.
- **Detail:** D480, D484.

### Particles seen through walls
- **Symptom:** the owner: "The rain streaks and its impacts should not be able to be seen through objects", and "I've
  been able to see streaks and impacts through walls of buildings and sandbags."
- **Cause:** the particles are drawn at the frame's end and hidden by the view's depth read then. On foot the game had
  cleared that depth for its first-person weapon, so it held only the weapon, and every streak and splash passed the
  test. The fog pass had already met this (it reads a copy of the world's depth from before the clear).
- **Rule:** depth-test every world particle against the current frame's full scene depth, as it was before any pass
  cleared or replaced it (the nearer of that copy and the live depth, so the weapon still hides them). The simulation's
  depth checks read the same. Check a host's depth at the moment the particles draw, not at the moment it looks right.
- **Detail:** D489.

### Impact layers on top of each other
- **Symptom:** the owner: "The rain impact effects still look a bit too blob-like, as if all the layers (crown,
  splash, bounce, etc) are all directly on top of each other."
- **Cause:** the droplets were painted inside the crown's own sprite, with its centre, its life and a fifth of its
  size, so they rose 1 to 4 cm and never left it. Every layer was also scaled by one factor (0.4 x 1.25).
- **Rule:** keep each layer of an impact its own particle with the kit's own numbers: the spot and ring on the
  surface, the crown at the rim, the droplets thrown at their measured speed (1.6 m/s up a 50 degree cone, gravity
  9.81) so they land some 10 to 20 cm out. Their speed is what separates them; do not fake it inside another layer.
- **Detail:** D488.

### Refraction through thin falling water
- **Symptom:** the owner, looking down at a carrier's deck by its davits in a storm: "rain now looks like larger white
  streaks, and there's some sort of ghosting/shadow of the Davits. What's going on here?"
- **Cause:** each drop sampled the scene's copy up to 3.5% of the view's height away. Near streaks cross a dark
  davit and a bright sky, so they drew a dark copy of the davit over the sky. Their high opacity (up to 0.8) of that
  sample and the sky's rim drew them as wide white bands. Turning off the stretch or the eave drips changed nothing;
  turning off the bending removed both. The streaks were also drawn 2.5 times the measured 4 mm, which widened the
  bands; they are back at the measured width, kept seen at a distance by a pixel floor that fades them.
- **Rule:** do not bend the view through thin particles. The owner: "Or we remove the bending all together." Draw
  clear water as a low body alpha, a subtle Fresnel rim of the sky and a small glint. If bending is ever brought back,
  clamp its offset to a few pixels and reject a sample whose depth is much nearer than the drop.
- **Detail:** D487.

### Wet looks on porous or fabric surfaces
- **Symptom:** the owner, of sandbag walls in the rain with white blotchy patches on their tops: "Let's also skip
  sandbags getting the wetness shader. They'll just keep their dark tint when wet."
- **Cause:** the white patches were the screen-space puddles: any flat, level face open to the sky got a puddle
  mirroring the bright sky, and the bags' flat tops are level. The wet looks (puddles, sheen, the walls' film and
  beads) do not know what a surface is made of.
- **Rule:** porous or fabric surfaces (sandbags, cloth, canvas) only darken when wet: no puddles, film, beads, runs or
  sheen. Mark them in the surface mask with their own value (here a half in its alpha), apart from the fences' "no
  run-off" (which keep their sheen), so each class gets exactly the looks it should.
- **Detail:** D485.

### Puddles on vehicles
- **Symptom:** the owner: "The jeep's hood and windshield looks like a puddle on the vehicle. Puddles should not be
  able to form on vehicles."
- **Cause:** the puddle test used only the depth's flatness and slope, so any flat, level face qualified.
- **Rule:** puddles form only on the ground. Mark what is not the ground (vehicles, foliage, fences) in a mask from their
  own draws and keep puddles, their reflection and rings out of it.
- **Detail:** D481.

### Falling snow that does not match the measured look
- **Symptom:** the owner: the original's snowfall looks "transparent, bright, and large", and "I don't recall the
  massive horizontal particles blasting across the ground". Ours showed a bright band of long white streaks along the
  ground from the middle distance to the horizon.
- **Cause:** three departures from the measured draw. The flakes were lit by the scene's fog colour, not the measured
  ambient fog colour and the scene behind them; their sprite's own alpha (a soft mask) was not used, so each flake was
  a hard, even disc; and an emitter of blowing snow hugging the ground was drawn that the measured system does not
  have.
- **Rule:** draw only the emitters the measurements show. Take each one's opacity, colour inputs and mask from the
  measured draw, term by term, and check the result against the measured share of pixels it brightens. Keep any
  extra emitter behind a switch that is off.
- **Detail:** D502.

### Falling snow that seems to draw behind things
- **Symptom:** the owner: "snow is absolutely rendering behind terrain and objects/buildings", and "The snow particles
  look like they are drawing behind the ground tracks": flakes showed against the sky but seemed to vanish in front
  of the ground, walls and a tank, and a dark bare patch with glass-like shards lay beside the tank.
- **Cause:** not the depth test. A debug view colouring each flake by the test's verdict (drawn or hidden) showed
  the flakes in front of the hut, the fence, the tank and the hill all drawn, and only those behind them hidden. Two
  other things made them look hidden: the flakes were lit by the emissive terms alone (the ambient fog colour and the
  scene behind raised to the fourth power), with the measured shader's lit part missing, so over anything darker
  than the sky a flake added almost nothing; and a vehicle's lee in the cover map killed the flakes before they
  reached the ground and left the ground bare beside it, its edge cut in texel steps.
- **Rule:** before changing a depth test, prove it: colour every fragment by the test's verdict and look at things
  in front of and behind geometry. Then check that every lit term of the measured shader is present, and judge a
  particle's visibility over dark surfaces, not only against the sky. Keep moving objects out of a static cover map.
- **Detail:** D507, D510.

### Blocky snow on thin tops from a cover map's nearest texel
- **Symptom:** far fences, sandbag walls and a tank's tracks carried blocky white half-metre blocks and stairs.
- **Cause:** whether a point lay on a top was read from the cover map's nearest texel, so on a rail or a wall
  narrower than a texel the answer flipped texel by texel.
- **Rule:** never threshold a coarse map's nearest texel for a per-pixel look. Blend the neighbouring texels' answers
  (each a smooth closeness, not a yes or no) at a lookup pushed by a world-scale noise.
- **Detail:** D508.

### Measured flake counts read as densities
- **Symptom:** densities taken from a capture's on-screen counts gave near flakes far too many or too few, and
  matching the counts doubled how much of the view the snow brightened.
- **Cause:** the spec divided the counts in each distance band by a whole sphere's volume; a camera sees only its
  frustum's share of it (at a 120 by 72 degree view, about a fifth). And a capture's counts include flakes too faint to
  change a pixel, so matching every counted flake at the measured opacity over-brightens.
- **Rule:**
  - Turn on-screen counts into densities with the frustum's volume per band, at the capture's own field of view.
  - Match the visible measure (the share of pixels brightened and the frame's gain) before the raw counts; check both
    in the same view (an open view and a partly blocked one differ several-fold).
- **Detail:** D511.

### Snowflakes that looked different against the sky and the ground
- **Symptom:** "snow particles still look different against the sky vs in front of terrain and objects": long bright
  diagonal streaks against the sky, faint dots over the land.
- **Cause:** three things at once. A flake's colour took a measured shader's 5.5 c^4 of the scene behind on this
  view's own values: against a bright sky some 5.5 c^3 times the scene, over darker ground next to nothing. A random
  stretch of up to 13 widths made the bright ones long. And a second, older flake layer in the fog pass (a cylinder
  26 m out) showed only where the view reached past it: the sky and far land.
- **Rule:**
  - Take a measured look as its measured outcome on the screen (here a flake at full opacity 1.5 to 4 times the
    luminance behind it), not as a formula whose inputs are another renderer's values.
  - Check it per region: the share of pixels brightened and their median, in the sky and on the ground of one view.
  - One system per effect: a fallback layer that is only seen past a distance is seen against the sky alone.
- **Detail:** D538.

### Grass that stayed tan under the snow

A recolour keyed by texture missed a second plant material: the undergrowth drew from two atlases, and the one tagged
as foliage (for a dusting of snow) was skipped by both the white and the tint swap. Log which shaders a swap actually
reached before tuning colours. Then check what the tan pixels are: by the hut they were not plants at all but the
terrain's grass layer seen through the gaps in the lying snow, so whitening every plant did not change them.

## Lens

### Refraction in lens frost
- **Symptom:** the frosted corners made "everything look rippled".
- **Cause:** the view was bent through the frost's relief.
- **Rule:** lens frost is a layer over a gentle blur with no refraction. Do not light it from the scene around it
  (see "Lens frost lit by its surroundings").
- **Detail:** D455, D464.

### Lens frost lit by its surroundings
- **Symptom:** the owner: the frost "Looks like it's making the player hands/weapon meshes transparent", and it was
  "Too faint". Over the hands and the gun in the corners, the snow-covered ground showed through.
- **Cause:** the frost was an almost opaque white layer whose brightness came from a wide look at the view round each
  pixel. Over a dark object near the edge, that brightness was the bright ground beside it, so the object seemed to
  be see-through. The layer also reached only half way in, far less than the measured frost.
- **Rule:** draw lens frost as measured: an edge mask times the frost amount through the growth texture, the view
  under it softened (or bent, if the user wants it), and a fixed frost colour at the measured low opacity. Never fill
  a lens layer with light taken from the neighbouring pixels: it copies the background over whatever is in front.
- **Detail:** D505.

### A too-fast lens drop clock
- **Symptom:** lens drops were "warping around like they are rain drop impacts".
- **Cause:** each drop's turn was 3.3 s with a fifth shown, so drops popped every half second, and runs slid fast.
- **Rule:** a drop lands quickly, sits still for seconds, and dries slowly. Runs slide slowly.
- **Detail:** D461.

### Edge blur from sharp texel rings
- **Symptom:** the storm's blurred corners showed two or three sharp copies, read as ghosting or ripple.
- **Cause:** two rings of eight unfiltered texel reads.
- **Rule:** blur with many filtered reads spread over the disc (a golden-angle spiral), never a few sharp rings.
- **Detail:** D460.

### Beads on the lens instead of in the world
- **Symptom:** the camera's view looked "far too busy", an even field of drops over the sky.
- **Cause:** beads meant for surfaces were laid on the lens.
- **Rule:** beads belong on wet surfaces in the world. The lens gets few, larger drops, or the old calm look.
- **Detail:** D453, D458, D462.

## Surfaces

### A road mask turned by noise
- **Symptom:** roads' edges under snow wobbled and scalloped.
- **Cause:** a disc of looks turned by a world noise moved each edge contour with the turn.
- **Rule:** read masks smoothly (mips and a cubic B-spline at the footprint's mip). Keep edge breakup gentle and at
  the world's scale.
- **Detail:** D456.

### Lying snow as one flat colour
- **Symptom:** a full snow cover read as grey fog over the ground ("snow, not grey fog").
- **Cause:** the cover was a single lit colour with no surface detail, and its edge a threshold of a smooth amount.
  (The hard stepped line seen with it was another fault: "A snow shadow longer than the snow's lean".)
- **Rule:**
  - Edge the cover with a world-space scatter texture against a slope of 8 (the kit's §3.2), so the edge breaks into
    patches and joins up as the cover grows.
  - Give the snow its own normal (and wind-swept drifts when it blows), triplanar on slopes, and light that relief
    even under an overcast (the sky is brightest on the sun's side).
  - Let a thin layer show the ground's grain through it, fading under as it deepens.
- **Detail:** D494.

### A snow shadow longer than the snow's lean
- **Symptom:** in a blizzard a long bare patch with a hard, stepped edge lay beside a parked tank (taken for a cover
  edge or a road edge).
- **Cause:** the cover map looked along a lean made up from the wind's speed (up to 4 m a metre), more than twice the
  flakes' measured lean (6.5 m/s sideways over 3.6 m/s down, about 1.8), so the tank's lee reached 11 m and showed the
  hull's stepped outline.
- **Rule:** take the precipitation's lean for cover from the same measured drift and fall the particles use. When an
  edge looks wrong, turn the suspects off one by one before adding more softening.
- **Detail:** D497.

### Snow appearing at once under a destroyed roof
- **Symptom:** none yet; caught in design ("interiors under destroyed roofs build up over time").
- **Cause:** the regional cover map grows everywhere, and the per-pixel cover test only holds it off while a roof
  stands, so the floor of a destroyed building shows the full cover the moment the roof goes.
- **Rule:** keep a fine, persistent map near the eye of the snow fallen since each place was last under cover (for
  more than a moment, so walkers do not clear trails), and cap the lying snow there by it.
- **Detail:** D495.

### A bare, stair-stepped square in the snow from a cover map
- **Symptom:** a sharply cut rectangle of bare ground in full snow cover, its edges zig-zagging in half-metre steps.
- **Cause:** the persistent shelter map judged cover from the terrain's height, so on a pad or deck standing over the
  terrain it took the pad itself for a roof; and it was read at its nearest texel, so its edge showed every texel.
- **Rule:** let a coarse map only add what the per-pixel cover test cannot know (history: how long since the roof
  went), never overrule that test where it can see the place is open now. Read every cover map with blended texels
  and a noise-dithered lookup, so no edge shows its texel grid.
- **Detail:** D498.

### Blocky snow on vehicles from a top-down cover map
- **Symptom:** a tank's hull and tracks were covered in blocky, stair-stepped white patches in a blizzard.
- **Cause:** the lying snow was laid on every surface the cover map saw as open. The map holds the top of whatever
  stands over each half-metre texel, moving vehicles included, so on the vehicle's own faces the test passed and
  failed texel by texel.
- **Rule:** a coarse top-down cover map is for the static world. Mark vehicles and other moving objects in a
  per-pixel mask and keep the ground's lying snow off them until they have snow of their own.
- **Detail:** D504.

### Brightness in the wrong units
- **Symptom:** the even snow cover, meant to be lit by the sky, came out dull grey (about a third of the sky's
  brightness).
- **Cause:** its sky light was taken before the view's exposure while the rest of the scene's light was after it.
- **Rule:** before mixing two light terms, check they are in the same units (both exposed, or both not). Compare a
  test pixel's value with the sky's value at the same place.
- **Detail:** D500.

### Debug views and missing textures that look like bugs
- **Symptom:** snow cover tinted bright green with magenta patches in a test shot.
- **Cause:** a temporary debug view (light terms written straight out as colour) left in a test build; the same
  look comes from a texture bound to the wrong slot or read in the wrong channels.
- **Rule:** keep a spec of every data texture's slot, format and channels, and check it at build time (shader
  bindings, data files, the backend's table) and at run time (what is bound). A texture missing or not as the spec
  says gets a neutral texel (flat normal, nothing), never a debug colour. Screen every test shot for saturated
  green or magenta and for long straight or stair-stepped edges before anyone looks at it.
- **Detail:** D498.

### Test shots that do not show what the player sees
- **Symptom:** a test window with another field of view and window mode than the owner's; one run with no snow at
  all, because the fog shader failed to compile in the game though it compiled standalone.
- **Cause:** a test profile from an older template (default field of view, borderless fullscreen), and shots taken
  without reading the run's log.
- **Rule:** test with the player's own field of view and quality, windowed at one fixed size, and only the switches
  under test; fail a run whose log shows a shader compile error before looking at its shots.
- **Detail:** D498.

### Facets from depth-derived normals on terrain
- **Symptom:** snow and wetness showed the terrain's triangles as facets.
- **Cause:** facings taken from the view's depth or a bilinear heightmap follow the mesh's triangles.
- **Rule:** take the terrain's facing from a smooth heightmap fit (a cubic B-spline and its derivatives), and what
  stands on it from smooth tops.
- **Detail:** D438, D442.

### Mesh wetness in raw UV space
- **Symptom:**
  - on a sniper rifle, beads and runs had a different size and direction on the scope than on the receiver below it;
  - blotchy patches;
  - a weapon's wetness read flat.
- **Cause:** beads and runs were laid in each texture's UVs, whose scale and direction differ per part and per
  model. A first-person weapon or a vehicle may also be modelled at its own scale.
- **Rule:**
  - Size beads and runs in metres: bake each texel's place on the mesh, and take a texel's metres from it.
  - Run along the world's down as it crosses the texture.
  - Give each item a size factor in a table, so a drop is the same drop on every model.
  - Make the runs more and faster in heavy rain.
- **Detail:** D470, D474, D477.

### Replacing a look the user liked
- **Symptom:** after the weapon's wetness was replaced by the walls' model, the owner: "The wetness on the weapons
  should look 3D like the previous beaded shader", then "Maybe we should just stick with the previous weapon wetness,
  and instead just improve it".
- **Cause:** a working look was swapped out to fix its scale and direction, and its 3D look was lost.
- **Rule:** fix a liked look's faults in place: keep its shapes and shading, and change only its size (metres from a
  bake of the mesh), its run direction (the world's down across the texture) and its pacing (by the rain).
- **Detail:** D470, D473, D477.

### Beads on a vehicle's controls
- **Symptom:** the owner: "Let's keep the beads off the steering wheel though".
- **Cause:** the vehicle's wetness is drawn into its texture, so its cabin parts (the wheel, the dashboard) got beads
  as its outside did.
- **First fix, wrong:** beads were kept off what lay within 1.1 m of the eye, in the mesh's frame. The owner: "the
  beads are still on the jeep's steering wheel, but now missing from the body/hood of the vehicle". The wheel is its
  own part with its own matrix, so its vertices sit near its own origin, not near the eye; the bonnet in front of the
  seat was within the reach.
- **Rule:** choose clear zones by the model's part, never by the eye's distance. List the control parts (a steering
  wheel, a stick) by their part number, and put a box in the main part's own frame round a dashboard or a cockpit's
  inside that is one with the body. Bake that mark into the texel's data; there it only darkens.
- **Detail:** D482.

### Beads and runs on wood
- **Symptom:** wooden stocks, fore-ends and grips carried glassy beads and runs like the metal.
- **Cause:** the new mesh-space layer took the beads off warm colours, but not its runs, run heads and shadows.
- **Rule:** wood gets only the wet darkening (the old rule: "the wood of weapons don't get the shader, they just get
  the darker tinting"). Tell it as the old shader did, by its colour: red well over green, green over blue (skin is
  caught the same way). Metal gets the full beads and runs. A normal map cannot be told this way; keep its relief
  faint.
- **Detail:** D217, D473.

### Beads on the first-person weapon from the world pass
- **Symptom:** the held weapon was covered in an even field of round beads, like a hammered finish.
- **Cause:** a world-space bead pass reached the weapon drawn in its own depth range, and the weapon's own copy
  added a grid of beads.
- **Rule:** keep world beads off what is within a metre or so of the eye. Wet the weapon in its own mesh space
  (above).
- **Detail:** D458, D470.

### Run-off on fences and foliage
- **Symptom:** a corrugated fence's face was covered in white beads and streaks ("fences and trees shouldn't get the
  run-offs").
- **Cause:** the wall film and beads went on every steep face, and drips on every edge.
- **Rule:**
  - Keep a mask of the things that get no run-off (fences, trees, palms, undergrowth).
  - Use it for the film, the beads and drip placement.
  - Leave those things in the cover map and keep their general wet look.
  - Bridges and other overhangs still drip.
- **Detail:** D475.

### A height test that hides thin plants far off
- **Symptom:** grass drawn white in snow looked neon green and brighter than the snow ("Grass looks neon green, not
  painted white."), though the fixes for its tint and brightness were on.
- **Cause:** those fixes found the grass by a mask, and the mask's plants went through a test that took anything
  within some centimetres of the terrain's heightmap for the ground. The test widened with distance (the drawn terrain
  strays from the heightmap far off), so past a few metres a whole blade of grass counted as ground. It was tuned on
  close views only.
- **Rule:**
  - Do not tell plants from the ground by height alone when the plants are about as tall as the test's margin.
  - Apply such a test only to the effect it protects (here the dusting), not to every user of the mask.
  - Check a look at the distances the player sees it from, not only up close.
- **Detail:** D447, D448, D526.

### Correcting a colour on screen that a shader multiplies in
- **Symptom:** grass whitened by swapping its texture stayed lime; every fix on screen left lime pixels where its mask
  missed.
- **Cause:** the grass shader's colour came from a second texture, a colour map multiplied in, not from the grass
  texture that was whitened. Its constant table named both samplers; nobody read it before patching the result.
- **Rule:**
  - Before recolouring a surface, read the shader's sampler names and how it combines them.
  - Change the colour where the shader takes it (that sample, in that draw), not afterwards through a mask.
  - Measure what is left: the scene's own light can still tint the result, and a screen pass may still be needed.
- **Detail:** D428, D447, D533.

### Whitening a texture that the shader multiplies by a colour map
- **Symptom:** ground and plants drawn white for snow glowed yellow wherever the lying snow was thin, and in a band all
  along the snow's edge.
- **Cause:** the engine multiplies the ground's grass layer by a lime colour map. White times lime is a bright yellow,
  brighter than the snow.
- **Rule:**
  - Do not whiten one input of a multiply; change the product, or leave the input as it is.
  - Let the lying snow cover the ground; do not repaint what it does not cover.
  - Check the moment the snow starts to build, not only full cover.
- **Detail:** D428, D535, D536.

## Sky and cover

### Lightning in snow
- **Symptom:** thunderstorms flashed through a blizzard.
- **Cause:** strikes were not gated by what is falling.
- **Rule:** no lightning while it snows. Gate the strike events, the flash and the thunder together.
- **Detail:** D457.

### Cover from the sun's shadow map
- **Symptom:** rain and snow fell under roofs, or were missing in the open, depending on the sun.
- **Cause:** cover was read from the sun's shadow map, which looks along the sun, not along the fall.
- **Rule:** read cover from a blocker map drawn from above along the precipitation's lean (top heights only).
- **Detail:** D304.

## A dust colour taken as the snow's

**What went wrong:** the wind fog and the flakes' ambient term took a measured "ambient fog colour" mixed from two
captures, a reddish midday value and a bluish night blizzard value. The midday value was the dust's, not the snow's,
so by day the snow's wind fog added a brown cast.

**Fix:** colour the wind fog and the flakes by what the wind carries. Use the measured reddish for dust only. For snow,
use the fog the scene shows. Mix the two by the dust's share of what is carried.

**Lesson:** a measured colour belongs to the weather it was captured in. Before reusing one, check which weather the
capture showed, not only the time of day. Also: an additive fog layer taking a bright daytime fog colour washes the
view out in a clear wind, so a daytime value needs its own check.

## The snow on decks and bridges went with every shot

**What went wrong:** the cover map left out models that had not stood still for a while, and knew a model by its shaders
as well as its mesh and place. A muzzle flash makes the game light the world with other shaders for a few frames. Every
model then looked new, so the map lost it, and the snow that lay on it.

**Fix:** know a model by its mesh and place only.

**Lesson:** never use a shader as part of an object's identity over time. Games swap shaders by the lights near an object,
by distance and by effects. Test anything cached per object while firing and during explosions.

## An object out of view, or not ready to draw, is not an object gone

**What went wrong:** the cover map is made from the frame's own draws. An object that left the view and came back was
treated as new and left out for half a second. An object drawn with a shader for the first time was left out until its
pipeline was built. The snow on both went missing for that time.

**Fix:** remember an object that has been at rest at a place, and accept it at once when it is back there. Do not read a
map that some objects are missing from because they were not ready; keep the last whole one for a short, limited time.

**Lesson:** a missing draw means "unknown", not "gone". Decide for each cache what happens when a draw is not seen.

## Snow ended in straight lines on rocks, and lay on tank tracks

**What went wrong:** on models, the snow was let in or kept out by the facing of each mesh face, so its edge followed the
faces. Snow also lay on tracks and on lower sandbags, with something right above them: cover was only looked for from
0.9 m up, and the tracks were a separate mesh the vehicle rule did not know.

**Fix:** blend the facing over many places near the point, weighted to nothing at the rim. Look for cover close above the
point in the depth buffer, and in the cover map on models only. Treat every part drawn at a vehicle's place as the vehicle.

**Lesson:** a few samples turned by smooth noise do not hide steps; they draw curved ones. Use more samples in a fixed
pattern that fade out at the rim. A coarse cover map cannot answer "what is right above this point" near the side of an
object: it bares the ground round it. And one object on screen may be several meshes; check each part.

## Rain rings never showed on the sea

**What went wrong:** the rings were drawn where the depth buffer says the water is. The sea was not in that depth buffer,
so the test compared the sea's surface with the sea floor and always failed.

**Fix:** find the sea's surface first (its own depth, or its plane), and lay the rings there.

**Lesson:** check which surfaces the depth a pass reads holds. Water is often left out. And test an effect at the distance
it is made for: the first test camera stood 14 m above the water, past the distance where rings fade out.

## A speedup of 14% that was not there

**What went wrong:** the old shaders were timed by setting a debug switch. Setting any debug switch also turned the trimmed
shader variants off, so the old way was slower for that reason alone. The speedups themselves gained nothing.

**Fix:** time the old way against a run with a debug switch that does nothing. The shader speedups were taken out again.

**Lesson:** compare two runs that differ in one thing only, and prove it with a run that should show no difference. Skipping
a texture read does not have to make a shader faster. Keep a speedup only when it is measured.

## Stripes on clouds under a low sun

**What went wrong:** how much cloud lies toward the sun was kept in a volume of height slices and read between two of them.
Under a low sun the light travels hundreds of metres between two slices, so a lit face took in some of the cloud behind it:
none at a slice, most half way between. Each slice drew a stripe. One sample a slice added fainter ones.

**Fix:** read only the next slice toward the light and sample the gap. Take more samples a slice while the sun is low.

**Lesson:** a smooth read between two layers is only right when little changes between them. Measure the spacing along the
light, not along the height. To find which part draws a pattern, switch the parts off one at a time.

## A cloud layer that is never seen

A layer's cover was compared straight with a noise map whose values lie between about 0.3 and 0.6. A cover of 12% asked for
values over 0.88, which the map never has, so the layer was drawn every frame and never showed. Turn a cover into a level by
how much of the map lies over it, and look at each layer alone once before trusting it.

## Cirrus that looked smeared

**What went wrong:** the pattern was bent by reading its offset from a fractal noise map. The map's fine detail is steep, so
neighbouring points were pushed far apart and the pattern was drawn out into swirls.

**Fix:** take the bend from smooth noise of one large size, and draw the fine fibres after it.

**Lesson:** bend a pattern only by something smoother than the pattern. Look at photographs of the real thing first: cirrus
is separate bands of short fibres lying across them, not long streaks over the whole sky.

## High clouds in front of low ones

**What went wrong:** distant low clouds were faded into "the sky behind them", and that sky already had the high clouds
painted in. The fade laid them back over the low clouds. Soft high clouds hid it; sharp ones showed it.

**Fix:** keep the open sky's colour from before the high clouds are painted, and fade into that.

**Lesson:** haze lies in front of a cloud, so its colour must never hold anything that lies behind the cloud.

## Cirrus like combed hair

**What went wrong:** the fibres were drawn by eye from photographs taken at a slant. Seen from below, distance squeezes them,
so they were made far too long and straight: five times as long as wide, where the real ones are under two.

**Fix:** lay the photographs flat first. With the horizon in the picture and the cloud's height known, every point of the
sky has its place on a map. Then put our own pattern through the same view and the same sums, and compare the two.

**Lesson:** judge a flat layer from above, not in perspective. Compare ratios and how detail grows with size first: they
hold even when the camera's zoom or the cloud's height is only roughly known.

## The aurora's grain and stripes

**What went wrong:** the aurora's thin bands were read at points along the ray. Where the steps were wider than a band, some
pixels hit it and others missed: grain with random steps, stripes with even ones. The bands were also far thinner than
real ones.

**Fix:** between two steps the ray crosses the band from one side to the other, so take the band's light between those two
places from its sum, not from a point. Rays finer than a step fade out. The widths are the published ones.

**Lesson:** for a thin sheet, add up what lies between the steps; more steps or more noise only change the fault's look.

The last faint ribs were first hidden with a random shift of the steps, and that showed as speckle. Reading the colour at
the middle of the light within each step, and fading what is finer than a step, took them away with no shift at all.

## The aurora too near, then a slab, then a tube

**What went wrong:** the first aurora stood so near that it seemed to hang over the trees. Moved away, it was a flat slab with
straight edges. Given a bend and fine noise at every step of the march, it was still a smooth tube: the light of all the heights
on a ray is added up, and the noise of the steps cancelled out.

**Fix:** an aurora's light stands in columns, so its detail does not change with the height. Read the folds, wisps and rays
once for each ray of view, at one height, and march only the smooth profiles. The detail stays crisp, and it costs less.

**Lesson:** before adding detail to a volume, ask what adding up along the ray does to it. Let colours of different lines overlap and add;
turning one into the next leaves a stripe between them.

## Brown clouds at night

**What went wrong:** the high clouds had a fixed neutral grey as their least light at night. Beside blue moonlit clouds a
neutral grey looks brown.

**Lesson:** a floor of light needs the colour of the light there is, never plain grey.

## Snow that came and went as the view turned

**What went wrong:** three inputs of the lying snow (what is open to the sky, where the roads are, which lamps light it) were gathered
from what the view drew that frame. Turning on a ship's deck or walking along a road changed them, so the snow changed too.

**Lesson:** anything that decides where snow lies must be kept over the world: carry a top-down map's tops on when they leave the view,
and draw still things such as roads once into a map of the level. A screen-space test may only add detail, never decide.

## Grass painted white

**What went wrong:** grass turned wholly white read as flat boxes, and a per-pixel sparkle on snow read as noise.

**Lesson:** dust plants, do not repaint them. Grass blades stand, so use their height over the ground where leaves would use facing up.

## Smoke trails lost against the sky

**What went wrong:** the sky was drawn several times as bright as the one the game's smoke was made for. White smoke came out no brighter
than the sky, and rocket trails seemed to end a short way from the gun.

**Lesson:** when a new sky changes the scale of the light, scale whatever is seen against it too. If something "disappears", first compare
its brightness with what is behind it.
