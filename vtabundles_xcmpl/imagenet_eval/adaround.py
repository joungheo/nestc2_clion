#!/usr/bin/env python3
#### JO added (2026-12-21, docs/evta_accuracy.md 11): AdaRound (Nagel et al. 2020) for a ResNet bundle, on the PC (torch; on the GPU
#### when there is one: ~/.venvs/torchgpu/bin/python)
# The weights stay on the bundle's grid (per tensor power-of-two scale as the compiler picks it, int8), but each one
# is rounded up or down so that the layer's output over calibration images is closest to the float layer's, instead of to the
# nearest. Layer by layer in graph order: input = the quantized net so far (int8 activations at the bundle's scales, residual
# adds as -vta-res-round-comp), target = the float net's output of the same layer (after its relu when it has one).
# Writes the float ONNX with the rounded weights: compile it with the same profile (the compiler's nearest rounding keeps them).
# usage: adaround.py <model.onnx> <bundle.cpp> <layer_cmp output> <image list> <image dir> <out.onnx> [n calib] [iters] [val dir] [n val]
import sys, re, time, numpy as np, onnx, torch, torch.nn.functional as F
from onnx import numpy_helper
from PIL import Image
model, cpp, lc, clist, cdir, outp = sys.argv[1:7]
ncal = int(sys.argv[7]) if len(sys.argv) > 7 else 512; iters = int(sys.argv[8]) if len(sys.argv) > 8 else 1000
vdir = sys.argv[9] if len(sys.argv) > 9 else None; nval = int(sys.argv[10]) if len(sys.argv) > 10 else 5000
torch.manual_seed(0); torch.set_num_threads(24)
dev = torch.device('cuda' if torch.cuda.is_available() else 'cpu'); print('device', dev, flush=True)
m0 = onnx.load(model); G = m0.graph; full = [o for nd in G.node for o in nd.output]
#### JO added (2026-12-21): Resnet18Test's MXNet model: input NHWC RGB 0..255 (as its main feeds it; the others NCHW BGR 0..1),
#### BatchNormalization after every conv (folded here as the compiler does; the output file keeps the model's structure, its conv
#### weights divided back by the BN factor), a Transpose, the relu of a residual add to a finer scale (epilogue step SHL)
NHWC = [d.dim_value for d in G.input[0].type.tensor_type.shape.dim][-1] == 3
def load(paths):
    a = [np.asarray(Image.open(p).convert('RGB'), np.float32) for p in paths]
    return torch.from_numpy(np.stack(a if NHWC else [x.transpose(2, 0, 1)[::-1] / 255.0 for x in a]))
init = {i.name: torch.from_numpy(numpy_helper.to_array(i).copy()).to(dev) for i in G.initializer}
init_raw = dict(init)
bnf = {}                # conv weight name -> the BN factor per output channel
cons = {}
for nd in G.node:
    for n_ in nd.input: cons.setdefault(n_, []).append(nd)
for bn in [nd for nd in G.node if nd.op_type == 'BatchNormalization']:
    cv = [nd for nd in G.node if nd.op_type == 'Conv' and nd.output[0] == bn.input[0]]
    assert cv and len(cons[bn.input[0]]) == 1, bn.name
    cv = cv[0]; eps = [a.f for a in bn.attribute if a.name == 'epsilon'][0]
    ga, be, mu, va = [init[n_].double() for n_ in bn.input[1:5]]
    f_ = ga / torch.sqrt(va + eps); b0 = init[cv.input[2]].double() if len(cv.input) > 2 else torch.zeros_like(mu)
    init[cv.input[1]] = (init[cv.input[1]].double() * f_[:, None, None, None]).float(); bnf[cv.input[1]] = f_
    bname = cv.input[2] if len(cv.input) > 2 else cv.input[1] + '__bias'
    init[bname] = ((b0 - mu) * f_ + be).float()
    if len(cv.input) < 3: cv.input.append(bname)
    cv.output[0] = bn.output[0]; G.node.remove(bn)
if bnf: print('%d BatchNormalization folded' % len(bnf))
attr = lambda nd: {a.name: onnx.helper.get_attribute_value(a) for a in nd.attribute}
import os
QP = set(os.environ.get('QPTS', 'in,avg,fc,two').split(','))
# ---- the bundle's activation scales (as scale_search.py)
sc = {}
for l in open(lc):
    k = re.search(r'\(2\^(-?[\d.]+)\).*\s(\S+)$', l)
    if k:
        nm = [f for f in full if f.endswith(k.group(2))]
        if len(nm) == 1: sc[nm[0]] = round(float(k.group(1)))
