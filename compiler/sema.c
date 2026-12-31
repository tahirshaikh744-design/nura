#include "nura.h"

/* ========================================================================= */
/* Internal Dynamic Vector (Heap-Backed, Freed Before Return)                */
/* ========================================================================= */

typedef struct SemaVec {
    void *data;
    size_t count;
    size_t capacity;
    size_t elem_size;
} SemaVec;

static void svec_init(SemaVec *v, size_t elem_size) {
    v->data = NULL;
    v->count = 0u;
    v->capacity = 0u;
    v->elem_size = elem_size;
}

static void svec_free(SemaVec *v) {
    free(v->data);
    v->data = NULL;
    v->count = 0u;
    v->capacity = 0u;
}

static void svec_push(SemaVec *v, const void *elem) {
    if (v->count == v->capacity) {
        size_t new_cap = (v->capacity == 0u) ? 8u : (v->capacity * 2u);
        size_t bytes;
        void *new_data;

        if (v->capacity > SIZE_MAX / 2u || new_cap > SIZE_MAX / v->elem_size) {
            fprintf(stderr, "error: semantic analyzer vector capacity overflow\n");
            exit(1);
        }
        bytes = new_cap * v->elem_size;
        new_data = realloc(v->data, bytes);
        if (new_data == NULL) {
            fprintf(stderr, "error: out of memory in semantic analyzer\n");
            exit(1);
        }
        v->data = new_data;
        v->capacity = new_cap;
    }
    memcpy((unsigned char *)v->data + v->count * v->elem_size, elem, v->elem_size);
    v->count++;
}

static void *svec_to_arena(SemaVec *v, CompilerArena *arena, size_t *out_count) {
    void *result = NULL;
    size_t bytes;

    *out_count = v->count;
    if (v->count > 0u) {
        if (v->count > SIZE_MAX / v->elem_size) {
            fprintf(stderr, "error: semantic analyzer arena overflow\n");
            exit(1);
        }
        bytes = v->count * v->elem_size;
        result = arena_alloc(arena, bytes);
        memcpy(result, v->data, bytes);
    }
    svec_free(v);
    return result;
}

/* ========================================================================= */
/* Public Type Equality & Formatting                                         */
/* ========================================================================= */

bool sema_type_eq(const SemaType *a, const SemaType *b) {
    if (a == b) {
        return true;
    }
    if (a == NULL || b == NULL) {
        return false;
    }
    if (a->kind != b->kind) {
        return false;
    }

    switch (a->kind) {
        case SEMA_VOID:
        case SEMA_BOOL:
        case SEMA_U8:
        case SEMA_I32:
        case SEMA_I64:
        case SEMA_U32:
        case SEMA_U64:
        case SEMA_F32:
        case SEMA_F64:
        case SEMA_STR:
        case SEMA_ARENA:
        case SEMA_NULL_ANY:
            return true;
        case SEMA_POINTER:
        case SEMA_SLICE:
            return sema_type_eq(a->as.inner, b->as.inner);
        case SEMA_ARRAY:
            return (a->as.array.length == b->as.array.length) &&
                   sema_type_eq(a->as.array.elem, b->as.array.elem);
        case SEMA_STRUCT:
        case SEMA_ENUM:
            return a->as.decl == b->as.decl;
        default:
            return false;
    }
}

static void fmt_append_str(char *buf, size_t cap, size_t *pos, const char *s) {
    size_t i;
    if (buf == NULL || cap == 0u || s == NULL) {
        return;
    }
    for (i = 0u; s[i] != '\0'; i++) {
        if (*pos + 1u < cap) {
            buf[*pos] = s[i];
        }
        (*pos)++;
    }
}

static void fmt_append_u64(char *buf, size_t cap, size_t *pos, uint64_t val) {
    char tmp[32];
    size_t n = 0u;
    if (val == 0u) {
        fmt_append_str(buf, cap, pos, "0");
        return;
    }
    while (val > 0u && n < sizeof(tmp)) {
        tmp[n++] = (char)('0' + (val % 10u));
        val /= 10u;
    }
    while (n > 0u) {
        char c = tmp[--n];
        if (*pos + 1u < cap) {
            buf[*pos] = c;
        }
        (*pos)++;
    }
}

static void fmt_sema_type(const SemaType *t, char *buf, size_t cap, size_t *pos, int depth) {
    if (t == NULL) {
        fmt_append_str(buf, cap, pos, "<error>");
        return;
    }
    if (depth > 64) {
        fmt_append_str(buf, cap, pos, "...");
        return;
    }

    switch (t->kind) {
        case SEMA_VOID:     fmt_append_str(buf, cap, pos, "void"); break;
        case SEMA_BOOL:     fmt_append_str(buf, cap, pos, "bool"); break;
        case SEMA_U8:       fmt_append_str(buf, cap, pos, "u8"); break;
        case SEMA_I32:      fmt_append_str(buf, cap, pos, "i32"); break;
        case SEMA_I64:      fmt_append_str(buf, cap, pos, "i64"); break;
        case SEMA_U32:      fmt_append_str(buf, cap, pos, "u32"); break;
        case SEMA_U64:      fmt_append_str(buf, cap, pos, "u64"); break;
        case SEMA_F32:      fmt_append_str(buf, cap, pos, "f32"); break;
        case SEMA_F64:      fmt_append_str(buf, cap, pos, "f64"); break;
        case SEMA_STR:      fmt_append_str(buf, cap, pos, "str"); break;
        case SEMA_ARENA:    fmt_append_str(buf, cap, pos, "Arena"); break;
        case SEMA_NULL_ANY: fmt_append_str(buf, cap, pos, "null"); break;
        case SEMA_POINTER:
            fmt_append_str(buf, cap, pos, "*");
            fmt_sema_type(t->as.inner, buf, cap, pos, depth + 1);
            break;
        case SEMA_SLICE:
            fmt_append_str(buf, cap, pos, "[]");
            fmt_sema_type(t->as.inner, buf, cap, pos, depth + 1);
            break;
        case SEMA_ARRAY:
            fmt_append_str(buf, cap, pos, "[");
            fmt_append_u64(buf, cap, pos, t->as.array.length);
            fmt_append_str(buf, cap, pos, "]");
            fmt_sema_type(t->as.array.elem, buf, cap, pos, depth + 1);
            break;
        case SEMA_STRUCT:
            if (t->as.decl != NULL && t->as.decl->as.struct_decl.name != NULL) {
                fmt_append_str(buf, cap, pos, t->as.decl->as.struct_decl.name);
            } else {
                fmt_append_str(buf, cap, pos, "<struct>");
            }
            break;
        case SEMA_ENUM:
            if (t->as.decl != NULL && t->as.decl->as.enum_decl.name != NULL) {
                fmt_append_str(buf, cap, pos, t->as.decl->as.enum_decl.name);
            } else {
                fmt_append_str(buf, cap, pos, "<enum>");
            }
            break;
        default:
            fmt_append_str(buf, cap, pos, "<unknown>");
            break;
    }
}

const char *sema_type_name(const SemaType *t, char *buf, size_t buf_size) {
    size_t pos = 0u;
    if (buf == NULL || buf_size == 0u) {
        return "";
    }
    fmt_sema_type(t, buf, buf_size, &pos, 0);
    buf[(pos < buf_size) ? pos : (buf_size - 1u)] = '\0';
    return buf;
}

/* ========================================================================= */
/* Semantic Analyzer Context & Type Helpers                                  */
/* ========================================================================= */

typedef struct GlobalEntry {
    const char *name;
    const Decl *decl;
} GlobalEntry;

typedef enum SymKind {
    SYM_PARAM = 0,
    SYM_LET,
    SYM_VAR,
    SYM_FOR_VAR,
    SYM_ARENA
} SymKind;

typedef struct LocalSym {
    const char *name;
    SymKind kind;
    SemaType *type;
    uint32_t sym_id;
    uint32_t scope_depth;
    uint32_t arena_depth;
    uint32_t origin_depth;
    const char *origin_arena_name;
    uint32_t *alias_ids;
    size_t alias_count;
    size_t alias_capacity;
} LocalSym;

typedef struct ExprAliasEntry {
    const Expr *expr;
    uint32_t *sym_ids;
    size_t count;
    size_t capacity;
} ExprAliasEntry;

typedef struct FnWriteSummary {
    const Decl *fn_decl;
    bool *may_write_param;
    bool *may_write_param_direct;
    size_t param_count;
} FnWriteSummary;

typedef struct SemaCtx {
    Program *prog;
    CompilerArena *arena;
    DiagEngine *diag;
    SemaResult *res;

    /* Singleton primitive types */
    SemaType *t_void;
    SemaType *t_bool;
    SemaType *t_u8;
    SemaType *t_i32;
    SemaType *t_i64;
    SemaType *t_u32;
    SemaType *t_u64;
    SemaType *t_f32;
    SemaType *t_f64;
    SemaType *t_str;
    SemaType *t_arena;
    SemaType *t_null_any;

    /* Global declaration tables (heap-backed SemaVec) */
    SemaVec globals;         /* GlobalEntry */
    SemaVec structs;         /* const Decl* */
    SemaVec ordered_structs; /* const Decl* */
    SemaVec enums;           /* const Decl* */
    SemaVec extern_fns;      /* const Decl* */
    SemaVec fns;             /* const Decl* */
    SemaVec slice_types;     /* SemaType* */
    SemaVec array_types;     /* SemaType* */

    /* Pass 2 function/scope state */
    SemaVec locals;          /* LocalSym */
    SemaVec expr_aliases;    /* ExprAliasEntry */
    FnWriteSummary *fn_summaries;
    size_t fn_summary_count;
    uint32_t next_sym_id;
    uint32_t scope_depth;
    uint32_t loop_depth;
    const Decl *cur_fn;
    SemaType *cur_ret_type;
    bool has_struct_cycle;
    bool test_mode;
    const SourceFile *entry_file;
    SemaVec test_fns;        /* const Decl* */
} SemaCtx;

static SemaType *alloc_sema_type(SemaCtx *ctx, SemaTypeKind kind) {
    SemaType *t = (SemaType *)arena_alloc(ctx->arena, sizeof(SemaType));
    t->kind = kind;
    return t;
}

static void init_primitive_types(SemaCtx *ctx) {
    ctx->t_void = alloc_sema_type(ctx, SEMA_VOID);
    ctx->t_bool = alloc_sema_type(ctx, SEMA_BOOL);
    ctx->t_u8 = alloc_sema_type(ctx, SEMA_U8);
    ctx->t_i32 = alloc_sema_type(ctx, SEMA_I32);
    ctx->t_i64 = alloc_sema_type(ctx, SEMA_I64);
    ctx->t_u32 = alloc_sema_type(ctx, SEMA_U32);
    ctx->t_u64 = alloc_sema_type(ctx, SEMA_U64);
    ctx->t_f32 = alloc_sema_type(ctx, SEMA_F32);
    ctx->t_f64 = alloc_sema_type(ctx, SEMA_F64);
    ctx->t_str = alloc_sema_type(ctx, SEMA_STR);
    ctx->t_arena = alloc_sema_type(ctx, SEMA_ARENA);
    ctx->t_null_any = alloc_sema_type(ctx, SEMA_NULL_ANY);
}

static SemaType *register_slice_type(SemaCtx *ctx, SemaType *slice_t);
static SemaType *register_array_type(SemaCtx *ctx, SemaType *arr_t);

static void register_nested_compound_types(SemaCtx *ctx, SemaType *t) {
    if (t == NULL) {
        return;
    }
    if (t->kind == SEMA_SLICE) {
        register_nested_compound_types(ctx, t->as.inner);
        (void)register_slice_type(ctx, t);
    } else if (t->kind == SEMA_ARRAY) {
        register_nested_compound_types(ctx, t->as.array.elem);
        (void)register_array_type(ctx, t);
    } else if (t->kind == SEMA_POINTER) {
        register_nested_compound_types(ctx, t->as.inner);
    }
}

static SemaType *register_slice_type(SemaCtx *ctx, SemaType *slice_t) {
    SemaType **items = (SemaType **)ctx->slice_types.data;
    size_t i;

    if (slice_t == NULL || slice_t->kind != SEMA_SLICE) {
        return slice_t;
    }
    register_nested_compound_types(ctx, slice_t->as.inner);
    items = (SemaType **)ctx->slice_types.data;
    for (i = 0u; i < ctx->slice_types.count; i++) {
        if (sema_type_eq(items[i], slice_t)) {
            return items[i];
        }
    }
    svec_push(&ctx->slice_types, &slice_t);
    return slice_t;
}

static SemaType *register_array_type(SemaCtx *ctx, SemaType *arr_t) {
    SemaType **items = (SemaType **)ctx->array_types.data;
    size_t i;

    if (arr_t == NULL || arr_t->kind != SEMA_ARRAY) {
        return arr_t;
    }
    register_nested_compound_types(ctx, arr_t->as.array.elem);
    items = (SemaType **)ctx->array_types.data;
    for (i = 0u; i < ctx->array_types.count; i++) {
        if (sema_type_eq(items[i], arr_t)) {
            return items[i];
        }
    }
    svec_push(&ctx->array_types, &arr_t);
    return arr_t;
}

static SemaType *make_ptr_type(SemaCtx *ctx, SemaType *inner) {
    SemaType *t = alloc_sema_type(ctx, SEMA_POINTER);
    t->as.inner = inner;
    return t;
}

static SemaType *make_slice_type(SemaCtx *ctx, SemaType *inner) {
    SemaType *t = alloc_sema_type(ctx, SEMA_SLICE);
    t->as.inner = inner;
    return register_slice_type(ctx, t);
}

static SemaType *make_array_type(SemaCtx *ctx, SemaType *elem, uint64_t length) {
    SemaType *t = alloc_sema_type(ctx, SEMA_ARRAY);
    t->as.array.elem = elem;
    t->as.array.length = length;
    return register_array_type(ctx, t);
}

static bool is_signed_int(const SemaType *t) {
    return t != NULL && (t->kind == SEMA_I32 || t->kind == SEMA_I64);
}

static bool is_unsigned_int(const SemaType *t) {
    return t != NULL && (t->kind == SEMA_U8 || t->kind == SEMA_U32 || t->kind == SEMA_U64);
}

static bool is_int_type(const SemaType *t) {
    return is_signed_int(t) || is_unsigned_int(t);
}

static bool is_float_type(const SemaType *t) {
    return t != NULL && (t->kind == SEMA_F32 || t->kind == SEMA_F64);
}

static bool is_numeric_type(const SemaType *t) {
    return is_int_type(t) || is_float_type(t);
}

static bool is_eq_comparable(const SemaType *t) {
    if (t == NULL) {
        return false;
    }
    switch (t->kind) {
        case SEMA_BOOL:
        case SEMA_U8:
        case SEMA_I32:
        case SEMA_I64:
        case SEMA_U32:
        case SEMA_U64:
        case SEMA_F32:
        case SEMA_F64:
        case SEMA_STR:
        case SEMA_ENUM:
        case SEMA_POINTER:
            return true;
        default:
            return false;
    }
}

static bool type_can_carry_ref_depth(const SemaType *t, int depth) {
    size_t i;
    const Decl *d;

    if (t == NULL || depth > 64) {
        return false;
    }
    switch (t->kind) {
        case SEMA_POINTER:
        case SEMA_SLICE:
        case SEMA_STR:
        case SEMA_ARENA:
            return true;
        case SEMA_ARRAY:
            return type_can_carry_ref_depth(t->as.array.elem, depth + 1);
        case SEMA_STRUCT:
            d = t->as.decl;
            if (d == NULL) {
                return false;
            }
            for (i = 0u; i < d->as.struct_decl.field_count; i++) {
                if (type_can_carry_ref_depth(d->as.struct_decl.fields[i].sema_type, depth + 1)) {
                    return true;
                }
            }
            return false;
        default:
            return false;
    }
}

static bool type_can_carry_ref(const SemaType *t) {
    return type_can_carry_ref_depth(t, 0);
}

/* ========================================================================= */
/* Builtin & Global Lookup                                                   */
/* ========================================================================= */

static SemaBuiltinKind lookup_builtin(const char *name) {
    struct BuiltinEntry {
        const char *name;
        SemaBuiltinKind kind;
    };
    static const struct BuiltinEntry table[] = {
        { "arena_alloc",        BUILTIN_ARENA_ALLOC        },
        { "arena_used",         BUILTIN_ARENA_USED         },
        { "arena_reset",        BUILTIN_ARENA_RESET        },
        { "str_len",            BUILTIN_STR_LEN            },
        { "str_eq",             BUILTIN_STR_EQ             },
        { "str_contains",       BUILTIN_STR_CONTAINS       },
        { "str_cstr",           BUILTIN_STR_CSTR           },
        { "print_str",          BUILTIN_PRINT_STR          },
        { "println_str",        BUILTIN_PRINTLN_STR        },
        { "print_i32",          BUILTIN_PRINT_I32          },
        { "print_i64",          BUILTIN_PRINT_I64          },
        { "print_u32",          BUILTIN_PRINT_U32          },
        { "print_u64",          BUILTIN_PRINT_U64          },
        { "print_f64",          BUILTIN_PRINT_F64          },
        { "print_bool",         BUILTIN_PRINT_BOOL         },
        { "size_of",            BUILTIN_SIZE_OF            },
        { "str_from_parts",     BUILTIN_STR_FROM_PARTS     },
        { "mem_copy",           BUILTIN_MEM_COPY           },
        { "assert",             BUILTIN_ASSERT             },
        { "assert_eq_i32",      BUILTIN_ASSERT_EQ_I32      },
        { "assert_eq_i64",      BUILTIN_ASSERT_EQ_I64      },
        { "assert_eq_u32",      BUILTIN_ASSERT_EQ_U32      },
        { "assert_eq_u64",      BUILTIN_ASSERT_EQ_U64      },
        { "assert_eq_bool",     BUILTIN_ASSERT_EQ_BOOL     },
        { "assert_eq_str",      BUILTIN_ASSERT_EQ_STR      },
        { "eprint_str",         BUILTIN_EPRINT_STR         },
        { "eprintln_str",       BUILTIN_EPRINTLN_STR       },
        { "io_read_file_raw",   BUILTIN_IO_READ_FILE_RAW   },
        { "io_write_file_raw",  BUILTIN_IO_WRITE_FILE_RAW  },
        { "io_file_exists_raw", BUILTIN_IO_FILE_EXISTS_RAW },
        { "io_remove_file_raw", BUILTIN_IO_REMOVE_FILE_RAW },
        { "exit_code",          BUILTIN_EXIT_CODE          }
    };
    size_t i;
    size_t count = sizeof(table) / sizeof(table[0]);

    if (name == NULL) {
        return BUILTIN_NONE;
    }
    for (i = 0u; i < count; i++) {
        if (strcmp(name, table[i].name) == 0) {
            return table[i].kind;
        }
    }
    return BUILTIN_NONE;
}

static const Decl *lookup_global(const SemaCtx *ctx, const char *name) {
    const GlobalEntry *entries = (const GlobalEntry *)ctx->globals.data;
    size_t i;

    if (name == NULL) {
        return NULL;
    }
    for (i = 0u; i < ctx->globals.count; i++) {
        if (strcmp(entries[i].name, name) == 0) {
            return entries[i].decl;
        }
    }
    return NULL;
}

static const char *decl_name(const Decl *d) {
    if (d == NULL) {
        return NULL;
    }
    switch (d->kind) {
        case DECL_STRUCT:    return d->as.struct_decl.name;
        case DECL_ENUM:      return d->as.enum_decl.name;
        case DECL_EXTERN_FN:
        case DECL_FN:        return d->as.fn_decl.name;
        default:             return NULL;
    }
}

/* ========================================================================= */
/* Pass 1: Global Declarations, Type Resolution & Struct Topo Sort           */
/* ========================================================================= */

