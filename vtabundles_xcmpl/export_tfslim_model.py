#!/usr/bin/env python3
#### JO added (2026-12-17, docs/evta_model_zoo.md): a TF-slim classification checkpoint (the float models of the AMD Model Zoo's
#### tf_resnetv1_101 / 152, tf_vgg16, tf_inceptionv1) as an ONNX with the input / output of Resnet50TvTest's resnet50.onnx
#### (gpu_0/data_0 1 x 3 x 224 x 224 NCHW, BGR, 0..1; gpu_0/softmax_1 1 x 1000), so the same mains and gen_calib_bundle.sh settings
#### run it. BGR: the first conv's input channels reversed (exact). The model's own preprocessing as Sub / Div on the input:
####   resnet_v1_*, vgg_16: VGG preprocessing, x * 255 - mean(123.68, 116.78, 103.94) RGB    inception_v1: x * 2 - 1
#### inception_v1 has 1001 classes (0 = background): the output is classes 1..1000 of its softmax.
#### usage (venv ~/.venvs/tfconv: tensorflow-cpu 2.13, tf_slim, tf2onnx):
####   export_tfslim_model.py <resnet_v1_101|resnet_v1_152|vgg_16|inception_v1> <model.ckpt> <out.onnx> [opset 10]
import sys, os, numpy as np
import tensorflow.compat.v1 as tf
# TF 2.13 loads tf.layers from keras.legacy_tf_layers, keras 2.13 has it at keras.src.legacy_tf_layers
import importlib, pkgutil, keras.src.legacy_tf_layers as _ltl
sys.modules.setdefault('keras.legacy_tf_layers', _ltl)
for _m in pkgutil.iter_modules(_ltl.__path__):
    sys.modules.setdefault('keras.legacy_tf_layers.' + _m.name, importlib.import_module('keras.src.legacy_tf_layers.' + _m.name))
import tf_slim as slim, tf2onnx, onnx
from onnx import numpy_helper, helper
from tf_slim.nets import resnet_v1, vgg, inception_v1

name, ckpt, out = sys.argv[1], sys.argv[2], sys.argv[3]
opset = int(sys.argv[4]) if len(sys.argv) > 4 else 10
tf.disable_eager_execution()
x = tf.placeholder(tf.float32, [1, 224, 224, 3], 'input')
if name.startswith('resnet_v1'):
    with slim.arg_scope(resnet_v1.resnet_arg_scope()):
        _, ep = getattr(resnet_v1, name)(x, 1000, is_training=False)
    mean, std = [103.94 / 255, 116.78 / 255, 123.68 / 255], [1 / 255.0] * 3
elif name == 'vgg_16':
    with slim.arg_scope(vgg.vgg_arg_scope()):
        logits, ep = vgg.vgg_16(x, 1000, is_training=False)
    ep = dict(ep, predictions=tf.nn.softmax(logits))
    mean, std = [103.94 / 255, 116.78 / 255, 123.68 / 255], [1 / 255.0] * 3
elif name == 'inception_v1':
    with slim.arg_scope(inception_v1.inception_v1_arg_scope()):
        _, ep = inception_v1.inception_v1(x, 1001, is_training=False)
    ep = dict(ep, predictions=ep['Predictions'][:, 1:])
    mean, std = [0.5] * 3, [0.5] * 3
else:
    sys.exit('unknown model ' + name)
y = tf.identity(tf.reshape(ep['predictions'], [1, 1000]), 'prob')
with tf.Session() as s:
    tf.train.Saver().restore(s, ckpt)
    gd = tf.graph_util.convert_variables_to_constants(s, s.graph_def, ['prob'])
g, _ = tf2onnx.convert.from_graph_def(gd, input_names=['input:0'], output_names=['prob:0'], opset=opset,
                                      inputs_as_nchw=['input:0'])
gr = g.graph
init = {i.name: i for i in gr.initializer}
# the first conv reads BGR
conv = next(n for n in gr.node if n.op_type == 'Conv')
w = numpy_helper.to_array(init[conv.input[1]])
assert w.shape[1] == 3, w.shape
init[conv.input[1]].CopyFrom(numpy_helper.from_array(np.ascontiguousarray(w[:, ::-1]), conv.input[1]))
# input 0..1 -> (x - mean) / std in front
src = gr.input[0].name
for n in gr.node:
    for k, i in enumerate(n.input):
        if i == src:
            n.input[k] = 'pre_div'
gr.initializer.extend([numpy_helper.from_array(np.array(mean, np.float32).reshape(1, 3, 1, 1), 'pre_mean'),
                       numpy_helper.from_array(np.array(std, np.float32).reshape(1, 3, 1, 1), 'pre_std')])
gr.node.insert(0, helper.make_node('Div', ['pre_sub', 'pre_std'], ['pre_div'], name='Div'))
gr.node.insert(0, helper.make_node('Sub', ['gpu_0/data_0', 'pre_mean'], ['pre_sub'], name='Sub'))
gr.input[0].name = 'gpu_0/data_0'
dst = gr.output[0].name
for n in gr.node:
    for k, o in enumerate(n.output):
        if o == dst:
            n.output[k] = 'gpu_0/softmax_1'
gr.output[0].name = 'gpu_0/softmax_1'
onnx.checker.check_model(g)
onnx.save(g, out)
ops = {}
for n in gr.node:
    ops[n.op_type] = ops.get(n.op_type, 0) + 1
print(name, out, 'opset', opset, 'nodes', len(gr.node), sorted(ops.items()))
# self check: one random image through TF and onnxruntime when available
try:
    import onnxruntime as ort
    im = np.random.rand(1, 3, 224, 224).astype(np.float32)
    o = ort.InferenceSession(out).run(None, {'gpu_0/data_0': im})[0]
    rgb = im[:, ::-1].transpose(0, 2, 3, 1)
    tin = (rgb - np.array(mean[::-1], np.float32)) / np.array(std, np.float32)
    with tf.Session() as s:
        tf.train.Saver().restore(s, ckpt)
        t = s.run(y, {x: tin})
    print('check: max |onnx - tf| = %.3g, top-1 %d / %d' % (np.abs(o - t).max(), o.argmax(), t.argmax()))
except ImportError:
    print('check skipped (no onnxruntime)')
