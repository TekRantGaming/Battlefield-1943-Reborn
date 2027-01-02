"""The sounds of the two sides on the Isle of Arran (docs/r2d/sides.md): sounds.pack, out of free recordings.

    BF_SOUNDS=<folder> python make_sounds.py

<folder> holds the recordings as they were fetched (each one's maker and licence stand in
port/app/notices/arran_sounds.txt) and, in game/, what the game plays today: nothing of it goes into the pack, it only says how loud,
how long and how dark each sound has to be. Without ffmpeg, numpy and scipy it does not run; the game's build needs none of them.

A reload or a bolt is put together click by click, each at the moment at which that piece of the gun stops in the game's own
movement (kMoves). The game starts sound and movement together, so this is all that keeps them together.
"""
import os, struct, subprocess, sys
import numpy as np
from scipy.ndimage import median_filter, minimum_filter1d, uniform_filter1d
from scipy.signal import butter, istft, lfilter, resample_poly, sosfiltfilt, stft
import pack

ROOT = os.environ.get('BF_SOUNDS', '.')
SR = 48000
LIB = 'dl/ffl/x/Prepared SFX Library/'
W = 'Sound/Beach_SFX/Weapons/'

# ------------------------------------------------------------------------------------------------ reading and measuring
_read = {}


def load(path, start=0., length=None):
    if path not in _read:
        raw = subprocess.run(['ffmpeg', '-v', 'error', '-i', os.path.join(ROOT, path), '-ac', '2', '-ar', str(SR), '-f', 'f32le', '-'], capture_output=True, check=True).stdout
        _read[path] = np.frombuffer(raw, np.float32).reshape(-1, 2).astype(float)
        assert len(_read[path]), path
    x = _read[path][int(start * SR):]
    return (x if length is None else x[:int(length * SR)]).copy()


def loud(x):  # the highest level of any 200 ms, weighted as an ear hears it
    y = lfilter([1.53512485958697, -2.69169618940638, 1.19839281085285], [1, -1.69065929318241, .73248077421585], x, axis=0)
    y = lfilter([1, -2, 1], [1, -1.99004745483398, .99007225036621], y, axis=0)
    p = (y ** 2).sum(1); n = 9600
    if len(p) < n: p = np.pad(p, (0, n - len(p)))
    c = np.cumsum(np.r_[0, p])
    return -.691 + 10 * np.log10((c[n:] - c[:-n]).max() / n + 1e-12)


def level(x, ms=40):
    return np.sqrt(uniform_filter1d((x ** 2).mean(1), int(ms * SR / 1000)) + 1e-12)


def start(x, part=.15):  # the first sample of the bang
    e = np.abs(x).max(1)
    return int(np.argmax(e > part * e.max()))


# ------------------------------------------------------------------------------------------------ shaping
def calm(x, after=.25):  # takes the clicks out of a shot's echo: cases that fall, hands at the gun. Nothing in the game moves there.
    out = []
    for c in x.T:
        _, t, z = stft(c, SR, nperseg=1024, noverlap=768)
        m = np.abs(z); calmed = np.minimum(m, 1.25 * median_filter(m, size=(1, 31)))
        loud_ = (t > after)[None, :] & (m > 1.5 * calmed / 1.25)      # a click keeps its phases even when it is quiet: these get others
        z = np.where(loud_, calmed / 1.25 * np.exp(2j * np.pi * np.random.default_rng(1943).random(m.shape)), z)
        y = istft(z, SR, nperseg=1024, noverlap=768)[1]
        out.append(np.pad(y, (0, max(0, len(c) - len(y))))[:len(c)])
    return np.array(out).T


BANDS = [(20, 70), (70, 150), (150, 350), (350, 800), (800, 1800), (1800, 4000), (4000, 9000), (9000, 16000)]


def colour(x, like, much=.6, most=10):  # bends the tone towards the game's
    def bands(a):
        s = (np.abs(np.fft.rfft(a[:int(1.0 * SR)], axis=0)) ** 2).sum(1); f = np.fft.rfftfreq(min(len(a), SR), 1 / SR)
        b = np.array([10 * np.log10(s[(f >= lo) & (f < hi)].sum() + 1e-12) for lo, hi in BANDS]); return b - b.max()
    d = np.clip((bands(like) - bands(x)) * much, -most, most)
    f = np.fft.rfftfreq(len(x), 1 / SR); mid = [np.sqrt(a * b) for a, b in BANDS]
    g = np.interp(np.log(np.maximum(f, 1)), np.log(mid), d)
    g[f < 25] -= 24
    return np.fft.irfft(np.fft.rfft(x, axis=0) * (10 ** (g / 20))[:, None], len(x), axis=0)


