"""A walk through the renderer's settings by dice, in our program and in the original (docs/r2d/api.md).

  walk.py shoot --name NAME [--seed 1] [--steps 140] [--without NAME,...] [what run.py shoot takes]
  walk.py pair  RUN_A RUN_B [--sheet FILE.jpg] [--worst 12]

run.py takes one effect at a time, with none before and after it. A player has several on at once and changes one of them
while the others stay. Here each step has a mix of its own out of all the values that run.py knows, one step right after the
other: about every third setting is another than "off" has. The dice are thrown by the seed and the step's number, so two
runs with one seed walk the same way. Every 24th step is "off": whatever was on before, the picture must be the same again.

pair compares the pictures of each step, where nothing moves by itself in the steps "off", and says which mixes are the
furthest apart, which single values go with a larger difference, and whether "off" looks as it did in the beginning. The
card's time of a frame is compared step by step as well. The sheet has the worst mixes: A, B, and their difference times 8.

A run under the checking layer (../rules) names what is wrong between two settings, whatever the pictures look like.
"""
import argparse
import random
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import run as stepper  # noqa: E402

SHARE = 0.3  # of the settings that a step has another way than "off"
PLAIN_EACH = 24
# Seen before the dice: the original makes its pipelines for several samples while it draws on, without what they are for.
WARM = ['msaa2', 'edges4', 'msaa4', 'edges']
# A wider view moves the sea and the sky over what stands still in "off".
LEFT_OUT = {'bf_fov'}
stepper.OFF['bf_skin_electric'] = 'true'  # it may be worn: bf_skin_equipped says whether it is


def values(without=()):
    """Each setting -> its value in "off", then the others that an effect of run.py gives it."""
    out = {name: [value] for name, value in stepper.OFF.items()}
    for effect in stepper.EFFECTS.values():
        for name, value in effect.items():
            if value not in out.setdefault(name, []):
                out[name].append(value)
    return {name: found for name, found in sorted(out.items()) if len(found) > 1 and name not in LEFT_OUT | set(without)}


def mix(name, known):
    dice = random.Random(name)
    return {setting: dice.choice(found[1:]) for setting, found in known.items() if dice.random() < SHARE}


def steps(seed, count, without=()):
    """The names of the steps, whose mixes run.py knows from now on."""
    known, names = values(without), ['off', 'off'] + WARM + ['off']
    for i in range(count):
        if i and i % PLAIN_EACH == 0:
            names.append('off')
        names.append('dice%d_%03d' % (seed, i))
        stepper.EFFECTS[names[-1]] = mix(names[-1], known)
    return names + ['off', 'off']


def mixes(folder):
    """What each step of a run had set another way than its first, "off", from the file that the game read."""
    file = Path(stepper.views.VIEWS) / 'steps' / (folder.parent.name.rsplit('_', 1)[0] + '.txt')
    lines = [dict(pair.split('=', 1) for pair in line.split(';')) for line in file.read_text().splitlines() if line]
    return [{k: v for k, v in line.items() if lines[0].get(k) != v} for line in lines]


def words(mixed):
    """A step's mix, short."""
    short = lambda s: s.removeprefix('native_x_renderer_').removeprefix('native_').removeprefix('bf_')
    return ', '.join('%s %s' % (short(k), v) for k, v in mixed.items()) or 'nothing'


