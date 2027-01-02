"""The original and ours in one match at the same moment, kind of weather by kind of weather (docs/r2d/sky.md).

  python -I port/renderer/features/weather/test/pair.py run --name NAME --map wake --cases day,night,rain,storm
         --spot village,shore [--b FOLDER] [--profile ultra] [--settle 30] [--cost 10] [--fps 30]
  python -I port/renderer/features/weather/test/pair.py run --name NAME --map iwo --cases day,storm,day,snow --follow 90 --spot sun
  python -I port/renderer/features/weather/test/pair.py run --name ONE --clock 110 --b none ...    the original alone, then
  python -I port/renderer/features/weather/test/pair.py run --name TWO --clock 110 --a none ...    ours alone, and
  python -I port/renderer/features/weather/test/pair.py join ONE TWO NAME                          the two made a pair
  python -I port/renderer/features/weather/test/pair.py show RUN     the numbers and the sheet of a run again
  python -I port/renderer/features/weather/test/pair.py table RUN [RUN ..] [--floor RUN]   the rows of the page
  python -I port/renderer/features/weather/test/pair.py said RUN     what both wrote about their sky, number by number
  python -I port/renderer/features/weather/test/pair.py start RUN [RUN ..]   when each program had what while it started
  python -I port/renderer/features/weather/test/pair.py waves RUN [RUN ..] [--spot sea]   the sea of both by its light and detail
  python -I port/renderer/features/weather/test/pair.py ground RUN   the maps after a match's first against the original's
  python -I port/renderer/features/weather/test/pair.py cases        the kinds of weather, what the host is told, the places

One server, and both programs join its match. So both show the same world: the same hour, the same clouds, the same
strike of lightning, the same storm on its way. The server's program is the original's. `--a` and `--b` name the two
programs: `ref` is the original, else a folder with bf1943.exe. `--a ref` is the default; `--a ref --b ref` gives the
difference that two runs of the original have. `none` is no program: the other one is alone in the match and needs one
seat only (its reports, its memory, its long frames).

--clock S: one program by the world's clock, in one seat with half the memory. The host's hour, clouds, strikes and storm
run on one clock that begins with the server's world. So two servers with the same options show the same world at the same
second of it. The first pictures come at second S and everything after it at a second that only the options decide. `join`
puts two such runs together, picture by picture: the original's needs taking once, ours again after each change, and the
original taken twice gives its difference with itself. With both programs named they run one after the other on the one
seat, and are joined at the end.

--spot: the places where the cameras stand still (the benchmark's camera "spot"), one after the other for each kind of
weather: names of the list SPOTS or six numbers, x,y,z and the point looked at. The next places are written into the
memory of both programs while they run, so all of it is one match and one load.
--cases: one kind of weather after the other, without loading again: the script is the match's admin and sets the host's
world as the F9 panel does. The programs ease a new weather in. After --settle seconds both windows are saved --shots
times at the same moment. A difference is taken three ways: `mean` and `bias` at 160 x 90 (B minus A, levels of 255),
where a drop or a flake does not count; `fine`, the mean at full size; `apart`, the share of pixels 12 levels or more
apart; `specks`, how much falls (drops and flakes against what is behind them, in the upper third) in each of the two.
Of the shots of a place the middle one counts: one of them may have caught a flash of lightning in one program
alone. The ground stays wet and white from one kind to the next, in both alike: name the dry ones first.
--cost: after the pictures both are left alone for so many seconds, and what each used of the card and the processor in
that time is written down (scripts/r2d/cost.py), with the frame times and the card's time for each part of a frame (the
setting native_x_renderer_gpu_sections, which both programs have). With --fps both draw the same number of frames, so
that what runs once a second costs both the same a frame (30 is the least the game takes).
The card's memory decides whether a cost says anything. When the programs of the PC want more than the card has, Windows
moves textures out to the PC's memory and every pass takes 5 to 20 times as long, in both programs. So the measuring
waits up to --room seconds until neither has anything moved out, and a cost taken on a full card is marked FULL.
--follow: how the weather changes while a match runs. Each kind stays so many seconds, one after the other without a
pause (a kind may come again), and both windows are taken once a second, small. It gives the largest steps from one
second to the next, every long frame with its moment after the last change, and the memory of both every ten seconds.
Without --follow a kind that is named twice in a row goes on: nothing is told anew, and its next pictures (kind.2, kind.3)
show what has grown or dried since.
With --hour all kinds have the same hour: a new hour is no weather and changes the light at once.
--scout: at the end one small picture from each of these places, to choose a place for the next run.
--way "x,y,z,lx,ly,lz;..": in each kind of weather both cameras then fly along these places in step (--speed),
with --shots pictures on the way: what smears, lags or flickers only while the view moves. The two are a frame or
so apart there, so its numbers are larger: look at the pictures.
--then MAP:PLACE[,PLACE] --then-cases a,b: after the kinds of --cases the match goes to a second map, as after a round's
end, and both programs with it. Then the kinds of --then-cases there, at each of the places. More than one --then: more
maps, one after the other. For what a map keeps from the maps before it. With --follow each of these maps is looked at
once a second from its start, that many seconds at each place in each kind, and `ground` judges them. That goes with
--clock too. With --soldiers there is no place: --then MAP (the soldier's own view has the map in its corner).
--rounds night,plain with --cases off --then MAP:PLACE --then-cases off --follow 90: Reborn Operations. The server deals
these times, one a round (night, dawn or plain), and the second round is looked at from its start. By itself its storm
comes with the lost tickets: --server-env BF_DEV_EVENT_RAMP=60 brings it within so many seconds.

--slow 30,5,2, with --follow and as many --cases: a slow computer. Both programs draw so many frames a second in each of
these stretches, by the game's own test switch (BF_DEV_SLOW_FRAMES), whose number is written over while they run: loading
goes on at 30. Never fill the card's memory to make a program slow: other programs of this PC need it.

--film S: what each window shows while its program starts, a small picture twice a second until S seconds after it stands
at its place, on one sheet (film_A.jpg) with the seconds since the level's loading screen. `start` gives the moments of
the same time from the logs of any run, also of game_test.py's: when the sky's pipelines were there, its first picture,
the level. --first: both begin with an empty cache and an empty store of the driver's, as at a program's first start
(BF_TEST_STORE=user keeps the driver's own; ours then has weather programs that the driver has never seen all the same).

--soldiers: no camera, both players stand where they spawn, with their gun: for what the rain does to the gun, the hands
and the vehicle at the base. Each program has a server of its own then, told the same world at the same moment, so that
both soldiers are of one team and carry the same gun. The clouds of the two worlds are a few seconds apart.

It takes a seat of the game tests (scripts/r2d/game_test.py) for each game it runs, so mostly two of the three, one after
the other as the PC's memory has room for them, and holds them for 8 minutes at most: a run that would take longer
is refused. Two games in ultra hold 10 GB of the PC's memory. A run goes to local/r2d/views/<name>_<time>.
"""
import argparse
import bisect
import ctypes
import ctypes.wintypes as wt
import datetime
import importlib.util
import json
import math
import os
import re
import shutil
import socket
import struct
import subprocess
import sys
import threading
import time

ROOT = os.path.normpath(os.path.join(os.path.dirname(os.path.abspath(__file__)), *['..'] * 5))


def load(name, path):
    spec = importlib.util.spec_from_file_location(name, path)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


views = load('views', os.path.join(ROOT, 'scripts', 'r2d', 'views.py'))
game_test, cost = views.game_test, views.cost
times_pipe = load('times_pipe', os.path.join(ROOT, 'scripts', 'r2d', 'times_pipe.py'))
LEVELS = {'large': 'Levels/Large_Conquest', 'wake': 'Levels/Wake_island_s', 'guadalcanal': 'Levels/Guadal_Canal', 'iwo': 'Levels/Iwo_Jima_s',
          'coral': 'Levels/Coral_sea', 'wake-air': 'Levels/Wake_island_air', 'guadalcanal-air': 'Levels/Guadal_Canal_air', 'iwo-air': 'Levels/Iwo_Jima_air',
          'wake-rush': 'Levels/Wake_island_rush', 'guadalcanal-rush': 'Levels/Guadal_Canal_rush', 'iwo-rush': 'Levels/Iwo_Jima_rush', 'sea-rush': 'Levels/Sea_rush',
          'arran': 'Levels/Isle_of_Arran', 'arran-large': 'Levels/Isle_of_Arran_large', 'arran-rush': 'Levels/Isle_of_Arran_rush'}
# The places of the pictures: x, y, z and the point looked at, in metres of the level.
SPOTS = {
    'wake': {'deck': (-175, 253, -661, -150, 250, -632), 'village': (275, 243, 190, 274, 235, 225),
             'carrier': (-97.4, 314, -740.2, -26, 234, -61), 'lagoon': (-40, 260, -140, 40, 214, 0),
             'shore': (-150, 219, -400, -100, 219, -320), 'grass': (240, 222, 140, 232, 218, 150),
             'sea': (-60, 220, -500, -60, 215, -484), 'high': (-26, 365, -350, -26, 345, -61),
             # Up at the sky from the village: north (+z), where the aurora stands, and west (+x), where a moon sets.
             # South (-z) and high up, where a full moon stands towards midnight.
             'north': (275, 243, 190, 274, 268, 225), 'west': (275, 243, 190, 310, 268, 195),
             'south': (275, 243, 190, 275, 278, 155),
             # The beach houses that BF_BENCH_EXPLODE_WHAT=beachhouse (or _t0) with _NEAR=14,-164,26 blows up, and the
             # other way from the same place.
             'houses': (50, 241, -204, 14, 228, -164), 'turned': (50, 241, -204, 86, 228, -244)},
    'guadalcanal': {'village': (22, 196, 45, 45, 191, 75), 'base': (170, 207, 352, 190, 200, 380),
                    'high': (-47, 323, -200, -47, 303, 84),
                    # The two jeeps of the American base from near.
                    'jeep': (-257, 183.9, -244.5, -262, 182.2, -239.8), 'jeep2': (-249.7, 183.9, -255, -244.7, 182.2, -259.8)},
    'iwo': {'sun': (35, 38, 65, 20, 34, 95), 'high': (-145, 155, -400, -145, 135, -126)},
    'coral': {'nest': (72, 158, -41, 60, 154, -25), 'high': (14, 250, -300, 14, 230, -7)},
}


def places(level, words):
    """[(name, six numbers)] of what --spot said."""
    out = []
    for word in words:
        numbers = re.fullmatch(r'\s*(-?[\d.]+\s*,\s*){5}-?[\d.]+\s*', word)
        for each in [word] if numbers else [x for x in word.split(',') if x]:
            if not numbers and each not in SPOTS.get(level, {}):
                raise SystemExit(f'no place {each} on {level}: ' + ', '.join(SPOTS.get(level, {})) + ', or six numbers')
            at = tuple(float(x) for x in each.split(',')) if numbers else tuple(map(float, SPOTS[level][each]))
            out.append((next((n for n, v in SPOTS.get(level, {}).items() if tuple(map(float, v)) == at), f'at{len(out)}'), at))
    return out


# ---- the kinds of weather, as a match's host sets them ----

LINES = ('clear', 'rain', 'thunderstorm', 'hurricane', 'snow', 'blizzard', 'dust', 'sandstorm')
LEVELS_OF = ('fair', 'light', 'medium', 'heavy', 'full')
PLAIN = {'day_night': True, 'time': 16.0, 'day_minutes': 0.0, 'cloud_cover': 0.35, 'cloud_rate': 0.33, 'weather': 0.0,
         'fog': 0.0, 'ground_fog': 0.0, 'wind': 0.3, 'cloud_height': 250.0, 'dynamic_storm': False, 'storm_type': 0,
         'ground_fog_height': 0.5, 'ground_fog_sparse': 0.7, 'temperature': 15.0, 'dust': 0.0, 'aurora': 0, 'date': 0,
         'weather_preset': ''}


def world(time, **more):
    return dict(PLAIN, time=time, **more)


def preset(name, time, cover, weather, wind, fog, temperature=15.0, dust=0.0, **more):
    """A preset of the Custom Match page with its quantities (WeatherSphere's weather_presets.cpp)."""
    return world(time, weather_preset=name, cloud_cover=cover, weather=weather, wind=wind, fog=fog,
                 temperature=temperature, dust=dust, **more)


