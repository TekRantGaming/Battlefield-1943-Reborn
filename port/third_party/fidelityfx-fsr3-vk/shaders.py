"""The SPIR-V of FSR 3.1's upscaler as the C headers that AMD's source includes. AMD makes them with FidelityFX_SC.exe, a
Windows tool. This does what that tool's way for GLSL does, with glslang. From NativeXRenderer (cmake/
ffx_glsl_permutations.py, MIT, Copyright (c) 2026 Gustavo Garcia).

Each shader has 64 kinds by six options and four forms (waves of 32 or 64, numbers of 16 bits or not). Our upscaler asks
for eight of the 64, see OPTIONS: only those are made, and the others would answer with the first.

make(glslang, out, jobs): writes the headers into out.
"""
import concurrent.futures
import hashlib
import itertools
import os
import struct
import subprocess

HERE = os.path.dirname(os.path.abspath(__file__))
GPU = os.path.join(HERE, 'sdk', 'include', 'FidelityFX', 'gpu')
SHADERS = os.path.join(HERE, 'sdk', 'src', 'backends', 'vk', 'shaders', 'fsr3upscaler')
OPTION = 'FFX_FSR3UPSCALER_OPTION_'
BASE = ['-DFFX_GPU=1', '-DFFX_GLSL=1', '-D%sUPSAMPLE_SAMPLERS_USE_DATA_HALF=0' % OPTION,
        '-D%sACCUMULATE_SAMPLERS_USE_DATA_HALF=0' % OPTION, '-D%sREPROJECT_SAMPLERS_USE_DATA_HALF=1' % OPTION,
        '-D%sPOSTPROCESSLOCKSTATUS_SAMPLERS_USE_DATA_HALF=0' % OPTION, '-D%sUPSAMPLE_USE_LANCZOS_TYPE=2' % OPTION]
# In the order of the bits of AMD's key, with the values that ours asks for (../../renderer/features/temporal/fsr_source.cpp:
# the motion in the view's size and without the jitter, the depth reversed).
OPTIONS = [('REPROJECT_USE_LANCZOS_TYPE', (0, 1)), ('HDR_COLOR_INPUT', (0, 1)), ('LOW_RESOLUTION_MOTION_VECTORS', (1,)),
           ('JITTERED_MOTION_VECTORS', (0,)), ('INVERTED_DEPTH', (1,)), ('APPLY_SHARPENING', (0, 1))]
KINDS = ['CBV', 'TextureSRV', 'TextureUAV', 'BufferSRV', 'BufferUAV', 'Sampler', 'RTAccelerationStructure']


