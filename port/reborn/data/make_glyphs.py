"""Our button pictures (port/reborn/data/glyphs) from Xelu's "Free Controllers & Keyboard Prompts".

The pack: by Nicolae (Xelu) Berbece, https://thoseawesomeguys.com/prompts/, Creative Commons Zero (CC0). TekRantGaming,
28 December 2026: every controller and keyboard picture of ours comes from it. They take the place of Reborn's
glyphs/<set> beside the program (port/app/build/program_folder.py), for our menus (launcher_kit.cpp) and for the
game's own hints in a match (hud_glyphs.cpp). glyphs/devices, the drawings of whole controllers, stays Reborn's own.

Every picture is the pack's 100 pixel one, cut to what it draws. A low one (Space, a wide Start) keeps some clear
room above and below, so that it is not blown up beside a square key: the menus size a picture by its height. Grey print on a dark button is made nearly white.

What the pack has not is made here from its own pixels: the slash, the comma and the full stop, WASD, the mouse's side
buttons, and the sticks with the way they are moved (its arrows, white as its lit parts are).

    python -I port/reborn/data/make_glyphs.py <the unpacked pack's folder> [folder to write into]
"""

import os
import sys

from PIL import Image, ImageChops, ImageDraw, ImageFilter

HERE = os.path.dirname(os.path.abspath(__file__))
KEYS = 'Keyboard & Mouse/Dark'
LOW_KEY, LOW_PAD = 72, 72  # the least height: a square key's, and nearly a round button's
LIT = (246, 246, 246)


def pad(folder, prefix, face, start, back, shoulders):
    names = {'a': face[0], 'b': face[1], 'x': face[2], 'y': face[3], 'start': start, 'back': back,
             'lb': shoulders[0], 'rb': shoulders[1], 'lt': shoulders[2], 'rt': shoulders[3],
             'dpad': 'Dpad', 'dpad_up': 'Dpad_Up', 'stick': 'Left_Stick', 'stick_r': 'Right_Stick',
             'stick_click': 'Left_Stick_Click', 'stick_r_click': 'Right_Stick_Click'}
    return folder, {ours: '%s_%s' % (prefix, name) for ours, name in names.items()}


# Whose letters are made clearer: every button that is dark with grey print on it.
DARK = ('XboxSeriesX', 'PS3', 'SteamDeck', 'PS5_L', 'PS5_R', '360_Left_Stick', '360_Right_Stick')
XBOX, SONY = ('LB', 'RB', 'LT', 'RT'), ('L1', 'R1', 'L2', 'R2')
SHAPES = ('Cross', 'Circle', 'Square', 'Triangle')
PADS = {
    'xbox360': pad('Others/Xbox 360', '360', 'ABXY', 'Start_Alt', 'Back_Alt', XBOX),
    'xbox_series': pad('Xbox Series', 'XboxSeriesX', 'ABXY', 'Menu', 'View', XBOX),
    'ps2': pad('Others/PS3', 'PS3', SHAPES, 'Start', 'Select', SONY),  # the PlayStation 3 style; Reborn's name for it
    'ps5': pad('PS5', 'PS5', SHAPES, 'Options', 'Share', SONY),
    'steam_deck': pad('Steam Deck', 'SteamDeck', 'ABXY', 'Menu', 'Inventory', SONY),
}

# Our name of a key, where it is not the pack's. Both the SDK's names and the older ones are asked for.
NAMED = {
    'Control': 'Ctrl', 'Escape': 'Esc', 'Return': 'Enter', 'NumpadEnter': 'Enter_Tall', 'CapsLock': 'Caps_Lock',
    'Delete': 'Del', 'PageUp': 'Page_Up', 'PageDown': 'Page_Down', 'PrintScreen': 'Print_Screen', 'NumLock': 'Num_Lock',
    'Up': 'Arrow_Up', 'Down': 'Arrow_Down', 'Left': 'Arrow_Left', 'Right': 'Arrow_Right', 'NumpadStar': 'Asterisk',
    'NumpadMinus': 'Minus', 'NumpadPlus': 'Plus_Tall', 'Backtick': 'Tilda', 'LBracket': 'Bracket_Left',
    'RBracket': 'Bracket_Right', 'LMB': 'Mouse_Left', 'RMB': 'Mouse_Right', 'MMB': 'Mouse_Middle',
    'Backslash': 'Slash',  # the pack's Slash is drawn as the backslash
}


class Pack:
    def __init__(self, folder):
        self.folder = folder

    def open(self, name):
        path = os.path.join(self.folder, *name.split('/')) + '.png'
        if not os.path.isfile(path):
            sys.exit('not in the pack: ' + name)
        return Image.open(path).convert('RGBA')

    def key(self, name):
        return self.open('%s/%s_Key_Dark' % (KEYS, name))

    def blank(self):
        return self.open('Keyboard & Mouse/Blanks/Blank_Black_Normal')

    def mark(self, name):
        """What is printed on a square key, as a mask."""
        return ImageChops.difference(self.key(name).convert('L'), self.blank().convert('L')).point(
            lambda v: 0 if v < 8 else min(255, v * 2))


