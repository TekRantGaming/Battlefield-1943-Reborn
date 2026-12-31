"""What each effect changes in the picture, in our program and in the original (docs/r2d/api.md).

  run.py shoot --name NAME [--build FOLDER] [--map wake] [--effects ao,gi,...] [--spot NAME|x,y,z,x,y,z]
  run.py pair  RUN_A RUN_B [--sheet FILE.png]
  run.py times RUN
  run.py parts RUN [RUN] [--short]
  run.py cost  RUN [RUN]

shoot joins a match on one of our seats (scripts/r2d/views.py: the same server, the same camera, never a player's
settings). The camera stands still at --spot: its place, then the point it looks at (SPOTS has some). The settings
are those of the profile "plain", no effect at all. Then the run steps through the effects, off before and after each,
with Reborn's own developers' switch for it (BF_DEV_CVAR_SETS), and takes PICTURES pictures of each step. The game's log
says when a step began. A picture taken after the next step's settings came shows that step, so it is left out. An
effect that --effects names again, behind all the others, gets no pictures then: such a round is for the card's time.

An effect's change is the mean of its pictures minus the mean of those before and after it. So whatever else differs
between two programs (the sky, the time of day) drops out. The sea, the flags and the leaves move by themselves: only
the still part of the picture counts, the blocks of 4 x 4 pixels that look the same, within STILL levels, in the steps
without an effect of either run (but for an eighth of them at each end, for a stop or another scene), and that also do
right before and after the effect. The game's film grain is new in every picture. So each step's pictures are taken in
two halves, and what counts is what both halves have in common: the grain drops out. pair compares the changes of two
runs:

  still         how much of the picture stands still. The numbers after it are of this part alone
  strong A, B   the root of the mean square of the change, in levels of 255, without the grain
  slope         how strong B's change is against A's at the same places (1: as strong)
  like          their correlation (1: the same change everywhere)
  apart         the root of the mean square of the difference of the two changes, without the grain
  off, on       the same of the two pictures themselves, B's against A's: before and after the step, and with the effect.
                An effect that is alike in both leaves "on" where "off" was

The effect "none" changes nothing: its row is what is left of clouds and light, and an effect no stronger than that was
not seen at all.

The numbers are taken at a quarter of the window's size, and the antialiasing's at its full size, where the edges are.

  ms A, B     how much longer the middle frame took with the effect than before and after it (the game's own frame
              times, one step of a few seconds). On a busy PC this is a hint only.

parts tells the graphics card's time of each part of the frame (occlusion, light, antialiasing, the 3D view, the whole
frame) in each step, for runs shot with --parts 1: both programs then log it every frame. Of the frames in which a part
was drawn it gives the lower tenth, the middle one and their number. To compare two programs, shoot both at the same
time: BF_TEST_TOGETHER=<name>,2 (scripts/r2d/game_test.py) starts them together. --pictures 0 takes none. --short leaves
out the steps without an effect and tells of the others what is drawn for them alone, and how much more (+) the parts that
are always there, the game's 3D view and the whole frame took than in the steps before and after. All steps of an effect
are one there, and it tells the shortest frame of them: whatever another program draws in between, the other of the pair
too, makes a part longer and never shorter. The whole frame is not the same in both: ours holds the picture's way into the
window too (scaling, gamma, overlay), NativeXRenderer's ends before it. For whole frames there is cost.

cost tells what the card spent on the program in each step, by the system's own count (scripts/r2d/cost.py), for each
frame of the step: the frame without the effect, and how much more it took with it. Other programs' work is not in it, so
it says the same on a busy PC. The card's clock goes up and down with its load: the times are those of a clock of GHZ, where
NVIDIA's library tells the clock. An effect that comes several times gets the middle one of its steps, and the lowest and
the highest in brackets.
"""
import argparse
import ctypes
import datetime
import importlib.util
import json
import os
import re
import sys
import threading
import time
from collections import OrderedDict
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[5]
PICTURES = 4
STILL = 3
LATE = 0.2  # seconds before the next step that a picture must be taken by: grabbing it takes a while
CALM = 0.75  # seconds after a change of the settings in which pipelines and targets are made
STAMP = r'(\d{4}-\d\d-\d\d \d\d:\d\d:\d\d\.\d+)'
LINE = re.compile(STAMP + r'.*BF dev cvar sets: line (\d+) set')
FRAMES = re.compile(STAMP + r'.*BF FPS [\d.]+: (\d+) frames')
# NativeXRenderer's line gives a part's time over all of the line's frames, ours over those in which it was drawn.
PARTS = re.compile(STAMP + r'.*(?:GPU ms a frame by pass \(test, (\d+) frames\)|the graphics card\'s ms a frame by part): (.*)')
PART = re.compile(r'(?:^|, )(.+?) (\d+\.\d+) \((\d+)\)')

# The settings of "off", which every step starts from, and each effect's own on top. The antialiasing is the renderer's
# own setting: the menu copies bf_post_aa into it, but only when its row changes.
OFF = {'native_x_renderer_antialiasing': 'off', 'native_ao_mode': '0', 'native_gi_mode': '0',
       'native_x_renderer_soft_shadows': 'off', 'native_x_renderer_shadow_scale': '0', 'anisotropic_override': '5',
       'native_x_renderer_reflection_mode': '0', 'native_x_renderer_sun_rays': '0', 'bf_lod_distance': '1',
       'bf_colour_vision': 'off', 'bf_colour_filter_strength': '0', 'native_ao_strength': '3'}
