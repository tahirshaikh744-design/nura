#!/usr/bin/env sh
# Tooling, formatter, benchmarks, and release packaging verification for Nura (POSIX sh)
set -eu

SCRIPT_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
ROOT_DIR=$(CDPATH= cd -- "$SCRIPT_DIR/.." && pwd)
COMPILER_DIR="$ROOT_DIR/compiler"
STD_DIR="$ROOT_DIR/std"
STD_TESTS_DIR="$SCRIPT_DIR/std"
EXAMPLES_DIR="$ROOT_DIR/examples"
BENCH_DIR="$ROOT_DIR/benchmarks"
EDITORS_DIR="$ROOT_DIR/editors"
VSCODE_DIR="$EDITORS_DIR/vscode"
BUILD_DIR="$ROOT_DIR/build"
DIST_DIR="$BUILD_DIR/dist"
TMP_DIR="$BUILD_DIR/tmp_tooling_tests"
NURAC_BIN="$BUILD_DIR/nurac"
SMOKE_DIR=""

cleanup() {
    rm -f "$ROOT_DIR/nura_word_count_sample.txt"
    if [ -n "$SMOKE_DIR" ]; then
        rm -rf "$SMOKE_DIR"
    fi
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
printf '==> Building nurac (tooling suite) with %s\n' "$COMPILER"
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
printf '[PASS] build nurac from all 10 compiler/*.c files\n'

rm -rf "$TMP_DIR"
mkdir -p "$TMP_DIR"

if command -v clang >/dev/null 2>&1; then
    printf '==> Running optional Clang C99 syntax-only warning check on all 10 compiler/*.c\n'
    clang_out="$TMP_DIR/clang_comp.out"
    clang_err="$TMP_DIR/clang_comp.err"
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
    printf '[PASS] clang -fsyntax-only all 10 compiler/*.c\n'
fi

assert_file_contains() {
    label="$1"
    file_path="$2"
    needle="$3"
    if ! grep -F -- "$needle" "$file_path" >/dev/null 2>&1; then
        printf '[FAIL] %s: missing "%s"\n' "$label" "$needle" >&2
        cat "$file_path" >&2
        exit 1
    fi
}

validate_json_file() {
    json_path="$1"
    if [ ! -f "$json_path" ]; then
        printf '[FAIL] VS Code JSON missing: %s\n' "$json_path" >&2
        exit 1
    fi
    if command -v python3 >/dev/null 2>&1; then
        python3 -m json.tool "$json_path" >/dev/null
    elif command -v python >/dev/null 2>&1; then
        python -m json.tool "$json_path" >/dev/null
    elif command -v node >/dev/null 2>&1; then
        node -e "JSON.parse(require('fs').readFileSync(process.argv[1], 'utf8'))" "$json_path"
    elif command -v jq >/dev/null 2>&1; then
        jq empty "$json_path"
    elif command -v powershell.exe >/dev/null 2>&1; then
        powershell.exe -NoProfile -Command "Get-Content -LiteralPath '$json_path' -Raw | ConvertFrom-Json | Out-Null"
    else
        printf '[FAIL] No JSON validator found (checked python3, python, node, jq, powershell.exe)\n' >&2
        exit 1
    fi
}

UNAME_S=$(uname -s 2>/dev/null || printf 'unknown')

printf '==> Testing nurac fmt on messy temporary .nura input\n'
MESSY_LF="$TMP_DIR/messy_fmt_lf.nura"
MESSY_FILE="$TMP_DIR/messy_fmt_test.nura"
SECOND_FILE="$TMP_DIR/second_fmt_test.nura"
ORIG_COPY="$TMP_DIR/messy_orig.nura"
SECOND_ORIG_COPY="$TMP_DIR/second_orig.nura"

cat >"$MESSY_LF" <<'EOF'
// standalone header comment
/* outer block /* inner nested block */ still outer */



struct Box { val : i32 }

struct Point{x:i32,y:i32}



fn noop( ) -> void { ; }

fn make_point()->Point{
	return Point{x:1,y:2,}
}

fn sum_boxes(bs:[]*Box,arr:[2]*Box)->i32{
	return (*bs[0]).val+(*arr[1]).val
}

fn main()->i32{
	let a:i32=10;
	var b:i32=3;
	let neg:i32=-1;  // inline unary neg
	let flag:bool=!false;  // inline unary not
	let inv:i32=~0;
	var x:i32=5;
	let px:*i32=&x;
	let deref_x:i32=*px;
	let diff:i32=a-b;
	let prod:i32=a*b;
	let masked:i32=a&b;
	var b1=Box{val:4,}
	var b2=Box{val:6,}
	let arr:[2]*Box=[&b1,&b2]
	let sl:[]*Box=arr[0..2]
	let box_total:i32=sum_boxes(sl,arr)
	let pt=make_point()
	noop()
	if (pt.x+pt.y)==3&&flag{
		print_i32(diff+prod+masked+box_total+deref_x+neg+inv)
		println_str("")
	}
	else {
		print_i32(0)
	}
	return 0;
}


EOF

awk '{ printf "%s\r\n", $0 }' "$MESSY_LF" >"$MESSY_FILE"
cp "$MESSY_FILE" "$ORIG_COPY"
printf 'fn helper() -> void {}\n' >"$SECOND_FILE"
cp "$SECOND_FILE" "$SECOND_ORIG_COPY"

# Capture AST before formatting
AST_BEFORE="$TMP_DIR/ast_before.txt"
AST_BEFORE_ERR="$TMP_DIR/ast_before.err"
"$NURAC_BIN" ast "$MESSY_FILE" >"$AST_BEFORE" 2>"$AST_BEFORE_ERR"
if [ -s "$AST_BEFORE_ERR" ]; then
    printf '[FAIL] nurac ast before fmt emitted stderr\n' >&2
    cat "$AST_BEFORE_ERR" >&2
    exit 1
fi

# 1. nurac fmt --check on messy file exits 1 and outputs "needs formatting:"
CHK_OUT="$TMP_DIR/fmt_chk.out"
CHK_ERR="$TMP_DIR/fmt_chk.err"
CHK_COMB="$TMP_DIR/fmt_chk.comb"
rc=0
"$NURAC_BIN" fmt --check "$MESSY_FILE" >"$CHK_OUT" 2>"$CHK_ERR" || rc=$?
if [ "$rc" -ne 1 ]; then
    printf '[FAIL] nurac fmt --check messy expected exit 1, got %d\n' "$rc" >&2
    cat "$CHK_OUT" >&2
    cat "$CHK_ERR" >&2
    exit 1
fi
cat "$CHK_OUT" "$CHK_ERR" >"$CHK_COMB"
if ! grep -F -- "needs formatting:" "$CHK_COMB" >/dev/null 2>&1; then
    printf '[FAIL] nurac fmt --check messy missing "needs formatting:"\n' >&2
    cat "$CHK_COMB" >&2
    exit 1
fi
if ! cmp -s "$ORIG_COPY" "$MESSY_FILE"; then
    printf '[FAIL] nurac fmt --check modified the file\n' >&2
    exit 1
fi
printf '[PASS] nurac fmt --check detects messy file (exit 1, needs formatting:)\n'

# 2. nurac fmt --stdout formats cleanly without modifying file
STDOUT_1="$TMP_DIR/fmt_stdout_1.nura"
STDOUT_1_ERR="$TMP_DIR/fmt_stdout_1.err"
"$NURAC_BIN" fmt --stdout "$MESSY_FILE" >"$STDOUT_1" 2>"$STDOUT_1_ERR"
if [ -s "$STDOUT_1_ERR" ]; then
    printf '[FAIL] nurac fmt --stdout emitted stderr\n' >&2
    cat "$STDOUT_1_ERR" >&2
    exit 1
fi
if ! cmp -s "$ORIG_COPY" "$MESSY_FILE"; then
    printf '[FAIL] nurac fmt --stdout modified the input file\n' >&2
    exit 1
fi
assert_file_contains "fmt --stdout comment 1" "$STDOUT_1" "// standalone header comment"
assert_file_contains "fmt --stdout comment 2" "$STDOUT_1" "/* outer block /* inner nested block */ still outer */"
assert_file_contains "fmt --stdout comment 3" "$STDOUT_1" "// inline unary neg"
assert_file_contains "fmt --stdout comment 4" "$STDOUT_1" "// inline unary not"
printf '[PASS] nurac fmt --stdout formats cleanly and leaves file untouched\n'

# 3. nurac fmt --stdout with 2 files exits 1 cleanly
TWO_OUT="$TMP_DIR/fmt_two.out"
TWO_ERR="$TMP_DIR/fmt_two.err"
rc=0
"$NURAC_BIN" fmt --stdout "$MESSY_FILE" "$SECOND_FILE" >"$TWO_OUT" 2>"$TWO_ERR" || rc=$?
if [ "$rc" -ne 1 ] || [ ! -s "$TWO_ERR" ]; then
    printf '[FAIL] nurac fmt --stdout with 2 files expected exit 1 and stderr message, got rc=%d\n' "$rc" >&2
    cat "$TWO_OUT" >&2
    cat "$TWO_ERR" >&2
    exit 1
fi
if ! cmp -s "$ORIG_COPY" "$MESSY_FILE" || ! cmp -s "$SECOND_ORIG_COPY" "$SECOND_FILE"; then
    printf '[FAIL] nurac fmt --stdout with 2 files modified an input file\n' >&2
    exit 1
fi
printf '[PASS] nurac fmt --stdout rejects multiple files cleanly (exit 1)\n'

# 4. nurac fmt formats in place (pure LF, zero \r, zero trailing whitespace, comments preserved)
FMT_OUT="$TMP_DIR/fmt_inplace.out"
FMT_ERR="$TMP_DIR/fmt_inplace.err"
"$NURAC_BIN" fmt "$MESSY_FILE" >"$FMT_OUT" 2>"$FMT_ERR"
if [ -s "$FMT_ERR" ]; then
    printf '[FAIL] nurac fmt in-place emitted stderr\n' >&2
    cat "$FMT_ERR" >&2
    exit 1
fi
if [ ! -s "$MESSY_FILE" ]; then
    printf '[FAIL] nurac fmt in-place produced empty file\n' >&2
    exit 1
fi
cr_count=$(tr -cd '\r' <"$MESSY_FILE" | wc -c | tr -d '[:space:]')
if [ "$cr_count" -ne 0 ]; then
    printf '[FAIL] nurac fmt in-place left %s CR bytes\n' "$cr_count" >&2
    exit 1
fi
if grep -E '[[:blank:]]$' "$MESSY_FILE" >/dev/null 2>&1; then
    printf '[FAIL] nurac fmt in-place left trailing whitespace\n' >&2
    exit 1
fi
last_two=$(tail -c 2 "$MESSY_FILE" | tr '\n' 'X')
case "$last_two" in
    XX)
        printf '[FAIL] nurac fmt in-place ended with extra trailing blank line\n' >&2
        exit 1
        ;;
    ?X)
        ;;
    *)
        printf '[FAIL] nurac fmt in-place missing trailing LF\n' >&2
        exit 1
        ;;
