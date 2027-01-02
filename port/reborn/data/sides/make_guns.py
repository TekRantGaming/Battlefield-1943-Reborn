"""guns.pack: the hand weapons of the two sides on the Isle of Arran, all our own models and pictures, and the moves for the MP40's hands.

    python make_guns.py            what Blender made (local/r2d/factions/work/guns/made, by gunlib.py and m_*.py there) -> guns.pack, guns.h

A model, NAME/LEVEL/SURFACE: u8 pieces, pieces x (u8 number, 3 f32 its place at rest on the gun), u16 corners, u16 triangles, 3 f32 from,
3 f32 step, corners x (3 u16 place, 3 i8 normal, 3 i8 and 3 i8 the two directions of the picture, 2 u16 place in the picture, u8 piece), triangles x 3 u16
A picture, NAME/c and NAME/n: a file as the game has them. NAME/m: where its metal is, a small map.
Moves, moves/FILE: u8 letters, the name of the game's file that comes into the place of FILE, then a list. A list (places/GUN is one too): u32 sum of the game's file, u32 where its Granny part begins or 0, u32 many, many x (u32 place, u32 kind: 0 set, 1 add a length, u32 value), bytes that are added.
"""
import json, os, struct, sys
import numpy as np
from PIL import Image
import pack
D = os.path.abspath(os.path.join(pack.HERE, *['..'] * 6)); WORK = os.path.join(D, 'local', 'r2d', 'factions', 'work', 'guns'); MADE = os.path.join(WORK, 'made')
sys.path.insert(0, WORK); sys.path.insert(0, os.path.join(D, 'local', 'r2d', 'rush', 'station-lab')); sys.dont_write_bytecode = True

BAKELITE = 'brown'             # or 'black': the MP40's

# name: what it is made from, the pieces' places at rest on the gun, the small map of its metal; picture: 'c' and 'n', 'c' alone, or
# 'a' for one whose fourth colour says where metal is
RIFLE = {9: (0, 0, 0), 34: (0, 0, 0), 39: (0, .075, .51), 41: (-.019, .095, .526), 42: (0, .048, .388), 43: (0, .11, .5), 44: (0, .103, .582), 89: (0, .075, .51)}
GUNS = {
    'mp40': dict(made={'brown': 'mp40', 'black': 'mp40black'}[BAKELITE], rest={9: (0, 0, 0), 39: (0, .037, .692), 41: (0, .156, .401), 42: (0, .082, .474)}, mask=(128, 128), light=dict(deep=(.85, 1), wood=(1.5, 1.45, 1.4))),
    'g43': dict(rest=RIFLE, mask=(128, 64), light=dict(deep=(.75, .95), wood=(1.22, 1.32, 1.3))),
    'no4': dict(rest=RIFLE, mask=(128, 64), light=dict(wood=(1.05, 1.15, 1.1))),
    'no4t': dict(rest={9: (0, 0, 0), 39: (0, .123, .334), 41: (0, .078, .348), 43: (0, .077, .352), 44: (-.004, .112, .451), 89: (-.003, .122, .399)}, mask=(128, 64), light=dict(wood=(1.05, 1.15, 1.1))),
    'p38': dict(rest={9: (0, 0, 0), 39: (0, -.028, -.007), 41: (0, .066, .087), 42: (0, .021, .043), 43: (0, .055, .02), 44: (0, .055, .02)}, picture='a', light=dict(deep=(.8, .95), wood=(1.4, 1.4, 1.35))),
    'blades': dict(rest={9: (0, 0, 0), 45: (0, 0, 0)}, picture='c', light=dict(deep=(.72, 1))),
    'knife': dict(rest={9: (0, 0, 0)}, light=dict(deep=(.72, 1))),
    'mills': dict(rest={9: (0, 0, 0), 39: (0, .0482, -.0111), 42: (.0101, .0559, .0214), 89: (.0124, .0477, -.0111)}, light=dict(deep=(.52, .56), rich=2.3)),
    'stick': dict(rest={9: (0, 0, 0), 39: (0, .0648, .0005), 42: (-.0024, .0629, -.0009), 89: (.0119, .0627, 0)}, light=dict(deep=(.72, .78), rich=2, tint=(1.12, 1.05, .8))),
    'stickhead': dict(made='stick', rest={34: (0, 0, 0)}, picture='', what=True),
}


