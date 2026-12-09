# Semantic Search Engine (C++)

A document search engine written in C++17. Documents are split into overlapping chunks and embedded
on the CPU with **all-MiniLM-L6-v2** via **ONNX Runtime**. The vectors go into **FAISS**, and documents,
chunks and metadata go into **PostgreSQL**. Search is served over a **Crow** REST API with a small
React frontend. Queries can be semantic, keyword (PostgreSQL full-text search) or hybrid (the two fused
with reciprocal rank fusion), with metadata filters.

Everything below describes code that exists in this repository. Every number comes from a benchmark
script's output file; see [BENCHMARKS.md](SemanticSearchEngine/BENCHMARKS.md).

## Architecture

```
                 ┌──────────── indexing ─────────────────────────────────────────────┐
 files ──scan──► │ producer ─► bounded queue ─► N workers ─► bounded queue ─► writer │
 (watcher /      │            (FileTask)       read, SHA-256,   (WriteOp)     one PG  │
  REST / CLI)    │                             parse, chunk,                  txn per │
                 │                             embed (batched)                batch,  │
                 │                                                            then    │
                 │                                                            FAISS   │
                 └──────────────────────────────────────────────────────────────┬────┘
                                                                                │ change listener:
                                                                                │ clear result cache,
                                                                                ▼ mark autocomplete stale
 HTTP ─► Crow ─► SearchService ─┬─ semantic: embed query (LRU cache) ─► FAISS chunk search ─► best chunk per doc
         API     (LRU+TTL       ├─ keyword:  PostgreSQL FTS (stemmed terms OR-ed, ts_rank)
                  result cache) └─ hybrid:   RRF(k=60) of both document rankings
                                   filters (author/category/tag/type) pre-filter the candidate set
```

| Component | Code |
|---|---|
| Parsers + registry | `src/parser/` (`ParserRegistry`, `TextParsers.cpp`, `DocumentParser.cpp`) |
| Tokenizer (BERT WordPiece, uncased) | `src/embedding/WordPieceTokenizer.cpp` |
| Embedding (ONNX Runtime, batched) | `src/embedding/OnnxEmbedder.cpp` |
| Chunking | `src/chunking/Chunker.cpp` |
| Indexing pipeline | `src/indexing/IndexingPipeline.cpp`, `include/util/BoundedQueue.h` |
| Incremental indexing, rescans | `src/indexing/Scanner.cpp`, `src/indexing/IndexManager.cpp` |
| File watcher (inotify / polling) | `src/monitor/FileWatcher.cpp` |
| Vector index (Flat / HNSW / IVF) | `src/indexing/VectorIndex.cpp` |
| Search, caches, fusion | `src/search/SearchService.cpp`, `include/cache/LruCache.h` |
| Autocomplete (trie) | `src/trie/Trie.cpp`, `src/search/Autocomplete.cpp` |
| PostgreSQL (libpq, parameterized) | `src/database/Database.cpp`, `src/database/Pg.cpp`, `sql/migrations/` |
| REST API | `src/api/ApiServer.cpp` |
| Metrics | `src/metrics/Metrics.cpp` |
| Frontend | `frontend/` (React + Vite, served by nginx in Docker) |

## Running it

### Docker (everything, including a sample corpus)

```bash
cp .env.example .env          # set DB_PASSWORD
docker compose up --build
```

- Frontend: http://localhost:3000. nginx proxies `/api/` to the backend.
- API: http://localhost:8080.
- PostgreSQL is not published to the host. The backend waits for its health check.

The backend image bundles the model and a 600-document sample of the ArguAna corpus. It indexes them on
first start (watch `GET /health` → `indexedDocuments`). The FAISS index lives in a named volume and the
database in another, so a restart only re-checks changed files.

### Local build

Requirements: CMake ≥ 3.20, a C++17 compiler, libpq, FAISS, OpenBLAS/LAPACK, libzip, pugixml, ICU, OpenSSL
and nlohmann-json. CMake downloads and checksum-pins ONNX Runtime 1.20.1, PDFium, Crow and GoogleTest.

- macOS: `brew install faiss libpq libzip pugixml icu4c nlohmann-json openssl`.
- Ubuntu 24.04: install the packages listed in `.github/workflows/ci.yml`, then build FAISS with
  `scripts/build_faiss.sh` (Ubuntu 24.04 has no FAISS package).

```bash
cd SemanticSearchEngine
scripts/download_model.sh models          # all-MiniLM-L6-v2 ONNX + vocab (pinned, checksummed)
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
cp ../.env.example ../.env                # set DB_PASSWORD; the database must exist
./build/search_engine migrate
./build/search_engine serve data/documents
```