static SemaType *resolve_type_node(SemaCtx *ctx, const TypeNode *tn) {
    if (tn == NULL) {
        return NULL;
    }

    switch (tn->kind) {
        case TYPE_PRIMITIVE:
            switch (tn->as.prim) {
                case PRIM_VOID:  return ctx->t_void;
                case PRIM_BOOL:  return ctx->t_bool;
                case PRIM_U8:    return ctx->t_u8;
                case PRIM_I32:   return ctx->t_i32;
                case PRIM_I64:   return ctx->t_i64;
                case PRIM_U32:   return ctx->t_u32;
                case PRIM_U64:   return ctx->t_u64;
                case PRIM_F32:   return ctx->t_f32;
                case PRIM_F64:   return ctx->t_f64;
                case PRIM_STR:   return ctx->t_str;
                case PRIM_ARENA: return ctx->t_arena;
                default:         return NULL;
            }

        case TYPE_POINTER: {
            SemaType *inner = resolve_type_node(ctx, tn->as.inner);
            if (inner == NULL) {
                return NULL;
            }
            return make_ptr_type(ctx, inner);
        }

        case TYPE_SLICE: {
            SemaType *inner = resolve_type_node(ctx, tn->as.inner);
            if (inner == NULL) {
                return NULL;
            }
            if (inner->kind == SEMA_VOID) {
                diag_error(ctx->diag, tn->span, "slice element type cannot be 'void'");
                return NULL;
            }
            if (inner->kind == SEMA_ARENA) {
                diag_error(ctx->diag, tn->span, "slice element type cannot be 'Arena'");
                return NULL;
            }
            return make_slice_type(ctx, inner);
        }

        case TYPE_ARRAY: {
            SemaType *elem = resolve_type_node(ctx, tn->as.array.elem);
            if (tn->as.array.length == 0u) {
                diag_error(ctx->diag, tn->span, "array length must be greater than 0");
                return NULL;
            }
            if (elem == NULL) {
                return NULL;
            }
            if (elem->kind == SEMA_VOID) {
                diag_error(ctx->diag, tn->span, "array element type cannot be 'void'");
                return NULL;
            }
            if (elem->kind == SEMA_ARENA) {
                diag_error(ctx->diag, tn->span, "array element type cannot be 'Arena'");
                return NULL;
            }
            return make_array_type(ctx, elem, tn->as.array.length);
        }

        case TYPE_NAMED: {
            const Decl *d = lookup_global(ctx, tn->as.name);
            if (d == NULL) {
                diag_error(ctx->diag, tn->span, "unknown type '%s'", tn->as.name);
                return NULL;
            }
            if (d->kind != DECL_STRUCT && d->kind != DECL_ENUM) {
                diag_error(ctx->diag, tn->span, "'%s' is not a type", tn->as.name);
                return NULL;
            }
            return d->sema_type;
        }

        default:
            return NULL;
    }
}

static bool pass1_collect_globals(SemaCtx *ctx) {
    size_t i;

    for (i = 0u; i < ctx->prog->decl_count; i++) {
        Decl *d = ctx->prog->decls[i];
        const char *name;
        GlobalEntry entry;

        if (d == NULL || d->kind == DECL_IMPORT) {
            continue;
        }

        name = decl_name(d);
        if (name == NULL) {
            continue;
        }

        if (lookup_builtin(name) != BUILTIN_NONE) {
            diag_error(ctx->diag, d->span, "cannot redefine built-in intrinsic '%s'", name);
            continue;
        }
        if (lookup_global(ctx, name) != NULL) {
            diag_error(ctx->diag, d->span, "duplicate top-level declaration '%s'", name);
            continue;
        }

        entry.name = name;
        entry.decl = d;
        svec_push(&ctx->globals, &entry);

        if (d->kind == DECL_STRUCT) {
            SemaType *st = alloc_sema_type(ctx, SEMA_STRUCT);
            size_t f1;
            st->as.decl = d;
            d->sema_type = st;
            svec_push(&ctx->structs, &d);

            for (f1 = 0u; f1 < d->as.struct_decl.field_count; f1++) {
                size_t f2;
                const char *fname = d->as.struct_decl.fields[f1].name;
                for (f2 = 0u; f2 < f1; f2++) {
                    if (strcmp(fname, d->as.struct_decl.fields[f2].name) == 0) {
                        diag_error(ctx->diag, d->as.struct_decl.fields[f1].span,
                                   "duplicate field '%s' in struct '%s'", fname, name);
                        break;
                    }
                }
            }
        } else if (d->kind == DECL_ENUM) {
            SemaType *et = alloc_sema_type(ctx, SEMA_ENUM);
            size_t v1;
            et->as.decl = d;
            d->sema_type = et;
            svec_push(&ctx->enums, &d);

            for (v1 = 0u; v1 < d->as.enum_decl.variant_count; v1++) {
                size_t v2;
                const char *vname = d->as.enum_decl.variants[v1];
                for (v2 = 0u; v2 < v1; v2++) {
                    if (strcmp(vname, d->as.enum_decl.variants[v2]) == 0) {
                        diag_error(ctx->diag, d->span,
                                   "duplicate variant '%s' in enum '%s'", vname, name);
                        break;
                    }
                }
            }
        } else if (d->kind == DECL_EXTERN_FN || d->kind == DECL_FN) {
            size_t p1;
            if (d->kind == DECL_EXTERN_FN) {
                svec_push(&ctx->extern_fns, &d);
            } else {
                svec_push(&ctx->fns, &d);
            }

            for (p1 = 0u; p1 < d->as.fn_decl.param_count; p1++) {
                size_t p2;
                const char *pname = d->as.fn_decl.params[p1].name;
                for (p2 = 0u; p2 < p1; p2++) {
                    if (strcmp(pname, d->as.fn_decl.params[p2].name) == 0) {
                        diag_error(ctx->diag, d->as.fn_decl.params[p1].span,
                                   "duplicate parameter '%s' in fn '%s'", pname, name);
                        break;
                    }
                }
            }
        }
    }

    return true;
}

static size_t find_struct_index(const Decl **structs, size_t count, const Decl *target) {
    size_t i;
    for (i = 0u; i < count; i++) {
        if (structs[i] == target) {
            return i;
        }
    }
    return SIZE_MAX;
}

static void topo_visit_struct(SemaCtx *ctx, size_t idx, unsigned char *state, bool *reported) {
    const Decl **structs = (const Decl **)ctx->structs.data;
    const Decl *sd = structs[idx];
    size_t i;

    state[idx] = 1u; /* visiting */
    for (i = 0u; i < sd->as.struct_decl.field_count; i++) {
        const SemaType *ft = sd->as.struct_decl.fields[i].sema_type;
        while (ft != NULL && ft->kind == SEMA_ARRAY) {
            ft = ft->as.array.elem;
        }
        if (ft != NULL && ft->kind == SEMA_STRUCT && ft->as.decl != NULL) {
            size_t dep_idx = find_struct_index(structs, ctx->structs.count, ft->as.decl);
            if (dep_idx != SIZE_MAX) {
                if (state[dep_idx] == 1u) {
                    ctx->has_struct_cycle = true;
                    if (!reported[idx]) {
                        diag_error(ctx->diag, sd->as.struct_decl.fields[i].span,
                                   "cyclic value dependency in struct '%s'",
                                   sd->as.struct_decl.name);
                        reported[idx] = true;
                    }
                } else if (state[dep_idx] == 0u) {
                    topo_visit_struct(ctx, dep_idx, state, reported);
                }
            }
        }
    }
    state[idx] = 2u; /* visited */
    svec_push(&ctx->ordered_structs, &sd);
}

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
        { "puts",     1u, ABI_INT,   { ABI_PTR,  ABI_NONE, ABI_NONE } },
        { "putchar",  1u, ABI_INT,   { ABI_INT,  ABI_NONE, ABI_NONE } },
        { "remove",   1u, ABI_INT,   { ABI_PTR,  ABI_NONE, ABI_NONE } },
        { "rename",   2u, ABI_INT,   { ABI_PTR,  ABI_PTR,  ABI_NONE } },
        { "perror",   1u, ABI_VOID,  { ABI_PTR,  ABI_NONE, ABI_NONE } },
        { "exit",     1u, ABI_VOID,  { ABI_INT,  ABI_NONE, ABI_NONE } },
        { "abort",    0u, ABI_VOID,  { ABI_NONE, ABI_NONE, ABI_NONE } },
        { "abs",      1u, ABI_INT,   { ABI_INT,  ABI_NONE, ABI_NONE } },
        { "labs",     1u, ABI_INT,   { ABI_INT,  ABI_NONE, ABI_NONE } },
        { "atoi",     1u, ABI_INT,   { ABI_PTR,  ABI_NONE, ABI_NONE } },
        { "atol",     1u, ABI_INT,   { ABI_PTR,  ABI_NONE, ABI_NONE } },
        { "atof",     1u, ABI_FLOAT, { ABI_PTR,  ABI_NONE, ABI_NONE } },
        { "strtol",   3u, ABI_INT,   { ABI_PTR,  ABI_PTR,  ABI_INT  } },
        { "strtoul",  3u, ABI_INT,   { ABI_PTR,  ABI_PTR,  ABI_INT  } },
        { "strtod",   2u, ABI_FLOAT, { ABI_PTR,  ABI_PTR,  ABI_NONE } },
        { "getenv",   1u, ABI_PTR,   { ABI_PTR,  ABI_NONE, ABI_NONE } },
        { "system",   1u, ABI_INT,   { ABI_PTR,  ABI_NONE, ABI_NONE } },
        { "strlen",   1u, ABI_INT,   { ABI_PTR,  ABI_NONE, ABI_NONE } },
        { "strcmp",   2u, ABI_INT,   { ABI_PTR,  ABI_PTR,  ABI_NONE } },
        { "strncmp",  3u, ABI_INT,   { ABI_PTR,  ABI_PTR,  ABI_INT  } },
        { "strchr",   2u, ABI_PTR,   { ABI_PTR,  ABI_INT,  ABI_NONE } },
        { "strrchr",  2u, ABI_PTR,   { ABI_PTR,  ABI_INT,  ABI_NONE } },
        { "strstr",   2u, ABI_PTR,   { ABI_PTR,  ABI_PTR,  ABI_NONE } },
        { "malloc",   1u, ABI_PTR,   { ABI_INT,  ABI_NONE, ABI_NONE } },
        { "calloc",   2u, ABI_PTR,   { ABI_INT,  ABI_INT,  ABI_NONE } },
        { "realloc",  2u, ABI_PTR,   { ABI_PTR,  ABI_INT,  ABI_NONE } },
        { "free",     1u, ABI_VOID,  { ABI_PTR,  ABI_NONE, ABI_NONE } },
        { "memcpy",   3u, ABI_PTR,   { ABI_PTR,  ABI_PTR,  ABI_INT  } },
        { "memmove",  3u, ABI_PTR,   { ABI_PTR,  ABI_PTR,  ABI_INT  } },
        { "memset",   3u, ABI_PTR,   { ABI_PTR,  ABI_INT,  ABI_INT  } },
        { "memcmp",   3u, ABI_INT,   { ABI_PTR,  ABI_PTR,  ABI_INT  } },
        { "memchr",   3u, ABI_PTR,   { ABI_PTR,  ABI_INT,  ABI_INT  } },
        { "rand",     0u, ABI_INT,   { ABI_NONE, ABI_NONE, ABI_NONE } },
        { "srand",    1u, ABI_VOID,  { ABI_INT,  ABI_NONE, ABI_NONE } }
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

static void pass1_resolve_signatures(SemaCtx *ctx) {
    const Decl **structs = (const Decl **)ctx->structs.data;
    size_t scount = ctx->structs.count;
    size_t i;

    /* 1. Resolve struct fields */
    for (i = 0u; i < scount; i++) {
        const Decl *sd = structs[i];
        size_t f;
        for (f = 0u; f < sd->as.struct_decl.field_count; f++) {
            StructFieldDecl *fd = &sd->as.struct_decl.fields[f];
            SemaType *ft = resolve_type_node(ctx, fd->type);
            if (ft != NULL) {
                if (ft->kind == SEMA_VOID) {
                    diag_error(ctx->diag, fd->span,
                               "struct field '%s' cannot have type 'void'", fd->name);
                    ft = NULL;
                } else if (ft->kind == SEMA_ARENA) {
                    diag_error(ctx->diag, fd->span,
                               "struct field '%s' cannot have type 'Arena'; use '*Arena'",
                               fd->name);
                    ft = NULL;
                }
            }
            fd->sema_type = ft;
        }
    }

    /* 2. Struct value-cycle detection & topological sort */
    if (scount > 0u) {
        unsigned char *state = (unsigned char *)calloc(scount, sizeof(unsigned char));
        bool *reported = (bool *)calloc(scount, sizeof(bool));
        if (state == NULL || reported == NULL) {
            free(state);
            free(reported);
            fprintf(stderr, "error: out of memory in semantic analyzer\n");
            exit(1);
        }
        for (i = 0u; i < scount; i++) {
            if (state[i] == 0u) {
                topo_visit_struct(ctx, i, state, reported);
            }
        }
        free(state);
        free(reported);
    }

    /* 3. Resolve extern fn and fn signatures */
    for (i = 0u; i < ctx->prog->decl_count; i++) {
        Decl *d = ctx->prog->decls[i];
        size_t p;
        SemaType *ret_t;
        bool is_extern;

        if (d == NULL || (d->kind != DECL_EXTERN_FN && d->kind != DECL_FN)) {
            continue;
        }
        if (lookup_global(ctx, d->as.fn_decl.name) != d) {
            continue; /* duplicate or builtin collision already diagnosed */
        }
        is_extern = (d->kind == DECL_EXTERN_FN);

        for (p = 0u; p < d->as.fn_decl.param_count; p++) {
            ParamDecl *pd = &d->as.fn_decl.params[p];
            SemaType *pt = resolve_type_node(ctx, pd->type);
            if (pt != NULL) {
                if (pt->kind == SEMA_VOID) {
                    diag_error(ctx->diag, pd->span,
                               "parameter '%s' cannot have type 'void'", pd->name);
                    pt = NULL;
                } else if (pt->kind == SEMA_ARENA) {
                    if (is_extern) {
                        diag_error(ctx->diag, pd->span,
                                   "cannot pass or return 'Arena' by value in extern fn '%s'",
                                   d->as.fn_decl.name);
                    } else {
                        diag_error(ctx->diag, pd->span,
                                   "cannot pass 'Arena' by value to parameter '%s'; use '*Arena'",
                                   pd->name);
                    }
                    pt = NULL;
                }
            }
            pd->sema_type = pt;
            pd->sym_id = ctx->next_sym_id++;
        }

        ret_t = resolve_type_node(ctx, d->as.fn_decl.return_type);
        if (ret_t != NULL && ret_t->kind == SEMA_ARENA) {
            if (is_extern) {
                diag_error(ctx->diag, d->as.fn_decl.return_type->span,
                           "cannot pass or return 'Arena' by value in extern fn '%s'",
                           d->as.fn_decl.name);
            } else {
                diag_error(ctx->diag, d->as.fn_decl.return_type->span,
                           "cannot return 'Arena' by value from fn '%s'",
                           d->as.fn_decl.name);
            }
            ret_t = NULL;
        }
        d->sema_type = ret_t;

        if (is_extern) {
            const StdlibBridgeSpec *bridge = find_stdlib_bridge(d->as.fn_decl.name);
            if (bridge != NULL) {
                size_t pcount = d->as.fn_decl.param_count;
                if (pcount != bridge->arity) {
                    diag_error(ctx->diag, d->span,
                               "extern fn '%s' expects %llu parameter(s) to match C standard library signature, got %llu",
                               d->as.fn_decl.name,
                               (unsigned long long)bridge->arity,
                               (unsigned long long)pcount);
                } else {
                    for (p = 0u; p < pcount; p++) {
                        const SemaType *pt = d->as.fn_decl.params[p].sema_type;
                        if (pt != NULL && !type_matches_stdlib_param(pt, bridge->arg_abi[p])) {
                            diag_error(ctx->diag, d->as.fn_decl.params[p].span,
                                       "extern fn '%s' parameter %llu is incompatible with C standard library signature",
                                       d->as.fn_decl.name,
                                       (unsigned long long)(p + 1u));
                        }
                    }
                }
                if (d->sema_type != NULL &&
                    !type_matches_stdlib_ret(d->sema_type, bridge->ret_abi)) {
                    diag_error(ctx->diag, d->span,
                               "extern fn '%s' return type is incompatible with C standard library signature",
                               d->as.fn_decl.name);
                }
            }
        }
    }

    /* 4. Validate main function signature if present */
    {
        const Decl *main_d = lookup_global(ctx, "main");
        if (main_d != NULL && main_d->kind == DECL_FN) {
            ctx->res->main_fn = main_d;
            if (main_d->as.fn_decl.param_count != 0u ||
                (main_d->sema_type != NULL &&
                 main_d->sema_type->kind != SEMA_VOID &&
                 main_d->sema_type->kind != SEMA_I32)) {
                diag_error(ctx->diag, main_d->span,
                           "fn 'main' must have signature 'fn main() -> void' or 'fn main() -> i32'");
            }
        }
    }
}

/* ========================================================================= */
/* Pass 2: Local Scopes, Type Inference, Expressions, Statements & Escape    */
/* ========================================================================= */

static LocalSym *lookup_local_by_name(SemaCtx *ctx, const char *name) {
    LocalSym *items = (LocalSym *)ctx->locals.data;
    size_t i = ctx->locals.count;

    if (name == NULL) {
        return NULL;
    }
    while (i > 0u) {
        i--;
        if (strcmp(items[i].name, name) == 0) {
            return &items[i];
        }
    }
    return NULL;
}

static LocalSym *lookup_local_in_current_scope(SemaCtx *ctx, const char *name) {
    LocalSym *items = (LocalSym *)ctx->locals.data;
    size_t i = ctx->locals.count;

    if (name == NULL) {
        return NULL;
    }
    while (i > 0u) {
        i--;
        if (items[i].scope_depth < ctx->scope_depth) {
            break;
        }
        if (items[i].scope_depth == ctx->scope_depth && strcmp(items[i].name, name) == 0) {
            return &items[i];
        }
    }
    return NULL;
}

static LocalSym *lookup_local_by_id(SemaCtx *ctx, uint32_t sym_id) {
    LocalSym *items = (LocalSym *)ctx->locals.data;
    size_t i = ctx->locals.count;

    if (sym_id == 0u) {
        return NULL;
    }
    while (i > 0u) {
        i--;
        if (items[i].sym_id == sym_id) {
            return &items[i];
        }
    }
    return NULL;
}

static const LocalSym *lookup_local_by_id_const(const SemaCtx *ctx, uint32_t sym_id) {
    const LocalSym *items = (const LocalSym *)ctx->locals.data;
    size_t i = ctx->locals.count;

    if (sym_id == 0u) {
        return NULL;
    }
    while (i > 0u) {
        i--;
        if (items[i].sym_id == sym_id) {
            return &items[i];
        }
    }
    return NULL;
}

static void free_local_sym(LocalSym *sym) {
    if (sym == NULL) {
        return;
    }
    free(sym->alias_ids);
    sym->alias_ids = NULL;
    sym->alias_count = 0u;
    sym->alias_capacity = 0u;
}

static void clear_locals(SemaCtx *ctx) {
    LocalSym *items = (LocalSym *)ctx->locals.data;
    size_t i;
    for (i = 0u; i < ctx->locals.count; i++) {
        free_local_sym(&items[i]);
    }
    ctx->locals.count = 0u;
}

static void pop_scope(SemaCtx *ctx) {
    LocalSym *items = (LocalSym *)ctx->locals.data;
    while (ctx->locals.count > 0u &&
           items[ctx->locals.count - 1u].scope_depth == ctx->scope_depth) {
        free_local_sym(&items[ctx->locals.count - 1u]);
        ctx->locals.count--;
    }
    if (ctx->scope_depth > 0u) {
        ctx->scope_depth--;
    }
}

static void sym_add_alias_id(LocalSym *sym, uint32_t id) {
    size_t i;
    if (sym == NULL || id == 0u) {
        return;
    }
    for (i = 0u; i < sym->alias_count; i++) {
        if (sym->alias_ids[i] == id) {
            return;
        }
    }
    if (sym->alias_count == sym->alias_capacity) {
        size_t new_cap = (sym->alias_capacity == 0u) ? 4u : (sym->alias_capacity * 2u);
        uint32_t *new_arr;
        if (new_cap > SIZE_MAX / sizeof(uint32_t)) {
            fprintf(stderr, "error: alias capacity overflow\n");
            exit(1);
        }
        new_arr = (uint32_t *)realloc(sym->alias_ids, new_cap * sizeof(uint32_t));
        if (new_arr == NULL) {
            fprintf(stderr, "error: out of memory in semantic analyzer\n");
            exit(1);
        }
        sym->alias_ids = new_arr;
        sym->alias_capacity = new_cap;
    }
    sym->alias_ids[sym->alias_count++] = id;
}

static void sym_add_aliases(LocalSym *sym, const uint32_t *ids, size_t count) {
    size_t i;
    if (sym == NULL || ids == NULL) {
        return;
    }
    for (i = 0u; i < count; i++) {
        sym_add_alias_id(sym, ids[i]);
    }
}

