#include "nura.h"

/* ========================================================================= */
/* Internal Helpers                                                          */
/* ========================================================================= */

static int ascii_tolower(unsigned char c) {
    return tolower(c);
}

static int ascii_strcasecmp(const char *a, const char *b) {
    size_t i = 0u;
    if (a == NULL || b == NULL) {
        if (a == b) {
            return 0;
        }
        return (a == NULL) ? -1 : 1;
    }
    while (a[i] != '\0' && b[i] != '\0') {
        int ca = ascii_tolower((unsigned char)a[i]);
        int cb = ascii_tolower((unsigned char)b[i]);
        if (ca != cb) {
            return ca - cb;
        }
        i++;
    }
    return ascii_tolower((unsigned char)a[i]) - ascii_tolower((unsigned char)b[i]);
}

static char *driver_strdup(const char *s) {
    size_t len;
    char *copy;

    if (s == NULL) {
        return NULL;
    }
    len = strlen(s);
    copy = (char *)malloc(len + 1u);
    if (copy == NULL) {
        return NULL;
    }
    if (len > 0u) {
        memcpy(copy, s, len);
    }
    copy[len] = '\0';
    return copy;
}

static char *driver_aprintf(const char *fmt, ...) {
    va_list ap;
    int needed;
    size_t buf_size;
    char *buf;
    int written;

    if (fmt == NULL) {
        return NULL;
    }

    va_start(ap, fmt);
    needed = vsnprintf(NULL, 0u, fmt, ap);
    va_end(ap);

    if (needed < 0) {
        return NULL;
    }

    buf_size = (size_t)needed + 1u;
    buf = (char *)malloc(buf_size);
    if (buf == NULL) {
        return NULL;
    }

    va_start(ap, fmt);
    written = vsnprintf(buf, buf_size, fmt, ap);
    va_end(ap);

    if (written < 0 || (size_t)written >= buf_size) {
        free(buf);
        return NULL;
    }
    return buf;
}

static bool file_exists_readable(const char *path) {
    FILE *fp;
    if (path == NULL || path[0] == '\0') {
        return false;
    }
    fp = fopen(path, "rb");
    if (fp == NULL) {
        return false;
    }
    fclose(fp);
    return true;
}

static const char *get_temp_dir(void) {
    const char *dir = NULL;
#ifdef _WIN32
    dir = getenv("TEMP");
    if (dir == NULL || dir[0] == '\0') {
        dir = getenv("TMP");
    }
    if (dir == NULL || dir[0] == '\0') {
        dir = ".";
    }
#else
    dir = getenv("TMPDIR");
    if (dir == NULL || dir[0] == '\0') {
        dir = "/tmp";
    }
#endif
    return dir;
}

static char path_sep_char(void) {
#ifdef _WIN32
    return '\\';
#else
    return '/';
#endif
}

static bool join_dir_file(const char *dir, const char *file, char *buf, size_t buf_size) {
    size_t dir_len;
    bool has_sep;
    int n;

    if (dir == NULL || dir[0] == '\0' || file == NULL || buf == NULL || buf_size == 0u) {
        return false;
    }

    dir_len = strlen(dir);
    has_sep = (dir[dir_len - 1u] == '/' || dir[dir_len - 1u] == '\\');
    if (has_sep) {
        n = snprintf(buf, buf_size, "%s%s", dir, file);
    } else {
        n = snprintf(buf, buf_size, "%s%c%s", dir, path_sep_char(), file);
    }
    return (n >= 0 && (size_t)n < buf_size);
}

static uint32_t next_unique_tag(const void *salt_ptr, const char *salt_str, unsigned long *out_seq) {
    static unsigned long seq_counter = 0u;
    uint32_t h = 2166136261u;
    const unsigned char *pbytes = (const unsigned char *)&salt_ptr;
    size_t i;

    seq_counter++;
    if (out_seq != NULL) {
        *out_seq = seq_counter;
    }

    for (i = 0u; i < sizeof(salt_ptr); i++) {
        h ^= (uint32_t)pbytes[i];
        h *= 16777619u;
    }
    if (salt_str != NULL) {
        for (i = 0u; salt_str[i] != '\0'; i++) {
            h ^= (uint32_t)(unsigned char)salt_str[i];
            h *= 16777619u;
        }
    }
    h ^= (uint32_t)seq_counter;
    h *= 16777619u;
    return h;
}