esac
if awk 'BEGIN{blank=0} /^$/{blank++; if(blank>=2){exit 1}} !/^$/{blank=0}' "$MESSY_FILE"; then
    :
else
    printf '[FAIL] nurac fmt in-place left consecutive blank lines\n' >&2
    exit 1
fi

assert_file_contains "fmt in-place comment 1" "$MESSY_FILE" "// standalone header comment"
assert_file_contains "fmt in-place comment 2" "$MESSY_FILE" "/* outer block /* inner nested block */ still outer */"
assert_file_contains "fmt in-place comment 3" "$MESSY_FILE" "// inline unary neg"
assert_file_contains "fmt in-place comment 4" "$MESSY_FILE" "// inline unary not"
assert_file_contains "fmt in-place empty block" "$MESSY_FILE" "fn noop() -> void {}"
assert_file_contains "fmt in-place fn ret" "$MESSY_FILE" "fn make_point() -> Point {"
assert_file_contains "fmt in-place struct lit" "$MESSY_FILE" "return Point { x: 1, y: 2 }"
assert_file_contains "fmt in-place slice ptr" "$MESSY_FILE" "bs: []*Box"
assert_file_contains "fmt in-place array ptr" "$MESSY_FILE" "arr: [2]*Box"
assert_file_contains "fmt in-place unary neg" "$MESSY_FILE" "let neg: i32 = -1"
assert_file_contains "fmt in-place unary not" "$MESSY_FILE" "let flag: bool = !false"
assert_file_contains "fmt in-place unary bitnot" "$MESSY_FILE" "let inv: i32 = ~0"
assert_file_contains "fmt in-place unary addr" "$MESSY_FILE" "let px: *i32 = &x"
assert_file_contains "fmt in-place unary deref" "$MESSY_FILE" "let deref_x: i32 = *px"
assert_file_contains "fmt in-place binary sub" "$MESSY_FILE" "let diff: i32 = a - b"
assert_file_contains "fmt in-place binary mul" "$MESSY_FILE" "let prod: i32 = a * b"
assert_file_contains "fmt in-place binary bitand" "$MESSY_FILE" "let masked: i32 = a & b"
assert_file_contains "fmt in-place else" "$MESSY_FILE" "} else {"

