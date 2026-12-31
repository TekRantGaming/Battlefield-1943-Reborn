"""The prepared shader set against the shaders Reborn 0.4.8.14 draws with (docs/renderer-shaders.md, section 8).

  python -I port/renderer/shaders/reference.py dump --name NAME [--what match|vehicles|high|low|menu]
                                                    [--map wake|guadalcanal|iwo|coral] [--profile new|plain|ultra]
  python -I port/renderer/shaders/reference.py config --scale 2.5 --out <config.txt>
  python -I port/renderer/shaders/reference.py setup --config <config.txt> --out <set> [--tool ours|sdk]
                                                     <storage file or folder> ...
  python -I port/renderer/shaders/reference.py merge --out <file.pipelines> <storage file or folder> ...
  python -I port/renderer/shaders/reference.py files --known <storage> --out <file.pipelines> [--declarations N]
  python -I port/renderer/shaders/reference.py both --config <config.txt> --out <report.tsv> [--forms N] [--seed N]
                                                    <storage file or folder> ...
  python -I port/renderer/shaders/reference.py compare --set <set> <dump folder> ...
  python -I port/renderer/shaders/reference.py pipelines [--random N] <storage file> ...

dump: a run of the reference with NXR_DUMP_SPIRV, NativeXRenderer 0.4.8.14's own switch, which writes every shader as it
goes to the driver. match and vehicles are the test player's routes with 16 bots and menu is the game's menus
(scripts/r2d/game_test.py). high and low are the camera paths over a map (scripts/r2d/views.py). The files go to
local/r2d/platform/spirv-<name>.
config: the configuration text of a PC with Vulkan 1.2 or later, a whole storage buffer, clip distances and kept NaNs,
at one render scale: what 0.4.8.14 gives its translator on such a PC. Other options give the text of another PC. With
--ours the text is in our program's own format (translator_config.h, format 4), which only our tool makes: a set for
BF_RENDER_SET. The comparisons with the SDK need the text without it.
setup: a prepared set from storages of NativeXRenderer. ours: bf_make_set with our own translator (setup/make_set.cpp).
sdk: bf_shader_setup with the SDK's translator, the reference. A tool that is not there is built first.
merge: the storages of many runs as one storage, each record once. A fixed input for the tests, since the runs of others
add to their storages all the time.
files: every shader in the player's game files as one storage, also those no run has met. The archives and the program's
image hold them as the shader compiler wrote them. A pixel shader is drawn as it is. In a vertex shader the Direct3D
library fills in the vertex fetches when a declaration is bound, so each is written --declarations times with fetches
taken at random from the shaders of the known storage, which a real declaration filled in. --wild draws the format, the
signs, the exponent and the swizzle of every fetch at random instead: declarations the game does not have.
both: every shader of storages made by the SDK's translator and by ours, in each form listed and in N forms drawn at
random, compared word for word in one program (setup/both_translators.cpp). The report names each that is not equal.
compare: every module of the dumps against the set's. NativeXRenderer puts one OpSource in for DiligentCore, which is
taken out first, then all bytes must be equal. The exit code is 1 when one differs or the set lacks one.
pipelines: every value of every stored pipeline, and of N states drawn at random, as DiligentCore gives it to Vulkan and
as we do (test/compare_stored_pipeline.cc).
"""
import argparse
import os
import re
import struct
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, '..', '..', '..'))
OP_SOURCE = struct.pack('<3I', 3 << 16 | 3, 0, 0)


def main_root():
    for root in (ROOT, os.path.dirname(os.path.dirname(ROOT))):
        if os.path.exists(os.path.join(root, 'local', 'reborn-0814')):
            return root
    return ROOT


CAMERA = {'high': 'orbit,60', 'low': 'flags,30'}  # the paths of the lead's views, high and low


def dump(args):
    folder = os.path.join(main_root(), 'local', 'r2d', 'platform', 'spirv-' + args.name)
    os.makedirs(folder, exist_ok=True)
    scripts = os.path.join(main_root(), 'scripts', 'r2d')
    if args.what in CAMERA:
        command = [sys.executable, '-I', os.path.join(scripts, 'views.py'), 'shoot', '--name', 'spirv-' + args.name,
                   '--map', args.map, '--path', CAMERA[args.what], '--at', '2,29,56', '--profile', args.profile]
    else:
        command = [sys.executable, '-I', os.path.join(scripts, 'game_test.py'), '--name', 'spirv-' + args.name,
                   '--seconds', str(args.seconds), '--map', args.map]
        command += ['--menu'] if args.what == 'menu' else ['--route', {'match': 'infantry'}.get(args.what, args.what)]
    code = subprocess.run(command, env=dict(os.environ, NXR_DUMP_SPIRV=folder.replace('\\', '/'))).returncode
    print(f'{folder}: {len(os.listdir(folder))} modules, the run ended with {code}')
    return code