static bool make_temp_file_path(const char *prefix, const char *ext, const char *salt,
                                char *buf, size_t buf_size) {
    char filename[128];
    unsigned long seq = 0u;
    uint32_t hash = next_unique_tag((const void *)&buf, salt, &seq);
    const char *tmp_dir = get_temp_dir();
    int n;

    n = snprintf(filename, sizeof(filename), "%s_%08lx_%lu%s",
                 prefix, (unsigned long)hash, seq, (ext != NULL) ? ext : "");
    if (n < 0 || (size_t)n >= sizeof(filename)) {
        return false;
    }
    return join_dir_file(tmp_dir, filename, buf, buf_size);
}

static const char *path_basename(const char *path) {
    const char *last_slash;
    const char *last_backslash;
    const char *sep = NULL;

    if (path == NULL) {
        return "";
    }
    last_slash = strrchr(path, '/');
    last_backslash = strrchr(path, '\\');
    if (last_slash != NULL && last_backslash != NULL) {
        sep = (last_slash > last_backslash) ? last_slash : last_backslash;
    } else if (last_slash != NULL) {
        sep = last_slash;
    } else {
        sep = last_backslash;
    }
    return (sep != NULL) ? (sep + 1) : path;
}

static bool is_msvc_cl_command(const char *cc) {
    char *copy;
    size_t len;
    const char *start;
    const char *base;
    bool result = false;

    if (cc == NULL) {
        return false;
    }
    copy = driver_strdup(cc);
    if (copy == NULL) {
        return false;
    }

    start = copy;
    while (*start != '\0' && isspace((unsigned char)*start)) {
        start++;
    }
    len = strlen(start);
    while (len > 0u && isspace((unsigned char)start[len - 1u])) {
        copy[(size_t)(start - copy) + len - 1u] = '\0';
        len--;
    }
    if (len >= 2u && start[0] == '"' && start[len - 1u] == '"') {
        copy[(size_t)(start - copy) + len - 1u] = '\0';
        start++;
    }

    base = path_basename(start);
    if (ascii_strcasecmp(base, "cl") == 0 || ascii_strcasecmp(base, "cl.exe") == 0) {
        result = true;
    }
    free(copy);
    return result;
}

static int decode_system_exit_code(int rc) {
#ifdef _WIN32
    return rc;
#else
    if ((rc & 0x7f) == 0) {
        return (rc >> 8) & 0xff;
    }
    return 128 + (rc & 0x7f);
#endif
}

static void print_log_file_to_diag(const char *log_path, DiagEngine *diag) {
    FILE *fp;
    FILE *out;
    char buf[1024];
    size_t n;
    int last_ch = '\n';

    if (log_path == NULL) {
        return;
    }
    fp = fopen(log_path, "rb");
    if (fp == NULL) {
        return;
    }

    out = (diag != NULL && diag->out != NULL) ? diag->out : stderr;
    while ((n = fread(buf, 1u, sizeof(buf), fp)) > 0u) {
        fwrite(buf, 1u, n, out);
        last_ch = (int)(unsigned char)buf[n - 1u];
    }
    if (last_ch != '\n') {
        fputc('\n', out);
    }
    fclose(fp);
}

static bool probe_compiler_on_path(const char *tool, const char *probe_args) {
    char *cmd;
    int rc;

    if (tool == NULL || tool[0] == '\0') {
        return false;
    }
#ifdef _WIN32
    cmd = driver_aprintf("%s %s >nul 2>&1", tool, (probe_args != NULL) ? probe_args : "");
#else
    cmd = driver_aprintf("%s %s >/dev/null 2>&1", tool, (probe_args != NULL) ? probe_args : "");
#endif
    if (cmd == NULL) {
        return false;
    }
    rc = system(cmd);
    free(cmd);
    if (rc == -1) {
        return false;
    }
    return decode_system_exit_code(rc) == 0;
}

