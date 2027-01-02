"""What the screen of the Isle of Arran shows of its two sides (docs/r2d/sides.md): screen.pack for include/bf/reborn/game/sides_screen.h.

    python -I port/reborn/data/sides/make_screen.py

Everything in it is ours: the two flags are drawn here by numbers, the symbols of guns and vehicles are the outlines of our own models
(local/r2d/factions/work/screen: shapes.py). Without the models at hand the symbols stay as the pack has them. Names: post/<flag> = the cloth at the posts without its folds,
<atlas>/<x>,<y> = a picture that stands there in an atlas of the conquest screen.
"""
import os, sys
import numpy as np
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import pack

GERMAN_FIELD = (188, 146, 74)       # sand yellow; field grey (112, 124, 112) and steel blue (86, 108, 130) were the other two
NAVY, RED, WHITE, BLACK = ((18, 38, 112), (196, 18, 40), (232, 230, 224), (20, 20, 22))


def flag(name, w, h, fine=6, ratio=1.62):
    """The whole flag, 30 units high as the British flag's own law has it."""
    W, H = w * fine, h * fine
    y, x = np.mgrid[0:H, 0:W] + .5
    X, Y = (x / W - .5) * ratio * 30, (y / H - .5) * 30
    o = np.zeros((H, W, 3))
    if name == 'british':
        o[:] = NAVY
        L = ratio * 15
        d = np.hypot(L, 15)
        s1, s2 = (X * 15 - Y * L) / d, (X * 15 + Y * L) / d            # how far from the two diagonals
        o[(abs(s1) < 3) | (abs(s2) < 3)] = WHITE
        o[(abs(s1) < 2) & (X * Y > 0) & np.where(X < 0, s1 < 0, s1 > 0)] = RED      # lies off the middle, the broad white at the pole
        o[(abs(s2) < 2) & (X * Y < 0) & np.where(X < 0, s2 > 0, s2 < 0)] = RED
        o[(abs(X) < 5) | (abs(Y) < 5)] = WHITE
        o[(abs(X) < 3) | (abs(Y) < 3)] = RED
    else:
        o[:] = GERMAN_FIELD
        long, black, edge = 12.6, 3.1, 2.05
        ax, ay = abs(X), abs(Y)
        o[((ax < black + edge) & (ay < long)) | ((ay < black + edge) & (ax < long))] = WHITE
        o[((ax < black) & (ay < long)) | ((ay < black) & (ax < long))] = BLACK
    return o.reshape(h, fine, w, fine, 3).mean((1, 3))


def tiny(name, w, h):
    """The ticket bar's: bars of whole points, or they turn grey."""
    o, cx, cy = flag(name, w, h), w // 2, h // 2
    if name == 'british':
        o[:, cx - 1:cx + 2] = WHITE; o[cy - 1:cy + 2] = WHITE; o[:, cx] = RED; o[cy] = RED
    else:
        o[:] = GERMAN_FIELD
        o[:, cx - 2:cx + 3] = WHITE; o[cy - 2:cy + 3, cx - 4:cx + 5] = WHITE
        o[:, cx - 1:cx + 2] = BLACK; o[cy - 1:cy + 2, cx - 4:cx + 5] = BLACK
    return o


def framed(name, w, h):
    """A flag of the screen as the game draws them: a dark line round it, calm colours, lit from above."""
    o = tiny(name, w - 2, h - 2) if h < 16 else flag(name, w - 2, h - 2)
    grey = o.mean(2, keepdims=True)
    o = (grey + (o - grey) * .8) * np.linspace(1, .74, h - 2)[:, None, None]
    a = np.full((h, w, 4), (9, 9, 5, 255), 'uint8')
    a[1:-1, 1:-1, :3] = o
    return a


def post(name):
    """256 x 256. The model shows u .123 to .877 and v .149 to .851 of it; the rest carries the edge on."""
    u0, u1, v0, v1 = [round(v * 256) for v in (.123, .877, .149, .851)]
    return np.pad(flag(name, u1 - u0, v1 - v0), ((v0, 256 - v1), (u0, 256 - u1), (0, 0)), 'edge')


