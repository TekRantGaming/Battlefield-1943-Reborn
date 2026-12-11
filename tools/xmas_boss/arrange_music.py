"""The Christmas boss mode's music (docs/CHRISTMAS-BOSS.md): TekRantGaming's track arranged into the cues the event
server streams (server/xmas_boss.py), so it lasts the whole fight however long that is. The track itself never goes
in git or a package: only the event server has the .bfmusic files.

    python -I tools/xmas_boss/arrange_music.py <track.mp3> <out folder>

It writes xmas_boss_fight.bfmusic, xmas_boss_win.bfmusic, xmas_boss_lose.bfmusic, xmas_boss_music.json (the cue
points, in seconds of the fight file) and xmas_boss_preview.wav (the fight as ten minutes would hear it: the rise, the
loop, the rage).

The track (3:09; 9 Dec 2026, by its loudness and its chroma's self-similarity): a slow bass-only opening to 0:26, the
first full section to 0:47.5, a dark break to 1:08, a build, the most intense section 1:38.5 to 2:00, a second break
to 2:18.5, an intense run to 2:58, the final hit. The sections repeat every 39.5 to 40 s. Seamless joins found:
0:43.5 into 1:56.1 (the same place in the phrase), 2:28.0 back to 1:48.7 (one phrase later), and 2:58 back to 2:41.
The fight file:
  rise   0:00-0:43.5, then 1:56.1-2:28.0       (the tree rises in the slow opening, roars at the hit at 0:26)
  loop   1:48.7-2:28.0, its end joined to its start (the intense section, the break, the run's start: 39.3 s)
  rage   2:18.5-2:58.0, entered from the loop at its 2:18.5; loops 2:41-2:58 (the most intense run, 17 s)
Win: 2:58 to the end (the final hit). Lose: the dark break 0:48-1:08, fading out.
"""
import argparse
import json
import os
import struct
import subprocess
import sys
import tempfile

import numpy as np

RATE, FRAME = 48000, 1152
XF = 0.35  # seconds of each join's crossfade


def load(path):
    raw = subprocess.run(['ffmpeg', '-hide_banner', '-loglevel', 'error', '-i', path, '-f', 'f32le', '-ac', '2', '-ar',
                          str(RATE), '-'], capture_output=True, check=True).stdout
    return np.frombuffer(raw, np.float32).reshape(-1, 2).copy()


def seg(x, a, b):
    return x[int(round(a * RATE)):int(round(b * RATE))].copy()


def join(a, b, xf=XF):
    """a then b, the last xf seconds of a crossfaded (equal power) into b's first xf seconds."""
    n = int(xf * RATE)
    t = np.linspace(0, 1, n, dtype=np.float32)[:, None]
    mid = a[-n:] * np.cos(t * np.pi / 2) + b[:n] * np.sin(t * np.pi / 2)
    return np.concatenate([a[:-n], mid, b[n:]])


def loop_tail(x, body_a, body_b, xf=XF):
    """The loop body source[a:b], its last xf seconds crossfaded into what comes just before a, so its end runs on
    into its own start."""
    body = seg(x, body_a, body_b)
    lead = seg(x, body_a - xf, body_a)
    n = len(lead)
    t = np.linspace(0, 1, n, dtype=np.float32)[:, None]
    body[-n:] = body[-n:] * np.cos(t * np.pi / 2) + lead * np.sin(t * np.pi / 2)
    return body


def pad_to_frame(x):
    """Silence-free: trims to a whole number of frames (24 ms) so each section starts on a frame."""
    n = len(x) // FRAME * FRAME
    return x[:n]


def encode(wav, out, encoder):
    subprocess.run([sys.executable, '-I', encoder, wav, out], check=True)


def write_wav(path, x):
    pcm = (np.clip(x, -1, 1) * 32767).astype('<i2')
    subprocess.run(['ffmpeg', '-hide_banner', '-loglevel', 'error', '-y', '-f', 's16le', '-ar', str(RATE), '-ac', '2',
                    '-i', '-', path], input=pcm.tobytes(), check=True)


