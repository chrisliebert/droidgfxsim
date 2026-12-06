#!/usr/bin/env bash
set -euo pipefail

# Script directory and repository root resolution
SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "${SCRIPT_DIR}/.." && pwd)"

# Base name for the generated artifacts. CI sets WASM_BASENAME=droidgfxsim-<commit> so every deploy has unique
# file names (see web/CMakeLists.txt); local builds keep the plain "droidgfxsim" name.
WASM_BASENAME="${WASM_BASENAME:-droidgfxsim}"

BUILD_DIR="${REPO_ROOT}/build-wasm"
DIST_DIR="${REPO_ROOT}/dist"

echo "=== DroidGfxSim WebAssembly Build Pipeline ==="
echo "Repo Root:  ${REPO_ROOT}"
echo "Build Dir:  ${BUILD_DIR}"
echo "Dist Dir:   ${DIST_DIR}"
echo "Base name:  ${WASM_BASENAME}"

# Check Emscripten environment
if ! command -v emcmake &> /dev/null; then
    echo "ERROR: 'emcmake' not found in PATH."
    echo "Please activate Emscripten SDK first:"
    echo "  source /path/to/emsdk/emsdk_env.sh"
    exit 1
fi

echo "--- Configuring WebAssembly CMake target ---"
emcmake cmake -S "${REPO_ROOT}/web" -B "${BUILD_DIR}" \
    -DCMAKE_BUILD_TYPE=Release \
    -DWASM_BASENAME="${WASM_BASENAME}"

echo "--- Building WebAssembly artifacts ---"
PARALLEL_JOBS=$(nproc 2>/dev/null || sysctl -n hw.ncpu 2>/dev/null || echo 4)
cmake --build "${BUILD_DIR}" --config Release -j"${PARALLEL_JOBS}"

echo "--- Staging web deployment in ${DIST_DIR} ---"
mkdir -p "${DIST_DIR}"

# Copy generated files to dist/
cp -f "${BUILD_DIR}/${WASM_BASENAME}.html" "${DIST_DIR}/index.html"
cp -f "${BUILD_DIR}/${WASM_BASENAME}.js" "${DIST_DIR}/"
cp -f "${BUILD_DIR}/${WASM_BASENAME}.wasm" "${DIST_DIR}/"

if [ -f "${BUILD_DIR}/${WASM_BASENAME}.data" ]; then
    cp -f "${BUILD_DIR}/${WASM_BASENAME}.data" "${DIST_DIR}/"
fi

# The page fetches this (uncached) on load and reloads once if a newer build has been deployed since the
# browser cached index.html.
printf '{"script":"%s.js"}\n' "${WASM_BASENAME}" > "${DIST_DIR}/version.json"

echo "=== Build Complete! ==="
echo "Web assets successfully staged in: ${DIST_DIR}"
echo "To test locally, run:"
echo "  python3 -m http.server 8080 --directory \"${DIST_DIR}\""
echo "and navigate to http://localhost:8080"
