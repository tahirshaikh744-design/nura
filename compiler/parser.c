#include "nura.h"

/* ========================================================================= */
/* Parser State & Scratch Vector                                             */
/* ========================================================================= */

typedef struct Parser {
    const TokenList *tokens;
    size_t pos;
    CompilerArena *arena;
    DiagEngine *diag;
    bool allow_struct_lit;
    size_t delim_depth;
    Token eof_tok;
} Parser;

typedef struct ParserVec {
    void *data;
    size_t count;
    size_t capacity;
    size_t elem_size;
} ParserVec;

static void pvec_init(ParserVec *v, size_t elem_size) {
    v->data = NULL;
    v->count = 0;
    v->capacity = 0;
    v->elem_size = elem_size;
}

static void pvec_free(ParserVec *v) {
    free(v->data);
    v->data = NULL;
    v->count = 0;
    v->capacity = 0;
}

static void pvec_push(ParserVec *v, const void *elem) {
    if (v->count == v->capacity) {
        size_t new_cap = (v->capacity == 0u) ? 8u : v->capacity * 2u;
        size_t bytes;
        void *new_data;

        if (v->capacity > SIZE_MAX / 2u || new_cap > SIZE_MAX / v->elem_size) {
            fprintf(stderr, "error: parser vector capacity overflow\n");
            exit(1);
        }
        bytes = new_cap * v->elem_size;
        new_data = realloc(v->data, bytes);
        if (new_data == NULL) {
            fprintf(stderr, "error: out of memory in parser\n");
            exit(1);
        }
        v->data = new_data;
        v->capacity = new_cap;
    }

    memcpy((unsigned char *)v->data + v->count * v->elem_size, elem, v->elem_size);
    v->count++;
}

static void *pvec_to_arena(ParserVec *v, CompilerArena *arena, size_t *out_count) {
    void *result = NULL;
    size_t bytes;

    *out_count = v->count;
    if (v->count > 0u) {
        if (v->count > SIZE_MAX / v->elem_size) {
            fprintf(stderr, "error: parser arena array overflow\n");
            exit(1);
        }
        bytes = v->count * v->elem_size;
        result = arena_alloc(arena, bytes);
        memcpy(result, v->data, bytes);
    }

    pvec_free(v);
    return result;
}

/* ========================================================================= */
/* Token Navigation & Diagnostic Helpers                                     */
/* ========================================================================= */

static Token peek(const Parser *p) {
    if (p->tokens != NULL && p->pos < p->tokens->count) {
        return p->tokens->items[p->pos];
    }
    return p->eof_tok;
}

static Span previous_span(const Parser *p) {
    if (p->tokens != NULL && p->pos > 0u && (p->pos - 1u) < p->tokens->count) {
        return p->tokens->items[p->pos - 1u].span;
    }
    return peek(p).span;
}

static bool at_eof(const Parser *p) {
    return peek(p).kind == TOK_EOF;
}

static bool check(const Parser *p, TokenKind kind) {
    return peek(p).kind == kind;
}

static Token advance(Parser *p) {
    Token tok = peek(p);
    if (p->tokens != NULL && p->pos < p->tokens->count && tok.kind != TOK_EOF) {
        p->pos++;
    }
    return tok;
}

static void skip_newlines(Parser *p) {
    while (check(p, TOK_NEWLINE)) {
        advance(p);
    }
}

static void skip_newlines_and_semis(Parser *p) {
    while (check(p, TOK_NEWLINE) || check(p, TOK_SEMI)) {
        advance(p);
    }
}

static bool expect_tok(Parser *p, TokenKind kind, const char *expected_desc, Token *out_tok) {
    Token tok = peek(p);
    if (tok.kind == kind) {
        Token consumed = advance(p);
        if (out_tok != NULL) {
            *out_tok = consumed;
        }
        return true;
    }
    if (tok.kind != TOK_ERROR && p->diag != NULL) {
        diag_error(p->diag, tok.span, "expected %s, found %s",
                   expected_desc, token_kind_name(tok.kind));
    }
    return false;
}

static bool consume_stmt_terminator(Parser *p) {
    Token tok = peek(p);
    if (tok.kind == TOK_NEWLINE || tok.kind == TOK_SEMI) {
        advance(p);
        return true;
    }
    if (tok.kind == TOK_RBRACE || tok.kind == TOK_EOF) {
        return true;
    }
    if (tok.kind != TOK_ERROR && p->diag != NULL) {
        diag_error(p->diag, tok.span, "expected newline or ';' after statement, found %s",
                   token_kind_name(tok.kind));
    }
    return false;
}

/* ========================================================================= */
/* Error Recovery Synchronization                                            */
/* ========================================================================= */

static bool is_stmt_starter(TokenKind kind) {
    switch (kind) {
        case TOK_KW_LET:
        case TOK_KW_VAR:
        case TOK_KW_IF:
        case TOK_KW_WHILE:
        case TOK_KW_FOR:
        case TOK_KW_BREAK:
        case TOK_KW_CONTINUE:
        case TOK_KW_RETURN:
        case TOK_KW_ARENA:
            return true;
        default:
            return false;
    }
}

static bool is_decl_starter(TokenKind kind) {
    switch (kind) {
        case TOK_KW_IMPORT:
        case TOK_KW_STRUCT:
        case TOK_KW_ENUM:
        case TOK_KW_EXTERN:
        case TOK_KW_FN:
            return true;
        default:
            return false;
    }
}

static void synchronize_stmt(Parser *p, size_t start_pos) {
    if (!at_eof(p) && !check(p, TOK_RBRACE) && p->pos == start_pos) {
        TokenKind k = peek(p).kind;
        advance(p);
        if (k == TOK_NEWLINE || k == TOK_SEMI) {
            return;
        }
    }

    while (!at_eof(p)) {
        TokenKind k = peek(p).kind;
        if (k == TOK_NEWLINE || k == TOK_SEMI) {
            advance(p);
            return;
        }
        if (k == TOK_RBRACE || is_stmt_starter(k)) {
            return;
        }
        advance(p);
    }
}

static void synchronize_decl(Parser *p, size_t start_pos) {
    if (!at_eof(p) && p->pos == start_pos) {
        advance(p);
    }

    while (!at_eof(p)) {
        if (is_decl_starter(peek(p).kind)) {
            return;
        }
        advance(p);
    }
}

