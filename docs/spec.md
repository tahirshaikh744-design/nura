# Nura Language Specification (v0.1)

**Status:** `v0.1.0-alpha` Language Specification

This document defines the lexical structure, EBNF grammar, multi-file and `std/` module resolution, type system, built-in intrinsics, arena memory model and escape-analysis rules, standard library modules (`std/`), C99 interoperability contract, `nurac` CLI / test runner / `--release` behavior, and canonical `nurac fmt` source formatting rules for Nura `v0.1.0-alpha`.

In `v0.1.0-alpha`, `nurac` provides:
- **Frontend:** Diagnostics, lexical analysis, recursive-descent + Pratt parsing, and AST inspection (`lex`, `ast`).
- **Static Analysis & Code Generation:** Multi-file `import` resolution, semantic and arena-escape analysis, portable C99 code generation, and native compilation/execution (`check`, `emit`, `build`, `run`).
- **Standard Library & Test Runner:** `std/` module resolution, low-level/I/O/assertion intrinsics (`size_of`, `str_from_parts`, `mem_copy`, `assert*`, `eprint*`, `io_*_raw`, `exit_code`) with `str`/compound-struct arena escape soundness, the 5-module pure-Nura standard library (`std/`), and the isolated `nurac test` runner.
- **Formatter & Build Tooling:** Canonical comment-preserving source formatter (`nurac fmt` with `--check` and `--stdout`), `--release` optimization mode (`-O2` / `/O2`) for `build` and `run`, zero-build VS Code language extension (`editors/vscode/`), reproducible Nura-vs-C99 benchmarks (`benchmarks/`), cross-platform build/packaging scripts, and GitHub CI/release workflows.

---

## 1. Lexical Rules

### 1.1 Source Encoding & Bounds
- Nura source files are read as raw byte streams (`"rb"` mode) so byte offsets and `(line, col)` source spans remain identical across Windows (`\r\n`) and POSIX (`\n`) hosts.
- Embedded NUL bytes (`0x00`) in source text outside string or character literals are treated as invalid characters and reported as lexical errors rather than premature end-of-file markers.

### 1.2 Whitespace & Newlines
- Horizontal whitespace (`' '`, `'\t'`) and carriage return (`'\r'`) separate tokens without producing tokens.
- Line feeds (`'\n'`, including the `\n` of `\r\n`) produce a `NEWLINE` token:
  - Leading `NEWLINE` tokens before the first real token in a file are skipped.
  - Consecutive `NEWLINE` tokens coalesce into a single `NEWLINE` token.

### 1.3 Comments
- **Single-line comments:** `//` skips all bytes up to (but not consuming) the next `\n` or `EOF`.
- **Nestable block comments:** `/* ... */` supports arbitrary nesting. An opening `/*` sets nesting depth to `1`; every nested `/*` increments depth and every `*/` decrements depth until depth reaches `0`. Line and column counters advance across every byte inside the comment. An unclosed block comment reports a diagnostic anchored at the opening `/*`.

### 1.4 Keywords (20)
The following identifiers are reserved keywords:

```text
fn       extern   struct   enum     let      var      if       else
while    for      in       break    continue return   arena    import
as       true     false    null
```

### 1.5 Identifiers & Primitive Type Names
- Identifiers match `[A-Za-z_][A-Za-z0-9_]*` and must not match any of the 20 keywords.
- Built-in primitive type names (`void`, `bool`, `u8`, `i32`, `i64`, `u32`, `u64`, `f32`, `f64`, `str`, `Arena`) are **not** reserved keywords; they lex as `IDENT` and are recognized contextually in type positions.

### 1.6 Literals

#### Integer Literals
- **Decimal:** `[0-9]+` (parsed into an unsigned 64-bit integer `uint64_t`).
- **Hexadecimal:** `0x[0-9A-Fa-f]+` or `0X[0-9A-Fa-f]+` (at least one hex digit is required).
- **Binary:** `0b[01]+` or `0B[01]+` (at least one binary digit is required; non-binary digits such as `2`–`9` or letters attached directly produce a lexical error).
- Integer literals exceeding `UINT64_MAX` produce an overflow diagnostic.
- Trailing identifier characters (`[A-Za-z_]`) immediately following an integer literal (other than a valid floating-point exponent `e`/`E` on a decimal mantissa) produce a lexical error.

#### Floating-Point Literals
- **Decimal float:** `[0-9]+\.[0-9]+([eE][+-]?[0-9]+)?` or `[0-9]+[eE][+-]?[0-9]+`.
- A `.` after digits only begins a floating-point literal if followed immediately by an ASCII digit `[0-9]`. Consequently, `0..10` lexes cleanly as `INT_LIT(0)`, `DOT_DOT`, `INT_LIT(10)`.
- If an exponent marker (`e` or `E`) is present, an optional `+` or `-` followed by at least one digit `[0-9]+` is required.

#### String Literals
- Enclosed in double quotes `"..."` on a single line.
- Supported escape sequences:
  - `\n` (newline, `0x0A`)
  - `\t` (tab, `0x09`)
  - `\r` (carriage return, `0x0D`)
  - `\"` (double quote, `0x22`)
  - `\\` (backslash, `0x5C`)
  - `\0` (NUL byte, `0x00`)
  - `\'` (single quote, `0x27`)
- Unknown escape sequences report a diagnostic at the `\` character while continuing to scan the literal.
- An unescaped `\n` or `EOF` before the closing `"` reports an unterminated string diagnostic anchored at the opening `"`.

#### Character Literals
- Enclosed in single quotes `'...'`.
- Contains either a single non-quote, non-newline character or one of the supported escape sequences (`\n`, `\t`, `\r`, `\\`, `\'`, `\"`, `\0`).
- Empty literals (`''`), multi-character literals (`'ab'`), unescaped `\n`, or `EOF` before `'` produce a lexical error.

### 1.7 Operators and Punctuation

```text
+    -    *    /    %    &    |    ^    ~    !    =    <    >
+=   -=   *=   /=   ==   !=   <=   >=   &&   ||   <<   >>
->   ::   ..
(    )    {    }    [    ]    ,    :    ;    .
```

### 1.8 Newline-Aware Statement Termination & Continuation
Nura uses optional semicolons with newline-aware termination:
- **Terminators:** Non-block statements (`let`, `var`, assignments, `break`, `continue`, `return`, expression statements) and non-block declarations (`import`, `extern fn`) terminate at `NEWLINE`, `;`, an unconsumed `}`, or `EOF`.
- **Blocks:** Block declarations (`struct`, `enum`, `fn`) and block statements (`if`, `while`, `for`, `arena`, `{ ... }`) terminate at their closing `}`, with optional `NEWLINE` or `;` separators between subsequent items.
- **Line Continuation:** `NEWLINE` tokens are automatically skipped:
  1. Inside `(...)` (grouping, call arguments, parameter lists) and `[...]` (array literals, indexing, slicing).
  2. Inside `{ ... }` bodies (`struct`, `enum`, struct literals, and statement blocks).
  3. Immediately after binary operators, assignment operators (`=`, `+=`, `-=`, `*=`, `/=`), `->`, `,`, `:`, `.`, `::`, `..`, `as`, and unary prefix operators (`-`, `!`, `~`, `&`, `*`).
