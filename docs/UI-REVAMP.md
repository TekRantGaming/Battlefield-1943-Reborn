# The new UI (0.4.8.12)

> [!WARNING]
> **Placeholder, work in progress.** This UI is not final. The screens, colours, fonts, layout and wording below are a
> first pass to try the direction in the game, and any of it may change or be replaced before a release. Please do not
> build on its details yet, and report problems with it as work-in-progress feedback rather than bugs.

TekRantGaming, 15 Dec 2026: "In the local hotfix 0.4.8.12, I want you to replace the UI with our new one ... The entire
onboarding process, the main menu and all of its submenus, and the settings and all of its submenus, the pause menu, the
server browser, all of it ... go with the designs that we've been discussing."

The approved mockups (HTML drawn by Python, rendered to PNG; kept outside the repository):

| Screen | Mockup | Script |
|---|---|---|
| Home | `out/v10_home_document.png` | `menus_v10.py` (on `menus_v6/v7/v8`) |
| Server browser | `out/unified_browser.png` | `unified.py` |
| Pause | `out/v2_pause.png` | `menus_v2.py` |

Every other page (first start, settings, the home's other pages, the pause's pages, dialogs) had no mockup of its own. Each
is drawn in the same language as the three above, by the rules below.

## 18 Dec 2026: version B, "Field glass"

TekRantGaming: "the ... against the black background doesn't really work that well. So maybe we could go back to something
like glass or something transparent", then, of two mockups, "Build version B" and "it's the entire UI I want done in
version B, the whole thing". The approved mockups: `ui-themes/out/v12b_home_field.png` and `v12b_browser_field.png`
(`menus_v12.py`): a cross of the new layout and the released menus (0.4.8.10, without the Christmas theme). One switch,
`kit::kFieldGlass` (launcher_kit.h); false gives the 17 Dec dark film glass back. What it changes:

- **Olive glass you see through.** `kit::glass` and `kit::film` are the released menus' olive (27-31, 29-33, 21-22 at
  about 60 %), the backdrop frosted under every panel (`Glass`; `FilmGlass` too while the menu backdrop is drawn, a
  thicker olive over a match). Cream ink on it, khaki notes.
- **The sky as the released menus graded it.** The backdrop is lighter (.62), less coloured (.62) and warmed (a sepia of
  .26), with the olive shade top and foot and the map grid (64 px at 1080 lines).
- **Paper cards with ink.** `kit::Card` (the game's card paper, else the paper colour) and `kit::Sheet` (a Card under
  Field glass, Glass otherwise) with its inks `kit::kSheetInks` (`kit::paper`). The home's hero, notice, service record,
  community cards and the player's plate, the browser's server card, are sheets. `Paper` and `PaperArt` draw paper
  again, so the pages drawn for the Field Report keep their own paper and ink: `NewUi()` (launcher_season.cpp) no longer
  darkens them, it only turns their black prompt tape into the olive plate.
- **The released marks.** The game's brush lettering (`GameText` kHeadline, from the player's game files; Oswald until
  they are found) for headings, the home's rows, REBORN, the map names and the primary buttons; the primary colour
  (`glass::kYellow`, the name kept) is the field's green with cream (`kOnYellow`) and a darker under edge; the selection
  (`SelectedRow`) green with the red tab; Quick Play a paper row with the red tab; the inked stamp. `glass::kAccent` is the
  lighter green of a focus ring or a small mark on the glass.
