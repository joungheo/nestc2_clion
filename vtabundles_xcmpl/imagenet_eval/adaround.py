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
def load(paths): return torch.from_numpy(np.stack([np.asarray(Image.open(p).convert('RGB'), np.float32).transpose(2, 0, 1)[::-1] / 255.0 for p in paths]))
m0 = onnx.load(model); G = m0.graph; full = [o for nd in G.node for o in nd.output]
init = {i.name: torch.from_numpy(numpy_helper.to_array(i).copy()).to(dev) for i in G.initializer}
attr = lambda nd: {a.name: onnx.helper.get_attribute_value(a) for a in nd.attribute}
# ---- the bundle's activation scales (as scale_search.py)
sc = {}
for l in open(lc):
    k = re.search(r'\(2\^(-?[\d.]+)\).*\s(\S+)$', l)
    if k:
        nm = [f for f in full if f.endswith(k.group(2))]
        if len(nm) == 1: sc[nm[0]] = round(float(k.group(1)))
epis = []
for name, body in re.findall(r'VTAEpilogue _net_(\w+?)_Conv__2_epi = \{\d+, \{(.*?)\}\};', open(cpp).read()):
    st = [[int(x) for x in s.split(',')] for s in re.findall(r'\{([-\d, ]+)\}', body)]
    add = [s for s in st if s[0] == 1][0]; rq = [s for s in st if s[0] == 2]
    epis.append(dict(down='downsample' in name, b=add[2], c=add[3], n=rq[0][2], last=rq[1][2] if len(rq) > 1 else 0))
adds = [nd for nd in G.node if nd.op_type == 'Add']; assert len(adds) == len(epis)
prod = {o: nd for nd in G.node for o in nd.output}
off = {}
for a, e in zip(adds, epis):
    ro = [x for x in G.node if x.op_type == 'Relu' and x.input[0] == a.output[0]][0].output[0]
    pre = sc[ro] - e['last'] - e['n']
    conv3, other = a.input[0], a.input[1]
    vi, ti = (other, conv3) if e['down'] else (conv3, other)
    sc[vi] = pre + e['b']
    if prod[ti].op_type == 'Conv': sc[ti] = pre + e['c']
    k = sc[ro] - min(sc[vi], sc[ti] if ti in sc else sc[vi]); b = sc[vi] - (sc[ro] - k)
    off[vi] = 0.5 - 0.5 / 2.0 ** b if k >= 1 else 0.5
# ---- the graph in torch
def forward(x, W, quant, stop=None):
    v = {G.input[0].name: x}
    g = lambda n: v[n] if n in v else (W[n] if n in W else init[n])
    for nd in G.node:
        t, a = nd.op_type, attr(nd)
        if t == 'Conv':
            p = a.get('pads', [0, 0, 0, 0]); assert p[0] == p[2] and p[1] == p[3]
            y = F.conv2d(g(nd.input[0]), g(nd.input[1]), g(nd.input[2]), a.get('strides', [1, 1]), (p[0], p[1]), a.get('dilations', [1, 1]), a.get('group', 1))
        elif t == 'Relu': y = F.relu(g(nd.input[0]))
        elif t == 'Add': y = g(nd.input[0]) + g(nd.input[1])
        elif t == 'Sub': y = g(nd.input[0]) - g(nd.input[1])
        elif t == 'Div': y = g(nd.input[0]) / g(nd.input[1])
        elif t == 'MaxPool':
            p = a.get('pads', [0, 0, 0, 0]); y = F.max_pool2d(g(nd.input[0]), a['kernel_shape'], a.get('strides', [1, 1]), (p[0], p[1]))
        elif t == 'GlobalAveragePool': y = g(nd.input[0]).mean((2, 3), keepdim=True)
        elif t == 'Flatten': y = g(nd.input[0]).flatten(1)
        elif t == 'Gemm':
            w = g(nd.input[1]); w = w.t() if not a.get('transB', 0) else w
            y = F.linear(g(nd.input[0]), w.t() if not a.get('transB', 0) else g(nd.input[1]), g(nd.input[2]))
        elif t == 'Softmax': y = F.softmax(g(nd.input[0]), a.get('axis', -1))
        else: raise SystemExit('op ' + t)
        o = nd.output[0]
        if stop == ('pre', o): return y
        if quant and o in sc:
            s = 2.0 ** sc[o]; y = torch.clamp(torch.floor(y / s + off.get(o, 0.5)), -127, 127) * s
        v[o] = y
        if stop == o: return y
    return y