static ExprAliasEntry *expr_find_alias_entry(SemaCtx *ctx, const Expr *expr, bool create) {
    ExprAliasEntry *items = (ExprAliasEntry *)ctx->expr_aliases.data;
    size_t i;
    ExprAliasEntry entry;

    if (expr == NULL) {
        return NULL;
    }
    for (i = 0u; i < ctx->expr_aliases.count; i++) {
        if (items[i].expr == expr) {
            return &items[i];
        }
    }
    if (!create) {
        return NULL;
    }
    memset(&entry, 0, sizeof(entry));
    entry.expr = expr;
    svec_push(&ctx->expr_aliases, &entry);
    items = (ExprAliasEntry *)ctx->expr_aliases.data;
    return &items[ctx->expr_aliases.count - 1u];
}

static void expr_add_alias_id(SemaCtx *ctx, const Expr *expr, uint32_t sym_id) {
    ExprAliasEntry *entry;
    size_t i;

    if (expr == NULL || sym_id == 0u) {
        return;
    }
    entry = expr_find_alias_entry(ctx, expr, true);
    for (i = 0u; i < entry->count; i++) {
        if (entry->sym_ids[i] == sym_id) {
            return;
        }
    }
    if (entry->count == entry->capacity) {
        size_t new_cap = (entry->capacity == 0u) ? 4u : (entry->capacity * 2u);
        uint32_t *new_arr;
        if (new_cap > SIZE_MAX / sizeof(uint32_t)) {
            fprintf(stderr, "error: expr alias capacity overflow\n");
            exit(1);
        }
        new_arr = (uint32_t *)realloc(entry->sym_ids, new_cap * sizeof(uint32_t));
        if (new_arr == NULL) {
            fprintf(stderr, "error: out of memory in semantic analyzer\n");
            exit(1);
        }
        entry->sym_ids = new_arr;
        entry->capacity = new_cap;
    }
    entry->sym_ids[entry->count++] = sym_id;
}

static void expr_add_aliases(SemaCtx *ctx, const Expr *expr, const uint32_t *ids, size_t count) {
    size_t i;
    if (expr == NULL || ids == NULL) {
        return;
    }
    for (i = 0u; i < count; i++) {
        expr_add_alias_id(ctx, expr, ids[i]);
    }
}

static void expr_get_aliases(const SemaCtx *ctx, const Expr *expr,
                             const uint32_t **out_ids, size_t *out_count) {
    const ExprAliasEntry *items = (const ExprAliasEntry *)ctx->expr_aliases.data;
    size_t i;

    *out_ids = NULL;
    *out_count = 0u;
    if (expr == NULL) {
        return;
    }
    for (i = 0u; i < ctx->expr_aliases.count; i++) {
        if (items[i].expr == expr) {
            *out_ids = items[i].sym_ids;
            *out_count = items[i].count;
            return;
        }
    }
}

static void bfs_push_unique_id(SemaVec *queue, uint32_t id) {
    const uint32_t *items = (const uint32_t *)queue->data;
    size_t i;

    if (id == 0u) {
        return;
    }
    for (i = 0u; i < queue->count; i++) {
        if (items[i] == id) {
            return;
        }
    }
    svec_push(queue, &id);
}

static uint32_t expr_min_dest_depth(const SemaCtx *ctx, const Expr *e) {
    uint32_t d;
    const uint32_t *aids = NULL;
    size_t acnt = 0u;
    SemaVec queue;
    size_t head = 0u;
    size_t i;

    if (e == NULL) {
        return 0u;
    }
    d = e->origin_depth;

    svec_init(&queue, sizeof(uint32_t));
    if (e->kind == EXPR_IDENT && e->sym_id != 0u) {
        bfs_push_unique_id(&queue, e->sym_id);
    }
    expr_get_aliases(ctx, e, &aids, &acnt);
    for (i = 0u; i < acnt; i++) {
        bfs_push_unique_id(&queue, aids[i]);
    }

    while (head < queue.count) {
        const uint32_t *items = (const uint32_t *)queue.data;
        uint32_t cur_id = items[head++];
        const LocalSym *asym = lookup_local_by_id_const(ctx, cur_id);
        if (asym != NULL) {
            uint32_t asd = (asym->kind == SYM_ARENA) ? asym->arena_depth : asym->scope_depth;
            if (asd < d) {
                d = asd;
            }
            for (i = 0u; i < asym->alias_count; i++) {
                bfs_push_unique_id(&queue, asym->alias_ids[i]);
            }
        }
    }

    svec_free(&queue);
    return d;
}

static void clear_expr_aliases(SemaCtx *ctx) {
    ExprAliasEntry *items = (ExprAliasEntry *)ctx->expr_aliases.data;
    size_t i;
    for (i = 0u; i < ctx->expr_aliases.count; i++) {
        free(items[i].sym_ids);
        items[i].sym_ids = NULL;
    }
    ctx->expr_aliases.count = 0u;
}

static void collect_lvalue_target_aliases(SemaCtx *ctx, const Expr *operand, SemaVec *out_ids) {
    const uint32_t *ids = NULL;
    size_t cnt = 0u;
    size_t i;

    if (operand == NULL) {
        return;
    }
    switch (operand->kind) {
        case EXPR_IDENT:
            if (operand->sym_id != 0u) {
                svec_push(out_ids, &operand->sym_id);
            }
            break;
        case EXPR_FIELD: {
            const Expr *obj = operand->as.field.object;
            if (obj != NULL && obj->sema_type != NULL) {
                if (obj->sema_type->kind == SEMA_POINTER) {
                    expr_get_aliases(ctx, obj, &ids, &cnt);
                    for (i = 0u; i < cnt; i++) {
                        svec_push(out_ids, &ids[i]);
                    }
                } else if (obj->sema_type->kind == SEMA_STRUCT) {
                    collect_lvalue_target_aliases(ctx, obj, out_ids);
                }
            }
            break;
        }
        case EXPR_INDEX: {
            const Expr *obj = operand->as.index.object;
            if (obj != NULL && obj->sema_type != NULL) {
                if (obj->sema_type->kind == SEMA_SLICE || obj->sema_type->kind == SEMA_POINTER) {
                    expr_get_aliases(ctx, obj, &ids, &cnt);
                    for (i = 0u; i < cnt; i++) {
                        svec_push(out_ids, &ids[i]);
                    }
                } else if (obj->sema_type->kind == SEMA_ARRAY) {
                    collect_lvalue_target_aliases(ctx, obj, out_ids);
                }
            }
            break;
        }
        case EXPR_UNARY:
            if (operand->as.unary.op == UNOP_DEREF && operand->as.unary.operand != NULL) {
                expr_get_aliases(ctx, operand->as.unary.operand, &ids, &cnt);
                for (i = 0u; i < cnt; i++) {
                    svec_push(out_ids, &ids[i]);
                }
            }
            break;
        default:
            break;
    }
}

static void propagate_origin_to_aliases(SemaCtx *ctx, const uint32_t *ids, size_t count,
                                        uint32_t depth, const char *arena_name) {
    size_t i;
    if (ids == NULL || depth == 0u) {
        return;
    }
    for (i = 0u; i < count; i++) {
        LocalSym *asym = lookup_local_by_id(ctx, ids[i]);
        if (asym == NULL || asym->kind == SYM_ARENA) {
            continue;
        }
        if (depth > asym->origin_depth) {
            asym->origin_depth = depth;
            asym->origin_arena_name = arena_name;
        } else if (depth == asym->origin_depth &&
                   asym->origin_arena_name == NULL &&
                   arena_name != NULL) {
            asym->origin_arena_name = arena_name;
        }
    }
}

static void propagate_aliases_to_aliases(SemaCtx *ctx, const uint32_t *dst_ids, size_t dst_cnt,
                                         const uint32_t *src_ids, size_t src_cnt) {
    size_t i;
    if (dst_ids == NULL || src_ids == NULL || src_cnt == 0u) {
        return;
    }
    for (i = 0u; i < dst_cnt; i++) {
        LocalSym *asym = lookup_local_by_id(ctx, dst_ids[i]);
        if (asym != NULL && asym->kind != SYM_ARENA) {
            sym_add_aliases(asym, src_ids, src_cnt);
        }
    }
}

/* ========================================================================= */
/* Per-Function Parameter-Write Summary (Fixed-Point Alias Escape Analysis)  */
/* ========================================================================= */

typedef struct SumLocal {
    const char *name;
    SemaType *type;
    uint32_t scope_depth;
    bool *param_aliases;  /* length = cur_fn->param_count */
    bool *direct_aliases; /* length = cur_fn->param_count (direct value, no deref/pointer-field) */
} SumLocal;

typedef struct SumCtx {
    SemaCtx *sema;
    size_t fn_idx;
    size_t param_count;
    SemaVec locals; /* SumLocal */
    uint32_t scope_depth;
    bool changed;
} SumCtx;

static const FnWriteSummary *find_fn_summary(const SemaCtx *ctx, const Decl *fn_decl) {
    size_t i;
    if (fn_decl == NULL) {
        return NULL;
    }
    for (i = 0u; i < ctx->fn_summary_count; i++) {
        if (ctx->fn_summaries[i].fn_decl == fn_decl) {
            return &ctx->fn_summaries[i];
        }
    }
    return NULL;
}

static size_t find_fn_summary_index(const SemaCtx *ctx, const Decl *fn_decl) {
    size_t i;
    if (fn_decl == NULL) {
        return SIZE_MAX;
    }
    for (i = 0u; i < ctx->fn_summary_count; i++) {
        if (ctx->fn_summaries[i].fn_decl == fn_decl) {
            return i;
        }
    }
    return SIZE_MAX;
}

static const SumLocal *sum_lookup_local(const SumCtx *sc, const char *name) {
    const SumLocal *items = (const SumLocal *)sc->locals.data;
    size_t i = sc->locals.count;
    if (name == NULL) {
        return NULL;
    }
    while (i > 0u) {
        i--;
        if (strcmp(items[i].name, name) == 0) {
            return &items[i];
        }
    }
    return NULL;
}

static SumLocal *sum_lookup_local_mut(SumCtx *sc, const char *name) {
    SumLocal *items = (SumLocal *)sc->locals.data;
    size_t i = sc->locals.count;
    if (name == NULL) {
        return NULL;
    }
    while (i > 0u) {
        i--;
        if (strcmp(items[i].name, name) == 0) {
            return &items[i];
        }
    }
    return NULL;
}

static void sum_pop_scope(SumCtx *sc) {
    SumLocal *items = (SumLocal *)sc->locals.data;
    while (sc->locals.count > 0u &&
           items[sc->locals.count - 1u].scope_depth == sc->scope_depth) {
        free(items[sc->locals.count - 1u].param_aliases);
        free(items[sc->locals.count - 1u].direct_aliases);
        sc->locals.count--;
    }
    if (sc->scope_depth > 0u) {
        sc->scope_depth--;
    }
}

static void sum_clear_locals(SumCtx *sc) {
    SumLocal *items = (SumLocal *)sc->locals.data;
    size_t i;
    for (i = 0u; i < sc->locals.count; i++) {
        free(items[i].param_aliases);
        free(items[i].direct_aliases);
    }
    sc->locals.count = 0u;
}

static SemaType *sum_resolve_type_node_quiet(SemaCtx *ctx, const TypeNode *tn) {
    if (tn == NULL) {
        return NULL;
    }
    switch (tn->kind) {
        case TYPE_PRIMITIVE:
            switch (tn->as.prim) {
                case PRIM_VOID:  return ctx->t_void;
                case PRIM_BOOL:  return ctx->t_bool;
                case PRIM_U8:    return ctx->t_u8;
                case PRIM_I32:   return ctx->t_i32;
                case PRIM_I64:   return ctx->t_i64;
                case PRIM_U32:   return ctx->t_u32;
                case PRIM_U64:   return ctx->t_u64;
                case PRIM_F32:   return ctx->t_f32;
                case PRIM_F64:   return ctx->t_f64;
                case PRIM_STR:   return ctx->t_str;
                case PRIM_ARENA: return ctx->t_arena;
                default:         return NULL;
            }
        case TYPE_POINTER: {
            SemaType *inner = sum_resolve_type_node_quiet(ctx, tn->as.inner);
            return (inner != NULL) ? make_ptr_type(ctx, inner) : NULL;
        }
        case TYPE_SLICE: {
            SemaType *inner = sum_resolve_type_node_quiet(ctx, tn->as.inner);
            return (inner != NULL) ? make_slice_type(ctx, inner) : NULL;
        }
        case TYPE_ARRAY: {
            SemaType *elem = sum_resolve_type_node_quiet(ctx, tn->as.array.elem);
            return (elem != NULL && tn->as.array.length > 0u)
                ? make_array_type(ctx, elem, tn->as.array.length)
                : NULL;
        }
        case TYPE_NAMED: {
            const Decl *d = lookup_global(ctx, tn->as.name);
            if (d != NULL && (d->kind == DECL_STRUCT || d->kind == DECL_ENUM)) {
                return d->sema_type;
            }
            return NULL;
        }
        default:
            return NULL;
    }
}

static SemaType *sum_infer_expr_type(const SumCtx *sc, const Expr *e) {
    if (e == NULL) {
        return NULL;
    }
    switch (e->kind) {
        case EXPR_INT_LIT:   return sc->sema->t_i32;
        case EXPR_FLOAT_LIT: return sc->sema->t_f64;
        case EXPR_BOOL_LIT:  return sc->sema->t_bool;
        case EXPR_CHAR_LIT:  return sc->sema->t_u8;
        case EXPR_STR_LIT:   return sc->sema->t_str;
        case EXPR_IDENT: {
            const SumLocal *loc = sum_lookup_local(sc, e->as.ident);
            return (loc != NULL) ? loc->type : NULL;
        }
        case EXPR_ENUM_VARIANT: {
            const Decl *d = lookup_global(sc->sema, e->as.enum_variant.enum_name);
            return (d != NULL && d->kind == DECL_ENUM) ? d->sema_type : NULL;
        }
        case EXPR_STRUCT_LIT: {
            const Decl *d = lookup_global(sc->sema, e->as.struct_lit.type_name);
            return (d != NULL && d->kind == DECL_STRUCT) ? d->sema_type : NULL;
        }
        case EXPR_ARRAY_LIT:
            if (e->as.array_lit.element_count > 0u) {
                SemaType *et = sum_infer_expr_type(sc, e->as.array_lit.elements[0]);
                if (et != NULL) {
                    return make_array_type(sc->sema, et, (uint64_t)e->as.array_lit.element_count);
                }
            }
            return NULL;
        case EXPR_UNARY: {
            SemaType *ot = sum_infer_expr_type(sc, e->as.unary.operand);
            if (ot == NULL) {
                return NULL;
            }
            if (e->as.unary.op == UNOP_ADDR) {
                return make_ptr_type(sc->sema, ot);
            }
            if (e->as.unary.op == UNOP_DEREF) {
                return (ot->kind == SEMA_POINTER) ? ot->as.inner : NULL;
            }
            return ot;
        }
        case EXPR_CAST:
            return sum_resolve_type_node_quiet(sc->sema, e->as.cast.target_type);
        case EXPR_CALL:
            if (e->as.call.callee != NULL && e->as.call.callee->kind == EXPR_IDENT) {
                const char *cname = e->as.call.callee->as.ident;
                SemaBuiltinKind bk = lookup_builtin(cname);
                if (bk == BUILTIN_ARENA_ALLOC || bk == BUILTIN_STR_CSTR) {
                    return make_ptr_type(sc->sema, sc->sema->t_u8);
                }
                if (bk == BUILTIN_ARENA_USED || bk == BUILTIN_SIZE_OF) {
                    return sc->sema->t_i64;
                }
                if (bk == BUILTIN_STR_LEN) {
                    return sc->sema->t_i32;
                }
                if (bk == BUILTIN_STR_FROM_PARTS || bk == BUILTIN_IO_READ_FILE_RAW) {
                    return sc->sema->t_str;
                }
                if (bk == BUILTIN_STR_EQ || bk == BUILTIN_STR_CONTAINS ||
                    bk == BUILTIN_IO_WRITE_FILE_RAW ||
                    bk == BUILTIN_IO_FILE_EXISTS_RAW ||
                    bk == BUILTIN_IO_REMOVE_FILE_RAW) {
                    return sc->sema->t_bool;
                }
                if (bk != BUILTIN_NONE) {
                    return sc->sema->t_void;
                }
                {
                    const Decl *gd = lookup_global(sc->sema, cname);
                    if (gd != NULL && (gd->kind == DECL_FN || gd->kind == DECL_EXTERN_FN)) {
                        return gd->sema_type;
                    }
                }
            }
            return NULL;
        case EXPR_FIELD: {
            SemaType *ot = sum_infer_expr_type(sc, e->as.field.object);
            const SemaType *st = NULL;
            size_t i;
            if (ot == NULL) {
                return NULL;
            }
            if (strcmp(e->as.field.field_name, "len") == 0 &&
                (ot->kind == SEMA_SLICE || ot->kind == SEMA_ARRAY || ot->kind == SEMA_STR)) {
                return sc->sema->t_i32;
            }
            if (ot->kind == SEMA_STRUCT) {
                st = ot;
            } else if (ot->kind == SEMA_POINTER && ot->as.inner != NULL &&
                       ot->as.inner->kind == SEMA_STRUCT) {
                st = ot->as.inner;
            }
            if (st != NULL && st->as.decl != NULL) {
                const Decl *sd = st->as.decl;
                for (i = 0u; i < sd->as.struct_decl.field_count; i++) {
                    if (strcmp(sd->as.struct_decl.fields[i].name, e->as.field.field_name) == 0) {
                        return sd->as.struct_decl.fields[i].sema_type;
                    }
                }
            }
            return NULL;
        }
        case EXPR_INDEX: {
            SemaType *ot = sum_infer_expr_type(sc, e->as.index.object);
            if (ot == NULL) {
                return NULL;
            }
            if (ot->kind == SEMA_ARRAY) {
                return ot->as.array.elem;
            }
            if (ot->kind == SEMA_SLICE || ot->kind == SEMA_POINTER) {
                return ot->as.inner;
            }
            if (ot->kind == SEMA_STR) {
                return sc->sema->t_u8;
            }
            return NULL;
        }
        case EXPR_SLICE: {
            SemaType *ot = sum_infer_expr_type(sc, e->as.slice.object);
            if (ot == NULL) {
                return NULL;
            }
            if (ot->kind == SEMA_ARRAY) {
                return make_slice_type(sc->sema, ot->as.array.elem);
            }
            return ot;
        }
        default:
            return NULL;
    }
}

static void sum_collect_expr_param_aliases(const SumCtx *sc, const Expr *e, bool *out_aliases) {
    size_t k;
    if (e == NULL || sc->param_count == 0u || out_aliases == NULL) {
        return;
    }
    switch (e->kind) {
        case EXPR_IDENT: {
            const SumLocal *loc = sum_lookup_local(sc, e->as.ident);
            if (loc != NULL && loc->param_aliases != NULL) {
                for (k = 0u; k < sc->param_count; k++) {
                    if (loc->param_aliases[k]) {
                        out_aliases[k] = true;
                    }
                }
            }
            break;
        }
        case EXPR_UNARY:
            if (e->as.unary.op == UNOP_ADDR || e->as.unary.op == UNOP_DEREF) {
                sum_collect_expr_param_aliases(sc, e->as.unary.operand, out_aliases);
            }
            break;
        case EXPR_FIELD:
            sum_collect_expr_param_aliases(sc, e->as.field.object, out_aliases);
            break;
        case EXPR_INDEX:
            sum_collect_expr_param_aliases(sc, e->as.index.object, out_aliases);
            break;
        case EXPR_SLICE:
            sum_collect_expr_param_aliases(sc, e->as.slice.object, out_aliases);
            break;
        case EXPR_CAST:
            sum_collect_expr_param_aliases(sc, e->as.cast.expr, out_aliases);
            break;
        case EXPR_ARRAY_LIT:
            for (k = 0u; k < e->as.array_lit.element_count; k++) {
                sum_collect_expr_param_aliases(sc, e->as.array_lit.elements[k], out_aliases);
            }
            break;
        case EXPR_STRUCT_LIT:
            for (k = 0u; k < e->as.struct_lit.field_count; k++) {
                sum_collect_expr_param_aliases(sc, e->as.struct_lit.fields[k].value, out_aliases);
            }
            break;
        case EXPR_CALL: {
            SemaType *rt = sum_infer_expr_type(sc, e);
            if (rt != NULL && type_can_carry_ref(rt)) {
                for (k = 0u; k < e->as.call.arg_count; k++) {
                    SemaType *at = sum_infer_expr_type(sc, e->as.call.args[k]);
                    if (at != NULL && type_can_carry_ref(at)) {
                        sum_collect_expr_param_aliases(sc, e->as.call.args[k], out_aliases);
                    }
                }
            }
            break;
        }
        default:
            break;
    }
}

