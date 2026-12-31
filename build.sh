#!/usr/bin/env sh
# Cross-platform build, test, and release packaging script for Nura (POSIX sh)
set -eu

SCRIPT_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
ROOT_DIR="$SCRIPT_DIR"
COMPILER_DIR="$ROOT_DIR/compiler"
BUILD_DIR="$ROOT_DIR/build"
NURAC_BIN="$BUILD_DIR/nurac"
VERSION="0.1.0-alpha"

RELEASE_MODE=0
TEST_MODE=0
PACKAGE_MODE=0

print_help() {
    cat <<'EOF'
Nura Build Script (POSIX)

Usage:
  sh build.sh [--release] [--test] [--package] [--help]

Flags:
  (default)    Build build/nurac from all 10 compiler/*.c files (strict warnings as errors)
  --release    Build optimized build/nurac (-O2)
  --test       Run all test suites (frontend, compiler, stdlib, tooling) and repo-wide 'nurac fmt --check'
  --package    Build optimized build/nurac and create build/dist/nura-0.1.0-alpha-<os>-<arch>.tar.gz
  --help       Show this help message
EOF
}

while [ "$#" -gt 0 ]; do
    case "$1" in
        --release)
            RELEASE_MODE=1
            ;;
        --test)
            TEST_MODE=1
            ;;
        --package)
            PACKAGE_MODE=1
            ;;
        --help|-h)
            print_help
            exit 0
            ;;
        *)
            printf 'error: unknown option: %s\n' "$1" >&2
            print_help >&2
            exit 1
            ;;
    esac
    shift
done

for src_name in diag.c lexer.c parser.c ast_print.c loader.c sema.c codegen_c.c driver.c fmt.c main.c; do
    if [ ! -f "$COMPILER_DIR/$src_name" ]; then
        printf 'error: missing required compiler source: %s\n' "$COMPILER_DIR/$src_name" >&2
        exit 1
    fi
done

detect_compiler() {
    if [ -n "${CC:-}" ]; then
        if command -v "$CC" >/dev/null 2>&1 || [ -x "$CC" ]; then
            printf '%s\n' "$CC"
            return 0
        fi
        printf 'error: CC is set to "%s" but is not executable\n' "$CC" >&2
        exit 1
    fi

    for cand in clang gcc cc; do
        if command -v "$cand" >/dev/null 2>&1; then
            printf '%s\n' "$cand"
            return 0
        fi
    done

    printf 'error: no C99 compiler found (checked CC, clang, gcc, cc)\n' >&2
    exit 1
}

build_nurac() {
    opt_mode="$1"
    compiler=$(detect_compiler)
    mkdir -p "$BUILD_DIR"

    if [ "$opt_mode" -eq 1 ]; then
        printf '==> Building nurac (release) with %s\n' "$compiler"
        "$compiler" -std=c99 -Wall -Wextra -Werror -pedantic -Wvla -O2 \
            -o "$NURAC_BIN" \
            "$COMPILER_DIR/diag.c" \
            "$COMPILER_DIR/lexer.c" \
            "$COMPILER_DIR/parser.c" \
            "$COMPILER_DIR/ast_print.c" \
            "$COMPILER_DIR/loader.c" \
            "$COMPILER_DIR/sema.c" \
            "$COMPILER_DIR/codegen_c.c" \
            "$COMPILER_DIR/driver.c" \
            "$COMPILER_DIR/fmt.c" \
            "$COMPILER_DIR/main.c"
    else
        printf '==> Building nurac (debug) with %s\n' "$compiler"
        "$compiler" -std=c99 -Wall -Wextra -Werror -pedantic -Wvla \
            -o "$NURAC_BIN" \
            "$COMPILER_DIR/diag.c" \
            "$COMPILER_DIR/lexer.c" \
            "$COMPILER_DIR/parser.c" \
            "$COMPILER_DIR/ast_print.c" \
            "$COMPILER_DIR/loader.c" \
            "$COMPILER_DIR/sema.c" \
            "$COMPILER_DIR/codegen_c.c" \
            "$COMPILER_DIR/driver.c" \
            "$COMPILER_DIR/fmt.c" \
            "$COMPILER_DIR/main.c"
    fi

    if [ ! -f "$NURAC_BIN" ]; then
        printf 'error: expected binary was not produced: %s\n' "$NURAC_BIN" >&2
        exit 1
    fi
    printf '[OK] Built %s\n' "$NURAC_BIN"
}

run_repo_fmt_check() {
    printf '==> Running repo-wide nurac fmt --check\n'
    set --
    for dir_name in std examples tests/std benchmarks; do
        dir_path="$ROOT_DIR/$dir_name"
        if [ -d "$dir_path" ]; then
            for f in "$dir_path"/*.nura; do
                if [ -f "$f" ]; then
                    set -- "$@" "$f"
                fi
            done
        fi
    done

    if [ "$#" -eq 0 ]; then
        printf 'error: no .nura files found to format-check\n' >&2
        exit 1
    fi

    "$NURAC_BIN" fmt --check "$@"
    printf '[PASS] Repo-wide nurac fmt --check (%d files)\n' "$#"
}

detect_os_name() {
    raw_os=$(uname -s)
    case "$raw_os" in
        Linux) printf 'linux\n' ;;
        Darwin) printf 'macos\n' ;;
        FreeBSD) printf 'freebsd\n' ;;
        MINGW*|MSYS*|CYGWIN*) printf 'windows\n' ;;
        *) printf '%s\n' "$raw_os" | tr '[:upper:]' '[:lower:]' ;;
    esac
}

detect_arch_name() {
    raw_arch=$(uname -m)
    case "$raw_arch" in
        x86_64|amd64) printf 'x64\n' ;;
        aarch64|arm64) printf 'arm64\n' ;;
        *) printf '%s\n' "$raw_arch" ;;
    esac
}

package_release() {
    os_name=$(detect_os_name)
    arch_name=$(detect_arch_name)
    archive_base="nura-$VERSION-$os_name-$arch_name"
    dist_dir="$BUILD_DIR/dist"
    stage_root="$dist_dir/stage"
    stage_dir="$stage_root/$archive_base"
    tar_path="$dist_dir/$archive_base.tar.gz"

    printf '==> Packaging release archive: %s\n' "$tar_path"
    mkdir -p "$dist_dir"
    rm -rf "$stage_root" "$tar_path"

    cleanup_stage() {
        rm -rf "$stage_root"
    }
    trap cleanup_stage EXIT INT TERM

    mkdir -p "$stage_dir/bin" "$stage_dir/std" "$stage_dir/examples" "$stage_dir/docs"
    cp "$NURAC_BIN" "$stage_dir/bin/nurac"
    chmod +x "$stage_dir/bin/nurac"

    for f in "$ROOT_DIR/std"/*.nura; do
        if [ -f "$f" ]; then
            cp "$f" "$stage_dir/std/"
        fi
    done

    for f in "$ROOT_DIR/examples"/*.nura; do
        if [ -f "$f" ]; then
            cp "$f" "$stage_dir/examples/"
        fi
    done

    cp "$ROOT_DIR/docs/spec.md" "$stage_dir/docs/spec.md"

    for doc in README.md CHANGELOG.md LICENSE-MIT LICENSE-APACHE; do
        if [ ! -f "$ROOT_DIR/$doc" ]; then
            printf 'error: missing required release file: %s\n' "$ROOT_DIR/$doc" >&2
            exit 1
        fi
        cp "$ROOT_DIR/$doc" "$stage_dir/$doc"
    done

    COPYFILE_DISABLE=1 tar -czf "$tar_path" -C "$stage_dir" .

    if [ ! -f "$tar_path" ]; then
        printf 'error: failed to create archive: %s\n' "$tar_path" >&2
        exit 1
    fi

    tar_entries=$(tar -tzf "$tar_path" | sed 's|^\./||')
    for req in "bin/nurac" "std/map.nura" "docs/spec.md" "README.md" "CHANGELOG.md" "LICENSE-MIT" "LICENSE-APACHE"; do
        if ! printf '%s\n' "$tar_entries" | grep -Fx -- "$req" >/dev/null 2>&1; then
            printf 'error: release archive missing required entry: %s\n' "$req" >&2
            exit 1
        fi
    done

    printf '[PASS] Verified release archive entries in %s\n' "$tar_path"
    rm -rf "$stage_root"
    trap - EXIT INT TERM
}

NEED_OPT=0
if [ "$RELEASE_MODE" -eq 1 ] || [ "$PACKAGE_MODE" -eq 1 ]; then
    NEED_OPT=1
fi

build_nurac "$NEED_OPT"

if [ "$TEST_MODE" -eq 1 ]; then
    sh "$ROOT_DIR/tests/test_frontend.sh"
    sh "$ROOT_DIR/tests/test_compiler.sh"
    sh "$ROOT_DIR/tests/test_stdlib.sh"
    sh "$ROOT_DIR/tests/test_tooling.sh"
    run_repo_fmt_check
fi

if [ "$PACKAGE_MODE" -eq 1 ]; then
    build_nurac 1
    package_release
fi
