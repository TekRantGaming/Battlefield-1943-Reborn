#!/usr/bin/env python3
"""A soldier who does what a script says, and pictures of his view at set moments, in the original and in ours.

    python -I port/renderer/features/event/test/soldier.py NAME [BUILD] [--team 1|2]
        [--recipe kits|rifle|raid|tank|tank-film|plane|plane-film|boss|ginger|deck|presents|whole|golden|hats|coral|raidend|ctf|maps|round|pages|all|frozen|first|skin]
    python -I port/renderer/features/event/test/soldier.py NAME [BUILD] [--only ref|our] [--map guadalcanal] [--team 1|2]
        [--kit 0] [--do "0:y,3:rsu/0.6,5:rt"] [--at 2,4.5,5.2,5.4] [--after 40] [--profile plain|ultra] [--event]
        [--setting "NAME = VALUE" ...] [--env NAME=VALUE ...] [--game-arg ARG ...] [--host-args ARGS]
        [--server-arg=--FLAG=VALUE ...] [--world blizzard] [--store empty] [--bots 2] [--seconds 170] [--sample 90] [--small 3]
        [--other BUILD | --against NAME=VALUE] [--rules 0|1|2] [--parts] [--one-seat]
        [--film 7.95:0.6,13.95:0.6] [--film-from "a line of the log"]

BUILD is our program's folder (a copy made with local/r2d/snap.sh). With it the original and ours run side by side, each
with a server of its own, else the original alone (--only picks one). With --other the pair is BUILD and another build of
ours, with --against BUILD and BUILD with that variable. What the test is for: things that a camera which stands still
never sees, such as the weapon in the hand, a rocket's trail or a grenade that is thrown.

--recipe: one of RECIPES below, which set the rest; what else is given goes before them. `kits` is three lives of one
soldier with the event on under our own sky: the infantry fires two rockets into it (the second with the smoke's old
light) and throws a grenade, the scout lays a charge at their feet and sets it off, the rifleman shows both weapons and
throws a grenade. `rifle` is the last of them alone, for one seat. `raid`: the soldier takes the Outpost, goes to the
bunker beside it and flies the air raid. `tank` and `plane` have no event: a Sherman's shells and a Corsair's guns against our own sky, whose trails must be seen there.
The event's rounds, with Reborn's own cameras for tests, whose views change at the same second in every program of a PC:
`boss` the third stage by day, then with the song and the show; `ginger` the second stage from over the sea on the tree's
side of the Japanese carrier, whose hull the gingerbread men climb there (Reborn's own view 5 looks at the other side);
`deck` up from the US deck past its tower at the tree's top, where no ground is in view and the tree takes its camera from
the carrier's own draws (view.cpp, D427 and D605: a wrong one puts it elsewhere in the sky);
`presents` a Present Run of four minutes with its end; `coral` Santa's Air Raid; `ctf` Capture the Flag on a server
without the event, which must not get the Christmas look; `first` the very first match of somebody who has just installed
the game, on an event server with its snowstorm: neither the program nor the driver knows a shader yet, the look comes from
the server as in a player's hands, and the pictures begin with the loading screen, so that they show what comes late.
The game takes such a round only from an official server: the test's own servers get a key made here, good for nothing
else.
`skin` has no event: the electric skin of the infantry's Thompson (features/extras), held, fired, with a new magazine and
down its sights. By night: --world midnight.

--team: 1 the Americans, 2 the Japanese. --kit: 0 the infantry with the rocket launcher, -1 the rifleman, 1 the scout
(how often the stick goes to the right on the deploy screen).
--do is Reborn's own BF_MATCH_SCRIPT: seconds and an input, held 0.2 s or the time after the slash (a b x y lb rb lt rt up
down left right ls rs, the sticks lsu lsd lsl lsr rsu rsd rsl rsr, and cvar=<name>=<value>). rb takes the kit's second
weapon (launcher, rifle grenade, pistol) and back again, y the tool or the blade, lb throws a grenade or takes the scout's
charge (lt throws it, rt sets it off), rt fires, lt aims. Hold rb and lb 0.15 s: held 0.3 s the game can change the weapon
again when they are let go (seen in the original on a loaded PC), and all that follows is with the other weapon.
--at: when to take a picture, by the same clock. `7:8:0.05` in it stands for every 0.05 s from 7 to 8.
--world: the weather of the match's host, one of the cases of features/weather/test/pair.py.
--store empty: both programs begin with a new, empty store of the driver's shaders, as after a new driver.
--small: pictures of a third (or so) of the width and height. A big one takes half a second to write and only eight wait,
so more than some eight in a row at less than that need it. One takes about 0.04 s to grab.
--film: from each of these seconds on, for so long, picture after picture without a rest (one every 20 to 50 ms), a big
window's at half size. For what lives a tenth of a second: a spark, a flash. Its clock begins at the first line of the log that fits
--film-from, by default the line that says that the soldier sits in a vehicle, where BF_VEHICLE_SCRIPT's clock begins too.
<side>_f<number>_<ms after that second>.jpg.
--after: that clock's 0, so many seconds after the script's start. The script starts at the loading screen, and how long
a program loads is its own affair: by then both soldiers must stand, and the test checks it.

--rules: our program runs under the checking layer (features/api/test/rules), which names what this PC's card forgives and
another maker's need not. With 1 or 2 it paints every picture that nobody has written yet, magenta or as no number. What it
found goes to rules-our.txt. The game is slower with it, so no time of such a run counts.

--one-seat: the two programs one after the other in one seat, which is one place in the line where a pair needs two
(scripts/r2d/one_seat.py). Both together may hold it for 8 minutes, a start counted as 45 s. For what has a script of its own,
not for the event's rounds, whose cameras change their view by the PC's clock.

--parts: our program also times each part of a frame on the card (parts.txt: how often it was drawn, the least, the middle
and the mean of its ms). With two programs at once a part's middle holds some of the other's work: compare the least.

--sample: our program also writes what its threads do for 20 s from so many seconds after its first frame (profile.txt),
and at its end what each part of the renderer counted and took (report.*). m15,40: 40 s, from 15 s after the first frame of
the match.

The run goes to local/r2d/event/<name>_<time>: ref_<second>.png and our_<second>.png, and sheet.jpg with each pair.
Exit code 0 when every program ended with 0, every picture was taken and both soldiers stood in time.
"""
import argparse
import ctypes
import datetime
import glob
import importlib.util
import json
import os
import re
import shutil
import subprocess
import sys
import threading
import time

ROOT = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..', '..', '..', '..'))
HOME = os.path.abspath(os.path.join(ROOT, '..', '..'))
LOCAL = os.path.join(HOME, 'local', 'r2d')
STAMP = r'^\[?(\d{4}-\d\d-\d\d \d\d:\d\d:\d\d\.\d+).*'
START = re.compile(STAMP + 'BF match script: its clock starts', re.M)
STANDS = re.compile(STAMP + r'BF menu driver: in the world', re.M)


SKY = ['cvar.native_x_renderer_%s = true' % name for name in ('sky', 'wetness', 'day_night')]