static void sum_collect_direct_param_aliases(const SumCtx *sc, const Expr *e, bool *out_aliases) {
    size_t k;
    if (e == NULL || sc->param_count == 0u || out_aliases == NULL) {
        return;
    }
    switch (e->kind) {
        case EXPR_IDENT: {
            const SumLocal *loc = sum_lookup_local(sc, e->as.ident);
            if (loc != NULL && loc->direct_aliases != NULL) {
                for (k = 0u; k < sc->param_count; k++) {
                    if (loc->direct_aliases[k]) {
                        out_aliases[k] = true;
                    }
                }
            }
            break;
        }
        case EXPR_CAST:
            sum_collect_direct_param_aliases(sc, e->as.cast.expr, out_aliases);
            break;
        case EXPR_UNARY:
            if (e->as.unary.op == UNOP_ADDR && e->as.unary.operand != NULL &&
                e->as.unary.operand->kind == EXPR_UNARY &&
                e->as.unary.operand->as.unary.op == UNOP_DEREF) {
                sum_collect_direct_param_aliases(sc, e->as.unary.operand->as.unary.operand, out_aliases);
            }
            break;
        case EXPR_FIELD: {
            SemaType *ot = sum_infer_expr_type(sc, e->as.field.object);
            if (ot != NULL && ot->kind == SEMA_STRUCT) {
                sum_collect_direct_param_aliases(sc, e->as.field.object, out_aliases);
            }
            break;
        }
        case EXPR_ARRAY_LIT:
            for (k = 0u; k < e->as.array_lit.element_count; k++) {
                sum_collect_direct_param_aliases(sc, e->as.array_lit.elements[k], out_aliases);
            }
            break;
        case EXPR_STRUCT_LIT:
            for (k = 0u; k < e->as.struct_lit.field_count; k++) {
                sum_collect_direct_param_aliases(sc, e->as.struct_lit.fields[k].value, out_aliases);
            }
            break;
        case EXPR_CALL:
            if (e->as.call.callee != NULL && e->as.call.callee->kind == EXPR_IDENT &&
                lookup_builtin(e->as.call.callee->as.ident) == BUILTIN_NONE) {
                SemaType *rt = sum_infer_expr_type(sc, e);
                if (rt != NULL && type_can_carry_ref(rt)) {
                    for (k = 0u; k < e->as.call.arg_count; k++) {
                        SemaType *at = sum_infer_expr_type(sc, e->as.call.args[k]);
                        if (at != NULL && type_can_carry_ref(at)) {
                            sum_collect_direct_param_aliases(sc, e->as.call.args[k], out_aliases);
                        }
                    }
                }
            }
            break;
        default:
            break;
    }
}

static void sum_mark_param_writes(SumCtx *sc, const bool *aliases) {
    FnWriteSummary *fs = &sc->sema->fn_summaries[sc->fn_idx];
    size_t k;
    for (k = 0u; k < sc->param_count; k++) {
        if (aliases[k] && !fs->may_write_param[k]) {
            fs->may_write_param[k] = true;
            sc->changed = true;
        }
    }
}

static void sum_mark_param_writes_direct(SumCtx *sc, const bool *base_aliases, const bool *rhs_direct) {
    FnWriteSummary *fs = &sc->sema->fn_summaries[sc->fn_idx];
    size_t k;
    for (k = 0u; k < sc->param_count; k++) {
        if (base_aliases[k] && rhs_direct[k] && !fs->may_write_param_direct[k]) {
            fs->may_write_param_direct[k] = true;
            sc->changed = true;
        }
    }
}

static void sum_visit_expr(SumCtx *sc, const Expr *e) {
    size_t i;
    if (e == NULL) {
        return;
    }
    switch (e->kind) {
        case EXPR_STRUCT_LIT:
            for (i = 0u; i < e->as.struct_lit.field_count; i++) {
                sum_visit_expr(sc, e->as.struct_lit.fields[i].value);
            }
            break;
        case EXPR_ARRAY_LIT:
            for (i = 0u; i < e->as.array_lit.element_count; i++) {
                sum_visit_expr(sc, e->as.array_lit.elements[i]);
            }
            break;
        case EXPR_UNARY:
            sum_visit_expr(sc, e->as.unary.operand);
            break;
        case EXPR_BINARY:
            sum_visit_expr(sc, e->as.binary.left);
            sum_visit_expr(sc, e->as.binary.right);
            break;
        case EXPR_CAST:
            sum_visit_expr(sc, e->as.cast.expr);
            break;
        case EXPR_FIELD:
            sum_visit_expr(sc, e->as.field.object);
            break;
        case EXPR_INDEX:
            sum_visit_expr(sc, e->as.index.object);
            sum_visit_expr(sc, e->as.index.index);
            break;
        case EXPR_SLICE:
            sum_visit_expr(sc, e->as.slice.object);
            sum_visit_expr(sc, e->as.slice.start);
            sum_visit_expr(sc, e->as.slice.end);
            break;
        case EXPR_CALL:
            sum_visit_expr(sc, e->as.call.callee);
            for (i = 0u; i < e->as.call.arg_count; i++) {
                sum_visit_expr(sc, e->as.call.args[i]);
            }
            if (e->as.call.callee != NULL && e->as.call.callee->kind == EXPR_IDENT &&
                sum_lookup_local(sc, e->as.call.callee->as.ident) == NULL) {
                const Decl *gd = lookup_global(sc->sema, e->as.call.callee->as.ident);
                if (gd != NULL && gd->kind == DECL_FN) {
                    size_t cidx = find_fn_summary_index(sc->sema, gd);
                    if (cidx != SIZE_MAX && sc->param_count > 0u) {
                        const FnWriteSummary *cs = &sc->sema->fn_summaries[cidx];
                        size_t lim = (e->as.call.arg_count < cs->param_count)
                            ? e->as.call.arg_count : cs->param_count;
                        bool *tmp = (bool *)calloc(sc->param_count, sizeof(bool));
                        bool *tmp_dir = (bool *)calloc(sc->param_count, sizeof(bool));
                        if (tmp == NULL || tmp_dir == NULL) {
                            free(tmp);
                            free(tmp_dir);
                            fprintf(stderr, "error: out of memory in summary analysis\n");
                            exit(1);
                        }
                        for (i = 0u; i < lim; i++) {
                            if (cs->may_write_param[i]) {
                                size_t j;
                                memset(tmp, 0, sc->param_count * sizeof(bool));
                                sum_collect_expr_param_aliases(sc, e->as.call.args[i], tmp);
                                sum_mark_param_writes(sc, tmp);
                                for (j = 0u; j < e->as.call.arg_count; j++) {
                                    if (j == i && !cs->may_write_param_direct[i]) {
                                        continue;
                                    }
                                    memset(tmp_dir, 0, sc->param_count * sizeof(bool));
                                    sum_collect_direct_param_aliases(sc, e->as.call.args[j], tmp_dir);
                                    sum_mark_param_writes_direct(sc, tmp, tmp_dir);
                                }
                            }
                        }
                        free(tmp);
                        free(tmp_dir);
                    }
                }
            }
            break;
        default:
            break;
    }
}

static const Expr *sum_find_indirect_base(const SumCtx *sc, const Expr *target) {
    const Expr *cur = target;
    while (cur != NULL) {
        if (cur->kind == EXPR_UNARY && cur->as.unary.op == UNOP_DEREF) {
            return cur->as.unary.operand;
        }
        if (cur->kind == EXPR_FIELD) {
            const Expr *obj = cur->as.field.object;
            SemaType *ot = sum_infer_expr_type(sc, obj);
            if (ot != NULL && ot->kind == SEMA_POINTER) {
                return obj;
            }
            cur = obj;
            continue;
        }
        if (cur->kind == EXPR_INDEX) {
            const Expr *obj = cur->as.index.object;
            SemaType *ot = sum_infer_expr_type(sc, obj);
            if (ot != NULL && (ot->kind == SEMA_SLICE || ot->kind == SEMA_POINTER)) {
                return obj;
            }
            cur = obj;
            continue;
        }
        break;
    }
    return NULL;
}

static void sum_visit_stmt(SumCtx *sc, const Stmt *stmt) {
    size_t i;
    if (stmt == NULL) {
        return;
    }
    switch (stmt->kind) {
        case STMT_LET:
        case STMT_VAR: {
            SumLocal loc;
            SemaType *vt = NULL;
            sum_visit_expr(sc, stmt->as.binding.init);
            if (stmt->as.binding.type != NULL) {
                vt = sum_resolve_type_node_quiet(sc->sema, stmt->as.binding.type);
            } else {
                vt = sum_infer_expr_type(sc, stmt->as.binding.init);
            }
            memset(&loc, 0, sizeof(loc));
            loc.name = stmt->as.binding.name;
            loc.type = vt;
            loc.scope_depth = sc->scope_depth;
            if (sc->param_count > 0u) {
                loc.param_aliases = (bool *)calloc(sc->param_count, sizeof(bool));
                loc.direct_aliases = (bool *)calloc(sc->param_count, sizeof(bool));
                if (loc.param_aliases == NULL || loc.direct_aliases == NULL) {
                    free(loc.param_aliases);
                    free(loc.direct_aliases);
                    fprintf(stderr, "error: out of memory in summary analysis\n");
                    exit(1);
                }
                if (vt == NULL || type_can_carry_ref(vt)) {
                    sum_collect_expr_param_aliases(sc, stmt->as.binding.init, loc.param_aliases);
                    sum_collect_direct_param_aliases(sc, stmt->as.binding.init, loc.direct_aliases);
                }
            }
            svec_push(&sc->locals, &loc);
            break;
        }
        case STMT_ASSIGN: {
            const Expr *target = stmt->as.assign.target;
            const Expr *value = stmt->as.assign.value;
            sum_visit_expr(sc, target);
            sum_visit_expr(sc, value);
            if (target != NULL && target->kind == EXPR_IDENT && sc->param_count > 0u) {
                SumLocal *loc = sum_lookup_local_mut(sc, target->as.ident);
                if (loc != NULL && loc->param_aliases != NULL) {
                    sum_collect_expr_param_aliases(sc, value, loc->param_aliases);
                }
                if (loc != NULL && loc->direct_aliases != NULL) {
                    sum_collect_direct_param_aliases(sc, value, loc->direct_aliases);
                }
            } else if (sc->param_count > 0u) {
                const Expr *base = sum_find_indirect_base(sc, target);
                if (base != NULL) {
                    SemaType *tt = sum_infer_expr_type(sc, target);
                    if (tt != NULL && type_can_carry_ref(tt)) {
                        bool *tmp = (bool *)calloc(sc->param_count, sizeof(bool));
                        bool *tmp_dir = (bool *)calloc(sc->param_count, sizeof(bool));
                        if (tmp == NULL || tmp_dir == NULL) {
                            free(tmp);
                            free(tmp_dir);
                            fprintf(stderr, "error: out of memory in summary analysis\n");
                            exit(1);
                        }
                        sum_collect_expr_param_aliases(sc, base, tmp);
                        sum_mark_param_writes(sc, tmp);
                        sum_collect_direct_param_aliases(sc, value, tmp_dir);
                        sum_mark_param_writes_direct(sc, tmp, tmp_dir);
                        free(tmp);
                        free(tmp_dir);
                    }
                }
            }
            break;
        }
        case STMT_IF:
            sum_visit_expr(sc, stmt->as.if_stmt.cond);
            sum_visit_stmt(sc, stmt->as.if_stmt.then_block);
            sum_visit_stmt(sc, stmt->as.if_stmt.else_branch);
            break;
        case STMT_WHILE:
            sum_visit_expr(sc, stmt->as.while_stmt.cond);
            sum_visit_stmt(sc, stmt->as.while_stmt.body);
            break;
        case STMT_FOR: {
            SumLocal loc;
            sum_visit_expr(sc, stmt->as.for_stmt.start);
            sum_visit_expr(sc, stmt->as.for_stmt.end);
            sc->scope_depth++;
            memset(&loc, 0, sizeof(loc));
            loc.name = stmt->as.for_stmt.var_name;
            loc.type = sc->sema->t_i32;
            loc.scope_depth = sc->scope_depth;
            svec_push(&sc->locals, &loc);
            if (stmt->as.for_stmt.body != NULL && stmt->as.for_stmt.body->kind == STMT_BLOCK) {
                for (i = 0u; i < stmt->as.for_stmt.body->as.block.stmt_count; i++) {
                    sum_visit_stmt(sc, stmt->as.for_stmt.body->as.block.stmts[i]);
                }
            }
            sum_pop_scope(sc);
            break;
        }
        case STMT_ARENA: {
            SumLocal loc;
            sc->scope_depth++;
            memset(&loc, 0, sizeof(loc));
            loc.name = stmt->as.arena_stmt.arena_name;
            loc.type = sc->sema->t_arena;
            loc.scope_depth = sc->scope_depth;
            svec_push(&sc->locals, &loc);
            if (stmt->as.arena_stmt.body != NULL && stmt->as.arena_stmt.body->kind == STMT_BLOCK) {
                for (i = 0u; i < stmt->as.arena_stmt.body->as.block.stmt_count; i++) {
                    sum_visit_stmt(sc, stmt->as.arena_stmt.body->as.block.stmts[i]);
                }
            }
            sum_pop_scope(sc);
            break;
        }
        case STMT_BLOCK:
            sc->scope_depth++;
            for (i = 0u; i < stmt->as.block.stmt_count; i++) {
                sum_visit_stmt(sc, stmt->as.block.stmts[i]);
            }
            sum_pop_scope(sc);
            break;
        case STMT_RETURN:
            sum_visit_expr(sc, stmt->as.return_stmt.value);
            break;
        case STMT_EXPR:
            sum_visit_expr(sc, stmt->as.expr_stmt.expr);
            break;
        default:
            break;
    }
}

static void compute_fn_write_summaries(SemaCtx *ctx) {
    const Decl **fns = (const Decl **)ctx->fns.data;
    size_t n = ctx->fns.count;
    size_t i;
    bool any_changed;

    if (n == 0u) {
        return;
    }

    ctx->fn_summaries = (FnWriteSummary *)calloc(n, sizeof(FnWriteSummary));
    if (ctx->fn_summaries == NULL) {
        fprintf(stderr, "error: out of memory allocating fn summaries\n");
        exit(1);
    }
    ctx->fn_summary_count = n;

    for (i = 0u; i < n; i++) {
        ctx->fn_summaries[i].fn_decl = fns[i];
        ctx->fn_summaries[i].param_count = fns[i]->as.fn_decl.param_count;
        if (ctx->fn_summaries[i].param_count > 0u) {
            ctx->fn_summaries[i].may_write_param = (bool *)calloc(
                ctx->fn_summaries[i].param_count, sizeof(bool));
            ctx->fn_summaries[i].may_write_param_direct = (bool *)calloc(
                ctx->fn_summaries[i].param_count, sizeof(bool));
            if (ctx->fn_summaries[i].may_write_param == NULL ||
                ctx->fn_summaries[i].may_write_param_direct == NULL) {
                fprintf(stderr, "error: out of memory allocating fn param summary\n");
                exit(1);
            }
        }
    }

    do {
        any_changed = false;
        for (i = 0u; i < n; i++) {
            const Decl *fn_d = fns[i];
            SumCtx sc;
            size_t p;

            memset(&sc, 0, sizeof(sc));
            sc.sema = ctx;
            sc.fn_idx = i;
            sc.param_count = fn_d->as.fn_decl.param_count;
            svec_init(&sc.locals, sizeof(SumLocal));

            for (p = 0u; p < sc.param_count; p++) {
                SumLocal loc;
                memset(&loc, 0, sizeof(loc));
                loc.name = fn_d->as.fn_decl.params[p].name;
                loc.type = fn_d->as.fn_decl.params[p].sema_type;
                loc.scope_depth = 0u;
                loc.param_aliases = (bool *)calloc(sc.param_count, sizeof(bool));
                loc.direct_aliases = (bool *)calloc(sc.param_count, sizeof(bool));
                if (loc.param_aliases == NULL || loc.direct_aliases == NULL) {
                    free(loc.param_aliases);
                    free(loc.direct_aliases);
                    fprintf(stderr, "error: out of memory in summary analysis\n");
                    exit(1);
                }
                loc.param_aliases[p] = true;
                loc.direct_aliases[p] = true;
                svec_push(&sc.locals, &loc);
            }

            sum_visit_stmt(&sc, fn_d->as.fn_decl.body);
            sum_clear_locals(&sc);
            svec_free(&sc.locals);
            if (sc.changed) {
                any_changed = true;
            }
        }
    } while (any_changed);
}

static void free_fn_summaries(SemaCtx *ctx) {
    size_t i;
    if (ctx->fn_summaries == NULL) {
        return;
    }
    for (i = 0u; i < ctx->fn_summary_count; i++) {
        free(ctx->fn_summaries[i].may_write_param);
        free(ctx->fn_summaries[i].may_write_param_direct);
    }
    free(ctx->fn_summaries);
    ctx->fn_summaries = NULL;
    ctx->fn_summary_count = 0u;
}

static SemaType *check_expr(SemaCtx *ctx, Expr *expr, const SemaType *expected);
static void check_stmt(SemaCtx *ctx, Stmt *stmt);

static bool is_unsuffixed_lit(const Expr *e) {
    if (e == NULL) {
        return false;
    }
    if (e->kind == EXPR_INT_LIT || e->kind == EXPR_FLOAT_LIT || e->kind == EXPR_NULL_LIT) {
        return true;
    }
    if (e->kind == EXPR_UNARY && e->as.unary.op == UNOP_NEG &&
        e->as.unary.operand != NULL &&
        (e->as.unary.operand->kind == EXPR_INT_LIT ||
         e->as.unary.operand->kind == EXPR_FLOAT_LIT)) {
        return true;
    }
    return false;
}

static bool is_unsuffixed_int_lit(const Expr *e) {
    if (e == NULL) {
        return false;
    }
    if (e->kind == EXPR_INT_LIT) {
        return true;
    }
    if (e->kind == EXPR_UNARY && e->as.unary.op == UNOP_NEG &&
        e->as.unary.operand != NULL && e->as.unary.operand->kind == EXPR_INT_LIT) {
        return true;
    }
    return false;
}

static SemaType *check_int_literal(SemaCtx *ctx, Expr *expr, const SemaType *expected, bool negated) {
    SemaType *target = (expected != NULL && is_int_type(expected))
        ? (SemaType *)(uintptr_t)expected
        : ctx->t_i32;
    uint64_t v = expr->as.int_val;
    bool ok = true;
    char tbuf[64];

    if (negated && !is_signed_int(target)) {
        /* Unary '-' will diagnose invalid type; keep target for diagnostics */
        expr->sema_type = target;
        expr->origin_depth = 0u;
        expr->origin_arena_name = NULL;
        return target;
    }

    switch (target->kind) {
        case SEMA_U8:
            ok = (!negated && v <= 255ULL);
            break;
        case SEMA_I32:
            ok = negated ? (v <= 2147483648ULL) : (v <= 2147483647ULL);
            break;
        case SEMA_I64:
            ok = negated ? (v <= 9223372036854775808ULL) : (v <= 9223372036854775807ULL);
            break;
        case SEMA_U32:
            ok = (!negated && v <= 4294967295ULL);
            break;
        case SEMA_U64:
            ok = !negated;
            break;
        default:
            ok = false;
            break;
    }

    if (!ok) {
        diag_error(ctx->diag, expr->span,
                   "integer literal %s%llu out of range for type '%s'",
                   negated ? "-" : "", (unsigned long long)v,
                   sema_type_name(target, tbuf, sizeof(tbuf)));
    }

    expr->sema_type = target;
    expr->origin_depth = 0u;
    expr->origin_arena_name = NULL;
    return target;
}

static bool int_fits_i32(const Expr *e) {
    if (e->kind == EXPR_INT_LIT) {
        return e->as.int_val <= 2147483647ULL;
    }
    if (e->kind == EXPR_UNARY && e->as.unary.op == UNOP_NEG &&
        e->as.unary.operand != NULL && e->as.unary.operand->kind == EXPR_INT_LIT) {
        return e->as.unary.operand->as.int_val <= 2147483648ULL;
    }
    return true;
}

