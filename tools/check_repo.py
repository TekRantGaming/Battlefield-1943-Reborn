"""Fail when a file that must never be in git is staged (START-HERE.md: no game files, no generated code).
Checks: forbidden extensions, generated or input folders, and any file over 1 MB.

    python -I tools/check_repo.py        (exit 1 and a list when something is wrong)
"""
import re
import subprocess
import sys

FORBIDDEN_EXT = ('.xex', '.fbrb', '.zz', '.bin', '.pdb', '.png', '.jpg', '.dds', '.xma', '.wav', '.res', '.dbx',
                 '.exe', '.dll', '.obj', '.lib', '.map', '.pyc', '.key')  # .key: official.key (SERVERS-PLAN.md 7)
FORBIDDEN_DIRS = ('input/', 'Game Files/', 'bf/generated/', 'bf/assets', 'bf/out/', 'generated/', 'ghidra/',
                  'build/', 'runs/', 'sdk/')
LIMIT = 1 << 20


def main():
    out = subprocess.run(['git', 'diff', '--cached', '--name-only', '-z'], capture_output=True, check=True).stdout
    bad = []
    for name in filter(None, out.decode('utf-8').split('\0')):
        lower = name.lower()
        # The launcher's button glyphs: CC0 prompt pictures (Kenney's Input Prompts, bf/glyphs/LICENSE.txt), never the
        # game's; the only pictures allowed.
        if lower.startswith('bf/glyphs/') and lower.endswith('.png'):
            pass
        # TekRantGaming's own TRG Studios logo (his studio's, the startup card's ink only; MakeTrgCard lays it on the
        # player's own card paper).
        elif lower == 'bf/data/startup/trg_studios.png':
            pass
        # The Linux AppImage's icon: drawn from text by tools/linux/make_icon.py (no game art).
        elif lower == 'bf/data/linux/bf1943-reborn.png':
            pass
        # Reborn's own achievement pictures: drawn by tools/make_reborn_achievements.py (no game art).
        elif re.fullmatch(r'bf/data/achievements/\d+\.png', lower):
            pass
        # The server type page's card pictures (27 Nov 2026; reborn_night.jpg, the lighthouse, 1 Dec 2026): stills from TekRantGaming's own 0.4.8 trailer
        # footage, his recordings (no game art files, nothing generated).
        # christmas_event.jpg (15 Dec 2026): the Christmas Event card's picture, TekRantGaming's own image, used at his
        # request ("use this image as the christmas event image on the listing"); no game art files.
        elif lower in ('bf/data/modes/all.jpg', 'bf/data/modes/classic.jpg', 'bf/data/modes/night_ops.jpg',
                       'bf/data/modes/daybreak.jpg', 'bf/data/modes/reborn_night.jpg',
                       'bf/data/modes/christmas_event.jpg'):
            pass
        # "Two ways to play" (game_menu_briefing.inc, 1 Dec 2026): the same spot of Guadalcanal on a Classic, a Night
        # Ops, a Daybreak server and in the storm, captured from our own test runs (no game files); shown only after the
        # player's game files are in.
        elif lower in ('bf/data/briefing/spot_classic.jpg', 'bf/data/briefing/spot_night.jpg',
                       'bf/data/briefing/spot_dawn.jpg', 'bf/data/briefing/spot_storm.jpg'):
            pass
        # Its voice-over: TekRantGaming's own text-to-speech recording (24 kHz mono PCM, about 4 MB), this file only.
        elif lower == 'bf/data/briefing/two_ways_to_play.wav':
            continue
        # The Christmas event's music (server/event: the boss fight's track and the Wake Island light show's), streamed
        # by every server that runs the event, community ones too since 0.4.8.11: copyright free, used with full
        # permission (TekRantGaming, 15 Dec 2026: "all music is copyright free and we have full permissions to use it,
        # so distributing it won't be a problem"). .bfmusic files there only.
        elif re.fullmatch(r'server/event/[a-z0-9_]+\.bfmusic', lower):
            continue
        # Microsoft's WebView2 SDK for the news window's video (TekRantGaming, 16 Nov 2026: "Allow it in git"): its
        # header (over 1 MB) and the loader DLL Microsoft signs, these two files only.
        elif lower in ('bf/third_party/webview2/include/webview2.h', 'bf/third_party/webview2/x64/webview2loader.dll'):
            continue
        # Noto Sans JP (SIL OFL 1.1, Google's noto-cjk; bf/fonts/NotoSansJP-OFL.txt), our menus' Japanese (lang-0486,
        # 1 Dec 2026, TekRantGaming's "Download and ship"): about 4.5 MB each, these two files only.
        elif lower in ('bf/fonts/notosansjp-bold.otf', 'bf/fonts/notosansjp-medium.otf'):
            continue
        elif lower.endswith(FORBIDDEN_EXT) or lower.startswith(tuple(d.lower() for d in FORBIDDEN_DIRS)):
            bad.append(name)
            continue
        size = len(subprocess.run(['git', 'show', ':' + name], capture_output=True).stdout)
        if size > LIMIT:
            bad.append('%s (%d bytes)' % (name, size))
    for b in bad:
        print('not allowed in git:', b)
    return 1 if bad else 0


if __name__ == '__main__':
    sys.exit(main())
