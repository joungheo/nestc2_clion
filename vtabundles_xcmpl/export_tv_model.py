#!/usr/bin/env python3
#### JO added (2026-12-17, docs/evta_model_zoo.md): any torchvision classification model as an ONNX with the input / output of
#### Resnet50TvTest's resnet50.onnx (export_tv_resnet50.py: gpu_0/data_0 1 x 3 x S x S NCHW, BGR, 0..1; gpu_0/softmax_1 softmax of
#### 1000 classes), so the same mains and gen_calib_bundle.sh settings run it. BGR: the first conv's input channels reversed (exact);
#### torchvision's mean / std as Sub / Div on the input (VTASave -vta-fuse-preprocess folds them into the first conv's input copy).
#### usage (a venv with torch, torchvision, onnx; ~/.venvs/onnxeval): export_tv_model.py <torchvision name> <out.onnx> [size 224] [opset 10]
#### e.g. export_tv_model.py resnet101 /path/resnet50.onnx ; export_tv_model.py inception_v3 out.onnx 299
import sys, os, torch, torchvision, onnx

name, out = sys.argv[1], sys.argv[2]
size = int(sys.argv[3]) if len(sys.argv) > 3 else 224
opset = int(sys.argv[4]) if len(sys.argv) > 4 else 10
kw = {}
if name in ('inception_v3', 'googlenet'):
    kw = dict(aux_logits=True, transform_input=False)   # the weights need aux_logits; eval() drops the aux outputs
m = torchvision.models.get_model(name, weights='IMAGENET1K_V1', **kw).eval()
first = next(c for c in m.modules() if isinstance(c, torch.nn.Conv2d))
assert first.in_channels == 3, first
with torch.no_grad():
    first.weight.copy_(first.weight.flip(1))   # the network now reads BGR


class Net(torch.nn.Module):
    def __init__(self, net):
        super().__init__()
        self.net = net
        self.register_buffer('mean', torch.tensor([0.406, 0.456, 0.485]).view(1, 3, 1, 1))   # BGR order
        self.register_buffer('std', torch.tensor([0.225, 0.224, 0.229]).view(1, 3, 1, 1))

    def forward(self, x):
        y = self.net((x - self.mean) / self.std)
        if not torch.is_tensor(y):
            y = y[0]
        return torch.softmax(y, dim=1)


x = torch.rand(1, 3, size, size)
torch.onnx.export(Net(m), x, out + '.tmp', input_names=['gpu_0/data_0'], output_names=['gpu_0/softmax_1'], opset_version=opset,
                  do_constant_folding=True)
g = onnx.load(out + '.tmp')
onnx.checker.check_model(g)
onnx.save(g, out)
os.remove(out + '.tmp')
ops = {}
for n in g.graph.node:
    ops[n.op_type] = ops.get(n.op_type, 0) + 1
print(name, out, 'opset', opset, 'params %.1f M' % (sum(p.numel() for p in m.parameters()) / 1e6), 'nodes', len(g.graph.node), sorted(ops.items()))