- **Comma-or-Newline Lists:** Inside `struct { ... }`, `enum { ... }`, and `StructName { ... }`, entries are separated by `,` and/or `NEWLINE`. Empty bodies and trailing commas are permitted; two entries on the same line without `,` produce a syntax error.
- **`if` / `else` Across Newlines:** `NEWLINE` tokens between the `then` block's closing `}` and `else` are skipped, so both `} else {` and `}\nelse {` are valid.
- **Bare `return`:** Immediately after `return`, the parser inspects the raw next token without skipping `NEWLINE`. If that token is `NEWLINE`, `;`, `}`, or `EOF`, `return` has no value; otherwise it parses the return expression.

---

## 2. EBNF Grammar

The grammar below describes the complete Nura v0.1 syntax accepted by `compiler/parser.c`.

```ebnf
Program         = { Sep } { TopDecl { Sep } } EOF ;
Sep             = NEWLINE | ";" ;

TopDecl         = ImportDecl
                | StructDecl
                | EnumDecl
                | ExternFnDecl
                | FnDecl ;

ImportDecl      = "import" STR_LIT StmtEnd ;

StructDecl      = "struct" IDENT "{" { NEWLINE }
                  [ StructField { ItemSep StructField } [ ItemSep ] ]
                  "}" ;
StructField     = IDENT ":" Type ;

EnumDecl        = "enum" IDENT "{" { NEWLINE }
                  [ IDENT { ItemSep IDENT } [ ItemSep ] ]
                  "}" ;

ExternFnDecl    = "extern" "fn" IDENT "(" ParamList ")" [ "->" Type ] StmtEnd ;
FnDecl          = "fn" IDENT "(" ParamList ")" [ "->" Type ] Block ;

ParamList       = [ Param { "," Param } [ "," ] ] ;
Param           = IDENT ":" Type ;

ItemSep         = "," { NEWLINE } | NEWLINE { "," { NEWLINE } } ;
StmtEnd         = NEWLINE | ";" | &"}" | EOF ;

Type            = "*" Type
                | "[" "]" Type
                | "[" INT_LIT "]" Type
                | IDENT ;

Block           = "{" { Sep } { Stmt { Sep } } "}" ;

Stmt            = LetStmt
                | VarStmt
                | IfStmt
                | WhileStmt
                | ForStmt
                | BreakStmt
                | ContinueStmt
                | ReturnStmt
                | ArenaStmt
                | Block
                | AssignOrExprStmt ;

LetStmt         = "let" IDENT [ ":" Type ] "=" Expr StmtEnd ;
VarStmt         = "var" IDENT [ ":" Type ] "=" Expr StmtEnd ;

IfStmt          = "if" ExprNoStructLit Block
                  [ { NEWLINE } "else" ( IfStmt | Block ) ] ;
WhileStmt       = "while" ExprNoStructLit Block ;
ForStmt         = "for" IDENT "in" ExprNoStructLit ".." ExprNoStructLit Block ;

BreakStmt       = "break" StmtEnd ;
ContinueStmt    = "continue" StmtEnd ;
ReturnStmt      = "return" [ Expr ] StmtEnd ;
ArenaStmt       = "arena" IDENT Block ;

AssignOrExprStmt = Expr [ AssignOp Expr ] StmtEnd ;
AssignOp        = "=" | "+=" | "-=" | "*=" | "/=" ;
```

### 2.1 Assignment Lvalue Restriction
When `AssignOrExprStmt` parses an assignment operator (`=`, `+=`, `-=`, `*=`, `/=`), the left-hand expression must be a valid syntactic lvalue:
- Identifier (`x`)
- Field access (`s.field`)
- Index access (`arr[i]`)
- Pointer dereference (`*ptr`)

Any other left-hand expression (such as a literal, call result, binary expression, or slice) produces a diagnostic.

### 2.2 Expression Grammar & Pratt Operator Precedence

Expressions are parsed using Pratt (top-down operator precedence) parsing. Higher binding power binds more tightly.

| Precedence Level | Operators | Category / Associativity | Binding Power (`lbp` / `rbp`) |
| :--- | :--- | :--- | :--- |
| 1 (lowest) | `\|\|` | Logical OR (left) | `10` / `11` |
| 2 | `&&` | Logical AND (left) | `20` / `21` |
| 3 | `\|` | Bitwise OR (left) | `30` / `31` |
| 4 | `^` | Bitwise XOR (left) | `40` / `41` |
| 5 | `&` | Bitwise AND (left) | `50` / `51` |
| 6 | `==`, `!=` | Equality (left) | `60` / `61` |
| 7 | `<`, `<=`, `>`, `>=` | Relational (left) | `70` / `71` |
| 8 | `<<`, `>>` | Bitwise shift (left) | `80` / `81` |
| 9 | `+`, `-` | Additive (left) | `90` / `91` |
| 10 | `*`, `/`, `%` | Multiplicative (left) | `100` / `101` |
| 11 | `as Type` | Postfix type cast (left) | `110` |
| 12 | `-`, `!`, `~`, `&`, `*` | Unary prefix | `rbp = 120` |
| 13 (highest) | `a.b`, `a[i]`, `a[s..e]`, `f(args)` | Postfix access / call | `lbp = 130` |

Primary expressions:

```ebnf
Primary         = INT_LIT
                | FLOAT_LIT
                | STR_LIT
                | CHAR_LIT
                | "true" | "false" | "null"
                | ArrayLit
                | "(" Expr ")"
                | IDENT "::" IDENT
                | IDENT "{" { NEWLINE } [ FieldInit { ItemSep FieldInit } [ ItemSep ] ] "}"   (* when allow_struct_lit = true *)
                | IDENT ;

FieldInit       = IDENT ":" Expr ;
ArrayLit        = "[" [ Expr { "," Expr } [ "," ] ] "]" ;
ArgList         = [ Expr { "," Expr } [ "," ] ] ;
```

Notice that postfix `as Type` (`lbp = 110`) binds looser than unary prefix (`rbp = 120`), so `-x as i64` parses as `(-x) as i64` and `*p as u64` parses as `(*p) as u64`, while binding tighter than binary arithmetic (`-`, `+`, `*`, etc.).

### 2.3 `Ident { field: val }` vs Control-Flow Block Disambiguation
To avoid ambiguity between a struct literal `Point { x: 1, y: 2 }` and a control-flow header followed by a block `if flag { ... }`, the parser tracks a contextual `allow_struct_lit` flag:
- `allow_struct_lit` is set to `false` at the top level of:
  - `if <cond> { ... }` (and `else if <cond> { ... }`)
  - `while <cond> { ... }`
  - `for <var> in <start>..<end> { ... }`
- `allow_struct_lit` is re-enabled (`true`) inside parenthesized subexpressions `(...)`, brackets `[...]`, `let`/`var`/assignment/return expressions, call arguments, and struct literal field initializers.
- Thus `if flag { ... }` unambiguously parses `flag` as an identifier and `{ ... }` as the branch body, while `if (Point { x: 1, y: 2 }).x == 1 { ... }` parses the parenthesized struct literal unambiguously.

