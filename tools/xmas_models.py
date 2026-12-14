"""The Christmas event's own models (D417 and on), written as glTF 2.0 binaries into bf/data/christmas.

Everything here is made by this script: shapes from code, textures from noise and code (no art from the game), and
since D601 the photo textures of bf/data/christmas/textures (ambientCG's CC0 sets, tools/xmas_textures.py: run that
first) baked into the materials' colours, normals and roughness. The files are CC0 too. Run it again after a change:

    python tools/xmas_models.py            (all models)
    python tools/xmas_models.py gift_box   (only those named)

Each model is in metres, y up, its front +z (glTF's), standing on y = 0 unless its note says otherwise. Materials are
glTF's metallic-roughness ones; the renderer's reader is bf/third_party/native-x-renderer/src/glb.cpp.
"""

import json
import math
import os
import struct
import sys
import zlib

import io

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.join(HERE, "..", "bf", "data", "christmas")
PHOTOS = os.path.join(OUT, "textures")


# ---------------------------------------------------------------------------------------------------------------
# Pictures

def png_bytes(rgba):
    """An (h, w, 4) uint8 array as PNG bytes."""
    h, w, _ = rgba.shape
    raw = b"".join(b"\x00" + rgba[y].tobytes() for y in range(h))
    def chunk(kind, data):
        c = struct.pack(">I", len(data)) + kind + data
        return c + struct.pack(">I", zlib.crc32(kind + data) & 0xFFFFFFFF)
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 6, 0, 0, 0)) +
            chunk(b"IDAT", zlib.compress(raw, 9)) + chunk(b"IEND", b""))


def noise(size, cells, seed):
    """Tiling value noise in 0..1: `cells` lattice cells across, smooth (cosine) between them."""
    rng = np.random.default_rng(seed)
    lattice = rng.random((cells, cells))
    t = (np.arange(size) + 0.5) * cells / size
    i0 = np.floor(t).astype(int) % cells
    i1 = (i0 + 1) % cells
    f = t - np.floor(t)
    f = (1 - np.cos(f * math.pi)) * 0.5
    a = lattice[i0][:, i0] * (1 - f)[None, :] + lattice[i0][:, i1] * f[None, :]
    b = lattice[i1][:, i0] * (1 - f)[None, :] + lattice[i1][:, i1] * f[None, :]
    return a * (1 - f)[:, None] + b * f[:, None]


def fbm(size, base_cells, octaves, seed, gain=0.5):
    total, amp, norm = np.zeros((size, size)), 1.0, 0.0
    for o in range(octaves):
        cells = min(base_cells << o, size)
        total += amp * noise(size, cells, seed + o * 101)
        norm += amp
        amp *= gain
    return total / norm


def normal_map(height, strength):
    """A tangent-space normal map (rgb 0..255, glTF's +y up the texture's v... the OpenGL convention) from a height."""
    dx = (np.roll(height, -1, axis=1) - np.roll(height, 1, axis=1)) * 0.5 * strength
    dy = (np.roll(height, -1, axis=0) - np.roll(height, 1, axis=0)) * 0.5 * strength
    n = np.stack([-dx, dy, np.ones_like(height)], axis=-1)
    n /= np.linalg.norm(n, axis=-1, keepdims=True)
    rgba = np.empty(height.shape + (4,), np.uint8)
    rgba[..., :3] = np.clip((n * 0.5 + 0.5) * 255 + 0.5, 0, 255).astype(np.uint8)
    rgba[..., 3] = 255
    return rgba


def rgba_of(rgb):
    """(h, w, 3) floats 0..1 (sRGB) to uint8 RGBA."""
    out = np.empty(rgb.shape[:2] + (4,), np.uint8)
    out[..., :3] = np.clip(rgb * 255 + 0.5, 0, 255).astype(np.uint8)
    out[..., 3] = 255
    return out


def metal_rough(rough, metal):
    """glTF's metallic-roughness texture: roughness in green, metal in blue."""
    out = np.zeros(rough.shape + (4,), np.uint8)
    out[..., 1] = np.clip(rough * 255 + 0.5, 0, 255).astype(np.uint8)
    out[..., 2] = np.clip(metal * 255 + 0.5, 0, 255).astype(np.uint8)
    out[..., 3] = 255
    return out


def to_linear(c):
    return np.where(c <= 0.04045, c / 12.92, ((c + 0.055) / 1.055) ** 2.4)


def to_srgb(c):
    c = np.clip(c, 0.0, 1.0)
    return np.where(c <= 0.0031308, c * 12.92, 1.055 * c ** (1 / 2.4) - 0.055)


def jpg_bytes(rgba, quality=90):
    """An (h, w, 4) uint8 array as JPEG bytes (its alpha dropped: the materials here are all opaque)."""
    from PIL import Image
    out = io.BytesIO()
    Image.fromarray(np.ascontiguousarray(rgba[..., :3]), "RGB").save(out, "JPEG", quality=quality, subsampling=0)
    return out.getvalue()


_photo_cache = {}