CLI:

```
search_engine serve [DIR]          REST API; indexes DIR in the background and watches it
search_engine index [--full]       one incremental pass (--full re-hashes every file)
search_engine rebuild-index        rebuild the FAISS file from the embeddings stored in PostgreSQL
search_engine migrate              apply sql/migrations
search_engine search [--mode M] [--limit N] QUERY
search_engine recall               ANN recall@10 vs exact search (see BENCHMARKS.md)
search_engine config               print the effective configuration
```

### Tests

```bash
cd SemanticSearchEngine
ctest --test-dir build --output-on-failure                 # GoogleTest unit tests (need PostgreSQL + model)
python3 tests/integration/test_api.py                      # starts the server, exercises the API
cmake -S . -B build-asan -DSSE_SANITIZE=address && cmake --build build-asan -j && ctest --test-dir build-asan
cmake -S . -B build-tsan -DSSE_SANITIZE=thread  && cmake --build build-tsan -j && ctest --test-dir build-tsan
```

The GitHub Actions workflow in `.github/workflows/ci.yml` runs three jobs: `ruff` lint plus a
`clang-format` check, a Release build with the unit and integration tests, and ASan and TSan builds
with the unit tests.

## Configuration

All settings are environment variables. A `.env` file is also read: `$ENV_FILE`, `./.env`, `../.env`
or `../../.env`, and real environment variables win over it. `.env.example` lists every variable with
its default. The ones you are most likely to change:

| Variable | Default | Meaning |
|---|---|---|
| `DB_HOST/PORT/NAME/USER/PASSWORD` | localhost/5432/semantic_search/postgres/– | PostgreSQL connection. There is no default password. |
| `DOCUMENTS_DIR` | `data/documents` | Directory to index and watch |
| `INDEX_TYPE` | `flat` | `flat` (exact), `hnsw` or `ivf` |
| `INDEX_WORKERS` | 4 | Indexing worker threads |
| `ORT_INTRA_OP_THREADS` | 1 | ONNX Runtime threads per session |
| `MODEL_PATH` | `models/model.onnx` | Use `models/model.int8.onnx` for the quantized model |
| `CHUNK_SIZE_TOKENS` / `CHUNK_OVERLAP_TOKENS` | 200 / 50 | Chunking |
| `WATCH_MODE` | `auto` | `auto` (inotify on Linux, otherwise polling), `inotify`, `poll` or `off` |
| `RESULT_CACHE_*`, `EMBEDDING_CACHE_*` | 1024 entries/300 s, 4096/3600 s | LRU+TTL caches. Capacity 0 disables a cache. |
| `PREFILTER_MAX_SUBSET` | 20000 | Filtered searches over at most this many chunks are exact |
| `MAX_REQUEST_BYTES` | 20 MiB | Larger request bodies get 413 |

## Supported file types

| Type | Extensions | Parser |
|---|---|---|
| Plain text | `.txt .text .log .json` | UTF-8 validated; invalid bytes are replaced |
| Markdown | `.md .markdown` | Markup stripped; front-matter `title` or the first level-1 heading becomes the title |
| CSV/TSV | `.csv .tsv` | Rows joined as text |
| HTML/XML | `.html .htm .xhtml .xml` | Tag stripper; `<script>`, `<style>` and similar dropped; `<title>` becomes the title |
| Source code | `.c .cc .cpp .cxx .h .hh .hpp .hxx .cs .go .java .js .jsx .mjs .ts .tsx .py .rb .rs .sh` | As text |
| Word | `.docx` | libzip + pugixml (`word/document.xml`, core properties) |
| PDF | `.pdf` | PDFium (prebuilt, pinned). Only built when PDFium is available for the platform. |

Files that fail to parse are skipped. The reason is logged and returned in the run report
(`GET /reindex`, `GET /stats` → `lastIndexRun.failures`). A failed file is not retried until its size or
mtime changes.

Metadata comes from, in order of precedence:
1. a sidecar file `<file>.meta.json` (`title`, `author`, `category`, `tags`);
2. the first sub-directory, used as the category;
3. the title and author found by the parser.

## How indexing works

1. **Scan.** The scanner walks the documents directory. It skips hidden files, sidecars and unsupported
   extensions. For each file it compares size and mtime with what PostgreSQL stores. An unchanged file
   costs one `stat`. A changed file is re-hashed (SHA-256). If only the mtime changed and the content is
   the same, the row is "touched" and nothing is re-embedded.
