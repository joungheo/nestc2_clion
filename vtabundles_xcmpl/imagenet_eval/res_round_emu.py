#!/usr/bin/env python3
#### JO added (2026-12-20, docs/evta_accuracy.md 9): what the rounding of the fused residual add costs
# PC fake-quant emulation of a ResNet bundle: activations at the bundle's power-of-two scales (fitted by layer_cmp.py from a
# board dump), weights per tensor power of two, and the residual adds as the bundle's conv epilogue does them:
#   v = the fused conv's int8 output, t = the other operand's int8, out = clip(rq((v << b) + (t << c), n), -128, 127), relu
# usage: res_round_emu.py <model.onnx> <bundle.cpp> <layer_cmp output> <png dir with list.txt> <n images> <variant ...>
#   float   the float model
#   plain   one rounding per tensor, the add in float (no int8 operands)
#   board   the epilogue as the bundle: rq rounds half away from zero (round 2)
#   even    the same with the add's rq rounding half to even
#   comp    board, but the fused conv's own rounding term is 0.5 - 0.5 / 2^b of its step when a rounding shift follows
#           (the add's rq of a sum with one fraction bit rounds up by half a step of the sum on average; this takes it back)
#   fine<k> the fused conv's output kept k bits finer before the add (no int8 clip of it), rq rounds half away from zero
import sys, re, numpy as np, onnx, onnxruntime as ort
from onnx import numpy_helper, helper
from PIL import Image
model, cpp, lc, d, n = sys.argv[1], sys.argv[2], sys.argv[3], sys.argv[4], int(sys.argv[5]); variants = sys.argv[6:]
lst = [l.split() for l in open(d + '/list.txt')][:n]
X = np.stack([np.asarray(Image.open(d + '/' + p).convert('RGB'), np.float32).transpose(2, 0, 1)[::-1] / 255.0 for p, _ in lst])
Y = np.array([int(c) for _, c in lst])
m0 = onnx.load(model); full = [o for nd in m0.graph.node for o in nd.output]
sc = {}
for l in open(lc):
    k = re.search(r'\(2\^(-?[\d.]+)\).*\s(\S+)$', l)
    if k:
        nm = [f for f in full if f.endswith(k.group(2))]
        if len(nm) == 1: sc[nm[0]] = 2.0 ** round(float(k.group(1)))
# the epilogues in bundle order = the Add nodes in graph order
epis = []
for name, body in re.findall(r'VTAEpilogue _net_(\w+?)_Conv__2_epi = \{\d+, \{(.*?)\}\};', open(cpp).read()):
    st = [[int(x) for x in s.split(',')] for s in re.findall(r'\{([-\d, ]+)\}', body)]
    add = [s for s in st if s[0] == 1][0]; rq = [s for s in st if s[0] == 2]
    epis.append(dict(down='downsample' in name, b=add[2], c=add[3], n=rq[0][2], last=rq[1][2] if len(rq) > 1 else 0))
adds = [nd for nd in m0.graph.node if nd.op_type == 'Add']
assert len(adds) == len(epis), (len(adds), len(epis))
def qw(w):
    best = None; mx = np.abs(w).max(); e0 = int(np.ceil(np.log2(mx / 127.0)))
    for e in (e0, e0 - 1, e0 - 2):
        s = 2.0 ** e; r = np.clip(np.rint(w / s), -127, 127) * s; er = float(((r - w) ** 2).sum())
        if best is None or er < best[0]: best = (er, r)
    return best[1]
