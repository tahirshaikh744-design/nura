#!/usr/bin/env sh
# Standard library and test runner verification for Nura (POSIX sh)
set -eu

SCRIPT_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
ROOT_DIR=$(CDPATH= cd -- "$SCRIPT_DIR/.." && pwd)
COMPILER_DIR="$ROOT_DIR/compiler"
STD_DIR="$ROOT_DIR/std"
STD_TESTS_DIR="$SCRIPT_DIR/std"
EXAMPLES_DIR="$ROOT_DIR/examples"
BUILD_DIR="$ROOT_DIR/build"
TMP_DIR="$BUILD_DIR/tmp_stdlib_tests"
NURAC_BIN="$BUILD_DIR/nurac"

cleanup() {
    rm -f "$ROOT_DIR/nura_word_count_sample.txt"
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
printf '==> Building nurac (stdlib suite) with %s\n' "$COMPILER"
"$COMPILER" -std=c99 -Wall -Wextra -Werror -pedantic -Wvla \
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

if command -v clang >/dev/null 2>&1; then
    printf '==> Running optional Clang C99 syntax-only warning check on compiler sources\n'
    clang_out="$TMP_DIR/clang_comp.out"
    clang_err="$TMP_DIR/clang_comp.err"
    mkdir -p "$TMP_DIR"
    clang -std=c99 -Wall -Wextra -Werror -pedantic -Wvla -fsyntax-only \
        "$COMPILER_DIR/diag.c" \
        "$COMPILER_DIR/lexer.c" \
        "$COMPILER_DIR/parser.c" \
        "$COMPILER_DIR/ast_print.c" \
        "$COMPILER_DIR/loader.c" \
        "$COMPILER_DIR/sema.c" \
        "$COMPILER_DIR/codegen_c.c" \
        "$COMPILER_DIR/driver.c" \
        "$COMPILER_DIR/fmt.c" \
        "$COMPILER_DIR/main.c" \
        >"$clang_out" 2>"$clang_err"
    if [ -s "$clang_out" ] || [ -s "$clang_err" ]; then
        printf '[FAIL] clang -fsyntax-only compiler sources emitted output\n' >&2
        cat "$clang_out" >&2
        cat "$clang_err" >&2
        exit 1
    fi
    printf '[PASS] clang -fsyntax-only compiler sources\n'
fi

rm -rf "$TMP_DIR"
mkdir -p "$TMP_DIR"

assert_check_zero() {
    label="$1"
    input_file="$2"
    out_file="$TMP_DIR/chk_stdout.txt"
    err_file="$TMP_DIR/chk_stderr.txt"

    rc=0
    "$NURAC_BIN" check "$input_file" >"$out_file" 2>"$err_file" || rc=$?
    if [ "$rc" -ne 0 ]; then
        printf '[FAIL] %s: expected exit 0, got %d\n' "$label" "$rc" >&2
        cat "$err_file" >&2
        exit 1
    fi
    if [ -s "$err_file" ]; then
        printf '[FAIL] %s: expected empty stderr\n' "$label" >&2
        cat "$err_file" >&2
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

strict_c_compile() {
    label="$1"
    in_c="$2"
    out_exe="$3"
    cc_out="$TMP_DIR/cc_out.txt"
    cc_err="$TMP_DIR/cc_err.txt"

    "$COMPILER" -std=c99 -Wall -Wextra -Werror -pedantic -Wvla -o "$out_exe" "$in_c" >"$cc_out" 2>"$cc_err"
    if [ -s "$cc_out" ] || [ -s "$cc_err" ]; then
        printf '[FAIL] %s: strict C99 compiler produced output\n' "$label" >&2
        cat "$cc_out" >&2
        cat "$cc_err" >&2
        exit 1
    fi
    printf '[PASS] %s\n' "$label"
}

printf '==> Checking std/ modules with nurac check\n'
for mod in arena.nura str.nura vec.nura map.nura io.nura; do
    assert_check_zero "nurac check std/$mod" "$STD_DIR/$mod"
done

printf '==> Running all 5 std/ native test suites in one nurac test invocation\n'
ALL_OUT="$TMP_DIR/all_suites.out"
ALL_ERR="$TMP_DIR/all_suites.err"
rc=0
(
    cd "$ROOT_DIR"
    "$NURAC_BIN" test \
        "$STD_TESTS_DIR/test_arena.nura" \
        "$STD_TESTS_DIR/test_str.nura" \
        "$STD_TESTS_DIR/test_vec.nura" \
        "$STD_TESTS_DIR/test_map.nura" \
        "$STD_TESTS_DIR/test_io.nura"
) >"$ALL_OUT" 2>"$ALL_ERR" || rc=$?
if [ "$rc" -ne 0 ] || [ -s "$ALL_ERR" ]; then
    printf '[FAIL] nurac test all 5 std suites (rc=%d)\n' "$rc" >&2
    cat "$ALL_OUT" >&2
    cat "$ALL_ERR" >&2
    exit 1
fi
if ! grep -F -- "test result: 25 passed, 0 failed" "$ALL_OUT" >/dev/null 2>&1; then
    printf '[FAIL] nurac test all 5 std suites: missing "test result: 25 passed, 0 failed"\n' >&2
    cat "$ALL_OUT" >&2
    exit 1
fi
printf '[PASS] nurac test all 5 std suites (25 passed, 0 failed)\n'

printf '==> Running --filter test on tests/std/test_str.nura\n'
FLT_OUT="$TMP_DIR/filter.out"
FLT_ERR="$TMP_DIR/filter.err"
rc=0
(
    cd "$ROOT_DIR"
    "$NURAC_BIN" test "$STD_TESTS_DIR/test_str.nura" --filter parse
) >"$FLT_OUT" 2>"$FLT_ERR" || rc=$?
if [ "$rc" -ne 0 ] || [ -s "$FLT_ERR" ]; then
    printf '[FAIL] nurac test --filter parse (rc=%d)\n' "$rc" >&2
    cat "$FLT_OUT" >&2
    cat "$FLT_ERR" >&2
    exit 1
fi
if ! grep -F -- "running 2 tests from" "$FLT_OUT" >/dev/null 2>&1 ||
   ! grep -F -- "[PASS] test_str_parse_i64_valid_and_limits" "$FLT_OUT" >/dev/null 2>&1 ||
   ! grep -F -- "[PASS] test_str_parse_i64_invalid_and_overflow" "$FLT_OUT" >/dev/null 2>&1 ||
   ! grep -F -- "test result: 2 passed, 0 failed" "$FLT_OUT" >/dev/null 2>&1; then
    printf '[FAIL] nurac test --filter parse unexpected output\n' >&2
    cat "$FLT_OUT" >&2
    exit 1
fi
printf '[PASS] nurac test --filter parse\n'

printf '==> Verifying strict C99 compilation of generated test harness (test_map.nura --keep-c)\n'
KEEP_C_DIR="$TMP_DIR/keep_c_harness"
mkdir -p "$KEEP_C_DIR"
KEEP_OUT="$TMP_DIR/keep.out"
KEEP_ERR="$TMP_DIR/keep.err"
rc=0
(
    cd "$ROOT_DIR"
    TMPDIR="$KEEP_C_DIR" "$NURAC_BIN" test "$STD_TESTS_DIR/test_map.nura" --keep-c
) >"$KEEP_OUT" 2>"$KEEP_ERR" || rc=$?
if [ "$rc" -ne 0 ]; then
    printf '[FAIL] nurac test test_map --keep-c failed (rc=%d)\n' "$rc" >&2
    cat "$KEEP_OUT" >&2
    cat "$KEEP_ERR" >&2
    exit 1
fi
KEPT_C=""
for candidate_c in "$KEEP_C_DIR"/*.c; do
    if [ -f "$candidate_c" ]; then
        KEPT_C="$candidate_c"
        break
    fi
done
if [ -z "$KEPT_C" ]; then
    printf '[FAIL] nurac test --keep-c did not leave a .c file in %s\n' "$KEEP_C_DIR" >&2
    exit 1
fi
strict_c_compile "strict C99 compile test_map harness" "$KEPT_C" "$TMP_DIR/test_map_strict_harness"

printf '==> Running test failure/trap isolation suite\n'
ISO_FILE="$TMP_DIR/tmp_isolation_suite.nura"
cat >"$ISO_FILE" <<'EOF'
fn test_first_pass() {
    assert(true, "first pass")
}

fn test_second_fail() {
    assert_eq_i32(10, 20, "mismatch")
}

fn test_third_trap() {
    let arr: [3]i32 = [1, 2, 3]
    let sl: []i32 = arr[0..2]
    let idx: i32 = 2
    print_i32(sl[idx])
}

fn test_fourth_pass() {
    assert_eq_i64(42, 42, "fourth pass")
}
EOF
ISO_OUT="$TMP_DIR/iso.out"
ISO_ERR="$TMP_DIR/iso.err"
ISO_COMBINED="$TMP_DIR/iso_combined.txt"
rc=0
(
    cd "$ROOT_DIR"
    "$NURAC_BIN" test "$ISO_FILE"
) >"$ISO_OUT" 2>"$ISO_ERR" || rc=$?
rm -f "$ISO_FILE"
if [ "$rc" -ne 1 ]; then
    printf '[FAIL] test isolation expected exit 1, got %d\n' "$rc" >&2
    cat "$ISO_OUT" >&2
    cat "$ISO_ERR" >&2
    exit 1
fi
if ! grep -F -- "[PASS] test_first_pass" "$ISO_OUT" >/dev/null 2>&1 ||
   ! grep -F -- "[FAIL] test_second_fail" "$ISO_OUT" >/dev/null 2>&1 ||
   ! grep -F -- "[FAIL] test_third_trap" "$ISO_OUT" >/dev/null 2>&1 ||
   ! grep -F -- "[PASS] test_fourth_pass" "$ISO_OUT" >/dev/null 2>&1 ||
   ! grep -F -- "test result: 2 passed, 2 failed" "$ISO_OUT" >/dev/null 2>&1; then
    printf '[FAIL] test isolation missing expected status lines or summary\n' >&2
    cat "$ISO_OUT" >&2
    exit 1
fi
cat "$ISO_OUT" "$ISO_ERR" >"$ISO_COMBINED"
if ! grep -F -- "10" "$ISO_COMBINED" >/dev/null 2>&1 ||
   ! grep -F -- "20" "$ISO_COMBINED" >/dev/null 2>&1 ||
   ! grep -F -- "out of bounds" "$ISO_COMBINED" >/dev/null 2>&1; then
    printf '[FAIL] test isolation missing assertion/trap diagnostics\n' >&2
    cat "$ISO_COMBINED" >&2
    exit 1
fi
printf '[PASS] test failure/trap isolation (2 passed, 2 failed)\n'

printf '==> Verifying examples/word_count.nura\n'
WORD_COUNT_NURA="$EXAMPLES_DIR/word_count.nura"
WORD_COUNT_SAMPLE="$ROOT_DIR/nura_word_count_sample.txt"
rm -f "$WORD_COUNT_SAMPLE"

assert_check_zero "nurac check examples/word_count.nura" "$WORD_COUNT_NURA"

WC_C="$TMP_DIR/word_count_emitted.c"
WC_EMIT_ERR="$TMP_DIR/wc_emit.err"
"$NURAC_BIN" emit "$WORD_COUNT_NURA" -o "$WC_C" 2>"$WC_EMIT_ERR"
if [ ! -f "$WC_C" ]; then
    printf '[FAIL] nurac emit word_count.nura missing output\n' >&2
    cat "$WC_EMIT_ERR" >&2
    exit 1
fi
WC_STRICT_EXE="$TMP_DIR/word_count_strict"
strict_c_compile "strict C99 compile emitted word_count" "$WC_C" "$WC_STRICT_EXE"

if command -v clang >/dev/null 2>&1; then
    wc_clang_out="$TMP_DIR/wc_clang.out"
    wc_clang_err="$TMP_DIR/wc_clang.err"
    clang -std=c99 -Wall -Wextra -Werror -pedantic -Wvla -fsyntax-only "$WC_C" >"$wc_clang_out" 2>"$wc_clang_err"
    if [ -s "$wc_clang_out" ] || [ -s "$wc_clang_err" ]; then
        printf '[FAIL] clang -fsyntax-only word_count.c emitted output\n' >&2
        cat "$wc_clang_out" >&2
        cat "$wc_clang_err" >&2
        exit 1
    fi
    printf '[PASS] clang -fsyntax-only word_count.c\n'
fi

WC_OUT="$TMP_DIR/wc.out"
WC_ERR="$TMP_DIR/wc.err"
(
    cd "$ROOT_DIR"
    "$WC_STRICT_EXE"
) >"$WC_OUT" 2>"$WC_ERR"
if [ -s "$WC_ERR" ]; then
    printf '[FAIL] word_count strict exe emitted stderr\n' >&2
    cat "$WC_ERR" >&2
    exit 1
fi
for tok in "lines=" "total_words=" "unique_words=" "count_nura=" "count_arena="; do
    if ! grep -F -- "$tok" "$WC_OUT" >/dev/null 2>&1; then
        printf '[FAIL] word_count strict exe missing "%s"\n' "$tok" >&2
        cat "$WC_OUT" >&2
        exit 1
    fi
done
if [ -e "$WORD_COUNT_SAMPLE" ]; then
    printf '[FAIL] %s still exists after strict word_count exe run\n' "$WORD_COUNT_SAMPLE" >&2
    exit 1
fi
printf '[PASS] emitted C exe examples/word_count.nura\n'

WC_RUN_OUT="$TMP_DIR/wc_run.out"
WC_RUN_ERR="$TMP_DIR/wc_run.err"
(
    cd "$ROOT_DIR"
    "$NURAC_BIN" run "$WORD_COUNT_NURA"
) >"$WC_RUN_OUT" 2>"$WC_RUN_ERR"
if [ -s "$WC_RUN_ERR" ]; then
    printf '[FAIL] nurac run word_count emitted stderr\n' >&2
    cat "$WC_RUN_ERR" >&2
    exit 1
fi
for tok in "lines=" "total_words=" "unique_words=" "count_nura=" "count_arena="; do
    if ! grep -F -- "$tok" "$WC_RUN_OUT" >/dev/null 2>&1; then
        printf '[FAIL] nurac run word_count missing "%s"\n' "$tok" >&2
        cat "$WC_RUN_OUT" >&2
        exit 1
    fi
done
if [ -e "$WORD_COUNT_SAMPLE" ]; then
    printf '[FAIL] %s still exists after nurac run word_count\n' "$WORD_COUNT_SAMPLE" >&2
    exit 1
fi
printf '[PASS] nurac run examples/word_count.nura\n'

printf '==> Running stdlib negative compile-time diagnostic suite\n'

NEG_BAD_TEST="$TMP_DIR/neg_bad_test_sig.nura"
cat >"$NEG_BAD_TEST" <<'EOF'
fn test_bad(x: i32) -> i32 {
    return x
}
EOF
assert_negative_diag "diag bad test_ signature" test "$NEG_BAD_TEST" "must take 0 parameters and return 'void'"

NEG_STR_ESC="$TMP_DIR/neg_local_arena_str_escape.nura"
cat >"$NEG_STR_ESC" <<'EOF'
fn leak_str() -> str {
    arena m {
        let p: *u8 = arena_alloc(&m, 4)
        return str_from_parts(p, 4)
    }
}
fn main() -> void {}
EOF
assert_negative_diag "diag local-arena str escape" check "$NEG_STR_ESC" "cannot return pointer/slice referencing scoped arena or local variable"

NEG_VEC_ESC="$TMP_DIR/neg_local_arena_vec_escape.nura"
cat >"$NEG_VEC_ESC" <<'EOF'
import "std/vec.nura"
fn leak_vec() -> VecI64 {
    arena m {
        return vec_i64_new(&m)
    }
}
fn main() -> void {}
EOF
assert_negative_diag "diag VecI64 escape from local arena" check "$NEG_VEC_ESC" "cannot return pointer/slice referencing scoped arena or local variable"

NEG_MAP_ESC="$TMP_DIR/neg_local_arena_map_escape.nura"
cat >"$NEG_MAP_ESC" <<'EOF'
import "std/map.nura"
fn leak_map() -> MapStrI64 {
    arena m {
        return map_i64_new(&m)
    }
}
fn main() -> void {}
EOF
assert_negative_diag "diag MapStrI64 escape from local arena" check "$NEG_MAP_ESC" "cannot return pointer/slice referencing scoped arena or local variable"

NEG_MISSING_STD="$TMP_DIR/neg_missing_std_module.nura"
cat >"$NEG_MISSING_STD" <<'EOF'
import "std/nonexistent.nura"
fn main() -> void {}
EOF
assert_negative_diag "diag missing std/ module" check "$NEG_MISSING_STD" "could not resolve standard library module"

printf 'All stdlib tests passed.\n'
