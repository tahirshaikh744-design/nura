#!/usr/bin/env sh
# Frontend automated build and test runner for Nura (POSIX sh)
set -eu

SCRIPT_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
ROOT_DIR=$(CDPATH= cd -- "$SCRIPT_DIR/.." && pwd)
COMPILER_DIR="$ROOT_DIR/compiler"
EXAMPLES_DIR="$ROOT_DIR/examples"
BUILD_DIR="$ROOT_DIR/build"
TMP_DIR="$BUILD_DIR/tmp_tests"
NURAC_BIN="$BUILD_DIR/nurac"

cleanup() {
    rm -rf "$TMP_DIR"
}
trap cleanup EXIT INT TERM

for src_name in diag.c lexer.c parser.c ast_print.c loader.c sema.c codegen_c.c driver.c fmt.c main.c; do
    if [ ! -f "$COMPILER_DIR/$src_name" ]; then
        printf 'error: missing required compiler source: %s\n' "$COMPILER_DIR/$src_name" >&2
        exit 1
    fi
done

COMPILER=""
if [ -n "${CC:-}" ]; then
    if command -v "$CC" >/dev/null 2>&1 || [ -x "$CC" ]; then
        COMPILER="$CC"
    else
        printf 'error: CC is set to "%s" but is not executable\n' "$CC" >&2
        exit 1
    fi
else
    for cand in clang gcc cc; do
        if command -v "$cand" >/dev/null 2>&1; then
            COMPILER="$cand"
            break
        fi
    done
fi

if [ -z "$COMPILER" ]; then
    printf 'error: no C99 compiler found (checked CC, clang, gcc, cc)\n' >&2
    exit 1
fi

mkdir -p "$BUILD_DIR"
printf '==> Building nurac (frontend suite) with %s\n' "$COMPILER"
"$COMPILER" -std=c99 -Wall -Wextra -Werror -pedantic \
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

rm -rf "$TMP_DIR"
mkdir -p "$TMP_DIR"

assert_positive() {
    label="$1"
    expected="$2"
    shift 2
    out_file="$TMP_DIR/stdout.txt"
    err_file="$TMP_DIR/stderr.txt"

    rc=0
    "$NURAC_BIN" "$@" >"$out_file" 2>"$err_file" || rc=$?
    if [ "$rc" -ne 0 ]; then
        printf '[FAIL] %s: expected exit 0, got %d\n' "$label" "$rc" >&2
        cat "$err_file" >&2
        exit 1
    fi
    if [ ! -s "$out_file" ]; then
        printf '[FAIL] %s: expected non-empty stdout\n' "$label" >&2
        exit 1
    fi
    if [ -n "$expected" ] && ! grep -F -- "$expected" "$out_file" >/dev/null 2>&1; then
        printf '[FAIL] %s: stdout missing "%s"\n' "$label" "$expected" >&2
        cat "$out_file" >&2
        exit 1
    fi
    printf '[PASS] %s\n' "$label"
}

assert_negative_diag() {
    label="$1"
    subcmd="$2"
    input_file="$3"
    expected_err="$4"
    out_file="$TMP_DIR/neg_stdout.txt"
    err_file="$TMP_DIR/neg_stderr.txt"

    rc=0
    "$NURAC_BIN" "$subcmd" "$input_file" >"$out_file" 2>"$err_file" || rc=$?
    if [ "$rc" -ne 1 ]; then
        printf '[FAIL] %s: expected exit 1, got %d\n' "$label" "$rc" >&2
        cat "$out_file" >&2
        cat "$err_file" >&2
        exit 1
    fi
    if grep -F -- 'unexpected byte 0xEF' "$err_file" >/dev/null 2>&1; then
        printf '[FAIL] %s: unexpected UTF-8 BOM error in stderr\n' "$label" >&2
        cat "$err_file" >&2
        exit 1
    fi
    if ! grep -E -- '-->[[:space:]]+.*:[0-9]+:[0-9]+' "$err_file" >/dev/null 2>&1; then
        printf '[FAIL] %s: stderr missing "--> file:line:col"\n' "$label" >&2
        cat "$err_file" >&2
        exit 1
    fi
    if ! grep -F -- '^' "$err_file" >/dev/null 2>&1; then
        printf '[FAIL] %s: stderr missing "^" caret underline\n' "$label" >&2
        cat "$err_file" >&2
        exit 1
    fi
    if ! grep -F -- "$expected_err" "$err_file" >/dev/null 2>&1; then
        printf '[FAIL] %s: stderr missing expected diagnostic "%s"\n' "$label" "$expected_err" >&2
        cat "$err_file" >&2
        exit 1
    fi
    printf '[PASS] %s\n' "$label"
}

printf '==> Running positive CLI and example tests\n'
assert_positive "nurac --version" "nurac 0.1.0-alpha" --version
assert_positive "nurac --help" "nurac" --help
assert_positive "nurac lex examples/hello.nura" "" lex "$EXAMPLES_DIR/hello.nura"
assert_positive "nurac ast examples/hello.nura" "Program" ast "$EXAMPLES_DIR/hello.nura"
assert_positive "nurac lex examples/arena_demo.nura" "" lex "$EXAMPLES_DIR/arena_demo.nura"
assert_positive "nurac ast examples/arena_demo.nura" "Program" ast "$EXAMPLES_DIR/arena_demo.nura"

printf '==> Running temporary-file regression and negative diagnostic tests\n'
POS_MULTILINE="$TMP_DIR/multiline_cont.nura"
cat >"$POS_MULTILINE" <<'EOF'
fn f(a
: i32) -> i32 {
    return (a
+ 1)
}

fn main() -> i32 {
    let grouped = (1
+ 2)
    let arr = [1
+ 2, 3, 4]
    let called = f(1
+ 2)
    let indexed = arr[0
+ 1]
    return grouped + called + indexed
}
EOF

assert_positive "reg lex multiline continuations" "" lex "$POS_MULTILINE"
assert_positive "reg ast multiline continuations" "Program" ast "$POS_MULTILINE"

NEG_UNTERM="$TMP_DIR/unterminated_string.nura"
cat >"$NEG_UNTERM" <<'EOF'
fn main() -> i32 {
    let s = "unterminated
    return 0
}
EOF

NEG_MISSING_BRACE="$TMP_DIR/missing_brace.nura"
cat >"$NEG_MISSING_BRACE" <<'EOF'
fn main() -> i32 {
    let x: i32 = 42
    return x
EOF

NEG_MALFORMED_EXPR="$TMP_DIR/malformed_expr.nura"
cat >"$NEG_MALFORMED_EXPR" <<'EOF'
fn main() -> i32 {
    let x = 1 + / 2
    return x
}
EOF

assert_negative_diag "diag lex unterminated string" lex "$NEG_UNTERM" "unterminated string"
assert_negative_diag "diag ast unterminated string" ast "$NEG_UNTERM" "unterminated string"
assert_negative_diag "diag ast missing closing brace" ast "$NEG_MISSING_BRACE" "expected '}'"
assert_negative_diag "diag ast malformed expression" ast "$NEG_MALFORMED_EXPR" "expected expression"

printf 'All frontend tests passed.\n'
