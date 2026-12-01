#!/usr/bin/env python3
"""Write data/models/person-segmenter.skm from MediaPipe's selfie segmenter.

The model is MediaPipe's "Selfie segmentation" (square, 256 x 256), published
by Google under the Apache License 2.0:
https://storage.googleapis.com/mediapipe-models/image_segmenter/selfie_segmenter/float16/latest/selfie_segmenter.tflite

StageKit runs it with its own small CPU engine (src/key/person-net.*), so the
plugin needs no inference runtime. This script reads the .tflite file (pip
install tflite numpy), checks its SHA-256, fuses each activation into the
operation before it, and writes the operations and their float32 weights in
StageKit's own layout. Run it again only to take a new model; commit its
output.

    python3 scripts/make-person-model.py selfie_segmenter.tflite
"""

import hashlib
import struct
import sys
from pathlib import Path

import numpy as np
import tflite

SHA256 = "191ac9529ae506ee0beefa6b2c945a172dab9d07d1e802a290a4e4038226658b"
OUT = Path(__file__).resolve().parent.parent / "data" / "models" / "person-segmenter.skm"

# Operation numbers of the .skm layout, kept in step with person-net.cpp.
CONV, DEPTHWISE, MEAN, ADD, MUL, UPSAMPLE, DECONV = 1, 2, 3, 4, 5, 6, 7
NONE, RELU, HSWISH, SIGMOID = 0, 1, 2, 3


