/* 解释器上下文与执行入口（M0 骨架：空程序可跑；执行引擎 M1 接入） */
#include "noething.h"

#include "arena.h"
#include "internal.h"
#include "parser.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

struct ns_ctx {
    ns_allocator alloc;
    ns_config cfg;
    ns_program *prog;
};

const ns_allocator *ns_ctx_allocator(const ns_ctx *ctx) {
    return &ctx->alloc;
}

static void *hook_malloc(void *user, size_t size) {
    (void)user;
    return malloc(size);
}

static void hook_free(void *user, void *ptr) {
    (void)user;
    free(ptr);
}

static void default_output(void *user, const char *text, size_t len) {
    (void)user;
    if (len > 0) fwrite(text, 1, len, stdout);
}

static void default_error(void *user, ns_status status, int line, const char *message) {
    (void)user;
    (void)status;
    if (line > 0) fprintf(stderr, "[ERROR] [行 %d] %s\n", line, message);
    else fprintf(stderr, "[ERROR] %s\n", message);
}

void ns_config_default(ns_config *cfg) {
    memset(cfg, 0, sizeof *cfg);
    cfg->alloc = hook_malloc;
    cfg->free = hook_free;
    cfg->lang = NS_LANG_ZH;
    cfg->debug = 0;
}

ns_ctx *ns_create(const ns_config *cfg_in) {
    ns_config cfg;
    ns_ctx *ctx;
    if (cfg_in) {
        cfg = *cfg_in;
        if (!cfg.alloc && !cfg.free) {
            cfg.alloc = hook_malloc;
            cfg.free = hook_free;
        }
    } else {
        ns_config_default(&cfg);
    }
    if (!cfg.alloc || !cfg.free) return NULL; /* alloc/free 钩子须成对提供 */
    if (!cfg.output) cfg.output = default_output;
    if (!cfg.error) cfg.error = default_error;
    ctx = (ns_ctx *)cfg.alloc(cfg.alloc_user, sizeof *ctx);
    if (!ctx) return NULL;
    memset(ctx, 0, sizeof *ctx);
    ctx->alloc.alloc = cfg.alloc;
    ctx->alloc.free = cfg.free;
    ctx->alloc.user = cfg.alloc_user;
    ctx->cfg = cfg;
    return ctx;
}

void ns_destroy(ns_ctx *ctx) {
    ns_allocator alloc;
    if (!ctx) return;
    alloc = ctx->alloc;
    if (ctx->prog) ns_program_free(ctx->prog);
    ns_free_mem(&alloc, ctx);
}

ns_status ns_load_source(ns_ctx *ctx, const char *src, const char *name) {
    ns_program *prog;
    if (!ctx || !src) return NS_ERR_BADARG;
    prog = ns_program_parse(&ctx->alloc, src, name);
    if (!prog) return NS_ERR_NOMEM;
    if (ctx->prog) ns_program_free(ctx->prog);
    ctx->prog = prog;
    return NS_OK;
}

ns_status ns_load_file(ns_ctx *ctx, const char *path) {
    FILE *f;
    long sz;
    char *buf;
    size_t nread;
    ns_status st;
    if (!ctx || !path) return NS_ERR_BADARG;
    {
        struct stat stbuf;
        if (stat(path, &stbuf) != 0) return NS_ERR_IO;
        if (S_ISDIR(stbuf.st_mode)) {
            errno = EISDIR;
            return NS_ERR_IO;
        }
    }
    f = fopen(path, "rb");
    if (!f) return NS_ERR_IO;
    if (fseek(f, 0, SEEK_END) != 0) {
        int e = errno;
        fclose(f);
        errno = e;
        return NS_ERR_IO;
    }
    sz = ftell(f);
    if (sz < 0 || fseek(f, 0, SEEK_SET) != 0) {
        int e = errno;
        fclose(f);
        errno = e ? e : EIO;
        return NS_ERR_IO;
    }
    buf = (char *)ns_alloc_mem(&ctx->alloc, (size_t)sz + 1);
    if (!buf) {
        fclose(f);
        return NS_ERR_NOMEM;
    }
    nread = fread(buf, 1, (size_t)sz, f);
    if (nread != (size_t)sz && ferror(f)) {
        int e = errno;
        fclose(f);
        ns_free_mem(&ctx->alloc, buf);
        errno = e ? e : EIO;
        return NS_ERR_IO;
    }
    buf[sz] = '\0';
    fclose(f);
    st = ns_load_source(ctx, buf, path);
    ns_free_mem(&ctx->alloc, buf);
    return st;
}

ns_status ns_run(ns_ctx *ctx) {
    size_t i;
    if (!ctx || !ctx->prog) return NS_ERR_BADARG;
    if (ctx->prog->stmt_count == 0) return NS_OK; /* 空程序（或全空白行）：正常结束，无输出 */
    for (i = 0; i < ctx->prog->line_count; i++) {
        if (ctx->prog->lines[i].text[0] != '\0') {
            ctx->cfg.error(ctx->cfg.io_user, NS_ERR_UNIMPLEMENTED,
                           ctx->prog->lines[i].lineno,
                           "M0 骨架：执行引擎待 M1 接入");
            return NS_ERR_UNIMPLEMENTED;
        }
    }
    return NS_OK;
}

/* 以下为嵌入接口骨架：签名先行，语义 M2/M3 接入 */
ns_status ns_call(ns_ctx *ctx, const char *name, const ns_value *args, size_t nargs, ns_value *ret) {
    (void)args;
    (void)nargs;
    (void)ret;
    if (!ctx || !name) return NS_ERR_BADARG;
    return NS_ERR_UNIMPLEMENTED;
}

ns_status ns_register_host(ns_ctx *ctx, const char *obj, const char *name, ns_host_fn fn, void *user) {
    (void)obj;
    (void)user;
    if (!ctx || !name || !fn) return NS_ERR_BADARG;
    return NS_ERR_UNIMPLEMENTED;
}

void ns_set_lang(ns_ctx *ctx, ns_lang lang) {
    if (ctx) ctx->cfg.lang = lang;
}

ns_lang ns_get_lang(const ns_ctx *ctx) {
    return ctx ? ctx->cfg.lang : NS_LANG_ZH;
}

void ns_set_debug(ns_ctx *ctx, int level) {
    if (ctx) ctx->cfg.debug = level;
}

int ns_get_debug(const ns_ctx *ctx) {
    return ctx ? ctx->cfg.debug : 0;
}
