#!/usr/bin/env bash
# Downloads the sentence-transformers/all-MiniLM-L6-v2 ONNX model (Apache-2.0)
# from Hugging Face at a pinned revision and verifies its SHA-256.
# Usage: scripts/download_model.sh [target_dir]   (default: models/ next to this script)
set -euo pipefail

REPO="sentence-transformers/all-MiniLM-L6-v2"
REVISION="1110a243fdf4706b3f48f1d95db1a4f5529b4d41"
MODEL_SHA256="6fd5d72fe4589f189f8ebc006442dbb529bb7ce38f8082112682524616046452"
VOCAB_SHA256="07eced375cec144d27c900241f3e339478dec958f92fddbc551f295c992038a3"

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
TARGET_DIR="${1:-${SCRIPT_DIR}/../models}"
mkdir -p "${TARGET_DIR}"

sha256() {
  if command -v sha256sum >/dev/null 2>&1; then sha256sum "$1" | awk '{print $1}';
  else shasum -a 256 "$1" | awk '{print $1}'; fi
}

fetch() { # url dest expected_sha
  local url="$1" dest="$2" expected="$3"
  if [[ -f "${dest}" && "$(sha256 "${dest}")" == "${expected}" ]]; then
    echo "OK (cached) ${dest}"; return 0
  fi
  echo "Downloading ${url}"
  curl -fL --retry 3 -o "${dest}.part" "${url}"
  local got; got="$(sha256 "${dest}.part")"
  if [[ "${got}" != "${expected}" ]]; then
    echo "SHA-256 mismatch for ${dest}: expected ${expected}, got ${got}" >&2
    rm -f "${dest}.part"; exit 1
  fi
  mv "${dest}.part" "${dest}"
  echo "OK ${dest}"
}

BASE="https://huggingface.co/${REPO}/resolve/${REVISION}"
fetch "${BASE}/onnx/model.onnx" "${TARGET_DIR}/model.onnx" "${MODEL_SHA256}"
fetch "${BASE}/vocab.txt" "${TARGET_DIR}/vocab.txt" "${VOCAB_SHA256}"
