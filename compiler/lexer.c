#include "nura.h"

typedef struct Lexer {
    const SourceFile *sf;
    CompilerArena *arena;
    DiagEngine *diag;
    TokenList *tokens;
    const char *src;
    size_t length;
    size_t offset;
    uint32_t line;
    uint32_t col;
    bool had_error;
} Lexer;

static bool lx_at_end(const Lexer *lx) {
    return lx->offset >= lx->length;
}

static char lx_peek(const Lexer *lx) {
    if (lx->offset >= lx->length) {
        return '\0';
    }
    return lx->src[lx->offset];
}

static bool lx_has_at(const Lexer *lx, size_t delta) {
    return delta < (lx->length - lx->offset);
}

static char lx_peek_at(const Lexer *lx, size_t delta) {
    if (!lx_has_at(lx, delta)) {
        return '\0';
    }
    return lx->src[lx->offset + delta];
}

static char lx_advance(Lexer *lx) {
    char c = lx->src[lx->offset++];
    if (c == '\n') {
        lx->line++;
        lx->col = 1u;
    } else {
        lx->col++;
    }
    return c;
}

static bool is_ident_start(char c) {
    unsigned char uc = (unsigned char)c;
    return isalpha(uc) || c == '_';
}

static bool is_ident_continue(char c) {
    unsigned char uc = (unsigned char)c;
    return isalnum(uc) || c == '_';
}

static bool token_list_push(Lexer *lx, Token tok) {
    TokenList *list = lx->tokens;
    if (list->count >= list->capacity) {
        size_t new_cap;
        Token *new_items;

        if (list->capacity == 0u) {
            new_cap = 64u;
        } else {
            if (list->capacity > SIZE_MAX / 2u) {
                return false;
            }
            new_cap = list->capacity * 2u;
        }
        if (new_cap > SIZE_MAX / sizeof(Token)) {
            return false;
        }
        new_items = (Token *)realloc(list->items, new_cap * sizeof(Token));
        if (new_items == NULL) {
            return false;
        }
        list->items = new_items;
        list->capacity = new_cap;
    }
    list->items[list->count++] = tok;
    return true;
}

static bool emit_token(Lexer *lx, TokenKind kind, Span span,
                       const char *lexeme_start, size_t lexeme_len) {
    Token tok;
    memset(&tok, 0, sizeof(tok));
    tok.kind = kind;
    tok.span = span;
    tok.lexeme_len = lexeme_len;
    if (lexeme_start != NULL) {
        tok.lexeme = arena_strndup(lx->arena, lexeme_start, lexeme_len);
    } else {
        tok.lexeme = arena_strndup(lx->arena, "", 0u);
    }
    if (!token_list_push(lx, tok)) {
        lx->had_error = true;
        if (lx->diag != NULL) {
            diag_fatal(lx->diag, "out of memory growing token list");
        }
        return false;
    }
    return true;
}

static bool emit_int_token(Lexer *lx, Span span, const char *lexeme_start,
                           size_t lexeme_len, uint64_t val) {
    Token tok;
    memset(&tok, 0, sizeof(tok));
    tok.kind = TOK_INT_LIT;
    tok.span = span;
    tok.lexeme = arena_strndup(lx->arena, lexeme_start, lexeme_len);
    tok.lexeme_len = lexeme_len;
    tok.val.int_val = val;
    if (!token_list_push(lx, tok)) {
        lx->had_error = true;
        if (lx->diag != NULL) {
            diag_fatal(lx->diag, "out of memory growing token list");
        }
        return false;
    }
    return true;
}

static bool emit_float_token(Lexer *lx, Span span, const char *lexeme_start,
                             size_t lexeme_len, double val) {
    Token tok;
    memset(&tok, 0, sizeof(tok));
    tok.kind = TOK_FLOAT_LIT;
    tok.span = span;
    tok.lexeme = arena_strndup(lx->arena, lexeme_start, lexeme_len);
    tok.lexeme_len = lexeme_len;
    tok.val.float_val = val;
    if (!token_list_push(lx, tok)) {
        lx->had_error = true;
        if (lx->diag != NULL) {
            diag_fatal(lx->diag, "out of memory growing token list");
        }
        return false;
    }
    return true;
}

static bool emit_str_token(Lexer *lx, Span span, const char *lexeme_start,
                           size_t lexeme_len, const char *data, size_t data_len) {
    Token tok;
    memset(&tok, 0, sizeof(tok));
    tok.kind = TOK_STR_LIT;
    tok.span = span;
    tok.lexeme = arena_strndup(lx->arena, lexeme_start, lexeme_len);
    tok.lexeme_len = lexeme_len;
    tok.val.str_val.data = data;
    tok.val.str_val.len = data_len;
    if (!token_list_push(lx, tok)) {
        lx->had_error = true;
        if (lx->diag != NULL) {
            diag_fatal(lx->diag, "out of memory growing token list");
        }
        return false;
    }
    return true;
}

