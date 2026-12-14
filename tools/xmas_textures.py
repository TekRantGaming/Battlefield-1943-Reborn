"""The Christmas event's photo textures (NativeXRenderer D601): CC0 texture sets from ambientCG, packed for the renderer.

TekRantGaming, 12 Dec 2026: "Can everything be textured now?", and the choice of CC0 photo textures over our own. The
boss mode's tree, its minions and its thrown things, Santa's Air Raid's targets, the decorations (firs, snowmen,
tinsel) and the event's models are drawn with them (bf/third_party/native-x-renderer/src/christmas_textures.h).

The sets (ambientCG, https://ambientcg.com, by Lennart Demes: CC0 1.0, no rights reserved) are fetched by hand as their
1K-JPG zips and unpacked into one folder each (its Color, NormalGL, Roughness, Displacement and AmbientOcclusion JPGs);
this script reads that folder and writes, for each layer, three 512 x 512 JPGs into bf/data/christmas/textures (about
4 MB in all; as PNGs, 16):

    <layer>_c.jpg   its colour (sRGB), its ambient occlusion multiplied in
    <layer>_n.jpg   rg its normal (OpenGL: green up the picture), b its height
    <layer>_r.jpg   its roughness (grey)

A "grey" layer is made colourless, its brightness kept about a mean of 0.5 (in linear light), for the renderer to tint
(wrapping paper, felt, foil and so on come in many colours). The order of LAYERS is the layer index the shaders use:
keep it as christmas_textures.h's XmasPhoto.

    python -I tools/xmas_textures.py <folder of the unpacked sets>
"""
import os
import sys

import numpy as np
from PIL import Image

HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.join(HERE, "..", "bf", "data", "christmas", "textures")
SIZE = 512

# (layer, ambientCG set, "colour" or "grey")
LAYERS = [
    ("bark", "Bark014", "colour"),
    ("needles", "Moss002", "colour"),
    ("ice", "Ice003", "grey"),
    ("snow", "Snow010A", "colour"),
    ("paper", "Paper006", "grey"),
    ("satin", "Fabric019", "grey"),
    ("felt", "Fabric034", "grey"),
    ("fur", "Fabric084", "grey"),
    ("leather", "Leather026", "colour"),
    ("wood", "Wood049", "colour"),
    ("brushed", "Metal032", "grey"),
    ("iron", "Metal038", "colour"),
    ("foil", "Foil002", "grey"),
    ("biscuit", "Cork002", "colour"),
    ("sugar", "Plaster003", "grey"),
    ("rubber", "Rubber004", "grey"),
    ("coal", "Rock031", "grey"),  # 13 Dec 2026: Krampus's coal (a dark layered rock, tinted near black by the shader)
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
    if ao is not None:  # (in linear light, softened: the renderer's own light does the rest)
        occ = np.asarray(ao, dtype=np.float64)[..., None] / 255.0
        rgb = to_srgb(to_linear(rgb) * (0.35 + 0.65 * occ))
    c = np.round(np.clip(rgb, 0, 1) * 255.0).astype(np.uint8)
    n = np.zeros((SIZE, SIZE, 3), np.uint8)
    n[..., :2] = np.asarray(normal)[..., :2]
    n[..., 2] = np.asarray(height) if height is not None else 128
    rg = np.asarray(rough) if rough is not None else np.full((SIZE, SIZE), 160, np.uint8)
    Image.fromarray(c, "RGB").save(os.path.join(OUT, f"{layer}_c.jpg"), quality=90)
    Image.fromarray(n, "RGB").save(os.path.join(OUT, f"{layer}_n.jpg"), quality=94, subsampling=0)
    Image.fromarray(rg, "L").save(os.path.join(OUT, f"{layer}_r.jpg"), quality=88)


def main():
    if len(sys.argv) < 2:
        raise SystemExit(__doc__)
    folder = sys.argv[1]
    # --only <layer>[,<layer>]: pack just those (the others' files left as they are, byte for byte).
    only = sys.argv[sys.argv.index("--only") + 1].split(",") if "--only" in sys.argv else None
    os.makedirs(OUT, exist_ok=True)
    if only is None:
        for old in os.listdir(OUT):
            if old.endswith((".png", ".jpg")):
                os.remove(os.path.join(OUT, old))
    for k, (layer, name, mode) in enumerate(LAYERS):
        if only is not None and layer not in only:
            continue
        pack(folder, layer, name, mode)
        size = sum(os.path.getsize(os.path.join(OUT, f"{layer}_{s}.jpg")) for s in "cnr")
        print(f"{k:2d} {layer:8s} {name:11s} {mode:6s} {size // 1024} KB")
    with open(os.path.join(OUT, "LICENSE.txt"), "w", encoding="utf-8", newline="") as f:
        f.write("The Christmas event's photo textures: made from ambientCG's texture sets (https://ambientcg.com, by\n"
                "Lennart Demes), released under CC0 1.0 Universal (no rights reserved; no credit required).\n"
                "Packed by tools/xmas_textures.py (resized to 512 x 512, maps combined, some made colourless).\n\n")
        for layer, name, _ in LAYERS:
            f.write(f"{layer}: {name} (https://ambientcg.com/view?id={name})\n")


if __name__ == "__main__":
    main()
