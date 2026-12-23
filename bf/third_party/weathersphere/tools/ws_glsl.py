# SPDX-License-Identifier: MIT OR Apache-2.0
# WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE and NOTICE.
"""WeatherSphere's shaders on their own: composed and compiled without any program's pieces (layout plan, step 7).

    python tools/ws_glsl.py check [--cmake <cmake>] [--glslang <glslangValidator>] [--out <folder>] [--inserts <f>...]

1. Runs cmake/embed_glsl.cmake (the same script a program's build runs) on shaders/manifest.txt with no INSERTS: every
   extension point takes WeatherSphere's own default (or nothing), as a program that adds nothing would get.
2. Reads the constants back out of that header and joins them into the programs of shaders/programs.txt (each line:
   <stage> <name> <part>...; a part is <namespace>.<constant> or "version450" for "#version 450\\n").
3. Compiles each with glslangValidator (Vulkan 1.1 SPIR-V), as the renderer's glslang does, and fails on any error.

With --inserts, a program's pieces are given as its build gives them (its own composition checked the same way).
Without glslangValidator (on PATH, VULKAN_SDK's Bin, or --glslang) it says so and exits 0 after steps 1 and 2 (the
composition alone is still checked). Python 3.8 or later, no packages.
"""
import argparse
import os
import re
import shutil
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
STAGES = {"vert": "vert", "frag": "frag", "comp": "comp"}


def read_header(path):
    """The constants of an embed_glsl.cmake header: {"ns.kName": text}."""
    with open(path, encoding="utf-8") as f:
        text = f.read().replace("\r\n", "\n")
    out = {}
    for m in re.finditer(r"namespace ([\w:]+) \{\ninline constexpr char (\w+)\[\] =(.*?);\n\}  // namespace", text, re.S):
        ns = m.group(1).split("::")[-1]
        body = m.group(3)
        if body.strip() == '""':
            out[ns + "." + m.group(2)] = ""
            continue
        parts = re.findall(r'\nR"ws\((.*?)\)ws"', body, re.S)
        out[ns + "." + m.group(2)] = "".join(parts)
    return out


def read_programs(path):
    progs = []
    with open(path, encoding="utf-8") as f:
        for n, line in enumerate(f, 1):
            line = line.split("#", 1)[0].strip()
            if not line:
                continue
            w = line.split()
            if len(w) < 3 or w[0] not in STAGES:
                sys.exit(f"{path}:{n}: <stage: vert, frag or comp> <name> <part>... expected")
            progs.append((w[0], w[1], w[2:]))
    return progs


def find_glslang(given):
    if given:
        return given
    for name in ("glslangValidator", "glslang"):
        p = shutil.which(name)
        if p:
            return p
    sdk = os.environ.get("VULKAN_SDK")
    if sdk:
        for sub in ("Bin", "bin"):
            for name in ("glslangValidator.exe", "glslangValidator"):
                p = os.path.join(sdk, sub, name)
                if os.path.isfile(p):
                    return p
    return None


BIND_RE = re.compile(r"layout\s*\(([^)]*)\)\s*(?:readonly\s+|writeonly\s+|restrict\s+|coherent\s+)*uniform\s+(\w+)\s+(\w+)|"
                     r"layout\s*\(([^)]*)\)\s*(?:readonly\s+|writeonly\s+|restrict\s+)*buffer\s+(\w+)")


FOG_PROGRAMS = ("sky_fog_ps",)  # (the spec's bindings are the fog pass's; another pass may bind a texture elsewhere)


def read_texture_spec(path):
    """shaders/texture_spec.txt: {name: (binding, format, data file or None, neutral tuple or None)}."""
    spec = {}
    with open(path, encoding="utf-8") as f:
        for line in f:
            w = line.split("#", 1)[0].split()
            if not w:
                continue
            neutral = None if w[4] == "-" else tuple(int(x) for x in w[4:8])
            spec[w[0]] = (int(w[1]), w[2], None if w[3] == "-" else w[3], neutral)
    return spec


def png_channels(path):
    """A PNG's channels from its IHDR (colour type 0 grey 1, 2 rgb 3, 4 grey+alpha 2, 6 rgba 4; 3 palette: None)."""
    with open(path, "rb") as f:
        head = f.read(26)
    if head[:8] != b"\x89PNG\r\n\x1a\n":
        return None
    return {0: 1, 2: 3, 4: 2, 6: 4}.get(head[25])