def cut(im, low=0):
    """To what it draws, with clear room above and below up to the least height."""
    im = im.crop(im.getchannel('A').point(lambda a: 255 if a > 8 else 0).getbbox())
    if im.height < low:
        room = Image.new('RGBA', (im.width, low), (0, 0, 0, 0))
        room.paste(im, (0, (low - im.height) // 2))
        im = room
    return im


def printed(pack, mask):
    """A square key with this mask printed on it, in the colour of the pack's letters."""
    key = pack.blank()
    ink = pack.key('I').getpixel((50, 50))
    key.paste(Image.new('RGBA', key.size, ink), (0, 0), mask)
    return key


def part(mask, top, bottom):
    out = Image.new('L', mask.size, 0)
    out.paste(mask.crop((0, top, mask.width, bottom)), (0, top))
    return out


def slash(pack):
    return printed(pack, pack.mark('Slash').transpose(Image.FLIP_LEFT_RIGHT))


def dots(pack):
    """The full stop and the comma: the upper and the lower half of the semicolon, both where its lower half is."""
    mask = pack.mark('Semicolon').point(lambda v: v if v > 60 else 0)
    x0, y0, x1, y1 = mask.getbbox()
    rows = [mask.crop((x0, y, x1, y + 1)).getextrema()[1] > 60 for y in range(y0, y1)]
    gap = y0 + rows.index(False)
    lower = gap + rows[gap - y0:].index(True)
    return printed(pack, ImageChops.offset(part(mask, y0, gap), 0, lower - y0)), printed(pack, part(mask, lower, y1))


def wasd(pack):
    keys = [cut(pack.key(c)) for c in 'WASD']
    w, h = keys[0].size
    out = Image.new('RGBA', (3 * w, 2 * h), (0, 0, 0, 0))
    for im, at in zip(keys, ((w, 0), (0, h), (w, h), (2 * w, h))):
        out.alpha_composite(im, at)
    return out.resize((out.width * 3 // 5, out.height * 3 // 5), Image.LANCZOS)


def side_button(pack, number, middle):
    """The mouse with a side button lit and its number on it."""
    mouse = pack.key('Mouse_Simple')
    edge = next(x for x in range(mouse.width) if mouse.getpixel((x, middle))[3] > 128)
    big = Image.new('L', (mouse.width * 4, mouse.height * 4), 0)
    ImageDraw.Draw(big).rounded_rectangle([4 * v for v in (edge + 3, middle - 9, edge + 11, middle + 9)], 16, fill=255)
    mouse.paste(LIT + (255,), (0, 0), big.resize(mouse.size, Image.LANCZOS))
    mark = pack.mark(str(number))
    mark = mark.crop(mark.getbbox())
    mouse.paste(LIT + (255,), (51 - mark.width // 2, 72 - mark.height // 2), mark)
    return mouse


def moved(pack, stick, sides):
    """A stick with the pack's arrows at these sides of it."""
    arrow = pack.open('Others/Arrows/Directional_Arrow_Straight')  # to the right, red with a dark edge
    red, green, _, alpha = arrow.split()
    grey = red.point(lambda v: min(255, int(v * 1.12)))
    arrow = cut(Image.merge('RGBA', (grey, grey, grey, alpha)))
    arrow = arrow.crop((arrow.width - 36, 0, arrow.width, arrow.height)).resize((30, 34), Image.LANCZOS)  # its head
    stick = cut(stick)
    room = 12
    size = (stick.width + 2 * room, stick.height + 2 * room)
    out = Image.new('RGBA', size, (0, 0, 0, 0))
    out.alpha_composite(stick, (room, room))
    for side in sides:
        im = arrow.rotate({'right': 0, 'up': 90, 'left': 180, 'down': 270}[side], expand=True)
        out.alpha_composite(im, {'right': (size[0] - im.width, (size[1] - im.height) // 2),
                                 'left': (0, (size[1] - im.height) // 2),
                                 'up': ((size[0] - im.width) // 2, 0),
                                 'down': ((size[0] - im.width) // 2, size[1] - im.height)}[side])
    return cut(out)


def clearer(im):
    """The letters of a dark button, which the pack prints in a middle grey, nearly white: on our dark strips and as
    small as they are there, they were not to be read. The button itself (up to 108) stays as it is."""
    def tone(v):
        return v if v <= 110 else min(240, 110 + (v - 110) * 4)
    r, g, b, a = im.split()
    grey = ImageChops.lighter(ImageChops.lighter(ImageChops.difference(r, g), ImageChops.difference(g, b)),
                              ImageChops.difference(r, b)).point(lambda v: 255 if v < 12 else 0)
    done = Image.merge('RGBA', (r.point(tone), g.point(tone), b.point(tone), a))
    return Image.composite(done, im, grey)


def narrower(im, by):
    """A long key with this much of its empty ends left out: its word is drawn that much larger in the same room."""
    left, right = 14, im.width - 14 - by
    out = Image.new('RGBA', (im.width - 2 * by, im.height), (0, 0, 0, 0))
    out.paste(im.crop((0, 0, left, im.height)), (0, 0))
    out.paste(im.crop((left + by, 0, right, im.height)), (left, 0))
    out.paste(im.crop((right + by, 0, im.width, im.height)), (right - by, 0))
    return out


def one_arm(im):
    """The PlayStation 5's direction pad: its three other arms darker. The pack's lit arm is hardly paler than they are,
    and as small as a hint in the match is, it did not say which way to press."""
    dark = Image.merge('RGBA', [band.point(lambda v: int(v * 0.45)) for band in im.split()[:3]] + [im.getchannel('A')])
    x, y = im.width / 2, im.height / 2
    arm = Image.new('L', im.size, 0)
    ImageDraw.Draw(arm).polygon([(0, 0), (im.width, 0), (x + 1, y), (x - 1, y)], fill=255)
    return Image.composite(im, dark, arm)


def word_in_white(im):
    """The PlayStation 3's Start and Select: their words are black, which is lost on our dark strips."""
    im = cut(im)
    clear = [im.getchannel('A').crop((0, y, im.width, y + 1)).getextrema()[1] < 40 for y in range(im.height)]
    top = max(y for y in range(im.height) if clear[y])
    word = im.crop((0, top, im.width, im.height)).getchannel('A')
    out = Image.new('RGBA', (im.width + 4, im.height + 2), (0, 0, 0, 0))
    out.alpha_composite(im.crop((0, 0, im.width, top)), (2, 0))
    ink = Image.new('L', out.size, 0)
    ink.paste(word, (2, top))
    out.paste((28, 28, 28, 255), (0, 0), ink.filter(ImageFilter.MaxFilter(5)).filter(ImageFilter.GaussianBlur(0.6)))
    out.paste(LIT + (255,), (0, 0), ink)
    return out


def bled(im):
    """The colour of the edge carried on into the clear pixels: drawn at another size, no pale line shows round it."""
    colour, alpha = im.convert('RGB'), im.getchannel('A')
    solid = alpha.point(lambda a: 255 if a > 100 else 0)
    base = Image.composite(colour, Image.new('RGB', im.size, 0), solid)
    weight = solid
    out = base
    for _ in range(3):
        blur, spread = base.filter(ImageFilter.BoxBlur(2)), weight.filter(ImageFilter.BoxBlur(2))
        scaled = Image.merge('RGB', [Image.frombytes('L', im.size, bytes(
            min(255, c * 255 // w) if w else 0 for c, w in zip(band.tobytes(), spread.tobytes()))) for band in blur.split()])
        base = Image.composite(base, scaled, weight)
        weight = spread.point(lambda w: 255 if w else 0)
        out = base
    out = out.convert('RGBA')
    out.putalpha(alpha)
    return out


def main():
    if len(sys.argv) not in (2, 3):
        sys.exit(__doc__)
    pack = Pack(sys.argv[1])
    target = sys.argv[2] if len(sys.argv) == 3 else os.path.join(HERE, 'glyphs')
    pictures = {}
    for name, (folder, names) in PADS.items():
        for ours, theirs in names.items():
            im = pack.open(folder + '/' + theirs)
            if name == 'ps2' and ours in ('start', 'back'):
                im = word_in_white(im)
            if theirs.startswith(DARK) and ours not in ('dpad', 'dpad_up'):
                im = clearer(im)
            if name == 'ps5' and ours == 'dpad_up':
                im = one_arm(im)
            pictures[name, ours] = cut(im, 0 if ours in ('lb', 'rb') else LOW_PAD)
            if ours in ('stick', 'stick_r'):
                pictures[name, ours + '_lr'] = moved(pack, im, ('left', 'right'))
                pictures[name, ours + '_ud'] = moved(pack, im, ('up', 'down'))
                pictures[name, ours + '_move'] = moved(pack, im, ('left', 'right', 'up', 'down'))
    keys = {name[:-len('_Key_Dark.png')]: None for name in os.listdir(os.path.join(pack.folder, *KEYS.split('/')))}
    for name in keys:
        keys[name] = pack.key(name)
    keys.update({ours: pack.key(theirs) for ours, theirs in NAMED.items()})
    keys.update({'Numpad%d' % i: pack.key(str(i)) for i in range(10)})
    keys['Slash'] = keys['NumpadSlash'] = slash(pack)
    keys['Period'], keys['Comma'] = dots(pack)
    keys['MB4'], keys['MB5'] = side_button(pack, 4, 56), side_button(pack, 5, 36)
    keys['WASD'] = wasd(pack)
    keys['Space'] = narrower(cut(keys['Space']), 4)
    for name, im in keys.items():
        pictures['keyboard', name] = cut(clearer(im), LOW_KEY)
    for (folder, name), im in pictures.items():
        os.makedirs(os.path.join(target, folder), exist_ok=True)
        bled(im).save(os.path.join(target, folder, name + '.png'), optimize=True)
    print('%d pictures written' % len(pictures))


if __name__ == '__main__':
    main()
