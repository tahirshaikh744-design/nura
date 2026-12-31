#include "nura.h"

/* ========================================================================= */
/* 1. Dynamic String Buffer & Allocation Helpers                             */
/* ========================================================================= */

typedef struct StrBuf {
    char *data;
    size_t len;
    size_t cap;
    bool oom;
} StrBuf;

static void sb_init(StrBuf *sb) {
    sb->data = NULL;
    sb->len = 0u;
    sb->cap = 0u;
    sb->oom = false;
}

static void sb_free(StrBuf *sb) {
    if (sb->data != NULL) {
        free(sb->data);
        sb->data = NULL;
    }
    sb->len = 0u;
    sb->cap = 0u;
}

static bool sb_reserve(StrBuf *sb, size_t extra) {
    size_t needed;
    size_t new_cap;
    char *new_data;

    if (sb->oom) {
        return false;
    }
    if (extra > SIZE_MAX - sb->len - 1u) {
        sb->oom = true;
        return false;
    }
    needed = sb->len + extra + 1u;
    if (needed <= sb->cap) {
        return true;
    }
    new_cap = (sb->cap == 0u) ? 64u : sb->cap;
    while (new_cap < needed) {
        if (new_cap > SIZE_MAX / 2u) {
            new_cap = needed;
            break;
        }
        new_cap *= 2u;
    }
    new_data = (char *)realloc(sb->data, new_cap);
    if (new_data == NULL) {
        sb->oom = true;
        return false;
    }
    sb->data = new_data;
    sb->cap = new_cap;
    return true;
}

static void sb_append_n(StrBuf *sb, const char *s, size_t n) {
    if (n == 0u) {
        if (sb_reserve(sb, 0u)) {
            sb->data[sb->len] = '\0';
        }
        return;
    }
    if (!sb_reserve(sb, n)) {
        return;
    }
    memcpy(sb->data + sb->len, s, n);
    sb->len += n;
    sb->data[sb->len] = '\0';
}

static void sb_append(StrBuf *sb, const char *s) {
    if (s != NULL) {
        sb_append_n(sb, s, strlen(s));
    }
}

static void sb_append_u64(StrBuf *sb, uint64_t val) {
    char buf[32];
    int n = snprintf(buf, sizeof(buf), "%llu", (unsigned long long)val);
    if (n > 0) {
        sb_append_n(sb, buf, (size_t)n);
    }
}

static const char *sb_cstr(const StrBuf *sb) {
    return (sb->data != NULL) ? sb->data : "";
}

/* ========================================================================= */
/* 2. Codegen Context & Arena Stack                                          */
/* ========================================================================= */

typedef struct ActiveArena {
    const char *name;
    uint32_t sym_id;
    uint32_t loop_depth;
} ActiveArena;

typedef struct CodegenCtx {
    const Program *prog;
    const SemaResult *sema;
    FILE *out;
    DiagEngine *diag;
    ActiveArena *arenas;
    size_t arena_count;
    size_t arena_cap;
    uint32_t loop_depth;
    uint32_t temp_id;
    int indent;
    bool failed;
} CodegenCtx;

static void cg_fail(CodegenCtx *ctx, const char *msg) {
    if (!ctx->failed) {
        ctx->failed = true;
        if (ctx->diag != NULL) {
            diag_fatal(ctx->diag, "%s", msg);
        }
    }
}

static void cg_indent(CodegenCtx *ctx) {
    int i;
    for (i = 0; i < ctx->indent; i++) {
        fputs("    ", ctx->out);
    }
}

static bool cg_push_arena(CodegenCtx *ctx, const char *name, uint32_t sym_id) {
    ActiveArena *grown;
    size_t new_cap;

    if (ctx->arena_count == ctx->arena_cap) {
        new_cap = (ctx->arena_cap == 0u) ? 8u : (ctx->arena_cap * 2u);
        if (new_cap > SIZE_MAX / sizeof(ActiveArena)) {
            cg_fail(ctx, "out of memory tracking active arenas");
            return false;
        }
        grown = (ActiveArena *)realloc(ctx->arenas, new_cap * sizeof(ActiveArena));
        if (grown == NULL) {
            cg_fail(ctx, "out of memory tracking active arenas");
            return false;
        }
        ctx->arenas = grown;
        ctx->arena_cap = new_cap;
    }
    ctx->arenas[ctx->arena_count].name = name;
    ctx->arenas[ctx->arena_count].sym_id = sym_id;
    ctx->arenas[ctx->arena_count].loop_depth = ctx->loop_depth;
    ctx->arena_count++;
    return true;
}

static void cg_pop_arena(CodegenCtx *ctx) {
    if (ctx->arena_count > 0u) {
        ctx->arena_count--;
    }
}

static void emit_destroy_arenas_since_loop(CodegenCtx *ctx, uint32_t min_loop_depth) {
    size_t i = ctx->arena_count;
    while (i > 0u) {
        i--;
        if (ctx->arenas[i].loop_depth < min_loop_depth) {
            break;
        }
        cg_indent(ctx);
        fprintf(ctx->out, "nura_arena_destroy(&nura_v_%s_%u);\n",
                ctx->arenas[i].name, (unsigned int)ctx->arenas[i].sym_id);
    }
}

/* ========================================================================= */
/* 3. Type Mangling & C99 Type Emission                                      */
/* ========================================================================= */

static void mangle_type_sb(const SemaType *t, StrBuf *sb) {
    if (t == NULL) {
        sb_append(sb, "void");
        return;
    }
    switch (t->kind) {
        case SEMA_VOID:
            sb_append(sb, "void");
            break;
        case SEMA_BOOL:
            sb_append(sb, "bool");
            break;
        case SEMA_U8:
            sb_append(sb, "u8");
            break;
        case SEMA_I32:
            sb_append(sb, "i32");
            break;
        case SEMA_I64:
            sb_append(sb, "i64");
            break;
        case SEMA_U32:
            sb_append(sb, "u32");
            break;
        case SEMA_U64:
            sb_append(sb, "u64");
            break;
        case SEMA_F32:
            sb_append(sb, "f32");
            break;
        case SEMA_F64:
            sb_append(sb, "f64");
            break;
        case SEMA_STR:
            sb_append(sb, "str");
            break;
        case SEMA_ARENA:
            sb_append(sb, "Arena");
            break;
        case SEMA_POINTER:
            sb_append(sb, "p_");
            mangle_type_sb(t->as.inner, sb);
            break;
        case SEMA_SLICE:
            sb_append(sb, "s_");
            mangle_type_sb(t->as.inner, sb);
            break;
        case SEMA_ARRAY:
            sb_append(sb, "a");
            sb_append_u64(sb, t->as.array.length);
            sb_append(sb, "_");
            mangle_type_sb(t->as.array.elem, sb);
            break;
        case SEMA_STRUCT:
            sb_append(sb, "t_");
            if (t->as.decl != NULL && t->as.decl->as.struct_decl.name != NULL) {
                sb_append(sb, t->as.decl->as.struct_decl.name);
            }
            break;
        case SEMA_ENUM:
            sb_append(sb, "e_");
            if (t->as.decl != NULL && t->as.decl->as.enum_decl.name != NULL) {
                sb_append(sb, t->as.decl->as.enum_decl.name);
            }
            break;
        case SEMA_NULL_ANY:
            sb_append(sb, "null");
            break;
    }
}

static void c_type_sb(const SemaType *t, StrBuf *sb) {
    if (t == NULL) {
        sb_append(sb, "void");
        return;
    }
    switch (t->kind) {
        case SEMA_VOID:
            sb_append(sb, "void");
            break;
        case SEMA_BOOL:
            sb_append(sb, "bool");
            break;
        case SEMA_U8:
            sb_append(sb, "uint8_t");
            break;
        case SEMA_I32:
            sb_append(sb, "int32_t");
            break;
        case SEMA_I64:
            sb_append(sb, "int64_t");
            break;
        case SEMA_U32:
            sb_append(sb, "uint32_t");
            break;
        case SEMA_U64:
            sb_append(sb, "uint64_t");
            break;
        case SEMA_F32:
            sb_append(sb, "float");
            break;
        case SEMA_F64:
            sb_append(sb, "double");
            break;
        case SEMA_STR:
            sb_append(sb, "NuraStr");
            break;
        case SEMA_ARENA:
            sb_append(sb, "NuraArena");
            break;
        case SEMA_POINTER:
            c_type_sb(t->as.inner, sb);
            if (t->as.inner != NULL && t->as.inner->kind == SEMA_POINTER) {
                sb_append(sb, "*");
            } else {
                sb_append(sb, " *");
            }
            break;
        case SEMA_SLICE:
            sb_append(sb, "NuraSlice_");
            mangle_type_sb(t->as.inner, sb);
            break;
        case SEMA_ARRAY:
            sb_append(sb, "NuraArr_");
            sb_append_u64(sb, t->as.array.length);
            sb_append(sb, "_");
            mangle_type_sb(t->as.array.elem, sb);
            break;
        case SEMA_STRUCT:
            sb_append(sb, "nura_t_");
            if (t->as.decl != NULL && t->as.decl->as.struct_decl.name != NULL) {
                sb_append(sb, t->as.decl->as.struct_decl.name);
            }
            break;
        case SEMA_ENUM:
            sb_append(sb, "nura_e_");
            if (t->as.decl != NULL && t->as.decl->as.enum_decl.name != NULL) {
                sb_append(sb, t->as.decl->as.enum_decl.name);
            }
            break;
        case SEMA_NULL_ANY:
            sb_append(sb, "void *");
            break;
    }
}

static bool emit_c_type(CodegenCtx *ctx, const SemaType *t) {
    StrBuf sb;
    sb_init(&sb);
    c_type_sb(t, &sb);
    if (sb.oom) {
        sb_free(&sb);
        cg_fail(ctx, "out of memory formatting C type");
        return false;
    }
    fputs(sb_cstr(&sb), ctx->out);
    sb_free(&sb);
    return true;
}

static bool emit_mangled_type(CodegenCtx *ctx, const SemaType *t) {
    StrBuf sb;
    sb_init(&sb);
    mangle_type_sb(t, &sb);
    if (sb.oom) {
        sb_free(&sb);
        cg_fail(ctx, "out of memory mangling type");
        return false;
    }
    fputs(sb_cstr(&sb), ctx->out);
    sb_free(&sb);
    return true;
}

/* ========================================================================= */
/* 4. C99 Runtime Prologue                                                   */
/* ========================================================================= */

