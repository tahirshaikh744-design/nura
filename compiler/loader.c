#include "nura.h"

/* ========================================================================= */
/* Dynamic Arrays & String Helpers                                           */
/* ========================================================================= */

typedef struct PathStack {
    const char **items;
    size_t count;
    size_t capacity;
} PathStack;

typedef struct DeclVec {
    Decl **items;
    size_t count;
    size_t capacity;
} DeclVec;

typedef struct StdResolvedEntry {
    const char *std_key;
    const char *canon_path;
} StdResolvedEntry;

typedef struct StdResolvedVec {
    StdResolvedEntry *items;
    size_t count;
    size_t capacity;
} StdResolvedVec;

typedef struct LoaderCtx {
    CompilerArena *arena;
    DiagEngine *diag;
    LoadedProgram *loaded;
    const char *exe_path;
    PathStack active_stack;
    DeclVec merged_decls;
    StdResolvedVec resolved_std;
    bool had_error;
} LoaderCtx;

static bool path_is_sep(char ch) {
    return ch == '/' || ch == '\\';
}

static bool path_equal(const char *a, const char *b) {
    if (a == NULL || b == NULL) {
        return a == b;
    }
#ifdef _WIN32
    while (*a != '\0' && *b != '\0') {
        int ca = tolower((unsigned char)*a);
        int cb = tolower((unsigned char)*b);
        if (ca != cb) {
            return false;
        }
        a++;
        b++;
    }
    return *a == *b;
#else
    return strcmp(a, b) == 0;
#endif
}

static bool path_stack_push(PathStack *stack, const char *path) {
    if (stack->count == stack->capacity) {
        size_t new_cap = (stack->capacity == 0u) ? 8u : (stack->capacity * 2u);
        const char **new_items;

        if (stack->capacity > SIZE_MAX / 2u || new_cap > SIZE_MAX / sizeof(const char *)) {
            return false;
        }
        new_items = (const char **)realloc((void *)stack->items,
                                           new_cap * sizeof(const char *));
        if (new_items == NULL) {
            return false;
        }
        stack->items = new_items;
        stack->capacity = new_cap;
    }
    stack->items[stack->count++] = path;
    return true;
}

static void path_stack_pop(PathStack *stack) {
    if (stack->count > 0u) {
        stack->count--;
    }
}

static void path_stack_free(PathStack *stack) {
    free((void *)stack->items);
    stack->items = NULL;
    stack->count = 0u;
    stack->capacity = 0u;
}

static bool decl_vec_push(DeclVec *vec, Decl *decl) {
    if (vec->count == vec->capacity) {
        size_t new_cap = (vec->capacity == 0u) ? 16u : (vec->capacity * 2u);
        Decl **new_items;

        if (vec->capacity > SIZE_MAX / 2u || new_cap > SIZE_MAX / sizeof(Decl *)) {
            return false;
        }
        new_items = (Decl **)realloc(vec->items, new_cap * sizeof(Decl *));
        if (new_items == NULL) {
            return false;
        }
        vec->items = new_items;
        vec->capacity = new_cap;
    }
    vec->items[vec->count++] = decl;
    return true;
}

static void decl_vec_free(DeclVec *vec) {
    free(vec->items);
    vec->items = NULL;
    vec->count = 0u;
    vec->capacity = 0u;
}

static const char *std_resolved_find(const StdResolvedVec *vec, const char *std_key) {
    size_t i;
    if (vec == NULL || std_key == NULL) {
        return NULL;
    }
    for (i = 0u; i < vec->count; i++) {
        if (path_equal(vec->items[i].std_key, std_key)) {
            return vec->items[i].canon_path;
        }
    }
    return NULL;
}

static bool std_resolved_add(StdResolvedVec *vec, const char *std_key, const char *canon_path) {
    if (vec->count == vec->capacity) {
        size_t new_cap = (vec->capacity == 0u) ? 8u : (vec->capacity * 2u);
        StdResolvedEntry *new_items;

        if (vec->capacity > SIZE_MAX / 2u || new_cap > SIZE_MAX / sizeof(StdResolvedEntry)) {
            return false;
        }
        new_items = (StdResolvedEntry *)realloc(vec->items,
                                                new_cap * sizeof(StdResolvedEntry));
        if (new_items == NULL) {
            return false;
        }
        vec->items = new_items;
        vec->capacity = new_cap;
    }
    vec->items[vec->count].std_key = std_key;
    vec->items[vec->count].canon_path = canon_path;
    vec->count++;
    return true;
}

static void std_resolved_free(StdResolvedVec *vec) {
    free(vec->items);
    vec->items = NULL;
    vec->count = 0u;
    vec->capacity = 0u;
}

