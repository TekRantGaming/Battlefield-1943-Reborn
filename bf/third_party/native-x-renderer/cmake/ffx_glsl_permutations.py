"""FSR 3.1's Vulkan shader permutation headers for NativeXRenderer's Linux build (cmake/fidelityfx_fsr3_vk.cmake).

AMD's FidelityFX SDK 1.1.4 (thirdparty/fidelityfx-fsr3-vk, MIT) makes them with its FidelityFX_SC.exe, a Windows
tool. This does what that tool's GLSL path does (glslangValidator, SPIR-V reflection, and the header layout of its
ffx_sc.cpp and glsl_compiler.cpp), with a glslangValidator built from DiligentCore's glslang: every shader of
sdk/src/backends/vk/shaders/fsr3upscaler, its 64 option permutations (identical SPIR-V shared) and four variants
(wave 32 or 64, 16 bit or not), as AMD's CMakeShadersFSR3Upscaler.txt asks.

ffx_glsl_permutations.py <glslangValidator> <fidelityfx-fsr3-vk dir> <out dir> [jobs]
"""
import hashlib
import itertools
import os
import struct
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor

GLSLANG, SDK, OUT = sys.argv[1], sys.argv[2], sys.argv[3]
JOBS = int(sys.argv[4]) if len(sys.argv) > 4 else 4
GPU = os.path.join(SDK, "sdk", "include", "FidelityFX", "gpu")  # SDK: the fidelityfx-fsr3-vk folder
SHADERS = os.path.join(SDK, "sdk", "src", "backends", "vk", "shaders", "fsr3upscaler")

BASE = ["-DFFX_GPU=1",
        "-DFFX_FSR3UPSCALER_OPTION_UPSAMPLE_SAMPLERS_USE_DATA_HALF=0",
        "-DFFX_FSR3UPSCALER_OPTION_ACCUMULATE_SAMPLERS_USE_DATA_HALF=0",
        "-DFFX_FSR3UPSCALER_OPTION_REPROJECT_SAMPLERS_USE_DATA_HALF=1",
        "-DFFX_FSR3UPSCALER_OPTION_POSTPROCESSLOCKSTATUS_SAMPLERS_USE_DATA_HALF=0",
        "-DFFX_FSR3UPSCALER_OPTION_UPSAMPLE_USE_LANCZOS_TYPE=2"]
# FidelityFX_SC passes these to glslang ("-Os" needs glslang's optimizer, built without: the driver optimises).
API = ["-e", "CS", "--target-env", "vulkan1.2", "-S", "comp", "-DFFX_GLSL=1"]
OPTIONS = ["FFX_FSR3UPSCALER_OPTION_REPROJECT_USE_LANCZOS_TYPE",
           "FFX_FSR3UPSCALER_OPTION_HDR_COLOR_INPUT",
           "FFX_FSR3UPSCALER_OPTION_LOW_RESOLUTION_MOTION_VECTORS",
           "FFX_FSR3UPSCALER_OPTION_JITTERED_MOTION_VECTORS",
           "FFX_FSR3UPSCALER_OPTION_INVERTED_DEPTH",
           "FFX_FSR3UPSCALER_OPTION_APPLY_SHARPENING"]
VARIANTS = [("", "0"), ("_wave64", "0"), ("_16bit", "1"), ("_wave64_16bit", "1")]