# 5. Subsequent nurac fmt --check exits 0
CHK2_OUT="$TMP_DIR/fmt_chk2.out"
CHK2_ERR="$TMP_DIR/fmt_chk2.err"
"$NURAC_BIN" fmt --check "$MESSY_FILE" >"$CHK2_OUT" 2>"$CHK2_ERR"
if [ -s "$CHK2_OUT" ] || [ -s "$CHK2_ERR" ]; then
    printf '[FAIL] nurac fmt --check after formatting emitted unexpected output\n' >&2
    cat "$CHK2_OUT" >&2
    cat "$CHK2_ERR" >&2
    exit 1
fi
printf '[PASS] nurac fmt in-place (pure LF, zero trailing whitespace, comments & spacing preserved, --check exits 0)\n'

# 6. Idempotency: nurac fmt --stdout twice produces identical bytes and matches formatted file
IDEM_1="$TMP_DIR/idem_1.nura"
IDEM_2="$TMP_DIR/idem_2.nura"
"$NURAC_BIN" fmt --stdout "$MESSY_FILE" >"$IDEM_1"
"$NURAC_BIN" fmt --stdout "$MESSY_FILE" >"$IDEM_2"
if ! cmp -s "$IDEM_1" "$IDEM_2"; then
    printf '[FAIL] nurac fmt idempotency: two --stdout runs differ\n' >&2
    exit 1
fi
case "$UNAME_S" in
    MINGW*|MSYS*|CYGWIN*)
        tr -d '\r' <"$IDEM_1" >"$TMP_DIR/idem_1_lf.nura"
        if ! cmp -s "$TMP_DIR/idem_1_lf.nura" "$MESSY_FILE"; then
            printf '[FAIL] nurac fmt idempotency: normalized --stdout differs from disk file\n' >&2
            exit 1
        fi
        ;;
    *)
        if ! cmp -s "$IDEM_1" "$MESSY_FILE"; then
            printf '[FAIL] nurac fmt idempotency: --stdout bytes differ from formatted file\n' >&2
            exit 1
        fi
        ;;