def breathe(x, like, much=.7, most=10):  # the echo dies as slowly as the game's
    n = min(len(x), len(like)); a, b = level(x), level(like)
    a, b = a / a.max(), b / b.max()
    want = np.zeros(len(x)); want[:n] = np.clip(20 * np.log10(b[:n] / a[:n]) * much, -6, most); want[n:] = want[n - 1]
    want[:int(.03 * SR)] = np.minimum(want[:int(.03 * SR)], 0)
    return x * (10 ** (uniform_filter1d(want, 2400) / 20))[:, None]


def limit(x, top):
    pk = np.abs(x).max(1); g = np.minimum(1, top / np.maximum(pk, 1e-9))
    g = uniform_filter1d(minimum_filter1d(g, 97), 97)
    return np.clip(x * g[:, None], -top, top)


def loud_as(x, want, top, drive=True):  # a shot is pressed, as the game's own are; a click is only turned up
    x = x / np.abs(x).max(); g = want - loud(x)
    for _ in range(12):
        y = x * 10 ** (g / 20)
        y = limit(top * np.tanh(y / top) if drive else y, top)
        miss = want - loud(y)
        if abs(miss) < .05 or g > 40: break
        g += miss
    return y


def fit(x, seconds, fade=.25):
    n = int(seconds * SR); x = x[:n].copy(); x = np.pad(x, ((0, n - len(x)), (0, 0)))
    k = min(int(fade * SR), n); x[-k:] *= (np.cos(np.linspace(0, np.pi, k))[:, None] + 1) / 2
    return x


def faster(x, by):  # as a tape that runs faster: shorter and higher
    at = np.arange(0, len(x) - 1, by)
    return np.stack([np.interp(at, np.arange(len(x)), c) for c in x.T], 1)


def speed(x, by): return resample_poly(x, 1000, int(round(1000 * by)), axis=0)


def game(name): return load('game/%s.wav' % name)


# ------------------------------------------------------------------------------------------------ the game's wave file
def wave(x, rate, channels, kind, loop=None):
    x = x[:, :1] if channels == 1 and x.shape[1] == 1 else (x.mean(1, keepdims=True) if channels == 1 else x)
    if loop: a, b = (int(round(k * rate / SR)) for k in loop)
    x = resample_poly(x, rate, SR, axis=0) if rate != SR else x
    s = np.clip(np.round(x * 32767), -32768, 32767).astype('>i2'); n = len(s)

    def part(p):
        raw = p.tobytes(); raw += b'\0' * (-len(raw) % 4)
        q = struct.pack('>4I', 2 << 24 | (channels - 1) << 18 | rate, len(p), 8 + len(raw), len(p)) + raw
        return struct.pack('>I', len(q)) + q + struct.pack('>I', 0)
    head = struct.pack('>f5IHH', rate, 2, channels, n, *((a, b) if loop else (0, 0)), kind, 0)
    if loop and a: return head + part(s[:a]) + part(s[a:b]) + part(s[b:])
    return head + struct.pack('>I', 0) + part(s) + struct.pack('>I', 0)


def seconds(w): return struct.unpack_from('>I', w, 12)[0] / struct.unpack_from('>f', w, 0)[0]


# ------------------------------------------------------------------------------------------------ what is made
made, orders, heard = {}, [], {}


