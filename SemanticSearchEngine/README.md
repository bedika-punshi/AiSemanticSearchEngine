# Backend (C++)

See the [repository README](../README.md) for the architecture, build and run instructions,
configuration, and API. See [BENCHMARKS.md](BENCHMARKS.md) for measured results.

## Layout

```
include/, src/      library (sse_core) + search_engine CLI/server (src/main.cpp)
sql/migrations/     schema migrations, applied in order by `search_engine migrate` / at start-up
tests/unit/         GoogleTest suites (ctest)
tests/integration/  test_api.py: starts the server against a temp corpus and exercises the REST API
tools/              embed_bench (C++ embedding throughput/latency tool used by compare_quantization.py)
scripts/            model download/quantization, eval corpus fetcher, evaluation and benchmarks
eval/results/       JSON written by the benchmark scripts; BENCHMARKS.md is rendered from them
```

## Reproducing the measurements

```bash
python3 scripts/fetch_eval_corpus.py                 # ArguAna → data/corpus/arguana, data/eval/queries.jsonl
DB_NAME=sse_eval DOCUMENTS_DIR=data/corpus/arguana INDEX_DIR=data/index-eval ./build/search_engine index
DB_NAME=sse_eval INDEX_DIR=data/index-eval ./build/search_engine recall --out eval/results/ann_recall.json
DB_NAME=sse_eval DOCUMENTS_DIR=data/corpus/arguana INDEX_DIR=data/index-eval WATCH_MODE=off \
    API_PORT=18081 ./build/search_engine serve &
python3 scripts/evaluate.py --base http://localhost:18081 --field query --out eval/results/retrieval.json
python3 scripts/evaluate.py --base http://localhost:18081 --field short --out eval/results/retrieval_short_queries.json
python3 scripts/benchmark.py --base http://localhost:18081 --mode hybrid --cache cold --total 2000 --concurrency 16
python3 scripts/bench_indexing.py
python3 scripts/compare_quantization.py --corpus data/corpus/arguana
python3 scripts/render_benchmarks.py                 # → BENCHMARKS.md
```