#ifndef _WIN32
static char *posix_shell_quote(const char *s) {
    size_t extra = 2u; /* surrounding single quotes */
    size_t i;
    char *out;
    size_t j = 0u;

    if (s == NULL) {
        return NULL;
    }
    for (i = 0u; s[i] != '\0'; i++) {
        if (s[i] == '\'') {
            extra += 4u; /* '\'' */
        } else {
            extra += 1u;
        }
    }
    out = (char *)malloc(extra + 1u);
    if (out == NULL) {
        return NULL;
    }
    out[j++] = '\'';
    for (i = 0u; s[i] != '\0'; i++) {
        if (s[i] == '\'') {
            out[j++] = '\'';
            out[j++] = '\\';
            out[j++] = '\'';
            out[j++] = '\'';
        } else {
            out[j++] = s[i];
        }
    }
    out[j++] = '\'';
    out[j] = '\0';
    return out;
}
#endif

static char *format_cc_invocation_prefix(const char *cc) {
#ifdef _WIN32
    bool has_space;
    bool has_quote;

    if (cc == NULL) {
        return NULL;
    }
    has_quote = (strchr(cc, '"') != NULL);
    has_space = (strchr(cc, ' ') != NULL || strchr(cc, '\t') != NULL);
    if (has_quote || (has_space && !file_exists_readable(cc))) {
        return driver_strdup(cc);
    }
    return driver_aprintf("\"%s\"", cc);
#else
    bool has_space;
    bool has_quote;

    if (cc == NULL) {
        return NULL;
    }
    has_quote = (strchr(cc, '\'') != NULL || strchr(cc, '"') != NULL);
    has_space = (strchr(cc, ' ') != NULL || strchr(cc, '\t') != NULL);
    if (has_quote || (has_space && !file_exists_readable(cc))) {
        return driver_strdup(cc);
    }
    return posix_shell_quote(cc);
#endif
}

#ifdef _WIN32
static bool find_vcvars64_via_vswhere(char *out_buf, size_t out_buf_size) {
    const char *pf86;
    char vswhere_path[1024];
    char tmp_out[1024];
    char *cmd;
    int rc;
    FILE *fp;
    char install_path[1024];
    size_t len;
    int n;

    if (out_buf == NULL || out_buf_size == 0u) {
        return false;
    }

    pf86 = getenv("ProgramFiles(x86)");
    if (pf86 == NULL || pf86[0] == '\0') {
        pf86 = "C:\\Program Files (x86)";
    }

    n = snprintf(vswhere_path, sizeof(vswhere_path),
                 "%s\\Microsoft Visual Studio\\Installer\\vswhere.exe", pf86);
    if (n < 0 || (size_t)n >= sizeof(vswhere_path)) {
        return false;
    }
    if (!file_exists_readable(vswhere_path)) {
        return false;
    }

    if (!make_temp_file_path("nura_vswhere", ".txt", vswhere_path, tmp_out, sizeof(tmp_out))) {
        return false;
    }

    cmd = driver_aprintf(
        "cmd.exe /d /c \"\"%s\" -latest -products * "
        "-requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 "
        "-property installationPath >\"%s\" 2>nul\"",
        vswhere_path, tmp_out);
    if (cmd == NULL) {
        return false;
    }

    rc = system(cmd);
    free(cmd);

    if (rc == -1 || decode_system_exit_code(rc) != 0) {
        (void)remove(tmp_out);
        return false;
    }

    fp = fopen(tmp_out, "rb");
    if (fp == NULL) {
        (void)remove(tmp_out);
        return false;
    }

    install_path[0] = '\0';
    if (fgets(install_path, (int)sizeof(install_path), fp) == NULL) {
        fclose(fp);
        (void)remove(tmp_out);
        return false;
    }
    fclose(fp);
    (void)remove(tmp_out);

    len = strlen(install_path);
    while (len > 0u && (install_path[len - 1u] == '\n' ||
                        install_path[len - 1u] == '\r' ||
                        install_path[len - 1u] == ' ' ||
                        install_path[len - 1u] == '\t')) {
        install_path[--len] = '\0';
    }
    if (len == 0u) {
        return false;
    }

    n = snprintf(out_buf, out_buf_size, "%s\\VC\\Auxiliary\\Build\\vcvars64.bat", install_path);
    if (n < 0 || (size_t)n >= out_buf_size) {
        return false;
    }
    return file_exists_readable(out_buf);
}
#endif