def run(v):
    m = onnx.load(model); g = m.graph; m.opset_import[0].version = 13
    if v == 'float':
        s = ort.InferenceSession(m.SerializeToString(), providers=['CPUExecutionProvider'])
        return np.concatenate([s.run(None, {s.get_inputs()[0].name: X[i:i + 1]})[0] for i in range(len(X))])
    init = {i.name: i for i in g.initializer}
    for nd in g.node:
        if nd.op_type in ('Conv', 'Gemm'):
            t = init[nd.input[1]]; t.CopyFrom(numpy_helper.from_array(qw(numpy_helper.to_array(t).astype(np.float64)).astype(np.float32), t.name))
    cnt = [0]
    def C(val):
        cnt[0] += 1; nm = 'k%d' % cnt[0]; g.initializer.append(numpy_helper.from_array(np.array(val, np.float32), nm)); return nm
    def N(op, ins, new):
        cnt[0] += 1; o = 't%d' % cnt[0]; new.append(helper.make_node(op, ins, [o])); return o
    def up(x, new): return N('Floor', [N('Add', [x, C(0.5)], new)], new)                       # round half up
    def away(x, new): return N('Mul', [N('Sign', [x], new), N('Floor', [N('Add', [N('Abs', [x], new), C(0.5)], new)], new)], new)
    def clip(x, lo, hi, new): return N('Clip', [x, C(lo), C(hi)], new)
    def rename(o, q):
        for other in g.node:
            for i, x in enumerate(other.input):
                if x == o: other.input[i] = q
    addout = {a.output[0]: (a, e) for a, e in zip(adds, epis)}
    relu2 = {}                                  # relu after an add -> its epilogue
    for nd in g.node:
        if nd.op_type == 'Relu' and nd.input[0] in addout: relu2[nd.output[0]] = addout[nd.input[0]][1]
    new = []
    for nd in list(g.node):
        if nd.op_type == 'Add' and v != 'plain' and nd.output[0] in addout:
            e = addout[nd.output[0]][1]
            ro = [x for x in g.node if x.op_type == 'Relu' and x.input[0] == nd.output[0]][0].output[0]
            s_out = sc[ro] / 2.0 ** e['last']; s_pre = s_out / 2.0 ** e['n']
            conv3, other = nd.input[0], nd.input[1]
            vi, ti = (other, conv3) if e['down'] else (conv3, other)
            fine = int(v[4:]) if v.startswith('fine') else 0
            sv = s_pre * 2.0 ** e['b'] / 2.0 ** fine
            vq = N('Div', [vi, C(sv)], new)
            if v == 'comp' and e['n'] + e['last'] >= 1:        # the fused conv rounds with 0.5 - 0.5 / 2^b instead of 0.5
                vq = N('Floor', [N('Add', [vq, C(0.5 - 0.5 / 2.0 ** e['b'])], new)], new)
            else:
                vq = up(vq, new)
            if not fine: vq = clip(vq, -128, 127, new)
            vq = N('Mul', [vq, C(2.0 ** e['b'] / 2.0 ** fine)], new)             # in units of s_pre
            st = s_pre * 2.0 ** e['c']
            tq = N('Div', [ti, C(st)], new)
            if e['down']: tq = clip(up(tq, new), -128, 127, new)
            tq = N('Mul', [tq, C(2.0 ** e['c'])], new)
            x = N('Div', [N('Add', [vq, tq], new), C(2.0 ** e['n'])], new)
            x = N('Round', [x], new) if v == 'even' else away(x, new)
            x = clip(x, -128, 127, new)
            new.append(helper.make_node('Mul', [x, C(s_out)], [nd.output[0]]))
            continue
        new.append(nd)
        for o in list(nd.output):
            if o not in sc: continue
            if o in relu2 and v != 'plain':
                e = relu2[o]
                if not e['last']: continue
                q = o + '_fq'; rename(o, q)
                x = N('Div', [o, C(sc[o])], new); x = N('Round', [x], new) if v == 'even' else up(x, new)
                new.append(helper.make_node('Mul', [clip(x, 0, 127, new), C(sc[o])], [q])); continue
            q = o + '_fq'; rename(o, q)
            x = clip(up(N('Div', [o, C(sc[o])], new), new), -127, 127, new)
            new.append(helper.make_node('Mul', [x, C(sc[o])], [q]))
    del g.node[:]; g.node.extend(new)
    s = ort.InferenceSession(m.SerializeToString(), providers=['CPUExecutionProvider'])
    return np.concatenate([s.run(None, {s.get_inputs()[0].name: X[i:i + 1]})[0] for i in range(len(X))])
ref = None
for v in variants:
    o = run(v)
    if ref is None: ref = o
    print('%-8s top1 %.2f %%  (%d / %d)  same class as %s: %.2f %%' % (v, 100 * (o.argmax(1) == Y).mean(), (o.argmax(1) == Y).sum(), len(Y), variants[0], 100 * (o.argmax(1) == ref.argmax(1)).mean()), flush=True)
