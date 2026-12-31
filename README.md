# Nura

**Nura** is a statically typed, arena-first systems programming language that compiles to portable standard C99 with zero external runtime dependencies.

Nura pairs C-like simplicity and direct C library interoperability with region-based (`arena`) memory management—providing predictable bump-pointer allocation and deterministic bulk teardown without tracing garbage collection, per-object `malloc`/`free` bookkeeping, or lifetime annotations.

---

## Overview & Status (`v0.1.0-alpha`)

`nurac` is implemented in strict standard C99 (`<ctype.h>`, `<stdarg.h>`, `<stdbool.h>`, `<stdint.h>`, `<stdio.h>`, `<stdlib.h>`, `<string.h>`) with zero external dependencies and compiles cleanly under Clang, GCC, and MSVC.

- **Compiler:** Caret diagnostics (`--> file:line:col`), lexer with nestable `/* ... */` comments and newline-aware statements, recursive-descent + Pratt parser, AST printer, multi-file `import` & `std/` resolver with cycle detection, static type checker, and portable C99 code generator (`NuraStr`, `NuraArena`, runtime bounds checks, `extern fn` C ABI).
- **Memory Safety:** Scoped `arena name { ... }` blocks with deterministic LIFO teardown across fallthrough, `return`, `break`, and `continue`, plus compile-time escape and alias analysis preventing inner-arena pointers, slices, `str`, and reference-carrying structs from escaping to outer scopes.
- **Standard Library:** Five pure-Nura modules (`std/arena.nura`, `std/str.nura`, `std/vec.nura`, `std/map.nura`, `std/io.nura`) backed by 25 native unit tests.
- **Tooling:** Isolated `nurac test` runner (`--filter`, `--keep-c`), canonical comment-preserving `nurac fmt` formatter (`--check`, `--stdout`), `--release` optimization (`-O2` / `/O2`), VS Code extension, Nura-vs-C99 benchmarks, and cross-platform packaging scripts.

### Current Limitations (`v0.1.0-alpha`)

- Alpha release; syntax, standard library APIs, and diagnostics may evolve before `v1.0`.
- No generics/parametric polymorphism, closures, traits/interfaces, incremental compilation, or package manager yet.

---

## Why Arena-First + Clean C99?

1. **Deterministic Memory Lifetimes:** Instead of tracking every individual heap allocation or running a tracing garbage collector, Nura makes scoped arenas (`arena scratch { ... }`) and `*Arena` parameters first-class constructs. Allocations bump a pointer in `O(1)` and free together in LIFO order when the arena scope exits, while compile-time escape analysis catches dangling pointers.
2. **Portable C99 Target:** Emitting standard C99 lets Nura target any platform with a C compiler while keeping generated code inspectable, debuggable, and easy to integrate into existing C builds.
3. **Direct C Interop:** Declare C functions with `extern fn` using fixed-width types (`i32`, `u64`, `f64`, `*T`, `*u8`), converting Nura `str` slices to NUL-terminated C strings with `str_cstr(&mem, s)`.

---

## Nura Syntax Preview

```nura
extern fn puts(msg: *u8) -> i32

struct Vec2 {
    x: f64
    y: f64
}

enum Mode {
    Fast,
    Precise,
}

fn scale_sum(values: []i32, factor: i32) -> i64 {
    var acc: i64 = 0
    for i in 0..values.len {
        acc += (values[i] * factor) as i64
    }
    return acc
}

fn main() -> i32 {
    let raw: [4]i32 = [1, 2, 3, 4]

    arena scratch {
        let p = Vec2 { x: 3.0, y: 4.0 }
        let ptr: *Vec2 = &p
        let slice: []i32 = raw[0..4]
        let total = scale_sum(slice, 2)

        if Mode::Fast == Mode::Fast && (*ptr).x > 0.0 && total == 20 {
            puts(str_cstr(&scratch, "Nura arena scope ready"))
            print_i64(total)
            println_str("")
            return 0
        }
    }

    return 1
}
```

---

## Quick Start & Build System

### Windows (PowerShell)

```powershell
powershell -ExecutionPolicy Bypass -File "build.ps1"            # Build build\nurac.exe (strict warnings as errors)
powershell -ExecutionPolicy Bypass -File "build.ps1" -Release   # Build optimized build\nurac.exe (/O2 or -O2)
powershell -ExecutionPolicy Bypass -File "build.ps1" -Test      # Run all test suites + repo-wide fmt --check
powershell -ExecutionPolicy Bypass -File "build.ps1" -Package   # Create build\dist\nura-0.1.0-alpha-windows-x64.zip
```

