"""Compare the machine code the two runtimes give, function by function (task T-0098).

  python -I port/runtime/tests/compare_code.py [--jobs N]

Both sides must be compiled first, as the generator dealt the functions out and without a profile: BF_GAME_ORDER=generator
BF_PROFILE=none, runtime_build.py compile --side compare, and the same with --side sdk. In the program's own order the
functions have others merged into them, and nothing would be the same. BF_GAME_CODE says which form of the game's code. A function counts as the same when its instructions and the symbols
they reach are equal, with the few names the runtimes give to the same thing mapped to one word. The functions that
differ are listed by what they use, in build/runtime/<platform>/code_compare_<form>.tsv: those are the ones that need
the runs of differential_run.py.
"""
import argparse
import collections
import concurrent.futures
import os
import re
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(os.path.dirname(HERE), 'build'))
import runtime_build as build  # noqa: E402

LABEL = re.compile(r'^(?:[0-9a-fA-F]+ )?<(.+)>:$')
TARGET = re.compile(r'\b(?:0x)?[0-9a-fA-F]+ (<[^>]+>)')
RELOCATION = re.compile(r'(?:IMAGE_REL_AMD64_\w+|R_X86_64_\w+)\s+(\S+)')
# The same thing under the link names of the two runtimes.
SAME = (
    (re.compile(r'ResolveIndirectFunction|ResolveFunction'), 'the resolver'),
    (re.compile(r'HostToGuest@|kHostToGuestRound'), 'the table of host rounding'),
    (re.compile(r'GuestToHost@|kGuestToHostRound'), 'the table of guest rounding'),
    (re.compile(r'QueryGuestTickCount'), 'the time base'),
    (re.compile(r'global_handler'), 'the device bus'),
    (re.compile(r'CheckLoad'), 'a device load'),
    (re.compile(r'CheckStore'), 'a device store'),
    (re.compile(r'mmio_slots|device_slots'), 'the device slots'),
    (re.compile(r'MMIONarrowStore|narrow_device_store'), 'a narrow device store'),
    (re.compile(r'\?Trap@|\?trap@'), 'the trap'),
    (re.compile(r'GetJumpBuffer|jump_buffer'), 'the jump buffer'),
    (re.compile(r'LongJump|long_jump'), 'the long jump'),
    (re.compile(r'VectorMaskL|mask_left'), 'the left mask table'),
    (re.compile(r'VectorMaskR|mask_right'), 'the right mask table'),
    (re.compile(r'VectorShiftTableL|shift_left@'), 'the left shift table'),
    (re.compile(r'VectorShiftTableR|shift_right@'), 'the right shift table'),
)
# What in the generated text can give different instructions for the same result.
CAUSES = ('simde_mm_vctsxs', 'simde_mm_vctuxs', 'simde_mm_cvtepu32_ps_', 'simde_mm_perm_epi8_', 'simde_mm_vsr(',
          'simde_mm_sllv_epi16', 'simde_mm_sllv_epi8', 'simde_mm_sllv_epi32', 'simde_mm_permute_ps',
          'simde_mm_adds_epu32', 'simde_mm_avg_epi', 'simde_mm_cmpgt_epu16', 'ppc_trap', 'ppc_setjmp',
          'REX_MM_', 'REX_GPU_', 'REX_APU_', 'setFromMask', 'SetFromMask', 'VectorMask', 'VectorShiftTable',
          'loadFromHost', 'storeFromGuest', 'LoadFromHost', 'StoreToHost', 'Log2Estimate', 'PackD3D', 'StoreVector',
          'Saturating<', 'PermuteBytes', 'Convert<', 'ConvertSaturate<', 'ShiftRightBits', 'ShiftLeftLanes<',
          'CompareGreater<', 'Average<', 'AddSaturate<', 'FlushMode')


# A function of a register class that stayed a call. The classes have the same names in both namespaces.
MEMBER = re.compile(r'\?(\w+)@(\w+)@(?:ppc@rex|runtime@bf)@@')