def main():
    src = Path(sys.argv[1])
    data = src.read_bytes()
    digest = hashlib.sha256(data).hexdigest()
    if len(sys.argv) < 3 or sys.argv[2] != "--any":
        if digest != SHA256:
            sys.exit(f"unexpected model {digest}; pass --any to take it")
    m = tflite.Model.GetRootAsModel(data, 0)
    g = m.Subgraphs(0)
    names = {v: k for k, v in tflite.BuiltinOperator.__dict__.items() if not k.startswith("_")}

    def shape(t):
        return [int(x) for x in g.Tensors(t).ShapeAsNumpy()]

    def const(t):
        tensor = g.Tensors(t)
        buf = m.Buffers(tensor.Buffer())
        if buf.DataLength() == 0:
            return None
        raw = buf.DataAsNumpy().tobytes()
        kind = tensor.Type()
        if kind == tflite.TensorType.FLOAT16:
            return np.frombuffer(raw, np.float16).astype(np.float32).reshape(shape(t))
        if kind == tflite.TensorType.FLOAT32:
            return np.frombuffer(raw, np.float32).reshape(shape(t))
        if kind == tflite.TensorType.INT32:
            return np.frombuffer(raw, np.int32).reshape(shape(t))
        raise SystemExit(f"tensor type {kind}")

    # Constants, with DEQUANTIZE (float16 to float32) followed through.
    consts = {}
    ops = []
    for i in range(g.OperatorsLength()):
        op = g.Operators(i)
        oc = m.OperatorCodes(op.OpcodeIndex())
        name = names.get(max(oc.BuiltinCode(), oc.DeprecatedBuiltinCode()))
        if name == "CUSTOM":
            name = oc.CustomCode().decode()
        ins = [op.Inputs(j) for j in range(op.InputsLength())]
        out = op.Outputs(0)
        if name == "DEQUANTIZE":
            consts[out] = const(ins[0])
            continue
        ops.append((name, ins, out, op))

    def weight(t):
        if t in consts:
            return consts[t]
        c = const(t)
        if c is None:
            raise SystemExit(f"tensor {t} is not constant")
        return c

    users = {}
    for _, ins, _, _ in ops:
        for t in ins:
            users[t] = users.get(t, 0) + 1

    def padding_same(size, stride, k):
        out = (size + stride - 1) // stride
        total = max((out - 1) * stride + k - size, 0)
        return total // 2

    acts = {"RELU": RELU, "HARD_SWISH": HSWISH, "LOGISTIC": SIGMOID}
    written = []  # dicts
    alias = {}  # activation output -> the fused op's output

    def real(t):
        while t in alias:
            t = alias[t]
        return t

    for name, ins, out, op in ops:
        o = op.BuiltinOptions()
        if name in acts:
            src_t = real(ins[0])
            last = next((r for r in written if r["out"] == src_t), None)
            if last and last["act"] == NONE and users.get(ins[0], 0) == 1:
                last["act"] = acts[name]
                alias[out] = src_t
                continue
            raise SystemExit(f"activation {name} cannot be fused")
        rec = {"act": NONE, "out": out, "ins": [], "p": [0] * 6, "w": None, "b": None}
        if name in ("CONV_2D", "DEPTHWISE_CONV_2D"):
            x = tflite.Conv2DOptions() if name == "CONV_2D" else tflite.DepthwiseConv2DOptions()
            x.Init(o.Bytes, o.Pos)
            if x.FusedActivationFunction() != 0 or x.DilationWFactor() != 1:
                raise SystemExit("unsupported conv options")
            w = weight(ins[1])
            b = weight(ins[2])
            src_shape = shape(ins[0])
            stride = x.StrideW()
            kh, kw = w.shape[1], w.shape[2]
            same = x.Padding() == tflite.Padding.SAME
            pt = padding_same(src_shape[1], stride, kh) if same else 0
            pl = padding_same(src_shape[2], stride, kw) if same else 0
            rec.update(type=CONV if name == "CONV_2D" else DEPTHWISE, ins=[real(ins[0])], w=w, b=b)
            rec["p"] = [stride, kh, kw, pt, pl, 0]
        elif name == "AVERAGE_POOL_2D":
            src_shape = shape(ins[0])
            if shape(out)[1:3] != [1, 1]:
                raise SystemExit("only a global average pool is supported")
            rec.update(type=MEAN, ins=[real(ins[0])])
        elif name in ("ADD", "MUL"):
            x = tflite.AddOptions() if name == "ADD" else tflite.MulOptions()
            x.Init(o.Bytes, o.Pos)
            if x.FusedActivationFunction() != 0:
                raise SystemExit("fused activation on add/mul")
            a, b = real(ins[0]), real(ins[1])
            if name == "MUL" and shape(ins[0])[1:3] == [1, 1]:
                a, b = b, a
            rec.update(type=ADD if name == "ADD" else MUL, ins=[a, b])
        elif name == "RESIZE_BILINEAR":
            x = tflite.ResizeBilinearOptions()
            x.Init(o.Bytes, o.Pos)
            if x.AlignCorners() or not x.HalfPixelCenters():
                raise SystemExit("unsupported resize")
            if shape(out)[1] != 2 * shape(ins[0])[1]:
                raise SystemExit("only a doubling resize is supported")
            rec.update(type=UPSAMPLE, ins=[real(ins[0])])
        elif name == "Convolution2DTransposeBias":
            opts = bytes(op.CustomOptionsAsNumpy())
            _, sw, sh = struct.unpack("<3i", opts[:12])
            w = weight(ins[1])
            b = weight(ins[2])
            if sw != 2 or sh != 2 or w.shape[1:3] != (2, 2):
                raise SystemExit("only a 2x2 stride 2 transposed convolution is supported")
            rec.update(type=DECONV, ins=[real(ins[0])], w=w, b=b)
        else:
            raise SystemExit(f"operation {name} is not supported")
        written.append(rec)

    # Number the tensors that remain, input first.
    model_in = g.Inputs(0)
    model_out = real(g.Outputs(0))
    ids = {model_in: 0}
    for rec in written:
        for t in rec["ins"] + [rec["out"]]:
            ids.setdefault(t, len(ids))

    def hwc(t):
        s = shape(t)
        return s[1], s[2], s[3]

    out = bytearray()
    out += b"SKNN"
    in_h, in_w, in_c = hwc(model_in)
    out += struct.pack("<8I", 1, in_h, in_w, in_c, len(ids), len(written), ids[model_in], ids[model_out])
    by_id = sorted(ids.items(), key=lambda kv: kv[1])
    for t, _ in by_id:
        out += struct.pack("<3I", *hwc(t))
    for rec in written:
        out += struct.pack("<2I", rec["type"], rec["act"])
        out += struct.pack("<I", len(rec["ins"]))
        out += struct.pack(f"<{len(rec['ins'])}I", *[ids[t] for t in rec["ins"]])
        out += struct.pack("<I", ids[rec["out"]])
        out += struct.pack("<6I", *rec["p"])
        for arr in (rec["w"], rec["b"]):
            flat = np.zeros(0, np.float32) if arr is None else np.ascontiguousarray(arr, np.float32).ravel()
            out += struct.pack("<I", flat.size)
            out += flat.astype("<f4").tobytes()
    OUT.parent.mkdir(parents=True, exist_ok=True)
    OUT.write_bytes(bytes(out))
    print(f"{OUT}: {len(written)} operations, {len(ids)} tensors, {len(out)} bytes, from {digest}")


if __name__ == "__main__":
    main()