static bool run_compile_command(const char *cmd, const char *log_path,
                                const char *c_path, DiagEngine *diag) {
    int rc;
    int exit_code;

    if (cmd == NULL) {
        diag_fatal(diag, "out of memory constructing compiler command");
        return false;
    }

    rc = system(cmd);
    if (rc == -1) {
        print_log_file_to_diag(log_path, diag);
        (void)remove(log_path);
        diag_fatal(diag, "failed to invoke C compiler for '%s'", c_path);
        return false;
    }

    exit_code = decode_system_exit_code(rc);
    if (exit_code != 0) {
        diag_fatal(diag, "C compilation failed (exit code %d) for '%s'", exit_code, c_path);
        print_log_file_to_diag(log_path, diag);
        (void)remove(log_path);
        return false;
    }

    (void)remove(log_path);
    return true;
}

/* ========================================================================= */
/* Public Driver API                                                         */
/* ========================================================================= */

bool driver_compile_c_ex(const char *c_path, const char *out_exe_path,
                         bool keep_intermediates, bool release_opt,
                         DiagEngine *diag) {
    const char *env_cc;
    const char *chosen_cc = NULL;
    bool use_msvc_vcvars = false;
    bool is_msvc = false;
    char obj_path[1024];
    char log_path[1024];
#ifdef _WIN32
    char vcvars_path[1024];
#endif
    char *cmd = NULL;
    bool ok = false;

    if (c_path == NULL || c_path[0] == '\0' ||
        out_exe_path == NULL || out_exe_path[0] == '\0') {
        diag_fatal(diag, "invalid path passed to C compiler driver");
        return false;
    }

    obj_path[0] = '\0';
    log_path[0] = '\0';
    if (!make_temp_file_path("nura_obj", ".obj", out_exe_path, obj_path, sizeof(obj_path)) ||
        !make_temp_file_path("nura_cc", ".log", out_exe_path, log_path, sizeof(log_path))) {
        diag_fatal(diag, "failed to construct temporary compiler file paths");
        goto cleanup;
    }

    /* 1. Check NURA_CC, then CC */
    env_cc = getenv("NURA_CC");
    if (env_cc != NULL && env_cc[0] != '\0') {
        chosen_cc = env_cc;
    } else {
        env_cc = getenv("CC");
        if (env_cc != NULL && env_cc[0] != '\0') {
            chosen_cc = env_cc;
        }
    }

    /* 2. Probe clang, gcc, cc on PATH */
    if (chosen_cc == NULL) {
        if (probe_compiler_on_path("clang", "--version")) {
            chosen_cc = "clang";
        } else if (probe_compiler_on_path("gcc", "--version")) {
            chosen_cc = "gcc";
        } else if (probe_compiler_on_path("cc", "--version")) {
            chosen_cc = "cc";
        }
    }

#ifdef _WIN32
    /* 3. On Windows, probe cl.exe on PATH, else locate vcvars64.bat via vswhere.exe */
    if (chosen_cc == NULL) {
        if (probe_compiler_on_path("cl.exe", "")) {
            chosen_cc = "cl.exe";
        } else if (find_vcvars64_via_vswhere(vcvars_path, sizeof(vcvars_path))) {
            use_msvc_vcvars = true;
            is_msvc = true;
        }
    }
#endif

    if (chosen_cc == NULL && !use_msvc_vcvars) {
#ifdef _WIN32
        diag_fatal(diag,
                   "no C compiler found (checked NURA_CC, CC, clang, gcc, cc, cl.exe, and vswhere.exe)");
#else
        diag_fatal(diag,
                   "no C compiler found (checked NURA_CC, CC, clang, gcc, cc)");
#endif
        goto cleanup;
    }

    if (chosen_cc != NULL) {
        is_msvc = is_msvc_cl_command(chosen_cc);
    }

    if (use_msvc_vcvars) {
#ifdef _WIN32
        const char *opt_flag = release_opt ? " /O2" : "";
        cmd = driver_aprintf(
            "cmd.exe /d /c \"call \"%s\" >nul && "
            "cl.exe /nologo /TC /std:c11 /W4 /WX /D_CRT_SECURE_NO_WARNINGS%s "
            "/Fo:\"%s\" /Fe:\"%s\" \"%s\" >\"%s\" 2>&1\"",
            vcvars_path, opt_flag, obj_path, out_exe_path, c_path, log_path);
#endif
    } else if (is_msvc) {
#ifdef _WIN32
        const char *opt_flag = release_opt ? " /O2" : "";
        char *cc_prefix = format_cc_invocation_prefix(chosen_cc);
        if (cc_prefix != NULL) {
            cmd = driver_aprintf(
                "cmd.exe /d /c \"%s /nologo /TC /std:c11 /W4 /WX /D_CRT_SECURE_NO_WARNINGS%s "
                "/Fo:\"%s\" /Fe:\"%s\" \"%s\" >\"%s\" 2>&1\"",
                cc_prefix, opt_flag, obj_path, out_exe_path, c_path, log_path);
            free(cc_prefix);
        }
#else
        const char *opt_flag = release_opt ? " /O2" : "";
        char *cc_prefix = format_cc_invocation_prefix(chosen_cc);
        char *q_obj = posix_shell_quote(obj_path);
        char *q_out = posix_shell_quote(out_exe_path);
        char *q_c = posix_shell_quote(c_path);
        char *q_log = posix_shell_quote(log_path);
        if (cc_prefix != NULL && q_obj != NULL && q_out != NULL && q_c != NULL && q_log != NULL) {
            cmd = driver_aprintf(
                "%s /nologo /TC /std:c11 /W4 /WX /D_CRT_SECURE_NO_WARNINGS%s "
                "/Fo:%s /Fe:%s %s >%s 2>&1",
                cc_prefix, opt_flag, q_obj, q_out, q_c, q_log);
        }
        free(cc_prefix);
        free(q_obj);
        free(q_out);
        free(q_c);
        free(q_log);
#endif
    } else {
#ifdef _WIN32
        const char *opt_flag = release_opt ? " -O2" : "";
        char *cc_prefix = format_cc_invocation_prefix(chosen_cc);
        if (cc_prefix != NULL) {
            cmd = driver_aprintf(
                "cmd.exe /d /c \"%s -std=c99 -Wall -Wextra -Werror -pedantic%s "
                "-o \"%s\" \"%s\" >\"%s\" 2>&1\"",
                cc_prefix, opt_flag, out_exe_path, c_path, log_path);
            free(cc_prefix);
        }
#else
        const char *opt_flag = release_opt ? " -O2" : "";
        char *cc_prefix = format_cc_invocation_prefix(chosen_cc);
        char *q_out = posix_shell_quote(out_exe_path);
        char *q_c = posix_shell_quote(c_path);
        char *q_log = posix_shell_quote(log_path);
        if (cc_prefix != NULL && q_out != NULL && q_c != NULL && q_log != NULL) {
            cmd = driver_aprintf(
                "%s -std=c99 -Wall -Wextra -Werror -pedantic%s -o %s %s >%s 2>&1",
                cc_prefix, opt_flag, q_out, q_c, q_log);
        }
        free(cc_prefix);
        free(q_out);
        free(q_c);
        free(q_log);
#endif
    }

    ok = run_compile_command(cmd, log_path, c_path, diag);
    free(cmd);

cleanup:
    if (obj_path[0] != '\0') {
        (void)remove(obj_path);
    }
    if (!keep_intermediates && c_path != NULL && c_path[0] != '\0') {
        (void)remove(c_path);
    }
    return ok;
}