def check_texture_spec(spec, programs_src):
    """The fog pass's textures against the spec (step 4): a list of failures."""
    fails = []
    want = {"R8_UNORM": 1, "RGBA8_UNORM": 4}
    for name, (binding, fmt, data, neutral) in spec.items():
        if data:
            p = os.path.join(HERE, data)
            ch = png_channels(p) if os.path.exists(p) else None
            if ch is None:
                fails.append(f"{name}: its data file {data} is missing or not a PNG")
            elif fmt in want and ch != want[fmt] and not (want[fmt] == 1 and ch in (1, 2)):
                fails.append(f"{name}: {data} has {ch} channels, the spec's {fmt} wants {want[fmt]}")
    for prog, src in programs_src.items():
        slots = {}
        for m in BIND_RE.finditer(re.sub(r"//[^\n]*", "", src)):
            q = m.group(1) if m.group(1) is not None else m.group(4)
            name = m.group(3) if m.group(1) is not None else m.group(5)
            b = re.search(r"binding\s*=\s*(\d+)", q)
            s = re.search(r"set\s*=\s*(\d+)", q)
            if not b:
                continue
            key = (int(s.group(1)) if s else 0, int(b.group(1)))
            if key in slots and slots[key] != name:
                fails.append(f"{prog}: {slots[key]} and {name} both on set {key[0]} binding {key[1]}")
            slots[key] = name
            if prog in FOG_PROGRAMS and name in spec and spec[name][0] != key[1]:
                fails.append(f"{prog}: {name} on binding {key[1]}, the spec says {spec[name][0]}")
    # A texture made at run time by a compute program: the image it is written through has the spec's format. (D648 made the
    # shelter map of whole floats and left the spec at halves: the renderer refused the map, and snow lay under roofs.)
    for name, (prog, image) in {"snowShelterTex": ("sky_snow_shelter_cs", "shelterOut")}.items():
        # (The first one declared: the default, before the older way's #else.)
        m = re.search(r"layout\s*\([^)]*\b(rgba32f|rgba16f)\s*\)[^;]*\b" + image + r"\s*;", programs_src.get(prog, ""))
        made = {"rgba32f": "RGBA32_FLOAT", "rgba16f": "RGBA16_FLOAT"}[m.group(1)] if m else None
        if name in spec and spec[name][1] != made:
            fails.append(f"{name}: {prog} writes {image} as {made}, the spec says {spec[name][1]}")
    hdr = os.path.join(HERE, "backends", "diligent", "puddle_textures.h")
    if os.path.exists(hdr):
        with open(hdr, encoding="utf-8") as f:
            text = f.read()
        rows = re.findall(r'\{"(\w+)",\s*(\d+),\s*Diligent::TEX_FORMAT_(\w+),\s*\{(-?\d+),\s*(-?\d+),\s*(-?\d+),\s*(-?\d+)\}\}', text)
        got = {r[0]: (int(r[1]), r[2], tuple(int(x) for x in r[3:7])) for r in rows}
        for name, (binding, fmt, data, neutral) in spec.items():
            if name not in got:
                fails.append(f"{name}: not in puddle_textures.h's kFogTextureSpec")
                continue
            gb, gf, gn = got[name]
            if gb != binding or gf != fmt or (neutral is not None and gn != neutral) or (neutral is None and gn[0] >= 0):
                fails.append(f"{name}: puddle_textures.h says {gb} {gf} {gn}, the spec {binding} {fmt} {neutral}")
        for name in got:
            if name not in spec:
                fails.append(f"{name}: in puddle_textures.h's kFogTextureSpec, not in the spec")
    return fails


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("command", choices=["check"])
    ap.add_argument("--cmake", default=shutil.which("cmake") or "cmake")
    ap.add_argument("--glslang", default=None)
    ap.add_argument("--manifest", default=os.path.join(HERE, "shaders", "manifest.txt"))
    ap.add_argument("--programs", default=os.path.join(HERE, "shaders", "programs.txt"))
    ap.add_argument("--out", default=None, help="keep the header and the composed programs here")
    ap.add_argument("--inserts", nargs="*", default=[],
                    help="a program's insert files after all (as its build gives them), to check its composition")
    a = ap.parse_args()

    out = a.out or tempfile.mkdtemp(prefix="ws_glsl_")
    os.makedirs(out, exist_ok=True)
    header = os.path.join(out, "weathersphere_glsl_alone.h")
    r = subprocess.run([a.cmake, "-DMANIFEST=" + a.manifest, "-DOUTPUT=" + header, "-DNAMESPACE=weathersphere::glsl",
                        "-DINSERTS=" + "|".join(os.path.abspath(f) for f in a.inserts), "-P", os.path.join(HERE, "cmake", "embed_glsl.cmake")],
                       capture_output=True, text=True)
    if r.returncode != 0:
        print(r.stdout + r.stderr)
        print("FAIL: embed_glsl.cmake without a program's pieces")
        return 1
    consts = read_header(header)
    glslang = find_glslang(a.glslang)
    if not glslang:
        print("glslangValidator not found (PATH, VULKAN_SDK or --glslang): the programs are composed, not compiled")
    failed = 0
    progs = read_programs(a.programs)
    composed = {}
    for stage, name, parts in progs:
        src = ""
        for p in parts:
            if p == "version450":
                src += "#version 450\n"
            elif p in consts:
                src += consts[p]
            else:
                print(f"FAIL {name}: no constant {p} in the manifest")
                failed += 1
                break
        else:
            composed[name] = src
            path = os.path.join(out, name + "." + stage)
            with open(path, "w", encoding="utf-8", newline="\n") as f:
                f.write(src)
            if not glslang:
                continue
            r = subprocess.run([glslang, "-V", "--target-env", "vulkan1.1", "-S", stage, "-o",
                                os.path.join(out, name + ".spv"), path], capture_output=True, text=True)
            if r.returncode != 0:
                failed += 1
                lines = [l for l in (r.stdout + r.stderr).splitlines() if "ERROR" in l]
                print(f"FAIL {name}: " + ("\n  ".join([""] + lines[:12]) if lines else (r.stdout + r.stderr)))
            else:
                print(f"ok   {name}")
    spec_path = os.path.join(HERE, "shaders", "texture_spec.txt")
    if os.path.exists(spec_path):
        fails = check_texture_spec(read_texture_spec(spec_path), composed)
        for f in fails:
            print("FAIL texture spec: " + f)
        print(f"texture spec: {'FAIL' if fails else 'ok'} ({len(composed)} programs' bindings, the data files, puddle_textures.h)")
        failed += len(fails)
    print(f"{len(progs) - failed} of {len(progs)} programs {'compiled' if glslang else 'composed'} without a program's pieces")
    print("PASS" if not failed else "FAIL")
    if not a.out:
        shutil.rmtree(out, ignore_errors=True)
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