AO = {'native_ao_mode': '1', 'native_ao_samples': '3', 'native_ao_quality': 'full'}
GI = {'native_gi_mode': '1', 'native_gi_quality': '3', 'native_gi_distance': '3'}
EFFECTS = {
    'none': {},
    'fxaa': {'native_x_renderer_antialiasing': 'fxaa'},
    'smaa': {'native_x_renderer_antialiasing': 'smaa_high'},
    'cmaa': {'native_x_renderer_antialiasing': 'cmaa'},
    'filter': {'anisotropic_override': '0'},
    'ao': AO,
    'gi': GI,
    'soft': {'native_x_renderer_soft_shadows': 'soft'},
    'softer': {'native_x_renderer_soft_shadows': 'softer'},
    'scale': {'native_x_renderer_shadow_scale': '4'},
    'all': dict(AO, **GI, **{'native_x_renderer_antialiasing': 'fxaa', 'native_x_renderer_soft_shadows': 'soft',
                            'native_x_renderer_shadow_scale': '4'}),
    'mirror': {'native_x_renderer_reflection_mode': '1'},  # the sea's own reflections, and the window glass's
    'rays': {'native_x_renderer_sun_rays': '1'},  # seen with the sun in the view
    'far': {'bf_lod_distance': '4'},  # how far models keep their detail
    'colour': {'bf_colour_vision': 'deuteranopia', 'bf_colour_filter_strength': '100'},
}
# The menu's preset Ultra (views.py, --profile ultra), all at once.
EFFECTS['ultra'] = dict(EFFECTS['all'], **EFFECTS['mirror'], **EFFECTS['rays'], **EFFECTS['far'])
# Seen from the soldier's own eyes only (shoot --on-foot), so not among those that shoot takes by itself: the electric
# skin of the Thompson, which the test's soldier holds; the motion blur at its strongest, which leaves the picture of a
# soldier who stands still as it is but for the weapon, and the same without what things move by themselves; and the
# depth of field, while aiming alone (BF_MATCH_SCRIPT=9:lt/600 holds the aim), at three qualities. Then the HUD: its
# size, the minimap's, its place in a wide window, without it, the submachine gun's own sights at the eye (Iron Sight),
# where the crosshair goes away, the same with the crosshair, the text and pictures at the screen's resolution, the flags
# without their letters, and the squad in the game's own blue. Then a wider view, and a wider one of the held weapon
# alone (Custom FOV). And the HUD's colours for each kind of colour vision, without the filter over the picture.
ON_FOOT = {'skin': {'bf_skin_electric': 'true', 'bf_skin_equipped': 'electric'},
           'blur': {'native_x_renderer_motion_blur': 'high', 'native_x_renderer_motion_blur_strength': '100'},
           'blurcam': {'native_x_renderer_motion_blur': 'high', 'native_x_renderer_motion_blur_strength': '100',
                       'native_x_renderer_motion_blur_objects': 'false'},
           'dof': {'native_x_renderer_ads_dof': 'true', 'native_x_renderer_ads_dof_strength': 'strong'},
           'doflow': {'native_x_renderer_ads_dof': 'true', 'native_x_renderer_ads_dof_strength': 'low',
                      'native_x_renderer_dof_quality': 'low'},
           'dofhigh': {'native_x_renderer_ads_dof': 'true', 'native_x_renderer_ads_dof_strength': 'strong',
                       'native_x_renderer_dof_quality': 'high'},
           'hud75': {'native_x_renderer_hud_scale': '75'}, 'map150': {'native_x_renderer_minimap_scale': '150'},
           'centre': {'native_x_renderer_hud_layout': 'centered'}, 'nohud': {'native_x_renderer_hide_hud': 'true'},
           'sights': {'bf_smg_sights': 'true'}, 'cross': {'bf_smg_sights': 'true', 'bf_smg_sights_no_crosshair': 'false'},
           'sharp': {'bf_hud_scale': 'high'},
           'flags': {'bf_flag_letters': 'false'}, 'squad': {'bf_hud_squad_colour': 'original'},
           'fov': {'bf_fov': '105'},
           'gun': {'bf_weapon_fov_custom': 'true', 'bf_weapon_fov': '110', 'bf_ads_fov': '110'},
           'protan': {'bf_colour_vision': 'protanopia'}, 'deutan': {'bf_colour_vision': 'deuteranopia'},
           'tritan': {'bf_colour_vision': 'tritanopia'}}
EFFECTS.update(ON_FOOT)
OFF.update({'bf_skin_equipped': 'none', 'native_x_renderer_motion_blur': 'off', 'native_x_renderer_ads_dof': 'false',
            'native_x_renderer_hud_scale': '100', 'native_x_renderer_minimap_scale': '100',
            'native_x_renderer_hud_layout': 'edges', 'native_x_renderer_hide_hud': 'false',
            'native_x_renderer_motion_blur_objects': 'true', 'native_x_renderer_dof_quality': 'medium',
            'bf_smg_sights': 'false', 'bf_smg_sights_no_crosshair': 'true', 'bf_hud_scale': 'original',
            'bf_flag_letters': 'true', 'bf_hud_squad_colour': 'green', 'bf_fov': '0', 'bf_weapon_fov_custom': 'false',
            'bf_weapon_fov': '86', 'bf_ads_fov': '86'})