static bool loaded_add_file(LoadedProgram *loaded, SourceFile *sf, const char *canon_path) {
    if (loaded->file_count == loaded->file_capacity) {
        size_t new_cap = (loaded->file_capacity == 0u) ? 8u : (loaded->file_capacity * 2u);
        SourceFile **new_files;
        const char **new_paths;

        if (loaded->file_capacity > SIZE_MAX / 2u ||
            new_cap > SIZE_MAX / sizeof(SourceFile *) ||
            new_cap > SIZE_MAX / sizeof(const char *)) {
            return false;
        }

        new_files = (SourceFile **)realloc(loaded->files, new_cap * sizeof(SourceFile *));
        if (new_files == NULL) {
            return false;
        }
        loaded->files = new_files;

        new_paths = (const char **)realloc((void *)loaded->canonical_paths,
                                           new_cap * sizeof(const char *));
        if (new_paths == NULL) {
            return false;
        }
        loaded->canonical_paths = new_paths;
        loaded->file_capacity = new_cap;
    }

    loaded->files[loaded->file_count] = sf;
    loaded->canonical_paths[loaded->file_count] = canon_path;
    loaded->file_count++;
    return true;
}

/* ========================================================================= */
/* Pure C99 Path Normalization & Relative Resolution                         */
/* ========================================================================= */

typedef struct PathSeg {
    const char *start;
    size_t len;
} PathSeg;