---

## 3. Modules & Multi-File Imports

Nura programs can span multiple `.nura` source files and standard library modules using top-level `import` declarations:

```nura
import "math_lib.nura"
import "std/str.nura"
```

### 3.1 Relative Imports (Non-`std/`)
1. **Relative Path Resolution & Normalization:**
   - Each non-`std/` `import "path"` is resolved relative to the directory of the source file containing that `import` declaration.
   - Both `/` and `\` separators are accepted and normalized to `/`, collapsing `.` and resolving `..` segments in pure C99 without OS-specific APIs.
   - Empty import paths (`import ""`), paths with embedded NUL bytes, and Windows drive-relative paths without a root slash (e.g., `C:foo`) are rejected with a diagnostic on the `import` span.
2. **Include-Once Deduplication:**
   - Loaded files are tracked by canonicalized path (case-insensitive ASCII comparison on Windows, exact on POSIX).
   - Diamond imports (e.g., `main.nura` importing `a.nura` and `b.nura`, both importing `shared.nura`) load `shared.nura` exactly once without duplicate-declaration errors.
3. **Cycle Detection:**
   - An active loading stack detects direct (`a -> a`) and transitive (`a -> b -> a`) circular imports and reports a diagnostic pointing at the offending `import` span with the cycle trace.
4. **Post-Order Flat Merge & Span Preservation:**
   - Imported declarations are merged in deterministic post-order (dependencies before dependents) into a single flat program AST with `import` nodes stripped.
   - Every loaded `SourceFile` stays alive until compilation finishes so diagnostics during type checking and arena escape analysis always point to the exact original file, line, and column.

### 3.2 Standard Library (`std/`) Resolution & Priority Order
When an import path (after normalizing `\` to `/`) begins with `"std/"`, `nurac` extracts `<subpath>` after `"std/"` and validates it:
- Empty subpaths (`"std/"`), leading slashes (`"std//..."`), empty path segments (`//`), embedded NUL bytes, and any `.` or `..` traversal segment in `<subpath>` are rejected at the `import` span.
- `nurac` probes candidates in the following exact priority order (selecting the first readable file opened via `"rb"`):
  1. **`NURA_STD_PATH` environment variable:** If set and non-empty, probe `<NURA_STD_PATH>/<subpath>`.
  2. **Importing file directory upward walk:** Starting from the directory of the importing file, probe `<dir>/std/<subpath>`, `<dir>/../std/<subpath>`, and so on upward through `0..8` parent (`..`) hops (9 probes total).
  3. **Current working directory:** Probe `std/<subpath>`.
  4. **Compiler executable directory:** If `argv[0]` contains a directory separator `<exe_dir>`, probe `<exe_dir>/std/<subpath>`, then `<exe_dir>/../std/<subpath>`.
- Resolved `std/<subpath>` modules are tracked both by their `"std/<subpath>"` key and by normalized canonical path so diamond `std/` imports (e.g., `std/map.nura`, `std/vec.nura`, and `std/io.nura` all importing `std/str.nura` and `std/arena.nura`) deduplicate to a single load across mixed relative/absolute paths.
- If no candidate file can be opened, `nurac` emits `could not resolve standard library module 'std/<subpath>'` at the `import` span.

---

## 4. Type System & Semantic Rules

### 4.1 Primitive Types (11)
| Nura Type | Description | Bit Width / Layout |
| :--- | :--- | :--- |
| `void` | Empty return type (default when `-> RetType` is omitted) | `0` |
| `bool` | Boolean (`true` or `false`) | `8`-bit |
| `u8` | Unsigned 8-bit integer / byte | `8`-bit |
| `i32` | Signed 32-bit integer | `32`-bit |
| `i64` | Signed 64-bit integer | `64`-bit |
| `u32` | Unsigned 32-bit integer | `32`-bit |
| `u64` | Unsigned 64-bit integer | `64`-bit |
| `f32` | IEEE-754 single-precision float | `32`-bit |
| `f64` | IEEE-754 double-precision float | `64`-bit |
| `str` | Length-aware byte/UTF-8 string slice (`{ data, len }`) | `{ const uint8_t*, int32_t }` |
| `Arena` | Scoped arena allocator handle (`arena name { ... }`, passed via `*Arena`) | `NuraArena` |

### 4.2 Compound & User-Defined Types
- **Pointer (`*T`):** Non-owning or arena-backed typed memory address (`null` is valid when typed as `*T`).
- **Slice (`[]T`):** Contiguous fat-pointer view `(data, len)` of elements of type `T`, created via `arr[start..end]` or sub-slicing `slice[start..end]`.
- **Fixed Array (`[N]T`):** Contiguous value sequence of `N` (`N > 0`) elements of type `T`.
- **Struct (`struct Name { field: Type, ... }`):** Product type with named fields, constructed via `Name { field: value, ... }`.
- **Enum (`enum Name { VariantA, VariantB, ... }`):** Tagged enumeration of unit variants, referenced via `Name::VariantA` and comparable with `==` and `!=`.

### 4.3 Global Declarations & Type Restrictions (Pass 1)
- All top-level `struct`, `enum`, `extern fn`, and `fn` names are registered globally before function bodies are checked, allowing mutual/forward references across declarations and imported files.
- Duplicate top-level names, redefining built-in intrinsics, duplicate struct fields, duplicate enum variants, and duplicate function parameter names are rejected.
- `void` is forbidden as the type of any variable, parameter, struct field, array element, or slice element.
- Zero-length arrays `[0]T` are forbidden.
- `Arena` is restricted to `arena name { ... }` bindings and `*Arena` pointers: it is forbidden as a `let`/`var` binding type, struct field, `[N]T` element, `[]T` element, function return type, by-value function parameter, or `*ptr = ...` assignment target.
- Direct value-dependency cycles among structs (including through `[N]T`) are rejected, while pointer (`*T`) and slice (`[]T`) cycles such as `struct Node { next: *Node }` are permitted. Structs are topologically sorted before code generation.
- If `fn main` is declared, its signature must be `fn main()` (returning `void`) or `fn main() -> i32`.

### 4.4 Lexical Scopes, Mutability & Assignment Rules
- Lexical blocks track scope depth (`0` for parameters/globals, `1` for function bodies, `2+` for nested blocks, loops, and `arena` blocks).
- Inside `arena mem { ... }`, `mem` and the arena body's local bindings share the same scope depth so body locals cannot silently shadow `mem`.
- Redeclaring an identifier in the same block scope is forbidden; inner blocks may shadow outer regular locals/parameters.
- **`let` vs `var`:**
  - `let` bindings, function parameters, `for` loop indices, and `arena` bindings are immutable; assigning (`=`, `+=`, `-=`, `*=`, `/=`) to them fails at compile time.
  - Mutating through `*p = val`, `p.field = val` (`p: *Struct`), `slice[i] = val`, or `ptr[i] = val` is permitted (except `*p = val` when `p: *Arena`).
  - Mutating `v.field = val` or `arr[i] = val` directly on a struct or fixed-array value is allowed when the root binding is `var` and forbidden when it is `let` or a parameter.
  - Mutating `s[i] = val` on `str` or assigning to `.len` is forbidden.
  - Compound assignments (`+=`, `-=`, `*=`, `/=`) require matching numeric types.