/* ========================================================================= */
/* AST Node Allocation Helpers                                               */
/* ========================================================================= */

static TypeNode *alloc_type(Parser *p, TypeKind kind, Span span) {
    TypeNode *t = (TypeNode *)arena_alloc(p->arena, sizeof(TypeNode));
    t->kind = kind;
    t->span = span;
    return t;
}

static Expr *alloc_expr(Parser *p, ExprKind kind, Span span) {
    Expr *e = (Expr *)arena_alloc(p->arena, sizeof(Expr));
    e->kind = kind;
    e->span = span;
    return e;
}

static Stmt *alloc_stmt(Parser *p, StmtKind kind, Span span) {
    Stmt *s = (Stmt *)arena_alloc(p->arena, sizeof(Stmt));
    s->kind = kind;
    s->span = span;
    return s;
}

static Decl *alloc_decl(Parser *p, DeclKind kind, Span span) {
    Decl *d = (Decl *)arena_alloc(p->arena, sizeof(Decl));
    d->kind = kind;
    d->span = span;
    return d;
}

/* ========================================================================= */
/* Forward Declarations                                                      */
/* ========================================================================= */

static TypeNode *parse_type(Parser *p);
static Expr *parse_expr_bp(Parser *p, int min_bp);
static Expr *parse_expr_with_struct_lit(Parser *p, bool allow_struct_lit);
static Stmt *parse_block(Parser *p);
static Stmt *parse_stmt(Parser *p);

/* ========================================================================= */
/* Type Parser                                                               */
/* ========================================================================= */

static bool match_primitive_name(const char *s, size_t len, PrimitiveType *out_prim) {
    struct PrimEntry {
        const char *name;
        size_t len;
        PrimitiveType prim;
    };
    static const struct PrimEntry table[] = {
        { "void",  4u, PRIM_VOID  },
        { "bool",  4u, PRIM_BOOL  },
        { "u8",    2u, PRIM_U8    },
        { "i32",   3u, PRIM_I32   },
        { "i64",   3u, PRIM_I64   },
        { "u32",   3u, PRIM_U32   },
        { "u64",   3u, PRIM_U64   },
        { "f32",   3u, PRIM_F32   },
        { "f64",   3u, PRIM_F64   },
        { "str",   3u, PRIM_STR   },
        { "Arena", 5u, PRIM_ARENA }
    };
    size_t count = sizeof(table) / sizeof(table[0]);
    size_t i;

    for (i = 0; i < count; i++) {
        if (len == table[i].len && memcmp(s, table[i].name, len) == 0) {
            *out_prim = table[i].prim;
            return true;
        }
    }
    return false;
}

static TypeNode *parse_type(Parser *p) {
    Token tok;

    if (p->delim_depth > 0u) {
        skip_newlines(p);
    }
    tok = peek(p);

    if (tok.kind == TOK_STAR) {
        TypeNode *inner;
        TypeNode *node;
        advance(p);
        inner = parse_type(p);
        if (inner == NULL) {
            return NULL;
        }
        node = alloc_type(p, TYPE_POINTER, span_merge(tok.span, inner->span));
        node->as.inner = inner;
        return node;
    }

    if (tok.kind == TOK_LBRACKET) {
        Token lbrack = advance(p);
        p->delim_depth++;
        skip_newlines(p);
        if (check(p, TOK_RBRACKET)) {
            TypeNode *inner;
            TypeNode *node;
            advance(p);
            p->delim_depth--;
            inner = parse_type(p);
            if (inner == NULL) {
                return NULL;
            }
            node = alloc_type(p, TYPE_SLICE, span_merge(lbrack.span, inner->span));
            node->as.inner = inner;
            return node;
        } else {
            Token len_tok;
            TypeNode *elem;
            TypeNode *node;
            if (!expect_tok(p, TOK_INT_LIT, "integer literal for array length", &len_tok)) {
                p->delim_depth--;
                return NULL;
            }
            skip_newlines(p);
            if (!expect_tok(p, TOK_RBRACKET, "']' after array length", NULL)) {
                p->delim_depth--;
                return NULL;
            }
            p->delim_depth--;
            elem = parse_type(p);
            if (elem == NULL) {
                return NULL;
            }
            node = alloc_type(p, TYPE_ARRAY, span_merge(lbrack.span, elem->span));
            node->as.array.elem = elem;
            node->as.array.length = len_tok.val.int_val;
            return node;
        }
    }

    if (tok.kind == TOK_IDENT) {
        PrimitiveType prim;
        Token id = advance(p);
        if (match_primitive_name(id.lexeme, id.lexeme_len, &prim)) {
            TypeNode *node = alloc_type(p, TYPE_PRIMITIVE, id.span);
            node->as.prim = prim;
            return node;
        } else {
            TypeNode *node = alloc_type(p, TYPE_NAMED, id.span);
            node->as.name = arena_strndup(p->arena, id.lexeme, id.lexeme_len);
            return node;
        }
    }

    if (tok.kind != TOK_ERROR && p->diag != NULL) {
        diag_error(p->diag, tok.span, "expected type, found %s",
                   token_kind_name(tok.kind));
    }
    return NULL;
}

/* ========================================================================= */
/* Pratt Expression Parser                                                   */
/* ========================================================================= */

