/* M6/M7 宿主适配层：fs/http 注入能力 + 命令别名解析（行为对齐 TS buildFsCapability/buildHttpCapability）。
 * 只使用公共嵌入 API（ns_register_host / ns_raise_error / ns_value_*），核心不感知路径与系统调用。 */
#define _XOPEN_SOURCE 700
#include "caps.h"
#include "json.h"
#include "i18n.h"
#include "internal.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <math.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

/* ---------- 动态字符串缓冲 ---------- */

typedef struct {
    char *data;
    size_t len;
    size_t cap;
    int oom;
} sbuf;

static void sb_init(sbuf *b) {
    b->data = NULL;
    b->len = 0;
    b->cap = 0;
    b->oom = 0;
}

static int sb_reserve(sbuf *b, size_t extra) {
    size_t need;
    char *nb;
    if (b->oom) return 0;
    need = b->len + extra + 1;
    if (need <= b->cap) return 1;
    {
        size_t ncap = b->cap == 0 ? 64 : b->cap;
        while (ncap < need) ncap *= 2;
        nb = (char *)realloc(b->data, ncap);
        if (!nb) {
            b->oom = 1;
            return 0;
        }
        b->data = nb;
        b->cap = ncap;
    }
    return 1;
}

static void sb_append(sbuf *b, const char *s, size_t n) {
    if (!sb_reserve(b, n)) return;
    if (n > 0) memcpy(b->data + b->len, s, n);
    b->len += n;
    b->data[b->len] = '\0';
}

static void sb_puts(sbuf *b, const char *s) { sb_append(b, s, strlen(s)); }

static void sb_putc(sbuf *b, char c) { sb_append(b, &c, 1); }

static void sb_free(sbuf *b) {
    free(b->data);
    b->data = NULL;
    b->len = b->cap = 0;
    b->oom = 0;
}

/* 取走所有权（保证 NUL 结尾）；调用方 free */
static char *sb_detach(sbuf *b) {
    char *out;
    if (!b->data) {
        out = (char *)malloc(1);
        if (out) out[0] = '\0';
        return out;
    }
    out = b->data;
    b->data = NULL;
    b->len = b->cap = 0;
    return out;
}

/* ---------- 失败抛出（对齐 TS：宿主异常 → TypeError，消息走 js_global_call_error 模板） ---------- */

static ns_value cap_fail(ns_ctx *ctx, const char *func, const char *detail) {
    char msg[4096];
    ns_i18n_format(ns_get_lang(ctx), "js_global_call_error", msg, sizeof msg, "name", func, "error",
                   detail ? detail : "", NULL);
    ns_raise_error(ctx, NS_ERR_TYPE, msg);
    return ns_value_undefined();
}

/* ---------- 值 → JS String() ---------- */

static void value_to_js_string(sbuf *b, const ns_value *v) {
    if (!v) {
        sb_puts(b, "undefined");
        return;
    }
    switch (v->kind) {
    case NS_VAL_UNDEFINED:
        sb_puts(b, "undefined");
        break;
    case NS_VAL_INT: {
        char tmp[32];
        snprintf(tmp, sizeof tmp, "%lld", (long long)v->as.i);
        sb_puts(b, tmp);
        break;
    }
    case NS_VAL_FLOAT:
    case NS_VAL_NUMBER: {
        char tmp[64];
        ns_js_number_to_string(ns_value_number(v), tmp, sizeof tmp);
        sb_puts(b, tmp);
        break;
    }
    case NS_VAL_BOOL:
        sb_puts(b, v->as.b ? "true" : "false");
        break;
    case NS_VAL_STRING:
        if (v->as.s) sb_append(b, ns_string_data(v->as.s), ns_string_len(v->as.s));
        break;
    case NS_VAL_ARRAY: {
        size_t i, n = ns_array_length(v);
        for (i = 0; i < n; i++) {
            const ns_value *e = ns_array_get(v, i);
            if (i > 0) sb_putc(b, ',');
            if (e && e->kind != NS_VAL_UNDEFINED) value_to_js_string(b, e);
        }
        break;
    }
    }
}

/* 取第 idx 个实参的字符串（String(arg) 语义；缺参按 undefined），返回 malloc 串 */
static char *arg_str(const ns_value *args, size_t nargs, size_t idx) {
    sbuf b;
    if (idx >= nargs) return NULL; /* 调用方按 "undefined" 处理 */
    sb_init(&b);
    value_to_js_string(&b, &args[idx]);
    if (b.oom) {
        sb_free(&b);
        return NULL;
    }
    return sb_detach(&b);
}

/* 缺参返回 "undefined" 的共享常量式取值 */
static char *arg_str_or_undef(const ns_value *args, size_t nargs, size_t idx) {
    char *s = arg_str(args, nargs, idx);
    if (s) return s;
    s = (char *)malloc(10);
    if (s) memcpy(s, "undefined", 10);
    return s;
}

static int arg_is_array(const ns_value *args, size_t nargs, size_t idx) {
    return idx < nargs && args[idx].kind == NS_VAL_ARRAY;
}

static double arg_number_or(const ns_value *args, size_t nargs, size_t idx, double dflt) {
    if (idx < nargs && ns_value_is_number(&args[idx])) return ns_value_number(&args[idx]);
    return dflt;
}

/* ---------- Node 风格错误文本（对齐 fs 抛出的 message） ---------- */

static void node_err_fmt(char *buf, size_t cap, int err, const char *call, const char *p1,
                         const char *p2) {
    const char *code = "ERROR";
    const char *msg = NULL;
    char fallback[128];
    switch (err) {
    case ENOENT: code = "ENOENT"; msg = "no such file or directory"; break;
    case EACCES: code = "EACCES"; msg = "permission denied"; break;
    case EEXIST: code = "EEXIST"; msg = "file already exists"; break;
    case ENOTDIR: code = "ENOTDIR"; msg = "not a directory"; break;
    case EISDIR: code = "EISDIR"; msg = "illegal operation on a directory"; break;
    case ENOTEMPTY: code = "ENOTEMPTY"; msg = "directory not empty"; break;
    case EPERM: code = "EPERM"; msg = "operation not permitted"; break;
    case EINVAL: code = "EINVAL"; msg = "invalid argument"; break;
    case ENOSPC: code = "ENOSPC"; msg = "no space left on device"; break;
    case EROFS: code = "EROFS"; msg = "read-only file system"; break;
    case ELOOP: code = "ELOOP"; msg = "too many symbolic links encountered"; break;
    case ENAMETOOLONG: code = "ENAMETOOLONG"; msg = "name too long"; break;
    default:
        snprintf(fallback, sizeof fallback, "%s", strerror(err));
        msg = fallback;
        break;
    }
    if (p2) snprintf(buf, cap, "%s: %s, %s '%s' -> '%s'", code, msg, call, p1 ? p1 : "", p2);
    else if (p1) snprintf(buf, cap, "%s: %s, %s '%s'", code, msg, call, p1);
    else snprintf(buf, cap, "%s: %s, %s", code, msg, call);
}

