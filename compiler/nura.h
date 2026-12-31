#ifndef NURA_H
#define NURA_H

#if defined(_MSC_VER) && !defined(_CRT_SECURE_NO_WARNINGS)
#define _CRT_SECURE_NO_WARNINGS
#endif

#include <ctype.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ========================================================================= */
/* 1. Compiler Arena                                                         */
/* ========================================================================= */

typedef union NuraMaxAlign {
    long long ll;
    double d;
    void *p;
    size_t sz;
} NuraMaxAlign;

typedef struct ArenaBlock {
    struct ArenaBlock *next;
    size_t capacity;
    size_t used;
    NuraMaxAlign data[1]; /* flexible tail accessed via (unsigned char *)block->data */
} ArenaBlock;

typedef struct CompilerArena {
    ArenaBlock *head;
    ArenaBlock *current;
    size_t default_block_size;
} CompilerArena;

void arena_init(CompilerArena *arena, size_t default_block_size);
void *arena_alloc(CompilerArena *arena, size_t size);
char *arena_strdup(CompilerArena *arena, const char *s);
char *arena_strndup(CompilerArena *arena, const char *s, size_t len);
void arena_free(CompilerArena *arena);

/* ========================================================================= */
/* 2. Source File & Span                                                     */
/* ========================================================================= */

typedef struct SourceFile {
    const char *path;      /* pointer to path string */
    char *content;         /* NUL-terminated file contents (heap-owned) */
    size_t length;         /* byte length excluding NUL */
    size_t *line_offsets;  /* 0-based byte offset of each 1-based line */
    size_t line_count;     /* >= 1 */
} SourceFile;

typedef struct Span {
    const SourceFile *file;
    size_t offset;         /* 0-based byte offset into file->content */
    size_t length;         /* byte length (>= 1 for caret rendering) */
    uint32_t line;         /* 1-based line number */
    uint32_t col;          /* 1-based column number on line */
} Span;

bool source_file_read(SourceFile *sf, const char *path);
void source_file_free(SourceFile *sf);
void source_file_get_line(const SourceFile *sf, uint32_t line,
                          const char **out_start, size_t *out_len);
Span span_make(const SourceFile *file, size_t offset, size_t length,
               uint32_t line, uint32_t col);
Span span_merge(Span start, Span end);

/* ========================================================================= */
/* 3. Diagnostic Engine                                                      */
/* ========================================================================= */

typedef struct DiagEngine {
    size_t error_count;
    size_t max_errors;
    bool suppressed_notice_printed;
    FILE *out;
} DiagEngine;

void diag_init(DiagEngine *diag, size_t max_errors);
void diag_error(DiagEngine *diag, Span span, const char *fmt, ...);
void diag_fatal(DiagEngine *diag, const char *fmt, ...);
size_t diag_error_count(const DiagEngine *diag);
bool diag_has_errors(const DiagEngine *diag);

/* ========================================================================= */
/* 4. Lexer Tokens                                                           */
/* ========================================================================= */

