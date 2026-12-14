"""The Christmas event's sound effects: cut, level and encode the downloaded recordings.

Every sound the event plays used to be made in code from sines and noise. These are real recordings instead, all CC0
(Freesound, each file's own licence page checked when it was downloaded; ThatZaliaSGuy's CC0 weather recordings for
the thunder and the storm's wind). The game reads `bf/data/christmas/sounds/<name>.mp3` (bf/src/xmas_sfx.cpp) and
falls back to its own made sound when a file is missing.

    python -I tools/xmas_sounds.py <download root> [<game data folder>]

<download root> holds one folder per Freesound sound, `<id>/sound.mp3` and `<id>/info.json` (the high quality
preview and its page's facts, as the download step wrote them). The weather recordings come from
`bf/data/sounds/weather`. Writes `<name>.mp3` (mono, 48 kHz, 80 kbit/s) and `NOTICE.md` into
`bf/data/christmas/sounds`. Needs ffmpeg (with libmp3lame) on PATH and numpy.
"""

import json
import os
import subprocess
import sys
import urllib.parse

import numpy as np

RATE = 48000
HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(HERE)
OUT = os.path.join(REPO, "bf", "data", "christmas", "sounds")
WEATHER = os.path.join(REPO, "bf", "data", "sounds", "weather")

