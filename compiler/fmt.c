#include "nura.h"

/* ========================================================================= */
/* Internal Buffers & Vectors                                                */
/* ========================================================================= */

typedef struct FmtBuf {
    char *data;
    size_t len;
    size_t cap;
    bool oom;
} FmtBuf;

static void fbuf_init(FmtBuf *b) {
    b->data = NULL;
    b->len = 0u;
    b->cap = 0u;
    b->oom = false;
}

static void fbuf_free(FmtBuf *b) {
    free(b->data);
    b->data = NULL;
    b->len = 0u;
    b->cap = 0u;
}

static bool fbuf_reserve(FmtBuf *b, size_t extra) {
    size_t needed;
    size_t new_cap;
    char *next;

    if (b->oom) {
        return false;
    }
    if (extra > SIZE_MAX - b->len - 1u) {
        b->oom = true;
        return false;
    }
    needed = b->len + extra + 1u;
    if (needed <= b->cap) {
        return true;
    }
    new_cap = (b->cap == 0u) ? 256u : b->cap;
    while (new_cap < needed) {
        if (new_cap > SIZE_MAX / 2u) {
            new_cap = needed;
            break;
        }
        new_cap *= 2u;
    }
    next = (char *)realloc(b->data, new_cap);
    if (next == NULL) {
        b->oom = true;
        return false;
    }
    b->data = next;
    b->cap = new_cap;
    return true;
}

static void fbuf_append_bytes(FmtBuf *b, const char *s, size_t len) {
    if (len == 0u || s == NULL) {
        return;
    }
    if (!fbuf_reserve(b, len)) {
        return;
    }
    memcpy(b->data + b->len, s, len);
    b->len += len;
    b->data[b->len] = '\0';
}

static void fbuf_append_char(FmtBuf *b, char ch) {
    if (!fbuf_reserve(b, 1u)) {
        return;
    }
    b->data[b->len++] = ch;
    b->data[b->len] = '\0';
}

static void fbuf_append_spaces(FmtBuf *b, size_t count) {
    size_t i;
    if (count == 0u) {
        return;
    }
    if (!fbuf_reserve(b, count)) {
        return;
    }
    for (i = 0u; i < count; i++) {
        b->data[b->len++] = ' ';
    }
    b->data[b->len] = '\0';
}

/* ========================================================================= */
/* Trivia-Preserving Token Scanner                                           */
/* ========================================================================= */

typedef enum FmtItemKind {
    FMT_TOK = 0,
    FMT_NEWLINE,
    FMT_LINE_COMMENT,
    FMT_BLOCK_COMMENT
} FmtItemKind;

typedef struct FmtItem {
    FmtItemKind kind;
    TokenKind tok_kind;
    const char *text;
    size_t len;
    bool is_inline;
    bool is_multiline;
} FmtItem;

typedef struct FmtItemVec {
    FmtItem *items;
    size_t count;
    size_t cap;
} FmtItemVec;

static void fvec_init(FmtItemVec *v) {
    v->items = NULL;
    v->count = 0u;
    v->cap = 0u;
}

static void fvec_free(FmtItemVec *v) {
    free(v->items);
    v->items = NULL;
    v->count = 0u;
    v->cap = 0u;
}

static bool fvec_push(FmtItemVec *v, FmtItem item) {
    if (v->count == v->cap) {
        size_t new_cap = (v->cap == 0u) ? 64u : (v->cap * 2u);
        FmtItem *next;
        if (v->cap > SIZE_MAX / 2u || new_cap > SIZE_MAX / sizeof(FmtItem)) {
            return false;
        }
        next = (FmtItem *)realloc(v->items, new_cap * sizeof(FmtItem));
        if (next == NULL) {
            return false;
        }
        v->items = next;
        v->cap = new_cap;
    }
    v->items[v->count++] = item;
    return true;
}

static bool fmt_is_ident_start(char c) {
    unsigned char uc = (unsigned char)c;
    return isalpha(uc) || c == '_';
}

static bool fmt_is_ident_continue(char c) {
    unsigned char uc = (unsigned char)c;
    return isalnum(uc) || c == '_';
}

static TokenKind fmt_lookup_keyword(const char *s, size_t len) {
    typedef struct KwEntry {
        const char *name;
        size_t len;
        TokenKind kind;
    } KwEntry;

    static const KwEntry keywords[] = {
        {"fn", 2u, TOK_KW_FN},
        {"extern", 6u, TOK_KW_EXTERN},
        {"struct", 6u, TOK_KW_STRUCT},
        {"enum", 4u, TOK_KW_ENUM},
        {"let", 3u, TOK_KW_LET},
        {"var", 3u, TOK_KW_VAR},
        {"if", 2u, TOK_KW_IF},
        {"else", 4u, TOK_KW_ELSE},
        {"while", 5u, TOK_KW_WHILE},
        {"for", 3u, TOK_KW_FOR},
        {"in", 2u, TOK_KW_IN},
        {"break", 5u, TOK_KW_BREAK},
        {"continue", 8u, TOK_KW_CONTINUE},
        {"return", 6u, TOK_KW_RETURN},
        {"arena", 5u, TOK_KW_ARENA},
        {"import", 6u, TOK_KW_IMPORT},
        {"as", 2u, TOK_KW_AS},
        {"true", 4u, TOK_KW_TRUE},
        {"false", 5u, TOK_KW_FALSE},
        {"null", 4u, TOK_KW_NULL}
    };

    size_t i;
    size_t count = sizeof(keywords) / sizeof(keywords[0]);
    for (i = 0u; i < count; i++) {
        if (keywords[i].len == len && memcmp(s, keywords[i].name, len) == 0) {
            return keywords[i].kind;
        }
    }
    return TOK_IDENT;
}

