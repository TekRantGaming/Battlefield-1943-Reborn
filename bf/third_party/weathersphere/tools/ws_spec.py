# SPDX-License-Identifier: MIT OR Apache-2.0
# WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE-MIT, LICENSE-APACHE and NOTICE.
"""WeatherSphere's spec generator: the constant blocks of spec/blocks/*.toml into each language.

    python tools/ws_spec.py            write the generated files
    python tools/ws_spec.py --check    write nothing; exit 1 when a generated file is not what the spec makes
    python tools/ws_spec.py --list     print each block's fields with their std140 offsets and sizes

For each spec/blocks/<name>.toml it writes:
    shaders/vulkan/blocks/<name>.glsl       the GLSL block declaration (std140), for shaders/manifest.txt
    include/weathersphere/blocks/<name>.h   the C/C++ struct, with static asserts on its size and every offset
and, for all blocks together:
    crates/weathersphere-core/src/blocks.rs the Rust structs (#[repr(C)]), with tests on their size and offsets

The spec describes a block as it is: its fields in their order, never reordered. A field is one or more vec4 (or
uvec4): std140 puts each at the next 16 bytes, so a block's offsets are the running sum of its fields' vec4 counts, the
same in GLSL, C and Rust. The generator checks that sum against the block's `size`.

The format (TOML, read with Python's tomllib: Python 3.11 or later, nothing else):

    [block]
    glsl = "SkyConstants"            the GLSL block's name
    c = "WsSkyConstants"             the C struct's name
    rust = "SkyConstants"            the Rust struct's name
    set = 0                          its descriptor set and binding (GLSL)
    binding = 0
    size = 7792                      its size in bytes (checked)
    doc = "..."                      what it is
    glsl_comments = true             the GLSL lines carry the fields' docs as comments (false: no comments in GLSL)
    comment_column = 29              where those comments start (at least two spaces after the declaration)

    [[field]]                        one a field, in the block's order
    name = "inv"                     its name in C and Rust (and GLSL unless `glsl` says otherwise)
    type = "vec4"                    vec4 (C float[4], Rust [f32; 4]) or uvec4 (uint32_t[4], [u32; 4]); default vec4
    count = 3                        how many (default 1): C float inv[3][4], Rust [[f32; 4]; 3], GLSL vec4 inv[3]
    glsl = ["inv0", "inv1", "inv2"]  its GLSL name, or names: a list declares `count` single vec4s instead of an array
    doc = "..."                      what it holds ("\\n" continues the GLSL comment on a line of its own)
    same_line = true                 GLSL: declared on the line before's declaration (sharing its comment)
    comment_column = 26              this line's comment column, where it is not the block's
    ext = "sky.common_block.1"       an extension slot: room for a program's own fields (see below)
    default = "bolt"                 an extension slot's own field when the program puts none there: its name (with
                                     `doc`), in GLSL, C and Rust

An extension slot keeps a place in the block for fields that are not WeatherSphere's, so the layout stays the same for
every program. In GLSL it is the line `//@ext <ext> else <default>`: cmake/embed_glsl.cmake puts the program's piece of
that name there, or the default when it gives none: the slot's own field (`default`, as `vec4 <default>[count]` with
its `doc`), or else the slot as `vec4 <name>[count]`. In C it is the macro WS_<FILE>_<NAME> (WS_SKY_CONSTANTS_EXT_1),
which a program may define before including the header to its own fields of exactly the slot's size (the offsets
asserted after it fail otherwise); its default is `float <default or name>[count][4];` (`[4]` for one). In Rust it is
the field `<default or name>`, `[f32; 4]` or `[[f32; 4]; count]`.
"""
import argparse
import os
import sys

try:
    import tomllib
except ImportError:  # (Python before 3.11)
    tomllib = None

ROOT = os.path.normpath(os.path.join(os.path.dirname(os.path.abspath(__file__)), '..'))
SPEC = os.path.join(ROOT, 'spec', 'blocks')
GLSL_DIR = os.path.join(ROOT, 'shaders', 'vulkan', 'blocks')
C_DIR = os.path.join(ROOT, 'include', 'weathersphere', 'blocks')
RUST = os.path.join(ROOT, 'crates', 'weathersphere-core', 'src', 'blocks.rs')

LICENCE = ('SPDX-License-Identifier: MIT OR Apache-2.0',
           'WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE-MIT, LICENSE-APACHE and NOTICE.')
TYPES = {'vec4': ('float', 'f32'), 'uvec4': ('uint32_t', 'u32')}


class SpecError(Exception):
    pass