/* 读整个文件（错误文本写入 errbuf 并返回 0） */
static int read_whole_file(const char *path, sbuf *out, char *errbuf, size_t errcap) {
    FILE *f = fopen(path, "rb");
    char chunk[4096];
    size_t n;
    if (!f) {
        node_err_fmt(errbuf, errcap, errno, "open", path, NULL);
        return 0;
    }
    for (;;) {
        n = fread(chunk, 1, sizeof chunk, f);
        if (n > 0) sb_append(out, chunk, n);
        if (out->oom) {
            fclose(f);
            snprintf(errbuf, errcap, "out of memory");
            return 0;
        }
        if (n < sizeof chunk) {
            if (ferror(f)) {
                int e = errno ? errno : EIO;
                if (e == EISDIR) node_err_fmt(errbuf, errcap, e, "read", NULL, NULL);
                else node_err_fmt(errbuf, errcap, e, "read", path, NULL);
                fclose(f);
                return 0;
            }
            break;
        }
    }
    fclose(f);
    if (!out->data) {
        /* 空文件：保证 detach 得到有效串 */
        sb_append(out, "", 0);
    }
    return 1;
}

/* ---------- 子进程（对齐 spawnSync：捕获输出丢弃、可设 cwd/超时） ---------- */

typedef struct {
    int spawn_err;  /* 可执行文件不存在/无法 fork */
    int has_status; /* 正常退出时 1；超时/信号为 0（对齐 Node status === null） */
    int status;
} cmd_result;

static int find_executable(const char *prog) {
    const char *path;
    if (!prog || !*prog) return 0;
    if (strchr(prog, '/')) return access(prog, X_OK) == 0;
    path = getenv("PATH");
    if (!path || !*path) path = "/usr/bin:/bin";
    {
        char *copy = (char *)malloc(strlen(path) + 1);
        char *save = NULL, *dir;
        int found = 0;
        if (!copy) return 0;
        strcpy(copy, path);
        for (dir = strtok_r(copy, ":", &save); dir; dir = strtok_r(NULL, ":", &save)) {
            char cand[PATH_MAX * 2];
            if (!*dir) continue;
            snprintf(cand, sizeof cand, "%s/%s", dir, prog);
            if (access(cand, X_OK) == 0) {
                found = 1;
                break;
            }
        }
        free(copy);
        return found;
    }
}

static void run_cmd(char *const argv[], const char *cwd, int timeout_ms, cmd_result *r) {
    pid_t pid;
    memset(r, 0, sizeof *r);
    if (!find_executable(argv[0])) {
        r->spawn_err = 1;
        return;
    }
    pid = fork();
    if (pid < 0) {
        r->spawn_err = 1;
        return;
    }
    if (pid == 0) {
        int fd = open("/dev/null", O_RDWR);
        if (fd >= 0) {
            dup2(fd, 0);
            dup2(fd, 1);
            dup2(fd, 2);
            if (fd > 2) close(fd);
        }
        if (cwd && chdir(cwd) != 0) _exit(126);
        execvp(argv[0], argv);
        _exit(127);
    }
    if (timeout_ms <= 0) {
        int st = 0;
        for (;;) {
            pid_t w = waitpid(pid, &st, 0);
            if (w == pid) break;
            if (w < 0 && errno != EINTR) {
                r->spawn_err = 1;
                return;
            }
        }
        if (WIFEXITED(st)) {
            r->has_status = 1;
            r->status = WEXITSTATUS(st);
        }
        return;
    }
    {
        struct timespec t0, now;
        clock_gettime(CLOCK_MONOTONIC, &t0);
        for (;;) {
            int st = 0;
            pid_t w = waitpid(pid, &st, WNOHANG);
            if (w == pid) {
                if (WIFEXITED(st)) {
                    r->has_status = 1;
                    r->status = WEXITSTATUS(st);
                }
                return;
            }
            if (w < 0 && errno != EINTR) {
                r->spawn_err = 1;
                return;
            }
            clock_gettime(CLOCK_MONOTONIC, &now);
            {
                long ms = (long)(now.tv_sec - t0.tv_sec) * 1000 +
                          (now.tv_nsec - t0.tv_nsec) / 1000000;
                if (ms >= timeout_ms) {
                    kill(pid, SIGKILL);
                    waitpid(pid, &st, 0);
                    return; /* has_status = 0 → 对齐 Node 超时 status null */
                }
            }
            {
                struct timespec sl;
                sl.tv_sec = 0;
                sl.tv_nsec = 5 * 1000000L;
                nanosleep(&sl, NULL);
            }
        }
    }
}

/* ---------- 路径工具（对齐 Node path.join / basename / dirname 常用语义） ---------- */

static void path_join_parts(char **parts, size_t n, char *out, size_t cap) {
    sbuf joined, res;
    int is_abs = 0, trailing = 0;
    size_t i;
    size_t start = 0;
    /* 段栈：保存归一化后的目录段 */
    struct {
        const char *p;
        size_t len;
    } stack[256];
    size_t top = 0;

    sb_init(&joined);
    for (i = 0; i < n; i++) {
        const char *p = parts[i] ? parts[i] : "";
        if (!*p) continue;
        if (!is_abs && p[0] == '/') is_abs = 1;
        if (joined.len > 0) sb_putc(&joined, '/');
        sb_puts(&joined, p);
        if (p[strlen(p) - 1] == '/') trailing = 1;
        else trailing = 0;
    }
    if (joined.oom) {
        sb_free(&joined);
        snprintf(out, cap, "%s", ".");
        return;
    }
    if (joined.len == 0) {
        sb_free(&joined);
        snprintf(out, cap, "%s", ".");
        return;
    }
    /* 逐段归一化 */
    {
        const char *s = joined.data;
        size_t len = joined.len;
        while (start <= len) {
            size_t end = start;
            while (end < len && s[end] != '/') end++;
            {
                size_t seglen = end - start;
                const char *seg = s + start;
                if (seglen == 0 || (seglen == 1 && seg[0] == '.')) {
                    /* 跳过空段与 . */
                } else if (seglen == 2 && seg[0] == '.' && seg[1] == '.') {
                    if (top > 0 && !(stack[top - 1].len == 2 && stack[top - 1].p[0] == '.' &&
                                     stack[top - 1].p[1] == '.')) {
                        top--;
                    } else if (!is_abs && top < 256) {
                        stack[top].p = seg;
                        stack[top].len = seglen;
                        top++;
                    }
                } else if (top < 256) {
                    stack[top].p = seg;
                    stack[top].len = seglen;
                    top++;
                }
            }
            if (end >= len) break;
            start = end + 1;
        }
    }
    sb_init(&res);
    if (is_abs) sb_putc(&res, '/');
    for (i = 0; i < top; i++) {
        if (i > 0) sb_putc(&res, '/');
        sb_append(&res, stack[i].p, stack[i].len);
    }
    if (res.len == 0 && !is_abs) sb_puts(&res, ".");
    if (trailing && res.len > 0 && res.data[res.len - 1] != '/') sb_putc(&res, '/');
    snprintf(out, cap, "%s", res.oom ? "." : res.data);
    sb_free(&res);
    sb_free(&joined);
}

/* Node path.dirname/basename（输入通常为目录路径） */
static void path_dir_base(const char *p, char *dir, size_t dcap, char *base, size_t bcap) {
    size_t n = p ? strlen(p) : 0;
    while (n > 1 && p[n - 1] == '/') n--;
    {
        size_t cut = n;
        while (cut > 0 && p[cut - 1] != '/') cut--;
        if (base) {
            size_t blen = n - cut;
            if (blen >= bcap) blen = bcap > 0 ? bcap - 1 : 0;
            memcpy(base, p + cut, blen);
            if (bcap > 0) base[blen] = '\0';
        }
        if (dir) {
            size_t dlen = cut;
            while (dlen > 1 && p[dlen - 1] == '/') dlen--;
            if (dlen == 0) {
                snprintf(dir, dcap, ".");
            } else if (dlen == 1 && p[0] == '/') {
                snprintf(dir, dcap, "/");
            } else {
                if (dlen >= dcap) dlen = dcap > 0 ? dcap - 1 : 0;
                memcpy(dir, p, dlen);
                if (dcap > 0) dir[dlen] = '\0';
            }
        }
    }
}