def float_bits(value):
    return struct.unpack('<I', struct.pack('<f', value))[0]


def config_text(scale, scale_y=None, spirv=0x10500, storage_range=0xFFFFFFFF, clip_distance=1, preserve=1, soft_shadow=0,
                quads=1, clamp=1, mask=1, form=3):
    """ConfigText of translator_config.h for a configuration of format 3 or 4."""
    lines = [('format', form), ('spirv_version', spirv), ('max_storage_buffer_range', storage_range),
             ('full_draw_index_uint32', 1), ('vertex_pipeline_stores_and_atomics', 0),
             ('fragment_stores_and_atomics', 0), ('clip_distance', clip_distance), ('cull_distance', 0),
             ('image_view_format_swizzle', 0), ('signed_zero_inf_nan_preserve_float32', preserve),
             ('denorm_flush_to_zero_float32', 0), ('rounding_mode_rte_float32', 0),
             ('fragment_shader_sample_interlock', 0), ('demote_to_helper_invocation', 0), ('sample_rate_shading', 0),
             ('native_2x_msaa_with_attachments', 1), ('native_2x_msaa_no_attachments', 1),
             ('edram_fragment_shader_interlock', 0), ('scale_x_bits', float_bits(scale)),
             ('scale_y_bits', float_bits(scale if scale_y is None else scale_y)),
             ('soft_shadow_fetch_constant', soft_shadow), ('nan_clip_largest_bits', float_bits(1e20)),
             ('quad_predication', quads), ('relative_index_clamp', clamp), ('shared_memory_address_mask', mask)]
    return ''.join(f'{k}={v}\n' for k, v in lines)


SPIRV_VERSIONS = {'1.0': 0x10000, '1.3': 0x10300, '1.5': 0x10500}


def config_of(args):
    return config_text(args.scale, args.scale_y, SPIRV_VERSIONS[args.spirv],
                       min(args.range_mb * 1024 * 1024, 0xFFFFFFFF) if args.range_mb < 512 else 0xFFFFFFFF,
                       int(not args.no_clip_distance), int(args.spirv == '1.5' and not args.no_preserve),
                       0xFFFFFFFF if args.soft_shadow < 0 else args.soft_shadow, int(not args.no_quads),
                       int(not args.no_clamp), int(not args.no_mask), 4 if args.ours else 3)


def read_set(path):
    """The translations of a prepared set (prepared_set.cpp, version 2)."""
    data = open(path, 'rb').read()
    magic, version, config_size, _analyses, _hash, records = struct.unpack_from('<4I2Q', data)
    if magic != 0x53504642 or version != 2:
        raise SystemExit(f'{path}: not a prepared set of version 2')
    at = 32 + config_size
    found = {}
    for _ in range(records):
        kind, hash_, modification, size = struct.unpack_from('<BQQI', data, at)
        at += 21
        found[kind, hash_, modification] = data[at:at + size]
        at += size
    return data[32:32 + config_size].decode(), found


def without_source(module):
    """The module without the OpSource that NativeXRenderer adds for DiligentCore."""
    at = 20
    while at < len(module):
        words = struct.unpack_from('<I', module, at)[0]
        if words & 0xFFFF == 3:
            return module[:at] + module[at + 12:] if module[at:at + 12] == OP_SOURCE else module
        at += (words >> 16) * 4
    return module


def compare(args):
    _text, ours = read_set(args.set)
    total = [0, 0, 0, 0]
    keys, listed = set(), 0
    for folder in args.inputs:
        equal = differ = missing = 0
        for name in sorted(os.listdir(folder)):
            m = re.fullmatch(r'(vs|ps)_([0-9A-F]{16})_([0-9A-F]{16})\.spv', name)
            if not m:
                continue
            key = (0 if m.group(1) == 'vs' else 1, int(m.group(2), 16), int(m.group(3), 16))
            keys.add(key)
            theirs = without_source(open(os.path.join(folder, name), 'rb').read())
            if key in ours and ours[key] == theirs:
                equal += 1
                continue
            listed += 1
            if key not in ours:
                missing += 1
                what = 'not in the set'
            else:
                differ += 1
                what = f'differs, {len(ours[key])} bytes, the reference {len(theirs)}'
            if listed <= 40:
                print(f'{os.path.basename(folder)}: {name}: {what}')
        count = equal + differ + missing
        print(f'{os.path.basename(folder)}: {count} modules, {equal} equal byte for byte, {differ} differ, {missing} not '
              'in the set' + ('' if count else ': an empty folder'))
        total = [t + n for t, n in zip(total, (count, equal, differ, missing))]
        total[3] += not count  # an empty recording proves nothing
    print(f'all: {total[0]} modules of {len(keys)} translations, {total[1]} equal, {total[2]} differ, {total[3]} missing '
          f'({len(ours)} translations in the set)')
    return 1 if total[2] or total[3] or not keys else 0