static bool fmt_normalize_block_comment(const char *raw, size_t raw_len,
                                        CompilerArena *arena,
                                        const char **out_text, size_t *out_len,
                                        bool *out_multiline) {
    FmtBuf b;
    size_t i = 0u;
    bool multiline = false;
    char *arena_copy;

    fbuf_init(&b);
    while (i < raw_len) {
        char ch = raw[i++];
        if (ch == '\r') {
            continue;
        }
        if (ch == '\n') {
            while (b.len > 0u && (b.data[b.len - 1u] == ' ' || b.data[b.len - 1u] == '\t')) {
                b.len--;
            }
            fbuf_append_char(&b, '\n');
            multiline = true;
            continue;
        }
        fbuf_append_char(&b, ch);
    }

    if (b.oom) {
        fbuf_free(&b);
        return false;
    }

    arena_copy = arena_strndup(arena, (b.data != NULL) ? b.data : "", b.len);
    *out_text = arena_copy;
    *out_len = b.len;
    *out_multiline = multiline;
    fbuf_free(&b);
    return true;
}

static bool fmt_scan(const SourceFile *sf, CompilerArena *arena, FmtItemVec *out_items) {
    const char *src = (sf->content != NULL) ? sf->content : "";
    size_t len = sf->length;
    size_t i = 0u;
    bool line_has_code = false;

    fvec_init(out_items);

    while (i < len) {
        char c = src[i];

        if (c == ' ' || c == '\t' || c == '\r') {
            i++;
            continue;
        }

        if (c == '\n') {
            FmtItem item;
            memset(&item, 0, sizeof(item));
            item.kind = FMT_NEWLINE;
            if (!fvec_push(out_items, item)) {
                fvec_free(out_items);
                return false;
            }
            i++;
            line_has_code = false;
            continue;
        }

        if (c == '/' && i + 1u < len && src[i + 1u] == '/') {
            size_t start = i;
            size_t end;
            FmtItem item;
            i += 2u;
            while (i < len && src[i] != '\n') {
                i++;
            }
            end = i;
            while (end > start + 2u &&
                   (src[end - 1u] == ' ' || src[end - 1u] == '\t' || src[end - 1u] == '\r')) {
                end--;
            }
            memset(&item, 0, sizeof(item));
            item.kind = FMT_LINE_COMMENT;
            item.text = src + start;
            item.len = end - start;
            item.is_inline = line_has_code;
            if (!fvec_push(out_items, item)) {
                fvec_free(out_items);
                return false;
            }
            line_has_code = true;
            continue;
        }

        if (c == '/' && i + 1u < len && src[i + 1u] == '*') {
            size_t start = i;
            size_t depth = 1u;
            const char *norm_text = NULL;
            size_t norm_len = 0u;
            bool multiline = false;
            FmtItem item;

            i += 2u;
            while (depth > 0u && i < len) {
                if (src[i] == '/' && i + 1u < len && src[i + 1u] == '*') {
                    depth++;
                    i += 2u;
                } else if (src[i] == '*' && i + 1u < len && src[i + 1u] == '/') {
                    depth--;
                    i += 2u;
                } else {
                    i++;
                }
            }
            if (!fmt_normalize_block_comment(src + start, i - start, arena,
                                             &norm_text, &norm_len, &multiline)) {
                fvec_free(out_items);
                return false;
            }
            memset(&item, 0, sizeof(item));
            item.kind = FMT_BLOCK_COMMENT;
            item.text = norm_text;
            item.len = norm_len;
            item.is_inline = line_has_code;
            item.is_multiline = multiline;
            if (!fvec_push(out_items, item)) {
                fvec_free(out_items);
                return false;
            }
            line_has_code = true;
            continue;
        }

        if (fmt_is_ident_start(c)) {
            size_t start = i++;
            FmtItem item;
            while (i < len && fmt_is_ident_continue(src[i])) {
                i++;
            }
            memset(&item, 0, sizeof(item));
            item.kind = FMT_TOK;
            item.tok_kind = fmt_lookup_keyword(src + start, i - start);
            item.text = src + start;
            item.len = i - start;
            if (!fvec_push(out_items, item)) {
                fvec_free(out_items);
                return false;
            }
            line_has_code = true;
            continue;
        }

        if (isdigit((unsigned char)c)) {
            size_t start = i;
            bool is_float = false;
            FmtItem item;

            if (c == '0' && i + 1u < len && (src[i + 1u] == 'x' || src[i + 1u] == 'X')) {
                i += 2u;
                while (i < len && isxdigit((unsigned char)src[i])) {
                    i++;
                }
            } else if (c == '0' && i + 1u < len && (src[i + 1u] == 'b' || src[i + 1u] == 'B')) {
                i += 2u;
                while (i < len && (src[i] == '0' || src[i] == '1')) {
                    i++;
                }
            } else {
                while (i < len && isdigit((unsigned char)src[i])) {
                    i++;
                }
                if (i + 1u < len && src[i] == '.' && isdigit((unsigned char)src[i + 1u])) {
                    is_float = true;
                    i++;
                    while (i < len && isdigit((unsigned char)src[i])) {
                        i++;
                    }
                }
                if (i < len && (src[i] == 'e' || src[i] == 'E')) {
                    is_float = true;
                    i++;
                    if (i < len && (src[i] == '+' || src[i] == '-')) {
                        i++;
                    }
                    while (i < len && isdigit((unsigned char)src[i])) {
                        i++;
                    }
                }
            }

            memset(&item, 0, sizeof(item));
            item.kind = FMT_TOK;
            item.tok_kind = is_float ? TOK_FLOAT_LIT : TOK_INT_LIT;
            item.text = src + start;
            item.len = i - start;
            if (!fvec_push(out_items, item)) {
                fvec_free(out_items);
                return false;
            }
            line_has_code = true;
            continue;
        }

        if (c == '"') {
            size_t start = i++;
            FmtItem item;
            while (i < len) {
                if (src[i] == '\\' && i + 1u < len) {
                    i += 2u;
                } else if (src[i] == '"') {
                    i++;
                    break;
                } else {
                    i++;
                }
            }
            memset(&item, 0, sizeof(item));
            item.kind = FMT_TOK;
            item.tok_kind = TOK_STR_LIT;
            item.text = src + start;
            item.len = i - start;
            if (!fvec_push(out_items, item)) {
                fvec_free(out_items);
                return false;
            }
            line_has_code = true;
            continue;
        }

        if (c == '\'') {
            size_t start = i++;
            FmtItem item;
            while (i < len) {
                if (src[i] == '\\' && i + 1u < len) {
                    i += 2u;
                } else if (src[i] == '\'') {
                    i++;
                    break;
                } else {
                    i++;
                }
            }
            memset(&item, 0, sizeof(item));
            item.kind = FMT_TOK;
            item.tok_kind = TOK_CHAR_LIT;
            item.text = src + start;
            item.len = i - start;
            if (!fvec_push(out_items, item)) {
                fvec_free(out_items);
                return false;
            }
            line_has_code = true;
            continue;
        }

        /* Operators and punctuation */
        {
            size_t start = i++;
            TokenKind kind = TOK_ERROR;
            FmtItem item;
            char next_c = (i < len) ? src[i] : '\0';

            switch (c) {
                case '+':
                    if (next_c == '=') { i++; kind = TOK_PLUS_EQ; }
                    else { kind = TOK_PLUS; }
                    break;
                case '-':
                    if (next_c == '=') { i++; kind = TOK_MINUS_EQ; }
                    else if (next_c == '>') { i++; kind = TOK_ARROW; }
                    else { kind = TOK_MINUS; }
                    break;
                case '*':
                    if (next_c == '=') { i++; kind = TOK_STAR_EQ; }
                    else { kind = TOK_STAR; }
                    break;
                case '/':
                    if (next_c == '=') { i++; kind = TOK_SLASH_EQ; }
                    else { kind = TOK_SLASH; }
                    break;
                case '%': kind = TOK_PERCENT; break;
                case '&':
                    if (next_c == '&') { i++; kind = TOK_AND; }
                    else { kind = TOK_AMP; }
                    break;
                case '|':
                    if (next_c == '|') { i++; kind = TOK_OR; }
                    else { kind = TOK_PIPE; }
                    break;
                case '^': kind = TOK_CARET; break;
                case '~': kind = TOK_TILDE; break;
                case '!':
                    if (next_c == '=') { i++; kind = TOK_NEQ; }
                    else { kind = TOK_BANG; }
                    break;
                case '=':
                    if (next_c == '=') { i++; kind = TOK_EQ; }
                    else { kind = TOK_ASSIGN; }
                    break;
                case '<':
                    if (next_c == '=') { i++; kind = TOK_LE; }
                    else if (next_c == '<') { i++; kind = TOK_SHL; }
                    else { kind = TOK_LT; }
                    break;
                case '>':
                    if (next_c == '=') { i++; kind = TOK_GE; }
                    else if (next_c == '>') { i++; kind = TOK_SHR; }
                    else { kind = TOK_GT; }
                    break;
                case '(': kind = TOK_LPAREN; break;
                case ')': kind = TOK_RPAREN; break;
                case '{': kind = TOK_LBRACE; break;
                case '}': kind = TOK_RBRACE; break;
                case '[': kind = TOK_LBRACKET; break;
                case ']': kind = TOK_RBRACKET; break;
                case ',': kind = TOK_COMMA; break;
                case ':':
                    if (next_c == ':') { i++; kind = TOK_COLON_COLON; }
                    else { kind = TOK_COLON; }
                    break;
                case ';': kind = TOK_SEMI; break;
                case '.':
                    if (next_c == '.') { i++; kind = TOK_DOT_DOT; }
                    else { kind = TOK_DOT; }
                    break;
                default:
                    fvec_free(out_items);
                    return false;
            }

            memset(&item, 0, sizeof(item));
            item.kind = FMT_TOK;
            item.tok_kind = kind;
            item.text = src + start;
            item.len = i - start;
            if (!fvec_push(out_items, item)) {
                fvec_free(out_items);
                return false;
            }
            line_has_code = true;
        }
    }

    return true;
}