2. **Deletes first.** Files that disappeared are deleted from PostgreSQL and their vectors are removed
   from FAISS before new files are processed. A document whose content duplicates a deleted file
   therefore gets indexed rather than skipped.
3. **Pipeline.** A producer feeds file tasks into a bounded queue. Each of N worker threads reads a file,
   hashes it, parses it, chunks it (200 WordPiece tokens, 50 overlap) and embeds all its chunks in
   batched ONNX calls. When the queues are full, back-pressure stops memory growing with corpus size.
   One writer thread commits batches of documents to PostgreSQL in a single transaction, then
   adds/removes their vectors in FAISS (`IndexIDMap`, chunk id = vector id).
4. **Duplicates.** A file whose SHA-256 equals an already-indexed document is skipped and reported.
5. **Persist.** After a run that changed something, the FAISS index is written to a temporary file with
   a header (magic, version, dimension, count, checksum), then renamed into place. On start-up a missing,
   corrupt or out-of-date file is rebuilt from the embeddings in PostgreSQL. HNSW cannot delete vectors,
   so removed vectors are hidden by an id filter; once more than 20 % of them are dead, the index is rebuilt.

Triggers for a run:
- start-up;
- the file watcher (inotify on Linux, polling elsewhere);
- `POST /reindex[?full=true]`;
- `POST /documents` (upload);
- `search_engine index`.

Runs are serialized, and requests that arrive during a run are coalesced into one follow-up run.

## How search works

- **Semantic:** the query is embedded at its real token length (not padded to 256). The embedding is
  cached by normalized query text. FAISS returns the nearest chunks. Results are grouped per document:
  the document's score is its best chunk, and that chunk is the snippet.
- **Keyword:** PostgreSQL full-text search over chunk text (english stemming, terms OR-ed), ranked with
  `ts_rank` and grouped per document. **This is not BM25**: `ts_rank` has no IDF term.
- **Hybrid** (default): reciprocal rank fusion, `score = Σ 1/(60 + rank)`, over the top 100 documents of
  each ranking.
- **Filters** (`author`, `category`, `tag`, `type`, as parameters or inline as `author:alice type:pdf`):
  - If the filter matches at most `PREFILTER_MAX_SUBSET` chunks, the semantic side does an exact search
    over just that subset.
  - Otherwise it over-fetches from FAISS in proportion to how selective the filter is, and re-checks.
  - With a filter and no query text, matching documents are listed newest first.
- **Caches:** an LRU+TTL result cache and an LRU+TTL query-embedding cache, both thread-safe. Every index
  change clears the result cache, and an epoch counter stops a search that started before the change
  from storing a stale result. Hit rates are in `GET /stats`.

## REST API

All errors have the shape `{"error":{"code":"...","message":"..."}}`, with 400/404/413/500/503 as
appropriate.

| Method & path | Purpose |
|---|---|
| `GET /health` | DB/index status, document and vector counts |
| `GET\|POST /search` | `q`, `mode=hybrid\|semantic\|keyword`, `limit` (≤100), `offset`, `author`, `category`, `tag`, `type`, `nocache`. Headers `X-Total-Count`, `X-Search-Strategy`, `X-Cache`. |
| `GET /documents` | List with the same filters, `limit`/`offset` |
| `POST /documents` | Multipart upload (`file`, optional `author`, `category`, `tags`) |
| `GET /documents/{id}` | One document |
| `DELETE /documents/{id}` | Delete the document and its vectors. The file is excluded from future scans. |
| `POST /reindex[?full=true]` | Start a rescan (202). `GET /reindex` returns its status and last report. |
| `GET /autocomplete?q=` | Trie completions from titles and frequent terms |
| `GET /history` | Recent searches |
| `GET /stats` | Counts, cache hit rates, last indexing run |
| `GET /metrics` | Per-route request counts, errors and p50/p95/p99 latency (Prometheus text; `?format=json`) |

## What I measured

All figures come from [BENCHMARKS.md](SemanticSearchEngine/BENCHMARKS.md), which is generated from the
JSON written by the benchmark scripts. Setup: Apple M1 Pro (8 cores), 16 GB RAM, with PostgreSQL, the
server and the load client on the same laptop. Corpus: ArguAna (BEIR), 8,565 unique documents
(13,424 chunks), 1,401 labelled queries. All are single runs.

- **Search latency, one client, nothing cached:** 500 distinct hybrid queries, each embedded fresh.
  Mean 19.2 ms, p50 18.6 ms, p95 33.4 ms, p99 44.8 ms; 100 % success.
