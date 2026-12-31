"""The checking layer (layer.cpp): builds it, tests it, says how a run gets it and reads what it wrote.

  python -I run.py                  builds the layer and its test (faults.cpp) and compares what it says with what it must
  python -I run.py env <report> [--paint 1|2]
                                    the --env options that give a run of game_test.py or views.py the layer; it writes
                                    <report>.<process>.<instance>.tsv every four seconds and when the device ends
  python -I run.py show <file> ... [--program DIR] [--all] [--kind K]
                                    what the reports say, taken together, with the names of the functions (the .pdb files
                                    lie in DIR, beside the program); --all: the pictures that were made, too
  python -I run.py shaders [--folder DIR] [--validator EXE]
                                    every compiled shader of our own (the .inc files, and the sky's in build/app) goes
                                    through Khronos' spirv-val, and none may read a variable that it has not written; with
                                    --folder those that a run left there under the layer with BF_RULES_SHADERS=DIR, the
                                    game's own among them

The layer needs Vulkan's loader alone, so it works with any build and with the original, on Windows and on Linux.
"""
import argparse
import collections
import concurrent.futures
import json
import os
import re
import shutil
import struct
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
RENDERER = os.path.abspath(os.path.join(HERE, *['..'] * 4))
ROOT = os.path.abspath(os.path.join(RENDERER, '..', '..'))
OUT = os.path.join(ROOT, 'build', 'T-rules')
HEADERS = os.path.join(ROOT, 'port', 'third_party', 'Vulkan-Headers', 'include')
NAME = 'VK_LAYER_BF_rules'
WINDOWS = os.name == 'nt'
# The names that only Windows' headers need, and its kind of names for llvm-symbolizer.
SYSTEM = ['-gcodeview', '-DWIN32_LEAN_AND_MEAN', '-DNOMINMAX', '-D_CRT_SECURE_NO_WARNINGS'] if WINDOWS else ['-fPIC']
with open(os.path.join(RENDERER, 'backend', 'backend.cmake'), encoding='utf-8') as _list:
    BACKEND = re.findall(r'_bf_backend_dir\}/(\w+\.cpp)"', _list.read())  # as its own build lists them
SHADERS = {
    'read.comp': '''#version 450
layout(local_size_x = 8, local_size_y = 8) in;
layout(binding = 0) uniform sampler2D from;
layout(binding = 1, rgba8) uniform writeonly image2D to;
void main() { imageStore(to, ivec2(gl_GlobalInvocationID.xy), texelFetch(from, ivec2(gl_GlobalInvocationID.xy), 0)); }''',
    'full.vert': '''#version 450
void main() { gl_Position = vec4(gl_VertexIndex == 1 ? 3 : -1, gl_VertexIndex == 2 ? 3 : -1, 0, 1); }''',
    'read.frag': '''#version 450
layout(binding = 0) uniform sampler2D from;
layout(location = 0) out vec4 color;
void main() { color = texelFetch(from, ivec2(gl_FragCoord.xy), 0); }''',
    'gives.vert': '''#version 450
layout(location = 0) out vec4 all;
layout(location = 1) out vec2 two;
void main() { gl_Position = all = vec4(gl_VertexIndex == 1 ? 3 : -1, gl_VertexIndex == 2 ? 3 : -1, 0, 1); two = all.xy; }''',
    'takes.frag': '''#version 450
layout(location = 0) in vec4 all;
layout(location = 0) out vec4 color;
void main() { color = all; }''',
    'takes_more.frag': '''#version 450
layout(location = 1) in vec4 two;
layout(location = 0) out vec4 color;
void main() { color = two; }''',
    'takes_whole.frag': '''#version 450
layout(location = 0) flat in uvec4 all;
layout(location = 0) out vec4 color;
void main() { color = vec4(all); }''',
    'halve.frag': '''#version 450
layout(input_attachment_index = 0, set = 0, binding = 0) uniform subpassInput was;
layout(location = 0) out vec4 color;
void main() { color = subpassLoad(was) * 0.5; }
''',
    'nothing.frag': '''#version 450
void main() { if (gl_FragCoord.x > 9.0) discard; }''',
    'whole.frag': '''#version 450
layout(location = 0) out uvec4 color;
void main() { color = uvec4(1); }''',
    'push.frag': '''#version 450
layout(push_constant) uniform P { vec4 given; };
layout(location = 0) out vec4 color;
void main() { color = given; }''',
    'words.comp': '''#version 450
layout(local_size_x = 64) in;
layout(binding = 0, std430) readonly buffer From { uint from[]; };
layout(binding = 1, std430) buffer To { uint to[]; };
void main() { to[gl_LocalInvocationID.x] = from[gl_LocalInvocationID.x]; }''',
    'without_format.comp': '''#version 450
layout(local_size_x = 8, local_size_y = 8) in;
layout(binding = 1) uniform writeonly image2D to;
void main() { imageStore(to, ivec2(gl_GlobalInvocationID.xy), vec4(1)); }''',
}