/* ========================================================================= */
/* Context Stacks & Lookahead Helpers                                        */
/* ========================================================================= */

typedef enum BraceKind {
    BRACE_BLOCK = 0,
    BRACE_STRUCT_DECL,
    BRACE_ENUM_DECL,
    BRACE_STRUCT_LIT
} BraceKind;

typedef struct BraceFrame {
    BraceKind kind;
    bool is_single_line;
    size_t close_indent;
    size_t prev_block_indent;
    bool prev_stmt_cont;
    size_t prev_paren_cont;
    size_t prev_paren_base;
} BraceFrame;

typedef struct ParenFrame {
    bool is_multiline;
    bool saved_in_block_header;
    BraceKind saved_header_brace_kind;
    bool saved_saw_extern;
} ParenFrame;

typedef struct BraceStack {
    BraceFrame *items;
    size_t count;
    size_t cap;
} BraceStack;

typedef struct ParenStack {
    ParenFrame *items;
    size_t count;
    size_t cap;
} ParenStack;

static bool bstack_push(BraceStack *s, BraceFrame f) {
    if (s->count == s->cap) {
        size_t new_cap = (s->cap == 0u) ? 16u : (s->cap * 2u);
        BraceFrame *next;
        if (s->cap > SIZE_MAX / 2u || new_cap > SIZE_MAX / sizeof(BraceFrame)) {
            return false;
        }
        next = (BraceFrame *)realloc(s->items, new_cap * sizeof(BraceFrame));
        if (next == NULL) {
            return false;
        }
        s->items = next;
        s->cap = new_cap;
    }
    s->items[s->count++] = f;
    return true;
}

static bool pstack_push(ParenStack *s, ParenFrame f) {
    if (s->count == s->cap) {
        size_t new_cap = (s->cap == 0u) ? 16u : (s->cap * 2u);
        ParenFrame *next;
        if (s->cap > SIZE_MAX / 2u || new_cap > SIZE_MAX / sizeof(ParenFrame)) {
            return false;
        }
        next = (ParenFrame *)realloc(s->items, new_cap * sizeof(ParenFrame));
        if (next == NULL) {
            return false;
        }
        s->items = next;
        s->cap = new_cap;
    }
    s->items[s->count++] = f;
    return true;
}