static void emit_prologue(FILE *out) {
    fputs(
        "#if defined(_MSC_VER) && !defined(_CRT_SECURE_NO_WARNINGS)\n"
        "#define _CRT_SECURE_NO_WARNINGS\n"
        "#endif\n"
        "#if defined(__GNUC__) || defined(__clang__)\n"
        "#define NURA_UNUSED_ATTR __attribute__((unused))\n"
        "#else\n"
        "#define NURA_UNUSED_ATTR\n"
        "#endif\n"
        "#include <stdio.h>\n"
        "#include <stdlib.h>\n"
        "#include <stdint.h>\n"
        "#include <stdbool.h>\n"
        "#include <string.h>\n"
        "\n"
        "typedef union NuraMaxAlign {\n"
        "    long long ll;\n"
        "    double d;\n"
        "    void *p;\n"
        "    size_t sz;\n"
        "} NuraMaxAlign;\n"
        "\n"
        "typedef struct NuraStr {\n"
        "    const uint8_t *data;\n"
        "    int32_t len;\n"
        "} NuraStr;\n"
        "\n"
        "typedef struct NuraArenaChunk {\n"
        "    struct NuraArenaChunk *next;\n"
        "    size_t cap;\n"
        "    size_t used;\n"
        "    NuraMaxAlign data[1];\n"
        "} NuraArenaChunk;\n"
        "\n"
        "typedef struct NuraArena {\n"
        "    NuraArenaChunk *head;\n"
        "    NuraArenaChunk *current;\n"
        "    size_t total_used;\n"
        "} NuraArena;\n"
        "\n"
        "NURA_UNUSED_ATTR static inline void nura_arena_init(NuraArena *a) {\n"
        "    if (a != NULL) {\n"
        "        a->head = NULL;\n"
        "        a->current = NULL;\n"
        "        a->total_used = 0u;\n"
        "    }\n"
        "}\n"
        "\n"
        "NURA_UNUSED_ATTR static inline void *nura_arena_alloc(NuraArena *a, int64_t bytes) {\n"
        "    size_t align = sizeof(NuraMaxAlign);\n"
        "    size_t req;\n"
        "    size_t aligned;\n"
        "    NuraArenaChunk *c;\n"
        "    size_t cap;\n"
        "    void *ptr;\n"
        "    if (a == NULL || bytes < 0) {\n"
        "        fprintf(stderr, \"panic: invalid arena_alloc(bytes=%lld)\\n\", (long long)bytes);\n"
        "        exit(1);\n"
        "    }\n"
        "    if ((uint64_t)bytes > (uint64_t)(SIZE_MAX - align)) {\n"
        "        fprintf(stderr, \"panic: arena_alloc size overflow\\n\");\n"
        "        exit(1);\n"
        "    }\n"
        "    req = (bytes == 0) ? align : (size_t)bytes;\n"
        "    aligned = ((req + align - 1u) / align) * align;\n"
        "    c = (a->current != NULL) ? a->current : a->head;\n"
        "    while (c != NULL) {\n"
        "        if (aligned <= c->cap - c->used) {\n"
        "            ptr = (uint8_t *)c->data + c->used;\n"
        "            c->used += aligned;\n"
        "            a->current = c;\n"
        "            a->total_used += aligned;\n"
        "            memset(ptr, 0, aligned);\n"
        "            return ptr;\n"
        "        }\n"
        "        if (c->next == NULL) {\n"
        "            break;\n"
        "        }\n"
        "        c = c->next;\n"
        "    }\n"
        "    cap = 65536u;\n"
        "    if (cap < aligned) {\n"
        "        cap = aligned;\n"
        "    }\n"
        "    if (cap > SIZE_MAX - sizeof(NuraArenaChunk)) {\n"
        "        fprintf(stderr, \"panic: arena_alloc chunk overflow\\n\");\n"
        "        exit(1);\n"
        "    }\n"
        "    c = (NuraArenaChunk *)malloc(sizeof(NuraArenaChunk) + cap);\n"
        "    if (c == NULL) {\n"
        "        fprintf(stderr, \"panic: arena_alloc out of memory\\n\");\n"
        "        exit(1);\n"
        "    }\n"
        "    c->next = NULL;\n"
        "    c->cap = cap;\n"
        "    c->used = aligned;\n"
        "    if (a->head == NULL) {\n"
        "        a->head = c;\n"
        "    } else {\n"
        "        NuraArenaChunk *tail = (a->current != NULL) ? a->current : a->head;\n"
        "        while (tail->next != NULL) {\n"
        "            tail = tail->next;\n"
        "        }\n"
        "        tail->next = c;\n"
        "    }\n"
        "    a->current = c;\n"
        "    a->total_used += aligned;\n"
        "    ptr = (uint8_t *)c->data;\n"
        "    memset(ptr, 0, aligned);\n"
        "    return ptr;\n"
        "}\n"
        "\n"
        "NURA_UNUSED_ATTR static inline int64_t nura_arena_used(const NuraArena *a) {\n"
        "    return (a != NULL) ? (int64_t)a->total_used : 0;\n"
        "}\n"
        "\n"
        "NURA_UNUSED_ATTR static inline void nura_arena_reset(NuraArena *a) {\n"
        "    NuraArenaChunk *c;\n"
        "    if (a == NULL) {\n"
        "        return;\n"
        "    }\n"
        "    for (c = a->head; c != NULL; c = c->next) {\n"
        "        c->used = 0u;\n"
        "    }\n"
        "    a->current = a->head;\n"
        "    a->total_used = 0u;\n"
        "}\n\n",
        out);
    fputs(
        "NURA_UNUSED_ATTR static inline void nura_arena_destroy(NuraArena *a) {\n"
        "    NuraArenaChunk *c;\n"
        "    if (a == NULL) {\n"
        "        return;\n"
        "    }\n"
        "    c = a->head;\n"
        "    while (c != NULL) {\n"
        "        NuraArenaChunk *next = c->next;\n"
        "        free(c);\n"
        "        c = next;\n"
        "    }\n"
        "    a->head = NULL;\n"
        "    a->current = NULL;\n"
        "    a->total_used = 0u;\n"
        "}\n"
        "\n"
        "NURA_UNUSED_ATTR static inline void nura_bounds_check(int64_t idx, int32_t len, const char *file, int32_t line) {\n"
        "    if (idx < 0 || idx >= (int64_t)len) {\n"
        "        fprintf(stderr, \"panic: index out of bounds (index=%lld, len=%d) at %s:%d\\n\",\n"
        "                (long long)idx, (int)len, (file != NULL) ? file : \"<unknown>\", (int)line);\n"
        "        exit(1);\n"
        "    }\n"
        "}\n"
        "\n"
        "NURA_UNUSED_ATTR static inline void nura_slice_check(int64_t start, int64_t end, int32_t len, const char *file, int32_t line) {\n"
        "    if (start < 0 || end < start || end > (int64_t)len) {\n"
        "        fprintf(stderr, \"panic: slice bounds out of range (%lld..%lld, len=%d) at %s:%d\\n\",\n"
        "                (long long)start, (long long)end, (int)len, (file != NULL) ? file : \"<unknown>\", (int)line);\n"
        "        exit(1);\n"
        "    }\n"
        "}\n"
        "\n"
        "NURA_UNUSED_ATTR static inline int32_t nura_check_idx(int64_t idx, int32_t len, const char *file, int32_t line) {\n"
        "    nura_bounds_check(idx, len, file, line);\n"
        "    return (int32_t)idx;\n"
        "}\n"
        "\n"
        "NURA_UNUSED_ATTR static inline int32_t nura_str_len(NuraStr s) {\n"
        "    return s.len;\n"
        "}\n"
        "\n"
        "NURA_UNUSED_ATTR static inline bool nura_str_eq(NuraStr a, NuraStr b) {\n"
        "    if (a.len != b.len) {\n"
        "        return false;\n"
        "    }\n"
        "    if (a.len <= 0) {\n"
        "        return true;\n"
        "    }\n"
        "    if (a.data == NULL || b.data == NULL) {\n"
        "        return a.data == b.data;\n"
        "    }\n"
        "    return memcmp(a.data, b.data, (size_t)a.len) == 0;\n"
        "}\n"
        "\n"
        "NURA_UNUSED_ATTR static inline bool nura_str_contains(NuraStr haystack, NuraStr needle) {\n"
        "    int32_t i;\n"
        "    int32_t limit;\n"
        "    if (needle.len <= 0) {\n"
        "        return true;\n"
        "    }\n"
        "    if (haystack.len < needle.len || haystack.data == NULL || needle.data == NULL) {\n"
        "        return false;\n"
        "    }\n"
        "    limit = haystack.len - needle.len;\n"
        "    for (i = 0; i <= limit; i++) {\n"
        "        if (memcmp(haystack.data + i, needle.data, (size_t)needle.len) == 0) {\n"
        "            return true;\n"
        "        }\n"
        "    }\n"
        "    return false;\n"
        "}\n"
        "\n"
        "NURA_UNUSED_ATTR static inline uint8_t *nura_str_cstr(NuraArena *a, NuraStr s) {\n"
        "    int64_t n = (s.len > 0) ? (int64_t)s.len : 0;\n"
        "    uint8_t *buf = (uint8_t *)nura_arena_alloc(a, n + 1);\n"
        "    if (n > 0 && s.data != NULL) {\n"
        "        memcpy(buf, s.data, (size_t)n);\n"
        "    }\n"
        "    buf[n] = '\\0';\n"
        "    return buf;\n"
        "}\n\n",
        out);
    fputs(
        "NURA_UNUSED_ATTR static inline uint8_t nura_str_at(NuraStr s, int64_t idx, const char *file, int32_t line) {\n"
        "    nura_bounds_check(idx, s.len, file, line);\n"
        "    if (s.data == NULL) {\n"
        "        fprintf(stderr, \"panic: null string data at %s:%d\\n\",\n"
        "                (file != NULL) ? file : \"<unknown>\", (int)line);\n"
        "        exit(1);\n"
        "    }\n"
        "    return s.data[idx];\n"
        "}\n"
        "\n"
        "NURA_UNUSED_ATTR static inline NuraStr nura_str_slice(NuraStr s, int64_t start, int64_t end, const char *file, int32_t line) {\n"
        "    NuraStr out;\n"
        "    nura_slice_check(start, end, s.len, file, line);\n"
        "    out.data = (s.data != NULL) ? (s.data + start) : NULL;\n"
        "    out.len = (int32_t)(end - start);\n"
        "    return out;\n"
        "}\n"
        "\n"
        "NURA_UNUSED_ATTR static inline void nura_print_str(NuraStr s) {\n"
        "    if (s.len > 0 && s.data != NULL) {\n"
        "        fwrite(s.data, 1u, (size_t)s.len, stdout);\n"
        "    }\n"
        "}\n"
        "\n"
        "NURA_UNUSED_ATTR static inline void nura_println_str(NuraStr s) {\n"
        "    nura_print_str(s);\n"
        "    fputc('\\n', stdout);\n"
        "}\n"
        "\n"
        "NURA_UNUSED_ATTR static inline void nura_print_i32(int32_t v) {\n"
        "    printf(\"%d\", (int)v);\n"
        "}\n"
        "\n"
        "NURA_UNUSED_ATTR static inline void nura_print_i64(int64_t v) {\n"
        "    printf(\"%lld\", (long long)v);\n"
        "}\n"
        "\n"
        "NURA_UNUSED_ATTR static inline void nura_print_u32(uint32_t v) {\n"
        "    printf(\"%u\", (unsigned int)v);\n"
        "}\n"
        "\n"
        "NURA_UNUSED_ATTR static inline void nura_print_u64(uint64_t v) {\n"
        "    printf(\"%llu\", (unsigned long long)v);\n"
        "}\n"
        "\n"
        "NURA_UNUSED_ATTR static inline void nura_print_f64(double v) {\n"
        "    printf(\"%g\", v);\n"
        "}\n"
        "\n"
        "NURA_UNUSED_ATTR static inline void nura_print_bool(bool v) {\n"
        "    fputs(v ? \"true\" : \"false\", stdout);\n"
        "}\n\n",
        out);
    fputs(
        "NURA_UNUSED_ATTR static inline void nura_fprint_str(FILE *fp, NuraStr s) {\n"
        "    if (s.len > 0 && s.data != NULL) {\n"
        "        fwrite(s.data, 1u, (size_t)s.len, fp);\n"
        "    }\n"
        "}\n"
        "\n"
        "NURA_UNUSED_ATTR static inline void nura_eprint_str(NuraStr s) {\n"
        "    nura_fprint_str(stderr, s);\n"
        "}\n"
        "\n"
        "NURA_UNUSED_ATTR static inline void nura_eprintln_str(NuraStr s) {\n"
        "    nura_fprint_str(stderr, s);\n"
        "    fputc('\\n', stderr);\n"
        "}\n"
        "\n"
        "NURA_UNUSED_ATTR static inline NuraStr nura_str_from_parts(const uint8_t *ptr, int32_t len, const char *file, int32_t line) {\n"
        "    NuraStr out;\n"
        "    if (len < 0 || (len > 0 && ptr == NULL)) {\n"
        "        fprintf(stderr, \"panic: invalid str_from_parts(len=%d) at %s:%d\\n\",\n"
        "                (int)len, (file != NULL) ? file : \"<unknown>\", (int)line);\n"
        "        fflush(stderr);\n"
        "        exit(1);\n"
        "    }\n"
        "    out.data = ptr;\n"
        "    out.len = len;\n"
        "    return out;\n"
        "}\n"
        "\n"
        "NURA_UNUSED_ATTR static inline void nura_mem_copy(uint8_t *dst, const uint8_t *src, int64_t len, const char *file, int32_t line) {\n"
        "    if (len < 0 || ((int64_t)(size_t)len != len) || (len > 0 && (dst == NULL || src == NULL))) {\n"
        "        fprintf(stderr, \"panic: invalid mem_copy(len=%lld) at %s:%d\\n\",\n"
        "                (long long)len, (file != NULL) ? file : \"<unknown>\", (int)line);\n"
        "        fflush(stderr);\n"
        "        exit(1);\n"
        "    }\n"
        "    if (len > 0) {\n"
        "        memmove(dst, src, (size_t)len);\n"
        "    }\n"
        "}\n\n",
        out);
    fputs(
        "NURA_UNUSED_ATTR static inline void nura_assert(bool cond, NuraStr msg, const char *file, int32_t line) {\n"
        "    if (!cond) {\n"
        "        fprintf(stderr, \"assertion failed at %s:%d: \",\n"
        "                (file != NULL) ? file : \"<unknown>\", (int)line);\n"
        "        nura_fprint_str(stderr, msg);\n"
        "        fputc('\\n', stderr);\n"
        "        fflush(stderr);\n"
        "        exit(1);\n"
        "    }\n"
        "}\n"
        "\n"
        "NURA_UNUSED_ATTR static inline void nura_assert_eq_i32(int32_t actual, int32_t expected, NuraStr msg, const char *file, int32_t line) {\n"
        "    if (actual != expected) {\n"
        "        fprintf(stderr, \"assertion failed at %s:%d (actual=%d, expected=%d): \",\n"
        "                (file != NULL) ? file : \"<unknown>\", (int)line, (int)actual, (int)expected);\n"
        "        nura_fprint_str(stderr, msg);\n"
        "        fputc('\\n', stderr);\n"
        "        fflush(stderr);\n"
        "        exit(1);\n"
        "    }\n"
        "}\n"
        "\n"
        "NURA_UNUSED_ATTR static inline void nura_assert_eq_i64(int64_t actual, int64_t expected, NuraStr msg, const char *file, int32_t line) {\n"
        "    if (actual != expected) {\n"
        "        fprintf(stderr, \"assertion failed at %s:%d (actual=%lld, expected=%lld): \",\n"
        "                (file != NULL) ? file : \"<unknown>\", (int)line, (long long)actual, (long long)expected);\n"
        "        nura_fprint_str(stderr, msg);\n"
        "        fputc('\\n', stderr);\n"
        "        fflush(stderr);\n"
        "        exit(1);\n"
        "    }\n"
        "}\n"
        "\n"
        "NURA_UNUSED_ATTR static inline void nura_assert_eq_u32(uint32_t actual, uint32_t expected, NuraStr msg, const char *file, int32_t line) {\n"
        "    if (actual != expected) {\n"
        "        fprintf(stderr, \"assertion failed at %s:%d (actual=%u, expected=%u): \",\n"
        "                (file != NULL) ? file : \"<unknown>\", (int)line, (unsigned int)actual, (unsigned int)expected);\n"
        "        nura_fprint_str(stderr, msg);\n"
        "        fputc('\\n', stderr);\n"
        "        fflush(stderr);\n"
        "        exit(1);\n"
        "    }\n"
        "}\n\n",
        out);
    fputs(
        "NURA_UNUSED_ATTR static inline void nura_assert_eq_u64(uint64_t actual, uint64_t expected, NuraStr msg, const char *file, int32_t line) {\n"
        "    if (actual != expected) {\n"
        "        fprintf(stderr, \"assertion failed at %s:%d (actual=%llu, expected=%llu): \",\n"
        "                (file != NULL) ? file : \"<unknown>\", (int)line, (unsigned long long)actual, (unsigned long long)expected);\n"
        "        nura_fprint_str(stderr, msg);\n"
        "        fputc('\\n', stderr);\n"
        "        fflush(stderr);\n"
        "        exit(1);\n"
        "    }\n"
        "}\n"
        "\n"
        "NURA_UNUSED_ATTR static inline void nura_assert_eq_bool(bool actual, bool expected, NuraStr msg, const char *file, int32_t line) {\n"
        "    if (actual != expected) {\n"
        "        fprintf(stderr, \"assertion failed at %s:%d (actual=%s, expected=%s): \",\n"
        "                (file != NULL) ? file : \"<unknown>\", (int)line,\n"
        "                actual ? \"true\" : \"false\", expected ? \"true\" : \"false\");\n"
        "        nura_fprint_str(stderr, msg);\n"
        "        fputc('\\n', stderr);\n"
        "        fflush(stderr);\n"
        "        exit(1);\n"
        "    }\n"
        "}\n"
        "\n"
        "NURA_UNUSED_ATTR static inline void nura_assert_eq_str(NuraStr actual, NuraStr expected, NuraStr msg, const char *file, int32_t line) {\n"
        "    if (!nura_str_eq(actual, expected)) {\n"
        "        fprintf(stderr, \"assertion failed at %s:%d (actual=\\\"\", (file != NULL) ? file : \"<unknown>\", (int)line);\n"
        "        nura_fprint_str(stderr, actual);\n"
        "        fputs(\"\\\", expected=\\\"\", stderr);\n"
        "        nura_fprint_str(stderr, expected);\n"
        "        fputs(\"\\\"): \", stderr);\n"
        "        nura_fprint_str(stderr, msg);\n"
        "        fputc('\\n', stderr);\n"
        "        fflush(stderr);\n"
        "        exit(1);\n"
        "    }\n"
        "}\n\n",
        out);
    fputs(
        "NURA_UNUSED_ATTR static inline char *nura_dup_cpath(NuraStr path) {\n"
        "    char *buf;\n"
        "    if (path.len <= 0 || path.data == NULL) {\n"
        "        return NULL;\n"
        "    }\n"
        "    if (memchr(path.data, '\\0', (size_t)path.len) != NULL) {\n"
        "        return NULL;\n"
        "    }\n"
        "    buf = (char *)malloc((size_t)path.len + 1u);\n"
        "    if (buf == NULL) {\n"
        "        return NULL;\n"
        "    }\n"
        "    memcpy(buf, path.data, (size_t)path.len);\n"
        "    buf[path.len] = '\\0';\n"
        "    return buf;\n"
        "}\n"
        "\n"
        "NURA_UNUSED_ATTR static inline NuraStr nura_io_read_file_raw(NuraArena *a, NuraStr path, bool *out_ok) {\n"
        "    NuraStr empty;\n"
        "    char *cpath;\n"
        "    FILE *fp;\n"
        "    long pos;\n"
        "    int64_t sz;\n"
        "    uint8_t *buf;\n"
        "    int64_t total_read;\n"
        "    empty.data = NULL;\n"
        "    empty.len = 0;\n"
        "    if (out_ok != NULL) {\n"
        "        *out_ok = false;\n"
        "    }\n"
        "    if (a == NULL) {\n"
        "        return empty;\n"
        "    }\n"
        "    cpath = nura_dup_cpath(path);\n"
        "    if (cpath == NULL) {\n"
        "        return empty;\n"
        "    }\n"
        "    fp = fopen(cpath, \"rb\");\n"
        "    free(cpath);\n"
        "    if (fp == NULL) {\n"
        "        return empty;\n"
        "    }\n"
        "    if (fseek(fp, 0L, SEEK_END) != 0) {\n"
        "        fclose(fp);\n"
        "        return empty;\n"
        "    }\n"
        "    pos = ftell(fp);\n"
        "    sz = (int64_t)pos;\n"
        "    if (sz < 0 || sz > (int64_t)INT32_MAX) {\n"
        "        fclose(fp);\n"
        "        return empty;\n"
        "    }\n"
        "    if (fseek(fp, 0L, SEEK_SET) != 0) {\n"
        "        fclose(fp);\n"
        "        return empty;\n"
        "    }\n"
        "    if (sz == 0) {\n"
        "        fclose(fp);\n"
        "        if (out_ok != NULL) {\n"
        "            *out_ok = true;\n"
        "        }\n"
        "        return empty;\n"
        "    }\n"
        "    buf = (uint8_t *)nura_arena_alloc(a, sz);\n"
        "    total_read = 0;\n"
        "    while (total_read < sz) {\n"
        "        size_t chunk = fread(buf + total_read, 1u, (size_t)(sz - total_read), fp);\n"
        "        if (chunk == 0u) {\n"
        "            break;\n"
        "        }\n"
        "        total_read += (int64_t)chunk;\n"
        "    }\n"
        "    fclose(fp);\n"
        "    if (total_read != sz) {\n"
        "        return empty;\n"
        "    }\n"
        "    if (out_ok != NULL) {\n"
        "        *out_ok = true;\n"
        "    }\n"
        "    {\n"
        "        NuraStr res;\n"
        "        res.data = buf;\n"
        "        res.len = (int32_t)sz;\n"
        "        return res;\n"
        "    }\n"
        "}\n\n",
        out);
    fputs(
        "NURA_UNUSED_ATTR static inline bool nura_io_write_file_raw(NuraStr path, NuraStr content) {\n"
        "    char *cpath;\n"
        "    FILE *fp;\n"
        "    int64_t total_written = 0;\n"
        "    int64_t total_len;\n"
        "    bool write_ok = true;\n"
        "    if (content.len < 0 || (content.len > 0 && content.data == NULL)) {\n"
        "        return false;\n"
        "    }\n"
        "    cpath = nura_dup_cpath(path);\n"
        "    if (cpath == NULL) {\n"
        "        return false;\n"
        "    }\n"
        "    fp = fopen(cpath, \"wb\");\n"
        "    free(cpath);\n"
        "    if (fp == NULL) {\n"
        "        return false;\n"
        "    }\n"
        "    total_len = (int64_t)content.len;\n"
        "    while (total_written < total_len) {\n"
        "        size_t chunk = fwrite(content.data + total_written, 1u, (size_t)(total_len - total_written), fp);\n"
        "        if (chunk == 0u) {\n"
        "            write_ok = false;\n"
        "            break;\n"
        "        }\n"
        "        total_written += (int64_t)chunk;\n"
        "    }\n"
        "    if (fclose(fp) != 0) {\n"
        "        write_ok = false;\n"
        "    }\n"
        "    return write_ok && (total_written == total_len);\n"
        "}\n"
        "\n"
        "NURA_UNUSED_ATTR static inline bool nura_io_file_exists_raw(NuraStr path) {\n"
        "    char *cpath = nura_dup_cpath(path);\n"
        "    FILE *fp;\n"
        "    if (cpath == NULL) {\n"
        "        return false;\n"
        "    }\n"
        "    fp = fopen(cpath, \"rb\");\n"
        "    free(cpath);\n"
        "    if (fp != NULL) {\n"
        "        fclose(fp);\n"
        "        return true;\n"
        "    }\n"
        "    return false;\n"
        "}\n"
        "\n"
        "NURA_UNUSED_ATTR static inline bool nura_io_remove_file_raw(NuraStr path) {\n"
        "    char *cpath = nura_dup_cpath(path);\n"
        "    int rc;\n"
        "    if (cpath == NULL) {\n"
        "        return false;\n"
        "    }\n"
        "    rc = remove(cpath);\n"
        "    free(cpath);\n"
        "    return rc == 0;\n"
        "}\n"
        "\n"
        "NURA_UNUSED_ATTR static inline void nura_exit_code(int32_t code) {\n"
        "    exit((int)code);\n"
        "}\n\n",
        out);
}