# What loose() below must say of a shader.
LOOSE = {
    ('void main() { vec4 v; v.xy = given.xy; v.zw = given.zw; for (int i = 0; i < 3; ++i) v += given; color = v; }', ''),
    ('void main() { vec4 v; if (given.x > 1.0) v = given; color = v; }', 'v may be read before anything is written to it'),
    ('void main() { float s; s += given.x; color = vec4(s); }', 's may be read before anything is written to it'),
    ('void main() { mediump vec4 v = given * 2.0; color = v; }', 'a value may have 16 bits')}


def compile_with(command):
    done = subprocess.run(command, capture_output=True, text=True)
    if done.returncode:
        sys.exit('run.py: ' + ' '.join(command[:3]) + ' ... failed\n' + done.stdout + done.stderr)


def build():
    """The layer's folder: the library and the file that tells the loader of it."""
    os.makedirs(OUT, exist_ok=True)
    library = 'bf_rules.dll' if WINDOWS else 'bf_rules.so'
    target = os.path.join(OUT, library)
    sources = [os.path.join(HERE, name) for name in ('layer.cpp', 'rules.h', 'module.h')]
    if not os.path.exists(target) or os.path.getmtime(target) < max(map(os.path.getmtime, sources)):
        compile_with([shutil.which('clang++') or 'clang++', '-std=c++20', '-O2', '-g', *SYSTEM, '-Wall', '-Wextra', '-Werror',
                      '-shared', '-I' + HEADERS, '-DVK_NO_PROTOTYPES', sources[0], '-o', target,
                      *(['-Wl,/EXPORT:vkNegotiateLoaderLayerInterfaceVersion'] if WINDOWS else [])])
    with open(os.path.join(OUT, 'bf_rules.json'), 'w', encoding='utf-8') as f:
        json.dump({'file_format_version': '1.2.0', 'layer': {
            'name': NAME, 'type': 'GLOBAL', 'library_path': os.path.join('.', library), 'api_version': '1.3.0',
            'implementation_version': '1', 'description': 'layouts, barriers and usage of pictures and buffers'}}, f, indent=1)
    return OUT


def environment(report):
    return {'VK_LAYER_PATH': build(), 'VK_INSTANCE_LAYERS': NAME, 'BF_RULES_OUT': os.path.abspath(report)}


Fault = collections.namedtuple('Fault', 'kind count text picture made at before')


def read(*paths):
    numbers, has, faults = collections.Counter(), collections.Counter(), {}
    for path in paths:
        for line in open(path, encoding='utf-8', errors='replace'):
            part = line.rstrip('\n').split('\t')
            if part[0] == 'found':
                f = Fault(part[1], int(part[2]), *part[3:8])
                key = f._replace(count=0, picture='') if len(paths) > 1 else f
                faults[key] = f._replace(count=f.count + faults[key].count) if key in faults else f
            elif part[0] == 'has':
                has[part[2]] += int(part[1])
            else:
                numbers[part[0]] += int(part[1])
    return numbers, [(count, what) for what, count in has.items()], list(faults.values())


