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
#### JO added (2026-12-21): MXNet exports BatchNormalization with spatial = 0 (opset 7); onnxruntime then wants per-position
#### statistics unless it folds the node into the conv, which it cannot once the conv output is a graph output. The statistics are
#### per channel: drop the attribute.
for n in m.graph.node:
    if n.op_type == 'BatchNormalization':
        for a in [a for a in n.attribute if a.name == 'spatial']: n.attribute.remove(a)
for o in names:
    m.graph.output.append(onnx.helper.make_tensor_value_info(o, onnx.TensorProto.FLOAT, None))
s = ort.InferenceSession(m.SerializeToString(), providers=['CPUExecutionProvider'])
#### JO changed (2026-12-21): an NHWC input ([1, H, W, 3], Resnet18Test's MXNet model) gets RGB 0..255 as its main feeds it;
#### NCHW inputs BGR 0..1 as before (Resnet50TvTest / Tf*Test / Tv*Test)
x = np.asarray(Image.open(png).convert('RGB'), np.float32)
x = x if s.get_inputs()[0].shape[-1] == 3 else x.transpose(2, 0, 1)[::-1] / 255.0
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