esac
printf '[PASS] nurac fmt idempotency\n'

# 7. AST equivalence: nurac ast before == nurac ast after
AST_AFTER="$TMP_DIR/ast_after.txt"
AST_AFTER_ERR="$TMP_DIR/ast_after.err"
"$NURAC_BIN" ast "$MESSY_FILE" >"$AST_AFTER" 2>"$AST_AFTER_ERR"
if [ -s "$AST_AFTER_ERR" ]; then
    printf '[FAIL] nurac ast after fmt emitted stderr\n' >&2
    cat "$AST_AFTER_ERR" >&2
    exit 1
fi
if ! cmp -s "$AST_BEFORE" "$AST_AFTER"; then
    printf '[FAIL] nurac fmt AST equivalence failed\n' >&2
    diff -u "$AST_BEFORE" "$AST_AFTER" >&2 || true
    exit 1
fi
printf '[PASS] nurac fmt AST equivalence\n'

# 8. Valid execution: nurac check and nurac run pass on formatted file
CHK_VALID_ERR="$TMP_DIR/chk_valid.err"
"$NURAC_BIN" check "$MESSY_FILE" >/dev/null 2>"$CHK_VALID_ERR"
if [ -s "$CHK_VALID_ERR" ]; then
    printf '[FAIL] nurac check formatted file emitted stderr\n' >&2
    cat "$CHK_VALID_ERR" >&2
    exit 1
fi
RUN_VALID_OUT="$TMP_DIR/run_valid.out"
RUN_VALID_ERR="$TMP_DIR/run_valid.err"
"$NURAC_BIN" run "$MESSY_FILE" >"$RUN_VALID_OUT" 2>"$RUN_VALID_ERR"
if [ -s "$RUN_VALID_ERR" ]; then
    printf '[FAIL] nurac run formatted file emitted stderr\n' >&2
    cat "$RUN_VALID_ERR" >&2
    exit 1
fi
if [ "$(tr -d '\r\n' <"$RUN_VALID_OUT")" != "52" ]; then
    printf '[FAIL] nurac run formatted file expected stdout "52", got:\n' >&2
    cat "$RUN_VALID_OUT" >&2
    exit 1
fi
printf '[PASS] nurac check & run on formatted file (stdout=52)\n'

# 8b. Formatter regression tests: multi-line enum, multi-line struct literal, and multi-line struct inside continuation/call
printf '==> Testing nurac fmt regression cases (multi-line enum, struct literal, continuation/call nesting)\n'
REG_FMT_FILE="$TMP_DIR/multiline_fmt_reg.nura"
cat >"$REG_FMT_FILE" <<'EOF'
enum Color {
Red,
Green,
Blue,
}

struct P {
a: i32
b: i32
}

struct Point {
x: i32
y: i32
}

fn id(p: P) -> P {
return p
}

fn main() -> i32 {
let c = Color::Green
let p = Point {
x: 1,
y: 2,
}
let x =
id(
P {
a: 1,
b: 2
}
)
if c == Color::Green {
print_i32(p.x + p.y + x.a + x.b)
println_str("")
}
return 0
}
EOF

REG_AST_BEFORE="$TMP_DIR/reg_ast_before.txt"
REG_AST_BEFORE_ERR="$TMP_DIR/reg_ast_before.err"
"$NURAC_BIN" ast "$REG_FMT_FILE" >"$REG_AST_BEFORE" 2>"$REG_AST_BEFORE_ERR"
if [ -s "$REG_AST_BEFORE_ERR" ]; then
    printf '[FAIL] reg fmt ast before emitted stderr\n' >&2
    cat "$REG_AST_BEFORE_ERR" >&2
    exit 1
fi

REG_FMT_ERR="$TMP_DIR/reg_fmt.err"
"$NURAC_BIN" fmt "$REG_FMT_FILE" >/dev/null 2>"$REG_FMT_ERR"
if [ -s "$REG_FMT_ERR" ]; then
    printf '[FAIL] reg fmt emitted stderr\n' >&2
    cat "$REG_FMT_ERR" >&2
    exit 1
fi

# Assert enum Color variants indented by exactly 4 spaces (not 8)
if ! awk '
    $0 == "enum Color {" {
        getline l1; getline l2; getline l3; getline l4;
        if (l1 ~ /^    Red,?$/ && l2 ~ /^    Green,?$/ && l3 ~ /^    Blue,?$/ && l4 == "}") {
            found = 1
        }
    }
    END { exit(found ? 0 : 1) }
' "$REG_FMT_FILE"; then
    printf '[FAIL] reg fmt enum Color expected 4-space variant indentation\n' >&2
    cat "$REG_FMT_FILE" >&2
    exit 1
fi

# Assert multi-line struct literal inside fn indented at 4 / 8 / 8 / 4 spaces (not 12)
if ! awk '
    $0 == "    let p = Point {" {
        getline l1; getline l2; getline l3;
        if (l1 == "        x: 1," && l2 ~ /^        y: 2,?$/ && l3 == "    }") {
            found = 1
        }
    }
    END { exit(found ? 0 : 1) }
