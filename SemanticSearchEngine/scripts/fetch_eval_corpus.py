#!/usr/bin/env python3
"""Download the ArguAna retrieval dataset (BEIR distribution) and turn it into
documents the engine can index plus labelled queries for evaluation.

Source:  ArguAna (Wachsmuth, Syed, Stein: "Retrieval of the Best Counterargument
         without Prior Topic Knowledge", ACL 2018), arguments from idebate.org,
         as packaged by BEIR (Thakur et al., NeurIPS 2021 Datasets & Benchmarks).
License: CC BY 4.0, as stated in the BEIR paper (arXiv:2104.08663, Appendix E).
         Some mirrors label BEIR copies CC BY-SA 4.0; check before commercial use.

Output
  <corpus>/<category>/<doc-id>.txt            argument text
  <corpus>/<category>/<doc-id>.txt.meta.json  title, author, category, tags (sidecar)
  <corpus>/ATTRIBUTION
  <eval>/queries.jsonl   {"id", "query", "short", "relevant": {doc-id: 1}}

The task: given an argument, retrieve its best counter-argument. Each query has
one relevant document. Query arguments are themselves in the corpus; evaluation
drops a query's own document from its results (BEIR's ignore_identical_ids).

--sample N keeps N documents (all relevant documents of the kept queries plus
random distractors, fixed seed) for small demos such as the Docker setup.
"""
import argparse
import hashlib
import io
import json
import random
import shutil
import sys
import urllib.request
import zipfile
from pathlib import Path

URL = "https://public.ukp.informatik.tu-darmstadt.de/thakur/BEIR/datasets/arguana.zip"
SHA256 = "cfdf79adce27a401b3cd3ea267903134dbfab2c6afeb95d7fe5724a00bf7557b"


def download(cache: Path) -> bytes:
    cache.mkdir(parents=True, exist_ok=True)
    path = cache / "arguana.zip"
    if not path.exists():
        print(f"downloading {URL}", file=sys.stderr)
        tmp = path.with_suffix(".part")
        with urllib.request.urlopen(URL, timeout=120) as r, open(tmp, "wb") as f:
            shutil.copyfileobj(r, f)
        tmp.rename(path)
    data = path.read_bytes()
    digest = hashlib.sha256(data).hexdigest()
    if digest != SHA256:
        path.unlink()
        sys.exit(f"checksum mismatch for arguana.zip: {digest}")
    return data


def read_jsonl(z: zipfile.ZipFile, name: str):
    with z.open(name) as f:
        for line in io.TextIOWrapper(f, encoding="utf-8"):
            if line.strip():
                yield json.loads(line)


def split_title(text: str):
    """ArguAna texts start with the argument's headline, separated by two spaces."""
    head, sep, _ = text.partition("  ")
    if sep and 3 <= len(head) <= 200:
        return head.strip()
    return None


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--corpus", default="data/corpus/arguana")
    ap.add_argument("--eval", default="data/eval")
    ap.add_argument("--cache", default="third_party/_downloads")
    ap.add_argument("--sample", type=int, default=0, help="keep only this many documents (0 = all)")
    ap.add_argument("--seed", type=int, default=13)
    args = ap.parse_args()

    z = zipfile.ZipFile(io.BytesIO(download(Path(args.cache))))
    corpus = {d["_id"]: d for d in read_jsonl(z, "arguana/corpus.jsonl")}
    queries = {q["_id"]: q["text"] for q in read_jsonl(z, "arguana/queries.jsonl")}
    qrels = {}
    with z.open("arguana/qrels/test.tsv") as f:
        for i, line in enumerate(io.TextIOWrapper(f, encoding="utf-8")):
            if i == 0:
                continue
            qid, did, score = line.rstrip("\n").split("\t")
            if int(score) > 0:
                qrels.setdefault(qid, {})[did] = int(score)

    # Only queries whose relevant documents exist in the corpus can be scored.
    usable = sorted(q for q, rel in qrels.items() if q in queries and all(d in corpus for d in rel))
    keep_docs = set(corpus)
    if args.sample:
        rng = random.Random(args.seed)
        rng.shuffle(usable)
        keep_docs = set()
        kept_queries = []
        for q in usable:
            need = set(qrels[q]) | ({q} if q in corpus else set())
            if len(keep_docs | need) > args.sample // 2:  # half relevant pairs, half distractors
                break
            keep_docs |= need
            kept_queries.append(q)
        others = sorted(set(corpus) - keep_docs)
        rng.shuffle(others)
        keep_docs |= set(others[: max(0, args.sample - len(keep_docs))])
        usable = sorted(kept_queries)

    out = Path(args.corpus)
    if out.exists():
        shutil.rmtree(out)
    for did in sorted(keep_docs):
        d = corpus[did]
        category = did.split("-")[1] if did.count("-") >= 2 else "general"
        target = out / category / f"{did}.txt"
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_text(d["text"], encoding="utf-8")
        tags = []
        for w in (d.get("title") or "").split():
            if w not in tags:
                tags.append(w)
        meta = {"title": split_title(d["text"]) or did, "author": "idebate.org", "category": category,
                "tags": tags[:8]}
        Path(str(target) + ".meta.json").write_text(json.dumps(meta, ensure_ascii=False), encoding="utf-8")

    (out / "ATTRIBUTION").write_text(  # no extension: never indexed
        "# ArguAna corpus\n\n"
        "Arguments from idebate.org collected by Wachsmuth, Syed and Stein, \"Retrieval of the Best\n"
        "Counterargument without Prior Topic Knowledge\" (ACL 2018), in the BEIR distribution\n"
        f"({URL}, sha256 {SHA256}).\n\n"
        "License: CC BY 4.0 as stated in the BEIR paper (arXiv:2104.08663, Appendix E).\n"
        "Generated by scripts/fetch_eval_corpus.py; not modified except for splitting into files.\n",
        encoding="utf-8")

    ev = Path(args.eval)
    ev.mkdir(parents=True, exist_ok=True)
    with open(ev / "queries.jsonl", "w", encoding="utf-8") as f:
        for q in usable:
            text = queries[q]
            f.write(json.dumps({"id": q, "query": text, "short": split_title(text) or text[:120],
                                "relevant": qrels[q]}, ensure_ascii=False) + "\n")
    print(json.dumps({"documents": len(keep_docs), "queries": len(usable), "corpus": str(out),
                      "queries_file": str(ev / "queries.jsonl")}))


if __name__ == "__main__":
    main()
