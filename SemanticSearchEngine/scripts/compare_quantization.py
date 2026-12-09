#!/usr/bin/env python3
"""Compares the FP32 and INT8 models: speed (measured with the C++ embed_bench
tool, i.e. the code path the server uses) and result quality (embedding cosine
agreement and top-10 retrieval overlap on the sample corpus).

Usage:
  python3 scripts/compare_quantization.py --corpus data/corpus --queries data/eval/queries.jsonl \
      --bench build/embed_bench [--out eval/results/quantization.json]
"""
import argparse
import json
import os
import platform
import subprocess
import sys

import numpy as np
import onnxruntime as ort
from tokenizers import Tokenizer

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.normpath(os.path.join(HERE, ".."))


def load_texts(corpus_dir, limit):
    texts = []
    for dirpath, _, files in sorted(os.walk(corpus_dir)):
        for name in sorted(files):
            if name.endswith(".txt"):
                with open(os.path.join(dirpath, name), encoding="utf-8") as f:
                    texts.append(" ".join(f.read().split()))
            if len(texts) >= limit:
                return texts
    return texts


def embed(sess, tok, texts, batch=32):
    out = []
    for i in range(0, len(texts), batch):
        encs = tok.encode_batch(texts[i:i + batch])
        n = max(len(e.ids) for e in encs)
        ids = np.zeros((len(encs), n), dtype=np.int64)
        mask = np.zeros_like(ids)
        for r, e in enumerate(encs):
            ids[r, :len(e.ids)] = e.ids
            mask[r, :len(e.ids)] = 1
        h = sess.run(["last_hidden_state"], {"input_ids": ids, "attention_mask": mask,
                                             "token_type_ids": np.zeros_like(ids)})[0]
        m = mask[..., None].astype(np.float32)
        e = (h * m).sum(1) / m.sum(1)
        out.append(e / np.linalg.norm(e, axis=1, keepdims=True))
    return np.vstack(out)


def bench(binary, model, texts_file, extra):
    cmd = [binary, "--model", model, "--vocab", os.path.join(ROOT, "models", "vocab.txt"),
           "--texts", texts_file] + extra
    res = subprocess.run(cmd, check=True, capture_output=True, text=True)
    return [json.loads(line) for line in res.stdout.splitlines() if line.startswith("{")]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--fp32", default=os.path.join(ROOT, "models", "model.onnx"))
    ap.add_argument("--int8", default=os.path.join(ROOT, "models", "model.int8.onnx"))
    ap.add_argument("--corpus", default=os.path.join(ROOT, "data", "corpus"))
    ap.add_argument("--queries", default=os.path.join(ROOT, "data", "eval", "queries.jsonl"))
    ap.add_argument("--bench", default=os.path.join(ROOT, "build", "embed_bench"))
    ap.add_argument("--limit", type=int, default=1000)
    ap.add_argument("--query-field", default="short", choices=["short", "query"],
                    help="queries.jsonl field used for query latency and top-10 overlap")
    ap.add_argument("--out", default=os.path.join(ROOT, "eval", "results", "quantization.json"))
    args = ap.parse_args()

    if not os.path.exists(args.int8):
        sys.exit("INT8 model missing: run scripts/quantize_model.py first")

    tok = Tokenizer.from_pretrained("sentence-transformers/all-MiniLM-L6-v2",
                                    revision="1110a243fdf4706b3f48f1d95db1a4f5529b4d41")
    tok.no_padding()
    tok.enable_truncation(max_length=256)
    opts = ort.SessionOptions()
    opts.intra_op_num_threads = 1
    fp = ort.InferenceSession(args.fp32, opts, providers=["CPUExecutionProvider"])
    q8 = ort.InferenceSession(args.int8, opts, providers=["CPUExecutionProvider"])

    docs = load_texts(args.corpus, args.limit)
    with open(args.queries, encoding="utf-8") as f:
        queries = [json.loads(line)[args.query_field] for line in f if line.strip()]

    d_fp, d_q8 = embed(fp, tok, docs), embed(q8, tok, docs)
    q_fp, q_q8 = embed(fp, tok, queries), embed(q8, tok, queries)
    cos = (d_fp * d_q8).sum(1)
    overlaps = []
    for i in range(len(queries)):
        top_fp = set(np.argsort(-(d_fp @ q_fp[i]))[:10])
        top_q8 = set(np.argsort(-(d_q8 @ q_q8[i]))[:10])
        overlaps.append(len(top_fp & top_q8) / 10.0)

    texts_file = os.path.join(ROOT, "eval", "results", "_bench_texts.tmp.txt")
    os.makedirs(os.path.dirname(texts_file), exist_ok=True)
    with open(texts_file, "w", encoding="utf-8") as f:
        f.write("\n".join(docs[:256]))
    qfile = os.path.join(ROOT, "eval", "results", "_bench_queries.tmp.txt")
    with open(qfile, "w", encoding="utf-8") as f:
        f.write("\n".join(queries))
    speed = {}
    for name, model in (("fp32", args.fp32), ("int8", args.int8)):
        thr = bench(args.bench, model, texts_file, ["--batch-sizes", "16", "--repeat", "3"])[0]
        lat = bench(args.bench, model, qfile, ["--batch-sizes", "1", "--repeat", "3", "--query-latency"])[0]
        speed[name] = {"docs_per_second": thr["texts_per_second"], "query_p50_ms": lat["p50_ms"],
                       "query_p95_ms": lat["p95_ms"], "size_mb": os.path.getsize(model) / 1e6}
    # The previous implementation padded every query to 256 tokens; measure that too.
    padded = bench(args.bench, args.fp32, qfile,
                   ["--batch-sizes", "1", "--repeat", "3", "--query-latency", "--pad-to-max"])[0]
    speed["fp32_padded_to_256"] = {"query_p50_ms": padded["p50_ms"], "query_p95_ms": padded["p95_ms"]}
    os.remove(texts_file)
    os.remove(qfile)

    result = {
        "machine": {"platform": platform.platform(), "processor": platform.processor() or platform.machine()},
        "documents": len(docs),
        "documentSource": args.corpus,
        "queries": len(queries),
        "queryField": args.query_field,
        "intraOpThreads": 1,
        "embedding_cosine_fp32_vs_int8": {"mean": float(cos.mean()), "p5": float(np.percentile(cos, 5)),
                                          "min": float(cos.min())},
        "top10_overlap_mean": float(np.mean(overlaps)),
        "speed": speed,
        "onnxruntime_python": ort.__version__,
    }
    os.makedirs(os.path.dirname(args.out), exist_ok=True)
    with open(args.out, "w") as f:
        json.dump(result, f, indent=2)
    print(json.dumps(result, indent=2))


if __name__ == "__main__":
    main()
