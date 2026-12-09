#!/usr/bin/env python3
"""Concurrent load test against a running server.

Sends --total search requests from --concurrency threads (one keep-alive HTTP
connection per thread), cycling through the queries in data/eval/queries.jsonl,
and reports client-side latency percentiles, throughput and success rate.

  --cache cold   every request sets nocache=true (result cache bypassed; the
                 query-embedding cache still applies after a query's first use)
  --cache warm   one unmeasured pass over the distinct queries fills the result
                 cache, then the measured requests may be served from it

A request succeeds if the server answers 200 with a JSON array. Nothing is
estimated: every number in the output is computed from the requests sent.
Writes JSON to --out and prints a summary.
"""
import argparse
import http.client
import json
import math
import os
import platform
import subprocess
import sys
import threading
import time
import urllib.parse
import urllib.request
from pathlib import Path


def percentile(sorted_vals, q):
    """Nearest-rank percentile (same definition as the server's /metrics)."""
    if not sorted_vals:
        return 0.0
    rank = max(1, math.ceil(q * len(sorted_vals)))
    return sorted_vals[min(rank, len(sorted_vals)) - 1]


def hardware():
    info = {"platform": platform.platform(), "machine": platform.machine(), "logicalCpus": os.cpu_count()}
    try:
        if sys.platform == "darwin":
            info["cpu"] = subprocess.run(["sysctl", "-n", "machdep.cpu.brand_string"], check=False, capture_output=True,
                                         text=True).stdout.strip()
            info["memoryBytes"] = int(subprocess.run(["sysctl", "-n", "hw.memsize"], check=False, capture_output=True,
                                                     text=True).stdout.strip())
        else:
            with open("/proc/cpuinfo") as f:
                info["cpu"] = next((ln.split(":", 1)[1].strip() for ln in f if ln.startswith("model name")), "")
            with open("/proc/meminfo") as f:
                kb = next((int(ln.split()[1]) for ln in f if ln.startswith("MemTotal")), 0)
                info["memoryBytes"] = kb * 1024
    except (OSError, ValueError, subprocess.SubprocessError) as e:  # informative only
        info["error"] = str(e)
    return info


class Client:
    def __init__(self, base):
        u = urllib.parse.urlparse(base)
        self.host, self.port = u.hostname, u.port or 80
        self.conn = None

    def search(self, body):
        payload = json.dumps(body).encode()
        for attempt in range(2):  # one reconnect if the keep-alive connection was closed
            try:
                if self.conn is None:
                    self.conn = http.client.HTTPConnection(self.host, self.port, timeout=60)
                self.conn.request("POST", "/search", payload, {"Content-Type": "application/json"})
                r = self.conn.getresponse()
                data = r.read()
                return r.status, data
            except (http.client.HTTPException, ConnectionError, OSError):
                if self.conn:
                    self.conn.close()
                self.conn = None
                if attempt:
                    raise
        raise RuntimeError("unreachable")


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--base", default="http://localhost:8080")
    ap.add_argument("--queries", default="data/eval/queries.jsonl")
    ap.add_argument("--field", default="short", choices=["short", "query"])
    ap.add_argument("--distinct", type=int, default=500, help="distinct queries to cycle through")
    ap.add_argument("--total", type=int, default=2000)
    ap.add_argument("--concurrency", type=int, default=16)
    ap.add_argument("--mode", default="hybrid", choices=["hybrid", "semantic", "keyword"])
    ap.add_argument("--limit", type=int, default=10)
    ap.add_argument("--cache", default="cold", choices=["cold", "warm"])
    ap.add_argument("--out", default="")
    args = ap.parse_args()
    if args.total < 1 or args.concurrency < 1:
        sys.exit("--total and --concurrency must be >= 1")

    with open(args.queries, encoding="utf-8") as f:
        texts = [json.loads(line)[args.field] for line in f if line.strip()]
    texts = texts[: args.distinct]
    nocache = args.cache == "cold"

    if args.cache == "warm":
        c = Client(args.base)
        for t in texts:
            c.search({"q": t, "mode": args.mode, "limit": args.limit})

    lock = threading.Lock()
    next_index = [0]
    latencies, failures = [], []

    def worker():
        client = Client(args.base)
        while True:
            with lock:
                i = next_index[0]
                if i >= args.total:
                    return
                next_index[0] += 1
            body = {"q": texts[i % len(texts)], "mode": args.mode, "limit": args.limit, "nocache": nocache}
            t0 = time.perf_counter()
            try:
                status, data = client.search(body)
                ok = status == 200 and isinstance(json.loads(data), list)
                err = None if ok else f"HTTP {status}: {data[:200]!r}"
            except Exception as e:
                ok, err = False, repr(e)
            ms = (time.perf_counter() - t0) * 1000.0
            with lock:
                if ok:
                    latencies.append(ms)
                else:
                    failures.append(err)

    threads = [threading.Thread(target=worker) for _ in range(args.concurrency)]
    start = time.perf_counter()
    for t in threads:
        t.start()
    for t in threads:
        t.join()
    wall = time.perf_counter() - start

    lat = sorted(latencies)
    stats = json.loads(urllib.request.urlopen(args.base + "/stats", timeout=10).read())
    report = {
        "requests": args.total,
        "succeeded": len(latencies),
        "failed": len(failures),
        "successRate": len(latencies) / args.total,
        "concurrency": args.concurrency,
        "mode": args.mode,
        "cache": args.cache,
        "queryField": args.field,
        "distinctQueries": len(texts),
        "wallSeconds": round(wall, 3),
        "throughputRps": round(args.total / wall, 2),
        "latencyMs": {
            "mean": round(sum(lat) / len(lat), 3) if lat else None,
            "p50": round(percentile(lat, 0.50), 3),
            "p95": round(percentile(lat, 0.95), 3),
            "p99": round(percentile(lat, 0.99), 3),
            "max": round(lat[-1], 3) if lat else None,
        },
        "sampleFailures": failures[:5],
        "server": {"documents": stats.get("totalDocuments"), "chunks": stats.get("totalChunks"),
                   "vectorIndex": stats.get("vectorIndex"),
                   "resultCacheHitRate": stats.get("resultCache", {}).get("hitRate")},
        "hardware": hardware(),
        "gitCommit": subprocess.run(["git", "rev-parse", "--short", "HEAD"], check=False, capture_output=True,
                                    text=True).stdout.strip(),
        "date": time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime()),
    }
    if args.out:
        Path(args.out).parent.mkdir(parents=True, exist_ok=True)
        Path(args.out).write_text(json.dumps(report, indent=2) + "\n")
    lat_ms = report["latencyMs"]
    print(f"{args.mode}/{args.cache} c={args.concurrency} n={args.total}: success {report['successRate']:.2%}, "
          f"{report['throughputRps']} req/s, p50 {lat_ms['p50']} ms, p95 {lat_ms['p95']} ms, "
          f"p99 {lat_ms['p99']} ms, mean {lat_ms['mean']} ms")


if __name__ == "__main__":
    main()
