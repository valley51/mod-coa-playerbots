#!/usr/bin/env python3
"""Run a privacy-safe Ollama smoke test using synthetic text only.

The script checks /api/tags and sends one fixed, non-player prompt to
/api/generate. It refuses non-loopback hosts and disables proxy discovery.
"""
from __future__ import annotations

import argparse
import json
import sys
import time
from urllib.error import HTTPError, URLError
from urllib.parse import urlsplit, urlunsplit
from urllib.request import HTTPRedirectHandler, ProxyHandler, Request, build_opener


SYNTHETIC_PROMPT = "Reply with exactly this token and nothing else: COA_LOCAL_MODEL_OK"
MAX_RESPONSE_BYTES = 16384


class NoRedirectHandler(HTTPRedirectHandler):
    def redirect_request(self, req, fp, code, msg, headers, newurl):
        return None


def validate_endpoint(endpoint: str) -> tuple[str, str]:
    parsed = urlsplit(endpoint)
    if parsed.scheme != "http" or parsed.hostname not in {"127.0.0.1", "localhost"}:
        raise ValueError("endpoint must use http://127.0.0.1 or http://localhost")
    if parsed.username or parsed.password or parsed.query or parsed.fragment:
        raise ValueError("endpoint must not contain credentials, query, or fragment")
    if not parsed.port or parsed.port < 1 or parsed.port > 65535:
        raise ValueError("endpoint must include a valid explicit port")
    if parsed.path.rstrip("/") != "/api/generate":
        raise ValueError("endpoint path must be /api/generate")
    tags_url = urlunsplit((parsed.scheme, parsed.netloc, "/api/tags", "", ""))
    return endpoint, tags_url


def read_json(opener, url: str, payload: dict | None, timeout: float) -> dict:
    data = None if payload is None else json.dumps(payload, ensure_ascii=False).encode("utf-8")
    request = Request(
        url,
        data=data,
        headers={"Accept": "application/json", **({"Content-Type": "application/json"} if data else {})},
        method="GET" if data is None else "POST",
    )
    with opener.open(request, timeout=timeout) as response:
        status = response.status
        body = response.read(MAX_RESPONSE_BYTES + 1)
    if status < 200 or status >= 300:
        raise RuntimeError(f"HTTP status {status}")
    if len(body) > MAX_RESPONSE_BYTES:
        raise RuntimeError("response exceeded 16 KiB safety limit")
    try:
        parsed = json.loads(body.decode("utf-8"))
    except (UnicodeDecodeError, json.JSONDecodeError) as exc:
        raise RuntimeError(f"invalid JSON response: {exc}") from exc
    if not isinstance(parsed, dict):
        raise RuntimeError("Ollama response must be a JSON object")
    return parsed


def run_smoke_test(endpoint: str, model: str, timeout: float = 8.0) -> dict:
    generate_url, tags_url = validate_endpoint(endpoint)
    if not model or len(model) > 128:
        raise ValueError("model tag must contain 1..128 characters")
    if timeout <= 0 or timeout > 60:
        raise ValueError("timeout must be between 0 and 60 seconds")

    # Do not inherit HTTP(S)_PROXY settings: this is a local-only diagnostic.
    opener = build_opener(ProxyHandler({}), NoRedirectHandler())
    tags = read_json(opener, tags_url, None, timeout)
    models = tags.get("models")
    if not isinstance(models, list):
        raise RuntimeError("Ollama /api/tags response has no models array")
    installed = [
        item.get("name") for item in models
        if isinstance(item, dict) and isinstance(item.get("name"), str)
    ]
    if model not in installed:
        raise RuntimeError(
            f"model '{model}' is not installed; available tags: {', '.join(installed) or '(none)'}"
        )

    started = time.perf_counter()
    result = read_json(opener, generate_url, {
        "model": model,
        "prompt": SYNTHETIC_PROMPT,
        "stream": False,
        "options": {"num_predict": 32},
    }, timeout)
    elapsed_ms = round((time.perf_counter() - started) * 1000)
    text = result.get("response")
    if not isinstance(text, str) or not text.strip():
        raise RuntimeError("Ollama returned an empty response field")
    if "COA_LOCAL_MODEL_OK" not in text:
        raise RuntimeError(f"model responded but did not echo the smoke-test token: {text[:160]}")
    return {"model": model, "latency_ms": elapsed_ms, "response": text.strip()[:160]}


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--endpoint", default="http://127.0.0.1:11434/api/generate")
    parser.add_argument("--model", default="llama3.2:3b")
    parser.add_argument("--timeout", type=float, default=8.0)
    args = parser.parse_args()
    try:
        result = run_smoke_test(args.endpoint, args.model, args.timeout)
    except (ValueError, RuntimeError, HTTPError, URLError, TimeoutError, OSError) as exc:
        print(f"OLLAMA_SMOKE_TEST=FAIL: {exc}", file=sys.stderr)
        return 1
    print("OLLAMA_SMOKE_TEST=PASS")
    print(f"model={result['model']}")
    print(f"latency_ms={result['latency_ms']}")
    print(f"response={result['response']}")
    print("privacy=synthetic_prompt_only")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