typedef enum TokenKind {
    /* 20 Keywords */
    TOK_KW_FN = 0,
    TOK_KW_EXTERN,
    TOK_KW_STRUCT,
    TOK_KW_ENUM,
    TOK_KW_LET,
    TOK_KW_VAR,
    TOK_KW_IF,
    TOK_KW_ELSE,
    TOK_KW_WHILE,
    TOK_KW_FOR,
    TOK_KW_IN,
    TOK_KW_BREAK,
    TOK_KW_CONTINUE,
    TOK_KW_RETURN,
    TOK_KW_ARENA,
    TOK_KW_IMPORT,
    TOK_KW_AS,
    TOK_KW_TRUE,
    TOK_KW_FALSE,
    TOK_KW_NULL,

    /* Identifiers & Literals */
    TOK_IDENT,
    TOK_INT_LIT,
    TOK_FLOAT_LIT,
    TOK_STR_LIT,
    TOK_CHAR_LIT,

    /* Single-char & Multi-char Operators / Punctuation */
    TOK_PLUS,        /* + */
    TOK_MINUS,       /* - */
    TOK_STAR,        /* * */
    TOK_SLASH,       /* / */
    TOK_PERCENT,     /* % */
    TOK_AMP,         /* & */
    TOK_PIPE,        /* | */
    TOK_CARET,       /* ^ */
    TOK_TILDE,       /* ~ */
    TOK_BANG,        /* ! */
    TOK_ASSIGN,      /* = */
    TOK_LT,          /* < */
    TOK_GT,          /* > */
    TOK_PLUS_EQ,     /* += */
    TOK_MINUS_EQ,    /* -= */
    TOK_STAR_EQ,     /* *= */
    TOK_SLASH_EQ,    /* /= */
    TOK_EQ,          /* == */
    TOK_NEQ,         /* != */
    TOK_LE,          /* <= */
    TOK_GE,          /* >= */
    TOK_AND,         /* && */
    TOK_OR,          /* || */
    TOK_SHL,         /* << */
    TOK_SHR,         /* >> */
    TOK_ARROW,       /* -> */
    TOK_COLON_COLON, /* :: */
    TOK_DOT_DOT,     /* .. */
    TOK_LPAREN,      /* ( */
    TOK_RPAREN,      /* ) */
    TOK_LBRACE,      /* { */
    TOK_RBRACE,      /* } */
    TOK_LBRACKET,    /* [ */
    TOK_RBRACKET,    /* ] */
    TOK_COMMA,       /* , */
    TOK_COLON,       /* : */
    TOK_SEMI,        /* ; */
    TOK_DOT,         /* . */

    /* Special */
    TOK_NEWLINE,
    TOK_EOF,
    TOK_ERROR
} TokenKind;

typedef struct Token {
    TokenKind kind;
    Span span;
    const char *lexeme;
    size_t lexeme_len;
    union {
        uint64_t int_val;
        double float_val;
        struct {
            const char *data;
            size_t len;
        } str_val;
    } val;
} Token;

typedef struct TokenList {
    Token *items;
    size_t count;
    size_t capacity;
} TokenList;

bool lex_file(const SourceFile *sf, CompilerArena *arena, DiagEngine *diag,
              TokenList *out_tokens);
void token_list_free(TokenList *list);
const char *token_kind_name(TokenKind kind);

/* ========================================================================= */
/* 5. Abstract Syntax Tree                                                   */
/* ========================================================================= */

typedef enum PrimitiveType {
    PRIM_VOID = 0,
    PRIM_BOOL,
    PRIM_U8,
    PRIM_I32,
    PRIM_I64,
    PRIM_U32,
    PRIM_U64,
    PRIM_F32,
    PRIM_F64,
    PRIM_STR,
    PRIM_ARENA
} PrimitiveType;

typedef enum TypeKind {
    TYPE_PRIMITIVE = 0,
    TYPE_POINTER,
    TYPE_SLICE,
    TYPE_ARRAY,
    TYPE_NAMED
} TypeKind;

typedef struct TypeNode {
    TypeKind kind;
    Span span;
    union {
        PrimitiveType prim;
        struct TypeNode *inner; /* TYPE_POINTER, TYPE_SLICE */
        struct {
            struct TypeNode *elem;
            uint64_t length;
        } array;                /* TYPE_ARRAY */
        const char *name;       /* TYPE_NAMED */
    } as;
} TypeNode;

typedef enum UnaryOp {
    UNOP_NEG = 0,  /* - */
    UNOP_NOT,      /* ! */
    UNOP_BITNOT,   /* ~ */
    UNOP_ADDR,     /* & */
    UNOP_DEREF     /* * */
} UnaryOp;

typedef enum BinaryOp {
    BINOP_MUL = 0, /* * */
    BINOP_DIV,     /* / */
    BINOP_MOD,     /* % */
    BINOP_ADD,     /* + */
    BINOP_SUB,     /* - */
    BINOP_SHL,     /* << */
    BINOP_SHR,     /* >> */
    BINOP_LT,      /* < */
    BINOP_LE,      /* <= */
    BINOP_GT,      /* > */
    BINOP_GE,      /* >= */
    BINOP_EQ,      /* == */
    BINOP_NEQ,     /* != */
    BINOP_BITAND,  /* & */
    BINOP_BITXOR,  /* ^ */
    BINOP_BITOR,   /* | */
    BINOP_AND,     /* && */
    BINOP_OR       /* || */
} BinaryOp;