def norm(a): return a / np.maximum(np.linalg.norm(a, axis=-1, keepdims=True), 1e-12)


def model(z, level, surface, rest):
    V, N, U, T = z['v%d' % level], z['n%d' % level], z['u%d' % level], z['t%d' % level]; keep = z['s%d' % level] == surface; T, Q = T[keep], z['q%d' % level][keep]
    c = T.ravel(); V, N, U, Q = V[c], norm(N[c]), U[c].copy(), np.repeat(Q, 3); U[:, 1] = 1 - U[:, 1]; n = len(V)
    a, b, d = (np.arange(0, n, 3) + k for k in range(3)); e1, e2, u1, u2 = V[b] - V[a], V[d] - V[a], U[b] - U[a], U[d] - U[a]; s = np.sign(u1[:, 0] * u2[:, 1] - u2[:, 0] * u1[:, 1])
    du, dv = (e1 * u2[:, 1:] - e2 * u1[:, 1:]) * s[:, None], (e2 * u1[:, :1] - e1 * u2[:, :1]) * s[:, None]; hand = np.repeat(s, 3)
    # one corner for all triangles that agree on it
    key = np.round(np.c_[V * 2e4, N * 60, U * 4096, Q, hand]).astype(np.int64); _, first, inv = np.unique(key, axis=0, return_index=True, return_inverse=True); inv = inv.ravel(); m = len(first)
    X, Y = np.zeros((m, 3)), np.zeros((m, 3)); np.add.at(X, inv, np.repeat(du, 3, 0)); np.add.at(Y, inv, np.repeat(dv, 3, 0)); V, N, U, Q = V[first], N[first], U[first], Q[first]
    X = norm(X - N * (X * N).sum(1, keepdims=True)); Y = norm(Y - N * (Y * N).sum(1, keepdims=True)); F = inv.reshape(-1, 3); F = F[(F[:, 0] != F[:, 1]) & (F[:, 1] != F[:, 2]) & (F[:, 0] != F[:, 2])]
    # in the order in which the triangles ask for them
    order = np.full(m, -1); F2 = F.ravel(); u, i = np.unique(F2, return_index=True); order[u[np.argsort(i)]] = np.arange(len(u)); back = np.argsort(np.where(order < 0, m, order))[:len(u)]; F = order[F]; V, N, U, Q, X, Y = (x[back] for x in (V, N, U, Q, X, Y)); m = len(V)
    lo = V.min(0); st = np.maximum(np.ptp(V, axis=0), 1e-6) / 65535; r = np.zeros(m, [('p', '>u2', 3), ('n', 'i1', 3), ('a', 'i1', 3), ('b', 'i1', 3), ('u', '>u2', 2), ('q', 'u1')])
    r['p'] = np.round((V - lo) / st); i8 = lambda x: np.round(x * 127).clip(-127, 127); r['n'], r['a'], r['b'] = i8(N), i8(-Y), i8(-X); r['u'] = np.round(U.clip(0, 1) * 65535); r['q'] = Q
    assert m < 65536 and set(Q) <= set(rest), sorted(set(Q))
    return bytes([len(rest)]) + b''.join(struct.pack('>B3f', k, *v) for k, v in sorted(rest.items())) + struct.pack('>HH6f', m, len(F), *lo, *st) + r.tobytes() + F.astype('>u2').tobytes(), (m, len(F))