def weak(preset):
    """The preset Low or Potato as our Settings write it, over the profile `plain`."""
    antialiasing, filtering = {'Low': ('fxaa', '2'), 'Potato': ('off', '0')}[preset]
    return ['graphics_preset = ' + preset] + ['cvar.%s = %s' % pair for pair in (
        ('native_x_renderer_scaling', 'fsr'), ('bf_upscaler_mode', 'quality'), ('bf_post_aa', antialiasing),
        ('anisotropic_override', filtering), ('native_x_renderer_cloud_checkerboard', 'true'))]


LOW = weak('Low')
HATS = ['cvar.native_x_renderer_christmas_hats = true']
GUAD_US = ('-267.305664,181.704437,-238.430557;-251.121048,181.704437,-264.279816;-357.536133,181.704437,-228.329773;'
           '-291.162781,181.704437,-257.217438;-267.944244,181.704437,-275.163696')  # the base's spawn points
CARRIER_US = ('-550.925293,229.494919,24.6692505;-549.501709,229.592499,33.4558983;-548.393433,229.592468,31.3473587;'
              '-547.285156,229.592438,29.2388191;-548.030212,229.597382,14.986475;-546.900024,229.59758,16.2661152')  # Wake Island
# Iwo Jima: the places on the two carriers where a soldier begins, the US first, each with the place of a present on the
# island that takes its part (xmas_presents_sites.inc: level and free of objects). So the bots run with presents from the
# first seconds on; from the carriers they need minutes to get there.
IWO = '|'.join('>'.join(x) for x in (
    ('-478.790009,19.453228,84.9860153', '-132,21.15,-132'), ('-487.454773,19.5558891,88.4116745', '-112,21.15,-112'),
    ('-487.496033,19.5556908,90.1184616', '-92,21.15,-124'), ('-478.352753,19.5507469,79.1601791', '-76,20.95,-100'),
    ('-476.106567,19.5507774,78.3673935', '-144,26.05,-112'), ('-487.53717,19.5554924,91.8252487', '-164,26.95,-124'),
    ('-473.860229,19.550808,77.5746078', '-140,19.55,-168'),
    ('118.798874,21.81147,-451.701965', '-24,20.95,80'), ('114.020844,21.868187,-451.10495', '8,20.95,92'),
    ('113.194496,21.868187,-449.52298', '-12,21.05,104'), ('119.764626,21.7783585,-457.892395', '20,21.35,112'),
    ('121.85302,21.7783585,-458.80249', '44,21.15,116'), ('123.941383,21.7783585,-459.712433', '-24,20.95,56'),
    ('112.368126,21.868187,-447.941162', '12,20.95,20')))
# The same with the US 30 to 60 m from the Japanese, at places of the same kind: soldiers of both armies round one camera.
IWO_NEAR = '|'.join('%s>%s' % (x.split('>')[0], to) for x, to in zip(IWO.split('|'), (
    '-24,21.15,28', '-21.5,21.15,28', '48,21.15,32', '50.5,21.15,32', '-60,18.65,52', '-48,21.15,24', '-45.5,21.15,24')
    + tuple(x.split('>')[1] for x in IWO.split('|')[7:])))
REBORN_OPS = '--event reborn_ops --times plain --christmas-storm-medium 1'
STORE = os.path.join(LOCAL, 'event')
TITLES = {'wake': 'Wake Island', 'guadalcanal': 'Guadalcanal', 'iwo': 'Iwo Jima', 'coral': 'Coral Sea'}
MUSIC = os.path.join(HOME, 'local', 'reborn-0814', 'server', 'event', 'kinetic_krampus.bfmusic')


def rounds(mode, seconds, step, **more):
    """A recipe of one of the event's rounds: pictures from 20 s on, in both programs at the same moment."""
    env = ['BF_DEV_KEEP_LOOK=1', 'BF_DEV_XMAS_SOUND_LOG=1']
    env += ['BF_DEV_%s%s=1' % (mode.upper(), x) for x in (('', '_CAM') if mode != 'ctf' else ())]
    return dict(dict(events=mode, setting=SKY, bots=8, seconds=seconds + 75, after=0, common=True,
                     at=','.join('%g' % t for t in range(20, seconds, step))), env=env + more.pop('env', []), **more)


# Places to look from, and the points looked at (features/weather/test/pair.py has them with their names).
PLACES = {
    'wake': '275,243,190,274,235,225;-150,219,-400,-100,219,-320;-26,365,-350,-26,345,-61',
    'guadalcanal': '22,196,45,45,191,75;170,207,352,190,200,380;-47,323,-200,-47,303,84',
}


def whole_round(level, host_args, seconds=330, env=('BF_DEV_EVENT_RAMP=200', 'BF_SUICIDE_AT=185'), **more):
    """A recipe of a round from its first minute to the next one, every seat taken, the camera at the map's places by turns."""
    at = ','.join('%g' % t for t in range(17, seconds - 30, 5))
    return dict(dict(map=level, host_args=host_args + ' --match-file "{run}/server/user/match.txt"', profile='ultra', bots=23,
                     seconds=seconds, after=0, small=2, at=at,
                     server_arg=['--bf_match_time_limit=4'], do='0:up',
                     env=['BF_DEV_CAMERA_POINTS=' + ';'.join([PLACES[level]] * 15), 'BF_DEV_CAMERA_TOUR=45:10'] + list(env)),
                **more)


GAIN = 'native_x_renderer_effects_sky_light'
GAINS = (1.8, 1.5, 1.3, 1.0)
TRAILS = (8, 18, 28, 62, 72, 82, 92, 102, 112, 122)  # gain-foot's shots: six rockets, four grenades


def gains(*spans):
    """Steps for our program alone: D672's brightness of smoke and dust goes round through GAINS. A span is its first
    second, its last one and the seconds that each number stays, so that all four are seen in the same smoke."""
    steps = []
    for first, last, each in spans:
        for i in range(round((last - first) / each)):
            steps.append('%g:cvar=%s=%g' % (round(first + i * each, 3), GAIN, GAINS[i % len(GAINS)]))
    return ','.join(steps + ['%g:cvar=%s=1.8' % (spans[-1][1], GAIN)])