' "$REG_FMT_FILE"; then
    printf '[FAIL] reg fmt Point expected 8-space field indentation\n' >&2
    cat "$REG_FMT_FILE" >&2
    exit 1
fi

# Assert multi-line struct literal inside continuation + call: 4 / 8 / 12 / 16 / 16 / 12 / 8
if ! awk '
    $0 == "    let x =" {
        getline l1; getline l2; getline l3; getline l4; getline l5; getline l6;
        if (l1 == "        id(" &&
            l2 == "            P {" &&
            l3 == "                a: 1," &&
            l4 == "                b: 2" &&
            l5 == "            }" &&
            l6 == "        )") {
            found = 1
        }
    }
    END { exit(found ? 0 : 1) }
' "$REG_FMT_FILE"; then
    printf '[FAIL] reg fmt continuation/call P indentation mismatch\n' >&2
    cat "$REG_FMT_FILE" >&2
    exit 1
fi

# Assert fmt --check, idempotency, AST equivalence, and execution
"$NURAC_BIN" fmt --check "$REG_FMT_FILE" >"$TMP_DIR/reg_chk.out" 2>"$TMP_DIR/reg_chk.err"
if [ -s "$TMP_DIR/reg_chk.out" ] || [ -s "$TMP_DIR/reg_chk.err" ]; then
    printf '[FAIL] reg fmt --check emitted unexpected output\n' >&2
    exit 1
fi

REG_IDEM_1="$TMP_DIR/reg_idem_1.nura"
REG_IDEM_2="$TMP_DIR/reg_idem_2.nura"
"$NURAC_BIN" fmt --stdout "$REG_FMT_FILE" >"$REG_IDEM_1"
"$NURAC_BIN" fmt --stdout "$REG_FMT_FILE" >"$REG_IDEM_2"
if ! cmp -s "$REG_IDEM_1" "$REG_IDEM_2"; then
    printf '[FAIL] reg fmt idempotency: two --stdout runs differ\n' >&2
    exit 1
fi
case "$UNAME_S" in
    MINGW*|MSYS*|CYGWIN*)
        tr -d '\r' <"$REG_IDEM_1" >"$TMP_DIR/reg_idem_1_lf.nura"
        if ! cmp -s "$TMP_DIR/reg_idem_1_lf.nura" "$REG_FMT_FILE"; then
            printf '[FAIL] reg fmt idempotency: normalized --stdout differs from disk file\n' >&2
            exit 1
        fi
        ;;
    *)
        if ! cmp -s "$REG_IDEM_1" "$REG_FMT_FILE"; then
            printf '[FAIL] reg fmt idempotency: --stdout differs from disk file\n' >&2
            exit 1
        fi
        ;;
esac

REG_AST_AFTER="$TMP_DIR/reg_ast_after.txt"
"$NURAC_BIN" ast "$REG_FMT_FILE" >"$REG_AST_AFTER" 2>"$TMP_DIR/reg_ast_after.err"
if [ -s "$TMP_DIR/reg_ast_after.err" ] || ! cmp -s "$REG_AST_BEFORE" "$REG_AST_AFTER"; then
    printf '[FAIL] reg fmt AST equivalence failed\n' >&2
    exit 1
fi
"$NURAC_BIN" check "$REG_FMT_FILE" >/dev/null 2>"$TMP_DIR/reg_valid_chk.err"
if [ -s "$TMP_DIR/reg_valid_chk.err" ]; then
    printf '[FAIL] reg fmt nurac check emitted stderr\n' >&2
    exit 1
fi
"$NURAC_BIN" run "$REG_FMT_FILE" >"$TMP_DIR/reg_run.out" 2>"$TMP_DIR/reg_run.err"
if [ -s "$TMP_DIR/reg_run.err" ] || [ "$(tr -d '\r\n' <"$TMP_DIR/reg_run.out")" != "6" ]; then
    printf '[FAIL] reg fmt nurac run expected stdout "6"\n' >&2
    cat "$TMP_DIR/reg_run.out" >&2
    cat "$TMP_DIR/reg_run.err" >&2
    exit 1
fi
printf '[PASS] nurac fmt multi-line enum, struct literal, and continuation/call indentation + idempotency\n'

# 9. Syntax-safety check on broken .nura file
printf '==> Testing nurac fmt syntax-safety check on broken .nura file\n'
BROKEN_FILE="$TMP_DIR/broken_fmt_test.nura"
BROKEN_ORIG="$TMP_DIR/broken_orig.nura"
printf 'fn broken( -> i32 {\n\tlet x = 1 +\n}\n' >"$BROKEN_FILE"
cp "$BROKEN_FILE" "$BROKEN_ORIG"

