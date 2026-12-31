# Contributing to Nura

Thank you for your interest in contributing to **Nura**! This guide explains the repository layout, compiler C99 hygiene rules, formatting requirements, and verification steps.

---

## Repository Architecture

| Path | Responsibility |
| :--- | :--- |
| `compiler/nura.h` | Shared AST, token, diagnostic, semantic, driver, and formatter declarations |
| `compiler/diag.c` | `CompilerArena`, `SourceFile` raw-byte reader, and `--> file:line:col` caret diagnostics |
| `compiler/lexer.c` | Lexical analyzer (20 keywords, nestable `/* ... */` comments, newline-aware tokens) |
| `compiler/parser.c` | Recursive-descent + Pratt expression parser |
| `compiler/ast_print.c` | Canonical AST printer (`nurac ast`) |
| `compiler/loader.c` | Relative & `std/` module resolver, cycle detector, and post-order AST merger |
| `compiler/sema.c` | Type checker, intrinsic checker, write-summary tracker, and arena escape analyzer |
| `compiler/codegen_c.c` | Portable C99 code generator (`NuraStr`, `NuraArena`, LIFO teardown, bounds traps) |
| `compiler/driver.c` | Host C compiler discovery, native compilation (`--release`), and isolated test runner |
| `compiler/fmt.c` | Comment-preserving canonical formatter (`nurac fmt`, `--check`, `--stdout`) |
| `compiler/main.c` | CLI entrypoint (`lex`, `ast`, `check`, `emit`, `build`, `run`, `test`, `fmt`) |
| `std/` | Pure-Nura standard library (`arena.nura`, `str.nura`, `vec.nura`, `map.nura`, `io.nura`) |
| `examples/` | Runnable example programs (`hello.nura`, `arena_demo.nura`, `word_count.nura`, etc.) |
| `benchmarks/` | Reproducible Nura-vs-C99 benchmarks (`arena_tree`, `map_bench`) |
| `tests/` | Automated subsystem test suites (`test_frontend`, `test_compiler`, `test_stdlib`, `test_tooling` `.ps1`/`.sh`) & `tests/std/` unit tests |
| `editors/vscode/` | Zero-build VS Code language extension |

---

## Strict C99 Compiler Rules

All changes in `compiler/` must adhere to these non-negotiable standards:

1. **Permitted C Standard Library Headers ONLY (7 headers):**
   - `<ctype.h>`, `<stdarg.h>`, `<stdbool.h>`, `<stdint.h>`, `<stdio.h>`, `<stdlib.h>`, `<string.h>`
   - Do not introduce POSIX, Win32, or non-standard headers in `compiler/`.
2. **Zero-Warning Strictness:**
   Every `.c` file in `compiler/` and all generated C99 code must compile cleanly with zero warnings under both:
   - **Clang/GCC:** `-std=c99 -Wall -Wextra -Werror -pedantic -Wvla`
   - **MSVC:** `/nologo /TC /std:c11 /W4 /WX /D_CRT_SECURE_NO_WARNINGS`
3. **Portability & Hygiene:**
   - Cast every `char` argument to `<ctype.h>` helpers (`isalpha`, `isdigit`, `isspace`, etc.) to `(unsigned char)`.
   - No VLAs, no C11 anonymous structs/unions, no `strdup`/`_strdup`, and no `_popen`.
   - Free every `CompilerArena`, `SourceFile`, `TokenList`, `LoadedProgram`, and heap buffer on both success and error paths.
   - Leave zero `TODO`, `FIXME`, or stub implementations.
4. **Path Safety:**
   - Always double-quote file and directory paths in PowerShell scripts, POSIX shell scripts, `Makefile`, YAML workflows, and spawned child commands so paths with spaces work reliably.

---

## Code Style & Formatting

- All `.nura` files in `std/`, `examples/`, `tests/std/`, and `benchmarks/` must pass `nurac fmt --check`.
- Before opening a pull request, format modified `.nura` files with:
  ```sh
  ./build/nurac fmt path/to/file.nura
  ```
- Verify formatting across the repository:
  - **Windows (PowerShell):**
    ```powershell
    powershell -ExecutionPolicy Bypass -File "build.ps1" -Test
    ```
  - **Linux / macOS:**
    ```sh
    sh "build.sh" --test
    ```

---

## Running Verification Suites

Run all four subsystem suites individually or through the top-level build script:

### Windows (PowerShell)

```powershell
powershell -ExecutionPolicy Bypass -File "tests/test_frontend.ps1"
powershell -ExecutionPolicy Bypass -File "tests/test_compiler.ps1"
powershell -ExecutionPolicy Bypass -File "tests/test_stdlib.ps1"
powershell -ExecutionPolicy Bypass -File "tests/test_tooling.ps1"
```

### Linux / macOS

```sh
sh "tests/test_frontend.sh"
sh "tests/test_compiler.sh"
sh "tests/test_stdlib.sh"
sh "tests/test_tooling.sh"
```

Also ensure `bash -n` succeeds on any modified `.sh` script.

---

## Pull Request Guidelines

1. Keep changes focused and well-tested; add regression coverage in the appropriate `tests/` suite.
2. Confirm all test suites pass and `nurac fmt --check` exits `0`.
3. Do not include generated `build/` artifacts in commits.
4. By submitting a contribution, you agree that your contribution is dual-licensed under the **MIT License** and **Apache License, Version 2.0**, matching [`LICENSE-MIT`](LICENSE-MIT) and [`LICENSE-APACHE`](LICENSE-APACHE).