static bool emit_char_token(Lexer *lx, Span span, const char *lexeme_start,
                            size_t lexeme_len, unsigned char ch) {
    Token tok;
    memset(&tok, 0, sizeof(tok));
    tok.kind = TOK_CHAR_LIT;
    tok.span = span;
    tok.lexeme = arena_strndup(lx->arena, lexeme_start, lexeme_len);
    tok.lexeme_len = lexeme_len;
    tok.val.int_val = (uint64_t)ch;
    if (!token_list_push(lx, tok)) {
        lx->had_error = true;
        if (lx->diag != NULL) {
            diag_fatal(lx->diag, "out of memory growing token list");
        }
        return false;
    }
    return true;
}

static bool emit_error_token(Lexer *lx, Span span, const char *lexeme_start,
                             size_t lexeme_len) {
    lx->had_error = true;
    return emit_token(lx, TOK_ERROR, span, lexeme_start, lexeme_len);
}

static TokenKind lookup_keyword(const char *s, size_t len) {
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

static bool lex_block_comment(Lexer *lx) {
    size_t start_offset = lx->offset;
    uint32_t start_line = lx->line;
    uint32_t start_col = lx->col;
    size_t depth = 1u;

    lx_advance(lx); /* '/' */
    lx_advance(lx); /* '*' */

    while (depth > 0u && !lx_at_end(lx)) {
        if (lx_peek(lx) == '/' && lx_has_at(lx, 1u) && lx_peek_at(lx, 1u) == '*') {
            lx_advance(lx);
            lx_advance(lx);
            depth++;
        } else if (lx_peek(lx) == '*' && lx_has_at(lx, 1u) && lx_peek_at(lx, 1u) == '/') {
            lx_advance(lx);
            lx_advance(lx);
            depth--;
        } else {
            lx_advance(lx);
        }
    }

    if (depth > 0u) {
        Span sp = span_make(lx->sf, start_offset, 2u, start_line, start_col);
        lx->had_error = true;
        if (lx->diag != NULL) {
            diag_error(lx->diag, sp, "unterminated block comment");
        }
        return emit_error_token(lx, sp, lx->src + start_offset, 2u);
    }
    return true;
}

static bool lex_ident_or_keyword(Lexer *lx) {
    size_t start_offset = lx->offset;
    uint32_t start_line = lx->line;
    uint32_t start_col = lx->col;
    size_t len;
    TokenKind kind;
    Span sp;

    lx_advance(lx);
    while (!lx_at_end(lx) && is_ident_continue(lx_peek(lx))) {
        lx_advance(lx);
    }

    len = lx->offset - start_offset;
    kind = lookup_keyword(lx->src + start_offset, len);
    sp = span_make(lx->sf, start_offset, len, start_line, start_col);
    return emit_token(lx, kind, sp, lx->src + start_offset, len);
}

static void consume_trailing_ident_chars(Lexer *lx) {
    while (!lx_at_end(lx) && is_ident_continue(lx_peek(lx))) {
        lx_advance(lx);
    }
}

static uint64_t hex_digit_val(char c) {
    if (c >= '0' && c <= '9') {
        return (uint64_t)(c - '0');
    }
    if (c >= 'a' && c <= 'f') {
        return (uint64_t)(c - 'a' + 10);
    }
    return (uint64_t)(c - 'A' + 10);
}

static bool lex_number(Lexer *lx) {
    size_t start_offset = lx->offset;
    uint32_t start_line = lx->line;
    uint32_t start_col = lx->col;

    if (lx_peek(lx) == '0' && lx_has_at(lx, 1u) &&
        (lx_peek_at(lx, 1u) == 'x' || lx_peek_at(lx, 1u) == 'X')) {
        uint64_t val = 0u;
        size_t digits = 0u;
        bool overflow = false;
        Span sp;

        lx_advance(lx); /* '0' */
        lx_advance(lx); /* 'x'/'X' */

        while (!lx_at_end(lx) && isxdigit((unsigned char)lx_peek(lx))) {
            uint64_t d = hex_digit_val(lx_advance(lx));
            digits++;
            if (!overflow) {
                if (val > (UINT64_MAX - d) / 16u) {
                    overflow = true;
                } else {
                    val = val * 16u + d;
                }
            }
        }

        if (!lx_at_end(lx) && is_ident_continue(lx_peek(lx))) {
            consume_trailing_ident_chars(lx);
            sp = span_make(lx->sf, start_offset, lx->offset - start_offset,
                           start_line, start_col);
            lx->had_error = true;
            if (lx->diag != NULL) {
                diag_error(lx->diag, sp, "invalid hexadecimal integer literal");
            }
            return emit_error_token(lx, sp, lx->src + start_offset,
                                    lx->offset - start_offset);
        }

        sp = span_make(lx->sf, start_offset, lx->offset - start_offset,
                       start_line, start_col);
        if (digits == 0u) {
            lx->had_error = true;
            if (lx->diag != NULL) {
                diag_error(lx->diag, sp, "expected hexadecimal digit after '0x'");
            }
            return emit_error_token(lx, sp, lx->src + start_offset,
                                    lx->offset - start_offset);
        }
        if (overflow) {
            lx->had_error = true;
            if (lx->diag != NULL) {
                diag_error(lx->diag, sp, "integer literal overflows 64-bit unsigned range");
            }
            return emit_error_token(lx, sp, lx->src + start_offset,
                                    lx->offset - start_offset);
        }
        return emit_int_token(lx, sp, lx->src + start_offset,
                              lx->offset - start_offset, val);
    }

    if (lx_peek(lx) == '0' && lx_has_at(lx, 1u) &&
        (lx_peek_at(lx, 1u) == 'b' || lx_peek_at(lx, 1u) == 'B')) {
        uint64_t val = 0u;
        size_t digits = 0u;
        bool overflow = false;
        Span sp;

        lx_advance(lx); /* '0' */
        lx_advance(lx); /* 'b'/'B' */

        while (!lx_at_end(lx) && (lx_peek(lx) == '0' || lx_peek(lx) == '1')) {
            uint64_t d = (uint64_t)(lx_advance(lx) - '0');
            digits++;
            if (!overflow) {
                if (val > (UINT64_MAX - d) / 2u) {
                    overflow = true;
                } else {
                    val = val * 2u + d;
                }
            }
        }

        if (!lx_at_end(lx) && is_ident_continue(lx_peek(lx))) {
            consume_trailing_ident_chars(lx);
            sp = span_make(lx->sf, start_offset, lx->offset - start_offset,
                           start_line, start_col);
            lx->had_error = true;
            if (lx->diag != NULL) {
                diag_error(lx->diag, sp, "invalid binary integer literal");
            }
            return emit_error_token(lx, sp, lx->src + start_offset,
                                    lx->offset - start_offset);
        }

        sp = span_make(lx->sf, start_offset, lx->offset - start_offset,
                       start_line, start_col);
        if (digits == 0u) {
            lx->had_error = true;
            if (lx->diag != NULL) {
                diag_error(lx->diag, sp, "expected binary digit after '0b'");
            }
            return emit_error_token(lx, sp, lx->src + start_offset,
                                    lx->offset - start_offset);
        }
        if (overflow) {
            lx->had_error = true;
            if (lx->diag != NULL) {
                diag_error(lx->diag, sp, "integer literal overflows 64-bit unsigned range");
            }
            return emit_error_token(lx, sp, lx->src + start_offset,
                                    lx->offset - start_offset);
        }
        return emit_int_token(lx, sp, lx->src + start_offset,
                              lx->offset - start_offset, val);
    }

    /* Decimal integer or floating-point literal */
    {
        bool is_float = false;
        size_t int_end;
        Span sp;

        while (!lx_at_end(lx) && isdigit((unsigned char)lx_peek(lx))) {
            lx_advance(lx);
        }
        int_end = lx->offset;

        if (!lx_at_end(lx) && lx_peek(lx) == '.' &&
            lx_has_at(lx, 1u) && isdigit((unsigned char)lx_peek_at(lx, 1u))) {
            is_float = true;
            lx_advance(lx); /* '.' */
            while (!lx_at_end(lx) && isdigit((unsigned char)lx_peek(lx))) {
                lx_advance(lx);
            }
        }

        if (!lx_at_end(lx) && (lx_peek(lx) == 'e' || lx_peek(lx) == 'E')) {
            size_t exp_digits = 0u;
            is_float = true;
            lx_advance(lx); /* 'e'/'E' */
            if (!lx_at_end(lx) && (lx_peek(lx) == '+' || lx_peek(lx) == '-')) {
                lx_advance(lx);
            }
            while (!lx_at_end(lx) && isdigit((unsigned char)lx_peek(lx))) {
                lx_advance(lx);
                exp_digits++;
            }
            if (exp_digits == 0u) {
                consume_trailing_ident_chars(lx);
                sp = span_make(lx->sf, start_offset, lx->offset - start_offset,
                               start_line, start_col);
                lx->had_error = true;
                if (lx->diag != NULL) {
                    diag_error(lx->diag, sp, "malformed exponent in float literal");
                }
                return emit_error_token(lx, sp, lx->src + start_offset,
                                        lx->offset - start_offset);
            }
        }

        if (!lx_at_end(lx) && is_ident_continue(lx_peek(lx))) {
            consume_trailing_ident_chars(lx);
            sp = span_make(lx->sf, start_offset, lx->offset - start_offset,
                           start_line, start_col);
            lx->had_error = true;
            if (lx->diag != NULL) {
                diag_error(lx->diag, sp, "invalid suffix on numeric literal");
            }
            return emit_error_token(lx, sp, lx->src + start_offset,
                                    lx->offset - start_offset);
        }

        sp = span_make(lx->sf, start_offset, lx->offset - start_offset,
                       start_line, start_col);

        if (is_float) {
            size_t len = lx->offset - start_offset;
            char *tmp = arena_strndup(lx->arena, lx->src + start_offset, len);
            double dval = strtod(tmp, NULL);
            return emit_float_token(lx, sp, lx->src + start_offset, len, dval);
        } else {
            uint64_t val = 0u;
            bool overflow = false;
            size_t i;
            for (i = start_offset; i < int_end; i++) {
                uint64_t d = (uint64_t)(lx->src[i] - '0');
                if (val > (UINT64_MAX - d) / 10u) {
                    overflow = true;
                    break;
                }
                val = val * 10u + d;
            }
            if (overflow) {
                lx->had_error = true;
                if (lx->diag != NULL) {
                    diag_error(lx->diag, sp,
                               "integer literal overflows 64-bit unsigned range");
                }
                return emit_error_token(lx, sp, lx->src + start_offset,
                                        lx->offset - start_offset);
            }
            return emit_int_token(lx, sp, lx->src + start_offset,
                                  lx->offset - start_offset, val);
        }
    }
}

static bool decode_escape(char esc, char *out_ch) {
    switch (esc) {
        case 'n':  *out_ch = '\n'; return true;
        case 't':  *out_ch = '\t'; return true;
        case 'r':  *out_ch = '\r'; return true;
        case '"':  *out_ch = '"';  return true;
        case '\\': *out_ch = '\\'; return true;
        case '0':  *out_ch = '\0'; return true;
        case '\'': *out_ch = '\''; return true;
        default:   return false;
    }
}

static bool str_buf_append(char **buf, size_t *len, size_t *cap, char ch) {
    if (*len >= *cap) {
        size_t new_cap = (*cap == 0u) ? 32u : (*cap * 2u);
        char *next;
        if (*cap > SIZE_MAX / 2u) {
            return false;
        }
        next = (char *)realloc(*buf, new_cap);
        if (next == NULL) {
            return false;
        }
        *buf = next;
        *cap = new_cap;
    }
    (*buf)[(*len)++] = ch;
    return true;
}

static bool lex_string(Lexer *lx) {
    size_t start_offset = lx->offset;
    uint32_t start_line = lx->line;
    uint32_t start_col = lx->col;
    char *buf = NULL;
    size_t buf_len = 0u;
    size_t buf_cap = 0u;
    char *arena_data;
    Span sp;

    lx_advance(lx); /* opening '"' */

    for (;;) {
        char ch;
        if (lx_at_end(lx) || lx_peek(lx) == '\n') {
            Span err_sp = span_make(lx->sf, start_offset, 1u, start_line, start_col);
            free(buf);
            lx->had_error = true;
            if (lx->diag != NULL) {
                diag_error(lx->diag, err_sp, "unterminated string literal");
            }
            return emit_error_token(lx, err_sp, lx->src + start_offset, 1u);
        }

        ch = lx_peek(lx);
        if (ch == '"') {
            lx_advance(lx);
            break;
        }

        if (ch == '\\') {
            size_t bs_offset = lx->offset;
            uint32_t bs_line = lx->line;
            uint32_t bs_col = lx->col;
            char esc;
            char decoded;

            lx_advance(lx); /* '\' */
            if (lx_at_end(lx) || lx_peek(lx) == '\n') {
                Span err_sp = span_make(lx->sf, start_offset, 1u, start_line, start_col);
                free(buf);
                lx->had_error = true;
                if (lx->diag != NULL) {
                    diag_error(lx->diag, err_sp, "unterminated string literal");
                }
                return emit_error_token(lx, err_sp, lx->src + start_offset, 1u);
            }

            esc = lx_advance(lx);
            if (decode_escape(esc, &decoded)) {
                if (!str_buf_append(&buf, &buf_len, &buf_cap, decoded)) {
                    free(buf);
                    lx->had_error = true;
                    if (lx->diag != NULL) {
                        diag_fatal(lx->diag, "out of memory decoding string literal");
                    }
                    return false;
                }
            } else {
                Span esc_sp = span_make(lx->sf, bs_offset, 2u, bs_line, bs_col);
                lx->had_error = true;
                if (lx->diag != NULL) {
                    if (isprint((unsigned char)esc)) {
                        diag_error(lx->diag, esc_sp, "unknown escape sequence '\\%c'", esc);
                    } else {
                        diag_error(lx->diag, esc_sp,
                                   "unknown escape sequence '\\0x%02X'",
                                   (unsigned int)(unsigned char)esc);
                    }
                }
            }
        } else if (ch == '\0') {
            Span nul_sp = span_make(lx->sf, lx->offset, 1u, lx->line, lx->col);
            lx_advance(lx);
            lx->had_error = true;
            if (lx->diag != NULL) {
                diag_error(lx->diag, nul_sp, "unexpected NUL byte in string literal");
            }
        } else {
            lx_advance(lx);
            if (!str_buf_append(&buf, &buf_len, &buf_cap, ch)) {
                free(buf);
                lx->had_error = true;
                if (lx->diag != NULL) {
                    diag_fatal(lx->diag, "out of memory decoding string literal");
                }
                return false;
            }
        }
    }

    arena_data = (char *)arena_alloc(lx->arena, buf_len + 1u);
    if (buf_len > 0u && buf != NULL) {
        memcpy(arena_data, buf, buf_len);
    }
    arena_data[buf_len] = '\0';
    free(buf);

    sp = span_make(lx->sf, start_offset, lx->offset - start_offset,
                   start_line, start_col);
    return emit_str_token(lx, sp, lx->src + start_offset,
                          lx->offset - start_offset, arena_data, buf_len);
}

static bool lex_char(Lexer *lx) {
    size_t start_offset = lx->offset;
    uint32_t start_line = lx->line;
    uint32_t start_col = lx->col;
    char decoded = '\0';
    bool had_escape_error = false;
    Span sp;

    lx_advance(lx); /* opening '\'' */

    if (lx_at_end(lx) || lx_peek(lx) == '\n') {
        Span err_sp = span_make(lx->sf, start_offset, 1u, start_line, start_col);
        lx->had_error = true;
        if (lx->diag != NULL) {
            diag_error(lx->diag, err_sp, "unterminated character literal");
        }
        return emit_error_token(lx, err_sp, lx->src + start_offset, 1u);
    }

    if (lx_peek(lx) == '\'') {
        lx_advance(lx);
        sp = span_make(lx->sf, start_offset, lx->offset - start_offset,
                       start_line, start_col);
        lx->had_error = true;
        if (lx->diag != NULL) {
            diag_error(lx->diag, sp, "empty character literal");
        }
        return emit_error_token(lx, sp, lx->src + start_offset,
                                lx->offset - start_offset);
    }

    if (lx_peek(lx) == '\\') {
        size_t bs_offset = lx->offset;
        uint32_t bs_line = lx->line;
        uint32_t bs_col = lx->col;
        char esc;

        lx_advance(lx); /* '\' */
        if (lx_at_end(lx) || lx_peek(lx) == '\n') {
            Span err_sp = span_make(lx->sf, start_offset, 1u, start_line, start_col);
            lx->had_error = true;
            if (lx->diag != NULL) {
                diag_error(lx->diag, err_sp, "unterminated character literal");
            }
            return emit_error_token(lx, err_sp, lx->src + start_offset, 1u);
        }

        esc = lx_advance(lx);
        if (!decode_escape(esc, &decoded)) {
            Span esc_sp = span_make(lx->sf, bs_offset, 2u, bs_line, bs_col);
            had_escape_error = true;
            lx->had_error = true;
            if (lx->diag != NULL) {
                if (isprint((unsigned char)esc)) {
                    diag_error(lx->diag, esc_sp, "unknown escape sequence '\\%c'", esc);
                } else {
                    diag_error(lx->diag, esc_sp,
                               "unknown escape sequence '\\0x%02X'",
                               (unsigned int)(unsigned char)esc);
                }
            }
        }
    } else if (lx_peek(lx) == '\0') {
        Span nul_sp = span_make(lx->sf, lx->offset, 1u, lx->line, lx->col);
        lx_advance(lx);
        had_escape_error = true;
        lx->had_error = true;
        if (lx->diag != NULL) {
            diag_error(lx->diag, nul_sp, "unexpected NUL byte in character literal");
        }
    } else {
        decoded = lx_advance(lx);
    }

    if (!lx_at_end(lx) && lx_peek(lx) == '\'') {
        lx_advance(lx);
        sp = span_make(lx->sf, start_offset, lx->offset - start_offset,
                       start_line, start_col);
        if (had_escape_error) {
            return emit_error_token(lx, sp, lx->src + start_offset,
                                    lx->offset - start_offset);
        }
        return emit_char_token(lx, sp, lx->src + start_offset,
                               lx->offset - start_offset, (unsigned char)decoded);
    }

    while (!lx_at_end(lx) && lx_peek(lx) != '\'' && lx_peek(lx) != '\n') {
        if (lx_peek(lx) == '\\' && lx_has_at(lx, 1u) && lx_peek_at(lx, 1u) != '\n') {
            lx_advance(lx);
        }
        lx_advance(lx);
    }

    if (!lx_at_end(lx) && lx_peek(lx) == '\'') {
        lx_advance(lx);
        sp = span_make(lx->sf, start_offset, lx->offset - start_offset,
                       start_line, start_col);
        lx->had_error = true;
        if (lx->diag != NULL) {
            diag_error(lx->diag, sp, "character literal may only contain one character");
        }
        return emit_error_token(lx, sp, lx->src + start_offset,
                                lx->offset - start_offset);
    }

    sp = span_make(lx->sf, start_offset, 1u, start_line, start_col);
    lx->had_error = true;
    if (lx->diag != NULL) {
        diag_error(lx->diag, sp, "unterminated character literal");
    }
    return emit_error_token(lx, sp, lx->src + start_offset, 1u);
}

static bool lex_operator_or_punct(Lexer *lx) {
    size_t start_offset = lx->offset;
    uint32_t start_line = lx->line;
    uint32_t start_col = lx->col;
    char c = lx_advance(lx);
    TokenKind kind;
    Span sp;

    switch (c) {
        case '+':
            if (!lx_at_end(lx) && lx_peek(lx) == '=') {
                lx_advance(lx);
                kind = TOK_PLUS_EQ;
            } else {
                kind = TOK_PLUS;
            }
            break;
        case '-':
            if (!lx_at_end(lx) && lx_peek(lx) == '=') {
                lx_advance(lx);
                kind = TOK_MINUS_EQ;
            } else if (!lx_at_end(lx) && lx_peek(lx) == '>') {
                lx_advance(lx);
                kind = TOK_ARROW;
            } else {
                kind = TOK_MINUS;
            }
            break;
        case '*':
            if (!lx_at_end(lx) && lx_peek(lx) == '=') {
                lx_advance(lx);
                kind = TOK_STAR_EQ;
            } else {
                kind = TOK_STAR;
            }
            break;
        case '/':
            if (!lx_at_end(lx) && lx_peek(lx) == '=') {
                lx_advance(lx);
                kind = TOK_SLASH_EQ;
            } else {
                kind = TOK_SLASH;
            }
            break;
        case '%':
            kind = TOK_PERCENT;
            break;
        case '&':
            if (!lx_at_end(lx) && lx_peek(lx) == '&') {
                lx_advance(lx);
                kind = TOK_AND;
            } else {
                kind = TOK_AMP;
            }
            break;
        case '|':
            if (!lx_at_end(lx) && lx_peek(lx) == '|') {
                lx_advance(lx);
                kind = TOK_OR;
            } else {
                kind = TOK_PIPE;
            }
            break;
        case '^':
            kind = TOK_CARET;
            break;
        case '~':
            kind = TOK_TILDE;
            break;
        case '!':
            if (!lx_at_end(lx) && lx_peek(lx) == '=') {
                lx_advance(lx);
                kind = TOK_NEQ;
            } else {
                kind = TOK_BANG;
            }
            break;
        case '=':
            if (!lx_at_end(lx) && lx_peek(lx) == '=') {
                lx_advance(lx);
                kind = TOK_EQ;
            } else {
                kind = TOK_ASSIGN;
            }
            break;
        case '<':
            if (!lx_at_end(lx) && lx_peek(lx) == '=') {
                lx_advance(lx);
                kind = TOK_LE;
            } else if (!lx_at_end(lx) && lx_peek(lx) == '<') {
                lx_advance(lx);
                kind = TOK_SHL;
            } else {
                kind = TOK_LT;
            }
            break;
        case '>':
            if (!lx_at_end(lx) && lx_peek(lx) == '=') {
                lx_advance(lx);
                kind = TOK_GE;
            } else if (!lx_at_end(lx) && lx_peek(lx) == '>') {
                lx_advance(lx);
                kind = TOK_SHR;
            } else {
                kind = TOK_GT;
            }
            break;
        case '(':
            kind = TOK_LPAREN;
            break;
        case ')':
            kind = TOK_RPAREN;
            break;
        case '{':
            kind = TOK_LBRACE;
            break;
        case '}':
            kind = TOK_RBRACE;
            break;
        case '[':
            kind = TOK_LBRACKET;
            break;
        case ']':
            kind = TOK_RBRACKET;
            break;
        case ',':
            kind = TOK_COMMA;
            break;
        case ':':
            if (!lx_at_end(lx) && lx_peek(lx) == ':') {
                lx_advance(lx);
                kind = TOK_COLON_COLON;
            } else {
                kind = TOK_COLON;
            }
            break;
        case ';':
            kind = TOK_SEMI;
            break;
        case '.':
            if (!lx_at_end(lx) && lx_peek(lx) == '.') {
                lx_advance(lx);
                kind = TOK_DOT_DOT;
            } else {
                kind = TOK_DOT;
            }
            break;
        default:
            sp = span_make(lx->sf, start_offset, 1u, start_line, start_col);
            lx->had_error = true;
            if (lx->diag != NULL) {
                unsigned char uc = (unsigned char)c;
                if (isprint(uc)) {
                    diag_error(lx->diag, sp, "unexpected character '%c'", c);
                } else {
                    diag_error(lx->diag, sp, "unexpected byte 0x%02X", (unsigned int)uc);
                }
            }
            return emit_error_token(lx, sp, lx->src + start_offset, 1u);
    }

    sp = span_make(lx->sf, start_offset, lx->offset - start_offset,
                   start_line, start_col);
    return emit_token(lx, kind, sp, lx->src + start_offset,
                      lx->offset - start_offset);
}

bool lex_file(const SourceFile *sf, CompilerArena *arena, DiagEngine *diag,
              TokenList *out_tokens) {
    Lexer lx;
    Span eof_sp;

    if (out_tokens == NULL) {
        return false;
    }
    out_tokens->items = NULL;
    out_tokens->count = 0u;
    out_tokens->capacity = 0u;

    if (sf == NULL || arena == NULL) {
        return false;
    }
    if (sf->length > 0u && sf->content == NULL) {
        return false;
    }

    memset(&lx, 0, sizeof(lx));
    lx.sf = sf;
    lx.arena = arena;
    lx.diag = diag;
    lx.tokens = out_tokens;
    lx.src = (sf->content != NULL) ? sf->content : "";
    lx.length = sf->length;
    lx.offset = 0u;
    lx.line = 1u;
    lx.col = 1u;
    lx.had_error = false;

    for (;;) {
        char c;

        if (lx_at_end(&lx)) {
            break;
        }

        c = lx_peek(&lx);

        if (c == ' ' || c == '\t' || c == '\r') {
            lx_advance(&lx);
            continue;
        }

        if (c == '\n') {
            size_t start_offset = lx.offset;
            uint32_t start_line = lx.line;
            uint32_t start_col = lx.col;
            lx_advance(&lx);
            if (out_tokens->count > 0u &&
                out_tokens->items[out_tokens->count - 1u].kind != TOK_NEWLINE) {
                Span sp = span_make(sf, start_offset, 1u, start_line, start_col);
                if (!emit_token(&lx, TOK_NEWLINE, sp, lx.src + start_offset, 1u)) {
                    token_list_free(out_tokens);
                    return false;
                }
            }
            continue;
        }

        if (c == '/' && lx_has_at(&lx, 1u) && lx_peek_at(&lx, 1u) == '/') {
            lx_advance(&lx);
            lx_advance(&lx);
            while (!lx_at_end(&lx) && lx_peek(&lx) != '\n') {
                lx_advance(&lx);
            }
            continue;
        }

        if (c == '/' && lx_has_at(&lx, 1u) && lx_peek_at(&lx, 1u) == '*') {
            if (!lex_block_comment(&lx)) {
                token_list_free(out_tokens);
                return false;
            }
            continue;
        }

        if (is_ident_start(c)) {
            if (!lex_ident_or_keyword(&lx)) {
                token_list_free(out_tokens);
                return false;
            }
            continue;
        }

        if (isdigit((unsigned char)c)) {
            if (!lex_number(&lx)) {
                token_list_free(out_tokens);
                return false;
            }
            continue;
        }

        if (c == '"') {
            if (!lex_string(&lx)) {
                token_list_free(out_tokens);
                return false;
            }
            continue;
        }

        if (c == '\'') {
            if (!lex_char(&lx)) {
                token_list_free(out_tokens);
                return false;
            }
            continue;
        }

        if (!lex_operator_or_punct(&lx)) {
            token_list_free(out_tokens);
            return false;
        }
    }

    eof_sp = span_make(sf, lx.offset, 1u, lx.line, lx.col);
    if (!emit_token(&lx, TOK_EOF, eof_sp, "", 0u)) {
        token_list_free(out_tokens);
        return false;
    }

    if (diag != NULL) {
        return !diag_has_errors(diag);
    }
    return !lx.had_error;
}

void token_list_free(TokenList *list) {
    if (list == NULL) {
        return;
    }
    free(list->items);
    list->items = NULL;
    list->count = 0u;
    list->capacity = 0u;
}

const char *token_kind_name(TokenKind kind) {
    switch (kind) {
        case TOK_KW_FN:       return "TOK_KW_FN";
        case TOK_KW_EXTERN:   return "TOK_KW_EXTERN";
        case TOK_KW_STRUCT:   return "TOK_KW_STRUCT";
        case TOK_KW_ENUM:     return "TOK_KW_ENUM";
        case TOK_KW_LET:      return "TOK_KW_LET";
        case TOK_KW_VAR:      return "TOK_KW_VAR";
        case TOK_KW_IF:       return "TOK_KW_IF";
        case TOK_KW_ELSE:     return "TOK_KW_ELSE";
        case TOK_KW_WHILE:    return "TOK_KW_WHILE";
        case TOK_KW_FOR:      return "TOK_KW_FOR";
        case TOK_KW_IN:       return "TOK_KW_IN";
        case TOK_KW_BREAK:    return "TOK_KW_BREAK";
        case TOK_KW_CONTINUE: return "TOK_KW_CONTINUE";
        case TOK_KW_RETURN:   return "TOK_KW_RETURN";
        case TOK_KW_ARENA:    return "TOK_KW_ARENA";
        case TOK_KW_IMPORT:   return "TOK_KW_IMPORT";
        case TOK_KW_AS:       return "TOK_KW_AS";
        case TOK_KW_TRUE:     return "TOK_KW_TRUE";
        case TOK_KW_FALSE:    return "TOK_KW_FALSE";
        case TOK_KW_NULL:     return "TOK_KW_NULL";
        case TOK_IDENT:       return "TOK_IDENT";
        case TOK_INT_LIT:     return "TOK_INT_LIT";
        case TOK_FLOAT_LIT:   return "TOK_FLOAT_LIT";
        case TOK_STR_LIT:     return "TOK_STR_LIT";
        case TOK_CHAR_LIT:    return "TOK_CHAR_LIT";
        case TOK_PLUS:        return "TOK_PLUS";
        case TOK_MINUS:       return "TOK_MINUS";
        case TOK_STAR:        return "TOK_STAR";
        case TOK_SLASH:       return "TOK_SLASH";
        case TOK_PERCENT:     return "TOK_PERCENT";
        case TOK_AMP:         return "TOK_AMP";
        case TOK_PIPE:        return "TOK_PIPE";
        case TOK_CARET:       return "TOK_CARET";
        case TOK_TILDE:       return "TOK_TILDE";
        case TOK_BANG:        return "TOK_BANG";
        case TOK_ASSIGN:      return "TOK_ASSIGN";
        case TOK_LT:          return "TOK_LT";
        case TOK_GT:          return "TOK_GT";
        case TOK_PLUS_EQ:     return "TOK_PLUS_EQ";
        case TOK_MINUS_EQ:    return "TOK_MINUS_EQ";
        case TOK_STAR_EQ:     return "TOK_STAR_EQ";
        case TOK_SLASH_EQ:    return "TOK_SLASH_EQ";
        case TOK_EQ:          return "TOK_EQ";
        case TOK_NEQ:         return "TOK_NEQ";
        case TOK_LE:          return "TOK_LE";
        case TOK_GE:          return "TOK_GE";
        case TOK_AND:         return "TOK_AND";
        case TOK_OR:          return "TOK_OR";
        case TOK_SHL:         return "TOK_SHL";
        case TOK_SHR:         return "TOK_SHR";
        case TOK_ARROW:       return "TOK_ARROW";
        case TOK_COLON_COLON: return "TOK_COLON_COLON";
        case TOK_DOT_DOT:     return "TOK_DOT_DOT";
        case TOK_LPAREN:      return "TOK_LPAREN";
        case TOK_RPAREN:      return "TOK_RPAREN";
        case TOK_LBRACE:      return "TOK_LBRACE";
        case TOK_RBRACE:      return "TOK_RBRACE";
        case TOK_LBRACKET:    return "TOK_LBRACKET";
        case TOK_RBRACKET:    return "TOK_RBRACKET";
        case TOK_COMMA:       return "TOK_COMMA";
        case TOK_COLON:       return "TOK_COLON";
        case TOK_SEMI:        return "TOK_SEMI";
        case TOK_DOT:         return "TOK_DOT";
        case TOK_NEWLINE:     return "TOK_NEWLINE";
        case TOK_EOF:         return "TOK_EOF";
        case TOK_ERROR:       return "TOK_ERROR";
        default:              return "TOK_UNKNOWN";
    }
}
