#!/usr/bin/env python3
"""One start over all four maps and back to the first two, 23 bots on each: does a thing of the world go missing?

    python -I port/renderer/features/event/test/maps_round.py NAME BUILD [--store NAME] [--limit 30] [--pictures 5]
        [more for soldier.py]
    python -I port/renderer/features/event/test/maps_round.py --ally NAME BUILD [more for local/r2d/ally_match.py]
    python -I port/renderer/features/event/test/maps_round.py --pages NAME BUILD [the same]
    python -I port/renderer/features/event/test/maps_round.py --read RUN ... [--maps 6] [--limit 30] [--pictures 5]

BUILD is our program's folder (a copy made with local/r2d/snap.sh). Eight minutes in one seat. A test that starts the game
anew for each map cannot see what an earlier map leaves behind: on 25 December 2026 draws of Wake Island and Iwo Jima were left
out for seconds because their shaders had gone back to the driver's store when the map before them ended.

For each map it says how many draws were left out because their pipeline was not there and in how many pictures, how many
waited for one, and the longest wait up to then. Exit code 0 when all six maps were played, the game closed normally with 0,
no draw was left out in 30 pictures in a row, and no map had more than --limit draws left out in more than --pictures
pictures: when a player turns to a place where much is new, all of it can be missing in one or two, which nobody sees.
A program older than 25 December 2026 does not count the pictures, and then the draws alone decide.
The event's own hidden parts ("left out") are not counted: they are meant to be.

What a feature draws a second time (the map of roofs, the masks of the weather, the occlusion's mask, the palms' bulbs) has lines of
its own: "went without". The game's draw is in the picture then, and a mask lacks a model for that moment. It is bad when one
pipeline was asked for in vain in more than 10 pictures and for more than 250 ms, and for the map of roofs 1,000 ms: so long the last
whole map stands in for one that lacks a model (D643). What was missing before the first map is told and not judged. A pipeline that
was not there 2 s after it was asked for is always bad, and the line says who had it ("A PIPELINE THAT STOOD").

--pages: what a player sees of each map from elsewhere than a soldier's eyes, with an empty store. Two starts of the game: a round
over the four maps where each has the page ENLIST NOW of both sides, with a base and with a flag behind it, the change of the
side, the camera after a death and the end of the round with its table (the recipe pages of soldier.py), and one flight of the
air raid (the recipe raid). A map counts from its loading screen's end here. `--events= --host-args=` make it a server without
the season's event. --weak [Low|Potato]: the same with a weak PC's settings. --recipes pages: without the flight.
"LACKED" is what the program's list (port/renderer/shaders/data/5841097E.matched) has not got of what the run was drawn with. On an empty
store that is what a new player waits for, or sees go missing. `matched_lists.py join` takes the run's folder and mends it.
--store: the driver's store of the test, one of its own by default, which the first run fills. So the first run is a first
start and every later one an everyday start; `empty` is always a first one. The program writes its counts every ten seconds,
and a line that covers the end of one map counts for the next.
--read judges runs that are there already (the folder with bf1943.log).
--ally: BUILD is a program for Linux, and the round runs on the ROG Ally, on its hidden screen (local/r2d/ally.sh has the rules
there). The server makes the round, so with a players' build give a developers' one for it: --server-build FOLDER. --new-store
is there what `--store empty` is here.
"""
import argparse
import os
import re
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
sys.path.insert(0, os.path.join(HERE, '..', '..', '..', 'shaders', 'setup'))
import matched_lists  # noqa: E402
import soldier  # noqa: E402

MAPS = 6
REPEAT_ROW = 10  # pictures in which a feature may always ask for one pipeline in vain
PAGES = {'pages': 5, 'raid': 1}  # the recipes of --pages, and how many maps each plays
# A weak PC's picture, Potato or Low as our Settings write it, in a window of 1920 by 1080 (where Windows enlarges by 250%). FSR
# at Quality then draws it as large as the console did, so no texture is drawn larger (KeepForScale).
WEAK = ['--profile', 'plain', '--game-arg=--window_width=768', '--game-arg=--window_height=432']
PLAYING = re.compile(r'BF scene: now playing \((.*?)\)')
LOADED = re.compile(r'BF scene: loading .* ended after')
PAGE = re.compile(r'BF scene: now deploy screen \((.*?)\)')
LEFT_OUT = re.compile(r'since the last line: not drawn: [^;]*?compiling (\d+)')
PICTURES = re.compile(r"a draw's pipeline was missing in (\d+) pictures")
STANDS = re.compile(r'render: pipelines that stand: (.*)')
REPEATS = re.compile(r'features drew without these since the last line, their pipelines were not there: (.*)')
REPEAT = re.compile(r'(?:^|, )(.*?) (\d+) draws in (\d+) pictures \(one pipeline in (\d+) of them, (\d+) ms\)')
STAMP = re.compile(r'\d{4}-\d\d-\d\d (\d\d):(\d\d):(\d\d\.\d+)')
SCENE = re.compile(r'BF scene: now (deploy screen \((.*?)\))?')
SIDE = re.compile(r'Change Team, from team \d to (\d)|BF scoreboard: team (\d) now')
SIDES = {1: 'the Americans', 2: 'the Japanese'}
IN_A_ROW = re.compile(r'left out in 30 pictures in a row')
WAITED = re.compile(r'(\d+) draws waited ([\d.]+) ms for their pipelines \(the longest of all ([\d.]+) ms')