# name: (what it is for, [layers]); a layer: (source, start s, end s, pitch, gain, delay s)
#   source: a Freesound id, or "w:<file>" for one of the weather recordings.
#   pitch: < 1 lower and slower (a bigger thing), > 1 higher.
# Options after the layers: fade in / out (s), "loop" (the end crossfaded into the start), "lowpass" (Hz).
RECIPES = {
    # ---- Shared by the modes and the event's sounds
    "sleigh_bells": ("Santa's sleigh bells: a second of jingling", [(235465, 0.10, 1.45, 1.0, 1.0, 0.0)],
                     {"fade_out": 0.25}),
    "bells_shake": ("one shake of sleigh bells (the carols' beat, the raid's bells)", [(369506, 0.0, 0.62, 1.0, 1.0, 0.0)],
                    {"fade_out": 0.12}),
    "ho_ho_ho": ("Santa's \"Ho, ho, ho!\"", [(325180, 8.62, 10.02, 0.92, 1.0, 0.0)], {"fade_out": 0.15}),
    "ho_ho_ho_merry": ("Santa's \"Ho, ho, ho! Merry Christmas!\" (the air raid's)",
                       [(325180, 8.62, 12.0, 0.92, 1.0, 0.0)], {"fade_out": 0.2}),
    "chime": ("a bright chime: points scored, a present delivered", [(348924, 0.0, 1.6, 1.0, 1.0, 0.0)],
              {"fade_out": 0.5}),
    "chime_golden": ("a little glockenspiel run: a golden gift or present", [(456965, 0.05, 1.6, 1.0, 1.0, 0.0)],
                     {"fade_out": 0.4}),
    "bell": ("a hand bell: the banners", [(448497, 0.0, 2.6, 1.0, 1.0, 0.0)], {"fade_out": 0.8}),
    "tick": ("a clock's tick: the last ten seconds", [(188033, 0.11, 0.34, 1.0, 1.0, 0.0)], {"fade_out": 0.05}),
    "fanfare": ("a short brass call: a match's start and end", [(397355, 0.0, 1.62, 1.0, 1.0, 0.0)],
                {"fade_out": 0.3}),
    "boom": ("a big explosion: a depot destroyed, a bomb", [(482993, 0.0, 2.4, 1.0, 1.0, 0.0)], {"fade_out": 0.6}),
    # ---- Santa's Air Raid
    "pop": ("a balloon's pop: a gift shot", [(82121, 0.0, 0.42, 1.0, 1.0, 0.0)], {"fade_out": 0.08}),
    "cracker": ("a Christmas cracker's snap and crackle", [(458398, 0.0, 0.34, 1.0, 1.0, 0.0),
                                                            (140711, 0.10, 1.0, 1.0, 0.55, 0.07)],
                {"fade_out": 0.2}),
    # ---- Present Run
    "rustle": ("wrapping paper rustled: a present picked up", [(344433, 15.25, 16.3, 1.0, 1.0, 0.0)],
               {"fade_in": 0.02, "fade_out": 0.15}),
    "pluck": ("a plucked note: a steal, an intercept", [(578807, 0.0, 1.0, 1.0, 1.0, 0.0)], {"fade_out": 0.3}),
    "puff": ("a puff of soot: Krampus's coal", [(208111, 0.15, 0.85, 1.0, 1.0, 0.0)], {"fade_out": 0.15}),
    "krampus_laugh": ("Krampus's growling laugh", [(221520, 0.62, 3.62, 0.94, 1.0, 0.0)], {"fade_out": 0.3}),
    # ---- The Tree That Ate Christmas
    "tree_roar": ("the giant tree's roar", [(398908, 1.45, 4.35, 0.8, 1.0, 0.0), (85568, 0.02, 1.5, 0.7, 0.45, 0.25)],
                  {"fade_out": 0.6}),
    "tree_groan": ("the tree's wooden groan", [(95262, 3.0, 5.6, 0.75, 1.0, 0.0)], {"fade_in": 0.2, "fade_out": 0.5}),
    "tree_laugh": ("the tree's deep laugh", [(401332, 0.22, 3.6, 0.8, 1.0, 0.0)], {"fade_out": 0.4}),
    "giant_boom": ("a far, giant explosion: the tree's slam, its fall", [(156500, 0.0, 3.4, 1.0, 1.0, 0.0)],
                   {"fade_out": 0.9}),
    "splash": ("a big splash", [(442773, 0.0, 2.15, 1.0, 1.0, 0.0)], {"fade_out": 0.4}),
    "whoosh": ("a thrown thing's whoosh", [(683096, 0.22, 1.38, 1.0, 1.0, 0.0)], {"fade_in": 0.02, "fade_out": 0.2}),
    "wrench": ("a wrench's clink: a wrench earned", [(244985, 0.0, 0.3, 1.25, 1.0, 0.0)], {"fade_out": 0.08}),
    "thunder": ("far thunder", [("w:Thunder_distant.mp3", 0.0, 6.0, 1.0, 1.0, 0.0)], {"fade_in": 0.1, "fade_out": 1.5}),
    "thunder_crack": ("a lightning bolt's crack and thunder", [("w:Lightning_strike-close.mp3", 0.0, 3.5, 1.0, 1.0, 0.0)],
                      {"fade_out": 1.0}),
    "wave_rush": ("a giant wave's rush", [(531015, 9.6, 15.6, 1.0, 1.0, 0.0)], {"fade_in": 0.4, "fade_out": 0.8}),
    "wave_crash": ("a giant wave crashing on a hull", [(531015, 15.2, 18.4, 1.0, 1.0, 0.0),
                                                       (442773, 0.0, 2.15, 0.8, 0.8, 0.0)],
                   {"fade_out": 0.8}),
    "bat_screech": ("a bauble bat's screech", [(788212, 0.15, 1.6, 1.15, 1.0, 0.0)], {"fade_out": 0.2}),
    "cackle": ("a gingerbread man's cackle", [(202096, 0.35, 1.85, 1.2, 1.0, 0.0)], {"fade_out": 0.2}),
    "choir": ("the dark angels' choir", [(434700, 10.0, 14.0, 1.0, 1.0, 0.0)], {"fade_in": 0.4, "fade_out": 1.0}),
    "shatter": ("glass shattering: a bauble shot", [(233607, 0.1, 0.9, 1.0, 1.0, 0.0)], {"fade_out": 0.15}),
    "crumble": ("biscuit crumbling: a gingerbread man shot", [(362024, 0.22, 1.2, 1.0, 1.0, 0.0)],
               {"fade_out": 0.15}),
    "gong": ("a gong: a stage changes", [(121800, 0.1, 6.0, 1.0, 1.0, 0.0)], {"fade_out": 1.5}),
    "rumble": ("the deep rumble of the tree rising", [(203281, 2.0, 16.0, 1.0, 1.0, 0.0)],
               {"fade_in": 2.0, "fade_out": 3.0}),
    "buzz": ("an electric buzz: lightning marked on a deck", [(341612, 0.0, 2.2, 1.0, 1.0, 0.0)],
             {"fade_in": 0.05, "fade_out": 0.4}),
    "fuse": ("a lit fuse's hiss", [(45650, 0.5, 3.0, 1.0, 1.0, 0.0)], {"fade_in": 0.05, "fade_out": 0.3}),
    "clank": ("the crews' hammers: a carrier patched", [(244985, 0.0, 1.64, 1.0, 1.0, 0.0)], {"fade_out": 0.1}),
    "ice_volley": ("ice shards breaking off: a volley", [(264420, 10.6, 11.9, 1.0, 1.0, 0.0),
                                                         (683096, 0.22, 1.38, 0.8, 0.5, 0.0)],
                   {"fade_out": 0.3}),
    "storm_wind": ("the storm's wind (a loop)", [("w:Wind_hurricane.mp3", 4.0, 18.0, 1.0, 1.0, 0.0)], {"loop": 2.0}),
    "drips": ("water dripping off the tree (a loop)", [(177958, 41.0, 57.0, 1.0, 1.0, 0.0)], {"loop": 1.0}),
    "knock": ("the hit marker: a hit on the bark", [(629987, 0.10, 0.31, 1.0, 1.0, 0.0)], {"fade_out": 0.05}),
    "knock_high": ("the hit marker: a hit on the face", [(629987, 0.10, 0.31, 1.6, 1.0, 0.0)], {"fade_out": 0.04}),
    "knock_dull": ("the hit marker: a hit on the hardened shell",
                   [(629987, 0.10, 0.31, 0.62, 1.0, 0.0)], {"fade_out": 0.06, "lowpass": 1600}),
}


def decode(path):
    raw = subprocess.run(["ffmpeg", "-v", "error", "-i", path, "-ac", "1", "-ar", str(RATE), "-f", "f32le", "-"],
                         capture_output=True, check=True).stdout
    return np.frombuffer(raw, dtype=np.float32).astype(np.float64)