Run individual subsystem suites directly:

```powershell
powershell -ExecutionPolicy Bypass -File "tests/test_frontend.ps1"
powershell -ExecutionPolicy Bypass -File "tests/test_compiler.ps1"
powershell -ExecutionPolicy Bypass -File "tests/test_stdlib.ps1"
powershell -ExecutionPolicy Bypass -File "tests/test_tooling.ps1"
```

### Linux / macOS (POSIX Shell & Makefile)

```sh
sh "build.sh"              # Build build/nurac (strict -std=c99 -Wall -Wextra -Werror -pedantic -Wvla)
sh "build.sh" --release    # Build optimized build/nurac (-O2)
sh "build.sh" --test       # Run all test suites + repo-wide fmt --check
sh "build.sh" --package    # Create build/dist/nura-0.1.0-alpha-<os>-<arch>.tar.gz
```

Equivalent `Makefile` targets: `make`, `make release`, `make test`, `make fmt-check`, `make bench`, `make package`, `make clean`.

---

## `nurac` CLI Reference

```text
nurac lex <file.nura>
nurac ast <file.nura>
nurac check <file.nura>
nurac emit <file.nura> [-o <out.c>]
nurac build <file.nura> -o <out_exe> [--release] [--keep-c]
nurac run <file.nura> [--release] [--keep-c]
nurac test <file1.nura> [file2.nura ...] [--filter <substr>] [--keep-c]
nurac fmt [--check | --stdout] <file1.nura> [file2.nura ...]
nurac --version
nurac --help
```

| Command | Purpose |
| :--- | :--- |
| `lex <file.nura>` | Print the token stream with `(line:col)` source spans |
| `ast <file.nura>` | Parse and print the canonical AST |
| `check <file.nura>` | Resolve `import`s (including `std/`), type-check, and run arena escape analysis |
| `emit <file.nura> [-o <out.c>]` | Emit portable C99 source to `<out.c>` or `stdout` |
| `build <file.nura> -o <out_exe> [--release] [--keep-c]` | Compile `.nura` via C99 to a native executable (`--release` adds `-O2` / `/O2`) |
| `run <file.nura> [--release] [--keep-c]` | Compile and execute immediately, forwarding stdout and exit code (`--release` adds `-O2` / `/O2`) |
| `test <files...> [--filter <substr>] [--keep-c]` | Discover `fn test_*()` functions and run each in an isolated child process |
| `fmt [--check \| --stdout] <files...>` | Format `.nura` source canonically (preserving comments; `--check` for CI; `--stdout` for single-file preview) |
| `--version` / `--help` | Print `nurac 0.1.0-alpha` or CLI usage |

Common examples:

```sh
./build/nurac check "examples/import_demo.nura"
./build/nurac build "examples/arena_demo.nura" -o "build/arena_demo" --release
./build/nurac run "examples/word_count.nura" --release
./build/nurac test "tests/std/test_arena.nura" "tests/std/test_str.nura" "tests/std/test_vec.nura" "tests/std/test_map.nura" "tests/std/test_io.nura"
./build/nurac test "tests/std/test_str.nura" --filter parse
./build/nurac fmt --check "std/map.nura" "examples/hello.nura"
```

---

## Standard Library (`std/`)

| Module | Key Types & Functions |
| :--- | :--- |
| `std/arena.nura` | `arena_alloc_zero`, `arena_alloc_u8`, `arena_alloc_i64`, `arena_alloc_str`, `arena_copy_bytes`, `arena_bytes_used`, `arena_clear` |
| `std/str.nura` | `ParseI64Result`, `StrBuilder`, `str_is_empty`, `str_starts_with`, `str_ends_with`, `str_index_of`, `str_last_index_of`, `str_count`, `str_cmp`, `str_is_space`, `str_trim_left`, `str_trim_right`, `str_trim`, `str_substr`, `str_clone`, `str_concat`, `str_repeat`, `str_to_upper`, `str_to_lower`, `str_replace_all`, `str_parse_i64`, `i64_to_str`, `u64_to_hex`, `sb_*` |
| `std/vec.nura` | `VecU8`, `VecI64`, `VecStr`, `vec_u8_*`, `vec_i64_*`, `vec_str_*`, `str_split`, `str_join` |
| `std/map.nura` | `MapSlotState`, `MapEntryI64`, `MapGetI64`, `MapStrI64`, `MapEntryStr`, `MapGetStr`, `MapStrStr`, `fnv1a_hash`, `map_i64_*`, `map_str_*` |
| `std/io.nura` | `IoReadResult`, `IoLinesResult`, `io_print`, `io_println`, `io_eprint`, `io_eprintln`, `io_read_file`, `io_write_file`, `io_file_exists`, `io_remove_file`, `io_read_lines` |