/* ---------- fs 能力成员 ---------- */

static ns_value cap_fs_readFile(ns_ctx *ctx, void *user, const ns_value *args, size_t nargs) {
    char *p = arg_str_or_undef(args, nargs, 0);
    sbuf out;
    char errbuf[PATH_MAX + 128];
    ns_value rv;
    (void)user;
    if (!p) return cap_fail(ctx, "fs.readFile", "out of memory");
    sb_init(&out);
    if (!read_whole_file(p, &out, errbuf, sizeof errbuf)) {
        sb_free(&out);
        rv = cap_fail(ctx, "fs.readFile", errbuf);
        free(p);
        return rv;
    }
    rv = ns_value_string_n(ctx, out.data ? out.data : "", out.len);
    sb_free(&out);
    free(p);
    return rv;
}

static ns_value cap_fs_writeFile(ns_ctx *ctx, void *user, const ns_value *args, size_t nargs) {
    char *p = arg_str_or_undef(args, nargs, 0);
    char *c = arg_str_or_undef(args, nargs, 1);
    FILE *f;
    char errbuf[PATH_MAX + 128];
    ns_value rv;
    (void)user;
    if (!p || !c) {
        free(p);
        free(c);
        return cap_fail(ctx, "fs.writeFile", "out of memory");
    }
    f = fopen(p, "wb");
    if (!f) {
        node_err_fmt(errbuf, sizeof errbuf, errno, "open", p, NULL);
        free(p);
        free(c);
        return cap_fail(ctx, "fs.writeFile", errbuf);
    }
    {
        size_t clen = strlen(c);
        if (clen > 0 && fwrite(c, 1, clen, f) != clen) {
            int e = errno ? errno : EIO;
            fclose(f);
            node_err_fmt(errbuf, sizeof errbuf, e, "write", p, NULL);
            free(p);
            free(c);
            return cap_fail(ctx, "fs.writeFile", errbuf);
        }
    }
    if (fclose(f) != 0) {
        node_err_fmt(errbuf, sizeof errbuf, errno, "close", p, NULL);
        free(p);
        free(c);
        return cap_fail(ctx, "fs.writeFile", errbuf);
    }
    free(p);
    free(c);
    rv = ns_value_bool(1);
    return rv;
}

static ns_value cap_fs_exists(ns_ctx *ctx, void *user, const ns_value *args, size_t nargs) {
    char *p = arg_str_or_undef(args, nargs, 0);
    struct stat st;
    int ok;
    (void)ctx;
    (void)user;
    if (!p) return ns_value_bool(0);
    ok = stat(p, &st) == 0;
    free(p);
    return ns_value_bool(ok);
}

static ns_value cap_fs_isDir(ns_ctx *ctx, void *user, const ns_value *args, size_t nargs) {
    char *p = arg_str_or_undef(args, nargs, 0);
    struct stat st;
    int ok = 0;
    (void)ctx;
    (void)user;
    if (!p) return ns_value_bool(0);
    if (stat(p, &st) == 0 && S_ISDIR(st.st_mode)) ok = 1;
    free(p);
    return ns_value_bool(ok);
}

static int cap_str_ptr_cmp(const void *a, const void *b) {
    return strcmp(*(const char *const *)a, *(const char *const *)b);
}

static ns_value cap_fs_listDir(ns_ctx *ctx, void *user, const ns_value *args, size_t nargs) {
    char *p = arg_str_or_undef(args, nargs, 0);
    DIR *d;
    struct dirent *de;
    char **names = NULL;
    ns_value *elems = NULL;
    size_t n = 0, cap = 0, i;
    ns_value rv;
    char errbuf[PATH_MAX + 128];
    (void)user;
    if (!p) return cap_fail(ctx, "fs.listDir", "out of memory");
    d = opendir(p);
    if (!d) {
        node_err_fmt(errbuf, sizeof errbuf, errno, "scandir", p, NULL);
        free(p);
        return cap_fail(ctx, "fs.listDir", errbuf);
    }
    while ((de = readdir(d)) != NULL) {
        if (strcmp(de->d_name, ".") == 0 || strcmp(de->d_name, "..") == 0) continue;
        if (n >= cap) {
            size_t ncap = cap == 0 ? 8 : cap * 2;
            char **nn = (char **)realloc(names, ncap * sizeof(char *));
            if (!nn) break;
            names = nn;
            cap = ncap;
        }
        names[n] = (char *)malloc(strlen(de->d_name) + 1);
        if (!names[n]) break;
        strcpy(names[n], de->d_name);
        n++;
    }
    closedir(d);
    free(p);
    /* Node fs.readdirSync 经 libuv scandir 按字母序返回（本机实测）；qsort 复刻该顺序 */
    if (n > 1) qsort(names, n, sizeof(char *), cap_str_ptr_cmp);
    elems = (ns_value *)malloc(sizeof(ns_value) * (n > 0 ? n : 1));
    if (!elems) {
        for (i = 0; i < n; i++) free(names[i]);
        free(names);
        return cap_fail(ctx, "fs.listDir", "out of memory");
    }
    for (i = 0; i < n; i++) {
        elems[i] = ns_value_string(ctx, names[i]);
        free(names[i]);
    }
    free(names);
    rv = ns_value_array(ctx, elems, n);
    for (i = 0; i < n; i++) ns_release(&elems[i]);
    free(elems);
    return rv;
}

static int mkdir_recursive(const char *path, int *err_out) {
    char tmp[PATH_MAX * 2];
    size_t len = strlen(path), i;
    if (len == 0) {
        *err_out = ENOENT;
        return 0;
    }
    if (len >= sizeof tmp) {
        *err_out = ENAMETOOLONG;
        return 0;
    }
    memcpy(tmp, path, len + 1);
    while (len > 1 && tmp[len - 1] == '/') tmp[--len] = '\0';
    for (i = 1; i <= len; i++) {
        if (tmp[i] == '/' || tmp[i] == '\0') {
            char saved = tmp[i];
            struct stat st;
            tmp[i] = '\0';
            if (tmp[0] != '\0' && !(i == 1 && tmp[0] == '/')) {
                if (mkdir(tmp, 0777) != 0) {
                    if (errno != EEXIST) {
                        *err_out = errno;
                        tmp[i] = saved;
                        return 0;
                    }
                    if (stat(tmp, &st) != 0 || !S_ISDIR(st.st_mode)) {
                        *err_out = EEXIST;
                        tmp[i] = saved;
                        return 0;
                    }
                }
            }
            tmp[i] = saved;
        }
    }
    {
        struct stat st;
        if (stat(path, &st) != 0 || !S_ISDIR(st.st_mode)) {
            *err_out = stat(path, &st) != 0 ? errno : EEXIST;
            return 0;
        }
    }
    return 1;
}

static ns_value cap_fs_mkdir(ns_ctx *ctx, void *user, const ns_value *args, size_t nargs) {
    char *p = arg_str_or_undef(args, nargs, 0);
    int err = 0;
    char errbuf[PATH_MAX + 128];
    (void)user;
    if (!p) return cap_fail(ctx, "fs.mkdir", "out of memory");
    if (!mkdir_recursive(p, &err)) {
        node_err_fmt(errbuf, sizeof errbuf, err, "mkdir", p, NULL);
        free(p);
        return cap_fail(ctx, "fs.mkdir", errbuf);
    }
    free(p);
    return ns_value_bool(1);
}

