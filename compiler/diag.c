#include "nura.h"

/* ========================================================================= */
/* 1. Compiler Arena                                                         */
/* ========================================================================= */

void arena_init(CompilerArena *arena, size_t default_block_size) {
    if (arena == NULL) {
        return;
    }
    arena->head = NULL;
    arena->current = NULL;
    arena->default_block_size = (default_block_size == 0) ? 4096u : default_block_size;
}

void *arena_alloc(CompilerArena *arena, size_t size) {
    size_t align = sizeof(NuraMaxAlign);
    size_t req;
    size_t aligned;
    size_t block_cap;
    ArenaBlock *blk;
    void *ptr;

    if (arena == NULL) {
        fprintf(stderr, "error: internal compiler error (NULL arena)\n");
        exit(1);
    }

    req = (size == 0) ? align : size;
    if (req > SIZE_MAX - (align - 1u)) {
        fprintf(stderr, "error: arena allocation size overflow\n");
        exit(1);
    }
    aligned = ((req + align - 1u) / align) * align;

    if (arena->current != NULL && aligned <= arena->current->capacity - arena->current->used) {
        ptr = (unsigned char *)arena->current->data + arena->current->used;
        arena->current->used += aligned;
        memset(ptr, 0, aligned);
        return ptr;
    }

    block_cap = (arena->default_block_size == 0) ? 4096u : arena->default_block_size;
    if (block_cap < aligned) {
        block_cap = aligned;
    }
    if (block_cap > SIZE_MAX - sizeof(ArenaBlock)) {
        fprintf(stderr, "error: arena block allocation size overflow\n");
        exit(1);
    }

    blk = (ArenaBlock *)malloc(sizeof(ArenaBlock) + block_cap);
    if (blk == NULL) {
        fprintf(stderr, "error: out of memory allocating compiler arena block\n");
        exit(1);
    }

    blk->next = NULL;
    blk->capacity = block_cap;
    blk->used = aligned;

    if (arena->head == NULL) {
        arena->head = blk;
        arena->current = blk;
    } else {
        arena->current->next = blk;
        arena->current = blk;
    }

    ptr = (unsigned char *)blk->data;
    memset(ptr, 0, aligned);
    return ptr;
}

char *arena_strdup(CompilerArena *arena, const char *s) {
    if (s == NULL) {
        return NULL;
    }
    return arena_strndup(arena, s, strlen(s));
}

char *arena_strndup(CompilerArena *arena, const char *s, size_t len) {
    char *copy;

    if (s == NULL) {
        return NULL;
    }
    if (len > SIZE_MAX - 1u) {
        fprintf(stderr, "error: arena string length overflow\n");
        exit(1);
    }

    copy = (char *)arena_alloc(arena, len + 1u);
    if (len > 0) {
        memcpy(copy, s, len);
    }
    copy[len] = '\0';
    return copy;
}

void arena_free(CompilerArena *arena) {
    ArenaBlock *blk;

    if (arena == NULL) {
        return;
    }

    blk = arena->head;
    while (blk != NULL) {
        ArenaBlock *next = blk->next;
        free(blk);
        blk = next;
    }

    arena->head = NULL;
    arena->current = NULL;
    arena->default_block_size = 0;
}

/* ========================================================================= */
/* 2. Source File & Span                                                     */
/* ========================================================================= */

