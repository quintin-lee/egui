#!/usr/bin/env bash
#
# scripts/release.sh - Build, verify, package, and tag an eGUI release.
#
# Usage:
#   ./scripts/release.sh <version> [--dry-run] [--skip-san] [--push]
#
# Examples:
#   ./scripts/release.sh v0.1.0 --dry-run
#   ./scripts/release.sh 0.1.0 --push
#
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT_DIR"

usage() {
    cat <<'EOF'
Usage: ./scripts/release.sh <version> [options]

Arguments:
  <version>     SemVer release version (e.g. v0.1.0 or 0.1.0)

Options:
  --dry-run     Run checks and build dist/ artifacts without tagging or pushing
  --skip-san    Skip the ASan + UBSan verification build
  --push        Push HEAD and the new tag to origin after tagging
  -h, --help    Show this help message
EOF
}

if [[ $# -lt 1 ]]; then
    usage
    exit 1
fi

RAW_VER=""
DRY_RUN=0
SKIP_SAN=0
DO_PUSH=0

for arg in "$@"; do
    case "$arg" in
        -h|--help)
            usage
            exit 0
            ;;
        --dry-run)
            DRY_RUN=1
            ;;
        --skip-san)
            SKIP_SAN=1
            ;;
        --push)
            DO_PUSH=1
            ;;
        -*)
            echo "error: unknown option '$arg'" >&2
            usage
            exit 1
            ;;
        *)
            if [[ -n "$RAW_VER" ]]; then
                echo "error: unexpected argument '$arg'" >&2
                usage
                exit 1
            fi
            RAW_VER="$arg"
            ;;
    esac
done

if [[ ! "$RAW_VER" =~ ^v?([0-9]+\.[0-9]+\.[0-9]+(-[0-9A-Za-z.-]+)?)$ ]]; then
    echo "error: invalid SemVer '$RAW_VER' (expected e.g. v0.1.0 or 0.1.0)" >&2
    exit 1
fi

VERSION="${BASH_REMATCH[1]}"
TAG="v${VERSION}"
ARCH="$(uname -m)"
OS="$(uname -s | tr '[:upper:]' '[:lower:]')"
JOBS="$(command -v nproc >/dev/null 2>&1 && nproc || echo 4)"

REL_BUILD="${ROOT_DIR}/build_release"
SAN_BUILD="${ROOT_DIR}/build_release_san"
DIST_DIR="${ROOT_DIR}/dist"
STAGE_DIR="${DIST_DIR}/egui-${VERSION}-${OS}-${ARCH}"

cleanup() {
    rm -rf "$REL_BUILD" "$SAN_BUILD" "$STAGE_DIR"
}
trap cleanup EXIT

echo "==> Preparing release ${TAG} (${OS}/${ARCH})"

if [[ "$DRY_RUN" -eq 0 ]] && [[ -n "$(git status --porcelain)" ]]; then
    echo "error: working tree is dirty; commit or stash changes first (or use --dry-run)" >&2
    exit 1
fi

if git rev-parse -q --verify "refs/tags/${TAG}" >/dev/null 2>&1; then
    echo "error: git tag '${TAG}' already exists" >&2
    exit 1
fi