def load(path):
    with open(path, 'rb') as f:
        d = tomllib.load(f)
    stem = os.path.splitext(os.path.basename(path))[0]
    b = d.get('block') or {}
    for k in ('glsl', 'c', 'rust', 'size'):
        if k not in b:
            raise SpecError('%s: [block] needs %s' % (path, k))
    fields, off, names, glsl_names = [], 0, set(), set()
    for i, f in enumerate(d.get('field') or []):
        where = '%s: field %d (%s)' % (path, i, f.get('name'))
        if 'name' not in f:
            raise SpecError(where + ': no name')
        t = f.get('type', 'vec4')
        if t not in TYPES:
            raise SpecError(where + ': type %s (vec4 or uvec4)' % t)
        count = int(f.get('count', 1))
        if count < 1:
            raise SpecError(where + ': count under 1')
        g = f.get('glsl', f['name'])
        if isinstance(g, list) and len(g) != count:
            raise SpecError(where + ': %d GLSL names for a count of %d' % (len(g), count))
        if f.get('ext') and (f.get('same_line') or 'glsl' in f or t != 'vec4'):
            raise SpecError(where + ': an extension slot is vec4 on a line of its own')
        if f.get('same_line'):
            if not fields or fields[-1].get('ext'):
                raise SpecError(where + ': same_line with no declaration before it')
            if fields[-1]['type'] != t:
                raise SpecError(where + ': same_line with a declaration of another type')
        if f.get('default') and not f.get('ext'):
            raise SpecError(where + ': a default is only for an extension slot')
        if f.get('default') and '\n' in f.get('doc', ''):
            raise SpecError(where + ': an extension slot\'s doc is one line (the default\'s GLSL comment)')
        for n in [f['name']] + ([f['default']] if f.get('default') else []):
            if n in names:
                raise SpecError(where + ': the name %s is given twice' % n)
            names.add(n)
        for n in (g if isinstance(g, list) else [g]):
            if n in glsl_names:
                raise SpecError(where + ': the GLSL name %s is given twice' % n)
            glsl_names.add(n)
        fields.append(dict(f, type=t, count=count, glsl=g, offset=off, bytes=16 * count))
        off += 16 * count
    if off != b['size']:
        raise SpecError('%s: the fields make %d bytes, the block says %d' % (path, off, b['size']))
    return {'stem': stem, 'path': path, 'block': b, 'fields': fields}


def rel(path):
    return os.path.relpath(path, ROOT).replace(os.sep, '/')


# ---- GLSL ----------------------------------------------------------------------------------------------------------
def glsl(spec):
    b, out = spec['block'], []
    col = int(b.get('comment_column', 0))
    comments = b.get('glsl_comments', True)
    lines = []  # [declaration's type, [names], doc, column] or ('ext', field)
    for f in spec['fields']:
        if f.get('ext'):
            lines.append(('ext', f))
            continue
        g = f['glsl']
        decls = g if isinstance(g, list) else [g if f['count'] == 1 else '%s[%d]' % (g, f['count'])]
        if f.get('same_line'):
            lines[-1][1].extend(decls)
            continue
        lines.append([f['type'], list(decls), f.get('doc', ''), int(f.get('comment_column', col))])
    for ln in lines:
        if ln[0] == 'ext':
            f = ln[1]
            n = f.get('default', f['name'])
            d = '  vec4 %s;' % n if f['count'] == 1 else '  vec4 %s[%d];' % (n, f['count'])
            doc = f.get('doc', '') if f.get('default') else ''
            if comments and doc:
                d = d.ljust(max(int(f.get('comment_column', col)), len(d) + 2)) + '// ' + doc.split('\n')[0]
            out.append('//@ext %s else %s' % (f['ext'], d))
            continue
        t, decls, doc, c = ln
        text = '  %s %s;' % (t, ', '.join(decls))
        if comments and doc:
            parts = doc.split('\n')
            at = max(c, len(text) + 2)
            out.append(text.ljust(at) + '// ' + parts[0])
            out.extend(' ' * at + '// ' + p for p in parts[1:])
        else:
            out.append(text)
    head = ['// ' + LICENCE[0], '// ' + LICENCE[1],
            '// Generated from %s by tools/ws_spec.py: do not edit.' % rel(spec['path']),
            '// The %s block (std140, %d bytes) - %s' % (b['glsl'], b['size'], b.get('doc', '').split('\n')[0]),
            '// Lines "//@ext <name> else <default>" are extension slots (cmake/embed_glsl.cmake): a program\'s own '
            'fields, or the default.' if any(f.get('ext') for f in spec['fields']) else None, '']
    body = ['layout(std140, set = %d, binding = %d) uniform %s {' % (b.get('set', 0), b.get('binding', 0), b['glsl'])]
    body += out + ['};']
    return '\n'.join([h for h in head if h is not None] + body) + '\n'


# ---- C -------------------------------------------------------------------------------------------------------------
def c_comment(doc):
    return ' '.join(p.strip() for p in doc.split('\n')) if doc else ''