static bool normalize_path_to_arena(const char *raw, CompilerArena *arena,
                                    const char **out_canon,
                                    bool *out_drive_relative,
                                    bool *out_oom) {
    char prefix_buf[8];
    const char *unc_server = NULL;
    size_t unc_server_len = 0u;
    const char *unc_share = NULL;
    size_t unc_share_len = 0u;
    size_t prefix_len = 0u;
    bool is_rooted = false;
    bool is_unc = false;
    size_t pos = 0u;
    PathSeg *segs = NULL;
    size_t seg_count = 0u;
    size_t seg_cap = 0u;
    size_t total_len = 0u;
    char *out_buf = NULL;
    size_t write_pos = 0u;
    size_t i;

    *out_canon = NULL;
    if (out_drive_relative != NULL) {
        *out_drive_relative = false;
    }
    if (out_oom != NULL) {
        *out_oom = false;
    }

    if (raw == NULL || raw[0] == '\0') {
        return false;
    }

    /* Detect optional root prefix: UNC (//server/share/), drive (C:/), or / */
    if (path_is_sep(raw[0]) && path_is_sep(raw[1]) &&
        raw[2] != '\0' && !path_is_sep(raw[2])) {
        size_t s_start = 2u;
        size_t p = s_start;
        while (raw[p] != '\0' && !path_is_sep(raw[p])) {
            p++;
        }
        if (p > s_start && path_is_sep(raw[p]) &&
            raw[p + 1u] != '\0' && !path_is_sep(raw[p + 1u])) {
            size_t sh_start = p + 1u;
            size_t q = sh_start;
            while (raw[q] != '\0' && !path_is_sep(raw[q])) {
                q++;
            }
            if (q > sh_start) {
                is_unc = true;
                is_rooted = true;
                unc_server = raw + s_start;
                unc_server_len = p - s_start;
                unc_share = raw + sh_start;
                unc_share_len = q - sh_start;
                prefix_len = 2u + unc_server_len + 1u + unc_share_len + 1u;
                pos = q;
            }
        }
        if (!is_unc) {
            is_rooted = true;
            prefix_buf[0] = '/';
            prefix_buf[1] = '\0';
            prefix_len = 1u;
            pos = 0u;
        }
    } else if (path_is_sep(raw[0])) {
        is_rooted = true;
        prefix_buf[0] = '/';
        prefix_buf[1] = '\0';
        prefix_len = 1u;
        pos = 1u;
    } else if (isalpha((unsigned char)raw[0]) && raw[1] == ':') {
        if (!path_is_sep(raw[2])) {
            if (out_drive_relative != NULL) {
                *out_drive_relative = true;
            }
            return false;
        }
        is_rooted = true;
        prefix_buf[0] = raw[0];
        prefix_buf[1] = ':';
        prefix_buf[2] = '/';
        prefix_buf[3] = '\0';
        prefix_len = 3u;
        pos = 3u;
    }

    /* Split remainder into normalized segments */
    while (raw[pos] != '\0') {
        size_t seg_start;
        size_t seg_len;

        while (path_is_sep(raw[pos])) {
            pos++;
        }
        if (raw[pos] == '\0') {
            break;
        }

        seg_start = pos;
        while (raw[pos] != '\0' && !path_is_sep(raw[pos])) {
            pos++;
        }
        seg_len = pos - seg_start;

        if (seg_len == 1u && raw[seg_start] == '.') {
            continue;
        }
        if (seg_len == 2u && raw[seg_start] == '.' && raw[seg_start + 1u] == '.') {
            if (seg_count > 0u) {
                PathSeg top = segs[seg_count - 1u];
                if (!(top.len == 2u && top.start[0] == '.' && top.start[1] == '.')) {
                    seg_count--;
                    continue;
                }
            }
            if (is_rooted) {
                continue;
            }
        }

        if (seg_count == seg_cap) {
            size_t new_cap = (seg_cap == 0u) ? 8u : (seg_cap * 2u);
            PathSeg *new_segs;

            if (seg_cap > SIZE_MAX / 2u || new_cap > SIZE_MAX / sizeof(PathSeg)) {
                free(segs);
                if (out_oom != NULL) {
                    *out_oom = true;
                }
                return false;
            }
            new_segs = (PathSeg *)realloc(segs, new_cap * sizeof(PathSeg));
            if (new_segs == NULL) {
                free(segs);
                if (out_oom != NULL) {
                    *out_oom = true;
                }
                return false;
            }
            segs = new_segs;
            seg_cap = new_cap;
        }

        segs[seg_count].start = raw + seg_start;
        segs[seg_count].len = seg_len;
        seg_count++;
    }

    if (seg_count == 0u && !is_rooted) {
        free(segs);
        *out_canon = arena_strdup(arena, ".");
        return true;
    }

    total_len = prefix_len;
    for (i = 0u; i < seg_count; i++) {
        if (i > 0u) {
            if (total_len > SIZE_MAX - 1u) {
                free(segs);
                if (out_oom != NULL) {
                    *out_oom = true;
                }
                return false;
            }
            total_len += 1u;
        }
        if (total_len > SIZE_MAX - segs[i].len) {
            free(segs);
            if (out_oom != NULL) {
                *out_oom = true;
            }
            return false;
        }
        total_len += segs[i].len;
    }

    if (total_len > SIZE_MAX - 1u) {
        free(segs);
        if (out_oom != NULL) {
            *out_oom = true;
        }
        return false;
    }

    out_buf = (char *)arena_alloc(arena, total_len + 1u);
    if (is_unc) {
        out_buf[write_pos++] = '/';
        out_buf[write_pos++] = '/';
        memcpy(out_buf + write_pos, unc_server, unc_server_len);
        write_pos += unc_server_len;
        out_buf[write_pos++] = '/';
        memcpy(out_buf + write_pos, unc_share, unc_share_len);
        write_pos += unc_share_len;
        out_buf[write_pos++] = '/';
    } else if (prefix_len > 0u) {
        memcpy(out_buf + write_pos, prefix_buf, prefix_len);
        write_pos += prefix_len;
    }

    for (i = 0u; i < seg_count; i++) {
        if (i > 0u) {
            out_buf[write_pos++] = '/';
        }
        memcpy(out_buf + write_pos, segs[i].start, segs[i].len);
        write_pos += segs[i].len;
    }
    out_buf[write_pos] = '\0';

    free(segs);
    *out_canon = out_buf;
    return true;
}

static bool probe_readable_file(const char *candidate) {
    FILE *fp;
    if (candidate == NULL || candidate[0] == '\0') {
        return false;
    }
    fp = fopen(candidate, "rb");
    if (fp == NULL) {
        return false;
    }
    fclose(fp);
    return true;
}

