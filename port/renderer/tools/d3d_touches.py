"""T-0020: what each Direct3D entry point the engine calls reads and writes in the device.

    python -I port/renderer/tools/d3d_touches.py [out.tsv]

For every row of data/platform.tsv in the group d3d that is a library function, read its instructions (through
scripts/fn.py, from the reference in local/), follow the registers that hold the device pointer (r3 at entry and
its copies), and list the device fields it stores to and loads from, with those of the library functions it
hands the device to in r3 (six calls deep), by name (the layout of XDK 2.0.7978, as read
in Reborn's docs/native-x-renderer-bf1943.md section 3 and checked here instruction by instruction) or by the
Xenos register of the shadow group the offset falls in. Also lists the library functions it calls.

The walk is straight through the instructions, not along the branches: a field written on one path only still
shows. A device pointer kept in memory and loaded again is not followed. So the columns are a lower bound of
what a function touches, and a field a function names is certain (it is in the instructions).

Output columns: address, name, kind, sites, runs, dev, writes, reads, calls. dev is yes when r3 is the device: the
name says so, or an offset from r3 lies past every resource object (1152 and up). When it is no, writes and reads
are plain offsets from the object that came in r3.
"""
import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.normpath(os.path.join(HERE, '..', '..', '..'))
sys.path.insert(0, os.path.join(ROOT, 'scripts'))
import bflib  # noqa: E402
import fn  # noqa: E402

# Shadow register groups of the device: (offset, first register, count). Reborn's profile for this game.
GROUPS = [(10368, 0x2000, 16), (10444, 0x2100, 21), (10528, 0x2180, 5), (10548, 0x2200, 12),
          (10596, 0x2280, 21), (10680, 0x2300, 38), (10832, 0x2380, 8)]

# Named fields outside the register shadow: (first offset, end offset, name). Arrays name their element size.
FIELDS = [
    (0, 8, 'dirty_vs_constants'), (8, 16, 'dirty_ps_constants'), (16, 24, 'dirty_state'),
    (24, 32, 'dirty_fetch'), (32, 40, 'dirty_misc'), (40, 48, 'dirty_tile'),
    (48, 52, 'cb_write'), (52, 56, 'cb_end'), (56, 60, 'cb_threshold'),
    (1152, 1920, 'fetch_constants[24]'), (1920, 6016, 'vs_constants[16]'), (6016, 10112, 'ps_constants[16]'),
    (10112, 10128, 'vs_bool_constants'), (10128, 10144, 'ps_bool_constants'), (10144, 10368, 'loop_constants'),
    (10436, 10440, 'PA_SC_WINDOW_SCISSOR_TL'), (10440, 10444, 'PA_SC_WINDOW_SCISSOR_BR'),
    (10888, 10892, 'thread_owner'), (10896, 10900, 'write_back_block'), (10900, 10904, 'swap_block'),
    (10908, 10912, 'fence_counter'), (10912, 10916, 'deferred_fence_mask'), (10920, 10924, 'gpr_allocation'),
    (10928, 10932, 'fence_inserted'), (10932, 10936, 'predication_copy'), (10936, 10940, 'predication_copy2'),
    (10940, 10941, 'flags0'), (10941, 10942, 'flags1'), (10942, 10943, 'flags2'), (10943, 10944, 'flags3'),
    (11824, 11828, 'vertex_declaration'), (11840, 11856, 'patched_strides[1]'),
    (11860, 11864, 'packed_render_state'), (11864, 11868, 'scissor_test_enable'),
    (11868, 11884, 'rt_color_masks[4]'), (11884, 11888, 'depth_enable'), (11888, 11892, 'stencil_enable'),
    (11958, 11984, 'sampler_bytes_a[1]'), (11984, 12010, 'sampler_bytes_b[1]'),
    (12130, 12260, 'visibility_select[1]'),
    (12444, 12448, 'index_buffer'), (12448, 12464, 'render_targets[4]'), (12464, 12468, 'depth_stencil'),
    (12468, 12532, 'vertex_buffers[4]'), (12536, 12552, 'stream_strides[1]'), (12552, 12656, 'textures[4]'),
    (12656, 12680, 'viewport[4]'), (12680, 12684, 'viewport_flag'), (12684, 12700, 'scissor_rect[4]'),
    (12700, 12704, 'pixel_shader'), (12704, 12708, 'vertex_shader'),
    (12716, 12720, 'predication_mask'), (12720, 12724, 'predication_12720'), (12724, 12728, 'predication_active'),
    (12728, 12732, 'tiling_12728'), (12732, 12736, 'tiling_reference_surface'),
    (12736, 12756, 'tiling_saved_targets[4]'), (12756, 12760, 'tile_count'), (12760, 13000, 'tile_rects[16]'),
    (13000, 13188, 'tile_corners[8]'), (13188, 13196, 'tile_extents[4]'), (13196, 13200, 'tiling_flags'),
    (13200, 13232, 'tiling_clear_values[4]'), (13232, 13236, 'tiling_recording'),
    (13248, 13368, 'extents_records[4]'), (13368, 13444, 'tiling_header[4]'),
    (13444, 13448, 'inline_end'), (13448, 13452, 'inline_data'), (13456, 13460, 'inline_dwords'),
    (13516, 13520, 'recorded_command_buffer'), (13524, 13532, 'deferred_fence_list[4]'),
    (13596, 13600, 'present_interval'), (13640, 13780, 'scaler_parameters[4]'),
    (13780, 14824, 'gpr_buffers[4]'), (14844, 14912, 'front_buffer_copy[4]'), (14912, 14916, 'segment_minimum'),
    (14928, 14932, 'segment_start'), (14944, 14972, 'critical_section[4]'), (16560, 16564, 'present_count'),
]

