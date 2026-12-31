# Translating our menus (brief for each translator)

You translate the English texts of 1943 Reborn's own menus (a fan-made PC revival of the 2009 Xbox 360 game
Battlefield 1943: a WW2 Pacific shooter, Americans against Japanese, on Wake Island, Iwo Jima, Guadalcanal and Coral
Sea) into ONE language. Read `F:\lang6\bf\lang\GLOSSARY.md` first and follow its rules and terms exactly.

## Input

`F:\lang6\bf\lang\todo_<code>_<n>.json`: an object mapping each English text (the key) to where it is used in the
source (`file:line`). Open that source line (in `F:\lang6\bf\src`) when the meaning is unclear: a short word like
"Off", "Auto", "Low", "Back" or "FIRE" needs its context (a setting's value? a button? a key binding?).

## Output

Write `F:\lang6\bf\lang\out_<code>_<n>.json`: an object with EXACTLY the same keys, each mapped to its translation
(a JSON string, UTF-8, real characters, not \u escapes). Keep the keys byte-for-byte (copy them, never retype).
Write it in pieces if it is large (read your input in chunks; write the output file once at the end, or build it up
with several writes), then validate it:

    python -X utf8 F:\lang6\tools\lang_part_check.py F:\lang6\bf\lang\todo_<code>_<n>.json F:\lang6\bf\lang\out_<code>_<n>.json

It reports missing keys, empty values and `{}` field mismatches. Fix until it prints OK.

## How to translate

- Natural, idiomatic game-menu language a native player would expect, not word-for-word. Short and clear.
- Same register through the file (see GLOSSARY: vous / du / tu / tú / です・ます).
- Same case style as the English: ALL CAPS stays all caps (with accents: É, À, Ü, Ñ), Title or sentence case
  becomes the language's normal sentence case. Japanese has no case: just translate.
- Keep `{}` / `{:.1f}` fields (same count, same format specs); reorder with numbered fields `{0} {1}` only if needed
  (then number every field in that string). Keep `\n`, `%`, `·`, `/`, `→`, `×`, numbers, units, key names
  (Enter, Esc, Tab, F1, A, B, X, Y, LB, RB...), product names (see GLOSSARY).
- Texts starting or ending with a space or punctuation (pieces joined in code) keep that space or punctuation.
- Never leave English unless it is a name or a term the GLOSSARY keeps (then copy it as the value).
- Japanese: use full-width punctuation (、。「」) in sentences; keep ASCII for numbers, units and key names; no spaces
  between Japanese words; katakana for loanwords as in GLOSSARY.
- Machine translation is expected to be checked later by native speakers; aim for what a professional game localizer
  would ship.

Do not edit any other file. Report: the count translated, and any keys you were unsure about (with your choice).

## Since 0.4.9

`bf/src/lang_strings.inc` was written on in place, and `bf/lang/<code>.json` hold the same texts. The menus in
`port/reborn/include/bf/reborn/menu` are read for texts too. `python tools/lang_tool.py gen` writes the same entries in another order.