static int rm_recursive(const char *path, int *err_out) {
    struct stat st;
    if (lstat(path, &st) != 0) {
        if (errno == ENOENT) return 1;
        *err_out = errno;
        return 0;
    }
    if (S_ISDIR(st.st_mode)) {
        DIR *d = opendir(path);
        struct dirent *de;
        if (!d) {
            *err_out = errno;
            return 0;
        }
        while ((de = readdir(d)) != NULL) {
            char child[PATH_MAX * 2];
            if (strcmp(de->d_name, ".") == 0 || strcmp(de->d_name, "..") == 0) continue;
            snprintf(child, sizeof child, "%s/%s", path, de->d_name);
            if (!rm_recursive(child, err_out)) {
                closedir(d);
                return 0;
            }
        }
        closedir(d);
        if (rmdir(path) != 0) {
            *err_out = errno;
            return 0;
        }
        return 1;
    }
    if (unlink(path) != 0) {
        *err_out = errno;
        return 0;
    }
    return 1;
}

static ns_value cap_fs_remove(ns_ctx *ctx, void *user, const ns_value *args, size_t nargs) {
    char *p = arg_str_or_undef(args, nargs, 0);
    int err = 0;
    char errbuf[PATH_MAX + 128];
    (void)user;
    if (!p) return cap_fail(ctx, "fs.remove", "out of memory");
    if (!rm_recursive(p, &err)) {
        node_err_fmt(errbuf, sizeof errbuf, err, "rm", p, NULL);
        free(p);
        return cap_fail(ctx, "fs.remove", errbuf);
    }
    free(p);
    return ns_value_bool(1);
}

static ns_value cap_fs_rename(ns_ctx *ctx, void *user, const ns_value *args, size_t nargs) {
    char *from = arg_str_or_undef(args, nargs, 0);
    char *to = arg_str_or_undef(args, nargs, 1);
    char errbuf[PATH_MAX * 2 + 128];
    ns_value rv;
    (void)user;
    if (!from || !to) {
        free(from);
        free(to);
        return cap_fail(ctx, "fs.rename", "out of memory");
    }
    if (rename(from, to) != 0) {
        node_err_fmt(errbuf, sizeof errbuf, errno, "rename", from, to);
        rv = cap_fail(ctx, "fs.rename", errbuf);
        free(from);
        free(to);
        return rv;
    }
    free(from);
    free(to);
    return ns_value_bool(1);
}

static ns_value cap_fs_copyFile(ns_ctx *ctx, void *user, const ns_value *args, size_t nargs) {
    char *from = arg_str_or_undef(args, nargs, 0);
    char *to = arg_str_or_undef(args, nargs, 1);
    char errbuf[PATH_MAX * 2 + 128];
    int in = -1, out = -1;
    char buf[8192];
    ssize_t n;
    (void)user;
    if (!from || !to) {
        free(from);
        free(to);
        return cap_fail(ctx, "fs.copyFile", "out of memory");
    }
    in = open(from, O_RDONLY);
    if (in < 0) {
        node_err_fmt(errbuf, sizeof errbuf, errno, "copyfile", from, to);
        goto fail;
    }
    out = open(to, O_WRONLY | O_CREAT | O_TRUNC, 0666);
    if (out < 0) {
        node_err_fmt(errbuf, sizeof errbuf, errno, "copyfile", from, to);
        goto fail;
    }
    for (;;) {
        n = read(in, buf, sizeof buf);
        if (n < 0) {
            if (errno == EINTR) continue;
            node_err_fmt(errbuf, sizeof errbuf, errno, "copyfile", from, to);
            goto fail;
        }
        if (n == 0) break;
        {
            ssize_t off = 0;
            while (off < n) {
                ssize_t w = write(out, buf + off, (size_t)(n - off));
                if (w < 0) {
                    if (errno == EINTR) continue;
                    node_err_fmt(errbuf, sizeof errbuf, errno, "copyfile", from, to);
                    goto fail;
                }
                off += w;
            }
        }
    }
    close(in);
    close(out);
    free(from);
    free(to);
    return ns_value_bool(1);
fail:
    if (in >= 0) close(in);
    if (out >= 0) close(out);
    free(from);
    free(to);
    {
        ns_value rv = cap_fail(ctx, "fs.copyFile", errbuf);
        return rv;
    }
}

static ns_value cap_fs_cwd(ns_ctx *ctx, void *user, const ns_value *args, size_t nargs) {
    char buf[PATH_MAX];
    char errbuf[PATH_MAX + 128];
    ns_value rv;
    (void)user;
    (void)args;
    (void)nargs;
    if (!getcwd(buf, sizeof buf)) {
        node_err_fmt(errbuf, sizeof errbuf, errno, "cwd", NULL, NULL);
        return cap_fail(ctx, "fs.cwd", errbuf);
    }
    rv = ns_value_string(ctx, buf);
    return rv;
}

static ns_value cap_fs_join(ns_ctx *ctx, void *user, const ns_value *args, size_t nargs) {
    char **parts;
    char out[PATH_MAX * 2];
    size_t i;
    ns_value rv;
    (void)user;
    parts = (char **)malloc(sizeof(char *) * (nargs > 0 ? nargs : 1));
    if (!parts) return cap_fail(ctx, "fs.join", "out of memory");
    for (i = 0; i < nargs; i++) parts[i] = arg_str_or_undef(args, nargs, i);
    path_join_parts(parts, nargs, out, sizeof out);
    for (i = 0; i < nargs; i++) free(parts[i]);
    free(parts);
    rv = ns_value_string(ctx, out);
    return rv;
}

static ns_value cap_fs_unzip(ns_ctx *ctx, void *user, const ns_value *args, size_t nargs) {
    char *zip = arg_str_or_undef(args, nargs, 0);
    char *dest = arg_str_or_undef(args, nargs, 1);
    char *argv[7];
    cmd_result r;
    char detail[PATH_MAX * 2 + 128];
    ns_value rv;
    (void)user;
    if (!zip || !dest) {
        free(zip);
        free(dest);
        return cap_fail(ctx, "fs.unzip", "out of memory");
    }
    argv[0] = "unzip";
    argv[1] = "-q";
    argv[2] = "-o";
    argv[3] = zip;
    argv[4] = "-d";
    argv[5] = dest;
    argv[6] = NULL;
    run_cmd(argv, NULL, 0, &r);
    if (r.spawn_err || !r.has_status || r.status != 0) {
        if (r.has_status)
            snprintf(detail, sizeof detail, "解压失败: %s (unzip 退出码 %d)", zip, r.status);
        else snprintf(detail, sizeof detail, "解压失败: %s (unzip 未安装?)", zip);
        rv = cap_fail(ctx, "fs.unzip", detail);
        free(zip);
        free(dest);
        return rv;
    }
    free(zip);
    free(dest);
    return ns_value_bool(1);
}

static ns_value cap_fs_zip(ns_ctx *ctx, void *user, const ns_value *args, size_t nargs) {
    char *pack = arg_str_or_undef(args, nargs, 0);
    char *zip = arg_str_or_undef(args, nargs, 1);
    char dir[PATH_MAX], base[PATH_MAX], detail[PATH_MAX * 2 + 128];
    char *argv[6];
    cmd_result r;
    ns_value rv;
    (void)user;
    if (!pack || !zip) {
        free(pack);
        free(zip);
        return cap_fail(ctx, "fs.zip", "out of memory");
    }
    path_dir_base(pack, dir, sizeof dir, base, sizeof base);
    argv[0] = "zip";
    argv[1] = "-q";
    argv[2] = "-r";
    argv[3] = zip;
    argv[4] = base;
    argv[5] = NULL;
    run_cmd(argv, dir, 0, &r);
    if (r.spawn_err || !r.has_status || r.status != 0) {
        if (r.has_status) snprintf(detail, sizeof detail, "打包失败: %s (zip 退出码 %d)", zip, r.status);
        else snprintf(detail, sizeof detail, "打包失败: %s (zip 未安装?)", zip);
        rv = cap_fail(ctx, "fs.zip", detail);
        free(pack);
        free(zip);
        return rv;
    }
    free(pack);
    free(zip);
    return ns_value_bool(1);
}