REG_NAMES = {}


def load_register_names():
    path = os.path.join(bflib.local_dir(), 'sdk', 'include', 'rex', 'graphics', 'register_table.inc')
    if not os.path.exists(path):
        return
    for line in open(path, encoding='utf-8', errors='replace'):
        m = re.match(r'XE_GPU_REGISTER\((0x[0-9A-Fa-f]+), \w+, (\w+)\)', line.strip())
        if m:
            REG_NAMES[int(m.group(1), 16)] = m.group(2)


def field(off):
    for base, reg, n in GROUPS:
        if base <= off < base + 4 * n:
            r = reg + (off - base) // 4
            return '%s(%04X)' % (REG_NAMES.get(r, 'reg'), r)
    for s, e, name in FIELDS:
        if s <= off < e:
            m = re.match(r'(\w+)\[(\d+)\]$', name)
            if m:
                return '%s[%d]' % (m.group(1), (off - s) // int(m.group(2)))
            return name if off == s else '%s+%d' % (name, off - s)
    return '+%d' % off


STORE = re.compile(r'^(stw|stwu|stb|stbu|sth|sthu|std|stdu|stfs|stfd|stwx|stmw|stvx|stvx128)\s')
LOADOP = re.compile(r'^(lwz|lwzu|lbz|lbzu|lhz|lha|ld|lfs|lfd|lwa|lmw)\s')
MEMOP = re.compile(r'(-?\d+)\((r\d+)\)')
BRANCH = re.compile(r'^(bl|b)\s+0x([0-9a-fA-F]{8})')
NO_DEST = re.compile(r'^(st|cmp|b|tw|td|dcb|sync|lwsync|eieio|isync|mtctr|mtlr|mtspr|mtcrf|mtmsr|stvx|nop)')


LIB_LO, LIB_HI = 0x82160000, 0x821805F0


def walk(ctx, addr):
    """Own touches of one function: (writes, reads, calls, callees given the device in r3).

    writes and reads are offsets from the pointer that came in r3, in the order first seen.
    """
    dev = {'r3'}
    writes, reads, calls, passes = [], [], [], []
    for ea, text in fn.instructions(ctx, addr):
        ins = text.split(';')[0].strip()
        op = ins.split()[0] if ins else ''
        args = ins[len(op):].strip().split(',') if ins else []
        m = MEMOP.search(ins)
        if m and m.group(2) in dev and (STORE.match(ins) or LOADOP.match(ins)):
            off = int(m.group(1))
            bucket = writes if STORE.match(ins) else reads
            if off not in bucket:
                bucket.append(off)
        b = BRANCH.match(ins)
        if b:
            tgt = int(b.group(2), 16)
            label = ctx.name(tgt) or 'fn_%08X' % tgt
            helper = label.startswith(('__save', '__rest'))
            tail = op == 'b' and not (addr <= tgt < addr + 0x2000)
            if (op == 'bl' or tail) and not helper:
                if label not in calls and tgt != addr:
                    calls.append(label)
                if 'r3' in dev and LIB_LO <= tgt < LIB_HI and tgt not in passes and tgt != addr:
                    passes.append(tgt)
            if op == 'bl' and not helper:
                for r in range(3, 13):
                    dev.discard('r%d' % r)
            continue
        if op == 'mr' and len(args) == 2:
            d, s = args[0].strip(), args[1].strip()
            if s in dev:
                dev.add(d)
            else:
                dev.discard(d)
            continue
        if op and not NO_DEST.match(op) and args and re.match(r'^r\d+$', args[0].strip()):
            dev.discard(args[0].strip())
    return writes, reads, calls, passes


def touches(ctx, addr, memo, depth=0):
    """Offsets written and read through r3 by a function and by the library functions it hands r3 to."""
    if addr in memo:
        return memo[addr]
    memo[addr] = ([], [], [], [])
    w, rd, c, passes = walk(ctx, addr)
    w, rd = list(w), list(rd)
    if depth < 6:
        for t in passes:
            w2, r2, _, _ = touches(ctx, t, memo, depth + 1)
            w += [x for x in w2 if x not in w]
            rd += [x for x in r2 if x not in rd]
    memo[addr] = (w, rd, c, passes)
    return memo[addr]


def is_device(name, offsets):
    """r3 is the device when the name says so or an offset lies past every resource object (1152 and up)."""
    return name.startswith(('D3DDevice_', 'Direct3D_', 'd3d_')) or any(o >= 1152 for o in offsets)


def labels(offsets, dev):
    out = []
    for o in offsets:
        x = field(o) if dev else '+%d' % o
        if x not in out:
            out.append(x)
    return ' '.join(out)


def main():
    out = sys.argv[1] if len(sys.argv) > 1 else os.path.join(HERE, '..', 'touches.tsv')
    load_register_names()
    ctx = fn.Context()
    rows = fn.read_tsv(os.path.join(ROOT, 'data', 'platform.tsv'))
    memo = {}
    with open(out, 'w', encoding='utf-8', newline='\n') as f:
        f.write('\t'.join(['address', 'name', 'kind', 'sites', 'runs', 'dev', 'writes', 'reads', 'calls']) + '\n')
        for r in rows:
            if r['group'] != 'd3d':
                continue
            a = int(r['address'], 16)
            if r['kind'] != 'library':
                f.write('\t'.join([r['address'], r['name'], r['kind'], r['call_sites'], r['runs'], '', '', '',
                                   '']) + '\n')
                continue
            w, rd, c, _ = touches(ctx, a, memo)
            dev = is_device(r['name'], w + rd)
            f.write('\t'.join([r['address'], r['name'], r['kind'], r['call_sites'], r['runs'],
                               'yes' if dev else 'no', labels(w, dev), labels(rd, dev), ' '.join(c)]) + '\n')
    print('wrote', out)


if __name__ == '__main__':
    main()
