#!/usr/bin/env bash
set -euo pipefail

# Validate the Windows MinGW build inside a container (no local MinGW required).
# Default: cross-compile/link norad-at-home.exe with mingw-w64. Optional: Wine smoke test.

usage() {
  cat <<'USAGE'
Usage: tools/validate-mingw-container.sh [--wine] [--tests] [--image IMAGE] [--jobs N]

Options:
  --wine      Also run a minimal Wine smoke test (best-effort; GUI app)
  --tests     Build test targets (NORAD_BUILD_TESTS=ON)
  --image     Container image (default: docker.io/library/fedora:41)
  --jobs      Parallel build jobs (default: 4)
  -h, --help  Show this help

Environment:
  CONTAINER_ENGINE  podman or docker (auto-detected)
USAGE
}

WINE=0
TESTS=0
IMAGE="docker.io/library/fedora:41"
JOBS=4
while [[ $# -gt 0 ]]; do
  case "$1" in
    --wine) WINE=1; shift ;;
    --tests) TESTS=1; shift ;;
    --image) IMAGE="$2"; shift 2 ;;
    --jobs) JOBS="$2"; shift 2 ;;
    -h|--help) usage; exit 0 ;;
    *) echo "Unknown arg: $1" >&2; usage; exit 2 ;;
  esac
done

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
ENGINE="${CONTAINER_ENGINE:-}"
if [[ -z "$ENGINE" ]]; then
  if command -v podman >/dev/null 2>&1; then ENGINE=podman;
  elif command -v docker >/dev/null 2>&1; then ENGINE=docker;
  else echo "podman or docker required" >&2; exit 1; fi
fi

echo "== norad-at-home MinGW container validation =="
echo "engine: $ENGINE"
echo "image:  $IMAGE"
echo "source: $ROOT"
echo

# Build inside /tmp; mount source read-only.
"$ENGINE" run --rm \
  -v "$ROOT:/src:ro" \
  -e WINE="$WINE" -e TESTS="$TESTS" -e JOBS="$JOBS" \
  "$IMAGE" \
  bash -lc '
set -euo pipefail
dnf -y install mingw64-gcc mingw64-gcc-c++ mingw64-winpthreads-static cmake make file >/tmp/dnf.log
tail -n 2 /tmp/dnf.log
if [[ "$WINE" == "1" ]]; then
  dnf -y install wine-core >/tmp/dnf-wine.log
  tail -n 2 /tmp/dnf-wine.log
fi

cmake_args=(
  -S /src -B /tmp/build -G "Unix Makefiles"
  -DCMAKE_SYSTEM_NAME=Windows
  -DCMAKE_C_COMPILER=x86_64-w64-mingw32-gcc
  -DCMAKE_CXX_COMPILER=x86_64-w64-mingw32-g++
  -DCMAKE_RC_COMPILER=x86_64-w64-mingw32-windres
  -DCMAKE_BUILD_TYPE=Release
)
if [[ "$TESTS" == "1" ]]; then
  cmake_args+=(-DNORAD_BUILD_TESTS=ON)
fi

cmake "${cmake_args[@]}"
cmake --build /tmp/build --parallel "$JOBS"

echo
echo "== built artifact =="
ls -lh /tmp/build/norad-at-home.exe
file /tmp/build/norad-at-home.exe

if [[ "$WINE" == "1" ]]; then
  echo
  echo "== wine smoke (best-effort) =="
  # No running instance: --quit returns 0.
  wine /tmp/build/norad-at-home.exe --quit || true
fi

echo
echo "OK: MinGW Windows build validated"
'