### 4.5 Contextual Literal Inference & Expression Checking (Pass 2)
- **Integer literals:** Use the expected integer type from an enclosing `let`/`var` annotation, parameter, struct field, array element, return type, binary sibling, or `for` range bound; otherwise default to `i32`. Values are range-checked against the resolved integer width (including `-2147483648` for `i32` and `-9223372036854775808` for `i64` when immediately negated).
- **Float literals:** Use expected `f32` or `f64` when provided; otherwise default to `f64`.
- **Character literals:** Have type `u8`.
- **`null` literal:** Requires an expected `*T` type (annotation, parameter, assignment target, `null as *T`, or non-null pointer binary operand). Bare `let p = null` and `null == null` are rejected.
- **Array literals (`[e0, e1, ...]`):** Must be non-empty; either match an expected `[N]T` length and element type or infer `T` from `e0` and verify all elements match `T`.
- **Struct literals:** Must initialize every field of the struct exactly once with matching types and no unknown fields.
- **Field access & `.len`:** `a.b` supports both `Struct.field` and single-level automatic pointer dereference (`(*Struct).field`). Built-in `.len` has type `i32` on `[]T`, `[N]T`, and `str`.
- **Indexing & slicing:**
  - `a[i]` is valid on `[N]T`, `[]T`, `*T` (excluding `*void`), and `str` (yielding `u8`), with an integer index (`u8`, `i32`, `i64`, `u32`, `u64`).
  - `a[start..end]` is valid on `[N]T` / `[]T` (yielding `[]T`) and `str` (yielding `str`), with integer bounds.
- **Unary operators:** `-` (signed integers `i32`/`i64` or floats `f32`/`f64`), `!` (`bool`), `~` (integers), `&` (addressable lvalue: local/param/arena identifier, `struct_var.field`, `(*ptr).field`, `arr[i]`, `slice[i]`, `ptr[i]`, `*ptr`; rejected on functions, `.len`, `str[i]`, and rvalues), `*` (`*T` -> `T`, forbidden on `*void`).
- **Binary operators:** `+ - * /` (matching numerics), `%` (matching integers), `<< >> & ^ |` (matching integers), `< <= > >=` (matching numerics -> `bool`), `== !=` (matching primitives excluding `void`/`Arena`, enums, pointers including `null`, and content equality on `str` -> `bool`), `&& ||` (`bool` -> `bool`).
- **Casts (`expr as Type`):** Allow numeric-to-numeric, `bool`-to-integer, enum-to-integer, `*A as *B`, and `null as *T`. Invalid casts (such as `struct as i32` or `str as f64`) are rejected.
- **Control flow:** `if` and `while` conditions must be `bool`. `for item in start..end` requires matching integer types (with bidirectional literal inference) and binds `item` as an immutable `let` of that type. `break` and `continue` require an enclosing `while` or `for` loop. Non-`void` functions must definitely return a value on every control-flow path.

---

## 5. Built-In Intrinsics

`nurac` provides built-in intrinsics using normal call syntax. All intrinsic names are reserved against redeclaration by user functions.

### 5.1 Arena & Memory Intrinsics
| Signature | Behavior |
| :--- | :--- |
| `arena_alloc(a: *Arena, bytes: i64) -> *u8` | Allocates `bytes` zero-initialized bytes aligned to `NuraMaxAlign` from `a`; traps on `bytes < 0` or allocation failure. Result inherits `a`'s `origin_depth` and aliases. |
| `arena_used(a: *Arena) -> i64` | Returns total bytes currently allocated inside `a`. |
| `arena_reset(a: *Arena) -> void` | Resets bump offsets across `a`'s chunks back to `0` without freeing backing chunks. |
| `size_of(target) -> i64` | Returns compile-time C99 `sizeof` in bytes as `i64` (`origin_depth = 0`) for a primitive type name (excluding `void`), user-defined `struct`/`enum` type name, or expression. If `target` is an identifier that matches a local variable in scope, it is resolved as that local expression; `target` is never evaluated at runtime. |
| `mem_copy(dst: *u8, src: *u8, len: i64) -> void` | Overlap-safe byte copy (`memmove`) of `len` bytes from `src` to `dst`. Traps to `stderr` and exits `1` if `len < 0`, `len` overflows `size_t`, or `len > 0` with a `null` pointer. |

### 5.2 String & C-Interop Intrinsics
| Signature | Behavior |
| :--- | :--- |
| `str_len(s: str) -> i32` | Returns byte length of `s`. |
| `str_eq(a: str, b: str) -> bool` | Byte-exact content equality (`memcmp`; handles embedded `\0` and empty strings safely). Also invoked by `a == b` and `a != b`. |
| `str_contains(haystack: str, needle: str) -> bool` | Byte-exact substring search (`needle` of length `0` returns `true`). |
| `str_cstr(a: *Arena, s: str) -> *u8` | Copies `s` plus a trailing `'\0'` byte into arena `a` and returns `*u8` for C FFI calls such as `puts(msg: *u8) -> i32`. Result inherits `a`'s `origin_depth` and aliases. |
| `str_from_parts(ptr: *u8, len: i32) -> str` | Constructs a `str` fat pointer `{ ptr, len }`. Traps to `stderr` and exits `1` unless `len >= 0 && (len == 0 \|\| ptr != null)`. Result inherits `ptr`'s `origin_depth` and aliases. |

### 5.3 Standard Output & Standard Error Intrinsics
| Signature | Output Format |
| :--- | :--- |
| `print_str(s: str) -> void` | Writes `s.len` bytes of `s` to `stdout`. |
| `println_str(s: str) -> void` | Writes `s` followed by `\n` to `stdout`. |
| `print_i32(v: i32) -> void` | Prints signed 32-bit integer (`%d`) to `stdout`. |
| `print_i64(v: i64) -> void` | Prints signed 64-bit integer (`%lld`) to `stdout`. |
| `print_u32(v: u32) -> void` | Prints unsigned 32-bit integer (`%u`) to `stdout`. |
| `print_u64(v: u64) -> void` | Prints unsigned 64-bit integer (`%llu`) to `stdout`. |
| `print_f64(v: f64) -> void` | Prints double-precision float (`%g`) to `stdout`. |
| `print_bool(v: bool) -> void` | Prints `true` or `false` to `stdout`. |
| `eprint_str(s: str) -> void` | Writes `s.len` bytes of `s` to `stderr`. |
| `eprintln_str(s: str) -> void` | Writes `s` followed by `\n` to `stderr`. |

### 5.4 Assertions & Process Exit Intrinsics
All assertion intrinsics work identically in `build`, `run`, and `test`. On failure, they print the source file, line number, `msg`, and (for `assert_eq_*`) the exact `actual` vs `expected` values to `stderr`, flush `stderr`, and terminate with exit code `1`.

