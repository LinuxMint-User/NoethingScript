/* nscli：最小 CLI（--version/--help/--lang/--debug/--modules；stdin input）。
 * 参数解析、输出语言与 Tip 行为对齐 TS 版 noethingScript-Interpreter.ts 的 main()/printHelp()。 */
#define _XOPEN_SOURCE 700
#include "noething.h"
#include "caps.h"
#include "i18n.h"

#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

/* 与 TS 版 printHelp() 逐字对齐（M0 未知参数/--modules 等选项未移植前仅作帮助展示） */
static void print_help(ns_lang lang) {
    if (lang == NS_LANG_EN) {
        puts("NoethingScript Interpreter v" NS_VERSION);
        puts("");
        puts("Usage: node noethingScript-Interpreter.js <filename> [options]");
        puts("");
        puts("Arguments:");
        puts("  <filename>      NoethingScript script file to execute");
        puts("  --debug N       Set debug level 0-3 (default 0)");
        puts("  --lang en|zh    Set output language (default zh)");
        puts("  --modules DIR   Set module directory (default: modules)");
        puts("  --inject LIST   Inject Node built-in capabilities via registerGlobal (comma separated, e.g. fs,http)");
        puts("  --              Separator: everything after goes to the script (received by entry cmdargs)");
        puts("  --check-upgrade Check interpreter updates (official repos GitHub primary + Gitee mirror, report only, no side effects)");
        puts("  --upgrade       Update interpreter: fetch latest source & package.json and recompile (confirm; --force skips)");
        puts("  --upgrade-repo  Upgrade mirror bases, comma separated, fallback in order (default official repos, override this run only)");
        puts("  --force         Skip --upgrade overwrite confirmation (uncommitted changes will be lost)");
        puts("  --help          Show this help message");
        puts("  --version       Show version number");
    } else {
        puts("NoethingScript 解释器 v" NS_VERSION);
        puts("");
        puts("用法: node noethingScript-Interpreter.js <文件名> [选项]");
        puts("");
        puts("参数:");
        puts("  <文件名>        要执行的 NoethingScript 脚本文件");
        puts("  --debug N       设置调试级别 0-3 (默认 0)");
        puts("  --lang en|zh    设置输出语言 (默认 zh)");
        puts("  --modules DIR   设置模块目录 (默认: modules)");
        puts("  --inject LIST   经 registerGlobal 注入 Node 内置能力 (逗号分隔, 如 fs,http; 脚本中可 名字.函数() 点分调用)");
        puts("  --              分隔符: 之后的参数全部归脚本 (入口文件 cmdargs 按声明接收)");
        puts("  --check-upgrade 检查解释器更新 (官方仓库 GitHub 主 + Gitee 镜像, 只报告无副作用)");
        puts("  --upgrade       更新解释器: 拉取最新源码与 package.json 并重新编译 (确认; --force 跳过)");
        puts("  --upgrade-repo  升级用镜像基址, 逗号分隔多镜像按序回退 (默认官方仓库, 覆盖仅本次)");
        puts("  --force         跳过 --upgrade 的覆盖确认 (未提交改动会丢失)");
        puts("  --help          显示本帮助");
        puts("  --version       显示版本号");
    }
}

/* 读文件失败的 errno → 与 TS 版(Node fs)一致的错误文本（常见 errno 对齐，其余回退 strerror） */
static void format_read_error(int err, const char *path, char *buf, size_t cap) {
    char full[PATH_MAX * 3 + 128];
    size_t n;
    if (err == ENOENT) snprintf(full, sizeof full, "ENOENT: no such file or directory, open '%s'", path);
    else if (err == EACCES) snprintf(full, sizeof full, "EACCES: permission denied, open '%s'", path);
    else if (err == EISDIR) snprintf(full, sizeof full, "EISDIR: illegal operation on a directory, read");
    else snprintf(full, sizeof full, "%s", strerror(err));
    if (cap == 0) return;
    n = strlen(full);
    if (n >= cap) n = cap - 1;
    memcpy(buf, full, n);
    buf[n] = '\0';
}