RECIPES = {
    # How bright smoke is, for smoke_gain.py: no event, fair weather, our program with four numbers by turns. The level's own
    # mist at the US base, for a minute.
    'gain-mist': dict(
        bots=0, seconds=105, small=4, setting=SKY, do='0:up', our_do=gains((2, 62, 1)), at='2.6:61.6:1'),
    # Trails against the sky: rockets and grenades, each with one number, so that a film shows no other one. After three
    # rockets the soldier takes the first weapon by itself, and the next rockets are there half a minute later. The soldier
    # stands at -251.1,181.7,-264.3 and looks along 0.25,0,0.97 and some 35 degrees up. The camera stands six metres to
    # their right and looks the same way, so a trail goes from the left edge to the middle: 6 m / tan(angle) away.
    'gain-foot': dict(
        bots=0, seconds=175, small=2, setting=SKY,
        env=['BF_DEV_KEEP_LOOK=1', 'BF_DEV_PADLOG=1', 'BF_DEV_CAMERA_TOUR=12:15',
             'BF_DEV_CAMERA_POINTS=' + ';'.join(['-256.93,183.9,-262.78,-246.76,212.87,-223.31'] * 13)],
        do='0:up,2:rb/0.15,4:rsu/0.35,59:rb/0.15,' + ','.join('%d:rt' % t for t in TRAILS[:6]) + ','
           + ','.join('%d:lb/0.15' % t for t in TRAILS[6:]),
        our_do=','.join('%d:cvar=%s=%g' % (t - 3, GAIN, n) for t, n in zip(TRAILS, (1.0, 1.3, 1.5, 1.8, 1.0, 1.3, 1.8, 1.5, 1.3, 1.0))),
        at='7,17,27,57,71,81', film_from='BF match script: its clock starts',
        film=','.join('%g:2.6' % (39.9 + t) for t in TRAILS)),
    # Two rockets at the jeeps 33 degrees to the right and 27 m away: a hit one burns for some 40 s, and a third rocket could
    # blow its wreck away. Then grenades on the ground.
    'gain-wreck': dict(
        bots=0, seconds=150, small=4, setting=SKY, env=['BF_DEV_KEEP_LOOK=1', 'BF_DEV_PADLOG=1'],
        do='0:up,2:rb/0.15,4:rsr50/2.3,7:rsd50/0.1,9:rt,19:rt,72:lb/0.15,86:lb/0.15',
        our_do=gains((8, 100, 0.5)), at='8.35:99.85:0.5'),
    # A Sherman's shells: four at the sky, and then the dust of twelve on the ground beside the Outpost's bunker. The dust
    # is another one at each shot, so there the number changes ten times a film and each is seen in the same dust.
    'gain-tank': dict(
        bots=0, seconds=165, after=0, small=2, setting=SKY, game_arg=['--window_width=1600', '--window_height=900'],
        env=['BF_DEV_KEEP_LOOK=1', 'BF_DEV_MOVE_SPAWNS=' + GUAD_US + '>-174,187.05,160', 'BF_SEEK_VEHICLE=1', 'BF_SEEK_AFTER=45',
             'BF_SEEK_POINT=-172.027,186.861,156.724',
             'BF_VEHICLE_SCRIPT=2:rsl/2.5,5:rsu/1.2,' + ','.join('%d:rt/0.3' % (8 + 10 * i) for i in range(4))],
        our_do=gains((52, 92, 10)), at='46,60,75', film=','.join('%g:3' % (7.9 + 10 * i) for i in range(4))),
    'gain-dust': dict(
        bots=0, seconds=175, after=0, small=2, setting=SKY, game_arg=['--window_width=1600', '--window_height=900'],
        env=['BF_DEV_KEEP_LOOK=1', 'BF_DEV_MOVE_SPAWNS=' + GUAD_US + '>-174,187.05,160', 'BF_SEEK_VEHICLE=1', 'BF_SEEK_AFTER=45',
             'BF_SEEK_POINT=-172.027,186.861,156.724',
             'BF_VEHICLE_SCRIPT=2:rsl/2.5,5:rsd/4,' + ','.join('%d:rt/0.3' % (10 + 6 * i) for i in range(12))],
        our_do=gains((55, 133, 0.3)), at='46,60,75', film=','.join('%g:3' % (9.9 + 6 * i) for i in range(12))),
    'gain-plane': dict(
        map='wake', bots=0, seconds=110, after=0, small=2, setting=SKY,
        env=['BF_DEV_KEEP_LOOK=1', 'BF_DEV_MOVE_SPAWNS=' + CARRIER_US + '>-553.17,229.597183,13.93', 'BF_SEEK_VEHICLE=1',
             'BF_SEEK_AFTER=20', 'BF_SEEK_POINT=-562.4,230.7,14.7',
             'BF_VEHICLE_SCRIPT=1:lt/60,8:rsu45/3,' + ','.join('%d:rt/1.5' % (12 + 5 * i) for i in range(8))],
        our_do=gains((31.5, 71.5, 5)), at='22,32,60', film=','.join('%g:2' % (11.95 + 5 * i) for i in range(8))),
    # Iwo Jima's one lasting smoke from below against the sky and from above against the ground, then three of its fires.
    'gain-iwo': dict(
        map='iwo', bots=0, seconds=215, small=4, setting=SKY, do='0:up', our_do=gains((2, 132, 1)), at='2.6:131.6:1',
        env=['BF_DEV_KEEP_LOOK=1', 'BF_DEV_CAMERA_TOUR=12:15',
             'BF_DEV_CAMERA_POINTS=' + ';'.join(['-3,23,6,-3.4,28,41;-3,46,8,-3.4,22,44;52,42,-6,55,22,52'] * 4)]),
    # Before 50 our sky's pipelines may still be made. The first death is Reborn's own switch, which counts from the end of
    # the level's load: some 79 of this clock in the original, some 66 in ours. By 95 both see the deploy screen.
    'kits': dict(
        event=True, bots=8, seconds=290, setting=SKY + HATS,
        env=['BF_DEV_KEEP_LOOK=1', 'BF_SUICIDE_AT=100', 'BF_DEV_PADLOG=1'],
        do='1:rb/0.15,4:rsu/0.35,7:rt,12:rsd/0.35,13:rb/0.15,15.5:lb/0.15,19:rb/0.15,21.5:rsu/0.35,50:rt,'
           '54:cvar=native_x_renderer_effects_sky_light=1.0,58:rt,62:cvar=native_x_renderer_effects_sky_light=1.8,'
           '95:lsr/0.3,97:a,101:a,112:lb/0.15,116:rsd/0.7,118:lt/0.3,121:rt/0.3,'
           '137:lsl/0.3,138.5:lsl/0.3,140.5:a,144.5:a,157:lt/3,162:rb/0.15,165:rt,169:lb/0.15',
        at='3.5,6.5,7.2,7.4,7.7,8.2,9.2,11,15,15.7,15.9,16.2,16.6,17.2,49.5,50.2,50.4,50.7,51.2,52.2,57.5,58.2,58.4,58.7,59.2,'
           '60.2,110,112.2,112.4,112.6,112.9,113.4,114.5,117.5,118.3,118.6,119,120.5,121.3,121.6,122,123,156,159,164,'
           '165.2,165.4,165.7,166.2,169.2,169.4,169.7,170.2'),
    # The rifleman from the first life on: the wood of the rifle, down its sights, a shot, a new clip, the rifle grenade and a
    # grenade thrown. Short, so that both programs fit into one seat.
    'rifle': dict(
        event=True, kit=-1, bots=2, seconds=100, setting=SKY + HATS, env=['BF_DEV_KEEP_LOOK=1', 'BF_DEV_PADLOG=1'],
        do='2:lt/2.5,3.5:rt,6:x,10:rb/0.15,13:rt,17:rb/0.15,20:lb/0.15',
        at='1,1.5,3,3.6,3.8,4.2,6.5,7,8,11,12,13.2,13.4,13.7,14.2,18.5,20.2,20.4,20.7,21.2'),
    # The soldier begins in the middle of the flag's area, in the open: a corner of sandbags stands at each side of the pole,
    # and the game refuses a place behind one. The way leads round the Sherman and the drums beside it.
    'raid': dict(
        event=True, bots=0, seconds=180, after=0,
        env=['BF_DEV_MOVE_SPAWNS=' + GUAD_US + '>-169.4,187.05,152.3', 'BF_SEEK_VEHICLE=1', 'BF_SEEK_AFTER=70',
             'BF_SEEK_POINT=-173.2,187,153.4;-180,187,157;-188.5,187,158.8;-193.402008,187.080933,162.239853',
             'BF_VEHICLE_SCRIPT=3:lsl/2,8:lsr/2,14:rt/0.3,16:rt/0.3,18:rt/0.3,20:rt/0.3,40:b/0.3'],
        at=','.join('%g' % t for t in range(76, 142, 2))),
    # Shells and a plane's bullets against our sky (D672). The Sherman stands at the Outpost once the flag is taken.
    'tank': dict(
        bots=0, seconds=125, after=0, small=3, setting=SKY,
        env=['BF_DEV_KEEP_LOOK=1', 'BF_DEV_MOVE_SPAWNS=' + GUAD_US + '>-174,187.05,160', 'BF_SEEK_VEHICLE=1', 'BF_SEEK_AFTER=45',
             'BF_SEEK_POINT=-172.027,186.861,156.724',
             'BF_VEHICLE_SCRIPT=2:rsl/2.5,5:rsu/1.2,8:rt/0.3,14:rt/0.3,20:rt/0.3'],
        at='46,48,50,52,53.5:78:0.25'),
    # The first quarter of a second of twenty shells: a spark there lives for one or two pictures and is not in every shot.
    # The gun loads for 3.1 s. The small window makes a picture quicker to take.
    'tank-film': dict(
        bots=0, seconds=145, after=0, setting=SKY, game_arg=['--window_width=960', '--window_height=540'],
        env=['BF_DEV_KEEP_LOOK=1', 'BF_DEV_MOVE_SPAWNS=' + GUAD_US + '>-174,187.05,160', 'BF_SEEK_VEHICLE=1', 'BF_SEEK_AFTER=45',
             'BF_SEEK_POINT=-172.027,186.861,156.724',
             'BF_VEHICLE_SCRIPT=2:rsl/2.5,5:rsu/1.2,' + ','.join('%g:rt/0.3' % (8 + 3.6 * i) for i in range(20))],
        at='46,52', film=','.join('%g:0.25' % (8.05 + 3.6 * i) for i in range(20))),
    'plane': dict(
        map='wake', bots=0, seconds=105, after=0, small=3, setting=SKY,
        env=['BF_DEV_KEEP_LOOK=1', 'BF_DEV_MOVE_SPAWNS=' + CARRIER_US + '>-553.17,229.597183,13.93', 'BF_SEEK_VEHICLE=1',
             'BF_SEEK_AFTER=20', 'BF_SEEK_POINT=-562.4,230.7,14.7',
             'BF_VEHICLE_SCRIPT=1:lt/60,8:rsu45/3,12:rt/1.5,16:rt/1.5,20:rt/1.5,24:rt/1.5'],
        at='22,24,26,28,30,32,33:58:0.25'),
    'plane-film': dict(
        map='wake', bots=0, seconds=85, after=0, small=3, setting=SKY,
        env=['BF_DEV_KEEP_LOOK=1', 'BF_DEV_MOVE_SPAWNS=' + CARRIER_US + '>-553.17,229.597183,13.93', 'BF_SEEK_VEHICLE=1',
             'BF_SEEK_AFTER=20', 'BF_SEEK_POINT=-562.4,230.7,14.7',
             'BF_VEHICLE_SCRIPT=1:lt/60,8:rsu45/3,12:rt/1.5,16:rt/1.5,20:rt/1.5,24:rt/1.5'],
        at='22,32', film='11.95:1.8,15.95:1.8,19.95:1.8'),
    'boss': rounds('boss', 135, 3, map='wake', env=['BF_DEV_BOSS_AT=15', 'BF_DEV_BOSS_STAGE=3', 'BF_DEV_EVENT_MUSIC=' + MUSIC,
                                                    'BF_DEV_EVENT_MUSIC_FLAGS=8', 'BF_DEV_EVENT_MUSIC_DELAY=80']),
    'ginger': rounds('boss', 150, 3, map='wake', env=['BF_DEV_BOSS_AT=15', 'BF_DEV_BOSS_STAGE=2',
                                                      'BF_DEV_BOSS_EYE=-273.8,240,-590.6,-203.3,223,-616.2']),
    # The tree stands 416 m from here, and what is above 10 degrees is in the picture: its top, and the tower beside it. The
    # original's log then says "0 terrain partitions", ours "no terrain".
    'deck': rounds('boss', 60, 2, map='wake', env=['BF_DEV_BOSS_AT=15', 'BF_DEV_BOSS_STAGE=3', 'NXR_XMAS_VIEW_LOG=1',
                                                   'BF_DEV_BOSS_EYE=-680,232,40,-440,523,-300']),
    # The camera of Reborn's own switch shows carriers, trees and presents by turns, 6 s each, and the sleigh as long as it
    # is out: of four minutes from 74 to 124 s and from 158 to 208 s. This clock begins about 30 s after the match. The hats
    # are off, as in a player's hands, so that a carried present asks for the heads by itself, and on for the last minute.
    'presents': rounds('presents', 235, 2, map='iwo', bots=16, small=2, do='0:up,126:cvar=native_x_renderer_christmas_hats=true',
                       env=['BF_DEV_PRESENTS_MINUTES=4', 'BF_DEV_MOVE_SPAWNS=' + IWO, 'NXR_XMAS_HAT_LOG=1']),
    # A whole round with every seat taken, five minutes instead of fifteen (the sleighs come at the same parts of it), and
    # what follows its end, second by second.
    'whole': rounds('presents', 325, 4, map='iwo', bots=23, small=2, at='20:264:4,266:324:1', do='0:up',
                    env=['BF_DEV_PRESENTS_MINUTES=5', 'BF_DEV_MOVE_SPAWNS=' + IWO]),
    # The golden present after the first sleigh, from a camera that has the soldier some 55 m behind it: his own weapon is in
    # the picture then, so the game clears the depth for it, as it does for every player on foot. It lands at site 17
    # because of where he stands (30 m from every soldier). Two bots, since a server without any never begins a Present Run.
    'golden': rounds('presents', 120, 1, map='iwo', bots=2, small=2, at='90:118:2', do='0:up',
                     env=['BF_DEV_PRESENTS_CAM=0', 'BF_DEV_PRESENTS_MINUTES=4',
                          'BF_DEV_CAMERA_POINTS=-91.4,23.2,-119,-92,21.4,-124', 'BF_DEV_CAMERA_TOUR=1:170',
                          'BF_DEV_MOVE_SPAWNS=' + '|'.join('%s>%d,17.5,%d' % (x.split('>')[0], -96 - i, -176 - i)
                                                            for i, x in enumerate(IWO.split('|')[:7]))]),
    # The camera stands 8 m from the soldier who runs nearest, two seconds each. The hats are off for a minute, as a player has
    # them: a present on a back says that the head was found. Then they are on, and whose head is found has one.
    # (--sample m20,30: the threads in that first minute, while presents are carried past the camera.)
    'hats': rounds('presents', 112, 1, map='iwo', bots=16, small=2, do='0:up,60:cvar=native_x_renderer_christmas_hats=true',
                   env=['BF_DEV_PRESENTS_CAM=0', 'BF_DEV_PRESENTS_MINUTES=6', 'BF_DEV_CAMERA_WATCH=60:2', 'NXR_XMAS_HAT_LOG=1',
                        'BF_DEV_MOVE_SPAWNS=' + IWO_NEAR]),
    'coral': rounds('coral', 135, 3, map='coral'),
    # A whole air raid, four minutes instead of ten (Santa and the bonus come at the same parts of it), and what follows its end.
    'raidend': rounds('coral', 290, 5, map='coral', bots=16, small=2, at='20:220:8,222:288:2', env=['BF_DEV_CORAL_MINUTES=4']),
    'skin': dict(
        bots=0, seconds=150, setting=SKY + ['cvar.bf_skin_electric = true', 'cvar.bf_skin_equipped = electric'],
        env=['BF_DEV_KEEP_LOOK=1'], do='1:rsu/0.2,30:rt/1.5,34:x/0.3,40:lt/4,42:rt/0.8,47:y,50:y',
        at='4,8,12,16,20,24,28,30.3,30.8,31.3,31.8,32.5,34.8,35.6,36.4,37.2,38,41,41.5,42.4,42.8,43.5,45,48.5,52,54'),
    'ctf': rounds('ctf', 60, 10, map='guadalcanal'),
    # What the event is drawn with, for the list of a first start (renderer/shaders/setup/matched_lists.py): all four maps in
    # one start, some 100 s each, every seat taken, the camera at the soldier who is nearest. 'all': each map with its own
    # round, and the cameras of these. Both with --env BF_RENDER_MATCH_USED=<folder>.
    'maps': dict(events='christmas', host_args=REBORN_OPS, profile='ultra', bots=23, seconds=460, after=0, small=4,
                 at='20:420:5', do='0:up', env=['BF_DEV_ROTATE_EVERY=100', 'BF_DEV_CAMERA_WATCH=230:2'],
                 server_arg=['--bf_map_rotation=guadalcanal,wake,iwo,coral', '--bf_round_end_delay=5']),
    # For maps_round.py: the four maps and the first two again, a minute each, with a picture of each.
    'round': dict(events='christmas', host_args=REBORN_OPS, profile='ultra', bots=23, seconds=460, after=0, small=4,
                  at='45:395:70', do='0:up', env=['BF_DEV_ROTATE_EVERY=70', 'BF_DEV_CAMERA_WATCH=230:2'],
                  server_arg=['--bf_map_rotation=guadalcanal,wake,iwo,coral', '--bf_round_end_delay=5']),
    # For maps_round.py --pages: what a player sees of each map from elsewhere than a soldier's eyes. A round of 72 s on each:
    # the page ENLIST NOW for 10 s, and with a flag behind it for 8 s, the soldier in the world, the change of the side by the
    # pause menu, which kills him, the scores while he waits for 10 s, the page of the other side for 10 s, the soldier again, and
    # the end of the round with its table. The first presses count from each level's own load, the change from the program's
    # start, and the round's end is the server's: how the three fall together is another in each run. So the side changes
    # every 28 s, with the press 20 s later, and the page has 12 s of them, since the camera after a death takes 8. A round then
    # has two changes at least, whatever second it begins at. One in a page's first second is not taken by the game, and the
    # next one makes up for it.
    # maps_round.py says how long each was there.
    'pages': dict(events='christmas', host_args=REBORN_OPS, profile='ultra', bots=23, seconds=395, after=0, small=4,
                  at='5:330:5', do='0:up', presses='a,lsr,lsl,lsr,lsl,y,lsr,lsl,lsr,lsl,a,a',
                  env=['BF_MENU_STEPS=' + ','.join('%d:changeteam,%d:bfa' % (t, t + 20) for t in range(45, 390, 28))],
                  server_arg=['--bf_map_rotation=guadalcanal,wake,iwo,coral', '--bf_match_time_limit=1.2',
                              '--bf_round_end_delay=5']),
    # Two maps, and between them the preset goes from Low to Ultra by our Settings, as a player does it: pause, Settings, Graphics,
    # three to the right, A, Apply, and back. (The steps count from the program's start, the pictures from some 8 s later.)
    'preset': dict(events='christmas', host_args=REBORN_OPS, profile='plain', bots=23, seconds=215, after=0, small=2,
                   at='45,54.5,57,61.5,64.5,68,75,85,100:180:20', do='0:up', setting=LOW,
                   env=['BF_DEV_ROTATE_EVERY=100', 'BF_DEV_CAMERA_WATCH=230:2', 'BF_TEST_MNK=1',
                        'BF_MENU_STEPS=60:press/esc,63:click/216/362,66:rb,68:right,69:right,70:right,71.5:a,73:y,77:key/esc,79:key/esc'],
                   server_arg=['--bf_map_rotation=guadalcanal,wake', '--bf_round_end_delay=5']),
    # Whole rounds of Reborn Operations' two times: the storm builds in 200 s instead of with the tickets. The soldier dies
    # once, so his team has fewer when the round's four minutes are over, and loses; then the scoreboard and the next round. The
    # camera goes round the map's places, 10 s each. ('ops': three rounds on one map, by night, at daybreak and by day, 110 s each.)
    'night': whole_round('guadalcanal', '--night'),
    'dawn': whole_round('wake', '--daybreak'),
    'ops': whole_round('wake', '--event reborn_ops --times night,dawn,plain --event-file "{run}/server/user/rotation_event.txt"',
                       seconds=425, env=['BF_DEV_EVENT_RAMP=90', 'BF_DEV_ROTATE_EVERY=110'],
                       server_arg=['--bf_map_rotation=wake:night,wake:dawn,wake:plain', '--bf_rotation_style=list',
                                   '--bf_rotation_times=night,dawn,plain', '--bf_round_end_delay=5']),
    'all': dict(events='ctf+presents+coral+boss', profile='ultra', bots=23, seconds=460, after=0, small=4, at='20:420:5', do='0:up',
                env=['BF_DEV_ROTATE_EVERY=100', 'BF_DEV_PRESENTS_CAM=1', 'BF_DEV_CORAL_CAM=1', 'BF_DEV_BOSS_CAM=1',
                     'BF_DEV_PRESENTS_MINUTES=4', 'BF_DEV_BOSS_AT=15', 'BF_DEV_BOSS_STAGE=3', 'BF_DEV_MOVE_SPAWNS=' + IWO],
                server_arg=['--bf_map_rotation=guadalcanal,iwo,coral,wake', '--bf_round_end_delay=5']),
    # Iwo Jima alone, for a proof of the list: with --store empty a very first start, with --store NAME-{side} twice an
    # everyday one (each side has a store of its own then, which the first run fills).
    'iwo': dict(events='christmas', map='iwo', host_args=REBORN_OPS, profile='ultra', bots=23, seconds=170, after=0, small=4,
                at='20:130:10', do='0:up', env=['BF_DEV_CAMERA_WATCH=60:2']),
    # A soldier who swims behind the US carrier in the storm, from 8 m behind: the wake that he leaves.
    'swim': dict(events='christmas', map='wake', host_args=REBORN_OPS, profile='ultra', bots=4, seconds=80, after=0, small=2,
                 at='12:62:1', do='0:up,3:lsu/60', env=['BF_DEV_CAMERA_WATCH=60:2',
                                                       'BF_DEV_MOVE_SPAWNS=' + CARRIER_US + '>-131,215.2,-550']),
    # Wake Island Frozen, the event's own level in Wake Island's place, in the storm; and what 'maps' is by night and at dawn.
    'frozen': dict(events='frozen', map='wake', host_args=REBORN_OPS, profile='ultra', bots=23, seconds=170, after=0, small=4,
                   at='20:130:5', do='0:up', env=['BF_DEV_CAMERA_WATCH=60:2']),
    # An official server of today: Reborn Operations in a round by day, for which the host lets the event's snowstorm come.
    # (--host-args= makes it a Classic one, without the storm.) No BF_DEV_KEEP_LOOK, and what a server's look switches on is
    # off before the join: so the game takes it over by itself.
    # 190 s: the program's own seconds, and the original needs 90 of them until the loading screen at such a start.
    # The soldier begins beside Wake Island's street of garlands, on Guadalcanal in the village, with a snowman and firs.
    'first': dict(events='christmas', host_args=REBORN_OPS, store='empty', profile='ultra', bots=0, seconds=190, after=0, small=2,
                  map='wake', env=['BF_DEV_MOVE_SPAWNS=' + CARRIER_US + '>283.9,233.8,216.2|' + GUAD_US + '>23.9,183.47,45.3'],
                  setting=['cvar.native_x_renderer_%s = false' % name for name in (
                      'day_night', 'sky', 'rain_lens', 'wetness', 'lamp_bloom', 'lens_flare')], at='1:60:0.5'),
}


