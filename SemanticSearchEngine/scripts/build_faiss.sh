#!/usr/bin/env bash
# Builds and installs FAISS (CPU only, shared library) from a pinned, SHA-256
# verified source release. Used by the Docker image and CI on Linux, where the
# distribution does not package FAISS (Ubuntu 24.04 has no libfaiss-dev).
# Requires: cmake, a C++17 compiler with OpenMP, BLAS/LAPACK (libopenblas-dev).
# Usage: scripts/build_faiss.sh [install-prefix]   (default /usr/local)
set -euo pipefail

VERSION="1.14.3"
SHA256="7f3c4ed9aec3bd7524382862f5fcbd4d8984e2a8979ff3bdb2c0bcea5144149e"
PREFIX="${1:-/usr/local}"
WORK="$(mktemp -d)"
trap 'rm -rf "${WORK}"' EXIT

curl -fsSL --retry 3 -o "${WORK}/faiss.tar.gz" \
  "https://github.com/facebookresearch/faiss/archive/refs/tags/v${VERSION}.tar.gz"
echo "${SHA256}  ${WORK}/faiss.tar.gz" | sha256sum -c -
tar -xzf "${WORK}/faiss.tar.gz" -C "${WORK}"

cmake -S "${WORK}/faiss-${VERSION}" -B "${WORK}/build" \
  -DCMAKE_BUILD_TYPE=Release -DBUILD_SHARED_LIBS=ON -DBUILD_TESTING=OFF \
  -DFAISS_ENABLE_GPU=OFF -DFAISS_ENABLE_PYTHON=OFF -DFAISS_ENABLE_C_API=OFF \
  -DFAISS_OPT_LEVEL=generic
cmake --build "${WORK}/build" -j"$(nproc)" --target faiss
cmake --install "${WORK}/build" --prefix "${PREFIX}"
ldconfig 2>/dev/null || true