/* ---------- JSON 注入辅助（对齐 TS 能力侧 JSON.parse/JSON.stringify 行为） ---------- */

static void json_val_js_string(sbuf *b, const jx_val *v) {
    if (!v) {
        sb_puts(b, "undefined");
        return;
    }
    switch (jx_kind_of(v)) {
    case JX_NULL:
        sb_puts(b, "null");
        break;
    case JX_BOOL:
        sb_puts(b, jx_bool(v) ? "true" : "false");
        break;
    case JX_NUM: {
        char tmp[64];
        ns_js_number_to_string(jx_num(v), tmp, sizeof tmp);
        sb_puts(b, tmp);
        break;
    }
    case JX_STR:
        sb_puts(b, jx_str(v) ? jx_str(v) : "");
        break;
    case JX_ARR: {
        size_t i, n = jx_arr_len(v);
        for (i = 0; i < n; i++) {
            const jx_val *e = jx_arr_get(v, i);
            if (i > 0) sb_putc(b, ',');
            if (e && jx_kind_of(e) != JX_NULL) json_val_js_string(b, e);
        }
        break;
    }
    case JX_OBJ:
        sb_puts(b, "[object Object]");
        break;
    }
}

/* 读文件 + JSON.parse；失败时已 cap_fail 并返回 NULL */
static jx_val *json_load(ns_ctx *ctx, const char *func, const char *path) {
    sbuf raw;
    char errbuf[PATH_MAX * 2 + 128];
    jx_val *root;
    sb_init(&raw);
    if (!read_whole_file(path, &raw, errbuf, sizeof errbuf)) {
        sb_free(&raw);
        cap_fail(ctx, func, errbuf);
        return NULL;
    }
    root = jx_parse(raw.data ? raw.data : "", raw.len, errbuf, sizeof errbuf);
    sb_free(&raw);
    if (!root) {
        cap_fail(ctx, func, errbuf);
        return NULL;
    }
    return root;
}

static char *json_to_cstr(const jx_val *v) {
    sbuf b;
    sb_init(&b);
    json_val_js_string(&b, v);
    if (b.oom) {
        sb_free(&b);
        return NULL;
    }
    return sb_detach(&b);
}

static ns_value cap_fs_readJsonField(ns_ctx *ctx, void *user, const ns_value *args, size_t nargs) {
    char *p = arg_str_or_undef(args, nargs, 0);
    char *key = arg_str_or_undef(args, nargs, 1);
    jx_val *root;
    const jx_val *v;
    char detail[PATH_MAX * 2 + 256];
    ns_value rv;
    (void)user;
    if (!p || !key) {
        free(p);
        free(key);
        return cap_fail(ctx, "fs.readJsonField", "out of memory");
    }
    root = json_load(ctx, "fs.readJsonField", p);
    if (!root) {
        free(p);
        free(key);
        return ns_value_undefined();
    }
    v = jx_obj_get(root, key);
    if (!v || jx_kind_of(v) == JX_NULL) {
        snprintf(detail, sizeof detail, "JSON 缺少字段: %s -> %s", p, key);
        jx_free(root);
        free(p);
        free(key);
        return cap_fail(ctx, "fs.readJsonField", detail);
    }
    {
        char *s = json_to_cstr(v);
        if (!s) {
            jx_free(root);
            free(p);
            free(key);
            return cap_fail(ctx, "fs.readJsonField", "out of memory");
        }
        rv = ns_value_string(ctx, s);
        free(s);
    }
    jx_free(root);
    free(p);
    free(key);
    return rv;
}

static ns_value json_string_array_result(ns_ctx *ctx, const jx_val *const *items, size_t n,
                                         char **owned) {
    ns_value *elems = (ns_value *)malloc(sizeof(ns_value) * (n > 0 ? n : 1));
    ns_value rv;
    size_t i;
    if (!elems) {
        for (i = 0; i < n; i++) free(owned[i]);
        free(owned);
        return cap_fail(ctx, "fs.readJsonArray", "out of memory");
    }
    memset(elems, 0, sizeof(ns_value) * (n > 0 ? n : 1));
    for (i = 0; i < n; i++) {
        (void)items;
        elems[i] = ns_value_string(ctx, owned[i] ? owned[i] : "");
    }
    rv = ns_value_array(ctx, elems, n);
    for (i = 0; i < n; i++) {
        ns_release(&elems[i]);
        free(owned[i]);
    }
    free(owned);
    free(elems);
    return rv;
}

static ns_value cap_fs_readJsonArray(ns_ctx *ctx, void *user, const ns_value *args, size_t nargs) {
    char *p = arg_str_or_undef(args, nargs, 0);
    char *key = arg_str_or_undef(args, nargs, 1);
    jx_val *root;
    const jx_val *v;
    char detail[PATH_MAX * 2 + 256];
    char **owned = NULL;
    size_t i, n;
    ns_value rv;
    (void)user;
    if (!p || !key) {
        free(p);
        free(key);
        return cap_fail(ctx, "fs.readJsonArray", "out of memory");
    }
    root = json_load(ctx, "fs.readJsonArray", p);
    if (!root) {
        free(p);
        free(key);
        return ns_value_undefined();
    }
    v = jx_obj_get(root, key);
    if (!v || jx_kind_of(v) != JX_ARR) {
        snprintf(detail, sizeof detail, "JSON 字段非数组: %s -> %s", p, key);
        jx_free(root);
        free(p);
        free(key);
        return cap_fail(ctx, "fs.readJsonArray", detail);
    }
    n = jx_arr_len(v);
    owned = (char **)malloc(sizeof(char *) * (n > 0 ? n : 1));
    if (!owned) {
        jx_free(root);
        free(p);
        free(key);
        return cap_fail(ctx, "fs.readJsonArray", "out of memory");
    }
    for (i = 0; i < n; i++) owned[i] = json_to_cstr(jx_arr_get(v, i));
    jx_free(root);
    free(p);
    free(key);
    rv = json_string_array_result(ctx, NULL, n, owned);
    return rv;
}