def pitch(x, k):
    """Played k times as fast (lower and longer under 1), as a tape would."""
    if abs(k - 1.0) < 1e-6:
        return x
    n = int(len(x) / k)
    return np.interp(np.arange(n) * k, np.arange(len(x)), x)


def lowpass(x, hz):
    a = 1.0 - np.exp(-2.0 * np.pi * hz / RATE)
    y = np.empty_like(x)
    acc = 0.0
    for i, v in enumerate(x):
        acc += a * (v - acc)
        y[i] = acc
    return y


def build(name, layers, opt, root, cache):
    out = np.zeros(0)
    for src, a, b, k, gain, delay in layers:
        if src not in cache:
            path = os.path.join(WEATHER, src[2:]) if isinstance(src, str) else os.path.join(root, str(src), "sound.mp3")
            cache[src] = decode(path)
        x = cache[src][int(a * RATE):int(b * RATE)]
        x = pitch(x, k) * gain
        x = np.concatenate([np.zeros(int(delay * RATE)), x])
        if len(x) > len(out):
            out = np.concatenate([out, np.zeros(len(x) - len(out))])
        out[:len(x)] += x
    out -= out.mean()
    if "lowpass" in opt:
        out = lowpass(out, opt["lowpass"])
    if "loop" in opt:  # the end crossfaded into the start, so it repeats without a seam
        c = int(opt["loop"] * RATE)
        ramp = np.linspace(0.0, 1.0, c)
        head = out[:c].copy()
        out = out[c:].copy()
        out[-c:] = out[-c:] * (1.0 - ramp) + head * ramp
    else:
        fi = int(opt.get("fade_in", 0.005) * RATE)
        fo = int(opt.get("fade_out", 0.05) * RATE)
        out[:fi] *= np.linspace(0.0, 1.0, fi)
        out[-fo:] *= np.linspace(1.0, 0.0, fo) ** 2
    # Level: the peak at -1 dBFS, and the loudest 300 ms no louder than -11 dBFS RMS (a dense recording no louder
    # than the sparse sound it replaces; the game scales each to its old sound's peak).
    out *= 0.89 / max(np.abs(out).max(), 1e-9)
    w = int(0.3 * RATE)
    if len(out) > w:
        sq = np.convolve(out ** 2, np.ones(w) / w, mode="valid")
        loud = np.sqrt(sq.max())
        limit = 10 ** (-11 / 20)
        if loud > limit:
            out *= limit / loud
    return out


def encode(x, path):
    pcm = (np.clip(x, -1.0, 1.0) * 32767).astype("<i2").tobytes()
    subprocess.run(["ffmpeg", "-v", "error", "-y", "-f", "s16le", "-ar", str(RATE), "-ac", "1", "-i", "-",
                    "-c:a", "libmp3lame", "-b:a", "80k", "-id3v2_version", "0", "-write_xing", "0", path],
                   input=pcm, check=True)


def main():
    root = sys.argv[1]
    global OUT
    if len(sys.argv) > 2:
        OUT = sys.argv[2]
    os.makedirs(OUT, exist_ok=True)
    cache = {}
    sources = {}
    for name, (what, layers, opt) in RECIPES.items():
        x = build(name, layers, opt, root, cache)
        encode(x, os.path.join(OUT, name + ".mp3"))
        for layer in layers:
            sources.setdefault(layer[0], []).append(name)
        print(f"{name}: {len(x) / RATE:.2f} s")
    # The notice: every source's page, author and licence, and what was made from it.
    lines = ["# The Christmas event's sound effects", "",
             "Cut, levelled and encoded by `tools/xmas_sounds.py` from these recordings (mono, 48 kHz, MP3). Every one",
             "is under Creative Commons Zero (CC0 1.0, https://creativecommons.org/publicdomain/zero/1.0/): no rights",
             "reserved, no credit needed; credited here all the same. Each Freesound sound's own page was checked for its",
             "licence when it was downloaded (13 Dec 2026).", "",
             "| Files | Source | Author | Licence |", "|---|---|---|---|"]
    for src, names in sources.items():
        if isinstance(src, str):
            lines.append(f"| {', '.join(sorted(set(names)))} | `bf/data/sounds/weather/{src[2:]}` (the weather's own "
                         f"recordings) | ThatZaliaSGuy | CC0 1.0 |")
            continue
        with open(os.path.join(root, str(src), "info.json"), encoding="utf-8") as f:
            info = json.load(f)
        lines.append(f"| {', '.join(sorted(set(names)))} | [\"{info['title']}\"]({info['page']}) | {urllib.parse.unquote(info['author'])} | "
                     f"{info['licence']} |")
    lines += ["", "What each file is for:", ""]
    for name, (what, _, _) in RECIPES.items():
        lines.append(f"- `{name}.mp3`: {what}")
    with open(os.path.join(OUT, "NOTICE.md"), "w", encoding="utf-8", newline="\n") as f:
        f.write("\n".join(lines) + "\n")


if __name__ == "__main__":
    main()
