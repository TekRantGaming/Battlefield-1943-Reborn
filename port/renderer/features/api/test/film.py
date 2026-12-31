"""Pictures of a test's window one right after the other, and what moves from one to the next.

A picture a second does not show whether a thing moves in every frame or only with the game's 30 steps a second. film()
takes pictures as fast as Windows gives them, some 10 ms apart, half the size and the green of them alone, so that forty
fit in memory. A picture that equals the one before to the last bit is no new frame and is left out.

glow() keeps only how bright each of 16 x 9 parts of the picture is, for as long as one likes. Those are the parts in which
Reborn's setting "Reduce flashing lights" works, and flashes() says how fast they grew brighter.

evenness() looks at the squares of 32 x 32 pixels that change most: in how many of the steps from one picture to the
next does such a square stand still? A thing that moves with the game's steps alone stands still in two of three
pictures 11 ms apart, one that is drawn anew in every frame in none.
"""
import contextlib
import ctypes
import ctypes.wintypes as wt
import time

import numpy as np


class Head(ctypes.Structure):  # BITMAPINFOHEADER
    _fields_ = [('size', wt.DWORD), ('width', wt.LONG), ('height', wt.LONG), ('planes', wt.WORD), ('bits', wt.WORD),
                ('compression', wt.DWORD), ('image', wt.DWORD), ('xppm', wt.LONG), ('yppm', wt.LONG), ('used', wt.DWORD),
                ('important', wt.DWORD)]


@contextlib.contextmanager
def looking(window):
    """A function that brings the window's content into memory and returns it, height x width x 4 (blue, green, red, -). As
    the compositor has it, and as views.grab takes it: nothing is activated and the desktop is not read."""
    user, gdi = ctypes.WinDLL('user32'), ctypes.WinDLL('gdi32')
    for f, res, args in ((user.GetDC, wt.HDC, [wt.HWND]), (gdi.CreateCompatibleDC, wt.HDC, [wt.HDC]),
                         (gdi.CreateDIBSection, wt.HBITMAP, [wt.HDC, ctypes.c_void_p, wt.UINT,
                                                             ctypes.POINTER(ctypes.c_void_p), wt.HANDLE, wt.DWORD]),
                         (gdi.SelectObject, wt.HGDIOBJ, [wt.HDC, wt.HGDIOBJ]), (gdi.DeleteObject, wt.BOOL, [wt.HGDIOBJ]),
                         (gdi.DeleteDC, wt.BOOL, [wt.HDC]), (user.ReleaseDC, ctypes.c_int, [wt.HWND, wt.HDC]),
                         (user.PrintWindow, wt.BOOL, [wt.HWND, wt.HDC, wt.UINT])):
        f.restype, f.argtypes = res, args
    r = wt.RECT()
    user.GetClientRect(window, ctypes.byref(r))
    w, h, screen, bits = r.right, r.bottom, user.GetDC(None), ctypes.c_void_p()
    dc = gdi.CreateCompatibleDC(screen)
    head = Head(ctypes.sizeof(Head), w, -h, 1, 32, 0, 0, 0, 0, 0, 0)
    bitmap = gdi.CreateDIBSection(dc, ctypes.byref(head), 0, ctypes.byref(bits), None, 0)
    old = gdi.SelectObject(dc, bitmap)
    view = np.ctypeslib.as_array((ctypes.c_uint8 * (w * h * 4)).from_address(bits.value)).reshape(h, w, 4)

    def look():
        begin = time.time()
        if not user.PrintWindow(window, dc, 3):
            raise OSError('PrintWindow failed')
        gdi.GdiFlush()
        return (begin + time.time()) / 2, view

    try:
        yield look
    finally:
        gdi.SelectObject(dc, old)
        gdi.DeleteObject(bitmap)
        gdi.DeleteDC(dc)
        user.ReleaseDC(None, screen)


def film(window, count, colour=0):
    """(count pictures: number, height / 2, width / 2; when each was taken, time.time(); every `colour`th one in colour,
    by its number)."""
    pictures, taken, coloured = [], [], {}
    with looking(window) as look:
        for k in range(count):
            when, view = look()
            taken.append(when)
            pictures.append(view[::2, ::2, 1].copy())
            if colour and k % colour == 0:
                coloured[k] = view[::2, ::2, 2::-1].copy()
    return np.stack(pictures), np.array(taken), coloured