def storage_records(data):
    """The records of a storage of NativeXRenderer (storage_reader.cpp), one after another as bytes."""
    magic, version, state_size, _ = struct.unpack_from('<4I', data)
    if magic != 0x53504E58 or version != 2:
        return
    at = 16
    while at < len(data):
        tag = data[at:at + 1]
        if tag == b'S' and at + 14 <= len(data):
            size = 14 + 4 * struct.unpack_from('<I', data, at + 2)[0]
        elif tag == b'T':
            size = 18
        elif tag == b'P':
            size = 33 + state_size
        else:
            return
        if at + size > len(data):
            return
        yield data[at:at + size]
        at += size


def merge(args):
    files = []
    for path in args.inputs:
        if os.path.isdir(path):
            for folder, _folders, names in os.walk(path):
                files += [os.path.join(folder, n) for n in sorted(names) if n.endswith('.pipelines')]
        else:
            files.append(path)
    seen, header, read = {}, None, 0
    for path in files:
        data = open(path, 'rb').read()
        if len(data) < 16 or (header and data[:16] != header):
            continue
        header = data[:16]
        read += 1
        for record in storage_records(data):
            seen.setdefault(record)
    if not seen:
        print('no storage found')
        return 1
    # The shaders first: NativeXRenderer finds a record's shaders among those before it.
    records = sorted(seen, key=lambda r: b'STP'.index(r[:1]))
    os.makedirs(os.path.dirname(os.path.abspath(args.out)), exist_ok=True)
    with open(args.out, 'wb') as out:
        out.write(header + b''.join(records))
    counts = [sum(r[:1] == tag for r in records) for tag in (b'S', b'T', b'P')]
    print('%s: %d shaders, %d translations, %d pipelines of %d storages' % ((args.out,) + tuple(counts) + (read,)))
    return 0


# ---- every shader of the game's files ----

# The formats a vertex fetch may have (translate/microcode.cpp).
VERTEX_FORMATS = (6, 7, 16, 17, 25, 26, 31, 32, 33, 34, 35, 36, 37, 38, 57)


def scan_containers(blob):
    """The microcode of every compiled shader in a block of the game's data: (type, microcode). A container begins with
    102A1100 (pixel) or 102A1101 (vertex), then big endian words: the size of its header part, the size of its microcode
    part, 0, two tables, and where the shader's own words are, which begin with the microcode's place and size."""
    at = blob.find(b'\x10\x2a\x11')
    while at >= 0:
        if blob[at + 3:at + 4] in (b'\0', b'\1') and at + 36 <= len(blob):
            header, code, zero, _, _, shader = struct.unpack_from('>6I', blob, at + 4)
            if not zero and shader + 8 <= header and at + header + code <= len(blob):
                place, size = struct.unpack_from('>2I', blob, at + shader)
                if size and size % 12 == 0 and place + size <= code:
                    start = at + header + place
                    yield 1 - blob[at + 3], blob[start:start + size]
        at = blob.find(b'\x10\x2a\x11', at + 1)