| Signature | Behavior |
| :--- | :--- |
| `assert(cond: bool, msg: str) -> void` | Traps with `msg` if `cond` is `false`. |
| `assert_eq_i32(actual: i32, expected: i32, msg: str) -> void` | Traps with `msg`, `actual`, and `expected` if `actual != expected`. |
| `assert_eq_i64(actual: i64, expected: i64, msg: str) -> void` | Traps with `msg`, `actual`, and `expected` if `actual != expected`. |
| `assert_eq_u32(actual: u32, expected: u32, msg: str) -> void` | Traps with `msg`, `actual`, and `expected` if `actual != expected`. |
| `assert_eq_u64(actual: u64, expected: u64, msg: str) -> void` | Traps with `msg`, `actual`, and `expected` if `actual != expected`. |
| `assert_eq_bool(actual: bool, expected: bool, msg: str) -> void` | Traps with `msg`, `actual`, and `expected` if `actual != expected`. |
| `assert_eq_str(actual: str, expected: str, msg: str) -> void` | Traps with `msg`, `actual`, and `expected` if `!(actual == expected)`. |
| `exit_code(code: i32) -> void` | Terminates the process immediately with exit status `code`. |

### 5.5 Raw File I/O Intrinsics
These low-level intrinsics back `std/io.nura`:

| Signature | Behavior |
| :--- | :--- |
| `io_read_file_raw(a: *Arena, path: str, out_ok: *bool) -> str` | Reads the entire file at `path` in `"rb"` mode into arena `a`. Sets `*out_ok` (when non-`null`) to `true` on success or `false` on invalid path (negative length or embedded NUL), open failure, read error, or size `> INT32_MAX`. Empty files return `""` with `*out_ok = true`. Result inherits `a`'s `origin_depth` and aliases. |
| `io_write_file_raw(path: str, content: str) -> bool` | Writes all `content.len` bytes of `content` to `path` in `"wb"` mode; returns `true` iff path conversion, open, full write, and `fclose` all succeed. |
| `io_file_exists_raw(path: str) -> bool` | Probes `path` in `"rb"` mode and returns `true` if readable, else `false`. |
| `io_remove_file_raw(path: str) -> bool` | Deletes `path` via `remove` and returns `true` iff removal succeeds. |

---

## 6. Arena Memory Model & Escape Analysis

Nura replaces both tracing garbage collection and per-object `malloc`/`free` bookkeeping with **region-based (arena) memory management**:

1. **Scoped Arenas (`arena name { ... }`):**
   - Entering `arena name { ... }` initializes a `NuraArena` (65536-byte default backing chunks, dynamically allocating larger chunks when a single allocation exceeds the default size, and reusing backing chunks across `arena_reset`).
   - All allocations routed to `name` execute in `O(1)` bump-pointer time.
   - Exiting an `arena` block—whether by normal fallthrough, `return`, `break`, or `continue`—deterministically destroys active arenas in LIFO order (for `break`/`continue`, every arena opened at or inside the enclosing loop; for `return`, after evaluating the return expression into a temporary).

2. **Explicit `*Arena` Passing:**
   - Functions that allocate memory meant to outlive the callee accept `mem: *Arena` (e.g., `fn make_summary(mem: *Arena, ...) -> Summary`).
   - Because `mem: *Arena` is a parameter at `scope_depth = 0`, allocations from `mem` have `origin_depth = 0` inside the callee and may be returned safely to the caller. At the call site `make_summary(&scratch, ...)`, the returned pointer/struct inherits `scratch`'s `arena_depth`.

3. **Compile-Time Escape Analysis (`str`, Pointers, Slices & Compound Structs):**
   - Every pointer (`*T`), slice (`[]T`), `str`, `*Arena`, fixed array of ref-carrying elements, and `struct` containing any ref-carrying field (such as `StrBuilder`, `VecU8`, `VecI64`, `VecStr`, `MapStrI64`, `MapStrStr`, `IoReadResult`, `IoLinesResult`) tracks an `origin_depth` (`0` = global/literal/parameter-arena safe, `> 0` = tied to a scoped arena or local variable at depth `k`) along with an alias set of referenced bindings.
   - Scalar expressions (`i32`, `f64`, `bool`, scalar-only structs, `arena_used(&mem)`, `size_of(...)`, `*p` for scalar `*T`) yield `origin_depth = 0`. String literals have `origin_depth = 0`.
   - `arena_alloc(&mem, ...)`, `str_cstr(&mem, ...)`, and `io_read_file_raw(&mem, ...)` inherit `mem.arena_depth` and `mem`'s aliases; `str_from_parts(ptr, len)` inherits `ptr`'s `origin_depth` and aliases; `&local`, `&ptr[i]`, and `local_arr[a..b]` inherit their underlying source depth and aliases.
   - Casts, sub-slices, struct/array literals, and function calls returning `str`, pointers, slices, or ref-carrying structs propagate the maximum `origin_depth` and union of aliases across their ref-carrying inputs.
   - Fixed-point interprocedural write summaries (`FnWriteSummary`) track indirect writes through `*T` parameters (including writes via `ptr[i] = val`, `ptr[i].field = val`, `s.ptr_field[i] = val`, and built-in intrinsics) so mutating an outer container or `struct` with arena-backed `str`/slice/vector/map values is checked against the container's destination depth.
   - **Two enforced compile-time safety rules:**
     1. `return expr` where `expr.origin_depth > 0` is rejected (`cannot return pointer/slice referencing scoped arena or local variable`).
     2. Assignments `lhs = rhs` (or indirect parameter writes inside calls) where `rhs.origin_depth > lhs_dest_depth` are rejected (`pointer/slice referencing arena '...' cannot escape into outer scope` or `pointer/slice referencing local variable cannot escape into outer scope`).

---

## 7. Standard Library (`std/`)

Nura's standard library is implemented in pure Nura across five composable modules under `std/`. None of the `std/` modules define `fn main`.

### 7.1 `std/arena.nura`
Arena allocation and bulk-reset helpers wrapping the built-in arena and memory intrinsics:

| Function | Description |
| :--- | :--- |
| `arena_alloc_zero(a: *Arena, bytes: i64) -> *u8` | Asserts `bytes >= 0` and allocates zero-initialized bytes from `a`. |
| `arena_alloc_u8(a: *Arena, count: i64) -> *u8` | Asserts `count >= 0` and allocates `count` bytes from `a`. |
| `arena_alloc_i64(a: *Arena, count: i64) -> *i64` | Asserts `count >= 0` with overflow check and allocates `count` `i64` elements. |
| `arena_alloc_str(a: *Arena, count: i64) -> *str` | Asserts `count >= 0` with overflow check and allocates `count` `str` elements. |
| `arena_copy_bytes(dst: *u8, src: *u8, len: i64) -> void` | Asserts `len >= 0` and copies `len` bytes via `mem_copy`. |
| `arena_bytes_used(a: *Arena) -> i64` | Returns `arena_used(a)`. |
| `arena_clear(a: *Arena) -> void` | Resets `a` via `arena_reset(a)`. |