static size_t find_matching_rbrace(const FmtItem *items, size_t count, size_t lbrace_idx) {
    size_t depth = 1u;
    size_t i;
    for (i = lbrace_idx + 1u; i < count; i++) {
        if (items[i].kind == FMT_TOK) {
            if (items[i].tok_kind == TOK_LBRACE) {
                depth++;
            } else if (items[i].tok_kind == TOK_RBRACE) {
                depth--;
                if (depth == 0u) {
                    return i;
                }
            }
        }
    }
    return count;
}

static bool is_empty_block(const FmtItem *items, size_t lbrace_idx, size_t rbrace_idx) {
    size_t i;
    for (i = lbrace_idx + 1u; i < rbrace_idx; i++) {
        if (items[i].kind == FMT_LINE_COMMENT || items[i].kind == FMT_BLOCK_COMMENT) {
            return false;
        }
        if (items[i].kind == FMT_TOK && items[i].tok_kind != TOK_SEMI) {
            return false;
        }
    }
    return true;
}

static bool is_single_line_struct_lit(const FmtItem *items, size_t lbrace_idx, size_t rbrace_idx) {
    size_t i;
    bool has_content = false;
    for (i = lbrace_idx + 1u; i < rbrace_idx; i++) {
        if (items[i].kind == FMT_NEWLINE || items[i].kind == FMT_LINE_COMMENT) {
            return false;
        }
        if (items[i].kind == FMT_BLOCK_COMMENT) {
            if (items[i].is_multiline) {
                return false;
            }
            has_content = true;
        }
        if (items[i].kind == FMT_TOK && items[i].tok_kind != TOK_SEMI) {
            has_content = true;
        }
    }
    return has_content;
}

static bool delim_has_newline(const FmtItem *items, size_t count, size_t open_idx,
                              TokenKind open_kind, TokenKind close_kind) {
    size_t depth = 1u;
    size_t i;
    bool saw_nl = false;
    for (i = open_idx + 1u; i < count; i++) {
        if (items[i].kind == FMT_NEWLINE) {
            saw_nl = true;
        } else if (items[i].kind == FMT_BLOCK_COMMENT && items[i].is_multiline) {
            saw_nl = true;
        } else if (items[i].kind == FMT_TOK) {
            if (items[i].tok_kind == open_kind) {
                depth++;
            } else if (items[i].tok_kind == close_kind) {
                depth--;
                if (depth == 0u) {
                    return saw_nl;
                }
            }
        }
    }
    return saw_nl;
}

static bool is_trailing_comma_before_rbrace(const FmtItem *items, size_t comma_idx,
                                            size_t rbrace_idx) {
    size_t i;
    for (i = comma_idx + 1u; i < rbrace_idx; i++) {
        if (items[i].kind == FMT_TOK && items[i].tok_kind != TOK_SEMI) {
            return false;
        }
        if (items[i].kind == FMT_LINE_COMMENT || items[i].kind == FMT_BLOCK_COMMENT) {
            return false;
        }
    }
    return true;
}

static bool next_is_else_after_rbrace(const FmtItem *items, size_t count, size_t rbrace_idx,
                                      size_t *out_else_idx) {
    size_t i;
    for (i = rbrace_idx + 1u; i < count; i++) {
        if (items[i].kind == FMT_NEWLINE) {
            continue;
        }
        if (items[i].kind == FMT_TOK && items[i].tok_kind == TOK_SEMI) {
            continue;
        }
        if (items[i].kind == FMT_TOK && items[i].tok_kind == TOK_KW_ELSE) {
            *out_else_idx = i;
            return true;
        }
        return false;
    }
    return false;
}

static bool item_is_at_eol(const FmtItem *items, size_t count, size_t idx) {
    size_t i;
    for (i = idx + 1u; i < count; i++) {
        if (items[i].kind == FMT_NEWLINE) {
            return true;
        }
        if (items[i].kind == FMT_TOK && items[i].tok_kind == TOK_SEMI) {
            continue;
        }
        return false;
    }
    return true;
}

static bool is_unary_prev_tok(TokenKind prev) {
    switch (prev) {
        case TOK_EOF:
        case TOK_NEWLINE:
        case TOK_LPAREN:
        case TOK_LBRACKET:
        case TOK_LBRACE:
        case TOK_COMMA:
        case TOK_COLON:
        case TOK_SEMI:
        case TOK_ARROW:
        case TOK_DOT_DOT:
        case TOK_RBRACE:
        case TOK_KW_RETURN:
        case TOK_KW_AS:
        case TOK_KW_IN:
        case TOK_KW_IF:
        case TOK_KW_WHILE:
        case TOK_KW_ELSE:
        case TOK_ASSIGN:
        case TOK_PLUS_EQ:
        case TOK_MINUS_EQ:
        case TOK_STAR_EQ:
        case TOK_SLASH_EQ:
        case TOK_PLUS:
        case TOK_MINUS:
        case TOK_STAR:
        case TOK_SLASH:
        case TOK_PERCENT:
        case TOK_AMP:
        case TOK_PIPE:
        case TOK_CARET:
        case TOK_TILDE:
        case TOK_BANG:
        case TOK_LT:
        case TOK_LE:
        case TOK_GT:
        case TOK_GE:
        case TOK_EQ:
        case TOK_NEQ:
        case TOK_AND:
        case TOK_OR:
        case TOK_SHL:
        case TOK_SHR:
            return true;
        default:
            return false;
    }
}

