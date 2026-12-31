# Changelog

All notable changes to **Nura** are documented in this file.

## [v0.1.0-alpha] - 2026-12-31

Initial open-source alpha release.

### Compiler
- Implemented pure C99 `CompilerArena`, raw-byte `SourceFile` loader, and caret diagnostic engine (`--> file:line:col`) in `compiler/diag.c`.
- Implemented lexical analyzer (`compiler/lexer.c`) supporting 20 reserved keywords, decimal/hex (`0x`)/binary (`0b`)/float/string/char literals, nestable `/* ... */` block comments, and newline-aware statement boundaries.
- Implemented recursive-descent + Pratt expression parser (`compiler/parser.c`) and canonical AST printer (`compiler/ast_print.c`) powering `nurac lex` and `nurac ast`.
- Implemented recursive multi-file `import` loader (`compiler/loader.c`) with path normalization, diamond deduplication, circular-import cycle traces, deterministic post-order AST merging, and `std/` module resolution (`NURA_STD_PATH`, upward parent walk, `./std/`, and executable-relative `std/`).
- Implemented static type checker (`compiler/sema.c`) enforcing `let`/`var` mutability, contextual literal inference, definite-return checking, struct value-cycle detection, `extern fn` C ABI validation, and built-in intrinsics (`size_of`, `str_from_parts`, `mem_copy`, `assert*`, `eprint*`, `io_*_raw`, `exit_code`, and `arena_*`/`str_*`/`print_*`).
- Implemented portable C99 backend (`compiler/codegen_c.c`) and cross-platform native driver (`compiler/driver.c`) supporting `nurac check`, `nurac emit`, `nurac build`, and `nurac run` with `--release` optimization (`-O2` / `/O2`) and `--keep-c`.

### Memory Safety
- Added first-class lexically scoped `arena name { ... }` blocks backed by a chained chunked bump allocator (`NuraArena`) with deterministic LIFO teardown across normal block exit, early `return`, `break`, and `continue`.
- Added compile-time escape and alias analysis (`origin_depth` and interprocedural `FnWriteSummary`) rejecting returns or outer-scope assignments of pointers, slices, `str`, or reference-carrying structs backed by inner arenas or local stack variables, while allowing caller-owned `*Arena` allocations.
- Added runtime bounds checks on slice indexing/slicing and `str_from_parts` / `mem_copy` argument validation.

### Standard Library
- Shipped five zero-dependency pure-Nura modules under `std/`:
  - `std/arena.nura` — typed arena allocation, byte copying, usage tracking, and reset helpers.
  - `std/str.nura` — string inspection, zero-copy trimming/slicing, arena transforms, `INT64_MIN`-safe integer parsing/formatting, and `StrBuilder`.
  - `std/vec.nura` — arena-backed `VecU8`, `VecI64`, `VecStr`, `str_split`, and `str_join`.
  - `std/map.nura` — FNV-1a open-addressing hash maps (`MapStrI64`, `MapStrStr`) with tombstones and automatic rehashing.
  - `std/io.nura` — stdout/stderr printing and pure-C99 file I/O (`io_read_file`, `io_write_file`, `io_file_exists`, `io_remove_file`, `io_read_lines`).
- Added 25 native unit tests in `tests/std/` and `examples/word_count.nura`.

### Tooling
- Added isolated `nurac test` runner discovering `fn test_*()` functions, supporting `--filter <substr>` and `--keep-c`, and executing each test case in a separate child process.
- Added canonical, comment-preserving source formatter (`nurac fmt`, `--check`, `--stdout`) in `compiler/fmt.c` with syntax-safety validation, unary/binary spacing disambiguation, and idempotency/AST-equivalence guarantees.
- Added cross-platform build, test, and release packaging scripts (`build.ps1`, `build.sh`, `Makefile`), community docs (`CONTRIBUTING.md`, `SECURITY.md`, issue/PR templates), and GitHub Actions CI & release workflows.

### Editor Support & Benchmarks
- Added zero-build VS Code language extension in `editors/vscode/` (TextMate grammar with recursive block comments, language configuration, and snippets).
- Added reproducible Nura-vs-C99 benchmarks (`benchmarks/arena_tree`, `benchmarks/map_bench`) with automated checksum-parity runners.