typedef enum ExprKind {
    EXPR_INT_LIT = 0,
    EXPR_FLOAT_LIT,
    EXPR_BOOL_LIT,
    EXPR_NULL_LIT,
    EXPR_CHAR_LIT,
    EXPR_STR_LIT,
    EXPR_IDENT,
    EXPR_ENUM_VARIANT,
    EXPR_STRUCT_LIT,
    EXPR_ARRAY_LIT,
    EXPR_UNARY,
    EXPR_BINARY,
    EXPR_CAST,
    EXPR_CALL,
    EXPR_FIELD,
    EXPR_INDEX,
    EXPR_SLICE
} ExprKind;

typedef struct Expr Expr;
typedef struct Decl Decl;
typedef struct SemaType SemaType;

typedef enum SemaTypeKind {
    SEMA_VOID = 0,
    SEMA_BOOL,
    SEMA_U8,
    SEMA_I32,
    SEMA_I64,
    SEMA_U32,
    SEMA_U64,
    SEMA_F32,
    SEMA_F64,
    SEMA_STR,
    SEMA_ARENA,
    SEMA_POINTER,
    SEMA_SLICE,
    SEMA_ARRAY,
    SEMA_STRUCT,
    SEMA_ENUM,
    SEMA_NULL_ANY /* internal unresolved null sentinel; never survives sema */
} SemaTypeKind;

typedef enum SemaBuiltinKind {
    BUILTIN_NONE = 0,
    BUILTIN_ARENA_ALLOC,
    BUILTIN_ARENA_USED,
    BUILTIN_ARENA_RESET,
    BUILTIN_STR_LEN,
    BUILTIN_STR_EQ,
    BUILTIN_STR_CONTAINS,
    BUILTIN_STR_CSTR,
    BUILTIN_PRINT_STR,
    BUILTIN_PRINTLN_STR,
    BUILTIN_PRINT_I32,
    BUILTIN_PRINT_I64,
    BUILTIN_PRINT_U32,
    BUILTIN_PRINT_U64,
    BUILTIN_PRINT_F64,
    BUILTIN_PRINT_BOOL,
    BUILTIN_SIZE_OF,
    BUILTIN_STR_FROM_PARTS,
    BUILTIN_MEM_COPY,
    BUILTIN_ASSERT,
    BUILTIN_ASSERT_EQ_I32,
    BUILTIN_ASSERT_EQ_I64,
    BUILTIN_ASSERT_EQ_U32,
    BUILTIN_ASSERT_EQ_U64,
    BUILTIN_ASSERT_EQ_BOOL,
    BUILTIN_ASSERT_EQ_STR,
    BUILTIN_EPRINT_STR,
    BUILTIN_EPRINTLN_STR,
    BUILTIN_IO_READ_FILE_RAW,
    BUILTIN_IO_WRITE_FILE_RAW,
    BUILTIN_IO_FILE_EXISTS_RAW,
    BUILTIN_IO_REMOVE_FILE_RAW,
    BUILTIN_EXIT_CODE
} SemaBuiltinKind;

typedef struct StructFieldInit {
    const char *name;
    Expr *value;
    Span span;
} StructFieldInit;

struct Expr {
    ExprKind kind;
    Span span;
    SemaType *sema_type;
    uint32_t origin_depth;
    const char *origin_arena_name;
    uint32_t sym_id;
    SemaBuiltinKind builtin_kind;
    const Decl *resolved_fn;
    bool is_field_len;
    union {
        uint64_t int_val;        /* EXPR_INT_LIT, EXPR_CHAR_LIT */
        double float_val;        /* EXPR_FLOAT_LIT */
        bool bool_val;           /* EXPR_BOOL_LIT */
        struct {
            const char *data;
            size_t len;
        } str_val;               /* EXPR_STR_LIT */
        const char *ident;       /* EXPR_IDENT */
        struct {
            const char *enum_name;
            const char *variant_name;
        } enum_variant;          /* EXPR_ENUM_VARIANT */
        struct {
            const char *type_name;
            StructFieldInit *fields;
            size_t field_count;
        } struct_lit;            /* EXPR_STRUCT_LIT */
        struct {
            Expr **elements;
            size_t element_count;
        } array_lit;             /* EXPR_ARRAY_LIT */
        struct {
            UnaryOp op;
            Expr *operand;
        } unary;                 /* EXPR_UNARY */
        struct {
            BinaryOp op;
            Expr *left;
            Expr *right;
        } binary;                /* EXPR_BINARY */
        struct {
            Expr *expr;
            TypeNode *target_type;
        } cast;                  /* EXPR_CAST */
        struct {
            Expr *callee;
            Expr **args;
            size_t arg_count;
        } call;                  /* EXPR_CALL */
        struct {
            Expr *object;
            const char *field_name;
        } field;                 /* EXPR_FIELD */
        struct {
            Expr *object;
            Expr *index;
        } index;                 /* EXPR_INDEX */
        struct {
            Expr *object;
            Expr *start;
            Expr *end;
        } slice;                 /* EXPR_SLICE */
    } as;
};