static Expr *parse_struct_lit(Parser *p, Token name_tok) {
    Token lbrace = advance(p); /* '{' */
    ParserVec fields;
    size_t saved_depth = p->delim_depth;
    Token rbrace;
    Expr *expr;

    (void)lbrace;
    p->delim_depth = 0u;
    pvec_init(&fields, sizeof(StructFieldInit));
    skip_newlines(p);

    while (!check(p, TOK_RBRACE) && !at_eof(p)) {
        Token field_tok;
        Expr *val;
        bool prev_allow;
        StructFieldInit init;

        if (!expect_tok(p, TOK_IDENT, "field name", &field_tok)) {
            p->delim_depth = saved_depth;
            pvec_free(&fields);
            return NULL;
        }
        if (!expect_tok(p, TOK_COLON, "':' after field name", NULL)) {
            p->delim_depth = saved_depth;
            pvec_free(&fields);
            return NULL;
        }
        skip_newlines(p);

        prev_allow = p->allow_struct_lit;
        p->allow_struct_lit = true;
        val = parse_expr_bp(p, 0);
        p->allow_struct_lit = prev_allow;
        if (val == NULL) {
            p->delim_depth = saved_depth;
            pvec_free(&fields);
            return NULL;
        }

        init.name = arena_strndup(p->arena, field_tok.lexeme, field_tok.lexeme_len);
        init.value = val;
        init.span = span_merge(field_tok.span, val->span);
        pvec_push(&fields, &init);

        if (check(p, TOK_COMMA)) {
            advance(p);
            skip_newlines(p);
        } else if (check(p, TOK_NEWLINE)) {
            skip_newlines(p);
        } else if (check(p, TOK_RBRACE) || at_eof(p)) {
            break;
        } else {
            Token bad = peek(p);
            if (bad.kind != TOK_ERROR && p->diag != NULL) {
                diag_error(p->diag, bad.span,
                           "expected ',' or newline after struct field initializer, found %s",
                           token_kind_name(bad.kind));
            }
            p->delim_depth = saved_depth;
            pvec_free(&fields);
            return NULL;
        }
    }

    if (!expect_tok(p, TOK_RBRACE, "'}' to close struct literal", &rbrace)) {
        p->delim_depth = saved_depth;
        pvec_free(&fields);
        return NULL;
    }

    p->delim_depth = saved_depth;
    expr = alloc_expr(p, EXPR_STRUCT_LIT, span_merge(name_tok.span, rbrace.span));
    expr->as.struct_lit.type_name = arena_strndup(p->arena, name_tok.lexeme, name_tok.lexeme_len);
    expr->as.struct_lit.fields = (StructFieldInit *)pvec_to_arena(
        &fields, p->arena, &expr->as.struct_lit.field_count);
    return expr;
}

static Expr *parse_array_lit(Parser *p) {
    Token lbrack = advance(p); /* '[' */
    ParserVec elems;
    bool prev_allow;
    Token rbrack;
    Expr *expr;

    pvec_init(&elems, sizeof(Expr *));
    p->delim_depth++;
    skip_newlines(p);

    prev_allow = p->allow_struct_lit;
    p->allow_struct_lit = true;

    while (!check(p, TOK_RBRACKET) && !at_eof(p)) {
        Expr *elem = parse_expr_bp(p, 0);
        if (elem == NULL) {
            p->allow_struct_lit = prev_allow;
            p->delim_depth--;
            pvec_free(&elems);
            return NULL;
        }
        pvec_push(&elems, &elem);
        skip_newlines(p);

        if (check(p, TOK_COMMA)) {
            advance(p);
            skip_newlines(p);
        } else {
            break;
        }
    }

    p->allow_struct_lit = prev_allow;

    if (!expect_tok(p, TOK_RBRACKET, "']' to close array literal", &rbrack)) {
        p->delim_depth--;
        pvec_free(&elems);
        return NULL;
    }

    p->delim_depth--;
    expr = alloc_expr(p, EXPR_ARRAY_LIT, span_merge(lbrack.span, rbrack.span));
    expr->as.array_lit.elements = (Expr **)pvec_to_arena(
        &elems, p->arena, &expr->as.array_lit.element_count);
    return expr;
}

static Expr *parse_prefix_expr(Parser *p) {
    Token tok;

    if (p->delim_depth > 0u) {
        skip_newlines(p);
    }
    tok = peek(p);

    switch (tok.kind) {
        case TOK_INT_LIT: {
            Expr *e;
            advance(p);
            e = alloc_expr(p, EXPR_INT_LIT, tok.span);
            e->as.int_val = tok.val.int_val;
            return e;
        }
        case TOK_FLOAT_LIT: {
            Expr *e;
            advance(p);
            e = alloc_expr(p, EXPR_FLOAT_LIT, tok.span);
            e->as.float_val = tok.val.float_val;
            return e;
        }
        case TOK_KW_TRUE:
        case TOK_KW_FALSE: {
            Expr *e;
            advance(p);
            e = alloc_expr(p, EXPR_BOOL_LIT, tok.span);
            e->as.bool_val = (tok.kind == TOK_KW_TRUE);
            return e;
        }
        case TOK_KW_NULL: {
            advance(p);
            return alloc_expr(p, EXPR_NULL_LIT, tok.span);
        }
        case TOK_CHAR_LIT: {
            Expr *e;
            advance(p);
            e = alloc_expr(p, EXPR_CHAR_LIT, tok.span);
            e->as.int_val = tok.val.int_val;
            return e;
        }
        case TOK_STR_LIT: {
            Expr *e;
            advance(p);
            e = alloc_expr(p, EXPR_STR_LIT, tok.span);
            e->as.str_val.len = tok.val.str_val.len;
            e->as.str_val.data = (tok.val.str_val.data != NULL)
                ? arena_strndup(p->arena, tok.val.str_val.data, tok.val.str_val.len)
                : arena_strdup(p->arena, "");
            return e;
        }
        case TOK_IDENT: {
            Token id = advance(p);
            if (check(p, TOK_COLON_COLON)) {
                Token var_tok;
                Expr *e;
                advance(p);
                skip_newlines(p);
                if (!expect_tok(p, TOK_IDENT, "enum variant name", &var_tok)) {
                    return NULL;
                }
                e = alloc_expr(p, EXPR_ENUM_VARIANT, span_merge(id.span, var_tok.span));
                e->as.enum_variant.enum_name = arena_strndup(p->arena, id.lexeme, id.lexeme_len);
                e->as.enum_variant.variant_name = arena_strndup(
                    p->arena, var_tok.lexeme, var_tok.lexeme_len);
                return e;
            }
            if (p->allow_struct_lit && check(p, TOK_LBRACE)) {
                return parse_struct_lit(p, id);
            }
            {
                Expr *e = alloc_expr(p, EXPR_IDENT, id.span);
                e->as.ident = arena_strndup(p->arena, id.lexeme, id.lexeme_len);
                return e;
            }
        }
        case TOK_LBRACKET:
            return parse_array_lit(p);

        case TOK_LPAREN: {
            Token lparen = advance(p);
            bool prev_allow = p->allow_struct_lit;
            Expr *inner;
            Token rparen;

            p->delim_depth++;
            skip_newlines(p);
            p->allow_struct_lit = true;
            inner = parse_expr_bp(p, 0);
            p->allow_struct_lit = prev_allow;
            if (inner == NULL) {
                p->delim_depth--;
                return NULL;
            }
            skip_newlines(p);
            if (!expect_tok(p, TOK_RPAREN, "')' after expression", &rparen)) {
                p->delim_depth--;
                return NULL;
            }
            p->delim_depth--;
            inner->span = span_merge(lparen.span, rparen.span);
            return inner;
        }

        case TOK_MINUS:
        case TOK_BANG:
        case TOK_TILDE:
        case TOK_AMP:
        case TOK_STAR: {
            UnaryOp op;
            Expr *operand;
            Expr *e;

            advance(p);
            if (tok.kind == TOK_MINUS) {
                op = UNOP_NEG;
            } else if (tok.kind == TOK_BANG) {
                op = UNOP_NOT;
            } else if (tok.kind == TOK_TILDE) {
                op = UNOP_BITNOT;
            } else if (tok.kind == TOK_AMP) {
                op = UNOP_ADDR;
            } else {
                op = UNOP_DEREF;
            }

            skip_newlines(p);
            operand = parse_expr_bp(p, 120);
            if (operand == NULL) {
                return NULL;
            }
            e = alloc_expr(p, EXPR_UNARY, span_merge(tok.span, operand->span));
            e->as.unary.op = op;
            e->as.unary.operand = operand;
            return e;
        }

        default:
            if (tok.kind != TOK_ERROR && p->diag != NULL) {
                diag_error(p->diag, tok.span, "expected expression, found %s",
                           token_kind_name(tok.kind));
            }
            return NULL;
    }
}

