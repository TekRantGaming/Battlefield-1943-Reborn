"""Community Night 1 (TekRantGaming, 3 Dec 2026): a song for the official servers to stream to every player, so the
game ships none of it. The song is re-encoded as MP3 at 48 kHz stereo, 128 kbps, without the bit reservoir (each
24 ms frame decodes by itself: a datagram lost costs that frame alone), and each frame gets the music's look for the
sky's disco (its bass, mids and highs, its beats and bars), worked out here once so every player's sky follows the
same beats.

    python tools/community_night/encode_music.py <song.mp3> <out.bfmusic> [--start S] [--end S]

The .bfmusic file (big endian): b'BFMUSIC1', the sample rate (u32), samples a frame (u32), frames (u32), the beats a
minute (f32), the gain the games play it at (f32: the song's loudness taken to -28 dB RMS, under the game's gunfire
at full volume and over its quiet), then each frame: its MP3 bytes' length (u16), its look (LOOK bytes: bass, mids,
highs 0 to 255; flags: 1 a beat, 2 a bar's first beat, 4 a kick; the beat's number, u16), its MP3 bytes. The song
stays off git and out of every package: only the official servers have the .bfmusic (server/community_night.py).
Needs ffmpeg (with libmp3lame) and numpy."""
import argparse
import os
import struct
import subprocess
import sys
import tempfile

import numpy as np

RATE, FRAME = 48000, 1152
LOOK = 6
BITRATES = [0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320]  # MPEG-1 layer III, kbps


def mp3_frames(data):
    """The MP3's frames (each a bytes), its ID3 tag and a Xing/Info frame left out."""
    at = 0
    if data[:3] == b'ID3':
        at = 10 + ((data[6] & 0x7F) << 21 | (data[7] & 0x7F) << 14 | (data[8] & 0x7F) << 7 | (data[9] & 0x7F))
    out = []
    while at + 4 <= len(data):
        h = data[at:at + 4]
        if h[0] != 0xFF or (h[1] & 0xE0) != 0xE0:
            at += 1
            continue
        version, layer = (h[1] >> 3) & 3, (h[1] >> 1) & 3
        rate_i, sr_i, pad = h[2] >> 4, (h[2] >> 2) & 3, (h[2] >> 1) & 1
        if version != 3 or layer != 1 or rate_i in (0, 15) or sr_i != 1:  # MPEG-1 layer III at 48 kHz only
            at += 1
            continue
        size = 144 * BITRATES[rate_i] * 1000 // RATE + pad
        frame = data[at:at + size]
        if len(frame) < size:
            break
        if b'Xing' not in frame[:64] and b'Info' not in frame[:64]:
            out.append(frame)
        at += size
    return out


def ffmpeg(*args):
    r = subprocess.run(['ffmpeg', '-hide_banner', '-loglevel', 'error', '-y'] + list(args), capture_output=True)
    if r.returncode:
        sys.exit('ffmpeg: ' + r.stderr.decode('utf-8', 'replace'))
    return r.stdout