# The transparent edges Original. Every other step has them Smooth, as a new install has. With host MSAA, which a run has
# (edges4), all that is transparent follows this.
EFFECTS['edges'] = {'native_x_renderer_alpha_to_coverage': 'auto'}
EFFECTS['msaa2'] = {'native_x_renderer_msaa': '2'}
EFFECTS['msaa4'] = {'native_x_renderer_msaa': '4'}
EFFECTS['edges4'] = dict(EFFECTS['msaa4'], **EFFECTS['edges'])
EFFECTS['ultra4'] = dict(EFFECTS['ultra'], **EFFECTS['msaa4'])
# The way into the window, at the picture's own size: each filter with sharpness 70. The bilinear one's is AMD CAS.
EFFECTS['cas'] = {'native_x_renderer_sharpness': '0.7'}
EFFECTS['fsr'] = dict(EFFECTS['cas'], native_x_renderer_scaling='fsr')
EFFECTS['nis'] = dict(EFFECTS['cas'], native_x_renderer_scaling='nis')
# What the menu's Ultra gives a new player: the 3D view smaller by a ratio of 1.5 and AMD FSR 1. The ratio counts from the
# start, by the menu's own two choices: --setting "cvar.native_x_renderer_scaling = fsr"
# --setting "cvar.bf_upscaler_mode = quality". Then its other presets, from Potato to High. The clouds with half the texels a
# frame of the lower two are seen with the renderer's own sky alone.
EFFECTS['preset'] = dict(EFFECTS['ultra'], native_x_renderer_scaling='fsr')
EFFECTS['potato'] = {'native_x_renderer_scaling': 'fsr', 'anisotropic_override': '0',
                     'native_x_renderer_cloud_checkerboard': 'true'}
EFFECTS['low'] = dict(EFFECTS['fxaa'], **EFFECTS['potato'])
EFFECTS['low']['anisotropic_override'] = '2'
EFFECTS['medium'] = dict(EFFECTS['fxaa'], **EFFECTS['mirror'], **EFFECTS['rays'], native_x_renderer_scaling='fsr',
                         anisotropic_override='4', native_ao_mode='1', native_ao_samples='1', native_ao_quality='half',
                         native_gi_mode='1', native_gi_quality='1', native_gi_distance='1')
EFFECTS['high'] = dict(EFFECTS['medium'], anisotropic_override='5', native_ao_samples='2', native_ao_quality='auto',
                       native_gi_quality='2', native_gi_distance='2', native_x_renderer_soft_shadows='soft',
                       native_x_renderer_shadow_scale='2', bf_lod_distance='2')
# The menu's other choices for the occlusion, the light and the models' detail.
EFFECTS['aolight'] = dict(AO, native_ao_strength='1')
EFFECTS['aolow'] = dict(AO, native_ao_samples='1', native_ao_quality='half')
EFFECTS['gilow'] = dict(GI, native_gi_quality='1', native_gi_distance='1')
EFFECTS['far8'] = {'bf_lod_distance': '8'}
# The game's gamma ramp with Reborn's curve over it.
EFFECTS['bright'] = {'bf_brightness': '30'}
EFFECTS['gamma'] = {'bf_gamma': '1.3'}
# The limiter of flashes, which leaves a picture without any as it is.
EFFECTS['calm'] = {'native_x_renderer_reduce_flashes': 'minimal'}
OFF.update({'bf_brightness': '0', 'bf_gamma': '1', 'native_x_renderer_reduce_flashes': 'off',
            'native_x_renderer_alpha_to_coverage': 'blend', 'native_x_renderer_msaa': '1',
            'native_x_renderer_scaling': 'bilinear', 'native_x_renderer_sharpness': '-1',
            'native_x_renderer_cloud_checkerboard': 'false'})
FULL_SIZE = ('fxaa', 'smaa', 'cmaa', 'filter', 'edges', 'msaa2', 'msaa4', 'edges4', 'cas', 'fsr', 'nis', 'preset',
             'potato', 'low', 'medium', 'high', 'hud75', 'map150', 'centre', 'nohud', 'sights', 'cross', 'sharp', 'flags',
             'squad')
LONGEST = 400  # seconds of steps: a test holds its seats for 8 minutes at most, and the start takes one of them
READERS = ThreadPoolExecutor(4)  # of pictures: Pillow decodes them without the interpreter's lock
GHZ = 2.8  # the card's times are told at this clock: that of an RTX 4070 Ti with something to do
# Places to stand, the first of a map its default: the carrier's deck, where nothing but the sea moves; houses, a fence,
# bushes and a road from 5 m over the ground; the same village with its trees and the beach from 14 m; and the drawing in
# the sand of the east beach from 7 m. Guadalcanal: huts, palms and the sea; ferns on the floor of the jungle from 9 m.
# Iwo Jima: trees and barracks against the low sun. Coral Sea: the gun on its hill of grass, trees, rock and the sea.
SPOTS = {'wake': {'deck': '-175,253,-661,-150,250,-632', 'near': '-98,237.5,150,-72,233.5,142',
                  'village': '-145,246,169,-105,233,165', 'sand': '295.9,222.1,-108.6,287.9,215.1,-108.6'},
         'guadalcanal': {'huts': '22,196,45,45,191,75', 'ferns': '-72,193,-31,-53,183.7,-24.8'},
         'iwo': {'sun': '35,38,65,20,34,95'},
         'coral': {'gun': '72,158,-41,60,154,-25'}}


def load_views():
    path = ROOT / 'scripts' / 'r2d' / 'views.py'
    spec = importlib.util.spec_from_file_location('views', path)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