bool source_file_read(SourceFile *sf, const char *path) {
    FILE *fp;
    long raw_size;
    size_t len;
    char *buf;
    size_t total_read;
    size_t line_count;
    size_t *offsets;
    size_t line_idx;
    size_t i;

    if (sf == NULL) {
        return false;
    }
    memset(sf, 0, sizeof(*sf));

    if (path == NULL) {
        return false;
    }

    fp = fopen(path, "rb");
    if (fp == NULL) {
        return false;
    }

    if (fseek(fp, 0, SEEK_END) != 0) {
        fclose(fp);
        return false;
    }
    raw_size = ftell(fp);
    if (raw_size < 0) {
        fclose(fp);
        return false;
    }
    if (fseek(fp, 0, SEEK_SET) != 0) {
        fclose(fp);
        return false;
    }

    if ((unsigned long long)raw_size > (unsigned long long)(SIZE_MAX - 1u)) {
        fclose(fp);
        return false;
    }
    len = (size_t)raw_size;

    buf = (char *)malloc(len + 1u);
    if (buf == NULL) {
        fclose(fp);
        return false;
    }

    total_read = 0;
    while (total_read < len) {
        size_t n = fread(buf + total_read, 1u, len - total_read, fp);
        if (n == 0) {
            free(buf);
            fclose(fp);
            return false;
        }
        total_read += n;
    }
    buf[len] = '\0';
    fclose(fp);

    line_count = 1u;
    for (i = 0; i < len; i++) {
        if (buf[i] == '\n') {
            if (line_count == SIZE_MAX) {
                free(buf);
                return false;
            }
            line_count++;
        }
    }

    if (line_count > SIZE_MAX / sizeof(size_t)) {
        free(buf);
        return false;
    }

    offsets = (size_t *)malloc(line_count * sizeof(size_t));
    if (offsets == NULL) {
        free(buf);
        return false;
    }

    offsets[0] = 0;
    line_idx = 1u;
    for (i = 0; i < len; i++) {
        if (buf[i] == '\n') {
            offsets[line_idx++] = i + 1u;
        }
    }

    sf->path = path;
    sf->content = buf;
    sf->length = len;
    sf->line_offsets = offsets;
    sf->line_count = line_count;
    return true;
}

void source_file_free(SourceFile *sf) {
    if (sf == NULL) {
        return;
    }
    free(sf->content);
    free(sf->line_offsets);
    memset(sf, 0, sizeof(*sf));
}

void source_file_get_line(const SourceFile *sf, uint32_t line,
                          const char **out_start, size_t *out_len) {
    size_t start;
    size_t end;

    if (out_start != NULL) {
        *out_start = "";
    }
    if (out_len != NULL) {
        *out_len = 0;
    }
    if (sf == NULL || out_start == NULL || out_len == NULL) {
        return;
    }
    if (line == 0 || (size_t)line > sf->line_count ||
        sf->content == NULL || sf->line_offsets == NULL) {
        return;
    }

    start = sf->line_offsets[(size_t)line - 1u];
    end = ((size_t)line < sf->line_count) ? sf->line_offsets[(size_t)line] : sf->length;
    if (end > sf->length) {
        end = sf->length;
    }
    if (start > end) {
        start = end;
    }

    while (end > start && (sf->content[end - 1u] == '\n' || sf->content[end - 1u] == '\r')) {
        end--;
    }

    *out_start = sf->content + start;
    *out_len = end - start;
}

Span span_make(const SourceFile *file, size_t offset, size_t length,
               uint32_t line, uint32_t col) {
    Span s;
    s.file = file;
    s.offset = offset;
    s.length = (length > 0u) ? length : 1u;
    s.line = line;
    s.col = col;
    return s;
}

Span span_merge(Span start, Span end) {
    size_t s_len;
    size_t e_len;
    size_t s_end;
    size_t e_end;
    size_t max_end;
    Span first;

    if (start.file == NULL) {
        if (end.length == 0u) {
            end.length = 1u;
        }
        return end;
    }
    if (end.file == NULL || start.file != end.file) {
        if (start.length == 0u) {
            start.length = 1u;
        }
        return start;
    }

    s_len = (start.length > 0u) ? start.length : 1u;
    e_len = (end.length > 0u) ? end.length : 1u;

    s_end = (start.offset <= SIZE_MAX - s_len) ? (start.offset + s_len) : SIZE_MAX;
    e_end = (end.offset <= SIZE_MAX - e_len) ? (end.offset + e_len) : SIZE_MAX;

    first = (start.offset <= end.offset) ? start : end;
    max_end = (s_end >= e_end) ? s_end : e_end;
    first.length = (max_end > first.offset) ? (max_end - first.offset) : 1u;
    return first;
}