def put(name, like, x, rate, channels, kind, loop=None, want=None, drive=True, trim=-.5):
    """`name`: the game's own wave, or a new one beside it. `like`: today's sound, for its strength."""
    g = game(like)
    y = loud_as(x, (loud(g) if want is None else want) + trim, .97 * np.abs(g).max(), drive)
    made[name] = wave(y, rate, channels, kind, loop); heard[name] = y
    print('%-52s %5.2f s %5d Hz x%d %5d KB  loud %6.1f (%6.1f)' % (name.split('/')[-1], len(y) / SR, rate, channels, len(made[name]) // 1024, loud(y), loud(g)))


def new(name, model): orders.append('new|%s|%s' % (name, model))  # a wave that the game has not: a copy of `model`'s entry
def use(template, was, now): orders.append('use|%s|%s|%s' % (template, was, now))
def quiet(name): made[name] = wave(np.zeros((48, 1)), SR, 1, 3)


def shot(parts, like, seconds_, much=.6):
    """One shot out of layers: (file, from, length, weight). All begin with their bang at 0."""
    n = int(seconds_ * SR); out = np.zeros((n, 2))
    for path, at, length, weight in parts:
        x = load(path, at, length); x = x - x.mean(0); x = x[max(0, start(x) - 24):]
        x = calm(x) / np.abs(x).max() * weight
        x[:12] *= np.linspace(0, 1, 12)[:, None]
        k = min(n, len(x)); x = x[:k]; f = min(k, 4800); x[-f:] *= np.linspace(1, 0, f)[:, None]
        out[:k] += x
    g = game(like)
    return fit(breathe(colour(out, g, much), g), seconds_)


# --- the clicks. Each: file, from, its loudest moment, to.
L1, L2, L3, K1, K2 = 'cand/162153.ogg', 'cand/162154.ogg', 'cand/505203.ogg', 'cand/802673.ogg', 'cand/508747.ogg'
CLICK = {
    'lee up': (L1, .09, .112, .30), 'lee back': (L1, .47, .628, 1.0), 'lee back short': (L1, .585, .628, .95), 'lee forward': (L1, 2.585, 2.685, 3.0), 'lee forward short': (L1, 2.66, 2.685, 3.0),
    'lee down': (L1, 3.285, 3.318, 3.47),
    'mag loose': (L2, .30, .362, .52), 'mag tick': (L2, .095, .112, .27), 'mag in': (L2, 2.59, 2.655, 2.80), 'mag home': (L2, 3.205, 3.245, 3.47),
    'slam': (L3, 16.70, 16.80, 17.15), 'lee open': (L3, 12.99, 13.058, 13.4), 'latch': (L3, 17.425, 17.465, 17.75), 'rattle': (L3, 18.62, 18.71, 18.95),
    'k up': (K1, .195, .27, .42), 'k back': (K1, .485, .60, .82), 'k back short': (K1, .575, .60, .82), 'k forward': (K1, 1.02, 1.237, 1.325), 'k forward short': (K1, 1.165, 1.237, 1.325),
    'k touch': (K1, 1.325, 1.345, 1.455), 'k down': (K1, 1.46, 1.487, 1.68),
    'round 1': (K2, 5.44, 5.485, 5.60), 'round 2': (K2, 5.86, 5.925, 6.05), 'round 3': (K2, 9.05, 9.085, 9.15), 'round 4': (K2, 9.24, 9.27, 9.36), 'round 5': (K2, 9.46, 9.49, 9.60),
    'rounds down': (K2, 8.45, 8.68, 8.80), 'touch': (K2, 2.13, 2.175, 2.26),
}


def best(path, a, hit, b):  # the loudest moment near `hit`, exactly
    x = load(path, a, b - a); e = level(x, 4); k = int((hit - a) * SR); lo = max(0, k - 720)
    return x, lo + int(np.argmax(e[lo:k + 720]))


def moves(seconds_, clicks):
    """clicks: (when it must be heard, which, how loud in dB, faster by). The loudest moment of each falls on its time, less LEAD."""
    out = np.zeros((int(seconds_ * SR), 2))
    for when, which, db, by in clicks:
        x, k = best(*CLICK[which]); x = x - x.mean(0)
        f = min(k // 2 + 1, 240); x[:f] *= np.linspace(0, 1, f)[:, None]; r = min((len(x) - k) * 2 // 3, 4800); x[-r:] *= (np.linspace(1, 0, r) ** 2)[:, None]
        if by != 1: x, k = faster(x, by), int(k / by)
        x = x / np.abs(x).max() * 10 ** (db / 20); at = int((when - LEAD) * SR) - k
        if at < 0: x, at = x[-at:], 0
        x = x[:len(out) - at]; out[at:at + len(x)] += x
    return out


# What the game plays is heard that much after the picture of the same moment (measured in matches, docs/r2d/sides.md): the clicks go ahead by it.
LEAD = .035

# The moments are those of the pieces in the game's movements as the eye has them (docs/r2d/sides.md), in seconds from its start.
MOVES = {
    # both rifles that load themselves in the game: the No. 4 and the Gewehr 43 share the movement
    'rifle': (3.95, [(.035, 'lee back short', -2, 1), (1.55, 'round 2', -9, 1), (1.60, 'touch', -14, 1), (2.23, 'rounds down', -3, 1), (2.255, 'mag in', -9, 1.1), (3.06, 'slam', 0, 1), (3.68, 'touch', -15, 1)]),
    'mp40': (3.6, [(.355, 'lee forward short', -4, 1.1), (.985, 'lee open', -2, .95), (1.875, 'mag loose', -5, 1.05), (2.59, 'mag in', -7, 1), (3.01, 'mag home', 0, 1)]),
    'p38': (3.65, [(.635, 'mag tick', -6, 1.3), (.66, 'mag loose', -9, 1.35), (1.73, 'mag in', -10, 1.3), (1.82, 'mag home', -2, 1.3), (3.09, 'k back', -4, 1.25), (3.35, 'slam', 0, 1.3)]),
    # the bolt of a sniper's rifle: open, back, forward, shut
    'bolt 1': (1.95, [(.76, 'up', -5, 1), (.915, 'back', 0, 1), (1.215, 'forward', -1, 1), (1.45, 'down', -5, 1)]),
    'bolt 2': (1.95, [(.53, 'up', -5, 1), (.645, 'back', 0, 1.1), (1.0, 'touch', -9, 1), (1.20, 'round 2', -9, 1), (1.335, 'forward', -1, 1), (1.49, 'down', -5, 1)]),
    'bolt 3': (1.95, [(.50, 'touch', -8, 1), (.75, 'round 3', -6, 1), (.86, 'up', -5, 1), (1.155, 'back', 0, 1.1), (1.275, 'forward short', -1, 1), (1.47, 'down', -5, 1)]),
    'reload': (5.5, [(.71, 'up', -5, 1), (1.205, 'back', 0, .9), (2.46, 'round 1', -8, 1), (3.05, 'round 2', -8, 1), (3.61, 'round 4', -8, 1), (4.17, 'round 5', -7, 1), (4.965, 'forward', -1, .95), (5.14, 'down', -6, 1)]),
}


def reload(name, like, which, rate=32000, kind=3, hand=None):
    long, clicks = MOVES[which]
    clicks = [(t, c if c in CLICK else hand + ' ' + c, db, by) for t, c, db, by in clicks]
    put(name, like, moves(long, clicks), rate, 1, kind, drive=False, trim=0)


def burst(path, at, length, like, every=.1, shots=12, tail=1.1, far=False):
    """A gun that fires on: one shot, `shots` of them to go round, and how it ends. Each bang on its own place, `every` seconds apart,
    which is how fast the gun fires in the game: so the bangs go with the flashes."""
    x = load(path, at, length); x = x - x.mean(0); e = level(x, 3); d = np.maximum(0, np.diff(np.log(e + 1e-3 * e.max()), prepend=np.log(e[0] + 1e-3 * e.max())))
    d = uniform_filter1d(d, 96); found = []
    while True:
        k = int(np.argmax(d))
        if d[k] < .35 * (found and d0 or d[k]): break
        if not found: d0 = d[k]
        found.append(k); d[max(0, k - 3300):k + 3300] = 0
    found.sort(); gaps = np.diff(found); step = float(np.median(gaps)); by = step / (every * SR)
    print('   ', path.split('/')[-1], len(found), 'shots, one in %.1f ms (%.1f to %.1f)' % (step / 48, gaps.min() / 48, gaps.max() / 48))
    one = [speed(x[max(0, a - 96):a + int(step) + 1400], by) for a in found[1:-1]]  # a little of the next is faded out
    n = int(every * SR); last = speed(x[max(0, found[-1] - 96):], by); total = 2 + 2 * shots; out = np.zeros((n * total + len(last) + SR, 2))
    for k in range(total):
        s = (one[k % len(one)] if k + 1 < total else last).copy(); f = min(len(s), n + 1100) if k + 1 < total else len(s); s = s[:f]
        r = 1000 if k + 1 < total else 4800; s[:48] *= np.linspace(0, 1, 48)[:, None]; s[-r:] *= np.linspace(1, 0, r)[:, None]; out[n * k:n * k + len(s)] += s
    g = game(like); out = colour(out, g, .6)
    a, b = n, n * (1 + shots)                    # the first bang alone, then a whole round of them
    end = out[n * (total - 1) + int(.11 * SR):][:int(tail * SR)]  # only the echo: a bang there would be one too many
    end = fit(calm(end, 0), tail, .6); k = 480                                # the round's end runs into its own beginning
    loop = out[n * (1 + shots):n * (1 + 2 * shots)].copy(); loop[-k:] = loop[-k:] * np.linspace(1, 0, k)[:, None] + out[n * (1 + shots) - k:n * (1 + shots)] * np.linspace(0, 1, k)[:, None]
    return np.vstack([out[:a], loop, end]), (a, b)


def guns():
    m1, t5, sf, ar, na, tm = (W + k for k in ('US M1 Garand/BSFX_We_M1Garand_', 'JP Type 5 Rifle/BSFX_We_Type5Rifle_', 'US 1903 Sniper/BSFX_We_1903Sniper_', 'JP Arisaka Sniper/BSFX_We_ArisakaSniper_',
                                              'JP Nambu Pistol/BSFX_We_NambuPistol_', 'JP Nambu Type 100/BSFX_We_Type100_'))
    own = 'Sound/Beach_SFX/Arran/'
    wave_ = lambda stem, k: '%s0%d_Wave' % (stem, k)

    # the No. 4, and the No. 4 (T), which is the same rifle with a telescope
    lee, b24, b16 = 'cand/450854.ogg', LIB + '1917/B_24P.wav', LIB + '1917/B_16P.wav'
    layers = [(lee, 0, 1.4, 1), (b24, 1.2, 2.2, .5)], [(lee, 0, 1.4, 1), (b24, 6.6, 2.2, .7)], [(b24, 6.6, 2.2, .8), (lee, 0, 1.4, .8)]
    for k, by in ((1, 1), (2, .985), (3, 1.02)):
        like = 'We_M1Garand_1PRifleFire_0%d' % k
        put(wave_(m1 + '1PRifleFire_', k), like, faster(shot(layers[k - 1], like, 1.9), by), 32000, 2, 3)
        like = 'We_M1Garand_3PRifleFire_0%d' % k
        put(wave_(own + 'No4_Distant_', k), like, faster(shot(layers[3 - k], like, 1.3), by), 32000, 1, 2); new(wave_(own + 'No4_Distant_', k), wave_(m1 + '3PRifleFire_', k))
        use(m1 + '1PRifleFire', wave_(m1 + '3PRifleFire_', k), wave_(own + 'No4_Distant_', k))
        use(sf + '1PFire', wave_(sf + '1PFire_', k), wave_(m1 + '1PRifleFire_', k)); use(sf + '1PFire', wave_(sf + '3PFire_', k), wave_(own + 'No4_Distant_', k))
        quiet(wave_(sf + '1PFire_', k)); quiet(wave_(sf + '3PFire_', k))
    for k, at in ((1, .5), (2, 5.85)):
        like = 'We_M1Garand_FarFire_0%d' % k
        put(wave_(own + 'No4_Far_', k), like, shot([(b16, at, 2.8, 1)], like, 1.7, .9), 16000, 1, 2); new(wave_(own + 'No4_Far_', k), wave_(m1 + 'FarFire_', k))
    for k in (1, 2, 3, 4): use(m1 + '1PRifleFire', wave_(m1 + 'FarFire_', k), wave_(own + 'No4_Far_', 2 - k % 2))
    for k in (1, 2, 3): use(sf + '1PFire', wave_(sf + 'FarFire_', k), wave_(own + 'No4_Far_', 2 - k % 2))

    # the Gewehr 43 keeps the shot of the game's own rifle. The clip that rang out of it is none of this gun's.
    for k in (1, 2, 3): quiet(wave_(m1 + '1PPing_', k)); quiet(wave_(t5 + 'Ching_', k))
    reload(m1 + '1PReload_01_Wave', 'We_M1Garand_1PReload_01', 'rifle')

    # the Karabiner 98k. Its far shot takes the place of the Springfield's, which only it has left.
    k98, e25, e18 = 'cand/802675.ogg', LIB + 'Arisaka/E_25P.wav', LIB + 'Arisaka/E_18P.wav'
    for k, by in ((1, 1), (2, .98), (3, 1.02)):
        more = [(k98, 0, 2.05, 1)] + ([(e25, (.42, 3.92)[k - 2], 2.4, .35)] if k > 1 else [])
        like = 'We_ArisakaSniper_1PFire_0%d' % k; put(wave_(ar + '1PFire_', k), like, faster(shot(more, like, 2.1), by), 32000, 2, 3)
        like = 'We_ArisakaSniper_3PFire_0%d' % k; put(wave_(ar + '3PFire_', k), like, faster(shot(more, like, 1.6), by), 32000, 1, 2)
        like = 'We_1903Sniper_FarFire_0%d' % k; put(wave_(sf + 'FarFire_', k), like, faster(shot([(e18, (.28, 4.4, .28)[k - 1], 2.8, 1)], like, 1.1, .9), (1, 1, .96)[k - 1]), 16000, 1, 2)
    for k in (1, 2, 3):
        reload(wave_(sf + 'Bolt_', k), 'We_1903Sniper_Bolt_0%d' % k, 'bolt %d' % k, hand='lee')
        reload(wave_(own + 'K98_Bolt_', k), 'We_1903Sniper_Bolt_0%d' % k, 'bolt %d' % k, hand='k')
        new(wave_(own + 'K98_Bolt_', k), wave_(sf + 'Bolt_', k)); orders.append('copy|%s|%s' % (sf + 'Bolt_0%d' % k, own + 'K98_Bolt_0%d' % k)); use(own + 'K98_Bolt_0%d' % k, wave_(sf + 'Bolt_', k), wave_(own + 'K98_Bolt_', k))
    reload(sf + 'Reload_01_Wave', 'We_1903Sniper_Reload_01', 'reload', hand='lee')
    reload(own + 'K98_Reload_01_Wave', 'We_1903Sniper_Reload_01', 'reload', hand='k')
    new(own + 'K98_Reload_01_Wave', sf + 'Reload_01_Wave'); orders.append('copy|%s|%s' % (sf + 'Reload_01', own + 'K98_Reload_01')); use(own + 'K98_Reload_01', sf + 'Reload_01_Wave', own + 'K98_Reload_01_Wave')
    for was in ('Bolt_01', 'Bolt_02', 'Bolt_03', 'Reload_01'): orders.append('map|animations/weapons/handheld/beach/k98/|%s|%s' % (sf + was, own + 'K98_' + was))

    # the P38
    p38, x39, x31 = 'cand/338045.ogg', LIB + 'Walther PPQ/X_39P.wav', LIB + 'Walther PPQ/X_31P.wav'
    layers = [(p38, 0, 1.9, 1)], [(p38, 0, 1.9, .9), (x39, 1.3, 1.5, .4)], [(p38, 2.1, 1.3, 1)], [(p38, 0, 1.9, 1), (x39, 6.35, 1.5, .4)]
    for k, by in ((1, 1), (2, .985), (3, 1.01), (4, 1.02)):
        like = 'We_NambuPistol_1PFire_0%d' % k; put(wave_(na + '1PFire_', k), like, faster(shot(layers[k - 1], like, 1.6), by), 32000, 2, 3)
        if k < 4: like = 'We_NambuPistol_3PFire_0%d' % k; put(wave_(na + '3PFire_', k), like, faster(shot(layers[4 - k], like, 1.3), by), 32000, 1, 2)
    use(na + 'Fire', na + '3PFire_04_Wave', na + '3PFire_02_Wave'); quiet(na + '3PFire_04_Wave')
    co = W + 'US Colt 1911/BSFX_We_Colt1911_'
    for k, at in ((1, 1.0), (2, 5.15)):
        like = 'We_Colt1911_FarFire_0%d' % k; put(wave_(own + 'P38_Far_', k), like, shot([(x31, at, 2.4, 1)], like, 1.1, .9), 16000, 1, 2); new(wave_(own + 'P38_Far_', k), wave_(co + 'FarFire_', k))
    for k in (1, 2, 3, 4): use(na + 'Fire', wave_(co + 'FarFire_', k), wave_(own + 'P38_Far_', 2 - k % 2))
    reload(na + '1PReload_01_Wave', 'We_NambuPistol_1PReload_01', 'p38', kind=2)

    # the MP40
    mp, g24 = 'cand/338046.ogg', LIB + 'Carl Gustav M45/G_24P.wav'
    x, loop = burst(mp, 0, 2.0, 'We_Type100_1PSMGFire_01'); put(tm + '1PSMGFire_01_Wave', 'We_Type100_1PSMGFire_01', x, 32000, 2, 3, loop)
    x, loop = burst(mp, 2.05, 1.95, 'We_Type100_3PSMGFire_01'); put(tm + '3PSMGFire_01_Wave', 'We_Type100_3PSMGFire_01', x, 32000, 1, 2, loop)
    x, loop = burst(g24, .1, 2.6, 'We_Type100_FarFire_01'); put(tm + 'FarFire_01_Wave', 'We_Type100_FarFire_01', x, 16000, 1, 2, loop)
    reload(tm + '1PReload_01_Wave', 'We_Type100_1PReload_01', 'mp40')


# ------------------------------------------------------------------------------------------------ engines
def even(x, over=1.):  # the same strength from beginning to end
    e = np.sqrt(uniform_filter1d((x ** 2).mean(1), int(over * SR)) + 1e-9)
    return x * (e.mean() / e)[:, None]


def ring(x, seconds_, blend=.6):  # a piece that runs into its own beginning
    n, k = int(seconds_ * SR), int(blend * SR); assert len(x) >= n + k, (len(x) / SR, seconds_, blend)
    out = x[:n].copy(); t = np.linspace(0, np.pi / 2, k)[:, None]
    out[:k] = out[:k] * np.sin(t) + x[n:n + k] * np.cos(t)
    return out


def run(base, seconds_, revs, loudness=None, at=0.):
    """An engine that runs steadily, made to run faster and slower. revs and loudness: (second, how fast or how loud) from point to point."""
    n = int(seconds_ * SR); t = np.arange(n) / SR
    by = np.interp(t, *zip(*revs)); where = (at * SR + np.cumsum(by)) % (len(base) - 1)   # base: a ring
    out = np.stack([np.interp(where, np.arange(len(base)), c) for c in base.T], 1)
    if loudness: out *= np.interp(t, *zip(*loudness))[:, None]
    return out


def engine(name, like, x, rate, channels, kind=3, loop=None, much=.7):
    put(name, like, colour(even(x), game(like), much) if loop is None else colour(x, game(like), much), rate, channels, kind, loop)


def start_idle_stop(name, like, base, idle):
    """Turned by hand power, it catches, runs, and is switched off."""
    first, stays, last = 3.6, 3.6, 3.2
    turn = .30 * idle
    up = run(base, first, [(0, turn), (1.25, turn), (1.45, 1.45 * idle), (2.0, 1.3 * idle), (3.0, idle), (first, idle)], [(0, 0), (.05, .55), (1.25, .6), (1.4, 1.25), (2.0, 1.1), (3.0, 1), (first, 1)])
    t = np.arange(int(1.3 * SR)) / SR; up[:len(t)] *= (.35 + .65 * np.abs(np.sin(np.pi * 5.2 * t)) ** 1.5)[:, None]   # one cylinder after the other
    at = np.trapezoid([turn, turn, 1.45 * idle, 1.3 * idle, idle, idle], [0, 1.25, 1.45, 2.0, 3.0, first])
    on = ring(run(base, stays + .6, [(0, idle), (stays + .6, idle)], at=at), stays)
    down = run(base, last, [(0, idle), (.3, .9 * idle), (last - .4, .18 * idle), (last, .1 * idle)], [(0, 1), (.4, .8), (2.0, .35), (last - .3, .06), (last, 0)], at=at)
    k = 960; w = np.linspace(0, 1, k)[:, None]
    up[-k:] = up[-k:] * (1 - w) + on[-k:] * w                                 # what comes before the ring is the ring's own end
    a, b = len(up), len(up) + len(on); x = np.vstack([up, on, down])
    engine(name, like, x, 16000, 1, loop=(a, b), much=.5)


def planes():
    co, ze = 'Sound/Beach_SFX/Vehicles/Corsair/BSFX_Ve_Corsair_', 'Sound/Beach_SFX/Vehicles/Zero/BSFX_Ve_Zero_'
    # the Spitfire: a Merlin on the ground, a little faster than it was recorded
    merlin = even(load('cand/276597.mp3', 64, 16)); by = 1.18
    engine(co + 'Engine_Loaded_01_Wave', 'Ve_Corsair_Engine_Loaded_01', ring(faster(merlin, by), 6.6), 32000, 1)
    engine(co + 'Engine_Distant_01_Wave', 'Ve_Corsair_Engine_Distant_01', ring(faster(merlin, by), 9.), 16000, 1, much=.9)
    start_idle_stop(co + 'Start_Idle_Stop_01_Wave', 'Ve_Corsair_Start_Idle_Stop_01', ring(merlin, 10), .62)
    # the Messerschmitt: its own engine, idle and with power
    db, slow = even(load('cand/142898.ogg', 53, 14)), even(load('cand/142898.ogg', 8, 10)); by = 1.06
    engine(ze + 'Engine_Loaded_01_Wave', 'Ve_Zero_Engine_Loaded_01', ring(faster(db, by), 6.6), 32000, 1)
    engine(ze + 'Engine_Close_01_Wave', 'Ve_Zero_Engine_Close_01', ring(faster(db, by)[2 * SR:], 5.4), 24000, 1)
    engine(ze + 'Engine_Distant_01_Wave', 'Ve_Zero_Engine_Distant_01', ring(faster(db, by), 9.), 16000, 1, much=.9)
    start_idle_stop(ze + 'Engine_Start_Idle_Stop_01_Wave', 'Ve_Zero_Engine_Start_Idle_Stop_01', ring(slow, 8), 1.)
    # they fly past: loudest some 0.8 s after the beginning, as the game's are. Two passes of each, by turns.
    for stem, recipe, many, passes in ((co, co + 'Engine_Simple_01', 10, [('cand/142901.ogg', 18.0, 6.4, 'Ve_Corsair_Fly_By_01'), ('cand/142901.ogg', 2.9, 6.0, 'Ve_Corsair_Fly_By_03')]),
                                       (ze, ze + 'Engine_Simple_01', 11, [('cand/143558.ogg', 5.2, 6.2, 'Ve_Zero_Fly_By_06'), ('cand/143558.ogg', 5.35, 5.9, 'Ve_Zero_Fly_By_08')])):
        for k, (path, at, length, like) in enumerate(passes, 1):
            x = load(path, at, length); x = calm(x - x.mean(0), 0); f = int(.45 * SR); x[:f] *= (np.sin(np.linspace(0, np.pi / 2, f)) ** 2)[:, None]
            if k == 2 and stem == ze: x = faster(x, .93)                       # the one pass there is, with a little less power
            put(stem + 'Fly_By_0%d_Wave' % k, like, fit(colour(x, game(like), .5), length, 2.2), 24000, 2, 3)
        for k in range(3, many + 1): use(recipe, stem + 'Fly_By_%02d_Wave' % k, stem + 'Fly_By_0%d_Wave' % (2 - k % 2)); quiet(stem + 'Fly_By_%02d_Wave' % k)


def cars():
    """The Kuebelwagen: a Volkswagen engine of the time, as fast at every moment as the game's own sound is there, so that one gear
    still runs into the next. 1 is the speed at which it drives on for long."""
    ku = 'Sound/Beach_SFX/Vehicles/Kurogane/BSFX_Ve_Kurogane_'
    base = ring(even(load('cand/544344.mp3', 2, 18)), 16); idle = .5
    speed_ = lambda *points: [(t, v / idle) for t, v in points]
    plan = {
        'Idle_001': (3.98, [(0, .5), (3.98, .5)]), 'Start_001': (2.38, [(0, .16), (.55, .16), (.75, .75), (1.3, .62), (2.0, .5), (2.38, .5)]), 'Stop_001': (2.81, [(0, .5), (.3, .46), (1.5, .1), (2.81, .08)]),
        'Gear1Acc_001': (2.65, [(0, .95), (1.2, .98 * 1.2), (2.65, 1.66)]), 'Gear2Acc_001': (4.42, [(0, .88), (2.2, 1.42), (4.42, 1.82)]), 'Gear3Acc_001': (11.16, [(0, .97), (5.2, 1.37), (11.16, 1.66)]),
        'Gear4Loop_001': (6.49, [(0, 1), (6.49, 1)]), 'Gear3Dec_001': (1.66, [(0, 1.6), (1.66, .96)]), 'Gear2Dec_001': (1.88, [(0, 1.63), (1.88, .95)]), 'Gear1Dec_001': (2.11, [(0, 1.5), (2.11, .9)]),
        'Dec_001': (3.46, [(0, 1.24), (1.6, .8), (3.46, .55)]), 'Rev_001': (1.50, [(0, .5), (.35, 1.0), (.7, .8), (1.5, .5)]), 'Rev_002': (2.42, [(0, .5), (.6, 1.6), (1.1, 1.2), (2.42, .5)]), 'Rev_003': (2.12, [(0, .5), (.45, 1.4), (.9, 1.1), (2.12, .5)]),
    }
    loops = {'Idle_001', 'Gear4Loop_001'}
    drive = []
    for name, (long, points) in plan.items():
        like = 'Ve_Kurogane_' + name; g = game(like)
        if name in loops: x = ring(run(base, long + .5, speed_(*points[:1], (long + .5, points[1][1]))), long, .5)
        else: x = run(base, long, speed_(*points))
        a, b = level(x, 200), level(g, 200); n = len(x); want = np.interp(np.arange(n) / n, np.arange(len(b)) / len(b), b) / b.max()
        x = x * (want / (a / a.max()))[:, None]                                # as loud at every moment as the game's
        x = colour(x, g, .8, 20); k = 240
        if name not in loops: x[:k] *= np.linspace(0, 1, k)[:, None]; x[-k:] *= np.linspace(1, 0, k)[:, None]
        if name in ('Gear1Acc_001', 'Gear2Acc_001', 'Gear3Acc_001'): drive.append(x / np.sqrt((x ** 2).mean()))
        put(ku + name + '_Wave', like, x, 16000, 1, 3, (0, len(x)) if name == 'Idle_001' else None)
    x = np.vstack(drive); x = ring(np.vstack([x, x[-SR:]]), len(x) / SR, .05)
    put(ku + 'Simple_001_Wave', 'Ve_Kurogane_Simple_001', colour(x, game('Ve_Kurogane_Simple_001'), .8, 20), 16000, 1, 2)


if __name__ == '__main__':
    guns(); planes(); cars()
    files = {('level/' if '/Kurogane/' in k else 'wave/') + k: v for k, v in made.items()}; files['orders'] = '\n'.join(orders).encode('ascii')
    print(sum(map(len, made.values())) / 1e6, 'MB of waves,', len(orders), 'orders')
    out = os.environ.get('BF_SOUNDS_HEAR')   # to look at and to listen to: what was made, as it will be heard
    if out:
        os.makedirs(out, exist_ok=True)
        for k, y in heard.items():
            subprocess.run(['ffmpeg', '-v', 'error', '-y', '-f', 'f32le', '-ar', str(SR), '-ac', '2', '-i', '-', os.path.join(out, k.split('/')[-1] + '.wav')], input=y.astype(np.float32).tobytes(), check=True)
    pack.write('sounds', files)