def lacked(run):
    """How many pipelines a run was drawn with that the program's list lacks, None without the run's own list."""
    own = os.path.join(run, 'user', 'cache', 'renderer', '5841097E.matched')
    return len(matched_lists.records(own)) if os.path.exists(own) else None


def repeats_of(run, pages=False):
    """What the features drew again and had no pipeline for: {map: {feature: [draws, pictures, one pipeline's pictures, its ms]}}.
    The maps are told apart as in maps_of, a second visit is a map of its own: "Wake Island (2)"."""
    found, name, visits, loaded = {}, 'before the first', {}, False
    with open(os.path.join(run, 'bf1943.log'), encoding='utf-8', errors='replace') as f:
        for line in f:
            loaded = loaded or bool(LOADED.search(line))
            if entered := (PAGE.search(line) if loaded else None) if pages else PLAYING.search(line):
                loaded = False
                visits[entered[1]] = visits.get(entered[1], 0) + 1
                name = entered[1] + (f' ({visits[entered[1]]})' if visits[entered[1]] > 1 else '')
            elif late := REPEATS.search(line):
                for who, *counts in REPEAT.findall(late[1].strip()):
                    draws, pictures, rows, ms = map(int, counts)
                    one = found.setdefault(name, {}).setdefault(who, [0, 0, 0, 0])
                    one[0] += draws
                    one[1] += pictures
                    one[2] = max(one[2], rows)
                    one[3] = max(one[3], ms)
    return found


def standing_of(run):
    """The pipelines that were asked for 2 s and longer and were not there: {the shaders: the last that was said of it}."""
    found = {}
    with open(os.path.join(run, 'bf1943.log'), encoding='utf-8', errors='replace') as f:
        for line in f:
            for one in (said[1].strip().split('; ') if (said := STANDS.search(line)) else ()):
                if ', asked for ' in one:
                    shaders, _, rest = one.partition(', asked')
                    found[shaders] = 'asked' + rest
    return found


def pages_of(run):
    """How long each map's page ENLIST NOW stood open for each side: {(map, side): seconds}. The camera after a death is in it."""
    found, side, page, since = {}, 1, None, 0.0
    with open(os.path.join(run, 'bf1943.log'), encoding='utf-8', errors='replace') as f:
        for line in f:
            if not (stamp := STAMP.match(line)) or not ((scene := SCENE.search(line)) or (changed := SIDE.search(line))):
                continue
            now = int(stamp[1]) * 3600 + int(stamp[2]) * 60 + float(stamp[3])
            if page:
                found[page, side] = found.get((page, side), 0.0) + (now - since) % 86400
            since = now
            if scene:
                page = scene[2]
            else:
                side = int(changed[1] or changed[2])
    return found


def maps_of(run, pages=False):
    """What each map of a run counted: [name, left out, waited, ms together, the longest until then, the pictures without
    something (None: this program does not count them), the draws that were left out in 30 in a row]. `pages`: a map begins
    with its page ENLIST NOW, not with the soldier in it."""
    found = [['before the first', 0, 0, 0.0, 0.0, None, 0]]
    with open(os.path.join(run, 'bf1943.log'), encoding='utf-8', errors='replace') as f:
        loaded = False
        for line in f:
            loaded = loaded or bool(LOADED.search(line))
            if entered := (PAGE.search(line) if loaded else None) if pages else PLAYING.search(line):
                loaded = False
                found.append([entered[1], 0, 0, 0.0, found[-1][4], None, 0])
            elif waited := WAITED.search(line):
                out = LEFT_OUT.search(line)
                found[-1][1] += int(out[1]) if out else 0
                found[-1][2] += int(waited[1])
                found[-1][3] += float(waited[2])
                found[-1][4] = float(waited[3])
                if pictures := PICTURES.search(line):
                    found[-1][5] = (found[-1][5] or 0) + int(pictures[1])
            elif IN_A_ROW.search(line):
                found[-1][6] += 1
    return found