def reflect(spv):
    """Descriptor bindings of a SPIR-V module as SPIRV-Reflect classifies them: (kind, name, binding, count, set)."""
    words = struct.unpack("<%dI" % (len(spv) // 4), spv)
    names, decor, member_nonwritable, types, constants, variables = {}, {}, {}, {}, {}, []
    interface = set()  # the globals the entry point uses (SPIR-V 1.4 and later list every one in OpEntryPoint)
    i = 5
    while i < len(words):
        op, n = words[i] & 0xFFFF, words[i] >> 16
        a = words[i + 1:i + n]
        if op == 15:  # OpEntryPoint: execution model, id, name (a string, 0 ended, padded to words), interface ids
            j = 2
            while j < len(a) and (a[j] & 0xFF000000) and (a[j] & 0xFF0000) and (a[j] & 0xFF00) and (a[j] & 0xFF):
                j += 1
            interface.update(a[j + 1:])
        elif op == 5:  # OpName
            raw = struct.pack("<%dI" % (len(a) - 1), *a[1:])
            names[a[0]] = raw.split(b"\0")[0].decode()
        elif op == 71:  # OpDecorate
            decor.setdefault(a[0], {})[a[1]] = a[2] if len(a) > 2 else True
        elif op == 72:  # OpMemberDecorate
            if a[2] == 24:  # NonWritable
                member_nonwritable.setdefault(a[0], set()).add(a[1])
        elif op in (25, 26, 27, 28, 29, 30, 32):
            types[a[0] if op != 32 else a[0]] = (op, a)
        elif op == 43:  # OpConstant
            constants[a[1]] = a[2]
        elif op == 59:  # OpVariable: result type, result id, storage class
            variables.append((a[0], a[1], a[2]))
        i += n
    out = []
    for type_id, var, storage in variables:
        # A resource the shader declares but never uses is left out, as AMD's tool's optimised SPIR-V (-Os) leaves it
        # out: the upscaler binds by these names and knows only the ones its passes use.
        if var not in interface:
            continue
        d = decor.get(var, {})
        if 34 not in d or 33 not in d:  # DescriptorSet, Binding
            continue
        t = types[type_id]
        assert t[0] == 32  # OpTypePointer: result, storage, type
        pointee = t[1][2]
        count = 1
        while types[pointee][0] in (28, 29):  # arrays
            op, ta = types[pointee]
            count *= constants.get(ta[2], 0) if op == 28 else 0
            pointee = ta[1]
        op, ta = types[pointee]
        if op == 25:  # OpTypeImage: result, sampled type, dim, depth, arrayed, ms, sampled, format
            dim, sampled = ta[2], ta[6]
            if dim == 5:  # Buffer
                raise RuntimeError("texel buffers are not supported (as FidelityFX_SC)")
            kind = "TextureSRV" if sampled == 1 else "TextureUAV"
        elif op == 26:
            kind = "Sampler"
        elif op == 27:
            raise RuntimeError("combined image samplers are not supported (as FidelityFX_SC)")
        elif op == 30:  # struct: a uniform or storage buffer
            td = decor.get(pointee, {})
            if storage == 2 and 2 in td:  # Uniform + Block
                kind = "CBV"
            else:
                members = len(ta) - 1
                readonly = 24 in d or 24 in td or len(member_nonwritable.get(pointee, ())) == members
                kind = "BufferSRV" if readonly else "BufferUAV"
        else:
            raise RuntimeError("unknown descriptor type %d" % op)
        name = names.get(var, "") or names.get(pointee, "")
        out.append((kind, name, d[33], count, d[34]))
    out.sort(key=lambda r: (r[4], r[2]))  # by set, then binding (SPIRV-Reflect's order)
    return out


KINDS = ["CBV", "TextureSRV", "TextureUAV", "BufferSRV", "BufferUAV", "Sampler", "RTAccelerationStructure"]


def compile_one(src, defines):
    tmp = os.path.join(OUT, "_tmp_%s.spv" % hashlib.md5("".join(defines + [src]).encode()).hexdigest())
    cmd = [GLSLANG] + API + BASE + defines + ["-I" + GPU, "-I" + os.path.join(GPU, "fsr3upscaler"), "-o", tmp, src]
    r = subprocess.run(cmd, capture_output=True, text=True)
    if r.returncode != 0:
        raise RuntimeError("glslang failed for %s %s:\n%s%s" % (src, defines, r.stdout, r.stderr))
    data = open(tmp, "rb").read()
    os.remove(tmp)
    return data


def generate(src, suffix, half):
    shader = os.path.splitext(os.path.basename(src))[0]
    name = shader + suffix
    keys = list(itertools.product([0, 1], repeat=len(OPTIONS)))
    jobs = []
    with ThreadPoolExecutor(JOBS) as pool:
        for values in keys:
            defines = ["-D%s=%d" % (o, v) for o, v in zip(OPTIONS, values)] + ["-DFFX_HALF=" + half]
            jobs.append((values, pool.submit(compile_one, src, defines)))
    unique, by_digest, key_to_index = [], {}, {}
    for values, job in jobs:
        spv = job.result()
        digest = hashlib.md5(spv).hexdigest()
        key = sum(v << b for b, v in enumerate(values))  # the first option in the lowest bit (C bitfields)
        if digest not in by_digest:
            by_digest[digest] = len(unique)
            unique.append((digest, spv))
        key_to_index[key] = by_digest[digest]
    for digest, spv in unique:
        pname = "%s_%s" % (name, digest)
        path = os.path.join(OUT, pname + ".h")
        with open(path, "w", newline="\n") as f:
            for kind in KINDS:
                res = [r for r in reflect(spv) if r[0] == kind]
                if not res:
                    continue
                f.write("static const char* g_%s_%sResourceNames[] = { %s };\n" % (pname, kind, "".join(' "%s",' % r[1] for r in res)))
                f.write("static const uint32_t g_%s_%sResourceBindings[] = { %s };\n" % (pname, kind, "".join(" %d," % r[2] for r in res)))
                f.write("static const uint32_t g_%s_%sResourceCounts[] = { %s };\n" % (pname, kind, "".join(" %d," % r[3] for r in res)))
                f.write("static const uint32_t g_%s_%sResourceSets[] = { %s };\n\n" % (pname, kind, "".join(" %d," % r[4] for r in res)))
            f.write("static const uint32_t g_%s_size = %d;\n\n" % (pname, len(spv)))
            f.write("static const unsigned char g_%s_data[] = {\n" % pname)
            f.write(",\n".join(",".join("0x%02x" % b for b in spv[i:i + 16]) for i in range(0, len(spv), 16)))
            f.write("\n};\n\n")
    with open(os.path.join(OUT, name + "_permutations.h"), "w", newline="\n") as f:
        for digest, _ in unique:
            f.write('#include "%s_%s.h"\n' % (name, digest))
        f.write("\ntypedef union %s_PermutationKey {\n    struct {\n" % name)
        for o in OPTIONS:
            f.write("        uint32_t %s : 1;\n" % o)
        f.write("    };\n    uint32_t index;\n} %s_PermutationKey;\n\n" % name)
        f.write("typedef struct %s_PermutationInfo {\n    const uint32_t       blobSize;\n    const unsigned char* blobData;\n\n" % name)
        for label, field in [("numConstantBuffers", "constantBuffer"), ("numSRVTextures", "srvTexture"),
                             ("numUAVTextures", "uavTexture"), ("numSRVBuffers", "srvBuffer"),
                             ("numUAVBuffers", "uavBuffer"), ("numSamplers", "sampler"),
                             ("numRTAccelerationStructures", "rtAccelerationStructure")]:
            f.write("\n    const uint32_t  %s;\n    const char**    %sNames;\n    const uint32_t* %sBindings;\n"
                    "    const uint32_t* %sCounts;\n    const uint32_t* %sSpaces;\n" % (label, field, field, field, field))
        f.write("} %s_PermutationInfo;\n\n" % name)
        f.write("static const uint32_t g_%s_IndirectionTable[] = {\n" % name)
        for k in range(2 ** len(OPTIONS)):
            f.write("    %d,\n" % key_to_index.get(k, 0))
        f.write("};\n\n")
        f.write("static const %s_PermutationInfo g_%s_PermutationInfo[] = {\n" % (name, name))
        for digest, spv in unique:
            pname = "%s_%s" % (name, digest)
            refl = reflect(spv)
            f.write("    { g_%s_size, g_%s_data, " % (pname, pname))
            for kind in KINDS:
                n = sum(1 for r in refl if r[0] == kind)
                if n == 0:
                    f.write("0, 0, 0, 0, 0, ")
                else:
                    f.write("%d, g_%s_%sResourceNames, g_%s_%sResourceBindings, g_%s_%sResourceCounts, g_%s_%sResourceSets, "
                            % (n, pname, kind, pname, kind, pname, kind, pname, kind))
            f.write("},\n")
        f.write("};\n\n")
    return name, len(unique)


os.makedirs(OUT, exist_ok=True)
for src in sorted(os.listdir(SHADERS)):
    if not src.endswith(".glsl"):
        continue
    for suffix, half in VARIANTS:
        n, u = generate(os.path.join(SHADERS, src), suffix, half)
        print("%s: %d unique permutations" % (n, u), flush=True)
with open(os.path.join(OUT, "ffx_fsr3upscaler_permutations.stamp"), "w") as f:
    f.write("done\n")