/* ========================================================================= */
/* 3. Diagnostic Engine                                                      */
/* ========================================================================= */

static size_t count_u32_digits(uint32_t n) {
    size_t digits = 1u;
    while (n >= 10u) {
        n /= 10u;
        digits++;
    }
    return digits;
}

static void print_spaces(FILE *out, size_t count) {
    size_t i;
    for (i = 0; i < count; i++) {
        fputc(' ', out);
    }
}

void diag_init(DiagEngine *diag, size_t max_errors) {
    if (diag == NULL) {
        return;
    }
    diag->error_count = 0;
    diag->max_errors = (max_errors == 0u) ? 20u : max_errors;
    diag->suppressed_notice_printed = false;
    diag->out = stderr;
}

void diag_error(DiagEngine *diag, Span span, const char *fmt, ...) {
    FILE *out;
    va_list ap;
    size_t w;
    const char *path;
    uint32_t col_display;
    const char *line_start;
    size_t line_len;
    size_t caret_col;
    size_t after_caret;
    size_t want_tildes;
    size_t tilde_count;
    size_t i;

    if (diag == NULL || fmt == NULL) {
        return;
    }

    out = (diag->out != NULL) ? diag->out : stderr;

    if (diag->error_count >= diag->max_errors) {
        if (!diag->suppressed_notice_printed) {
            fprintf(out, "note: too many errors emitted (limit %llu), stopping diagnostics\n",
                    (unsigned long long)diag->max_errors);
            diag->suppressed_notice_printed = true;
        }
        return;
    }

    diag->error_count++;

    fprintf(out, "error: ");
    va_start(ap, fmt);
    vfprintf(out, fmt, ap);
    va_end(ap);
    fputc('\n', out);

    if (span.file == NULL || span.line == 0u) {
        return;
    }

    w = count_u32_digits(span.line);
    path = (span.file->path != NULL) ? span.file->path : "<unknown>";
    col_display = (span.col > 0u) ? span.col : 1u;

    print_spaces(out, w);
    fprintf(out, " --> %s:%u:%u\n", path, (unsigned int)span.line, (unsigned int)col_display);

    print_spaces(out, w);
    fprintf(out, " |\n");

    source_file_get_line(span.file, span.line, &line_start, &line_len);
    fprintf(out, "%u | ", (unsigned int)span.line);
    for (i = 0; i < line_len; i++) {
        char ch = line_start[i];
        fputc((ch == '\0') ? ' ' : ch, out);
    }
    fputc('\n', out);

    print_spaces(out, w);
    fprintf(out, " | ");

    caret_col = (span.col > 1u) ? (size_t)(span.col - 1u) : 0u;
    if (caret_col > line_len) {
        caret_col = line_len;
    }

    for (i = 0; i < caret_col; i++) {
        fputc((line_start[i] == '\t') ? '\t' : ' ', out);
    }
    fputc('^', out);

    after_caret = (line_len > caret_col + 1u) ? (line_len - caret_col - 1u) : 0u;
    want_tildes = (span.length > 1u) ? (span.length - 1u) : 0u;
    tilde_count = (want_tildes < after_caret) ? want_tildes : after_caret;
    for (i = 0; i < tilde_count; i++) {
        fputc('~', out);
    }
    fputc('\n', out);
}

void diag_fatal(DiagEngine *diag, const char *fmt, ...) {
    FILE *out = (diag != NULL && diag->out != NULL) ? diag->out : stderr;
    va_list ap;

    if (diag != NULL) {
        diag->error_count++;
    }
    if (fmt == NULL) {
        return;
    }

    fprintf(out, "error: ");
    va_start(ap, fmt);
    vfprintf(out, fmt, ap);
    va_end(ap);
    fputc('\n', out);
}

size_t diag_error_count(const DiagEngine *diag) {
    return (diag != NULL) ? diag->error_count : 0u;
}

bool diag_has_errors(const DiagEngine *diag) {
    return (diag != NULL && diag->error_count > 0u);
}