static char *join_base_and_rel(const char *base, size_t base_len,
                               const char *rel, bool *out_oom) {
    size_t rel_len;
    char *out;

    if (out_oom != NULL) {
        *out_oom = false;
    }
    if (rel == NULL) {
        return NULL;
    }
    rel_len = strlen(rel);

    while (base != NULL && base_len > 0u) {
        if (base_len == 1u && path_is_sep(base[0])) {
            break;
        }
        if (base_len == 3u && isalpha((unsigned char)base[0]) &&
            base[1] == ':' && path_is_sep(base[2])) {
            break;
        }
        if (path_is_sep(base[base_len - 1u])) {
            base_len--;
            continue;
        }
        break;
    }

    if (base == NULL || base_len == 0u) {
        out = (char *)malloc(rel_len + 1u);
        if (out == NULL) {
            if (out_oom != NULL) {
                *out_oom = true;
            }
            return NULL;
        }
        if (rel_len > 0u) {
            memcpy(out, rel, rel_len);
        }
        out[rel_len] = '\0';
        return out;
    }

    if (base_len == 1u && path_is_sep(base[0])) {
        if (rel_len > SIZE_MAX - 2u) {
            if (out_oom != NULL) {
                *out_oom = true;
            }
            return NULL;
        }
        out = (char *)malloc(1u + rel_len + 1u);
        if (out == NULL) {
            if (out_oom != NULL) {
                *out_oom = true;
            }
            return NULL;
        }
        out[0] = '/';
        if (rel_len > 0u) {
            memcpy(out + 1u, rel, rel_len);
        }
        out[1u + rel_len] = '\0';
        return out;
    }

    if (base_len == 3u && isalpha((unsigned char)base[0]) &&
        base[1] == ':' && path_is_sep(base[2])) {
        if (rel_len > SIZE_MAX - 4u) {
            if (out_oom != NULL) {
                *out_oom = true;
            }
            return NULL;
        }
        out = (char *)malloc(3u + rel_len + 1u);
        if (out == NULL) {
            if (out_oom != NULL) {
                *out_oom = true;
            }
            return NULL;
        }
        out[0] = base[0];
        out[1] = ':';
        out[2] = '/';
        if (rel_len > 0u) {
            memcpy(out + 3u, rel, rel_len);
        }
        out[3u + rel_len] = '\0';
        return out;
    }

    if (base_len > SIZE_MAX - rel_len - 2u) {
        if (out_oom != NULL) {
            *out_oom = true;
        }
        return NULL;
    }
    out = (char *)malloc(base_len + 1u + rel_len + 1u);
    if (out == NULL) {
        if (out_oom != NULL) {
            *out_oom = true;
        }
        return NULL;
    }
    memcpy(out, base, base_len);
    out[base_len] = '/';
    if (rel_len > 0u) {
        memcpy(out + base_len + 1u, rel, rel_len);
    }
    out[base_len + 1u + rel_len] = '\0';
    return out;
}

static bool validate_and_extract_std_subpath(const char *raw_import,
                                             CompilerArena *arena,
                                             const char **out_subpath,
                                             bool *out_invalid,
                                             bool *out_oom) {
    size_t raw_len;
    char *norm;
    size_t i;
    const char *sub;
    const char *p;
    bool invalid = false;

    *out_subpath = NULL;
    *out_invalid = false;
    *out_oom = false;

    if (raw_import == NULL) {
        return false;
    }

    raw_len = strlen(raw_import);
    norm = (char *)malloc(raw_len + 1u);
    if (norm == NULL) {
        *out_oom = true;
        return false;
    }

    for (i = 0u; i < raw_len; i++) {
        norm[i] = (raw_import[i] == '\\') ? '/' : raw_import[i];
    }
    norm[raw_len] = '\0';

    if (raw_len < 4u || strncmp(norm, "std/", 4u) != 0) {
        free(norm);
        return false;
    }

    sub = norm + 4u;
    if (sub[0] == '\0' || sub[0] == '/') {
        invalid = true;
    } else {
        p = sub;
        while (*p != '\0') {
            size_t seg_len = 0u;
            while (p[seg_len] != '\0' && p[seg_len] != '/') {
                seg_len++;
            }
            if (seg_len == 0u) {
                invalid = true;
                break;
            }
            if ((seg_len == 1u && p[0] == '.') ||
                (seg_len == 2u && p[0] == '.' && p[1] == '.')) {
                invalid = true;
                break;
            }
            p += seg_len;
            if (*p == '/') {
                p++;
                if (*p == '\0') {
                    invalid = true;
                    break;
                }
            }
        }
    }

    if (invalid) {
        free(norm);
        *out_invalid = true;
        return true;
    }

    *out_subpath = arena_strdup(arena, sub);
    free(norm);
    return true;
}