LINEAR = ((np.arange(256) / 255) ** 2.2).astype(np.float32)  # as screen_comfort.cpp takes it


def glow(window, stop):
    """(how bright each of 9 x 16 parts is, its mean relative luminance from 0 to 1; when), until stop is set."""
    parts, taken = [], []
    with looking(window) as look:
        while not stop.is_set():
            when, view = look()
            small = view[4::9, 4::9]
            light = LINEAR[small[..., 0]] * 0.0722 + LINEAR[small[..., 1]] * 0.7152 + LINEAR[small[..., 2]] * 0.2126
            h, w = light.shape[0] // 9 * 9, light.shape[1] // 16 * 16
            parts.append(light[:h, :w].reshape(9, h // 9, 16, w // 16).mean(axis=(1, 3)))
            taken.append(when)
    return np.stack(parts), np.array(taken)


# NativeXRenderer's screen_comfort.cpp (D1201): how far a part may jump at once (absolute, a share of what it was, the most
# of that share), and how fast what it was grows (absolute, relative, a second).
LIMITS = {'reduced': (0.03, 0.20, 0.10, 0.60, 2.5), 'minimal': (0.02, 0.10, 0.06, 0.25, 1.2)}


def flashes(parts, taken, level='minimal'):
    """(the most that a part grew brighter within a tenth of a second; how many flashes there were, times at which a part
    grew by a tenth of white or more in that time; the most that a part stood above what the level allows it: next to
    nothing where the level holds, since the picture is dimmed smoothly between the parts' centres)."""
    fastest, last, count = 0.0, -np.inf, 0
    for k in range(1, len(parts)):
        first = np.searchsorted(taken, taken[k] - 0.1)
        grew = float((parts[k] - parts[first:k].min(axis=0)).max()) if first < k else 0.0
        fastest = max(fastest, grew)
        if grew >= 0.1:
            count, last = count + (taken[k] - last > 0.3), taken[k]
    jump, share, most, rise, relative = LIMITS[level]
    was, above = parts[0].copy(), 0.0
    for k in range(1, len(parts)):
        seconds = min(taken[k] - taken[k - 1], 0.1)
        was = np.minimum(parts[k], was + seconds * (rise + relative * was))
        above = max(above, float((parts[k] - was - np.clip(jump + share * was, 0, most)).max()))
    return fastest, count, max(above, 0.0)


def new_frames(pictures, taken):
    keep = [0] + [k for k in range(1, len(pictures)) if (pictures[k] != pictures[k - 1]).any()]
    return pictures[keep], taken[keep]


def squares(pictures, size=16):
    """How far each square of the picture moved from one picture to the next: steps, rows, columns; in levels."""
    n, h, w = len(pictures), pictures.shape[1] // size, pictures.shape[2] // size
    out = np.zeros((n - 1, h, w), np.float32)
    for k in range(n - 1):
        d = np.abs(pictures[k + 1].astype(np.int16) - pictures[k])[:h * size, :w * size]
        out[k] = d.reshape(h, size, w, size).mean(axis=(1, 3))
    return out


def evenness(pictures, box=None, most=0.02):
    """(share of steps in which a square that moves stood still, how far such a square moves in a step, their number):
    over the `most` moving squares of the picture, or of the box x0, y0, x1, y1 in parts of the picture."""
    moved = squares(pictures)
    if box:
        h, w = moved.shape[1:]
        moved = moved[:, int(box[1] * h):int(np.ceil(box[3] * h)), int(box[0] * w):int(np.ceil(box[2] * w))]
    moved = moved.reshape(len(moved), -1)
    mean = moved.mean(axis=0)
    chosen = np.argsort(mean)[-max(4, int(most * mean.size)):]
    still = moved[:, chosen] < 0.25 * mean[chosen]
    return float(still.mean()), float(mean[chosen].mean()), len(chosen)


def slit(pictures, rows=(0.30, 0.38), dark=22):
    """The last column, in percent of the width, that is not dark in these rows: the right edge of a tank's vision slit."""
    h, w = pictures.shape[1:]
    band = pictures[:, int(rows[0] * h):int(rows[1] * h)].mean(axis=1)
    return [100 * (np.nonzero(line > dark)[0].max() + 1) / w if (line > dark).any() else float('nan') for line in band]