### 7.2 `std/str.nura` (`import "std/arena.nura"`)
String inspection, slicing, allocation-backed transformations, integer parsing/formatting, and `StrBuilder`.

**Public Structs:**
- `struct ParseI64Result { ok: bool, value: i64 }`
- `struct StrBuilder { mem: *Arena, data: *u8, len: i64, cap: i64 }`

**Public Functions:**
- **Inspection & Comparison (non-allocating):** `str_is_empty(s: str) -> bool`, `str_starts_with(s: str, prefix: str) -> bool`, `str_ends_with(s: str, suffix: str) -> bool`, `str_index_of(s: str, needle: str) -> i32`, `str_last_index_of(s: str, needle: str) -> i32`, `str_count(s: str, needle: str) -> i32`, `str_cmp(a: str, b: str) -> i32`.
- **Trimming & Substrings (zero-copy slices):** `str_is_space(b: u8) -> bool`, `str_trim_left(s: str) -> str`, `str_trim_right(s: str) -> str`, `str_trim(s: str) -> str`, `str_substr(s: str, start: i32, end: i32) -> str` (bounds-checked via `assert`).
- **Arena-Allocated Transformations:** `str_clone(a: *Arena, s: str) -> str`, `str_concat(a: *Arena, lhs: str, rhs: str) -> str`, `str_repeat(a: *Arena, s: str, count: i32) -> str`, `str_to_upper(a: *Arena, s: str) -> str`, `str_to_lower(a: *Arena, s: str) -> str`, `str_replace_all(a: *Arena, s: str, from: str, to: str) -> str`.
- **Integer Parsing & Formatting:**
  - `str_parse_i64(s: str) -> ParseI64Result` — supports optional `+`/`-`, rejects empty/non-digit inputs and overflow, and handles `INT64_MIN` (`-9223372036854775808`) and `INT64_MAX` (`9223372036854775807`) via unsigned `u64` accumulation.
  - `i64_to_str(a: *Arena, v: i64) -> str` — formats any `i64` (including `INT64_MIN`) into arena `a`.
  - `u64_to_hex(a: *Arena, v: u64) -> str` — formats lowercase hexadecimal with `"0x"` prefix into arena `a`.
- **`StrBuilder`:** `sb_new(a: *Arena) -> StrBuilder`, `sb_with_cap(a: *Arena, cap: i64) -> StrBuilder`, `sb_reserve(sb: *StrBuilder, extra: i64) -> void`, `sb_push_byte(sb: *StrBuilder, b: u8) -> void`, `sb_push_str(sb: *StrBuilder, s: str) -> void`, `sb_push_i64(sb: *StrBuilder, v: i64) -> void`, `sb_len(sb: *StrBuilder) -> i64`, `sb_clear(sb: *StrBuilder) -> void`, `sb_to_str(sb: *StrBuilder) -> str`.

### 7.3 `std/vec.nura` (`import "std/arena.nura"`, `import "std/str.nura"`)
Arena-backed growable vectors (`VecU8`, `VecI64`, `VecStr`) with runtime bounds assertions, plus `str_split` and `str_join`.

**Public Structs:**
- `struct VecU8 { mem: *Arena, data: *u8, len: i64, cap: i64 }`
- `struct VecI64 { mem: *Arena, data: *i64, len: i64, cap: i64 }`
- `struct VecStr { mem: *Arena, data: *str, len: i64, cap: i64 }`

**Public Functions:**
- **`VecU8`:** `vec_u8_with_cap(a: *Arena, cap: i64) -> VecU8`, `vec_u8_new(a: *Arena) -> VecU8`, `vec_u8_reserve(v: *VecU8, extra: i64) -> void`, `vec_u8_push(v: *VecU8, val: u8) -> void`, `vec_u8_pop(v: *VecU8) -> u8`, `vec_u8_get(v: *VecU8, idx: i64) -> u8`, `vec_u8_set(v: *VecU8, idx: i64, val: u8) -> void`, `vec_u8_len(v: *VecU8) -> i64`, `vec_u8_cap(v: *VecU8) -> i64`, `vec_u8_is_empty(v: *VecU8) -> bool`, `vec_u8_clear(v: *VecU8) -> void`, `vec_u8_push_str(v: *VecU8, s: str) -> void`, `vec_u8_as_str(v: *VecU8) -> str`.
- **`VecI64`:** `vec_i64_with_cap(a: *Arena, cap: i64) -> VecI64`, `vec_i64_new(a: *Arena) -> VecI64`, `vec_i64_reserve(v: *VecI64, extra: i64) -> void`, `vec_i64_push(v: *VecI64, val: i64) -> void`, `vec_i64_pop(v: *VecI64) -> i64`, `vec_i64_get(v: *VecI64, idx: i64) -> i64`, `vec_i64_set(v: *VecI64, idx: i64, val: i64) -> void`, `vec_i64_len(v: *VecI64) -> i64`, `vec_i64_cap(v: *VecI64) -> i64`, `vec_i64_is_empty(v: *VecI64) -> bool`, `vec_i64_clear(v: *VecI64) -> void`, `vec_i64_sum(v: *VecI64) -> i64`, `vec_i64_contains(v: *VecI64, target: i64) -> bool`.
- **`VecStr`:** `vec_str_with_cap(a: *Arena, cap: i64) -> VecStr`, `vec_str_new(a: *Arena) -> VecStr`, `vec_str_reserve(v: *VecStr, extra: i64) -> void`, `vec_str_push(v: *VecStr, val: str) -> void`, `vec_str_pop(v: *VecStr) -> str`, `vec_str_get(v: *VecStr, idx: i64) -> str`, `vec_str_set(v: *VecStr, idx: i64, val: str) -> void`, `vec_str_len(v: *VecStr) -> i64`, `vec_str_cap(v: *VecStr) -> i64`, `vec_str_is_empty(v: *VecStr) -> bool`, `vec_str_clear(v: *VecStr) -> void`.
- **String Split / Join:**
  - `str_split(a: *Arena, s: str, delim: u8) -> VecStr` — returns `0` elements when `s` is empty; otherwise splits `s` on every occurrence of `delim` as zero-copy slices.
  - `str_join(a: *Arena, items: *VecStr, sep: str) -> str` — joins all strings in `items` separated by `sep` into arena `a`.

### 7.4 `std/map.nura` (`import "std/arena.nura"`, `import "std/str.nura"`)
Open-addressed string-keyed hash maps (`MapStrI64` and `MapStrStr`) using 64-bit FNV-1a hashing, linear probing, tombstone reuse, and automatic `2x` rehashing above 70% load (`(len + tombstones + 1) * 10 > cap * 7`).