/* input() 宿主回调：读 stdin 一行，去掉行尾 CR/LF；静态缓冲由宿主管理，核心只拷贝（M3） */
static char *cli_input(void *user, const char *prompt) {
    static char buf[4096];
    size_t n;
    (void)user;
    (void)prompt;
    if (!fgets(buf, sizeof buf, stdin)) return NULL;
    n = strlen(buf);
    while (n > 0 && (buf[n - 1] == '\n' || buf[n - 1] == '\r')) buf[--n] = '\0';
    return buf;
}

/* M5：默认模块加载器（读 <模块目录>/<逻辑名>）；返回缓冲借用指针，核心立即拷贝 */
typedef struct cli_loader_state {
    const char *dir;
    char *buf;
    size_t cap;
} cli_loader_state;

static const char *cli_module_loader(void *user, const char *name) {
    cli_loader_state *st = (cli_loader_state *)user;
    char path[PATH_MAX * 2];
    FILE *f;
    long sz;
    size_t nread;
    if (!st || !name) return NULL;
    if (name[0] == '/')
        snprintf(path, sizeof path, "%s", name);
    else
        snprintf(path, sizeof path, "%s/%s", st->dir ? st->dir : "modules", name);
    f = fopen(path, "rb");
    if (!f) return NULL;
    if (fseek(f, 0, SEEK_END) != 0) {
        fclose(f);
        return NULL;
    }
    sz = ftell(f);
    if (sz < 0 || fseek(f, 0, SEEK_SET) != 0) {
        fclose(f);
        return NULL;
    }
    if ((size_t)sz + 1 > st->cap) {
        char *nb = (char *)realloc(st->buf, (size_t)sz + 1);
        if (!nb) {
            fclose(f);
            return NULL;
        }
        st->buf = nb;
        st->cap = (size_t)sz + 1;
    }
    nread = fread(st->buf, 1, (size_t)sz, f);
    fclose(f);
    st->buf[nread] = '\0';
    return st->buf;
}

/* --inject 能力名列表（逗号分隔、可多次指定、去空白、跳过空项；对齐 TS injectList 解析） */
typedef struct {
    char **items;
    int count;
    int cap;
} str_list;

static int str_list_push(str_list *l, const char *s, size_t n) {
    char *copy;
    if (l->count >= l->cap) {
        int ncap = l->cap == 0 ? 4 : l->cap * 2;
        char **ni = (char **)realloc(l->items, sizeof(char *) * (size_t)ncap);
        if (!ni) return 0;
        l->items = ni;
        l->cap = ncap;
    }
    copy = (char *)malloc(n + 1);
    if (!copy) return 0;
    memcpy(copy, s, n);
    copy[n] = '\0';
    l->items[l->count++] = copy;
    return 1;
}

static void str_list_free(str_list *l) {
    int i;
    for (i = 0; i < l->count; i++) free(l->items[i]);
    free(l->items);
    l->items = NULL;
    l->count = l->cap = 0;
}

static int inject_add_csv(str_list *l, const char *s) {
    const char *p = s;
    while (*p) {
        const char *q = strchr(p, ',');
        size_t len = q ? (size_t)(q - p) : strlen(p);
        size_t a = 0, b = len;
        while (a < b && isspace((unsigned char)p[a])) a++;
        while (b > a && isspace((unsigned char)p[b - 1])) b--;
        if (b > a && !str_list_push(l, p + a, b - a)) return 0;
        if (!q) break;
        p = q + 1;
    }
    return 1;
}

static int parse_debug_level(const char *s, int *out) {
    char *end = NULL;
    long v;
    if (!s || !*s) return 0;
    v = strtol(s, &end, 10);
    if (!end || *end != '\0') return 0;
    if (v < 0 || v > INT_MAX) return 0;
    *out = (int)v;
    return 1;
}