`std/` resolution checks `NURA_STD_PATH`, walks up `0..8` directories from the importing file, checks `./std/`, and checks `<exe_dir>/std/` and `<exe_dir>/../std/`. See [`docs/spec.md`](docs/spec.md) for the full specification.

---

## Benchmarks (Measured Nura vs. C99)

Measured on real hardware with `benchmarks/run_benchmarks.ps1` (1 warm-up + 5 timed runs per binary; median wall-clock time):

- **CPU:** `Intel(R) Core(TM) i3-8100 CPU @ 3.60GHz`
- **OS:** `Microsoft Windows 10 Pro (10.0.19045, 64-bit)`
- **C Compiler:** `MSVC 19.51.36248 for x64` (`cl.exe /O2` for both `nurac build --release` and C99 baselines)

| Benchmark | Implementation | Median Time (ms) | Binary Size (KB) | Checksum |
| :--- | :--- | ---: | ---: | :--- |
| `arena_tree` (depth 15, 30 iters) | Nura (`--release`) | 48.74 | 141.0 | `687193784175` (PASS) |
| `arena_tree` (depth 15, 30 iters) | C99 `malloc`/`free` (`-O2`) | 207.97 | 138.5 | `687193784175` (PASS) |
| `arena_tree` (depth 15, 30 iters) | C99 manual arena (`-O2`) | 46.42 | 138.5 | `687193784175` (PASS) |
| `map_bench` (20k ins, 60k get, 5k rm) | Nura (`--release`) | 26.10 | 147.5 | `10709641641` (PASS) |
| `map_bench` (20k ins, 60k get, 5k rm) | C99 (`-O2`) | 24.99 | 142.5 | `10709641641` (PASS) |

Reproduce locally:

```powershell
powershell -ExecutionPolicy Bypass -File "benchmarks/run_benchmarks.ps1"
```

```sh
sh "benchmarks/run_benchmarks.sh"
```

---

## VS Code Language Extension (`editors/vscode/`)

A zero-build VS Code extension providing `.nura` syntax highlighting (including nestable `/* ... */` block comments), bracket matching, indentation rules, and code snippets (`fn`, `main`, `arena`, `struct`, `enum`, `for`, `test`, `importstd`) is included in [`editors/vscode/`](editors/vscode/README.md).

Install locally on Windows (PowerShell):

```powershell
$Dest = Join-Path $env:USERPROFILE ".vscode\extensions\nura-lang"
New-Item -ItemType Directory -Path (Split-Path -Parent "$Dest") -Force | Out-Null
Copy-Item -Path "editors\vscode" -Destination "$Dest" -Recurse -Force
```

Or on Linux / macOS:

```sh
mkdir -p "$HOME/.vscode/extensions"
rm -rf "$HOME/.vscode/extensions/nura-lang"
cp -R "editors/vscode" "$HOME/.vscode/extensions/nura-lang"
```

---

## Repository Layout

```text
.
├── compiler/          # Pure C99 compiler (diag, lexer, parser, ast_print, loader, sema, codegen_c, driver, fmt, main)
├── std/               # Pure-Nura standard library (arena, str, vec, map, io)
├── docs/spec.md       # Nura v0.1 language specification
├── examples/          # Runnable Nura v0.1 examples (hello, arena_demo, math_lib, import_demo, word_count)
├── benchmarks/        # Nura-vs-C99 benchmarks (arena_tree, map_bench) & runner scripts
├── editors/vscode/    # Zero-build VS Code language extension
├── tests/             # Subsystem test runners (test_frontend, test_compiler, test_stdlib, test_tooling) & tests/std/
├── .github/           # CI matrix & tag-release workflows, issue/PR templates
├── build.ps1          # Windows build, test & zip packaging script
├── build.sh           # POSIX build, test & tar.gz packaging script
├── Makefile           # POSIX build/test/bench/package targets
├── CHANGELOG.md       # Release changelog (v0.1.0-alpha)
├── CONTRIBUTING.md    # Architecture & strict C99 contribution guide
├── SECURITY.md        # Vulnerability disclosure policy
├── LICENSE-MIT        # MIT License
└── LICENSE-APACHE     # Apache License, Version 2.0
```

---

## License

Nura is dual-licensed under either of:

- **MIT License** ([`LICENSE-MIT`](LICENSE-MIT))
- **Apache License, Version 2.0** ([`LICENSE-APACHE`](LICENSE-APACHE))

at your option.