def reflect(spv):
    """The bindings of a module as SPIRV-Reflect sorts them: (kind, name, binding, count, set)."""
    words = struct.unpack('<%dI' % (len(spv) // 4), spv)
    names, decor, nonwritable, types, constants, variables, interface = {}, {}, {}, {}, {}, [], set()
    i = 5
    while i < len(words):
        op, n = words[i] & 0xFFFF, words[i] >> 16
        a = words[i + 1:i + n]
        if op == 15:  # OpEntryPoint: model, id, the name in words, then what it uses
            j = 2
            while j < len(a) and all(a[j] >> shift & 0xFF for shift in (0, 8, 16, 24)):
                j += 1
            interface.update(a[j + 1:])
        elif op == 5:  # OpName
            names[a[0]] = struct.pack('<%dI' % (len(a) - 1), *a[1:]).split(b'\0')[0].decode()
        elif op == 71:  # OpDecorate
            decor.setdefault(a[0], {})[a[1]] = a[2] if len(a) > 2 else True
        elif op == 72 and a[2] == 24:  # OpMemberDecorate NonWritable
            nonwritable.setdefault(a[0], set()).add(a[1])
        elif op in (25, 26, 27, 28, 29, 30, 32):
            types[a[0]] = (op, a)
        elif op == 43:  # OpConstant
            constants[a[1]] = a[2]
        elif op == 59:  # OpVariable: type, id, storage class
            variables.append((a[0], a[1], a[2]))
        i += n
    out = []
    for kind_of, var, storage in variables:
        # What a shader declares and never uses is left out, as AMD's optimised SPIR-V leaves it out: the upscaler binds
        # by these names and knows the ones its passes use.
        d = decor.get(var, {})
        if var not in interface or 34 not in d or 33 not in d:  # DescriptorSet, Binding
            continue
        pointee, count = types[kind_of][1][2], 1
        while types[pointee][0] in (28, 29):  # arrays
            op, t = types[pointee]
            count *= constants.get(t[2], 0) if op == 28 else 0
            pointee = t[1]
        op, t = types[pointee]
        if op == 25 and t[2] != 5:  # an image that is no buffer
            kind = 'TextureSRV' if t[6] == 1 else 'TextureUAV'
        elif op == 26:
            kind = 'Sampler'
        elif op == 30:  # a uniform or a storage buffer
            of = decor.get(pointee, {})
            if storage == 2 and 2 in of:
                kind = 'CBV'
            else:
                read_only = 24 in d or 24 in of or len(nonwritable.get(pointee, ())) == len(t) - 1
                kind = 'BufferSRV' if read_only else 'BufferUAV'
        else:
            raise RuntimeError('a resource of a kind that AMD\'s tool does not take: %d' % op)
        out.append((kind, names.get(var, '') or names.get(pointee, ''), d[33], count, d[34]))
    return sorted(out, key=lambda r: (r[4], r[2]))


def compiled(glslang, out, source, defines):
    target = os.path.join(out, hashlib.md5(''.join(defines + [source]).encode()).hexdigest() + '.spv')
    command = [glslang, '-e', 'CS', '--target-env', 'vulkan1.2', '-S', 'comp'] + BASE + defines
    r = subprocess.run(command + ['-I' + GPU, '-I' + os.path.join(GPU, 'fsr3upscaler'), '-o', target, source],
                       capture_output=True, text=True)
    if r.returncode:
        raise RuntimeError('glslang: %s %s\n%s%s' % (source, defines, r.stdout, r.stderr))
    with open(target, 'rb') as f:
        spv = f.read()
    os.remove(target)
    return spv


def header(name, key_to_spv):
    """AMD's header of one shader in one form."""
    lines, modules = [], list(dict.fromkeys(key_to_spv.values()))
    for n, spv in enumerate(modules):
        for kind in KINDS:
            found = [r for r in reflect(spv) if r[0] == kind]
            if found:
                at = 'g_%s_%d_%sResource' % (name, n, kind)
                lines.append('static const char* %sNames[] = {%s};' % (at, ', '.join('"%s"' % r[1] for r in found)))
                for word, column in (('Bindings', 2), ('Counts', 3), ('Sets', 4)):
                    lines.append('static const uint32_t %s%s[] = {%s};' % (at, word, ', '.join(str(r[column]) for r in found)))
        lines.append('alignas(4) static const unsigned char g_%s_%d_data[] = {' % (name, n))
        lines += [','.join(map(str, spv[i:i + 32])) + ',' for i in range(0, len(spv), 32)] + ['};']
    lines += ['typedef union %s_PermutationKey {' % name, '    struct {']
    lines += ['        uint32_t %s%s : 1;' % (OPTION, o) for o, _ in OPTIONS]
    lines += ['    };', '    uint32_t index;', '} %s_PermutationKey;' % name]
    lines += ['typedef struct %s_PermutationInfo {' % name, '    const uint32_t blobSize;', '    const unsigned char* blobData;']
    for count, field in [('numConstantBuffers', 'constantBuffer'), ('numSRVTextures', 'srvTexture'),
                         ('numUAVTextures', 'uavTexture'), ('numSRVBuffers', 'srvBuffer'), ('numUAVBuffers', 'uavBuffer'),
                         ('numSamplers', 'sampler'), ('numRTAccelerationStructures', 'rtAccelerationStructure')]:
        lines += ['    const uint32_t %s;' % count, '    const char** %sNames;' % field]
        lines += ['    const uint32_t* %s%s;' % (field, word) for word in ('Bindings', 'Counts', 'Spaces')]
    lines += ['} %s_PermutationInfo;' % name, 'static const uint32_t g_%s_IndirectionTable[] = {%s};' % (
        name, ', '.join(str(modules.index(key_to_spv[k]) if k in key_to_spv else 0) for k in range(1 << len(OPTIONS))))]
    lines.append('static const %s_PermutationInfo g_%s_PermutationInfo[] = {' % (name, name))
    for n, spv in enumerate(modules):
        row = ['%d' % len(spv), 'g_%s_%d_data' % (name, n)]
        for kind in KINDS:
            found = sum(1 for r in reflect(spv) if r[0] == kind)
            at = 'g_%s_%d_%sResource' % (name, n, kind)
            row += [str(found)] + ([at + word for word in ('Names', 'Bindings', 'Counts', 'Sets')] if found else ['0'] * 4)
        lines.append('    {%s},' % ', '.join(row))
    return '\n'.join(lines + ['};', ''])


def inputs():
    """Every file that the headers are made of."""
    out = [os.path.abspath(__file__)]
    for folder in (GPU, SHADERS):
        out += [os.path.join(at, name) for at, _, names in os.walk(folder) for name in names]
    return sorted(out)


def make(glslang, out, jobs):
    os.makedirs(out, exist_ok=True)
    keys = list(itertools.product(*(values for _, values in OPTIONS)))
    with concurrent.futures.ThreadPoolExecutor(jobs) as pool:
        for source in sorted(n for n in os.listdir(SHADERS) if n.endswith('.glsl')):
            for half in '01':  # a form for waves of 64 has the same SPIR-V: the pipeline says the size
                defines = [['-D%s%s=%d' % (OPTION, o, v) for (o, _), v in zip(OPTIONS, key)] + ['-DFFX_HALF=' + half]
                           for key in keys]
                made = pool.map(lambda d, s=source: compiled(glslang, out, os.path.join(SHADERS, s), d), defines)
                key_to_spv = {sum(v << b for b, v in enumerate(key)): spv for key, spv in zip(keys, made)}
                for wave in ('', '_wave64'):
                    name = source[:-5] + wave + ('_16bit' if half == '1' else '')
                    with open(os.path.join(out, name + '_permutations.h'), 'w', newline='\n') as f:
                        f.write(header(name, key_to_spv))