def batched(fn, X, bs=64): return torch.cat([fn(X[i:i + bs].to(dev)).cpu() for i in range(0, len(X), bs)])
layers = [nd for nd in G.node if nd.op_type in ('Conv', 'Gemm')]
# the weight scale as the compiler picks it (-quantization-pow2-mse=2: of 2^e0, 2^(e0-1), 2^(e0-2) the one with the least squared
# error, values clipped to +-127; an ONNX rounded this way compiles to the bundle's weight bytes)
def wexp(w):
    e0 = int(np.ceil(np.log2(float(w.abs().max()) / 127.0)))
    return min((e0, e0 - 1, e0 - 2), key=lambda e: float(((torch.clamp(torch.round(w / 2.0 ** e), -127, 127) * 2.0 ** e - w) ** 2).sum()))
E0 = {nd.input[1]: wexp(init[nd.input[1]].double().cpu()) for nd in layers}
Wn = {n: torch.clamp(torch.round(init[n] / 2.0 ** e), -127, 127) * 2.0 ** e for n, e in E0.items()}     # nearest
lines = [l.split()[0] for l in open(clist) if l.strip()]
lines = lines[::max(1, len(lines) // ncal)][:ncal]
Xc = load([(cdir + '/' + p) if not p.startswith('/') else p for p in lines])
print('%d calibration images, %d layers, %d iterations each' % (len(Xc), len(layers), iters), flush=True)
W = dict(Wn)
relu_of = {nd.input[0]: nd.output[0] for nd in G.node if nd.op_type == 'Relu'}
t0 = time.time()
for li, nd in enumerate(layers):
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
    fl = torch.floor(w0 / s); rest = w0 / s - fl
    V = torch.nn.Parameter((-torch.log(1.2 / (rest.clamp(0.01, 0.99) + 0.1) - 1)).detach().clone())          # h(V) = rest
    h = lambda: torch.clamp(torch.sigmoid(V) * 1.2 - 0.1, 0, 1)
    opt = torch.optim.Adam([V], lr=1e-2)
    wsoft = lambda: torch.clamp(fl + h(), -127, 127) * s
    with torch.no_grad(): e_near = float(((batched(lambda x: act(f(x, Wn[wn])), Xq) - T) ** 2).mean())
    bs = 32
    for it in range(iters):
        idx = torch.randint(0, len(Xq), (bs,)); xb, tb = Xq[idx].to(dev), T[idx].to(dev)
        rec = ((act(f(xb, wsoft())) - tb) ** 2).flatten(1).sum(1).mean() if nd.op_type == 'Gemm' else ((act(f(xb, wsoft())) - tb) ** 2).sum(1).mean()
        if it < iters * 0.2: loss = rec
        else:
            beta = 20 - (20 - 2) * (it - iters * 0.2) / (iters * 0.8)
            loss = rec + 0.01 * (1 - (2 * h() - 1).abs().pow(beta)).sum()
        opt.zero_grad(); loss.backward(); opt.step()
    with torch.no_grad():
        wq = torch.clamp(fl + (h() >= 0.5).float(), -127, 127) * s
        e_ada = float(((batched(lambda x: act(f(x, wq)), Xq) - T) ** 2).mean())
        flip = float(((wq != Wn[wn]).float()).mean())
        if e_ada < e_near: W[wn] = wq
    print('%2d %-45s out err nearest %.5f -> adaround %.5f  %s  %.1f %% of the weights differ  (%.0f s)' % (li, o[-45:], e_near, e_ada, 'kept' if e_ada < e_near else 'NOT kept', 100 * flip, time.time() - t0), flush=True)
m = onnx.load(model)
for i in m.graph.initializer:
    if i.name in W: i.CopyFrom(numpy_helper.from_array(W[i.name].cpu().numpy().astype(np.float32), i.name))
onnx.save(m, outp)
if vdir:
    lst = [l.split() for l in open(vdir + '/list.txt')][:nval]; Y = np.array([int(c) for _, c in lst])
    res = {'float': 0, 'nearest': 0, 'adaround': 0}
    with torch.no_grad():
        for i in range(0, len(lst), 500):
            Xv = load([vdir + '/' + p for p, _ in lst[i:i + 500]]); y = Y[i:i + 500]
            for nm, (w, q) in (('float', ({}, False)), ('nearest', (Wn, True)), ('adaround', (W, True))):
                res[nm] += int((batched(lambda x: forward(x, w, q), Xv).argmax(1).numpy() == y).sum())
    for nm, c in res.items(): print('val %d  %-8s top1 %.2f %%  (%d)' % (len(Y), nm, 100.0 * c / len(Y), c), flush=True)