CASES = {
    'off': None,                                                            # nothing told: the server's own world
    'later': None,                                                          # the same, --settle seconds later
    'day': preset('clear', 16, 0.0, 0.0, 0.089, 0.0),
    'noon': preset('clear', 12, 0.0, 0.0, 0.089, 0.0),
    'clouds': world(14, cloud_cover=0.6, weather=0.35),
    'calm': world(15, wind=0.0),
    'gale': world(15, cloud_cover=0.6, weather=0.35, wind=1.0),
    'fog': world(8, weather=0.2, wind=0.2, fog=0.5, ground_fog=0.7),
    'dawn': world(6 + 1 / 6, cloud_cover=0.15, fog=0.15, ground_fog=0.35, wind=0.15, ground_fog_height=1.2,
                  ground_fog_sparse=0.6),                                   # Daybreak's first light
    'dusk': preset('clear', 17.6, 0.35, 0.0, 0.2, 0.0),
    'night': world(18.5, cloud_cover=0.15),                                 # Night Ops' clear night
    'midnight': world(23.5),
    'overcast': preset('rain', 15, 0.75, 0.5, 0.164, 0.3),                  # Rain, Soft: wet ground, no rain falling
    'rain': preset('thunderstorm_light', 15, 0.85, 0.827, 0.327, 0.775),
    'storm': preset('thunderstorm_full', 16, 1.0, 0.95, 1.0, 1.0),
    'nightstorm': world(18.5, cloud_cover=0.9, weather=1.0, fog=0.5, ground_fog=0.5),  # Night Ops' full storm
    'hurricane': preset('hurricane_full', 16, 1.0, 0.95, 1.0, 1.0, storm_type=1),
    'dust': preset('sandstorm_full', 15, 0.85, 0.0, 0.854, 1.0, 49.0, 1.0),
    'snow': preset('snow', 14, 0.7, 0.583, 0.089, 0.5, -1.1),               # Snow, Soft: lying snow, a rare flake
    'blizzard': preset('blizzard_medium', 14, 0.85, 0.753, 0.464, 0.75, -1.1),
    'aftersnow': world(13, cloud_cover=0.15, wind=0.15, temperature=-3.0),   # the clear, cold day after: name it behind a snowy one
    'blizzardfull': preset('blizzard_full', 14, 1.0, 0.95, 1.0, 1.0, -1.1),
    # 0.4.8.14's nights: the aurora from Calm (1) to Extreme (4), and a day of 1943 with its stars, sun and moon: 4 April
    # has no moon, 10 April a waxing one in the west by evening, 19 May a full one, 21 June and 21 December the sun's
    # highest and lowest path.
    'calmaurora': world(18.5, cloud_cover=0.15, aurora=1),
    'aurora2': world(20.0, cloud_cover=0.15, aurora=2),
    'aurora3': world(21.5, cloud_cover=0.15, aurora=3),
    'aurora': world(23.0, cloud_cover=0.15, aurora=4),
    'aurorasnow': preset('snow', 23.0, 0.35, 0.3, 0.089, 0.0, -1.1, aurora=3),
    'stars': world(22.0, cloud_cover=0.1, date=94),
    'halfmoon': world(20.5, cloud_cover=0.1, date=100),
    'fullmoon': world(23.0, cloud_cover=0.25, date=139),
    'june': world(12.0, date=172),
    'december': world(15.5, date=355),
    # The sun's path of the longest and the shortest day: a morning, the noon, an evening.
    'june8': world(8.0, date=172),
    'june17': world(17.0, date=172),
    'december8': world(8.0, date=355),
    'december12': world(12.0, date=355),
    # A storm that comes and goes: from Light to Full and back at the host's own turns (the dynamic storm).
    'wander': preset('thunderstorm_light', 15, 0.85, 0.827, 0.327, 0.775, dynamic_storm=True),
}
ADMIN = 'pair'  # the key by which the host knows this script for the match's admin
CHANGE = 45  # seconds from the end of a map to the first look at the next one, when more than one map is watched
LOAD = 120  # seconds from a seat to its program in the match, on a full PC (100 to 150)
APART = 80  # seconds between a test's two seats, when the PC has the memory
SECOND = 240  # seconds the first program waits for the second's seat
STEADY = 33.34375  # ms a frame, the start of a --slow run: a number the script finds again in the program's data
HOLD = 480  # seconds a test may hold its seats (docs/recomp-into-decomp.md)


class Plan:
    """The seconds of the world's clock at which a run does each thing (--clock)."""

    def __init__(self, a, places_, way=0.0):
        self.settle, self.still = a.settle, a.still
        self.place = a.every * a.shots + (a.cost + 3.5 if a.cost else 0.5)  # the pictures of a place and its cost
        self.kind = a.settle + places_ * (self.place + a.still) - a.still + (a.still + way if way else 0.0)
        self.first, self.places = a.clock, places_

    def pictures(self, kind, place):
        """When the pictures of a place begin; the place after the last one is the way."""
        return self.first + kind * self.kind + place * (self.place + self.still)

    def move(self, kind, place):
        return self.pictures(kind, place) - self.still

    def tell(self, kind):
        return self.pictures(kind, 0) - self.settle


def world_args(case, more=()):
    if CASES[case] is None:
        return list(more)
    said = [f'--bf_world_{k}={str(v).lower() if isinstance(v, bool) else v}' for k, v in CASES[case].items() if v != '']
    return ['--bf_world_weather_system=true', f'--bf_world_admin_key={ADMIN}'] + said + list(more)


def host_args(case):
    """The same for a match whose world the host has (server/gmhost.py), as in the tests with a soldier."""
    words = ['--custom-world', '--weather-system']
    for k, v in (CASES[case] or {}).items():
        if k == 'day_night':
            words += ['--day-night'] * v
        elif k not in ('dynamic_storm', 'ground_fog_height', 'ground_fog_sparse') and v != '':
            words += ['--' + k.replace('_', '-'), str(v)]
    return ' '.join(words)


def preset_bytes(name):
    line, _, level = name.partition('_')
    if line not in LINES:
        return bytes((255, 255))
    storm = line in ('thunderstorm', 'hurricane', 'blizzard', 'sandstorm')
    return bytes((LINES.index(line), LEVELS_OF.index(level) if level else 4 if storm else 0))


def tell_host(address, case):
    """The host's world set to a case, as the F9 panel of an admin's game sends it (weather_state_codec.h's change, the
    settings touched, then the climate). The host's answer, or None."""
    w = CASES[case]
    if w is None:
        return None
    ask = b'BF43WRLD' + bytes((1, 1)) + b'\x04pair' + bytes((len(ADMIN),)) + ADMIN.encode()
    ask += bytes((int(w['day_night']),)) + struct.pack('>9f', w['time'], w['day_minutes'], w['cloud_cover'], w['cloud_rate'],
                                                       w['weather'], w['fog'], w['ground_fog'], w['wind'], w['cloud_height'])
    ask += bytes((int(w['dynamic_storm']), w['storm_type']))
    ask += struct.pack('>2f', w['ground_fog_height'], w['ground_fog_sparse']) + struct.pack('>H', 0x3FFF)
    ask += preset_bytes(w['weather_preset']) + struct.pack('>2f', w['temperature'], w['dust'])
    ask += struct.pack('>BH', w['aurora'], w['date'])  # (a host before 0.4.8.13 does not read them)
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as s:
        s.bind((address, 0))
        s.settimeout(1.0)
        for _ in range(5):
            s.sendto(ask, (address, 18300))
            try:
                answer = s.recv(2048)
            except (socket.timeout, OSError):
                continue
            if answer[:8] == b'BF43WRLR':
                if not answer[9] & 2:
                    raise SystemExit('the host does not take this script for its admin')
                return answer
    raise SystemExit('the host did not answer')


# ---- the seats ----

class Seats:
    """The seats of this test, one for each program. Before each the PC's memory must have room for one more game
    (game_test.room), so each program starts with its seat, not both at the end. The test stands in the tests' line until
    it has its last seat: nobody who came later takes one in between, and two such tests never hold a seat the other
    needs."""

    def __init__(self):
        game_test.end_together()
        self.folder, self.mine, self.place = game_test.join_line(time.time())
        self.held = {}

    def again(self, wait):
        """Waits until the seat it holds may have one more game, the one before it having ended."""
        end = time.time() + wait
        while game_test.room():
            if time.time() > end:
                raise SystemExit('no memory for the second program in time')
            time.sleep(1)
        game_test.starts_now()

    def next(self, wait):
        """The number of one more free seat."""
        end, said = time.time() + wait, ''
        while True:
            why = game_test.room() if game_test.first_in_line(self.folder, self.mine) else 'waits in line'
            if not why:
                for n in game_test.SEATS:
                    f = game_test.lock(f'seat{n}') if n not in self.held else None
                    if f and game_test.clear_seat(n):
                        self.held[n] = f
                        game_test.starts_now()
                        return n
                    if f:
                        f.close()
                why = f'waits for a seat, has {len(self.held)}'
            if why != said:
                print(why, flush=True)
                said = why
            if time.time() > end:
                print('no seat in time', flush=True)
                raise SystemExit(75)
            time.sleep(3)

    def leave_line(self):
        if self.place:
            self.place.close()
            self.place = None
            try:
                os.remove(os.path.join(self.folder, self.mine))
            except OSError:
                pass

    def close(self):
        self.leave_line()
        for f in self.held.values():
            f.close()


# ---- numbers in a program that runs ----

class Cell:
    """A number that a program read from its environment and keeps in its own data: looked for there and written over. So
    the bench's still camera goes to the next place (bench_freecam.cpp, Pose) and the server to the next map
    (server_rotation.cpp, dev_after) while they run."""

    def __init__(self, pid, first):
        self.k32 = ctypes.WinDLL('kernel32', use_last_error=True)
        self.k32.OpenProcess.restype = wt.HANDLE
        for name in ('ReadProcessMemory', 'WriteProcessMemory'):
            getattr(self.k32, name).argtypes = [wt.HANDLE, ctypes.c_void_p, ctypes.c_void_p, ctypes.c_size_t, ctypes.c_void_p]
        self.k32.K32EnumProcessModules.argtypes = [wt.HANDLE, ctypes.c_void_p, wt.DWORD, ctypes.c_void_p]
        self.handle = self.k32.OpenProcess(0x438, False, pid)  # its memory read and written, its modules named
        module, need = ctypes.c_void_p(), wt.DWORD()
        self.k32.K32EnumProcessModules(self.handle, ctypes.byref(module), 8, ctypes.byref(need))
        base, found = module.value or 0, []
        head = self.read(base, 4096)
        pe = struct.unpack_from('<I', head, 0x3C)[0]
        sections, size = struct.unpack_from('<H', head, pe + 6)[0], struct.unpack_from('<H', head, pe + 20)[0]
        for i in range(sections):
            row = pe + 24 + size + 40 * i
            length, start = struct.unpack_from('<II', head, row + 8)
            if not struct.unpack_from('<I', head, row + 36)[0] & 0x80000000:  # not written to
                continue
            for begin in range(0, length, 1 << 20):
                data = self.read(base + start + begin, min(length - begin, (1 << 20) + 20))
                here = data.find(first)
                while 0 <= here < 1 << 20:
                    found.append(base + start + begin + here)
                    here = data.find(first, here + 4)
        if not found:
            raise SystemExit("the number looked for is not in the program's data")
        self.at = found

    def read(self, address, size):
        data, got = ctypes.create_string_buffer(size), ctypes.c_size_t()
        self.k32.ReadProcessMemory(self.handle, address, data, size, ctypes.byref(got))
        return data.raw[:got.value]

    def put(self, value):
        for place in self.at:
            if not self.k32.WriteProcessMemory(self.handle, place, value, len(value), None):
                raise SystemExit(f"the program's data cannot be written (error {ctypes.get_last_error()})")


def camera_at(six):
    return struct.pack('<6f', *six)


NEXT_MAP = 98765.4321  # seconds after the server's start: never, until the script writes a smaller number over it
MAP_AFTER = 87654.3210  # and seconds after the last change of map, for the third map and those after it


# ---- a run ----

class Side:
    """One of the two programs."""

    def __init__(self, letter, build, folder, address, first=False):
        self.letter, self.folder, self.address, self.first = letter, folder, address, first
        self.build = views.REFERENCE_BUILD if build == 'ref' else os.path.abspath(build)
        self.name = 'the original' if build == 'ref' else os.path.basename(self.build)
        self.process, self.window, self.least = None, None, 1 << 20
        if not os.path.exists(os.path.join(self.build, 'bf1943.exe')):
            raise SystemExit(f'no bf1943.exe in {self.build}')
        os.makedirs(os.path.join(folder, 'user'))

    @property
    def log(self):
        return os.path.join(self.folder, 'bf1943.log')

    @property
    def times(self):
        return os.path.join(self.folder, 'frame_times.txt')

    @property
    def parts(self):
        return os.path.join(self.folder, 'parts.tsv')  # ours writes it, the original has the same in its log

    @property
    def cache(self):
        """The folder of its stored shaders and pipelines: all runs of a build share one, a first start has a new one
        (which goes with the rest of the run's cache)."""
        return os.path.join(self.folder, 'user', 'cache', 'first') if self.first else os.path.join(self.build, 'bench-cache')