/* ========================================================================= */
/* 5. Enums, Structs, Slices, Arrays & Unified Topological Ordering          */
/* ========================================================================= */

static void emit_enums(CodegenCtx *ctx) {
    size_t i;
    size_t v;

    for (i = 0u; i < ctx->sema->enum_count; i++) {
        const Decl *d = ctx->sema->enums[i];
        const char *name = d->as.enum_decl.name;
        fprintf(ctx->out, "typedef enum nura_e_%s {\n", name);
        if (d->as.enum_decl.variant_count == 0u) {
            fprintf(ctx->out, "    nura_e_%s__empty = 0\n", name);
        } else {
            for (v = 0u; v < d->as.enum_decl.variant_count; v++) {
                fprintf(ctx->out, "    nura_e_%s_%s%s\n",
                        name,
                        d->as.enum_decl.variants[v],
                        (v + 1u < d->as.enum_decl.variant_count) ? "," : "");
            }
        }
        fprintf(ctx->out, "} nura_e_%s;\n\n", name);
    }
}

static void emit_forward_typedefs(CodegenCtx *ctx) {
    size_t i;

    for (i = 0u; i < ctx->sema->ordered_struct_count; i++) {
        const Decl *d = ctx->sema->ordered_structs[i];
        const char *name = d->as.struct_decl.name;
        fprintf(ctx->out, "typedef struct nura_t_%s nura_t_%s;\n", name, name);
    }
    for (i = 0u; i < ctx->sema->slice_type_count; i++) {
        const SemaType *st = ctx->sema->slice_types[i];
        fputs("typedef struct NuraSlice_", ctx->out);
        if (!emit_mangled_type(ctx, st->as.inner)) {
            return;
        }
        fputs(" NuraSlice_", ctx->out);
        if (!emit_mangled_type(ctx, st->as.inner)) {
            return;
        }
        fputs(";\n", ctx->out);
    }
    for (i = 0u; i < ctx->sema->array_type_count; i++) {
        const SemaType *at = ctx->sema->array_types[i];
        fprintf(ctx->out, "typedef struct NuraArr_%llu_", (unsigned long long)at->as.array.length);
        if (!emit_mangled_type(ctx, at->as.array.elem)) {
            return;
        }
        fprintf(ctx->out, " NuraArr_%llu_", (unsigned long long)at->as.array.length);
        if (!emit_mangled_type(ctx, at->as.array.elem)) {
            return;
        }
        fputs(";\n", ctx->out);
    }
    if (ctx->sema->ordered_struct_count > 0u ||
        ctx->sema->slice_type_count > 0u ||
        ctx->sema->array_type_count > 0u) {
        fputc('\n', ctx->out);
    }
}

static void emit_slice_structs(CodegenCtx *ctx) {
    size_t i;

    for (i = 0u; i < ctx->sema->slice_type_count; i++) {
        const SemaType *st = ctx->sema->slice_types[i];
        fputs("struct NuraSlice_", ctx->out);
        if (!emit_mangled_type(ctx, st->as.inner)) {
            return;
        }
        fputs(" {\n    ", ctx->out);
        if (!emit_c_type(ctx, st->as.inner)) {
            return;
        }
        if (st->as.inner != NULL && st->as.inner->kind == SEMA_POINTER) {
            fputs("*data;\n    int32_t len;\n};\n\n", ctx->out);
        } else {
            fputs(" *data;\n    int32_t len;\n};\n\n", ctx->out);
        }
    }
}

static bool has_slice_type(const SemaResult *sema, const SemaType *elem) {
    size_t i;
    for (i = 0u; i < sema->slice_type_count; i++) {
        if (sema_type_eq(sema->slice_types[i]->as.inner, elem)) {
            return true;
        }
    }
    return false;
}

static bool topo_visit_node(CodegenCtx *ctx, size_t node, uint8_t *state);

static bool topo_visit_dep(CodegenCtx *ctx, const SemaType *t, uint8_t *state) {
    size_t i;
    size_t ns = ctx->sema->ordered_struct_count;
    size_t na = ctx->sema->array_type_count;

    if (t == NULL) {
        return true;
    }
    if (t->kind == SEMA_STRUCT) {
        for (i = 0u; i < ns; i++) {
            if (ctx->sema->ordered_structs[i] == t->as.decl) {
                return topo_visit_node(ctx, i, state);
            }
        }
    } else if (t->kind == SEMA_ARRAY) {
        for (i = 0u; i < na; i++) {
            if (sema_type_eq(ctx->sema->array_types[i], t)) {
                return topo_visit_node(ctx, ns + i, state);
            }
        }
    }
    return true;
}

static bool topo_visit_node(CodegenCtx *ctx, size_t node, uint8_t *state) {
    size_t ns = ctx->sema->ordered_struct_count;
    size_t f;

    if (state[node] == 2u) {
        return true;
    }
    if (state[node] == 1u) {
        cg_fail(ctx, "internal compiler error: value-dependency cycle during codegen");
        return false;
    }
    state[node] = 1u;

    if (node < ns) {
        const Decl *d = ctx->sema->ordered_structs[node];
        for (f = 0u; f < d->as.struct_decl.field_count; f++) {
            if (!topo_visit_dep(ctx, d->as.struct_decl.fields[f].sema_type, state)) {
                return false;
            }
        }
        fprintf(ctx->out, "struct nura_t_%s {\n", d->as.struct_decl.name);
        if (d->as.struct_decl.field_count == 0u) {
            fputs("    uint8_t _nura_dummy;\n", ctx->out);
        } else {
            for (f = 0u; f < d->as.struct_decl.field_count; f++) {
                const StructFieldDecl *fld = &d->as.struct_decl.fields[f];
                fputs("    ", ctx->out);
                if (!emit_c_type(ctx, fld->sema_type)) {
                    return false;
                }
                if (fld->sema_type != NULL && fld->sema_type->kind == SEMA_POINTER) {
                    fprintf(ctx->out, "nura_f_%s;\n", fld->name);
                } else {
                    fprintf(ctx->out, " nura_f_%s;\n", fld->name);
                }
            }
        }
        fputs("};\n\n", ctx->out);
    } else {
        const SemaType *at = ctx->sema->array_types[node - ns];
        if (!topo_visit_dep(ctx, at->as.array.elem, state)) {
            return false;
        }
        fprintf(ctx->out, "struct NuraArr_%llu_", (unsigned long long)at->as.array.length);
        if (!emit_mangled_type(ctx, at->as.array.elem)) {
            return false;
        }
        fputs(" {\n    ", ctx->out);
        if (!emit_c_type(ctx, at->as.array.elem)) {
            return false;
        }
        if (at->as.array.elem != NULL && at->as.array.elem->kind == SEMA_POINTER) {
            fprintf(ctx->out, "data[%llu];\n};\n\n", (unsigned long long)at->as.array.length);
        } else {
            fprintf(ctx->out, " data[%llu];\n};\n\n", (unsigned long long)at->as.array.length);
        }
    }

    state[node] = 2u;
    return true;
}