def photo(layer, size, repeats=1):
    """D601: a photo layer of bf/data/christmas/textures (tools/xmas_textures.py), `repeats` times across a picture of
    `size`: its colour (linear, 0..1), its normal map's slopes (u, v), its roughness (0..1)."""
    key = (layer, size, repeats)
    if key not in _photo_cache:
        from PIL import Image
        tile = size // repeats
        def load(part, mode):
            path = os.path.join(PHOTOS, f"{layer}_{part}.jpg")
            if not os.path.exists(path):
                raise SystemExit(f"{path} is missing: run tools/xmas_textures.py first")
            img = np.asarray(Image.open(path).convert(mode).resize((tile, tile), Image.LANCZOS), np.float64) / 255.0
            return np.tile(img, (repeats, repeats) + (1,) * (img.ndim - 2))
        colour = to_linear(load("c", "RGB"))
        nrm = load("n", "RGB")[..., :2] * 2.0 - 1.0
        z = np.sqrt(np.maximum(1.0 - (nrm ** 2).sum(-1), 0.04))
        slope = -nrm / z[..., None]
        _photo_cache[key] = (colour, slope, load("r", "L"))
    return _photo_cache[key]


def photo_colour(layer, size, repeats, tint, own=0.0, under=None):
    """A colour texture: the photo's detail (against its mean) over `tint` (linear rgb) or over `under` (an (h, w, 3)
    sRGB picture of our own), mixed with the photo's own colour by `own`; as RGBA bytes (sRGB)."""
    colour, _, _ = photo(layer, size, repeats)
    base = to_linear(under) if under is not None else np.broadcast_to(np.asarray(tint, np.float64), colour.shape)
    detail = base * np.clip(colour / np.maximum(colour.mean(axis=(0, 1)), 0.02), 0.0, 3.0)
    return rgba_of(to_srgb(detail * (1.0 - own) + colour * own))


def photo_normal(layer, size, repeats, strength=1.0, height=None, height_strength=0.0):
    """A normal texture: the photo's slopes (times `strength`), and those of a height of our own if given."""
    _, slope, _ = photo(layer, size, repeats)
    sx, sy = slope[..., 0] * strength, slope[..., 1] * strength
    if height is not None:
        sx = sx + (np.roll(height, -1, axis=1) - np.roll(height, 1, axis=1)) * 0.5 * height_strength
        sy = sy - (np.roll(height, -1, axis=0) - np.roll(height, 1, axis=0)) * 0.5 * height_strength
    n = np.stack([-sx, -sy, np.ones_like(sx)], axis=-1)
    n /= np.linalg.norm(n, axis=-1, keepdims=True)
    rgba = np.empty(sx.shape + (4,), np.uint8)
    rgba[..., :3] = np.clip((n * 0.5 + 0.5) * 255 + 0.5, 0, 255).astype(np.uint8)
    rgba[..., 3] = 255
    return rgba


def photo_mr(layer, size, repeats, rough, metal=0.0, spread=0.8):
    """A metallic-roughness texture: `rough` varied by the photo's roughness about its mean, `metal` throughout."""
    _, _, r = photo(layer, size, repeats)
    return metal_rough(np.clip(rough + (r - r.mean()) * spread, 0.04, 1.0), np.full(r.shape, metal))


def photo_material(colour, normal, mr, double=False):
    """A glTF material of three textures (their names), factors 1 (the textures carry it all)."""
    m = {"pbrMetallicRoughness": {"baseColorTexture": colour, "metallicRoughnessTexture": mr, "metallicFactor": 1.0,
                                  "roughnessFactor": 1.0},
         "normalTexture": normal}
    if double:
        m["doubleSided"] = True
    return m


def photo_set(images, name, layer, size, repeats, tint, rough, metal=0.0, own=0.0, strength=1.0, under=None,
              height=None, height_strength=0.0, double=False):
    """The three textures of a photo material into `images` (as JPEGs), and the material."""
    images[name + "_colour"] = jpg_bytes(photo_colour(layer, size, repeats, tint, own, under))
    images[name + "_normal"] = jpg_bytes(photo_normal(layer, size, repeats, strength, height, height_strength), 95)
    images[name + "_mr"] = jpg_bytes(photo_mr(layer, size, repeats, rough, metal))
    return photo_material(name + "_colour", name + "_normal", name + "_mr", double)


# ---------------------------------------------------------------------------------------------------------------
# Shapes

def v3(x):
    return np.asarray(x, dtype=np.float64)


def unit(x):
    x = v3(x)
    n = np.linalg.norm(x)
    return x / n if n > 0 else x