static bool resolve_std_import_path(LoaderCtx *ctx,
                                    const char *importer_canon,
                                    const char *subpath,
                                    Span import_span,
                                    const char **out_canon) {
    size_t sub_len;
    char *std_key_buf;
    const char *std_key;
    const char *cached;
    const char *env_std;
    char *matched_cand = NULL;
    bool oom = false;
    bool drive_rel = false;
    size_t imp_dir_len = 0u;
    const char *last_sep = NULL;
    const char *p;
    size_t hop;

    *out_canon = NULL;
    sub_len = strlen(subpath);
    if (sub_len > SIZE_MAX - 5u) {
        diag_fatal(ctx->diag, "standard library import path is too long");
        return false;
    }

    std_key_buf = (char *)malloc(4u + sub_len + 1u);
    if (std_key_buf == NULL) {
        diag_fatal(ctx->diag, "out of memory resolving standard library module 'std/%s'", subpath);
        return false;
    }
    memcpy(std_key_buf, "std/", 4u);
    memcpy(std_key_buf + 4u, subpath, sub_len + 1u);
    std_key = arena_strdup(ctx->arena, std_key_buf);
    free(std_key_buf);

    cached = std_resolved_find(&ctx->resolved_std, std_key);
    if (cached != NULL) {
        *out_canon = cached;
        return true;
    }

    /* 1. NURA_STD_PATH/<subpath> */
    env_std = getenv("NURA_STD_PATH");
    if (env_std != NULL && env_std[0] != '\0') {
        char *cand = join_base_and_rel(env_std, strlen(env_std), subpath, &oom);
        if (oom) {
            diag_fatal(ctx->diag, "out of memory resolving standard library module 'std/%s'", subpath);
            return false;
        }
        if (probe_readable_file(cand)) {
            matched_cand = cand;
        } else {
            free(cand);
        }
    }

    /* 2. Upward walk 0..8 .. hops (9 probes) from importing file directory */
    if (matched_cand == NULL) {
        if (importer_canon != NULL) {
            for (p = importer_canon; *p != '\0'; p++) {
                if (path_is_sep(*p)) {
                    last_sep = p;
                }
            }
            if (last_sep != NULL) {
                imp_dir_len = (size_t)(last_sep - importer_canon) + 1u;
            }
        }

        for (hop = 0u; hop <= 8u; hop++) {
            size_t up_len = hop * 3u;
            size_t rel_len;
            char *rel_buf;
            char *cand;
            size_t k;

            if (up_len > SIZE_MAX - 4u - sub_len - 1u) {
                diag_fatal(ctx->diag, "standard library import path is too long");
                return false;
            }
            rel_len = up_len + 4u + sub_len;
            rel_buf = (char *)malloc(rel_len + 1u);
            if (rel_buf == NULL) {
                diag_fatal(ctx->diag, "out of memory resolving standard library module 'std/%s'", subpath);
                return false;
            }
            for (k = 0u; k < hop; k++) {
                memcpy(rel_buf + k * 3u, "../", 3u);
            }
            memcpy(rel_buf + up_len, "std/", 4u);
            memcpy(rel_buf + up_len + 4u, subpath, sub_len + 1u);

            cand = join_base_and_rel(importer_canon, imp_dir_len, rel_buf, &oom);
            free(rel_buf);
            if (oom) {
                diag_fatal(ctx->diag, "out of memory resolving standard library module 'std/%s'", subpath);
                return false;
            }
            if (probe_readable_file(cand)) {
                matched_cand = cand;
                break;
            }
            free(cand);
        }
    }

    /* 3. Current working directory: std/<subpath> */
    if (matched_cand == NULL) {
        char *cand = join_base_and_rel(NULL, 0u, std_key, &oom);
        if (oom) {
            diag_fatal(ctx->diag, "out of memory resolving standard library module 'std/%s'", subpath);
            return false;
        }
        if (probe_readable_file(cand)) {
            matched_cand = cand;
        } else {
            free(cand);
        }
    }

    /* 4. Executable directory: <exe_dir>/std/<subpath> then <exe_dir>/../std/<subpath> */
    if (matched_cand == NULL && ctx->exe_path != NULL && ctx->exe_path[0] != '\0') {
        const char *exe_last_sep = NULL;
        for (p = ctx->exe_path; *p != '\0'; p++) {
            if (path_is_sep(*p)) {
                exe_last_sep = p;
            }
        }
        if (exe_last_sep != NULL) {
            size_t exe_dir_len = (size_t)(exe_last_sep - ctx->exe_path) + 1u;
            char *cand = join_base_and_rel(ctx->exe_path, exe_dir_len, std_key, &oom);
            if (oom) {
                diag_fatal(ctx->diag, "out of memory resolving standard library module 'std/%s'", subpath);
                return false;
            }
            if (probe_readable_file(cand)) {
                matched_cand = cand;
            } else {
                free(cand);
            }

            if (matched_cand == NULL) {
                char *up_rel;
                if (sub_len > SIZE_MAX - 8u) {
                    diag_fatal(ctx->diag, "standard library import path is too long");
                    return false;
                }
                up_rel = (char *)malloc(7u + sub_len + 1u);
                if (up_rel == NULL) {
                    diag_fatal(ctx->diag, "out of memory resolving standard library module 'std/%s'", subpath);
                    return false;
                }
                memcpy(up_rel, "../std/", 7u);
                memcpy(up_rel + 7u, subpath, sub_len + 1u);
                cand = join_base_and_rel(ctx->exe_path, exe_dir_len, up_rel, &oom);
                free(up_rel);
                if (oom) {
                    diag_fatal(ctx->diag, "out of memory resolving standard library module 'std/%s'", subpath);
                    return false;
                }
                if (probe_readable_file(cand)) {
                    matched_cand = cand;
                } else {
                    free(cand);
                }
            }
        }
    }

    if (matched_cand == NULL) {
        diag_error(ctx->diag, import_span,
                   "could not resolve standard library module 'std/%s'", subpath);
        return false;
    }

    if (!normalize_path_to_arena(matched_cand, ctx->arena, out_canon, &drive_rel, &oom)) {
        free(matched_cand);
        if (oom) {
            diag_fatal(ctx->diag, "out of memory normalizing standard library path 'std/%s'", subpath);
        } else if (drive_rel) {
            diag_error(ctx->diag, import_span,
                       "drive-relative path for standard library module 'std/%s' is not supported",
                       subpath);
        } else {
            diag_error(ctx->diag, import_span,
                       "could not resolve standard library module 'std/%s'", subpath);
        }
        return false;
    }
    free(matched_cand);

    if (!std_resolved_add(&ctx->resolved_std, std_key, *out_canon)) {
        diag_fatal(ctx->diag, "out of memory recording resolved standard library module 'std/%s'",
                   subpath);
        return false;
    }
    return true;
}