static bool is_stmt_cont_trigger(TokenKind tok) {
    switch (tok) {
        case TOK_ASSIGN:
        case TOK_PLUS_EQ:
        case TOK_MINUS_EQ:
        case TOK_STAR_EQ:
        case TOK_SLASH_EQ:
        case TOK_PLUS:
        case TOK_MINUS:
        case TOK_STAR:
        case TOK_SLASH:
        case TOK_PERCENT:
        case TOK_AMP:
        case TOK_PIPE:
        case TOK_CARET:
        case TOK_SHL:
        case TOK_SHR:
        case TOK_LT:
        case TOK_LE:
        case TOK_GT:
        case TOK_GE:
        case TOK_EQ:
        case TOK_NEQ:
        case TOK_AND:
        case TOK_OR:
        case TOK_ARROW:
        case TOK_COLON:
        case TOK_DOT:
        case TOK_DOT_DOT:
        case TOK_KW_AS:
            return true;
        default:
            return false;
    }
}

static bool is_tight_after_inline_comment(TokenKind k) {
    switch (k) {
        case TOK_RPAREN:
        case TOK_RBRACKET:
        case TOK_COMMA:
        case TOK_COLON:
        case TOK_DOT:
        case TOK_COLON_COLON:
        case TOK_DOT_DOT:
        case TOK_SEMI:
            return true;
        default:
            return false;
    }
}

static bool need_space_before_tok(TokenKind prev_tok, TokenKind cur_tok,
                                  bool prev_was_unary, bool prev_was_type_rbracket,
                                  bool prev_was_block_comment) {
    if (prev_was_block_comment) {
        return !is_tight_after_inline_comment(cur_tok);
    }

    if (cur_tok == TOK_RPAREN || cur_tok == TOK_RBRACKET ||
        cur_tok == TOK_COMMA || cur_tok == TOK_COLON ||
        cur_tok == TOK_DOT || cur_tok == TOK_COLON_COLON ||
        cur_tok == TOK_DOT_DOT) {
        return false;
    }

    if (prev_tok == TOK_LPAREN || prev_tok == TOK_LBRACKET ||
        prev_tok == TOK_DOT || prev_tok == TOK_COLON_COLON ||
        prev_tok == TOK_DOT_DOT) {
        return false;
    }

    if (prev_was_unary) {
        return false;
    }

    if (prev_tok == TOK_RBRACKET && prev_was_type_rbracket) {
        return false;
    }

    if (cur_tok == TOK_LPAREN || cur_tok == TOK_LBRACKET) {
        if (prev_tok == TOK_IDENT || prev_tok == TOK_RPAREN || prev_tok == TOK_RBRACKET) {
            return false;
        }
        return true;
    }

    return true;
}

/* ========================================================================= */
/* Core Formatter                                                            */
/* ========================================================================= */

