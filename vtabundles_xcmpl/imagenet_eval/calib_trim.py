#!/usr/bin/env python3
#### JO added (2026-12-20, docs/evta_model_zoo.md §6): drops the calibration images on which the float model's activations blow up.
#### TF-slim ResNet152 (and 101) have images whose block3 activations are 20 - 40 x the usual ones (14 of the 200 ImageNetV2
#### calibration images); with them in the profile the power-of-two scales are set for those images and every other image uses
#### 7 - 20 of the 127 steps (ImageNet val top-1 52 % instead of 75 %).
#### For every image the maximum of each Relu output is taken; an image is dropped when more than <share> of the tensors have a
#### maximum above <factor> x that tensor's median over the images.
#### usage: calib_trim.py <model.onnx> <image list> <image dir> <out list> [factor (3)] [share (0.1)]
####   the model's input as the bundle main feeds it: NCHW, BGR, 0..1 (Resnet50TvTest / Tf*Test / Tv*Test)
#### needs onnx, onnxruntime, numpy, pillow (~/.venvs/onnxeval)
import sys, numpy as np, onnx, onnxruntime as ort
from PIL import Image

model, lst, d, out = sys.argv[1:5]
F = float(sys.argv[5]) if len(sys.argv) > 5 else 3.0
S = float(sys.argv[6]) if len(sys.argv) > 6 else 0.1
m = onnx.load(model)
want = [o for n in m.graph.node for o in n.output if n.op_type == 'Relu']
for o in want:
    m.graph.output.append(onnx.helper.make_tensor_value_info(o, onnx.TensorProto.FLOAT, None))
s = ort.InferenceSession(m.SerializeToString(), providers=['CPUExecutionProvider'])
lines = [l for l in open(lst) if l.strip()]
M = []
for l in lines:
    x = np.asarray(Image.open(d + '/' + l.split()[0]).convert('RGB'), np.float32).transpose(2, 0, 1)[::-1] / 255.0
    M.append([float(a.max()) for a in s.run(want, {s.get_inputs()[0].name: np.ascontiguousarray(x[None])})])
M = np.array(M)
share = (M > F * np.median(M, axis=0)).mean(axis=1)
drop = share > S
for i in np.where(drop)[0]:
    print('drop %-60s %4.0f %% of %d tensors above %g x median' % (lines[i].split()[0], 100 * share[i], len(want), F))
open(out, 'w').writelines(l for l, dr in zip(lines, drop) if not dr)
print('%d of %d images kept -> %s' % (int((~drop).sum()), len(lines), out))
