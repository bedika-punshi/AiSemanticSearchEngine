#!/usr/bin/env python3
"""Indexing throughput versus number of worker threads.

For each worker count, indexes the same set of documents into a fresh PostgreSQL
database with `search_engine index` and records the statistics the binary prints
(documents, chunks, wall seconds, per-stage seconds). The first --docs files of
the corpus (sorted by path) are linked into a temporary directory so every run
sees identical input.

Environment: DB_HOST/DB_PORT/DB_USER/DB_PASSWORD; createdb/dropdb on PATH.
Writes eval/results/indexing_scaling.json and prints a table.
"""
import argparse
import json
import os
import platform
import shutil
import subprocess
import tempfile
import time
from pathlib import Path


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--bin", default="build/search_engine")
    ap.add_argument("--corpus", default="data/corpus/arguana")
    ap.add_argument("--docs", type=int, default=2000)
    ap.add_argument("--workers", default="1,2,4,8")
    ap.add_argument("--intra-op-threads", type=int, default=1)
    ap.add_argument("--out", default="eval/results/indexing_scaling.json")
    args = ap.parse_args()

    env = dict(os.environ)
    env["PGHOST"] = env.get("DB_HOST", "localhost")
    env["PGPORT"] = env.get("DB_PORT", "5432")
    env["PGUSER"] = env.get("DB_USER", "postgres")
    env["PGPASSWORD"] = env.get("DB_PASSWORD", "")

    files = sorted(p for p in Path(args.corpus).rglob("*.txt"))[: args.docs]
    tmp = Path(tempfile.mkdtemp(prefix="sse_idx_bench_"))
    docs = tmp / "docs"
    for f in files:
        target = docs / f.relative_to(args.corpus)
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(f, target)
        sidecar = Path(str(f) + ".meta.json")
        if sidecar.exists():
            shutil.copyfile(sidecar, Path(str(target) + ".meta.json"))

    runs = []
    try:
        for w in [int(x) for x in args.workers.split(",")]:
            db = f"sse_idx_bench_{os.getpid()}_{w}"
            subprocess.run(["dropdb", "--if-exists", db], env=env, check=True, capture_output=True)
            subprocess.run(["createdb", db], env=env, check=True)
            run_env = dict(env, DB_NAME=db, DOCUMENTS_DIR=str(docs), INDEX_DIR=str(tmp / f"index{w}"),
                           INDEX_WORKERS=str(w), ORT_INTRA_OP_THREADS=str(args.intra_op_threads),
                           LOG_LEVEL="warn")
            t0 = time.time()
            out = subprocess.run([args.bin, "index"], env=run_env, check=True, capture_output=True, text=True)
            process_seconds = time.time() - t0
            stats = json.loads(out.stdout[out.stdout.index("{"):])
            subprocess.run(["dropdb", "--if-exists", db], env=env, check=False, capture_output=True)
            if stats["error"] or stats["failed"]:
                raise SystemExit(f"workers={w}: indexing reported errors: {stats}")
            runs.append({
                "workers": w,
                "documents": stats["inserted"],
                "duplicatesSkipped": stats["duplicates"],
                "chunks": stats["chunksAdded"],
                "pipelineSeconds": round(stats["seconds"], 3),
                "processSeconds": round(process_seconds, 3),
                "documentsPerSecond": round(stats["inserted"] / stats["seconds"], 2),
                "chunksPerSecond": round(stats["chunksAdded"] / stats["seconds"], 2),
                "workerEmbedSeconds": round(stats["workerEmbedSeconds"], 3),
                "workerParseSeconds": round(stats["workerParseSeconds"], 3),
                "writerDbSeconds": round(stats["writerDbSeconds"], 3),
            })
            print(json.dumps(runs[-1]))
    finally:
        shutil.rmtree(tmp, ignore_errors=True)

    base = runs[0]["pipelineSeconds"]
    for r in runs:
        r["speedupVsFirst"] = round(base / r["pipelineSeconds"], 2)
    report = {"filesInput": len(files), "ortIntraOpThreads": args.intra_op_threads, "runs": runs,
              "machine": {"platform": platform.platform(), "logicalCpus": os.cpu_count()},
              "gitCommit": subprocess.run(["git", "rev-parse", "--short", "HEAD"], check=False, capture_output=True,
                                          text=True).stdout.strip(),
              "date": time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime())}
    Path(args.out).parent.mkdir(parents=True, exist_ok=True)
    Path(args.out).write_text(json.dumps(report, indent=2) + "\n")
    print(f"{'workers':>7} {'docs/s':>8} {'chunks/s':>9} {'seconds':>8} {'speedup':>8}")
    for r in runs:
        print(f"{r['workers']:>7} {r['documentsPerSecond']:>8} {r['chunksPerSecond']:>9} {r['pipelineSeconds']:>8} "
              f"{r['speedupVsFirst']:>8}")


if __name__ == "__main__":
    main()