static void emit_structs_and_arrays_topo(CodegenCtx *ctx) {
    size_t total = ctx->sema->ordered_struct_count + ctx->sema->array_type_count;
    uint8_t *state;
    size_t i;

    if (total == 0u) {
        return;
    }
    state = (uint8_t *)calloc(total, sizeof(uint8_t));
    if (state == NULL) {
        cg_fail(ctx, "out of memory sorting struct and array declarations");
        return;
    }
    for (i = 0u; i < total; i++) {
        if (!topo_visit_node(ctx, i, state)) {
            break;
        }
    }
    free(state);
}

static void emit_slice_and_array_helpers(CodegenCtx *ctx) {
    size_t i;

    for (i = 0u; i < ctx->sema->slice_type_count; i++) {
        const SemaType *st = ctx->sema->slice_types[i];
        StrBuf m;
        StrBuf elem_c;
        const char *ms;
        const char *ec;

        sb_init(&m);
        sb_init(&elem_c);
        mangle_type_sb(st->as.inner, &m);
        c_type_sb(st->as.inner, &elem_c);
        if (m.oom || elem_c.oom) {
            sb_free(&m);
            sb_free(&elem_c);
            cg_fail(ctx, "out of memory emitting slice helpers");
            return;
        }
        ms = sb_cstr(&m);
        ec = sb_cstr(&elem_c);

        fprintf(ctx->out,
                "NURA_UNUSED_ATTR static inline %s *nura_slice_ptr_%s(NuraSlice_%s s, int64_t idx, const char *file, int32_t line) {\n"
                "    nura_bounds_check(idx, s.len, file, line);\n"
                "    if (s.data == NULL) {\n"
                "        fprintf(stderr, \"panic: null slice data at %%s:%%d\\n\",\n"
                "                (file != NULL) ? file : \"<unknown>\", (int)line);\n"
                "        exit(1);\n"
                "    }\n"
                "    return &s.data[idx];\n"
                "}\n\n",
                ec, ms, ms);

        fprintf(ctx->out,
                "NURA_UNUSED_ATTR static inline NuraSlice_%s nura_slice_sub_%s(NuraSlice_%s s, int64_t start, int64_t end, const char *file, int32_t line) {\n"
                "    NuraSlice_%s out;\n"
                "    nura_slice_check(start, end, s.len, file, line);\n"
                "    out.data = (s.data != NULL) ? (s.data + start) : NULL;\n"
                "    out.len = (int32_t)(end - start);\n"
                "    return out;\n"
                "}\n\n",
                ms, ms, ms, ms);

        sb_free(&m);
        sb_free(&elem_c);
    }

    for (i = 0u; i < ctx->sema->array_type_count; i++) {
        const SemaType *at = ctx->sema->array_types[i];
        uint64_t n = at->as.array.length;
        StrBuf m;
        StrBuf elem_c;
        const char *ms;
        const char *ec;

        sb_init(&m);
        sb_init(&elem_c);
        mangle_type_sb(at->as.array.elem, &m);
        c_type_sb(at->as.array.elem, &elem_c);
        if (m.oom || elem_c.oom) {
            sb_free(&m);
            sb_free(&elem_c);
            cg_fail(ctx, "out of memory emitting array helpers");
            return;
        }
        ms = sb_cstr(&m);
        ec = sb_cstr(&elem_c);

        fprintf(ctx->out,
                "NURA_UNUSED_ATTR static inline %s *nura_arr_ptr_%llu_%s(NuraArr_%llu_%s *a, int64_t idx, const char *file, int32_t line) {\n"
                "    nura_bounds_check(idx, (int32_t)%lluU, file, line);\n"
                "    return &a->data[idx];\n"
                "}\n\n",
                ec, (unsigned long long)n, ms, (unsigned long long)n, ms, (unsigned long long)n);

        fprintf(ctx->out,
                "NURA_UNUSED_ATTR static inline %s nura_arr_at_%llu_%s(NuraArr_%llu_%s a, int64_t idx, const char *file, int32_t line) {\n"
                "    nura_bounds_check(idx, (int32_t)%lluU, file, line);\n"
                "    return a.data[idx];\n"
                "}\n\n",
                ec, (unsigned long long)n, ms, (unsigned long long)n, ms, (unsigned long long)n);

        if (has_slice_type(ctx->sema, at->as.array.elem)) {
            fprintf(ctx->out,
                    "NURA_UNUSED_ATTR static inline NuraSlice_%s nura_arr_slice_%llu_%s(NuraArr_%llu_%s *a, int64_t start, int64_t end, const char *file, int32_t line) {\n"
                    "    NuraSlice_%s out;\n"
                    "    nura_slice_check(start, end, (int32_t)%lluU, file, line);\n"
                    "    out.data = &a->data[start];\n"
                    "    out.len = (int32_t)(end - start);\n"
                    "    return out;\n"
                    "}\n\n",
                    ms, (unsigned long long)n, ms, (unsigned long long)n, ms, ms, (unsigned long long)n);
        }

        sb_free(&m);
        sb_free(&elem_c);
    }
}

/* ========================================================================= */
/* 6. Extern FN Stdlib Bridges & Prototypes                                  */
/* ========================================================================= */

typedef enum StdlibAbiKind {
    ABI_NONE = 0,
    ABI_VOID,
    ABI_PTR,
    ABI_INT,
    ABI_FLOAT
} StdlibAbiKind;

typedef struct StdlibBridgeSpec {
    const char *name;
    size_t arity;
    StdlibAbiKind ret_abi;
    StdlibAbiKind arg_abi[3];
    const char *arg_casts[3];
} StdlibBridgeSpec;

static bool type_matches_stdlib_param(const SemaType *t, StdlibAbiKind abi) {
    if (t == NULL) {
        return false;
    }
    switch (abi) {
        case ABI_PTR:
            return t->kind == SEMA_POINTER;
        case ABI_INT:
            return t->kind == SEMA_U8 || t->kind == SEMA_I32 || t->kind == SEMA_I64 ||
                   t->kind == SEMA_U32 || t->kind == SEMA_U64;
        case ABI_FLOAT:
            return t->kind == SEMA_F32 || t->kind == SEMA_F64;
        default:
            return false;
    }
}

static bool type_matches_stdlib_ret(const SemaType *t, StdlibAbiKind abi) {
    if (t == NULL) {
        return false;
    }
    if (abi == ABI_VOID) {
        return t->kind == SEMA_VOID;
    }
    if (t->kind == SEMA_VOID) {
        return true;
    }
    return type_matches_stdlib_param(t, abi);
}

static const StdlibBridgeSpec *find_stdlib_bridge(const char *name) {
    static const StdlibBridgeSpec specs[] = {
        { "puts",     1u, ABI_INT,   { ABI_PTR,  ABI_NONE, ABI_NONE }, { "(const char *)", NULL, NULL } },
        { "putchar",  1u, ABI_INT,   { ABI_INT,  ABI_NONE, ABI_NONE }, { "(int)", NULL, NULL } },
        { "remove",   1u, ABI_INT,   { ABI_PTR,  ABI_NONE, ABI_NONE }, { "(const char *)", NULL, NULL } },
        { "rename",   2u, ABI_INT,   { ABI_PTR,  ABI_PTR,  ABI_NONE }, { "(const char *)", "(const char *)", NULL } },
        { "perror",   1u, ABI_VOID,  { ABI_PTR,  ABI_NONE, ABI_NONE }, { "(const char *)", NULL, NULL } },
        { "exit",     1u, ABI_VOID,  { ABI_INT,  ABI_NONE, ABI_NONE }, { "(int)", NULL, NULL } },
        { "abort",    0u, ABI_VOID,  { ABI_NONE, ABI_NONE, ABI_NONE }, { NULL, NULL, NULL } },
        { "abs",      1u, ABI_INT,   { ABI_INT,  ABI_NONE, ABI_NONE }, { "(int)", NULL, NULL } },
        { "labs",     1u, ABI_INT,   { ABI_INT,  ABI_NONE, ABI_NONE }, { "(long)", NULL, NULL } },
        { "atoi",     1u, ABI_INT,   { ABI_PTR,  ABI_NONE, ABI_NONE }, { "(const char *)", NULL, NULL } },
        { "atol",     1u, ABI_INT,   { ABI_PTR,  ABI_NONE, ABI_NONE }, { "(const char *)", NULL, NULL } },
        { "atof",     1u, ABI_FLOAT, { ABI_PTR,  ABI_NONE, ABI_NONE }, { "(const char *)", NULL, NULL } },
        { "strtol",   3u, ABI_INT,   { ABI_PTR,  ABI_PTR,  ABI_INT  }, { "(const char *)", "(char **)", "(int)" } },
        { "strtoul",  3u, ABI_INT,   { ABI_PTR,  ABI_PTR,  ABI_INT  }, { "(const char *)", "(char **)", "(int)" } },
        { "strtod",   2u, ABI_FLOAT, { ABI_PTR,  ABI_PTR,  ABI_NONE }, { "(const char *)", "(char **)", NULL } },
        { "getenv",   1u, ABI_PTR,   { ABI_PTR,  ABI_NONE, ABI_NONE }, { "(const char *)", NULL, NULL } },
        { "system",   1u, ABI_INT,   { ABI_PTR,  ABI_NONE, ABI_NONE }, { "(const char *)", NULL, NULL } },
        { "strlen",   1u, ABI_INT,   { ABI_PTR,  ABI_NONE, ABI_NONE }, { "(const char *)", NULL, NULL } },
        { "strcmp",   2u, ABI_INT,   { ABI_PTR,  ABI_PTR,  ABI_NONE }, { "(const char *)", "(const char *)", NULL } },
        { "strncmp",  3u, ABI_INT,   { ABI_PTR,  ABI_PTR,  ABI_INT  }, { "(const char *)", "(const char *)", "(size_t)" } },
        { "strchr",   2u, ABI_PTR,   { ABI_PTR,  ABI_INT,  ABI_NONE }, { "(const char *)", "(int)", NULL } },
        { "strrchr",  2u, ABI_PTR,   { ABI_PTR,  ABI_INT,  ABI_NONE }, { "(const char *)", "(int)", NULL } },
        { "strstr",   2u, ABI_PTR,   { ABI_PTR,  ABI_PTR,  ABI_NONE }, { "(const char *)", "(const char *)", NULL } },
        { "malloc",   1u, ABI_PTR,   { ABI_INT,  ABI_NONE, ABI_NONE }, { "(size_t)", NULL, NULL } },
        { "calloc",   2u, ABI_PTR,   { ABI_INT,  ABI_INT,  ABI_NONE }, { "(size_t)", "(size_t)", NULL } },
        { "realloc",  2u, ABI_PTR,   { ABI_PTR,  ABI_INT,  ABI_NONE }, { "(void *)", "(size_t)", NULL } },
        { "free",     1u, ABI_VOID,  { ABI_PTR,  ABI_NONE, ABI_NONE }, { "(void *)", NULL, NULL } },
        { "memcpy",   3u, ABI_PTR,   { ABI_PTR,  ABI_PTR,  ABI_INT  }, { "(void *)", "(const void *)", "(size_t)" } },
        { "memmove",  3u, ABI_PTR,   { ABI_PTR,  ABI_PTR,  ABI_INT  }, { "(void *)", "(const void *)", "(size_t)" } },
        { "memset",   3u, ABI_PTR,   { ABI_PTR,  ABI_INT,  ABI_INT  }, { "(void *)", "(int)", "(size_t)" } },
        { "memcmp",   3u, ABI_INT,   { ABI_PTR,  ABI_PTR,  ABI_INT  }, { "(const void *)", "(const void *)", "(size_t)" } },
        { "memchr",   3u, ABI_PTR,   { ABI_PTR,  ABI_INT,  ABI_INT  }, { "(const void *)", "(int)", "(size_t)" } },
        { "rand",     0u, ABI_INT,   { ABI_NONE, ABI_NONE, ABI_NONE }, { NULL, NULL, NULL } },
        { "srand",    1u, ABI_VOID,  { ABI_INT,  ABI_NONE, ABI_NONE }, { "(unsigned int)", NULL, NULL } }
    };
    size_t i;

    if (name == NULL) {
        return NULL;
    }
    for (i = 0u; i < sizeof(specs) / sizeof(specs[0]); i++) {
        if (strcmp(name, specs[i].name) == 0) {
            return &specs[i];
        }
    }
    return NULL;
}