for mode_flag in "" "--check"; do
    BRK_OUT="$TMP_DIR/brk.out"
    BRK_ERR="$TMP_DIR/brk.err"
    rc=0
    if [ -n "$mode_flag" ]; then
        "$NURAC_BIN" fmt "$mode_flag" "$BROKEN_FILE" >"$BRK_OUT" 2>"$BRK_ERR" || rc=$?
    else
        "$NURAC_BIN" fmt "$BROKEN_FILE" >"$BRK_OUT" 2>"$BRK_ERR" || rc=$?
    fi
    if [ "$rc" -ne 1 ]; then
        printf '[FAIL] syntax-safety expected exit 1, got %d\n' "$rc" >&2
        exit 1
    fi
    if ! grep -E -- '-->[[:space:]]+.*:[0-9]+:[0-9]+' "$BRK_ERR" >/dev/null 2>&1 ||
       ! grep -F -- '^' "$BRK_ERR" >/dev/null 2>&1; then
        printf '[FAIL] syntax-safety missing caret diagnostic in stderr\n' >&2
        cat "$BRK_ERR" >&2
        exit 1
    fi
    if ! cmp -s "$BROKEN_ORIG" "$BROKEN_FILE"; then
        printf '[FAIL] syntax-safety modified broken file\n' >&2
        exit 1
    fi
done
printf '[PASS] nurac fmt syntax-safety check (exit 1, caret diagnostic, original bytes untouched)\n'