static bool get_binary_op_info(TokenKind kind, BinaryOp *out_op, int *out_lbp, int *out_rbp) {
    switch (kind) {
        case TOK_OR:      *out_op = BINOP_OR;     *out_lbp = 10;  *out_rbp = 11;  return true;
        case TOK_AND:     *out_op = BINOP_AND;    *out_lbp = 20;  *out_rbp = 21;  return true;
        case TOK_PIPE:    *out_op = BINOP_BITOR;  *out_lbp = 30;  *out_rbp = 31;  return true;
        case TOK_CARET:   *out_op = BINOP_BITXOR; *out_lbp = 40;  *out_rbp = 41;  return true;
        case TOK_AMP:     *out_op = BINOP_BITAND; *out_lbp = 50;  *out_rbp = 51;  return true;
        case TOK_EQ:      *out_op = BINOP_EQ;     *out_lbp = 60;  *out_rbp = 61;  return true;
        case TOK_NEQ:     *out_op = BINOP_NEQ;    *out_lbp = 60;  *out_rbp = 61;  return true;
        case TOK_LT:      *out_op = BINOP_LT;     *out_lbp = 70;  *out_rbp = 71;  return true;
        case TOK_LE:      *out_op = BINOP_LE;     *out_lbp = 70;  *out_rbp = 71;  return true;
        case TOK_GT:      *out_op = BINOP_GT;     *out_lbp = 70;  *out_rbp = 71;  return true;
        case TOK_GE:      *out_op = BINOP_GE;     *out_lbp = 70;  *out_rbp = 71;  return true;
        case TOK_SHL:     *out_op = BINOP_SHL;    *out_lbp = 80;  *out_rbp = 81;  return true;
        case TOK_SHR:     *out_op = BINOP_SHR;    *out_lbp = 80;  *out_rbp = 81;  return true;
        case TOK_PLUS:    *out_op = BINOP_ADD;    *out_lbp = 90;  *out_rbp = 91;  return true;
        case TOK_MINUS:   *out_op = BINOP_SUB;    *out_lbp = 90;  *out_rbp = 91;  return true;
        case TOK_STAR:    *out_op = BINOP_MUL;    *out_lbp = 100; *out_rbp = 101; return true;
        case TOK_SLASH:   *out_op = BINOP_DIV;    *out_lbp = 100; *out_rbp = 101; return true;
        case TOK_PERCENT: *out_op = BINOP_MOD;    *out_lbp = 100; *out_rbp = 101; return true;
        default:
            return false;
    }
}