- **Server Browser goes straight to the list** (TekRantGaming: "we no longer need this pop-up selection screen ... when
  clicking into the server browser ... it still has use potentially for the quick play"): the server type page is
  Quick Play's only (`OpenModes`); the browser's kinds are its Style filter. "Two ways to play" still comes first, once,
  for a player who never heard it.
- **"Two ways to play" in the first start: Continue after 5 seconds** ("Can we make it skippable after 5 seconds have
  passed?"): A waits `kBriefingSkipAfter` from the page coming up, the prompt counting down ("Continue · 4"); once
  passed it stays open (Back from Ready does not wait again). Quick Play's and Server Browser's copy keeps Skip at once.
- **The browser by controller** (TekRantGaming: "really controller friendly ... buttons that make sense for the
  controller to get to the filters"): X searches at once (the on screen keyboard; on LAN it asks the network again),
  Start goes to the filters and back (D-pad Left too; from the pause, where Start closes the pause, Left is shown), LB
  and RB the style, Y saves. In the filters: Up and Down take the style buttons as one row (Left and Right along it),
  A chooses, X clears every filter and the search, B or Start back to the list. The sort is a row of the filter column
  too. The list refreshes itself, so no button for it.
- **Bots** as the release has them: the count in brackets before the players, "(62) 0/64", and a Bots column of Yes or No.
- **Pinned servers** (TekRantGaming: "pin a server so that it shows up at the top of the server browser in its own little
  area ... events or community nights"): a Pinned group over Reborn Official, green glass, a pin by its name; the
  owner's line in place of the maps on its row, and on its card with the time the pin has left. Backend: manager.py
  pin, unpin, pinned (docs/OFFICIAL-SERVERS.md).

## 18 Dec 2026: the light Christmas dress (Field glass saved)

TekRantGaming: "save the current UI that you've made, because we will be going back to it after Christmas. But we now
need just a light Christmas theme". Field glass is saved as the local git tag `ui-field-glass-2026-12-18` (commit
f76a07081), and the dress is one switch over it, `kit::kChristmasLight` (launcher_kit.h): false after Christmas gives
Field glass back exactly. With it on, Field glass keeps its colours and layout and gets: snow falling over the sky
(half the old season's flakes, fainter; `ChristmasSnow` from SoftBackdrop), snow lying along every big panel's top
edge (`ChristmasTop` from Glass and Card, panels over 120 x 80 units, a panel inside one dressed already skipped), and
one string of lights with holly on the home's Quick Play card (`ChristmasGarland`; its typed slip moved down under the
lights). The old "Silent Night" look (the night backdrop, the cranberry and midnight recolour, lights on every rail)
stays the Field Report menus' only. Dev builds: BF_DEV_MENU_SEASON=off shows Field glass without the dress.

## 17 Dec 2026: dark, readable, controller first

TekRantGaming: "The light mode that we've kind of went with isn't hitting it ... you were right when you first showed me
the kind of darker mode". The approved mockups: `ui-themes/out/v11_home_dark.png` and `v11_browser_dark.png`
(`menus_v11.py`). What changed, on top of the rest of this file:

- **One dark surface.** The front end's glass (`kit::glass`) is the film's warm dark glass now, with cream ink; the backdrop
  under it is dimmed (brightness .42) with a deeper vignette. Ink on a yellow surface (Quick Play, the primary buttons, a
  chosen answer, Resume, the selected style chip) is `glass::kOnYellow`. The old pages' paper colours map onto the dark
  glass in `NewUi()` (launcher_season.cpp); a solid fill in the old dark ink there is a warm band, not cream (`fill`).
  The light glass in the rest of this file is history.
- **Text big enough from a sofa.** `kit::TypedScale` draws every font's small sizes larger, the smaller the more: a size
  of `u` stage units under 14 is drawn at `7 + u/2` (9.5 at 11.75, 11 at 12.5, 13 at 13.5); 14 and up as set. It is
  applied wherever the kit draws or measures text (`PixelText`, `AddText`, `TextWidth`, `Spaced`, `SpacedWidth`,
  `Wrapped`), and the pages' own `d->AddText` calls go through `kit::AddText`, so a layout measured by width still fits.
  Text was already made at the display's pixel density (`MatchTextToDisplay`, Windows scaling); the stage scales with the
  window (1280 x 720 units).
- **The controller.** A held direction repeats (after 0.38 s, 13 a second); LT and RT (Page Up and Down) move a page in
  the server list and the settings. The server browser's top bar (search, the event on now, the sort) is reached with Up
  from the first server; A on the search opens the **on screen keyboard** (`game_menu_keys.inc`; a keyboard types
  straight in, Ctrl+F or / goes to the field).
- **Settings: the approved layout, searchable.** The tabs, their order and Graphics' four pages are the settings
  cleanup's (docs/SETTINGS-LAYOUT.md, approved 16 Dec; a placement table of this branch was dropped for it in the merge).
  On top of it: Y (Ctrl+F, /) **searches** every tab's rows, Graphics' pages included, with the on screen keyboard for a
  controller; B empties the search, LB and RB go back to the tabs. On Graphics, while changes wait, Y stays Apply as
  approved (the prompt strip says which), and the keys ask Apply or Discard first. A row changed from the search
  applies at once, as on the other tabs.

## The language

Two surfaces, one system.

- **Light glass ("onionskin")**: the front end. Home, first start, settings, stats, news, report, help, every page reached
  from the home. Cream frosted glass over the menu backdrop: the backdrop shows through, blurred; a faint paper fibre is laid
  into the glass; dark ink text.
- **Dark glass ("film")**: the server browser and everything over a live match (pause and its pages). The Colour Film
  palette: warm near-black glass, film-white text, yellow selection.

The look is kept quiet on purpose: no tape, torn edges, coffee stains, paper clips or "TOP SECRET". The wartime-paperwork
feel comes from four things only: the paper fibre in the glass, typewriter type for filled-in details, the Quick Play
picture as a recon print (typed slip, coordinates, print border), and the inked EARLY PLAYTEST stamp.

### Colours

| Token | Value | Use |
|---|---|---|
| glass | rgba(236,230,216,.82) | light panels (list panels .86) |
| glass edge | rgba(255,255,255,.40) 1 px, top highlight .50 | every light panel |
| ink | #1E1B16 | text on light glass |
| ink2 | ink at 62% | secondary text, notes |
| rule | ink at 13% | separators |
| film glass | rgba(26,22,18,.80) / #2A241E rows | dark panels |
| film | #F5F1E6 | text on dark glass (secondary 60%) |
| yellow | #F2C230 | the primary action, the selection |
| red | #B3202D on light, #C8202F / #FF8A7E on dark | warnings, notices, Quit, the stamp |
| green | #2E7D46 on light, #6FCF8A on dark | "up to date", success |
| link | #2F6F95 on light, #9CCFE6 on dark | addresses |

The backdrop under light glass is softened: brightness .8, saturation .9, a vignette at the edges, so nothing on screen is
near pure white (the "flashbang" worry). Pages fade in from black after a loading screen.

### Type

- **Rows, headings, buttons:** a condensed sans: Windows' Bahnschrift where the PC has it, else our Oswald.
- **Typewriter:** Special Elite (ours): notes beside rows, small labels, card footers, the rank line, the version, the
  players online, coordinates.
- **Stamp:** Big Shoulders Stencil (ours).
- Numbers are tabular wherever they line up in columns (the browser).

### Pieces

- **Panel:** glass, 10 px corners (at 1080 lines), 1 px edge, soft shadow under it.
- **Menu row:** icon, label, note (typewriter, right aligned) in fixed columns. The selected row: a lighter fill, a 5 px
  yellow edge on its left and a 2 px ring.
- **Primary button:** yellow, ink text, its button glyph.
- **Prompts:** at the foot of the screen on small dark glass plates: the glyph, then the label.
- **Tabs:** LB / RB either side; the open tab underlined in yellow.
- **Option row (settings):** label left, value right with < > on the selected row; sliders as a thin track with a yellow
  fill.
- **Dialog:** a glass card in the middle over a darkened screen, its actions as prompts.

## How it is built

The switch is `kit::kNewUi` (`bf/src/launcher_kit.h`). The pieces live in the kit (`launcher_kit.h` "the new UI's pieces"):

| Piece | Call |
|---|---|
| backdrop | `kit::SoftBackdrop(d, size, u)` (MenuBackdrop and kit::Backdrop call it) |
| light panel | `kit::Glass(d, a, b, u [, kit::glass::kTintList])` |
| dark panel | `kit::FilmGlass(d, a, b, u [, kit::film::kRow])` |
| prompt plate | `kit::Plate(d, a, b, u, hovered)` (PromptStrip draws on it) |
| selected row | `kit::SelectedRow(d, a, b, u [, dark])` |
| primary button | `kit::PrimaryButton(d, a, b, u, style, button, key, label [, size])` |
| progress / slider track | `kit::Track(d, a, b, fraction [, dark])` |
| paper fibre on a picture | `kit::Fibre(d, a, b, u, alpha)` |
| colours | `kit::glass::k*` (light), `kit::film::k*` (dark) |
| fonts | `f.ui_bold` (Oswald Bold: headings, buttons, row names), `f.ui` (Oswald Medium: lesser rows), `kit::BodyFont()` (paragraphs), `f.typed` (Special Elite: notes, eyebrows, footers) |

The shared frame of the menu pages is in `game_menu_home.inc`: `MenuBackdrop`, `MenuChrome` (logo, the player's glass
card, the players online on a plate), `MenuFoot` (the version plate and the stamp), plus `Sentence()` (labels kept in
capitals for translation, shown in sentence case), `RowIcon`, `CommunityCard`.

Every page is also recoloured centrally each frame (`kit::ChristmasColours`, which under `kNewUi` runs `NewUi()` in
`launcher_season.cpp`): the Field Report greens become the yellow, the olive darks the film's warm near-black, the
paper the light glass, the inks and rules the new ink. So a page not yet redrawn still reads in the new palette. A
page is "done" when it draws with the new pieces directly (no torn paper, tape, stencil, brush lettering or numbered
rows), in sentence case, at the layout rules above.

Rules for every page:
- The Stage is 1280 x 720 units (`st(...)`, `st.P(x, y)`); the mockups are 1920 x 1080, so mockup px x 2/3.
- Margins 43 units left and right; the frame's logo at the top left, the player's card at the top right (y 20 to 72);
  content from y 91 to 659; prompts at y 669 (bottom left), the version and stamp at the bottom right.
- Text on light glass: ink / ink2 / ink3; on dark glass: film text / text2 / text3. Never cream text on light glass.
- The selected row: `SelectedRow`. Hover: a faint white (light) or kRowHover (dark).
- Headings: `f.ui_bold`, sentence case, 24 to 45 units. Eyebrows and notes: `f.typed` 9.5 to 10.7 units, sentence case,
  no letter spacing.
- Dialogs: dim the screen (14,16,18 at about .6), a `Glass` card in the middle, its question in `f.ui_bold`, its
  answers as `PrimaryButton` (the safe or main one) and a plate button.
- New text goes through `TR()` like the rest (English is the key); add it to `bf/lang/keys.json` and the five
  translations.

Test screenshots (bf-dev builds): `BF_MENU_PAGE=<page>` (and `BF_MENU_TAB=<n>`) opens a page at once: settings,
private_match, stats, achievements, leaderboards, unlockables, help, controls, credits, projects, report, modes,
servers, update, language, files, name, setup_settings, prompts, voice, briefing, allset, news, quit
(`GameMenu::DevMenuPage`).

## What changed in each screen

- **Home** (`game_menu_home.inc` MenuPage): redrawn to the approved mockup. One light glass list (Quick Play as the
  yellow primary, the rows with line icons and typed notes, News, Update, Report and More from TRG under a rule, Quit
  in red), the Quick Play card as a recon print (a typed slip, the map's coordinates, a print border; the server's
  kind, the map, the server and its players and ping), the playtest notice strip, the service record (a serial number,
  score and hours in wells, the rank's track), Discord and Steam as cards with a footer. The frame (MenuChrome,
  MenuFoot) is shared by every menu page: the logo, the player's glass card with the players online on a plate beside
  it, the version on a plate and the stamp, small, at the bottom right.
- **Server browser** (`game_menu_browser_new.inc`): the unified list. Reborn Official servers pinned in their own
  red-edged group at the top, community servers under them (the Reborn, Community and Favourites tabs are gone, as
  is the trusted community group). The filters in a column: Style (All, Classic, Reborn Ops; LB and RB too), Show (Has
  room, Has players, Events only, Favourites only, the size when servers bigger than 24 are listed), Region (when
  servers say theirs), Elsewhere (LAN, Direct connect). Left on the d-pad goes to the filters, right or B back to the
  list. The chosen server on a card at the right: its map, name, kind, description, six wells (players, bots, ping,
  ticks, next map or round, region), Join (or Join queue, Full, Needs update) and Save (the favourite). The mockup's
  Mode filter (Conquest, CTF) is not there: the server list does not say a server's mode yet.
- **Pause** (`game_menu_pause.inc` PauseNewUi): the approved mockup. A dark film column at the left with the match
  (its kind, the server, the map, minutes in the field, players), Resume as the yellow primary, My Squad, Change Team,
  Scoreboard, then Settings, Controls, Leaderboards, Achievements, Report an issue, then Exit game and Redeploy in red
  with their notes; "The match keeps going while this menu is open." over the prompts (Y opens the scoreboard). The
  map or the field report on a film card at the right under LB and RB. No player card over a match.
- **Onboarding** (`game_menu_setup.inc` SetupFrameNewUi): the steps on light glass as the home's list (numbered: they
  are a sequence), the done ones ticked green, the page on glass; chosen cards marked in yellow.
- **Dialogs**: the shared question (QuestionNewUi) is a glass card over a dimmed screen, its answers two buttons (the
  chosen one yellow); the pause's question card and the green buttons (GreenButton) are the yellow primary button.
- **Every other page** (settings and its tabs, custom match, the progress pages, help, news, report, unlockables, the
  server type page, the join pop-ups): through the kit's restyle and the palette pass. The paper is light glass, the
  dark rails film glass (kit::Rail), headings Oswald in sentence case, typed captions in sentence case without the
  wide spacing, the old selection green the film's dark ink with its cream text, the go-on green the yellow, the
  numbered markers gone where the rows are no sequence, the prompts on plates in sentence case.
- **Christmas**: the Christmas look (snow, lights, the red and gold recolour) is off under the new UI; the Christmas
  music and the Christmas Event card and servers stay.
- **Fonts**: the typed captions are Special Elite (Apache 2.0, `bf/fonts/SpecialElite-LICENSE.txt`) and the stamp Big
  Shoulders Stencil (OFL, `bf/fonts/BigShoulders-OFL.txt`), converted unchanged from the mockups' web fonts; without
  them the captions fell back to Courier New.
- **German** keeps its labels in capitals (its nouns are capitalised; a sentence made small would lose them).