bool fmt_format_source(const SourceFile *sf, CompilerArena *arena,
                       char **out_buf, size_t *out_len) {
    FmtItemVec vec;
    FmtBuf out;
    BraceStack bstack;
    ParenStack pstack;
    size_t i = 0u;
    size_t block_indent = 0u;
    size_t paren_cont_indent = 0u;
    size_t paren_base = 0u;
    size_t cur_line_indent = 0u;
    bool stmt_cont = false;
    bool line_start = true;
    bool has_emitted_any = false;
    bool suppress_leading_newlines = false;
    bool pending_semi_newline = false;
    size_t pending_newlines = 0u;
    TokenKind last_sig_tok = TOK_EOF;
    TokenKind last_line_tok = TOK_EOF;
    bool last_was_block_comment = false;
    bool last_tok_was_unary = false;
    bool last_tok_was_type_rbracket = false;
    bool in_type_pos = false;
    bool in_block_header = false;
    BraceKind header_brace_kind = BRACE_BLOCK;
    bool saw_extern = false;
    bool ok = false;

    if (sf == NULL || arena == NULL || out_buf == NULL || out_len == NULL) {
        return false;
    }

    *out_buf = NULL;
    *out_len = 0u;
    fbuf_init(&out);
    memset(&bstack, 0, sizeof(bstack));
    memset(&pstack, 0, sizeof(pstack));

    if (!fmt_scan(sf, arena, &vec)) {
        goto cleanup;
    }

    while (i < vec.count) {
        const FmtItem *it = &vec.items[i];

        if (it->kind == FMT_NEWLINE) {
            if (has_emitted_any && !suppress_leading_newlines) {
                pending_newlines++;
            }
            if (!line_start) {
                /* Defer actual '\n' emission until we know whether next is '}' or EOF,
                   or emit single '\n' now and track pending_newlines for blank lines. */
                fbuf_append_char(&out, '\n');
                line_start = true;
                pending_newlines = 1u;
                last_was_block_comment = false;
                last_line_tok = TOK_EOF;
                last_tok_was_unary = false;
                last_tok_was_type_rbracket = false;
                pending_semi_newline = false;

                if (pstack.count == paren_base && !is_stmt_cont_trigger(last_sig_tok)) {
                    last_sig_tok = TOK_EOF;
                    stmt_cont = false;
                } else if (pstack.count == paren_base && is_stmt_cont_trigger(last_sig_tok)) {
                    stmt_cont = true;
                }
            } else {
                pending_semi_newline = false;
            }
            i++;
            continue;
        }

        if (it->kind == FMT_TOK && it->tok_kind == TOK_SEMI) {
            if (!line_start) {
                pending_semi_newline = true;
            }
            i++;
            continue;
        }

        if (it->kind == FMT_LINE_COMMENT) {
            if (it->is_inline && !line_start) {
                fbuf_append_spaces(&out, 2u);
                fbuf_append_bytes(&out, it->text, it->len);
                has_emitted_any = true;
                pending_semi_newline = false;
                last_was_block_comment = false;
            } else {
                if (has_emitted_any && !suppress_leading_newlines && pending_newlines >= 2u) {
                    fbuf_append_char(&out, '\n');
                }
                if (!line_start) {
                    fbuf_append_char(&out, '\n');
                }
                cur_line_indent = block_indent + paren_cont_indent + (stmt_cont ? 1u : 0u);
                fbuf_append_spaces(&out, cur_line_indent * 4u);
                fbuf_append_bytes(&out, it->text, it->len);
                line_start = false;
                has_emitted_any = true;
                suppress_leading_newlines = false;
                pending_newlines = 0u;
                pending_semi_newline = false;
                last_was_block_comment = false;
            }
            i++;
            continue;
        }

        if (it->kind == FMT_BLOCK_COMMENT) {
            if (it->is_inline && !line_start) {
                if (item_is_at_eol(vec.items, vec.count, i)) {
                    fbuf_append_spaces(&out, 2u);
                } else if (last_line_tok != TOK_LPAREN && last_line_tok != TOK_LBRACKET) {
                    fbuf_append_char(&out, ' ');
                }
                fbuf_append_bytes(&out, it->text, it->len);
                has_emitted_any = true;
                pending_semi_newline = false;
                last_was_block_comment = true;
            } else {
                if (has_emitted_any && !suppress_leading_newlines && pending_newlines >= 2u) {
                    fbuf_append_char(&out, '\n');
                }
                if (!line_start) {
                    fbuf_append_char(&out, '\n');
                }
                cur_line_indent = block_indent + paren_cont_indent + (stmt_cont ? 1u : 0u);
                fbuf_append_spaces(&out, cur_line_indent * 4u);
                fbuf_append_bytes(&out, it->text, it->len);
                line_start = false;
                has_emitted_any = true;
                suppress_leading_newlines = false;
                pending_newlines = 0u;
                pending_semi_newline = false;
                last_was_block_comment = true;
            }
            i++;
            continue;
        }

        /* FMT_TOK (non-semi) */
        {
            TokenKind tk = it->tok_kind;

            /* Handle closing brace '}' */
            if (tk == TOK_RBRACE) {
                BraceFrame popped;
                bool have_frame = false;

                pending_semi_newline = false;
                if (bstack.count > 0u) {
                    popped = bstack.items[--bstack.count];
                    have_frame = true;
                } else {
                    memset(&popped, 0, sizeof(popped));
                }

                if (have_frame && popped.is_single_line) {
                    if (!line_start) {
                        fbuf_append_char(&out, ' ');
                    } else {
                        cur_line_indent = block_indent + paren_cont_indent + (stmt_cont ? 1u : 0u);
                        fbuf_append_spaces(&out, cur_line_indent * 4u);
                    }
                    fbuf_append_char(&out, '}');
                } else {
                    size_t rbrace_indent = have_frame ? popped.close_indent
                                                      : ((block_indent > 0u) ? (block_indent - 1u) : 0u);
                    if (!line_start) {
                        fbuf_append_char(&out, '\n');
                    }
                    /* Suppress blank lines immediately before '}' */
                    cur_line_indent = rbrace_indent;
                    fbuf_append_spaces(&out, rbrace_indent * 4u);
                    fbuf_append_char(&out, '}');
                    if (have_frame) {
                        block_indent = popped.prev_block_indent;
                        stmt_cont = popped.prev_stmt_cont;
                        paren_cont_indent = popped.prev_paren_cont;
                        paren_base = popped.prev_paren_base;
                    } else {
                        if (block_indent > 0u) {
                            block_indent--;
                        }
                        stmt_cont = false;
                    }
                }

                line_start = false;
                has_emitted_any = true;
                suppress_leading_newlines = false;
                pending_newlines = 0u;
                last_sig_tok = TOK_RBRACE;
                last_line_tok = TOK_RBRACE;
                last_was_block_comment = false;
                last_tok_was_unary = false;
                last_tok_was_type_rbracket = false;
                in_type_pos = false;

                /* Keep `} else` on the same line if no comment intervenes */
                {
                    size_t else_idx = 0u;
                    if (next_is_else_after_rbrace(vec.items, vec.count, i, &else_idx)) {
                        i = else_idx;
                        continue;
                    }
                }

                i++;
                continue;
            }

            /* Handle semicolon line break between statements on one source line */
            if (pending_semi_newline && !line_start) {
                fbuf_append_char(&out, '\n');
                line_start = true;
                pending_newlines = 1u;
                pending_semi_newline = false;
                last_was_block_comment = false;
                last_line_tok = TOK_EOF;
                last_tok_was_unary = false;
                last_tok_was_type_rbracket = false;
                stmt_cont = false;
                if (pstack.count == paren_base) {
                    last_sig_tok = TOK_EOF;
                }
            }

            /* Handle opening brace '{' */
            if (tk == TOK_LBRACE) {
                size_t rbrace_idx = find_matching_rbrace(vec.items, vec.count, i);
                bool empty_blk = is_empty_block(vec.items, i, rbrace_idx);
                bool single_lit = (!empty_blk && !in_block_header && last_sig_tok == TOK_IDENT &&
                                   is_single_line_struct_lit(vec.items, i, rbrace_idx));
                BraceKind bkind = in_block_header ? header_brace_kind
                                  : ((last_sig_tok == TOK_IDENT) ? BRACE_STRUCT_LIT : BRACE_BLOCK);

                if (line_start) {
                    if (has_emitted_any && !suppress_leading_newlines && pending_newlines >= 2u) {
                        fbuf_append_char(&out, '\n');
                    }
                    cur_line_indent = block_indent + paren_cont_indent + (stmt_cont ? 1u : 0u);
                    fbuf_append_spaces(&out, cur_line_indent * 4u);
                } else {
                    fbuf_append_char(&out, ' ');
                }
                fbuf_append_char(&out, '{');

                in_block_header = false;
                header_brace_kind = BRACE_BLOCK;
                saw_extern = false;
                in_type_pos = false;
                has_emitted_any = true;
                pending_newlines = 0u;
                last_was_block_comment = false;
                last_tok_was_unary = false;
                last_tok_was_type_rbracket = false;

                if (empty_blk) {
                    fbuf_append_char(&out, '}');
                    line_start = false;
                    suppress_leading_newlines = false;
                    last_sig_tok = TOK_RBRACE;
                    last_line_tok = TOK_RBRACE;
                    {
                        size_t else_idx = 0u;
                        if (next_is_else_after_rbrace(vec.items, vec.count, rbrace_idx, &else_idx)) {
                            i = else_idx;
                        } else {
                            i = rbrace_idx + 1u;
                        }
                    }
                    continue;
                }

                {
                    BraceFrame bf;
                    bf.kind = bkind;
                    bf.is_single_line = single_lit;
                    bf.close_indent = (bkind == BRACE_STRUCT_LIT) ? cur_line_indent
                                                                  : (block_indent + paren_cont_indent);
                    bf.prev_block_indent = block_indent;
                    bf.prev_stmt_cont = (bkind == BRACE_STRUCT_LIT) ? stmt_cont : false;
                    bf.prev_paren_cont = paren_cont_indent;
                    bf.prev_paren_base = paren_base;
                    if (!bstack_push(&bstack, bf)) {
                        goto cleanup;
                    }

                    if (single_lit) {
                        fbuf_append_char(&out, ' ');
                        line_start = false;
                        suppress_leading_newlines = false;
                        last_sig_tok = TOK_LBRACE;
                        last_line_tok = TOK_LBRACE;
                        i++;
                        continue;
                    }

                    /* Multi-line block */
                    stmt_cont = false;
                    paren_cont_indent = 0u;
                    paren_base = pstack.count;
                    line_start = false;
                    last_sig_tok = TOK_LBRACE;
                    last_line_tok = TOK_LBRACE;

                    /* Preserve an inline trailing comment on the '{' line before newline */
                    if (i + 1u < vec.count) {
                        const FmtItem *nxt = &vec.items[i + 1u];
                        if (nxt->kind == FMT_LINE_COMMENT && nxt->is_inline) {
                            fbuf_append_spaces(&out, 2u);
                            fbuf_append_bytes(&out, nxt->text, nxt->len);
                            i++;
                        } else if (nxt->kind == FMT_BLOCK_COMMENT && nxt->is_inline &&
                                   item_is_at_eol(vec.items, vec.count, i + 1u)) {
                            fbuf_append_spaces(&out, 2u);
                            fbuf_append_bytes(&out, nxt->text, nxt->len);
                            i++;
                        }
                    }

                    fbuf_append_char(&out, '\n');
                    block_indent = bf.close_indent + 1u;
                    line_start = true;
                    suppress_leading_newlines = true;
                    pending_newlines = 0u;
                    last_line_tok = TOK_EOF;
                    i++;
                    continue;
                }
            }

            /* Strip trailing comma inside single-line struct literal */
            if (tk == TOK_COMMA && bstack.count > 0u) {
                const BraceFrame *top = &bstack.items[bstack.count - 1u];
                if (top->kind == BRACE_STRUCT_LIT && top->is_single_line) {
                    size_t rb = find_matching_rbrace(vec.items, vec.count, i);
                    if (is_trailing_comma_before_rbrace(vec.items, i, rb)) {
                        i++;
                        continue;
                    }
                }
            }

            /* Handle closing ')' or ']' indentation BEFORE emitting the delimiter */
            if (tk == TOK_RPAREN || tk == TOK_RBRACKET) {
                if (pstack.count > 0u) {
                    ParenFrame pf = pstack.items[--pstack.count];
                    if (pf.is_multiline && paren_cont_indent > 0u) {
                        paren_cont_indent--;
                    }
                    in_block_header = pf.saved_in_block_header;
                    header_brace_kind = pf.saved_header_brace_kind;
                    saw_extern = pf.saved_saw_extern;
                }
            }

            /* Emit indentation or horizontal spacing before this token */
            if (line_start) {
                if (has_emitted_any && !suppress_leading_newlines && pending_newlines >= 2u) {
                    fbuf_append_char(&out, '\n');
                }
                cur_line_indent = block_indent + paren_cont_indent + (stmt_cont ? 1u : 0u);
                fbuf_append_spaces(&out, cur_line_indent * 4u);
            } else if (last_line_tok == TOK_LBRACE &&
                       bstack.count > 0u && bstack.items[bstack.count - 1u].is_single_line) {
                /* Space already emitted after '{' of single-line struct literal */
            } else {
                if (need_space_before_tok(last_line_tok, tk, last_tok_was_unary,
                                          last_tok_was_type_rbracket, last_was_block_comment)) {
                    fbuf_append_char(&out, ' ');
                }
            }

            /* Emit token text */
            fbuf_append_bytes(&out, it->text, it->len);
            line_start = false;
            has_emitted_any = true;
            suppress_leading_newlines = false;
            pending_newlines = 0u;
            last_was_block_comment = false;

            /* Determine unary status of this token */
            if (tk == TOK_BANG || tk == TOK_TILDE) {
                last_tok_was_unary = true;
            } else if (tk == TOK_STAR) {
                last_tok_was_unary = in_type_pos || is_unary_prev_tok(last_sig_tok);
            } else if (tk == TOK_MINUS || tk == TOK_AMP) {
                last_tok_was_unary = is_unary_prev_tok(last_sig_tok);
            } else {
                last_tok_was_unary = false;
            }

            /* Track type-position RBRACKET before updating in_type_pos */
            last_tok_was_type_rbracket = (tk == TOK_RBRACKET && in_type_pos);

            /* Update in_type_pos */
            if (tk == TOK_ARROW || tk == TOK_KW_AS) {
                in_type_pos = true;
            } else if (tk == TOK_COLON) {
                bool in_struct_lit = (bstack.count > 0u &&
                                      bstack.items[bstack.count - 1u].kind == BRACE_STRUCT_LIT);
                if (!in_struct_lit) {
                    in_type_pos = true;
                }
            } else if (in_type_pos) {
                if (tk != TOK_STAR && tk != TOK_LBRACKET && tk != TOK_RBRACKET && tk != TOK_INT_LIT) {
                    in_type_pos = false;
                }
            }

            /* Update block header tracking & paren stack */
            if (tk == TOK_LPAREN || tk == TOK_LBRACKET) {
                bool ml = delim_has_newline(vec.items, vec.count, i, tk,
                                            (tk == TOK_LPAREN) ? TOK_RPAREN : TOK_RBRACKET);
                ParenFrame pf;
                pf.is_multiline = ml;
                pf.saved_in_block_header = in_block_header;
                pf.saved_header_brace_kind = header_brace_kind;
                pf.saved_saw_extern = saw_extern;
                if (!pstack_push(&pstack, pf)) {
                    goto cleanup;
                }
                if (ml) {
                    paren_cont_indent++;
                }
                in_block_header = false;
                header_brace_kind = BRACE_BLOCK;
                saw_extern = false;
            } else if (tk == TOK_KW_EXTERN) {
                saw_extern = true;
            } else if (tk == TOK_KW_FN) {
                if (saw_extern) {
                    saw_extern = false;
                } else {
                    in_block_header = true;
                    header_brace_kind = BRACE_BLOCK;
                }
            } else if (tk == TOK_KW_STRUCT) {
                in_block_header = true;
                header_brace_kind = BRACE_STRUCT_DECL;
            } else if (tk == TOK_KW_ENUM) {
                in_block_header = true;
                header_brace_kind = BRACE_ENUM_DECL;
            } else if (tk == TOK_KW_IF || tk == TOK_KW_ELSE ||
                       tk == TOK_KW_WHILE || tk == TOK_KW_FOR || tk == TOK_KW_ARENA) {
                in_block_header = true;
                header_brace_kind = BRACE_BLOCK;
            }

            last_sig_tok = tk;
            last_line_tok = tk;
            i++;
        }
    }

    if (out.oom) {
        goto cleanup;
    }

    /* Strip any trailing blank lines at EOF and guarantee a single trailing '\n' for non-empty output */
    while (out.len > 0u && out.data[out.len - 1u] == '\n') {
        out.len--;
    }
    if (out.len > 0u) {
        fbuf_append_char(&out, '\n');
        if (out.oom) {
            goto cleanup;
        }
    }

    *out_buf = arena_strndup(arena, (out.data != NULL) ? out.data : "", out.len);
    *out_len = out.len;
    ok = true;

cleanup:
    free(bstack.items);
    free(pstack.items);
    fvec_free(&vec);
    fbuf_free(&out);
    return ok;
}