def text_of(path):
    try:
        with open(path, encoding='utf-8', errors='replace') as f:
            return f.read()
    except OSError:
        return ''


def wait_for(path, pattern, seconds, programs):
    """The first match of `pattern` in a log that grows, or None."""
    end = time.time() + seconds
    while time.time() < end:
        found = re.search(pattern, text_of(path))
        if found:
            return found
        for p in programs:
            if p.poll() is not None:
                raise SystemExit(f'a program ended early (exit {p.returncode}): {path}')
        time.sleep(0.25)
    return None


def moment(stamp):
    return datetime.datetime.strptime(stamp, '%Y-%m-%d %H:%M:%S.%f').timestamp()


def lines_of(path):
    times_pipe.flush()  # a thread writes it
    try:
        with open(path, 'rb') as f:
            return sum(1 for _ in f)
    except OSError:
        return 0


def start(args, cwd, env, out):
    return subprocess.Popen(args, cwd=cwd, env=env, stdout=open(out, 'w'), stderr=subprocess.STDOUT,
                            creationflags=subprocess.CREATE_NEW_PROCESS_GROUP)


def stop(process):
    if process and process.poll() is None:
        try:
            process.send_signal(__import__('signal').CTRL_BREAK_EVENT)
            process.wait(8)
        except Exception:
            process.kill()


class MemoryCounters(ctypes.Structure):
    """PROCESS_MEMORY_COUNTERS_EX."""
    _fields_ = [('size', wt.DWORD), ('faults', wt.DWORD)] + [(n, ctypes.c_size_t) for n in (
        'peak_set', 'set', 'peak_paged_pool', 'paged_pool', 'peak_pool', 'pool', 'pagefile', 'peak_pagefile', 'private')]


def memory_of(pid):
    """What a program holds, MB: its own memory (private), what it has on the graphics card (card), and what of the
    card's programs lies in the PC's memory (aside); `all` is what every program of the PC has on the card."""
    k32 = ctypes.WinDLL('kernel32', use_last_error=True)
    k32.OpenProcess.restype = wt.HANDLE
    k32.OpenProcess.argtypes = [wt.DWORD, wt.BOOL, wt.DWORD]
    k32.K32GetProcessMemoryInfo.argtypes = [wt.HANDLE, ctypes.c_void_p, wt.DWORD]
    k32.CloseHandle.argtypes = [wt.HANDLE]
    out, handle = {}, k32.OpenProcess(0x1000, False, pid)
    if handle:
        c = MemoryCounters(size=ctypes.sizeof(MemoryCounters))
        if k32.K32GetProcessMemoryInfo(handle, ctypes.byref(c), ctypes.sizeof(c)):
            out['private'] = round(c.private / 2**20)
        k32.CloseHandle(handle)
    for name, path in (('card', fr'\GPU Process Memory(pid_{pid}_*)\Dedicated Usage'),
                       ('aside', fr'\GPU Process Memory(pid_{pid}_*)\Shared Usage'),
                       ('all', r'\GPU Adapter Memory(*)\Dedicated Usage')):
        values = counter_of(path)
        if values:
            out[name] = round((max(values) if name == 'all' else sum(values)) / 2**20)
    return out


def counter_of(path):
    """The values of a performance counter now, one for each thing it counts."""
    pdh = ctypes.WinDLL('pdh')
    query, counter, size, count = wt.HANDLE(), wt.HANDLE(), wt.DWORD(0), wt.DWORD(0)
    pdh.PdhAddEnglishCounterW.argtypes = [wt.HANDLE, wt.LPCWSTR, ctypes.c_size_t, ctypes.POINTER(wt.HANDLE)]
    pdh.PdhCollectQueryData.argtypes = pdh.PdhCloseQuery.argtypes = [wt.HANDLE]
    pdh.PdhGetRawCounterArrayW.argtypes = [wt.HANDLE, ctypes.POINTER(wt.DWORD), ctypes.POINTER(wt.DWORD), ctypes.c_void_p]
    pdh.PdhGetRawCounterArrayW.restype = wt.DWORD
    values = []
    if pdh.PdhOpenQueryW(None, 0, ctypes.byref(query)):
        return values
    if not pdh.PdhAddEnglishCounterW(query, path, 0, ctypes.byref(counter)):
        pdh.PdhCollectQueryData(query)
        pdh.PdhGetRawCounterArrayW(counter, ctypes.byref(size), ctypes.byref(count), None)
        room = ctypes.create_string_buffer(size.value + 4096)
        size.value = len(room)
        if not pdh.PdhGetRawCounterArrayW(counter, ctypes.byref(size), ctypes.byref(count), room):
            items = ctypes.cast(room, ctypes.POINTER(cost.RawItem))
            values = [items[i].value.first for i in range(count.value)]
    pdh.PdhCloseQuery(query)
    return values


def client_args(side, seat_ip, port, more):
    device = game_test.sound_device()
    args = [os.path.join(side.build, 'bf1943.exe'), '--fullscreen=false',
            f'--game_data_root={os.path.join(game_test.REFERENCE, "input", "pkg")}',
            f'--user_data_root={os.path.join(side.folder, "user")}', f'--log_file={side.log}',
            f'--cache_root={side.cache}', f'--bf_online_host={seat_ip}',
            '--native_x_renderer=true', '--bf_engine_d3d_path=true', '--native_x_renderer_hitch_ms=40',
            '--native_x_renderer_present_mode=immediate', '--window_start=background', '--bf_discord_status=false',
            f'--bf_backend_registry={seat_ip}:{port + 9}']
    return args + ([f'--audio_device={device}'] if device else []) + list(more)


def together(jobs):
    """Runs the jobs at the same time and gives their answers."""
    out, threads = [None] * len(jobs), []

    def one(i):
        ctypes.windll.user32.SetThreadDpiAwarenessContext.argtypes = [ctypes.c_void_p]
        ctypes.windll.user32.SetThreadDpiAwarenessContext(ctypes.c_void_p(-4))
        out[i] = jobs[i]()

    for i in range(len(jobs)):
        threads.append(threading.Thread(target=one, args=(i,)))
        threads[-1].start()
    for t in threads:
        t.join()
    return out


def window_of(side):
    side.window = side.window or views.window_of(side.process.pid)
    return side.window


def grab_both(sides):
    """Both windows at the same moment: (picture, when) each."""
    for side in sides:
        window_of(side)

    def one(side):
        begin = time.time()
        picture = views.grab(side.window)
        return picture, (begin + time.time()) / 2

    return together([lambda s=s: one(s) for s in sides])


def rounds_of(a):
    """The server's maps in turn, and with --rounds the time of each (Reborn Operations, server_rotation.cpp)."""
    maps = [a.map] + [level for level, _ in a.then]
    if not a.rounds:
        return ['--bf_map_rotation=' + ','.join(maps)]
    times = a.rounds.split(',')
    return ['--bf_map_rotation=' + ','.join(f'{m}:{times[i % len(times)]}' for i, m in enumerate(maps)),
            '--bf_world_event=3', '--bf_rotation_style=list', '--bf_rotation_times=' + ','.join(dict.fromkeys(times))]


def serve(a, name, folder, address, port, env, first, caches=None):
    """A server of the original's program on an address of its own: (its process, its log)."""
    os.makedirs(os.path.join(folder, name + '-user'))
    if caches:
        caches.lend(a.server_build, os.path.join(folder, name + '-user'), True)
    log, device = os.path.join(folder, name + '.log'), game_test.sound_device()
    process = start([os.path.join(a.server_build, 'bf1943.exe'), '--fullscreen=false',
                     f'--game_data_root={os.path.join(game_test.REFERENCE, "input", "pkg")}',
                     f'--user_data_root={os.path.join(folder, name + "-user")}', f'--log_file={log}',
                     '--window_start=hidden', '--server', f'--cl=-dedicated -level {LEVELS[a.map]}',
                     *rounds_of(a), f'--bf_round_end_delay={45 if len(a.then) < 2 else 5}', f'--bf_gm_backend={address}:{port + 9}',
                     f'--bf_gm_listen={address}:18300', '--bf_gm_name=pair', '--bf_gm_description=[player host]',
                     '--bf_gm_listed=false', '--bf_gm_upnp=false', '--bf_lan_backend=true', f'--bf_bots={a.bots}',
                     f'--bf_lan_backend_port={port}'] + ([f'--audio_device={device}'] if device else [])
                    + world_args(first, a.server_arg), a.server_build,
                    dict(env, BF_BENCH_DIR=folder, BF_LOOPBACK_ADDR=address, BF_BACKEND_PORTS=str(port),
                         BF_DEV_NO_IDLE_KICK='1',  # else the game throws out who presses nothing for five minutes
                         BF_DEV_ROTATE_AFTER=str(NEXT_MAP), BF_DEV_ROTATE_EVERY=str(MAP_AFTER),
                         **dict(x.split('=', 1) for x in a.server_env)), os.path.join(folder, name + '-stdout.txt'))
    return process, log


def first_seat(a):
    """The seats of a run and the number of its first."""
    line = Seats()
    try:
        return line, line.next(a.wait)
    except BaseException:
        line.close()
        raise


def one_after_the_other(a):
    """Both programs by the world's clock, one run each on the same seat, and the two made a pair."""
    line, seat = first_seat(a)
    folders = []
    try:
        for letter, other in ('ab', 'ba'):
            if folders:
                line.again(SECOND)
            one = argparse.Namespace(**{**vars(a), other: 'none', 'name': f'{a.name}-{letter}', 'hold': HOLD / 2})
            folders.append(run(one, line, seat))
    finally:
        line.close()
    join(*folders, a.name)


