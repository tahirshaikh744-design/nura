#include "nura.h"

static void print_usage(FILE *out) {
    fprintf(out,
            "Usage:\n"
            "  nurac lex <file.nura>\n"
            "  nurac ast <file.nura>\n"
            "  nurac check <file.nura>\n"
            "  nurac emit <file.nura> [-o <out.c>]\n"
            "  nurac build <file.nura> -o <out_exe> [--release] [--keep-c]\n"
            "  nurac run <file.nura> [--release] [--keep-c]\n"
            "  nurac test <file1.nura> [file2.nura ...] [--filter <substr>] [--keep-c]\n"
            "  nurac fmt [--check | --stdout] <file1.nura> [file2.nura ...]\n"
            "  nurac --version\n"
            "  nurac --help\n");
}

static void print_escaped_bytes(FILE *out, const char *data, size_t len) {
    size_t i;

    if (data == NULL) {
        return;
    }

    for (i = 0; i < len; i++) {
        unsigned char ch = (unsigned char)data[i];
        switch (ch) {
            case '\n':
                fputs("\\n", out);
                break;
            case '\t':
                fputs("\\t", out);
                break;
            case '\r':
                fputs("\\r", out);
                break;
            case '"':
                fputs("\\\"", out);
                break;
            case '\\':
                fputs("\\\\", out);
                break;
            case '\0':
                fputs("\\0", out);
                break;
            default:
                if (ch < 0x20u || ch == 0x7Fu) {
                    fprintf(out, "\\x%02x", (unsigned int)ch);
                } else {
                    fputc((int)ch, out);
                }
                break;
        }
    }
}

static void print_token(const Token *tok, FILE *out) {
    uint32_t line = (tok->span.line > 0u) ? tok->span.line : 1u;
    uint32_t col = (tok->span.col > 0u) ? tok->span.col : 1u;
    const char *kind_name = token_kind_name(tok->kind);

    fprintf(out, "%u:%u %s ", (unsigned int)line, (unsigned int)col,
            (kind_name != NULL) ? kind_name : "<unknown>");

    if (tok->kind == TOK_NEWLINE) {
        fputs("<newline>\n", out);
        return;
    }
    if (tok->kind == TOK_EOF) {
        fputs("<eof>\n", out);
        return;
    }
    if (tok->kind == TOK_STR_LIT) {
        if (tok->val.str_val.data != NULL || tok->val.str_val.len == 0u) {
            fputc('"', out);
            print_escaped_bytes(out, tok->val.str_val.data, tok->val.str_val.len);
            fputs("\"\n", out);
        } else if (tok->lexeme != NULL) {
            print_escaped_bytes(out, tok->lexeme, tok->lexeme_len);
            fputc('\n', out);
        } else {
            fputs("\"\"\n", out);
        }
        return;
    }

    if (tok->lexeme != NULL && tok->lexeme_len > 0u) {
        print_escaped_bytes(out, tok->lexeme, tok->lexeme_len);
    } else {
        fputs("<empty>", out);
    }
    fputc('\n', out);
}

static int cmd_lex(const char *path) {
    SourceFile sf;
    CompilerArena arena;
    DiagEngine diag;
    TokenList tokens;
    size_t i;
    int exit_code = 1;

    memset(&sf, 0, sizeof(sf));
    memset(&tokens, 0, sizeof(tokens));
    arena_init(&arena, 0u);
    diag_init(&diag, 0u);

    if (!source_file_read(&sf, path)) {
        diag_fatal(&diag, "could not read source file '%s'", path);
        goto cleanup;
    }

    (void)lex_file(&sf, &arena, &diag, &tokens);
    if (diag_has_errors(&diag)) {
        goto cleanup;
    }

    for (i = 0; i < tokens.count; i++) {
        print_token(&tokens.items[i], stdout);
    }

    exit_code = 0;

cleanup:
    token_list_free(&tokens);
    source_file_free(&sf);
    arena_free(&arena);
    return exit_code;
}