int main(int argc, char **argv) {
    const char *filename = NULL;
    const char *debug_arg = NULL;
    const char *lang_arg = NULL;
    const char *modules_arg = NULL;
    char modules_dir[PATH_MAX * 2 + 16];
    char exe_path[PATH_MAX];
    char load_path_buf[PATH_MAX];
    char alias_buf[PATH_MAX * 3];
    const char *load_path = NULL;
    cli_loader_state loader_state;
    int help_flag = 0;
    int version_flag = 0;
    const char *unknown[(argc > 1) ? (size_t)argc : 1];
    int unknown_count = 0;
    const char *script_args[(argc > 1) ? (size_t)argc : 1];
    int script_argc = 0;
    int script_start = 0;
    str_list inject_list = {NULL, 0, 0};
    int auto_inject = 0;
    ns_lang lang = NS_LANG_ZH;
    int debug = 0;
    int debug_set = 0;
    ns_config cfg;
    ns_ctx *ctx;
    ns_status st;
    int i;

    for (i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (script_start) {
            script_args[script_argc++] = a;
            continue;
        }
        if (strcmp(a, "--") == 0) {
            script_start = 1;
            continue;
        }
        if (strcmp(a, "--debug") == 0) {
            debug_arg = (i + 1 < argc) ? argv[++i] : NULL;
        } else if (strcmp(a, "--lang") == 0) {
            lang_arg = (i + 1 < argc) ? argv[++i] : NULL;
        } else if (strcmp(a, "--modules") == 0) {
            modules_arg = (i + 1 < argc) ? argv[++i] : NULL;
        } else if (strcmp(a, "--inject") == 0) {
            /* 注入能力列表（逗号分隔，可多次指定）；缺参按 TS String(undefined) 记作 "undefined" */
            const char *v = (i + 1 < argc) ? argv[++i] : "undefined";
            inject_add_csv(&inject_list, v);
        } else if (strcmp(a, "--help") == 0) {
            help_flag = 1;
        } else if (strcmp(a, "--version") == 0) {
            version_flag = 1;
        } else if (a[0] == '-') {
            unknown[unknown_count++] = a;
        } else if (!filename) {
            filename = a;
        }
    }

    /* 语言设置：仅接受 en/zh，其他值忽略（保持默认中文） */
    if (lang_arg != NULL) {
        if (strcmp(lang_arg, "en") == 0) lang = NS_LANG_EN;
        else if (strcmp(lang_arg, "zh") != 0) puts(ns_i18n_get(lang, "cli_invalid_lang"));
    }

    /* 调试等级：命令行显式指定时有效，非法值提示并保持 0 */
    if (debug_arg != NULL) {
        if (parse_debug_level(debug_arg, &debug)) {
            debug_set = 1;
        } else {
            puts(ns_i18n_get(lang, "cli_no_debug_level"));
        }
    }

    if (help_flag) {
        print_help(lang);
        return 0;
    }
    if (version_flag) {
        printf("NoethingScript Interpreter v%s\n", NS_VERSION);
        return 0;
    }

    if (unknown_count > 0) {
        char joined[1024];
        char msg[2048];
        size_t pos = 0;
        joined[0] = '\0';
        for (i = 0; i < unknown_count; i++) {
            int n = snprintf(joined + pos, sizeof joined - pos, "%s%s",
                             i > 0 ? ", " : "", unknown[i]);
            if (n < 0 || (size_t)n >= sizeof joined - pos) break;
            pos += (size_t)n;
        }
        ns_i18n_format(lang, "cli_unknown_args", msg, sizeof msg, "args", joined, NULL);
        fprintf(stderr, "%s\n", msg);
        return 1;
    }
    if (!filename) {
        fprintf(stderr, "%s\n", ns_i18n_get(lang, "cli_usage"));
        return 1;
    }

    /* M5：模块目录（--modules 相对 cwd 解析为绝对；默认 = 可执行文件同目录 modules/） */
    if (modules_arg) {
        if (modules_arg[0] == '/') {
            if (!realpath(modules_arg, modules_dir)) snprintf(modules_dir, sizeof modules_dir, "%s", modules_arg);
        } else {
            char cwd[PATH_MAX];
            char joined[PATH_MAX * 2];
            if (getcwd(cwd, sizeof cwd)) snprintf(joined, sizeof joined, "%s/%s", cwd, modules_arg);
            else snprintf(joined, sizeof joined, "%s", modules_arg);
            if (!realpath(joined, modules_dir)) snprintf(modules_dir, sizeof modules_dir, "%s", joined);
        }
    } else {
        const char *exe = argv[0] ? argv[0] : ".";
        char *slash;
        if (!realpath(exe, exe_path)) snprintf(exe_path, sizeof exe_path, "%s", exe);
        slash = strrchr(exe_path, '/');
        if (slash) *slash = '\0';
        snprintf(modules_dir, sizeof modules_dir, "%s/modules", exe_path[0] ? exe_path : ".");
    }

    /* M6：--inject 能力名校验（未知能力名 → 报错退出，对齐 TS 显式性） */
    for (i = 0; i < inject_list.count; i++) {
        if (strcmp(inject_list.items[i], "fs") != 0 && strcmp(inject_list.items[i], "http") != 0) {
            char buf[512];
            ns_i18n_format(lang, "cli_inject_unknown", buf, sizeof buf, "name", inject_list.items[i],
                           "caps", CLI_CAPS_NAMES, NULL);
            fprintf(stderr, "%s\n", buf);
            str_list_free(&inject_list);
            return 1;
        }
    }

    /* M7：filename 不是现存文件时按命令别名解析（manifest command 字段 → 主模块入口脚本），
     * 解析成功自动注入 fs/http（管理器刚需，对齐 TS 设计运行方式 `解释器 nsm -- <子命令>`） */
    {
        struct stat alias_st;
        if (stat(filename, &alias_st) != 0 &&
            cli_resolve_command_alias(modules_dir, filename, alias_buf, sizeof alias_buf)) {
            filename = alias_buf;
            auto_inject = 1;
        }
    }

    /* 输出语言切换提示（第一行，用与当前输出语言不同的语言书写） */
    if (lang == NS_LANG_EN) {
        fprintf(stderr, "提示: 使用 --lang zh 切换为中文输出。\n");
    } else {
        fprintf(stderr, "Tip: Run with --lang en for English messages.\n");
    }

    memset(&loader_state, 0, sizeof loader_state);
    loader_state.dir = modules_dir;

    ns_config_default(&cfg);
    cfg.lang = lang;
    cfg.debug = debug;
    cfg.debug_set = debug_set;
    cfg.cmdargc = script_argc;
    cfg.cmdargv = script_args;
    cfg.input = cli_input;
    cfg.module_loader = cli_module_loader;
    cfg.module_loader_user = &loader_state;
    cfg.module_dir = modules_dir;
    ctx = ns_create(&cfg);
    if (!ctx) {
        fprintf(stderr, "out of memory\n");
        str_list_free(&inject_list);
        return 1;
    }
    /* M6/M7：注册 --inject 能力（按序）；命令别名命中时再自动注入 fs/http */
    for (i = 0; i < inject_list.count; i++) {
        if (!cli_register_cap(ctx, inject_list.items[i], modules_dir)) {
            ns_destroy(ctx);
            str_list_free(&inject_list);
            return 1;
        }
    }
    str_list_free(&inject_list);
    if (auto_inject) {
        cli_register_cap(ctx, "fs", modules_dir);
        cli_register_cap(ctx, "http", modules_dir);
    }
    if (realpath(filename, load_path_buf)) load_path = load_path_buf;
    else load_path = filename;
    st = ns_load_file(ctx, load_path);
    if (st != NS_OK) {
        char buf[1024];
        char errbuf[256];
        format_read_error(errno, filename, errbuf, sizeof errbuf);
        ns_i18n_format(lang, "cli_cannot_read", buf, sizeof buf,
                       "filename", filename, "error", errbuf, NULL);
        fprintf(stderr, "%s\n", buf);
        ns_destroy(ctx);
        free(loader_state.buf);
        return 1;
    }
    st = ns_run(ctx);
    ns_destroy(ctx);
    free(loader_state.buf);
    return st == NS_OK ? 0 : 1;
}
