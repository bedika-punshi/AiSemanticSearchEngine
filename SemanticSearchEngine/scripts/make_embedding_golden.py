#!/usr/bin/env python3
"""Writes tests/data/embedding_golden.json: reference sentence embeddings computed
with Python onnxruntime + HF tokenizers + mean pooling + L2 norm (the
sentence-transformers recipe for all-MiniLM-L6-v2). The C++ test checks that
EmbeddingGenerator reproduces them.

Usage: python3 scripts/make_embedding_golden.py [models/model.onnx]
"""
import json
import os
import sys

import numpy as np
import onnxruntime as ort
from tokenizers import Tokenizer

HERE = os.path.dirname(os.path.abspath(__file__))
MODEL = sys.argv[1] if len(sys.argv) > 1 else os.path.join(HERE, "..", "models", "model.onnx")
OUT = os.path.join(HERE, "..", "tests", "data", "embedding_golden.json")
SENTENCES = [
    "Vector search finds semantically similar documents.",
    "How do I configure nginx as a reverse proxy?",
    "Café crème brûlée, naïve résumé.",
    "PostgreSQL GIN indexes speed up full-text search.",
    "a",
    " ".join(["Long input that will be truncated at the model limit."] * 40),
]


def main():
    tok = Tokenizer.from_pretrained("sentence-transformers/all-MiniLM-L6-v2",
                                    revision="1110a243fdf4706b3f48f1d95db1a4f5529b4d41")
    tok.no_padding()
    tok.enable_truncation(max_length=256)
    sess = ort.InferenceSession(MODEL, providers=["CPUExecutionProvider"])
    cases = []
    for s in SENTENCES:
        enc = tok.encode(s)
        ids = np.array([enc.ids], dtype=np.int64)
        mask = np.ones_like(ids)
        out = sess.run(["last_hidden_state"],
                       {"input_ids": ids, "attention_mask": mask, "token_type_ids": np.zeros_like(ids)})[0]
        emb = out[0].mean(axis=0)
        emb = emb / np.linalg.norm(emb)
        cases.append({"text": s, "embedding": [float(x) for x in emb]})
    with open(OUT, "w") as f:
        json.dump({"model_sha256": "6fd5d72fe4589f189f8ebc006442dbb529bb7ce38f8082112682524616046452",
                   "max_seq_len": 256, "cases": cases}, f)
    print("wrote", os.path.normpath(OUT))


if __name__ == "__main__":
    main()