static int cmd_ast(const char *path) {
    SourceFile sf;
    CompilerArena arena;
    DiagEngine diag;
    TokenList tokens;
    Program *prog;
    int exit_code = 1;

    memset(&sf, 0, sizeof(sf));
    memset(&tokens, 0, sizeof(tokens));
    arena_init(&arena, 0u);
    diag_init(&diag, 0u);

    if (!source_file_read(&sf, path)) {
        diag_fatal(&diag, "could not read source file '%s'", path);
        goto cleanup;
    }

    (void)lex_file(&sf, &arena, &diag, &tokens);
    prog = parse_program(&tokens, &arena, &diag);

    if (!diag_has_errors(&diag)) {
        ast_print_program(prog, stdout);
        exit_code = 0;
    }

cleanup:
    token_list_free(&tokens);
    source_file_free(&sf);
    arena_free(&arena);
    return exit_code;
}

static int cmd_check(const char *path, const char *exe_path) {
    CompilerArena arena;
    DiagEngine diag;
    LoadedProgram loaded;
    SemaResult sema;
    int exit_code = 1;

    memset(&loaded, 0, sizeof(loaded));
    memset(&sema, 0, sizeof(sema));
    arena_init(&arena, 0u);
    diag_init(&diag, 0u);

    if (!nura_load_program(path, exe_path, &arena, &diag, &loaded) || diag_has_errors(&diag)) {
        goto cleanup;
    }

    if (!sema_check_program(loaded.program, &arena, &diag, &sema) || diag_has_errors(&diag)) {
        goto cleanup;
    }

    exit_code = 0;

cleanup:
    loaded_program_free(&loaded);
    arena_free(&arena);
    return exit_code;
}

static int cmd_emit(const char *path, const char *out_path, const char *exe_path) {
    CompilerArena arena;
    DiagEngine diag;
    LoadedProgram loaded;
    SemaResult sema;
    FILE *out_fp = NULL;
    int exit_code = 1;

    memset(&loaded, 0, sizeof(loaded));
    memset(&sema, 0, sizeof(sema));
    arena_init(&arena, 0u);
    diag_init(&diag, 0u);

    if (!nura_load_program(path, exe_path, &arena, &diag, &loaded) || diag_has_errors(&diag)) {
        goto cleanup;
    }

    if (!sema_check_program(loaded.program, &arena, &diag, &sema) || diag_has_errors(&diag)) {
        goto cleanup;
    }

    if (out_path != NULL) {
        out_fp = fopen(out_path, "wb");
        if (out_fp == NULL) {
            diag_fatal(&diag, "could not open output file '%s'", out_path);
            goto cleanup;
        }
    } else {
        out_fp = stdout;
    }

    if (!codegen_emit_c(loaded.program, &sema, out_fp, &diag) || diag_has_errors(&diag)) {
        goto cleanup;
    }

    if (out_fp != stdout) {
        if (fclose(out_fp) != 0) {
            out_fp = NULL;
            diag_fatal(&diag, "failed writing output file '%s'", out_path);
            goto cleanup;
        }
        out_fp = NULL;
    } else if (fflush(stdout) != 0) {
        diag_fatal(&diag, "failed flushing stdout");
        goto cleanup;
    }

    exit_code = 0;

cleanup:
    if (out_fp != NULL && out_fp != stdout) {
        fclose(out_fp);
    }
    loaded_program_free(&loaded);
    arena_free(&arena);
    return exit_code;
}

static int cmd_build(const char *path, const char *out_exe, bool keep_c,
                     bool release, const char *exe_path_argv0) {
    CompilerArena arena;
    DiagEngine diag;
    LoadedProgram loaded;
    SemaResult sema;
    char c_path[4096];
    FILE *c_fp = NULL;
    bool c_created = false;
    int exit_code = 1;

    memset(&loaded, 0, sizeof(loaded));
    memset(&sema, 0, sizeof(sema));
    memset(c_path, 0, sizeof(c_path));
    arena_init(&arena, 0u);
    diag_init(&diag, 0u);

    if (!nura_load_program(path, exe_path_argv0, &arena, &diag, &loaded) || diag_has_errors(&diag)) {
        goto cleanup;
    }

    if (!sema_check_program(loaded.program, &arena, &diag, &sema) || diag_has_errors(&diag)) {
        goto cleanup;
    }

    if (sema.main_fn == NULL) {
        diag_fatal(&diag, "cannot build executable without 'fn main' entry point in '%s'", path);
        goto cleanup;
    }

    driver_make_build_c_path(out_exe, c_path, sizeof(c_path));
    if (c_path[0] == '\0') {
        diag_fatal(&diag, "output path is too long for generated C file");
        goto cleanup;
    }

    c_fp = fopen(c_path, "wb");
    if (c_fp == NULL) {
        diag_fatal(&diag, "could not open generated C file '%s'", c_path);
        goto cleanup;
    }
    c_created = true;

    if (!codegen_emit_c(loaded.program, &sema, c_fp, &diag) || diag_has_errors(&diag)) {
        goto cleanup;
    }

    if (fclose(c_fp) != 0) {
        c_fp = NULL;
        diag_fatal(&diag, "failed writing generated C file '%s'", c_path);
        goto cleanup;
    }
    c_fp = NULL;

    if (!driver_compile_c_ex(c_path, out_exe, keep_c, release, &diag) || diag_has_errors(&diag)) {
        goto cleanup;
    }

    exit_code = 0;

cleanup:
    if (c_fp != NULL) {
        fclose(c_fp);
    }
    if (c_created && !keep_c) {
        (void)remove(c_path);
    }
    loaded_program_free(&loaded);
    arena_free(&arena);
    return exit_code;
}

