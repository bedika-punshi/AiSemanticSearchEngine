#!/usr/bin/env python3
"""Retrieval quality of the running server on labelled queries.

Sends every query in data/eval/queries.jsonl to POST /search (nocache) once per
mode (keyword, semantic, hybrid) and computes, averaged over queries:

  P@5      relevant documents in the top 5 / 5
  R@10     relevant documents in the top 10 / relevant documents
  MRR@10   1 / rank of the first relevant document in the top 10 (0 if none)
  nDCG@10  graded gains, log2 discount, ideal = relevance-sorted qrels

Result documents are identified by file name (<doc-id>.txt). Two adjustments,
both applied identically to all modes:
  * The query's own argument is in the corpus; it is removed from its results
    (BEIR's ignore_identical_ids for ArguAna).
  * The indexer skips files whose bytes equal an already indexed file. Documents
    with identical content are treated as the same document (equivalence by
    SHA-256), so a relevant document that was stored under its twin's name counts.

Writes eval/results/retrieval.json and prints a table.
"""
import argparse
import concurrent.futures as cf
import hashlib
import json
import math
import subprocess
import sys
import time
import urllib.request
from pathlib import Path


def post(base, body, timeout=60):
    req = urllib.request.Request(base + "/search", data=json.dumps(body).encode(),
                                 headers={"Content-Type": "application/json"})
    with urllib.request.urlopen(req, timeout=timeout) as r:
        return json.loads(r.read())


def content_classes(corpus: Path):
    """doc-id -> canonical doc-id (smallest id with the same SHA-256)."""
    by_hash = {}
    ids = {}
    for f in corpus.rglob("*.txt"):
        h = hashlib.sha256(f.read_bytes()).hexdigest()
        ids[f.stem] = h
        by_hash.setdefault(h, []).append(f.stem)
    return {d: min(by_hash[h]) for d, h in ids.items()}


def metrics(ranked, relevant, k_p=5, k=10):
    """ranked: list of canonical ids (deduplicated, self removed); relevant: {id: grade}."""
    top = ranked[:k]
    hits = [d for d in top if d in relevant]
    p5 = sum(1 for d in ranked[:k_p] if d in relevant) / k_p
    r10 = len(set(hits)) / len(relevant)
    mrr = next((1.0 / (i + 1) for i, d in enumerate(top) if d in relevant), 0.0)
    dcg = sum(relevant.get(d, 0) / math.log2(i + 2) for i, d in enumerate(top))
    ideal = sorted(relevant.values(), reverse=True)[:k]
    idcg = sum(g / math.log2(i + 2) for i, g in enumerate(ideal))
    return {"P@5": p5, "R@10": r10, "MRR@10": mrr, "nDCG@10": dcg / idcg if idcg else 0.0}


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--base", default="http://localhost:8080")
    ap.add_argument("--queries", default="data/eval/queries.jsonl")
    ap.add_argument("--corpus", default="data/corpus/arguana")
    ap.add_argument("--field", default="query", choices=["query", "short"])
    ap.add_argument("--modes", default="keyword,semantic,hybrid")
    ap.add_argument("--limit", type=int, default=0, help="evaluate only the first N queries")
    ap.add_argument("--workers", type=int, default=8)
    ap.add_argument("--out", default="eval/results/retrieval.json")
    args = ap.parse_args()

    canon = content_classes(Path(args.corpus))
    with open(args.queries, encoding="utf-8") as f:
        queries = [json.loads(line) for line in f if line.strip()]
    if args.limit:
        queries = queries[: args.limit]

    def run(mode, q):
        res = post(args.base, {"q": q[args.field], "mode": mode, "limit": 12, "nocache": True})
        own = canon.get(q["id"], q["id"])
        ranked, seen = [], set()
        for h in res:
            d = canon.get(Path(h["filePath"]).stem, Path(h["filePath"]).stem)
            if d == own or d in seen:
                continue
            seen.add(d)
            ranked.append(d)
        relevant = {}
        for d, g in q["relevant"].items():
            c = canon.get(d, d)
            relevant[c] = max(relevant.get(c, 0), g)
        return metrics(ranked, relevant)

    stats = json.loads(urllib.request.urlopen(args.base + "/stats", timeout=10).read())
    report = {
        "dataset": "ArguAna (BEIR), CC BY 4.0",
        "queries": len(queries),
        "queryField": args.field,
        "documents": stats.get("totalDocuments"),
        "chunks": stats.get("totalChunks"),
        "vectorIndex": stats.get("vectorIndex"),
        "gitCommit": subprocess.run(["git", "rev-parse", "--short", "HEAD"], check=False, capture_output=True,
                                    text=True).stdout.strip(),
        "date": time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime()),
        "modes": {},
    }
    for mode in args.modes.split(","):
        t0 = time.time()
        failures = 0
        rows = []
        with cf.ThreadPoolExecutor(args.workers) as ex:
            for fut in cf.as_completed([ex.submit(run, mode, q) for q in queries]):
                try:
                    rows.append(fut.result())
                except Exception as e:
                    failures += 1
                    print(f"{mode}: query failed: {e}", file=sys.stderr)
        if failures:
            # Never write partial numbers that could be mistaken for a real result.
            sys.exit(f"{mode}: {failures} of {len(queries)} queries failed; no results written")
        avg = {m: sum(r[m] for r in rows) / len(rows) for m in rows[0]}
        avg["seconds"] = round(time.time() - t0, 2)
        report["modes"][mode] = avg

    Path(args.out).parent.mkdir(parents=True, exist_ok=True)
    Path(args.out).write_text(json.dumps(report, indent=2) + "\n")
    header = f"{'mode':10} {'P@5':>7} {'R@10':>7} {'MRR@10':>7} {'nDCG@10':>8}"
    print(f"{header}  ({len(queries)} queries, field={args.field})")
    for mode, m in report["modes"].items():
        print(f"{mode:10} {m['P@5']:7.4f} {m['R@10']:7.4f} {m['MRR@10']:7.4f} {m['nDCG@10']:8.4f}")


if __name__ == "__main__":
    main()