def for_the_game(name, deep=(.56, .85), rich=1., wood=(1, 1, 1), tint=(1, 1, 1)):
    """The game lays the sky's light over metal, so its own pictures of metal are much darker than they look in a match. Ours, which are
    painted as they should look, are made darker here: `deep` for the dark tones and for worn edges; `wood` is what the rest gains.
    `rich`, for the grenades, whose surface is metal all over: what a pale colour gains, for the sky makes it paler, and `tint`."""
    a = np.asarray(Image.open(os.path.join(MADE, name + '_c.png')).convert('RGB'), float); m = np.asarray(Image.open(os.path.join(MADE, name + '_m.png')).convert('L'), float)
    grey = a.mean(2, keepdims=True); t = np.clip((grey - 95) / 80, 0, 1); k = deep[0] + (deep[1] - deep[0]) * t * t * (3 - 2 * t); colour = np.ptp(a, axis=2, keepdims=True)
    if rich != 1: m = m * 0 + 255; rich = 1 + (rich - 1) * np.clip(1 - colour / 100, 0, 1)
    else: rich = np.clip(colour / 30, .3, 1)  # steel is grey: the sky brings the blue
    share = m[:, :, None] / 255; metal = np.clip(grey + (a - grey) * rich, 0, 255) * k * np.array(tint)
    return np.clip(metal * share + a * np.array(wood) * (1 - share), 0, 255), m


def picture(name, normal=False, **how):
    import tex_write
    a = np.asarray(Image.open(os.path.join(MADE, name + '_n.png')).convert('RGB'), float) if normal else for_the_game(name, **how)[0]
    return tex_write.write(18 if normal else 0, 0 if normal else 1, tex_write.mips(a, normal=normal, srgb=not normal))


def with_metal(name, **how):
    import tex_write
    return tex_write.write(2, 1, tex_write.mips(np.dstack(for_the_game(name, **how)), srgb=True))


def head(z, level):
    """The head of the stick grenade alone, lying along the barrel: the rifle grenade of the Gewehr 43."""
    V, N, T = z['v%d' % level], z['n%d' % level], z['t%d' % level]; keep = V[T][:, :, 1].min(1) > .0405; turn = lambda a: np.c_[a[:, 0], -a[:, 2], a[:, 1]]
    return {'v%d' % level: turn(V) + (0, -.002, .035), 'n%d' % level: turn(N), 'u%d' % level: z['u%d' % level], 't%d' % level: T[keep], 'q%d' % level: np.full(keep.sum(), 34), 's%d' % level: z['s%d' % level][keep]}


def small(path, size):
    a = np.asarray(Image.open(path).convert('L').resize(size, Image.BOX)); return pack.colours(a[:, :, None])


def moves(out):
    """Which movements of the game take whose place, and what is changed in them."""
    import zlib
    import arm_patch, lab, probe
    A = 'animations/weapons/handheld/'; known = {}
    for n in ('thompson', 'm1911a1', 'us_longknife_knife'): known.update({k: v[0] for k, v in lab.arm(n).items()})
    known.update({k: v[0] for k, v in lab.C.items()})
    def one(from_, to, patch=False):
        b = known[from_ + '.res']; ops, tail = arm_patch.patch(from_) if patch else ([], b''); at = arm_patch.tracks(from_)[1].at if ops else 0
        name = from_ + '.res'; out['moves/' + to + '.res'] = bytes([len(name)]) + name.encode() + struct.pack('>3I', zlib.crc32(b), at, len(ops)) + b''.join(struct.pack('>II', p, k) + (struct.pack('>f', v) if k else struct.pack('>I', v)) for p, k, _, v in ops) + tail
    T, N = A + 'beach/thompson/', A + 'nambu100/'; aim = ['3p/poses_crouchaim_generatedaimanimation', '3p/poses_standaim_generatedaimanimation']
    for c in probe.L: one(c, N + c[len(T):], True)
    for c in ['1p/1p_zoomfiredelta'] + ['3p/' + x for x in ('deltacrouchfire', 'deltacrouchfirerelease', 'deltacrouchfirestart', 'deltastandfire', 'deltastandfirerelease', 'deltastandfirestart')] + aim: one(T + c, N + c)
    for a, b in ((A + 'm1911a1/', A + 'beach/jap_nambu_pistol/'), (A + 'beach/us_longknife_knife/', A + 'beach/jap_shingunto_knife/')):
        for c in sorted(k[len(a):-4] for k in known if k.startswith(a) and k.endswith('.res')):
            if c != '1p/1p_zoomwalkdelta': one(a + c, b + c)
    for c, d in zip(aim + aim[::-1], aim + ['3p/poses_runaimbackwards_generatedaimanimation', '3p/poses_sneakaim_generatedaimanimation']): one(A + 'us_rif_xm8/' + c, A + 'beach/jap_shingunto_knife/' + d)


