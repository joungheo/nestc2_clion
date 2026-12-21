#!/usr/bin/env python3
#### JO added (2026-12-21, docs/evta_accuracy.md 10): bias correction of a quantized ResNet (same emulation as scale_search.py)
# PC fake-quant emulation of a ResNet bundle (weights per tensor power of two; every int8 tensor of the bundle rounded once at
# its scale and clipped: conv + relu outputs, the two operands of a residual add when they are conv outputs, block outputs).
# Scales: the bundle's (layer_cmp.py output of a board dump + the epilogue shifts in the bundle .cpp). Conv by conv in graph
# order: the per-channel mean of the conv's output over the calibration images in the quantized net (int8 inputs and weights,
# biases corrected so far) minus the float net's is taken out of the conv's bias. Writes the float ONNX with the new biases:
# compile it with the same profile.
# usage: bias_corr.py <model.onnx> <bundle.cpp> <layer_cmp output> <calib list> <calib dir> <out.onnx> [val dir] [n val]
import sys, re, json, numpy as np, onnx, onnxruntime as ort
from onnx import numpy_helper, helper, TensorProto
from PIL import Image
model, cpp, lc, clist, cdir, outj = sys.argv[1:7]
vdir = sys.argv[7] if len(sys.argv) > 7 else None; nval = int(sys.argv[8]) if len(sys.argv) > 8 else 5000
def load(paths): return np.stack([np.asarray(Image.open(p).convert('RGB'), np.float32).transpose(2, 0, 1)[::-1] / 255.0 for p in paths])
m0 = onnx.load(model); full = [o for nd in m0.graph.node for o in nd.output]
sc = {}
for l in open(lc):
    k = re.search(r'\(2\^(-?[\d.]+)\).*\s(\S+)$', l)
    if k:
        nm = [f for f in full if f.endswith(k.group(2))]
        if len(nm) == 1: sc[nm[0]] = round(float(k.group(1)))          # exponent
epis = []
for name, body in re.findall(r'VTAEpilogue _net_(\w+?)_Conv__2_epi = \{\d+, \{(.*?)\}\};', open(cpp).read()):
    st = [[int(x) for x in s.split(',')] for s in re.findall(r'\{([-\d, ]+)\}', body)]
    add = [s for s in st if s[0] == 1][0]; rq = [s for s in st if s[0] == 2]
    epis.append(dict(down='downsample' in name, b=add[2], c=add[3], n=rq[0][2], last=rq[1][2] if len(rq) > 1 else 0))
adds = [nd for nd in m0.graph.node if nd.op_type == 'Add']
assert len(adds) == len(epis)
prod = {o: nd for nd in m0.graph.node for o in nd.output}
for a, e in zip(adds, epis):                    # the add operands that are conv outputs: their int8 scales from the epilogue
    ro = [x for x in m0.graph.node if x.op_type == 'Relu' and x.input[0] == a.output[0]][0].output[0]
    pre = sc[ro] - e['last'] - e['n']
    conv3, other = a.input[0], a.input[1]
    vi, ti = (other, conv3) if e['down'] else (conv3, other)
    sc[vi] = pre + e['b']
    if prod[ti].op_type == 'Conv': sc[ti] = pre + e['c']
names = [o for o in full if o in sc]
# the fused conv of every add (v), the other operand (t) and the block output: v's rounding term as -vta-res-round-comp
# (0.5 - 0.5 / 2^b of its step when the add's requantize shifts by k >= 1; b, k from the three scales)
vinfo = {}
for a, e in zip(adds, epis):
    ro = [x for x in m0.graph.node if x.op_type == 'Relu' and x.input[0] == a.output[0]][0].output[0]
    conv3, other = a.input[0], a.input[1]
    vi, ti = (other, conv3) if e['down'] else (conv3, other)
    vinfo[vi] = (ti, ro)
def voff(ex):
    E = dict(zip(names, ex)); r = {}
    for vi, (ti, ro) in vinfo.items():
        pre = min(E[vi], E[ti]); k = E[ro] - pre; b = E[vi] - pre
        r['o%d' % names.index(vi)] = np.array(0.5 - 0.5 / 2.0 ** b if k >= 1 else 0.5, np.float32)
    return r
print(len(names), 'int8 tensors')
def qw(w):
    best = None; mx = np.abs(w).max(); e0 = int(np.ceil(np.log2(mx / 127.0)))
    for e in (e0, e0 - 1, e0 - 2):
        s = 2.0 ** e; r = np.clip(np.rint(w / s), -127, 127) * s; er = float(((r - w) ** 2).sum())
        if best is None or er < best[0]: best = (er, r)
    return best[1]