def one_symbol(name):
    for pattern, word in SAME:
        if pattern.search(name):
            return word
    member = MEMBER.search(name)
    return '%s of %s' % member.groups() if member else name


def functions_of(objdump, path):
    """{function: its instructions and relocation targets} of one object."""
    text = subprocess.run([objdump, '-d', '-r', '--no-show-raw-insn', '--no-leading-addr', path],
                          capture_output=True, text=True, check=True, errors='replace').stdout
    out, name, body = {}, None, []
    for raw in text.splitlines():
        line = raw.strip()
        if not line or line.startswith('Disassembly of section'):
            continue
        label = LABEL.match(line)
        if label:
            if name:
                out[name] = body
            name, body = label.group(1), []
            continue
        if name is None:
            continue
        relocation = RELOCATION.search(line)
        if relocation:
            body.append('-> ' + one_symbol(relocation.group(1)))
            continue
        line = line.split('#')[0].strip()
        line = TARGET.sub(r'\1', line)
        line = re.sub(r'<([^>+]+)(\+0x[0-9a-fA-F]+)?>', lambda m: '<%s%s>' % (one_symbol(m.group(1)),
                                                                              m.group(2) or ''), line)
        body.append(re.sub(r'\s+', ' ', line))
    if name:
        out[name] = body
    for lines in out.values():
        while lines and re.match(r'(nop|int3|data16)', lines[-1]):
            lines.pop()
    return out


def without_pool_offsets(lines):
    """The constant pool of an object is laid out by what else the object holds, so offsets into it move."""
    out = list(lines)
    for i in range(1, len(out)):
        if out[i] == '-> .rdata':
            out[i - 1] = re.sub(r'-?(0x[0-9a-fA-F]+)?\(%rip\)', '(pool)', out[i - 1])
    return out


def generated_bodies(source):
    with open(source, encoding='utf-8') as inp:
        text = inp.read()
    parts = re.split(r'(?m)^DEFINE_REX' + r'_FUNC\((\w+)\)', text)
    return dict(zip(parts[1::2], parts[2::2]))


def compare_one(objdump, source):
    ours = functions_of(objdump, build.object_path('compare', source))
    sdk = functions_of(objdump, build.object_path('sdk', source))
    bodies = generated_bodies(source)
    same, different = 0, []
    for name, body in bodies.items():
        key = '__imp__' + name
        if key not in ours or key not in sdk:
            different.append((name, 'not found'))
        elif ours[key] == sdk[key]:
            same += 1
        elif without_pool_offsets(ours[key]) == without_pool_offsets(sdk[key]):
            different.append((name, 'only the offset into the constant pool'))
        else:
            causes = [c.rstrip('(<') for c in CAUSES if c in body]
            different.append((name, '+'.join(causes) or 'other'))
    return same, different


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--jobs', type=int, default=6)
    args = parser.parse_args()
    os.environ.update(BF_GAME_ORDER='generator', BF_PROFILE='none')
    sources = [s for s in build.generated_sources() if '_recomp.' in os.path.basename(s)]
    objdump = build.tool('llvm-objdump')
    same, different = 0, []
    with concurrent.futures.ThreadPoolExecutor(max_workers=args.jobs) as pool:
        for count, rows in pool.map(lambda s: compare_one(objdump, s), sources):
            same += count
            different += rows
    table = os.path.join(build.OUT, 'code_compare_%s.tsv' % build.form())
    with open(table, 'w', encoding='utf-8', newline='\n') as out:
        for name, cause in sorted(different):
            out.write('%s\t%s\n' % (name, cause))
    print('%d functions: %d with the same machine code, %d different' % (same + len(different), same,
                                                                        len(different)))
    for cause, count in collections.Counter(c for _, c in different).most_common(40):
        print('%6d  %s' % (count, cause))
    return 0


if __name__ == '__main__':
    sys.exit(main())
