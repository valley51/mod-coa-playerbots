from __future__ import annotations

import json
from pathlib import Path
import sys
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))

from tools.smoke_test_ollama import NoRedirectHandler, run_smoke_test, validate_endpoint


class FakeResponse:
    def __init__(self, payload):
        self.status = 200
        self._payload = json.dumps(payload).encode("utf-8")

    def __enter__(self):
        return self

    def __exit__(self, *_args):
        return False

    def read(self, limit=-1):
        return self._payload[:limit]


class FakeOpener:
    def __init__(self, responses):
        self.responses = list(responses)
        self.requests = []

    def open(self, request, timeout):
        self.requests.append((request, timeout))
        return FakeResponse(self.responses.pop(0))


class OllamaSmokeTests(unittest.TestCase):
    def test_endpoint_must_be_explicit_loopback_generate_url(self):
        endpoint, tags = validate_endpoint("http://127.0.0.1:11434/api/generate")
        self.assertEqual(endpoint, "http://127.0.0.1:11434/api/generate")
        self.assertEqual(tags, "http://127.0.0.1:11434/api/tags")
        for invalid in (
            "https://127.0.0.1:11434/api/generate",
            "http://example.com:11434/api/generate",
            "http://127.0.0.1/api/generate",
            "http://127.0.0.1:11434/api/generate?x=1",
            "http://user:pass@127.0.0.1:11434/api/generate",
            "http://127.0.0.1:11434/api/chat",
        ):
            with self.subTest(endpoint=invalid):
                with self.assertRaises(ValueError):
                    validate_endpoint(invalid)

    def test_redirect_handler_refuses_all_redirects(self):
        handler = NoRedirectHandler()
        self.assertIsNone(handler.redirect_request(None, None, 302, "Found", {}, "http://example.com/"))

    def test_smoke_test_uses_only_synthetic_prompt_and_checks_installed_model(self):
        opener = FakeOpener([
            {"models": [{"name": "llama3.2:3b"}]},
            {"response": "COA_LOCAL_MODEL_OK"},
        ])
        with patch("tools.smoke_test_ollama.build_opener", return_value=opener) as build:
            result = run_smoke_test("http://localhost:11434/api/generate", "llama3.2:3b")
        build.assert_called_once()
        self.assertEqual(result["model"], "llama3.2:3b")
        self.assertEqual(len(opener.requests), 2)
        request_body = json.loads(opener.requests[1][0].data.decode("utf-8"))
        self.assertEqual(request_body["prompt"],
                         "Reply with exactly this token and nothing else: COA_LOCAL_MODEL_OK")
        self.assertNotIn("player", request_body["prompt"].lower())
        self.assertFalse(request_body["stream"])

    def test_smoke_test_rejects_missing_model_before_generation(self):
        opener = FakeOpener([{"models": [{"name": "other:latest"}]}])
        with patch("tools.smoke_test_ollama.build_opener", return_value=opener):
            with self.assertRaisesRegex(RuntimeError, "not installed"):
                run_smoke_test("http://127.0.0.1:11434/api/generate", "llama3.2:3b")
        self.assertEqual(len(opener.requests), 1)

    def test_smoke_test_rejects_wrong_model_response(self):
        opener = FakeOpener([
            {"models": [{"name": "qwen2.5:3b"}]},
            {"response": "hello there"},
        ])
        with patch("tools.smoke_test_ollama.build_opener", return_value=opener):
            with self.assertRaisesRegex(RuntimeError, "did not echo"):
                run_smoke_test("http://127.0.0.1:11434/api/generate", "qwen2.5:3b")


if __name__ == "__main__":
    unittest.main()