static bool resolve_import_path(const char *importer_canon,
                                const char *import_raw,
                                CompilerArena *arena,
                                const char **out_canon,
                                bool *out_drive_relative,
                                bool *out_oom) {
    size_t import_len;
    size_t imp_dir_len = 0u;
    const char *last_sep = NULL;
    const char *p;
    char *joined;
    bool ok;

    *out_canon = NULL;
    if (out_drive_relative != NULL) {
        *out_drive_relative = false;
    }
    if (out_oom != NULL) {
        *out_oom = false;
    }

    if (import_raw == NULL || import_raw[0] == '\0') {
        return false;
    }

    /* Check for absolute or drive-letter prefixed import paths */
    if (path_is_sep(import_raw[0])) {
        return normalize_path_to_arena(import_raw, arena, out_canon,
                                       out_drive_relative, out_oom);
    }
    if (isalpha((unsigned char)import_raw[0]) && import_raw[1] == ':') {
        if (!path_is_sep(import_raw[2])) {
            if (out_drive_relative != NULL) {
                *out_drive_relative = true;
            }
            return false;
        }
        return normalize_path_to_arena(import_raw, arena, out_canon,
                                       out_drive_relative, out_oom);
    }

    /* Relative import: extract importer directory up to and including last separator */
    if (importer_canon != NULL) {
        for (p = importer_canon; *p != '\0'; p++) {
            if (path_is_sep(*p)) {
                last_sep = p;
            }
        }
        if (last_sep != NULL) {
            imp_dir_len = (size_t)(last_sep - importer_canon) + 1u;
        }
    }

    if (imp_dir_len == 0u) {
        return normalize_path_to_arena(import_raw, arena, out_canon,
                                       out_drive_relative, out_oom);
    }

    import_len = strlen(import_raw);
    if (imp_dir_len > SIZE_MAX - import_len - 1u) {
        if (out_oom != NULL) {
            *out_oom = true;
        }
        return false;
    }

    joined = (char *)malloc(imp_dir_len + import_len + 1u);
    if (joined == NULL) {
        if (out_oom != NULL) {
            *out_oom = true;
        }
        return false;
    }

    memcpy(joined, importer_canon, imp_dir_len);
    memcpy(joined + imp_dir_len, import_raw, import_len);
    joined[imp_dir_len + import_len] = '\0';

    ok = normalize_path_to_arena(joined, arena, out_canon,
                                 out_drive_relative, out_oom);
    free(joined);
    return ok;
}

static char *build_cycle_trace(const PathStack *stack, size_t cycle_start,
                               const char *target_canon) {
    size_t total_len = 0u;
    size_t i;
    char *buf;
    size_t pos = 0u;
    size_t target_len = strlen(target_canon);

    for (i = cycle_start; i < stack->count; i++) {
        size_t item_len = strlen(stack->items[i]);
        if (total_len > SIZE_MAX - item_len - 4u) {
            return NULL;
        }
        total_len += item_len + 4u; /* " -> " */
    }
    if (total_len > SIZE_MAX - target_len - 1u) {
        return NULL;
    }
    total_len += target_len;

    buf = (char *)malloc(total_len + 1u);
    if (buf == NULL) {
        return NULL;
    }

    for (i = cycle_start; i < stack->count; i++) {
        size_t item_len = strlen(stack->items[i]);
        memcpy(buf + pos, stack->items[i], item_len);
        pos += item_len;
        memcpy(buf + pos, " -> ", 4u);
        pos += 4u;
    }
    memcpy(buf + pos, target_canon, target_len);
    pos += target_len;
    buf[pos] = '\0';
    return buf;
}