def convs(g): return [nd for nd in g.node if nd.op_type == 'Conv']
I0 = {i.name: i for i in m0.graph.initializer}
B0 = [numpy_helper.to_array(I0[nd.input[2]]).astype(np.float32) for nd in convs(m0.graph)]
CN = [nd.output[0] for nd in convs(m0.graph)]
def build(fq):
    m = onnx.load(model); g = m.graph; m.opset_import[0].version = 13
    g.input[0].type.tensor_type.shape.dim[0].dim_param = 'N'; g.output[0].type.tensor_type.shape.dim[0].dim_param = 'N'
    init = {i.name: i for i in g.initializer}
    for k, nd in enumerate(convs(g)):
        g.output.append(helper.make_tensor_value_info(nd.output[0], TensorProto.FLOAT, None))
        if fq:
            g.input.append(helper.make_tensor_value_info('b%d' % k, TensorProto.FLOAT, [len(B0[k])])); nd.input[2] = 'b%d' % k
    if fq:
        for nd in g.node:
            if nd.op_type in ('Conv', 'Gemm'):
                t = init[nd.input[1]]; t.CopyFrom(numpy_helper.from_array(qw(numpy_helper.to_array(t).astype(np.float64)).astype(np.float32), t.name))
        g.initializer.extend([numpy_helper.from_array(np.array(v, np.float32), n) for n, v in (('c_half', 0.5), ('c_lo', -127.0), ('c_hi', 127.0))])
        new = []
        for nd in list(g.node):
            new.append(nd)
            for o in list(nd.output):
                if o not in sc: continue
                q = o + '_fq'; s = 's%d' % names.index(o)
                for other in g.node:
                    for i, x in enumerate(other.input):
                        if x == o: other.input[i] = q
                g.input.append(helper.make_tensor_value_info(s, TensorProto.FLOAT, []))
                half = 'c_half'
                if o in vinfo:
                    half = 'o%d' % names.index(o); g.input.append(helper.make_tensor_value_info(half, TensorProto.FLOAT, []))
                new += [helper.make_node('Div', [o, s], [o + '_d']), helper.make_node('Add', [o + '_d', half], [o + '_a']),
                        helper.make_node('Floor', [o + '_a'], [o + '_r']), helper.make_node('Clip', [o + '_r', 'c_lo', 'c_hi'], [o + '_c']),
                        helper.make_node('Mul', [o + '_c', s], [q])]
        del g.node[:]; g.node.extend(new)
    return ort.InferenceSession(m.SerializeToString(), providers=['CPUExecutionProvider'])
SF, SQ = build(False), build(True)
inp = SF.get_inputs()[0].name
ex = [sc[n] for n in names]
SC = dict({'s%d' % i: np.array(2.0 ** e, np.float32) for i, e in enumerate(ex)}, **voff(ex))
def run(S, X, B=None, out=None, bs=50):
    feed = {} if B is None else dict(SC, **{'b%d' % k: b for k, b in enumerate(B)})
    o = [S.get_outputs()[0].name] if out is None else [out]
    return np.concatenate([S.run(o, dict(feed, **{inp: X[i:i + bs]}))[0] for i in range(0, len(X), bs)])
Xc = load([cdir + '/' + l.split()[0] if not l.startswith('/') else l.split()[0] for l in open(clist) if l.strip()])
B = [b.copy() for b in B0]
for k, o in enumerate(CN):
    mf = run(SF, Xc, out=o).mean((0, 2, 3)); mq = run(SQ, Xc, B, o).mean((0, 2, 3))
    d = mq - mf; B[k] = (B[k] - d).astype(np.float32)
    print('%2d %-50s mean err: rms %.4f  max %.4f  (rms of the float mean %.4f)' % (k, o[-50:], np.sqrt((d ** 2).mean()), np.abs(d).max(), np.sqrt((mf ** 2).mean())), flush=True)
m = onnx.load(model)
init = {i.name: i for i in m.graph.initializer}
for k, nd in enumerate(convs(m.graph)): init[nd.input[2]].CopyFrom(numpy_helper.from_array(B[k], nd.input[2]))
onnx.save(m, outj)
if vdir:
    lst = [l.split() for l in open(vdir + '/list.txt')][:nval]
    Xv = load([vdir + '/' + p for p, _ in lst]); Y = np.array([int(c) for _, c in lst])
    for nm, o in (('float', run(SF, Xv)), ('start', run(SQ, Xv, B0)), ('corrected', run(SQ, Xv, B))):
        print('val %d  %-9s top1 %.2f %%  (%d)' % (len(Y), nm, 100 * (o.argmax(1) == Y).mean(), (o.argmax(1) == Y).sum()), flush=True)