static void get_value_base_origin(SemaCtx *ctx, const Expr *expr,
                                  uint32_t *out_depth, const char **out_arena_name) {
    if (expr == NULL) {
        *out_depth = ctx->scope_depth;
        *out_arena_name = NULL;
        return;
    }
    if (expr->kind == EXPR_IDENT && expr->sym_id != 0u) {
        const LocalSym *sym = lookup_local_by_id(ctx, expr->sym_id);
        if (sym != NULL) {
            uint32_t d = (sym->kind == SYM_ARENA) ? sym->arena_depth : sym->scope_depth;
            const char *aname = (sym->kind == SYM_ARENA) ? sym->name : sym->origin_arena_name;
            if (sym->origin_depth > d) {
                d = sym->origin_depth;
            }
            *out_depth = d;
            *out_arena_name = aname;
            return;
        }
    }
    if (expr->kind == EXPR_FIELD && expr->as.field.object != NULL) {
        const Expr *obj = expr->as.field.object;
        if (obj->sema_type != NULL && obj->sema_type->kind == SEMA_POINTER) {
            *out_depth = obj->origin_depth;
            *out_arena_name = obj->origin_arena_name;
            return;
        }
        get_value_base_origin(ctx, obj, out_depth, out_arena_name);
        return;
    }
    if (expr->kind == EXPR_INDEX && expr->as.index.object != NULL) {
        const Expr *obj = expr->as.index.object;
        if (obj->sema_type != NULL &&
            (obj->sema_type->kind == SEMA_SLICE || obj->sema_type->kind == SEMA_POINTER)) {
            *out_depth = obj->origin_depth;
            *out_arena_name = obj->origin_arena_name;
            return;
        }
        get_value_base_origin(ctx, obj, out_depth, out_arena_name);
        return;
    }
    if (expr->kind == EXPR_UNARY && expr->as.unary.op == UNOP_DEREF &&
        expr->as.unary.operand != NULL) {
        *out_depth = expr->as.unary.operand->origin_depth;
        *out_arena_name = expr->as.unary.operand->origin_arena_name;
        return;
    }
    /* Rvalue base (EXPR_CALL, EXPR_STRUCT_LIT, EXPR_ARRAY_LIT, etc.)
     * materializes a stack temporary in the current scope depth. */
    {
        uint32_t d = expr->origin_depth;
        if (ctx->scope_depth > d) {
            d = ctx->scope_depth;
        }
        *out_depth = d;
        *out_arena_name = expr->origin_arena_name;
    }
}

static bool check_addressable_lvalue(SemaCtx *ctx, const Expr *operand, Span err_span,
                                     uint32_t *out_depth, const char **out_arena_name) {
    if (operand == NULL) {
        return false;
    }
    switch (operand->kind) {
        case EXPR_IDENT: {
            const LocalSym *sym;
            if (operand->sym_id == 0u) {
                if (operand->sema_type != NULL) {
                    diag_error(ctx->diag, err_span,
                               "cannot take address of '%s'", operand->as.ident);
                }
                return false;
            }
            sym = lookup_local_by_id(ctx, operand->sym_id);
            if (sym == NULL) {
                return false;
            }
            if (sym->kind == SYM_ARENA) {
                *out_depth = sym->arena_depth;
                *out_arena_name = sym->name;
            } else {
                *out_depth = sym->scope_depth;
                *out_arena_name = NULL;
            }
            return true;
        }

        case EXPR_FIELD: {
            const Expr *obj = operand->as.field.object;
            if (operand->is_field_len) {
                diag_error(ctx->diag, err_span, "cannot take address of '.len'");
                return false;
            }
            if (obj == NULL || obj->sema_type == NULL) {
                return false;
            }
            if (obj->sema_type->kind == SEMA_POINTER) {
                *out_depth = obj->origin_depth;
                *out_arena_name = obj->origin_arena_name;
                return true;
            }
            if (obj->sema_type->kind == SEMA_STRUCT) {
                return check_addressable_lvalue(ctx, obj, err_span, out_depth, out_arena_name);
            }
            diag_error(ctx->diag, err_span, "cannot take address of rvalue expression");
            return false;
        }

        case EXPR_INDEX: {
            const Expr *obj = operand->as.index.object;
            if (obj == NULL || obj->sema_type == NULL) {
                return false;
            }
            if (obj->sema_type->kind == SEMA_STR) {
                diag_error(ctx->diag, err_span, "cannot take address of string byte");
                return false;
            }
            if (obj->sema_type->kind == SEMA_SLICE || obj->sema_type->kind == SEMA_POINTER) {
                *out_depth = obj->origin_depth;
                *out_arena_name = obj->origin_arena_name;
                return true;
            }
            if (obj->sema_type->kind == SEMA_ARRAY) {
                return check_addressable_lvalue(ctx, obj, err_span, out_depth, out_arena_name);
            }
            diag_error(ctx->diag, err_span, "cannot take address of rvalue expression");
            return false;
        }

        case EXPR_UNARY:
            if (operand->as.unary.op == UNOP_DEREF && operand->as.unary.operand != NULL) {
                const Expr *ptr = operand->as.unary.operand;
                if (ptr->sema_type == NULL) {
                    return false;
                }
                *out_depth = ptr->origin_depth;
                *out_arena_name = ptr->origin_arena_name;
                return true;
            }
            diag_error(ctx->diag, err_span, "cannot take address of rvalue expression");
            return false;

        default:
            diag_error(ctx->diag, err_span, "cannot take address of rvalue expression");
            return false;
    }
}

static SemaType *lookup_primitive_type_name(const SemaCtx *ctx, const char *name) {
    if (name == NULL) {
        return NULL;
    }
    if (strcmp(name, "bool") == 0)  return ctx->t_bool;
    if (strcmp(name, "u8") == 0)    return ctx->t_u8;
    if (strcmp(name, "i32") == 0)   return ctx->t_i32;
    if (strcmp(name, "i64") == 0)   return ctx->t_i64;
    if (strcmp(name, "u32") == 0)   return ctx->t_u32;
    if (strcmp(name, "u64") == 0)   return ctx->t_u64;
    if (strcmp(name, "f32") == 0)   return ctx->t_f32;
    if (strcmp(name, "f64") == 0)   return ctx->t_f64;
    if (strcmp(name, "str") == 0)   return ctx->t_str;
    if (strcmp(name, "Arena") == 0) return ctx->t_arena;
    return NULL;
}

static void check_builtin_call(SemaCtx *ctx, Expr *expr, SemaBuiltinKind bkind) {
    size_t argc = expr->as.call.arg_count;
    Expr **args = expr->as.call.args;
    SemaType *arena_ptr_t = make_ptr_type(ctx, ctx->t_arena);
    SemaType *u8_ptr_t = make_ptr_type(ctx, ctx->t_u8);
    SemaType *bool_ptr_t = make_ptr_type(ctx, ctx->t_bool);
    size_t expected_argc = 0u;
    const SemaType *expected_args[3];
    SemaType *ret_t = ctx->t_void;
    size_t i;
    char tbuf1[64];
    char tbuf2[64];

    expected_args[0] = NULL;
    expected_args[1] = NULL;
    expected_args[2] = NULL;

    if (bkind == BUILTIN_SIZE_OF) {
        if (argc != 1u) {
            diag_error(ctx->diag, expr->span,
                       "intrinsic 'size_of' expects 1 argument(s), found %llu",
                       (unsigned long long)argc);
        }
        if (argc >= 1u) {
            Expr *arg0 = args[0];
            if (arg0->kind == EXPR_IDENT) {
                const char *tname = arg0->as.ident;
                if (lookup_local_by_name(ctx, tname) != NULL) {
                    SemaType *at = check_expr(ctx, arg0, NULL);
                    if (at != NULL && at->kind == SEMA_VOID) {
                        diag_error(ctx->diag, arg0->span, "cannot take 'size_of' of 'void'");
                        arg0->sema_type = NULL;
                    }
                } else {
                    const Decl *gd = lookup_global(ctx, tname);
                    if (gd != NULL && (gd->kind == DECL_STRUCT || gd->kind == DECL_ENUM)) {
                        arg0->sema_type = gd->sema_type;
                        arg0->origin_depth = 0u;
                        arg0->origin_arena_name = NULL;
                    } else if (strcmp(tname, "void") == 0) {
                        diag_error(ctx->diag, arg0->span, "cannot take 'size_of' of 'void'");
                        arg0->sema_type = NULL;
                    } else {
                        SemaType *prim = lookup_primitive_type_name(ctx, tname);
                        if (prim != NULL) {
                            arg0->sema_type = prim;
                            arg0->origin_depth = 0u;
                            arg0->origin_arena_name = NULL;
                        } else {
                            (void)check_expr(ctx, arg0, NULL);
                        }
                    }
                }
            } else {
                SemaType *at = check_expr(ctx, arg0, NULL);
                if (at != NULL && at->kind == SEMA_VOID) {
                    diag_error(ctx->diag, arg0->span, "cannot take 'size_of' of 'void'");
                    arg0->sema_type = NULL;
                }
            }
            for (i = 1u; i < argc; i++) {
                (void)check_expr(ctx, args[i], NULL);
            }
        }
        expr->builtin_kind = BUILTIN_SIZE_OF;
        expr->as.call.callee->builtin_kind = BUILTIN_SIZE_OF;
        expr->as.call.callee->sym_id = 0u;
        expr->sema_type = ctx->t_i64;
        expr->origin_depth = 0u;
        expr->origin_arena_name = NULL;
        return;
    }

    switch (bkind) {
        case BUILTIN_ARENA_ALLOC:
            expected_argc = 2u;
            expected_args[0] = arena_ptr_t;
            expected_args[1] = ctx->t_i64;
            ret_t = u8_ptr_t;
            break;
        case BUILTIN_ARENA_USED:
            expected_argc = 1u;
            expected_args[0] = arena_ptr_t;
            ret_t = ctx->t_i64;
            break;
        case BUILTIN_ARENA_RESET:
            expected_argc = 1u;
            expected_args[0] = arena_ptr_t;
            ret_t = ctx->t_void;
            break;
        case BUILTIN_STR_LEN:
            expected_argc = 1u;
            expected_args[0] = ctx->t_str;
            ret_t = ctx->t_i32;
            break;
        case BUILTIN_STR_EQ:
            expected_argc = 2u;
            expected_args[0] = ctx->t_str;
            expected_args[1] = ctx->t_str;
            ret_t = ctx->t_bool;
            break;
        case BUILTIN_STR_CONTAINS:
            expected_argc = 2u;
            expected_args[0] = ctx->t_str;
            expected_args[1] = ctx->t_str;
            ret_t = ctx->t_bool;
            break;
        case BUILTIN_STR_CSTR:
            expected_argc = 2u;
            expected_args[0] = arena_ptr_t;
            expected_args[1] = ctx->t_str;
            ret_t = u8_ptr_t;
            break;
        case BUILTIN_PRINT_STR:
        case BUILTIN_PRINTLN_STR:
        case BUILTIN_EPRINT_STR:
        case BUILTIN_EPRINTLN_STR:
            expected_argc = 1u;
            expected_args[0] = ctx->t_str;
            ret_t = ctx->t_void;
            break;
        case BUILTIN_PRINT_I32:
        case BUILTIN_EXIT_CODE:
            expected_argc = 1u;
            expected_args[0] = ctx->t_i32;
            ret_t = ctx->t_void;
            break;
        case BUILTIN_PRINT_I64:
            expected_argc = 1u;
            expected_args[0] = ctx->t_i64;
            ret_t = ctx->t_void;
            break;
        case BUILTIN_PRINT_U32:
            expected_argc = 1u;
            expected_args[0] = ctx->t_u32;
            ret_t = ctx->t_void;
            break;
        case BUILTIN_PRINT_U64:
            expected_argc = 1u;
            expected_args[0] = ctx->t_u64;
            ret_t = ctx->t_void;
            break;
        case BUILTIN_PRINT_F64:
            expected_argc = 1u;
            expected_args[0] = ctx->t_f64;
            ret_t = ctx->t_void;
            break;
        case BUILTIN_PRINT_BOOL:
            expected_argc = 1u;
            expected_args[0] = ctx->t_bool;
            ret_t = ctx->t_void;
            break;
        case BUILTIN_STR_FROM_PARTS:
            expected_argc = 2u;
            expected_args[0] = u8_ptr_t;
            expected_args[1] = ctx->t_i32;
            ret_t = ctx->t_str;
            break;
        case BUILTIN_MEM_COPY:
            expected_argc = 3u;
            expected_args[0] = u8_ptr_t;
            expected_args[1] = u8_ptr_t;
            expected_args[2] = ctx->t_i64;
            ret_t = ctx->t_void;
            break;
        case BUILTIN_ASSERT:
            expected_argc = 2u;
            expected_args[0] = ctx->t_bool;
            expected_args[1] = ctx->t_str;
            ret_t = ctx->t_void;
            break;
        case BUILTIN_ASSERT_EQ_I32:
            expected_argc = 3u;
            expected_args[0] = ctx->t_i32;
            expected_args[1] = ctx->t_i32;
            expected_args[2] = ctx->t_str;
            ret_t = ctx->t_void;
            break;
        case BUILTIN_ASSERT_EQ_I64:
            expected_argc = 3u;
            expected_args[0] = ctx->t_i64;
            expected_args[1] = ctx->t_i64;
            expected_args[2] = ctx->t_str;
            ret_t = ctx->t_void;
            break;
        case BUILTIN_ASSERT_EQ_U32:
            expected_argc = 3u;
            expected_args[0] = ctx->t_u32;
            expected_args[1] = ctx->t_u32;
            expected_args[2] = ctx->t_str;
            ret_t = ctx->t_void;
            break;
        case BUILTIN_ASSERT_EQ_U64:
            expected_argc = 3u;
            expected_args[0] = ctx->t_u64;
            expected_args[1] = ctx->t_u64;
            expected_args[2] = ctx->t_str;
            ret_t = ctx->t_void;
            break;
        case BUILTIN_ASSERT_EQ_BOOL:
            expected_argc = 3u;
            expected_args[0] = ctx->t_bool;
            expected_args[1] = ctx->t_bool;
            expected_args[2] = ctx->t_str;
            ret_t = ctx->t_void;
            break;
        case BUILTIN_ASSERT_EQ_STR:
            expected_argc = 3u;
            expected_args[0] = ctx->t_str;
            expected_args[1] = ctx->t_str;
            expected_args[2] = ctx->t_str;
            ret_t = ctx->t_void;
            break;
        case BUILTIN_IO_READ_FILE_RAW:
            expected_argc = 3u;
            expected_args[0] = arena_ptr_t;
            expected_args[1] = ctx->t_str;
            expected_args[2] = bool_ptr_t;
            ret_t = ctx->t_str;
            break;
        case BUILTIN_IO_WRITE_FILE_RAW:
            expected_argc = 2u;
            expected_args[0] = ctx->t_str;
            expected_args[1] = ctx->t_str;
            ret_t = ctx->t_bool;
            break;
        case BUILTIN_IO_FILE_EXISTS_RAW:
        case BUILTIN_IO_REMOVE_FILE_RAW:
            expected_argc = 1u;
            expected_args[0] = ctx->t_str;
            ret_t = ctx->t_bool;
            break;
        default:
            break;
    }

    if (argc != expected_argc) {
        diag_error(ctx->diag, expr->span,
                   "intrinsic '%s' expects %llu argument(s), found %llu",
                   expr->as.call.callee->as.ident,
                   (unsigned long long)expected_argc,
                   (unsigned long long)argc);
    }

    for (i = 0u; i < argc; i++) {
        const SemaType *exp = (i < expected_argc) ? expected_args[i] : NULL;
        SemaType *at = check_expr(ctx, args[i], exp);
        if (i < expected_argc && at != NULL && exp != NULL && !sema_type_eq(at, exp)) {
            diag_error(ctx->diag, args[i]->span,
                       "argument %llu to '%s' has type '%s', expected '%s'",
                       (unsigned long long)(i + 1u),
                       expr->as.call.callee->as.ident,
                       sema_type_name(at, tbuf1, sizeof(tbuf1)),
                       sema_type_name(exp, tbuf2, sizeof(tbuf2)));
        }
    }

    expr->builtin_kind = bkind;
    expr->as.call.callee->builtin_kind = bkind;
    expr->as.call.callee->sym_id = 0u;
    expr->sema_type = ret_t;

    if ((bkind == BUILTIN_ARENA_ALLOC || bkind == BUILTIN_STR_CSTR ||
         bkind == BUILTIN_STR_FROM_PARTS || bkind == BUILTIN_IO_READ_FILE_RAW) &&
        argc >= 1u) {
        const uint32_t *aids = NULL;
        size_t acnt = 0u;
        expr->origin_depth = args[0]->origin_depth;
        expr->origin_arena_name = args[0]->origin_arena_name;
        expr_get_aliases(ctx, args[0], &aids, &acnt);
        expr_add_aliases(ctx, expr, aids, acnt);
    } else {
        expr->origin_depth = 0u;
        expr->origin_arena_name = NULL;
    }
}