#### JO changed (2026-12-21): the epilogue's conv found by its node name (was: torchvision names, 'downsample' = the fused conv),
#### so TF-slim ResNet v1 (Add = shortcut + conv3, a 1 x 1 / 2 max pool as the shortcut) is read too
prod = {o: nd for nd in G.node for o in nd.output}
san = {re.sub(r'\W', '_', nd.name): nd for nd in G.node if nd.op_type == 'Conv'}
adds = [nd for nd in G.node if nd.op_type == 'Add']
def scale_of(t):        # the int8 grid a tensor is on (a max pool keeps its input's)
    return sc[t] if t in sc else (scale_of(prod[t].input[0]) if prod[t].op_type == 'MaxPool' else None)
COMP = '-vta-res-round-comp=1' in open(cpp).read()
off = {}; nep = 0; shl = {}; two = {}       # two: a residual add's output requantized in two steps (RQ, clip, RQ)
for name, body in re.findall(r'VTAEpilogue (\w+?)__2_epi = \{\d+, \{(.*?)\}\};', open(cpp).read()):
    st = [[int(x) for x in s.split(',')] for s in re.findall(r'\{([-\d, ]+)\}', body)]
    add = [s for s in st if s[0] == 1]; rq = [s for s in st if s[0] == 2]; sh = sum(s[1] for s in st if s[0] == 4)
    if not add or name not in san: continue
    e = dict(b=add[0][2], c=add[0][3], n=rq[0][2], last=rq[1][2] if len(rq) > 1 else 0)
    vi = san[name].output[0]; a = [x for x in adds if vi in x.input][0]; ti = [x for x in a.input if x != vi][0]; nep += 1
    ro = [x for x in G.node if x.op_type == 'Relu' and x.input[0] == a.output[0]][0].output[0]
    pre = sc[ro] + sh - e['last'] - e['n']
    if sh: shl[ro] = sh
    if e['last'] and e['n'] and 'two' in QP: two[ro] = e['last']
    sc[vi] = pre + e['b']
    if prod[ti].op_type == 'Conv': sc[ti] = pre + e['c']
    elif scale_of(ti) != pre + e['c']: print('residual scale of', ti, scale_of(ti), 'epilogue', pre + e['c'])
    st_ = scale_of(ti)
    k = sc[ro] + sh - min(sc[vi], st_ if st_ is not None else sc[vi]); b = sc[vi] - (sc[ro] + sh - k)
    off[vi] = 0.5 - 0.5 / 2.0 ** b if k >= 1 and COMP and not sh else 0.5      # as VTASave convRoundHalf (-vta-res-round-comp)
assert nep == len(adds), (nep, len(adds))
print('%d residual adds, %d with the rounding offset' % (nep, sum(v != 0.5 for v in off.values())))
# ---- the bundle's other int8 points (JO 2026-12-21): the input (float 0..1 -> 7 bits -> the normalization table of
# -vta-fuse-preprocess), the global average pool's output, the fc output before the softmax. QPTS=in,avg,fc picks them (default all)
src_cpp = open(cpp).read(); extra = {}
k = re.search(r'preprocess_lut = \(int8_t \*\)VTAConstBufferAlloc\(constantWeight \+ (\d+), (\d+)\)', src_cpp)
k2 = re.search(r'preprocess_conv0pack\w*\(.*?, 1/([\d.]+), (-?\d+), ', src_cpp)
LUT = None
if 'in' in QP and k and k2:
    wb = np.fromfile(os.path.join(os.path.dirname(cpp), [f for f in os.listdir(os.path.dirname(cpp)) if f.endswith('.weights.bin')][0]), np.int8)
    C = int(k.group(2)) // 256; lut = wb[int(k.group(1)):int(k.group(1)) + C * 256].reshape(C, 256).astype(np.float32)
    qin = float(k2.group(1))                                  # the float input is quantized with 1 / qin (128: 7 bits of the pixel)
    first = G.node[0]; norm_out = [nd for nd in G.node if nd.op_type == 'Conv'][0].input[0]
    # the table's scale: fit of table value against the normalized input
    mean = numpy_helper.to_array([i for i in G.initializer if i.name == G.node[0].input[1]][0]).ravel(); std = numpy_helper.to_array([i for i in G.initializer if i.name == G.node[1].input[1]][0]).ravel()
    xs = np.arange(128) / qin; ref = (xs[None] - mean[:, None]) / std[:, None]; tv = lut[:, 128:]
    ok = (np.abs(tv) < 127) & (xs[None] <= (255.0 if NHWC else 1.0))
    s_in = 2.0 ** round(float(np.log2((ref[ok] * tv[ok]).sum() / (tv[ok] ** 2).sum())))
    LUT = (torch.from_numpy(lut[:, 128:] * s_in), qin, norm_out, s_in); print('input: 1/%g steps, table scale 2^%d' % (qin, np.log2(s_in)))
