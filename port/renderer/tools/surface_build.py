"""T-0020: the Direct3D surface table, port/renderer/surface.tsv, from touches.tsv and the judgments below.

    python -I port/renderer/tools/surface_build.py port/renderer/touches.tsv port/renderer/surface.tsv

Each row gets a role (with how sure it is: known, likely, guess), a group, the sub task that answers it
(swarm/proposed/T-0020-<n>.md) and the native answer planned for it. The roles of the render state setters come
from the registers touches.tsv says they store. Edit the judgments here, then build the table again.
"""
import csv
import sys

src, out = sys.argv[1], sys.argv[2]
rows = [r for r in csv.DictReader(open(src, encoding='utf-8'), delimiter='\t')]

R = {}


def put(a, role, group, task, answer):
    R[a] = (role, group, task, answer)


T1, T2, T3, T4, T5, T6 = 'T-0020-1', 'T-0020-2', 'T-0020-3', 'T-0020-4', 'T-0020-5', 'T-0020-6'
KEEP_OBJ = 'keep the guest object and memory; the host texture is made at first use'
# Draws
put('8217FC58', 'DrawIndexedVertices (known)', 'draw', T2, 'host indexed draw from the native state; index data from the bound buffer range')
put('8217F868', 'DrawVertices (known)', 'draw', T2, 'host draw from the native state')
put('8217F820', 'DrawVerticesUP (known)', 'draw', T2, 'host draw with the caller data copied to a transient host buffer; no BeginVertices packets')
# Targets
put('82163C18', 'SetRenderTarget, the alias the engine calls (known)', 'target', T1, 'native state: target slot and its surface; the guest device fields the engine reads stay')
put('82163F70', 'SetDepthStencilSurface (known)', 'target', T1, 'native state: depth surface')
put('82164248', 'GetRenderTarget (likely)', 'target', T1, 'returns the slot with AddRef, as the original')
put('82164288', 'GetDepthStencilSurface (likely)', 'target', T1, 'returns the depth surface with AddRef, as the original')
put('8217F260', 'ClearF (known)', 'target', T2, 'host clear of the bound targets with the rect rules of the original (NULL rect is the surface or tiled size)')
put('821685D0', 'Resolve (known)', 'target', T2, 'host copy into the texture registered at the destination (registry by address, size and format)')
put('82172B98', 'BeginTiling (known)', 'target', T2, 'one host pass over the whole tiled area, with the clear of the original')
put('82172F10', 'EndTiling (known)', 'target', T2, 'the resolves of the original, each from the one host target')
put('82172A28', 'SetPredication (known)', 'target', T2, 'native state: tile mask; ignored by host draws outside a tiled pass')
put('82163B08', 'SetViewport (known)', 'target', T1, 'native state: viewport floats converted as the original does')
put('82163A10', 'SetScissorRect (known)', 'target', T1, 'native state: scissor, clipped to the viewport when the scissor test enable says so')
put('82162210', 'scissor test enable, then SetScissorRect (known)', 'target', T1, 'native state')
# Shaders, declarations, constants
put('8217B540', 'SetVertexShader (known)', 'shader', T1, 'native state: vertex shader object; its literal constants from the object')
put('8217B198', 'SetPixelShader (known)', 'shader', T1, 'native state: pixel shader object; its literal constants from the object')
put('8217B710', 'SetVertexDeclaration (known)', 'shader', T1, 'native state: declaration object, read for the vertex input layout')
put('821644B0', 'SetStreamSource, short form with no stride (known)', 'shader', T1, 'native state; vertex fetch constant 95 minus stream kept in the guest device')
put('82163B88', 'SetIndices (known)', 'shader', T1, 'native state: index buffer object; old buffer fenced as the original')
put('82172788', 'SetTexture (known)', 'shader', T1, 'native state: texture object; fetch constant copied into the guest slot as the original (the engine patches it there)')
put('8217AD60', 'SetVertexShaderConstantF (known)', 'shader', T1, 'constants stay in the guest device at +1920 with the dirty mask; the draw reads them')
put('8217AE38', 'SetPixelShaderConstantF (known)', 'shader', T1, 'constants stay in the guest device at +6016 with the dirty mask; the draw reads them')
put('82180200', 'GpuDisownAll (likely)', 'shader', T1, 'native: leave the GPU ownership mode; masks all ones as the original')
put('82180220', 'GpuBeginShaderConstantF4 (likely)', 'shader', T1, 'native: return a pointer into a guest scratch area; the next draw reads what the engine wrote')
put('821802A8', 'GpuLoadShaders (likely)', 'shader', T1, 'native state: the two shader objects (microcode from the objects, no IM_LOAD packets)')
put('8217A758', 'shader object helper that writes vs+872 (guess)', 'shader', T4, 'read first; likely object setup that stays as code')
put('8217B0A8', 'shader object create (guess: physical alloc with flags 0x24800000, then a copy)', 'shader', T4, 'keep the guest object; register its microcode with the prepared set')
put('8217B450', 'shader object create (guess: physical alloc, then a copy)', 'shader', T4, 'keep the guest object; register its microcode with the prepared set')
put('8217B818', 'vertex declaration create (guess: alloc, then 8217B728)', 'shader', T4, 'keep the guest object; the native input layout is built from it once')
put('82164460', 'clip plane setter (likely SetClipPlane: 16 bytes at +10272 + 16 * i, a misc dirty bit)', 'state', T1, 'native state: clip plane i')
# Resources
put('821763C8', 'resource AddRef (known)', 'resource', T1, 'as the original: atomic count at +4')
put('82176440', 'resource Release (known)', 'resource', T3, 'as the original; the host object goes when the count reaches zero')
put('821721E8', 'texture LockRect (likely)', 'resource', T3, 'as the original (a pointer into guest memory); remembers the locked range')
put('821722D0', 'texture UnlockRect (known)', 'resource', T3, 'marks the locked range written; the host texture loads again before its next use')
put('821726E8', 'surface LockRect (likely)', 'resource', T3, 'as texture LockRect')
put('82172708', 'surface UnlockRect (known)', 'resource', T3, 'as texture UnlockRect')
put('82172118', 'texture or surface create (guess: physical alloc with flags 0x64800000)', 'resource', T3, KEEP_OBJ)
put('821723C8', 'texture create (guess: physical alloc, then 82171BA0)', 'resource', T3, KEEP_OBJ)
put('821724E8', 'texture create under a critical section (guess: 82171E98)', 'resource', T3, KEEP_OBJ)
# Device
put('8216B890', 'Direct3D_CreateDevice (known: type 1 main, type 2 command buffer device)', 'device', T1, 'allocates the guest device as the original; type 1 also makes the host device; no ring and no engine start')
put('8216B9D0', 'device init part called from CreateDevice (guess)', 'device', T1, 'read first: guest fields stay, the ring and engine setup go')
put('8216BB10', 'bindings reset (likely)', 'device', T1, 'native: unbind everything, as the original')
put('8216BA28', 'AcquireThreadOwnership (likely)', 'device', T1, 'as the original: owner at +10888')
put('8216BA68', 'ReleaseThreadOwnership (likely)', 'device', T1, 'as the original')
put('82160FF0', 'stores r4 at +16544 (known store, role unknown)', 'device', T1, 'store as the original; find the reader first')
put('8216BD20', 'stores r5 at +13436 (known store, role unknown)', 'device', T1, 'store as the original; find the reader first')
# Command buffers
put('82177110', 'CreateCommandBuffer (likely)', 'cmdbuf', T5, 'guest object as the original, with a host command list beside it')
put('82177190', 'BeginCommandBuffer (likely)', 'cmdbuf', T5, 'native: start recording native commands for the command buffer device')
put('82177780', 'EndCommandBuffer (likely)', 'cmdbuf', T5, 'native: close the native command list')
put('82177CF8', 'RunCommandBuffer (likely)', 'cmdbuf', T5, 'native: replay the recorded native commands on the main device in order')
put('82177B58', 'SetCommandBufferPredication (likely)', 'cmdbuf', T5, 'native: tile mask of the recorded list')
# Sync, frame, queries
put('8216BA78', 'EVENT_WRITE 15, a wait for idle when r4 is 1 (Reborn map)', 'sync', T6, 'host: nothing, or a wait for idle when r4 is 1')
put('82160848', 'Synchronize (known: Swap with r4 = 0)', 'sync', T6, 'host: wait for the frame fence the original waits for')
put('82160850', 'Present (known)', 'sync', T6, 'host present of the front buffer through the gamma ramp; present count as the original')
put('82165D60', 'BlockUntilIdle (likely)', 'sync', T6, 'host: wait for the queue to be idle')
put('82165DE0', 'InsertFence (likely)', 'sync', T6, 'host fence; the guest fence counter and write back block move as the GPU would move them')
put('82165EA8', 'InsertCallback (Reborn map)', 'sync', T6, 'host: run the callback when the host GPU passes that point')
put('8217B898', 'SetShaderGPRAllocation (known)', 'sync', T6, 'native: nothing to draw (no GPR split on the host); store +10920 as the original')
put('821734E8', 'CreateQuery (likely)', 'sync', T6, 'guest object as the original, with a host query beside it')
put('821735D0', 'query AddRef (likely)', 'sync', T6, 'as the original')
put('821735E8', 'query Release (likely)', 'sync', T6, 'as the original; frees the host query')
put('82173830', 'QueryIssue (known)', 'sync', T6, 'host occlusion query begin and end')
put('82173AB8', 'QueryGetData (known)', 'sync', T6, 'host result when ready, never a wait; pending as the original until then')
put('82162FB0', 'present interval setter (known)', 'sync', T6, 'native state: present interval')
put('82162FC0', 'present immediate threshold: bits 23 to 29 of +11860 (known store)', 'sync', T6, 'native state')
put('82162E68', 'setter of the packed render state word +11860 (known store, which bits: read first)', 'state', T1, 'native state')

