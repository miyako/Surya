"""Black-box tests of the CLI, built without llama.cpp and driven by fixtures."""
import http.client
import json
import os
from pathlib import Path
import shutil
import signal
import subprocess
import tempfile
import time
import unittest


ROOT = Path(__file__).resolve().parents[1]
FIXTURES = ROOT / "tests/host/Resources/fixtures"
PAGE = FIXTURES / "page.png"
TEXT = "Invoice 1042\n\nThank you for your order. 請求書です。\n\nItem\tQty\nPaper\t12\nInk\t3"


def request(**fields):
    return {"protocol": 1, "id": "t", "source": {"path": str(PAGE)}, **fields}


class CppCLI(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        selected = os.environ.get("TEST_CLI_LANGUAGE")
        if selected not in (None, "none", "cpp"):
            raise RuntimeError("template.json configures cpp; TEST_CLI_LANGUAGE must be none or cpp")
        if selected == "none":
            raise unittest.SkipTest("CLI toolchains disabled by TEST_CLI_LANGUAGE=none")
        if shutil.which("cmake") is None:
            if selected is not None:
                raise RuntimeError("selected cpp toolchain unavailable: cmake")
            raise unittest.SkipTest("unavailable toolchain: cmake")
        config = json.loads((ROOT / "template.json").read_text(encoding="utf-8"))
        scratch = tempfile.TemporaryDirectory(prefix=".cli-test path ", dir=Path(__file__).parent)
        cls.addClassCleanup(scratch.cleanup)
        cls.scratch = Path(scratch.name)
        source, build = cls.scratch / "source", cls.scratch / "build"
        shutil.copytree(ROOT / "cli", source)
        options = ["-DCMAKE_BUILD_TYPE=Release", "-DSURYA_LOCAL_BACKEND=OFF", "-DSURYA_TESTS=OFF"]
        # The same pinned download scripts/build_cli.py uses.
        options.append("-DFETCHCONTENT_BASE_DIR=" + str(ROOT / "build/deps"))
        if os.environ.get("SURYA_LLAMA_SOURCE"):
            options.append("-DFETCHCONTENT_SOURCE_DIR_LLAMA=" + os.environ["SURYA_LLAMA_SOURCE"])
        if os.name == "nt":
            options += ["-A", "x64"]
        for command in (["cmake", "-S", str(source), "-B", str(build), *options],
                        ["cmake", "--build", str(build), "--config", "Release", "--parallel", str(os.cpu_count() or 4)]):
            result = subprocess.run(command, capture_output=True, timeout=1200)
            if result.returncode:
                raise RuntimeError("build failed: " + repr(command) + "\n" + (result.stdout + result.stderr).decode("utf-8", "replace"))
        name = config["cli"] + (".exe" if os.name == "nt" else "")
        built = next(p for p in (build / name, build / "Release" / name) if p.is_file())
        folder = cls.scratch / "executables with spaces 日本語"
        folder.mkdir()
        cls.executable = folder / name
        shutil.copy2(built, cls.executable)

    def run_cli(self, *arguments, fixture="page", stdin=None, env=None):
        command = [str(self.executable), *map(str, arguments)]
        if fixture:
            command += ["--backend", "fake", "--fixture", str(FIXTURES / (fixture + ".json"))]
        return subprocess.run(command, input=stdin, capture_output=True, timeout=30, env={**os.environ, **(env or {})})

    def run_request(self, body, fixture="page", *extra):
        result = self.run_cli("--request", "-", *extra, fixture=fixture, stdin=json.dumps(body).encode())
        self.assertEqual(result.stderr, b"")
        return result.returncode, json.loads(result.stdout)

    def test_version(self):
        result = self.run_cli("--version", fixture=None)
        self.assertEqual((result.returncode, result.stdout, result.stderr), (0, b'{"protocol":1,"version":"21.0.0"}\n', b""))

    def test_capabilities_and_help(self):
        value = json.loads(self.run_cli("--capabilities", fixture=None).stdout)
        self.assertEqual(value["tasks"], ["ocr", "layout", "block"])
        self.assertIn(b"--inference-url", self.run_cli("--help", fixture=None).stdout)

    def test_document_schema(self):
        status, envelope = self.run_request(request())
        self.assertEqual((status, envelope["ok"], envelope["id"]), (0, True, "t"))
        document = envelope["value"]
        self.assertEqual((document["schema"], document["schema_version"], document["page_count"]), ("surya.document", "1.0", 1))
        self.assertEqual(document["text"], TEXT)
        page = document["pages"][0]
        self.assertEqual((page["page"], page["width"], page["height"], page["rotation"], page["blank"]), (1, 840, 600, 0, False))
        block = page["blocks"][2]
        self.assertEqual((block["id"], block["label"], block["raw_label"], block["reading_order"]), (2, "Table", "Table", 2))
        self.assertEqual(block["bbox"], [58.8, 197.4, 651.0, 378.6])
        self.assertEqual(len(block["polygon"]), 4)
        self.assertEqual(block["confidence"], 0.97)

    def test_formats_and_output(self):
        for name, expected in (("text", TEXT), ("markdown", "| Paper | 12 |"), ("html", "<th>Item</th>")):
            result = self.run_cli("--input", PAGE, "--format", name)
            self.assertEqual(result.returncode, 0)
            self.assertIn(expected, result.stdout.decode())
        target = self.scratch / "結果.json"
        for expected, extra in ((0, []), (2, []), (0, ["--overwrite"])):
            result = self.run_cli("--input", PAGE, "--output", target, *extra)
            self.assertEqual(result.returncode, expected, result.stderr)
        self.assertEqual(json.loads(target.read_text(encoding="utf-8"))["text"], TEXT)
        self.assertEqual([p.name for p in self.scratch.glob("*.partial")], [])

    def test_standard_input(self):
        result = self.run_cli("--input", "-", "--format", "text", stdin=PAGE.read_bytes())
        self.assertEqual(result.stdout.decode(), TEXT)

    def test_fallback_is_reported(self):
        page = self.run_request(request(), "truncated")[1]["value"]["pages"][0]
        self.assertTrue(page["fallback"])
        self.assertEqual(page["blocks"][0]["text"], "Recovered")

    def test_exit_codes(self):
        broken = self.scratch / "broken.png"
        broken.write_bytes(PAGE.read_bytes()[:500])
        note = self.scratch / "note.txt"
        note.write_text("hello")
        for body, fixture, status, code in (
                (request(bogus=1), "page", 2, "invalid_request"),
                (request(source={"path": "/no/such"}), "page", 3, "source_not_found"),
                (request(source={"path": str(broken)}), "page", 3, "source_unreadable"),
                (request(source={"path": str(note)}), "page", 3, "unsupported_input"),
                (request(task="block", source={"path": str(PAGE)}), "slow", 5, "inference_failed"),
                (request(), "failing", 6, "backend_unavailable"),
                (request(options={"timeout_ms": 100}), "slow", 7, "timeout")):
            with self.subTest(code=code):
                actual, envelope = self.run_request(body, fixture)
                self.assertEqual((actual, envelope["ok"], envelope["error"]["code"], envelope["id"]), (status, False, code, "t"))
        missing = self.run_cli("--request", "-", "--models-dir", self.scratch / "none", fixture=None, stdin=json.dumps(request()).encode())
        self.assertEqual((missing.returncode, json.loads(missing.stdout)["error"]["code"]), (4, "model_missing"))
        self.assertEqual(self.run_cli("--input", PAGE, "--max-input-bytes", 10).returncode, 3)

    @unittest.skipUnless(os.name == "posix", "signals")
    def test_interrupt_is_cancellation(self):
        process = subprocess.Popen([str(self.executable), "--request", "-", "--backend", "fake", "--fixture", str(FIXTURES / "slow.json")],
                                   stdin=subprocess.PIPE, stdout=subprocess.PIPE)
        process.stdin.write(json.dumps(request()).encode())
        process.stdin.close()
        time.sleep(0.8)
        process.send_signal(signal.SIGTERM)
        output = process.stdout.read()
        self.assertEqual(process.wait(5), 8)
        process.stdout.close()
        self.assertEqual(json.loads(output)["error"]["code"], "cancelled")

    def test_stdio_server(self):
        lines = [request(id="a"), {"protocol": 1, "id": "c", "op": "capabilities"}, {"nope": 1}, request(id="b", task="layout")]
        result = self.run_cli("--serve", "--stdio", stdin=("\n".join(map(json.dumps, lines)) + "\nnot json\n").encode())
        self.assertEqual((result.returncode, result.stderr), (0, b""))
        replies = [json.loads(line) for line in result.stdout.splitlines()]
        self.assertEqual(len(replies), 5)
        by_id = {r["id"]: r for r in replies if r["id"]}
        self.assertEqual(by_id["a"]["value"]["text"], TEXT)
        self.assertEqual(by_id["b"]["value"]["pages"][0]["blocks"][1]["count"], 40)
        self.assertEqual(sum(not r["ok"] for r in replies), 2)

    def test_stdio_queue_and_cancel(self):
        lines = [request(id=str(i)) for i in range(4)] + [{"protocol": 1, "id": "x", "op": "cancel", "target": str(i)} for i in (1, 0)]
        result = self.run_cli("--serve", "--stdio", "--queue-size", 2, fixture="slow", stdin="\n".join(map(json.dumps, lines)).encode())
        codes = {r["id"]: r["error"]["code"] for r in map(json.loads, result.stdout.splitlines()) if not r["ok"]}
        self.assertEqual(codes, {"0": "cancelled", "1": "cancelled", "2": "busy", "3": "busy"})

    def test_http_server(self):
        env = {**os.environ, "SURYA_TEST_TOKEN": "secret"}
        process = subprocess.Popen([str(self.executable), "--serve", "--http", "127.0.0.1:0", "--token-env", "SURYA_TEST_TOKEN", "--exit-on-stdin-eof",
                                    "--backend", "fake", "--fixture", str(FIXTURES / "page.json")], stdin=subprocess.PIPE, stdout=subprocess.PIPE, env=env)
        try:
            port = json.loads(process.stdout.readline())["port"]

            def call(method, path, body=None, token="secret"):
                connection = http.client.HTTPConnection("127.0.0.1", port, timeout=20)
                connection.request(method, path, json.dumps(body) if body is not None else None,
                                   {"Authorization": "Bearer " + token, "Content-Type": "application/json"})
                response = connection.getresponse()
                result = response.status, json.loads(response.read())
                connection.close()
                return result

            self.assertEqual(call("GET", "/health")[1]["value"]["status"], "ready")
            self.assertEqual(call("GET", "/health", token="wrong")[0], 401)
            self.assertEqual(call("POST", "/v1/request", request())[1]["value"]["text"], TEXT)
            status, accepted = call("POST", "/v1/jobs", request())
            self.assertEqual(status, 202)
            job = call("GET", "/v1/jobs/" + accepted["value"]["job"] + "?wait_ms=5000")[1]["value"]
            self.assertEqual((job["status"], job["response"]["id"]), ("succeeded", "t"))
        finally:
            process.stdin.close()  # the owner went away
        self.assertEqual(process.wait(10), 0)
        process.stdout.close()

    def test_secrets_on_standard_input(self):
        body = json.dumps(request()).encode()
        result = self.run_cli("--request", "-", "--secrets-stdin", stdin=b'{"api_key":"k"}\n' + body)
        self.assertEqual((result.returncode, json.loads(result.stdout)["id"]), (0, "t"))
        for line in (b"nope", b'{"other":"x"}', b'{"token":1}', b""):
            self.assertEqual(self.run_cli("--request", "-", "--secrets-stdin", stdin=line + b"\n" + body).returncode, 2)
        self.assertEqual(self.run_cli("--input", PAGE, "--secrets-stdin", stdin=b"{}\n").returncode, 2)
        remote = subprocess.run([str(self.executable), "--request", "-", "--secrets-stdin", "--backend", "http", "--inference-url", "http://example.invalid"],
                                input=b'{"api_key":"k"}\n' + body, capture_output=True, timeout=10)
        self.assertEqual((remote.returncode, json.loads(remote.stdout)["error"]["code"]), (2, "invalid_options"))
        self.assertNotIn(b'"k"', remote.stdout + remote.stderr)

    def test_http_shutdown_with_open_standard_input(self):
        process = subprocess.Popen([str(self.executable), "--serve", "--http", "127.0.0.1:0", "--secrets-stdin", "--exit-on-stdin-eof",
                                    "--backend", "fake", "--fixture", str(FIXTURES / "page.json")],
                                   stdin=subprocess.PIPE, stdout=subprocess.PIPE)
        process.stdin.write(b'{"token":"secret"}\n')
        process.stdin.flush()
        connection = http.client.HTTPConnection("127.0.0.1", json.loads(process.stdout.readline())["port"], timeout=5)
        connection.request("POST", "/v1/shutdown", '{"grace_ms":30000}', {"Authorization": "Bearer secret", "Content-Type": "application/json"})
        self.assertEqual(connection.getresponse().status, 202)
        try:
            self.assertEqual(process.wait(5), 0)
        finally:
            process.kill()
            process.stdin.close()
            process.stdout.close()
            connection.close()

    @unittest.skipUnless(os.name == "posix", "raw byte arguments require POSIX")
    def test_malformed_utf8(self):
        for value in (b"\x80", b"\xc0\xaf", b"\xed\xa0\x80", b"valid\xfe"):
            result = subprocess.run([os.fsencode(self.executable), b"--input", value], capture_output=True, timeout=10)
            self.assertEqual((result.returncode, result.stdout), (2, b""))
            json.loads(result.stderr)


if __name__ == "__main__":
    unittest.main()