static Expr *parse_expr_bp(Parser *p, int min_bp) {
    Expr *lhs = parse_prefix_expr(p);
    if (lhs == NULL) {
        return NULL;
    }

    for (;;) {
        Token op_tok;
        BinaryOp bin_op;
        int lbp = 0;
        int rbp = 0;

        if (p->delim_depth > 0u) {
            skip_newlines(p);
        }
        op_tok = peek(p);

        if (op_tok.kind == TOK_EOF) {
            break;
        }

        /* Postfix operators (lbp = 130): .field, [index], [start..end], (args) */
        if (op_tok.kind == TOK_DOT) {
            Token field_tok;
            Expr *node;
            if (130 < min_bp) {
                break;
            }
            advance(p);
            skip_newlines(p);
            if (!expect_tok(p, TOK_IDENT, "field name after '.'", &field_tok)) {
                return NULL;
            }
            node = alloc_expr(p, EXPR_FIELD, span_merge(lhs->span, field_tok.span));
            node->as.field.object = lhs;
            node->as.field.field_name = arena_strndup(
                p->arena, field_tok.lexeme, field_tok.lexeme_len);
            lhs = node;
            continue;
        }

        if (op_tok.kind == TOK_LBRACKET) {
            bool prev_allow;
            Expr *first;
            Token rbrack;
            if (130 < min_bp) {
                break;
            }
            advance(p);
            p->delim_depth++;
            skip_newlines(p);
            prev_allow = p->allow_struct_lit;
            p->allow_struct_lit = true;
            first = parse_expr_bp(p, 0);
            if (first == NULL) {
                p->allow_struct_lit = prev_allow;
                p->delim_depth--;
                return NULL;
            }
            skip_newlines(p);
            if (check(p, TOK_DOT_DOT)) {
                Expr *second;
                Expr *node;
                advance(p);
                skip_newlines(p);
                second = parse_expr_bp(p, 0);
                p->allow_struct_lit = prev_allow;
                if (second == NULL) {
                    p->delim_depth--;
                    return NULL;
                }
                skip_newlines(p);
                if (!expect_tok(p, TOK_RBRACKET, "']' after slice range", &rbrack)) {
                    p->delim_depth--;
                    return NULL;
                }
                p->delim_depth--;
                node = alloc_expr(p, EXPR_SLICE, span_merge(lhs->span, rbrack.span));
                node->as.slice.object = lhs;
                node->as.slice.start = first;
                node->as.slice.end = second;
                lhs = node;
            } else {
                Expr *node;
                p->allow_struct_lit = prev_allow;
                if (!expect_tok(p, TOK_RBRACKET, "']' after index", &rbrack)) {
                    p->delim_depth--;
                    return NULL;
                }
                p->delim_depth--;
                node = alloc_expr(p, EXPR_INDEX, span_merge(lhs->span, rbrack.span));
                node->as.index.object = lhs;
                node->as.index.index = first;
                lhs = node;
            }
            continue;
        }

        if (op_tok.kind == TOK_LPAREN) {
            ParserVec args;
            bool prev_allow;
            Token rparen;
            Expr *node;
            if (130 < min_bp) {
                break;
            }
            advance(p);
            pvec_init(&args, sizeof(Expr *));
            p->delim_depth++;
            skip_newlines(p);

            prev_allow = p->allow_struct_lit;
            p->allow_struct_lit = true;

            while (!check(p, TOK_RPAREN) && !at_eof(p)) {
                Expr *arg = parse_expr_bp(p, 0);
                if (arg == NULL) {
                    p->allow_struct_lit = prev_allow;
                    p->delim_depth--;
                    pvec_free(&args);
                    return NULL;
                }
                pvec_push(&args, &arg);
                skip_newlines(p);

                if (check(p, TOK_COMMA)) {
                    advance(p);
                    skip_newlines(p);
                } else {
                    break;
                }
            }

            p->allow_struct_lit = prev_allow;

            if (!expect_tok(p, TOK_RPAREN, "')' after call arguments", &rparen)) {
                p->delim_depth--;
                pvec_free(&args);
                return NULL;
            }

            p->delim_depth--;
            node = alloc_expr(p, EXPR_CALL, span_merge(lhs->span, rparen.span));
            node->as.call.callee = lhs;
            node->as.call.args = (Expr **)pvec_to_arena(
                &args, p->arena, &node->as.call.arg_count);
            lhs = node;
            continue;
        }

        /* Postfix cast: expr as Type (lbp = 110) */
        if (op_tok.kind == TOK_KW_AS) {
            TypeNode *target_type;
            Expr *node;
            if (110 < min_bp) {
                break;
            }
            advance(p);
            skip_newlines(p);
            target_type = parse_type(p);
            if (target_type == NULL) {
                return NULL;
            }
            node = alloc_expr(p, EXPR_CAST, span_merge(lhs->span, target_type->span));
            node->as.cast.expr = lhs;
            node->as.cast.target_type = target_type;
            lhs = node;
            continue;
        }

        /* Binary operators */
        if (get_binary_op_info(op_tok.kind, &bin_op, &lbp, &rbp)) {
            Expr *rhs;
            Expr *node;
            if (lbp < min_bp) {
                break;
            }
            advance(p);
            skip_newlines(p);
            rhs = parse_expr_bp(p, rbp);
            if (rhs == NULL) {
                return NULL;
            }
            node = alloc_expr(p, EXPR_BINARY, span_merge(lhs->span, rhs->span));
            node->as.binary.op = bin_op;
            node->as.binary.left = lhs;
            node->as.binary.right = rhs;
            lhs = node;
            continue;
        }

        break;
    }

    return lhs;
}

static Expr *parse_expr_with_struct_lit(Parser *p, bool allow_struct_lit) {
    bool prev = p->allow_struct_lit;
    Expr *expr;
    p->allow_struct_lit = allow_struct_lit;
    expr = parse_expr_bp(p, 0);
    p->allow_struct_lit = prev;
    return expr;
}

/* ========================================================================= */
/* Statement Parser                                                          */
/* ========================================================================= */

static bool is_valid_lvalue(const Expr *expr) {
    if (expr == NULL) {
        return false;
    }
    switch (expr->kind) {
        case EXPR_IDENT:
        case EXPR_FIELD:
        case EXPR_INDEX:
            return true;
        case EXPR_UNARY:
            return expr->as.unary.op == UNOP_DEREF;
        default:
            return false;
    }
}

static bool match_assign_op(TokenKind kind, AssignOp *out_op) {
    switch (kind) {
        case TOK_ASSIGN:   *out_op = ASSIGN_EQ;  return true;
        case TOK_PLUS_EQ:  *out_op = ASSIGN_ADD; return true;
        case TOK_MINUS_EQ: *out_op = ASSIGN_SUB; return true;
        case TOK_STAR_EQ:  *out_op = ASSIGN_MUL; return true;
        case TOK_SLASH_EQ: *out_op = ASSIGN_DIV; return true;
        default:
            return false;
    }
}

static Stmt *parse_block(Parser *p) {
    Token lbrace;
    ParserVec stmts;
    size_t saved_depth;
    Token rbrace;
    Span end_span;
    Stmt *block;

    if (!expect_tok(p, TOK_LBRACE, "'{' to start block", &lbrace)) {
        return NULL;
    }

    saved_depth = p->delim_depth;
    p->delim_depth = 0u;
    pvec_init(&stmts, sizeof(Stmt *));
    skip_newlines_and_semis(p);

    while (!check(p, TOK_RBRACE) && !at_eof(p)) {
        size_t before = p->pos;
        Stmt *s = parse_stmt(p);
        if (s != NULL) {
            pvec_push(&stmts, &s);
        } else {
            synchronize_stmt(p, before);
        }
        skip_newlines_and_semis(p);
    }

    if (check(p, TOK_RBRACE)) {
        rbrace = advance(p);
        end_span = rbrace.span;
    } else {
        Token tok = peek(p);
        if (tok.kind != TOK_ERROR && p->diag != NULL) {
            diag_error(p->diag, tok.span, "expected '}' to close block, found %s",
                       token_kind_name(tok.kind));
        }
        end_span = previous_span(p);
    }

    p->delim_depth = saved_depth;
    block = alloc_stmt(p, STMT_BLOCK, span_merge(lbrace.span, end_span));
    block->as.block.stmts = (Stmt **)pvec_to_arena(
        &stmts, p->arena, &block->as.block.stmt_count);
    return block;
}