def run(a, line=None, seat=0):
    """One run, on the seat of a line that its caller holds or on its own. Its folder."""
    folder = os.path.join(views.VIEWS, a.name + time.strftime('_%m%dT%H%M%S'))
    os.makedirs(folder)
    programs = [(letter, build) for letter, build in (('A', a.a), ('B', a.b)) if build != 'none']
    spots = places(a.map, a.spot) if not a.soldiers else [('', ())]
    lent = line is not None
    if not lent:
        line, seat = first_seat(a)
    took, pictures, cameras = time.time(), {}, []
    game_test.make_seat(seat)
    ip, port = [f'127.43.{seat}.{i}' for i in range(7)], 19300 + 40 * seat
    sides = [Side(letter, build, os.path.join(folder, letter), ip[3 + i], a.first) for i, (letter, build) in enumerate(programs)]
    hosts = [(ip[1], port, 'server')] + ([(ip[5], port + 20, 'server-b')] if a.soldiers and len(sides) > 1 else [])
    print(f'seat {seat}: {folder}', flush=True)
    cases = a.cases.split(',')
    said = {'map': a.map, 'spot': 'where the soldier spawns' if a.soldiers else {n: at for n, at in spots}, 'profile': a.profile,
            'world': world_args(cases[0], a.server_arg), **{x.letter.lower(): x.name for x in sides}, 'cases': []}
    with open(os.path.join(folder, 'profile.txt'), 'w', newline='\n') as f:
        f.write(a.profile + '\n')
    rate = f'{a.fps:g}' if a.fps else 'unlimited'
    lines = [f'{k} = {v}' for k, v in views.PROFILES[a.profile].items()] + a.setting + [f'frame_rate = {rate}', 'vsync = off']
    for side in sides:
        with open(os.path.join(side.folder, 'user', 'bf1943-settings.txt'), 'w', newline='\n') as f:
            f.write('# Battlefield 1943 PC settings (our menu)\n' + ''.join(x + '\n' for x in lines))
    os.environ.pop('GEMINI_API_KEY', None)
    env = dict(os.environ, BF_LOOPBACK_ONLY='1', BF_TEST_OWN_SLOT='1')
    # Maps, menu pictures and music that every start would make anew, 290 MB a run: links to a kept set (seat_files.py).
    caches = game_test.import_seat_files() if game_test.lends_caches(a.first, []) else None
    users = [(side.build, os.path.join(side.folder, 'user')) for side in sides]
    for user in users if caches else ():
        caches.lend(*user)
    servers, films, stands = [], [], r'BF menu driver: in the world' if a.soldiers else r'BF bench: free camera at'
    try:
        for address, at, name in hosts:
            servers.append(serve(a, name, folder, address, at, env, cases[0], caches))
            users.append((a.server_build, os.path.join(folder, name + '-user')))
        for process, log in servers:
            if not wait_for(log, 'registered with the backend', 180, [process]):
                raise SystemExit(f'the server never registered ({log})')
        for i, side in enumerate(sides):
            if i:
                seat = line.next(SECOND)
            if a.first:
                os.environ.setdefault('BF_TEST_STORE', 'empty')
            store = game_test.own_store(seat, side.build)
            if i == len(sides) - 1:
                line.leave_line()
                print('has all its seats', flush=True)
            more, extra = (a.arg_a, a.env_a) if side.letter == 'A' else (a.arg_b, a.env_b)
            address, at, _ = hosts[min(i, len(hosts) - 1)]
            camera = {} if a.soldiers else {'BF_BENCH_FREECAM': f'{a.after:g},spot',
                                            'BF_BENCH_SPOT': ','.join(f'{x:g}' for x in spots[0][1])}
            if a.report:
                camera['BF_DRAW_REPORT'] = os.path.join(side.folder, 'report')
            if a.slow:  # of the programs alone: the server keeps its own time
                camera['BF_DEV_SLOW_FRAMES'] = f'{STEADY},{STEADY}'
            mine = dict(env, BF_BENCH_DIR=side.folder, BF_LOOPBACK_ADDR=side.address, BF_AUTO_JOIN='1', BF_FRAME_STATS='1',
                        BF_RENDER_PARTS_TRACE=times_pipe.env(side.parts)['BF_FRAME_TIMES'], **times_pipe.env(side.times),
                        NXR_GPU_SECTIONS_TEST='60',  # the original's line of its parts, every so many frames
                        BF_RENDER_WATCH_OUT=os.path.join(side.folder, 'render-stops.txt'),  # ours: its long stops
                        # The weather's sound mixed and written down each second, and never given to the speakers.
                        BF_DEV_WEATHER_SOUND_LOG='1', BF_DEV_WEATHER_SOUND_ALIVE='1',
                        BF_ONLINE_PORT_45410004=str(at), BF_BACKEND_PORTS=str(at), **camera,
                        **({'__GL_SHADER_DISK_CACHE_PATH': store} if store else {}),
                        **({'BF_SKY_FIRST_START': '1'} if a.first else {}),  # ours: weather/common.cpp
                        **dict(x.split('=', 1) for x in list(a.env) + list(extra)))
            side.process = start(client_args(side, address, at, [f'--bf_max_fps={a.fps:g}'] + a.arg + more), side.build, mine,
                                 os.path.join(side.folder, 'stdout.txt'))
            if a.film:
                films.append(Film(side, stands, a.film))
        everyone = [process for process, _ in servers] + [s.process for s in sides]
        stamps = []
        for side in sides:
            found = wait_for(side.log, r'(\S+ \S+) .*' + stands, 420, everyone)
            if not found:
                raise SystemExit(f'{side.letter} never stood at its place ({side.log})')
            stamps.append(moment(found.group(1)))
        world = re.search(r'(\S+ \S+) .*BF GM host: world: day and night', text_of(servers[0][1]))
        if not world:
            raise SystemExit('the host never said its world (server.log)')
        zero = moment(world.group(1))
        said['took off'] = [round(s - zero, 1) for s in stamps]
        print(f'the world runs since {time.time() - zero:.0f} s; the cameras stood at {said["took off"]} s of it', flush=True)
        way = [at for _, at in places(a.map, a.way.split(';'))] if a.way else []
        said['zero'], plan = [zero] * len(sides), Plan(a, len(spots), way_seconds(a)) if a.clock else None
        costs = []  # the threads that take them, beside the plan
        if plan:
            said['clock'] = a.clock
            for side in sides:  # Windows takes seconds to its first count
                cost.snapshot(side.process.pid)
                moved_out(side)
            if time.time() > zero + a.clock - 3:
                raise SystemExit(f'the program stood at its place too late for --clock {a.clock:g}')

        def until(second):
            late = time.time() - zero - second
            time.sleep(max(0.0, -late))
            if late > 0.5:
                print(f'{late:.1f} s late at second {second:.1f}', flush=True)

        if not a.soldiers and (len(spots) > 1 or a.scout or a.then or way):
            cameras = [Cell(side.process.pid, camera_at(spots[0][1])) for side in sides]
        if a.follow and not a.then:
            slow = [Cell(side.process.pid, struct.pack('<2d', STEADY, STEADY)) for side in sides] if a.slow else []
            begin = zero + a.clock if a.clock else time.time()
            said['follow'] = follow(a, folder, [(case, None) for case in cases], cases[0], hosts, sides, zero, everyone, begin,
                                    took + a.hold - 15, slow)
            cases = []

        longest = [0.0]  # what a kind of weather took so far

        def every(level, cases, spots, there):
            """Each kind of weather at each place of a level. `there`: the first kind is the world's since its start."""
            for i, case in enumerate(cases):
                begun, label = time.time(), case + (f'.{cases[:i].count(case) + 1}' if case in cases[:i] else '')
                # By the clock the plan says when a kind ends. (The first kind's own time holds the wait for its second.)
                if said['cases'] and (zero + plan.tell(i + 1) if plan else begun + longest[0]) - took > a.hold:
                    print(f'left out for the {a.hold / 60:.0f} minutes a test has: {", ".join(cases[i:])}', flush=True)
                    return
                again = i and case == cases[i - 1]
                if i or not there:
                    if plan:
                        until(plan.tell(i))
                    if not again:
                        together([lambda h=h: tell_host(h[0], case) for h in hosts])
                    go(cameras, spots[0][1])
                begin = time.time()
                if not plan:
                    time.sleep(a.settle if i or not there else min(a.settle, 20))
                for k, (name, at) in enumerate(spots):
                    if k:
                        if plan:
                            until(plan.move(i, k))
                        go(cameras, at)
                    if plan:
                        until(plan.pictures(i, k))
                    elif k:
                        time.sleep(a.still)
                    alive(everyone, sides)
                    if not plan:
                        room(a, sides, everyone)
                    one = {'case': label, 'spot': name, 'from': round(begin - zero, 1)}
                    if not there:
                        one['map'] = level  # the second map of a run
                    said['cases'].append(one)
                    one['shots'], pictures[name_of(one)] = shoot(a, sides, zero, everyone)
                    if a.cost and plan:
                        def beside(one=one, till=zero + plan.pictures(i, k) + plan.place - 0.5):
                            one['cost'] = spend(a, sides, everyone, zero, till)
                        costs.append(threading.Thread(target=beside))
                        costs[-1].start()
                    elif a.cost:
                        one['cost'] = spend(a, sides, everyone, zero)
                if way and there:
                    if plan:
                        until(plan.move(i, len(spots)))
                    go(cameras, way[0])
                    if plan:
                        until(plan.pictures(i, len(spots)))
                    else:
                        time.sleep(a.still)
                    one = {'case': label, 'spot': 'way', 'from': round(begin - zero, 1)}
                    said['cases'].append(one)
                    one['shots'], pictures[name_of(one)] = travel(a, cameras, way, sides, zero, everyone)
                longest[0] = max(longest[0], time.time() - begun)
                print(f'{level}, {case}: done at {time.time() - zero:.0f} s', flush=True)

        every(a.map, cases, spots, True)
        told, stands_again = cases[-1] if cases else '', stands if a.soldiers else r'BF bench: free camera on'
        second = plan.tell(len(cases)) if plan else 0.0  # of the world, when the match is told to go on
        for number, (level, there) in enumerate(a.then, 1):
            if plan:
                until(second)
            next_map(servers, sides, everyone, number, stands_again)
            print(f'both are on {level} at {time.time() - zero:.0f} s', flush=True)
            here = places(level, [there]) if not a.soldiers else [('', None)]
            if a.follow:
                stretches = [(case, place) for case in a.then_cases.split(',') for place in here]
                last, begin = number == len(a.then), time.time()
                if plan and (len(a.then) > 1 or len(here) > 1):  # both runs at the same place at the same second
                    fixed = zero + second + CHANGE - 5
                    second += CHANGE + watched(a, level, there)
                    if begin > fixed:
                        print(f'{level} came {begin - fixed:.1f} s late', flush=True)
                    begin = max(begin, fixed)
                    go(cameras, here[0][1])
                one = follow(a, folder, stretches, told, hosts, sides, zero, everyone, begin, took + a.hold - 15,
                             cameras=cameras, name='follow' if last else f'follow-{level}')
                one['map'], told = level, stretches[-1][0]
                if last:
                    said['follow'] = one
                else:
                    said.setdefault('follows', []).append(one)
            else:
                every(level, a.then_cases.split(','), here, False)
        for k, (_, at) in enumerate(places(a.map, a.scout.split(';')) if a.scout else []):
            go(cameras, at)
            time.sleep(2)
            grab_both(sides[-1:])[0][0].resize((960, 540)).save(os.path.join(folder, f'scout_{k:02d}.jpg'), quality=88)
        for each in costs:
            each.join()
        for film in films:
            film.join()
    finally:
        well = sys.exc_info()[0] is None
        for film in films:
            film.write(folder)
        for side in sides:
            stop(side.process)
        for process, _ in servers:
            stop(process)
        if not lent:
            line.close()
        said['seats held'] = round(time.time() - took)
        print(f'the seats were held for {said["seats held"]} s', flush=True)
        write_pictures(folder, said, pictures)
        count_frames(folder, said)
        with open(os.path.join(folder, 'pair.json'), 'w', newline='\n') as f:
            json.dump(said, f, indent=1)
        for side in sides if not a.keep_trace else []:
            for _ in range(20):  # tens of MB, and what it says is in pair.json; its writer may still close it
                try:
                    os.remove(side.parts)
                except FileNotFoundError:
                    break
                except PermissionError:
                    time.sleep(0.5)
        for user in users if caches and well else ():
            caches.keep(*user)
        for user in [s.letter + '/user' for s in sides] + ['server-user', 'server-b-user']:
            shutil.rmtree(os.path.join(folder, user, 'cache'), ignore_errors=True)  # 250 MB that each start makes anew
    show(folder, a.sheet)
    tell_start(folder)
    return folder


def way_seconds(a):
    """How long the cameras fly along --way."""
    way = [at for _, at in places(a.map, a.way.split(';'))] if a.way else []
    return 1 + sum(max(math.dist(x[:3], y[:3]), 0.1) for x, y in zip(way, way[1:])) / a.speed if way else 0.0


# What both programs say while they start, and what the table calls it.
MOMENTS = (("the weather's pipelines are asked for", r'weather: \d+ pipelines to make'),
           ('the cloud noise is there', r'sky: the cloud noise made in'),
           ('the match is chosen', r'BF scene: now loading'),
           ("the level's loading screen", r"BF menu driver: the level's loading screen is up"),
           ("the pipelines of a level's first pictures are there", r"weather: the pipelines of a level's first pictures are there"),
           ('all pipelines made ahead are there', r'weather: the pipelines made ahead are there'),
           ("the sky's first picture", r'sky: the view \d+x\d+'),
           ('the game says it has loaded', r'BF menu driver: Loading complete'),
           ('the level is in', r'BF menu driver: level loaded, spawning'),
           ('the player stands in it', r'BF menu driver: in the world'))


LOADING, LONGEST = "the whole loading, the game's own count", 'the longest frame in it'


def start_of(log):
    """The moments of a program's start by its log, in seconds after its level's loading screen, and that screen's own
    time; the milliseconds that its frames waited for the weather's pipelines."""
    text = text_of(log)
    first = re.search(r'^(\d{4}-\S+ \S+) ', text, re.M)
    found = [('the program begins', first)] + [(name, re.search(r'^(\S+ \S+) .*' + said, text, re.M)) for name, said in MOMENTS]
    times = {name: moment(m.group(1)) for name, m in found if m}
    zero = times.get("the level's loading screen")
    waited = [(float(ms), name) for name, ms in re.findall(
        r'the thread that draws (made \d+ pipelines of the effects itself, |waited )([\d.]+) ms', text)]
    said = {name: round(t - zero, 1) for name, t in times.items()} if zero else {}
    loading = re.search(r'BF scene: loading \([^)]+\) ended after ([\d.]+)s: .*?\(longest (\d+) ms\)', text)
    if loading:  # the game's own count, in both programs the same words
        said[LOADING], said[LONGEST] = float(loading.group(1)), int(loading.group(2)) / 1000
    return zero, said, waited