k = re.search(r'avgpool_evta\([^,]+, 1\.0/([\d.]+), [^,]+, 1\.0/([\d.]+),', src_cpp)
if 'avg' in QP and k: extra[[nd for nd in G.node if nd.op_type == 'GlobalAveragePool'][0].output[0]] = 1.0 / float(k.group(2)); print('avgpool out scale 1/%s' % k.group(2))
k = re.findall(r'dequantize\([^,]+, [^,]+, \d+, 1/([\d.]+), 0 \)', src_cpp)
if 'fc' in QP and k: extra[[nd for nd in G.node if nd.op_type in ('Conv', 'Gemm')][-1].output[0]] = 1.0 / float(k[-1]); print('fc out scale 1/%s' % k[-1])
# ---- the graph in torch
last_use = {}
for i_, nd_ in enumerate(G.node):
    for n_ in nd_.input: last_use[n_] = i_
def forward(x, W, quant, stop=None, tap=None):
    v = {G.input[0].name: x}; ni = -1
    g = lambda n: v[n] if n in v else (W[n] if n in W else init[n])
    for nd in G.node:
        ni += 1
        t, a = nd.op_type, attr(nd)
        if t == 'Conv':
            p = a.get('pads', [0, 0, 0, 0]); assert p[0] == p[2] and p[1] == p[3]
            y = F.conv2d(g(nd.input[0]), g(nd.input[1]), g(nd.input[2]), a.get('strides', [1, 1]), (p[0], p[1]), a.get('dilations', [1, 1]), a.get('group', 1))
        elif t == 'Relu': y = F.relu(g(nd.input[0]))
        elif t == 'Add': y = g(nd.input[0]) + g(nd.input[1])
        elif t == 'Sub': y = g(nd.input[0]) - g(nd.input[1])
        elif t == 'Div': y = g(nd.input[0]) / g(nd.input[1])
        elif t == 'MaxPool':
            p = a.get('pads', [0, 0, 0, 0]); xi = g(nd.input[0])
            if p[0] != p[2] or p[1] != p[3]: xi = F.pad(xi, (p[1], p[3], p[0], p[2]), value=float('-inf')); p = [0, 0, 0, 0]     # TF SAME: pad at the end only
            y = F.max_pool2d(xi, a['kernel_shape'], a.get('strides', [1, 1]), (p[0], p[1]))
        elif t == 'GlobalAveragePool': y = g(nd.input[0]).mean((2, 3), keepdim=True)
        elif t == 'Flatten': y = g(nd.input[0]).flatten(1)
        elif t == 'Transpose': y = g(nd.input[0]).permute(a['perm'])
        elif t == 'Reshape': y = g(nd.input[0]).reshape([-1] + [int(d) for d in init[nd.input[1]][1:]])
        elif t == 'Gemm':
            w = g(nd.input[1]); w = w.t() if not a.get('transB', 0) else w
            y = F.linear(g(nd.input[0]), w.t() if not a.get('transB', 0) else g(nd.input[1]), g(nd.input[2]))
        elif t == 'Softmax': y = F.softmax(g(nd.input[0]), a.get('axis', -1))
        else: raise SystemExit('op ' + t)
        o = nd.output[0]
        if quant and LUT is not None and o == LUT[2] and 'in8' in QP:     # what a table over the 8-bit pixel would give: the exact normalized value on the table's grid
            y = torch.clamp(torch.floor(y / LUT[3] + 0.5), -128, 127) * LUT[3]
        elif quant and LUT is not None and o == LUT[2]:
            kx = torch.clamp(torch.floor((x.permute(0, 3, 1, 2) if NHWC else x) * LUT[1] + 0.5), 0, 127).long(); tb = LUT[0].to(x.device)      # std::round (pixels >= 0)
            y = torch.stack([tb[c][kx[:, c]] for c in range(kx.shape[1])], 1)
        if quant and o in extra and o not in sc:
            y = torch.clamp(torch.floor(y / extra[o] + 0.5), -128, 127) * extra[o]
        if stop == ('pre', o): return y
        if quant and o in sc:
            s = 2.0 ** sc[o]
            if o in two: y = torch.clamp(torch.floor(y / (s / 2 ** two[o]) + 0.5), -128, 127) / 2 ** two[o] * s     # the first RQ's rounding
            if o in shl: y = torch.clamp(torch.clamp(torch.floor(y / (s * 2 ** shl[o]) + 0.5), -128, 127) * 2 ** shl[o], -128, 127) * s       # RQ to the coarser grid, SHL, clip
            else: y = torch.clamp(torch.floor(y / s + off.get(o, 0.5)), -127, 127) * s
        v[o] = y
        if tap is not None: tap[o] = y
        if stop == o: return y
        for n_ in nd.input:
            if n_ in v and last_use[n_] == ni: del v[n_]
    return y