views = load_views()


def seconds_of(stamp):
    return datetime.datetime.strptime(stamp, '%Y-%m-%d %H:%M:%S.%f').timestamp()


def pictured(names):
    """How many of a run's steps get pictures: up to the one behind the last effect's first."""
    return max((i for i, n in enumerate(names) if n != 'off' and n not in names[:i]), default=0) + 2


class Clock(threading.Thread):
    """The graphics card's clock, twenty times a second. It asks NVIDIA's own library, which takes a thousandth of a ms."""

    def __init__(self):
        super().__init__(daemon=True)
        self.seen, self.end, self.card, self.library = [], threading.Event(), ctypes.c_void_p(), None
        try:
            library = ctypes.WinDLL('nvml.dll')
            if not library.nvmlInit_v2() and not library.nvmlDeviceGetHandleByIndex_v2(0, ctypes.byref(self.card)):
                self.library = library
        except (OSError, AttributeError):
            pass  # another maker's card: the times stay as they are

    def run(self):
        mhz = ctypes.c_uint()
        while self.library and not self.end.wait(0.05):
            if not self.library.nvmlDeviceGetClockInfo(self.card, 0, ctypes.byref(mhz)):
                self.seen.append((time.time(), mhz.value))

    def between(self, begin, end):
        """The mean clock of a time, in MHz, or None."""
        found = [mhz for when, mhz in self.seen if begin <= when <= end]
        return sum(found) / len(found) if found else None


class Steps(threading.Thread):
    """Takes the pictures of each step, `settle` seconds after the game's log says that its settings are set."""

    def __init__(self, folder, names, a, state):
        super().__init__(daemon=True)
        self.folder, self.names, self.state = folder, names, state
        self.pictured = pictured(names)
        self.settle, self.every, self.count, self.apart = a.settle, a.every, a.pictures, a.apart
        self.shots, self.card, self.clock = [], [], Clock()
        self.stop = threading.Event()

    def log(self):
        for name in sorted(os.listdir(self.folder)) if os.path.isdir(self.folder) else []:
            path = os.path.join(self.folder, name, 'bf1943.log')
            if os.path.exists(path):
                return path
        return None

    def spent(self):
        """Now, and the seconds that each kind of the card's engines has worked for the game so far."""
        return time.time(), views.cost.card_of(self.state['client'])

    def run(self):
        user = views.ctypes.windll.user32
        user.SetThreadDpiAwarenessContext.argtypes = [views.ctypes.c_void_p]
        user.SetThreadDpiAwarenessContext(views.ctypes.c_void_p(-4))
        while not self.stop.is_set() and not self.log():
            time.sleep(0.25)
        if self.stop.is_set():
            return
        log = self.log()
        out, window, seen = os.path.dirname(log), None, 0
        writer = views.Writer()
        self.clock.start()
        with open(log, encoding='utf-8', errors='replace') as inp:
            rest = ''
            while not self.stop.is_set() and seen < len(self.names):
                text = inp.read()
                if not text:
                    time.sleep(0.05)
                    continue
                lines = (rest + text).split('\n')
                rest = lines.pop()
                for line in lines:
                    m = LINE.search(line)
                    if not m or seen >= len(self.names):
                        continue
                    stamp = seconds_of(m.group(1))
                    name = self.names[seen]
                    self.stop.wait(max(0.0, stamp + min(CALM, self.settle) - time.time()))
                    first = self.spent()
                    self.stop.wait(max(0.0, stamp + self.settle - time.time()))
                    for i in range(self.count if seen < self.pictured else 0):
                        self.stop.wait(max(0.0, stamp + self.settle + i * self.apart - time.time()))
                        if time.time() > stamp + self.every - LATE:
                            break
                        file = '%02d_%s_%d.png' % (seen, name, i)
                        try:
                            window = window or views.window_of(self.state['client'])
                            begin = time.time()
                            picture = views.grab(window)
                            taken = round((begin + time.time()) / 2 - stamp, 3)
                            self.shots.append({'step': seen, 'name': name, 'file': file, 'taken': taken, 'at': taken})
                            writer.save(picture, os.path.join(out, file))
                        except Exception as error:  # a missing picture is written down
                            self.shots.append({'step': seen, 'name': name, 'error': str(error)})
                    self.stop.wait(max(0.0, stamp + self.every - LATE - time.time()))
                    last = self.spent()
                    self.card.append((name,) + first + last + (self.clock.between(first[0], last[0]),))
                    seen += 1
        self.clock.end.set()
        writer.end()
        for file, what in ('effects.json', self.shots), ('card.json', self.card):
            with open(os.path.join(out, file), 'w', newline='\n') as f:
                json.dump(what, f, indent=1)