/* ========================================================================= */
/* CLI Entrypoint                                                            */
/* ========================================================================= */

static bool fmt_syntax_gate(const SourceFile *sf, CompilerArena *arena, DiagEngine *diag) {
    TokenList tokens;
    Program *prog;
    bool lex_ok;

    memset(&tokens, 0, sizeof(tokens));
    lex_ok = lex_file(sf, arena, diag, &tokens);
    prog = parse_program(&tokens, arena, diag);
    token_list_free(&tokens);

    if (!lex_ok || prog == NULL || diag_has_errors(diag)) {
        return false;
    }
    return true;
}

int fmt_run_cli(const char *const *files, size_t file_count, FmtMode mode) {
    size_t idx;
    bool any_failed = false;
    bool any_needs_fmt = false;

    if (files == NULL || file_count == 0u) {
        return 1;
    }
    if (mode == FMT_STDOUT && file_count != 1u) {
        return 1;
    }

    for (idx = 0u; idx < file_count; idx++) {
        const char *path = files[idx];
        SourceFile sf;
        CompilerArena arena;
        DiagEngine diag;
        char *formatted = NULL;
        size_t formatted_len = 0u;
        bool differs;

        memset(&sf, 0, sizeof(sf));
        arena_init(&arena, 0u);
        diag_init(&diag, 0u);

        if (!source_file_read(&sf, path)) {
            diag_fatal(&diag, "could not read source file '%s'", path);
            source_file_free(&sf);
            arena_free(&arena);
            if (mode == FMT_CHECK) {
                any_failed = true;
                continue;
            }
            return 1;
        }

        if (!fmt_syntax_gate(&sf, &arena, &diag)) {
            source_file_free(&sf);
            arena_free(&arena);
            if (mode == FMT_CHECK) {
                any_failed = true;
                continue;
            }
            return 1;
        }

        if (!fmt_format_source(&sf, &arena, &formatted, &formatted_len)) {
            diag_fatal(&diag, "failed formatting '%s'", path);
            source_file_free(&sf);
            arena_free(&arena);
            if (mode == FMT_CHECK) {
                any_failed = true;
                continue;
            }
            return 1;
        }

        differs = (formatted_len != sf.length) ||
                  (formatted_len > 0u && memcmp(formatted, sf.content, formatted_len) != 0);

        if (mode == FMT_STDOUT) {
            if (formatted_len > 0u && fwrite(formatted, 1u, formatted_len, stdout) != formatted_len) {
                diag_fatal(&diag, "failed writing formatted output to stdout");
                source_file_free(&sf);
                arena_free(&arena);
                return 1;
            }
            if (fflush(stdout) != 0) {
                diag_fatal(&diag, "failed flushing stdout");
                source_file_free(&sf);
                arena_free(&arena);
                return 1;
            }
        } else if (mode == FMT_CHECK) {
            if (differs) {
                printf("needs formatting: %s\n", path);
                (void)fflush(stdout);
                any_needs_fmt = true;
            }
        } else {
            if (differs) {
                FILE *fp = fopen(path, "wb");
                if (fp == NULL) {
                    diag_fatal(&diag, "could not open '%s' for writing", path);
                    source_file_free(&sf);
                    arena_free(&arena);
                    return 1;
                }
                if (formatted_len > 0u && fwrite(formatted, 1u, formatted_len, fp) != formatted_len) {
                    fclose(fp);
                    diag_fatal(&diag, "failed writing formatted output to '%s'", path);
                    source_file_free(&sf);
                    arena_free(&arena);
                    return 1;
                }
                if (fclose(fp) != 0) {
                    diag_fatal(&diag, "failed closing '%s'", path);
                    source_file_free(&sf);
                    arena_free(&arena);
                    return 1;
                }
            }
        }

        source_file_free(&sf);
        arena_free(&arena);
    }

    if (any_failed || any_needs_fmt) {
        return 1;
    }
    return 0;
}