static int cmd_run(const char *path, bool keep_c, bool release,
                   const char *exe_path_argv0) {
    CompilerArena arena;
    DiagEngine diag;
    LoadedProgram loaded;
    SemaResult sema;
    char c_path[4096];
    char exe_path[4096];
    FILE *c_fp = NULL;
    bool c_created = false;
    bool exe_created = false;
    int child_exit_code = 1;
    int exit_code = 1;

    memset(&loaded, 0, sizeof(loaded));
    memset(&sema, 0, sizeof(sema));
    memset(c_path, 0, sizeof(c_path));
    memset(exe_path, 0, sizeof(exe_path));
    arena_init(&arena, 0u);
    diag_init(&diag, 0u);

    if (!nura_load_program(path, exe_path_argv0, &arena, &diag, &loaded) || diag_has_errors(&diag)) {
        goto cleanup;
    }

    if (!sema_check_program(loaded.program, &arena, &diag, &sema) || diag_has_errors(&diag)) {
        goto cleanup;
    }

    if (sema.main_fn == NULL) {
        diag_fatal(&diag, "cannot run program without 'fn main' entry point in '%s'", path);
        goto cleanup;
    }

    if (!driver_make_temp_run_paths(path, c_path, sizeof(c_path), exe_path, sizeof(exe_path)) ||
        c_path[0] == '\0' || exe_path[0] == '\0') {
        diag_fatal(&diag, "could not construct temporary build paths for '%s'", path);
        goto cleanup;
    }

    c_fp = fopen(c_path, "wb");
    if (c_fp == NULL) {
        diag_fatal(&diag, "could not open temporary C file '%s'", c_path);
        goto cleanup;
    }
    c_created = true;

    if (!codegen_emit_c(loaded.program, &sema, c_fp, &diag) || diag_has_errors(&diag)) {
        goto cleanup;
    }

    if (fclose(c_fp) != 0) {
        c_fp = NULL;
        diag_fatal(&diag, "failed writing temporary C file '%s'", c_path);
        goto cleanup;
    }
    c_fp = NULL;

    exe_created = true;
    if (!driver_compile_c_ex(c_path, exe_path, keep_c, release, &diag) || diag_has_errors(&diag)) {
        goto cleanup;
    }

    (void)fflush(NULL);
    if (!driver_run_exe(exe_path, &child_exit_code, &diag)) {
        goto cleanup;
    }

    exit_code = child_exit_code;

cleanup:
    if (c_fp != NULL) {
        fclose(c_fp);
    }
    if (exe_created) {
        (void)remove(exe_path);
    }
    if (c_created && !keep_c) {
        (void)remove(c_path);
    }
    loaded_program_free(&loaded);
    arena_free(&arena);
    return exit_code;
}