static void emit_extern_decls(CodegenCtx *ctx) {
    size_t i;
    size_t p;

    for (i = 0u; i < ctx->sema->extern_fn_count; i++) {
        const Decl *d = ctx->sema->extern_fns[i];
        const char *name = d->as.fn_decl.name;
        const StdlibBridgeSpec *bridge = find_stdlib_bridge(name);
        size_t pcount = d->as.fn_decl.param_count;

        if (bridge != NULL) {
            bool c_returns_void = (bridge->ret_abi == ABI_VOID);
            if (pcount != bridge->arity) {
                if (ctx->diag != NULL) {
                    diag_error(ctx->diag, d->span,
                               "extern fn '%s' expects %llu parameter(s) to match C standard library signature, got %llu",
                               name, (unsigned long long)bridge->arity, (unsigned long long)pcount);
                }
                ctx->failed = true;
                return;
            }
            for (p = 0u; p < pcount; p++) {
                if (!type_matches_stdlib_param(d->as.fn_decl.params[p].sema_type, bridge->arg_abi[p])) {
                    if (ctx->diag != NULL) {
                        diag_error(ctx->diag, d->as.fn_decl.params[p].span,
                                   "extern fn '%s' parameter %llu is incompatible with C standard library signature",
                                   name, (unsigned long long)(p + 1u));
                    }
                    ctx->failed = true;
                    return;
                }
            }
            if (!type_matches_stdlib_ret(d->sema_type, bridge->ret_abi)) {
                if (ctx->diag != NULL) {
                    diag_error(ctx->diag, d->span,
                               "extern fn '%s' return type is incompatible with C standard library signature",
                               name);
                }
                ctx->failed = true;
                return;
            }
            fputs("NURA_UNUSED_ATTR static inline ", ctx->out);
            if (!emit_c_type(ctx, d->sema_type)) {
                return;
            }
            if (d->sema_type != NULL && d->sema_type->kind == SEMA_POINTER) {
                fprintf(ctx->out, "nura_ext_%s(", name);
            } else {
                fprintf(ctx->out, " nura_ext_%s(", name);
            }
            if (pcount == 0u) {
                fputs("void", ctx->out);
            } else {
                for (p = 0u; p < pcount; p++) {
                    const SemaType *pt = d->as.fn_decl.params[p].sema_type;
                    if (p > 0u) {
                        fputs(", ", ctx->out);
                    }
                    if (!emit_c_type(ctx, pt)) {
                        return;
                    }
                    if (pt != NULL && pt->kind == SEMA_POINTER) {
                        fprintf(ctx->out, "p%llu", (unsigned long long)p);
                    } else {
                        fprintf(ctx->out, " p%llu", (unsigned long long)p);
                    }
                }
            }
            fputs(") {\n    ", ctx->out);
            if (d->sema_type != NULL && d->sema_type->kind != SEMA_VOID) {
                if (c_returns_void) {
                    fprintf(ctx->out, "%s(", name);
                } else {
                    fputs("return (", ctx->out);
                    if (!emit_c_type(ctx, d->sema_type)) {
                        return;
                    }
                    fprintf(ctx->out, ")%s(", name);
                }
            } else {
                if (!c_returns_void) {
                    fputs("(void)", ctx->out);
                }
                fprintf(ctx->out, "%s(", name);
            }
            for (p = 0u; p < pcount; p++) {
                if (p > 0u) {
                    fputs(", ", ctx->out);
                }
                fprintf(ctx->out, "%sp%llu",
                        (bridge->arg_casts[p] != NULL) ? bridge->arg_casts[p] : "",
                        (unsigned long long)p);
            }
            fputs(");\n", ctx->out);
            if (d->sema_type != NULL && d->sema_type->kind != SEMA_VOID && c_returns_void) {
                fputs("    return (", ctx->out);
                if (!emit_c_type(ctx, d->sema_type)) {
                    return;
                }
                fputs(")0;\n", ctx->out);
            }
            fputs("}\n\n", ctx->out);
        } else {
            fputs("extern ", ctx->out);
            if (!emit_c_type(ctx, d->sema_type)) {
                return;
            }
            if (d->sema_type != NULL && d->sema_type->kind == SEMA_POINTER) {
                fprintf(ctx->out, "%s(", name);
            } else {
                fprintf(ctx->out, " %s(", name);
            }
            if (pcount == 0u) {
                fputs("void", ctx->out);
            } else {
                for (p = 0u; p < pcount; p++) {
                    const SemaType *pt = d->as.fn_decl.params[p].sema_type;
                    if (p > 0u) {
                        fputs(", ", ctx->out);
                    }
                    if (!emit_c_type(ctx, pt)) {
                        return;
                    }
                    if (pt != NULL && pt->kind == SEMA_POINTER) {
                        fprintf(ctx->out, "p%llu", (unsigned long long)p);
                    } else {
                        fprintf(ctx->out, " p%llu", (unsigned long long)p);
                    }
                }
            }
            fputs(");\n", ctx->out);
        }
    }
    if (ctx->sema->extern_fn_count > 0u) {
        fputc('\n', ctx->out);
    }
}

static void emit_fn_prototypes(CodegenCtx *ctx) {
    size_t i;
    size_t p;

    for (i = 0u; i < ctx->sema->fn_count; i++) {
        const Decl *d = ctx->sema->fns[i];
        size_t pcount = d->as.fn_decl.param_count;

        if (!emit_c_type(ctx, d->sema_type)) {
            return;
        }
        if (d->sema_type != NULL && d->sema_type->kind == SEMA_POINTER) {
            fprintf(ctx->out, "nura_fn_%s(", d->as.fn_decl.name);
        } else {
            fprintf(ctx->out, " nura_fn_%s(", d->as.fn_decl.name);
        }
        if (pcount == 0u) {
            fputs("void", ctx->out);
        } else {
            for (p = 0u; p < pcount; p++) {
                const ParamDecl *pd = &d->as.fn_decl.params[p];
                if (p > 0u) {
                    fputs(", ", ctx->out);
                }
                if (!emit_c_type(ctx, pd->sema_type)) {
                    return;
                }
                if (pd->sema_type != NULL && pd->sema_type->kind == SEMA_POINTER) {
                    fprintf(ctx->out, "nura_v_%s_%u", pd->name, (unsigned int)pd->sym_id);
                } else {
                    fprintf(ctx->out, " nura_v_%s_%u", pd->name, (unsigned int)pd->sym_id);
                }
            }
        }
        fputs(");\n", ctx->out);
    }
    if (ctx->sema->fn_count > 0u) {
        fputc('\n', ctx->out);
    }
}

/* ========================================================================= */
/* 7. Expressions & Lvalues                                                  */
/* ========================================================================= */

static void emit_c_escaped_str_literal(FILE *out, const char *data, size_t len) {
    size_t i;
    bool prev_q = false;

    fputc('"', out);
    if (data != NULL) {
        for (i = 0u; i < len; i++) {
            unsigned char ch = (unsigned char)data[i];
            switch (ch) {
                case '\n':
                    fputs("\\n", out);
                    prev_q = false;
                    break;
                case '\r':
                    fputs("\\r", out);
                    prev_q = false;
                    break;
                case '\t':
                    fputs("\\t", out);
                    prev_q = false;
                    break;
                case '"':
                    fputs("\\\"", out);
                    prev_q = false;
                    break;
                case '\\':
                    fputs("\\\\", out);
                    prev_q = false;
                    break;
                case '?':
                    if (prev_q) {
                        fputs("\\?", out);
                    } else {
                        fputc('?', out);
                    }
                    prev_q = true;
                    break;
                default:
                    if (ch >= 0x20u && ch <= 0x7Eu) {
                        fputc((int)ch, out);
                    } else {
                        fprintf(out, "\\%03o", (unsigned int)ch);
                    }
                    prev_q = false;
                    break;
            }
        }
    }
    fputc('"', out);
}

static void emit_span_loc_args(CodegenCtx *ctx, Span span) {
    const char *path = (span.file != NULL && span.file->path != NULL) ? span.file->path : "<unknown>";
    uint32_t line = (span.line > 0u) ? span.line : 1u;

    fputs(", ", ctx->out);
    emit_c_escaped_str_literal(ctx->out, path, strlen(path));
    fprintf(ctx->out, ", (int32_t)%u", (unsigned int)line);
}

static bool is_addressable_lvalue_expr(const Expr *e) {
    if (e == NULL) {
        return false;
    }
    switch (e->kind) {
        case EXPR_IDENT:
            return true;
        case EXPR_UNARY:
            return e->as.unary.op == UNOP_DEREF;
        case EXPR_FIELD:
            if (e->is_field_len) {
                return false;
            }
            if (e->as.field.object != NULL &&
                e->as.field.object->sema_type != NULL &&
                e->as.field.object->sema_type->kind == SEMA_POINTER) {
                return true;
            }
            return is_addressable_lvalue_expr(e->as.field.object);
        case EXPR_INDEX:
            if (e->as.index.object != NULL && e->as.index.object->sema_type != NULL) {
                SemaTypeKind k = e->as.index.object->sema_type->kind;
                if (k == SEMA_POINTER || k == SEMA_SLICE) {
                    return true;
                }
                if (k == SEMA_ARRAY) {
                    return is_addressable_lvalue_expr(e->as.index.object);
                }
            }
            return false;
        default:
            return false;
    }
}

static void emit_expr(CodegenCtx *ctx, const Expr *e);

static void emit_lvalue(CodegenCtx *ctx, const Expr *e) {
    if (e == NULL || ctx->failed) {
        return;
    }
    switch (e->kind) {
        case EXPR_IDENT:
            fprintf(ctx->out, "nura_v_%s_%u", e->as.ident, (unsigned int)e->sym_id);
            break;
        case EXPR_UNARY:
            if (e->as.unary.op == UNOP_DEREF) {
                fputs("(*(", ctx->out);
                emit_expr(ctx, e->as.unary.operand);
                fputs("))", ctx->out);
            } else {
                cg_fail(ctx, "invalid unary lvalue in codegen");
            }
            break;
        case EXPR_FIELD: {
            const Expr *obj = e->as.field.object;
            if (obj != NULL && obj->sema_type != NULL && obj->sema_type->kind == SEMA_POINTER) {
                fputs("((", ctx->out);
                emit_expr(ctx, obj);
                fprintf(ctx->out, ")->nura_f_%s)", e->as.field.field_name);
            } else {
                fputs("((", ctx->out);
                emit_lvalue(ctx, obj);
                fprintf(ctx->out, ").nura_f_%s)", e->as.field.field_name);
            }
            break;
        }
        case EXPR_INDEX: {
            const Expr *obj = e->as.index.object;
            const Expr *idx = e->as.index.index;
            SemaType *obj_t = (obj != NULL) ? obj->sema_type : NULL;

            if (obj_t != NULL && obj_t->kind == SEMA_ARRAY) {
                fputs("(*nura_arr_ptr_", ctx->out);
                fprintf(ctx->out, "%llu_", (unsigned long long)obj_t->as.array.length);
                if (!emit_mangled_type(ctx, obj_t->as.array.elem)) {
                    return;
                }
                fputs("(&(", ctx->out);
                emit_lvalue(ctx, obj);
                fputs("), (int64_t)(", ctx->out);
                emit_expr(ctx, idx);
                fputc(')', ctx->out);
                emit_span_loc_args(ctx, e->span);
                fputs("))", ctx->out);
            } else if (obj_t != NULL && obj_t->kind == SEMA_SLICE) {
                fputs("(*nura_slice_ptr_", ctx->out);
                if (!emit_mangled_type(ctx, obj_t->as.inner)) {
                    return;
                }
                fputs("((", ctx->out);
                emit_expr(ctx, obj);
                fputs("), (int64_t)(", ctx->out);
                emit_expr(ctx, idx);
                fputc(')', ctx->out);
                emit_span_loc_args(ctx, e->span);
                fputs("))", ctx->out);
            } else if (obj_t != NULL && obj_t->kind == SEMA_POINTER) {
                fputs("((", ctx->out);
                emit_expr(ctx, obj);
                fputs(")[", ctx->out);
                emit_expr(ctx, idx);
                fputs("])", ctx->out);
            } else {
                cg_fail(ctx, "invalid index lvalue in codegen");
            }
            break;
        }
        default:
            cg_fail(ctx, "invalid lvalue expression in codegen");
            break;
    }
}

static void emit_addr_of(CodegenCtx *ctx, const Expr *operand) {
    if (operand == NULL || ctx->failed) {
        return;
    }
    if (operand->kind == EXPR_INDEX && operand->as.index.object != NULL &&
        operand->as.index.object->sema_type != NULL) {
        const Expr *obj = operand->as.index.object;
        const Expr *idx = operand->as.index.index;
        SemaType *obj_t = obj->sema_type;
        if (obj_t->kind == SEMA_ARRAY) {
            fputs("nura_arr_ptr_", ctx->out);
            fprintf(ctx->out, "%llu_", (unsigned long long)obj_t->as.array.length);
            if (!emit_mangled_type(ctx, obj_t->as.array.elem)) {
                return;
            }
            fputs("(&(", ctx->out);
            emit_lvalue(ctx, obj);
            fputs("), (int64_t)(", ctx->out);
            emit_expr(ctx, idx);
            fputc(')', ctx->out);
            emit_span_loc_args(ctx, operand->span);
            fputc(')', ctx->out);
            return;
        }
        if (obj_t->kind == SEMA_SLICE) {
            fputs("nura_slice_ptr_", ctx->out);
            if (!emit_mangled_type(ctx, obj_t->as.inner)) {
                return;
            }
            fputs("((", ctx->out);
            emit_expr(ctx, obj);
            fputs("), (int64_t)(", ctx->out);
            emit_expr(ctx, idx);
            fputc(')', ctx->out);
            emit_span_loc_args(ctx, operand->span);
            fputc(')', ctx->out);
            return;
        }
    }
    if (operand->kind == EXPR_UNARY && operand->as.unary.op == UNOP_DEREF) {
        emit_expr(ctx, operand->as.unary.operand);
        return;
    }
    fputs("(&(", ctx->out);
    emit_lvalue(ctx, operand);
    fputs("))", ctx->out);
}

static const char *binop_c_str(BinaryOp op) {
    switch (op) {
        case BINOP_MUL:    return "*";
        case BINOP_DIV:    return "/";
        case BINOP_MOD:    return "%";
        case BINOP_ADD:    return "+";
        case BINOP_SUB:    return "-";
        case BINOP_SHL:    return "<<";
        case BINOP_SHR:    return ">>";
        case BINOP_LT:     return "<";
        case BINOP_LE:     return "<=";
        case BINOP_GT:     return ">";
        case BINOP_GE:     return ">=";
        case BINOP_EQ:     return "==";
        case BINOP_NEQ:    return "!=";
        case BINOP_BITAND: return "&";
        case BINOP_BITXOR: return "^";
        case BINOP_BITOR:  return "|";
        case BINOP_AND:    return "&&";
        case BINOP_OR:     return "||";
    }
    return "+";
}