def onset_envelope(mono, hop):
    """The music's onsets every `hop` samples: the spectrum's rise (log magnitude), all of it and the kick's band
    (30 to 120 Hz) apart, each over its own running level."""
    win = np.hanning(2048).astype(np.float32)
    freqs = np.fft.rfftfreq(2048, 1.0 / RATE)
    n = max(1, (len(mono) - 2048) // hop)
    idx = np.arange(n)[:, None] * hop + np.arange(2048)[None, :]
    mags = []
    for k in range(0, n, 2000):  # (in blocks: the whole song at once is a few GB)
        mags.append(np.log1p(10 * np.abs(np.fft.rfft(mono[idx[k:k + 2000]] * win, axis=1))))
    mag = np.concatenate(mags)
    rise = np.maximum(0, np.diff(mag, axis=0, prepend=mag[:1]))
    full = rise.sum(axis=1)
    kick = rise[:, (freqs >= 30) & (freqs < 120)].sum(axis=1)
    def norm(o):
        o = o - np.convolve(o, np.ones(41) / 41, 'same')  # over its running level (0.4 s at 10 ms)
        o = np.maximum(o, 0)
        return o / (np.percentile(o, 99) + 1e-9)
    return norm(full), norm(kick)


def track_beats(onset, fps):
    """The beats (indices into onset): the tempo from the onsets' autocorrelation (70 to 180 a minute, a light
    preference for about 120), then Ellis's dynamic programming (2007): each beat on an onset where it can be, the
    beats' spacing kept near the tempo's."""
    o = onset - onset.mean()
    ac = np.correlate(o, o, 'full')[len(o) - 1:]
    lags = np.arange(len(ac))
    ok = (lags >= fps * 60 / 180) & (lags <= fps * 60 / 70)
    bpm_of = 60 * fps / np.maximum(lags, 1)
    weight = np.exp(-0.5 * (np.log2(bpm_of / 120.0) / 0.9) ** 2)
    period = float(lags[ok][np.argmax((ac * weight)[ok])])
    # (to a fraction: the parabola through the peak and its neighbours)
    p = int(period)
    a, b, c = ac[p - 1], ac[p], ac[p + 1]
    period += 0.5 * (a - c) / (a - 2 * b + c) if (a - 2 * b + c) else 0.0
    n = len(onset)
    score = onset.astype(np.float64).copy()
    back = np.full(n, -1)
    lo, hi = int(round(period / 2)), int(round(period * 2))
    steps = np.arange(lo, hi + 1)
    penalty = -400.0 * np.log(steps / period) ** 2
    for t in range(lo, n):
        prev = t - steps
        okp = prev >= 0
        cand = score[prev[okp]] + penalty[okp]
        j = int(np.argmax(cand))
        if cand[j] > 0:
            score[t] = onset[t] + cand[j]
            back[t] = prev[okp][j]
    # from the best beat in the last period, back to the first
    t = n - hi + int(np.argmax(score[n - hi:]))
    beats = []
    while t >= 0:
        beats.append(t)
        t = back[t]
    return np.array(beats[::-1]), 60 * fps / period


def look(pcm, count):
    """Each frame's look: bass, mids and highs (0 to 255 against the song's own loud parts), and its beats."""
    mono = pcm.mean(axis=1)
    win = np.hanning(2048).astype(np.float32)
    freqs = np.fft.rfftfreq(2048, 1.0 / RATE)
    bands = [(freqs >= 30) & (freqs < 150), (freqs >= 150) & (freqs < 2000), (freqs >= 2000) & (freqs < 12000)]
    energy = np.zeros((count, 3), np.float32)
    padded = np.concatenate([np.zeros(448, np.float32), mono, np.zeros(2048, np.float32)])
    for i in range(count):
        mag = np.abs(np.fft.rfft(padded[i * FRAME:i * FRAME + 2048] * win))  # centred on the frame
        for b, m in enumerate(bands):
            energy[i, b] = np.sqrt(np.mean(mag[m] ** 2))
    hop = 480  # 10 ms
    full, kick = onset_envelope(mono, hop)
    fps = RATE / hop
    beat_at, bpm = track_beats(full + 0.6 * kick, fps)
    # an onset envelope's index is the window's start: its middle is 1024 samples on
    to_frame = lambda i: min(count - 1, int((i * hop + 1024) // FRAME))
    flags = np.zeros(count, np.uint8)
    frames_of = [to_frame(i) for i in beat_at]
    # The bar's first beat: of the four phases, the one with the most kick on it.
    on = [sum(kick[beat_at[k::4]]) for k in range(4)]
    bar0 = int(np.argmax(on))
    for k, f in enumerate(frames_of):
        flags[f] |= 1 | (2 if (k - bar0) % 4 == 0 else 0)
    # A kick: a peak of the kick band's rise well over its usual, at most one each 200 ms.
    last = -100
    for i in range(1, len(kick) - 1):
        if kick[i] > 0.6 and kick[i] >= kick[i - 1] and kick[i] >= kick[i + 1] and i - last >= 20:
            flags[to_frame(i)] |= 4
            last = i
    beat_no = np.zeros(count, np.int32)
    n = -1
    for i in range(count):
        if flags[i] & 1:
            n += 1
        beat_no[i] = max(n, 0)
    lv = np.percentile(energy, 97, axis=0) + 1e-9
    out = []
    for i in range(count):
        b, m, h = (np.clip(energy[i] / lv, 0, 1) * 255).astype(int)
        out.append(struct.pack('>BBBBH', b, m, h, flags[i], beat_no[i] & 0xFFFF))
    return out, bpm, len(beat_at), int((flags & 4).astype(bool).sum())


def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n\n')[0])
    ap.add_argument('song')
    ap.add_argument('out')
    ap.add_argument('--start', type=float, default=0.0, help='seconds of the song to skip')
    ap.add_argument('--end', type=float, default=0.0, help='the song up to this second (0: all)')
    ap.add_argument('--target-db', type=float, default=-28.0, help="the games' level for it, dB RMS")
    ap.add_argument('--boost-db', type=float, default=0.0,
                    help="louder samples before the MP3 (a limiter under -1 dB): for a quiet recording whose gain would "
                         "pass the games' cap of 4 (+12 dB)")
    a = ap.parse_args()
    cut = ['-ss', str(a.start)] if a.start else []
    if a.end:
        cut += ['-to', str(a.end)]
    with tempfile.TemporaryDirectory() as tmp:
        mp3 = os.path.join(tmp, 'song.mp3')
        boost = ['-af', 'volume=%gdB,alimiter=limit=0.891:level=false' % a.boost_db] if a.boost_db else []
        ffmpeg(*cut, '-i', a.song, '-map', '0:a:0', *boost, '-ar', str(RATE), '-ac', '2', '-c:a', 'libmp3lame', '-b:a', '128k',
               '-reservoir', '0', '-write_xing', '0', '-id3v2_version', '0', '-map_metadata', '-1', mp3)
        frames = mp3_frames(open(mp3, 'rb').read())
        # What the games will hear: the frames decoded as they decode them (no gapless trim), for the look.
        raw = ffmpeg('-i', mp3, '-f', 'f32le', '-ac', '2', '-ar', str(RATE), '-')
    pcm = np.frombuffer(raw, np.float32).reshape(-1, 2)
    count = len(frames)
    pcm = pcm[:count * FRAME]
    if len(pcm) < count * FRAME:
        pcm = np.concatenate([pcm, np.zeros((count * FRAME - len(pcm), 2), np.float32)])
    rms_db = 10 * np.log10(np.mean(pcm.astype(np.float64) ** 2) + 1e-12)
    gain = float(10 ** ((a.target_db - rms_db) / 20))
    if gain > 4.0:
        print('the gain %.2f is over the cap of 4 in the games: the song will play %.1f dB under its level (try --boost-db)'
              % (gain, 20 * np.log10(gain / 4.0)))
    looks, bpm, beats, kicks = look(pcm, count)
    with open(a.out, 'wb') as f:
        f.write(b'BFMUSIC1' + struct.pack('>IIIff', RATE, FRAME, count, bpm, gain))
        for fr, lk in zip(frames, looks):
            f.write(struct.pack('>H', len(fr)) + lk + fr)
    print('%s: %d frames (%.1f s), %.1f beats a minute, %d beats, %d kicks; the song at %.1f dB RMS, played at a gain '
          'of %.3f (%.1f dB); %d bytes' % (a.out, count, count * FRAME / RATE, bpm, beats, kicks, rms_db, gain,
                                           20 * np.log10(gain), os.path.getsize(a.out)))


if __name__ == '__main__':
    main()
