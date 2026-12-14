# The Christmas menus' music

`holiday_mayhem.mp3`: "Holiday Mayhem", made by ZALIAS (1943 Reborn's second developer) for the Christmas update and
used with his full permission (TekRantGaming, 14 Dec 2026). It is the main menu music while `kChristmasMenus` is on
(`bf/src/launcher_kit.h`, `bf/src/game_music.cpp` MenuMusicFile).

Encoded from the original WAV unchanged (48 kHz stereo, LAME V0):
`ffmpeg -i "Holiday Mayhem.wav" -map_metadata -1 -c:a libmp3lame -q:a 0 -ar 48000 -ac 2 holiday_mayhem.mp3`