static Stmt *parse_let_or_var(Parser *p, StmtKind kind) {
    Token kw = advance(p);
    Token name_tok;
    TypeNode *type = NULL;
    Expr *init;
    Stmt *s;

    if (!expect_tok(p, TOK_IDENT, "variable name", &name_tok)) {
        return NULL;
    }

    if (check(p, TOK_COLON)) {
        advance(p);
        skip_newlines(p);
        type = parse_type(p);
        if (type == NULL) {
            return NULL;
        }
    }

    if (!expect_tok(p, TOK_ASSIGN, "'=' after binding", NULL)) {
        return NULL;
    }
    skip_newlines(p);

    init = parse_expr_with_struct_lit(p, true);
    if (init == NULL) {
        return NULL;
    }

    if (!consume_stmt_terminator(p)) {
        return NULL;
    }

    s = alloc_stmt(p, kind, span_merge(kw.span, init->span));
    s->as.binding.name = arena_strndup(p->arena, name_tok.lexeme, name_tok.lexeme_len);
    s->as.binding.type = type;
    s->as.binding.init = init;
    return s;
}

static Stmt *parse_if(Parser *p) {
    Token kw = advance(p); /* 'if' */
    Expr *cond;
    Stmt *then_block;
    Stmt *else_branch = NULL;
    Span end_span;
    Stmt *s;

    cond = parse_expr_with_struct_lit(p, false);
    if (cond == NULL) {
        return NULL;
    }

    then_block = parse_block(p);
    if (then_block == NULL) {
        return NULL;
    }
    end_span = then_block->span;

    skip_newlines(p);
    if (check(p, TOK_KW_ELSE)) {
        advance(p);
        if (check(p, TOK_KW_IF)) {
            else_branch = parse_if(p);
        } else {
            else_branch = parse_block(p);
        }
        if (else_branch == NULL) {
            return NULL;
        }
        end_span = else_branch->span;
    }

    s = alloc_stmt(p, STMT_IF, span_merge(kw.span, end_span));
    s->as.if_stmt.cond = cond;
    s->as.if_stmt.then_block = then_block;
    s->as.if_stmt.else_branch = else_branch;
    return s;
}

static Stmt *parse_while(Parser *p) {
    Token kw = advance(p); /* 'while' */
    Expr *cond;
    Stmt *body;
    Stmt *s;

    cond = parse_expr_with_struct_lit(p, false);
    if (cond == NULL) {
        return NULL;
    }

    body = parse_block(p);
    if (body == NULL) {
        return NULL;
    }

    s = alloc_stmt(p, STMT_WHILE, span_merge(kw.span, body->span));
    s->as.while_stmt.cond = cond;
    s->as.while_stmt.body = body;
    return s;
}

static Stmt *parse_for(Parser *p) {
    Token kw = advance(p); /* 'for' */
    Token var_tok;
    Expr *start;
    Expr *end;
    Stmt *body;
    Stmt *s;

    if (!expect_tok(p, TOK_IDENT, "loop variable name", &var_tok)) {
        return NULL;
    }
    if (!expect_tok(p, TOK_KW_IN, "'in' after loop variable", NULL)) {
        return NULL;
    }

    start = parse_expr_with_struct_lit(p, false);
    if (start == NULL) {
        return NULL;
    }

    if (!expect_tok(p, TOK_DOT_DOT, "'..' in for range", NULL)) {
        return NULL;
    }
    skip_newlines(p);

    end = parse_expr_with_struct_lit(p, false);
    if (end == NULL) {
        return NULL;
    }

    body = parse_block(p);
    if (body == NULL) {
        return NULL;
    }

    s = alloc_stmt(p, STMT_FOR, span_merge(kw.span, body->span));
    s->as.for_stmt.var_name = arena_strndup(p->arena, var_tok.lexeme, var_tok.lexeme_len);
    s->as.for_stmt.start = start;
    s->as.for_stmt.end = end;
    s->as.for_stmt.body = body;
    return s;
}

static Stmt *parse_return(Parser *p) {
    Token kw = advance(p); /* 'return' */
    Token next = peek(p);
    Expr *val = NULL;
    Span end_span = kw.span;
    Stmt *s;

    if (next.kind != TOK_NEWLINE &&
        next.kind != TOK_SEMI &&
        next.kind != TOK_RBRACE &&
        next.kind != TOK_EOF) {
        val = parse_expr_with_struct_lit(p, true);
        if (val == NULL) {
            return NULL;
        }
        end_span = val->span;
    }

    if (!consume_stmt_terminator(p)) {
        return NULL;
    }

    s = alloc_stmt(p, STMT_RETURN, span_merge(kw.span, end_span));
    s->as.return_stmt.value = val;
    return s;
}

static Stmt *parse_arena_stmt(Parser *p) {
    Token kw = advance(p); /* 'arena' */
    Token name_tok;
    Stmt *body;
    Stmt *s;

    if (!expect_tok(p, TOK_IDENT, "arena name", &name_tok)) {
        return NULL;
    }

    body = parse_block(p);
    if (body == NULL) {
        return NULL;
    }

    s = alloc_stmt(p, STMT_ARENA, span_merge(kw.span, body->span));
    s->as.arena_stmt.arena_name = arena_strndup(p->arena, name_tok.lexeme, name_tok.lexeme_len);
    s->as.arena_stmt.body = body;
    return s;
}