# 10. Repo-wide format check
printf '==> Running repo-wide format check (nurac fmt --check across std/, examples/, tests/std/, benchmarks/)\n'
REPO_LIST="$TMP_DIR/repo_nura_files.txt"
: >"$REPO_LIST"
for dir in "$STD_DIR" "$EXAMPLES_DIR" "$STD_TESTS_DIR" "$BENCH_DIR"; do
    if [ ! -d "$dir" ]; then
        printf '[FAIL] repo-wide fmt --check missing directory: %s\n' "$dir" >&2
        exit 1
    fi
    for f in "$dir"/*.nura; do
        if [ -f "$f" ]; then
            printf '%s\n' "$f" >>"$REPO_LIST"
        fi
    done
done
FILE_COUNT=$(wc -l <"$REPO_LIST" | tr -d '[:space:]')
if [ "$FILE_COUNT" -lt 10 ]; then
    printf '[FAIL] expected at least 10 .nura files, found %s\n' "$FILE_COUNT" >&2
    exit 1
fi
REPO_FMT_OUT="$TMP_DIR/repo_fmt.out"
REPO_FMT_ERR="$TMP_DIR/repo_fmt.err"
# Check each file explicitly to preserve paths containing spaces cleanly in POSIX sh
while IFS= read -r nura_path; do
    rc=0
    "$NURAC_BIN" fmt --check "$nura_path" >"$REPO_FMT_OUT" 2>"$REPO_FMT_ERR" || rc=$?
    if [ "$rc" -ne 0 ] || [ -s "$REPO_FMT_OUT" ] || [ -s "$REPO_FMT_ERR" ]; then
        printf '[FAIL] repo-wide fmt --check failed on %s (rc=%d)\n' "$nura_path" "$rc" >&2
        cat "$REPO_FMT_OUT" >&2
        cat "$REPO_FMT_ERR" >&2
        exit 1
    fi
done <"$REPO_LIST"
printf '[PASS] repo-wide nurac fmt --check (%s .nura files)\n' "$FILE_COUNT"

# 11. --release mode tests
printf '==> Testing --release mode (build --release and run --release)\n'
ARENA_DEMO="$EXAMPLES_DIR/arena_demo.nura"
ARENA_EXP="$TMP_DIR/arena_exp.txt"
cat >"$ARENA_EXP" <<'EOF'
arena_used_before=32
arena_used_after_reset=0
arena_used_after_helper=16
window_len=5
slice_sum=50
scaled_len=96
mask=175
arena_demo_ok=true
EOF

ARENA_REL_EXE="$TMP_DIR/arena_demo_rel"
"$NURAC_BIN" build "$ARENA_DEMO" -o "$ARENA_REL_EXE" --release >"$TMP_DIR/arena_b.out" 2>"$TMP_DIR/arena_b.err"
if [ -s "$TMP_DIR/arena_b.err" ] || [ ! -f "$ARENA_REL_EXE" ]; then
    printf '[FAIL] nurac build --release arena_demo failed\n' >&2
    cat "$TMP_DIR/arena_b.err" >&2
    exit 1
fi
(
    cd "$ROOT_DIR"
    "$ARENA_REL_EXE"
) | tr -d '\r' >"$TMP_DIR/arena_exe.out"
if ! cmp -s "$ARENA_EXP" "$TMP_DIR/arena_exe.out"; then
    printf '[FAIL] arena_demo --release exe output mismatch\n' >&2
    cat "$TMP_DIR/arena_exe.out" >&2
    exit 1
fi
(
    cd "$ROOT_DIR"
    "$NURAC_BIN" run "$ARENA_DEMO" --release
) >"$TMP_DIR/arena_run_raw.out" 2>"$TMP_DIR/arena_run.err"
if [ -s "$TMP_DIR/arena_run.err" ]; then
    printf '[FAIL] nurac run --release arena_demo emitted stderr\n' >&2
    cat "$TMP_DIR/arena_run.err" >&2
    exit 1
fi
tr -d '\r' <"$TMP_DIR/arena_run_raw.out" >"$TMP_DIR/arena_run.out"
if ! cmp -s "$ARENA_EXP" "$TMP_DIR/arena_run.out"; then
    printf '[FAIL] nurac run --release arena_demo output mismatch\n' >&2
    cat "$TMP_DIR/arena_run.out" >&2
    exit 1
fi
printf '[PASS] arena_demo.nura build --release & run --release\n'

WORD_COUNT="$EXAMPLES_DIR/word_count.nura"
WORD_COUNT_SAMPLE="$ROOT_DIR/nura_word_count_sample.txt"
rm -f "$WORD_COUNT_SAMPLE"
WC_EXP="$TMP_DIR/wc_exp.txt"
cat >"$WC_EXP" <<'EOF'
lines=3
total_words=9
unique_words=6
count_nura=3
count_arena=2
EOF

WC_REL_EXE="$TMP_DIR/word_count_rel"
(
    cd "$ROOT_DIR"
    "$NURAC_BIN" build "$WORD_COUNT" -o "$WC_REL_EXE" --release
) >"$TMP_DIR/wc_b.out" 2>"$TMP_DIR/wc_b.err"
if [ -s "$TMP_DIR/wc_b.err" ] || [ ! -f "$WC_REL_EXE" ]; then
    printf '[FAIL] nurac build --release word_count failed\n' >&2
    cat "$TMP_DIR/wc_b.err" >&2
    exit 1
fi
(
    cd "$ROOT_DIR"
    "$WC_REL_EXE"
) | tr -d '\r' >"$TMP_DIR/wc_exe.out"
if ! cmp -s "$WC_EXP" "$TMP_DIR/wc_exe.out"; then
    printf '[FAIL] word_count --release exe output mismatch\n' >&2
    cat "$TMP_DIR/wc_exe.out" >&2
    exit 1
fi
if [ -e "$WORD_COUNT_SAMPLE" ]; then
    printf '[FAIL] %s still exists after word_count --release exe\n' "$WORD_COUNT_SAMPLE" >&2
    exit 1
fi
(
    cd "$ROOT_DIR"
    "$NURAC_BIN" run "$WORD_COUNT" --release
) >"$TMP_DIR/wc_run_raw.out" 2>"$TMP_DIR/wc_run.err"
if [ -s "$TMP_DIR/wc_run.err" ]; then
    printf '[FAIL] nurac run --release word_count emitted stderr\n' >&2
    cat "$TMP_DIR/wc_run.err" >&2
    exit 1
fi
tr -d '\r' <"$TMP_DIR/wc_run_raw.out" >"$TMP_DIR/wc_run.out"
if ! cmp -s "$WC_EXP" "$TMP_DIR/wc_run.out"; then
    printf '[FAIL] nurac run --release word_count output mismatch\n' >&2
    cat "$TMP_DIR/wc_run.out" >&2
    exit 1
fi
if [ -e "$WORD_COUNT_SAMPLE" ]; then
    printf '[FAIL] %s still exists after nurac run --release word_count\n' "$WORD_COUNT_SAMPLE" >&2
    exit 1
fi
printf '[PASS] word_count.nura build --release & run --release\n'

# 12. VS Code extension JSON validation
printf '==> Validating VS Code extension JSON files under editors/vscode/\n'
validate_json_file "$VSCODE_DIR/package.json"
validate_json_file "$VSCODE_DIR/language-configuration.json"
validate_json_file "$VSCODE_DIR/syntaxes/nura.tmLanguage.json"
validate_json_file "$VSCODE_DIR/snippets/nura.json"
printf '[PASS] VS Code extension JSON validation (4/4 files)\n'

# 13. Benchmarks check
printf '==> Running benchmarks check (benchmarks/run_benchmarks.sh)\n'
if [ ! -f "$BENCH_DIR/run_benchmarks.sh" ]; then
    printf '[FAIL] missing script: %s\n' "$BENCH_DIR/run_benchmarks.sh" >&2
    exit 1
fi
(
    cd "$ROOT_DIR"
    sh "$BENCH_DIR/run_benchmarks.sh"
)
printf '[PASS] benchmarks/run_benchmarks.sh (exit 0)\n'

# 14. Release packaging check
printf '==> Running release packaging check (build.sh --package)\n'
if [ ! -f "$ROOT_DIR/build.sh" ]; then
    printf '[FAIL] missing script: %s\n' "$ROOT_DIR/build.sh" >&2
    exit 1
fi
(
    cd "$ROOT_DIR"
    sh "$ROOT_DIR/build.sh" --package
)
TAR_PATH=""
for cand_tar in "$DIST_DIR"/nura-0.1.0-alpha-*.tar.gz; do
    if [ -f "$cand_tar" ]; then
        TAR_PATH="$cand_tar"
        break
    fi
done
if [ -z "$TAR_PATH" ]; then
    printf '[FAIL] expected release archive in %s\n' "$DIST_DIR" >&2
    exit 1
fi
TAR_LIST="$TMP_DIR/tar_entries.txt"
tar -tzf "$TAR_PATH" | sed 's|^\./||' >"$TAR_LIST"
case "$UNAME_S" in
    MINGW*|MSYS*|CYGWIN*)
        if ! grep -Eq '^bin/nurac(\.exe)?$' "$TAR_LIST"; then
            printf '[FAIL] archive %s missing bin/nurac(.exe)\n' "$TAR_PATH" >&2
            cat "$TAR_LIST" >&2
            exit 1
        fi
        ;;
    *)
        if ! grep -Fx -- "bin/nurac" "$TAR_LIST" >/dev/null 2>&1; then
            printf '[FAIL] archive %s missing bin/nurac\n' "$TAR_PATH" >&2
            cat "$TAR_LIST" >&2
            exit 1
        fi
        ;;
esac
for req_entry in "std/map.nura" "docs/spec.md" "LICENSE-MIT" "LICENSE-APACHE"; do
    if ! grep -Fx -- "$req_entry" "$TAR_LIST" >/dev/null 2>&1; then
        printf '[FAIL] archive %s missing %s\n' "$TAR_PATH" "$req_entry" >&2
        cat "$TAR_LIST" >&2
        exit 1
    fi
done
printf '[PASS] build.sh --package archive verified (%s)\n' "$TAR_PATH"

# 15. Extracted standalone release archive smoke test (outside repo, no pre-existing build/)
printf '==> Running extracted release archive smoke test\n'
SMOKE_TMP_BASE="${TMPDIR:-/tmp}"
SMOKE_TMP_BASE="${SMOKE_TMP_BASE%/}"
SMOKE_DIR=$(mktemp -d "$SMOKE_TMP_BASE/nura_pkg_smoke.XXXXXX")
tar -xzf "$TAR_PATH" -C "$SMOKE_DIR"

SMOKE_NURAC="$SMOKE_DIR/bin/nurac"
if [ ! -x "$SMOKE_NURAC" ] && [ -x "$SMOKE_DIR/bin/nurac.exe" ]; then
    SMOKE_NURAC="$SMOKE_DIR/bin/nurac.exe"
fi
if [ ! -x "$SMOKE_NURAC" ]; then
    printf '[FAIL] extracted release binary not found in %s/bin\n' "$SMOKE_DIR" >&2
    exit 1
fi
if [ -d "$SMOKE_DIR/build" ]; then
    printf '[FAIL] extracted release archive unexpectedly contains build/\n' >&2
    exit 1
fi

SMOKE_VER_OUT="$TMP_DIR/smoke_ver.out"
SMOKE_VER_ERR="$TMP_DIR/smoke_ver.err"
(
    cd "$SMOKE_DIR"
    "$SMOKE_NURAC" --version
) >"$SMOKE_VER_OUT" 2>"$SMOKE_VER_ERR"
if [ -s "$SMOKE_VER_ERR" ] || [ "$(tr -d '\r\n' <"$SMOKE_VER_OUT")" != "nurac 0.1.0-alpha" ]; then
    printf '[FAIL] extracted archive --version unexpected output\n' >&2
    cat "$SMOKE_VER_OUT" >&2
    cat "$SMOKE_VER_ERR" >&2
    exit 1
fi

SMOKE_FMT_OUT="$TMP_DIR/smoke_fmt.out"
SMOKE_FMT_ERR="$TMP_DIR/smoke_fmt.err"
(
    cd "$SMOKE_DIR"
    "$SMOKE_NURAC" fmt --check "examples/word_count.nura" "std/map.nura"
) >"$SMOKE_FMT_OUT" 2>"$SMOKE_FMT_ERR"
if [ -s "$SMOKE_FMT_OUT" ] || [ -s "$SMOKE_FMT_ERR" ]; then
    printf '[FAIL] extracted archive fmt --check failed\n' >&2
    cat "$SMOKE_FMT_OUT" >&2
    cat "$SMOKE_FMT_ERR" >&2
    exit 1
fi

SMOKE_RUN_RAW="$TMP_DIR/smoke_run_raw.out"
SMOKE_RUN_OUT="$TMP_DIR/smoke_run.out"
SMOKE_RUN_ERR="$TMP_DIR/smoke_run.err"
(
    cd "$SMOKE_DIR"
    "$SMOKE_NURAC" run --release "examples/word_count.nura"
) >"$SMOKE_RUN_RAW" 2>"$SMOKE_RUN_ERR"
if [ -s "$SMOKE_RUN_ERR" ]; then
    printf '[FAIL] extracted archive run --release word_count emitted stderr\n' >&2
    cat "$SMOKE_RUN_ERR" >&2
    exit 1
fi
tr -d '\r' <"$SMOKE_RUN_RAW" >"$SMOKE_RUN_OUT"
if ! cmp -s "$WC_EXP" "$SMOKE_RUN_OUT"; then
    printf '[FAIL] extracted archive run --release word_count output mismatch\n' >&2
    cat "$SMOKE_RUN_OUT" >&2
    exit 1
fi
if [ -e "$SMOKE_DIR/nura_word_count_sample.txt" ]; then
    printf '[FAIL] extracted archive left nura_word_count_sample.txt behind\n' >&2
    exit 1
fi
rm -rf "$SMOKE_DIR"
SMOKE_DIR=""
printf '[PASS] extracted release archive smoke test (--version, fmt --check, run --release word_count.nura)\n'

printf 'All tooling tests passed.\n'
