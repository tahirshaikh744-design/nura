#!/usr/bin/env sh
# Nura v0.1.0-alpha Honest, Reproducible Benchmark Runner (POSIX sh)
set -eu

BENCH_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
ROOT_DIR=$(CDPATH= cd -- "$BENCH_DIR/.." && pwd)
COMPILER_DIR="$ROOT_DIR/compiler"
BUILD_DIR="$ROOT_DIR/build"
BENCH_BUILD_DIR="$BUILD_DIR/bench"
NURAC_BIN="$BUILD_DIR/nurac"

cleanup() {
    rm -rf "$BENCH_BUILD_DIR"
}
trap cleanup EXIT INT TERM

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
rm -rf "$BENCH_BUILD_DIR"
mkdir -p "$BENCH_BUILD_DIR"

if [ ! -x "$NURAC_BIN" ]; then
    printf '==> Building nurac (release) with %s\n' "$COMPILER"
    if [ -f "$COMPILER_DIR/fmt.c" ]; then
        "$COMPILER" -O2 -std=c99 -Wall -Wextra -Werror -pedantic -Wvla \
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
        "$COMPILER" -O2 -std=c99 -Wall -Wextra -Werror -pedantic -Wvla \
            -o "$NURAC_BIN" \
            "$COMPILER_DIR/diag.c" \
            "$COMPILER_DIR/lexer.c" \
            "$COMPILER_DIR/parser.c" \
            "$COMPILER_DIR/ast_print.c" \
            "$COMPILER_DIR/loader.c" \
            "$COMPILER_DIR/sema.c" \
            "$COMPILER_DIR/codegen_c.c" \
            "$COMPILER_DIR/driver.c" \
            "$COMPILER_DIR/main.c"
    fi
fi

TIMER_MODE="sec"
if command -v python3 >/dev/null 2>&1; then
    TIMER_MODE="python3"
elif command -v perl >/dev/null 2>&1 && perl -MTime::HiRes -e 1 >/dev/null 2>&1; then
    TIMER_MODE="perl"
else
    ns_probe=$(date +%s%N 2>/dev/null || true)
    case "$ns_probe" in
        ''|*[!0-9]*)
            TIMER_MODE="sec"
            ;;
        *)
            TIMER_MODE="date_ns"
            ;;
    esac
fi

run_timed_ms() {
    out_file="$1"
    err_file="$2"
    shift 2

    if [ "$TIMER_MODE" = "python3" ]; then
        python3 - "$out_file" "$err_file" "$@" <<'PY'
import subprocess
import sys
import time

out_path = sys.argv[1]
err_path = sys.argv[2]
cmd = sys.argv[3:]

t0 = time.perf_counter()
proc = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
t1 = time.perf_counter()

with open(out_path, "wb") as f_out:
    f_out.write(proc.stdout)
with open(err_path, "wb") as f_err:
    f_err.write(proc.stderr)

if proc.returncode != 0:
    sys.exit(proc.returncode)

print(f"{(t1 - t0) * 1000.0:.2f}")
PY
        return $?
    elif [ "$TIMER_MODE" = "perl" ]; then
        perl -MTime::HiRes=time -e '
            my ($out_p, $err_p, @cmd) = @ARGV;
            my $t0 = time();
            my $pid = fork();
            die "fork failed" unless defined $pid;
            if ($pid == 0) {
                open STDOUT, ">", $out_p or die $!;
                open STDERR, ">", $err_p or die $!;
                exec @cmd or die $!;
            }
            waitpid($pid, 0);
            my $rc = $? >> 8;
            my $t1 = time();
            exit($rc) if $rc != 0;
            printf("%.2f\n", ($t1 - $t0) * 1000.0);
        ' "$out_file" "$err_file" "$@"
        return $?
    elif [ "$TIMER_MODE" = "date_ns" ]; then
        t0=$(date +%s%N)
        "$@" >"$out_file" 2>"$err_file" || return $?
        t1=$(date +%s%N)
        awk -v t0="$t0" -v t1="$t1" 'BEGIN { printf "%.2f\n", (t1 - t0) / 1000000.0 }'
        return 0
    else
        t0=$(date +%s)
        "$@" >"$out_file" 2>"$err_file" || return $?
        t1=$(date +%s)
        awk -v t0="$t0" -v t1="$t1" 'BEGIN { printf "%.2f\n", (t1 - t0) * 1000.0 }'
        return 0
    fi
}

file_size_kb() {
    bytes=$(wc -c < "$1" | tr -d '[:space:]')
    awk -v b="$bytes" 'BEGIN { printf "%.1f", b / 1024.0 }'
}