static SemaType *check_call_expr(SemaCtx *ctx, Expr *expr) {
    Expr *callee = expr->as.call.callee;
    size_t i;
    char tbuf1[64];
    char tbuf2[64];

    if (callee == NULL || callee->kind != EXPR_IDENT) {
        diag_error(ctx->diag, (callee != NULL) ? callee->span : expr->span,
                   "cannot call non-function expression");
        if (callee != NULL) {
            (void)check_expr(ctx, callee, NULL);
        }
        for (i = 0u; i < expr->as.call.arg_count; i++) {
            (void)check_expr(ctx, expr->as.call.args[i], NULL);
        }
        expr->sema_type = NULL;
        return NULL;
    }

    {
        const char *name = callee->as.ident;
        const LocalSym *shadow = lookup_local_by_name(ctx, name);
        SemaBuiltinKind bkind;
        const Decl *fn_d;

        if (shadow != NULL) {
            diag_error(ctx->diag, callee->span, "'%s' is not a function", name);
            for (i = 0u; i < expr->as.call.arg_count; i++) {
                (void)check_expr(ctx, expr->as.call.args[i], NULL);
            }
            expr->sema_type = NULL;
            return NULL;
        }

        bkind = lookup_builtin(name);
        if (bkind != BUILTIN_NONE) {
            check_builtin_call(ctx, expr, bkind);
            return expr->sema_type;
        }

        fn_d = lookup_global(ctx, name);
        if (fn_d == NULL) {
            diag_error(ctx->diag, callee->span, "unknown function '%s'", name);
            for (i = 0u; i < expr->as.call.arg_count; i++) {
                (void)check_expr(ctx, expr->as.call.args[i], NULL);
            }
            expr->sema_type = NULL;
            return NULL;
        }
        if (fn_d->kind != DECL_FN && fn_d->kind != DECL_EXTERN_FN) {
            diag_error(ctx->diag, callee->span, "'%s' is a type, not a function", name);
            for (i = 0u; i < expr->as.call.arg_count; i++) {
                (void)check_expr(ctx, expr->as.call.args[i], NULL);
            }
            expr->sema_type = NULL;
            return NULL;
        }

        expr->resolved_fn = fn_d;
        callee->resolved_fn = fn_d;
        callee->sym_id = 0u;

        {
            size_t pcount = fn_d->as.fn_decl.param_count;
            size_t acount = expr->as.call.arg_count;
            uint32_t max_depth = 0u;
            const char *max_arena = NULL;

            if (acount != pcount) {
                diag_error(ctx->diag, expr->span,
                           "function '%s' expects %llu argument(s), found %llu",
                           name, (unsigned long long)pcount, (unsigned long long)acount);
            }

            for (i = 0u; i < acount; i++) {
                Expr *arg = expr->as.call.args[i];
                const SemaType *pt = (i < pcount) ? fn_d->as.fn_decl.params[i].sema_type : NULL;
                SemaType *at = check_expr(ctx, arg, pt);

                if (i < pcount && pt != NULL && at != NULL && !sema_type_eq(at, pt)) {
                    diag_error(ctx->diag, arg->span,
                               "argument %llu to '%s' has type '%s', expected '%s'",
                               (unsigned long long)(i + 1u), name,
                               sema_type_name(at, tbuf1, sizeof(tbuf1)),
                               sema_type_name(pt, tbuf2, sizeof(tbuf2)));
                }

                if (at != NULL && type_can_carry_ref(at)) {
                    if (arg->origin_depth > max_depth) {
                        max_depth = arg->origin_depth;
                        max_arena = arg->origin_arena_name;
                    } else if (arg->origin_depth == max_depth && max_depth > 0u &&
                               max_arena == NULL && arg->origin_arena_name != NULL) {
                        max_arena = arg->origin_arena_name;
                    }
                }
            }

            if (fn_d->kind == DECL_FN) {
                const FnWriteSummary *summary = find_fn_summary(ctx, fn_d);
                if (summary != NULL) {
                    size_t lim = (acount < summary->param_count) ? acount : summary->param_count;
                    for (i = 0u; i < lim; i++) {
                        Expr *dst_arg;
                        uint32_t dst_depth;
                        uint32_t max_src_depth = 0u;
                        const char *max_src_arena = NULL;
                        size_t j;

                        if (!summary->may_write_param[i]) {
                            continue;
                        }
                        dst_arg = expr->as.call.args[i];
                        dst_depth = expr_min_dest_depth(ctx, dst_arg);

                        for (j = 0u; j < acount; j++) {
                            Expr *src_arg = expr->as.call.args[j];
                            uint32_t src_depth;
                            const char *src_arena;
                            if (src_arg->sema_type == NULL ||
                                !type_can_carry_ref(src_arg->sema_type)) {
                                continue;
                            }
                            src_depth = src_arg->origin_depth;
                            src_arena = src_arg->origin_arena_name;
                            if (j == i &&
                                !(i < summary->param_count && summary->may_write_param_direct[i])) {
                                if (src_arg->kind == EXPR_UNARY &&
                                    src_arg->as.unary.op == UNOP_ADDR &&
                                    src_arg->as.unary.operand != NULL) {
                                    src_depth = src_arg->as.unary.operand->origin_depth;
                                    src_arena = src_arg->as.unary.operand->origin_arena_name;
                                } else if (src_arg->sema_type->kind == SEMA_POINTER) {
                                    const uint32_t *sids = NULL;
                                    size_t scnt = 0u;
                                    size_t si;
                                    src_depth = 0u;
                                    src_arena = NULL;
                                    expr_get_aliases(ctx, src_arg, &sids, &scnt);
                                    for (si = 0u; si < scnt; si++) {
                                        const LocalSym *ssym = lookup_local_by_id(ctx, sids[si]);
                                        if (ssym != NULL) {
                                            uint32_t sd = (ssym->kind == SYM_ARENA)
                                                ? ssym->arena_depth : ssym->origin_depth;
                                            const char *sa = (ssym->kind == SYM_ARENA)
                                                ? ssym->name : ssym->origin_arena_name;
                                            if (sd > src_depth) {
                                                src_depth = sd;
                                                src_arena = sa;
                                            } else if (sd == src_depth && src_depth > 0u &&
                                                       src_arena == NULL && sa != NULL) {
                                                src_arena = sa;
                                            }
                                        }
                                    }
                                }
                            }
                            if (src_depth > max_src_depth) {
                                max_src_depth = src_depth;
                                max_src_arena = src_arena;
                            } else if (src_depth == max_src_depth &&
                                       max_src_depth > 0u &&
                                       max_src_arena == NULL &&
                                       src_arena != NULL) {
                                max_src_arena = src_arena;
                            }
                        }

                        if (max_src_depth > dst_depth) {
                            if (max_src_arena != NULL) {
                                diag_error(ctx->diag, dst_arg->span,
                                           "pointer/slice referencing arena '%s' cannot escape into outer scope",
                                           max_src_arena);
                            } else {
                                diag_error(ctx->diag, dst_arg->span,
                                           "pointer/slice referencing local variable cannot escape into outer scope");
                            }
                        } else if (max_src_depth > 0u) {
                            const uint32_t *dst_ids = NULL;
                            size_t dst_cnt = 0u;
                            expr_get_aliases(ctx, dst_arg, &dst_ids, &dst_cnt);
                            propagate_origin_to_aliases(ctx, dst_ids, dst_cnt,
                                                        max_src_depth, max_src_arena);
                            for (j = 0u; j < acount; j++) {
                                if (j != i && expr->as.call.args[j]->sema_type != NULL &&
                                    type_can_carry_ref(expr->as.call.args[j]->sema_type)) {
                                    const uint32_t *src_ids = NULL;
                                    size_t src_cnt = 0u;
                                    expr_get_aliases(ctx, expr->as.call.args[j], &src_ids, &src_cnt);
                                    propagate_aliases_to_aliases(ctx, dst_ids, dst_cnt,
                                                                 src_ids, src_cnt);
                                }
                            }
                        }
                    }
                }
            }

            expr->sema_type = fn_d->sema_type;
            if (type_can_carry_ref(fn_d->sema_type)) {
                expr->origin_depth = max_depth;
                expr->origin_arena_name = max_arena;
                for (i = 0u; i < acount; i++) {
                    Expr *arg = expr->as.call.args[i];
                    if (arg->sema_type != NULL && type_can_carry_ref(arg->sema_type)) {
                        const uint32_t *aids = NULL;
                        size_t acnt = 0u;
                        expr_get_aliases(ctx, arg, &aids, &acnt);
                        expr_add_aliases(ctx, expr, aids, acnt);
                    }
                }
            } else {
                expr->origin_depth = 0u;
                expr->origin_arena_name = NULL;
            }
            return expr->sema_type;
        }
    }
}