class Part:
    """Triangles of one material: positions, normals, uvs, indices."""

    def __init__(self, material):
        self.material = material
        self.p, self.n, self.uv, self.i = [], [], [], []

    def vertex(self, p, n, uv):
        self.p.append(tuple(map(float, p)))
        self.n.append(tuple(map(float, unit(n))))
        self.uv.append((float(uv[0]), float(uv[1])))
        return len(self.p) - 1

    def tri(self, a, b, c):
        self.i += [a, b, c]

    def quad(self, a, b, c, d):  # counter-clockwise seen from the front
        self.i += [a, b, c, a, c, d]

    def grid(self, rows, cols, at):
        """A surface from at(u, v) -> (position, normal), u across cols+1 points, v down rows+1, (u, v) its uv."""
        first = len(self.p)
        for r in range(rows + 1):
            for c in range(cols + 1):
                u, v = c / cols, r / rows
                p, n = at(u, v)
                self.vertex(p, n, (u, v))
        w = cols + 1
        for r in range(rows):
            for c in range(cols):
                a = first + r * w + c
                self.quad(a, a + w, a + w + 1, a + 1)

    def box(self, lo, hi, uv_scale=1.0):
        lo, hi = v3(lo), v3(hi)
        size = hi - lo
        faces = [  # normal, u axis, v axis (each face's corner at lo or hi)
            ((1, 0, 0), (0, 0, -1), (0, -1, 0)), ((-1, 0, 0), (0, 0, 1), (0, -1, 0)),
            ((0, 1, 0), (1, 0, 0), (0, 0, 1)), ((0, -1, 0), (1, 0, 0), (0, 0, -1)),
            ((0, 0, 1), (1, 0, 0), (0, -1, 0)), ((0, 0, -1), (-1, 0, 0), (0, -1, 0))]
        centre = (lo + hi) * 0.5
        for n, u, v in faces:
            n, u, v = v3(n), v3(u), v3(v)
            half_n, half_u, half_v = np.abs(n) @ size * 0.5, np.abs(u) @ size * 0.5, np.abs(v) @ size * 0.5
            c = centre + n * half_n
            corners = [c - u * half_u - v * half_v, c - u * half_u + v * half_v,
                       c + u * half_u + v * half_v, c + u * half_u - v * half_v]
            uvs = [(0, 0), (0, 1), (1, 1), (1, 0)]
            ids = [self.vertex(p, n, (a * uv_scale, b * uv_scale)) for p, (a, b) in zip(corners, uvs)]
            # (Corners go -u-v, -u+v, +u+v, +u-v: with u x v = -n that is counter-clockwise from the front.)
            if np.dot(np.cross(u, v), n) > 0:
                self.quad(ids[0], ids[3], ids[2], ids[1])
            else:
                self.quad(*ids)

    def lathe(self, profile, segments, axis_at=(0, 0, 0), v_scale=1.0, bend=None):
        """A surface of revolution round y: profile [(radius, y)], bottom to top. `bend(y) -> (dx, dz)` leans it."""
        axis_at = v3(axis_at)
        lengths = [0.0]
        for a, b in zip(profile, profile[1:]):
            lengths.append(lengths[-1] + math.hypot(b[0] - a[0], b[1] - a[1]))
        total = lengths[-1] or 1.0
        first = len(self.p)
        for k, (r, y) in enumerate(profile):
            # The profile's normal (outward and up by its slope).
            a = profile[max(k - 1, 0)]
            b = profile[min(k + 1, len(profile) - 1)]
            dr, dy = b[0] - a[0], b[1] - a[1]
            nr, ny = dy, -dr
            off = bend(y) if bend else (0.0, 0.0)
            for s in range(segments + 1):
                t = s / segments * 2 * math.pi
                c, sn = math.cos(t), math.sin(t)
                p = axis_at + v3((off[0] + r * c, y, off[1] + r * sn))
                n = v3((nr * c, ny, nr * sn))
                if np.linalg.norm(n) == 0:
                    n = v3((0, 1 if y > 0 else -1, 0))
                self.vertex(p, n, (s / segments, lengths[k] / total * v_scale))
        w = segments + 1
        for k in range(len(profile) - 1):
            for s in range(segments):
                a = first + k * w + s
                self.quad(a, a + w, a + w + 1, a + 1)

    def tube(self, path, radius, segments, closed=False, v_scale=1.0, radius_at=None):
        """A tube along `path` (points), its ring `radius` (or radius_at(t) for t 0..1 along it)."""
        path = [v3(p) for p in path]
        n = len(path)
        first = len(self.p)
        up = v3((0, 1, 0))
        lengths = [0.0]
        for a, b in zip(path, path[1:]):
            lengths.append(lengths[-1] + np.linalg.norm(b - a))
        total = lengths[-1] or 1.0
        prev_side = None
        for k in range(n):
            if closed:
                d = path[(k + 1) % n] - path[(k - 1) % n]
            else:
                d = path[min(k + 1, n - 1)] - path[max(k - 1, 0)]
            d = unit(d)
            side = np.cross(d, up) if prev_side is None else prev_side - d * np.dot(prev_side, d)
            if np.linalg.norm(side) < 1e-6:
                side = np.cross(d, v3((1, 0, 0)))
            side = unit(side)
            prev_side = side
            other = np.cross(side, d)
            r = radius_at(lengths[k] / total) if radius_at else radius
            for s in range(segments + 1):
                t = s / segments * 2 * math.pi
                dirn = side * math.cos(t) + other * math.sin(t)
                self.vertex(path[k] + dirn * r, dirn, (s / segments, lengths[k] / total * v_scale))
        w = segments + 1
        rings = n if closed else n - 1
        for k in range(rings):
            k2 = (k + 1) % n
            for s in range(segments):
                a, b = first + k * w + s, first + k2 * w + s
                self.quad(a, a + 1, b + 1, b)

    def sphere(self, centre, radius, seg=16, rings=10, scale=(1, 1, 1)):
        centre, scale = v3(centre), v3(scale)
        def at(u, v):
            th, ph = u * 2 * math.pi, v * math.pi
            d = v3((math.sin(ph) * math.cos(th), -math.cos(ph), math.sin(ph) * math.sin(th)))
            return centre + d * radius * scale, d / scale
        first = len(self.p)
        self.grid(rings, seg, at)
        # (The grid's winding is clockwise from outside for this parameterisation: turn it.)
        for k in range(len(self.i) - rings * seg * 6, len(self.i), 3):
            self.i[k + 1], self.i[k + 2] = self.i[k + 2], self.i[k + 1]
        return first

    def cap(self, centre, radius, normal, segments, flip=False):
        centre, normal = v3(centre), unit(normal)
        side = unit(np.cross(normal, v3((0, 0, 1)) if abs(normal[2]) < 0.9 else v3((1, 0, 0))))
        other = np.cross(normal, side)
        mid = self.vertex(centre, normal, (0.5, 0.5))
        ring = []
        for s in range(segments):
            t = s / segments * 2 * math.pi
            ring.append(self.vertex(centre + (side * math.cos(t) + other * math.sin(t)) * radius, normal,
                                    (0.5 + 0.5 * math.cos(t), 0.5 + 0.5 * math.sin(t))))
        for s in range(segments):
            a, b = ring[s], ring[(s + 1) % segments]
            self.tri(mid, b, a) if flip else self.tri(mid, a, b)