def macro(spec, f):
    return 'WS_%s_%s' % (spec['stem'].upper(), f['name'].upper())


def c_header(spec):
    b, st = spec['block'], spec['block']['c']
    guard = 'WEATHERSPHERE_BLOCKS_%s_H' % spec['stem'].upper()
    o = ['// ' + LICENCE[0], '// ' + LICENCE[1],
         '// Generated from %s by tools/ws_spec.py: do not edit.' % rel(spec['path']), '//']
    o += ['// %s - %s' % (st, ln) for ln in b.get('doc', '').split('\n')]
    o += ['// It fills the GLSL block %s (std140, %d bytes: shaders/vulkan/blocks/%s.glsl). C or C++.'
          % (b['glsl'], b['size'], spec['stem'])]
    exts = [f for f in spec['fields'] if f.get('ext')]
    if exts:
        o += ['//', '// Extension slots: a program may define each macro below before including this header, to its own '
              'fields', '// of exactly the slot\'s size (the offsets asserted after the slot fail otherwise).']
    o += ['#ifndef ' + guard, '#define ' + guard, '', '#include <stddef.h>', '#include <stdint.h>', '',
          '#ifndef WS_BLOCK_ASSERT', '#ifdef __cplusplus', '#define WS_BLOCK_ASSERT(c, m) static_assert(c, m)', '#else',
          '#define WS_BLOCK_ASSERT(c, m) _Static_assert(c, m)', '#endif', '#endif', '']
    for f in exts:
        n = f.get('default', f['name'])
        dims = '[4]' if f.get('default') and f['count'] == 1 else '[%d][4]' % f['count']
        note = '%d bytes' % f['bytes'] + (': ' + c_comment(f.get('doc', '')) if f.get('default') and f.get('doc') else '')
        o += ['#ifndef ' + macro(spec, f),
              '#define %s float %s%s;  // (%s)' % (macro(spec, f), n, dims, note),
              '#endif']
    if exts:
        o.append('')
    o += ['typedef struct %s %s;' % (st, st), 'struct %s {' % st]
    for f in spec['fields']:
        doc = c_comment(f.get('doc', ''))
        if f.get('ext'):
            line = '  %s  // @%d: extension slot %s, %d bytes' % (macro(spec, f), f['offset'], f['ext'], f['bytes'])
            o.append(line)
            continue
        ct = TYPES[f['type']][0]
        dims = '[4]' if f['count'] == 1 else '[%d][4]' % f['count']
        line = '  %s %s%s;' % (ct, f['name'], dims)
        g = f['glsl']
        names = ', '.join(g) if isinstance(g, list) else g
        note = '@%d' % f['offset'] + ('' if names == f['name'] else ', GLSL ' + names)
        line = line.ljust(32) + '// %s%s' % (note, ': ' + doc if doc else '')
        o.append(line)
    o += ['};', '']
    o.append('WS_BLOCK_ASSERT(sizeof(%s) == %d, "%s: %d bytes (std140)");' % (st, b['size'], st, b['size']))
    for f in spec['fields']:
        if f.get('ext'):
            continue
        o.append('WS_BLOCK_ASSERT(offsetof(%s, %s) == %d, "%s.%s at %d");' % (st, f['name'], f['offset'], st, f['name'],
                                                                             f['offset']))
    o += ['', '#endif  // ' + guard]
    return '\n'.join(o) + '\n'


# ---- Rust ----------------------------------------------------------------------------------------------------------
def rust_doc(doc, indent):
    return [indent + '/// ' + p.strip() if p.strip() else indent + '///' for p in doc.split('\n')] if doc else []


def rust_type(f):
    t = TYPES[f['type']][1]
    return '[%s; 4]' % t if f['count'] == 1 else '[[%s; 4]; %d]' % (t, f['count'])


def rust_zero(f):
    z = '0.0' if f['type'] == 'vec4' else '0'
    return '[%s; 4]' % z if f['count'] == 1 else '[[%s; 4]; %d]' % (z, f['count'])


def rust_name(f):
    return f.get('default', f['name'])