NOT_D3D = 'not Direct3D: a helper after the library end (Reborn map: no D3D from 0x821805F0); data/systems.tsv says rwaudio'
for a in ['821805F8', '82180620', '82180648', '82180670']:
    put(a, NOT_D3D, 'notd3d', '', 'nothing for the renderer: it belongs to its own system')
XG = 'XGraphics or D3DX helper in the texture and shader compiler ranges of data/systems.tsv (guess)'
for a in ['8280E9A8', '8280F9C8', '8283B690', '8283B728', '8283B9C0', '8283BA38', '8283BAB0', '8283BB18',
          '8283BBE8', '82844B00', '82844B60', '82856700', '828596D8', '82859780', '82859CE0']:
    put(a, XG, 'xgraphics', T3, 'plain CPU code on guest memory: stays as code, no GPU work (read each first)')


def setter_role(r):
    words = r['writes'].split()
    regs = [w for w in words if '(' in w]
    other = [w for w in words if '(' not in w and not w.startswith('dirty') and w != '+24']
    if not regs and not other:
        return ('sampler state setter: a fetch constant dword of a slot through a computed address, and the fetch '
                'dirty bit (known shape; which field: read first)'), 'sampler'
    return 'render state setter: writes %s (known store)' % ' '.join(regs + other), 'state'


with open(out, 'w', encoding='utf-8', newline='\n') as f:
    f.write('address\tname\trole\tgroup\tkind\tsites\truns\ttask\tnative\n')
    for r in rows:
        a = r['address']
        if r['kind'] == 'import':
            f.write('\t'.join([a, r['name'], 'kernel video call', 'video', 'import', r['sites'], r['runs'], T6,
                               'our code: display mode, gamma and swap answered; ring, EDRAM and engine calls do nothing'])
                    + '\n')
            continue
        if a in R:
            role, group, task, ans = R[a]
        elif 0x82161700 <= int(a, 16) < 0x82163A10:
            role, group = setter_role(r)
            task, ans = T1, 'native state field; the stores and dirty bits the engine reads stay in the guest device'
        else:
            raise SystemExit('no role for %s %s' % (a, r['name']))
        f.write('\t'.join([a, r['name'], role, group, r['kind'], r['sites'], r['runs'], task, ans]) + '\n')