bool driver_compile_c(const char *c_path, const char *out_exe_path,
                      bool keep_intermediates, DiagEngine *diag) {
    return driver_compile_c_ex(c_path, out_exe_path, keep_intermediates, false, diag);
}

bool driver_run_exe(const char *exe_path, int *out_exit_code, DiagEngine *diag) {
    char *cmd = NULL;
    int rc;

    if (exe_path == NULL || exe_path[0] == '\0') {
        diag_fatal(diag, "invalid executable path passed to runner");
        return false;
    }

#ifdef _WIN32
    cmd = driver_aprintf("\"\"%s\"\"", exe_path);
#else
    if (strchr(exe_path, '/') == NULL) {
        char *with_dot = driver_aprintf("./%s", exe_path);
        if (with_dot != NULL) {
            cmd = posix_shell_quote(with_dot);
            free(with_dot);
        }
    } else {
        cmd = posix_shell_quote(exe_path);
    }
#endif

    if (cmd == NULL) {
        diag_fatal(diag, "out of memory preparing to execute '%s'", exe_path);
        return false;
    }

    rc = system(cmd);
    free(cmd);

    if (rc == -1) {
        diag_fatal(diag, "failed to execute '%s'", exe_path);
        return false;
    }

    if (out_exit_code != NULL) {
        *out_exit_code = decode_system_exit_code(rc);
    }
    return true;
}