def official(mode, more):
    """The words for the test's servers that let one of the event's rounds run, with `more` for the host."""
    os.makedirs(STORE, exist_ok=True)
    key, events = os.path.join(STORE, 'official.key'), os.path.join(STORE, 'events-%s.json' % mode)
    if not os.path.exists(key):
        with open(key, 'w') as f:
            f.write(os.urandom(32).hex())
    with open(events, 'w') as f:
        json.dump(dict({'christmas': mode != 'ctf'}, **{name: True for name in mode.split('+')}), f)
    return ['-HostArgs', f'--events-file "{events}" --official-key-file "{key}" '
                         f'--match-file "{{run}}/server/user/match.txt" {more}'.strip(),
            '-BackendArgs', f'--official-key-file "{key}"']


def load(name, path=''):
    spec = importlib.util.spec_from_file_location(name, path or os.path.join(ROOT, 'scripts', 'r2d', name + '.py'))
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


views = load('views')


def client_of(run):
    """The process id of a run's game: the one whose settings are in the run's own folder (its server's are not)."""
    out = subprocess.run(['powershell', '-NoProfile', '-Command',
                          "Get-CimInstance Win32_Process -Filter \"Name = 'bf1943.exe'\" | "
                          "ForEach-Object { \"$($_.ProcessId) $($_.CommandLine)\" }"], capture_output=True, text=True).stdout
    for line in out.splitlines():
        if os.path.basename(run) + '\\user"' in line and '--server' not in line:
            return int(line.split()[0])
    return None