def names(faults, folder):
    """The functions behind the addresses, by their .pdb files."""
    wanted = collections.defaultdict(set)
    for f in faults:
        for place in ';'.join((f.made, f.at, f.before)).split(';'):
            module, _, offset = place.partition('+')
            if offset and os.path.exists(os.path.join(folder, module)):
                wanted[module].add(int(offset, 16))
    out = {}
    for module, offsets in wanted.items():
        offsets = sorted(offsets)
        # The address is the one after the call: one byte back lies in the call itself.
        done = subprocess.run([shutil.which('llvm-symbolizer') or 'llvm-symbolizer', '--obj=' + os.path.join(folder, module),
                               '--relative-address', '--no-inlines', '--output-style=JSON'],
                              input='\n'.join(hex(x - 1) for x in offsets) + '\n', capture_output=True, text=True)
        for x, line in zip(offsets, done.stdout.splitlines()):
            found = (json.loads(line).get('Symbol') or [{}])[0]
            name = re.sub(r'\((?!anonymous).*|bf::render::|bf::', '', found.get('FunctionName') or '')
            if name:
                out['%s+%s' % (module, hex(x))] = '%s:%s' % (name, found.get('Line'))
    return out


def chain(places, known, count=4):
    shown = [known[p] for p in places.split(';') if p in known]
    return ' < '.join(shown[:count]) if shown else ' < '.join(places.split(';')[:count])


def show(a):
    numbers, has, faults = read(*a.file)
    print(', '.join('%s %d' % x for x in numbers.items()))
    if a.all:
        for count, what in sorted(has, key=lambda x: x[1]):
            print('%7d %s' % (count, what))
    faults = [f for f in faults if not a.kind or f.kind == a.kind]
    known = names(faults, a.program) if a.program else {}
    for kind, count in sorted(collections.Counter(f.kind for f in faults).items()):
        print('%s: %d kinds of it' % (kind, count))
    for f in sorted(faults, key=lambda f: (f.kind, -f.count)):
        print('\n[%s] %d times: %s' % (f.kind, f.count, f.text))
        for title, text in (('of', f.picture), ('made by', chain(f.made, known)), ('here', chain(f.at, known, 6)),
                            ('before', chain(f.before, known, 6))):
            if text:
                print('    %-8s %s' % (title, text))


def target_of(file):
    """The oldest Vulkan that takes the shader: our own are SPIR-V 1.3, the game's 1.5, which the program makes for 1.2 and up."""
    with open(file, 'rb') as f:
        version = int.from_bytes(f.read(8)[4:], 'little') >> 8
    return 'vulkan1.1' if version <= 0x103 else 'vulkan1.2'


# Read after a condition that is true only where it was written, which the check below cannot see. Looked at by eye: the
# particles, the clouds, the shelter from the snow, the snowmen, the fog.
LOOKED_AT = {'at d pos r u', 't0 t1', 'top', 'c', 'd left r seen u'}


def unwritten(blocks, order, loops, given):
    """The variables of a function that may be read before anything is written to them. blocks: what each block does, one
    after the other, and which blocks may follow."""
    for head, merge in loops:  # a loop is taken to run once at least: it ends after a turn, not before the first
        b = head
        while len(blocks[b][1]) == 1 and blocks[b][1][0] != head:
            b = blocks[b][1][0]
        if merge in blocks[b][1]:
            blocks[b][1].remove(merge)
            for back in order[order.index(head):]:
                if head in blocks[back][1]:
                    blocks[back][1].append(merge)
    into, work, out = {order[0]: given}, [order[0]], set()
    while work:  # what is written for certain when a block begins: on every way to it
        b = work.pop()
        have = into[b] | {v for wrote, v in blocks[b][0] if wrote}
        for to in blocks[b][1]:
            new = into[to] & have if to in into else have
            if new != into.get(to):
                into[to] = new
                work.append(to)
    for b in into:
        have = set(into[b])
        for wrote, v in blocks[b][0]:
            if not wrote and v not in have:
                out.add(v)
            have.add(v)
    return out


