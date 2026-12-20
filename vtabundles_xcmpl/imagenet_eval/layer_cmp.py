#!/usr/bin/env python3
#### JO added (2026-12-20, docs/evta_model_zoo.md §6.1): which layer the int8 path breaks in
# per-layer comparison of the EVTA int8 dumps (EVTA_DUMP_CONV, N{C/16}HW16) with the float ONNX activations of the same image:
# for every dump the float tensor of the same shape that correlates best, the correlation, the fitted scale and the share of saturated bytes
# usage: layer_cmp.py <model.onnx> <png> <dump dir>
import sys, os, numpy as np, onnx, onnxruntime as ort
from PIL import Image
model, png, dd = sys.argv[1:4]
m = onnx.load(model)
names = [o for n in m.graph.node for o in n.output]
for o in names:
    m.graph.output.append(onnx.helper.make_tensor_value_info(o, onnx.TensorProto.FLOAT, None))
s = ort.InferenceSession(m.SerializeToString(), providers=['CPUExecutionProvider'])
x = np.asarray(Image.open(png).convert('RGB'), np.float32).transpose(2, 0, 1)[::-1] / 255.0
outs = s.run(names, {s.get_inputs()[0].name: np.ascontiguousarray(x[None])})
fl = {n: o[0] for n, o in zip(names, outs) if o.ndim == 4}
order = {n: i for i, n in enumerate(names)}
nd = len([f for f in os.listdir(dd) if f.startswith('conv_')])
last = -1
for k in range(nd):
    b = np.fromfile('%s/conv_%d.bin' % (dd, k), np.int8)
    best = None
    for n, f in fl.items():
        C, H, W = f.shape
        if C % 16 or C * H * W != b.size: continue
        q = b.reshape(C // 16, H, W, 16).transpose(0, 3, 1, 2).reshape(C, H, W).astype(np.float32)
        if q.std() == 0 or f.std() == 0: continue
        c = float(np.corrcoef(q.ravel(), f.ravel())[0, 1])
        if best is None or c > best[0]:
            sc = float((q * f).sum() / max((q * q).sum(), 1e-9))
            best = (c, n, sc, float(f.max()), float(f.min()), (C, H, W))
    sat = float(np.mean((b == 127) | (b <= -127)))
    if best is None:
        print(k, 'no match', b.size, 'sat %.4f' % sat); continue
    c, n, sc, fmax, fmin, shp = best
    print('%3d corr %.4f sat %.4f scale %.5f (2^%.2f) fmax %8.2f = %6.1f steps  %s %s' % (k, c, sat, sc, np.log2(sc), fmax, fmax / sc, shp, n[-70:]))