**Public Enums & Structs:**
- `enum MapSlotState { Empty, Occupied, Tombstone }`
- `struct MapEntryI64 { state: MapSlotState, key: str, hash: u64, value: i64 }`
- `struct MapGetI64 { found: bool, value: i64 }`
- `struct MapStrI64 { mem: *Arena, entries: *MapEntryI64, len: i64, tombstones: i64, cap: i64 }`
- `struct MapEntryStr { state: MapSlotState, key: str, hash: u64, value: str }`
- `struct MapGetStr { found: bool, value: str }`
- `struct MapStrStr { mem: *Arena, entries: *MapEntryStr, len: i64, tombstones: i64, cap: i64 }`

**Public Functions:**
- **Hash:** `fnv1a_hash(s: str) -> u64`.
- **`MapStrI64`:** `map_i64_with_cap(a: *Arena, cap: i64) -> MapStrI64`, `map_i64_new(a: *Arena) -> MapStrI64`, `map_i64_rehash(m: *MapStrI64, new_cap: i64) -> void`, `map_i64_set(m: *MapStrI64, key: str, val: i64) -> void`, `map_i64_get(m: *MapStrI64, key: str) -> MapGetI64`, `map_i64_contains(m: *MapStrI64, key: str) -> bool`, `map_i64_remove(m: *MapStrI64, key: str) -> bool`, `map_i64_len(m: *MapStrI64) -> i64`, `map_i64_clear(m: *MapStrI64) -> void`.
- **`MapStrStr`:** `map_str_with_cap(a: *Arena, cap: i64) -> MapStrStr`, `map_str_new(a: *Arena) -> MapStrStr`, `map_str_rehash(m: *MapStrStr, new_cap: i64) -> void`, `map_str_set(m: *MapStrStr, key: str, val: str) -> void`, `map_str_get(m: *MapStrStr, key: str) -> MapGetStr`, `map_str_contains(m: *MapStrStr, key: str) -> bool`, `map_str_remove(m: *MapStrStr, key: str) -> bool`, `map_str_len(m: *MapStrStr) -> i64`, `map_str_clear(m: *MapStrStr) -> void`.

### 7.5 `std/io.nura` (`import "std/arena.nura"`, `import "std/str.nura"`, `import "std/vec.nura"`)
Console printing and arena-backed file I/O helpers.

**Public Structs:**
- `struct IoReadResult { ok: bool, content: str }`
- `struct IoLinesResult { ok: bool, lines: VecStr }`

**Public Functions:**
- `io_print(s: str) -> void`, `io_println(s: str) -> void`
- `io_eprint(s: str) -> void`, `io_eprintln(s: str) -> void`
- `io_read_file(a: *Arena, path: str) -> IoReadResult`
- `io_write_file(path: str, content: str) -> bool`
- `io_file_exists(path: str) -> bool`
- `io_remove_file(path: str) -> bool`
- `io_read_lines(a: *Arena, path: str) -> IoLinesResult` — splits file contents on `\n`, strips trailing `\r` (handling both LF and CRLF), returns an empty `VecStr` on an empty file, and omits any trailing empty element after a final `\n`.

---

## 8. C99 Interoperability & Code Generation

Nura compiles to portable, warning-free standard C99 (`-std=c99 -Wall -Wextra -Werror -pedantic` and MSVC `/TC /std:c11 /W4 /WX`).

### 8.1 External Declarations (`extern fn`) & C-ABI Rules
- Foreign C functions are declared with `extern fn name(param: Type, ...) -> RetType` (omitting `-> RetType` defaults the return type to `void`).
- **String ABI vs. C Strings:** Nura `str` maps to `NuraStr { const uint8_t* data; int32_t len; }`. Because `str` is a length-delimited fat pointer (not guaranteed to be NUL-terminated when sliced), C functions expecting NUL-terminated `const char*` / `uint8_t*` strings declare `*u8` parameters and receive `str_cstr(&mem, s)`.
- Passing or returning `Arena` by value in `extern fn` is forbidden (`*Arena` or primitives/structs/`*T` must be used).
- Standard C library functions already declared by `<stdio.h>`, `<stdlib.h>`, or `<string.h>` (such as `puts`, `strlen`, `malloc`, `memcpy`, `exit`) are invoked through safe `static inline` bridges to avoid conflicting C prototype warnings; all other `extern fn` declarations emit unmangled `extern` C prototypes.

### 8.2 ABI & Type Mapping
| Nura Type | C99 Representation |
| :--- | :--- |
| `void` | `void` |
| `bool` | `bool` (`<stdbool.h>`) |
| `u8` | `uint8_t` (`<stdint.h>`) |
| `i32` | `int32_t` (`<stdint.h>`) |
| `i64` | `int64_t` (`<stdint.h>`) |
| `u32` | `uint32_t` (`<stdint.h>`) |
| `u64` | `uint64_t` (`<stdint.h>`) |
| `f32` | `float` |
| `f64` | `double` |
| `*T` | `T *` |
| `[N]T` | `typedef struct { T data[N]; } NuraArr_<N>_<mangled>;` |
| `[]T` | `typedef struct { T *data; int32_t len; } NuraSlice_<mangled>;` |
| `str` | `typedef struct { const uint8_t *data; int32_t len; } NuraStr;` |
| `*Arena` | `NuraArena *` |
| `struct S` | `typedef struct nura_t_S { ... } nura_t_S;` (fields mangled as `nura_f_<field>`) |
| `enum E` | `typedef enum nura_e_E { nura_e_E_<Variant>, ... } nura_e_E;` |

### 8.3 Runtime Bounds Safety
- Indexing `[N]T`, `[]T`, and `str` invokes `nura_bounds_check` at runtime; slicing `[N]T`, `[]T`, and `str` invokes `nura_slice_check`. Out-of-bounds indices or invalid slice ranges print a diagnostic with source file and line to `stderr` and terminate with exit code `1`.

---

## 9. `nurac` CLI, Test Runner & Verification

`nurac` supports the following subcommands and flags:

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

- `lex` / `ast`: Single-file token stream and AST inspection.
- `check`: Resolves `import`s (including `std/`), parses, and runs semantic + arena escape analysis; exits `0` on success or `1` with caret diagnostics on `stderr`.
- `emit`: Runs full checking and emits C99 to `<out.c>` (or `stdout` when `-o` is omitted).
- `build`: Emits C99 and invokes the host C compiler to produce `<out_exe>`, removing intermediate `.c`/`.obj` files unless `--keep-c` is specified. Passing `--release` enables C compiler optimizations (`-O2` for Clang/GCC/`cc` alongside `-std=c99 -Wall -Wextra -Werror -pedantic`; `/O2` for MSVC `cl.exe` alongside `/nologo /TC /std:c11 /W4 /WX /D_CRT_SECURE_NO_WARNINGS`).
- `run`: Compiles to a temporary executable (passing `--release` enables `-O2` / `/O2` as in `build`), runs it while preserving its exact stdout and exit code, and cleans up temporary files (keeping the generated `.c` when `--keep-c` is specified).
- `test`: Built-in isolated test runner:
  - Accepts one or more `.nura` files and optional `--filter <substr>` and `--keep-c` flags.
  - `fn main` is optional in test files (type-checked if present, never invoked by the test harness).
  - Discovers top-level `fn test_*` functions declared in each entry `.nura` file in source order (ignoring any `test_*` functions brought in via `import`); each `test_*` function must take `0` parameters and return `void`.
  - If an entry file has zero `test_*` functions (before `--filter`), `nurac test` reports an error and exits `1`.
  - Emits one C99 test harness per file with a `switch`-dispatch `main(int argc, char **argv)` and compiles one temporary executable per file.
  - Runs each matching test case (`filter == NULL || strstr(name, filter) != NULL`) in a separate child process so `assert*` traps or `exit_code(...)` failures in one test do not abort subsequent tests.
  - Prints `running <K> tests from <file.nura>` (or `running 0 tests from <file.nura> (filtered)`), `[PASS] <name>` on exit `0` or `[FAIL] <name> (exit <code>)` on non-zero exit, followed by `test result: <passed> passed, <failed> failed`, exiting `0` iff `failed == 0`.