def loose(file):
    """What the rules allow and what gives another picture on another card: a value that a card may count with 16 bits, and a
    variable that is read before anything is written to it."""
    with open(file, 'rb') as f:
        data = f.read()
    w = struct.unpack('<%dI' % (len(data) // 4), data)
    names, constants, place, given, unsure, said, early = {}, set(), {}, set(), set(), set(), set()
    i = 5
    while i < len(w):
        op, n = w[i] & 0xFFFF, w[i] >> 16
        a = w[i + 1:i + n]
        if op == 5:  # OpName
            names[a[0]] = struct.pack('<%dI' % (n - 2), *a[1:]).split(b'\0')[0].decode('latin-1')
        elif op == 71 and a[1] == 0:  # OpDecorate RelaxedPrecision
            said.add('a value may have 16 bits')
        elif op == 43:  # OpConstant
            constants.add(a[1])
        elif op == 54:  # OpFunction
            blocks, order, loops = {}, [], []
        elif op == 56 and order:  # OpFunctionEnd
            early.update(names.get(v) or str(v) for v in unwritten(blocks, order, loops, given))
        elif op == 248:  # OpLabel
            does, follow = blocks[a[0]] = [], []
            order.append(a[0])
        elif op == 59 and a[2] == 7:  # OpVariable of a function
            place[a[1]] = a[1]
            if len(a) > 3:
                given.add(a[1])
        elif op in (65, 66) and a[2] in place:  # an OpAccessChain into it. A place in an array that a number picks is left out
            place[a[1]] = place[a[2]]
            if a[2] in unsure or not constants.issuperset(a[3:]):
                unsure.add(a[1])
        elif op in (62, 63) and a[0] in place:  # OpStore, OpCopyMemory
            does.append((True, place[a[0]]))
        elif op == 57:  # OpFunctionCall: it may write through each pointer it is given
            does += [(True, place[x]) for x in a[3:] if x in place]
        elif op == 61 and a[2] in place and a[2] not in unsure:  # OpLoad
            # `v.xy = ...` is a load of all of it, a shuffle and a store into the same: a part is written, nothing is read.
            j = i + n
            k = j + (w[j] >> 16)
            if not (w[j] & 0xFFFF == 79 and a[1] in w[j + 3:j + 5] and w[k] & 0xFFFF == 62 and place.get(w[k + 1]) == place[a[2]]):
                does.append((False, place[a[2]]))
        elif op == 246:  # OpLoopMerge
            loops.append((order[-1], a[0]))
        elif op in (249, 250, 251):  # OpBranch, OpBranchConditional, OpSwitch
            follow += a if op == 249 else a[1:3] if op == 250 else (a[1], *a[3::2])
        i += n
    if early and ' '.join(sorted(early)) not in LOOKED_AT:
        said.add('%s may be read before anything is written to it' % ', '.join(sorted(early)))
    return sorted(said)


# What a shader may ask of the card (its OpCapability) beyond what each card has, and what the device must turn on for it.
# NVIDIA's driver takes a shader without that. Another maker's need not.
ASKS = {2: 'geometryShader', 3: 'tessellationShader', 9: 'shaderFloat16', 10: 'shaderFloat64', 11: 'shaderInt64',
        22: 'shaderInt16', 25: 'shaderImageGatherExtended', 27: 'shaderStorageImageMultisample',
        28: 'shaderUniformBufferArrayDynamicIndexing', 29: 'shaderSampledImageArrayDynamicIndexing',
        30: 'shaderStorageBufferArrayDynamicIndexing', 31: 'shaderStorageImageArrayDynamicIndexing', 32: 'shaderClipDistance',
        33: 'shaderCullDistance', 34: 'imageCubeArray', 35: 'sampleRateShading', 39: 'shaderInt8', 41: 'shaderResourceResidency',
        42: 'shaderResourceMinLod', 45: 'imageCubeArray', 49: 'shaderStorageImageExtendedFormats', 52: 'sampleRateShading',
        55: 'shaderStorageImageReadWithoutFormat', 56: 'shaderStorageImageWriteWithoutFormat', 57: 'multiViewport',
        4466: 'float_preserve_32'}
EACH_CARD = {0, 1, 43, 44, 46, 47, 50, 51}  # matrices, shaders, pictures and buffers of texels, their sizes, the derivatives


def asks(file, turned_on):
    """What the shader asks of the card that the device (backend/device.cpp) does not turn on."""
    with open(file, 'rb') as f:
        data = f.read()
    w = struct.unpack('<%dI' % (len(data) // 4), data)
    i, needs, stage, writes = 5, set(), None, False
    while i < len(w):
        op, n = w[i] & 0xFFFF, w[i] >> 16
        if op == 17 and w[i + 1] not in EACH_CARD:  # OpCapability
            needs.add(ASKS.get(w[i + 1], 'the capability %d' % w[i + 1]))
        elif op == 15:  # OpEntryPoint
            stage = {0: 'vertexPipelineStoresAndAtomics', 4: 'fragmentStoresAndAtomics'}.get(w[i + 1])
        elif op == 99 or 227 <= op <= 242:  # OpImageWrite, the atomics
            writes = True
        i += n
    if writes and stage:
        needs.add(stage)
    return ['asks for %s, and the device does not turn it on' % need for need in sorted(needs - turned_on)]


def shaders(a):
    """Each compiled shader of the renderer by the rules of Vulkan 1.1, the oldest that we start on."""
    folder = os.path.join(OUT, 'shaders')
    os.makedirs(folder, exist_ok=True)
    files = sorted(os.path.join(a.folder, name) for name in os.listdir(a.folder) if name.endswith('.spv')) if a.folder else []
    for at, _, names_here in os.walk(RENDERER) if not a.folder else ():
        for name in names_here:
            if not name.endswith('.inc') or os.sep + 'test' in at:
                continue
            text = open(os.path.join(at, name), encoding='utf-8').read()
            for found in re.finditer(r'(\w+)\[\w*\]\s*=\s*\{\s*(0x07230203[^}]*)\}', text):
                words = [int(w, 0) for w in re.findall(r'0x[0-9a-fA-F]+|\d+', found[2])]
                files.append(os.path.join(folder, found[1] + '.spv'))
                with open(files[-1], 'wb') as f:
                    f.write(b''.join(w.to_bytes(4, 'little') for w in words))
    own = len(files)
    for system in ('windows', 'linux') if not a.folder else ():
        made = os.path.join(ROOT, 'build', 'app', system, 'weather')
        files += [os.path.join(made, name) for name in (os.listdir(made) if os.path.isdir(made) else []) if name.endswith('.spv')]
    validator = a.validator
    if not validator:
        git = subprocess.run(['git', '-C', HERE, 'rev-parse', '--path-format=absolute', '--git-common-dir'],
                             capture_output=True, text=True)
        validator = os.path.join(os.path.dirname(git.stdout.strip()), 'local', 'r2d', 'platform', 'spirv-tools-build',
                                 'tools', 'spirv-val.exe')
    with open(os.path.join(RENDERER, 'backend', 'device.cpp'), encoding='utf-8') as f:
        turned_on = set(re.findall(r'\b(?:w|want12|want13|features)\.(\w+) = ', f.read()))
    bad = 0
    with concurrent.futures.ThreadPoolExecutor(4) as pool:
        for file, done in zip(files, pool.map(lambda file: subprocess.run([validator, '--target-env', target_of(file), file],
                                                                          capture_output=True, text=True), files)):
            said = [(done.stdout + done.stderr).strip()] if done.returncode else loose(file) + asks(file, turned_on)
            if said:
                bad += 1
                print('%s: %s' % (os.path.basename(file), '; '.join(said)))
    where = 'of ' + a.folder if a.folder else '%d of them out of .inc files, the others the sky and the weather' % own
    print('%d of %d shaders pass spirv-val, read nothing that they have not written and ask for nothing that is not turned on, %s'
          % (len(files) - bad, len(files), where))
    return 1 if bad or not own else 0


def test():
    folder = os.path.join(build(), 'test')
    os.makedirs(folder, exist_ok=True)
    sys.path.insert(0, os.path.join(RENDERER, 'shaders'))
    import glslang_build
    validator = glslang_build.validator()
    for name, text in SHADERS.items():
        source = os.path.join(folder, name)
        with open(source, 'w', encoding='utf-8') as f:
            f.write(text)
        compile_with([validator, '-V', '--target-env', 'vulkan1.1', '-o', source + '.spv', source])
    bad = 0
    for number, (text, must) in enumerate(sorted(LOOSE)):
        source = os.path.join(folder, 'loose%d.frag' % number)
        with open(source, 'w', encoding='utf-8') as f:
            f.write('#version 450\nlayout(location = 0) in vec4 given;\nlayout(location = 0) out vec4 color;\n' + text)
        compile_with([validator, '-V', '--target-env', 'vulkan1.1', '-o', source + '.spv', source])
        said = '; '.join(loose(source + '.spv'))
        if said != must:
            bad += 1
            print('"%s" and not "%s" is said of %s' % (said, must, text))
    program = os.path.join(folder, 'faults.exe' if WINDOWS else 'faults')
    compile_with([shutil.which('clang++') or 'clang++', '-std=c++20', '-O1', '-g', *SYSTEM, '-Wall', '-Wextra', '-Werror',
                  '-Wno-missing-field-initializers', '-I' + HEADERS, os.path.join(HERE, 'faults.cpp')] +
                 [os.path.join(RENDERER, 'backend', name) for name in BACKEND] + ['-o', program])
    report = os.path.join(folder, 'report')
    for name in os.listdir(folder):
        if name.startswith('report.'):
            os.remove(os.path.join(folder, name))
    done = subprocess.run([program, folder], env=dict(os.environ, **environment(report)), capture_output=True, text=True, timeout=60)
    written = [name for name in os.listdir(folder) if name.startswith('report.') and name.endswith('.tsv')]
    if done.returncode or len(written) != 1:
        sys.exit('run.py: the test ended with %d and wrote %d reports\n%s' % (done.returncode, len(written), done.stderr))
    numbers, _, faults = read(os.path.join(folder, written[0]))
    lines = [line.split('\t') for line in done.stdout.splitlines()]
    must = collections.Counter(tuple(line) for line in lines if len(line) == 2)
    words = [line[2] for line in lines if len(line) == 3]
    no_picture = [f for f in faults if f.kind == 'fit' and not f.picture]
    said = collections.Counter((f.kind, f.picture.rpartition(', ')[2] if f.picture else '') for f in faults if f not in no_picture)
    for text in words:
        if not any(text in f.text for f in no_picture):
            bad += 1
            print('MISSING  fit: %s' % text)
    for f in no_picture:
        if not any(text in f.text for text in words):
            bad += 1
            print('TOO MUCH fit: %s' % f.text)
    for what in sorted(set(must) | set(said)):
        if must[what] and not said[what]:
            bad += 1
            print('MISSING  %s: %s' % what)
        elif said[what] and not must[what] and what != ('place', 'a target'):
            bad += 1
            print('TOO MUCH %s: %s' % what)
            print('\n'.join('         ' + f.text for f in faults if (f.kind, f.picture.rpartition(', ')[2]) == what))
    print('%d faults made, %d not as they must be; %d submits, %d events' % (len(must) + len(words) + len(LOOSE) - 1, bad, numbers['submits'], numbers['events']))
    for paint, wanted in (('1', 'ffff00ff 447a0000 3f000000'), ('2', '7f7f7f7f 7fc00000 00000000')):
        done = subprocess.run([program, folder, 'paint'], env=dict(os.environ, BF_RULES_PAINT=paint, **environment(report)),
                              capture_output=True, text=True, timeout=60)
        if done.stdout.strip().replace('80808080', '7f7f7f7f') != wanted:  # a half may be rounded either way
            bad += 1
            print('PAINT %s: %s, and not %s %s' % (paint, done.stdout.strip(), wanted, done.stderr))
    return 1 if bad else 0


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = p.add_subparsers(dest='what')
    e = sub.add_parser('env')
    e.add_argument('report')
    e.add_argument('--paint', choices=('1', '2'), help='what nobody has written becomes loud, see layer.cpp')
    s = sub.add_parser('show')
    s.add_argument('file', nargs='+')
    s.add_argument('--program', help='the folder of the program and its .pdb files')
    s.add_argument('--all', action='store_true')
    s.add_argument('--kind')
    v = sub.add_parser('shaders')
    v.add_argument('--folder', help='the shaders of a run')
    v.add_argument('--validator', help='else the one that port/renderer/shaders/test/run.py takes')
    a = p.parse_args()
    if a.what == 'env':
        settings = dict(environment(a.report), **({'BF_RULES_PAINT': a.paint} if a.paint else {}))
        print(' '.join('--env "%s=%s"' % x for x in settings.items()))
    elif a.what == 'show':
        show(a)
    elif a.what == 'shaders':
        return shaders(a)
    else:
        return test()


if __name__ == '__main__':
    sys.exit(main())