static SemaType *check_expr(SemaCtx *ctx, Expr *expr, const SemaType *expected) {
    char tbuf1[64];
    char tbuf2[64];

    if (expr == NULL) {
        return NULL;
    }

    switch (expr->kind) {
        case EXPR_INT_LIT:
            return check_int_literal(ctx, expr, expected, false);

        case EXPR_FLOAT_LIT: {
            SemaType *target = (expected != NULL && is_float_type(expected))
                ? (SemaType *)(uintptr_t)expected
                : ctx->t_f64;
            expr->sema_type = target;
            expr->origin_depth = 0u;
            expr->origin_arena_name = NULL;
            return target;
        }

        case EXPR_BOOL_LIT:
            expr->sema_type = ctx->t_bool;
            expr->origin_depth = 0u;
            expr->origin_arena_name = NULL;
            return ctx->t_bool;

        case EXPR_CHAR_LIT:
            expr->sema_type = ctx->t_u8;
            expr->origin_depth = 0u;
            expr->origin_arena_name = NULL;
            return ctx->t_u8;

        case EXPR_STR_LIT:
            expr->sema_type = ctx->t_str;
            expr->origin_depth = 0u;
            expr->origin_arena_name = NULL;
            return ctx->t_str;

        case EXPR_NULL_LIT:
            if (expected != NULL && expected->kind == SEMA_POINTER) {
                expr->sema_type = (SemaType *)(uintptr_t)expected;
                expr->origin_depth = 0u;
                expr->origin_arena_name = NULL;
                return expr->sema_type;
            }
            diag_error(ctx->diag, expr->span, "cannot infer pointer type for 'null'");
            expr->sema_type = NULL;
            return NULL;

        case EXPR_IDENT: {
            const char *name = expr->as.ident;
            const LocalSym *sym = lookup_local_by_name(ctx, name);

            if (sym != NULL) {
                expr->sym_id = sym->sym_id;
                expr->sema_type = sym->type;
                if (type_can_carry_ref(sym->type)) {
                    if (sym->kind == SYM_ARENA) {
                        expr->origin_depth = sym->arena_depth;
                        expr->origin_arena_name = sym->name;
                    } else {
                        expr->origin_depth = sym->origin_depth;
                        expr->origin_arena_name = sym->origin_arena_name;
                    }
                } else {
                    expr->origin_depth = 0u;
                    expr->origin_arena_name = NULL;
                }
                if (sym->alias_count > 0u) {
                    expr_add_aliases(ctx, expr, sym->alias_ids, sym->alias_count);
                }
                return expr->sema_type;
            }

            if (lookup_builtin(name) != BUILTIN_NONE) {
                diag_error(ctx->diag, expr->span,
                           "built-in intrinsic '%s' must be called", name);
                expr->sema_type = NULL;
                return NULL;
            }

            {
                const Decl *gd = lookup_global(ctx, name);
                if (gd != NULL) {
                    if (gd->kind == DECL_FN || gd->kind == DECL_EXTERN_FN) {
                        diag_error(ctx->diag, expr->span,
                                   "function '%s' cannot be used as a value without calling it",
                                   name);
                    } else {
                        diag_error(ctx->diag, expr->span,
                                   "type '%s' cannot be used as a value", name);
                    }
                    expr->sema_type = NULL;
                    return NULL;
                }
            }

            diag_error(ctx->diag, expr->span, "unknown identifier '%s'", name);
            expr->sema_type = NULL;
            return NULL;
        }

        case EXPR_ENUM_VARIANT: {
            const char *ename = expr->as.enum_variant.enum_name;
            const char *vname = expr->as.enum_variant.variant_name;
            const Decl *d = lookup_global(ctx, ename);
            size_t i;
            bool found = false;

            if (d == NULL || d->kind != DECL_ENUM) {
                diag_error(ctx->diag, expr->span, "unknown enum '%s'", ename);
                expr->sema_type = NULL;
                return NULL;
            }
            for (i = 0u; i < d->as.enum_decl.variant_count; i++) {
                if (strcmp(d->as.enum_decl.variants[i], vname) == 0) {
                    found = true;
                    break;
                }
            }
            if (!found) {
                diag_error(ctx->diag, expr->span,
                           "enum '%s' has no variant '%s'", ename, vname);
                expr->sema_type = NULL;
                return NULL;
            }
            expr->sema_type = d->sema_type;
            expr->origin_depth = 0u;
            expr->origin_arena_name = NULL;
            return expr->sema_type;
        }

        case EXPR_STRUCT_LIT: {
            const char *sname = expr->as.struct_lit.type_name;
            const Decl *d = lookup_global(ctx, sname);
            size_t i;
            size_t fcount;
            bool *seen;
            uint32_t max_depth = 0u;
            const char *max_arena = NULL;

            if (d == NULL || d->kind != DECL_STRUCT) {
                diag_error(ctx->diag, expr->span, "unknown struct '%s'", sname);
                for (i = 0u; i < expr->as.struct_lit.field_count; i++) {
                    (void)check_expr(ctx, expr->as.struct_lit.fields[i].value, NULL);
                }
                expr->sema_type = NULL;
                return NULL;
            }

            fcount = d->as.struct_decl.field_count;
            seen = (fcount > 0u) ? (bool *)calloc(fcount, sizeof(bool)) : NULL;
            if (fcount > 0u && seen == NULL) {
                fprintf(stderr, "error: out of memory in semantic analyzer\n");
                exit(1);
            }

            for (i = 0u; i < expr->as.struct_lit.field_count; i++) {
                StructFieldInit *fi = &expr->as.struct_lit.fields[i];
                size_t j;
                size_t match_idx = SIZE_MAX;
                const SemaType *ft = NULL;
                SemaType *vt;

                for (j = 0u; j < fcount; j++) {
                    if (strcmp(d->as.struct_decl.fields[j].name, fi->name) == 0) {
                        match_idx = j;
                        ft = d->as.struct_decl.fields[j].sema_type;
                        break;
                    }
                }

                vt = check_expr(ctx, fi->value, ft);
                if (match_idx == SIZE_MAX) {
                    diag_error(ctx->diag, fi->span,
                               "struct '%s' has no field '%s'", sname, fi->name);
                    continue;
                }
                if (seen[match_idx]) {
                    diag_error(ctx->diag, fi->span,
                               "duplicate initializer for field '%s' in struct '%s'",
                               fi->name, sname);
                } else {
                    seen[match_idx] = true;
                }

                if (ft != NULL && vt != NULL && !sema_type_eq(vt, ft)) {
                    diag_error(ctx->diag, fi->value->span,
                               "field '%s' in struct '%s' has type '%s', expected '%s'",
                               fi->name, sname,
                               sema_type_name(vt, tbuf1, sizeof(tbuf1)),
                               sema_type_name(ft, tbuf2, sizeof(tbuf2)));
                }

                if (vt != NULL && type_can_carry_ref(vt)) {
                    if (fi->value->origin_depth > max_depth) {
                        max_depth = fi->value->origin_depth;
                        max_arena = fi->value->origin_arena_name;
                    } else if (fi->value->origin_depth == max_depth && max_depth > 0u &&
                               max_arena == NULL && fi->value->origin_arena_name != NULL) {
                        max_arena = fi->value->origin_arena_name;
                    }
                }
            }

            for (i = 0u; i < fcount; i++) {
                if (!seen[i]) {
                    diag_error(ctx->diag, expr->span,
                               "missing field '%s' in initializer for struct '%s'",
                               d->as.struct_decl.fields[i].name, sname);
                }
            }
            free(seen);

            expr->sema_type = d->sema_type;
            if (type_can_carry_ref(d->sema_type)) {
                expr->origin_depth = max_depth;
                expr->origin_arena_name = max_arena;
                for (i = 0u; i < expr->as.struct_lit.field_count; i++) {
                    Expr *fv = expr->as.struct_lit.fields[i].value;
                    if (fv != NULL && fv->sema_type != NULL && type_can_carry_ref(fv->sema_type)) {
                        const uint32_t *fids = NULL;
                        size_t fcnt = 0u;
                        expr_get_aliases(ctx, fv, &fids, &fcnt);
                        expr_add_aliases(ctx, expr, fids, fcnt);
                    }
                }
            } else {
                expr->origin_depth = 0u;
                expr->origin_arena_name = NULL;
            }
            return expr->sema_type;
        }

        case EXPR_ARRAY_LIT: {
            size_t n = expr->as.array_lit.element_count;
            Expr **elems = expr->as.array_lit.elements;
            SemaType *elem_t = NULL;
            SemaType *res_t = NULL;
            size_t i;
            uint32_t max_depth = 0u;
            const char *max_arena = NULL;

            if (n == 0u) {
                diag_error(ctx->diag, expr->span, "array literal cannot be empty");
                expr->sema_type = NULL;
                return NULL;
            }

            if (expected != NULL && expected->kind == SEMA_ARRAY) {
                elem_t = expected->as.array.elem;
                if ((uint64_t)n != expected->as.array.length) {
                    diag_error(ctx->diag, expr->span,
                               "array literal has %llu element(s), expected %llu",
                               (unsigned long long)n,
                               (unsigned long long)expected->as.array.length);
                }
                for (i = 0u; i < n; i++) {
                    SemaType *et = check_expr(ctx, elems[i], elem_t);
                    if (elem_t != NULL && et != NULL && !sema_type_eq(et, elem_t)) {
                        diag_error(ctx->diag, elems[i]->span,
                                   "array element %llu has type '%s', expected '%s'",
                                   (unsigned long long)i,
                                   sema_type_name(et, tbuf1, sizeof(tbuf1)),
                                   sema_type_name(elem_t, tbuf2, sizeof(tbuf2)));
                    }
                    if (et != NULL && type_can_carry_ref(et)) {
                        if (elems[i]->origin_depth > max_depth) {
                            max_depth = elems[i]->origin_depth;
                            max_arena = elems[i]->origin_arena_name;
                        } else if (elems[i]->origin_depth == max_depth && max_depth > 0u &&
                                   max_arena == NULL && elems[i]->origin_arena_name != NULL) {
                            max_arena = elems[i]->origin_arena_name;
                        }
                    }
                }
                res_t = (elem_t != NULL) ? make_array_type(ctx, elem_t, (uint64_t)n) : NULL;
            } else {
                elem_t = check_expr(ctx, elems[0], NULL);
                if (elem_t != NULL) {
                    if (elem_t->kind == SEMA_VOID || elem_t->kind == SEMA_ARENA) {
                        diag_error(ctx->diag, elems[0]->span,
                                   "array element cannot have type '%s'",
                                   sema_type_name(elem_t, tbuf1, sizeof(tbuf1)));
                        elem_t = NULL;
                    } else if (type_can_carry_ref(elem_t)) {
                        max_depth = elems[0]->origin_depth;
                        max_arena = elems[0]->origin_arena_name;
                    }
                }
                for (i = 1u; i < n; i++) {
                    SemaType *et = check_expr(ctx, elems[i], elem_t);
                    if (elem_t != NULL && et != NULL && !sema_type_eq(et, elem_t)) {
                        diag_error(ctx->diag, elems[i]->span,
                                   "array element %llu has type '%s', expected '%s'",
                                   (unsigned long long)i,
                                   sema_type_name(et, tbuf1, sizeof(tbuf1)),
                                   sema_type_name(elem_t, tbuf2, sizeof(tbuf2)));
                    }
                    if (et != NULL && type_can_carry_ref(et)) {
                        if (elems[i]->origin_depth > max_depth) {
                            max_depth = elems[i]->origin_depth;
                            max_arena = elems[i]->origin_arena_name;
                        } else if (elems[i]->origin_depth == max_depth && max_depth > 0u &&
                                   max_arena == NULL && elems[i]->origin_arena_name != NULL) {
                            max_arena = elems[i]->origin_arena_name;
                        }
                    }
                }
                res_t = (elem_t != NULL) ? make_array_type(ctx, elem_t, (uint64_t)n) : NULL;
            }

            expr->sema_type = res_t;
            if (type_can_carry_ref(res_t)) {
                expr->origin_depth = max_depth;
                expr->origin_arena_name = max_arena;
            } else {
                expr->origin_depth = 0u;
                expr->origin_arena_name = NULL;
            }
            if (elem_t != NULL && type_can_carry_ref(elem_t)) {
                for (i = 0u; i < n; i++) {
                    const uint32_t *eids = NULL;
                    size_t ecnt = 0u;
                    expr_get_aliases(ctx, elems[i], &eids, &ecnt);
                    expr_add_aliases(ctx, expr, eids, ecnt);
                }
            }
            return res_t;
        }

        case EXPR_UNARY: {
            UnaryOp op = expr->as.unary.op;
            Expr *operand = expr->as.unary.operand;

            if (op == UNOP_NEG) {
                if (operand != NULL && operand->kind == EXPR_INT_LIT) {
                    SemaType *lit_t = check_int_literal(ctx, operand, expected, true);
                    if (!is_signed_int(lit_t)) {
                        diag_error(ctx->diag, expr->span,
                                   "unary '-' cannot be applied to type '%s'",
                                   sema_type_name(lit_t, tbuf1, sizeof(tbuf1)));
                        expr->sema_type = NULL;
                        return NULL;
                    }
                    expr->sema_type = lit_t;
                    expr->origin_depth = 0u;
                    expr->origin_arena_name = NULL;
                    return lit_t;
                } else {
                    const SemaType *op_exp = (expected != NULL &&
                        (is_signed_int(expected) || is_float_type(expected))) ? expected : NULL;
                    SemaType *ot = check_expr(ctx, operand, op_exp);
                    if (ot == NULL) {
                        expr->sema_type = NULL;
                        return NULL;
                    }
                    if (!is_signed_int(ot) && !is_float_type(ot)) {
                        diag_error(ctx->diag, expr->span,
                                   "unary '-' cannot be applied to type '%s'",
                                   sema_type_name(ot, tbuf1, sizeof(tbuf1)));
                        expr->sema_type = NULL;
                        return NULL;
                    }
                    expr->sema_type = ot;
                    expr->origin_depth = 0u;
                    expr->origin_arena_name = NULL;
                    return ot;
                }
            } else if (op == UNOP_NOT) {
                SemaType *ot = check_expr(ctx, operand, ctx->t_bool);
                if (ot == NULL) {
                    expr->sema_type = NULL;
                    return NULL;
                }
                if (ot->kind != SEMA_BOOL) {
                    diag_error(ctx->diag, expr->span,
                               "unary '!' cannot be applied to type '%s'",
                               sema_type_name(ot, tbuf1, sizeof(tbuf1)));
                    expr->sema_type = NULL;
                    return NULL;
                }
                expr->sema_type = ctx->t_bool;
                expr->origin_depth = 0u;
                expr->origin_arena_name = NULL;
                return ctx->t_bool;
            } else if (op == UNOP_BITNOT) {
                const SemaType *op_exp = (expected != NULL && is_int_type(expected)) ? expected : NULL;
                SemaType *ot = check_expr(ctx, operand, op_exp);
                if (ot == NULL) {
                    expr->sema_type = NULL;
                    return NULL;
                }
                if (!is_int_type(ot)) {
                    diag_error(ctx->diag, expr->span,
                               "unary '~' cannot be applied to type '%s'",
                               sema_type_name(ot, tbuf1, sizeof(tbuf1)));
                    expr->sema_type = NULL;
                    return NULL;
                }
                expr->sema_type = ot;
                expr->origin_depth = 0u;
                expr->origin_arena_name = NULL;
                return ot;
            } else if (op == UNOP_ADDR) {
                const SemaType *op_exp = (expected != NULL && expected->kind == SEMA_POINTER)
                    ? expected->as.inner : NULL;
                SemaType *ot = check_expr(ctx, operand, op_exp);
                uint32_t addr_depth = 0u;
                const char *addr_arena = NULL;

                if (ot == NULL) {
                    /* Even if operand failed (e.g. &fn_name), avoid duplicate noise if already errored */
                    expr->sema_type = NULL;
                    return NULL;
                }
                if (!check_addressable_lvalue(ctx, operand, expr->span, &addr_depth, &addr_arena)) {
                    expr->sema_type = NULL;
                    return NULL;
                }
                expr->sema_type = make_ptr_type(ctx, ot);
                expr->origin_depth = addr_depth;
                expr->origin_arena_name = addr_arena;
                {
                    SemaVec ids_vec;
                    svec_init(&ids_vec, sizeof(uint32_t));
                    collect_lvalue_target_aliases(ctx, operand, &ids_vec);
                    if (ids_vec.count > 0u) {
                        expr_add_aliases(ctx, expr, (const uint32_t *)ids_vec.data, ids_vec.count);
                    }
                    svec_free(&ids_vec);
                }
                return expr->sema_type;
            } else { /* UNOP_DEREF */
                SemaType *ot = check_expr(ctx, operand, NULL);
                SemaType *res_t;
                if (ot == NULL) {
                    expr->sema_type = NULL;
                    return NULL;
                }
                if (ot->kind != SEMA_POINTER) {
                    diag_error(ctx->diag, expr->span,
                               "cannot dereference non-pointer type '%s'",
                               sema_type_name(ot, tbuf1, sizeof(tbuf1)));
                    expr->sema_type = NULL;
                    return NULL;
                }
                if (ot->as.inner->kind == SEMA_VOID) {
                    diag_error(ctx->diag, expr->span, "cannot dereference '*void'");
                    expr->sema_type = NULL;
                    return NULL;
                }
                res_t = ot->as.inner;
                expr->sema_type = res_t;
                if (type_can_carry_ref(res_t)) {
                    expr->origin_depth = operand->origin_depth;
                    expr->origin_arena_name = operand->origin_arena_name;
                } else {
                    expr->origin_depth = 0u;
                    expr->origin_arena_name = NULL;
                }
                if (type_can_carry_ref(res_t)) {
                    const uint32_t *pids = NULL;
                    size_t pcnt = 0u;
                    size_t pi;
                    expr_get_aliases(ctx, operand, &pids, &pcnt);
                    for (pi = 0u; pi < pcnt; pi++) {
                        const LocalSym *psym = lookup_local_by_id(ctx, pids[pi]);
                        if (psym != NULL) {
                            if (psym->alias_count > 0u) {
                                expr_add_aliases(ctx, expr, psym->alias_ids, psym->alias_count);
                            }
                            if (psym->kind == SYM_ARENA || psym->kind == SYM_PARAM ||
                                psym->alias_count == 0u) {
                                expr_add_alias_id(ctx, expr, pids[pi]);
                            }
                        }
                    }
                }
                return res_t;
            }
        }

        case EXPR_BINARY: {
            BinaryOp op = expr->as.binary.op;
            Expr *left = expr->as.binary.left;
            Expr *right = expr->as.binary.right;
            SemaType *lt;
            SemaType *rt;
            bool is_cmp = (op == BINOP_LT || op == BINOP_LE || op == BINOP_GT ||
                           op == BINOP_GE || op == BINOP_EQ || op == BINOP_NEQ);

            if (op == BINOP_AND || op == BINOP_OR) {
                lt = check_expr(ctx, left, ctx->t_bool);
                rt = check_expr(ctx, right, ctx->t_bool);
                if (lt != NULL && lt->kind != SEMA_BOOL) {
                    diag_error(ctx->diag, left->span,
                               "logical operator requires 'bool' operand, found '%s'",
                               sema_type_name(lt, tbuf1, sizeof(tbuf1)));
                }
                if (rt != NULL && rt->kind != SEMA_BOOL) {
                    diag_error(ctx->diag, right->span,
                               "logical operator requires 'bool' operand, found '%s'",
                               sema_type_name(rt, tbuf1, sizeof(tbuf1)));
                }
                expr->sema_type = ctx->t_bool;
                expr->origin_depth = 0u;
                expr->origin_arena_name = NULL;
                return ctx->t_bool;
            }

            if (left != NULL && right != NULL &&
                left->kind == EXPR_NULL_LIT && right->kind == EXPR_NULL_LIT) {
                if (op == BINOP_EQ || op == BINOP_NEQ) {
                    diag_error(ctx->diag, expr->span, "cannot infer pointer type for 'null'");
                } else {
                    diag_error(ctx->diag, expr->span, "invalid binary operation on 'null'");
                }
                expr->sema_type = NULL;
                return NULL;
            }

            if (is_unsuffixed_lit(left) && !is_unsuffixed_lit(right)) {
                const SemaType *rhs_exp = is_cmp ? NULL : expected;
                rt = check_expr(ctx, right, rhs_exp);
                lt = check_expr(ctx, left, rt);
            } else {
                const SemaType *lhs_exp = is_cmp ? NULL : expected;
                lt = check_expr(ctx, left, lhs_exp);
                rt = check_expr(ctx, right, lt);
            }

            if (lt == NULL || rt == NULL) {
                expr->sema_type = NULL;
                return NULL;
            }

            if (!sema_type_eq(lt, rt)) {
                diag_error(ctx->diag, expr->span,
                           "binary operator type mismatch: '%s' and '%s'",
                           sema_type_name(lt, tbuf1, sizeof(tbuf1)),
                           sema_type_name(rt, tbuf2, sizeof(tbuf2)));
                expr->sema_type = NULL;
                return NULL;
            }

            switch (op) {
                case BINOP_ADD:
                case BINOP_SUB:
                case BINOP_MUL:
                case BINOP_DIV:
                    if (!is_numeric_type(lt)) {
                        diag_error(ctx->diag, expr->span,
                                   "arithmetic operator cannot be applied to type '%s'",
                                   sema_type_name(lt, tbuf1, sizeof(tbuf1)));
                        expr->sema_type = NULL;
                        return NULL;
                    }
                    expr->sema_type = lt;
                    break;

                case BINOP_MOD:
                case BINOP_SHL:
                case BINOP_SHR:
                case BINOP_BITAND:
                case BINOP_BITXOR:
                case BINOP_BITOR:
                    if (!is_int_type(lt)) {
                        diag_error(ctx->diag, expr->span,
                                   "integer/bitwise operator cannot be applied to type '%s'",
                                   sema_type_name(lt, tbuf1, sizeof(tbuf1)));
                        expr->sema_type = NULL;
                        return NULL;
                    }
                    expr->sema_type = lt;
                    break;

                case BINOP_LT:
                case BINOP_LE:
                case BINOP_GT:
                case BINOP_GE:
                    if (!is_numeric_type(lt)) {
                        diag_error(ctx->diag, expr->span,
                                   "relational operator cannot be applied to type '%s'",
                                   sema_type_name(lt, tbuf1, sizeof(tbuf1)));
                        expr->sema_type = NULL;
                        return NULL;
                    }
                    expr->sema_type = ctx->t_bool;
                    break;

                case BINOP_EQ:
                case BINOP_NEQ:
                    if (!is_eq_comparable(lt)) {
                        diag_error(ctx->diag, expr->span,
                                   "equality operator cannot be applied to type '%s'",
                                   sema_type_name(lt, tbuf1, sizeof(tbuf1)));
                        expr->sema_type = NULL;
                        return NULL;
                    }
                    expr->sema_type = ctx->t_bool;
                    break;

                default:
                    expr->sema_type = NULL;
                    return NULL;
            }

            expr->origin_depth = 0u;
            expr->origin_arena_name = NULL;
            return expr->sema_type;
        }

        case EXPR_CAST: {
            SemaType *target_t = resolve_type_node(ctx, expr->as.cast.target_type);
            Expr *inner = expr->as.cast.expr;
            const SemaType *inner_exp = NULL;
            SemaType *src_t;
            bool valid = false;

            if (target_t != NULL && inner != NULL) {
                if (inner->kind == EXPR_NULL_LIT && target_t->kind == SEMA_POINTER) {
                    inner_exp = target_t;
                } else if (is_unsuffixed_int_lit(inner) && is_int_type(target_t) &&
                           !int_fits_i32(inner)) {
                    inner_exp = target_t;
                }
            }

            src_t = check_expr(ctx, inner, inner_exp);
            if (target_t == NULL || src_t == NULL) {
                expr->sema_type = NULL;
                return NULL;
            }

            if (is_numeric_type(src_t) && is_numeric_type(target_t)) {
                valid = true;
            } else if (src_t->kind == SEMA_BOOL && is_int_type(target_t)) {
                valid = true;
            } else if (src_t->kind == SEMA_ENUM && is_int_type(target_t)) {
                valid = true;
            } else if (src_t->kind == SEMA_POINTER && target_t->kind == SEMA_POINTER) {
                valid = true;
            }

            if (!valid) {
                diag_error(ctx->diag, expr->span, "cannot cast '%s' to '%s'",
                           sema_type_name(src_t, tbuf1, sizeof(tbuf1)),
                           sema_type_name(target_t, tbuf2, sizeof(tbuf2)));
                expr->sema_type = NULL;
                return NULL;
            }

            expr->sema_type = target_t;
            if (target_t->kind == SEMA_POINTER) {
                const uint32_t *iids = NULL;
                size_t icnt = 0u;
                expr->origin_depth = inner->origin_depth;
                expr->origin_arena_name = inner->origin_arena_name;
                expr_get_aliases(ctx, inner, &iids, &icnt);
                expr_add_aliases(ctx, expr, iids, icnt);
            } else {
                expr->origin_depth = 0u;
                expr->origin_arena_name = NULL;
            }
            return target_t;
        }

        case EXPR_CALL:
            return check_call_expr(ctx, expr);

        case EXPR_FIELD: {
            Expr *obj = expr->as.field.object;
            const char *fname = expr->as.field.field_name;
            SemaType *ot = check_expr(ctx, obj, NULL);
            const SemaType *st = NULL;
            size_t i;

            if (ot == NULL) {
                expr->sema_type = NULL;
                return NULL;
            }

            if (strcmp(fname, "len") == 0 &&
                (ot->kind == SEMA_SLICE || ot->kind == SEMA_ARRAY || ot->kind == SEMA_STR)) {
                expr->is_field_len = true;
                expr->sema_type = ctx->t_i32;
                expr->origin_depth = 0u;
                expr->origin_arena_name = NULL;
                return ctx->t_i32;
            }

            if (ot->kind == SEMA_STRUCT) {
                st = ot;
            } else if (ot->kind == SEMA_POINTER && ot->as.inner != NULL &&
                       ot->as.inner->kind == SEMA_STRUCT) {
                st = ot->as.inner;
            }

            if (st != NULL && st->as.decl != NULL) {
                const Decl *sd = st->as.decl;
                for (i = 0u; i < sd->as.struct_decl.field_count; i++) {
                    const StructFieldDecl *fd = &sd->as.struct_decl.fields[i];
                    if (strcmp(fd->name, fname) == 0) {
                        expr->sema_type = fd->sema_type;
                        if (type_can_carry_ref(fd->sema_type)) {
                            const uint32_t *oids = NULL;
                            size_t ocnt = 0u;
                            expr->origin_depth = obj->origin_depth;
                            expr->origin_arena_name = obj->origin_arena_name;
                            expr_get_aliases(ctx, obj, &oids, &ocnt);
                            if (ot->kind == SEMA_POINTER) {
                                size_t oi;
                                for (oi = 0u; oi < ocnt; oi++) {
                                    const LocalSym *osym = lookup_local_by_id(ctx, oids[oi]);
                                    if (osym != NULL) {
                                        if (osym->alias_count > 0u) {
                                            expr_add_aliases(ctx, expr, osym->alias_ids, osym->alias_count);
                                        }
                                        if (osym->kind == SYM_ARENA || osym->kind == SYM_PARAM ||
                                            osym->alias_count == 0u) {
                                            expr_add_alias_id(ctx, expr, oids[oi]);
                                        }
                                    }
                                }
                            } else {
                                expr_add_aliases(ctx, expr, oids, ocnt);
                            }
                        } else {
                            expr->origin_depth = 0u;
                            expr->origin_arena_name = NULL;
                        }
                        return expr->sema_type;
                    }
                }
                diag_error(ctx->diag, expr->span, "struct '%s' has no field '%s'",
                           sd->as.struct_decl.name, fname);
                expr->sema_type = NULL;
                return NULL;
            }

            diag_error(ctx->diag, expr->span, "cannot access field '%s' on type '%s'",
                       fname, sema_type_name(ot, tbuf1, sizeof(tbuf1)));
            expr->sema_type = NULL;
            return NULL;
        }

        case EXPR_INDEX: {
            Expr *obj = expr->as.index.object;
            Expr *idx = expr->as.index.index;
            SemaType *ot = check_expr(ctx, obj, NULL);
            SemaType *it = check_expr(ctx, idx, NULL);
            SemaType *elem_t = NULL;

            if (it != NULL && !is_int_type(it)) {
                diag_error(ctx->diag, idx->span,
                           "index expression must have integer type, found '%s'",
                           sema_type_name(it, tbuf1, sizeof(tbuf1)));
            }

            if (ot == NULL) {
                expr->sema_type = NULL;
                return NULL;
            }

            if (ot->kind == SEMA_ARRAY) {
                elem_t = ot->as.array.elem;
            } else if (ot->kind == SEMA_SLICE) {
                elem_t = ot->as.inner;
            } else if (ot->kind == SEMA_POINTER) {
                if (ot->as.inner != NULL && ot->as.inner->kind == SEMA_VOID) {
                    diag_error(ctx->diag, expr->span, "cannot index into '*void'");
                    expr->sema_type = NULL;
                    return NULL;
                }
                elem_t = ot->as.inner;
            } else if (ot->kind == SEMA_STR) {
                elem_t = ctx->t_u8;
            } else {
                diag_error(ctx->diag, expr->span, "cannot index into type '%s'",
                           sema_type_name(ot, tbuf1, sizeof(tbuf1)));
                expr->sema_type = NULL;
                return NULL;
            }

            expr->sema_type = elem_t;
            if (type_can_carry_ref(elem_t)) {
                expr->origin_depth = obj->origin_depth;
                expr->origin_arena_name = obj->origin_arena_name;
            } else {
                expr->origin_depth = 0u;
                expr->origin_arena_name = NULL;
            }
            if (elem_t != NULL && type_can_carry_ref(elem_t)) {
                const uint32_t *oids = NULL;
                size_t ocnt = 0u;
                expr_get_aliases(ctx, obj, &oids, &ocnt);
                if (ot->kind == SEMA_SLICE || ot->kind == SEMA_POINTER) {
                    size_t oi;
                    for (oi = 0u; oi < ocnt; oi++) {
                        const LocalSym *osym = lookup_local_by_id(ctx, oids[oi]);
                        if (osym != NULL) {
                            if (osym->alias_count > 0u) {
                                expr_add_aliases(ctx, expr, osym->alias_ids, osym->alias_count);
                            }
                            if (osym->kind == SYM_ARENA || osym->kind == SYM_PARAM ||
                                osym->alias_count == 0u) {
                                expr_add_alias_id(ctx, expr, oids[oi]);
                            }
                        }
                    }
                } else {
                    expr_add_aliases(ctx, expr, oids, ocnt);
                }
            }
            return elem_t;
        }

        case EXPR_SLICE: {
            Expr *obj = expr->as.slice.object;
            Expr *start = expr->as.slice.start;
            Expr *end = expr->as.slice.end;
            SemaType *ot = check_expr(ctx, obj, NULL);
            SemaType *st = check_expr(ctx, start, NULL);
            SemaType *et = check_expr(ctx, end, NULL);
            SemaType *res_t = NULL;

            if (st != NULL && !is_int_type(st)) {
                diag_error(ctx->diag, start->span,
                           "slice start must have integer type, found '%s'",
                           sema_type_name(st, tbuf1, sizeof(tbuf1)));
            }
            if (et != NULL && !is_int_type(et)) {
                diag_error(ctx->diag, end->span,
                           "slice end must have integer type, found '%s'",
                           sema_type_name(et, tbuf1, sizeof(tbuf1)));
            }

            if (ot == NULL) {
                expr->sema_type = NULL;
                return NULL;
            }

            if (ot->kind == SEMA_ARRAY) {
                uint32_t base_depth = 0u;
                const char *base_arena = NULL;
                const uint32_t *oids = NULL;
                size_t ocnt = 0u;
                SemaVec ids_vec;
                res_t = make_slice_type(ctx, ot->as.array.elem);
                get_value_base_origin(ctx, obj, &base_depth, &base_arena);
                expr->origin_depth = base_depth;
                expr->origin_arena_name = base_arena;
                svec_init(&ids_vec, sizeof(uint32_t));
                collect_lvalue_target_aliases(ctx, obj, &ids_vec);
                if (ids_vec.count > 0u) {
                    expr_add_aliases(ctx, expr, (const uint32_t *)ids_vec.data, ids_vec.count);
                }
                svec_free(&ids_vec);
                expr_get_aliases(ctx, obj, &oids, &ocnt);
                expr_add_aliases(ctx, expr, oids, ocnt);
            } else if (ot->kind == SEMA_SLICE || ot->kind == SEMA_STR) {
                const uint32_t *oids = NULL;
                size_t ocnt = 0u;
                res_t = ot;
                expr->origin_depth = obj->origin_depth;
                expr->origin_arena_name = obj->origin_arena_name;
                expr_get_aliases(ctx, obj, &oids, &ocnt);
                expr_add_aliases(ctx, expr, oids, ocnt);
            } else {
                diag_error(ctx->diag, expr->span, "cannot slice type '%s'",
                           sema_type_name(ot, tbuf1, sizeof(tbuf1)));
                expr->sema_type = NULL;
                return NULL;
            }

            expr->sema_type = res_t;
            return res_t;
        }

        default:
            expr->sema_type = NULL;
            return NULL;
    }
}

static bool resolve_assign_target(SemaCtx *ctx, const Expr *target,
                                  uint32_t *out_dest_depth, LocalSym **out_root_sym,
                                  const Expr **out_indirect_base) {
    const Expr *cur = target;
    *out_dest_depth = 0u;
    *out_root_sym = NULL;
    *out_indirect_base = NULL;

    while (cur != NULL) {
        if (cur->kind == EXPR_IDENT) {
            LocalSym *sym;
            if (cur->sym_id == 0u) {
                return false;
            }
            sym = lookup_local_by_id(ctx, cur->sym_id);
            if (sym == NULL) {
                return false;
            }
            if (sym->kind != SYM_VAR) {
                diag_error(ctx->diag, target->span,
                           "cannot assign to immutable binding '%s'", sym->name);
                return false;
            }
            *out_dest_depth = sym->scope_depth;
            *out_root_sym = sym;
            return true;
        }

        if (cur->kind == EXPR_UNARY && cur->as.unary.op == UNOP_DEREF) {
            const Expr *ptr = cur->as.unary.operand;
            if (cur->sema_type != NULL && cur->sema_type->kind == SEMA_ARENA) {
                diag_error(ctx->diag, target->span, "cannot assign to 'Arena' value");
                return false;
            }
            if (ptr == NULL || ptr->sema_type == NULL) {
                return false;
            }
            *out_indirect_base = ptr;
            *out_dest_depth = expr_min_dest_depth(ctx, ptr);
            return true;
        }

        if (cur->kind == EXPR_FIELD) {
            const Expr *obj = cur->as.field.object;
            if (cur->is_field_len) {
                diag_error(ctx->diag, target->span,
                           "cannot assign to read-only '.len' property");
                return false;
            }
            if (obj == NULL || obj->sema_type == NULL) {
                return false;
            }
            if (obj->sema_type->kind == SEMA_POINTER) {
                *out_indirect_base = obj;
                *out_dest_depth = expr_min_dest_depth(ctx, obj);
                return true;
            }
            cur = obj;
            continue;
        }

        if (cur->kind == EXPR_INDEX) {
            const Expr *obj = cur->as.index.object;
            if (obj == NULL || obj->sema_type == NULL) {
                return false;
            }
            if (obj->sema_type->kind == SEMA_STR) {
                diag_error(ctx->diag, target->span,
                           "cannot assign to byte of immutable 'str'");
                return false;
            }
            if (obj->sema_type->kind == SEMA_SLICE || obj->sema_type->kind == SEMA_POINTER) {
                *out_indirect_base = obj;
                *out_dest_depth = expr_min_dest_depth(ctx, obj);
                return true;
            }
            cur = obj;
            continue;
        }

        diag_error(ctx->diag, target->span, "invalid assignment target");
        return false;
    }

    return false;
}

