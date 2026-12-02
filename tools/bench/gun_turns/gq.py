"""Queue of gun runs (fastturn-gun-0487): python -I gq.py <queue file>; each line: name build rate input
[env/args...] as gunrun.py takes them (# comments). Each run is followed by gunan.py and gunaim.py on it."""
import subprocess
import sys
from pathlib import Path

HERE = Path(__file__).parent
for line in Path(sys.argv[1]).read_text().splitlines():
    line = line.split('#', 1)[0].strip()
    if not line:
        continue
    print('RUN', line, flush=True)
    r = subprocess.run([sys.executable, str(HERE / 'gunrun.py'), *line.split()], capture_output=True, text=True)
    print(r.stdout.strip(), r.stderr.strip()[-2000:], flush=True)
    name = line.split()[0]
    for tool in ('gunan.py', 'gunaim.py'):
        a = subprocess.run([sys.executable, '-I', str(HERE / tool), str(HERE.parents[2] / 'runs' / 'gun' / name)],
                           capture_output=True, text=True)
        print(a.stdout.strip(), a.stderr.strip()[-1500:], flush=True)
print('QUEUE DONE', flush=True)