typedef enum AssignOp {
    ASSIGN_EQ = 0, /* = */
    ASSIGN_ADD,    /* += */
    ASSIGN_SUB,    /* -= */
    ASSIGN_MUL,    /* *= */
    ASSIGN_DIV     /* /= */
} AssignOp;

typedef enum StmtKind {
    STMT_LET = 0,
    STMT_VAR,
    STMT_ASSIGN,
    STMT_IF,
    STMT_WHILE,
    STMT_FOR,
    STMT_BREAK,
    STMT_CONTINUE,
    STMT_RETURN,
    STMT_ARENA,
    STMT_BLOCK,
    STMT_EXPR
} StmtKind;

typedef struct Stmt Stmt;

struct Stmt {
    StmtKind kind;
    Span span;
    SemaType *sema_type;
    uint32_t sym_id;
    uint32_t scope_depth;
    union {
        struct {
            const char *name;
            TypeNode *type; /* NULL if omitted */
            Expr *init;
        } binding;          /* STMT_LET, STMT_VAR */
        struct {
            AssignOp op;
            Expr *target;
            Expr *value;
        } assign;           /* STMT_ASSIGN */
        struct {
            Expr *cond;
            Stmt *then_block;
            Stmt *else_branch; /* NULL, STMT_IF, or STMT_BLOCK */
        } if_stmt;          /* STMT_IF */
        struct {
            Expr *cond;
            Stmt *body;
        } while_stmt;       /* STMT_WHILE */
        struct {
            const char *var_name;
            Expr *start;
            Expr *end;
            Stmt *body;
        } for_stmt;         /* STMT_FOR */
        struct {
            Expr *value;    /* NULL if omitted */
        } return_stmt;      /* STMT_RETURN */
        struct {
            const char *arena_name;
            Stmt *body;
        } arena_stmt;       /* STMT_ARENA */
        struct {
            Stmt **stmts;
            size_t stmt_count;
        } block;            /* STMT_BLOCK */
        struct {
            Expr *expr;
        } expr_stmt;        /* STMT_EXPR */
    } as;
};

typedef enum DeclKind {
    DECL_IMPORT = 0,
    DECL_STRUCT,
    DECL_ENUM,
    DECL_EXTERN_FN,
    DECL_FN
} DeclKind;

typedef struct StructFieldDecl {
    const char *name;
    TypeNode *type;
    Span span;
    SemaType *sema_type;
} StructFieldDecl;

typedef struct ParamDecl {
    const char *name;
    TypeNode *type;
    Span span;
    SemaType *sema_type;
    uint32_t sym_id;
} ParamDecl;

struct Decl {
    DeclKind kind;
    Span span;
    SemaType *sema_type;
    union {
        struct {
            const char *path;
            size_t path_len;
        } import_decl;      /* DECL_IMPORT */
        struct {
            const char *name;
            StructFieldDecl *fields;
            size_t field_count;
        } struct_decl;      /* DECL_STRUCT */
        struct {
            const char *name;
            const char **variants;
            size_t variant_count;
        } enum_decl;        /* DECL_ENUM */
        struct {
            const char *name;
            ParamDecl *params;
            size_t param_count;
            TypeNode *return_type; /* always non-NULL; PRIM_VOID when omitted */
            Stmt *body;            /* NULL for DECL_EXTERN_FN, STMT_BLOCK for DECL_FN */
        } fn_decl;          /* DECL_EXTERN_FN, DECL_FN */
    } as;
};