def ending(run):
    """'' when a program closed as it should, else what is known. (The play script ends with 0 after a crash too.)"""
    for report in sorted(glob.glob(os.path.join(run, 'user', 'crashes', '*.txt'))):
        with open(report, encoding='utf-8', errors='replace') as f:
            return 'IT CRASHED: %s (%s)' % (' '.join(x.strip() for x in f.readlines()[2:5]), os.path.basename(report))
    try:
        with open(os.path.join(run, 'bf1943.log'), encoding='utf-8', errors='replace') as f:
            closed = any('THE GAME CLOSED NORMALLY' in line for line in f)
    except OSError:
        closed = False
    return '' if closed else 'ITS LOG DOES NOT SAY THAT IT CLOSED'


def moments(words):
    """The seconds that --at names, each once and in order."""
    found = set()
    for word in filter(None, words.split(',')):
        first, _, rest = word.partition(':')
        last, _, step = rest.partition(':')
        count = round((float(last) - float(first)) / float(step)) if rest else 0
        found.update(round(float(first) + i * float(step or 0), 3) for i in range(count + 1))
    return sorted(found)


def films(words):
    """--film's pairs: from which second on, and for how long."""
    return [tuple(float(x) for x in word.split(':')) for word in words.split(',') if word]


def later(script, seconds):
    """The inputs of a BF_MATCH_SCRIPT, all of them so many seconds later."""
    moved = []
    for item in filter(None, script.split(',')):
        at, what = item.split(':', 1)
        moved.append('%g:%s' % (float(at) + seconds, what))
    return ','.join(moved)