def judge(run, limit, most, maps, pages=False):
    """Prints a run's maps. True when it is good."""
    found, good = maps_of(run, pages), True
    for name, out, waited, ms, longest, pictures, rows in found:
        bad = rows or out > limit and (pictures is None or pictures > most)
        good = good and not bad
        print(f'  {name:17}{out:5} draws left out' + (f' in {pictures} pictures' if pictures is not None else '')
              + f', {waited} waited, {ms:.1f} ms together, the longest until then {longest:.1f} ms'
              + (f', {rows} OF THEM MISSING FOR 30 PICTURES IN A ROW' if rows else '') + ('   TOO MANY' if bad else ''))
    if len(found) - 1 < maps:
        print(f'  ONLY {len(found) - 1} OF {maps} MAPS WERE PLAYED')
    for name, features in repeats_of(run, pages).items():
        for who, (draws, pictures, rows, ms) in sorted(features.items(), key=lambda x: -x[1][0]):
            bad = rows > REPEAT_ROW and ms > (1000 if who == 'the map of roofs' else 250) and name != 'before the first'
            good = good and not bad
            print(f'  {name}: {who} went without {draws} draws in {pictures} pictures, one of them for {rows} pictures and {ms} ms'
                  + ('   TOO LONG' if bad else ''))
    for shaders, said in standing_of(run).items():
        print(f'  A PIPELINE THAT STOOD: {shaders}: {said}')
        good = False
    if pages and maps >= 4:
        seen = pages_of(run)
        for name in dict.fromkeys(name for name, *_ in found[1:]):
            each = [seen.get((name, side), 0.0) for side in SIDES]
            print(f'  {name}: its page stood ' + ' and '.join(f'{t:.0f} s for {who}' for t, who in zip(each, SIDES.values()))
                  + ('' if min(each) >= 5 else '   TOO SHORT'))
            good = good and min(each) >= 5
    if (more := lacked(run)) is not None:
        print(f'  the program\'s list LACKED {more} of what this was drawn with' if more else '  the program\'s list lacked nothing')
    return len(found) - 1 >= maps and good


def on_the_ally(name, build, more):
    """The round of soldier.py on the ROG Ally. The folder of its run, and how it ended."""
    r = soldier.RECIPES['round']
    # There the pictures are counted from the program's start, and it needs some 30 s until the loading screen.
    shots = ','.join(str(int(t) + 30) for t in soldier.moments(r['at']))
    command = [sys.executable, '-I', os.path.join(soldier.LOCAL, 'ally_match.py'), name, build, '--map', 'guadalcanal', '--bots', str(r['bots']),
               '--seconds', str(r['seconds']), '--shots', shots, '--events', r['events'], '--host-args=' + r['host_args'],
               '--script', '0:up']
    command += [f'--env={x}' for x in r['env']] + [f'--server-arg={x}' for x in r['server_arg']]
    code = subprocess.run(command + more, cwd=soldier.HOME).returncode
    return os.path.join(soldier.LOCAL, 'ally', 'match', name, 'client'), code


def play(name, build, recipe, store, more, a, maps):
    """One start of the game by soldier.py, judged. True when it is good."""
    game = subprocess.Popen([sys.executable, '-I', os.path.join(HERE, 'soldier.py'), name, build, '--only', 'our', '--recipe', recipe,
                             '--store', store, *more], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    run = ''
    for line in game.stdout:
        print(line, end='', flush=True)
        if found := re.match(r'our: seat (\d): (\S+)$', line):
            run = os.path.join(soldier.LOCAL, 'seat' + found[1], 'runs', found[2])
    code = game.wait()
    good = bool(run) and judge(run, a.limit, a.pictures, maps, a.pages)
    print('good' if good and not code else f'NOT GOOD (the game\'s test ended with {code})', flush=True)
    return good and not code


def main():
    p = argparse.ArgumentParser()
    p.add_argument('words', nargs='+')
    p.add_argument('--read', action='store_true')
    p.add_argument('--ally', action='store_true')
    p.add_argument('--pages', action='store_true')
    p.add_argument('--store', default='maps-round')
    p.add_argument('--limit', type=int, default=30)
    p.add_argument('--pictures', type=int, default=5)
    p.add_argument('--maps', type=int, default=MAPS)
    p.add_argument('--weak', nargs='?', const='Low', default='', choices=('Low', 'Potato'))
    p.add_argument('--recipes', default=','.join(PAGES))
    a, more = p.parse_known_args()
    if a.weak:
        more += WEAK + [word for line in soldier.weak(a.weak) for word in ('--setting', line)]
    if a.read:
        good = True
        for run in a.words:
            print(os.path.basename(os.path.normpath(run)))
            good = judge(run, a.limit, a.pictures, a.maps, a.pages) and good
        return 0 if good else 1
    if len(a.words) != 2:
        p.error('NAME BUILD')
    if a.ally:
        run, code = on_the_ally(*a.words, more)
        good = os.path.exists(os.path.join(run, 'bf1943.log')) and judge(run, a.limit, a.pictures, a.maps)
        print('good' if good and not code else f'NOT GOOD (the game ended with {code})')
        return 0 if good and not code else 1
    if a.pages:
        name, build = a.words
        ends = [play(f'{name}-{recipe}', build, recipe, 'empty', more, a, PAGES[recipe])
                for recipe in a.recipes.split(',')]
        return 0 if all(ends) else 1
    return 0 if play(*a.words, 'round', a.store, more, a, a.maps) else 1


if __name__ == '__main__':
    sys.exit(main())