static Stmt *parse_stmt(Parser *p) {
    Token tok = peek(p);

    switch (tok.kind) {
        case TOK_KW_LET:
            return parse_let_or_var(p, STMT_LET);
        case TOK_KW_VAR:
            return parse_let_or_var(p, STMT_VAR);
        case TOK_KW_IF:
            return parse_if(p);
        case TOK_KW_WHILE:
            return parse_while(p);
        case TOK_KW_FOR:
            return parse_for(p);
        case TOK_KW_BREAK:
            advance(p);
            if (!consume_stmt_terminator(p)) {
                return NULL;
            }
            return alloc_stmt(p, STMT_BREAK, tok.span);
        case TOK_KW_CONTINUE:
            advance(p);
            if (!consume_stmt_terminator(p)) {
                return NULL;
            }
            return alloc_stmt(p, STMT_CONTINUE, tok.span);
        case TOK_KW_RETURN:
            return parse_return(p);
        case TOK_KW_ARENA:
            return parse_arena_stmt(p);
        case TOK_LBRACE:
            return parse_block(p);
        default: {
            Expr *lhs = parse_expr_with_struct_lit(p, true);
            AssignOp assign_op;

            if (lhs == NULL) {
                return NULL;
            }

            if (match_assign_op(peek(p).kind, &assign_op)) {
                Expr *rhs;
                Stmt *s;
                bool valid_lhs = is_valid_lvalue(lhs);
                if (!valid_lhs && p->diag != NULL) {
                    diag_error(p->diag, lhs->span, "invalid assignment target");
                }
                advance(p);
                skip_newlines(p);
                rhs = parse_expr_with_struct_lit(p, true);
                if (rhs == NULL) {
                    return NULL;
                }
                if (!consume_stmt_terminator(p)) {
                    return NULL;
                }
                if (!valid_lhs) {
                    return NULL;
                }
                s = alloc_stmt(p, STMT_ASSIGN, span_merge(lhs->span, rhs->span));
                s->as.assign.op = assign_op;
                s->as.assign.target = lhs;
                s->as.assign.value = rhs;
                return s;
            }

            if (!consume_stmt_terminator(p)) {
                return NULL;
            }
            {
                Stmt *s = alloc_stmt(p, STMT_EXPR, lhs->span);
                s->as.expr_stmt.expr = lhs;
                return s;
            }
        }
    }
}

/* ========================================================================= */
/* Top-Level Declaration Parser                                              */
/* ========================================================================= */

static Decl *parse_import_decl(Parser *p) {
    Token kw = advance(p); /* 'import' */
    Token path_tok;
    Decl *d;

    if (!expect_tok(p, TOK_STR_LIT, "import path string literal", &path_tok)) {
        return NULL;
    }

    if (!consume_stmt_terminator(p)) {
        return NULL;
    }

    d = alloc_decl(p, DECL_IMPORT, span_merge(kw.span, path_tok.span));
    d->as.import_decl.path_len = path_tok.val.str_val.len;
    d->as.import_decl.path = (path_tok.val.str_val.data != NULL)
        ? arena_strndup(p->arena, path_tok.val.str_val.data, path_tok.val.str_val.len)
        : arena_strdup(p->arena, "");
    return d;
}

static Decl *parse_struct_decl(Parser *p) {
    Token kw = advance(p); /* 'struct' */
    Token name_tok;
    ParserVec fields;
    Token rbrace;
    Decl *d;

    if (!expect_tok(p, TOK_IDENT, "struct name", &name_tok)) {
        return NULL;
    }
    if (!expect_tok(p, TOK_LBRACE, "'{' after struct name", NULL)) {
        return NULL;
    }

    pvec_init(&fields, sizeof(StructFieldDecl));
    skip_newlines(p);

    while (!check(p, TOK_RBRACE) && !at_eof(p)) {
        Token field_tok;
        TypeNode *ftype;
        StructFieldDecl fd;

        if (!expect_tok(p, TOK_IDENT, "struct field name", &field_tok)) {
            pvec_free(&fields);
            return NULL;
        }
        if (!expect_tok(p, TOK_COLON, "':' after struct field name", NULL)) {
            pvec_free(&fields);
            return NULL;
        }
        skip_newlines(p);

        ftype = parse_type(p);
        if (ftype == NULL) {
            pvec_free(&fields);
            return NULL;
        }

        fd.name = arena_strndup(p->arena, field_tok.lexeme, field_tok.lexeme_len);
        fd.type = ftype;
        fd.span = span_merge(field_tok.span, ftype->span);
        pvec_push(&fields, &fd);

        if (check(p, TOK_COMMA)) {
            advance(p);
            skip_newlines(p);
        } else if (check(p, TOK_NEWLINE)) {
            skip_newlines(p);
        } else if (check(p, TOK_RBRACE) || at_eof(p)) {
            break;
        } else {
            Token bad = peek(p);
            if (bad.kind != TOK_ERROR && p->diag != NULL) {
                diag_error(p->diag, bad.span,
                           "expected ',' or newline after struct field, found %s",
                           token_kind_name(bad.kind));
            }
            pvec_free(&fields);
            return NULL;
        }
    }

    if (!expect_tok(p, TOK_RBRACE, "'}' to close struct", &rbrace)) {
        pvec_free(&fields);
        return NULL;
    }

    d = alloc_decl(p, DECL_STRUCT, span_merge(kw.span, rbrace.span));
    d->as.struct_decl.name = arena_strndup(p->arena, name_tok.lexeme, name_tok.lexeme_len);
    d->as.struct_decl.fields = (StructFieldDecl *)pvec_to_arena(
        &fields, p->arena, &d->as.struct_decl.field_count);
    return d;
}

static Decl *parse_enum_decl(Parser *p) {
    Token kw = advance(p); /* 'enum' */
    Token name_tok;
    ParserVec variants;
    Token rbrace;
    Decl *d;

    if (!expect_tok(p, TOK_IDENT, "enum name", &name_tok)) {
        return NULL;
    }
    if (!expect_tok(p, TOK_LBRACE, "'{' after enum name", NULL)) {
        return NULL;
    }

    pvec_init(&variants, sizeof(const char *));
    skip_newlines(p);

    while (!check(p, TOK_RBRACE) && !at_eof(p)) {
        Token var_tok;
        const char *vname;

        if (!expect_tok(p, TOK_IDENT, "enum variant name", &var_tok)) {
            pvec_free(&variants);
            return NULL;
        }

        vname = arena_strndup(p->arena, var_tok.lexeme, var_tok.lexeme_len);
        pvec_push(&variants, &vname);

        if (check(p, TOK_COMMA)) {
            advance(p);
            skip_newlines(p);
        } else if (check(p, TOK_NEWLINE)) {
            skip_newlines(p);
        } else if (check(p, TOK_RBRACE) || at_eof(p)) {
            break;
        } else {
            Token bad = peek(p);
            if (bad.kind != TOK_ERROR && p->diag != NULL) {
                diag_error(p->diag, bad.span,
                           "expected ',' or newline after enum variant, found %s",
                           token_kind_name(bad.kind));
            }
            pvec_free(&variants);
            return NULL;
        }
    }

    if (!expect_tok(p, TOK_RBRACE, "'}' to close enum", &rbrace)) {
        pvec_free(&variants);
        return NULL;
    }

    d = alloc_decl(p, DECL_ENUM, span_merge(kw.span, rbrace.span));
    d->as.enum_decl.name = arena_strndup(p->arena, name_tok.lexeme, name_tok.lexeme_len);
    d->as.enum_decl.variants = (const char **)pvec_to_arena(
        &variants, p->arena, &d->as.enum_decl.variant_count);
    return d;
}

