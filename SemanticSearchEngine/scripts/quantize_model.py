#!/usr/bin/env python3
"""Dynamic INT8 quantisation of the embedding model with ONNX Runtime.

Usage: python3 scripts/quantize_model.py [models/model.onnx] [models/model.int8.onnx]
Then run the server with MODEL_PATH=models/model.int8.onnx (re-index required:
vectors from different models are not comparable).
"""
import os
import sys

from onnxruntime.quantization import QuantType, quantize_dynamic

HERE = os.path.dirname(os.path.abspath(__file__))
src = sys.argv[1] if len(sys.argv) > 1 else os.path.join(HERE, "..", "models", "model.onnx")
dst = sys.argv[2] if len(sys.argv) > 2 else os.path.join(HERE, "..", "models", "model.int8.onnx")

quantize_dynamic(src, dst, weight_type=QuantType.QInt8, per_channel=True)
print("FP32 %.1f MB -> INT8 %.1f MB: %s" % (os.path.getsize(src) / 1e6, os.path.getsize(dst) / 1e6, dst))