def places(out, file, name, rest):
    """Where a gun's pieces stand when nobody holds it (Mesh3pTransforms): only the lengths of ours, counted from its body's."""
    import zlib
    import dbxat
    b = dbxat.get(dbxat.B + file); at, = [o for q, a, k, v, o in dbxat.nodes(b) if q.endswith('/Mesh3pTransforms')]; body = np.frombuffer(b, '>f4', 3, at + 9 * 64 + 48)
    L = [(at + k * 64 + 48 + 4 * i, 0, float(body[i] + v[i])) for k, v in rest.items() if k != 9 for i in range(3)]
    out['places/' + name] = struct.pack('>3I', zlib.crc32(b), 0, len(L)) + b''.join(struct.pack('>IIf', *x) for x in L)


def stance(out):
    """Which numbers of the long knife's tree of movements (3p) go into the sword's: the soldier holds the German knife before him in one hand, not over his head in both."""
    import zlib
    import k3w
    D = lambda n: '%s/%s_animtree3p.dbx' % (n, n)
    a, A, ca, na = k3w.parse(D('jap_shingunto_knife')); b, B, cb, nb = k3w.parse(D('us_longknife_knife')); L = []; short = lambda m: m.replace('sneakaim', 'crouchaim').replace('runaimbackwards', 'standaim')
    def put(x, y):
        assert len(x[1]) == len(y[1]); L.append((x[0], y[0], len(y[1])))
    for _, i, m in na:
        if 'parachute' in m: continue
        j = next(j for _, j, n in nb if n == short(m) and len(j) == len(i)); put(next(c[1:] for c in ca if c[0] == i), next(c[1:] for c in cb if c[0] == j))
        for x, y in zip(i, j):
            x, y = A[x.upper()], B[y.upper()]; assert x['AimBoneName'][1] == y['AimBoneName'][1]
            for f in ('AimBoneWorldRotation', 'AimPositionBoneBaseTransforms', 'AimDirections'): put(x[f], y[f])
    out['stance/knife'] = struct.pack('>3I', zlib.crc32(a), zlib.crc32(b), len(L)) + b''.join(struct.pack('>3I', *x) for x in L); print('stance', len(L), 'rows of numbers')


def main():
    out = {}
    for name, g in GUNS.items():
        made = g.get('made', name); z = np.load(os.path.join(MADE, made + '.npz')); said = []
        for level in range(4):
            y = head(z, level) if g.get('what') else z
            for surface in sorted(set(y['s%d' % level])): out['%s/%d/%d' % (name, level, surface)], m = model(y, level, surface, g['rest']); said.append(m)
        print(name, 'corners and triangles', said); how = g.get('picture', 'cn')
        if how == 'a': out[name + '/c'] = with_metal(made, **g.get('light', {}))
        elif 'c' in how: out[name + '/c'] = picture(made, **g.get('light', {}))
        if 'n' in how or how == 'a': out[name + '/n'] = picture(made, True)
        if g.get('mask'): out[name + '/m'] = small(os.path.join(MADE, made + '_m.png'), g['mask'])
    places(out, 'nambu100/nambu100.dbx', 'nambu100', GUNS['mp40']['rest']); places(out, 'jap_nambu_pistol/nambu_pistol.dbx', 'nambu_pistol', GUNS['p38']['rest'])
    moves(out); stance(out); pack.write('guns', out)


main()