static ns_value cap_fs_readJsonTable(ns_ctx *ctx, void *user, const ns_value *args, size_t nargs) {
    char *p = arg_str_or_undef(args, nargs, 0);
    char *akey = arg_str_or_undef(args, nargs, 1);
    char *field = arg_str_or_undef(args, nargs, 2);
    jx_val *root;
    const jx_val *v;
    char detail[PATH_MAX * 2 + 256];
    char **owned = NULL;
    size_t i, n;
    ns_value rv;
    (void)user;
    if (!p || !akey || !field) {
        free(p);
        free(akey);
        free(field);
        return cap_fail(ctx, "fs.readJsonTable", "out of memory");
    }
    root = json_load(ctx, "fs.readJsonTable", p);
    if (!root) {
        free(p);
        free(akey);
        free(field);
        return ns_value_undefined();
    }
    v = jx_obj_get(root, akey);
    if (!v || jx_kind_of(v) != JX_ARR) {
        snprintf(detail, sizeof detail, "JSON 字段非数组: %s -> %s", p, akey);
        jx_free(root);
        free(p);
        free(akey);
        free(field);
        return cap_fail(ctx, "fs.readJsonTable", detail);
    }
    n = jx_arr_len(v);
    owned = (char **)malloc(sizeof(char *) * (n > 0 ? n : 1));
    if (!owned) {
        jx_free(root);
        free(p);
        free(akey);
        free(field);
        return cap_fail(ctx, "fs.readJsonTable", "out of memory");
    }
    for (i = 0; i < n; i++) {
        const jx_val *row = jx_arr_get(v, i);
        if (!row || jx_kind_of(row) == JX_NULL) {
            owned[i] = (char *)malloc(1);
            if (owned[i]) owned[i][0] = '\0';
        } else if (jx_kind_of(row) == JX_OBJ) {
            const jx_val *fv = jx_obj_get(row, field);
            /* 缺字段 → JS undefined → "undefined" */
            if (!fv) {
                owned[i] = (char *)malloc(10);
                if (owned[i]) memcpy(owned[i], "undefined", 10);
            } else {
                owned[i] = json_to_cstr(fv);
            }
        } else {
            owned[i] = (char *)malloc(10);
            if (owned[i]) memcpy(owned[i], "undefined", 10);
        }
    }
    jx_free(root);
    free(p);
    free(akey);
    free(field);
    rv = json_string_array_result(ctx, NULL, n, owned);
    return rv;
}

/* ---------- JSON.stringify(obj, null, 2) 写出 ---------- */

static void sb_json_str(sbuf *b, const char *s) {
    const unsigned char *p = (const unsigned char *)(s ? s : "");
    sb_putc(b, '"');
    for (; *p; p++) {
        unsigned char c = *p;
        switch (c) {
        case '"': sb_puts(b, "\\\""); break;
        case '\\': sb_puts(b, "\\\\"); break;
        case '\b': sb_puts(b, "\\b"); break;
        case '\f': sb_puts(b, "\\f"); break;
        case '\n': sb_puts(b, "\\n"); break;
        case '\r': sb_puts(b, "\\r"); break;
        case '\t': sb_puts(b, "\\t"); break;
        default:
            if (c < 0x20) {
                char tmp[8];
                snprintf(tmp, sizeof tmp, "\\u%04x", (unsigned)c);
                sb_puts(b, tmp);
            } else {
                sb_putc(b, (char)c);
            }
            break;
        }
    }
    sb_putc(b, '"');
}

/* 从 NS 数组实参取前 n 个元素的字符串表示（超界按 JS undefined → "undefined"） */
static int collect_array_strings(const ns_value *arr, size_t count, char ***out) {
    char **list = (char **)malloc(sizeof(char *) * (count > 0 ? count : 1));
    size_t i;
    if (!list) return 0;
    for (i = 0; i < count; i++) {
        const ns_value *e = ns_array_get(arr, i);
        if (!e) {
            const ns_value u = ns_value_undefined();
            e = &u;
        }
        {
            sbuf b;
            sb_init(&b);
            value_to_js_string(&b, e);
            list[i] = b.oom ? NULL : sb_detach(&b);
            if (b.oom) sb_free(&b);
            if (!list[i]) {
                size_t k;
                for (k = 0; k < i; k++) free(list[k]);
                free(list);
                return 0;
            }
        }
    }
    *out = list;
    return 1;
}

static ns_value write_text_file(ns_ctx *ctx, const char *func, const char *path, const char *text) {
    char errbuf[PATH_MAX + 128];
    FILE *f = fopen(path, "wb");
    if (!f) {
        node_err_fmt(errbuf, sizeof errbuf, errno, "open", path, NULL);
        return cap_fail(ctx, func, errbuf);
    }
    if (*text && fwrite(text, 1, strlen(text), f) != strlen(text)) {
        int e = errno ? errno : EIO;
        fclose(f);
        node_err_fmt(errbuf, sizeof errbuf, e, "write", path, NULL);
        return cap_fail(ctx, func, errbuf);
    }
    if (fclose(f) != 0) {
        node_err_fmt(errbuf, sizeof errbuf, errno, "close", path, NULL);
        return cap_fail(ctx, func, errbuf);
    }
    return ns_value_bool(1);
}

static ns_value cap_fs_writeManifest(ns_ctx *ctx, void *user, const ns_value *args, size_t nargs) {
    char *p = arg_str_or_undef(args, nargs, 0);
    char *pkg = arg_str_or_undef(args, nargs, 1);
    char *ver = arg_str_or_undef(args, nargs, 2);
    char *nsv = arg_str_or_undef(args, nargs, 3);
    char *src = arg_str_or_undef(args, nargs, 4);
    char *dsc = arg_str_or_undef(args, nargs, 5);
    ns_value rv;
    int have_mods, have_cmds;
    double nmods_d, ncmds_d;
    size_t nmods, ncmds, ncmds_emit;
    char **mods = NULL, **cmds = NULL;
    size_t i;
    sbuf b;
    (void)user;
    if (!p || !pkg || !ver || !nsv || !src || !dsc) {
        free(p); free(pkg); free(ver); free(nsv); free(src); free(dsc);
        return cap_fail(ctx, "fs.writeManifest", "out of memory");
    }
    have_mods = arg_is_array(args, nargs, 6);
    have_cmds = arg_is_array(args, nargs, 8);
    if (!have_mods || !have_cmds) {
        cap_fail(ctx, "fs.writeManifest", !have_mods ? "mods.slice is not a function" : "cmds.slice is not a function");
        free(p); free(pkg); free(ver); free(nsv); free(src); free(dsc);
        return ns_value_undefined();
    }
    nmods_d = floor(arg_number_or(args, nargs, 7, 0.0));
    ncmds_d = floor(arg_number_or(args, nargs, 9, 0.0));
    nmods = nmods_d <= 0 ? 0 : (size_t)nmods_d;
    if (nmods > ns_array_length(&args[6])) nmods = ns_array_length(&args[6]);
    ncmds = ncmds_d <= 0 ? 0 : (size_t)ncmds_d;
    {
        size_t alen = ns_array_length(&args[8]);
        ncmds_emit = ncmds > alen ? alen : ncmds;
    }
    if (!collect_array_strings(&args[6], nmods, &mods) ||
        !collect_array_strings(&args[8], ncmds_emit, &cmds)) {
        free(p); free(pkg); free(ver); free(nsv); free(src); free(dsc);
        if (mods) {
            for (i = 0; i < nmods; i++) free(mods[i]);
            free(mods);
        }
        if (cmds) {
            for (i = 0; i < ncmds_emit; i++) free(cmds[i]);
            free(cmds);
        }
        return cap_fail(ctx, "fs.writeManifest", "out of memory");
    }
    sb_init(&b);
    sb_puts(&b, "{\n  \"package\": ");
    sb_json_str(&b, pkg);
    sb_puts(&b, ",\n  \"version\": ");
    sb_json_str(&b, ver);
    sb_puts(&b, ",\n  \"ns\": ");
    sb_json_str(&b, nsv);
    sb_puts(&b, ",\n  \"source\": ");
    sb_json_str(&b, src);
    if (dsc[0] != '\0') {
        sb_puts(&b, ",\n  \"description\": ");
        sb_json_str(&b, dsc);
    }
    sb_puts(&b, ",\n  \"modules\": ");
    if (nmods == 0) {
        sb_puts(&b, "[]");
    } else {
        sb_puts(&b, "[\n");
        for (i = 0; i < nmods; i++) {
            sb_puts(&b, "    ");
            sb_json_str(&b, mods[i]);
            sb_puts(&b, i + 1 < nmods ? ",\n" : "\n");
        }
        sb_puts(&b, "  ]");
    }
    if (ncmds_d > 0) {
        sb_puts(&b, ",\n  \"command\": ");
        if (ncmds_emit == 0) {
            sb_puts(&b, "[]");
        } else {
            sb_puts(&b, "[\n");
            for (i = 0; i < ncmds_emit; i++) {
                sb_puts(&b, "    ");
                sb_json_str(&b, cmds[i]);
                sb_puts(&b, i + 1 < ncmds_emit ? ",\n" : "\n");
            }
            sb_puts(&b, "  ]");
        }
    }
    sb_puts(&b, "\n}\n");
    if (b.oom) {
        sb_free(&b);
        cap_fail(ctx, "fs.writeManifest", "out of memory");
        rv = ns_value_undefined();
    } else {
        rv = write_text_file(ctx, "fs.writeManifest", p, b.data);
        sb_free(&b);
    }
    for (i = 0; i < nmods; i++) free(mods[i]);
    free(mods);
    for (i = 0; i < ncmds_emit; i++) free(cmds[i]);
    free(cmds);
    free(p); free(pkg); free(ver); free(nsv); free(src); free(dsc);
    return rv;
}