static int cmd_test(const char *const *files, size_t file_count,
                    const char *filter, bool keep_c,
                    const char *exe_path_argv0) {
    size_t file_idx;
    size_t total_passed = 0u;
    size_t total_failed = 0u;

    for (file_idx = 0u; file_idx < file_count; file_idx++) {
        const char *path = files[file_idx];
        CompilerArena arena;
        DiagEngine diag;
        LoadedProgram loaded;
        SemaResult sema;
        char c_path[4096];
        char exe_path[4096];
        FILE *c_fp = NULL;
        bool c_created = false;
        bool exe_created = false;
        bool file_ok = false;
        size_t match_count = 0u;
        size_t t_idx;

        memset(&loaded, 0, sizeof(loaded));
        memset(&sema, 0, sizeof(sema));
        memset(c_path, 0, sizeof(c_path));
        memset(exe_path, 0, sizeof(exe_path));
        arena_init(&arena, 0u);
        diag_init(&diag, 0u);

        if (!nura_load_program(path, exe_path_argv0, &arena, &diag, &loaded) ||
            diag_has_errors(&diag)) {
            goto file_cleanup;
        }

        if (loaded.file_count == 0u || loaded.files == NULL || loaded.files[0] == NULL) {
            diag_fatal(&diag, "internal error: missing entry source file for '%s'", path);
            goto file_cleanup;
        }

        if (!sema_check_program_ex(loaded.program, &arena, &diag,
                                   true, loaded.files[0], &sema) ||
            diag_has_errors(&diag)) {
            goto file_cleanup;
        }

        if (sema.test_fn_count == 0u) {
            diag_fatal(&diag, "no 'test_*' functions found in '%s'", path);
            goto file_cleanup;
        }

        for (t_idx = 0u; t_idx < sema.test_fn_count; t_idx++) {
            const Decl *fn = sema.test_fns[t_idx];
            const char *name = (fn != NULL && fn->as.fn_decl.name != NULL)
                                   ? fn->as.fn_decl.name
                                   : "";
            if (filter == NULL || strstr(name, filter) != NULL) {
                match_count++;
            }
        }

        if (match_count == 0u) {
            printf("running 0 tests from %s (filtered)\n", path);
            (void)fflush(stdout);
            file_ok = true;
            goto file_cleanup;
        }

        if (!driver_make_temp_run_paths(path, c_path, sizeof(c_path),
                                        exe_path, sizeof(exe_path)) ||
            c_path[0] == '\0' || exe_path[0] == '\0') {
            diag_fatal(&diag, "could not construct temporary test paths for '%s'", path);
            goto file_cleanup;
        }

        c_fp = fopen(c_path, "wb");
        if (c_fp == NULL) {
            diag_fatal(&diag, "could not open temporary test C file '%s'", c_path);
            goto file_cleanup;
        }
        c_created = true;

        if (!codegen_emit_test_c(loaded.program, &sema, c_fp, &diag) ||
            diag_has_errors(&diag)) {
            goto file_cleanup;
        }

        if (fclose(c_fp) != 0) {
            c_fp = NULL;
            diag_fatal(&diag, "failed writing temporary test C file '%s'", c_path);
            goto file_cleanup;
        }
        c_fp = NULL;

        exe_created = true;
        if (!driver_compile_c(c_path, exe_path, keep_c, &diag) || diag_has_errors(&diag)) {
            goto file_cleanup;
        }

        printf("running %llu tests from %s\n", (unsigned long long)match_count, path);
        (void)fflush(stdout);

        for (t_idx = 0u; t_idx < sema.test_fn_count; t_idx++) {
            const Decl *fn = sema.test_fns[t_idx];
            const char *name = (fn != NULL && fn->as.fn_decl.name != NULL)
                                   ? fn->as.fn_decl.name
                                   : "";
            char idx_arg[32];
            int child_rc = 1;

            if (filter != NULL && strstr(name, filter) == NULL) {
                continue;
            }

            (void)snprintf(idx_arg, sizeof(idx_arg), "%llu", (unsigned long long)t_idx);
            (void)fflush(NULL);
            if (!driver_run_exe_with_arg(exe_path, idx_arg, &child_rc, &diag)) {
                goto file_cleanup;
            }

            if (child_rc == 0) {
                printf("[PASS] %s\n", name);
                total_passed++;
            } else {
                printf("[FAIL] %s (exit %d)\n", name, child_rc);
                total_failed++;
            }
            (void)fflush(stdout);
        }

        file_ok = true;

file_cleanup:
        if (c_fp != NULL) {
            fclose(c_fp);
        }
        if (exe_created) {
            (void)remove(exe_path);
        }
        if (c_created && !keep_c) {
            (void)remove(c_path);
        }
        loaded_program_free(&loaded);
        arena_free(&arena);
        if (!file_ok) {
            return 1;
        }
    }

    printf("test result: %llu passed, %llu failed\n",
           (unsigned long long)total_passed,
           (unsigned long long)total_failed);
    (void)fflush(stdout);
    return (total_failed == 0u) ? 0 : 1;
}