static void check_block_stmts(SemaCtx *ctx, Stmt *block) {
    size_t i;
    if (block == NULL || block->kind != STMT_BLOCK) {
        return;
    }
    for (i = 0u; i < block->as.block.stmt_count; i++) {
        check_stmt(ctx, block->as.block.stmts[i]);
    }
}

static void check_stmt(SemaCtx *ctx, Stmt *stmt) {
    char tbuf1[64];
    char tbuf2[64];

    if (stmt == NULL) {
        return;
    }

    switch (stmt->kind) {
        case STMT_LET:
        case STMT_VAR: {
            const char *name = stmt->as.binding.name;
            SemaType *annot_t = NULL;
            SemaType *init_t;
            SemaType *var_t = NULL;
            LocalSym sym;

            if (stmt->as.binding.type != NULL) {
                annot_t = resolve_type_node(ctx, stmt->as.binding.type);
                if (annot_t != NULL) {
                    if (annot_t->kind == SEMA_VOID) {
                        diag_error(ctx->diag, stmt->as.binding.type->span,
                                   "variable '%s' cannot have type 'void'", name);
                        annot_t = NULL;
                    } else if (annot_t->kind == SEMA_ARENA) {
                        diag_error(ctx->diag, stmt->as.binding.type->span,
                                   "variable '%s' cannot have type 'Arena'; use 'arena %s { ... }' or '*Arena'",
                                   name, name);
                        annot_t = NULL;
                    }
                }
            }

            init_t = check_expr(ctx, stmt->as.binding.init, annot_t);

            if (annot_t != NULL) {
                if (init_t != NULL && !sema_type_eq(init_t, annot_t)) {
                    diag_error(ctx->diag, stmt->as.binding.init->span,
                               "type mismatch in '%s': initializer has type '%s', expected '%s'",
                               name,
                               sema_type_name(init_t, tbuf1, sizeof(tbuf1)),
                               sema_type_name(annot_t, tbuf2, sizeof(tbuf2)));
                }
                var_t = annot_t;
            } else if (init_t != NULL) {
                if (init_t->kind == SEMA_VOID) {
                    diag_error(ctx->diag, stmt->as.binding.init->span,
                               "cannot bind variable '%s' to 'void' expression", name);
                } else if (init_t->kind == SEMA_ARENA) {
                    diag_error(ctx->diag, stmt->as.binding.init->span,
                               "variable '%s' cannot have type 'Arena'", name);
                } else {
                    var_t = init_t;
                }
            }

            if (lookup_local_in_current_scope(ctx, name) != NULL) {
                diag_error(ctx->diag, stmt->span,
                           "redeclaration of '%s' in the same scope", name);
                return;
            }

            memset(&sym, 0, sizeof(sym));
            sym.name = name;
            sym.kind = (stmt->kind == STMT_LET) ? SYM_LET : SYM_VAR;
            sym.type = var_t;
            sym.sym_id = ctx->next_sym_id++;
            sym.scope_depth = ctx->scope_depth;
            if (var_t != NULL && type_can_carry_ref(var_t) && stmt->as.binding.init != NULL) {
                const uint32_t *iids = NULL;
                size_t icnt = 0u;
                sym.origin_depth = stmt->as.binding.init->origin_depth;
                sym.origin_arena_name = stmt->as.binding.init->origin_arena_name;
                expr_get_aliases(ctx, stmt->as.binding.init, &iids, &icnt);
                sym_add_aliases(&sym, iids, icnt);
            }

            svec_push(&ctx->locals, &sym);
            stmt->sema_type = var_t;
            stmt->sym_id = sym.sym_id;
            stmt->scope_depth = ctx->scope_depth;
            break;
        }

        case STMT_ASSIGN: {
            Expr *target = stmt->as.assign.target;
            Expr *value = stmt->as.assign.value;
            SemaType *tt = check_expr(ctx, target, NULL);
            SemaType *vt = check_expr(ctx, value, tt);
            uint32_t lhs_dest_depth = 0u;
            LocalSym *root_sym = NULL;
            const Expr *indirect_base = NULL;
            bool target_ok;

            target_ok = resolve_assign_target(ctx, target, &lhs_dest_depth,
                                              &root_sym, &indirect_base);
            (void)target_ok;

            if (tt != NULL && vt != NULL) {
                if (stmt->as.assign.op == ASSIGN_EQ) {
                    if (!sema_type_eq(tt, vt)) {
                        diag_error(ctx->diag, value->span,
                                   "cannot assign value of type '%s' to '%s'",
                                   sema_type_name(vt, tbuf1, sizeof(tbuf1)),
                                   sema_type_name(tt, tbuf2, sizeof(tbuf2)));
                    }
                } else {
                    if (!is_numeric_type(tt)) {
                        diag_error(ctx->diag, target->span,
                                   "compound assignment requires numeric target, found '%s'",
                                   sema_type_name(tt, tbuf1, sizeof(tbuf1)));
                    } else if (!sema_type_eq(tt, vt)) {
                        diag_error(ctx->diag, value->span,
                                   "compound assignment type mismatch: '%s' and '%s'",
                                   sema_type_name(tt, tbuf1, sizeof(tbuf1)),
                                   sema_type_name(vt, tbuf2, sizeof(tbuf2)));
                    }
                }
            }

            if (target_ok && value != NULL && vt != NULL && type_can_carry_ref(vt)) {
                if (value->origin_depth > lhs_dest_depth) {
                    if (value->origin_arena_name != NULL) {
                        diag_error(ctx->diag, value->span,
                                   "pointer/slice referencing arena '%s' cannot escape into outer scope",
                                   value->origin_arena_name);
                    } else {
                        diag_error(ctx->diag, value->span,
                                   "pointer/slice referencing local variable cannot escape into outer scope");
                    }
                } else {
                    if (root_sym != NULL) {
                        if (value->origin_depth > root_sym->origin_depth) {
                            root_sym->origin_depth = value->origin_depth;
                            root_sym->origin_arena_name = value->origin_arena_name;
                        } else if (value->origin_depth == root_sym->origin_depth &&
                                   root_sym->origin_arena_name == NULL &&
                                   value->origin_arena_name != NULL) {
                            root_sym->origin_arena_name = value->origin_arena_name;
                        }
                        if (tt != NULL && type_can_carry_ref(tt)) {
                            const uint32_t *vids = NULL;
                            size_t vcnt = 0u;
                            expr_get_aliases(ctx, value, &vids, &vcnt);
                            sym_add_aliases(root_sym, vids, vcnt);
                        }
                    }
                    if (indirect_base != NULL) {
                        const uint32_t *bids = NULL;
                        size_t bcnt = 0u;
                        expr_get_aliases(ctx, indirect_base, &bids, &bcnt);
                        propagate_origin_to_aliases(ctx, bids, bcnt,
                                                    value->origin_depth,
                                                    value->origin_arena_name);
                        if (tt != NULL && type_can_carry_ref(tt)) {
                            const uint32_t *vids = NULL;
                            size_t vcnt = 0u;
                            expr_get_aliases(ctx, value, &vids, &vcnt);
                            propagate_aliases_to_aliases(ctx, bids, bcnt, vids, vcnt);
                        }
                    }
                }
            }
            break;
        }

        case STMT_IF: {
            SemaType *ct = check_expr(ctx, stmt->as.if_stmt.cond, ctx->t_bool);
            if (ct != NULL && ct->kind != SEMA_BOOL) {
                diag_error(ctx->diag, stmt->as.if_stmt.cond->span,
                           "'if' condition must have type 'bool', found '%s'",
                           sema_type_name(ct, tbuf1, sizeof(tbuf1)));
            }
            check_stmt(ctx, stmt->as.if_stmt.then_block);
            if (stmt->as.if_stmt.else_branch != NULL) {
                check_stmt(ctx, stmt->as.if_stmt.else_branch);
            }
            break;
        }

        case STMT_WHILE: {
            SemaType *ct = check_expr(ctx, stmt->as.while_stmt.cond, ctx->t_bool);
            if (ct != NULL && ct->kind != SEMA_BOOL) {
                diag_error(ctx->diag, stmt->as.while_stmt.cond->span,
                           "'while' condition must have type 'bool', found '%s'",
                           sema_type_name(ct, tbuf1, sizeof(tbuf1)));
            }
            ctx->loop_depth++;
            check_stmt(ctx, stmt->as.while_stmt.body);
            ctx->loop_depth--;
            break;
        }

        case STMT_FOR: {
            Expr *start = stmt->as.for_stmt.start;
            Expr *end = stmt->as.for_stmt.end;
            SemaType *st;
            SemaType *et;
            SemaType *range_t = ctx->t_i32;
            LocalSym sym;

            if (is_unsuffixed_int_lit(start) && !is_unsuffixed_int_lit(end)) {
                et = check_expr(ctx, end, NULL);
                st = check_expr(ctx, start, (et != NULL && is_int_type(et)) ? et : NULL);
            } else {
                st = check_expr(ctx, start, NULL);
                et = check_expr(ctx, end, (st != NULL && is_int_type(st)) ? st : NULL);
            }

            if (st != NULL && !is_int_type(st)) {
                diag_error(ctx->diag, start->span,
                           "'for' range start must have integer type, found '%s'",
                           sema_type_name(st, tbuf1, sizeof(tbuf1)));
            }
            if (et != NULL && !is_int_type(et)) {
                diag_error(ctx->diag, end->span,
                           "'for' range end must have integer type, found '%s'",
                           sema_type_name(et, tbuf1, sizeof(tbuf1)));
            }
            if (st != NULL && et != NULL && is_int_type(st) && is_int_type(et) &&
                !sema_type_eq(st, et)) {
                diag_error(ctx->diag, stmt->span,
                           "'for' range type mismatch: '%s' and '%s'",
                           sema_type_name(st, tbuf1, sizeof(tbuf1)),
                           sema_type_name(et, tbuf2, sizeof(tbuf2)));
            }
            if (st != NULL && is_int_type(st)) {
                range_t = st;
            } else if (et != NULL && is_int_type(et)) {
                range_t = et;
            }

            ctx->scope_depth++;
            memset(&sym, 0, sizeof(sym));
            sym.name = stmt->as.for_stmt.var_name;
            sym.kind = SYM_FOR_VAR;
            sym.type = range_t;
            sym.sym_id = ctx->next_sym_id++;
            sym.scope_depth = ctx->scope_depth;
            svec_push(&ctx->locals, &sym);

            stmt->sema_type = range_t;
            stmt->sym_id = sym.sym_id;
            stmt->scope_depth = ctx->scope_depth;
            if (stmt->as.for_stmt.body != NULL) {
                stmt->as.for_stmt.body->scope_depth = ctx->scope_depth;
            }

            ctx->loop_depth++;
            check_block_stmts(ctx, stmt->as.for_stmt.body);
            ctx->loop_depth--;
            pop_scope(ctx);
            break;
        }

        case STMT_BREAK:
            if (ctx->loop_depth == 0u) {
                diag_error(ctx->diag, stmt->span, "'break' used outside of a loop");
            }
            break;

        case STMT_CONTINUE:
            if (ctx->loop_depth == 0u) {
                diag_error(ctx->diag, stmt->span, "'continue' used outside of a loop");
            }
            break;

        case STMT_RETURN: {
            Expr *val = stmt->as.return_stmt.value;
            if (ctx->cur_ret_type == NULL || ctx->cur_ret_type->kind == SEMA_VOID) {
                if (val != NULL) {
                    diag_error(ctx->diag, val->span,
                               "cannot return a value from 'void' function");
                    (void)check_expr(ctx, val, NULL);
                }
            } else {
                if (val == NULL) {
                    diag_error(ctx->diag, stmt->span,
                               "missing return value in function returning '%s'",
                               sema_type_name(ctx->cur_ret_type, tbuf1, sizeof(tbuf1)));
                } else {
                    SemaType *vt = check_expr(ctx, val, ctx->cur_ret_type);
                    if (vt != NULL && !sema_type_eq(vt, ctx->cur_ret_type)) {
                        diag_error(ctx->diag, val->span,
                                   "return value has type '%s', expected '%s'",
                                   sema_type_name(vt, tbuf1, sizeof(tbuf1)),
                                   sema_type_name(ctx->cur_ret_type, tbuf2, sizeof(tbuf2)));
                    }
                    if (vt != NULL && type_can_carry_ref(vt) && val->origin_depth > 0u) {
                        diag_error(ctx->diag, val->span,
                                   "cannot return pointer/slice referencing scoped arena or local variable");
                    }
                }
            }
            break;
        }

        case STMT_ARENA: {
            LocalSym sym;
            ctx->scope_depth++;
            memset(&sym, 0, sizeof(sym));
            sym.name = stmt->as.arena_stmt.arena_name;
            sym.kind = SYM_ARENA;
            sym.type = ctx->t_arena;
            sym.sym_id = ctx->next_sym_id++;
            sym.scope_depth = ctx->scope_depth;
            sym.arena_depth = ctx->scope_depth;
            sym.origin_depth = ctx->scope_depth;
            sym.origin_arena_name = sym.name;
            svec_push(&ctx->locals, &sym);

            stmt->sym_id = sym.sym_id;
            stmt->scope_depth = ctx->scope_depth;
            if (stmt->as.arena_stmt.body != NULL) {
                stmt->as.arena_stmt.body->scope_depth = ctx->scope_depth;
            }
            /* Check body statements in the SAME scope depth d */
            check_block_stmts(ctx, stmt->as.arena_stmt.body);
            pop_scope(ctx);
            break;
        }

        case STMT_BLOCK:
            ctx->scope_depth++;
            stmt->scope_depth = ctx->scope_depth;
            check_block_stmts(ctx, stmt);
            pop_scope(ctx);
            break;

        case STMT_EXPR:
            (void)check_expr(ctx, stmt->as.expr_stmt.expr, NULL);
            break;

        default:
            break;
    }
}

static bool stmt_definitely_returns(const Stmt *s) {
    size_t i;

    if (s == NULL) {
        return false;
    }
    switch (s->kind) {
        case STMT_RETURN:
            return true;
        case STMT_BLOCK:
            for (i = 0u; i < s->as.block.stmt_count; i++) {
                if (stmt_definitely_returns(s->as.block.stmts[i])) {
                    return true;
                }
            }
            return false;
        case STMT_ARENA:
            return stmt_definitely_returns(s->as.arena_stmt.body);
        case STMT_IF:
            if (s->as.if_stmt.else_branch == NULL) {
                return false;
            }
            return stmt_definitely_returns(s->as.if_stmt.then_block) &&
                   stmt_definitely_returns(s->as.if_stmt.else_branch);
        default:
            return false;
    }
}

static void pass2_check_functions(SemaCtx *ctx) {
    const Decl **fns = (const Decl **)ctx->fns.data;
    size_t i;

    for (i = 0u; i < ctx->fns.count; i++) {
        const Decl *fn_d = fns[i];
        size_t p;

        clear_locals(ctx);
        clear_expr_aliases(ctx);
        ctx->scope_depth = 0u;
        ctx->loop_depth = 0u;
        ctx->cur_fn = fn_d;
        ctx->cur_ret_type = fn_d->sema_type;

        for (p = 0u; p < fn_d->as.fn_decl.param_count; p++) {
            const ParamDecl *pd = &fn_d->as.fn_decl.params[p];
            LocalSym sym;
            memset(&sym, 0, sizeof(sym));
            sym.name = pd->name;
            sym.kind = SYM_PARAM;
            sym.type = pd->sema_type;
            sym.sym_id = pd->sym_id;
            sym.scope_depth = 0u;
            sym.origin_depth = 0u;
            sym.origin_arena_name = NULL;
            if (pd->sema_type != NULL && pd->sema_type->kind != SEMA_STR &&
                type_can_carry_ref(pd->sema_type)) {
                sym_add_alias_id(&sym, pd->sym_id);
            }
            svec_push(&ctx->locals, &sym);
        }

        check_stmt(ctx, fn_d->as.fn_decl.body);

        if (fn_d->sema_type != NULL && fn_d->sema_type->kind != SEMA_VOID &&
            !stmt_definitely_returns(fn_d->as.fn_decl.body)) {
            diag_error(ctx->diag, fn_d->span,
                       "non-void function '%s' may not return a value on all paths",
                       fn_d->as.fn_decl.name);
        }
    }

    clear_locals(ctx);
    clear_expr_aliases(ctx);
}

static void discover_test_functions(SemaCtx *ctx) {
    const Decl **fns = (const Decl **)ctx->fns.data;
    size_t i;

    if (!ctx->test_mode) {
        return;
    }

    for (i = 0u; i < ctx->fns.count; i++) {
        const Decl *fd = fns[i];
        const char *name;
        if (fd == NULL || fd->kind != DECL_FN) {
            continue;
        }
        name = fd->as.fn_decl.name;
        if (name == NULL || lookup_global(ctx, name) != fd) {
            continue;
        }
        if (ctx->entry_file != NULL && fd->span.file != ctx->entry_file) {
            continue;
        }
        if (strncmp(name, "test_", 5u) == 0) {
            if (fd->as.fn_decl.param_count != 0u ||
                (fd->sema_type != NULL && fd->sema_type->kind != SEMA_VOID)) {
                diag_error(ctx->diag, fd->span,
                           "test function '%s' must take 0 parameters and return 'void'",
                           name);
            }
            svec_push(&ctx->test_fns, &fd);
        }
    }
}

/* ========================================================================= */
/* Public Entrypoint                                                         */
/* ========================================================================= */

bool sema_check_program_ex(Program *prog, CompilerArena *arena, DiagEngine *diag,
                           bool test_mode, const SourceFile *entry_file,
                           SemaResult *out_result) {
    SemaCtx ctx;

    if (out_result != NULL) {
        memset(out_result, 0, sizeof(*out_result));
    }
    if (prog == NULL || arena == NULL || out_result == NULL) {
        return false;
    }

    memset(&ctx, 0, sizeof(ctx));
    ctx.prog = prog;
    ctx.arena = arena;
    ctx.diag = diag;
    ctx.res = out_result;
    ctx.next_sym_id = 1u;
    ctx.test_mode = test_mode;
    ctx.entry_file = entry_file;

    svec_init(&ctx.globals, sizeof(GlobalEntry));
    svec_init(&ctx.structs, sizeof(const Decl *));
    svec_init(&ctx.ordered_structs, sizeof(const Decl *));
    svec_init(&ctx.enums, sizeof(const Decl *));
    svec_init(&ctx.extern_fns, sizeof(const Decl *));
    svec_init(&ctx.fns, sizeof(const Decl *));
    svec_init(&ctx.test_fns, sizeof(const Decl *));
    svec_init(&ctx.slice_types, sizeof(SemaType *));
    svec_init(&ctx.array_types, sizeof(SemaType *));
    svec_init(&ctx.locals, sizeof(LocalSym));
    svec_init(&ctx.expr_aliases, sizeof(ExprAliasEntry));

    init_primitive_types(&ctx);

    pass1_collect_globals(&ctx);
    pass1_resolve_signatures(&ctx);
    discover_test_functions(&ctx);
    compute_fn_write_summaries(&ctx);
    pass2_check_functions(&ctx);

    out_result->ordered_structs = (const Decl **)svec_to_arena(
        &ctx.ordered_structs, arena, &out_result->ordered_struct_count);
    out_result->enums = (const Decl **)svec_to_arena(
        &ctx.enums, arena, &out_result->enum_count);
    out_result->extern_fns = (const Decl **)svec_to_arena(
        &ctx.extern_fns, arena, &out_result->extern_fn_count);
    out_result->fns = (const Decl **)svec_to_arena(
        &ctx.fns, arena, &out_result->fn_count);
    out_result->test_fns = (const Decl **)svec_to_arena(
        &ctx.test_fns, arena, &out_result->test_fn_count);
    out_result->slice_types = (SemaType **)svec_to_arena(
        &ctx.slice_types, arena, &out_result->slice_type_count);
    out_result->array_types = (SemaType **)svec_to_arena(
        &ctx.array_types, arena, &out_result->array_type_count);
    out_result->next_sym_id = ctx.next_sym_id;

    clear_locals(&ctx);
    clear_expr_aliases(&ctx);
    free_fn_summaries(&ctx);
    svec_free(&ctx.globals);
    svec_free(&ctx.structs);
    svec_free(&ctx.locals);
    svec_free(&ctx.expr_aliases);

    return !diag_has_errors(diag);
}

bool sema_check_program(Program *prog, CompilerArena *arena, DiagEngine *diag,
                        SemaResult *out_result) {
    return sema_check_program_ex(prog, arena, diag, false, NULL, out_result);
}