static Decl *parse_fn_decl(Parser *p, bool is_extern) {
    Token start_tok = advance(p); /* 'extern' or 'fn' */
    Token name_tok;
    ParserVec params;
    Token rparen;
    TypeNode *ret_type;
    Span end_span;
    Stmt *body = NULL;
    Decl *d;

    if (is_extern) {
        if (!expect_tok(p, TOK_KW_FN, "'fn' after 'extern'", NULL)) {
            return NULL;
        }
    }

    if (!expect_tok(p, TOK_IDENT, "function name", &name_tok)) {
        return NULL;
    }
    if (!expect_tok(p, TOK_LPAREN, "'(' after function name", NULL)) {
        return NULL;
    }

    pvec_init(&params, sizeof(ParamDecl));
    p->delim_depth++;
    skip_newlines(p);

    while (!check(p, TOK_RPAREN) && !at_eof(p)) {
        Token param_tok;
        TypeNode *ptype;
        ParamDecl pd;

        if (!expect_tok(p, TOK_IDENT, "parameter name", &param_tok)) {
            p->delim_depth--;
            pvec_free(&params);
            return NULL;
        }
        skip_newlines(p);
        if (!expect_tok(p, TOK_COLON, "':' after parameter name", NULL)) {
            p->delim_depth--;
            pvec_free(&params);
            return NULL;
        }
        skip_newlines(p);

        ptype = parse_type(p);
        if (ptype == NULL) {
            p->delim_depth--;
            pvec_free(&params);
            return NULL;
        }

        pd.name = arena_strndup(p->arena, param_tok.lexeme, param_tok.lexeme_len);
        pd.type = ptype;
        pd.span = span_merge(param_tok.span, ptype->span);
        pvec_push(&params, &pd);

        skip_newlines(p);
        if (check(p, TOK_COMMA)) {
            advance(p);
            skip_newlines(p);
        } else {
            break;
        }
    }

    if (!expect_tok(p, TOK_RPAREN, "')' after parameter list", &rparen)) {
        p->delim_depth--;
        pvec_free(&params);
        return NULL;
    }
    p->delim_depth--;

    end_span = rparen.span;

    if (check(p, TOK_ARROW)) {
        advance(p);
        skip_newlines(p);
        ret_type = parse_type(p);
        if (ret_type == NULL) {
            pvec_free(&params);
            return NULL;
        }
        end_span = ret_type->span;
    } else {
        ret_type = alloc_type(p, TYPE_PRIMITIVE, rparen.span);
        ret_type->as.prim = PRIM_VOID;
    }

    if (is_extern) {
        if (!consume_stmt_terminator(p)) {
            pvec_free(&params);
            return NULL;
        }
    } else {
        body = parse_block(p);
        if (body == NULL) {
            pvec_free(&params);
            return NULL;
        }
        end_span = body->span;
    }

    d = alloc_decl(p, is_extern ? DECL_EXTERN_FN : DECL_FN,
                   span_merge(start_tok.span, end_span));
    d->as.fn_decl.name = arena_strndup(p->arena, name_tok.lexeme, name_tok.lexeme_len);
    d->as.fn_decl.params = (ParamDecl *)pvec_to_arena(
        &params, p->arena, &d->as.fn_decl.param_count);
    d->as.fn_decl.return_type = ret_type;
    d->as.fn_decl.body = body;
    return d;
}

static Decl *parse_decl(Parser *p) {
    Token tok = peek(p);

    switch (tok.kind) {
        case TOK_KW_IMPORT:
            return parse_import_decl(p);
        case TOK_KW_STRUCT:
            return parse_struct_decl(p);
        case TOK_KW_ENUM:
            return parse_enum_decl(p);
        case TOK_KW_EXTERN:
            return parse_fn_decl(p, true);
        case TOK_KW_FN:
            return parse_fn_decl(p, false);
        default:
            if (tok.kind != TOK_ERROR && p->diag != NULL) {
                diag_error(p->diag, tok.span, "expected top-level declaration, found %s",
                           token_kind_name(tok.kind));
            }
            return NULL;
    }
}

/* ========================================================================= */
/* Public Entry Point                                                        */
/* ========================================================================= */

Program *parse_program(const TokenList *tokens, CompilerArena *arena, DiagEngine *diag) {
    Parser p;
    ParserVec decls;
    Program *prog;

    if (arena == NULL) {
        return NULL;
    }

    memset(&p, 0, sizeof(p));
    p.tokens = tokens;
    p.pos = 0;
    p.arena = arena;
    p.diag = diag;
    p.allow_struct_lit = true;
    p.delim_depth = 0u;
    p.eof_tok.kind = TOK_EOF;
    if (tokens != NULL && tokens->count > 0u && tokens->items != NULL) {
        p.eof_tok = tokens->items[tokens->count - 1u];
        p.eof_tok.kind = TOK_EOF;
    }

    prog = (Program *)arena_alloc(arena, sizeof(Program));
    if (tokens == NULL || tokens->count == 0u || tokens->items == NULL) {
        return prog;
    }

    pvec_init(&decls, sizeof(Decl *));
    skip_newlines_and_semis(&p);

    while (!at_eof(&p)) {
        size_t before = p.pos;
        Decl *d = parse_decl(&p);
        if (d != NULL) {
            pvec_push(&decls, &d);
        } else {
            synchronize_decl(&p, before);
        }
        skip_newlines_and_semis(&p);
    }

    prog->decls = (Decl **)pvec_to_arena(&decls, arena, &prog->decl_count);
    return prog;
}