# results stay on the device as float16 (int8 activations at power-of-two scales are exact in it; 1,024 images of the largest
# tensor are 1.6 GB), the images come from the CPU batch by batch
HALF = dev.type == 'cuda'
def batched(fn, X, bs=64):
    r = [fn(X[i:i + bs].to(dev).float()) for i in range(0, len(X), bs)]
    return torch.cat([x.half() if HALF else x for x in r])
layers = [nd for nd in G.node if nd.op_type in ('Conv', 'Gemm')]
# the weight scale as the compiler picks it (-quantization-pow2-mse=2: of 2^e0, 2^(e0-1), 2^(e0-2) the one with the least squared
# error, values clipped to +-127; an ONNX rounded this way compiles to the bundle's weight bytes)
def wexp(w):
    e0 = int(np.ceil(np.log2(float(w.abs().max()) / 127.0)))
    if os.environ.get('WSCALE') == 'max': return e0        # a bundle made without -quantization-pow2-mse (Resnet18Test)
    return min((e0, e0 - 1, e0 - 2), key=lambda e: float(((torch.clamp(torch.round(w / 2.0 ** e), -127, 127) * 2.0 ** e - w) ** 2).sum()))
E0 = {nd.input[1]: wexp(init[nd.input[1]].double().cpu()) for nd in layers}
Wn = {n: torch.clamp(torch.round(init[n] / 2.0 ** e), -127, 127) * 2.0 ** e for n, e in E0.items()}     # nearest
# DUMP_CMP=<png>,<EVTA_DUMP_CONV dir>: the emulation's int8 tensors of that image against the board's dump (the layer_cmp
# output's line k names the tensor of conv_k.bin), to find where the emulation differs from the bundle
if os.environ.get('DUMP_CMP'):
    png, dd = os.environ['DUMP_CMP'].split(','); tap = {}
    with torch.no_grad(): forward(load([png]).to(dev), Wn, True, tap=tap)
    for l in open(lc):
        k = re.search(r'^\s*(\d+) corr.*\(2\^(-?[\d.]+)\).*\s(\S+)$', l)
        nm = [f for f in full if k and f.endswith(k.group(3))]
        if len(nm) != 1 or nm[0] not in tap: continue
        b = np.fromfile('%s/conv_%s.bin' % (dd, k.group(1)), np.int8); e = (tap[nm[0]][0] / 2.0 ** sc[nm[0]]).cpu().numpy()
        C, H, Wd = e.shape; q = b.reshape(C // 16, H, Wd, 16).transpose(0, 3, 1, 2).reshape(C, H, Wd).astype(np.float32)
        print('%3s %-40s same %5.1f %%  mean(board - emu) %+.3f  mean |d| %.3f  max %d' % (k.group(1), nm[0][-40:], 100 * (q == e).mean(), (q - e).mean(), np.abs(q - e).mean(), np.abs(q - e).max()))
    sys.exit(0)
lines = [l.split()[0] for l in open(clist) if l.strip()]
lines = lines[::max(1, len(lines) // ncal)][:ncal]
Xc = load([(cdir + '/' + p) if not p.startswith('/') else p for p in lines])
print('%d calibration images, %d layers, %d iterations each' % (len(Xc), len(layers), iters), flush=True)
W = dict(Wn)
relu_of = {nd.input[0]: nd.output[0] for nd in G.node if nd.op_type == 'Relu'}
t0 = time.time()
for li, nd in enumerate(layers if not os.environ.get('EMU_ONLY') else []):
    wn, o = nd.input[1], nd.output[0]
    src = nd.input[0]
    with torch.no_grad():
        xin = (lambda q: batched(lambda x: (forward(x, W if q else {}, q, stop=src) if src != G.input[0].name else x), Xc))
        Xq, Xf = xin(True), xin(False)
    w0, s = init[wn], 2.0 ** E0[wn]
    bias = init[nd.input[2]]
    a = attr(nd)
    if nd.op_type == 'Conv':
        p = a.get('pads', [0, 0, 0, 0]); f = lambda x, w: F.conv2d(x, w, bias, a.get('strides', [1, 1]), (p[0], p[1]), a.get('dilations', [1, 1]), a.get('group', 1))
    else: f = lambda x, w: F.linear(x, w, bias)
    act = (lambda y: F.relu(y)) if o in relu_of else (lambda y: y)
    with torch.no_grad(): T = batched(lambda x: act(f(x, w0)), Xf)
    del Xf
    fl = torch.floor(w0 / s); rest = w0 / s - fl
    V = torch.nn.Parameter((-torch.log(1.2 / (rest.clamp(0.01, 0.99) + 0.1) - 1)).detach().clone())          # h(V) = rest
    h = lambda: torch.clamp(torch.sigmoid(V) * 1.2 - 0.1, 0, 1)
    opt = torch.optim.Adam([V], lr=1e-2)
    wsoft = lambda: torch.clamp(fl + h(), -127, 127) * s
    def err(w, bs=64):      # mean squared output error, batch by batch
        return sum(float(((act(f(Xq[i:i + bs].float(), w)) - T[i:i + bs].float()) ** 2).sum()) for i in range(0, len(Xq), bs)) / T.numel()
    with torch.no_grad(): e_near = err(Wn[wn])
    bs = 32
    for it in range(iters):
        idx = torch.randint(0, len(Xq), (bs,), device=Xq.device); xb, tb = Xq[idx].float(), T[idx].float()
        rec = ((act(f(xb, wsoft())) - tb) ** 2).flatten(1).sum(1).mean() if nd.op_type == 'Gemm' else ((act(f(xb, wsoft())) - tb) ** 2).sum(1).mean()
        if it < iters * 0.2: loss = rec
        else:
            beta = 20 - (20 - 2) * (it - iters * 0.2) / (iters * 0.8)
            loss = rec + 0.01 * (1 - (2 * h() - 1).abs().pow(beta)).sum()
        opt.zero_grad(); loss.backward(); opt.step()
    with torch.no_grad():
        wq = torch.clamp(fl + (h() >= 0.5).float(), -127, 127) * s
        e_ada = err(wq)
        flip = float(((wq != Wn[wn]).float()).mean())
        if e_ada < e_near: W[wn] = wq
    del Xq, T; torch.cuda.empty_cache() if HALF else None
    print('%2d %-45s out err nearest %.5f -> adaround %.5f  %s  %.1f %% of the weights differ  (%.0f s)' % (li, o[-45:], e_near, e_ada, 'kept' if e_ada < e_near else 'NOT kept', 100 * flip, time.time() - t0), flush=True)
m = onnx.load(model)
for i in m.graph.initializer:
    if i.name in W:
        w_ = W[i.name].double()
        if i.name in bnf: f_ = bnf[i.name]; w_ = torch.where(f_.abs()[:, None, None, None] > 1e-20, w_ / f_[:, None, None, None], init_raw[i.name].double())
        i.CopyFrom(numpy_helper.from_array(w_.cpu().numpy().astype(np.float32), i.name))
if not os.environ.get('EMU_ONLY'): onnx.save(m, outp)
if vdir:
    lst = [l.split() for l in open(vdir + '/list.txt')][:nval]; Y = np.array([int(c) for _, c in lst])
    res = {'float': 0, 'nearest': 0, 'adaround': 0}
    with torch.no_grad():
        for i in range(0, len(lst), 500):
            Xv = load([vdir + '/' + p for p, _ in lst[i:i + 500]]); y = Y[i:i + 500]
            for nm, (w, q) in (('float', ({}, False)), ('nearest', (Wn, True)), ('adaround', (W, True))):
                res[nm] += int((batched(lambda x: forward(x, w, q).argmax(1), Xv).long().cpu().numpy() == y).sum())      # argmax before the float16 copy
    for nm, c in res.items(): print('val %d  %-8s top1 %.2f %%  (%d)' % (len(Y), nm, 100.0 * c / len(Y), c), flush=True)