normalize_file() {
    tr -d '\r' < "$1" | awk '
        /^[[:space:]]*$/ {
            blanks[++nb] = $0
            next
        }
        {
            for (i = 1; i <= nb; i++) {
                print blanks[i]
            }
            nb = 0
            print
        }
    '
}

measure_benchmark() {
    label="$1"
    out_store="$2"
    shift 2

    warm_out="$BENCH_BUILD_DIR/warm.out"
    warm_err="$BENCH_BUILD_DIR/warm.err"
    if ! run_timed_ms "$warm_out" "$warm_err" "$@" >/dev/null; then
        printf '[FAIL] %s: warmup failed\n' "$label" >&2
        cat "$warm_err" >&2
        exit 1
    fi
    if [ -s "$warm_err" ]; then
        printf '[FAIL] %s: warmup emitted stderr\n' "$label" >&2
        cat "$warm_err" >&2
        exit 1
    fi
    normalize_file "$warm_out" > "$out_store"

    times_file="$BENCH_BUILD_DIR/times.txt"
    : > "$times_file"
    i=1
    while [ "$i" -le 5 ]; do
        run_out="$BENCH_BUILD_DIR/run.out"
        run_err="$BENCH_BUILD_DIR/run.err"
        if ! elapsed=$(run_timed_ms "$run_out" "$run_err" "$@"); then
            printf '[FAIL] %s: run %d failed\n' "$label" "$i" >&2
            cat "$run_err" >&2
            exit 1
        fi
        if [ -s "$run_err" ]; then
            printf '[FAIL] %s: run %d emitted stderr\n' "$label" "$i" >&2
            cat "$run_err" >&2
            exit 1
        fi
        run_norm="$BENCH_BUILD_DIR/run_norm.out"
        normalize_file "$run_out" > "$run_norm"
        if ! cmp -s "$out_store" "$run_norm"; then
            printf '[FAIL] %s: non-deterministic output on run %d\n' "$label" "$i" >&2
            cat "$out_store" >&2
            cat "$run_norm" >&2
            exit 1
        fi
        printf '%s\n' "$elapsed" >> "$times_file"
        i=$((i + 1))
    done

    sort -n "$times_file" | sed -n '3p'
}

ARENA_NURA="$BENCH_DIR/arena_tree.nura"
ARENA_C="$BENCH_DIR/arena_tree.c"
MAP_NURA="$BENCH_DIR/map_bench.nura"
MAP_C="$BENCH_DIR/map_bench.c"

ARENA_NURA_EXE="$BENCH_BUILD_DIR/arena_tree_nura"
ARENA_C_EXE="$BENCH_BUILD_DIR/arena_tree_c"
MAP_NURA_EXE="$BENCH_BUILD_DIR/map_bench_nura"
MAP_C_EXE="$BENCH_BUILD_DIR/map_bench_c"

printf '==> Compiling benchmarks (--release / -O2)\n'
(
    cd "$ROOT_DIR"
    "$NURAC_BIN" build "$ARENA_NURA" -o "$ARENA_NURA_EXE" --release
    "$NURAC_BIN" build "$MAP_NURA" -o "$MAP_NURA_EXE" --release
)

cc_out="$BENCH_BUILD_DIR/cc.out"
cc_err="$BENCH_BUILD_DIR/cc.err"
"$COMPILER" -O2 -std=c99 -Wall -Wextra -Werror -pedantic -Wvla -o "$ARENA_C_EXE" "$ARENA_C" >"$cc_out" 2>"$cc_err"
if [ -s "$cc_out" ] || [ -s "$cc_err" ]; then
    printf '[FAIL] arena_tree.c strict -O2 compile emitted warnings\n' >&2
    cat "$cc_out" >&2
    cat "$cc_err" >&2
    exit 1
fi

"$COMPILER" -O2 -std=c99 -Wall -Wextra -Werror -pedantic -Wvla -o "$MAP_C_EXE" "$MAP_C" >"$cc_out" 2>"$cc_err"
if [ -s "$cc_out" ] || [ -s "$cc_err" ]; then
    printf '[FAIL] map_bench.c strict -O2 compile emitted warnings\n' >&2
    cat "$cc_out" >&2
    cat "$cc_err" >&2
    exit 1
fi

SZ_ARENA_NURA=$(file_size_kb "$ARENA_NURA_EXE")
SZ_ARENA_C=$(file_size_kb "$ARENA_C_EXE")
SZ_MAP_NURA=$(file_size_kb "$MAP_NURA_EXE")
SZ_MAP_C=$(file_size_kb "$MAP_C_EXE")