/* ========================================================================= */
/* Recursive Loader (Cycle Detection, Deduplication, Post-Order Merge)       */
/* ========================================================================= */

static bool load_file_recursive(LoaderCtx *ctx, const char *canon_path,
                                bool is_root, Span import_span,
                                const char *import_raw) {
    size_t i;
    SourceFile *sf;
    TokenList tokens;
    Program *prog;
    bool pushed_stack = false;

    /* 1. Check active stack for import cycles */
    for (i = 0u; i < ctx->active_stack.count; i++) {
        if (path_equal(ctx->active_stack.items[i], canon_path)) {
            char *trace = build_cycle_trace(&ctx->active_stack, i, canon_path);
            diag_error(ctx->diag, import_span,
                       "circular import detected for '%s' (cycle: %s)",
                       (import_raw != NULL) ? import_raw : canon_path,
                       (trace != NULL) ? trace : canon_path);
            free(trace);
            ctx->had_error = true;
            return false;
        }
    }

    /* 2. Include-once deduplication */
    for (i = 0u; i < ctx->loaded->file_count; i++) {
        if (path_equal(ctx->loaded->canonical_paths[i], canon_path)) {
            return true;
        }
    }

    /* 3. Heap-allocate SourceFile so Span.file pointers remain stable */
    sf = (SourceFile *)malloc(sizeof(SourceFile));
    if (sf == NULL) {
        diag_fatal(ctx->diag, "out of memory allocating source file '%s'", canon_path);
        ctx->had_error = true;
        return false;
    }

    if (!source_file_read(sf, canon_path)) {
        free(sf);
        if (is_root) {
            diag_fatal(ctx->diag, "could not read source file '%s'", canon_path);
        } else {
            diag_error(ctx->diag, import_span,
                       "could not read imported file '%s'", canon_path);
        }
        ctx->had_error = true;
        return false;
    }
    sf->path = canon_path;

    if (!loaded_add_file(ctx->loaded, sf, canon_path)) {
        source_file_free(sf);
        free(sf);
        diag_fatal(ctx->diag, "out of memory recording loaded file '%s'", canon_path);
        ctx->had_error = true;
        return false;
    }

    /* 4. Lex and parse, immediately freeing TokenList */
    memset(&tokens, 0, sizeof(tokens));
    (void)lex_file(sf, ctx->arena, ctx->diag, &tokens);
    prog = parse_program(&tokens, ctx->arena, ctx->diag);
    token_list_free(&tokens);

    if (prog == NULL) {
        ctx->had_error = true;
        return false;
    }

    /* 5. Push onto active stack, recursively process imports, then pop */
    if (!path_stack_push(&ctx->active_stack, canon_path)) {
        diag_fatal(ctx->diag, "out of memory tracking import stack");
        ctx->had_error = true;
        return false;
    }
    pushed_stack = true;

    for (i = 0u; i < prog->decl_count; i++) {
        Decl *d = prog->decls[i];
        const char *target_canon = NULL;
        const char *std_subpath = NULL;
        bool std_invalid = false;
        bool drive_rel = false;
        bool oom = false;

        if (d == NULL || d->kind != DECL_IMPORT) {
            continue;
        }

        if (d->as.import_decl.path == NULL || d->as.import_decl.path_len == 0u) {
            diag_error(ctx->diag, d->span, "import path cannot be empty");
            ctx->had_error = true;
            continue;
        }
        if (strlen(d->as.import_decl.path) != d->as.import_decl.path_len) {
            diag_error(ctx->diag, d->span, "import path contains invalid NUL byte");
            ctx->had_error = true;
            continue;
        }

        if (validate_and_extract_std_subpath(d->as.import_decl.path, ctx->arena,
                                             &std_subpath, &std_invalid, &oom)) {
            if (std_invalid) {
                diag_error(ctx->diag, d->span,
                           "invalid standard library import path '%s'",
                           d->as.import_decl.path);
                ctx->had_error = true;
                continue;
            }
            if (!resolve_std_import_path(ctx, canon_path, std_subpath, d->span,
                                         &target_canon)) {
                ctx->had_error = true;
                continue;
            }
        } else if (oom) {
            diag_fatal(ctx->diag, "out of memory resolving import path '%s'",
                       d->as.import_decl.path);
            ctx->had_error = true;
            continue;
        } else if (!resolve_import_path(canon_path, d->as.import_decl.path, ctx->arena,
                                        &target_canon, &drive_rel, &oom)) {
            if (oom) {
                diag_fatal(ctx->diag, "out of memory resolving import path '%s'",
                           d->as.import_decl.path);
            } else if (drive_rel) {
                diag_error(ctx->diag, d->span,
                           "drive-relative import path '%s' is not supported",
                           d->as.import_decl.path);
            } else {
                diag_error(ctx->diag, d->span,
                           "invalid import path '%s'", d->as.import_decl.path);
            }
            ctx->had_error = true;
            continue;
        }

        (void)load_file_recursive(ctx, target_canon, false,
                                  d->span, d->as.import_decl.path);
    }

    if (pushed_stack) {
        path_stack_pop(&ctx->active_stack);
    }

    /* 6. Append non-import declarations in post-order */
    for (i = 0u; i < prog->decl_count; i++) {
        Decl *d = prog->decls[i];
        if (d == NULL || d->kind == DECL_IMPORT) {
            continue;
        }
        if (!decl_vec_push(&ctx->merged_decls, d)) {
            diag_fatal(ctx->diag, "out of memory collecting declarations");
            ctx->had_error = true;
            return false;
        }
    }

    return !ctx->had_error && !diag_has_errors(ctx->diag);
}