def vertex_fetches(microcode):
    """The byte offsets of the vertex fetch instructions of a program. A control flow instruction that runs others names
    their place and which of them are fetches (translate/microcode.h)."""
    words = struct.unpack('>%dI' % (len(microcode) // 4), microcode)
    found, end, pair = [], len(words) // 3, 0
    while pair < end:
        a, b, c = words[3 * pair:3 * pair + 3]
        for low, high in ((a, b & 0xFFFF), (b >> 16 | (c & 0xFFFF) << 16, c >> 16)):
            if high >> 12 not in (1, 2, 3, 4, 5, 6, 13, 14):
                continue
            place, count, sequence = low & 0xFFF, low >> 12 & 7, low >> 16 & 0xFFF
            if count:
                end = min(end, place)
            for i in range(count):
                at = 3 * (place + i)
                if sequence >> 2 * i & 1 and at + 3 <= len(words) and words[at] & 0x1F == 0:
                    found.append(4 * at)
        pair += 1
    return found


def files(args):
    import random
    import xxhash
    reference = os.path.join(main_root(), 'local', 'reborn-0814')
    sys.path.insert(0, os.path.join(reference, 'tools'))
    import fbrb_extract
    data = open(args.known, 'rb').read()
    header, known = data[:16], [r for r in storage_records(data) if r[:1] in (b'S', b'T')]
    shaders = {}  # (type, hash): microcode
    for r in known:
        if r[:1] == b'S':
            shaders[r[1], struct.unpack_from('<Q', r, 6)[0]] = r[14:]
    blobs = []
    for folder, _folders, names in os.walk(os.path.join(reference, 'input', 'pkg')):
        for name in sorted(names):
            if name.endswith('.fbrb') and os.path.basename(folder) != 'vo' and 'sounds' not in name:
                _version, entries, content = fbrb_extract.read(os.path.join(folder, name))
                blobs += [content[e['offset']:e['offset'] + e['size']] for e in entries if 'Shader' in e['type']]
    image = os.path.join(main_root(), 'local', 'image.bin')
    if os.path.exists(image):
        blobs.append(open(image, 'rb').read())
    containers, programs = 0, set()
    for blob in blobs:
        for program in scan_containers(blob):
            containers += 1
            programs.add(program)
    filled = [m[at:at + 12] for (kind, _), m in sorted(shaders.items()) if kind == 0 for at in vertex_fetches(m)]
    draw = random.Random(args.seed)
    count = [0, 0]
    new_pixels = 0
    for kind, microcode in sorted(programs):
        count[kind] += 1
        if kind == 1:
            key = 1, xxhash.xxh3_64_intdigest(microcode)
            new_pixels += key not in shaders
            shaders[key] = microcode
            continue
        for _ in range(args.declarations):
            m = bytearray(microcode)
            for at in vertex_fetches(microcode):
                own, real = struct.unpack_from('>3I', m, at), struct.unpack('>3I', draw.choice(filled))
                # Its own: the opcode, the registers and the component of the index, and the predicate. From a real one:
                # the constant, the swizzle, the format, the stride and the offset.
                keep = 0xC007FFFF, 0x80000000, 0x80000000
                if args.wild:
                    swizzle = sum(draw.choice((0, 1, 2, 3, 4, 5, 7)) << 3 * i for i in range(4))
                    real = real[0], (swizzle | draw.getrandbits(3) << 12 | draw.choice(VERTEX_FORMATS) << 16 |
                                     draw.choice((0, 0, draw.getrandbits(6))) << 24 | real[1] & 1 << 30), real[2]
                struct.pack_into('>3I', m, at, *(o & k | r & ~k & 0xFFFFFFFF for o, r, k in zip(own, real, keep)))
            shaders[0, xxhash.xxh3_64_intdigest(bytes(m))] = bytes(m)
    with open(args.out, 'wb') as out:
        out.write(header)
        for (kind, hash_), m in sorted(shaders.items()):
            out.write(b'S' + struct.pack('<BIQ', kind, len(m) // 4, hash_) + m)
        out.write(b''.join(r for r in known if r[:1] == b'T'))
    print(f'{containers} shaders in the game files: {count[0]} vertex programs, {count[1]} pixel programs, {new_pixels} of '
          f'the pixel programs in no known storage')
    print(f'{args.out}: {len(shaders)} shaders, {len(filled)} filled in vertex fetches to choose from')
    return 0


def beside_the_reference(name, again):
    """A program of setup/build_setup.py, built when it is not there. Its path, or None."""
    tool = os.path.join(ROOT, 'build', 'shader_setup', name + '.exe')
    script = os.path.join(HERE, 'setup', 'build_setup.py')
    if (again or not os.path.exists(tool)) and subprocess.run([sys.executable, '-I', script, '--only', name]).returncode:
        return None
    return tool


def pipelines(args):
    tool = beside_the_reference('bf_compare_pipelines', args.build)
    return subprocess.run([tool, str(args.random)] + args.inputs).returncode if tool else 1


def both(args):
    tool = beside_the_reference('bf_both_translators', args.build)
    if not tool:
        return 1
    command = [tool, '--config', args.config, '--out', args.out, '--forms', str(args.forms), '--seed', str(args.seed),
               '--threads', str(args.threads)]
    if args.modules:
        command += ['--modules', args.modules]
    return subprocess.run(command + args.inputs).returncode


def setup(args):
    if args.tool == 'sdk':
        tool = beside_the_reference('bf_shader_setup', args.build)
    else:
        sys.path.insert(0, os.path.join(HERE, 'setup'))
        import our_build
        tool = os.path.join(our_build.OUT, 'bf_make_set' + ('.exe' if os.name == 'nt' else ''))
        if args.build or not os.path.exists(tool):
            tool = our_build.make_set()
    if not tool:
        return 1
    return subprocess.run([tool, '--config', args.config, '--out', args.out] + args.inputs).returncode


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest='action', required=True)
    p = sub.add_parser('dump')
    p.add_argument('--name', required=True)
    p.add_argument('--what', default='match', choices=['match', 'vehicles', 'high', 'low', 'menu'])
    p.add_argument('--map', default='wake', choices=['wake', 'guadalcanal', 'iwo', 'coral'])
    p.add_argument('--profile', default='new', choices=['new', 'plain', 'ultra'], help='of high and low (views.py)')
    p.add_argument('--seconds', type=int, default=200, help='of match, vehicles and menu')
    p = sub.add_parser('config')
    p.add_argument('--scale', type=float, required=True)
    p.add_argument('--scale-y', type=float, help='the scale down, when it is not the scale across')
    p.add_argument('--spirv', default='1.5', choices=sorted(SPIRV_VERSIONS), help='1.0 on Vulkan 1.0, 1.3 on 1.1')
    p.add_argument('--range-mb', type=int, default=512, help='maxStorageBufferRange in MB: 512, 256 or 128')
    p.add_argument('--no-clip-distance', action='store_true')
    p.add_argument('--no-preserve', action='store_true', help='no kept NaNs (only SPIR-V 1.5 has them)')
    p.add_argument('--soft-shadow', type=int, default=0, help="the soft shadows' fetch constant, below 0 for off")
    p.add_argument('--no-quads', action='store_true', help="the ground's quad predication off (a test)")
    p.add_argument('--no-clamp', action='store_true', help='the relative index clamp off (a test)')
    p.add_argument('--no-mask', action='store_true', help='the guest address mask off (a test)')
    p.add_argument('--ours', action='store_true', help="our program's own format, for a set of our tool")
    p.add_argument('--out', required=True)
    p = sub.add_parser('setup')
    p.add_argument('--config', required=True)
    p.add_argument('--out', required=True)
    p.add_argument('--tool', default='ours', choices=['ours', 'sdk'])
    p.add_argument('--build', action='store_true', help='build the tool again, also when it is there')
    p.add_argument('inputs', nargs='+')
    p = sub.add_parser('merge')
    p.add_argument('--out', required=True)
    p.add_argument('inputs', nargs='+')
    p = sub.add_parser('files')
    p.add_argument('--known', required=True, help='a storage with vertex shaders as draws had them (merge)')
    p.add_argument('--declarations', type=int, default=4)
    p.add_argument('--wild', action='store_true', help='vertex formats that no declaration of the game has')
    p.add_argument('--seed', type=int, default=1)
    p.add_argument('--out', required=True)
    p = sub.add_parser('both')
    p.add_argument('--config', required=True)
    p.add_argument('--out', required=True, help='the report, one line for each shader or form that is not equal')
    p.add_argument('--forms', type=int, default=0, help='forms drawn at random for each shader')
    p.add_argument('--seed', type=int, default=1)
    p.add_argument('--threads', type=int, default=6)
    p.add_argument('--modules', default='', help='a folder for both modules of the first that differ')
    p.add_argument('--build', action='store_true', help='build the program again, also when it is there')
    p.add_argument('inputs', nargs='+')
    p = sub.add_parser('compare')
    p.add_argument('--set', required=True)
    p.add_argument('inputs', nargs='+')
    p = sub.add_parser('pipelines')
    p.add_argument('--random', type=int, default=200000)
    p.add_argument('--build', action='store_true', help='build the program again, also when it is there')
    p.add_argument('inputs', nargs='*')
    args = ap.parse_args()
    if args.action == 'dump':
        return dump(args)
    if args.action == 'config':
        with open(args.out, 'w', newline='\n') as f:
            f.write(config_of(args))
        return 0
    return {'setup': setup, 'merge': merge, 'files': files, 'both': both, 'compare': compare,
            'pipelines': pipelines}[args.action](args)


if __name__ == '__main__':
    sys.exit(main())