- **Under load (16 concurrent clients, 2,000 requests, result cache bypassed):**

  | mode | req/s | p50 | p95 | p99 | success |
  |---|---|---|---|---|---|
  | hybrid | 358 | 42.4 ms | 72.6 ms | 89.0 ms | 100 % |
  | semantic | 2,706 | 5.6 ms | 8.7 ms | 9.9 ms | 100 % |
  | keyword | 470 | 32.5 ms | 55.5 ms | 67.3 ms | 100 % |
  | hybrid, result cache warm | 4,916 | 2.9 ms | 6.0 ms | 7.7 ms | 100 % |

  Hybrid latency is dominated by the PostgreSQL full-text query, not by the vector search.
- **Retrieval quality (nDCG@10):**
  - Full-argument queries: semantic 0.504, hybrid 0.467, keyword 0.359.
  - Short headline queries: hybrid 0.361, semantic 0.346, keyword 0.298.
  - Hybrid wins only on short queries.
- **Indexing throughput:** 2,000 files go from 14.1 docs/s with 1 worker to 52.4 docs/s with 4 workers
  (3.72×) and 77.7 docs/s with 8 workers (5.52×; this CPU has 6 performance cores).
- **ANN vs exact:** HNSW (M=32, efSearch=64) reaches recall@10 = 0.993 against Flat. IVF (nlist=64,
  nprobe=32) reaches 0.991. At 13k vectors, exact Flat search takes 0.27 ms per query.
- **Embedding:**
  - Queries embedded at real length: p50 3.3 ms, vs 71.4 ms when padded to 256 tokens.
  - The INT8 model is 23.0 MB vs 90.4 MB and embeds 2.4× more documents per second.
  - INT8 leaves retrieval quality essentially unchanged (semantic nDCG@10 0.5035 vs 0.5039).
- **Correctness checks (unit tests):**
  - The tokenizer matches the Hugging Face tokenizer on all 326 golden strings.
  - C++ embeddings match a Python reference (onnxruntime + HF tokenizers + mean pooling) on 6 texts with cosine > 0.9999.

## Known limitations

- **Keyword ranking is not BM25.** It uses PostgreSQL `ts_rank`. `ts_rank_cd` was tried and was ~25× slower
  on paragraph-length queries.
- **Hybrid is not always better.** On ArguAna with full-paragraph queries, hybrid scores below semantic-only.
  It is better only with short queries. See BENCHMARKS.md. The default mode is hybrid; `mode=semantic`
  is available.
- **The request size limit is enforced after the body is read.** Crow has no hook before the body is
  read. `Content-Length` is checked, and the request rejected with 413, only after Crow has buffered the
  body. Put nginx (as in Docker, `client_max_body_size`) in front for a real limit.
- **ANN is optional at this scale.** At ~13k vectors, exact Flat search takes a fraction of a
  millisecond, so the default is `flat`. HNSW and IVF are implemented and measured, but they only pay
  off on much larger corpora.
- **One relevant document per query.** The evaluation uses ArguAna, which has one labelled relevant
  document per query, so P@5 is capped at 0.2. All numbers are single runs on one laptop, with no
  significance testing.
- **PDF support needs PDFium.** It is a pinned prebuilt download (the macOS arm64 library is 7.6 MB). On platforms without a pinned
  build, PDF files are reported as unsupported.
- **The inotify watcher needs Linux.** On macOS, `WATCH_MODE=auto` polls and `WATCH_MODE=inotify`
  is rejected at start-up. The inotify unit test runs only on Linux; it passes there (Ubuntu 24.04
  container), and is skipped on macOS.
- **The frontend is a thin client.** It uses search (with mode and autocomplete), upload, the document
  list, history and the dashboard. Delete and reindex are only available through the API.
- **Git history still contains an old database password and committed binaries.** They are removed from
  the current tree, but rewriting history was not done. Rotate that password.
- **The CI workflow is untested on GitHub.** It is written and every step was run locally, but it has
  not run on GitHub yet.

## Data and licences

- **Evaluation corpus:** ArguAna from the BEIR benchmark (Thakur et al., 2021, arXiv:2104.08663; originally
  Wachsmuth et al., ACL 2018), CC BY 4.0 according to the BEIR paper. It is downloaded by
  `scripts/fetch_eval_corpus.py`, checksummed, and not committed.
- **Model:** sentence-transformers/all-MiniLM-L6-v2 (Apache-2.0), downloaded by `scripts/download_model.sh`.