def rust(specs):
    o = ['// ' + LICENCE[0], '// ' + LICENCE[1],
         '// Generated from spec/blocks/*.toml by tools/ws_spec.py: do not edit.', '',
         '//! The renderer\'s constant blocks (std140), as the shaders read them: generated from `spec/blocks`, with the',
         '//! same layout as the GLSL blocks (`shaders/vulkan/blocks`) and the C structs (`include/weathersphere/blocks`).',
         '//! Each field is one or more vec4 (`[f32; 4]`) or uvec4 (`[u32; 4]`), so `#[repr(C)]` lays them out as std140',
         '//! does. The tests below check every size and offset.', '']
    for s in specs:
        b = s['block']
        o += rust_doc(b.get('doc', ''), '')
        o += ['///', '/// The GLSL block `%s` (std140, %d bytes; `spec/blocks/%s.toml`).' % (b['glsl'], b['size'], s['stem']),
              '#[repr(C)]', '#[derive(Clone, Copy, Debug, PartialEq)]', 'pub struct %s {' % b['rust']]
        for f in s['fields']:
            doc = f.get('doc', '')
            if f.get('ext') and f.get('default'):
                doc = ('%s\n\nExtension slot `%s` (%d bytes): this, or a program\'s own fields.'
                       % (f.get('doc', ''), f['ext'], f['bytes']))
            elif f.get('ext'):
                doc = 'Extension slot `%s` (%d bytes): a program\'s own fields, or nothing.' % (f['ext'], f['bytes'])
            g = f['glsl']
            names = ', '.join(g) if isinstance(g, list) else g
            o += rust_doc(doc, '    ')
            if names != f['name'] and not f.get('ext'):
                o += ['    ///', '    /// GLSL: `%s`.' % names]
            o.append('    pub %s: %s,' % (rust_name(f), rust_type(f)))
        o += ['}', '', 'impl %s {' % b['rust'], '    /// Its size in bytes (std140).',
              '    pub const SIZE: usize = %d;' % b['size'], '', '    /// All zero.',
              '    pub const ZERO: Self = Self {']
        o += ['        %s: %s,' % (rust_name(f), rust_zero(f)) for f in s['fields']]
        o += ['    };', '}', '', 'impl Default for %s {' % b['rust'], '    fn default() -> Self {', '        Self::ZERO',
              '    }', '}', '']
    o += ['#[cfg(test)]', 'mod tests {', '    use super::*;', '    use core::mem::{offset_of, size_of};', '']
    for s in specs:
        r = s['block']['rust']
        o += ['    #[test]', '    fn %s_layout() {' % s['stem'],
              '        assert_eq!(size_of::<%s>(), %d);' % (r, s['block']['size'])]
        o += ['        assert_eq!(offset_of!(%s, %s), %d);' % (r, rust_name(f), f['offset']) for f in s['fields']]
        o += ['    }', '']
    o[-1:] = ['}']
    return '\n'.join(o) + '\n'


# ---- main ----------------------------------------------------------------------------------------------------------
def outputs():
    specs = [load(os.path.join(SPEC, n)) for n in sorted(os.listdir(SPEC)) if n.endswith('.toml')]
    files = {}
    for s in specs:
        files[os.path.join(GLSL_DIR, s['stem'] + '.glsl')] = glsl(s)
        files[os.path.join(C_DIR, s['stem'] + '.h')] = c_header(s)
    files[RUST] = rust(specs)
    return specs, files


def read(path):
    try:
        with open(path, 'r', encoding='utf-8', newline='') as f:
            return f.read().replace('\r\n', '\n')
    except FileNotFoundError:
        return None


def main():
    p = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    p.add_argument('--check', action='store_true', help='write nothing; exit 1 when a generated file differs')
    p.add_argument('--list', action='store_true', help="print each block's fields, offsets and sizes")
    p.add_argument('--stamp', help='with --check: touch this file when all is the same (for the build)')
    a = p.parse_args()
    if tomllib is None:
        print('ws_spec: Python 3.11 or later is needed (tomllib)', file=sys.stderr)
        return 2
    try:
        specs, files = outputs()
    except (SpecError, tomllib.TOMLDecodeError) as e:
        print('ws_spec: %s' % e, file=sys.stderr)
        return 1
    if a.list:
        for s in specs:
            print('%s (%s, %d bytes)' % (s['block']['glsl'], s['stem'], s['block']['size']))
            for f in s['fields']:
                print('  %6d %6d  %s%s' % (f['offset'], f['bytes'], f['name'],
                                           '  (ext %s%s)' % (f['ext'], ', default ' + f['default'] if f.get('default') else '')
                                           if f.get('ext') else ''))
        return 0
    bad = 0
    for path, text in sorted(files.items()):
        if read(path) == text:
            continue
        if a.check:
            print('ws_spec: %s is not what the spec makes (run tools/ws_spec.py)' % rel(path), file=sys.stderr)
            bad += 1
            continue
        os.makedirs(os.path.dirname(path), exist_ok=True)
        with open(path, 'w', encoding='utf-8', newline='\n') as f:
            f.write(text)
        print('wrote %s' % rel(path))
    if a.check and not bad and a.stamp:
        with open(a.stamp, 'w') as f:
            f.write('ok\n')
    if a.check:
        print('ws_spec: %d blocks, %d files %s' % (len(specs), len(files), 'the same' if not bad else '- %d differ' % bad))
    return 1 if bad else 0


if __name__ == '__main__':
    sys.exit(main())