bool driver_run_exe_with_arg(const char *exe_path, const char *arg,
                             int *out_exit_code, DiagEngine *diag) {
    char *cmd = NULL;
    int rc;

    if (exe_path == NULL || exe_path[0] == '\0') {
        diag_fatal(diag, "invalid executable path passed to runner");
        return false;
    }
    if (arg == NULL) {
        return driver_run_exe(exe_path, out_exit_code, diag);
    }

#ifdef _WIN32
    cmd = driver_aprintf("\"\"%s\" \"%s\"\"", exe_path, arg);
#else
    {
        char *q_exe = NULL;
        char *q_arg = posix_shell_quote(arg);
        if (strchr(exe_path, '/') == NULL) {
            char *with_dot = driver_aprintf("./%s", exe_path);
            if (with_dot != NULL) {
                q_exe = posix_shell_quote(with_dot);
                free(with_dot);
            }
        } else {
            q_exe = posix_shell_quote(exe_path);
        }
        if (q_exe != NULL && q_arg != NULL) {
            cmd = driver_aprintf("%s %s", q_exe, q_arg);
        }
        free(q_exe);
        free(q_arg);
    }
#endif

    if (cmd == NULL) {
        diag_fatal(diag, "out of memory preparing to execute '%s'", exe_path);
        return false;
    }

    rc = system(cmd);
    free(cmd);

    if (rc == -1) {
        diag_fatal(diag, "failed to execute '%s'", exe_path);
        return false;
    }

    if (out_exit_code != NULL) {
        *out_exit_code = decode_system_exit_code(rc);
    }
    return true;
}

void driver_make_build_c_path(const char *out_exe_path, char *buf, size_t buf_size) {
    int n;

    if (buf == NULL || buf_size == 0u) {
        return;
    }
    if (out_exe_path == NULL || out_exe_path[0] == '\0') {
        (void)snprintf(buf, buf_size, "nura_out.gen.c");
        return;
    }
    n = snprintf(buf, buf_size, "%s.gen.c", out_exe_path);
    if (n < 0 || (size_t)n >= buf_size) {
        buf[buf_size - 1u] = '\0';
    }
}

bool driver_make_temp_run_paths(const char *input_nura_path,
                                char *c_buf, size_t c_buf_size,
                                char *exe_buf, size_t exe_buf_size) {
    const char *base;
    char stem[40];
    size_t stem_len = 0u;
    size_t i;
    unsigned long seq = 0u;
    uint32_t hash;
    const char *tmp_dir;
    char c_name[128];
    char exe_name[128];
    int n;

    if (c_buf == NULL || c_buf_size == 0u || exe_buf == NULL || exe_buf_size == 0u) {
        return false;
    }

    base = (input_nura_path != NULL && input_nura_path[0] != '\0')
               ? path_basename(input_nura_path)
               : "nura";

    for (i = 0u; base[i] != '\0' && stem_len < 32u; i++) {
        unsigned char ch = (unsigned char)base[i];
        if (ch == '.') {
            break;
        }
        if (isalnum(ch) || ch == '_' || ch == '-') {
            stem[stem_len++] = (char)ch;
        } else {
            stem[stem_len++] = '_';
        }
    }
    if (stem_len == 0u) {
        memcpy(stem, "nura", 4u);
        stem_len = 4u;
    }
    stem[stem_len] = '\0';

    hash = next_unique_tag((const void *)c_buf, input_nura_path, &seq);
    tmp_dir = get_temp_dir();

    n = snprintf(c_name, sizeof(c_name), "nura_run_%s_%08lx_%lu.c",
                 stem, (unsigned long)hash, seq);
    if (n < 0 || (size_t)n >= sizeof(c_name)) {
        return false;
    }

#ifdef _WIN32
    n = snprintf(exe_name, sizeof(exe_name), "nura_run_%s_%08lx_%lu.exe",
                 stem, (unsigned long)hash, seq);
#else
    n = snprintf(exe_name, sizeof(exe_name), "nura_run_%s_%08lx_%lu",
                 stem, (unsigned long)hash, seq);
#endif
    if (n < 0 || (size_t)n >= sizeof(exe_name)) {
        return false;
    }

    if (!join_dir_file(tmp_dir, c_name, c_buf, c_buf_size)) {
        return false;
    }
    if (!join_dir_file(tmp_dir, exe_name, exe_buf, exe_buf_size)) {
        return false;
    }
    return true;
}