typedef struct {
    char *pkg;
    char *ver;
    char *ns;
    char *zip;
} catalog_row;

static int catalog_cmp(const char *a, const char *b) {
    const unsigned char *pa = (const unsigned char *)a;
    const unsigned char *pb = (const unsigned char *)b;
    while (*pa && *pb && *pa == *pb) {
        pa++;
        pb++;
    }
    if (*pa == *pb) return 0;
    return *pa < *pb ? -1 : 1;
}

static ns_value cap_fs_writeCatalog(ns_ctx *ctx, void *user, const ns_value *args, size_t nargs) {
    char *p = arg_str_or_undef(args, nargs, 0);
    double cnt_d = floor(arg_number_or(args, nargs, 5, 0.0));
    size_t cnt, i, j;
    catalog_row *rows = NULL;
    char **cols[4] = {NULL, NULL, NULL, NULL};
    ns_value rv;
    sbuf b;
    (void)user;
    if (!p) return cap_fail(ctx, "fs.writeCatalog", "out of memory");
    if (!arg_is_array(args, nargs, 1) || !arg_is_array(args, nargs, 2) ||
        !arg_is_array(args, nargs, 3) || !arg_is_array(args, nargs, 4)) {
        free(p);
        return cap_fail(ctx, "fs.writeCatalog", "pkgs.slice is not a function");
    }
    cnt = cnt_d <= 0 ? 0 : (size_t)cnt_d;
    for (j = 0; j < 4; j++) {
        if (!collect_array_strings(&args[1 + j], cnt, &cols[j])) goto oom;
    }
    rows = (catalog_row *)malloc(sizeof(catalog_row) * (cnt > 0 ? cnt : 1));
    if (!rows) goto oom;
    for (i = 0; i < cnt; i++) {
        rows[i].pkg = cols[0][i];
        rows[i].ver = cols[1][i];
        rows[i].ns = cols[2][i];
        rows[i].zip = cols[3][i];
    }
    /* 稳定插入排序（按 package 字典序，对齐 JS arr.sort） */
    for (i = 1; i < cnt; i++) {
        catalog_row key = rows[i];
        j = i;
        while (j > 0 && catalog_cmp(rows[j - 1].pkg, key.pkg) > 0) {
            rows[j] = rows[j - 1];
            j--;
        }
        rows[j] = key;
    }
    sb_init(&b);
    sb_puts(&b, "{\n  \"packages\": ");
    if (cnt == 0) {
        sb_puts(&b, "[]");
    } else {
        sb_puts(&b, "[\n");
        for (i = 0; i < cnt; i++) {
            sb_puts(&b, "    {\n      \"package\": ");
            sb_json_str(&b, rows[i].pkg);
            sb_puts(&b, ",\n      \"version\": ");
            sb_json_str(&b, rows[i].ver);
            sb_puts(&b, ",\n      \"ns\": ");
            sb_json_str(&b, rows[i].ns);
            sb_puts(&b, ",\n      \"zip\": ");
            sb_json_str(&b, rows[i].zip);
            sb_puts(&b, "\n    }");
            sb_puts(&b, i + 1 < cnt ? ",\n" : "\n");
        }
        sb_puts(&b, "  ]");
    }
    sb_puts(&b, "\n}\n");
    if (b.oom) {
        sb_free(&b);
        cap_fail(ctx, "fs.writeCatalog", "out of memory");
        rv = ns_value_undefined();
    } else {
        rv = write_text_file(ctx, "fs.writeCatalog", p, b.data);
        sb_free(&b);
    }
    for (j = 0; j < 4; j++) {
        if (cols[j]) {
            for (i = 0; i < cnt; i++) free(cols[j][i]);
            free(cols[j]);
        }
    }
    free(rows);
    free(p);
    return rv;
oom:
    for (j = 0; j < 4; j++) {
        if (cols[j]) {
            for (i = 0; i < cnt; i++) free(cols[j][i]);
            free(cols[j]);
        }
    }
    free(rows);
    free(p);
    return cap_fail(ctx, "fs.writeCatalog", "out of memory");
}

static ns_value cap_fs_writeMirrorsConfig(ns_ctx *ctx, void *user, const ns_value *args,
                                          size_t nargs) {
    char *p = arg_str_or_undef(args, nargs, 0);
    double cnt_d = floor(arg_number_or(args, nargs, 2, 0.0));
    size_t cnt, i;
    char **items = NULL;
    ns_value rv;
    sbuf b;
    (void)user;
    if (!p) return cap_fail(ctx, "fs.writeMirrorsConfig", "out of memory");
    if (!arg_is_array(args, nargs, 1)) {
        free(p);
        return cap_fail(ctx, "fs.writeMirrorsConfig", "mirrors.slice is not a function");
    }
    cnt = cnt_d <= 0 ? 0 : (size_t)cnt_d;
    if (cnt > ns_array_length(&args[1])) cnt = ns_array_length(&args[1]);
    if (!collect_array_strings(&args[1], cnt, &items)) {
        free(p);
        return cap_fail(ctx, "fs.writeMirrorsConfig", "out of memory");
    }
    sb_init(&b);
    sb_puts(&b, "{\n  \"mirrors\": ");
    if (cnt == 0) {
        sb_puts(&b, "[]");
    } else {
        sb_puts(&b, "[\n");
        for (i = 0; i < cnt; i++) {
            sb_puts(&b, "    ");
            sb_json_str(&b, items[i]);
            sb_puts(&b, i + 1 < cnt ? ",\n" : "\n");
        }
        sb_puts(&b, "  ]");
    }
    sb_puts(&b, "\n}\n");
    if (b.oom) {
        sb_free(&b);
        cap_fail(ctx, "fs.writeMirrorsConfig", "out of memory");
        rv = ns_value_undefined();
    } else {
        rv = write_text_file(ctx, "fs.writeMirrorsConfig", p, b.data);
        sb_free(&b);
    }
    for (i = 0; i < cnt; i++) free(items[i]);
    free(items);
    free(p);
    return rv;
}

static ns_value cap_fs_now(ns_ctx *ctx, void *user, const ns_value *args, size_t nargs) {
    struct timespec ts;
    int64_t ms = 0;
    (void)ctx;
    (void)user;
    (void)args;
    (void)nargs;
    if (clock_gettime(CLOCK_REALTIME, &ts) == 0) {
        ms = (int64_t)ts.tv_sec * 1000 + (int64_t)(ts.tv_nsec / 1000000);
    }
    return ns_value_int(ms);
}