/* ========================================================================= */
/* Public Entry Points                                                       */
/* ========================================================================= */

bool nura_load_program(const char *entry_path, const char *exe_path,
                       CompilerArena *arena, DiagEngine *diag,
                       LoadedProgram *out_loaded) {
    LoaderCtx ctx;
    const char *entry_canon = NULL;
    bool drive_rel = false;
    bool oom = false;
    Span zero_span;
    Program *merged_prog;
    bool ok = false;

    if (out_loaded == NULL) {
        return false;
    }
    memset(out_loaded, 0, sizeof(*out_loaded));

    if (arena == NULL || diag == NULL || entry_path == NULL || entry_path[0] == '\0') {
        if (diag != NULL) {
            diag_fatal(diag, "could not read source file '%s'",
                       (entry_path != NULL) ? entry_path : "");
        }
        return false;
    }

    memset(&ctx, 0, sizeof(ctx));
    ctx.arena = arena;
    ctx.diag = diag;
    ctx.loaded = out_loaded;
    ctx.exe_path = exe_path;

    if (!normalize_path_to_arena(entry_path, arena, &entry_canon, &drive_rel, &oom)) {
        if (oom) {
            diag_fatal(diag, "out of memory normalizing entry path '%s'", entry_path);
        } else if (drive_rel) {
            diag_fatal(diag, "drive-relative path '%s' is not supported", entry_path);
        } else {
            diag_fatal(diag, "invalid source file path '%s'", entry_path);
        }
        goto cleanup;
    }

    memset(&zero_span, 0, sizeof(zero_span));
    (void)load_file_recursive(&ctx, entry_canon, true, zero_span, NULL);

    if (ctx.had_error || diag_has_errors(diag)) {
        goto cleanup;
    }

    merged_prog = (Program *)arena_alloc(arena, sizeof(Program));
    merged_prog->decl_count = ctx.merged_decls.count;
    if (ctx.merged_decls.count > 0u) {
        if (ctx.merged_decls.count > SIZE_MAX / sizeof(Decl *)) {
            diag_fatal(diag, "declaration count overflow");
            goto cleanup;
        }
        merged_prog->decls = (Decl **)arena_alloc(
            arena, ctx.merged_decls.count * sizeof(Decl *));
        memcpy(merged_prog->decls, ctx.merged_decls.items,
               ctx.merged_decls.count * sizeof(Decl *));
    } else {
        merged_prog->decls = NULL;
    }

    out_loaded->program = merged_prog;
    ok = true;

cleanup:
    path_stack_free(&ctx.active_stack);
    decl_vec_free(&ctx.merged_decls);
    std_resolved_free(&ctx.resolved_std);
    if (!ok) {
        loaded_program_free(out_loaded);
    }
    return ok;
}

void loaded_program_free(LoadedProgram *loaded) {
    size_t i;

    if (loaded == NULL) {
        return;
    }

    if (loaded->files != NULL) {
        for (i = 0u; i < loaded->file_count; i++) {
            if (loaded->files[i] != NULL) {
                source_file_free(loaded->files[i]);
                free(loaded->files[i]);
            }
        }
        free(loaded->files);
    }

    free((void *)loaded->canonical_paths);
    memset(loaded, 0, sizeof(*loaded));
}