struct SemaType {
    SemaTypeKind kind;
    union {
        struct SemaType *inner; /* SEMA_POINTER, SEMA_SLICE */
        struct {
            struct SemaType *elem;
            uint64_t length;
        } array;                /* SEMA_ARRAY */
        const Decl *decl;       /* SEMA_STRUCT, SEMA_ENUM */
    } as;
};

typedef struct Program {
    Decl **decls;
    size_t decl_count;
} Program;

Program *parse_program(const TokenList *tokens, CompilerArena *arena, DiagEngine *diag);
void ast_print_program(const Program *prog, FILE *out);

/* ========================================================================= */
/* 6. Multi-File Loader                                                      */
/* ========================================================================= */

typedef struct LoadedProgram {
    SourceFile **files;           /* heap array of individually heap-allocated SourceFile* so Span.file pointers never move */
    const char **canonical_paths; /* heap array of arena-allocated canonical path strings */
    size_t file_count;
    size_t file_capacity;
    Program *program;             /* merged flat Program AST (DECL_IMPORT stripped, post-order) */
} LoadedProgram;

bool nura_load_program(const char *entry_path, const char *exe_path,
                       CompilerArena *arena, DiagEngine *diag,
                       LoadedProgram *out_loaded);
void loaded_program_free(LoadedProgram *loaded);

/* ========================================================================= */
/* 7. Semantic Analyzer                                                      */
/* ========================================================================= */

typedef struct SemaResult {
    const Decl *main_fn;           /* NULL if no fn main */
    const Decl **ordered_structs;  /* topologically sorted DECL_STRUCT list */
    size_t ordered_struct_count;
    const Decl **enums;
    size_t enum_count;
    const Decl **extern_fns;
    size_t extern_fn_count;
    const Decl **fns;
    size_t fn_count;
    const Decl **test_fns;         /* discovered test_* functions in entry_file */
    size_t test_fn_count;
    SemaType **slice_types;        /* deduplicated SEMA_SLICE types used across program */
    size_t slice_type_count;
    SemaType **array_types;        /* deduplicated SEMA_ARRAY types used across program */
    size_t array_type_count;
    uint32_t next_sym_id;
} SemaResult;

bool sema_type_eq(const SemaType *a, const SemaType *b);
const char *sema_type_name(const SemaType *t, char *buf, size_t buf_size);
bool sema_check_program_ex(Program *prog, CompilerArena *arena, DiagEngine *diag,
                           bool test_mode, const SourceFile *entry_file,
                           SemaResult *out_result);
bool sema_check_program(Program *prog, CompilerArena *arena, DiagEngine *diag,
                        SemaResult *out_result);

/* ========================================================================= */
/* 8. C99 Code Generator                                                     */
/* ========================================================================= */

bool codegen_emit_c(const Program *prog, const SemaResult *sema,
                    FILE *out, DiagEngine *diag);
bool codegen_emit_test_c(const Program *prog, const SemaResult *sema,
                         FILE *out, DiagEngine *diag);

/* ========================================================================= */
/* 9. Native Compiler Driver                                                 */
/* ========================================================================= */

bool driver_compile_c(const char *c_path, const char *out_exe_path,
                      bool keep_intermediates, DiagEngine *diag);
bool driver_compile_c_ex(const char *c_path, const char *out_exe_path,
                         bool keep_intermediates, bool release_opt,
                         DiagEngine *diag);
bool driver_run_exe(const char *exe_path, int *out_exit_code, DiagEngine *diag);
bool driver_run_exe_with_arg(const char *exe_path, const char *arg,
                             int *out_exit_code, DiagEngine *diag);
void driver_make_build_c_path(const char *out_exe_path, char *buf, size_t buf_size);
bool driver_make_temp_run_paths(const char *input_nura_path,
                                char *c_buf, size_t c_buf_size,
                                char *exe_buf, size_t exe_buf_size);

/* ========================================================================= */
/* 10. Canonical Source Formatter                                            */
/* ========================================================================= */

typedef enum FmtMode {
    FMT_IN_PLACE = 0,
    FMT_CHECK,
    FMT_STDOUT
} FmtMode;

bool fmt_format_source(const SourceFile *sf, CompilerArena *arena,
                       char **out_buf, size_t *out_len);
int fmt_run_cli(const char *const *files, size_t file_count, FmtMode mode);

#endif /* NURA_H */