- `fmt`: Canonical, comment-preserving source formatter (specified in Section 10).
- **Host C Compiler Discovery:** Checks `NURA_CC`, then `CC`, then `clang`/`gcc`/`cc` on `PATH`, and on Windows falls back to `cl.exe` on `PATH` or `vswhere.exe` + `vcvars64.bat`.
- **Verification Suites:**
  - `examples/word_count.nura`: Word-frequency counter importing all 5 `std/` modules inside a scoped `arena`.
  - `tests/std/test_{arena,str,vec,map,io}.nura`: Native `nurac test` suites covering the standard library.
  - `tests/test_{frontend,compiler,stdlib,tooling}.ps1` / `.sh`: Automated regression, compiler, stdlib, formatter, `--release`, VS Code JSON, benchmark checksum-parity, and release-packaging suites.

---

## 10. Canonical Source Formatter (`nurac fmt`)

Implemented in `compiler/fmt.c`, `nurac fmt` provides deterministic, comment-preserving formatting for `.nura` source files.

### 10.1 CLI Modes & Syntax-Safety Gate
- **`nurac fmt <file1.nura> [file2.nura ...]` (In-place mode):** Formats each file and writes `"wb"` bytes **only** when the formatted output differs from the original file bytes (leaving already-canonical files untouched).
- **`nurac fmt --check <file1.nura> [file2.nura ...]` (CI verification mode):** Never modifies files. Prints `needs formatting: <path>` to `stdout` for each non-canonical file and exits `1` if any file needs formatting or fails parsing; exits `0` when all files are canonically formatted.
- **`nurac fmt --stdout <file.nura>`:** Writes the formatted bytes of a single file to `stdout` without modifying the file on disk. Rejects multiple files or combining `--check` and `--stdout`.
- **Syntax-Safety Gate:** Before formatting any file in any mode, `nurac fmt` runs `lex_file` and `parse_program`. If any lexical or syntax error is detected, it emits the standard `--> file:line:col` caret diagnostic to `stderr` and exits `1` without overwriting or corrupting the file.

### 10.2 Canonical Formatting Rules
- **Indentation & Line Endings:**
  - Strictly **4 spaces** per `{ ... }` nesting level (`block_indent`).
  - Multi-line `(...)` / `[...]` expressions add `+1` continuation level while inside the delimiters (popping before the closing `)` or `]`), and line breaks after continuation tokens (`=`, binary operators, `->`, `:`, `,`, `.`, `..`, `as`) add a non-cumulative `+1` statement continuation indent.
  - Unix LF (`\n`) line endings only (converting `\r\n` to `\n`), a single trailing `\n` at EOF for non-empty files, and zero trailing whitespace on any line.
- **Blank Lines:**
  - Leading blank lines at start of file or immediately after `{`, and trailing blank lines immediately before `}` or EOF, are stripped.
  - Between declarations, statements, and standalone comments, `>= 2` consecutive source newlines collapse to **1 blank line** (`\n\n`).
- **Braces & Blocks:**
  - Opening `{` stays on the same line with 1 space before `{` (e.g., `fn foo() -> i32 {`, `if cond {`, `arena mem {`, `struct Foo {`, `Point { x: 1, y: 2 }`).
  - Empty blocks emit `{}` (including `{ ; }`).
  - Single-line inline struct literals (`Point { x: 1, y: 2 }`) remain on one line with any trailing comma stripped; multi-line blocks indent their body by 4 spaces.
  - `} else {` and `} else if cond {` remain on the same line unless a comment appears between `}` and `else`.
- **Semicolon Stripping (`;`):**
  - Unnecessary trailing semicolons at end-of-line are stripped cleanly; multiple `;`-separated statements on one source line are split onto separate lines at the current indentation.
- **Token Spacing & Unary/Binary Disambiguation:**
  - Single space around binary and assignment operators (`=`, `+=`, `-=`, `*=`, `/=`, `+`, `-`, `*`, `/`, `%`, `<<`, `>>`, `<`, `<=`, `>`, `>=`, `==`, `!=`, `&`, `^`, `|`, `&&`, `||`, `->`, `as`, `in`).
  - **Unary vs. binary disambiguation:** `!` and `~` are always unary prefix (no space after); `-`, `*`, and `&` are unary/prefix (no space after: `-1`, `!ok`, `&mem`, `*ptr`, `*Arena`, `~mask`) after start-of-line, `(`, `[`, `{`, `,`, `:`, `;`, `->`, `..`, `}`, `return`, `as`, `in`, `if`, `while`, `else`, or any operator, and `*` is also unary pointer in type positions (`: *T`, `-> *T`, `as *T`, `[]*T`, `[N]*T`); in binary context (after identifiers, literals, `)`, `]` outside type position, `true`, `false`, `null`), single space is emitted on both sides (`a - b`, `a * b`, `a & b`).
  - Type/field colons (`name: Type`, `field: expr`): no space before `:`, 1 space after `:`.
  - Commas (`a, b`): no space before `,`, 1 space after `,` when not at end of line.
  - Tightly attached tokens (zero surrounding spaces): `.`, `::`, `..`, call `foo(`, indexing `arr[i]`, slice/array types `[]T`, `[N]T`, `[]*T`, `[N]*T`, and no space right after `(`/`[` or right before `)`/`]`.
  - Keywords (`let`, `var`, `fn`, `extern`, `struct`, `enum`, `if`, `else`, `while`, `for`, `arena`, `import`, `return` with an expression on the same line) emit 1 space before the following token.
- **Comment Preservation:**
  - All `//` line comments and arbitrarily nested `/* ... */` block comments are preserved verbatim.
  - Inline trailing `// ...` comments (and end-of-line inline `/* ... */` comments) are separated from code on the same line by **2 spaces** (`"  "`).
  - Standalone `//` and `/* ... */` comments align to the current block indentation.

### 10.3 Formatter Invariants
1. **Idempotency:** `fmt(fmt(src)) == fmt(src)` byte-for-byte for every valid `.nura` source file.
2. **AST Equivalence:** Re-lexing and re-parsing formatted output succeeds with zero diagnostics and produces identical `nurac ast` output to the original unformatted file.
3. **Zero Comment Loss:** Every `//` and `/* ... */` comment (including nested `/* /* ... */ */`) survives formatting verbatim in order.