def symbol(shape, w, h, kind='framed'):
    """An outline of a model as the game draws its symbols: white that gets darker to the ground. `framed`: with a dark line round it,
    `blue`: the seat's own, `dark` and `light`: those of the score board, without a line. Thin parts are made a little broader."""
    from PIL import Image, ImageFilter
    S, room, thin = (8, 3, .15) if kind in ('framed', 'blue') else (8, 2, .3)
    k = min((w - room - 2 * thin) * S / shape.width, (h - room - 2 * thin) * S / shape.height)
    m = shape.resize((max(1, round(shape.width * k)), max(1, round(shape.height * k))), Image.LANCZOS)
    big = Image.new('L', (w * S, h * S))
    big.paste(m, ((w * S - m.width) // 2, (h * S - m.height) // 2))
    wide = lambda by: np.asarray(big.filter(ImageFilter.MaxFilter(2 * round(by * S) + 1)), float).reshape(h, S, w, S).mean((1, 3)) / 255
    inside = wide(thin)
    rows = np.flatnonzero(inside.max(1) > .3)
    at = np.clip((np.arange(h) - rows[0]) / max(1, rows[-1] - rows[0]), 0, 1)[:, None]
    white = (252 - 50 * at) * np.ones((h, w))
    fill = {'framed': np.dstack([white] * 3), 'light': np.dstack([white] * 3), 'dark': np.ones((h, w, 3)) * (9, 9, 4),
            'blue': np.ones((h, w, 3)) * (121, 166, 222)}[kind]
    if kind in ('dark', 'light'): return np.dstack([fill, inside * 255]).round().astype('uint8')
    line = np.maximum(wide(thin + 1) * .95, inside)
    c = (inside / np.maximum(line, .01))[..., None]
    return np.dstack([fill * c + np.array((7, 7, 3)) * (1 - c), line * 255]).round().astype('uint8')


HERE = os.path.dirname(os.path.abspath(__file__))
SHAPES = os.environ.get('BF_SIDES_SHAPES') or os.path.join(HERE, *['..'] * 6, 'local', 'r2d', 'factions', 'work', 'screen', 'shapes')
SYMBOLS = {     # place in the atlas: what it shows, width and height there; then what stood there
    'hud/64,279': ('no4', 64, 15),  # M1 Garand, its picture 30
    'hud/0,297': ('g43', 64, 15),  # Type 5, its picture 32
    'hud/0,247': ('no4t', 64, 17),  # Springfield, its picture 86
    'hud/90,324': ('mp40', 56, 16),  # Type 100, its picture 84
    'hud/246,313': ('p38', 24, 16),  # Nambu pistol, its picture 58
    'hud/109,222': ('knife british', 46, 14),  # US bayonet knife, its picture 70
    'hud/107,366': ('knife german', 56, 11),  # sword, its picture 72
    'hud/81,399': ('mills', 13, 20),  # US grenade, its picture 76
    'hud/270,303': ('stick', 13, 20),  # Type 97 grenade, its picture 78
    'hud/180,124': ('spitfire side', 48, 24),  # Corsair, its picture 40
    'hud/155,224': ('bf109 side', 48, 21),  # Zero, its picture 38
    'hud/109,197': ('panzer4 side', 48, 25),  # Chi-Ha, its picture 52
    'hud/210,314': ('kuebelwagen side', 36, 17),  # Kurogane, its picture 66
    'hud/116,17': ('spitfire top', 58, 48),  # Corsair, seats, its picture 317
    'hud/54,17': ('bf109 top', 62, 48),  # Zero, seats, its picture 315
    'hud/387,66': ('spitfire side', 31, 16, 'blue'),  # Corsair, blue, its picture 517
    'hud/123,377': ('bf109 side', 33, 16, 'blue'),  # Zero, blue, its picture 515
    'hud/267,287': ('panzer4 side', 31, 16, 'blue'),  # Chi-Ha, blue, its picture 511
    'hud/48,399': ('kuebelwagen side', 33, 16, 'blue'),  # Kurogane, blue, its picture 523
    'board/230,46': ('spitfire side', 31, 16, 'dark'),  # Corsair, its picture 313
    'board/175,161': ('spitfire side', 31, 16, 'light'),  # Corsair, its picture 331
    'board/221,69': ('bf109 side', 33, 16, 'dark'),  # Zero, its picture 315
    'board/69,228': ('bf109 side', 33, 16, 'light'),  # Zero, its picture 333
    'board/138,191': ('panzer4 side', 31, 16, 'dark'),  # Chi-Ha, its picture 311
    'board/221,85': ('panzer4 side', 31, 16, 'light'),  # Chi-Ha, its picture 329
    'board/198,115': ('kuebelwagen side', 33, 16, 'dark'),  # Kurogane, its picture 319
    'board/23,236': ('kuebelwagen side', 33, 16, 'light'),  # Kurogane, its picture 337
}


files = {'post/british': post('british'), 'post/german': post('german'),
         'hud/331,90': framed('british', 16, 11), 'hud/313,60': framed('german', 16, 11),
         'board/0,28': framed('british', 44, 28), 'board/0,0': framed('german', 44, 28)}
if __name__ == '__main__':
    made = {k: pack.colours(v) for k, v in files.items()}
    there = pack.read('screen') if os.path.exists(os.path.join(HERE, 'screen.pack')) else {}
    for place, (what, w, h, *kind) in SYMBOLS.items():
        file = os.path.join(SHAPES, what + '.png')
        if os.path.exists(file):
            from PIL import Image
            made[place] = pack.colours(symbol(Image.open(file).convert('L'), w, h, *kind))
        else:
            made[place] = there[place]
    for place in ('0,470', '133,470', '265,470', '393,470', '0,668', '320,0'):      # how the soldiers of the kit choice stand: numbers alone
        file = os.path.join(SHAPES, 'kit %s.bin' % place)
        made['stand/' + place] = open(file, 'rb').read() if os.path.exists(file) else there['stand/' + place]
    pack.write('screen', made)