def fix_winding(part):
    """Each triangle turned to face where its vertices' normals point (the shapes above are built by hand)."""
    p = np.asarray(part.p)
    n = np.asarray(part.n)
    i = np.asarray(part.i).reshape(-1, 3)
    face = np.cross(p[i[:, 1]] - p[i[:, 0]], p[i[:, 2]] - p[i[:, 0]])
    wrong = np.einsum("ij,ij->i", face, n[i].sum(axis=1)) < 0
    i[wrong] = i[wrong][:, [0, 2, 1]]
    part.i = i.reshape(-1).tolist()


# ---------------------------------------------------------------------------------------------------------------
# The .glb writer

def write_glb(path, parts, materials, images):
    """parts: [Part]; materials: {name: dict (glTF material, textures as image names)}; images: {name: png bytes}."""
    blob = bytearray()
    views, accessors = [], []

    def add_view(data, target=None):
        while len(blob) % 4:
            blob.append(0)
        views.append({"buffer": 0, "byteOffset": len(blob), "byteLength": len(data)})
        if target:
            views[-1]["target"] = target
        blob.extend(data)
        return len(views) - 1

    def add_accessor(array, kind, component, target):
        view = add_view(array.tobytes(), target)
        acc = {"bufferView": view, "componentType": component, "count": int(array.shape[0]), "type": kind}
        if kind == "VEC3" and component == 5126:
            acc["min"] = array.min(axis=0).tolist()
            acc["max"] = array.max(axis=0).tolist()
        accessors.append(acc)
        return len(accessors) - 1

    image_names = list(images)
    gl_images = [{"bufferView": add_view(images[name]),
                  "mimeType": "image/jpeg" if images[name][:2] == b"\xff\xd8" else "image/png", "name": name}
                 for name in image_names]
    textures = [{"source": k, "sampler": 0} for k in range(len(image_names))]
    material_names = list(materials)
    gl_materials = []
    for name in material_names:
        m = json.loads(json.dumps(materials[name]))
        m["name"] = name
        def tex(obj, key):
            if key in obj and isinstance(obj[key], str):
                obj[key] = {"index": image_names.index(obj[key])}
        pbr = m.setdefault("pbrMetallicRoughness", {})
        tex(pbr, "baseColorTexture")
        tex(pbr, "metallicRoughnessTexture")
        tex(m, "normalTexture")
        tex(m, "emissiveTexture")
        gl_materials.append(m)
    primitives = []
    for part in parts:
        fix_winding(part)
        pos = np.asarray(part.p, np.float32)
        nrm = np.asarray(part.n, np.float32)
        uv = np.asarray(part.uv, np.float32)
        idx = np.asarray(part.i, np.uint32 if len(part.p) > 65535 else np.uint16)
        primitives.append({
            "attributes": {"POSITION": add_accessor(pos, "VEC3", 5126, 34962),
                           "NORMAL": add_accessor(nrm, "VEC3", 5126, 34962),
                           "TEXCOORD_0": add_accessor(uv, "VEC2", 5126, 34962)},
            "indices": add_accessor(idx, "SCALAR", 5125 if idx.dtype == np.uint32 else 5123, 34963),
            "material": material_names.index(part.material), "mode": 4})
    doc = {
        "asset": {"version": "2.0", "generator": "1943 Reborn tools/xmas_models.py (CC0)"},
        "scene": 0, "scenes": [{"nodes": [0]}], "nodes": [{"mesh": 0, "name": os.path.basename(path)[:-4]}],
        "meshes": [{"primitives": primitives}], "materials": gl_materials, "textures": textures,
        "images": gl_images, "samplers": [{"magFilter": 9729, "minFilter": 9987, "wrapS": 10497, "wrapT": 10497}],
        "accessors": accessors, "bufferViews": views, "buffers": [{"byteLength": len(blob)}]}
    if not textures:
        for k in ("textures", "images", "samplers"):
            del doc[k]
    js = json.dumps(doc, separators=(",", ":")).encode()
    js += b" " * (-len(js) % 4)
    while len(blob) % 4:
        blob.append(0)
    out = struct.pack("<III", 0x46546C67, 2, 12 + 8 + len(js) + 8 + len(blob))
    out += struct.pack("<II", len(js), 0x4E4F534A) + js + struct.pack("<II", len(blob), 0x004E4942) + bytes(blob)
    with open(path, "wb") as f:
        f.write(out)
    tris = sum(len(p.i) // 3 for p in parts)
    print(f"{os.path.relpath(path)}: {tris} triangles, {len(images)} textures, {len(out) // 1024} KB")


# ---------------------------------------------------------------------------------------------------------------
# The models

def gift_box():
    """A wrapped present, 0.36 x 0.26 x 0.36 m: red paper (the renderer turns the reds to another colour per present),
    a gold ribbon both ways round it and a bow on top. On y = 0, centred."""
    size = 512
    grain = fbm(size, 8, 5, 11)
    fold = fbm(size, 4, 3, 12)
    # The paper: a deep red with a faint pattern of small diamonds pressed in, and the creases of its wrapping.
    yy, xx = np.mgrid[0:size, 0:size] / size
    diamonds = (np.abs(((xx * 12) % 1) - 0.5) + np.abs(((yy * 12) % 1) - 0.5) < 0.18).astype(np.float64)
    red = np.stack([0.62 + 0.06 * grain - 0.07 * diamonds, 0.05 + 0.02 * grain, 0.06 + 0.02 * grain], axis=-1)
    red *= (0.92 + 0.08 * fold)[..., None]
    paper_height = 0.4 * grain + 0.6 * fold - 0.15 * diamonds
    ribbon_grain = fbm(size, 16, 3, 13)
    # The ribbon: satin threads along u.
    threads = 0.5 + 0.5 * np.sin(xx * size * 0.8 + ribbon_grain * 3)
    gold = np.stack([0.93 + 0.0 * threads, 0.74 + 0.04 * threads, 0.30 + 0.05 * threads], axis=-1)
    # (D601: the paper's photo under its pattern and creases; the ribbon's satin weave.)
    images = {}
    materials = {
        "paper": photo_set(images, "paper", "paper", size, 1, None, 0.55, under=red, height=paper_height,
                           height_strength=3.0),
        "ribbon": photo_set(images, "ribbon", "satin", size, 4, None, 0.32, metal=0.75, strength=0.6, under=gold,
                            height=threads * 0.3 + ribbon_grain * 0.2, height_strength=2.0, double=True),
    }
    w, h, d = 0.36, 0.26, 0.36
    paper = Part("paper")
    paper.box((-w / 2, 0, -d / 2), (w / 2, h, d / 2))
    ribbon = Part("ribbon")
    band, lift = 0.055, 0.0025
    ribbon.box((-w / 2 - lift, -lift, -band / 2), (w / 2 + lift, h + lift, band / 2))
    ribbon.box((-band / 2, -lift, -d / 2 - lift), (band / 2, h + lift, d / 2 + lift))
    # The bow: two loops and two tails of flat ribbon, and a knot.
    top = h + lift
    for side in (-1, 1):
        loop = []
        for k in range(17):
            t = k / 16 * 2 * math.pi
            loop.append((side * (0.055 + 0.05 * math.cos(t + math.pi)) + side * 0.0,
                         top + 0.045 - 0.045 * math.cos(t) * 0.8 + 0.01, 0.012 * math.sin(t)))
        ribbon.tube(loop, 0.013, 8, closed=True, radius_at=None)
        ribbon.tube([(side * 0.01, top + 0.004, 0.0), (side * 0.06, top + 0.003, 0.06 * side),
                     (side * 0.09, top + 0.002, 0.11 * side)], 0.010, 8)
    ribbon.sphere((0, top + 0.018, 0), 0.022, 12, 8, scale=(1, 0.8, 1))
    write_glb(os.path.join(OUT, "gift_box.glb"), [paper, ribbon], materials, images)


def santa_hat():
    """Santa's hat, for the soldiers' heads (piece 7): red felt (the renderer turns the reds green for the elves'), a
    white fur brim and a white bobble on the tip, which droops back. Its brim's bottom at y = 0, round the head's
    crown (0.105 m inside), the front +z; 0.27 m tall before the droop."""
    size = 256
    grain = fbm(size, 16, 5, 21)
    nap = fbm(size, 64, 2, 22)
    yy, xx = np.mgrid[0:size, 0:size] / size
    # The felt: a deep red, its nap and a few soft creases round the cone.
    crease = 0.5 + 0.5 * np.sin(xx * 2 * math.pi * 5 + grain * 4)
    felt = np.stack([0.56 + 0.05 * grain, 0.035 + 0.015 * grain, 0.04 + 0.015 * grain], axis=-1)
    felt *= (0.86 + 0.08 * crease + 0.06 * nap)[..., None]
    # The fur: off white, long fibres along v with tufts.
    fibres = fbm(size, 8, 4, 23) * 0.5 + 0.5 * (0.5 + 0.5 * np.sin(xx * size * 0.9 + fbm(size, 4, 3, 24) * 12))
    fur = np.stack([0.90 + 0.06 * fibres, 0.89 + 0.06 * fibres, 0.86 + 0.06 * fibres], axis=-1)
    fur *= (0.82 + 0.18 * fbm(size, 32, 3, 25))[..., None]
    # (D601: the felt's and the fur's photos under our creases and fibres.)
    images = {}
    materials = {
        "felt": photo_set(images, "felt", "felt", size, 1, None, 0.88, under=felt, height=0.6 * crease + 0.4 * nap,
                          height_strength=1.5),
        "fur": photo_set(images, "fur", "fur", size, 2, None, 0.96, under=np.clip(fur, 0, 1), height=fibres,
                         height_strength=4.0),
    }
    tall = 0.27
    felt_part = Part("felt")
    profile = [(0.104, 0.012), (0.102, 0.04), (0.094, 0.075), (0.080, 0.115), (0.062, 0.155), (0.044, 0.19),
               (0.028, 0.22), (0.015, 0.245), (0.004, tall)]
    felt_part.lathe(profile, 24, bend=lambda y: (0.0, -0.15 * (max(y - 0.04, 0.0) / (tall - 0.04)) ** 2.2))
    fur_part = Part("fur")
    ring = [(0.108 * math.cos(t), 0.022, 0.116 * math.sin(t))
            for t in (k / 32 * 2 * math.pi for k in range(32))]
    fur_part.tube(ring, 0.023, 10, closed=True, v_scale=4.0)
    fur_part.sphere((0.0, tall - 0.012, -0.155), 0.034, 14, 10)
    write_glb(os.path.join(OUT, "santa_hat.glb"), [felt_part, fur_part], materials, images)


def gumdrop():
    """A gumdrop, the sweets on the gingerbread houses' roofs (piece 8): a sugared dome, white (the renderer tints
    each instance red, green, orange or white), its foot at y = 0, 0.32 m across and 0.24 m tall: big enough to be
    seen on a roof from the ground."""
    size = 128
    sugar = fbm(size, 48, 2, 31)
    images = {}  # (D601: the sugar's photo, plaster's grain, under our crystals)
    materials = {
        "sugar": photo_set(images, "sugar", "sugar", size, 1, None, 0.55,
                           under=np.clip(np.stack([0.86 + 0.1 * sugar] * 3, axis=-1), 0, 1), height=sugar,
                           height_strength=3.0),
    }
    part = Part("sugar")
    profile = [(0.0, 0.0), (0.16, 0.0), (0.158, 0.03), (0.148, 0.08), (0.13, 0.14), (0.105, 0.185), (0.07, 0.218),
               (0.035, 0.235), (0.0, 0.24)]
    part.lathe(profile, 20)
    write_glb(os.path.join(OUT, "gumdrop.glb"), [part], materials, images)


def plain(rgb, rough, metal=0.0, normal=None, double=False):
    """A material of one colour (linear rgb), its roughness and metalness, and a normal texture's name."""
    m = {"pbrMetallicRoughness": {"baseColorFactor": [rgb[0], rgb[1], rgb[2], 1.0], "metallicFactor": metal,
                                  "roughnessFactor": rough}}
    if normal:
        m["normalTexture"] = normal
    if double:
        m["doubleSided"] = True
    return m


def santa_sleigh():
    """Santa in his sleigh, for the air raid's run (piece 9): a red lacquered sleigh on gold runners curling up at the
    front, Santa on its seat holding the reins (red coat, white fur and beard, his hat), a sack of presents behind
    him. Its runners' bottom at y = 0, the front +z, 3.4 m long; the reindeer (reindeer.glb) are drawn ahead of it."""
    size = 128
    grain = fbm(size, 24, 3, 41)
    # (D601: the photo textures on all but the lacquer, which keeps its fine grain under the gloss, and the skin.)
    images = {"grain_normal": png_bytes(normal_map(grain, 2.0)),
              "paper_normal": jpg_bytes(photo_normal("paper", 128, 1), 95)}
    materials = {
        "lacquer": plain((0.42, 0.012, 0.014), 0.28, 0.0, "grain_normal"),
        "gold": photo_set(images, "gold", "brushed", 256, 2, (0.83, 0.58, 0.20), 0.30, metal=1.0, strength=0.4),
        "wood": photo_set(images, "wood", "wood", 256, 2, (0.16, 0.07, 0.03), 0.70),
        "coat": photo_set(images, "coat", "felt", 256, 4, (0.45, 0.02, 0.02), 0.85),
        "fur": photo_set(images, "fur", "fur", 256, 4, (0.86, 0.85, 0.82), 0.95),
        "skin": plain((0.62, 0.36, 0.27), 0.60),
        "leather": photo_set(images, "leather", "leather", 256, 4, (0.025, 0.02, 0.018), 0.45),
        "sack": photo_set(images, "sack", "satin", 256, 4, (0.30, 0.17, 0.07), 0.95, strength=1.2),
        "paper_green": plain((0.03, 0.24, 0.06), 0.5, 0.0, "paper_normal"),
        "paper_blue": plain((0.03, 0.07, 0.32), 0.5, 0.0, "paper_normal"),
        "paper_gold": plain((0.70, 0.52, 0.16), 0.35, 0.6, "paper_normal"),
    }
    lac, gold, wood, coat, fur = Part("lacquer"), Part("gold"), Part("wood"), Part("coat"), Part("fur")
    skin, leather, sack = Part("skin"), Part("leather"), Part("sack")
    papers = [Part("paper_green"), Part("paper_blue"), Part("paper_gold")]
    # The runners: along z at each side, curling up and back over at the front.
    for x in (-0.62, 0.62):
        path = [(x, 0.06, -1.55), (x, 0.05, -0.8), (x, 0.05, 0.4), (x, 0.08, 1.1), (x, 0.22, 1.5), (x, 0.48, 1.72),
                (x, 0.78, 1.70), (x, 0.92, 1.52), (x, 0.85, 1.36), (x, 0.70, 1.40)]
        gold.tube(path, 0.035, 10)
        for z in (-1.2, -0.2, 0.8):  # the struts up to the body
            gold.tube([(x, 0.06, z), (x * 0.95, 0.38, z + 0.05)], 0.025, 8)
    # The body: a floor, two sides sweeping up to a high back, a dashboard curving up at the front; gold trim on top.
    lac.box((-0.66, 0.36, -1.45), (0.66, 0.46, 1.05))
    for side in (-1, 1):
        def at(u, v, side=side):
            z = -1.45 + u * 2.5
            top = 0.46 + 0.62 + 0.28 * (1.0 - u) ** 2 + 0.25 * max(u - 0.75, 0.0) / 0.25
            y = 0.46 + v * (top - 0.46)
            x = side * (0.66 + 0.10 * math.sin(v * math.pi * 0.5))
            return (x, y, z), (side, 0.0, 0.0)
        lac.grid(6, 16, at)
        trim = []
        for k in range(17):
            u = k / 16
            top = 0.46 + 0.62 + 0.28 * (1.0 - u) ** 2 + 0.25 * max(u - 0.75, 0.0) / 0.25
            trim.append((side * 0.76, top, -1.45 + u * 2.5))
        gold.tube(trim, 0.04, 8)
    lac.box((-0.76, 0.46, -1.55), (0.76, 1.55, -1.43))  # the back
    lac.box((-0.70, 0.46, 0.98), (0.70, 1.35, 1.10))    # the dashboard
    gold.tube([(-0.76, 1.55, -1.49), (0.76, 1.55, -1.49)], 0.045, 8)
    gold.tube([(-0.70, 1.35, 1.04), (0.70, 1.35, 1.04)], 0.04, 8)
    wood.box((-0.62, 0.46, -1.40), (0.62, 0.80, -0.55))  # the seat
    # Santa, sitting: his coat over a round body, a belt, his arms out to the reins, his head, beard and hat.
    coat.sphere((0.0, 1.12, -0.95), 0.36, 16, 12, scale=(1.05, 1.05, 0.9))
    coat.sphere((0.0, 0.92, -0.78), 0.33, 16, 10, scale=(1.05, 0.8, 0.95))  # (his lap)
    leather.tube([(math.cos(t) * 0.375, 0.95, -0.95 + math.sin(t) * 0.33) for t in
                  (k / 24 * 2 * math.pi for k in range(24))], 0.035, 6, closed=True)
    gold.box((-0.06, 0.91, -0.64), (0.06, 1.00, -0.60))
    for x in (-1, 1):
        coat.tube([(x * 0.33, 1.30, -0.95), (x * 0.40, 1.15, -0.70), (x * 0.26, 1.08, -0.42)], 0.09, 10)
        fur.tube([(x * 0.27, 1.08, -0.45), (x * 0.25, 1.08, -0.38)], 0.10, 10)
        leather.sphere((x * 0.24, 1.08, -0.32), 0.065, 10, 8)
        coat.tube([(x * 0.16, 0.85, -0.60), (x * 0.18, 0.80, -0.15), (x * 0.18, 0.55, 0.05)], 0.11, 10)
        leather.sphere((x * 0.18, 0.50, 0.10), 0.10, 10, 8, scale=(0.9, 0.8, 1.4))
    skin.sphere((0.0, 1.62, -0.92), 0.17, 16, 12)
    fur.sphere((0.0, 1.50, -0.82), 0.17, 14, 10, scale=(1.0, 1.25, 0.75))   # the beard
    fur.sphere((0.0, 1.62, -0.77), 0.07, 10, 8, scale=(1.4, 0.5, 0.6))      # the moustache
    skin.sphere((0.0, 1.66, -0.76), 0.035, 8, 6)                             # the nose
    fur.tube([(math.cos(t) * 0.18, 1.73, -0.92 + math.sin(t) * 0.18) for t in
              (k / 24 * 2 * math.pi for k in range(24))], 0.045, 8, closed=True)
    coat.lathe([(0.17, 1.74), (0.15, 1.84), (0.10, 1.95), (0.05, 2.03), (0.01, 2.08)], 16, axis_at=(0, 0, -0.92),
               bend=lambda y: (0.0, -0.25 * ((y - 1.74) / 0.34) ** 2))
    fur.sphere((0.0, 2.03, -1.20), 0.06, 10, 8)
    # The reins: from his hands forward over the dashboard (to the reindeer's harness, drawn with them).
    for x in (-1, 1):
        leather.tube([(x * 0.24, 1.08, -0.30), (x * 0.24, 1.25, 0.6), (x * 0.20, 1.10, 1.7)], 0.012, 5)
    # The sack behind him, presents showing at its mouth.
    sack.sphere((0.0, 1.05, -1.25), 0.42, 16, 12, scale=(1.3, 1.25, 0.55))
    sack.lathe([(0.26, 1.45), (0.18, 1.55), (0.22, 1.62)], 14, axis_at=(0, 0, -1.25))
    for k, (x, y, z, w) in enumerate([(-0.10, 1.62, -1.25, 0.22), (0.14, 1.66, -1.22, 0.18), (0.0, 1.72, -1.30, 0.16)]):
        papers[k % 3].box((x - w / 2, y - w / 2, z - w / 2), (x + w / 2, y + w / 2, z + w / 2))
    write_glb(os.path.join(OUT, "santa_sleigh.glb"), [lac, gold, wood, coat, fur, skin, leather, sack] + papers,
              materials, images)


def reindeer():
    """A flying reindeer, for the sleigh's team (piece 9): its body along +z (the way it flies), legs stretched out
    before and behind it as in a leap, its neck up, antlers, a red harness with a gold bell. Its hooves' line at
    y = 0, about 2 m from nose to tail. The lead one is drawn with a glowing red nose (red_nose.glb) on it."""
    images = {}  # (D601: the fur's photo for its coat, leather's for its harness)
    materials = {
        "hide": photo_set(images, "hide", "fur", 256, 4, (0.20, 0.11, 0.05), 0.90),
        "pale": photo_set(images, "pale", "fur", 256, 4, (0.55, 0.46, 0.34), 0.92),
        "dark": plain((0.035, 0.025, 0.02), 0.55),
        "antler": plain((0.50, 0.40, 0.28), 0.70),
        "harness": photo_set(images, "harness", "leather", 256, 2, (0.38, 0.02, 0.02), 0.45),
        "bell": plain((0.83, 0.58, 0.20), 0.25, 1.0),
    }
    hide, pale, dark, antler = Part("hide"), Part("pale"), Part("dark"), Part("antler")
    harness, bell = Part("harness"), Part("bell")
    hide.sphere((0.0, 1.05, 0.0), 0.40, 18, 12, scale=(0.75, 0.85, 1.55))       # the body
    pale.sphere((0.0, 0.88, 0.0), 0.33, 14, 10, scale=(0.7, 0.5, 1.4))          # the belly
    pale.sphere((0.0, 1.10, -0.60), 0.14, 10, 8, scale=(1.0, 1.0, 0.7))         # the tail
    hide.tube([(0.0, 1.20, 0.45), (0.0, 1.45, 0.62), (0.0, 1.62, 0.70)], 0.16, 12, radius_at=lambda t: 0.19 - 0.07 * t)
    pale.tube([(0.0, 1.12, 0.52), (0.0, 1.38, 0.68)], 0.10, 10)                 # the throat's ruff
    hide.sphere((0.0, 1.70, 0.80), 0.15, 14, 10, scale=(0.8, 0.8, 1.35))        # the head
    hide.sphere((0.0, 1.64, 0.98), 0.09, 10, 8, scale=(0.9, 0.85, 1.2))         # the muzzle
    dark.sphere((0.0, 1.64, 1.08), 0.045, 8, 6)                                 # the nose
    for x in (-1, 1):
        dark.sphere((x * 0.09, 1.76, 0.86), 0.025, 8, 6)                        # the eyes
        hide.sphere((x * 0.13, 1.82, 0.72), 0.05, 8, 6, scale=(1.6, 0.6, 0.9))  # the ears
        # The antlers: a beam back and up, three tines.
        beam = [(x * 0.06, 1.82, 0.76), (x * 0.18, 2.02, 0.70), (x * 0.30, 2.22, 0.58), (x * 0.36, 2.42, 0.42),
                (x * 0.34, 2.58, 0.30)]
        antler.tube(beam, 0.028, 6, radius_at=lambda t: 0.032 - 0.02 * t)
        for (bx, by, bz), (tx, ty, tz) in [((0.18, 2.02, 0.70), (0.20, 2.22, 0.86)),
                                           ((0.30, 2.22, 0.58), (0.40, 2.42, 0.68)),
                                           ((0.36, 2.42, 0.42), (0.52, 2.55, 0.48))]:
            antler.tube([(x * bx, by, bz), (x * tx, ty, tz)], 0.02, 6, radius_at=lambda t: 0.02 - 0.012 * t)
        # The legs: the front pair stretched forward, the hind pair back, as in a leap.
        hide.tube([(x * 0.16, 0.95, 0.42), (x * 0.17, 0.62, 0.78), (x * 0.16, 0.35, 1.10)], 0.07, 8,
                  radius_at=lambda t: 0.08 - 0.04 * t)
        hide.tube([(x * 0.18, 0.95, -0.42), (x * 0.18, 0.62, -0.78), (x * 0.17, 0.35, -1.12)], 0.08, 8,
                  radius_at=lambda t: 0.10 - 0.055 * t)
        dark.sphere((x * 0.16, 0.30, 1.16), 0.05, 8, 6, scale=(1.0, 0.8, 1.3))
        dark.sphere((x * 0.17, 0.30, -1.18), 0.05, 8, 6, scale=(1.0, 0.8, 1.3))
    # The harness: a band round the chest and a collar with a gold bell.
    harness.tube([(math.cos(t) * 0.31, 1.05 + math.sin(t) * 0.35, 0.28) for t in
                  (k / 20 * 2 * math.pi for k in range(20))], 0.035, 6, closed=True)
    harness.tube([(math.cos(t) * 0.17, 1.42 + math.sin(t) * 0.12, 0.60) for t in
                  (k / 16 * 2 * math.pi for k in range(16))], 0.035, 6, closed=True)
    bell.sphere((0.0, 1.27, 0.66), 0.06, 10, 8)
    write_glb(os.path.join(OUT, "reindeer.glb"), [hide, pale, dark, antler, harness, bell], materials, images)


def red_nose():
    """The lead reindeer's red nose (piece 9): a small sphere, drawn glowing, on the reindeer's at (0, 1.64, 1.08)."""
    nose = Part("nose")
    nose.sphere((0.0, 0.0, 0.0), 0.06, 12, 8)
    write_glb(os.path.join(OUT, "red_nose.glb"), [nose], {"nose": plain((0.75, 0.02, 0.02), 0.3)}, {})


MODELS = {"gift_box": gift_box, "santa_hat": santa_hat, "gumdrop": gumdrop, "santa_sleigh": santa_sleigh,
          "reindeer": reindeer, "red_nose": red_nose}


def main(names):
    os.makedirs(OUT, exist_ok=True)
    for name in names or MODELS:
        MODELS[name]()


if __name__ == "__main__":
    main(sys.argv[1:])