static bool parse_single_file_args(int argc, char **argv, const char *cmd,
                                   const char **out_file) {
    int i;
    const char *file_path = NULL;

    for (i = 2; i < argc; i++) {
        if (argv[i][0] == '-') {
            fprintf(stderr, "error: unknown option '%s' for '%s'\n", argv[i], cmd);
            print_usage(stderr);
            return false;
        }
        if (file_path != NULL) {
            fprintf(stderr, "error: unexpected extra argument '%s' for '%s'\n", argv[i], cmd);
            print_usage(stderr);
            return false;
        }
        file_path = argv[i];
    }

    if (file_path == NULL || file_path[0] == '\0') {
        fprintf(stderr, "error: '%s' requires exactly one <file.nura> argument\n", cmd);
        print_usage(stderr);
        return false;
    }

    *out_file = file_path;
    return true;
}

int main(int argc, char **argv) {
    const char *exe_path = (argc > 0 && argv != NULL) ? argv[0] : NULL;
    const char *cmd;

    if (argc < 2) {
        fprintf(stderr, "error: missing command\n");
        print_usage(stderr);
        return 1;
    }

    cmd = argv[1];

    if (strcmp(cmd, "--version") == 0 || strcmp(cmd, "-V") == 0) {
        if (argc != 2) {
            fprintf(stderr, "error: '%s' does not take additional arguments\n", cmd);
            print_usage(stderr);
            return 1;
        }
        printf("nurac 0.1.0-alpha\n");
        return 0;
    }

    if (strcmp(cmd, "--help") == 0 || strcmp(cmd, "-h") == 0) {
        if (argc != 2) {
            fprintf(stderr, "error: '%s' does not take additional arguments\n", cmd);
            print_usage(stderr);
            return 1;
        }
        print_usage(stdout);
        return 0;
    }

    if (strcmp(cmd, "lex") == 0) {
        const char *file_path = NULL;
        if (!parse_single_file_args(argc, argv, cmd, &file_path)) {
            return 1;
        }
        return cmd_lex(file_path);
    }

    if (strcmp(cmd, "ast") == 0) {
        const char *file_path = NULL;
        if (!parse_single_file_args(argc, argv, cmd, &file_path)) {
            return 1;
        }
        return cmd_ast(file_path);
    }

    if (strcmp(cmd, "check") == 0) {
        const char *file_path = NULL;
        if (!parse_single_file_args(argc, argv, cmd, &file_path)) {
            return 1;
        }
        return cmd_check(file_path, exe_path);
    }

    if (strcmp(cmd, "emit") == 0) {
        const char *file_path = NULL;
        const char *out_path = NULL;
        int i;

        for (i = 2; i < argc; i++) {
            if (strcmp(argv[i], "-o") == 0) {
                if (out_path != NULL) {
                    fprintf(stderr, "error: duplicate '-o' option for 'emit'\n");
                    print_usage(stderr);
                    return 1;
                }
                if (i + 1 >= argc) {
                    fprintf(stderr, "error: option '-o' requires an output file path\n");
                    print_usage(stderr);
                    return 1;
                }
                i++;
                if (argv[i][0] == '\0') {
                    fprintf(stderr, "error: option '-o' requires a non-empty output file path\n");
                    print_usage(stderr);
                    return 1;
                }
                out_path = argv[i];
            } else if (argv[i][0] == '-') {
                fprintf(stderr, "error: unknown option '%s' for 'emit'\n", argv[i]);
                print_usage(stderr);
                return 1;
            } else {
                if (file_path != NULL) {
                    fprintf(stderr, "error: unexpected extra argument '%s' for 'emit'\n", argv[i]);
                    print_usage(stderr);
                    return 1;
                }
                file_path = argv[i];
            }
        }

        if (file_path == NULL || file_path[0] == '\0') {
            fprintf(stderr, "error: 'emit' requires <file.nura>\n");
            print_usage(stderr);
            return 1;
        }

        return cmd_emit(file_path, out_path, exe_path);
    }

    if (strcmp(cmd, "build") == 0) {
        const char *file_path = NULL;
        const char *out_exe = NULL;
        bool keep_c = false;
        bool release = false;
        int i;

        for (i = 2; i < argc; i++) {
            if (strcmp(argv[i], "-o") == 0) {
                if (out_exe != NULL) {
                    fprintf(stderr, "error: duplicate '-o' option for 'build'\n");
                    print_usage(stderr);
                    return 1;
                }
                if (i + 1 >= argc) {
                    fprintf(stderr, "error: option '-o' requires an output executable path\n");
                    print_usage(stderr);
                    return 1;
                }
                i++;
                if (argv[i][0] == '\0') {
                    fprintf(stderr, "error: option '-o' requires a non-empty output executable path\n");
                    print_usage(stderr);
                    return 1;
                }
                out_exe = argv[i];
            } else if (strcmp(argv[i], "--release") == 0) {
                release = true;
            } else if (strcmp(argv[i], "--keep-c") == 0) {
                keep_c = true;
            } else if (argv[i][0] == '-') {
                fprintf(stderr, "error: unknown option '%s' for 'build'\n", argv[i]);
                print_usage(stderr);
                return 1;
            } else {
                if (file_path != NULL) {
                    fprintf(stderr, "error: unexpected extra argument '%s' for 'build'\n", argv[i]);
                    print_usage(stderr);
                    return 1;
                }
                file_path = argv[i];
            }
        }

        if (file_path == NULL || file_path[0] == '\0') {
            fprintf(stderr, "error: 'build' requires <file.nura>\n");
            print_usage(stderr);
            return 1;
        }
        if (out_exe == NULL || out_exe[0] == '\0') {
            fprintf(stderr, "error: 'build' requires '-o <out_exe>'\n");
            print_usage(stderr);
            return 1;
        }

        return cmd_build(file_path, out_exe, keep_c, release, exe_path);
    }

    if (strcmp(cmd, "run") == 0) {
        const char *file_path = NULL;
        bool keep_c = false;
        bool release = false;
        int i;

        for (i = 2; i < argc; i++) {
            if (strcmp(argv[i], "--release") == 0) {
                release = true;
            } else if (strcmp(argv[i], "--keep-c") == 0) {
                keep_c = true;
            } else if (argv[i][0] == '-') {
                fprintf(stderr, "error: unknown option '%s' for 'run'\n", argv[i]);
                print_usage(stderr);
                return 1;
            } else {
                if (file_path != NULL) {
                    fprintf(stderr, "error: unexpected extra argument '%s' for 'run'\n", argv[i]);
                    print_usage(stderr);
                    return 1;
                }
                file_path = argv[i];
            }
        }

        if (file_path == NULL || file_path[0] == '\0') {
            fprintf(stderr, "error: 'run' requires <file.nura>\n");
            print_usage(stderr);
            return 1;
        }

        return cmd_run(file_path, keep_c, release, exe_path);
    }

    if (strcmp(cmd, "fmt") == 0) {
        const char **files = NULL;
        size_t file_count = 0u;
        size_t file_cap = 0u;
        bool is_check = false;
        bool is_stdout = false;
        FmtMode mode = FMT_IN_PLACE;
        int i;
        int rc;

        for (i = 2; i < argc; i++) {
            if (strcmp(argv[i], "--check") == 0) {
                if (is_check) {
                    fprintf(stderr, "error: duplicate '--check' option for 'fmt'\n");
                    print_usage(stderr);
                    free((void *)files);
                    return 1;
                }
                if (is_stdout) {
                    fprintf(stderr, "error: cannot combine '--check' and '--stdout' for 'fmt'\n");
                    print_usage(stderr);
                    free((void *)files);
                    return 1;
                }
                is_check = true;
            } else if (strcmp(argv[i], "--stdout") == 0) {
                if (is_stdout) {
                    fprintf(stderr, "error: duplicate '--stdout' option for 'fmt'\n");
                    print_usage(stderr);
                    free((void *)files);
                    return 1;
                }
                if (is_check) {
                    fprintf(stderr, "error: cannot combine '--check' and '--stdout' for 'fmt'\n");
                    print_usage(stderr);
                    free((void *)files);
                    return 1;
                }
                is_stdout = true;
            } else if (argv[i][0] == '-') {
                fprintf(stderr, "error: unknown option '%s' for 'fmt'\n", argv[i]);
                print_usage(stderr);
                free((void *)files);
                return 1;
            } else {
                if (argv[i][0] == '\0') {
                    fprintf(stderr, "error: 'fmt' file path cannot be empty\n");
                    print_usage(stderr);
                    free((void *)files);
                    return 1;
                }
                if (file_count == file_cap) {
                    size_t new_cap = (file_cap == 0u) ? 8u : (file_cap * 2u);
                    const char **new_files;
                    if (file_cap > SIZE_MAX / 2u || new_cap > SIZE_MAX / sizeof(const char *)) {
                        fprintf(stderr, "error: out of memory collecting fmt files\n");
                        free((void *)files);
                        return 1;
                    }
                    new_files = (const char **)realloc((void *)files, new_cap * sizeof(const char *));
                    if (new_files == NULL) {
                        fprintf(stderr, "error: out of memory collecting fmt files\n");
                        free((void *)files);
                        return 1;
                    }
                    files = new_files;
                    file_cap = new_cap;
                }
                files[file_count++] = argv[i];
            }
        }

        if (file_count == 0u) {
            fprintf(stderr, "error: 'fmt' requires at least one <file.nura> argument\n");
            print_usage(stderr);
            free((void *)files);
            return 1;
        }

        if (is_stdout) {
            if (file_count != 1u) {
                fprintf(stderr, "error: 'fmt --stdout' requires exactly one <file.nura> argument\n");
                print_usage(stderr);
                free((void *)files);
                return 1;
            }
            mode = FMT_STDOUT;
        } else if (is_check) {
            mode = FMT_CHECK;
        }

        rc = fmt_run_cli(files, file_count, mode);
        free((void *)files);
        return rc;
    }

    if (strcmp(cmd, "test") == 0) {
        const char **files = NULL;
        size_t file_count = 0u;
        size_t file_cap = 0u;
        const char *filter = NULL;
        bool keep_c = false;
        int i;
        int rc;

        for (i = 2; i < argc; i++) {
            if (strcmp(argv[i], "--filter") == 0) {
                if (filter != NULL) {
                    fprintf(stderr, "error: duplicate '--filter' option for 'test'\n");
                    print_usage(stderr);
                    free((void *)files);
                    return 1;
                }
                if (i + 1 >= argc) {
                    fprintf(stderr, "error: option '--filter' requires a substring argument\n");
                    print_usage(stderr);
                    free((void *)files);
                    return 1;
                }
                filter = argv[++i];
            } else if (strcmp(argv[i], "--keep-c") == 0) {
                keep_c = true;
            } else if (argv[i][0] == '-') {
                fprintf(stderr, "error: unknown option '%s' for 'test'\n", argv[i]);
                print_usage(stderr);
                free((void *)files);
                return 1;
            } else {
                if (argv[i][0] == '\0') {
                    fprintf(stderr, "error: 'test' file path cannot be empty\n");
                    print_usage(stderr);
                    free((void *)files);
                    return 1;
                }
                if (file_count == file_cap) {
                    size_t new_cap = (file_cap == 0u) ? 8u : (file_cap * 2u);
                    const char **new_files;
                    if (file_cap > SIZE_MAX / 2u || new_cap > SIZE_MAX / sizeof(const char *)) {
                        fprintf(stderr, "error: out of memory collecting test files\n");
                        free((void *)files);
                        return 1;
                    }
                    new_files = (const char **)realloc((void *)files, new_cap * sizeof(const char *));
                    if (new_files == NULL) {
                        fprintf(stderr, "error: out of memory collecting test files\n");
                        free((void *)files);
                        return 1;
                    }
                    files = new_files;
                    file_cap = new_cap;
                }
                files[file_count++] = argv[i];
            }
        }

        if (file_count == 0u) {
            fprintf(stderr, "error: 'test' requires at least one <file.nura> argument\n");
            print_usage(stderr);
            free((void *)files);
            return 1;
        }

        rc = cmd_test(files, file_count, filter, keep_c, exe_path);
        free((void *)files);
        return rc;
    }

    fprintf(stderr, "error: unknown command or option '%s'\n", cmd);
    print_usage(stderr);
    return 1;
}