def seconds_of(stamp):
    return datetime.datetime.strptime(stamp, '%Y-%m-%d %H:%M:%S.%f').timestamp()


RULES = os.path.join(ROOT, 'port', 'renderer', 'features', 'api', 'test', 'rules', 'run.py')


def rules_found(folder, side, build):
    """What the checking layer wrote in a run, with the functions' names, goes to rules-<side>.txt. Its first lines."""
    reports = [os.path.join(folder, n) for n in sorted(os.listdir(folder)) if n.startswith(f'rules-{side}.') and n.endswith('.tsv')]
    if not reports:
        return ['the checking layer wrote nothing']
    said = subprocess.run([sys.executable, '-I', RULES, 'show'] + reports + ['--program', build], capture_output=True, text=True)
    with open(os.path.join(folder, f'rules-{side}.txt'), 'w', encoding='utf-8', newline='\n') as f:
        f.write(said.stdout + said.stderr)
    lines = said.stdout.splitlines()
    return lines[:1] + ([line for line in lines if line.endswith('kinds of it')] or ['no fault' if lines else 'nothing to read'])


class Program:
    """One of the two programs: its test, and the pictures of its window."""

    def __init__(self, side, a, folder):
        self.side, self.at, self.after, self.folder, self.small, self.store = side, a.at, a.after, folder, a.small, a.store
        self.run, self.code, self.shots, self.words, self.stood, self.begun = '', None, [], [], None, None
        self.films, self.film_from, self.frames = films(a.film), re.compile(a.film_from), {}
        self.beside = [self]  # the programs whose clock is one: the last one's to begin
        self.parts = os.path.join(folder, f'parts-{side}.tsv') if a.parts and side != 'ref' else ''
        user = os.path.join(folder, 'user-' + side)
        os.makedirs(user)
        with open(os.path.join(user, 'bf1943-settings.txt'), 'w', newline='\n') as f:
            f.write('# Battlefield 1943 PC settings (our menu)\n')
            f.writelines(f'{name} = {value}\n' for name, value in views.PROFILES[a.profile].items())
            f.writelines(line + '\n' for line in a.setting)
            f.write('cvar.native_x_renderer_gpu_sections = true\n' if self.parts else '')
        if a.after_run:  # a player's next evening: what the earlier run left behind, and the word whose version it is
            shutil.copytree(os.path.join(a.after_run, 'user', 'cache'), os.path.join(user, 'cache'))
            with open(os.path.join(a.after_run, 'user', 'bf1943-settings.txt'), encoding='utf-8') as f:
                said = [line for line in f if line.startswith('shaders_prepared_for')]
            with open(os.path.join(user, 'bf1943-settings.txt'), 'a', newline='\n') as f:
                f.writelines(line.rstrip() + '\n' for line in said)
        presses = a.presses.split(',') if a.presses else ['a'] + ['lsr' if a.kit > 0 else 'lsl'] * abs(a.kit) + ['a', 'a']
        script = (a.do or '0:up') + (',' + a.our_do if a.our_do and side != 'ref' else '')
        env = ['BF_SPAWN_PRESSES=' + ','.join(presses), 'BF_MATCH_SCRIPT=' + later(script, a.after),
               f'BF_DEV_HUMANS_TEAM={a.team}'] + (['BF_DEV_CHRISTMAS=2'] if a.event else []) + a.env
        self.cmd = [sys.executable, '-I', os.path.join(ROOT, 'scripts', 'r2d', 'game_test.py'), '--name', f'{a.name}-{side}',
                    '--map', a.map, '--bots', str(a.bots), '--seconds', str(a.seconds), '--route', 'none']
        for item in env:
            self.cmd += ['--env', item]
        if side != 'ref':
            build = self.build = os.path.abspath(a.other if side == 'other' and a.other else a.build)
            self.cmd += ['--build', build, '--env', '_NT_SYMBOL_PATH=' + build]  # (the names in the profile)
            if a.rules is not None:
                more = load('run', RULES).environment(os.path.join(folder, 'rules-' + side))
                for name, value in dict(more, BF_RULES_PAINT=a.rules).items():
                    self.cmd += ['--env', f'{name}={value}']
            if side == 'other' and a.against:
                self.cmd += ['--env', a.against]
            if self.parts:
                self.cmd += ['--env', 'BF_RENDER_PARTS_TRACE=' + self.parts]
            if a.sample:
                more = '' if side == 'our' else '-other'
                self.cmd += ['--env', 'BF_DRAW_REPORT=' + os.path.join(folder, 'report' + more),
                             '--env', 'BF_RENDER_PROFILE=' + (a.sample if ',' in a.sample else a.sample + ',20'),
                             '--env', 'BF_RENDER_PROFILE_OUT=' + os.path.join(folder, f'profile{more}.txt')]
        # The PC's own mouse turns no soldier of a test (views.py does the same).
        self.cmd += ['--', '-UserFrom', user, '-GameArgs', ' '.join(['--mnk_mouse=false'] + a.game_arg)]
        # The server list says the map that runs, as a real server does: a join makes that one's pipelines first.
        host = a.host_args or ''
        if '--map ' not in host:
            host = f'{host} --map "{TITLES[a.map]}"'.strip()
        if not a.events:
            self.cmd += ['-HostArgs', host]
        if a.server_arg:
            self.cmd += ['-ServerArgs', ' '.join([f'--bf_bots={a.bots}'] + a.server_arg)]
        if a.events:
            self.cmd += official(a.events, host)

    def start(self, group):
        env = dict(os.environ, **({'BF_TEST_STORE': self.store.replace('{side}', self.side)} if self.store else {}))
        if group:
            env['BF_TEST_TOGETHER'] = group
        self.process = subprocess.Popen(self.cmd, env=env, cwd=HOME, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
        self.threads = [threading.Thread(target=self.read), threading.Thread(target=self.shoot)]
        self.threads += [threading.Thread(target=self.film)] if self.films else []
        for t in self.threads:
            t.start()

    def read(self):
        for line in self.process.stdout:
            line = line.rstrip()
            self.words.append(line)
            found = re.match(r'seat (\d): (\S+)$', line)
            if found:
                self.run = os.path.join(LOCAL, 'seat' + found[1], 'runs', found[2])
            print(f'{self.side}: {line}', flush=True)
        self.code = self.process.wait()

    def rest(self, until):
        """Waits for a moment, or for the test's end: a game that was stopped in its first minute held up all that came behind
        it for the other seven (25 Dec 2026)."""
        while (left := until - time.time()) > 0 and self.process.poll() is None:
            time.sleep(min(left, 0.5))

    def shoot(self):
        ctypes.windll.user32.SetThreadDpiAwarenessContext.argtypes = [ctypes.c_void_p]
        ctypes.windll.user32.SetThreadDpiAwarenessContext(ctypes.c_void_p(-4))  # per monitor v2: real pixels
        begin = None
        while begin is None:
            if self.process.poll() is not None:
                return
            time.sleep(0.2)
            try:
                with open(os.path.join(self.run, 'bf1943.log'), encoding='utf-8', errors='replace') as f:
                    found = START.search(f.read())
            except OSError:
                continue
            if found:
                begin = self.begun = seconds_of(found[1]) + self.after
        while any(other.begun is None and other.process.poll() is None for other in self.beside):
            time.sleep(0.2)
        begin = max(other.begun or begin for other in self.beside)
        window, writer = None, views.Writer()
        pid = client_of(self.run)
        for t in self.at:
            self.rest(begin + t)
            try:
                window = window or views.window_of(pid)
                before = time.time()
                picture = views.grab(window)
                self.shots.append({'at': t, 'taken': round((before + time.time()) / 2 - begin, 3), 'file': f'{self.side}_{t:g}.png'})
                writer.save(picture.reduce(self.small) if self.small > 1 else picture, os.path.join(self.folder, f'{self.side}_{t:g}.png'))
            except Exception as error:  # a missing picture is written down, never made up
                self.shots.append({'at': t, 'error': str(error)})
        writer.end()
        with open(os.path.join(self.run, 'bf1943.log'), encoding='utf-8', errors='replace') as f:
            found = STANDS.search(f.read())
        self.stood = round(seconds_of(found[1]) - begin, 1) if found else None

    def film(self):
        ctypes.windll.user32.SetThreadDpiAwarenessContext.argtypes = [ctypes.c_void_p]
        ctypes.windll.user32.SetThreadDpiAwarenessContext(ctypes.c_void_p(-4))
        begin = None
        while begin is None:
            if self.process.poll() is not None:
                return
            time.sleep(0.1)
            try:
                with open(os.path.join(self.run, 'bf1943.log'), encoding='utf-8', errors='replace') as f:
                    begin = next((seconds_of(line[:23]) for line in f if self.film_from.search(line)), None)
            except OSError:
                continue
        window = views.window_of(client_of(self.run))
        for number, (first, length) in enumerate(self.films, 1):
            self.rest(begin + first)
            taken = []
            while (now := time.time() - begin - first) < length:
                try:
                    picture = views.grab(window)
                    taken.append((round(1000 * now), picture.reduce(2) if picture.width > 2000 else picture))
                except OSError:  # the window is gone
                    break
            for ms, picture in taken:  # written after the film: a picture takes as long to write as to take
                picture.save(os.path.join(self.folder, f'{self.side}_f{number}_{ms:04d}.jpg'), quality=92)
            self.frames[number] = [ms for ms, _ in taken]

    def end(self):
        for t in self.threads:
            t.join()


def in_one_seat(programs, seconds):
    """Runs them one after the other, for one place in the line."""
    line = load('one_seat')
    if len(programs) * (line.START + seconds) > line.MOST:
        sys.exit(f'{len(programs)} times {seconds} s and their starts: a test holds its seat for {line.MOST} s at most')
    seat, held = line.game_test.take(False, 4 * 3600)
    os.environ['BF_TEST_SEAT'] = str(seat)
    for one in programs:
        one.start('')
        one.end()
    for lock in held:
        lock.close()


def parts_of(folder, programs):
    """What each part of a frame took of the card in each program, a line for each part. The traces go: they are big."""
    took = {}
    for one in programs:
        if not one.parts or not os.path.exists(one.parts):
            continue
        with open(one.parts, encoding='utf-8', errors='replace') as f:
            for line in f:
                cells = line.rstrip('\n').split('\t')
                try:  # (the last line of a program that was stopped can be a half one)
                    ms = float(cells[3]) - float(cells[2])
                except (IndexError, ValueError):
                    continue
                took.setdefault(cells[1], {}).setdefault(one.side, []).append(ms)
        os.remove(one.parts)
    lines = []
    for part in sorted(took):
        for side, times in took[part].items():
            times.sort()
            lines.append(f'{part:24s} {side:6s} {len(times):7d} times  least {times[0]:.3f}  tenth {times[len(times) // 10]:.3f}  '
                         f'middle {times[len(times) // 2]:.3f}  mean {sum(times) / len(times):.3f} ms')
    if lines:
        with open(os.path.join(folder, 'parts.txt'), 'w', encoding='utf-8', newline='\n') as f:
            f.write('\n'.join(lines) + '\n')
    return lines


def sheet(folder, programs, width=1280):
    """Each moment's pictures beside each other, one moment a row."""
    from PIL import Image, ImageDraw
    rows = []
    width = min(width, 100000 // len(programs[0].at))  # (a JPEG has 65,500 rows at most)
    for t in programs[0].at:
        row = []
        for p in programs:
            path = os.path.join(folder, f'{p.side}_{t:g}.png')
            if os.path.exists(path):
                picture = Image.open(path).convert('RGB')
                picture = picture.resize((width, round(picture.height * width / picture.width)), Image.LANCZOS)
                taken = [s['taken'] for s in p.shots if s['at'] == t and 'taken' in s]
                ImageDraw.Draw(picture).text((8, 6), f'{p.side} {taken[0] if taken else t:g} s', fill=(255, 255, 0))
                row.append(picture)
        if row:
            rows.append(row)
    if not rows:
        return
    height = max(p.height for row in rows for p in row)
    out = Image.new('RGB', (width * len(programs), height * len(rows)))
    for y, row in enumerate(rows):
        for x, picture in enumerate(row):
            out.paste(picture, (x * width, y * height))
    out.save(os.path.join(folder, 'sheet.jpg'), quality=88)


def main():
    p = argparse.ArgumentParser()
    p.add_argument('name')
    p.add_argument('build', nargs='?', default='')
    p.add_argument('--only', choices=['ref', 'our'])
    p.add_argument('--other', default='')
    p.add_argument('--against', default='')
    p.add_argument('--map', default='guadalcanal')
    p.add_argument('--team', type=int, default=1, choices=[1, 2])
    p.add_argument('--kit', type=int, default=0)
    p.add_argument('--presses', default='', help='on the page where one enlists, after each load, 2 s apart (BF_SPAWN_PRESSES)')
    p.add_argument('--do', default='')
    p.add_argument('--our-do', default='', help='more of the same for our program alone')
    p.add_argument('--at', default='2')
    p.add_argument('--film', default='')
    p.add_argument('--film-from', default='BF seek: in a vehicle')
    p.add_argument('--after', type=float, default=40)
    p.add_argument('--profile', default='plain', choices=sorted(views.PROFILES))
    p.add_argument('--event', action='store_true')
    p.add_argument('--setting', action='append', default=[])
    p.add_argument('--env', action='append', default=[])
    p.add_argument('--game-arg', action='append', default=[])
    p.add_argument('--host-args', default='')
    p.add_argument('--server-arg', action='append', default=[])
    p.add_argument('--world', default='')
    p.add_argument('--store', default='')
    p.add_argument('--after-run', default='', help='the folder of an earlier run: this one is the same player\'s next evening')
    p.add_argument('--events', default='', help="one of the event's rounds, on a server that may run it (see rounds)")
    p.add_argument('--common', action='store_true', help='one clock for both programs, so that pictures are of one moment')
    p.add_argument('--bots', type=int, default=2)
    p.add_argument('--seconds', type=int, default=170)
    p.add_argument('--sample', default='')
    p.add_argument('--small', type=int, default=1)
    p.add_argument('--rules', type=int, choices=[0, 1, 2])
    p.add_argument('--parts', action='store_true')
    p.add_argument('--one-seat', action='store_true')
    p.add_argument('--recipe', choices=sorted(RECIPES))
    recipe = p.parse_known_args()[0].recipe
    p.set_defaults(**RECIPES.get(recipe, {}))
    a = p.parse_args()
    a.at = moments(a.at)
    if a.world:
        weather = load('pair', os.path.join(ROOT, 'port', 'renderer', 'features', 'weather', 'test', 'pair.py'))
        a.host_args = (a.host_args + ' ' + weather.host_args(a.world)).strip()  # the server's own --bf_world_... do nothing here
    sides = [a.only] if a.only else ['our', 'other'] if a.other or a.against else ['ref', 'our'] if a.build else ['ref']
    folder = os.path.join(LOCAL, 'event', a.name + time.strftime('_%m%dT%H%M%S'))
    os.makedirs(folder)
    programs = [Program(side, a, folder) for side in sides]
    if a.one_seat:
        in_one_seat(programs, a.seconds)
    else:
        if a.common:
            for one in programs:
                one.beside = programs
        for one in programs:
            one.start('event-%s-%d,%d' % (a.name, os.getpid(), len(programs)) if len(programs) > 1 else '')
        for one in programs:
            one.end()
    with open(os.path.join(folder, 'run.json'), 'w', newline='\n') as f:
        json.dump({'command': sys.argv[1:], 'after': a.after, 'film': a.film, 'by_seat': 'vehicle' in a.film_from,
                   'programs': [{'side': o.side, 'run': o.run, 'code': o.code, 'stood': o.stood,
                                 'shots': o.shots, 'films': o.frames} for o in programs]}, f, indent=1)
    sheet(folder, programs)
    print('\n'.join(parts_of(folder, programs)))
    good = True
    for one in programs:
        taken = sum('file' in s for s in one.shots)
        # (A film from the loading screen on has the soldier at its end, and so have the pages.)
        stood = one.stood is not None and one.stood < a.at[0 if a.at[0] > 1 and not a.presses else -1]
        end = ending(one.run or '')
        good = good and one.code == 0 and taken == len(a.at) and stood and not end
        print(f'{one.side}: exit code {one.code}, {taken} of {len(a.at)} pictures, ' + (
            f'the soldier stood at {one.stood:g} s' if stood else 'THE SOLDIER DID NOT STAND IN TIME') + ', ' + (
            end or 'it closed normally'))
        if a.rules is not None and one.side != 'ref':
            print('\n'.join(f'{one.side}, the checking layer: {line}' for line in rules_found(folder, one.side, one.build)))
    print(folder)
    return 0 if good else 1


if __name__ == '__main__':
    sys.exit(main())