def shoot(a, names=None):
    """names: the steps themselves, in place of --effects with a step "off" behind each (walk.py)."""
    wanted = names or [e for e in a.effects.split(',') if e]
    for e in wanted:
        if e != 'off' and e not in EFFECTS:
            raise SystemExit('no effect %s; there are %s' % (e, ', '.join(EFFECTS)))
    if not names:
        names = ['off'] * 2  # the first step may have the sign of an achievement in its picture
        for e in wanted:
            names += [e, 'off']
    folder = Path(views.VIEWS) / 'steps'
    folder.mkdir(parents=True, exist_ok=True)
    sets = folder / ('%s.txt' % a.name)
    with open(sets, 'w', newline='\n') as out:
        for n in names:
            step = dict(OFF, **EFFECTS.get(n, {}))
            out.write(';'.join('%s=%s' % pair for pair in step.items()) + '\n')
    sets.with_suffix('.names').write_text('\n'.join(names) + '\n')
    if ',' in str(sets):
        raise SystemExit('the game cannot read a file with a comma in its path: %s' % sets)
    os.environ['BF_DEV_CVAR_SETS'] = '%s,%g' % (sets, a.every)
    if a.parts:
        os.environ['NXR_GPU_SECTIONS_TEST'] = os.environ['BF_RENDER_PARTS'] = str(a.parts)
    known = SPOTS.get(a.map, {})
    a.spot = known.get(a.spot, a.spot) or next(iter(known.values()), '')
    views.Shooter = lambda run, at, state, still, burst=None: Steps(run, names, a, state)
    a.alone, a.wait, a.profile, a.bots = False, 4 * 3600, 'plain', 0
    # The steps begin `every` seconds after the soldier stands in the level; the camera is off long before.
    a.seconds = a.after + a.every * (len(names) + 2)
    if a.seconds > LONGEST:
        raise SystemExit('%.0f s of steps: cut them into two runs, a test may hold its seats for 8 minutes' % a.seconds)
    if a.on_foot:  # the camera would leave the soldier long after the end; views.py counts the run's length from there
        a.seconds, a.after = a.seconds - 600, 600
    wanted, begun = pictured(names) * a.pictures, time.time()
    try:
        views.bench_run(a, [a.every * (i + 1) for i in range(max(wanted, 1))])
    except SystemExit as stop:  # its own verdict counts a picture that came late, and a camera that never left the soldier
        try:
            folder = run_folder(a.name, 'card.json')
        except SystemExit:
            raise stop
        if (folder / 'card.json').stat().st_mtime < begun:
            raise
        steps = len(json.loads((folder / 'card.json').read_text()))
        shots = sum('file' in s for s in json.loads((folder / 'effects.json').read_text()))
        print('%d of %d steps, %d of %d pictures' % (steps, len(names), shots, wanted))
        return 0 if steps == len(names) and shots >= 0.9 * wanted else 1


def run_folder(name, holds='effects.json'):
    path = Path(name)
    if not path.is_dir():
        found = sorted(d for d in Path(views.VIEWS).iterdir() if d.name == name or d.name.rsplit('_', 1)[0] == name)
        if not found:
            raise SystemExit('no run %s' % name)
        path = found[-1]
    for d in [path] + sorted(path.iterdir()):
        if (d / holds).exists():
            return d
    raise SystemExit('no %s in %s' % (holds, path))


def pictures(folder):
    """The run's pictures that show their own step: taken before the next step's settings came, as the log dates them."""
    log = (folder / 'bf1943.log').read_text(encoding='utf-8', errors='replace')
    begins = [seconds_of(m.group(1)) for m in map(LINE.search, log.split('\n')) if m]
    shots = [s for s in json.loads((folder / 'effects.json').read_text()) if 'file' in s]
    good = [s for s in shots if s['step'] + 1 >= len(begins) or
            begins[s['step']] + s['taken'] < begins[s['step'] + 1] - LATE / 2]
    if len(good) < len(shots):
        print('%s: %d of %d pictures were taken too late and are left out' % (folder.parent.name, len(shots) - len(good),
                                                                             len(shots)))
    return good


class Run:
    """The pictures of a run: the mean of each step's two halves, and where nothing moved by itself."""

    def __init__(self, folder):
        import numpy as np
        from PIL import Image
        shots = pictures(folder)
        steps = sorted({s['step'] for s in shots})
        self.names = [next(s['name'] for s in shots if s['step'] == step) for step in steps]
        self.open = lambda file: self.held(Image.open(folder / file).convert('RGB'))
        self.files = [[s['file'] for s in shots if s['step'] == step] for step in steps]
        self.small, self.full = [self.halves_of(i, 4) for i in range(len(steps))], OrderedDict()
        # An eighth of the steps may be off at each end: a game that lost its match shows the menu in the last ones.
        plain = np.sort([sum(p) / 2 for p, name in zip(self.small, self.names) if name in ('off', 'none')], axis=0)
        odd = len(plain) // 8
        self.still = (plain[-1 - odd] - plain[odd]).max(axis=2) <= STILL

    @staticmethod
    def held(image):
        """A picture wider than 4000 at half its size: six of 8000 x 3400 for each run took 10 GB."""
        return image.reduce(2) if image.width > 4000 else image

    def halves_of(self, i, size):
        """The means of the two halves of a step's pictures, at a size (4: a quarter)."""
        import numpy as np

        def read(file):
            picture = self.open(file)
            return np.asarray(picture if size == 1 else picture.reduce(size))

        files, out = self.files[i], []
        got = dict(zip(files, READERS.map(read, files)))
        for half in (0, 1):
            mine = files[half::2] or files
            out.append(sum(got[f].astype(np.uint16) for f in mine).astype(np.float32) / len(mine))
        return out

    def step(self, i, size):
        """The same, and of the full size no more than three steps are kept: 140 MB each."""
        if size == 4:
            return self.small[i]
        if i not in self.full:
            self.full[i] = self.halves_of(i, 1)
            while len(self.full) > 3:
                self.full.popitem(last=False)
        self.full.move_to_end(i)
        return self.full[i]

    def still_round(self, name):
        """What stands still, and looks the same right before and after an effect."""
        i = self.names.index(name)
        return self.still & (abs(sum(self.small[i - 1]) - sum(self.small[i + 1])).max(axis=2) / 2 <= STILL)

    def change(self, name):
        """The change an effect makes, from each half of the pictures, and the picture before it."""
        i, size = self.names.index(name), self.size(name)
        before, now, after = [self.step(j, size) for j in (i - 1, i, i + 1)]
        return [now[k] - (before[k] + after[k]) / 2 for k in (0, 1)], (before[0] + before[1]) / 2

    @staticmethod
    def size(name):
        return 1 if name in FULL_SIZE else 4