static void emit_builtin_call(CodegenCtx *ctx, const Expr *e) {
    Expr *const *args = e->as.call.args;

    switch (e->builtin_kind) {
        case BUILTIN_ARENA_ALLOC:
            fputs("((uint8_t *)nura_arena_alloc(", ctx->out);
            emit_expr(ctx, args[0]);
            fputs(", (int64_t)(", ctx->out);
            emit_expr(ctx, args[1]);
            fputs(")))", ctx->out);
            break;
        case BUILTIN_ARENA_USED:
            fputs("nura_arena_used(", ctx->out);
            emit_expr(ctx, args[0]);
            fputc(')', ctx->out);
            break;
        case BUILTIN_ARENA_RESET:
            fputs("nura_arena_reset(", ctx->out);
            emit_expr(ctx, args[0]);
            fputc(')', ctx->out);
            break;
        case BUILTIN_STR_LEN:
            fputs("nura_str_len(", ctx->out);
            emit_expr(ctx, args[0]);
            fputc(')', ctx->out);
            break;
        case BUILTIN_STR_EQ:
            fputs("nura_str_eq(", ctx->out);
            emit_expr(ctx, args[0]);
            fputs(", ", ctx->out);
            emit_expr(ctx, args[1]);
            fputc(')', ctx->out);
            break;
        case BUILTIN_STR_CONTAINS:
            fputs("nura_str_contains(", ctx->out);
            emit_expr(ctx, args[0]);
            fputs(", ", ctx->out);
            emit_expr(ctx, args[1]);
            fputc(')', ctx->out);
            break;
        case BUILTIN_STR_CSTR:
            fputs("nura_str_cstr(", ctx->out);
            emit_expr(ctx, args[0]);
            fputs(", ", ctx->out);
            emit_expr(ctx, args[1]);
            fputc(')', ctx->out);
            break;
        case BUILTIN_PRINT_STR:
            fputs("nura_print_str(", ctx->out);
            emit_expr(ctx, args[0]);
            fputc(')', ctx->out);
            break;
        case BUILTIN_PRINTLN_STR:
            fputs("nura_println_str(", ctx->out);
            emit_expr(ctx, args[0]);
            fputc(')', ctx->out);
            break;
        case BUILTIN_PRINT_I32:
            fputs("nura_print_i32(", ctx->out);
            emit_expr(ctx, args[0]);
            fputc(')', ctx->out);
            break;
        case BUILTIN_PRINT_I64:
            fputs("nura_print_i64(", ctx->out);
            emit_expr(ctx, args[0]);
            fputc(')', ctx->out);
            break;
        case BUILTIN_PRINT_U32:
            fputs("nura_print_u32(", ctx->out);
            emit_expr(ctx, args[0]);
            fputc(')', ctx->out);
            break;
        case BUILTIN_PRINT_U64:
            fputs("nura_print_u64(", ctx->out);
            emit_expr(ctx, args[0]);
            fputc(')', ctx->out);
            break;
        case BUILTIN_PRINT_F64:
            fputs("nura_print_f64(", ctx->out);
            emit_expr(ctx, args[0]);
            fputc(')', ctx->out);
            break;
        case BUILTIN_PRINT_BOOL:
            fputs("nura_print_bool(", ctx->out);
            emit_expr(ctx, args[0]);
            fputc(')', ctx->out);
            break;
        case BUILTIN_SIZE_OF:
            fputs("((int64_t)sizeof(", ctx->out);
            if (!emit_c_type(ctx, args[0]->sema_type)) {
                return;
            }
            fputs("))", ctx->out);
            break;
        case BUILTIN_STR_FROM_PARTS:
            fputs("nura_str_from_parts((", ctx->out);
            emit_expr(ctx, args[0]);
            fputs("), (int32_t)(", ctx->out);
            emit_expr(ctx, args[1]);
            fputc(')', ctx->out);
            emit_span_loc_args(ctx, e->span);
            fputc(')', ctx->out);
            break;
        case BUILTIN_MEM_COPY:
            fputs("nura_mem_copy((", ctx->out);
            emit_expr(ctx, args[0]);
            fputs("), (", ctx->out);
            emit_expr(ctx, args[1]);
            fputs("), (int64_t)(", ctx->out);
            emit_expr(ctx, args[2]);
            fputc(')', ctx->out);
            emit_span_loc_args(ctx, e->span);
            fputc(')', ctx->out);
            break;
        case BUILTIN_ASSERT:
            fputs("nura_assert((", ctx->out);
            emit_expr(ctx, args[0]);
            fputs("), (", ctx->out);
            emit_expr(ctx, args[1]);
            fputc(')', ctx->out);
            emit_span_loc_args(ctx, e->span);
            fputc(')', ctx->out);
            break;
        case BUILTIN_ASSERT_EQ_I32:
            fputs("nura_assert_eq_i32((", ctx->out);
            emit_expr(ctx, args[0]);
            fputs("), (", ctx->out);
            emit_expr(ctx, args[1]);
            fputs("), (", ctx->out);
            emit_expr(ctx, args[2]);
            fputc(')', ctx->out);
            emit_span_loc_args(ctx, e->span);
            fputc(')', ctx->out);
            break;
        case BUILTIN_ASSERT_EQ_I64:
            fputs("nura_assert_eq_i64((", ctx->out);
            emit_expr(ctx, args[0]);
            fputs("), (", ctx->out);
            emit_expr(ctx, args[1]);
            fputs("), (", ctx->out);
            emit_expr(ctx, args[2]);
            fputc(')', ctx->out);
            emit_span_loc_args(ctx, e->span);
            fputc(')', ctx->out);
            break;
        case BUILTIN_ASSERT_EQ_U32:
            fputs("nura_assert_eq_u32((", ctx->out);
            emit_expr(ctx, args[0]);
            fputs("), (", ctx->out);
            emit_expr(ctx, args[1]);
            fputs("), (", ctx->out);
            emit_expr(ctx, args[2]);
            fputc(')', ctx->out);
            emit_span_loc_args(ctx, e->span);
            fputc(')', ctx->out);
            break;
        case BUILTIN_ASSERT_EQ_U64:
            fputs("nura_assert_eq_u64((", ctx->out);
            emit_expr(ctx, args[0]);
            fputs("), (", ctx->out);
            emit_expr(ctx, args[1]);
            fputs("), (", ctx->out);
            emit_expr(ctx, args[2]);
            fputc(')', ctx->out);
            emit_span_loc_args(ctx, e->span);
            fputc(')', ctx->out);
            break;
        case BUILTIN_ASSERT_EQ_BOOL:
            fputs("nura_assert_eq_bool((", ctx->out);
            emit_expr(ctx, args[0]);
            fputs("), (", ctx->out);
            emit_expr(ctx, args[1]);
            fputs("), (", ctx->out);
            emit_expr(ctx, args[2]);
            fputc(')', ctx->out);
            emit_span_loc_args(ctx, e->span);
            fputc(')', ctx->out);
            break;
        case BUILTIN_ASSERT_EQ_STR:
            fputs("nura_assert_eq_str((", ctx->out);
            emit_expr(ctx, args[0]);
            fputs("), (", ctx->out);
            emit_expr(ctx, args[1]);
            fputs("), (", ctx->out);
            emit_expr(ctx, args[2]);
            fputc(')', ctx->out);
            emit_span_loc_args(ctx, e->span);
            fputc(')', ctx->out);
            break;
        case BUILTIN_EPRINT_STR:
            fputs("nura_eprint_str(", ctx->out);
            emit_expr(ctx, args[0]);
            fputc(')', ctx->out);
            break;
        case BUILTIN_EPRINTLN_STR:
            fputs("nura_eprintln_str(", ctx->out);
            emit_expr(ctx, args[0]);
            fputc(')', ctx->out);
            break;
        case BUILTIN_IO_READ_FILE_RAW:
            fputs("nura_io_read_file_raw((", ctx->out);
            emit_expr(ctx, args[0]);
            fputs("), (", ctx->out);
            emit_expr(ctx, args[1]);
            fputs("), (", ctx->out);
            emit_expr(ctx, args[2]);
            fputs("))", ctx->out);
            break;
        case BUILTIN_IO_WRITE_FILE_RAW:
            fputs("nura_io_write_file_raw((", ctx->out);
            emit_expr(ctx, args[0]);
            fputs("), (", ctx->out);
            emit_expr(ctx, args[1]);
            fputs("))", ctx->out);
            break;
        case BUILTIN_IO_FILE_EXISTS_RAW:
            fputs("nura_io_file_exists_raw(", ctx->out);
            emit_expr(ctx, args[0]);
            fputc(')', ctx->out);
            break;
        case BUILTIN_IO_REMOVE_FILE_RAW:
            fputs("nura_io_remove_file_raw(", ctx->out);
            emit_expr(ctx, args[0]);
            fputc(')', ctx->out);
            break;
        case BUILTIN_EXIT_CODE:
            fputs("nura_exit_code(", ctx->out);
            emit_expr(ctx, args[0]);
            fputc(')', ctx->out);
            break;
        case BUILTIN_NONE:
            cg_fail(ctx, "invalid builtin call in codegen");
            break;
    }
}