def tell_start(run):
    folder = run if os.path.isdir(run) else folder_of(run)
    logs = sorted(os.path.join(at, 'bf1943.log') for at, _, files in os.walk(folder) if 'bf1943.log' in files)
    told = [(os.path.basename(os.path.dirname(log)), *start_of(log)) for log in logs]
    print(f'{os.path.basename(folder)}: seconds after the loading screen of the level')
    for name in ['the program begins'] + [m[0] for m in MOMENTS] + [LOADING, LONGEST]:
        if any(name in t[2] for t in told):
            print(f'  {name:52s}' + ''.join(f'{t[2][name]:8.1f}' if name in t[2] else f'{"":8s}' for t in told))
    print(f'  {"":52s}' + ''.join(f'{t[0][:7]:>8s}' for t in told))
    for t in told:
        if t[3]:
            print(f'  {t[0]}: frames waited {sum(ms for ms, _ in t[3])} ms for {len(t[3])} pipelines of the weather: '
                  + ', '.join(f'{name} {ms}' for ms, name in sorted(t[3], reverse=True)[:12]))


class Film(threading.Thread):
    """What a program's window shows from its start until some seconds after the program stands at its place."""

    def __init__(self, side, stands, after):
        super().__init__(daemon=True)
        self.side, self.stands, self.after, self.frames, self.over = side, stands, after, [], threading.Event()
        self.start()

    def run(self):
        ctypes.windll.user32.SetThreadDpiAwarenessContext.argtypes = [ctypes.c_void_p]
        ctypes.windll.user32.SetThreadDpiAwarenessContext(ctypes.c_void_p(-4))
        end = 0.0
        while not self.over.wait(0.4) and not (end and time.time() > end):
            window = views.window_of(self.side.process.pid)
            if window:
                try:
                    self.frames.append((time.time(), views.grab(window).convert('RGB').resize((400, 225))))
                except (OSError, ValueError):  # a window that is just made or just goes
                    pass
            if not end and len(self.frames) % 4 == 0 and re.search(self.stands, text_of(self.side.log)):
                end = time.time() + self.after

    def write(self, folder):
        """The sheet, from five seconds before the level's loading screen on. How light each picture is stands with it."""
        from PIL import Image, ImageDraw, ImageStat
        self.over.set()
        self.join()
        zero = start_of(self.side.log)[0]
        frames = [(t - zero, p) for t, p in self.frames if zero and t > zero - 5]
        if not frames:
            return
        across = 8
        sheet = Image.new('RGB', (400 * across, 225 * -(-len(frames) // across)))
        draw = ImageDraw.Draw(sheet)
        for i, (t, picture) in enumerate(frames):
            at = 400 * (i % across), 225 * (i // across)
            sheet.paste(picture, at)
            draw.rectangle((*at, at[0] + 104, at[1] + 13), fill='black')
            draw.text((at[0] + 3, at[1] + 1), f'{t:.1f} s, light {ImageStat.Stat(picture.convert("L")).mean[0]:.0f}', fill='white')
        sheet.save(os.path.join(folder, f'film_{self.side.letter}.jpg'), quality=85)


def alive(everyone, sides=()):
    if any(p.poll() is not None for p in everyone):
        raise SystemExit('a program ended early')
    for side in sides:
        if 'BACK IN THE MENUS' in text_of(side.log):
            raise SystemExit(f'{side.letter} left the match ({side.log})')


def go(cameras, at):
    for camera in cameras:
        camera.put(camera_at(at))


def travel(a, cameras, way, sides, zero, everyone):
    """Both cameras along a way at the same moment, a.speed metres a second, and a.shots pictures spread over it."""
    ends = [0.0]
    for one, two in zip(way, way[1:]):
        ends.append(ends[-1] + max(math.dist(one[:3], two[:3]), 0.1) / a.speed)

    def at(t):
        i = min(max(bisect.bisect_right(ends, t) - 1, 0), len(way) - 2)
        f = min(max((t - ends[i]) / (ends[i + 1] - ends[i]), 0.0), 1.0)
        return [x + (y - x) * f for x, y in zip(way[i], way[i + 1])]

    begin, over = time.time(), threading.Event()

    def move():
        while not over.is_set() and time.time() - begin < ends[-1]:
            go(cameras, at(time.time() - begin))
            time.sleep(0.004)

    mover = threading.Thread(target=move)
    mover.start()
    shots, pictures = [], []
    try:
        for i in range(a.shots):
            time.sleep(max(0.0, begin + ends[-1] * (i + 1) / (a.shots + 1) - time.time()))
            alive(everyone)
            pair = grab_both(sides)
            shots.append([round(when - zero, 3) for _, when in pair])
            pictures.append([picture for picture, _ in pair])
    finally:
        over.set()
        mover.join()
    return shots, pictures


def next_map(servers, sides, everyone, number, stands):
    """The match goes to its next map (the `number`th after its first), as at a round's end, and both programs follow it.
    `stands`: what a program says when it stands there. The first time by the server's own second (BF_DEV_ROTATE_AFTER,
    which works once), from then on by the seconds since the last change."""
    before, again = {s.letter: len(text_of(s.log)) for s in sides}, struct.pack('<d', MAP_AFTER)
    for process, log in servers:
        if number == 1:
            Cell(process.pid, struct.pack('<d', NEXT_MAP)).put(struct.pack('<d', 1.0))
            continue
        cell, so_far = Cell(process.pid, again), len(text_of(log))
        cell.put(struct.pack('<d', 1.0))
        while 'BF_DEV_ROTATE_EVERY: the round counts as over' not in text_of(log)[so_far:]:
            alive(everyone, sides)
            time.sleep(0.1)
        cell.put(again)
    end = time.time() + 180
    while not all(re.search(stands, text_of(s.log)[before[s.letter]:]) for s in sides):
        alive(everyone, sides)
        if time.time() > end:
            raise SystemExit('the match did not come to its next map')
        time.sleep(0.5)


def name_of(case):
    return '-'.join(case[k] for k in ('case', 'spot', 'map') if case.get(k))


def shoot(a, sides, zero, everyone):
    """Both windows a.shots times: when each was taken, and the pictures."""
    shots, pictures, begin = [], [], time.time() + 0.1
    for i in range(a.shots):
        time.sleep(max(0.0, begin + a.every * i - time.time()))
        alive(everyone)
        pair = grab_both(sides)
        shots.append([round(when - zero, 3) for _, when in pair])
        pictures.append([picture for picture, _ in pair])
    return shots, pictures


def write_pictures(folder, said, pictures):
    """How far apart the two are in each shot, and the pictures of the shot in the middle of them."""
    for case in said['cases']:
        taken = pictures.get(name_of(case), [])
        if not taken:
            continue
        keep = 0
        if len(taken[0]) == 2:
            case['measured'] = [measure(*pair) for pair in taken]
            keep = sorted(range(len(taken)), key=lambda i: case['measured'][i]['mean'])[(len(taken) - 1) // 2]
        elif said.get('clock'):  # for `join`: every shot as it was
            for i, (picture,) in enumerate(taken):
                picture.convert('RGB').save(os.path.join(folder, f'{name_of(case)}_{i}.png'), compress_level=1)
        case['kept'] = keep
        for letter, picture in zip([x for x in 'AB' if x.lower() in said], taken[keep]):
            picture.convert('RGB').save(os.path.join(folder, f'{name_of(case)}_{letter}.jpg'), quality=95, subsampling=0)


def all_watched(said):
    """What --follow looked at in a run, map after map: the maps before the last stand by themselves in pair.json."""
    return said.get('follows', []) + ([said['follow']] if said.get('follow') else [])


def join(first, second, name):
    """Two runs of one program each by the world's clock made a pair: the same moments of the same world."""
    import numpy as np
    from PIL import Image
    ones = []
    for each in (first, second):
        folder = folder_of(each)
        with open(os.path.join(folder, 'pair.json')) as f:
            said = json.load(f)
        count_frames(folder, said)
        ones.append((folder, said, next(x for x in 'AB' if x.lower() in said)))
    (folder_a, said_a, one_a), (folder_b, said_b, one_b) = ones
    for key in ('map', 'spot', 'profile', 'clock', 'world'):
        if said_a.get(key) != said_b.get(key):
            raise SystemExit(f'the two runs have not the same {key}')
    folder = os.path.join(views.VIEWS, name + time.strftime('_%m%dT%H%M%S'))
    os.makedirs(folder)
    said = {k: said_a[k] for k in ('map', 'spot', 'profile', 'clock', 'world')}
    said.update(a=said_a[one_a.lower()], b=said_b[one_b.lower()], cases=[], runs=[os.path.basename(f) for f in (folder_a, folder_b)],
                zero=[said_a['zero'][0], said_b['zero'][0]])
    others = {name_of(c): c for c in said_b['cases']}
    for one in said_a['cases']:
        other = others.get(name_of(one))
        if not other or not one.get('shots') or not other.get('shots'):
            continue
        case = {k: one[k] for k in ('case', 'spot', 'from') if k in one}
        case['shots'] = [[x[0], y[0]] for x, y in zip(one['shots'], other['shots'])]
        if one.get('cost') and other.get('cost'):
            case['cost'] = {'from': one['cost']['from'], 'seconds': one['cost']['seconds'], 'A': one['cost'][one_a],
                            'B': other['cost'][one_b]}
        said['cases'].append(case)
        taken = [[Image.open(os.path.join(f, f'{name_of(case)}_{i}.png')).convert('RGB') for f in (folder_a, folder_b)]
                 for i in range(len(case['shots']))]
        write_pictures(folder, dict(said, cases=[case]), {name_of(case): taken})
    for x, y in zip(all_watched(said_a), all_watched(said_b)):
        if x.get('map') != y.get('map'):
            raise SystemExit('the two runs have not the same maps')
        n, file = min(len(x['rows']), len(y['rows'])), x.get('file', 'follow.npz')
        np.savez_compressed(os.path.join(folder, file), A=np.load(os.path.join(folder_a, file))[one_a][:n],
                            B=np.load(os.path.join(folder_b, file))[one_b][:n])
        rows = [dict(p, memory=p['memory'] + q['memory']) if 'memory' in p and 'memory' in q else
                {k: v for k, v in p.items() if k != 'memory'} for p, q in zip(x['rows'][:n], y['rows'][:n])]
        both = {**{k: x[k] for k in ('from', 'stay', 'cases', 'slow', 'map', 'file') if k in x}, 'rows': rows, 'A': x[one_a], 'B': y[one_b]}
        if file == 'follow.npz':
            said['follow'] = both
        else:
            said.setdefault('follows', []).append(both)
    for (at, _, letter), here in zip(ones, 'AB'):
        os.makedirs(os.path.join(folder, here))
        shutil.copy(os.path.join(at, letter, 'bf1943.log'), os.path.join(folder, here, 'bf1943.log'))
    with open(os.path.join(folder, 'pair.json'), 'w', newline='\n') as f:
        json.dump(said, f, indent=1)
    show(folder)


LINE_OF_PARTS = re.compile(r'^(\S+ \S+) .*renderer: frame \d+: GPU ms a frame by pass \(test, \d+ frames\): (.*)$', re.M)
PART = re.compile(r'(\S.*?) ([\d.]+) \((\d+)\)(?:, |$)')
BUDGET = re.compile(r'^(\S+ \S+) .*BF health \[.*video memory .* of the driver.s budget \S+ \S+ \((\d+)%', re.M)


def parts_of(side, begin, end, first, last):
    """The card's milliseconds a frame for each part of a frame between two times: ours from its trace (the bytes from
    `first` to `last`), the original's from the lines of its log, one each 60 frames."""
    out = {}
    if last > first:
        with open(side.parts, 'rb') as f:
            f.seek(first)
            rows = [x.split('\t') for x in f.read(last - first).decode('utf-8', 'replace').split('\n')[1:-1]]
        rows = [r for r in rows if len(r) == 4]
        frames = len({r[0] for r in rows})
        for r in rows:
            out[r[1]] = out.get(r[1], 0.0) + (float(r[3]) - float(r[2])) / frames
    else:
        lines = [said for when, said in LINE_OF_PARTS.findall(text_of(side.log)) if begin + 2 <= moment(when) <= end]
        for line in lines:
            for m in PART.finditer(line):
                out[m.group(1)] = out.get(m.group(1), 0.0) + float(m.group(2)) / len(lines)
    return {k.strip(): round(v, 3) for k, v in sorted(out.items(), key=lambda kv: -kv[1])}


def moved_out(side):
    """MB of the program's textures that Windows took off the card: what it has beside the card over its least so far."""
    held = memory_of(side.process.pid)
    side.least = min(side.least, held.get('aside', side.least))
    return max(0, held.get('aside', 0) - side.least), held


def room(a, sides, everyone):
    """Waits until the card holds all of both programs, a.room seconds at most."""
    end = time.time() + a.room
    while any(moved_out(s)[0] > 150 for s in sides) and time.time() < end:
        time.sleep(3)
        alive(everyone)


def size_of(path):
    times_pipe.flush()
    return os.path.getsize(path) if os.path.exists(path) else 0


def spend(a, sides, everyone, zero, till=0.0):
    """What both use while nobody looks at their windows, for a.cost seconds or until the time `till`."""
    if not till:
        room(a, sides, everyone)
    time.sleep(0.3 if till else 1)
    before = [cost.snapshot(s.process.pid) for s in sides]
    first = [lines_of(s.times) for s in sides]
    bytes_ = [size_of(s.parts) for s in sides]
    begin, moved = time.time(), [0] * len(sides)
    till = till or begin + a.cost
    while time.time() < till:
        time.sleep(min(3.0, max(0.05, till - time.time())))
        moved = [max(m, moved_out(s)[0]) for m, s in zip(moved, sides)]
    alive(everyone)
    after = [cost.snapshot(s.process.pid) for s in sides]
    end, last = time.time(), [lines_of(s.times) for s in sides]
    out = {'from': round(begin - zero, 1), 'seconds': round(after[0]['t'] - before[0]['t'], 1)}
    for side, b, c, f, l, p, m in zip(sides, before, after, first, last, bytes_, moved):
        frames = sorted(float(x) for x in open(side.times).read().split()[f:l])
        budget = [int(share) for when, share in BUDGET.findall(text_of(side.log)) if moment(when) >= begin - 60]
        out[side.letter] = {'table': cost.table(b, c, l - f), 'frames': l - f, 'seconds': round(c['t'] - b['t'], 1),
                            'median': frames[len(frames) // 2] if frames else 0,
                            'p99': frames[min(len(frames) - 1, int(len(frames) * 0.99))] if frames else 0,
                            'longest': frames[-1] if frames else 0, 'memory': memory_of(side.process.pid),
                            'moved_out': m, 'budget': budget[-1] if budget else None,
                            'parts': parts_of(side, begin, end, p, size_of(side.parts))}
    return out


def watched(a, level, there):
    """How long --follow looks at one of the maps of --then."""
    return len(a.then_cases.split(',')) * len(places(level, [there]) if not a.soldiers else [0]) * a.follow


def follow(a, folder, stretches, told, hosts, sides, zero, everyone, begin, till, slow=(), cameras=(), name='follow'):
    """Both windows once a second, small, and the memory every ten seconds, through a list of stretches: a kind of weather
    each and the place to look at it from, (its name, its six numbers), or None for where the cameras are. `told`: the
    kind the world has when this begins."""
    import numpy as np
    from PIL import Image
    small, rows, stay, cases = [[] for _ in sides], [], int(a.follow), [case for case, _ in stretches]
    time.sleep(max(0.0, begin - time.time()))
    first = [lines_of(s.times) for s in sides]
    for i in range(stay * len(cases)):
        time.sleep(max(0.0, begin + i - time.time()))
        alive(everyone)
        if time.time() > till:
            print(f'ended {stay * len(cases) - i} s early for the {a.hold / 60:.0f} minutes a test has', flush=True)
            break
        case, place = stretches[i // stay]
        if i % stay == 0:
            if place and place[1]:
                go(cameras, place[1])
            if case != told:
                together([lambda h=h: tell_host(h[0], case) for h in hosts])
                told = case
            for cell in slow:
                cell.put(struct.pack('<2d', *[1000.0 / a.slow[i // stay]] * 2))
            print(f'{case}{" at " + place[0] if place and place[0] else ""} from {time.time() - zero:.0f} s'
                  + (f', {a.slow[i // stay]:g} frames a second' if slow else ''), flush=True)
        pair = grab_both(sides)
        row = {'at': round(pair[0][1] - begin, 2), 'case': case, **({'spot': place[0]} if place and place[0] else {})}
        for k, (picture, _) in enumerate(pair):
            small[k].append(np.asarray(picture.resize((160, 90), Image.BOX)))
            if i % a.keep == 0:
                picture.resize((960, 540), Image.LANCZOS).save(
                    os.path.join(folder, f'{name}_{i:04d}_{case}_{sides[k].letter}.jpg'), quality=90)
        if i % 10 == 0:
            row['memory'] = [memory_of(s.process.pid) for s in sides]
        rows.append(row)
    np.savez_compressed(os.path.join(folder, name + '.npz'), **{x.letter: np.stack(p) for x, p in zip(sides, small)})
    out = {'from': round(begin - zero, 1), 'stay': stay, 'cases': cases, 'rows': rows, 'slow': a.slow, 'file': name + '.npz'}
    for side, f in zip(sides, first):
        out[side.letter] = [float(x) for x in open(side.times).read().split()[f:]]
    return out


# ---- what a run says ----

def specks(picture):
    """How much falls: of 10000 pixels of a picture's upper third, those 10 levels or more over what is round them."""
    import numpy as np
    from PIL import ImageFilter
    top = picture.convert('L').crop((0, 0, picture.width, picture.height // 3))
    round_ = top.filter(ImageFilter.BoxBlur(10))
    return round(float(((np.asarray(top, dtype=np.int16) - np.asarray(round_, dtype=np.int16)) >= 10).mean() * 1e4), 1)


def measure(a, b):
    """Two pictures of one moment: (bias of the three colours, mean, 95% of the picture under, fine mean, share apart)."""
    import numpy as np
    from PIL import Image
    small = [np.asarray(p.resize((160, 90), Image.BOX), dtype=np.float32) for p in (a, b)]
    d = small[1] - small[0]
    big = np.abs(np.asarray(b, dtype=np.int16) - np.asarray(a, dtype=np.int16))
    return {'bias': [round(float(x), 2) for x in d.mean(axis=(0, 1))], 'mean': round(float(np.abs(d).mean()), 2),
            'p95': round(float(np.percentile(np.abs(d).max(axis=2), 95)), 1), 'fine': round(float(big.mean()), 2),
            'apart': round(float((big.max(axis=2) >= views.SEEN).mean() * 100), 2), 'specks': [specks(a), specks(b)]}


def old_measured(folder, case):
    """What the first runs said (before 23 December, 06:30 UTC): in a file of its own."""
    try:
        with open(os.path.join(folder, 'measured.json')) as f:
            return next((m['measured'] for m in json.load(f) if m['case'] == case['case'] and not case.get('spot')), None)
    except OSError:
        return None


def middle(values):
    values = sorted(values)
    return (values[(len(values) - 1) // 2] + values[len(values) // 2]) / 2


def middle_of(shots):
    """The bias of the three colours, mean, p95, fine and apart: of the shots the middle one of each."""
    return ([middle([m['bias'][i] for m in shots]) for i in range(3)]
            + [middle([m[k] for m in shots]) for k in ('mean', 'p95', 'fine', 'apart')])


def show(folder, sheet_path=''):
    from PIL import Image, ImageChops, ImageDraw
    folder = folder_of(folder)
    with open(os.path.join(folder, 'pair.json')) as f:
        said = json.load(f)
    count_frames(folder, said)
    letters, rows, w, bar = [x for x in 'AB' if x.lower() in said], [], 960, 16
    print(f"{said['map']} at {said['spot']}, {said['profile']}; " + ', '.join(f'{x} {said[x.lower()]}' for x in letters))
    if len(letters) == 2 and any(c.get('shots') for c in said['cases']):
        print(f"{'case':22s}  at   bias r     g     b   mean    p95   fine  apart  taken apart   specks A and B   the mean of every shot")
    for c in said['cases']:
        line, name = name_of(c), name_of(c)
        if len(letters) == 2 and c.get('shots'):
            c['measured'] = c.get('measured') or old_measured(folder, c)
            if not c['measured']:
                continue
            r, g, b, mean, p95, fine, apart = middle_of(c['measured'])
            late = middle([abs(t[1] - t[0]) for t in c['shots']]) * 1000
            line = (f"{name:22s} {c['shots'][0][0]:4.0f}  {r:6.2f}{g:6.2f}{b:6.2f} {mean:6.2f} {p95:6.1f} {fine:6.2f} {apart:5.1f}%  "
                    f"{late:5.0f} ms   " + (' and '.join(f"{middle([m['specks'][i] for m in c['measured']]):.0f}" for i in (0, 1))
                                             if 'specks' in c['measured'][0] else '') + '   '
                    + ' '.join(f"{m['mean']:.2f}" for m in c['measured']))
            print(line)
        paths = [os.path.join(folder, f'{name}_{x}.jpg') for x in letters]
        paths = paths if os.path.exists(paths[0]) else [os.path.join(folder, f"{c['case']}_0_{x}.png") for x in letters]
        if not all(os.path.exists(p) for p in paths):
            continue
        small = [Image.open(p).convert('RGB') for p in paths]
        small = [p.resize((w, round(w * p.height / p.width)), Image.BOX) for p in small]
        if len(small) == 2:
            small.append(ImageChops.difference(*small).point(lambda v: min(255, v * 4)))
        rows.append((line, *small))
    with open(os.path.join(folder, 'measured.json'), 'w', newline='\n') as f:
        json.dump([{'case': c['case'], 'spot': c.get('spot', ''), 'map': c.get('map', said['map']), 'measured': c['measured']}
                   for c in said['cases'] if c.get('measured')], f, indent=1)
    for c in said['cases']:
        if c.get('cost'):
            tell_cost(c)
    for each in all_watched(said):
        if len(all_watched(said)) > 1:
            print(f"on {each['map']}, from second {each['from']:.0f} of the world:")
        tell_follow(folder, each)
    if rows:
        h = rows[0][1].height
        sheet = Image.new('RGB', ((len(rows[0]) - 1) * w, len(rows) * (h + bar)), 'black')
        draw = ImageDraw.Draw(sheet)
        for i, (line, *pictures) in enumerate(rows):
            top = i * (h + bar)
            titles = [f'{x} {said[x.lower()]}' for x in letters] + ['difference x 4  ' + line]
            if len(letters) == 1:
                titles = [f'{titles[0]}  {line}']
            for column, (p, title) in enumerate(zip(pictures, titles)):
                sheet.paste(p, (column * w, top + bar))
                draw.text((column * w + 4, top + 2), title, fill='white')
        out = sheet_path or os.path.join(folder, 'sheet.jpg')
        sheet.save(out, quality=90)
        print(out)
    print(folder)


# The parts of a frame that the weather and the light of the hour have, by the name both programs give them.
OURS = ('sky', "(sky: the clouds' march", "the clouds' blend", 'the sky drawn)', '(sky: the sky-light cube)',
        "(sky: the clouds' light cache)", "(sky: the clouds' shadow map)", 'clouds over', 'fog and rain',
        '(rain: the blocker map)', 'weather particles', 'lens', 'surface weather mask', 'wet copies', 'ground probe')


WORLD = re.compile(r'^(\S+ \S+) .*BF GM host: world: day and night', re.M)  # the server's log: its world begins
RATE = re.compile(r'^(\S+ \S+) .*BF FPS [\d.]+: (\d+) frames, average ([\d.]+) ms', re.M)


def frames_of(folder, letter):
    """Every frame of a program's run: when it ended and how long it took, seconds. The log has a line every five seconds
    with the number of its frames, and the file of the frame times has each of them in the same order. That file is
    written in pieces, so how many lines it has at some moment does not say how many frames were drawn by then."""
    pieces = [(moment(when), int(n), float(ms) / 1000) for when, n, ms in RATE.findall(text_of(os.path.join(folder, letter, 'bf1943.log')))]
    times = [float(x) / 1000 for x in text_of(os.path.join(folder, letter, 'frame_times.txt')).split()]
    out, i = [], 0
    for till, n, each in pieces:
        part = times[i:i + n] if len(times) >= i + n else [each] * n  # a run without that file: all of a piece alike
        i += n
        ends = till - sum(part)
        for one in part:
            ends += one
            out.append((ends, one))
    return out


def count_frames(folder, said):
    """How many frames each program drew while its cost was taken: the costs were counted a frame of the new lines in the
    file of the frame times (frames_of), a quarter too many or too few."""
    zero = said.get('zero') or [moment(x) for x in WORLD.findall(text_of(os.path.join(folder, 'server.log')))[:1]]
    for i, letter in enumerate(x for x in 'AB' if x.lower() in said and zero):
        costs = [c for c in said['cases'] if (c.get('cost') or {}).get(letter, {}).get('frames')]
        exact = os.path.exists(os.path.join(folder, letter, 'frame_times.txt'))
        if not costs or not exact and all('drawn' in c['cost'][letter] for c in costs):
            continue
        every = frames_of(folder, letter)
        for c in costs:
            k = c['cost'][letter]
            begin = zero[min(i, len(zero) - 1)] + c['cost']['from']
            here = sorted(took for when, took in every if begin < when <= begin + (k.get('seconds') or c['cost']['seconds']))
            k['drawn'] = len(here) or k['frames']
            if here and exact:
                k['median'], k['p99'], k['longest'] = (1000 * here[min(len(here) - 1, int(len(here) * x))] for x in (0.5, 0.99, 1.0))


def used_of(k):
    """(the card's ms a frame, the processor's, its largest threads) of one program's cost."""
    much = k['frames'] / k['drawn'] if k.get('drawn') else 1.0  # (count_frames)
    used = [' '.join([f'{float(t.split()[0]) * much:.2f}'] + t.split()[1:]) for t in k['table'][1:]]
    card = next((float(t.split()[0]) for t in used if t.endswith('graphics card, 3D')), 0.0)
    every = next((i for i, t in enumerate(used) if t.endswith('every thread')), None)
    return card, float(used[every].split()[0]) if every is not None else 0.0, used[every + 1:every + 4] if every is not None else []


def full(c):
    """Whether the card's memory was too small while the cost was taken: then it says nothing."""
    return any((k.get('moved_out') or 0) > 150 or (k.get('budget') or 0) > 100 for k in
               (c['cost'][x] for x in 'AB' if x in c['cost']))


def tell_cost(c):
    """One line a program: its frames, and the milliseconds a frame of the card, of all threads and of the longest one."""
    letters = [x for x in 'AB' if x in c['cost']]
    for x in letters:
        k = c['cost'][x]
        card, every, threads = used_of(k)
        held = k['memory']
        print(f"{name_of(c):18s} {x}: card {card:.2f} ms a frame, processor {every:.2f} ({'; '.join(threads)}); "
              f"{(k.get('drawn') or k['frames']) / (k.get('seconds') or c['cost']['seconds']):.1f} frames a second, median {k['median']:.1f} ms, 99% under {k['p99']:.1f}, "
              f"longest {k['longest']:.0f}; memory {held.get('private')} MB, on the card {held.get('card')} MB of {held.get('all')} "
              f"in use, moved out {k.get('moved_out')}, {k.get('budget')}% of the driver's budget" + (' FULL' if full(c) else ''))
    parts = [c['cost'][x].get('parts') or {} for x in letters]
    if any(parts):
        print(f"{name_of(c):18s} card by part, {' and '.join(letters)}: " + ', '.join(
            name.strip('()') + ''.join(f' {p.get(name, 0):.2f}' for p in parts) for name in OURS
            if any(p.get(name, 0) >= 0.02 for p in parts)))


def folder_of(run):
    if os.path.isdir(run):
        return run
    named = sorted(d for d in os.listdir(views.VIEWS) if d == run or d.rsplit('_', 1)[0] == run)
    if not named:
        raise SystemExit(f'no run {run}')
    return os.path.join(views.VIEWS, named[-1])


def table(runs, floor):
    """A row for each place and kind of weather, as the page has them: of its pictures the middle one, and what a frame
    costs."""
    def read(run):
        folder = folder_of(run)
        with open(os.path.join(folder, 'pair.json')) as f:
            said = json.load(f)
        count_frames(folder, said)
        with open(os.path.join(folder, 'measured.json')) as f:
            measured = {(m.get('map', said['map']), m['case'], m.get('spot', '')): m['measured'] for m in json.load(f)}
        if isinstance(said['spot'], str) and ',' in said['spot']:  # a run of one place
            name = places(said['map'], [said['spot']])[0][0]
            measured = {(level, kind, name): m for (level, kind, _), m in measured.items()}
            for c in said['cases']:
                c['spot'] = name
        return said, measured

    least = {}
    for each in floor:
        least.update(read(each)[1])
    print('| map, place | kind | bias | mean | fine | apart | the original with itself: mean, fine, apart | card ms, original '
          'and ours | processor ms | MB on the card |\n|---|---|---|---|---|---|---|---|---|---|')
    for run in runs:
        said, measured = read(run)
        for c in said['cases']:
            level, spot = c.get('map', said['map']), c.get('spot', '')
            shots = measured.get((level, c['case'], spot))
            if not shots:
                continue
            r, g, b, mean, _, fine, apart = middle_of(shots)
            own = least.get((level, c['case'], spot))
            line = (f"| {level}, {spot} | {c['case']} | {(r + g + b) / 3:+.2f} | {mean:.2f} | {fine:.2f} | "
                    f"{apart:.1f}% | ")
            if own:
                m = middle_of(own)
                line += f'{m[3]:.2f}, {m[5]:.2f}, {m[6]:.1f}%'
            line += ' | '
            if c.get('cost') and not full(c):
                (card_a, cpu_a, _), (card_b, cpu_b, _) = [used_of(c['cost'][x]) for x in 'AB']
                held = [c['cost'][x]['memory'].get('card') for x in 'AB']
                line += f'{card_a:.1f} and {card_b:.1f} | {cpu_a:.1f} and {cpu_b:.1f} | {held[0]} and {held[1]} |'
            else:
                line += ('the card was full' if c.get('cost') else '') + ' | | |'
            print(line)


def tell_waves(run, place):
    """What moves by each program's own clock has no pixel to compare: the waves, the foam, drops, leaves. So how bright
    the picture is under its upper third (the level that so many hundredths of it lie under), and how much detail it has
    at 2, 4, 8, 16 and 32 pixels of 1600 x 900 (the mean difference from the light round it)."""
    import numpy as np
    from PIL import Image
    folder = folder_of(run)
    with open(os.path.join(folder, 'pair.json')) as f:
        said = json.load(f)
    print(f"{os.path.basename(folder)}: under 5, 25, 50, 75, 95 and 99 hundredths; detail at 2, 4, 8, 16 and 32 pixels")
    for c in said['cases']:
        for letter in 'AB' if c.get('spot', '') == place else '':
            path = os.path.join(folder, f'{name_of(c)}_{letter}.jpg')
            if not os.path.exists(path):
                continue
            picture = np.asarray(Image.open(path).convert('L').resize((1600, 900), Image.BOX), dtype=np.float32)[300:]
            light, detail = np.percentile(picture, (5, 25, 50, 75, 95, 99)), []
            for _ in range(5):
                picture = picture[:picture.shape[0] // 2 * 2, :picture.shape[1] // 2 * 2]
                half = (picture[::2, ::2] + picture[1::2, ::2] + picture[::2, 1::2] + picture[1::2, 1::2]) / 4
                detail.append(float(np.abs(picture - half.repeat(2, 0).repeat(2, 1)).mean()))
                picture = half
            print(f"  {c['case']:10s} {letter} {str(said[letter.lower()])[:14]:14s} " + ' '.join(f'{x:4.0f}' for x in light)
                  + '   ' + ' '.join(f'{x:4.1f}' for x in detail))


SAID = re.compile(r'^(\S+ \S+) .*?(?:\[native_x_renderer\]|weather:|BF weather sounds(?: \(test\))?:) (.*)$', re.M)
NUMBER = re.compile(r'(?<![A-Z\d.])-?\d+(?:\.\d+)?')


def compare_words(run, near=6.0, share=0.03):
    """What both programs write about their sky every ten seconds and about the weather's sound every second, number by
    number. The sentences are the original's in both, so a number that is not the same in both at about the same moment
    shows which part of the world differs."""
    folder, told = folder_of(run), {}
    with open(os.path.join(folder, 'pair.json')) as f:
        zero = json.load(f).get('zero') or [0.0, 0.0]
    for letter, begin in zip('AB', zero):
        for when, words in SAID.findall(text_of(os.path.join(folder, letter, 'bf1943.log'))):
            words = words.replace('(D297): on;', '(D297):')
            told.setdefault(NUMBER.sub('#', words), {}).setdefault(letter, []).append(
                (moment(when) - begin, [float(x) for x in NUMBER.findall(words)]))
    rows = []
    for words, both in told.items():
        if len(both) < 2 or len(both['A'][0][1]) == 0:
            continue
        found = []
        for when, numbers in both['A']:
            other = min(both['B'], key=lambda x: abs(x[0] - when))
            if abs(other[0] - when) <= near:
                found.append((numbers, other[1]))
        apart = []
        for i in range(len(both['A'][0][1])):
            gaps = sorted(abs(x[i] - y[i]) for x, y in found)
            size = middle([max(abs(x[i]), abs(y[i])) for x, y in found]) if found else 0
            if found and gaps[len(gaps) // 2] > max(share * size, 1e-9):
                apart.append(f'{i + 1}: {middle([x[i] for x, _ in found]):g} and {middle([y[i] for _, y in found]):g}')
        rows.append((words, len(found), apart))
    for words, count, apart in sorted(rows, key=lambda r: -len(r[2])):
        if count >= 3:
            print(f'{count:4d} times, ' + (f'the numbers {"; ".join(apart)}' if apart else 'the same') + f': {words[:150]}')


# What our program says of its own keeping with BF_RENDER_CHECK=1 (docs/app-render.md). Each number must be 0.
KEPT = (('textures that changed with nobody telling', re.compile(r'check, frame \d+: (\d+) textures of the last frame changed')),
        ('ranges that changed with nobody telling', re.compile(r'check, ranges: .*? so far, (\d+) changed')),
        ('reads of memory that was given out anew before the draw', re.compile(r'check, order: .*?; (\d+) reads of draws')))


def tell_ground(run, light_most=2.0, share_most=0.15):
    """Whether each map after a match's first has the original's picture. Our renderer keeps textures, vertices and
    heights by their address, and the next map's often lie where the map before had its own: what it fails to hear of
    shows as the old map's picture on the new one's ground (dark patches, 23 Dec). A run with --then and --follow, both
    programs in it or joined. The last two thirds of the time at a place count, and of each point its middle over that
    time, so that people, smoke and birds do not. Points that the original itself changes in that time do not count
    either (the game's own clouds over Coral Sea drift by each program's own clock). Under a weather of its own only the
    lower half of the picture counts: the clouds go on. Exit code 1 when a map differs or our own check says so."""
    import numpy as np
    folder = folder_of(run)
    with open(os.path.join(folder, 'pair.json')) as f:
        said = json.load(f)
    bad = []
    for one in all_watched(said):
        z, rows, stay = np.load(os.path.join(folder, one.get('file', 'follow.npz'))), one['rows'], one['stay']
        n = min(len(z['A']), len(z['B']))
        for begin in range(0, n, stay):
            end = min(begin + stay, n)
            if end - begin < 10:  # too short to tell people from the ground
                continue
            row, part = rows[begin], slice(begin + (end - begin) // 3, end)
            a, b = (z[x][part].astype(np.float32).mean(axis=3) for x in 'AB')
            tenths = np.median(b - a, axis=0).reshape(10, -1)
            still = (np.percentile(a, 90, axis=0) - np.percentile(a, 10, axis=0) < 3).reshape(10, -1)
            moves = still.mean(axis=1) < 0.1  # waves: only their light in the mean counts, and half as strictly
            still[moves] = True
            light, share = (tenths * still).sum(axis=1) / still.sum(axis=1), ((np.abs(tenths) >= 6) & still).sum(axis=1) / still.sum(axis=1)
            name = ' '.join(x for x in (one.get('map', 'the map watched'), row['case'], row.get('spot', '')) if x)
            print(f'{name}, from the top of the picture to its foot, by tenths:')
            print('  the light of B less that of A        ' + ' '.join(f'{x:+5.1f}' for x in light))
            print('  the share of points 6 levels apart   ' + ' '.join(f'{x:5.2f}' for x in share))
            print('  the share of points that hold still  ' + ' '.join(f'{x:5.2f}' for x in np.where(moves, 0, still.mean(axis=1))))
            bad += [f'{name}, tenth {i + 1}: {light[i]:+.1f} levels, {100 * share[i]:.0f}% of the points apart'
                    for i in range(5 if CASES.get(row['case']) else 0, 10)
                    if abs(light[i]) > light_most * (1 + moves[i]) or (share[i] > share_most and not moves[i])]
    log = text_of(os.path.join(folder, 'B', 'bf1943.log'))
    for what, pattern in KEPT:
        numbers = [int(x) for x in pattern.findall(log)]
        print(f'  {what}: ' + (f'{sum(numbers)} in {len(numbers)} checks' if numbers else 'not asked (--env-b BF_RENDER_CHECK=1)'))
        if any(numbers):
            bad.append(what)
    print('FAILED: ' + '; '.join(bad) if bad else "PASSED: the maps after the first have the original's picture")
    return 1 if bad else 0


def tell_follow(folder, said):
    """The steps from one second to the next in both, the memory at the start and the end, and the long frames."""
    import numpy as np
    z, rows, stay = np.load(os.path.join(folder, said.get('file', 'follow.npz'))), said['rows'], said['stay']
    n, letters = len(rows), [x for x in 'AB' if x in said]

    def when(second):
        return f"{second:.0f} s ({here(min(int(second), n - 1))}, {second % stay:.0f} s after the change)"

    def here(i):
        return rows[i]['case'] + (' at ' + rows[i]['spot'] if rows[i].get('spot') else '')

    light = {}
    for x in letters:
        p = z[x].astype(np.float32)
        steps = np.abs(np.diff(p, axis=0)).mean(axis=(1, 2, 3))
        light[x] = p.mean(axis=(1, 2, 3))
        jumps = np.abs(np.diff(light[x]))
        print(f'{x}: the picture changes {steps.mean():.2f} levels a second in the mean, most '
              + ', '.join(f'{steps[i]:.1f} at {when(i + 1)}' for i in np.argsort(steps)[::-1][:4])
              + f'; its light at most {jumps.max():.1f} at {when(int(jumps.argmax()) + 1)}')
    if len(letters) == 2:
        far = np.abs(z['B'].astype(np.float32) - z['A'].astype(np.float32)).mean(axis=(1, 2, 3))
        apart = light['B'] - light['A']
        print(f'the two apart: mean {far.mean():.2f}, at most {far.max():.1f} at {when(int(far.argmax()))}; the light of B less '
              f'that of A {apart.mean():+.2f} in the mean, at most {apart[int(np.abs(apart).argmax())]:+.1f} at '
              f'{when(int(np.abs(apart).argmax()))}')
    for i in range(0, n, stay):  # each stretch on its own: how light it is and how much that moves, second by second
        part = [f'{x} {light[x][i:i + stay].mean():.1f} ({light[x][i:i + stay].min():.1f} to {light[x][i:i + stay].max():.1f}), '
                f'{np.count_nonzero((np.cumsum(said[x]) / 1000 >= i) & (np.cumsum(said[x]) / 1000 < i + stay)) / stay:.1f} frames a second'
                for x in letters]
        print(f"{here(i)}, {i} to {min(i + stay, n)} s: the light of " + '; '.join(part)
              + (f'; the two apart {far[i:i + stay].mean():.2f}' if len(letters) == 2 else ''))
    for k, x in enumerate(letters):
        held = [r for r in rows if 'memory' in r]
        said_of = lambda r: ', '.join(f'{name} {v}' for name, v in r['memory'][k].items())
        some = held[:-1:max(1, len(held) // 5)] + held[-1:]
        print(f"{x}: memory (MB) " + '; '.join(f"at {r['at']:.0f} s {said_of(r)}" for r in some))
        frames, at, long_ = np.array(said[x]), np.cumsum(said[x]) / 1000, []
        usual = float(np.median(frames))
        for i in np.nonzero(frames > max(100.0, 4 * usual))[0]:
            long_.append((frames[i], at[i]))
        near = sum(1 for _, t in long_ if t >= stay and t % stay < 20)
        print(f'{x}: {len(frames)} frames, half of them under {usual:.1f} ms; {len(long_)} of 100 ms and four times that or '
              f'longer, {near} of them in the 20 s after a change; the longest: '
              + ', '.join(f'{ms:.0f} ms at {when(t)}' for ms, t in sorted(long_, reverse=True)[:6]))


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = p.add_subparsers(dest='what', required=True)
    r = sub.add_parser('run')
    r.add_argument('--name', required=True)
    r.add_argument('--map', default='wake', choices=sorted(LEVELS))
    r.add_argument('--cases', default='day', help='one or more, with commas: ' + ', '.join(CASES))
    r.add_argument('--spot', action='append', default=[], help='names of SPOTS with commas, or x,y,z,look x,look y,look z; more than once')
    r.add_argument('--soldiers', action='store_true', help='no camera: both stand where they spawn, on a server each')
    r.add_argument('--a', default='ref')
    r.add_argument('--b', default=os.path.join(ROOT, 'build', 'app', 'windows', 'dev'))
    r.add_argument('--profile', default='ultra', choices=sorted(views.PROFILES))
    r.add_argument('--setting', action='append', default=[], help='a line of both settings files (name = value)')
    r.add_argument('--after', type=float, default=5, help='seconds in the level before the camera stands at the spot')
    r.add_argument('--settle', type=float, default=30, help='seconds from a new weather to its first pictures')
    r.add_argument('--clock', type=float, default=0, help="the world's second at which the pictures begin; both programs one after the other")
    r.add_argument('--still', type=float, default=6, help='seconds from a new place to its pictures')
    r.add_argument('--shots', type=int, default=5)
    r.add_argument('--every', type=float, default=0.8, help='seconds from one picture of a place to the next')
    r.add_argument('--cost', type=float, default=10)
    r.add_argument('--keep-trace', action='store_true', help="our program's times of each part in each frame stay in the folder")
    r.add_argument('--fps', type=float, default=0, help='both draw at most so many frames a second (0: as many as they can)')
    r.add_argument('--room', type=float, default=15, help='seconds that pictures and a cost wait for room in the memory of the card')
    r.add_argument('--slow', default='', help='frames a second in each stretch of --follow, with commas: a slow computer')
    r.add_argument('--follow', type=float, default=0)
    r.add_argument('--hour', type=float, help='the hour of every kind of weather (else each has its own)')
    r.add_argument('--scout', default='', help='places with semicolons, for one small picture each at the end')
    r.add_argument('--way', default='', help='places joined by ; : after the places of --spot both cameras fly along them')
    r.add_argument('--speed', type=float, default=12.0, help='metres a second on that way')
    r.add_argument('--then', action='append', default=[],
                   help="MAP:PLACE[,PLACE], a further map: the match goes on there as after a round's end; more than once")
    r.add_argument('--rounds', default='', help='Reborn Operations: the times of its rounds, night, dawn or plain, with commas')
    r.add_argument('--then-cases', default='day', help='the kinds of weather there')
    r.add_argument('--keep', type=int, default=30, help='every so many seconds of --follow a picture is kept')
    r.add_argument('--bots', type=int, default=0)
    r.add_argument('--report', action='store_true', help='our program writes its reports (B/report.*.tsv; it costs time)')
    r.add_argument('--film', type=float, default=0, help='pictures of the start, until so many seconds after the program stands at its place')
    r.add_argument('--first', action='store_true', help='with an empty cache, as at the first start')
    r.add_argument('--server-build', type=os.path.abspath, default=views.REFERENCE_BUILD, help='the folder of the server\'s program (the original\'s)')
    r.add_argument('--server-arg', action='append', default=[])
    r.add_argument('--server-env', action='append', default=[], help='NAME=VALUE for the server')
    for side in ('', '-a', '-b'):
        r.add_argument('--arg' + side, action='append', default=[], help='an option for ' + ('both programs' if not side else side[1].upper()))
        r.add_argument('--env' + side, action='append', default=[], help='NAME=VALUE for ' + ('both programs' if not side else side[1].upper()))
    r.add_argument('--sheet', default='')
    r.add_argument('--wait', type=int, default=4 * 3600)
    s = sub.add_parser('show')
    s.add_argument('run')
    s.add_argument('--sheet', default='')
    t = sub.add_parser('table')
    t.add_argument('runs', nargs='+')
    t.add_argument('--floor', action='append', default=[], help='a run of the original against itself (--a ref --b ref)')
    j = sub.add_parser('join')
    j.add_argument('first')
    j.add_argument('second')
    j.add_argument('name')
    w = sub.add_parser('said')
    w.add_argument('run')
    b = sub.add_parser('start')
    b.add_argument('runs', nargs='+')
    g = sub.add_parser('ground')
    g.add_argument('run')
    v = sub.add_parser('waves')
    v.add_argument('runs', nargs='+')
    v.add_argument('--spot', default='sea')
    sub.add_parser('cases')
    a = p.parse_args()
    if a.what == 'cases':
        for name in CASES:
            print(f'{name:13s} ' + (' '.join(world_args(name)) or "nothing: the game's own sky"))
        for level, here in SPOTS.items():
            print(f'{level}: ' + ', '.join(f'{n} {" ".join(f"{x:g}" for x in at)}' for n, at in here.items()))
    elif a.what == 'show':
        show(a.run, a.sheet)
    elif a.what == 'table':
        table(a.runs, a.floor)
    elif a.what == 'said':
        compare_words(a.run)
    elif a.what == 'start':
        for each in a.runs:
            tell_start(each)
    elif a.what == 'ground':
        return tell_ground(a.run)
    elif a.what == 'waves':
        for each in a.runs:
            tell_waves(each, a.spot)
    elif a.what == 'join':
        join(a.first, a.second, a.name)
    else:
        for case in CASES.values():
            if case and a.hour is not None:
                case['time'] = a.hour
        if a.a == a.b == 'none':
            raise SystemExit('one program at least')
        if a.clock and (a.then and not a.follow or a.scout):
            raise SystemExit('--clock: with no --scout, and with --then only when --follow watches the maps after the first')
        a.slow = [float(x) for x in a.slow.split(',') if x]
        if a.slow and (not a.follow or a.then or len(a.slow) != len(a.cases.split(',')) or min(a.slow) < 1 or max(a.slow) > 30):
            raise SystemExit('--slow: 1 to 30 frames a second, one number for each of --cases, with --follow')
        count = 1 if a.soldiers else len(places(a.map, a.spot))
        if not count:
            raise SystemExit('--spot: where?')
        a.then = [each.partition(':')[::2] for each in a.then]
        if any(level not in LEVELS or bool(there) == a.soldiers or there and not places(level, [there]) for level, there in a.then):
            raise SystemExit('--then MAP:PLACE, or --then MAP with --soldiers')
        if len({level for level, _ in a.then} | {a.map}) <= len(a.then):
            raise SystemExit('--then: each map once')
        asked = a.cases.split(',') + (a.then_cases.split(',') if a.then else [])
        for case in asked:
            if case not in CASES or CASES[case] is None and any(CASES.get(x) for x in asked):
                raise SystemExit(f'no kind of weather {case} here: ' + ', '.join(CASES))
        kinds, each = len(a.cases.split(',')), a.every * a.shots + (a.cost + 2 if a.cost else 0)
        long_ = (kinds * a.follow if a.follow and not a.then else min(a.settle, 20) + (kinds - 1) * a.settle
                 + kinds * (count * each + (count - 1) * a.still)) + 2.5 * len([x for x in a.scout.split(';') if x])
        if a.way:
            if len(places(a.map, a.way.split(';'))) < 2:
                raise SystemExit('--way: two places at least')
            long_ += kinds * (a.still + way_seconds(a))
        for level, there in a.then:
            here = 1 if a.soldiers else len(places(level, [there]))
            long_ += 60 + (watched(a, level, there) or len(a.then_cases.split(',')) * (a.settle + here * each + (here - 1) * a.still))
        if a.clock:  # the server takes some 40 seconds to its world
            long_ = 40 + (a.clock + kinds * a.follow if a.follow and not a.then else Plan(a, count, way_seconds(a)).tell(kinds))
            long_ += sum((60 if len(a.then) < 2 else CHANGE) + watched(a, *each) for each in a.then)
        else:
            long_ += LOAD + (APART if 'none' not in (a.a, a.b) else 0)
        both, a.hold = a.clock and 'none' not in (a.a, a.b), HOLD
        long_ *= 2 if both else 1
        print(f'about {long_ / 60:.1f} minutes on its seats')
        if long_ > HOLD:
            raise SystemExit(f'that is over the {HOLD / 60:.0f} minutes a test may hold its seats: fewer kinds or places')
        one_after_the_other(a) if both else run(a)


if __name__ == '__main__':
    sys.exit(main())