printf '==> Running 1 warm-up + 5 timed runs per benchmark\n'
OUT_ARENA_NURA="$BENCH_BUILD_DIR/out_arena_nura.txt"
OUT_ARENA_MALLOC="$BENCH_BUILD_DIR/out_arena_malloc.txt"
OUT_ARENA_C_ARENA="$BENCH_BUILD_DIR/out_arena_c_arena.txt"
OUT_MAP_NURA="$BENCH_BUILD_DIR/out_map_nura.txt"
OUT_MAP_C="$BENCH_BUILD_DIR/out_map_c.txt"

MS_ARENA_NURA=$(measure_benchmark "arena_tree (Nura)" "$OUT_ARENA_NURA" "$ARENA_NURA_EXE")
MS_ARENA_MALLOC=$(measure_benchmark "arena_tree (C99 malloc/free)" "$OUT_ARENA_MALLOC" "$ARENA_C_EXE")
MS_ARENA_C_ARENA=$(measure_benchmark "arena_tree (C99 arena)" "$OUT_ARENA_C_ARENA" "$ARENA_C_EXE" arena)

if ! cmp -s "$OUT_ARENA_NURA" "$OUT_ARENA_MALLOC" || ! cmp -s "$OUT_ARENA_NURA" "$OUT_ARENA_C_ARENA"; then
    printf '[FAIL] Checksum mismatch in arena_tree!\n' >&2
    cat "$OUT_ARENA_NURA" >&2
    cat "$OUT_ARENA_MALLOC" >&2
    cat "$OUT_ARENA_C_ARENA" >&2
    exit 1
fi
if ! grep -E '^checksum=[0-9]+$' "$OUT_ARENA_NURA" >/dev/null 2>&1 || ! grep -F 'iterations=30' "$OUT_ARENA_NURA" >/dev/null 2>&1; then
    printf '[FAIL] Unexpected arena_tree output format\n' >&2
    cat "$OUT_ARENA_NURA" >&2
    exit 1
fi

MS_MAP_NURA=$(measure_benchmark "map_bench (Nura)" "$OUT_MAP_NURA" "$MAP_NURA_EXE")
MS_MAP_C=$(measure_benchmark "map_bench (C99)" "$OUT_MAP_C" "$MAP_C_EXE")

if ! cmp -s "$OUT_MAP_NURA" "$OUT_MAP_C"; then
    printf '[FAIL] Checksum mismatch in map_bench!\n' >&2
    cat "$OUT_MAP_NURA" >&2
    cat "$OUT_MAP_C" >&2
    exit 1
fi
if ! grep -F 'len=15000' "$OUT_MAP_NURA" >/dev/null 2>&1 || ! grep -E '^checksum=[0-9]+$' "$OUT_MAP_NURA" >/dev/null 2>&1; then
    printf '[FAIL] Unexpected map_bench output format\n' >&2
    cat "$OUT_MAP_NURA" >&2
    exit 1
fi

ARENA_CHECKSUM=$(sed -n 's/^checksum=//p' "$OUT_ARENA_NURA")
MAP_CHECKSUM=$(sed -n 's/^checksum=//p' "$OUT_MAP_NURA")

printf '\n'
printf '| Benchmark | Implementation | Median Time (ms) | Binary Size (KB) | Checksum |\n'
printf '| :--- | :--- | ---: | ---: | :--- |\n'
printf '| arena_tree | Nura (--release) | %s | %s | %s (PASS) |\n' "$MS_ARENA_NURA" "$SZ_ARENA_NURA" "$ARENA_CHECKSUM"
printf '| arena_tree | C99 malloc/free (-O2) | %s | %s | %s (PASS) |\n' "$MS_ARENA_MALLOC" "$SZ_ARENA_C" "$ARENA_CHECKSUM"
printf '| arena_tree | C99 arena (-O2) | %s | %s | %s (PASS) |\n' "$MS_ARENA_C_ARENA" "$SZ_ARENA_C" "$ARENA_CHECKSUM"
printf '| map_bench | Nura (--release) | %s | %s | %s (PASS) |\n' "$MS_MAP_NURA" "$SZ_MAP_NURA" "$MAP_CHECKSUM"
printf '| map_bench | C99 (-O2) | %s | %s | %s (PASS) |\n' "$MS_MAP_C" "$SZ_MAP_C" "$MAP_CHECKSUM"
printf '\n'
printf 'All benchmark checksums verified 100%% identical.\n'