def pair(a):
    import numpy as np
    from PIL import Image, ImageDraw
    folders = [stepper.run_folder(r) for r in (a.a, a.b)]
    seen = [{s['step']: s for s in stepper.pictures(f)} for f in folders]
    both = [i for i in sorted(seen[0]) if i in seen[1]]
    mixed, other = [mixes(f) for f in folders]
    if mixed != other or not both:
        raise SystemExit('the two runs did not walk the same way')
    names = {i: seen[0][i]['name'] for i in both}

    def small(folder, shot):
        return np.asarray(stepper.Run.held(Image.open(folder / shot['file']).convert('RGB')).reduce(4), dtype=np.int16)

    look = [{i: small(folders[k], seen[k][i]) for i in both} for k in (0, 1)]
    plain = [i for i in both if names[i] == 'off']
    if len(plain) < 4:
        raise SystemExit('only %d steps "off" in both runs' % len(plain))
    still = True
    for k in (0, 1):
        rows = np.sort([look[k][i] for i in plain], axis=0)
        still = still & ((rows[-2] - rows[1]).max(axis=2) <= stepper.STILL)
    if still.mean() < 0.01:
        raise SystemExit('nothing stood still: another scene in one of the two runs?')
    root = lambda x, y: float(np.sqrt((((x - y).astype(np.float32)[still]) ** 2).mean()))
    print('A %s\nB %s\n%d steps in both, %.0f%% of the picture stands still' % (*folders, len(both), still.mean() * 100))

    far = {i: root(look[0][i], look[1][i]) for i in both}
    first = plain[1]
    print('\n"off" again, levels of 255 from the second step, A and B, and A from B:')
    print('  '.join('%d: %.2f %.2f %.2f' % (i, root(look[0][i], look[0][first]), root(look[1][i], look[1][first]), far[i])
                    for i in plain))
    walked = [i for i in both if names[i] != 'off' and names[i] not in WARM]
    order = sorted(walked, key=lambda i: -far[i])
    middle = lambda x: sorted(x)[len(x) // 2] if x else float('nan')
    print('\nA from B: the middle mix %.2f, the furthest %.2f; "off" %.2f' % (
        middle([far[i] for i in walked]), far[order[0]], middle([far[i] for i in plain])))
    for i in order[:a.worst]:
        print('%6.2f  %s: %s' % (far[i], names[i], words(mixed[i])))

    def by_value(title, number):
        """How much larger a number of the steps is with a value than without it, all other settings by dice."""
        found = []
        for setting, value in sorted({one for i in walked for one in mixed[i].items()}):
            has = [number[i] for i in walked if i in number and mixed[i].get(setting) == value]
            has_not = [number[i] for i in walked if i in number and mixed[i].get(setting) != value]
            if len(has) >= 3 and has_not:
                found.append((sum(has) / len(has) - sum(has_not) / len(has_not), setting, value, len(has)))
        found.sort(reverse=True)
        print('\n' + title)
        for much, setting, value, count in found[:8] + found[8:][-4:]:
            print('  %+6.3f  %s = %s (%d steps)' % (much, setting, value, count))

    by_value('Which values go with a larger difference between A and B (levels more than the other mixes have):', far)
    card = [dict(enumerate(stepper.card_steps(stepper.run_folder(r, 'card.json'))[0])) for r in (a.a, a.b)]
    times = {i: (card[0][i][1], card[1][i][1]) for i in walked if all(i in c and c[i][1] == c[i][1] for c in card)}
    if times:
        total = [sum(t[k] for t in times.values()) / len(times) for k in (0, 1)]
        print('\nthe card\'s time of a frame, ms, over %d mixes: A %.2f, B %.2f' % (len(times), *total))
        more = {i: b - a_ for i, (a_, b) in times.items()}
        for i in sorted(more, key=lambda i: -more[i])[:5]:
            print('%7.2f %6.2f  %s: %s' % (*times[i], names[i], words(mixed[i])))
        by_value('Which values cost B more than A (ms of a frame, against the other mixes):', more)

    w, h, bar = 720, 405, 30
    sheet = Image.new('RGB', (3 * w, len(order[:a.worst]) * (h + bar)), 'black')
    draw = ImageDraw.Draw(sheet)
    for row, i in enumerate(order[:a.worst]):
        top = row * (h + bar)
        mark = np.abs(look[0][i] - look[1][i]) * 8 * still[:, :, None]
        for column, picture in enumerate((look[0][i], look[1][i], mark)):
            shown = Image.fromarray(np.clip(picture, 0, 255).astype(np.uint8))
            sheet.paste(shown.resize((w, h), Image.LANCZOS), (column * w, top + bar))
        text = '%s, %.2f apart: %s' % (names[i], far[i], words(mixed[i]))
        draw.text((4, top + 2), text[:330], fill='white')
        draw.text((4, top + 15), text[330:660], fill='white')
    out = Path(a.sheet) if a.sheet else Path(stepper.views.VIEWS) / 'sheets' / ('walk-%s.jpg' % Path(a.a).name)
    out.parent.mkdir(parents=True, exist_ok=True)
    sheet.save(out, quality=88)
    print(out)
    return 0


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest='what', required=True)
    p = sub.add_parser('shoot')
    stepper.shoot_arguments(p)
    p.set_defaults(every=2.5, settle=1.7, pictures=1)
    p.add_argument('--seed', type=int, default=1)
    p.add_argument('--steps', type=int, default=138)
    p.add_argument('--without', default='', help='settings that stay as they are, with commas')
    p = sub.add_parser('pair')
    p.add_argument('a')
    p.add_argument('b')
    p.add_argument('--sheet', default='')
    p.add_argument('--worst', type=int, default=12)
    a = ap.parse_args()
    if a.what == 'pair':
        return pair(a)
    return stepper.shoot(a, steps(a.seed, a.steps, a.without.split(',')))


if __name__ == '__main__':
    sys.exit(main())
