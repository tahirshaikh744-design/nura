#!/usr/bin/env sh
# Compiler automated build and test runner for Nura (POSIX sh)
set -eu

SCRIPT_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
ROOT_DIR=$(CDPATH= cd -- "$SCRIPT_DIR/.." && pwd)
COMPILER_DIR="$ROOT_DIR/compiler"
EXAMPLES_DIR="$ROOT_DIR/examples"
BUILD_DIR="$ROOT_DIR/build"
TMP_DIR="$BUILD_DIR/tmp_compiler_tests"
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
printf '==> Building nurac (compiler suite) with %s\n' "$COMPILER"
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

assert_exact_stdout_file() {
    label="$1"
    actual_file="$2"
    expected_file="$3"
    err_file="$4"
    require_empty_err="$5"

    if [ "$require_empty_err" = "1" ] && [ -s "$err_file" ]; then
        printf '[FAIL] %s: expected empty stderr\n' "$label" >&2
        cat "$err_file" >&2
        exit 1
    fi

    norm_actual="$TMP_DIR/norm_actual.txt"
    tr -d '\r' <"$actual_file" >"$norm_actual"
    if ! cmp -s "$norm_actual" "$expected_file"; then
        printf '[FAIL] %s: exact stdout mismatch\n' "$label" >&2
        printf -- '--- Expected ---\n' >&2
        cat "$expected_file" >&2
        printf -- '--- Actual ---\n' >&2
        cat "$norm_actual" >&2
        exit 1
    fi
    printf '[PASS] %s\n' "$label"
}