static void emit_expr(CodegenCtx *ctx, const Expr *e) {
    size_t i;

    if (e == NULL || ctx->failed) {
        return;
    }

    switch (e->kind) {
        case EXPR_INT_LIT: {
            uint64_t v = e->as.int_val;
            SemaTypeKind tk = (e->sema_type != NULL) ? e->sema_type->kind : SEMA_I32;
            switch (tk) {
                case SEMA_U8:
                    fprintf(ctx->out, "((uint8_t)%lluU)", (unsigned long long)v);
                    break;
                case SEMA_I32:
                    fprintf(ctx->out, "((int32_t)%lld)", (long long)v);
                    break;
                case SEMA_I64:
                    fprintf(ctx->out, "((int64_t)%lldLL)", (long long)v);
                    break;
                case SEMA_U32:
                    fprintf(ctx->out, "((uint32_t)%lluU)", (unsigned long long)v);
                    break;
                case SEMA_U64:
                    fprintf(ctx->out, "((uint64_t)%lluULL)", (unsigned long long)v);
                    break;
                case SEMA_F32:
                    fprintf(ctx->out, "((float)%lluULL)", (unsigned long long)v);
                    break;
                case SEMA_F64:
                    fprintf(ctx->out, "((double)%lluULL)", (unsigned long long)v);
                    break;
                default:
                    fprintf(ctx->out, "((int32_t)%lld)", (long long)v);
                    break;
            }
            break;
        }
        case EXPR_FLOAT_LIT: {
            char buf[64];
            SemaTypeKind tk = (e->sema_type != NULL) ? e->sema_type->kind : SEMA_F64;
            snprintf(buf, sizeof(buf), "%.17g", e->as.float_val);
            if (strchr(buf, '.') == NULL && strchr(buf, 'e') == NULL && strchr(buf, 'E') == NULL) {
                size_t len = strlen(buf);
                if (len + 2u < sizeof(buf)) {
                    buf[len] = '.';
                    buf[len + 1u] = '0';
                    buf[len + 2u] = '\0';
                }
            }
            if (tk == SEMA_F32) {
                fprintf(ctx->out, "((float)%s)", buf);
            } else {
                fprintf(ctx->out, "((double)%s)", buf);
            }
            break;
        }
        case EXPR_BOOL_LIT:
            fputs(e->as.bool_val ? "true" : "false", ctx->out);
            break;
        case EXPR_NULL_LIT:
            if (e->sema_type != NULL && e->sema_type->kind == SEMA_POINTER) {
                fputs("((", ctx->out);
                if (!emit_c_type(ctx, e->sema_type)) {
                    return;
                }
                fputs(")NULL)", ctx->out);
            } else {
                fputs("NULL", ctx->out);
            }
            break;
        case EXPR_CHAR_LIT:
            fprintf(ctx->out, "((uint8_t)%uU)", (unsigned int)(e->as.int_val & 0xFFu));
            break;
        case EXPR_STR_LIT:
            fputs("(NuraStr){ (const uint8_t *)", ctx->out);
            emit_c_escaped_str_literal(ctx->out, e->as.str_val.data, e->as.str_val.len);
            fprintf(ctx->out, ", (int32_t)%lu }", (unsigned long)e->as.str_val.len);
            break;
        case EXPR_IDENT:
            fprintf(ctx->out, "nura_v_%s_%u", e->as.ident, (unsigned int)e->sym_id);
            break;
        case EXPR_ENUM_VARIANT:
            fprintf(ctx->out, "nura_e_%s_%s",
                    e->as.enum_variant.enum_name,
                    e->as.enum_variant.variant_name);
            break;
        case EXPR_STRUCT_LIT:
            fprintf(ctx->out, "(nura_t_%s){ ", e->as.struct_lit.type_name);
            if (e->as.struct_lit.field_count == 0u) {
                fputs("0", ctx->out);
            } else {
                for (i = 0u; i < e->as.struct_lit.field_count; i++) {
                    const StructFieldInit *fi = &e->as.struct_lit.fields[i];
                    if (i > 0u) {
                        fputs(", ", ctx->out);
                    }
                    fprintf(ctx->out, ".nura_f_%s = ", fi->name);
                    emit_expr(ctx, fi->value);
                }
            }
            fputs(" }", ctx->out);
            break;
        case EXPR_ARRAY_LIT:
            if (e->sema_type == NULL || e->sema_type->kind != SEMA_ARRAY) {
                cg_fail(ctx, "array literal missing SEMA_ARRAY type in codegen");
                return;
            }
            fputc('(', ctx->out);
            if (!emit_c_type(ctx, e->sema_type)) {
                return;
            }
            fputs("){ { ", ctx->out);
            for (i = 0u; i < e->as.array_lit.element_count; i++) {
                if (i > 0u) {
                    fputs(", ", ctx->out);
                }
                emit_expr(ctx, e->as.array_lit.elements[i]);
            }
            fputs(" } }", ctx->out);
            break;
        case EXPR_UNARY:
            if (e->as.unary.op == UNOP_NEG &&
                e->as.unary.operand != NULL &&
                e->as.unary.operand->kind == EXPR_INT_LIT &&
                e->sema_type != NULL) {
                uint64_t mag = e->as.unary.operand->as.int_val;
                if (e->sema_type->kind == SEMA_I32 && mag == 2147483648ULL) {
                    fputs("(-2147483647 - 1)", ctx->out);
                    break;
                }
                if (e->sema_type->kind == SEMA_I64 && mag == 9223372036854775808ULL) {
                    fputs("(-9223372036854775807LL - 1LL)", ctx->out);
                    break;
                }
            }
            switch (e->as.unary.op) {
                case UNOP_NEG:
                    fputs("(-(", ctx->out);
                    emit_expr(ctx, e->as.unary.operand);
                    fputs("))", ctx->out);
                    break;
                case UNOP_NOT:
                    fputs("(!(", ctx->out);
                    emit_expr(ctx, e->as.unary.operand);
                    fputs("))", ctx->out);
                    break;
                case UNOP_BITNOT:
                    if (e->sema_type != NULL && e->sema_type->kind == SEMA_U8) {
                        fputs("((uint8_t)(~(", ctx->out);
                        emit_expr(ctx, e->as.unary.operand);
                        fputs(")))", ctx->out);
                    } else {
                        fputs("(~(", ctx->out);
                        emit_expr(ctx, e->as.unary.operand);
                        fputs("))", ctx->out);
                    }
                    break;
                case UNOP_ADDR:
                    emit_addr_of(ctx, e->as.unary.operand);
                    break;
                case UNOP_DEREF:
                    fputs("(*(", ctx->out);
                    emit_expr(ctx, e->as.unary.operand);
                    fputs("))", ctx->out);
                    break;
            }
            break;
        case EXPR_BINARY: {
            const Expr *l = e->as.binary.left;
            const Expr *r = e->as.binary.right;
            BinaryOp op = e->as.binary.op;

            if (l != NULL && l->sema_type != NULL && l->sema_type->kind == SEMA_STR) {
                if (op == BINOP_EQ) {
                    fputs("nura_str_eq(", ctx->out);
                    emit_expr(ctx, l);
                    fputs(", ", ctx->out);
                    emit_expr(ctx, r);
                    fputc(')', ctx->out);
                    break;
                }
                if (op == BINOP_NEQ) {
                    fputs("(!nura_str_eq(", ctx->out);
                    emit_expr(ctx, l);
                    fputs(", ", ctx->out);
                    emit_expr(ctx, r);
                    fputs("))", ctx->out);
                    break;
                }
            }
            if (e->sema_type != NULL && e->sema_type->kind == SEMA_U8) {
                fputs("((uint8_t)(", ctx->out);
                emit_expr(ctx, l);
                fprintf(ctx->out, " %s ", binop_c_str(op));
                emit_expr(ctx, r);
                fputs("))", ctx->out);
            } else {
                fputc('(', ctx->out);
                emit_expr(ctx, l);
                fprintf(ctx->out, " %s ", binop_c_str(op));
                emit_expr(ctx, r);
                fputc(')', ctx->out);
            }
            break;
        }
        case EXPR_CAST:
            fputs("((", ctx->out);
            if (!emit_c_type(ctx, e->sema_type)) {
                return;
            }
            fputs(")(", ctx->out);
            emit_expr(ctx, e->as.cast.expr);
            fputs("))", ctx->out);
            break;
        case EXPR_CALL:
            if (e->builtin_kind != BUILTIN_NONE) {
                emit_builtin_call(ctx, e);
            } else if (e->resolved_fn != NULL) {
                const Decl *fn = e->resolved_fn;
                if (fn->kind == DECL_EXTERN_FN) {
                    const char *name = fn->as.fn_decl.name;
                    if (find_stdlib_bridge(name) != NULL) {
                        fprintf(ctx->out, "nura_ext_%s(", name);
                    } else {
                        fprintf(ctx->out, "%s(", name);
                    }
                } else {
                    fprintf(ctx->out, "nura_fn_%s(", fn->as.fn_decl.name);
                }
                for (i = 0u; i < e->as.call.arg_count; i++) {
                    if (i > 0u) {
                        fputs(", ", ctx->out);
                    }
                    emit_expr(ctx, e->as.call.args[i]);
                }
                fputc(')', ctx->out);
            } else {
                cg_fail(ctx, "unresolved function call in codegen");
            }
            break;
        case EXPR_FIELD: {
            const Expr *obj = e->as.field.object;
            SemaType *obj_t = (obj != NULL) ? obj->sema_type : NULL;

            if (e->is_field_len) {
                if (obj_t != NULL && obj_t->kind == SEMA_STR) {
                    fputs("nura_str_len(", ctx->out);
                    emit_expr(ctx, obj);
                    fputc(')', ctx->out);
                } else if (obj_t != NULL && obj_t->kind == SEMA_SLICE) {
                    fputs("((", ctx->out);
                    emit_expr(ctx, obj);
                    fputs(").len)", ctx->out);
                } else if (obj_t != NULL && obj_t->kind == SEMA_ARRAY) {
                    if (obj->kind == EXPR_IDENT) {
                        fprintf(ctx->out, "((int32_t)%lluU)",
                                (unsigned long long)obj_t->as.array.length);
                    } else {
                        fputs("((void)(", ctx->out);
                        emit_expr(ctx, obj);
                        fprintf(ctx->out, "), (int32_t)%lluU)",
                                (unsigned long long)obj_t->as.array.length);
                    }
                } else {
                    cg_fail(ctx, "invalid .len target in codegen");
                }
            } else if (obj_t != NULL && obj_t->kind == SEMA_POINTER) {
                fputs("((", ctx->out);
                emit_expr(ctx, obj);
                fprintf(ctx->out, ")->nura_f_%s)", e->as.field.field_name);
            } else {
                fputs("((", ctx->out);
                emit_expr(ctx, obj);
                fprintf(ctx->out, ").nura_f_%s)", e->as.field.field_name);
            }
            break;
        }
        case EXPR_INDEX: {
            const Expr *obj = e->as.index.object;
            const Expr *idx = e->as.index.index;
            SemaType *obj_t = (obj != NULL) ? obj->sema_type : NULL;

            if (obj_t != NULL && obj_t->kind == SEMA_ARRAY) {
                if (is_addressable_lvalue_expr(obj)) {
                    fputs("(*nura_arr_ptr_", ctx->out);
                    fprintf(ctx->out, "%llu_", (unsigned long long)obj_t->as.array.length);
                    if (!emit_mangled_type(ctx, obj_t->as.array.elem)) {
                        return;
                    }
                    fputs("(&(", ctx->out);
                    emit_lvalue(ctx, obj);
                    fputs("), (int64_t)(", ctx->out);
                    emit_expr(ctx, idx);
                    fputc(')', ctx->out);
                    emit_span_loc_args(ctx, e->span);
                    fputs("))", ctx->out);
                } else {
                    fputs("nura_arr_at_", ctx->out);
                    fprintf(ctx->out, "%llu_", (unsigned long long)obj_t->as.array.length);
                    if (!emit_mangled_type(ctx, obj_t->as.array.elem)) {
                        return;
                    }
                    fputs("((", ctx->out);
                    emit_expr(ctx, obj);
                    fputs("), (int64_t)(", ctx->out);
                    emit_expr(ctx, idx);
                    fputc(')', ctx->out);
                    emit_span_loc_args(ctx, e->span);
                    fputc(')', ctx->out);
                }
            } else if (obj_t != NULL && obj_t->kind == SEMA_SLICE) {
                fputs("(*nura_slice_ptr_", ctx->out);
                if (!emit_mangled_type(ctx, obj_t->as.inner)) {
                    return;
                }
                fputs("((", ctx->out);
                emit_expr(ctx, obj);
                fputs("), (int64_t)(", ctx->out);
                emit_expr(ctx, idx);
                fputc(')', ctx->out);
                emit_span_loc_args(ctx, e->span);
                fputs("))", ctx->out);
            } else if (obj_t != NULL && obj_t->kind == SEMA_STR) {
                fputs("nura_str_at((", ctx->out);
                emit_expr(ctx, obj);
                fputs("), (int64_t)(", ctx->out);
                emit_expr(ctx, idx);
                fputc(')', ctx->out);
                emit_span_loc_args(ctx, e->span);
                fputc(')', ctx->out);
            } else if (obj_t != NULL && obj_t->kind == SEMA_POINTER) {
                fputs("((", ctx->out);
                emit_expr(ctx, obj);
                fputs(")[", ctx->out);
                emit_expr(ctx, idx);
                fputs("])", ctx->out);
            } else {
                cg_fail(ctx, "invalid index target in codegen");
            }
            break;
        }
        case EXPR_SLICE: {
            const Expr *obj = e->as.slice.object;
            const Expr *start = e->as.slice.start;
            const Expr *end = e->as.slice.end;
            SemaType *obj_t = (obj != NULL) ? obj->sema_type : NULL;

            if (obj_t != NULL && obj_t->kind == SEMA_STR) {
                fputs("nura_str_slice((", ctx->out);
                emit_expr(ctx, obj);
                fputs("), (int64_t)(", ctx->out);
                emit_expr(ctx, start);
                fputs("), (int64_t)(", ctx->out);
                emit_expr(ctx, end);
                fputc(')', ctx->out);
                emit_span_loc_args(ctx, e->span);
                fputc(')', ctx->out);
            } else if (obj_t != NULL && obj_t->kind == SEMA_SLICE) {
                fputs("nura_slice_sub_", ctx->out);
                if (!emit_mangled_type(ctx, obj_t->as.inner)) {
                    return;
                }
                fputs("((", ctx->out);
                emit_expr(ctx, obj);
                fputs("), (int64_t)(", ctx->out);
                emit_expr(ctx, start);
                fputs("), (int64_t)(", ctx->out);
                emit_expr(ctx, end);
                fputc(')', ctx->out);
                emit_span_loc_args(ctx, e->span);
                fputc(')', ctx->out);
            } else if (obj_t != NULL && obj_t->kind == SEMA_ARRAY) {
                fputs("nura_arr_slice_", ctx->out);
                fprintf(ctx->out, "%llu_", (unsigned long long)obj_t->as.array.length);
                if (!emit_mangled_type(ctx, obj_t->as.array.elem)) {
                    return;
                }
                if (is_addressable_lvalue_expr(obj)) {
                    fputs("(&(", ctx->out);
                    emit_lvalue(ctx, obj);
                    fputs("), (int64_t)(", ctx->out);
                } else if (obj->kind == EXPR_ARRAY_LIT) {
                    fputs("(&(", ctx->out);
                    emit_expr(ctx, obj);
                    fputs("), (int64_t)(", ctx->out);
                } else {
                    fputs("(&((", ctx->out);
                    if (!emit_c_type(ctx, obj_t)) {
                        return;
                    }
                    fputs("[1]){ ", ctx->out);
                    emit_expr(ctx, obj);
                    fputs(" }[0]), (int64_t)(", ctx->out);
                }
                emit_expr(ctx, start);
                fputs("), (int64_t)(", ctx->out);
                emit_expr(ctx, end);
                fputc(')', ctx->out);
                emit_span_loc_args(ctx, e->span);
                fputc(')', ctx->out);
            } else {
                cg_fail(ctx, "invalid slice target in codegen");
            }
            break;
        }
    }
}

/* ========================================================================= */
/* 8. Statements, Loops & Deterministic LIFO Arena Cleanup                   */
/* ========================================================================= */

static bool stmt_always_exits(const Stmt *s) {
    size_t i;

    if (s == NULL) {
        return false;
    }
    switch (s->kind) {
        case STMT_RETURN:
        case STMT_BREAK:
        case STMT_CONTINUE:
            return true;
        case STMT_BLOCK:
            for (i = 0u; i < s->as.block.stmt_count; i++) {
                if (stmt_always_exits(s->as.block.stmts[i])) {
                    return true;
                }
            }
            return false;
        case STMT_ARENA:
            return stmt_always_exits(s->as.arena_stmt.body);
        case STMT_IF:
            return s->as.if_stmt.else_branch != NULL &&
                   stmt_always_exits(s->as.if_stmt.then_block) &&
                   stmt_always_exits(s->as.if_stmt.else_branch);
        default:
            return false;
    }
}

static const char *assign_op_c_str(AssignOp op) {
    switch (op) {
        case ASSIGN_EQ:  return "=";
        case ASSIGN_ADD: return "+=";
        case ASSIGN_SUB: return "-=";
        case ASSIGN_MUL: return "*=";
        case ASSIGN_DIV: return "/=";
    }
    return "=";
}

static const char *assign_binop_c_str(AssignOp op) {
    switch (op) {
        case ASSIGN_ADD: return "+";
        case ASSIGN_SUB: return "-";
        case ASSIGN_MUL: return "*";
        case ASSIGN_DIV: return "/";
        case ASSIGN_EQ:  return "";
    }
    return "+";
}

static void emit_cond_expr(CodegenCtx *ctx, const Expr *e) {
    if (e != NULL && e->kind == EXPR_BINARY &&
        !(e->as.binary.left != NULL && e->as.binary.left->sema_type != NULL &&
          e->as.binary.left->sema_type->kind == SEMA_STR &&
          (e->as.binary.op == BINOP_EQ || e->as.binary.op == BINOP_NEQ)) &&
        !(e->sema_type != NULL && e->sema_type->kind == SEMA_U8)) {
        emit_expr(ctx, e->as.binary.left);
        fprintf(ctx->out, " %s ", binop_c_str(e->as.binary.op));
        emit_expr(ctx, e->as.binary.right);
        return;
    }
    emit_expr(ctx, e);
}

static void emit_stmt(CodegenCtx *ctx, const Stmt *s);

static void emit_block_stmts(CodegenCtx *ctx, const Stmt *s) {
    size_t i;

    if (s == NULL || ctx->failed) {
        return;
    }
    if (s->kind == STMT_BLOCK) {
        for (i = 0u; i < s->as.block.stmt_count; i++) {
            emit_stmt(ctx, s->as.block.stmts[i]);
            if (ctx->failed) {
                return;
            }
        }
    } else {
        emit_stmt(ctx, s);
    }
}

