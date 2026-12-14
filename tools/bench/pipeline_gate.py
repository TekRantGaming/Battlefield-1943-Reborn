"""Rendering plan stage 0 step 6: the pipeline gate on a game log (5 Dec 2026, branch 0.4.8.10).

  python -I tools/bench/pipeline_gate.py <bf1943.log> [<bf1943.log> ...] [--max-built N] [--json]

For each log, after the level has loaded ("level loaded, spawning"):
  - pipelines built in play: the renderer's 600-frame counters ("created on the render thread: ... N pipelines"),
    summed over the windows that END after the spawn (the window that holds the spawn counts whole: the stricter
    reading);
  - draws skipped: the same windows' "draws skipped: A while a shader was translated, B while their pipeline compiled";
  - failure lines anywhere in the log: "translation failed", "pipeline creation failed", "could not be created",
    "failed to compile", "did not accept";
  - for the record: the stored set at load, the shader page's time, the join's hold (StoredSetHoldsJoin), the waits.
Gate (the plan's numbers): built in play <= 7 a match, skipped 0, failures 0. Exit status 1 when any log fails.
"""
import json
import re
import sys
from datetime import datetime

WINDOW = re.compile(r'renderer: frame (\d+): created on the render thread: (\d+) shader analyses .*?, (\d+) pipelines '
                    r'.*?draws skipped: (\d+) while a shader was translated, (\d+) while their pipeline compiled; '
                    r'(?:offscreen )?draws that waited for theirs \([^)]*\): (\d+) \(([\d.]+) ms')
FAIL = re.compile(r'translation failed|pipeline creation failed|could not be created|failed to compile|did not accept')
STORAGE = re.compile(r'pipeline storage .*?: (\d+) shaders, (\d+) translations and (\d+) pipelines from earlier runs'
                     r'(?: \((\d+) the same)?')
LEFT_OUT = re.compile(r'(\d+) stored pipelines of another MSAA setting left out')
STORED_DONE = re.compile(r'pipeline storage: all (\d+) stored pipelines compiled (\d+) ms after the first draw')
HOLD = re.compile(r'the join held ([\d.]+) s for the stored pipelines')
SPAWN = 'level loaded, spawning'


def stamp(line):
    try:
        return datetime.strptime(line[:23], '%Y-%m-%d %H:%M:%S.%f')
    except ValueError:
        return None


def gate(path, max_built=7):
    spawn = None
    windows, fails, info = [], [], {}
    with open(path, 'r', encoding='utf-8', errors='replace') as f:
        for line in f:
            t = stamp(line)
            if spawn is None and SPAWN in line:
                spawn = t
            m = WINDOW.search(line)
            if m:
                windows.append((t, int(m[1]), int(m[3]), int(m[4]), int(m[5]), int(m[6]), float(m[7])))
                continue
            if FAIL.search(line):
                fails.append(line.strip()[:240])
            for key, rx in (('storage', STORAGE), ('left_out', LEFT_OUT), ('stored_done', STORED_DONE), ('hold', HOLD)):
                m = rx.search(line)
                if m and key not in info:
                    info[key] = [g for g in m.groups() if g is not None]
    r = {'log': path, 'spawned': spawn is not None, 'failures': fails[:10], 'failure_count': len(fails), **info}
    if spawn is None:
        r['pass'] = False
        r['why'] = 'never reached the level'
        return r
    after = [w for w in windows if w[0] and w[0] > spawn]
    r['windows_after_spawn'] = len(after)
    r['built_in_play'] = sum(w[2] for w in after)
    r['skipped_translating'] = sum(w[3] for w in after)
    r['skipped_compiling'] = sum(w[4] for w in after)
    r['waited_draws'] = sum(w[5] for w in after)
    r['waited_ms'] = round(sum(w[6] for w in after), 1)
    r['per_window'] = [(w[1], w[2], w[3] + w[4]) for w in after[:8]]
    why = []
    if r['built_in_play'] > max_built:
        why.append(f"{r['built_in_play']} pipelines built in play (at most {max_built})")
    if r['skipped_translating'] + r['skipped_compiling']:
        why.append(f"{r['skipped_translating'] + r['skipped_compiling']} draws skipped after the load")
    if fails:
        why.append(f'{len(fails)} failure lines')
    r['pass'] = not why
    r['why'] = '; '.join(why) or 'pass'
    return r


def main():
    args = sys.argv[1:]
    max_built, as_json, logs = 7, False, []
    i = 0
    while i < len(args):
        if args[i] == '--max-built':
            max_built = int(args[i + 1])
            i += 2
            continue
        if args[i] == '--json':
            as_json = True
        else:
            logs.append(args[i])
        i += 1
    results = [gate(p, max_built) for p in logs]
    if as_json:
        print(json.dumps(results, indent=1))
    else:
        for r in results:
            print(('PASS ' if r['pass'] else 'FAIL ') + r['log'] + ': ' + r['why'])
            for k in ('storage', 'left_out', 'stored_done', 'hold', 'built_in_play', 'skipped_translating',
                      'skipped_compiling', 'waited_draws', 'waited_ms', 'per_window'):
                if k in r:
                    print(f'  {k}: {r[k]}')
            for line in r['failures']:
                print('  failure:', line)
    sys.exit(0 if all(r['pass'] for r in results) else 1)


if __name__ == '__main__':
    main()