run_and_assert_exact() {
    label="$1"
    expected_file="$2"
    shift 2
    out_file="$TMP_DIR/run_stdout.txt"
    err_file="$TMP_DIR/run_stderr.txt"

    rc=0
    "$@" >"$out_file" 2>"$err_file" || rc=$?
    if [ "$rc" -ne 0 ]; then
        printf '[FAIL] %s: expected exit 0, got %d\n' "$label" "$rc" >&2
        cat "$out_file" >&2
        cat "$err_file" >&2
        exit 1
    fi
    assert_exact_stdout_file "$label" "$out_file" "$expected_file" "$err_file" "1"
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

verify_example() {
    ex_name="$1"
    ex_path="$2"
    exp_file="$3"

    assert_check_zero "nurac check examples/${ex_name}.nura" "$ex_path"

    emitted_c="$TMP_DIR/${ex_name}_emitted.c"
    emit_err="$TMP_DIR/${ex_name}_emit.err"
    "$NURAC_BIN" emit "$ex_path" -o "$emitted_c" 2>"$emit_err"
    if [ ! -f "$emitted_c" ]; then
        printf '[FAIL] nurac emit %s: missing %s\n' "$ex_name" "$emitted_c" >&2
        exit 1
    fi

    strict_exe="$TMP_DIR/${ex_name}_strict_c"
    cc_out="$TMP_DIR/${ex_name}_cc.out"
    cc_err="$TMP_DIR/${ex_name}_cc.err"
    "$COMPILER" -std=c99 -Wall -Wextra -Werror -pedantic -o "$strict_exe" "$emitted_c" >"$cc_out" 2>"$cc_err"
    if [ -s "$cc_out" ] || [ -s "$cc_err" ]; then
        printf '[FAIL] strict C99 compile emitted %s produced compiler output\n' "$ex_name" >&2
        cat "$cc_out" >&2
        cat "$cc_err" >&2
        exit 1
    fi
    run_and_assert_exact "emitted C exe examples/${ex_name}.nura" "$exp_file" "$strict_exe"

    built_exe="$TMP_DIR/${ex_name}_built"
    build_err="$TMP_DIR/${ex_name}_build.err"
    "$NURAC_BIN" build "$ex_path" -o "$built_exe" 2>"$build_err"
    if [ ! -f "$built_exe" ]; then
        printf '[FAIL] nurac build %s: missing %s\n' "$ex_name" "$built_exe" >&2
        exit 1
    fi
    if [ -f "${built_exe}.gen.c" ]; then
        printf '[FAIL] nurac build %s: intermediate .gen.c remained without --keep-c\n' "$ex_name" >&2
        exit 1
    fi
    run_and_assert_exact "nurac build + exec examples/${ex_name}.nura" "$exp_file" "$built_exe"

    run_and_assert_exact "nurac run examples/${ex_name}.nura" "$exp_file" "$NURAC_BIN" run "$ex_path"
}

printf '==> Running example check, emit, build, and run tests\n'

EXP_HELLO="$TMP_DIR/exp_hello.txt"
cat >"$EXP_HELLO" <<'EOF'
=== Nura v0.1 Hello Example ===
Welcome to Nura
INFO
accum=19
status=ok
EOF

EXP_ARENA="$TMP_DIR/exp_arena.txt"
cat >"$EXP_ARENA" <<'EOF'
arena_used_before=32
arena_used_after_reset=0
arena_used_after_helper=16
window_len=5
slice_sum=50
scaled_len=96
mask=175
arena_demo_ok=true
EOF

EXP_IMPORT="$TMP_DIR/exp_import.txt"
cat >"$EXP_IMPORT" <<'EOF'
Mul
add=12
sub=2
mul=35
dot=41
combined=49
EOF

verify_example "hello" "$EXAMPLES_DIR/hello.nura" "$EXP_HELLO"
verify_example "arena_demo" "$EXAMPLES_DIR/arena_demo.nura" "$EXP_ARENA"
verify_example "import_demo" "$EXAMPLES_DIR/import_demo.nura" "$EXP_IMPORT"

EMIT_STDOUT="$TMP_DIR/emit_stdout.c"
"$NURAC_BIN" emit "$EXAMPLES_DIR/hello.nura" >"$EMIT_STDOUT"
if ! grep -F -- "nura_fn_main" "$EMIT_STDOUT" >/dev/null 2>&1; then
    printf '[FAIL] nurac emit stdout missing nura_fn_main\n' >&2
    exit 1
fi
printf '[PASS] nurac emit stdout\n'

printf '==> Running compiler regression tests\n'

REG_NESTED="$TMP_DIR/reg_nested_arena.nura"
cat >"$REG_NESTED" <<'EOF'
fn early_ret(flag: bool) -> i32 {
    arena outer {
        let a = arena_alloc(&outer, 16)
        a[0] = 7 as u8
        arena inner {
            let b = arena_alloc(&inner, 32)
            b[0] = 5 as u8
            if flag {
                return (a[0] as i32) + (b[0] as i32)
            }
        }
    }
    return 0
}

fn loop_arenas() -> i32 {
    var sum: i32 = 0
    for i in 0..5 {
        arena loop_outer {
            let p = arena_alloc(&loop_outer, 8)
            p[0] = i as u8
            if i == 1 {
                continue
            }
            arena loop_inner {
                let q = arena_alloc(&loop_inner, 8)
                q[0] = 10 as u8
                if i == 3 {
                    break
                }
                sum += (p[0] as i32) + (q[0] as i32)
            }
        }
    }
    return sum
}

fn main() -> i32 {
    print_i32(early_ret(true))
    println_str("")
    print_i32(loop_arenas())
    println_str("")
    return 0
}
EOF
EXP_NESTED="$TMP_DIR/exp_nested.txt"
printf '12\n22\n' >"$EXP_NESTED"
run_and_assert_exact "reg nested arena return/break/continue" "$EXP_NESTED" "$NURAC_BIN" run "$REG_NESTED"

REG_HELPER="$TMP_DIR/reg_arena_helper.nura"
cat >"$REG_HELPER" <<'EOF'
struct Node {
    val: i32
    label: *u8
}

fn make_node(mem: *Arena, v: i32, s: str) -> *Node {
    let n = arena_alloc(mem, 32) as *Node
    (*n).val = v
    (*n).label = str_cstr(mem, s)
    return n
}

fn sub_slice(items: []i32, start: i32, end: i32) -> []i32 {
    return items[start..end]
}

fn main() -> i32 {
    let arr: [4]i32 = [10, 20, 30, 40]
    arena mem {
        let node = make_node(&mem, 99, "caller_owned")
        let sl = sub_slice(arr[0..4], 1, 3)
        print_i32((*node).val)
        println_str("")
        print_i32(sl.len)
        println_str("")
        print_i32(sl[1])
        println_str("")
    }
    return 0
}
EOF
EXP_HELPER="$TMP_DIR/exp_helper.txt"
printf '99\n2\n30\n' >"$EXP_HELPER"
run_and_assert_exact "reg caller-owned *Arena helper" "$EXP_HELPER" "$NURAC_BIN" run "$REG_HELPER"

REG_CORE="$TMP_DIR/reg_core_features.nura"
cat >"$REG_CORE" <<'EOF'
extern fn abs(x: i32) -> i32
extern fn strlen(s: *u8) -> u64

fn main() -> i32 {
    var arr: [5]i32 = [5, 10, 15, 20, 25]
    arr[2] = 16
    let sl: []i32 = arr[1..4]
    let s1: str = "nura lang"
    let s2: str = "nura lang"
    let s3: str = "other"
    let eq_ok: bool = s1 == s2
    let ne_ok: bool = s1 != s3
    let has_ok: bool = str_contains(s1, "lang")
    let slen: i32 = str_len(s1)
    var clen: u64 = 0 as u64
    arena tmp {
        clen = strlen(str_cstr(&tmp, s1))
    }
    print_i32(arr.len)
    println_str("")
    print_i32(sl.len)
    println_str("")
    print_i32(sl[1])
    println_str("")
    print_bool(eq_ok && ne_ok && has_ok)
    println_str("")
    print_i32(slen)
    println_str("")
    print_u64(clen)
    println_str("")
    print_i32(abs(-7))
    println_str("")
    return 0
}
EOF
EXP_CORE="$TMP_DIR/exp_core.txt"
printf '5\n3\n16\ntrue\n9\n9\n7\n' >"$EXP_CORE"
run_and_assert_exact "reg arrays/slices/str/extern fn" "$EXP_CORE" "$NURAC_BIN" run "$REG_CORE"

DIAMOND_DIR="$TMP_DIR/diamond"
mkdir -p "$DIAMOND_DIR"
cat >"$DIAMOND_DIR/shared.nura" <<'EOF'
struct SharedBox { v: i32 }
fn shared_add(x: i32, y: i32) -> i32 { return x + y }
EOF
cat >"$DIAMOND_DIR/a.nura" <<'EOF'
import "shared.nura"
fn from_a(x: i32) -> SharedBox { return SharedBox { v: shared_add(x, 10) } }
EOF
cat >"$DIAMOND_DIR/b.nura" <<'EOF'
import "shared.nura"
fn from_b(x: i32) -> i32 { return shared_add(x, 20) }
EOF
cat >"$DIAMOND_DIR/main.nura" <<'EOF'
import "a.nura"
import "b.nura"
fn main() -> i32 {
    let bx = from_a(5)
    let bv = from_b(5)
    print_i32(shared_add(bx.v, bv))
    println_str("")
    return 0
}
EOF
EXP_DIAMOND="$TMP_DIR/exp_diamond.txt"
printf '40\n' >"$EXP_DIAMOND"
run_and_assert_exact "reg diamond import deduplication" "$EXP_DIAMOND" "$NURAC_BIN" run "$DIAMOND_DIR/main.nura"

REG_BOUNDS="$TMP_DIR/reg_bounds_trap.nura"
cat >"$REG_BOUNDS" <<'EOF'
fn main() -> i32 {
    let arr: [3]i32 = [1, 2, 3]
    let sl: []i32 = arr[0..2]
    let idx: i32 = 2
    print_i32(sl[idx])
    return 0
}
EOF
BOUNDS_EXE="$TMP_DIR/reg_bounds_trap"
"$NURAC_BIN" build "$REG_BOUNDS" -o "$BOUNDS_EXE"
bounds_rc=0
"$BOUNDS_EXE" >"$TMP_DIR/bounds.out" 2>"$TMP_DIR/bounds.err" || bounds_rc=$?
if [ "$bounds_rc" -eq 0 ]; then
    printf '[FAIL] reg runtime bounds-check trap: expected non-zero exit\n' >&2
    exit 1
fi
if ! grep -F -- "out of bounds" "$TMP_DIR/bounds.err" >/dev/null 2>&1; then
    printf '[FAIL] reg runtime bounds-check trap: stderr missing "out of bounds"\n' >&2
    cat "$TMP_DIR/bounds.err" >&2
    exit 1
fi
printf '[PASS] reg runtime bounds-check trap\n'

REG_EXIT="$TMP_DIR/reg_exit_code.nura"
cat >"$REG_EXIT" <<'EOF'
fn main() -> i32 {
    return 42
}
EOF
exit_rc=0
"$NURAC_BIN" run "$REG_EXIT" >"$TMP_DIR/exit.out" 2>"$TMP_DIR/exit.err" || exit_rc=$?
if [ "$exit_rc" -ne 42 ]; then
    printf '[FAIL] reg nurac run non-zero exit code forwarding: expected 42, got %d\n' "$exit_rc" >&2
    exit 1
fi
printf '[PASS] reg nurac run non-zero exit code forwarding\n'

REG_INTEROP_POS="$TMP_DIR/reg_interop_pos.nura"
cat >"$REG_INTEROP_POS" <<'EOF'
extern fn getenv(name: *u8) -> *u8

struct Box {
    v: i32
}

fn cmp_boxes(a: *Box, b: *Box) -> bool {
    return (*a).v == (*b).v
}

fn main() -> i32 {
    let tri: str = "??!??="
    let tri_ok: bool = str_len(tri) == 6 && tri == "??!??="

    var outer_box = Box { v: 77 }
    var cmp_ok: bool = false
    var env_checked: bool = false

    arena mem {
        let inner_box = Box { v: 77 }
        cmp_ok = cmp_boxes(&outer_box, &inner_box)
        let ev = getenv(str_cstr(&mem, "NURA_TEST_UNSET_ENV_VAR"))
        env_checked = (ev == null) || (ev != null)
    }

    print_bool(tri_ok)
    println_str("")
    print_bool(cmp_ok)
    println_str("")
    print_bool(env_checked)
    println_str("")
    return 0
}
EOF
EXP_INTEROP_POS="$TMP_DIR/exp_interop_pos.txt"
printf 'true\ntrue\ntrue\n' >"$EXP_INTEROP_POS"
INTEROP_POS_C="$TMP_DIR/reg_interop_pos.c"
"$NURAC_BIN" emit "$REG_INTEROP_POS" -o "$INTEROP_POS_C"
INTEROP_POS_EXE="$TMP_DIR/reg_interop_pos_strict"
INTEROP_CC_OUT="$TMP_DIR/interop_cc.out"
INTEROP_CC_ERR="$TMP_DIR/interop_cc.err"
"$COMPILER" -std=c99 -Wall -Wextra -Werror -pedantic -o "$INTEROP_POS_EXE" "$INTEROP_POS_C" >"$INTEROP_CC_OUT" 2>"$INTEROP_CC_ERR"
if [ -s "$INTEROP_CC_OUT" ] || [ -s "$INTEROP_CC_ERR" ]; then
    printf '[FAIL] strict C99 compile reg_interop_pos produced compiler output\n' >&2
    cat "$INTEROP_CC_OUT" >&2
    cat "$INTEROP_CC_ERR" >&2
    exit 1
fi
run_and_assert_exact "reg trigraph/readonly-ptr/getenv (strict C)" "$EXP_INTEROP_POS" "$INTEROP_POS_EXE"
run_and_assert_exact "reg trigraph/readonly-ptr/getenv (nurac run)" "$EXP_INTEROP_POS" "$NURAC_BIN" run "$REG_INTEROP_POS"

printf '==> Running compiler negative compile-time diagnostic suite\n'

NEG1="$TMP_DIR/neg_type_mismatch.nura"
printf 'fn main() -> void {\n    let x: i32 = "oops"\n}\n' >"$NEG1"
assert_negative_diag "diag type mismatch" check "$NEG1" "type mismatch"

NEG2="$TMP_DIR/neg_immutable_let.nura"
printf 'fn main() -> void {\n    let x = 1\n    x = 2\n}\n' >"$NEG2"
assert_negative_diag "diag immutable let mutation" check "$NEG2" "cannot assign to immutable binding 'x'"

NEG3A="$TMP_DIR/neg_unknown_ident.nura"
printf 'fn main() -> void {\n    let x = missing_name\n}\n' >"$NEG3A"
assert_negative_diag "diag unknown identifier" check "$NEG3A" "unknown identifier 'missing_name'"

NEG3B="$TMP_DIR/neg_unknown_field.nura"
printf 'struct Pt { x: i32 }\nfn main() -> void {\n    let p = Pt { x: 1 }\n    let y = p.nope\n}\n' >"$NEG3B"
assert_negative_diag "diag unknown struct field" check "$NEG3B" "has no field 'nope'"

NEG4="$TMP_DIR/neg_missing_return.nura"
printf 'fn f(b: bool) -> i32 {\n    if b {\n        return 1\n    }\n}\n' >"$NEG4"
assert_negative_diag "diag missing return in non-void fn" check "$NEG4" "may not return a value on all paths"

NEG5="$TMP_DIR/neg_break_outside_loop.nura"
printf 'fn main() -> void {\n    break\n}\n' >"$NEG5"
assert_negative_diag "diag break outside loop" check "$NEG5" "'break' used outside of a loop"

NEG6="$TMP_DIR/neg_arena_escape_return.nura"
printf 'fn leak() -> *u8 {\n    arena mem {\n        return arena_alloc(&mem, 16)\n    }\n}\n' >"$NEG6"
assert_negative_diag "diag arena escape return" check "$NEG6" "cannot return pointer/slice referencing scoped arena or local variable"

NEG7="$TMP_DIR/neg_arena_escape_outer_var.nura"
printf 'fn main() -> void {\n    var p: *u8 = null\n    arena mem {\n        p = arena_alloc(&mem, 16)\n    }\n}\n' >"$NEG7"
assert_negative_diag "diag arena escape outer var" check "$NEG7" "cannot escape into outer scope"

CYC_A="$TMP_DIR/cyc_a.nura"
CYC_B="$TMP_DIR/cyc_b.nura"
printf 'import "cyc_b.nura"\nfn a() -> void {}\n' >"$CYC_A"
printf 'import "cyc_a.nura"\nfn b() -> void {}\n' >"$CYC_B"
assert_negative_diag "diag circular import" check "$CYC_A" "circular import detected"

NEG_NULL="$TMP_DIR/neg_bare_null.nura"
printf 'fn main() -> void {\n    let p = null\n}\n' >"$NEG_NULL"
assert_negative_diag "diag bare null without type" check "$NEG_NULL" "cannot infer pointer type for 'null'"

NEG_EXT_ARENA="$TMP_DIR/neg_extern_arena.nura"
printf 'extern fn bad_ext(a: Arena) -> void\nfn main() -> void {}\n' >"$NEG_EXT_ARENA"
assert_negative_diag "diag extern fn Arena by value" check "$NEG_EXT_ARENA" "cannot pass or return 'Arena' by value in extern fn"

NEG_INDIRECT_ALIAS="$TMP_DIR/neg_indirect_alias_escape.nura"
cat >"$NEG_INDIRECT_ALIAS" <<'EOF'
struct Box { p: *u8 }
fn main() -> void {
    var outer_ptr: *u8 = null
    arena m {
        var box = Box { p: null }
        let bp = &box
        bp.p = arena_alloc(&m, 16)
        outer_ptr = box.p
    }
}
EOF
assert_negative_diag "diag indirect alias escape" check "$NEG_INDIRECT_ALIAS" "cannot escape into outer scope"

NEG_HELPER_ALIAS="$TMP_DIR/neg_helper_alias_escape.nura"
cat >"$NEG_HELPER_ALIAS" <<'EOF'
struct Box { p: *u8 }
fn set_box(b: *Box, p: *u8) -> void {
    b.p = p
}
fn main() -> void {
    var outer_box = Box { p: null }
    arena m {
        set_box(&outer_box, arena_alloc(&m, 16))
    }
}
EOF
assert_negative_diag "diag helper fn alias escape" check "$NEG_HELPER_ALIAS" "cannot escape into outer scope"

NEG_RVALUE_SLICE="$TMP_DIR/neg_rvalue_array_slice_return.nura"
cat >"$NEG_RVALUE_SLICE" <<'EOF'
fn make_arr() -> [3]i32 {
    return [10, 20, 30]
}
fn bad() -> []i32 {
    return make_arr()[0..2]
}
fn main() -> void {}
EOF
assert_negative_diag "diag rvalue [N]T slice return" check "$NEG_RVALUE_SLICE" "cannot return pointer/slice referencing scoped arena or local variable"

NEG_CALL_RET_ALIAS="$TMP_DIR/neg_call_ret_alias_escape.nura"
cat >"$NEG_CALL_RET_ALIAS" <<'EOF'
struct Box { p: *u8 }
fn id_box(b: *Box) -> *Box {
    return b
}
fn main() -> void {
    var outer_ptr: *u8 = null
    arena m {
        var box = Box { p: null }
        id_box(&box).p = arena_alloc(&m, 16)
        outer_ptr = box.p
    }
}
EOF
assert_negative_diag "diag call-return alias escape" check "$NEG_CALL_RET_ALIAS" "cannot escape into outer scope"

NEG_STRUCT_WRAP_ALIAS="$TMP_DIR/neg_struct_wrap_alias_escape.nura"
cat >"$NEG_STRUCT_WRAP_ALIAS" <<'EOF'
struct Box { p: *u8 }
struct PtrWrap { bp: *Box }
fn main() -> void {
    var outer_ptr: *u8 = null
    arena m {
        var box = Box { p: null }
        let pw = PtrWrap { bp: &box }
        pw.bp.p = arena_alloc(&m, 16)
        outer_ptr = box.p
    }
}
EOF
assert_negative_diag "diag struct-field alias escape" check "$NEG_STRUCT_WRAP_ALIAS" "cannot escape into outer scope"

NEG_COMPOUND_PAIR_ESCAPE="$TMP_DIR/neg_compound_pair_escape.nura"
cat >"$NEG_COMPOUND_PAIR_ESCAPE" <<'EOF'
struct Box { p: *u8 }
struct Pair { dst: *Box, a: *Arena }
fn sneaky(pair: Pair) -> void {
    pair.dst.p = arena_alloc(pair.a, 16)
}
fn main() -> void {
    var outer_box = Box { p: null }
    arena m {
        sneaky(Pair { dst: &outer_box, a: &m })
    }
}
EOF
assert_negative_diag "diag compound struct pair arena escape" check "$NEG_COMPOUND_PAIR_ESCAPE" "cannot escape into outer scope"

NEG_MIXED_DEPTH_ARRAY_ESCAPE="$TMP_DIR/neg_mixed_depth_array_escape.nura"
cat >"$NEG_MIXED_DEPTH_ARRAY_ESCAPE" <<'EOF'
struct Box { p: *u8 }
fn main() -> void {
    var outer_box = Box { p: null }
    arena m {
        var inner_box = Box { p: arena_alloc(&m, 16) }
        let boxes: [2]*Box = [&outer_box, &inner_box]
        boxes[0].p = boxes[1].p
    }
}
EOF
assert_negative_diag "diag mixed-depth [2]*Box array element escape" check "$NEG_MIXED_DEPTH_ARRAY_ESCAPE" "cannot escape into outer scope"

NEG_COND_REASSIGN_WRAP_ESCAPE="$TMP_DIR/neg_cond_reassign_wrap_escape.nura"
cat >"$NEG_COND_REASSIGN_WRAP_ESCAPE" <<'EOF'
struct Box { p: *u8 }
struct Wrap { bp: *Box }
fn main() -> void {
    var outer_box = Box { p: null }
    arena m {
        var inner_box = Box { p: null }
        var w = Wrap { bp: &inner_box }
        if true {
            w = Wrap { bp: &outer_box }
        }
        w.bp.p = arena_alloc(&m, 16)
    }
}
EOF
assert_negative_diag "diag conditional reassignment pointer-containing struct escape" check "$NEG_COND_REASSIGN_WRAP_ESCAPE" "cannot escape into outer scope"

NEG_BAD_STDLIB_EXTERN="$TMP_DIR/neg_bad_stdlib_extern.nura"
cat >"$NEG_BAD_STDLIB_EXTERN" <<'EOF'
extern fn puts(x: i32) -> i32
fn main() -> void {}
EOF
assert_negative_diag "diag incompatible stdlib extern fn signature" check "$NEG_BAD_STDLIB_EXTERN" "incompatible with C standard library signature"

NEG_SLICE_PAIR_ESCAPE="$TMP_DIR/neg_slice_pair_escape.nura"
cat >"$NEG_SLICE_PAIR_ESCAPE" <<'EOF'
struct Box { p: *u8 }
struct Pair { dst: *Box, a: *Arena }
fn sneaky_sl(ps: []Pair) -> void {
    ps[0].dst.p = arena_alloc(ps[0].a, 16)
}
fn main() -> void {
    var outer_box = Box { p: null }
    arena m {
        let pairs: [1]Pair = [Pair { dst: &outer_box, a: &m }]
        sneaky_sl(pairs[0..1])
    }
}
EOF
assert_negative_diag "diag slice of Pair array arena escape" check "$NEG_SLICE_PAIR_ESCAPE" "cannot escape into outer scope"

NEG_SLICE_BOX_PTR_ESCAPE="$TMP_DIR/neg_slice_box_ptr_escape.nura"
cat >"$NEG_SLICE_BOX_PTR_ESCAPE" <<'EOF'
struct Box { p: *u8 }
fn sneaky_bs(bs: []*Box, a: *Arena) -> void {
    bs[0].p = arena_alloc(a, 16)
}
fn main() -> void {
    var outer_box = Box { p: null }
    arena m {
        let s: [1]*Box = [&outer_box]
        let sl = s[0..1]
        sneaky_bs(sl, &m)
    }
}
EOF
assert_negative_diag "diag slice of *Box array alias escape" check "$NEG_SLICE_BOX_PTR_ESCAPE" "cannot escape into outer scope"

printf 'All compiler tests passed.\n'