static void emit_stmt(CodegenCtx *ctx, const Stmt *s) {
    if (s == NULL || ctx->failed) {
        return;
    }

    switch (s->kind) {
        case STMT_LET:
        case STMT_VAR:
            cg_indent(ctx);
            if (!emit_c_type(ctx, s->sema_type)) {
                return;
            }
            if (s->sema_type != NULL && s->sema_type->kind == SEMA_POINTER) {
                fprintf(ctx->out, "nura_v_%s_%u = ",
                        s->as.binding.name, (unsigned int)s->sym_id);
            } else {
                fprintf(ctx->out, " nura_v_%s_%u = ",
                        s->as.binding.name, (unsigned int)s->sym_id);
            }
            emit_expr(ctx, s->as.binding.init);
            fputs(";\n", ctx->out);
            cg_indent(ctx);
            fprintf(ctx->out, "(void)nura_v_%s_%u;\n",
                    s->as.binding.name, (unsigned int)s->sym_id);
            break;

        case STMT_ASSIGN: {
            const Expr *target = s->as.assign.target;
            const Expr *val = s->as.assign.value;
            if (s->as.assign.op != ASSIGN_EQ &&
                target != NULL &&
                target->sema_type != NULL &&
                target->sema_type->kind == SEMA_U8) {
                uint32_t tid = ctx->temp_id++;
                cg_indent(ctx);
                fputs("{\n", ctx->out);
                ctx->indent++;
                cg_indent(ctx);
                fprintf(ctx->out, "uint8_t *nura_tmp_lhs_%u = &(", (unsigned int)tid);
                emit_lvalue(ctx, target);
                fputs(");\n", ctx->out);
                cg_indent(ctx);
                fprintf(ctx->out, "*nura_tmp_lhs_%u = (uint8_t)(*nura_tmp_lhs_%u %s (",
                        (unsigned int)tid, (unsigned int)tid,
                        assign_binop_c_str(s->as.assign.op));
                emit_expr(ctx, val);
                fputs("));\n", ctx->out);
                ctx->indent--;
                cg_indent(ctx);
                fputs("}\n", ctx->out);
            } else {
                cg_indent(ctx);
                emit_lvalue(ctx, target);
                fprintf(ctx->out, " %s ", assign_op_c_str(s->as.assign.op));
                emit_expr(ctx, val);
                fputs(";\n", ctx->out);
            }
            break;
        }

        case STMT_IF: {
            const Stmt *cur = s;
            cg_indent(ctx);
            for (;;) {
                fputs("if (", ctx->out);
                emit_cond_expr(ctx, cur->as.if_stmt.cond);
                fputs(") {\n", ctx->out);
                ctx->indent++;
                emit_block_stmts(ctx, cur->as.if_stmt.then_block);
                ctx->indent--;
                cg_indent(ctx);
                fputc('}', ctx->out);
                if (cur->as.if_stmt.else_branch == NULL) {
                    fputc('\n', ctx->out);
                    break;
                }
                if (cur->as.if_stmt.else_branch->kind == STMT_IF) {
                    fputs(" else ", ctx->out);
                    cur = cur->as.if_stmt.else_branch;
                } else {
                    fputs(" else {\n", ctx->out);
                    ctx->indent++;
                    emit_block_stmts(ctx, cur->as.if_stmt.else_branch);
                    ctx->indent--;
                    cg_indent(ctx);
                    fputs("}\n", ctx->out);
                    break;
                }
            }
            break;
        }

        case STMT_WHILE:
            cg_indent(ctx);
            fputs("while (", ctx->out);
            emit_cond_expr(ctx, s->as.while_stmt.cond);
            fputs(") {\n", ctx->out);
            ctx->indent++;
            ctx->loop_depth++;
            emit_block_stmts(ctx, s->as.while_stmt.body);
            ctx->loop_depth--;
            ctx->indent--;
            cg_indent(ctx);
            fputs("}\n", ctx->out);
            break;

        case STMT_FOR: {
            uint32_t tid = ctx->temp_id++;
            cg_indent(ctx);
            fputs("{\n", ctx->out);
            ctx->indent++;

            cg_indent(ctx);
            if (!emit_c_type(ctx, s->sema_type)) {
                return;
            }
            fprintf(ctx->out, " nura_tmp_start_%u = ", (unsigned int)tid);
            emit_expr(ctx, s->as.for_stmt.start);
            fputs(";\n", ctx->out);

            cg_indent(ctx);
            if (!emit_c_type(ctx, s->sema_type)) {
                return;
            }
            fprintf(ctx->out, " nura_tmp_end_%u = ", (unsigned int)tid);
            emit_expr(ctx, s->as.for_stmt.end);
            fputs(";\n", ctx->out);

            cg_indent(ctx);
            fputs("for (", ctx->out);
            if (!emit_c_type(ctx, s->sema_type)) {
                return;
            }
            fprintf(ctx->out,
                    " nura_v_%s_%u = nura_tmp_start_%u; "
                    "nura_v_%s_%u < nura_tmp_end_%u; "
                    "nura_v_%s_%u++) {\n",
                    s->as.for_stmt.var_name, (unsigned int)s->sym_id, (unsigned int)tid,
                    s->as.for_stmt.var_name, (unsigned int)s->sym_id, (unsigned int)tid,
                    s->as.for_stmt.var_name, (unsigned int)s->sym_id);

            ctx->indent++;
            cg_indent(ctx);
            fprintf(ctx->out, "(void)nura_v_%s_%u;\n",
                    s->as.for_stmt.var_name, (unsigned int)s->sym_id);
            ctx->loop_depth++;
            emit_block_stmts(ctx, s->as.for_stmt.body);
            ctx->loop_depth--;
            ctx->indent--;

            cg_indent(ctx);
            fputs("}\n", ctx->out);

            ctx->indent--;
            cg_indent(ctx);
            fputs("}\n", ctx->out);
            break;
        }

        case STMT_BREAK:
            emit_destroy_arenas_since_loop(ctx, ctx->loop_depth);
            cg_indent(ctx);
            fputs("break;\n", ctx->out);
            break;

        case STMT_CONTINUE:
            emit_destroy_arenas_since_loop(ctx, ctx->loop_depth);
            cg_indent(ctx);
            fputs("continue;\n", ctx->out);
            break;

        case STMT_RETURN:
            if (s->as.return_stmt.value != NULL) {
                uint32_t tid = ctx->temp_id++;
                const SemaType *rt = s->as.return_stmt.value->sema_type;
                cg_indent(ctx);
                fputs("{\n", ctx->out);
                ctx->indent++;
                cg_indent(ctx);
                if (!emit_c_type(ctx, rt)) {
                    return;
                }
                if (rt != NULL && rt->kind == SEMA_POINTER) {
                    fprintf(ctx->out, "nura_tmp_ret_%u = ", (unsigned int)tid);
                } else {
                    fprintf(ctx->out, " nura_tmp_ret_%u = ", (unsigned int)tid);
                }
                emit_expr(ctx, s->as.return_stmt.value);
                fputs(";\n", ctx->out);
                emit_destroy_arenas_since_loop(ctx, 0u);
                cg_indent(ctx);
                fprintf(ctx->out, "return nura_tmp_ret_%u;\n", (unsigned int)tid);
                ctx->indent--;
                cg_indent(ctx);
                fputs("}\n", ctx->out);
            } else {
                emit_destroy_arenas_since_loop(ctx, 0u);
                cg_indent(ctx);
                fputs("return;\n", ctx->out);
            }
            break;

        case STMT_ARENA: {
            const char *aname = s->as.arena_stmt.arena_name;
            uint32_t sym_id = s->sym_id;
            bool exits = stmt_always_exits(s->as.arena_stmt.body);

            cg_indent(ctx);
            fputs("{\n", ctx->out);
            ctx->indent++;

            cg_indent(ctx);
            fprintf(ctx->out, "NuraArena nura_v_%s_%u;\n", aname, (unsigned int)sym_id);
            cg_indent(ctx);
            fprintf(ctx->out, "nura_arena_init(&nura_v_%s_%u);\n", aname, (unsigned int)sym_id);
            cg_indent(ctx);
            fprintf(ctx->out, "(void)nura_v_%s_%u;\n", aname, (unsigned int)sym_id);

            if (!cg_push_arena(ctx, aname, sym_id)) {
                return;
            }
            emit_block_stmts(ctx, s->as.arena_stmt.body);
            if (!exits && !ctx->failed) {
                cg_indent(ctx);
                fprintf(ctx->out, "nura_arena_destroy(&nura_v_%s_%u);\n",
                        aname, (unsigned int)sym_id);
            }
            cg_pop_arena(ctx);

            ctx->indent--;
            cg_indent(ctx);
            fputs("}\n", ctx->out);
            break;
        }

        case STMT_BLOCK:
            cg_indent(ctx);
            fputs("{\n", ctx->out);
            ctx->indent++;
            emit_block_stmts(ctx, s);
            ctx->indent--;
            cg_indent(ctx);
            fputs("}\n", ctx->out);
            break;

        case STMT_EXPR: {
            const Expr *expr = s->as.expr_stmt.expr;
            cg_indent(ctx);
            if (expr != NULL && expr->sema_type != NULL && expr->sema_type->kind != SEMA_VOID) {
                fputs("(void)(", ctx->out);
                emit_expr(ctx, expr);
                fputs(");\n", ctx->out);
            } else {
                emit_expr(ctx, expr);
                fputs(";\n", ctx->out);
            }
            break;
        }
    }
}

/* ========================================================================= */
/* 9. Function Bodies & Entrypoint                                           */
/* ========================================================================= */

static void emit_fn_bodies(CodegenCtx *ctx) {
    size_t i;
    size_t p;

    for (i = 0u; i < ctx->sema->fn_count; i++) {
        const Decl *d = ctx->sema->fns[i];
        size_t pcount = d->as.fn_decl.param_count;

        if (!emit_c_type(ctx, d->sema_type)) {
            return;
        }
        if (d->sema_type != NULL && d->sema_type->kind == SEMA_POINTER) {
            fprintf(ctx->out, "nura_fn_%s(", d->as.fn_decl.name);
        } else {
            fprintf(ctx->out, " nura_fn_%s(", d->as.fn_decl.name);
        }
        if (pcount == 0u) {
            fputs("void", ctx->out);
        } else {
            for (p = 0u; p < pcount; p++) {
                const ParamDecl *pd = &d->as.fn_decl.params[p];
                if (p > 0u) {
                    fputs(", ", ctx->out);
                }
                if (!emit_c_type(ctx, pd->sema_type)) {
                    return;
                }
                if (pd->sema_type != NULL && pd->sema_type->kind == SEMA_POINTER) {
                    fprintf(ctx->out, "nura_v_%s_%u", pd->name, (unsigned int)pd->sym_id);
                } else {
                    fprintf(ctx->out, " nura_v_%s_%u", pd->name, (unsigned int)pd->sym_id);
                }
            }
        }
        fputs(") {\n", ctx->out);

        ctx->indent = 1;
        ctx->loop_depth = 0u;
        ctx->arena_count = 0u;

        for (p = 0u; p < pcount; p++) {
            const ParamDecl *pd = &d->as.fn_decl.params[p];
            cg_indent(ctx);
            fprintf(ctx->out, "(void)nura_v_%s_%u;\n", pd->name, (unsigned int)pd->sym_id);
        }

        emit_block_stmts(ctx, d->as.fn_decl.body);
        if (ctx->failed) {
            return;
        }
        ctx->indent = 0;
        fputs("}\n\n", ctx->out);
    }
}

static void emit_main_wrapper(CodegenCtx *ctx) {
    const Decl *main_fn = ctx->sema->main_fn;
    if (main_fn == NULL) {
        return;
    }
    fputs("int main(void) {\n", ctx->out);
    if (main_fn->sema_type != NULL && main_fn->sema_type->kind == SEMA_I32) {
        fputs("    return (int)nura_fn_main();\n", ctx->out);
    } else {
        fputs("    nura_fn_main();\n    return 0;\n", ctx->out);
    }
    fputs("}\n", ctx->out);
}

static void emit_test_main_wrapper(CodegenCtx *ctx) {
    size_t i;

    if (ctx->sema->test_fn_count == 0u) {
        fputs("int main(int argc, char **argv) {\n", ctx->out);
        fputs("    (void)argc;\n", ctx->out);
        fputs("    (void)argv;\n", ctx->out);
        fputs("    return 2;\n", ctx->out);
        fputs("}\n", ctx->out);
        return;
    }

    fputs("int main(int argc, char **argv) {\n", ctx->out);
    fputs("    int idx;\n", ctx->out);
    fputs("    if (argc != 2) {\n", ctx->out);
    fputs("        return 2;\n", ctx->out);
    fputs("    }\n", ctx->out);
    fputs("    idx = atoi(argv[1]);\n", ctx->out);
    fputs("    switch (idx) {\n", ctx->out);
    for (i = 0u; i < ctx->sema->test_fn_count; i++) {
        const Decl *fn = ctx->sema->test_fns[i];
        fprintf(ctx->out, "        case %llu: nura_fn_%s(); return 0;\n",
                (unsigned long long)i, fn->as.fn_decl.name);
    }
    fputs("        default: return 2;\n", ctx->out);
    fputs("    }\n", ctx->out);
    fputs("}\n", ctx->out);
}

static bool codegen_emit_internal(const Program *prog, const SemaResult *sema,
                                  FILE *out, DiagEngine *diag, bool test_mode) {
    CodegenCtx ctx;

    if (prog == NULL || sema == NULL || out == NULL) {
        if (diag != NULL) {
            diag_fatal(diag, "internal compiler error: NULL argument to %s",
                       test_mode ? "codegen_emit_test_c" : "codegen_emit_c");
        }
        return false;
    }

    memset(&ctx, 0, sizeof(ctx));
    ctx.prog = prog;
    ctx.sema = sema;
    ctx.out = out;
    ctx.diag = diag;
    ctx.temp_id = 1u;

    emit_prologue(out);
    emit_enums(&ctx);
    if (!ctx.failed) {
        emit_forward_typedefs(&ctx);
    }
    if (!ctx.failed) {
        emit_slice_structs(&ctx);
    }
    if (!ctx.failed) {
        emit_structs_and_arrays_topo(&ctx);
    }
    if (!ctx.failed) {
        emit_slice_and_array_helpers(&ctx);
    }
    if (!ctx.failed) {
        emit_extern_decls(&ctx);
    }
    if (!ctx.failed) {
        emit_fn_prototypes(&ctx);
    }
    if (!ctx.failed) {
        emit_fn_bodies(&ctx);
    }
    if (!ctx.failed) {
        if (test_mode) {
            emit_test_main_wrapper(&ctx);
        } else {
            emit_main_wrapper(&ctx);
        }
    }

    if (ctx.arenas != NULL) {
        free(ctx.arenas);
        ctx.arenas = NULL;
    }

    if (!ctx.failed && ferror(out)) {
        cg_fail(&ctx, "error writing generated C output");
    }

    return !ctx.failed;
}

bool codegen_emit_c(const Program *prog, const SemaResult *sema,
                    FILE *out, DiagEngine *diag) {
    return codegen_emit_internal(prog, sema, out, diag, false);
}

bool codegen_emit_test_c(const Program *prog, const SemaResult *sema,
                         FILE *out, DiagEngine *diag) {
    return codegen_emit_internal(prog, sema, out, diag, true);
}
