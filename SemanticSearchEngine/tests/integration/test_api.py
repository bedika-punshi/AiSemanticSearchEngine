#!/usr/bin/env python3
"""End-to-end test: the real search_engine binary, a throwaway PostgreSQL database
and the real ONNX model, exercised through the REST API.

Environment:
  SSE_BIN       path to search_engine (default: build/search_engine)
  DB_HOST, DB_PORT, DB_USER, DB_PASSWORD   PostgreSQL server (createdb/dropdb must be on PATH)
  SSE_HOME      project directory with models/ and sql/ (default: this repository)

Run: python3 tests/integration/test_api.py
"""
import json
import os
import shutil
import socket
import subprocess
import tempfile
import time
import unittest
import urllib.error
import urllib.request
import uuid
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
BIN = os.environ.get("SSE_BIN", str(ROOT / "build" / "search_engine"))


def free_port():
    with socket.socket() as s:
        s.bind(("127.0.0.1", 0))
        return s.getsockname()[1]


def pg_env():
    env = dict(os.environ)
    env.setdefault("DB_HOST", "localhost")
    env.setdefault("DB_PORT", "5432")
    env.setdefault("DB_USER", "postgres")
    env["PGHOST"], env["PGPORT"], env["PGUSER"] = env["DB_HOST"], env["DB_PORT"], env["DB_USER"]
    env["PGPASSWORD"] = env.get("DB_PASSWORD", "")
    return env


class Server:
    def __init__(self, env):
        self.env = env
        self.proc = None
        self.log = None

    def start(self):
        # Stays open for the server's lifetime (it is the child's stdout); closed in stop().
        self.log = tempfile.NamedTemporaryFile("w+", suffix=".log", delete=False)  # noqa: SIM115
        self.proc = subprocess.Popen([BIN, "serve"], env=self.env, stdout=self.log, stderr=subprocess.STDOUT)
        base = f"http://127.0.0.1:{self.env['API_PORT']}"
        deadline = time.time() + 60
        while time.time() < deadline:
            if self.proc.poll() is not None:
                raise RuntimeError("server exited:\n" + self.logs())
            try:
                with urllib.request.urlopen(base + "/health", timeout=1):
                    return base
            except (urllib.error.URLError, ConnectionError):
                time.sleep(0.2)
        raise RuntimeError("server did not start:\n" + self.logs())

    def stop(self):
        if self.proc and self.proc.poll() is None:
            self.proc.terminate()
            self.proc.wait(timeout=30)
        if self.log and not self.log.closed:
            self.log.close()

    def logs(self):
        if not self.log.closed:
            self.log.flush()
        return Path(self.log.name).read_text()


def request(base, path, method="GET", body=None, headers=None):
    req = urllib.request.Request(base + path, data=body, method=method, headers=headers or {})
    try:
        with urllib.request.urlopen(req, timeout=60) as r:
            return r.status, dict(r.headers), json.loads(r.read() or b"null")
    except urllib.error.HTTPError as e:
        raw = e.read()
        try:
            data = json.loads(raw)
        except json.JSONDecodeError:
            data = raw.decode(errors="replace")
        return e.code, dict(e.headers), data


def multipart(files, fields):
    boundary = uuid.uuid4().hex
    out = b""
    for k, v in fields.items():
        out += f'--{boundary}\r\nContent-Disposition: form-data; name="{k}"\r\n\r\n{v}\r\n'.encode()
    for name, content in files:
        out += (f'--{boundary}\r\nContent-Disposition: form-data; name="files"; filename="{name}"\r\n'
                f"Content-Type: application/octet-stream\r\n\r\n").encode() + content + b"\r\n"
    out += f"--{boundary}--\r\n".encode()
    return out, {"Content-Type": f"multipart/form-data; boundary={boundary}"}


def wait_until(fn, timeout=20.0, interval=0.2):
    deadline = time.time() + timeout
    while time.time() < deadline:
        if fn():
            return True
        time.sleep(interval)
    return False


class ApiIntegrationTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.env = pg_env()
        cls.db = f"sse_it_{os.getpid()}"
        subprocess.run(["dropdb", "--if-exists", cls.db], env=cls.env, check=True)
        subprocess.run(["createdb", cls.db], env=cls.env, check=True)
        cls.tmp = Path(tempfile.mkdtemp(prefix="sse_it_"))
        cls.docs = cls.tmp / "docs"
        (cls.docs / "astro").mkdir(parents=True)
        (cls.docs / "cooking").mkdir()
        (cls.docs / "astro" / "black_holes.txt").write_text(
            "Black holes are regions of spacetime where gravity is so strong that nothing escapes.")
        (cls.docs / "astro" / "stars.md").write_text(
            "---\ntitle: Stellar Evolution\nauthor: Vera\n---\n# Stars\n\nStars fuse hydrogen into helium.")
        (cls.docs / "cooking" / "bread.html").write_text(
            "<html><head><title>Sourdough</title></head><body><p>Bake bread with a starter.</p></body></html>")
        (cls.docs / "cooking" / "prices.csv").write_text("item,price\nflour,2\nyeast,1\n")
        (cls.docs / "cooking" / "broken.pdf").write_text("not a pdf")
        cls.env.update({
            "SSE_HOME": os.environ.get("SSE_HOME", str(ROOT)),
            "DB_NAME": cls.db,
            "DOCUMENTS_DIR": str(cls.docs),
            "INDEX_DIR": str(cls.tmp / "index"),
            "API_PORT": str(free_port()),
            "WATCH_MODE": "poll",
            "WATCH_INTERVAL_MS": "200",
            "INDEX_WORKERS": "2",
            "MAX_REQUEST_BYTES": "100000",
        })
        cls.server = Server(cls.env)
        cls.base = cls.server.start()
        ok = wait_until(lambda: request(cls.base, "/reindex")[2].get("runs", 0) >= 1
                        and not request(cls.base, "/reindex")[2]["running"], timeout=60)
        assert ok, cls.server.logs()

    @classmethod
    def tearDownClass(cls):
        cls.server.stop()
        shutil.rmtree(cls.tmp, ignore_errors=True)
        subprocess.run(["dropdb", "--if-exists", cls.db], env=cls.env, check=False)

    def search(self, q, **params):
        body = json.dumps({"q": q, **params}).encode()
        return request(self.base, "/search", "POST", body, {"Content-Type": "application/json"})

    def test_01_startup_indexed_supported_files_and_skipped_broken_ones(self):
        status, _, health = request(self.base, "/health")
        self.assertEqual(status, 200)
        self.assertEqual(health["indexedDocuments"], 4)
        last = request(self.base, "/reindex")[2]["last"]
        self.assertEqual(last["failed"], 1)
        self.assertIn("broken.pdf", last["failures"][0]["path"])

    def test_02_search_modes_and_best_chunk_snippet(self):
        for mode in ("hybrid", "semantic", "keyword"):
            status, headers, hits = self.search("what happens near a black hole", mode=mode, nocache=True)
            self.assertEqual(status, 200, hits)
            self.assertGreater(len(hits), 0, mode)
            self.assertTrue(hits[0]["filePath"].endswith("black_holes.txt"), (mode, hits[0]))
            self.assertIn("gravity", hits[0]["snippet"])
            self.assertIn("X-Total-Count", headers)

    def test_03_metadata_filters_and_filter_only(self):
        status, _, hits = request(self.base, "/search?q=hydrogen&category=cooking")
        self.assertEqual(status, 200)
        self.assertTrue(all(h["category"] == "cooking" for h in hits))
        status, _, hits = request(self.base, "/search?q=author:Vera")
        self.assertEqual([h["title"] for h in hits], ["Stellar Evolution"])
        status, headers, _ = request(self.base, "/search?q=type:csv")
        self.assertEqual(headers.get("X-Search-Strategy"), "filter-only:recency")

    def test_04_validation_errors_are_json(self):
        for path, code in [("/search", 400), ("/search?q=x&limit=0", 400), ("/search?q=x&mode=fuzzy", 400),
                           ("/documents/999999", 404), ("/nope", 404), ("/autocomplete", 400)]:
            status, _, body = request(self.base, path)
            self.assertEqual(status, code, path)
            self.assertIn("message", body["error"], path)
        status, _, body = request(self.base, "/search", "POST", b"{not json", {"Content-Type": "application/json"})
        self.assertEqual(status, 400)
        big, headers = multipart([("big.txt", b"a" * 200000)], {})
        self.assertEqual(request(self.base, "/documents", "POST", big, headers)[0], 413)

    def test_05_upload_dedup_traversal_and_delete(self):
        body, headers = multipart([("comet.txt", b"Comets are icy bodies with glowing tails.")],
                                  {"author": "Ada", "tags": "space, ice"})
        status, _, res = request(self.base, "/documents", "POST", body, headers)
        self.assertEqual(status, 200, res)
        doc_id = res["uploaded"][0]["documentId"]
        doc = request(self.base, f"/documents/{doc_id}")[2]
        self.assertEqual(doc["author"], "Ada")
        self.assertEqual(doc["tagList"], ["space", "ice"])

        body, headers = multipart([("other-name.txt", b"Comets are icy bodies with glowing tails.")], {})
        res = request(self.base, "/documents", "POST", body, headers)[2]
        self.assertEqual(len(res["skipped"]), 1)  # same SHA-256 as comet.txt

        # Directory components are stripped: "../../evil.txt" is stored as uploads/evil.txt.
        body, headers = multipart([("../../evil.txt", b"Harmless text despite the name."), (".hidden.txt", b"y"),
                                   ("x.exe", b"z")], {})
        res = request(self.base, "/documents", "POST", body, headers)[2]
        self.assertEqual(sorted(f["filename"] for f in res["failed"]), [".hidden.txt", "x.exe"])
        self.assertEqual([u["filename"] for u in res["uploaded"]], ["evil.txt"])
        self.assertTrue((self.docs / "uploads" / "evil.txt").exists())
        self.assertFalse((self.tmp / "evil.txt").exists())
        self.assertFalse((self.docs.parent.parent / "evil.txt").exists())

        self.assertEqual(request(self.base, f"/documents/{doc_id}", "DELETE")[0], 200)
        self.assertEqual(request(self.base, f"/documents/{doc_id}")[0], 404)
        hits = self.search("icy comet tails", mode="semantic", nocache=True)[2]
        self.assertFalse(any(h["documentId"] == doc_id for h in hits))

    def test_06_watcher_indexes_new_and_removes_deleted_files(self):
        path = self.docs / "astro" / "pulsar.txt"
        path.write_text("Pulsars are rotating neutron stars emitting beams of radiation.")
        found = wait_until(lambda: any(h["filePath"].endswith("pulsar.txt")
                                       for h in self.search("rotating neutron star", nocache=True)[2]))
        self.assertTrue(found, self.server.logs()[-2000:])
        path.unlink()
        gone = wait_until(lambda: not any(h["filePath"].endswith("pulsar.txt")
                                          for h in self.search("rotating neutron star", nocache=True)[2]))
        self.assertTrue(gone)

    def test_07_cache_autocomplete_metrics_stats(self):
        self.search("bread starter")
        _, headers, _ = self.search("Bread   STARTER")
        self.assertEqual(headers.get("X-Cache"), "HIT")
        status, _, sugg = request(self.base, "/autocomplete?q=stel")
        self.assertEqual(status, 200)
        self.assertIn("Stellar Evolution", [s["text"] for s in sugg])
        with urllib.request.urlopen(self.base + "/metrics", timeout=10) as r:
            text = r.read().decode()
        self.assertIn('sse_http_request_duration_ms{route="POST /search",quantile="0.99"}', text)
        stats = request(self.base, "/stats")[2]
        self.assertGreater(stats["resultCache"]["hits"], 0)

    def test_08_index_file_survives_restart_and_corruption_triggers_rebuild(self):
        self.server.stop()
        self.server = type(self).server = Server(self.env)
        type(self).base = self.server.start()
        self.assertIn("[index] loaded", self.server.logs())
        self.server.stop()
        index_file = next((self.tmp / "index").glob("*.faiss"))
        data = bytearray(index_file.read_bytes())
        data[-10:] = b"corrupted!"
        index_file.write_bytes(bytes(data))
        self.server = type(self).server = Server(self.env)
        type(self).base = self.server.start()
        self.assertIn("rebuilding vector index from PostgreSQL", self.server.logs())
        hits = self.search("black hole gravity", mode="semantic")[2]
        self.assertTrue(hits[0]["filePath"].endswith("black_holes.txt"))


if __name__ == "__main__":
    unittest.main(verbosity=2)