def set_gain(path, gain):
    with open(path, 'r+b') as f:
        f.seek(8 + 16)
        f.write(struct.pack('>f', gain))


def gain_of(path):
    with open(path, 'rb') as f:
        data = f.read(28)
    return struct.unpack_from('>f', data, 24)[0]


def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n\n')[0])
    ap.add_argument('track')
    ap.add_argument('out')
    a = ap.parse_args()
    os.makedirs(a.out, exist_ok=True)
    encoder = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'community_night', 'encode_music.py')
    x = load(a.track)
    # The rise: the opening and first section, then (the same place in the phrase) into the intense section.
    rise = pad_to_frame(join(seg(x, 0.0, 43.5), seg(x, 116.1, 148.0)))
    # The loop: 1:48.7 to 2:28.0, its end running into its start (2:28.0 is 1:48.7 a phrase on).
    loop_a, loop_b = 108.7, 148.0
    loop = loop_tail(x, loop_a, loop_b)
    # The rage branch: the loop's 2:18.5 (on a frame), where the rage section starts with the same audio.
    branch_src = loop_a + round((138.5 - loop_a) * RATE / FRAME) * FRAME / RATE
    loop = pad_to_frame(loop)
    # The rage: from the branch to 2:58, its last 17 s (2:41 on) looping.
    rage_lead = seg(x, branch_src, 161.0)
    rage_loop = loop_tail(x, 161.0, 178.0)
    lead_n = len(rage_lead) // FRAME * FRAME
    rage = np.concatenate([rage_lead[:lead_n], rage_loop])
    rage = pad_to_frame(rage)
    fight = np.concatenate([rise, loop, rage])
    sec = lambda n: n / RATE  # noqa: E731
    cues = {
        'rise': [0.0, sec(len(rise))],
        'loop': [sec(len(rise)), sec(len(rise) + len(loop))],
        'rage_branch': sec(len(rise)) + (branch_src - loop_a),
        'rage': [sec(len(rise) + len(loop)), sec(len(fight))],
        'rage_loop_start': sec(len(rise) + len(loop) + lead_n),
        'roar_at': 26.0,
        'frame_seconds': FRAME / RATE,
    }
    win = seg(x, 178.0, len(x) / RATE)
    lose = seg(x, 48.0, 68.0)
    fade = np.linspace(1, 0, len(lose), dtype=np.float32)[:, None] ** 1.5
    lose = lose * fade
    with tempfile.TemporaryDirectory() as tmp:
        for name, audio in (('fight', fight), ('win', win), ('lose', lose)):
            wav = os.path.join(tmp, name + '.wav')
            write_wav(wav, audio)
            encode(wav, os.path.join(a.out, 'xmas_boss_%s.bfmusic' % name), encoder)
    # One level for all three: the fight's.
    g = gain_of(os.path.join(a.out, 'xmas_boss_fight.bfmusic'))
    for name in ('win', 'lose'):
        set_gain(os.path.join(a.out, 'xmas_boss_%s.bfmusic' % name), g)
    cues['gain'] = g
    with open(os.path.join(a.out, 'xmas_boss_music.json'), 'w', encoding='utf-8') as f:
        json.dump(cues, f, indent=1)
    # A preview of ten minutes of fight: the rise, the loop until about 6:00, into the rage at its branch, the rage's
    # loop after (as the host plays it).
    branch_n = int(round((branch_src - loop_a) * RATE))
    out, t = [rise], len(rise)
    while t + len(loop) < 360 * RATE:
        out.append(loop)
        t += len(loop)
    out += [loop[:branch_n], rage]
    t += branch_n + len(rage)
    while t < 600 * RATE:
        out.append(rage[lead_n:])
        t += len(rage) - lead_n
    write_wav(os.path.join(a.out, 'xmas_boss_preview.wav'), np.concatenate(out))
    print(json.dumps(cues, indent=1))


if __name__ == '__main__':
    main()
