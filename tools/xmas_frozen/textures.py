"""Wake Island Frozen's ice textures (docs/CHRISTMAS-FROZEN.md; TekRantGaming, 13 Dec 2026: "it should use ice textures
you find online"): CC0 texture sets from ambientCG, packed for the renderer's ice (NativeXRenderer
src/christmas_ice.cpp).

The sets (ambientCG, https://ambientcg.com, by Lennart Demes: CC0 1.0, no rights reserved) are fetched by hand as their
1K-JPG zips (https://ambientcg.com/get?file=<set>_1K-JPG.zip) and only their JPGs unpacked, into a folder of their own
each (<folder>/<set>/<set>_1K-JPG_Color.jpg and so on). This reads them and writes, for each layer, three 1024 x 1024
JPGs into bf/data/christmas/ice:

    <layer>_c.jpg   its colour (sRGB; a "grey" layer made colourless about a mean of 0.5 in linear light, for the
                    renderer to tint), its ambient occlusion multiplied in
    <layer>_n.jpg   rg its normal (OpenGL: green up the picture), b its height
    <layer>_r.jpg   its roughness (grey)

and LICENSE.txt, which sets they are. The order of LAYERS is the layer index christmas_ice.cpp uses.

    python -I tools/xmas_frozen/textures.py <folder of the unpacked sets>
"""
import os
import sys

import numpy as np
from PIL import Image

HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.join(HERE, "..", "..", "bf", "data", "christmas", "ice")
SIZE = 1024

# (layer, ambientCG set, "colour" or "grey", what it is in the ice)
LAYERS = [
    ("ice_a", "Ice004", "grey", "the ice's plates, cracks and scratches (near)"),
    ("ice_b", "Ice001", "grey", "smaller plates, mixed in for variety (far)"),
    ("drift", "Snow009A", "colour", "the wind's snow drifts along the shores"),
]


def load(folder, name, part, mode="RGB"):
    path = os.path.join(folder, name, f"{name}_1K-JPG_{part}.jpg")
    if not os.path.exists(path):
        return None
    return Image.open(path).convert(mode).resize((SIZE, SIZE), Image.LANCZOS)


def to_linear(c):
    return np.where(c <= 0.04045, c / 12.92, ((c + 0.055) / 1.055) ** 2.4)


def to_srgb(c):
    c = np.clip(c, 0.0, 1.0)
    return np.where(c <= 0.0031308, c * 12.92, 1.055 * c ** (1 / 2.4) - 0.055)


def pack(folder, layer, name, mode):
    colour = load(folder, name, "Color")
    normal = load(folder, name, "NormalGL")
    if colour is None or normal is None:
        raise SystemExit(f"{name}: its Color or NormalGL picture is missing in {folder}")
    rough = load(folder, name, "Roughness", "L")
    height = load(folder, name, "Displacement", "L")
    ao = load(folder, name, "AmbientOcclusion", "L")
    rgb = np.asarray(colour, dtype=np.float64) / 255.0
    if mode == "grey":
        lin = to_linear(rgb) @ np.array([0.2126, 0.7152, 0.0722])
        lin = lin * (0.5 / max(lin.mean(), 1e-4))
        rgb = np.repeat(to_srgb(lin)[..., None], 3, axis=-1)
    if ao is not None:
        occ = np.asarray(ao, dtype=np.float64)[..., None] / 255.0
        rgb = to_srgb(to_linear(rgb) * (0.35 + 0.65 * occ))
    c = np.round(np.clip(rgb, 0, 1) * 255.0).astype(np.uint8)
    n = np.zeros((SIZE, SIZE, 3), np.uint8)
    n[..., :2] = np.asarray(normal)[..., :2]
    n[..., 2] = np.asarray(height) if height is not None else 128
    rg = np.asarray(rough) if rough is not None else np.full((SIZE, SIZE), 60, np.uint8)
    Image.fromarray(c, "RGB").save(os.path.join(OUT, f"{layer}_c.jpg"), quality=90)
    Image.fromarray(n, "RGB").save(os.path.join(OUT, f"{layer}_n.jpg"), quality=94, subsampling=0)
    Image.fromarray(rg, "L").save(os.path.join(OUT, f"{layer}_r.jpg"), quality=88)


def main():
    if len(sys.argv) < 2:
        raise SystemExit(__doc__)
    folder = sys.argv[1]
    os.makedirs(OUT, exist_ok=True)
    for old in os.listdir(OUT):
        if old.endswith((".png", ".jpg")):
            os.remove(os.path.join(OUT, old))
    for k, (layer, name, mode, _) in enumerate(LAYERS):
        pack(folder, layer, name, mode)
        size = sum(os.path.getsize(os.path.join(OUT, f"{layer}_{s}.jpg")) for s in "cnr")
        print(f"{k} {layer:6s} {name:9s} {mode:6s} {size // 1024} KB")
    with open(os.path.join(OUT, "LICENSE.txt"), "w", encoding="utf-8", newline="") as f:
        f.write("Wake Island Frozen's ice textures: made from ambientCG's texture sets (https://ambientcg.com, by\n"
                "Lennart Demes), released under CC0 1.0 Universal (no rights reserved; no credit required).\n"
                "Packed by tools/xmas_frozen/textures.py (resized to 1024 x 1024, maps combined, the ice made\n"
                "colourless for the renderer to tint).\n\n")
        for layer, name, _, what in LAYERS:
            f.write(f"{layer}: {name} (https://ambientcg.com/view?id={name}; download "
                    f"https://ambientcg.com/get?file={name}_1K-JPG.zip): {what}\n")


if __name__ == "__main__":
    main()
