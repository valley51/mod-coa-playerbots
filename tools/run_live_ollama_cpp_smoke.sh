#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "${SCRIPT_DIR}/.." && pwd)"
CXX="${CXX:-clang++}"
ENDPOINT="${1:-http://127.0.0.1:11434/api/generate}"
MODEL="${2:-llama3.2:3b}"
TIMEOUT_MS="${3:-10000}"

if ! command -v "${CXX}" >/dev/null 2>&1; then
  echo "ERROR: ${CXX} not found. Install Xcode Command Line Tools." >&2
  exit 2
fi

BUILD_DIR="$(mktemp -d)"
trap 'rm -rf "${BUILD_DIR}"' EXIT

"${CXX}" -std=c++20 -O2 -Wall -Wextra -Werror -pthread \
  -I "${REPO_ROOT}/module/src" \
  "${REPO_ROOT}/module/tests/humanlike_local_model_runtime_live_smoke.cpp" \
  -o "${BUILD_DIR}/humanlike_local_model_runtime_live_smoke"

"${BUILD_DIR}/humanlike_local_model_runtime_live_smoke" \
  "${ENDPOINT}" "${MODEL}" "${TIMEOUT_MS}"