# 0. Verify release version matches include/egui/egui_version.h
HDR_VER="$(sed -n 's/^#define[[:space:]]\{1,\}EGUI_VERSION_STR[[:space:]]\{1,\}"\([^"]*\)".*/\1/p' include/egui/egui_version.h | head -n1)"
if [[ -z "$HDR_VER" || "$HDR_VER" != "$VERSION" ]]; then
    echo "error: version mismatch (arg=$VERSION, egui_version.h=${HDR_VER:-missing})" >&2
    exit 1
fi

# 1. ABI audit & C++ public header compatibility checks
echo "==> Running ABI header audit (scripts/check_abi.py)"
python3 scripts/check_abi.py --check-headers
if command -v g++ >/dev/null 2>&1; then
    echo "==> Checking C++ header compatibility (egui.h & C++20 egui.hpp)"
    g++ -x c++ -fsyntax-only -Iinclude include/egui/egui.h
    g++ -std=c++20 -x c++ -fsyntax-only -Iinclude include/egui/egui.hpp
fi

# 2. Release build & test suite
echo "==> Building Release configuration and running CTest"
rm -rf "$REL_BUILD"
cmake -S "$ROOT_DIR" -B "$REL_BUILD" \
    -DCMAKE_BUILD_TYPE=Release \
    -DEGUI_ENABLE_SANITIZERS=OFF
cmake --build "$REL_BUILD" -j"$JOBS"
ctest --test-dir "$REL_BUILD" --output-on-failure

# 3. Optional ASan + UBSan verification
if [[ "$SKIP_SAN" -eq 0 ]]; then
    echo "==> Building ASan + UBSan configuration and running CTest"
    rm -rf "$SAN_BUILD"
    cmake -S "$ROOT_DIR" -B "$SAN_BUILD" \
        -DCMAKE_BUILD_TYPE=RelWithDebInfo \
        -DEGUI_ENABLE_SANITIZERS=ON
    cmake --build "$SAN_BUILD" -j"$JOBS"
    SAN_ENV=(ASAN_OPTIONS="${ASAN_OPTIONS:-detect_leaks=0}" LSAN_OPTIONS="${LSAN_OPTIONS:-exitcode=0}")
    SAN_CC="${CC:-gcc}"
    if [[ "$OS" == "linux" && -z "${LD_PRELOAD:-}" ]] && command -v "$SAN_CC" >/dev/null 2>&1; then
        ASAN_SO="$("$SAN_CC" -print-file-name=libasan.so 2>/dev/null || true)"
        if [[ -n "$ASAN_SO" && "$ASAN_SO" != "libasan.so" && -f "$ASAN_SO" ]]; then
            SAN_ENV+=(LD_PRELOAD="$ASAN_SO")
        fi
    fi
    env "${SAN_ENV[@]}" ctest --test-dir "$SAN_BUILD" --output-on-failure
fi

# 4. Package source & binary artifacts
echo "==> Packaging release artifacts in dist/"
mkdir -p "$DIST_DIR"
rm -rf "$STAGE_DIR"
mkdir -p "${STAGE_DIR}/include" "${STAGE_DIR}/lib" "${STAGE_DIR}/bin"

cp -R "${ROOT_DIR}/include/." "${STAGE_DIR}/include/"
if [[ -d "${ROOT_DIR}/port" ]]; then
    while IFS= read -r hdr; do
        rel="${hdr#${ROOT_DIR}/}"
        mkdir -p "${STAGE_DIR}/$(dirname "$rel")"
        cp "$hdr" "${STAGE_DIR}/${rel}"
    done < <(find "${ROOT_DIR}/port" -name '*.h' -type f)
fi
for lib in libegui_core.a libegui_desktop.a libegui_port_desktop.a libegui_port_sim.a; do
    if [[ -f "${REL_BUILD}/${lib}" ]]; then
        cp "${REL_BUILD}/${lib}" "${STAGE_DIR}/lib/"
    fi
done
for exe in egui_agent egui_pc_demo egui_sim; do
    if [[ -f "${REL_BUILD}/${exe}" ]]; then
        cp "${REL_BUILD}/${exe}" "${STAGE_DIR}/bin/"
    fi
done
for doc in README.md LICENSE SECURITY.md; do
    if [[ -f "${ROOT_DIR}/${doc}" ]]; then
        cp "${ROOT_DIR}/${doc}" "${STAGE_DIR}/"
    fi
done

SRC_TAR="egui-${VERSION}-src.tar.gz"
BIN_TAR="egui-${VERSION}-${OS}-${ARCH}.tar.gz"
NOTES_FILE="RELEASE_NOTES_${VERSION}.md"

git archive --format=tar.gz --prefix="egui-${VERSION}/" -o "${DIST_DIR}/${SRC_TAR}" HEAD
tar -C "$DIST_DIR" -czf "${DIST_DIR}/${BIN_TAR}" "egui-${VERSION}-${OS}-${ARCH}"

(
    cd "$DIST_DIR"
    if command -v sha256sum >/dev/null 2>&1; then
        sha256sum "$SRC_TAR" "$BIN_TAR" > "egui-${VERSION}.sha256"
    elif command -v shasum >/dev/null 2>&1; then
        shasum -a 256 "$SRC_TAR" "$BIN_TAR" > "egui-${VERSION}.sha256"
    else
        echo "error: neither sha256sum nor shasum found" >&2
        exit 1
    fi
)

# 5. Generate release notes from git history
PREV_TAG="$(git describe --tags --abbrev=0 2>/dev/null || true)"
{
    echo "# eGUI ${TAG}"
    echo ""
    if [[ -n "$PREV_TAG" ]]; then
        echo "## Changes since ${PREV_TAG}"
        echo ""
        git log "${PREV_TAG}..HEAD" --pretty=format:"- %s (%h)"
    else
        echo "## Highlights"
        echo ""
        git log -n 20 --pretty=format:"- %s (%h)"
    fi
    echo ""
} > "${DIST_DIR}/${NOTES_FILE}"

echo "==> Artifacts written:"
ls -lh "${DIST_DIR}/${SRC_TAR}" "${DIST_DIR}/${BIN_TAR}" "${DIST_DIR}/egui-${VERSION}.sha256" "${DIST_DIR}/${NOTES_FILE}"

if [[ "$DRY_RUN" -eq 1 ]]; then
    echo "==> Dry run complete (no git tag created)."
    exit 0
fi

# 6. Create annotated git tag (and optionally push)
echo "==> Creating annotated tag ${TAG}"
git tag -a "$TAG" -F "${DIST_DIR}/${NOTES_FILE}"

if [[ "$DO_PUSH" -eq 1 ]]; then
    echo "==> Pushing HEAD and ${TAG} to origin"
    git push origin HEAD "$TAG"
else
    echo "==> Tag ${TAG} created locally. Run 'git push origin HEAD ${TAG}' when ready."
fi