def frames_of(folder):
    """[(when a frame ended, how long it took in ms)] and when each step's settings came.

    The game writes its frames' times in lots; the log says when each lot ended and how many frames it had."""
    log = (folder / 'bf1943.log').read_text(encoding='utf-8', errors='replace').split('\n')
    times = [float(x) for x in (folder / 'frame_times.txt').read_text().split()]
    ends, sets, at = [], [], 0
    for line in log:
        if m := FRAMES.search(line):
            lot, end = times[at:at + int(m.group(2))], seconds_of(m.group(1))
            at += len(lot)
            for ms in reversed(lot):
                ends.append((end, ms))
                end -= ms / 1000
        elif m := LINE.search(line):
            sets.append(seconds_of(m.group(1)))
    return ends, sets


def step_times(folder):
    """The middle frame time of each step, in ms, between the change of its settings and its first picture."""
    ends, sets = frames_of(folder)
    first = {}
    for s in json.loads((folder / 'effects.json').read_text()):
        first.setdefault(s['step'], s.get('taken', 3.0))
    out = []
    for step, begin in enumerate(sets):
        if step not in first:
            break
        mine = sorted(ms for end, ms in ends if begin + 0.75 < end < begin + first[step] - 0.1)
        out.append(mine[len(mine) // 2] if mine else float('nan'))
    return out


def costs(folder):
    """name -> (the frame before and after, how much longer with the effect), in ms."""
    names = [n for n, _ in sorted({(s['name'], s['step']) for s in json.loads((folder / 'effects.json').read_text())},
                                  key=lambda x: x[1])]
    ms, out = step_times(folder), {}
    for i in range(1, min(len(names), len(ms)) - 1):
        if names[i] != 'off':
            plain = (ms[i - 1] + ms[i + 1]) / 2
            out[names[i]] = plain, ms[i] - plain
    return out


def card_steps(folder):
    """[(a step's name, what the card spent on a frame of it)], in ms, the kinds of engine beside the one that draws -> ms of
    a frame over all steps, and the lowest and highest clock of a step."""
    ends = [end for end, _ in frames_of(folder)[0]]
    steps, beside, every, clocks = [], {}, 0, []
    for name, begin, first, end, last, *clock in json.loads((folder / 'card.json').read_text()):
        frames = sum(begin < e <= end for e in ends)
        speed = clock[0] / 1000 / GHZ if clock and clock[0] else 1.0
        clocks += [clock[0] / 1000] if clock and clock[0] else []
        every += frames
        for kind in last:
            beside[kind] = beside.get(kind, 0.0) + last[kind] - first.get(kind, 0.0)
        steps.append((name, (last['3D'] - first['3D']) * 1000 * speed / frames if frames else float('nan')))
    beside.pop('3D')
    beside = {kind: s * 1000 / max(every, 1) for kind, s in beside.items() if s * 1000 / max(every, 1) >= 0.001}
    return steps, beside, (min(clocks), max(clocks)) if clocks else None


def spent(folder):
    """name -> [(what the card spent on a frame before and after a step, how much more with the effect)], in ms, and the
    rest of card_steps."""
    steps, *rest = card_steps(folder)
    out = {}
    for (_, before), (name, ms), (_, after) in zip(steps, steps[1:], steps[2:]):
        if name != 'off':
            out.setdefault(name, []).append(((before + after) / 2, ms - (before + after) / 2))
    return (out, *rest)


def cost(a):
    runs, beside, clocks = zip(*(spent(run_folder(r, 'card.json')) for r in a.run))
    print('ms of the card\'s time a frame%s, without the effect and how much more with it: %s' % (
        ' at %.1f GHz' % GHZ if all(clocks) else '', ', '.join(Path(r).name for r in a.run)))
    middle = lambda x: sorted(x)[len(x) // 2]
    for name in runs[0]:
        print('%-8s' % name + ''.join(
            '  %7.3f %+7.3f (%+.3f to %+.3f)' % (middle([p for p, _ in r[name]]), middle([m for _, m in r[name]]),
                                                min(m for _, m in r[name]), max(m for _, m in r[name]))
            if name in r else ' ' * 36 for r in runs))
    for name, kinds, clock in zip(a.run, beside, clocks):
        print('%s, engines beside the one that draws: %s%s' % (
            Path(name).name, ', '.join('%s %.3f' % x for x in sorted(kinds.items())) or 'none',
            '; the clock %.2f to %.2f GHz' % clock if clock else ''))


def part_times(folder):
    """[(step's name, {part: its times in ms, sorted})] of a run shot with --parts."""
    text = (folder / 'bf1943.log').read_text(encoding='utf-8', errors='replace')
    sets, lines = [], []
    for line in text.split('\n'):
        if m := LINE.search(line):
            sets.append(seconds_of(m.group(1)))
        elif m := PARTS.search(line):
            # NativeXRenderer's is over all frames of the line. A part in some of them alone gets its share, and one with
            # two uses in a frame (GTAO: the undergrowth's mask, then the passes) both together.
            frames = int(m.group(2) or 0)
            found = {name: (float(ms) * (frames / min(int(uses), frames) if frames else 1.0),
                            max(int(uses) // frames, 1) if frames else 1) for name, ms, uses in PART.findall(m.group(3))}
            lines.append((seconds_of(m.group(1)), found))
    out = []
    names = Path(views.VIEWS) / 'steps' / (folder.parent.name.rsplit('_', 1)[0] + '.names')
    for step, name in enumerate(names.read_text().split()[:len(sets)]):
        begin, end = sets[step] + 0.5, sets[step + 1] if step + 1 < len(sets) else float('inf')
        times = {}
        for (last, _), (at, found) in zip(lines, lines[1:]):
            if last >= begin and at <= end:
                for part, time_uses in found.items():
                    times.setdefault(part, []).append(time_uses)
        # NativeXRenderer loses a use whose time the card has not told two frames later: such a frame does not count.
        most = {part: max(uses for _, uses in x) for part, x in times.items()}
        out.append((name, {part: sorted(ms for ms, uses in x if uses == most[part]) for part, x in times.items()}))
    return out


def short(runs):
    """What each effect draws of its own, and how much more the view and the frame took, in each run."""
    def shortest(f, part):
        return f[part][0] if f.get(part) else float('nan')

    def joined(run, steps):
        """The times of several steps of one run as if they were one."""
        out = {}
        for i in steps:
            for part, times in run[i][1].items():
                out.setdefault(part, []).extend(times)
        return {part: sorted(times) for part, times in out.items()}

    big = 'the game\'s 3D view', 'the whole frame'
    count, first = min(len(r) for r in runs), {}
    for i in range(1, count - 1):
        if runs[0][i][0] != 'off':
            first.setdefault(runs[0][i][0], []).append(i)
    for name, steps in first.items():
        having = [joined(r, steps) for r in runs]
        without = [joined(r, sorted({i + by for i in steps for by in (-1, 1)})) for r in runs]
        own = [p for k, f in enumerate(having) for p in f if not p.startswith('(')
               and all(p not in g for g in without) and not any(p in f for f in having[:k])]
        always = [p for p in having[0] if not p.startswith('(') and p not in big and all(p in f for f in having + without)]
        more = {p: [shortest(f, p) - shortest(g, p) for f, g in zip(having, without)] for p in always}
        print('%-8s %s' % (name, ', '.join(
            ['%s %s' % (p, ' '.join('%.3f' % shortest(f, p) for f in having)) for p in own] +
            ['%s %s' % (p, ' '.join('%+.3f' % x for x in d)) for p, d in more.items() if max(map(abs, d)) >= 0.02])))
        for part in big:
            print('         %-20s %s' % (part, '   '.join(
                '%7.3f %+7.3f' % (shortest(f, part), shortest(f, part) - shortest(g, part))
                for f, g in zip(having, without))))


def parts(a):
    runs = [part_times(run_folder(r, 'bf1943.log')) for r in a.run]
    if a.short:
        print('ms, the shortest frame, one column a run: %s\nthe view and the frame: with it, and how much more than '
              'before and after' % ', '.join(Path(r).name for r in a.run))
        return short(runs)
    print('%-34s%s' % ('ms: lower tenth, middle (frames)', ''.join('  %24s' % Path(r).name[-24:] for r in a.run)))
    for steps in zip(*runs):
        found = [s[1] for s in steps]
        names = [p for i, f in enumerate(found) for p in f if not any(p in g for g in found[:i])]
        print(steps[0][0])
        for part in names:
            if any(part in f and f[part][len(f[part]) // 2] >= 0.001 for f in found):
                print('  %-32s' % part[:32] + ''.join(
                    '  %8.3f %8.3f (%4d)' % (f[part][len(f[part]) // 10], f[part][len(f[part]) // 2], len(f[part]))
                    if part in f else ' ' * 26 for f in found))


def pair(a):
    import numpy as np
    from PIL import Image, ImageDraw
    folders = [run_folder(a.a), run_folder(a.b)]
    runs = [Run(f) for f in folders]
    both = [e for e in EFFECTS if all(e in r.names and 0 < r.names.index(e) < len(r.names) - 1 for r in runs)]
    if not both:
        raise SystemExit('no effect in both runs')
    print('A %s\nB %s\n%-8s %6s %8s %8s %6s %6s %6s %6s %6s %15s %15s' % (
        folders[0], folders[1], 'effect', 'still', 'strong A', 'strong B', 'slope', 'like', 'apart', 'off', 'on',
        'plain ms A, B', 'ms A, B'))
    time_of = [costs(f) for f in folders]
    w, h, bar = 480, 270, 16
    sheet = Image.new('RGB', (4 * w, len(both) * (h + bar)), 'black')
    draw = ImageDraw.Draw(sheet)
    root = lambda x: float(np.sign(x) * np.sqrt(abs(x)))
    moved = 0

    def paste(row, e, columns):
        top = row * (h + bar)
        for column, (what, picture) in enumerate(columns):
            small = Image.fromarray(np.clip(picture, 0, 255).astype(np.uint8)).resize((w, h), Image.LANCZOS)
            sheet.paste(small, (column * w, top + bar))
            draw.text((column * w + 4, top + 2), '%s  %s' % (e, what), fill='white')

    for row, e in enumerate(both):
        (x, before_a), (y, before_b) = [r.change(e) for r in runs]
        if x[0].shape != y[0].shape:
            raise SystemExit('the pictures of the two runs differ in size: %s and %s' % (x[0].shape, y[0].shape))
        still = runs[0].still_round(e) & runs[1].still_round(e)
        if still.mean() < 0.01:
            print('%-8s %5.1f%% stood still: no numbers. Another scene in one of the two runs?' % (e, still.mean() * 100))
            moved += 1
            with_a, with_b = [r.step(r.names.index(e), 1)[0] for r in runs]
            paste(row, e, (('A before', before_a), ('A with it', with_a), ('B with it', with_b), ('B before', before_b)))
            continue
        if Run.size(e) == 1:
            still = still.repeat(4, axis=0).repeat(4, axis=1)[:x[0].shape[0], :x[0].shape[1]]
        x0, x1, y0, y1 = (z[still] for z in (*x, *y))
        of_a, of_b = float((x0 * x1).mean()), float((y0 * y1).mean())
        of_both = float(((x0 + x1) * (y0 + y1)).mean()) / 4
        apart = float(((x0 - y0) * (x1 - y1)).mean())
        seen = of_a > 0 and of_b > 0
        with_it, without = [], []
        for half in (0, 1):
            on, off = [], []
            for r in runs:
                before, now, after = [r.step(r.names.index(e) + by, Run.size(e))[half] for by in (-1, 0, 1)]
                on.append(now)
                off.append((before + after) / 2)
            with_it.append((on[1] - on[0])[still])
            without.append((off[1] - off[0])[still])
        with_it, without = [root(float((v[0] * v[1]).mean())) for v in (with_it, without)]
        nothing = (float('nan'),) * 2
        plain, more = zip(*(t.get(e, nothing) for t in time_of))
        print('%-8s %5.1f%% %8.2f %8.2f %6.2f %6.2f %6.2f %6.2f %6.2f %8.2f %6.2f %8.2f %6.2f' % (
            e, still.mean() * 100, root(of_a), root(of_b), of_both / of_a if seen else float('nan'),
            of_both / np.sqrt(of_a * of_b) if seen else float('nan'), root(apart), without, with_it, *plain, *more))
        paste(row, e, (('A before', before_a), ('A change x 4', (x[0] + x[1]) * 2 + 128),
                       ('B change x 4', (y[0] + y[1]) * 2 + 128), ('B before', before_b)))
    out = Path(a.sheet) if a.sheet else Path(views.VIEWS) / 'sheets' / ('effects-%s-%s.png' % (Path(a.a).name, Path(a.b).name))
    out.parent.mkdir(parents=True, exist_ok=True)
    sheet.save(out)
    print(out)
    return 3 if moved else 0  # 3: somebody has to look at the pictures themselves


def shoot_arguments(p):
    p.add_argument('--name', required=True)
    p.add_argument('--build', default='')
    p.add_argument('--map', default='wake', choices=['wake', 'guadalcanal', 'iwo', 'coral'])
    p.add_argument('--effects', default=','.join(e for e in EFFECTS if e not in ON_FOOT and e not in (
        'potato', 'low', 'medium', 'high', 'preset', 'aolight', 'aolow', 'gilow', 'far8')))
    p.add_argument('--spot', default='')
    p.add_argument('--path', default='flags,0.01', help='without a spot: the low path, all but still, 25 m over a flag')
    p.add_argument('--after', type=float, default=4, help='seconds in the level before the camera leaves the soldier')
    p.add_argument('--on-foot', action='store_true', help='the camera stays with the soldier')
    p.add_argument('--every', type=float, default=5, help='seconds of a step')
    p.add_argument('--settle', type=float, default=3, help='seconds from a change of the settings to its pictures')
    p.add_argument('--pictures', type=int, default=PICTURES, help='of a step')
    p.add_argument('--apart', type=float, default=0, help='seconds between two of them, for what moves')
    p.add_argument('--parts', type=int, default=0, help='the graphics card\'s times, logged every so many frames')
    p.add_argument('--setting', action='append', default=[], help='a line of the settings file (name = value)')
    p.add_argument('--arg', action='append', default=[])
    p.add_argument('--server-arg', action='append', default=[])


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest='what', required=True)
    shoot_arguments(sub.add_parser('shoot'))
    p = sub.add_parser('pair')
    p.add_argument('a')
    p.add_argument('b')
    p.add_argument('--sheet', default='')
    p = sub.add_parser('times', help='one run: the middle frame of each step')
    p.add_argument('run')
    p = sub.add_parser('parts', help='the graphics card\'s time of each part, one run or two side by side')
    p.add_argument('run', nargs='+')
    p.add_argument('--short', action='store_true', help='of each effect only what is drawn for it, and the whole')
    p = sub.add_parser('cost', help='what the card spent on a frame with each effect, one run or two side by side')
    p.add_argument('run', nargs='+')
    a = ap.parse_args()
    if a.what == 'shoot':
        return shoot(a)
    if a.what in ('parts', 'cost'):
        return parts(a) if a.what == 'parts' else cost(a)
    if a.what == 'times':
        for name, (plain, more) in costs(run_folder(a.run)).items():
            print('%-8s without it %6.2f ms, with it %+6.2f ms' % (name, plain, more))
        return 0
    return pair(a)


if __name__ == '__main__':
    sys.exit(main())