static ns_value cap_fs_moduleDir(ns_ctx *ctx, void *user, const ns_value *args, size_t nargs) {
    const char *dir = (const char *)user;
    (void)args;
    (void)nargs;
    return ns_value_string(ctx, dir ? dir : "modules");
}

static ns_value cap_fs_interpVersion(ns_ctx *ctx, void *user, const ns_value *args, size_t nargs) {
    (void)user;
    (void)args;
    (void)nargs;
    return ns_value_string(ctx, NS_VERSION);
}

static ns_value cap_fs_mtime(ns_ctx *ctx, void *user, const ns_value *args, size_t nargs) {
    char *p = arg_str_or_undef(args, nargs, 0);
    struct stat st;
    char errbuf[PATH_MAX + 128];
    int64_t ms;
    ns_value rv;
    (void)user;
    if (!p) return cap_fail(ctx, "fs.mtime", "out of memory");
    if (stat(p, &st) != 0) {
        node_err_fmt(errbuf, sizeof errbuf, errno, "stat", p, NULL);
        rv = cap_fail(ctx, "fs.mtime", errbuf);
        free(p);
        return rv;
    }
    ms = (int64_t)st.st_mtim.tv_sec * 1000 + (int64_t)(st.st_mtim.tv_nsec / 1000000);
    free(p);
    return ns_value_int(ms);
}

/* ---------- http 能力成员 ---------- */

static ns_value cap_http_download(ns_ctx *ctx, void *user, const ns_value *args, size_t nargs) {
    char *url = arg_str_or_undef(args, nargs, 0);
    char *dest = arg_str_or_undef(args, nargs, 1);
    char *argv[6];
    cmd_result r;
    char detail[PATH_MAX * 2 + 128];
    ns_value rv;
    (void)user;
    if (!url || !dest) {
        free(url);
        free(dest);
        return cap_fail(ctx, "http.download", "out of memory");
    }
    argv[0] = "curl";
    argv[1] = "-fsSL";
    argv[2] = "-o";
    argv[3] = dest;
    argv[4] = url;
    argv[5] = NULL;
    run_cmd(argv, NULL, 120000, &r);
    if (r.spawn_err || !r.has_status || r.status != 0) {
        if (r.has_status) snprintf(detail, sizeof detail, "下载失败: %s (curl 退出码 %d)", url, r.status);
        else snprintf(detail, sizeof detail, "下载失败: %s", url);
        rv = cap_fail(ctx, "http.download", detail);
        free(url);
        free(dest);
        return rv;
    }
    free(url);
    free(dest);
    return ns_value_bool(1);
}

/* ---------- 注册表 ---------- */

typedef struct {
    const char *name;
    ns_host_fn fn;
} cap_entry;

static const cap_entry FS_CAPS[] = {
    {"readFile", cap_fs_readFile},
    {"writeFile", cap_fs_writeFile},
    {"exists", cap_fs_exists},
    {"isDir", cap_fs_isDir},
    {"listDir", cap_fs_listDir},
    {"mkdir", cap_fs_mkdir},
    {"remove", cap_fs_remove},
    {"rename", cap_fs_rename},
    {"copyFile", cap_fs_copyFile},
    {"cwd", cap_fs_cwd},
    {"join", cap_fs_join},
    {"unzip", cap_fs_unzip},
    {"zip", cap_fs_zip},
    {"readJsonField", cap_fs_readJsonField},
    {"readJsonArray", cap_fs_readJsonArray},
    {"readJsonTable", cap_fs_readJsonTable},
    {"writeManifest", cap_fs_writeManifest},
    {"writeCatalog", cap_fs_writeCatalog},
    {"writeMirrorsConfig", cap_fs_writeMirrorsConfig},
    {"now", cap_fs_now},
    {"moduleDir", cap_fs_moduleDir},
    {"interpVersion", cap_fs_interpVersion},
    {"mtime", cap_fs_mtime},
};

int cli_register_cap(ns_ctx *ctx, const char *name, const char *modules_dir) {
    size_t i;
    if (!ctx || !name) return 0;
    if (strcmp(name, "fs") == 0) {
        for (i = 0; i < sizeof FS_CAPS / sizeof FS_CAPS[0]; i++) {
            if (ns_register_host(ctx, "fs", FS_CAPS[i].name, FS_CAPS[i].fn,
                                 (void *)modules_dir) != NS_OK)
                return 0;
        }
        return 1;
    }
    if (strcmp(name, "http") == 0) {
        if (ns_register_host(ctx, "http", "download", cap_http_download, (void *)modules_dir) !=
            NS_OK)
            return 0;
        return 1;
    }
    return 0;
}

/* ---------- 命令别名解析（对齐 TS resolveCommandAlias） ---------- */

int cli_resolve_command_alias(const char *modules_dir, const char *name, char *out, size_t cap) {
    static const char *SRCS[] = {"main", "extra", "custom"};
    size_t si;
    if (!modules_dir || !name || !out || cap == 0) return 0;
    for (si = 0; si < sizeof SRCS / sizeof SRCS[0]; si++) {
        char src_dir[PATH_MAX * 2];
        DIR *d;
        struct dirent *de;
        char **names = NULL;
        size_t n = 0, ncap = 0, k;
        int hit = 0;
        snprintf(src_dir, sizeof src_dir, "%s/%s", modules_dir, SRCS[si]);
        d = opendir(src_dir);
        if (!d) continue;
        while ((de = readdir(d)) != NULL) {
            if (strcmp(de->d_name, ".") == 0 || strcmp(de->d_name, "..") == 0) continue;
            if (n >= ncap) {
                size_t grow = ncap == 0 ? 8 : ncap * 2;
                char **nn = (char **)realloc(names, sizeof(char *) * grow);
                if (!nn) break;
                names = nn;
                ncap = grow;
            }
            names[n] = (char *)malloc(strlen(de->d_name) + 1);
            if (!names[n]) break;
            strcpy(names[n], de->d_name);
            n++;
        }
        closedir(d);
        /* Node readdirSync 经 libuv 按字母序返回；同源多包声明同一命令时保持同样命中顺序 */
        if (n > 1) qsort(names, n, sizeof(char *), cap_str_ptr_cmp);
        for (k = 0; k < n && !hit; k++) {
            char mf_path[PATH_MAX * 3];
            sbuf raw;
            char errbuf[256];
            jx_val *root;
            const jx_val *cmd;
            size_t ci, cn;
            snprintf(mf_path, sizeof mf_path, "%s/%s/manifest", src_dir, names[k]);
            sb_init(&raw);
            if (!read_whole_file(mf_path, &raw, errbuf, sizeof errbuf)) {
                sb_free(&raw);
                continue;
            }
            root = jx_parse(raw.data ? raw.data : "", raw.len, errbuf, sizeof errbuf);
            sb_free(&raw);
            if (!root) continue;
            cmd = jx_obj_get(root, "command");
            if (cmd && jx_kind_of(cmd) == JX_ARR) {
                cn = jx_arr_len(cmd);
                for (ci = 0; ci < cn; ci++) {
                    const char *cs = jx_str(jx_arr_get(cmd, ci));
                    if (cs && strcmp(cs, name) == 0) {
                        snprintf(out, cap, "%s/%s/%s/%s.ns", src_dir, names[k], names[k],
                                 names[k]);
                        hit = 1;
                        break;
                    }
                }
            }
            jx_free(root);
        }
        for (k = 0; k < n; k++) free(names[k]);
        free(names);
        if (hit) return 1;
    }
    return 0;
}
