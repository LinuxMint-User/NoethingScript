/* 解释器上下文、执行引擎（M1 语言核心）与嵌入接口入口。
 * 语义对齐 TS 版 noethingScript-Interpreter.ts（行解释器主路径）；差异见 c99/README.md。 */
#include "noething.h"

#include "arena.h"
#include "i18n.h"
#include "internal.h"
#include "parser.h"

#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

static void report_warn_key_at(ns_ctx *ctx, int line1based, const char *key, ...);
static void report_warn_key(ns_ctx *ctx, const char *key, ...);
static char *dup_span(ns_ctx *ctx, const char *a, const char *b);
static int is_ascii_alnum_(char c);
static int is_tag_syntax(const char *line);

/* ===================== 分配器 / 配置 / 回调 ===================== */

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
    fflush(stdout);
}

static int status_code(ns_status s) {
    switch (s) {
    case NS_ERR_SYNTAX: return 1;
    case NS_ERR_TYPE: return 2;
    case NS_ERR_REFERENCE: return 3;
    case NS_ERR_RANGE: return 4;
    case NS_ERR_ASSERTION: return 5;
    case NS_ERR_LOOP_INIT: return 7;
    case NS_ERR_LOOP_UPDATE: return 8;
    default: return 6;
    }
}

static const char *status_name_zh(ns_status s) {
    switch (s) {
    case NS_ERR_SYNTAX: return "语法错误";
    case NS_ERR_TYPE: return "类型错误";
    case NS_ERR_REFERENCE: return "引用错误";
    case NS_ERR_RANGE: return "范围错误";
    case NS_ERR_ASSERTION: return "断言错误";
    case NS_ERR_LOOP_INIT: return "循环初始化错误";
    case NS_ERR_LOOP_UPDATE: return "循环更新错误";
    default: return "其他错误";
    }
}

static const char *status_name_en(ns_status s) {
    switch (s) {
    case NS_ERR_SYNTAX: return "SyntaxError";
    case NS_ERR_TYPE: return "TypeError";
    case NS_ERR_REFERENCE: return "ReferenceError";
    case NS_ERR_RANGE: return "RangeError";
    case NS_ERR_ASSERTION: return "AssertionError";
    case NS_ERR_LOOP_INIT: return "LoopInitError";
    case NS_ERR_LOOP_UPDATE: return "LoopUpdateError";
    default: return "Error";
    }
}

/* 默认错误回调：按 TS reportError 格式输出（zh: [ERROR N] [行 X] 类型: 消息；en: [ERROR N] [Line X] Name: msg） */
static void default_error(void *user, ns_status status, int line, const char *message) {
    (void)user;
    {
        char buf[2048];
        int code = status_code(status);
        if (status == NS_ERR_MODULE) {
            snprintf(buf, sizeof buf, "[ERROR] %s\n", message ? message : "");
        } else if (line > 0) {
            snprintf(buf, sizeof buf, "[ERROR %d] [行 %d] %s: %s\n", code, line,
                     status_name_zh(status), message ? message : "");
        } else {
            snprintf(buf, sizeof buf, "[ERROR %d] %s: %s\n", code,
                     status_name_zh(status), message ? message : "");
        }
        fputs(buf, stderr);
        fflush(stderr);
    }
}

void ns_config_default(ns_config *cfg) {
    memset(cfg, 0, sizeof *cfg);
    cfg->alloc = hook_malloc;
    cfg->free = hook_free;
    cfg->lang = NS_LANG_ZH;
    cfg->debug = 0;
    cfg->debug_set = 0;
}

/* M5：模块执行上下文来源前缀（对齐 TS moduleSourcePrefix：MODULE_OUTPUT_CTX 优先于 CURRENT_MODULE） */
static const char *module_prefix_buf(ns_ctx *ctx, char *buf, size_t cap) {
    ns_module *m = ctx->module_output_ctx ? ctx->module_output_ctx : ctx->current_module;
    if (!m) {
        if (cap > 0) buf[0] = '\0';
        return buf;
    }
    snprintf(buf, cap, "[模块 %s/%s/%s] ", m->source ? m->source : "", m->pkg ? m->pkg : "",
             m->module ? m->module : "");
    return buf;
}

static void write_default_error(ns_ctx *ctx, ns_status status, int line, const char *message) {
    char buf[2048];
    int code = status_code(status);
    int en = (ctx->cfg.lang == NS_LANG_EN);
    const char *name = en ? status_name_en(status) : status_name_zh(status);
    char pfx[512];
    if (status == NS_ERR_MODULE) {
        snprintf(buf, sizeof buf, "[ERROR] %s\n", message ? message : "");
    } else {
        module_prefix_buf(ctx, pfx, sizeof pfx);
        if (line > 0) {
            snprintf(buf, sizeof buf, en ? "%s[ERROR %d] [Line %d] %s: %s\n"
                                         : "%s[ERROR %d] [行 %d] %s: %s\n",
                     pfx, code, line, name, message ? message : "");
        } else {
            snprintf(buf, sizeof buf, "%s[ERROR %d] %s: %s\n", pfx, code, name,
                     message ? message : "");
        }
    }
    fputs(buf, stderr);
    fflush(stderr);
}

static void emit_output(ns_ctx *ctx, const char *text, size_t len) {
    ctx->cfg.output(ctx->cfg.io_user, text, len);
}

static void emit_line(ns_ctx *ctx, const char *text) {
    emit_output(ctx, text, strlen(text));
    emit_output(ctx, "\n", 1);
}

/* ===================== 内部消息/异常 ===================== */

static ns_status status_of_exc(ns_exc_type t) {
    switch (t) {
    case NS_EXC_SYNTAX: return NS_ERR_SYNTAX;
    case NS_EXC_TYPE: return NS_ERR_TYPE;
    case NS_EXC_REFERENCE: return NS_ERR_REFERENCE;
    case NS_EXC_RANGE: return NS_ERR_RANGE;
    case NS_EXC_ASSERTION: return NS_ERR_ASSERTION;
    case NS_EXC_LOOP_INIT: return NS_ERR_LOOP_INIT;
    case NS_EXC_LOOP_UPDATE: return NS_ERR_LOOP_UPDATE;
    default: return NS_ERR_RUNTIME;
    }
}

static void format_key_va(ns_ctx *ctx, char *buf, size_t cap, const char *key, va_list ap) {
    ns_i18n_vformat(ctx->cfg.lang, key, buf, cap, ap);
}

void ns_throw(ns_ctx *ctx, ns_exc_type type, const char *msg) {
    ctx->exc_type = type;
    if (ctx->exc_msg) {
        ns_free_mem(&ctx->alloc, ctx->exc_msg);
        ctx->exc_msg = NULL;
    }
    if (msg) {
        size_t n = strlen(msg) + 1;
        ctx->exc_msg = (char *)ns_alloc_mem(&ctx->alloc, n);
        if (ctx->exc_msg) memcpy(ctx->exc_msg, msg, n);
    }
    ctx->had_error = 1;
}

int ns_throw_key(ns_ctx *ctx, ns_exc_type type, const char *key, ...) {
    char buf[2048];
    va_list ap;
    va_start(ap, key);
    format_key_va(ctx, buf, sizeof buf, key, ap);
    va_end(ap);
    ns_throw(ctx, type, buf);
    return 1;
}

void ns_throw_value(ns_ctx *ctx, ns_exc_type type, const char *msg) {
    ns_throw(ctx, type, msg);
}

void ns_report(ns_ctx *ctx, ns_exc_type type, int line1based, const char *msg) {
    int line = line1based > 0 ? line1based : ctx->pc + 1;
    ns_status st = status_of_exc(type);
    ctx->had_error = 1;
    if (ctx->default_error) {
        write_default_error(ctx, st, line, msg ? msg : "");
    } else {
        ctx->cfg.error(ctx->cfg.io_user, st, line, msg ? msg : "");
    }
}

void ns_report_key(ns_ctx *ctx, ns_exc_type type, int line1based, const char *key, ...) {
    char buf[2048];
    va_list ap;
    va_start(ap, key);
    format_key_va(ctx, buf, sizeof buf, key, ap);
    va_end(ap);
    ns_report(ctx, type, line1based, buf);
}

/* M5：模块加载期错误（对齐 TS reportModuleError：格式 "[ERROR] 消息"，无行号/类型码） */
static void report_module_error_msg(ns_ctx *ctx, const char *msg) {
    ctx->had_error = 1;
    if (ctx->default_error) {
        char buf[2048];
        snprintf(buf, sizeof buf, "[ERROR] %s\n", msg ? msg : "");
        fputs(buf, stderr);
        fflush(stderr);
    } else {
        ctx->cfg.error(ctx->cfg.io_user, NS_ERR_MODULE, 0, msg ? msg : "");
    }
}

static void report_module_error_key(ns_ctx *ctx, const char *key, ...) {
    char buf[1536];
    va_list ap;
    va_start(ap, key);
    format_key_va(ctx, buf, sizeof buf, key, ap);
    va_end(ap);
    report_module_error_msg(ctx, buf);
}

static void report_unimpl(ns_ctx *ctx, const char *what) {
    char buf[256];
    snprintf(buf, sizeof buf, "M1 尚未实现: %s", what);
    ctx->had_error = 1;
    if (ctx->default_error) {
        write_default_error(ctx, NS_ERR_UNIMPLEMENTED, ctx->pc + 1, buf);
    } else {
        ctx->cfg.error(ctx->cfg.io_user, NS_ERR_UNIMPLEMENTED, ctx->pc + 1, buf);
    }
}

static void debug_log(ns_ctx *ctx, int level, const char *msg) {
    char line[65536];
    if (ctx->debug_level < level) return;
    snprintf(line, sizeof line, "[DEBUG %d] [Line %d] %s", level, ctx->pc + 1, msg);
    emit_line(ctx, line);
}

void ns_debug_log(ns_ctx *ctx, int level, const char *msg) {
    debug_log(ctx, level, msg);
}

/* dbg 消息格式化（ns_i18n_format → debug_log） */
static void dbg_msg(ns_ctx *ctx, int level, const char *key, ...) {
    char buf[4096];
    va_list ap;
    if (ctx->debug_level < level) return;
    va_start(ap, key);
    ns_i18n_vformat(ctx->cfg.lang, key, buf, sizeof buf, ap);
    va_end(ap);
    debug_log(ctx, level, buf);
}

void ns_debug_value_text(ns_ctx *ctx, const ns_value *v, char *buf, size_t cap, int quote_empty) {
    if (cap == 0) return;
    if (!v || v->kind == NS_VAL_UNDEFINED) {
        snprintf(buf, cap, "undefined");
        return;
    }
    if (v->kind == NS_VAL_STRING) {
        const char *s = ns_string_data(v->as.s);
        if ((!s || !s[0]) && quote_empty) snprintf(buf, cap, "\"\"");
        else snprintf(buf, cap, "%s", s ? s : "");
        return;
    }
    ns_value_to_text(ctx, v, buf, cap);
}

int ns_debug_expr_seen(ns_ctx *ctx, int line, const char *expr) {
    size_t i;
    if (!ctx || !expr) return 0;
    for (i = 0; i < ctx->n_dbg_exprs; i++) {
        if (ctx->dbg_exprs[i].line == line && strcmp(ctx->dbg_exprs[i].expr, expr) == 0) return 1;
    }
    return 0;
}

void ns_debug_expr_mark(ns_ctx *ctx, int line, const char *expr) {
    size_t n;
    if (!ctx || !expr || ns_debug_expr_seen(ctx, line, expr)) return;
    if (ctx->n_dbg_exprs >= ctx->cap_dbg_exprs) {
        size_t ncap = ctx->cap_dbg_exprs == 0 ? 16 : ctx->cap_dbg_exprs * 2;
        ns_dbg_expr *na =
            (ns_dbg_expr *)ns_alloc_mem(&ctx->alloc, sizeof(ns_dbg_expr) * ncap);
        if (!na) return;
        if (ctx->dbg_exprs && ctx->n_dbg_exprs > 0)
            memcpy(na, ctx->dbg_exprs, sizeof(ns_dbg_expr) * ctx->n_dbg_exprs);
        if (ctx->dbg_exprs) ns_free_mem(&ctx->alloc, ctx->dbg_exprs);
        ctx->dbg_exprs = na;
        ctx->cap_dbg_exprs = ncap;
    }
    n = strlen(expr) + 1;
    ctx->dbg_exprs[ctx->n_dbg_exprs].expr = (char *)ns_alloc_mem(&ctx->alloc, n);
    if (!ctx->dbg_exprs[ctx->n_dbg_exprs].expr) return;
    memcpy(ctx->dbg_exprs[ctx->n_dbg_exprs].expr, expr, n);
    ctx->dbg_exprs[ctx->n_dbg_exprs].line = line;
    ctx->n_dbg_exprs++;
}

/* ---- debug 对象/数组 dump（仿 Node util.inspect 风格） ---- */
static void sb_append(char *buf, size_t cap, size_t *len, const char *fmt, ...) {
    va_list ap;
    size_t n;
    if (*len >= cap) return;
    va_start(ap, fmt);
    vsnprintf(buf + *len, cap - *len, fmt, ap);
    va_end(ap);
    n = strlen(buf + *len);
    *len += n;
    if (*len >= cap) *len = cap - 1;
}

static void sb_js_str(char *buf, size_t cap, size_t *len, const char *s) {
    const char *p;
    sb_append(buf, cap, len, "'");
    if (!s) {
        sb_append(buf, cap, len, "undefined");
    } else {
        for (p = s; *p; p++) {
            if (*p == '\'') sb_append(buf, cap, len, "\\'");
            else if (*p == '\\') sb_append(buf, cap, len, "\\\\");
            else if (*p == '\n') sb_append(buf, cap, len, "\\n");
            else sb_append(buf, cap, len, "%c", *p);
        }
    }
    sb_append(buf, cap, len, "'");
}

static void sb_var_value(char *buf, size_t cap, size_t *len, ns_ctx *ctx, const char *name,
                         const ns_value *val) {
    (void)name;
    if (val->kind == NS_VAL_STRING) sb_js_str(buf, cap, len, ns_string_data(val->as.s));
    else if (val->kind == NS_VAL_BOOL) sb_append(buf, cap, len, "%s", val->as.b ? "true" : "false");
    else if (val->kind == NS_VAL_UNDEFINED) sb_append(buf, cap, len, "undefined");
    else {
        char vb[64];
        ns_value_to_text(ctx, val, vb, sizeof vb);
        sb_append(buf, cap, len, "%s", vb);
    }
}

/* 函数注册表 dump（对齐 util.inspect(FUNCTIONS)，深度 2：params 元素截断为 [Object]） */
static void dump_functions_table(ns_ctx *ctx, char *buf, size_t cap) {
    size_t len = 0;
    size_t i, j;
    (void)ctx;
    if (ctx->nfuncs == 0) {
        sb_append(buf, cap, &len, "{}");
        return;
    }
    sb_append(buf, cap, &len, "{\n");
    for (i = 0; i < ctx->nfuncs; i++) {
        const ns_func_info *f = &ctx->funcs[i];
        const char *nm = f->name ? f->name : "";
        int bare = nm[0] && (isalpha((unsigned char)nm[0]) || nm[0] == '_' || nm[0] == '$');
        const char *q;
        for (q = nm + 1; *q && bare; q++) {
            unsigned char c = (unsigned char)*q;
            if (!(isalnum(c) || c == '_' || c == '$')) bare = 0;
        }
        sb_append(buf, cap, &len, "  ");
        if (bare) sb_append(buf, cap, &len, "%s", nm);
        else sb_js_str(buf, cap, &len, nm);
        sb_append(buf, cap, &len, ": {\n    name: ");
        sb_js_str(buf, cap, &len, nm);
        sb_append(buf, cap, &len, ",\n    params: ");
        if (f->nparams == 0) {
            sb_append(buf, cap, &len, "[]");
        } else {
            sb_append(buf, cap, &len, "[ ");
            for (j = 0; j < f->nparams; j++) {
                if (j) sb_append(buf, cap, &len, ", ");
                sb_append(buf, cap, &len, "[Object]");
            }
            sb_append(buf, cap, &len, " ]");
        }
        sb_append(buf, cap, &len, ",\n    returnType: ");
        sb_js_str(buf, cap, &len, f->is_void ? "undefined" : ns_dtype_name(f->return_type));
        sb_append(buf, cap, &len,
                  ",\n    startLine: %d,\n    endLine: %d,\n    returnVarName: ",
                  f->start_line, f->end_line);
        if (f->return_var_name) sb_js_str(buf, cap, &len, f->return_var_name);
        else sb_append(buf, cap, &len, "undefined");
        if (f->return_type == NS_DT_ARRAY && f->return_array_elem != NS_DT_UNDEFINED) {
            sb_append(buf, cap, &len, ",\n    returnArrayElementType: ");
            sb_js_str(buf, cap, &len, ns_dtype_name(f->return_array_elem));
        }
        sb_append(buf, cap, &len, "\n  }%s\n", i + 1 < ctx->nfuncs ? "," : "");
    }
    sb_append(buf, cap, &len, "}");
}

/* 头部文案 + " " + FUNCTIONS dump（对齐 TS console.log 多参数拼接） */
static void log_functions_dump(ns_ctx *ctx, int level, const char *key) {
    char head[256];
    char *dump, *msg;
    size_t cap, hlen, dlen;
    if (ctx->debug_level < level) return;
    cap = 256 + ctx->nfuncs * 512 + 64;
    dump = (char *)ns_alloc_mem(&ctx->alloc, cap);
    if (!dump) return;
    dump[0] = '\0';
    dump_functions_table(ctx, dump, cap);
    ns_i18n_format(ctx->cfg.lang, key, head, sizeof head, NULL);
    hlen = strlen(head);
    dlen = strlen(dump);
    msg = (char *)ns_alloc_mem(&ctx->alloc, hlen + dlen + 2);
    if (!msg) {
        ns_free_mem(&ctx->alloc, dump);
        return;
    }
    memcpy(msg, head, hlen);
    msg[hlen] = ' ';
    memcpy(msg + hlen + 1, dump, dlen + 1);
    debug_log(ctx, level, msg);
    ns_free_mem(&ctx->alloc, dump);
    ns_free_mem(&ctx->alloc, msg);
}

/* 函数注册日志（对齐 TS ScopeManager.registerFunction） */
static void log_register_func(ns_ctx *ctx, const ns_func_info *f) {
    char status[128];
    if (ctx->debug_level < 2) return;
    ns_i18n_format(ctx->cfg.lang, f->end_line == -1 ? "dbg_func_incomplete" : "dbg_func_complete",
                   status, sizeof status, NULL);
    dbg_msg(ctx, 2, "dbg_register_func_status", "status", status, "name",
            f->name ? f->name : "", NULL);
    if (ctx->debug_level >= 3) {
        char sbuf[32], ebuf[64], lastline[64];
        snprintf(sbuf, sizeof sbuf, "%d", f->start_line + 1);
        ns_i18n_format(ctx->cfg.lang, "dbg_last_line", lastline, sizeof lastline, NULL);
        if (f->end_line == -1) snprintf(ebuf, sizeof ebuf, "%s", lastline);
        else snprintf(ebuf, sizeof ebuf, "%d", f->end_line + 1);
        dbg_msg(ctx, 3, "dbg_register_func_scope", "name", f->name ? f->name : "", "scopeStart",
                sbuf, "scopeEnd", ebuf, NULL);
    }
    log_functions_dump(ctx, 2, "dbg_current_registered_funcs");
}

/* 函数参数 JSON 数组（对齐 TS JSON.stringify(params)） */
static void params_json(const ns_func_info *f, char *buf, size_t cap) {
    size_t len = 0, i;
    sb_append(buf, cap, &len, "[");
    for (i = 0; i < f->nparams; i++) {
        const ns_func_param *pm = &f->params[i];
        if (i) sb_append(buf, cap, &len, ",");
        sb_append(buf, cap, &len, "{\"name\":\"%s\",\"type\":\"%s\",\"isMutable\":%s",
                  pm->name ? pm->name : "", ns_dtype_name(pm->type),
                  pm->is_mutable ? "true" : "false");
        if (pm->array_elem != NS_DT_UNDEFINED)
            sb_append(buf, cap, &len, ",\"arrayElementType\":\"%s\"",
                      ns_dtype_name(pm->array_elem));
        sb_append(buf, cap, &len, "}");
    }
    sb_append(buf, cap, &len, "]");
}

/* 局部声明计数（对齐 TS buildSlotSymbolTable 的 SLOT_DECLS 数量） */
static size_t count_slot_decls(ns_ctx *ctx) {
    size_t count = 0;
    int ml = 0;
    int n = (int)ctx->prog->line_count;
    int i;
    for (i = 0; i < n; i++) {
        const char *line = ctx->prog->lines[i].text;
        const char *p, *first_end;
        char first[32];
        size_t flen;
        if (strcmp(line, "///") == 0) {
            ml = !ml;
            continue;
        }
        if (ml || line[0] == '\0' || strncmp(line, "//", 2) == 0) continue;
        if (strcmp(line, ":end") != 0 && is_tag_syntax(line)) continue;
        if (line[0] == ':') {
            if (strcmp(line, ":end") != 0 && ns_line_is_func_def(line)) {
                const char *lp = strchr(line, '(');
                const char *arrow = strstr(line, "->");
                if (lp && arrow && arrow > lp) {
                    const char *rp = arrow;
                    while (rp > lp && ns_is_ws(rp[-1])) rp--;
                    if (rp > lp + 1 && rp[-1] == ')') {
                        const char *ps = lp + 1, *pe = rp - 1;
                        const char *q = arrow + 2;
                        /* 参数计数 */
                        while (ps < pe && ns_is_ws(*ps)) ps++;
                        while (pe > ps && ns_is_ws(pe[-1])) pe--;
                        if (pe > ps) {
                            const char *cur = ps;
                            while (cur <= pe) {
                                const char *comma = memchr(cur, ',', (size_t)(pe - cur));
                                const char *end = comma ? comma : pe;
                                const char *colon = memchr(cur, ':', (size_t)(end - cur));
                                if (colon && colon < end) {
                                    const char *ns0 = cur, *ns1 = colon;
                                    while (ns0 < ns1 && ns_is_ws(*ns0)) ns0++;
                                    while (ns1 > ns0 && ns_is_ws(ns1[-1])) ns1--;
                                    if (ns1 - ns0 > 4 && strncmp(ns0, "mut ", 4) == 0) {
                                        ns0 += 4;
                                        while (ns0 < ns1 && ns_is_ws(*ns0)) ns0++;
                                    }
                                    if (ns1 > ns0) count++;
                                }
                                if (!comma) break;
                                cur = comma + 1;
                            }
                        }
                        /* 返回值变量（:void 不计，其余有返回值变量名才计） */
                        while (*q && ns_is_ws(*q)) q++;
                        {
                            const char *re = q + strlen(q);
                            while (re > q && ns_is_ws(re[-1])) re--;
                            if (re > q && !(re - q == 5 && strncmp(q, ":void", 5) == 0)) count++;
                        }
                    }
                }
            }
            continue;
        }
        first_end = line;
        while (*first_end && !ns_is_ws(*first_end)) first_end++;
        flen = (size_t)(first_end - line);
        if (flen >= sizeof first) flen = sizeof first - 1;
        memcpy(first, line, flen);
        first[flen] = '\0';
        if (strcmp(first, "for") == 0) {
            const char *q = line + 3;
            while (*q && ns_is_ws(*q)) q++;
            if (*q == '(') q++;
            if (strncmp(q, "local", 5) == 0 && ns_is_ws(q[5])) {
                const char *nm = q + 5;
                while (*nm && ns_is_ws(*nm)) nm++;
                if ((*nm >= 'a' && *nm <= 'z') || (*nm >= 'A' && *nm <= 'Z') || *nm == '_') {
                    const char *e = nm;
                    while (is_ascii_alnum_(*e)) e++;
                    if (*e == ':') count++;
                }
            }
            continue;
        }
        if (strcmp(first, "local") == 0) {
            const char *d = line + 5;
            const char *nm;
            while (*d && ns_is_ws(*d)) d++;
            if (strncmp(d, "const ", 6) == 0) {
                d += 6;
                while (*d && ns_is_ws(*d)) d++;
            }
            if (strncmp(d, "array ", 6) == 0) d += 6;
            while (*d && ns_is_ws(*d)) d++;
            nm = d;
            if (!((*nm >= 'a' && *nm <= 'z') || (*nm >= 'A' && *nm <= 'Z') || *nm == '_')) {
                p = NULL;
            } else {
                p = nm;
                while (is_ascii_alnum_(*p)) p++;
            }
            if (p && (*p == ':' || *p == '[')) count++;
        }
    }
    return count;
}

static void log_slot_table_built(ns_ctx *ctx) {
    char numbuf[32];
    if (ctx->debug_level < 1) return;
    snprintf(numbuf, sizeof numbuf, "%lu", (unsigned long)count_slot_decls(ctx));
    dbg_msg(ctx, 1, "dbg_slot_table_built", "count", numbuf, NULL);
}

/* 函数信息 dump（对齐 util.inspect(FunctionInfo)，默认 compact=3：字段 >3 的对象换行） */
static void dump_func_info(ns_ctx *ctx, const ns_func_info *f, char *buf, size_t cap) {
    size_t len = 0;
    (void)ctx;
    size_t i;
    sb_append(buf, cap, &len, "{\n  name: ");
    sb_js_str(buf, cap, &len, f->name ? f->name : "");
    sb_append(buf, cap, &len, ",\n  params: ");
    if (f->nparams == 0) {
        sb_append(buf, cap, &len, "[]");
    } else {
        sb_append(buf, cap, &len, "[\n");
        for (i = 0; i < f->nparams; i++) {
            const ns_func_param *pm = &f->params[i];
            int has_elem = (pm->array_elem != NS_DT_UNDEFINED);
            if (has_elem) {
                sb_append(buf, cap, &len, "    {\n      name: ");
                sb_js_str(buf, cap, &len, pm->name ? pm->name : "");
                sb_append(buf, cap, &len, ",\n      type: ");
                sb_js_str(buf, cap, &len, ns_dtype_name(pm->type));
                sb_append(buf, cap, &len, ",\n      isMutable: %s,\n      arrayElementType: ",
                          pm->is_mutable ? "true" : "false");
                sb_js_str(buf, cap, &len, ns_dtype_name(pm->array_elem));
                sb_append(buf, cap, &len, "\n    }%s\n", i + 1 < f->nparams ? "," : "");
            } else {
                sb_append(buf, cap, &len, "    { name: ");
                sb_js_str(buf, cap, &len, pm->name ? pm->name : "");
                sb_append(buf, cap, &len, ", type: ");
                sb_js_str(buf, cap, &len, ns_dtype_name(pm->type));
                sb_append(buf, cap, &len, ", isMutable: %s }%s\n", pm->is_mutable ? "true" : "false",
                          i + 1 < f->nparams ? "," : "");
            }
        }
        sb_append(buf, cap, &len, "  ]");
    }
    sb_append(buf, cap, &len, ",\n  returnType: ");
    sb_js_str(buf, cap, &len, f->is_void ? "undefined" : ns_dtype_name(f->return_type));
    sb_append(buf, cap, &len, ",\n  startLine: %d,\n  endLine: %d,\n  returnVarName: ",
              f->start_line, f->end_line);
    if (f->return_var_name) sb_js_str(buf, cap, &len, f->return_var_name);
    else sb_append(buf, cap, &len, "undefined");
    if (f->return_type == NS_DT_ARRAY && f->return_array_elem != NS_DT_UNDEFINED) {
        sb_append(buf, cap, &len, ",\n  returnArrayElementType: ");
        sb_js_str(buf, cap, &len, ns_dtype_name(f->return_array_elem));
    }
    sb_append(buf, cap, &len, "\n}");
}

/* util.inspect(Variable) 的数组附加字段 */
static void sb_array_extra(ns_ctx *ctx, char *buf, size_t cap, size_t *len, const ns_var *v) {
    size_t n, i;
    (void)ctx;
    if (v->type != NS_DT_ARRAY) return;
    n = (v->value.kind == NS_VAL_ARRAY) ? ns_array_len(&v->value) : 0;
    sb_append(buf, cap, len, ",\n    arrayLength: %lu,\n    arrayElementType: ",
              (unsigned long)n);
    if (v->value.kind == NS_VAL_ARRAY)
        sb_js_str(buf, cap, len, ns_dtype_name(ns_array_elem_type(&v->value)));
    else
        sb_js_str(buf, cap, len, "undefined");
    sb_append(buf, cap, len, ",\n    arrayElements: ");
    if (n == 0) {
        sb_append(buf, cap, len, "[]");
    } else {
        sb_append(buf, cap, len, "[ ");
        for (i = 0; i < n; i++) {
            if (i) sb_append(buf, cap, len, ", ");
            sb_append(buf, cap, len, "[Object]");
        }
        sb_append(buf, cap, len, " ]");
    }
}

/* 局部变量表 dump（空表对齐 `[]`；非空按 Variable 对象形状） */
static void dump_local_vars(ns_ctx *ctx, char *buf, size_t cap) {
    size_t len = 0;
    size_t i;
    if (ctx->nlocals == 0) {
        sb_append(buf, cap, &len, "[]");
        return;
    }
    sb_append(buf, cap, &len, "[\n");
    for (i = 0; i < ctx->nlocals; i++) {
        const ns_var *v = &ctx->locals[i];
        sb_append(buf, cap, &len, "  {\n    name: ");
        sb_js_str(buf, cap, &len, v->name ? v->name : "");
        sb_append(buf, cap, &len, ",\n    value: ");
        if (v->type == NS_DT_ARRAY)
            sb_js_str(buf, cap, &len, "请使用arrayElements属性访问数组元素");
        else
            sb_var_value(buf, cap, &len, ctx, v->name, &v->value);
        sb_append(buf, cap, &len, ",\n    type: ");
        sb_js_str(buf, cap, &len, ns_dtype_name(v->type));
        sb_append(buf, cap, &len,
                  ",\n    isGlobal: %s,\n    isConst: %s,\n    startLine: %d,\n    endLine: %d,\n"
                  "    frameId: %d",
                  v->is_global ? "true" : "false", v->is_const ? "true" : "false",
                  v->start_line, v->end_line, v->frame_id);
        sb_array_extra(ctx, buf, cap, &len, v);
        sb_append(buf, cap, &len, "\n  }%s\n", i + 1 < ctx->nlocals ? "," : "");
    }
    sb_append(buf, cap, &len, "]");
}

/* 全局变量表 dump（对齐 util.inspect(GLOBAL_VARS)） */
static void dump_global_vars(ns_ctx *ctx, char *buf, size_t cap) {
    size_t len = 0;
    size_t i;
    if (ctx->nglobals == 0) {
        sb_append(buf, cap, &len, "{}");
        return;
    }
    sb_append(buf, cap, &len, "{\n");
    for (i = 0; i < ctx->nglobals; i++) {
        const ns_var *v = &ctx->globals[i];
        const char *nm = v->name ? v->name : "";
        int bare = nm[0] && (isalpha((unsigned char)nm[0]) || nm[0] == '_' || nm[0] == '$');
        {
            const char *q;
            for (q = nm + 1; *q && bare; q++) {
                unsigned char c = (unsigned char)*q;
                if (!(isalnum(c) || c == '_' || c == '$')) bare = 0;
            }
        }
        sb_append(buf, cap, &len, "  ");
        if (bare)
            sb_append(buf, cap, &len, nm);
        else
            sb_js_str(buf, cap, &len, nm);
        sb_append(buf, cap, &len, ": {\n    name: ");
        sb_js_str(buf, cap, &len, v->name ? v->name : "");
        sb_append(buf, cap, &len, ",\n    value: ");
        if (v->type == NS_DT_ARRAY)
            sb_js_str(buf, cap, &len, "请使用arrayElements属性访问数组元素");
        else
            sb_var_value(buf, cap, &len, ctx, v->name, &v->value);
        sb_append(buf, cap, &len, ",\n    type: ");
        sb_js_str(buf, cap, &len, ns_dtype_name(v->type));
        sb_append(buf, cap, &len,
                  ",\n    isGlobal: %s,\n    isConst: %s,\n    startLine: %d,\n    endLine: %d,\n"
                  "    frameId: undefined",
                  v->is_global ? "true" : "false", v->is_const ? "true" : "false",
                  v->start_line, v->end_line);
        sb_array_extra(ctx, buf, cap, &len, v);
        sb_append(buf, cap, &len, "\n  }%s\n", i + 1 < ctx->nglobals ? "," : "");
    }
    sb_append(buf, cap, &len, "}");
}

void ns_debug_dump_local_table(ns_ctx *ctx) {
    char *buf, msg[8192], head[256];
    buf = (char *)ns_alloc_mem(&ctx->alloc, 8192);
    if (!buf) return;
    buf[0] = '\0';
    dump_local_vars(ctx, buf, 8192);
    ns_i18n_format(ctx->cfg.lang, "dbg_local_var_details", head, sizeof head, NULL);
    snprintf(msg, sizeof msg, "%s %s", head, buf);
    ns_debug_log(ctx, 2, msg);
    ns_free_mem(&ctx->alloc, buf);
}

void ns_debug_dump_global_table(ns_ctx *ctx) {
    char *buf, msg[8192], head[256];
    buf = (char *)ns_alloc_mem(&ctx->alloc, 8192);
    if (!buf) return;
    buf[0] = '\0';
    dump_global_vars(ctx, buf, 8192);
    ns_i18n_format(ctx->cfg.lang, "dbg_global_var_details", head, sizeof head, NULL);
    snprintf(msg, sizeof msg, "%s %s", head, buf);
    ns_debug_log(ctx, 2, msg);
    ns_free_mem(&ctx->alloc, buf);
}

static int has_global_prefix(const char *s);
static uint64_t str_hash64(const char *s);
static int fast_streq(const char *a, const char *b);

/* 数组变量查找（对齐 TS getVariable(name, line, true, isGlobal) 的全部 debug 日志与模块帧过滤） */
ns_var *ns_get_array_var_logged(ns_ctx *ctx, const char *vname, int line, int is_global) {
    char lbuf[32];
    const char *pname = vname ? vname : "";
    const char *name;
    size_t i;
    lbuf[0] = '\0';
    if (ctx->debug_level >= 1) snprintf(lbuf, sizeof lbuf, "%d", line + 1);
    if (ctx->debug_level >= 2) {
        char msg[2048], cbuf[64], local_info[128];
        ns_i18n_format(ctx->cfg.lang, "dbg_lookup_var", msg, sizeof msg, "scope",
                       is_global ? "全局" : "", "kind", "数组", "name", pname, "line", lbuf, NULL);
        ns_debug_log(ctx, 2, msg);
        if (is_global) {
            local_info[0] = '\0';
        } else {
            snprintf(cbuf, sizeof cbuf, "%d", (int)ctx->nlocals);
            ns_i18n_format(ctx->cfg.lang, "dbg_local_var_count_prefix", local_info,
                           sizeof local_info, "count", cbuf, NULL);
        }
        snprintf(cbuf, sizeof cbuf, "%d", (int)ctx->nglobals);
        ns_i18n_format(ctx->cfg.lang, "dbg_var_counts", msg, sizeof msg, "localInfo", local_info,
                       "globalCount", cbuf, NULL);
        ns_debug_log(ctx, 2, msg);
    }
    name = pname;
    if (is_global && has_global_prefix(name)) name += 7;
    if (!is_global) {
        uint64_t lh = str_hash64(name);
        for (i = ctx->nlocals; i > 0; i--) {
            ns_var *lv = &ctx->locals[i - 1];
            int in_scope = (line >= lv->start_line && (line <= lv->end_line || lv->end_line == -1));
            if (ctx->current_module && lv->owner != ctx->current_module) continue;
            if (ctx->debug_level >= 3) {
                char msg[1024], sbuf[32], ebuf[16];
                snprintf(sbuf, sizeof sbuf, "%d", lv->start_line + 1);
                if (lv->end_line == -1) snprintf(ebuf, sizeof ebuf, "%s", "末行");
                else snprintf(ebuf, sizeof ebuf, "%d", lv->end_line + 1);
                ns_i18n_format(ctx->cfg.lang, "dbg_check_var_scope", msg, sizeof msg, "name", lv->name,
                               "arraySuffix", lv->type == NS_DT_ARRAY ? " (数组) " : "",
                               "scopeStart", sbuf, "scopeEnd", ebuf, "currentLine", lbuf, "inScope",
                               in_scope ? "true" : "false", NULL);
                ns_debug_log(ctx, 3, msg);
            }
            if (lv->name_hash == lh && fast_streq(lv->name, name) && in_scope) {
                if (ctx->debug_level >= 1) {
                    char vbuf[256], msg[2048];
                    if (lv->type == NS_DT_ARRAY)
                        snprintf(vbuf, sizeof vbuf, "请使用arrayElements属性访问数组元素");
                    else
                        ns_debug_value_text(ctx, &lv->value, vbuf, sizeof vbuf, 0);
                    ns_i18n_format(ctx->cfg.lang, "dbg_get_var_local", msg, sizeof msg, "kind", "数组",
                                   "name", name, "value", vbuf, "type", ns_dtype_name(lv->type),
                                   "line", lbuf, NULL);
                    ns_debug_log(ctx, 1, msg);
                }
                return lv;
            }
        }
        if (ctx->debug_level >= 2) ns_debug_dump_local_table(ctx);
    }
    if (ctx->debug_level >= 2) ns_debug_dump_global_table(ctx);
    {
        ns_var *g = ns_find_global(ctx, name);
        if (g) {
            if (ctx->debug_level >= 1) {
                char msg[2048], scope_info[128], lb[32];
                if (g->type == NS_DT_ARRAY)
                    snprintf(lb, sizeof lb, "%ld", (long)ns_array_len(&g->value));
                else
                    snprintf(lb, sizeof lb, "undefined");
                ns_i18n_format(ctx->cfg.lang, "dbg_global_len", scope_info, sizeof scope_info, "len",
                               lb, NULL);
                ns_i18n_format(ctx->cfg.lang, "dbg_get_var_global", msg, sizeof msg, "kind", "数组",
                               "name", name, "scopeInfo", scope_info, "type", ns_dtype_name(g->type),
                               "line", lbuf, NULL);
                ns_debug_log(ctx, 1, msg);
            }
            return g;
        }
    }
    if (ctx->debug_level >= 1) {
        char msg[2048];
        ns_i18n_format(ctx->cfg.lang, "dbg_warn_var_undefined", msg, sizeof msg, "name", name,
                       "line", lbuf, NULL);
        ns_debug_log(ctx, 1, msg);
    }
    return NULL;
}

/* 返回值池 dump（对齐 util.inspect(returnPool)） */
static void dump_return_pool(ns_ctx *ctx, char *buf, size_t cap) {
    size_t len = 0, i, j;
    if (ctx->nreturns == 0) {
        sb_append(buf, cap, &len, "{}");
        return;
    }
    sb_append(buf, cap, &len, "{ ");
    i = 0;
    while (i < ctx->nreturns) {
        const char *fn = ctx->returns[i].func_name;
        int first_var = 1;
        if (i > 0) sb_append(buf, cap, &len, ", ");
        sb_append(buf, cap, &len, "%s: { ", fn);
        for (j = i; j < ctx->nreturns; j++) {
            if (strcmp(ctx->returns[j].func_name, fn) != 0) continue;
            if (!first_var) sb_append(buf, cap, &len, ", ");
            sb_append(buf, cap, &len, "%s: ", ctx->returns[j].var_name);
            sb_var_value(buf, cap, &len, ctx, ctx->returns[j].var_name, &ctx->returns[j].value);
            first_var = 0;
        }
        sb_append(buf, cap, &len, " }");
        while (i < ctx->nreturns && strcmp(ctx->returns[i].func_name, fn) == 0) i++;
    }
    sb_append(buf, cap, &len, " }");
}

static void log_return_pool(ns_ctx *ctx) {
    char head[256], *dump, *buf;
    size_t cap = 1024 + ctx->nreturns * 128;
    if (ctx->debug_level < 2) return;
    dump = (char *)ns_alloc_mem(&ctx->alloc, cap);
    buf = (char *)ns_alloc_mem(&ctx->alloc, cap + 512);
    if (!dump || !buf) {
        if (dump) ns_free_mem(&ctx->alloc, dump);
        if (buf) ns_free_mem(&ctx->alloc, buf);
        return;
    }
    dump[0] = '\0';
    dump_return_pool(ctx, dump, cap);
    ns_i18n_format(ctx->cfg.lang, "dbg_return_pool", head, sizeof head, NULL);
    snprintf(buf, cap + 512, "%s %s", head, dump);
    debug_log(ctx, 2, buf);
    ns_free_mem(&ctx->alloc, dump);
    ns_free_mem(&ctx->alloc, buf);
}

/* 控制流栈 dump（function 帧按 TS 控制流块 8 字段） */
static void dump_control_flow_stack(ns_ctx *ctx, char *buf, size_t cap) {
    size_t len = 0;
    size_t i;
    if (ctx->ncfs == 0) {
        sb_append(buf, cap, &len, "[]");
        return;
    }
    sb_append(buf, cap, &len, "[\n");
    for (i = 0; i < ctx->ncfs; i++) {
        const ns_cf_block *b = &ctx->cfs[i];
        if (b->kind == NS_CF_FUNCTION) {
            sb_append(buf, cap, &len,
                      "  {\n    type: 'function',\n    funcName: ");
            sb_js_str(buf, cap, &len, b->func_name ? b->func_name : "");
            sb_append(buf, cap, &len,
                      ",\n    startLine: %d,\n    endLine: %d,\n    callFrom: %d,\n"
                      "    returnVarName: ",
                      b->func_start, b->func_end, b->call_from);
            if (b->return_var_name) sb_js_str(buf, cap, &len, b->return_var_name);
            else sb_append(buf, cap, &len, "undefined");
            sb_append(buf, cap, &len, ",\n    frameId: %d,\n    frameVarStart: %d\n  }%s\n",
                      b->frame_id, b->frame_var_start, i + 1 < ctx->ncfs ? "," : "");
        } else {
            const char *tn = b->kind == NS_CF_IF ? "if"
                             : b->kind == NS_CF_WHILE ? "while"
                             : b->kind == NS_CF_FOR ? "for"
                             : b->kind == NS_CF_SWITCH ? "switch"
                             : b->kind == NS_CF_TRY ? "try"
                             : "block";
            sb_append(buf, cap, &len, "  {\n    type: '%s'\n  }%s\n", tn,
                      i + 1 < ctx->ncfs ? "," : "");
        }
    }
    sb_append(buf, cap, &len, "]");
}

/* 调用实参数组 dump（对齐 util.inspect(args)：数组形参显示 { mode, name } 对象） */
static void dump_call_args(ns_ctx *ctx, const ns_func_info *func, const ns_value *vals,
                           const int *arg_modes, char **arg_names, size_t n, char *buf,
                           size_t cap) {
    size_t len = 0;
    size_t i;
    if (n == 0) {
        sb_append(buf, cap, &len, "[]");
        return;
    }
    sb_append(buf, cap, &len, "[ ");
    for (i = 0; i < n; i++) {
        if (i > 0) sb_append(buf, cap, &len, ", ");
        if (func && i < func->nparams && func->params[i].type == NS_DT_ARRAY) {
            const char *m = arg_modes[i] == 1 ? "mut"
                            : arg_modes[i] == 2 ? "copy"
                            : arg_modes[i] == 3 ? "literal" : "ref";
            sb_append(buf, cap, &len, "{ mode: ");
            sb_js_str(buf, cap, &len, m);
            sb_append(buf, cap, &len, ", name: ");
            sb_js_str(buf, cap, &len, arg_names[i] ? arg_names[i] : "");
            sb_append(buf, cap, &len, " }");
        } else {
            sb_var_value(buf, cap, &len, ctx, "", &vals[i]);
        }
    }
    sb_append(buf, cap, &len, " ]");
}

/* ===================== 销毁 / 运行期状态 ===================== */

static void var_dispose(ns_ctx *ctx, ns_var *v) {
    if (v->name && !v->name_borrowed) ns_free_mem(&ctx->alloc, v->name);
    ns_release(&v->value);
}

static void cf_dispose(ns_ctx *ctx, ns_cf_block *b) {
    if (b->update_expr) ns_free_mem(&ctx->alloc, b->update_expr);
    if (b->var_name) ns_free_mem(&ctx->alloc, b->var_name);
    if (b->func_name && !b->func_name_borrowed) ns_free_mem(&ctx->alloc, b->func_name);
    if (b->return_var_name && !b->return_var_name_borrowed)
        ns_free_mem(&ctx->alloc, b->return_var_name);
    ns_release(&b->switch_cond);
}

static void func_info_dispose(ns_ctx *ctx, ns_func_info *f) {
    size_t i;
    if (f->name) ns_free_mem(&ctx->alloc, f->name);
    if (f->return_var_name) ns_free_mem(&ctx->alloc, f->return_var_name);
    for (i = 0; i < f->nparams; i++) {
        if (f->params[i].name) ns_free_mem(&ctx->alloc, f->params[i].name);
    }
    if (f->params) ns_free_mem(&ctx->alloc, f->params);
    memset(f, 0, sizeof *f);
}

static void free_all_funcs(ns_ctx *ctx) {
    size_t i;
    for (i = 0; i < ctx->nfuncs; i++) func_info_dispose(ctx, &ctx->funcs[i]);
    if (ctx->funcs) ns_free_mem(&ctx->alloc, ctx->funcs);
    ctx->funcs = NULL;
    ctx->nfuncs = ctx->cap_funcs = 0;
}

static void free_host_funcs(ns_ctx *ctx) {
    size_t i;
    for (i = 0; i < ctx->n_host_funcs; i++) {
        if (ctx->host_funcs[i].full_name) ns_free_mem(&ctx->alloc, ctx->host_funcs[i].full_name);
    }
    if (ctx->host_funcs) ns_free_mem(&ctx->alloc, ctx->host_funcs);
    ctx->host_funcs = NULL;
    ctx->n_host_funcs = ctx->cap_host_funcs = 0;
}

static void module_free_one(ns_ctx *ctx, ns_module *m) {
    size_t i;
    if (!m) return;
    if (m->prog) ns_program_free(m->prog);
    for (i = 0; i < m->nglobals; i++) var_dispose(ctx, &m->globals[i]);
    if (m->globals) ns_free_mem(&ctx->alloc, m->globals);
    for (i = 0; i < m->nfuncs; i++) func_info_dispose(ctx, &m->funcs[i]);
    if (m->funcs) ns_free_mem(&ctx->alloc, m->funcs);
    for (i = 0; i < m->nreturns; i++) {
        if (m->returns[i].func_name) ns_free_mem(&ctx->alloc, m->returns[i].func_name);
        if (m->returns[i].var_name) ns_free_mem(&ctx->alloc, m->returns[i].var_name);
        ns_release(&m->returns[i].value);
    }
    if (m->returns) ns_free_mem(&ctx->alloc, m->returns);
    for (i = 0; i < m->nuses; i++) {
        if (m->uses[i].obj_name) ns_free_mem(&ctx->alloc, m->uses[i].obj_name);
    }
    if (m->uses) ns_free_mem(&ctx->alloc, m->uses);
    if (m->key) ns_free_mem(&ctx->alloc, m->key);
    if (m->source) ns_free_mem(&ctx->alloc, m->source);
    if (m->pkg) ns_free_mem(&ctx->alloc, m->pkg);
    if (m->module) ns_free_mem(&ctx->alloc, m->module);
    if (m->obj_name) ns_free_mem(&ctx->alloc, m->obj_name);
    if (m->path) ns_free_mem(&ctx->alloc, m->path);
    ns_free_mem(&ctx->alloc, m);
}

static void free_all_modules(ns_ctx *ctx) {
    size_t i;
    for (i = 0; i < ctx->nmodules; i++) module_free_one(ctx, ctx->modules[i]);
    if (ctx->modules) ns_free_mem(&ctx->alloc, ctx->modules);
    ctx->modules = NULL;
    ctx->nmodules = ctx->cap_modules = 0;
    for (i = 0; i < ctx->nprogram_uses; i++) {
        if (ctx->program_uses[i].obj_name) ns_free_mem(&ctx->alloc, ctx->program_uses[i].obj_name);
    }
    if (ctx->program_uses) ns_free_mem(&ctx->alloc, ctx->program_uses);
    ctx->program_uses = NULL;
    ctx->nprogram_uses = ctx->cap_program_uses = 0;
    ctx->module_system_ready = 0;
    ctx->module_load_failed = 0;
    ctx->current_module = NULL;
    ctx->module_output_ctx = NULL;
    ctx->has_frame_owner_override = 0;
    ctx->frame_owner_override = NULL;
}

static void call_cache_clear(ns_ctx *ctx) {
    size_t i, k;
    for (i = 0; i < ctx->n_call_cache; i++) {
        ns_call_cache_entry *e = &ctx->call_cache[i];
        if (e->name) ns_free_mem(&ctx->alloc, e->name);
        if (e->args_str) ns_free_mem(&ctx->alloc, e->args_str);
        if (e->result_var) ns_free_mem(&ctx->alloc, e->result_var);
        if (e->parts) {
            for (k = 0; k < e->nparts; k++) {
                if (e->parts[k]) ns_free_mem(&ctx->alloc, e->parts[k]);
            }
            ns_free_mem(&ctx->alloc, e->parts);
        }
    }
    if (ctx->call_cache) ns_free_mem(&ctx->alloc, ctx->call_cache);
    ctx->call_cache = NULL;
    ctx->n_call_cache = ctx->cap_call_cache = 0;
}

static void runtime_free(ns_ctx *ctx) {
    size_t i;
    for (i = 0; i < ctx->nglobals; i++) var_dispose(ctx, &ctx->globals[i]);
    for (i = 0; i < ctx->nlocals; i++) var_dispose(ctx, &ctx->locals[i]);
    for (i = 0; i < ctx->ncfs; i++) cf_dispose(ctx, &ctx->cfs[i]);
    for (i = 0; i < ctx->nbroken; i++) cf_dispose(ctx, &ctx->broken[i]);
    if (ctx->globals) ns_free_mem(&ctx->alloc, ctx->globals);
    if (ctx->locals) ns_free_mem(&ctx->alloc, ctx->locals);
    if (ctx->cfs) ns_free_mem(&ctx->alloc, ctx->cfs);
    if (ctx->broken) ns_free_mem(&ctx->alloc, ctx->broken);
    ctx->globals = NULL;
    ctx->locals = NULL;
    ctx->cfs = NULL;
    ctx->broken = NULL;
    ctx->nglobals = ctx->cap_globals = 0;
    ctx->nlocals = ctx->cap_locals = 0;
    ctx->ncfs = ctx->cap_cfs = 0;
    ctx->n_for_blocks = 0;
    ctx->nbroken = ctx->cap_broken = 0;
    if (ctx->exc_msg) {
        ns_free_mem(&ctx->alloc, ctx->exc_msg);
        ctx->exc_msg = NULL;
    }
    for (i = 0; i < ctx->n_exc; i++) {
        if (ctx->exc_stack[i].message) ns_free_mem(&ctx->alloc, ctx->exc_stack[i].message);
    }
    if (ctx->exc_stack) ns_free_mem(&ctx->alloc, ctx->exc_stack);
    ctx->exc_stack = NULL;
    ctx->n_exc = ctx->cap_exc = 0;
    if (ctx->pending_msg) {
        ns_free_mem(&ctx->alloc, ctx->pending_msg);
        ctx->pending_msg = NULL;
    }
    ctx->has_pending = 0;
    ctx->pending_type = NS_EXC_NONE;
    ctx->pending_line = 0;
    for (i = 0; i < ctx->nreturns; i++) {
        if (ctx->returns[i].func_name) ns_free_mem(&ctx->alloc, ctx->returns[i].func_name);
        if (ctx->returns[i].var_name) ns_free_mem(&ctx->alloc, ctx->returns[i].var_name);
        ns_release(&ctx->returns[i].value);
    }
    if (ctx->returns) ns_free_mem(&ctx->alloc, ctx->returns);
    ctx->returns = NULL;
    ctx->nreturns = ctx->cap_returns = 0;
    for (i = 0; i < ctx->n_dbg_exprs; i++) {
        if (ctx->dbg_exprs[i].expr) ns_free_mem(&ctx->alloc, ctx->dbg_exprs[i].expr);
    }
    if (ctx->dbg_exprs) ns_free_mem(&ctx->alloc, ctx->dbg_exprs);
    ctx->dbg_exprs = NULL;
    ctx->n_dbg_exprs = ctx->cap_dbg_exprs = 0;
    ns_expr_cache_clear(ctx);
    call_cache_clear(ctx);
    free_all_funcs(ctx);
    free_all_modules(ctx);
    ns_release(&ctx->host_ret);
    ctx->host_ret = ns_value_undefined();
    ctx->host_ret_set = 0;
    ctx->has_run = 0;
    ctx->call_frame_id = 0;
    ctx->exc_type = NS_EXC_NONE;
    ctx->pc = 0;
    ctx->multiline_comment = 0;
    ctx->for_update_var = NULL;
    ctx->had_error = 0;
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
    if (!cfg.alloc || !cfg.free) return NULL;
    if (!cfg.output) cfg.output = default_output;
    {
        int use_default_error = 0;
        if (!cfg.error) {
            cfg.error = default_error;
            use_default_error = 1;
        }
        ctx = (ns_ctx *)cfg.alloc(cfg.alloc_user, sizeof *ctx);
        if (!ctx) return NULL;
        memset(ctx, 0, sizeof *ctx);
        ctx->alloc.alloc = cfg.alloc;
        ctx->alloc.free = cfg.free;
        ctx->alloc.user = cfg.alloc_user;
        ctx->cfg = cfg;
        ctx->default_error = use_default_error;
    }
    ctx->debug_level = cfg.debug;
    ctx->pc = 0;
    return ctx;
}

void ns_destroy(ns_ctx *ctx) {
    ns_allocator alloc;
    if (!ctx) return;
    alloc = ctx->alloc;
    runtime_free(ctx);
    free_host_funcs(ctx);
    if (ctx->prog) ns_program_free(ctx->prog);
    if (ctx->current_file) ns_free_mem(&alloc, ctx->current_file);
    ns_free_mem(&alloc, ctx);
}

/* ===================== 变量 / 作用域 ===================== */

static char *xstrdup(ns_ctx *ctx, const char *s) {
    size_t n = strlen(s) + 1;
    char *p = (char *)ns_alloc_mem(&ctx->alloc, n);
    if (p) memcpy(p, s, n);
    return p;
}

static uint64_t str_hash64(const char *s) {
    uint64_t h = 1469598103934665603ULL;
    while (*s) {
        h ^= (unsigned char)*s++;
        h *= 1099511628211ULL;
    }
    return h;
}

static int fast_streq(const char *a, const char *b) {
    for (;;) {
        unsigned char ca = (unsigned char)*a;
        unsigned char cb = (unsigned char)*b;
        if (ca != cb) return 0;
        if (!ca) return 1;
        a++;
        b++;
    }
}

ns_var *ns_find_global(ns_ctx *ctx, const char *name) {
    size_t i;
    uint64_t h = str_hash64(name);
    for (i = ctx->nglobals; i > 0; i--) {
        ns_var *v = &ctx->globals[i - 1];
        if (v->name_hash == h && fast_streq(v->name, name)) return v;
    }
    return NULL;
}

int ns_var_in_scope(const ns_var *v, int line) {
    return line >= v->start_line && (line <= v->end_line || v->end_line == -1);
}

ns_var *ns_get_var_info(ns_ctx *ctx, const char *name, int line, int is_global) {
    size_t i;
    if (!is_global) {
        uint64_t h = str_hash64(name);
        for (i = ctx->nlocals; i > 0; i--) {
            ns_var *v = &ctx->locals[i - 1];
            if (ctx->current_module && v->owner != ctx->current_module) continue;
            if (v->name_hash == h && fast_streq(v->name, name) && ns_var_in_scope(v, line)) return v;
        }
    }
    return ns_find_global(ctx, name);
}

static void format_scope_bounds(const ns_var *v, char *sbuf, size_t scap, char *ebuf,
                                size_t ecap) {
    snprintf(sbuf, scap, "%d", v->start_line + 1);
    if (v->end_line == -1) snprintf(ebuf, ecap, "%s", "末行");
    else snprintf(ebuf, ecap, "%d", v->end_line + 1);
}

/* ScopeManager.getVariableInfo 的可观测日志版（TS 语义：日志后再剥 global. 前缀） */
static ns_var *get_variable_info_logged(ns_ctx *ctx, const char *vname, int line,
                                        int is_global) {
    char name[256];
    char lbuf[32];
    size_t i;
    const char *pname = vname ? vname : "";
    lbuf[0] = '\0';
    if (ctx->debug_level >= 1) {
        snprintf(lbuf, sizeof lbuf, "%d", line + 1);
        dbg_msg(ctx, 2, "dbg_lookup_var_info", "scope", is_global ? "全局" : "", "name", pname,
                "line", lbuf, NULL);
    }
    snprintf(name, sizeof name, "%s", pname);
    if (is_global && strncmp(name, "global.", 7) == 0) memmove(name, name + 7, strlen(name + 7) + 1);
    if (!is_global) {
        for (i = ctx->nlocals; i > 0; i--) {
            ns_var *v = &ctx->locals[i - 1];
            if (ctx->current_module && v->owner != ctx->current_module) continue;
            if (strcmp(v->name, name) == 0 && ns_var_in_scope(v, line)) {
                if (ctx->debug_level >= 1) {
                    char vbuf[128], sbuf[32], ebuf[16];
                    if (v->type == NS_DT_ARRAY)
                        snprintf(vbuf, sizeof vbuf, "请使用arrayElements属性访问数组元素");
                    else
                        ns_debug_value_text(ctx, &v->value, vbuf, sizeof vbuf, 0);
                    format_scope_bounds(v, sbuf, sizeof sbuf, ebuf, sizeof ebuf);
                    dbg_msg(ctx, 1, "dbg_get_var_info_local", "name", name, "value", vbuf, "type",
                            ns_dtype_name(v->type), "scopeStart", sbuf, "scopeEnd", ebuf, "line",
                            lbuf, NULL);
                }
                return v;
            }
        }
    }
    {
        ns_var *g = ns_find_global(ctx, name);
        if (g) {
            if (ctx->debug_level >= 1) {
                char vbuf[128], sbuf[32], ebuf[16];
                if (g->type == NS_DT_ARRAY)
                    snprintf(vbuf, sizeof vbuf, "请使用arrayElements属性访问数组元素");
                else
                    ns_debug_value_text(ctx, &g->value, vbuf, sizeof vbuf, 0);
                format_scope_bounds(g, sbuf, sizeof sbuf, ebuf, sizeof ebuf);
                dbg_msg(ctx, 1, "dbg_get_var_info_global", "name", name, "value", vbuf, "type",
                        ns_dtype_name(g->type), "scopeStart", sbuf, "scopeEnd", ebuf, "line", lbuf,
                        NULL);
            }
            return g;
        }
    }
    if (ctx->debug_level >= 1)
        dbg_msg(ctx, 1, "dbg_warn_var_undefined", "name", name, "line", lbuf, NULL);
    return NULL;
}

ns_var *ns_var_info_logged(ns_ctx *ctx, const char *name, int line) {
    return get_variable_info_logged(ctx, name, line, 0);
}

int ns_slot_access_fast(ns_ctx *ctx) {
    ns_cf_block *ff = NULL;
    size_t i;
    char key[512];
    long fid;
    if (ctx->debug_level == 0) return 1;
    if (ctx->ncfs == 0) return 1;
    for (i = ctx->ncfs; i > 0; i--) {
        if (ctx->cfs[i - 1].kind == NS_CF_FUNCTION) {
            ff = &ctx->cfs[i - 1];
            break;
        }
    }
    if (!ff) return 1;
    snprintf(key, sizeof key, "%s:%d", ff->func_name ? ff->func_name : "", ff->func_start);
    fid = ff->frame_id;
    if (ctx->slot_cache_valid && strcmp(ctx->slot_cache_key, key) == 0 &&
        ctx->slot_cache_depth == (int)ctx->ncfs) {
        return ctx->slot_cache_frame == fid;
    }
    ctx->slot_cache_valid = 1;
    snprintf(ctx->slot_cache_key, sizeof ctx->slot_cache_key, "%s", key);
    ctx->slot_cache_frame = fid;
    ctx->slot_cache_depth = (int)ctx->ncfs;
    return 1;
}

/* ScopeManager.hasVariable 的可观测日志版 */
static int has_variable_logged(ns_ctx *ctx, const char *name, int line, int is_global) {
    char lbuf[32];
    size_t i;
    lbuf[0] = '\0';
    if (ctx->debug_level >= 2) {
        snprintf(lbuf, sizeof lbuf, "%d", line + 1);
        dbg_msg(ctx, 2, "dbg_has_var", "scope", is_global ? "全局" : "", "name", name, "line", lbuf,
                NULL);
    }
    if (!is_global) {
        for (i = ctx->nlocals; i > 0; i--) {
            ns_var *v = &ctx->locals[i - 1];
            int in_scope = ns_var_in_scope(v, line);
            if (ctx->current_module && v->owner != ctx->current_module) continue;
            if (ctx->debug_level >= 3) {
                char ebuf[16], sbuf[32], msg[1024], p2[256];
                snprintf(sbuf, sizeof sbuf, "%d", v->start_line + 1);
                snprintf(ebuf, sizeof ebuf, "%s", v->end_line == -1 ? "末行" : "");
                if (v->end_line != -1) snprintf(ebuf, sizeof ebuf, "%d", v->end_line + 1);
                ns_i18n_format(ctx->cfg.lang, "dbg_check_var", msg, sizeof msg, "name", v->name,
                               "scopeStart", sbuf, "scopeEnd", ebuf, NULL);
                ns_i18n_format(ctx->cfg.lang, "dbg_in_scope", p2, sizeof p2, "currentLine", lbuf,
                               "inScope", in_scope ? "true" : "false", NULL);
                strncat(msg, p2, sizeof msg - strlen(msg) - 1);
                debug_log(ctx, 3, msg);
            }
            if (strcmp(v->name, name) == 0 && in_scope) {
                if (ctx->debug_level >= 2) {
                    char vbuf[128];
                    ns_debug_value_text(ctx, &v->value, vbuf, sizeof vbuf, 1);
                    dbg_msg(ctx, 2, "dbg_found_var", "name", name, "value", vbuf, NULL);
                }
                return 1;
            }
        }
    }
    {
        char gname[256];
        snprintf(gname, sizeof gname, "%s", name);
        if (is_global && strncmp(gname, "global.", 7) == 0)
            memmove(gname, gname + 7, strlen(gname + 7) + 1);
        {
            ns_var *g = ns_find_global(ctx, gname);
            if (g) {
                if (ctx->debug_level >= 2) {
                    char vbuf[128];
                    ns_debug_value_text(ctx, &g->value, vbuf, sizeof vbuf, 1);
                    dbg_msg(ctx, 2, "dbg_found_global_var", "name", gname, "value", vbuf, NULL);
                }
                return 1;
            }
        }
    }
    return 0;
}

static inline int validate_type(const ns_value *val, ns_dtype type) {
    if (val->kind == NS_VAL_UNDEFINED) return 1;
    if (type == NS_DT_NUMBER || type == NS_DT_FLOAT) {
        if (val->kind == NS_VAL_INT) return 1;
        if (val->kind == NS_VAL_NUMBER || val->kind == NS_VAL_FLOAT) {
            double d = val->as.f;
            return !isnan(d) && !isinf(d);
        }
        return 0;
    }
    if (type == NS_DT_INT) {
        if (val->kind == NS_VAL_INT) return 1;
        if (val->kind == NS_VAL_NUMBER || val->kind == NS_VAL_FLOAT) {
            double d = val->as.f;
            return !isnan(d) && !isinf(d) && floor(d) == d;
        }
        return 0;
    }
    switch (type) {
    case NS_DT_STRING:
        return val->kind == NS_VAL_STRING;
    case NS_DT_BOOL:
        return val->kind == NS_VAL_BOOL;
    case NS_DT_ARRAY:
        return val->kind == NS_VAL_ARRAY;
    default:
        return 1;
    }
}

static int validate_type_logged(ns_ctx *ctx, const ns_value *val, ns_dtype type) {
    if (ctx->debug_level >= 1) {
        char vbuf[128];
        ns_debug_value_text(ctx, val, vbuf, sizeof vbuf, 1);
        dbg_msg(ctx, 1, "dbg_validate_type", "value", vbuf, "type", ns_dtype_name(type), NULL);
        if (val->kind == NS_VAL_UNDEFINED) dbg_msg(ctx, 1, "dbg_uninit_var_undefined", NULL);
    }
    if (val->kind == NS_VAL_UNDEFINED) return 1;
    return validate_type(val, type);
}

static int push_var_slot(ns_ctx *ctx, ns_var **arr, size_t *n, size_t *cap) {
    if (*n >= *cap) {
        size_t ncap = (*cap == 0) ? 8 : (*cap * 2);
        ns_var *na = (ns_var *)ns_alloc_mem(&ctx->alloc, sizeof(ns_var) * ncap);
        if (!na) return 0;
        if (*arr && *n > 0) memcpy(na, *arr, sizeof(ns_var) * (*n));
        if (*arr) ns_free_mem(&ctx->alloc, *arr);
        *arr = na;
        *cap = ncap;
    }
    memset(&(*arr)[*n], 0, sizeof(ns_var));
    (*arr)[*n].value = ns_value_undefined();
    (*n)++;
    return 1;
}

/* frame_id_override: -1 表示自动归属当前最内层函数帧（TS addVariable 行为）；
 * 非负值由调用方显式指定（参数绑定/返回值变量槽位） */
static int add_variable_ex(ns_ctx *ctx, const char *name, const ns_value *value, ns_dtype type,
                           int start_line, int end_line, int is_global, int is_const,
                           int frame_id_override, int skip_dup, int borrow_name) {
    ns_var *v;
    size_t i;
    int frame_id = 0;
    if (ctx->debug_level >= 1) {
        char vbuf[256], sbuf[32], ebuf[16];
        ns_debug_value_text(ctx, value, vbuf, sizeof vbuf, 0);
        snprintf(sbuf, sizeof sbuf, "%d", start_line + 1);
        if (end_line == -1) snprintf(ebuf, sizeof ebuf, "%s", "末行");
        else snprintf(ebuf, sizeof ebuf, "%d", end_line + 1);
        dbg_msg(ctx, 1, "dbg_try_add_var", "kind", is_const ? "常量" : "变量", "name", name, "value",
                vbuf, "type", ns_dtype_name(type), "scopeStart", sbuf, "scopeEnd", ebuf,
                "isGlobal", is_global ? "true" : "false", NULL);
    }
    if (!(ctx->debug_level >= 1 ? validate_type_logged(ctx, value, type)
                                : validate_type(value, type))) {
        char vbuf[128];
        ns_value_to_text(ctx, value, vbuf, sizeof vbuf);
        ns_report_key(ctx, NS_EXC_TYPE, start_line + 1, "assign_type_mismatch", "value", vbuf,
                      "name", name, "type", ns_dtype_name(type), NULL);
        return 0;
    }
    if (!is_global) {
        if (frame_id_override >= 0) {
            frame_id = frame_id_override;
        } else {
            for (i = ctx->ncfs; i > 0; i--) {
                if (ctx->cfs[i - 1].kind == NS_CF_FUNCTION) {
                    frame_id = ctx->cfs[i - 1].frame_id;
                    break;
                }
            }
        }
    }
    if (is_global) {
        if (ns_find_global(ctx, name)) {
            ns_report_key(ctx, NS_EXC_REFERENCE, 0, "name_already_defined", "name", name, NULL);
            return 0;
        }
        if (!push_var_slot(ctx, &ctx->globals, &ctx->nglobals, &ctx->cap_globals)) return 0;
        v = &ctx->globals[ctx->nglobals - 1];
    } else {
        if (!skip_dup) {
            for (i = 0; i < ctx->nlocals; i++) {
                ns_var *lv = &ctx->locals[i];
                if (strcmp(lv->name, name) == 0 && lv->frame_id == frame_id &&
                    lv->start_line == start_line && lv->end_line == end_line) {
                    ns_report_key(ctx, NS_EXC_REFERENCE, 0, "name_defined_same_scope", "name", name,
                                  NULL);
                    return 0;
                }
            }
        }
        if (!push_var_slot(ctx, &ctx->locals, &ctx->nlocals, &ctx->cap_locals)) return 0;
        v = &ctx->locals[ctx->nlocals - 1];
    }
    if (borrow_name && !is_global) {
        v->name = (char *)name;
        v->name_borrowed = 1;
    } else {
        v->name = xstrdup(ctx, name);
        v->name_borrowed = 0;
    }
    if (!v->name) {
        if (is_global) ctx->nglobals--;
        else ctx->nlocals--;
        return 0;
    }
    v->name_hash = str_hash64(v->name);
    v->value = ns_value_clone(value);
    v->type = type;
    v->is_global = is_global;
    v->is_const = is_const;
    v->start_line = start_line;
    v->end_line = end_line;
    v->has_frame = frame_id != 0;
    v->frame_id = frame_id;
    v->is_readonly_array = 0;
    v->owner = is_global ? NULL
                         : (ctx->has_frame_owner_override ? ctx->frame_owner_override
                                                          : ctx->current_module);
    if (ctx->debug_level >= 1) {
        if (is_global) dbg_msg(ctx, 1, "dbg_global_var_added", "name", name, NULL);
        else dbg_msg(ctx, 1, "dbg_local_var_added", "name", name, NULL);
    }
    if (value->kind == NS_VAL_UNDEFINED && ctx->debug_level >= 1) {
        report_warn_key_at(ctx, start_line + 1, "var_declared_uninitialized", "name", name, NULL);
    }
    return 1;
}

static int add_variable(ns_ctx *ctx, const char *name, const ns_value *value, ns_dtype type,
                        int start_line, int end_line, int is_global, int is_const) {
    return add_variable_ex(ctx, name, value, type, start_line, end_line, is_global, is_const, -1, 0,
                           0);
}

/* 清理所有局部变量（purge all / 函数收尾截断辅助） */
static void clear_all_locals(ns_ctx *ctx) {
    size_t i;
    for (i = 0; i < ctx->nlocals; i++) var_dispose(ctx, &ctx->locals[i]);
    ctx->nlocals = 0;
}

/* 截断局部变量表到 n（函数返回/endtry 的 frameVarStart 语义） */
static void truncate_locals(ns_ctx *ctx, int n) {
    size_t i;
    if (n < 0) n = 0;
    if ((size_t)n >= ctx->nlocals) return;
    for (i = (size_t)n; i < ctx->nlocals; i++) var_dispose(ctx, &ctx->locals[i]);
    ctx->nlocals = (size_t)n;
}

static void cleanup_local_var(ns_ctx *ctx, const char *name, int start_line, int end_line) {
    size_t i;
    for (i = ctx->nlocals; i > 0; i--) {
        ns_var *v = &ctx->locals[i - 1];
        if (strcmp(v->name, name) == 0 && v->start_line == start_line && v->end_line == end_line) {
            var_dispose(ctx, v);
            memmove(v, v + 1, sizeof(ns_var) * (ctx->nlocals - i));
            ctx->nlocals--;
            return;
        }
    }
}

/* TS setVariable：成功时接管 *val 所有权（*val 归为 undefined），失败返回 0 由调用方释放 */
static int set_variable(ns_ctx *ctx, const char *name, ns_value *val, int line, int is_global) {
    size_t i;
    if (ctx->debug_level >= 2) {
        char lbuf[32];
        snprintf(lbuf, sizeof lbuf, "%d", line + 1);
        dbg_msg(ctx, 2, "dbg_set_var", "scope", is_global ? "全局" : "局部", "name", name, "line",
                lbuf, NULL);
    }
    if (!is_global) {
        for (i = ctx->nlocals; i > 0; i--) {
            ns_var *v = &ctx->locals[i - 1];
            if (strcmp(v->name, name) == 0 && ns_var_in_scope(v, line)) {
                if (v->is_const) {
                    ns_report_key(ctx, NS_EXC_TYPE, line + 1, "const_assignment_forbidden", "name",
                                  name, NULL);
                    return 0;
                }
                if (!validate_type_logged(ctx, val, v->type)) {
                    char vbuf[128];
                    ns_value_to_text(ctx, val, vbuf, sizeof vbuf);
                    ns_report_key(ctx, NS_EXC_TYPE, line + 1, "assign_type_mismatch", "value", vbuf,
                                  "name", name, "type", ns_dtype_name(v->type), NULL);
                    return 0;
                }
                ns_release(&v->value);
                v->value = *val;
                val->kind = NS_VAL_UNDEFINED;
                return 1;
            }
        }
    }
    {
        ns_var *v = ns_find_global(ctx, name);
        if (v) {
            if (v->is_const) {
                ns_report_key(ctx, NS_EXC_TYPE, line + 1, "const_assignment_forbidden", "name",
                              name, NULL);
                return 0;
            }
            if (!validate_type_logged(ctx, val, v->type)) {
                char vbuf[128];
                ns_value_to_text(ctx, val, vbuf, sizeof vbuf);
                ns_report_key(ctx, NS_EXC_TYPE, line + 1, "assign_type_mismatch", "value", vbuf,
                              "name", name, "type", ns_dtype_name(v->type), NULL);
                return 0;
            }
            ns_release(&v->value);
            v->value = *val;
            val->kind = NS_VAL_UNDEFINED;
            return 1;
        }
    }
    ns_report_key(ctx, NS_EXC_REFERENCE, line + 1, "var_undefined", "name", name, NULL);
    return 0;
}

/* ===================== 控制流栈 ===================== */

static ns_cf_block *cf_push(ns_ctx *ctx, ns_cf_kind kind) {
    if (ctx->ncfs >= ctx->cap_cfs) {
        size_t ncap = (ctx->cap_cfs == 0) ? 8 : ctx->cap_cfs * 2;
        ns_cf_block *nb = (ns_cf_block *)ns_alloc_mem(&ctx->alloc, sizeof(ns_cf_block) * ncap);
        if (!nb) return NULL;
        if (ctx->cfs && ctx->ncfs > 0) memcpy(nb, ctx->cfs, sizeof(ns_cf_block) * ctx->ncfs);
        if (ctx->cfs) ns_free_mem(&ctx->alloc, ctx->cfs);
        ctx->cfs = nb;
        ctx->cap_cfs = ncap;
    }
    memset(&ctx->cfs[ctx->ncfs], 0, sizeof(ns_cf_block));
    ctx->cfs[ctx->ncfs].kind = kind;
    ctx->cfs[ctx->ncfs].switch_cond = ns_value_undefined();
    ctx->ncfs++;
    if (ctx->cfs[ctx->ncfs - 1].kind == NS_CF_FOR) ctx->n_for_blocks++;
    return &ctx->cfs[ctx->ncfs - 1];
}

static void cf_pop(ns_ctx *ctx) {
    if (ctx->ncfs == 0) return;
    ctx->ncfs--;
    if (ctx->cfs[ctx->ncfs].kind == NS_CF_FOR) ctx->n_for_blocks--;
    cf_dispose(ctx, &ctx->cfs[ctx->ncfs]);
}

static ns_cf_block *broken_push(ns_ctx *ctx, const ns_cf_block *src) {
    if (ctx->nbroken >= ctx->cap_broken) {
        size_t ncap = (ctx->cap_broken == 0) ? 4 : ctx->cap_broken * 2;
        ns_cf_block *nb = (ns_cf_block *)ns_alloc_mem(&ctx->alloc, sizeof(ns_cf_block) * ncap);
        if (!nb) return NULL;
        if (ctx->broken && ctx->nbroken > 0) memcpy(nb, ctx->broken, sizeof(ns_cf_block) * ctx->nbroken);
        if (ctx->broken) ns_free_mem(&ctx->alloc, ctx->broken);
        ctx->broken = nb;
        ctx->cap_broken = ncap;
    }
    memset(&ctx->broken[ctx->nbroken], 0, sizeof(ns_cf_block));
    ctx->broken[ctx->nbroken].kind = src->kind;
    ctx->broken[ctx->nbroken].start = src->start;
    ctx->broken[ctx->nbroken].frame_id = src->frame_id;
    ctx->broken[ctx->nbroken].var_name = src->var_name ? xstrdup(ctx, src->var_name) : NULL;
    ctx->broken[ctx->nbroken].update_expr = src->update_expr ? xstrdup(ctx, src->update_expr) : NULL;
    ctx->broken[ctx->nbroken].switch_cond = ns_value_undefined();
    ctx->nbroken++;
    return &ctx->broken[ctx->nbroken - 1];
}

static void broken_pop(ns_ctx *ctx) {
    if (ctx->nbroken == 0) return;
    ctx->nbroken--;
    cf_dispose(ctx, &ctx->broken[ctx->nbroken]);
}

/* ===================== 声明解析辅助 ===================== */

static int is_ascii_alnum_(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
}

static int is_valid_identifier(const char *name) {
    size_t i;
    char low[64];
    static const char *const kws[] = {
        "global", "local", "number", "int", "float", "string", "bool", "array", "true", "false",
        "const", "if", "else", "endif", "for", "endfor", "while", "endwhl", "switch", "case",
        "default", "endswc", "break", "continue", "return", "assert", "endasrt", "try", "catch",
        "endtry", "Exception", "null", "undefined", "void", "jump", "arrfill", "purge", "all",
        "except", "call", "print", "debug", "mut", "copy", "use", "as", "from", "inner", "modules",
        "endmodules", "param", "cmdargs", "endcmdargs", "cast", "autoinit", "endautoinit", NULL
    };
    if (!name || !name[0]) return 0;
    if (!((name[0] >= 'a' && name[0] <= 'z') || (name[0] >= 'A' && name[0] <= 'Z') || name[0] == '_'))
        return 0;
    for (i = 0; name[i]; i++) {
        if (!is_ascii_alnum_(name[i])) return 0;
    }
    if (strlen(name) < sizeof low) {
        for (i = 0; name[i]; i++) {
            char c = name[i];
            if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
            low[i] = c;
        }
        low[i] = '\0';
        for (i = 0; kws[i]; i++) {
            if (strcmp(low, kws[i]) == 0) return 0;
        }
    }
    return 1;
}

static int starts_with(const char *s, const char *prefix) {
    return strncmp(s, prefix, strlen(prefix)) == 0;
}

static int has_global_prefix(const char *s) {
    return s && s[0] == 'g' && s[1] == 'l' && s[2] == 'o' && s[3] == 'b' && s[4] == 'a' &&
           s[5] == 'l' && s[6] == '.';
}

static ns_dtype get_dtype_from_string(ns_ctx *ctx, const char *typeStr) {
    char low[32];
    size_t i;
    for (i = 0; i < sizeof low - 1 && typeStr[i]; i++) {
        char c = typeStr[i];
        if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
        low[i] = c;
    }
    low[i] = '\0';
    if (strcmp(low, "number") == 0) return NS_DT_NUMBER;
    if (strcmp(low, "int") == 0) return NS_DT_INT;
    if (strcmp(low, "float") == 0) return NS_DT_FLOAT;
    if (strcmp(low, "string") == 0) return NS_DT_STRING;
    if (strcmp(low, "bool") == 0) return NS_DT_BOOL;
    if (strcmp(low, "array") == 0) return NS_DT_ARRAY;
    ns_report_key(ctx, NS_EXC_SYNTAX, 0, "unsupported_data_type", "type", typeStr, NULL);
    return NS_DT_UNDEFINED;
}

/* 解析 [const ]name:type[ = value]（TS 同款正则语义） */
static int parse_decl(const char *s, char *name, size_t ncap, char *type, size_t tcap,
                      const char **value) {
    const char *p = s;
    size_t nl = 0;
    *value = NULL;
    while (p[nl] && is_ascii_alnum_(p[nl])) nl++;
    if (nl == 0 || p[nl] != ':') return 0;
    if (nl >= ncap) return 0;
    memcpy(name, p, nl);
    name[nl] = '\0';
    p += nl + 1;
    {
        size_t tl = 0;
        while (p[tl] && is_ascii_alnum_(p[tl])) tl++;
        if (tl == 0 || tl >= tcap) return 0;
        memcpy(type, p, tl);
        type[tl] = '\0';
        p += tl;
    }
    while (*p && ns_is_ws(*p)) p++;
    if (*p == '\0') return 1;
    if (*p != '=') return 0;
    p++;
    while (*p && ns_is_ws(*p)) p++;
    if (*p == '\0') return 0;
    *value = p;
    return 1;
}

static int is_pure_string_literal(const char *s) {
    size_t len = strlen(s);
    size_t i, q = 0;
    if (len < 2 || s[0] != '"' || s[len - 1] != '"') return 0;
    for (i = 0; i < len; i++) {
        if (s[i] == '"') q++;
    }
    return q == 2;
}

static int match_decl_number_regex(const char *s) {
    const char *p = s;
    if (*p == '-') p++;
    if (p[0] == '0' && (p[1] == 'x' || p[1] == 'X')) {
        p += 2;
        if (!*p) return 0;
        while (*p) {
            if (!isxdigit((unsigned char)*p)) return 0;
            p++;
        }
        return 1;
    }
    if (p[0] == '0' && (p[1] == 'b' || p[1] == 'B')) {
        p += 2;
        if (!*p) return 0;
        while (*p) {
            if (*p != '0' && *p != '1') return 0;
            p++;
        }
        return 1;
    }
    if (p[0] == '0' && (p[1] == 'o' || p[1] == 'O')) {
        p += 2;
        if (!*p) return 0;
        while (*p) {
            if (*p < '0' || *p > '7') return 0;
            p++;
        }
        return 1;
    }
    if (!(*p >= '0' && *p <= '9')) return 0;
    while (*p >= '0' && *p <= '9') p++;
    if (*p == '.') {
        p++;
        if (!(*p >= '0' && *p <= '9')) return 0;
        while (*p >= '0' && *p <= '9') p++;
    }
    return *p == '\0';
}

/* TS parseValue 的数字分支（复刻 startsWith 判定与 Number/parseInt 差异） */
static double parse_decl_number(const char *s) {
    if (starts_with(s, "0x") || starts_with(s, "0X"))
        return (double)strtoul(s + 2, NULL, 16);
    if (starts_with(s, "0b") || starts_with(s, "0B"))
        return (double)strtoul(s + 2, NULL, 2);
    if (starts_with(s, "0o") || starts_with(s, "0O"))
        return (double)strtoul(s + 2, NULL, 8);
    {
        const char *p = s;
        if (*p == '-' || *p == '+') p++;
        if (p[0] == '0' && (p[1] == 'x' || p[1] == 'X' || p[1] == 'b' || p[1] == 'B' ||
                            p[1] == 'o' || p[1] == 'O'))
            return NAN; /* JS Number("-0x...") = NaN */
    }
    return strtod(s, NULL);
}

static int parse_value(ns_ctx *ctx, const char *valueStr, ns_dtype expected, ns_value *out) {
    *out = ns_value_undefined();
    /* 快速路径：纯标识符且非 true/false，直接按变量解析（跳过字面量/数字正则判定） */
    if (((valueStr[0] >= 'a' && valueStr[0] <= 'z') || (valueStr[0] >= 'A' && valueStr[0] <= 'Z') ||
         valueStr[0] == '_')) {
        const char *p = valueStr + 1;
        while ((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') ||
               (*p >= '0' && *p <= '9') || *p == '_')
            p++;
        if (*p == '\0' && strcmp(valueStr, "true") != 0 && strcmp(valueStr, "false") != 0) {
            ns_var *fv = ns_get_var_info(ctx, valueStr, ctx->pc, 0);
            if (fv && fv->value.kind != NS_VAL_UNDEFINED) {
                if (fv->type != expected)
                    return ns_throw_key(ctx, NS_EXC_TYPE, "type_mismatch_var_type", "expected",
                                        ns_dtype_name(expected), "actual",
                                        ns_dtype_name(fv->type), NULL);
                *out = ns_value_clone(&fv->value);
                return 0;
            }
        }
    }
    if (is_pure_string_literal(valueStr)) {
        size_t len = strlen(valueStr);
        if (expected != NS_DT_STRING)
            return ns_throw_key(ctx, NS_EXC_TYPE, "type_mismatch_str", "expected",
                                ns_dtype_name(expected), NULL);
        *out = ns_value_string_n(ctx, valueStr + 1, len - 2);
        return 0;
    }
    if (strcmp(valueStr, "true") == 0 || strcmp(valueStr, "false") == 0) {
        if (expected != NS_DT_BOOL)
            return ns_throw_key(ctx, NS_EXC_TYPE, "type_mismatch_bool", "expected",
                                ns_dtype_name(expected), NULL);
        *out = ns_value_bool(strcmp(valueStr, "true") == 0);
        return 0;
    }
    if (match_decl_number_regex(valueStr)) {
        double num = parse_decl_number(valueStr);
        if (expected == NS_DT_NUMBER || expected == NS_DT_FLOAT) {
            *out = ns_value_float(num);
            out->kind = NS_VAL_NUMBER;
            return 0;
        }
        if (expected == NS_DT_INT) {
            if (!(isfinite(num) && floor(num) == num)) {
                char vbuf[64];
                ns_js_number_to_string(num, vbuf, sizeof vbuf);
                return ns_throw_key(ctx, NS_EXC_TYPE, "type_mismatch_int", "value", vbuf, NULL);
            }
            *out = ns_value_float(num);
            out->kind = NS_VAL_NUMBER;
            return 0;
        }
        return ns_throw_key(ctx, NS_EXC_TYPE, "type_mismatch_num", "expected",
                            ns_dtype_name(expected), NULL);
    }
    {
        ns_var *v = ns_get_var_info(ctx, valueStr, ctx->pc, 0);
        if (v && v->value.kind != NS_VAL_UNDEFINED) {
            if (v->type != expected)
                return ns_throw_key(ctx, NS_EXC_TYPE, "type_mismatch_var_type", "expected",
                                    ns_dtype_name(expected), "actual", ns_dtype_name(v->type), NULL);
            *out = ns_value_clone(&v->value);
            return 0;
        }
    }
    /* 数组元素引用 arr[i] / global.arr[i]（对齐 TS parseValue 数组元素分支） */
    {
        const char *s = valueStr;
        int is_global = 0;
        const char *name_start;
        size_t name_len;
        if (strncmp(s, "global.", 7) == 0) {
            is_global = 1;
            s += 7;
        }
        name_start = s;
        if ((*s >= 'a' && *s <= 'z') || (*s >= 'A' && *s <= 'Z') || *s == '_') {
            while ((*s >= 'a' && *s <= 'z') || (*s >= 'A' && *s <= 'Z') ||
                   (*s >= '0' && *s <= '9') || *s == '_')
                s++;
            name_len = (size_t)(s - name_start);
            if (*s == '[') {
                const char *rb = strchr(s + 1, ']');
                if (rb && rb > s + 1 && rb[1] == '\0') {
                    char *idx_expr = dup_span(ctx, s + 1, rb);
                    char *arr_name = dup_span(ctx, name_start, s);
                    ns_value idxv = ns_value_undefined();
                    ns_var *av;
                    double d;
                    int rc;
                    size_t alen;
                    ns_dtype et;
                    const ns_value *el;
                    if (!idx_expr || !arr_name) {
                        if (idx_expr) ns_free_mem(&ctx->alloc, idx_expr);
                        if (arr_name) ns_free_mem(&ctx->alloc, arr_name);
                        return ns_throw_key(ctx, NS_EXC_UNKNOWN, "expr_eval_error", "expr", "",
                                            "inner", "out of memory", NULL);
                    }
                    rc = parse_value(ctx, idx_expr, NS_DT_INT, &idxv);
                    ns_free_mem(&ctx->alloc, idx_expr);
                    if (rc != 0) {
                        ns_free_mem(&ctx->alloc, arr_name);
                        return 1;
                    }
                    d = ns_value_number(&idxv);
                    ns_release(&idxv);
                    if (!(d >= 0) || d != floor(d) || isinf(d)) {
                        rc = ns_throw_key(ctx, NS_EXC_RANGE, "array_index_not_nonneg_int", "pos",
                                          "0", NULL);
                        ns_free_mem(&ctx->alloc, arr_name);
                        return rc;
                    }
                    av = ns_get_var_info(ctx, arr_name, ctx->pc, is_global);
                    if (!av || av->type != NS_DT_ARRAY) {
                        rc = ns_throw_key(ctx, NS_EXC_TYPE, "array_var_not_array", "name",
                                          arr_name, "pos", "0", NULL);
                        ns_free_mem(&ctx->alloc, arr_name);
                        return rc;
                    }
                    alen = ns_array_len(&av->value);
                    if ((size_t)d >= alen) {
                        char ib[32], mb[32], nb[128];
                        size_t nlen = name_len < sizeof nb - 1 ? name_len : sizeof nb - 1;
                        memcpy(nb, name_start, nlen);
                        nb[nlen] = '\0';
                        snprintf(ib, sizeof ib, "%.0f", d);
                        snprintf(mb, sizeof mb, "%lu", (unsigned long)(alen == 0 ? 0 : alen - 1));
                        ns_free_mem(&ctx->alloc, arr_name);
                        return ns_throw_key(ctx, NS_EXC_RANGE,
                                            "array_index_out_of_range_access", "index", ib,
                                            "name", nb, "max", mb, "pos", "0", NULL);
                    }
                    el = ns_array_get(&av->value, (size_t)d);
                    if (!el) {
                        char ib[32];
                        snprintf(ib, sizeof ib, "%.0f", d);
                        rc = ns_throw_key(ctx, NS_EXC_UNKNOWN, "array_element_access_error", "name",
                                          arr_name, "index", ib, "pos", "0", NULL);
                        ns_free_mem(&ctx->alloc, arr_name);
                        return rc;
                    }
                    et = ns_array_elem_type(&av->value);
                    if (et == NS_DT_UNDEFINED) {
                        switch (el->kind) {
                        case NS_VAL_INT: et = NS_DT_INT; break;
                        case NS_VAL_FLOAT: et = NS_DT_FLOAT; break;
                        case NS_VAL_NUMBER: et = NS_DT_NUMBER; break;
                        case NS_VAL_BOOL: et = NS_DT_BOOL; break;
                        case NS_VAL_STRING: et = NS_DT_STRING; break;
                        default: et = NS_DT_UNDEFINED; break;
                        }
                    }
                    if (et != expected) {
                        rc = ns_throw_key(ctx, NS_EXC_TYPE, "type_mismatch_var_type", "expected",
                                          ns_dtype_name(expected), "actual", ns_dtype_name(et),
                                          NULL);
                        ns_free_mem(&ctx->alloc, arr_name);
                        return rc;
                    }
                    *out = ns_value_clone(el);
                    ns_free_mem(&ctx->alloc, arr_name);
                    return 0;
                }
            }
        }
    }
    return ns_throw_key(ctx, NS_EXC_SYNTAX, "value_unresolvable", "value", valueStr, NULL);
}

static int word_allowed(const char *w, size_t n) {
    static const char *const allowed[] = {"true", "false", "null", "undefined", NULL};
    int i;
    for (i = 0; allowed[i]; i++) {
        if (strlen(allowed[i]) == n && strncmp(w, allowed[i], n) == 0) return 1;
    }
    return 0;
}

static int parse_init_value(ns_ctx *ctx, const char *expr, ns_dtype expected, ns_value *out) {
    *out = ns_value_undefined();
    if (is_pure_string_literal(expr)) return parse_value(ctx, expr, expected, out);
    if (strpbrk(expr, "+-*/%<>=!&|()") != NULL) {
        /* 剔除字符串字面量后检查标识符（仅允许 true/false/null/undefined） */
        const char *p = expr;
        while (*p) {
            if (*p == '"') {
                p++;
                while (*p) {
                    if (*p == '\\' && p[1]) {
                        p += 2;
                        continue;
                    }
                    if (*p == '"') {
                        p++;
                        break;
                    }
                    p++;
                }
                continue;
            }
            if ((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') || *p == '_') {
                const char *start = p;
                size_t n;
                while ((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') ||
                       (*p >= '0' && *p <= '9') || *p == '_')
                    p++;
                n = (size_t)(p - start);
                if (!word_allowed(start, n)) {
                    char wbuf[128];
                    size_t cp = n < sizeof wbuf - 1 ? n : sizeof wbuf - 1;
                    memcpy(wbuf, start, cp);
                    wbuf[cp] = '\0';
                    return ns_throw_key(ctx, NS_EXC_SYNTAX, "init_expr_no_var_call", "name", wbuf,
                                        NULL);
                }
                continue;
            }
            p++;
        }
        {
            ns_expr_result r;
            if (ns_expr_evaluate(ctx, expr, ctx->pc, &r) != 0) return 1;
            if (!validate_type(&r.value, expected)) {
                ns_expr_result_clear(ctx, &r);
                return ns_throw_key(ctx, NS_EXC_TYPE, "type_mismatch_expr_result", "expected",
                                    ns_dtype_name(expected), "expr", expr, NULL);
            }
            *out = r.value;
            r.value = ns_value_undefined();
            ns_expr_result_clear(ctx, &r);
            return 0;
        }
    }
    if (match_decl_number_regex(expr) || strcmp(expr, "true") == 0 || strcmp(expr, "false") == 0)
        return parse_value(ctx, expr, expected, out);
    return ns_throw_key(ctx, NS_EXC_SYNTAX, "init_literal_only", "expr", expr, NULL);
}

/* ===================== 语句执行：声明 / 赋值 / print ===================== */

/* ---- M3 数组声明 ---- */

static int dtype_eq_ci(const char *s, const char *lit) {
    size_t i;
    for (i = 0; lit[i]; i++) {
        if (tolower((unsigned char)s[i]) != lit[i]) return 0;
    }
    return s[i] == '\0';
}

static int array_elem_dtype(const char *s, ns_dtype *out) {
    if (dtype_eq_ci(s, "number")) { *out = NS_DT_NUMBER; return 1; }
    if (dtype_eq_ci(s, "int")) { *out = NS_DT_INT; return 1; }
    if (dtype_eq_ci(s, "float")) { *out = NS_DT_FLOAT; return 1; }
    if (dtype_eq_ci(s, "string")) { *out = NS_DT_STRING; return 1; }
    if (dtype_eq_ci(s, "bool")) { *out = NS_DT_BOOL; return 1; }
    if (dtype_eq_ci(s, "array")) { *out = NS_DT_ARRAY; return 1; }
    return 0;
}

static void split_array_elements_raw(ns_ctx *ctx, const char *inner, char ***out_elems,
                                     size_t *out_n) {
    size_t cap = 8, n = 0;
    char **elems = (char **)ns_alloc_mem(&ctx->alloc, sizeof(char *) * cap);
    const char *p = inner;
    int in_quote = 0;
    const char *seg = inner;
    if (!elems) { *out_elems = NULL; *out_n = 0; return; }
    while (1) {
        int end = (*p == '\0');
        if (!end) {
            if (*p == '"') in_quote = !in_quote;
            if (*p == ',' && !in_quote) end = 1;
        }
        if (end) {
            const char *a = seg;
            const char *b = p;
            while (a < b && ns_is_ws(*a)) a++;
            while (b > a && ns_is_ws(b[-1])) b--;
            if (!(n == 0 && a == b && p[0] == '\0')) {
                if (n >= cap) {
                    size_t ncap = cap * 2;
                    char **ne = (char **)ns_alloc_mem(&ctx->alloc, sizeof(char *) * ncap);
                    if (!ne) break;
                    memcpy(ne, elems, sizeof(char *) * n);
                    ns_free_mem(&ctx->alloc, elems);
                    elems = ne;
                    cap = ncap;
                }
                elems[n++] = dup_span(ctx, a, b);
            }
            if (*p == '\0') break;
            seg = p + 1;
        }
        p++;
    }
    *out_elems = elems;
    *out_n = n;
}

static void execute_array_decl(ns_ctx *ctx, const char *rest, int is_global, int is_const) {
    const char *p = rest;
    const char *nstart, *nend, *lstart, *lend, *tstart, *tend, *init;
    char name[256], len_expr[512], type_str[64];
    size_t nl, ll, tl, ilen;
    ns_dtype elem_type, dummy;
    size_t arr_len = 0;
    ns_expr_result lres;
    ns_value arrval;
    int fill_mode = 0;
    size_t i;

    {
        char msg[2048];
        char *params_dup = dup_span(ctx, rest, rest + strlen(rest));
        ns_i18n_format(ctx->cfg.lang, "dbg_exec_array_decl", msg, sizeof msg, "scope",
                       is_global ? "全局" : "局部", "kind", is_const ? "常量" : "变量", "params",
                       params_dup ? params_dup : rest, NULL);
        ns_debug_log(ctx, 3, msg);
        if (params_dup) ns_free_mem(&ctx->alloc, params_dup);
    }
    while (*p && ns_is_ws(*p)) p++;
    nstart = p;
    while (*p && (isalnum((unsigned char)*p) || *p == '_')) p++;
    nend = p;
    nl = (size_t)(nend - nstart);
    if (nl == 0 || nl >= sizeof name || *p != '[') {
        ns_report_key(ctx, NS_EXC_SYNTAX, 0, "array_decl_format", NULL);
        return;
    }
    memcpy(name, nstart, nl);
    name[nl] = '\0';
    p++;
    lstart = p;
    while (*p && *p != ']') p++;
    if (*p != ']' || p == lstart) {
        ns_report_key(ctx, NS_EXC_SYNTAX, 0, "array_decl_format", NULL);
        return;
    }
    lend = p;
    p++;
    if (*p != ':') {
        ns_report_key(ctx, NS_EXC_SYNTAX, 0, "array_decl_format", NULL);
        return;
    }
    p++;
    tstart = p;
    while (*p && (isalnum((unsigned char)*p) || *p == '_')) p++;
    tend = p;
    while (*p && ns_is_ws(*p)) p++;
    if (*p != '=') {
        ns_report_key(ctx, NS_EXC_SYNTAX, 0, "array_decl_format", NULL);
        return;
    }
    p++;
    while (*p && ns_is_ws(*p)) p++;
    init = p;
    ilen = strlen(init);
    while (ilen > 0 && ns_is_ws(init[ilen - 1])) ilen--;
    ll = (size_t)(lend - lstart);
    tl = (size_t)(tend - tstart);
    if (ll == 0 || ll >= sizeof len_expr || tl == 0 || tl >= sizeof type_str || ilen == 0) {
        ns_report_key(ctx, NS_EXC_SYNTAX, 0, "array_decl_format", NULL);
        return;
    }
    memcpy(len_expr, lstart, ll);
    len_expr[ll] = '\0';
    memcpy(type_str, tstart, tl);
    type_str[tl] = '\0';
    if (!is_valid_identifier(name)) {
        ns_report_key(ctx, NS_EXC_REFERENCE, 0, "array_name_invalid", "name", name, NULL);
        return;
    }
    /* 长度表达式 */
    memset(&lres, 0, sizeof lres);
    if (ns_expr_evaluate(ctx, len_expr, ctx->pc, &lres) != 0) {
        if (ctx->exc_msg) ns_free_mem(&ctx->alloc, ctx->exc_msg);
        ctx->exc_msg = NULL;
        ctx->exc_type = NS_EXC_NONE;
        ns_report_key(ctx, NS_EXC_SYNTAX, 0, "array_length_expr_unresolvable", "expr", len_expr,
                      NULL);
        return;
    }
    if (lres.value.kind != NS_VAL_NUMBER && lres.value.kind != NS_VAL_INT &&
        lres.value.kind != NS_VAL_FLOAT) {
        ns_expr_result_clear(ctx, &lres);
        ns_report_key(ctx, NS_EXC_RANGE, 0, "array_length_non_negative", NULL);
        return;
    }
    {
        double d = ns_value_number(&lres.value);
        ns_expr_result_clear(ctx, &lres);
        if (!(d >= 0) || d != floor(d) || isinf(d)) {
            ns_report_key(ctx, NS_EXC_RANGE, 0, "array_length_non_negative", NULL);
            return;
        }
        arr_len = (size_t)d;
    }
    /* 元素类型 */
    if (!array_elem_dtype(type_str, &elem_type)) {
        ns_report_key(ctx, NS_EXC_SYNTAX, 0, "array_element_type_unsupported", "type", type_str,
                      NULL);
        return;
    }
    if (elem_type == NS_DT_ARRAY) {
        ns_report_key(ctx, NS_EXC_SYNTAX, 0, "array_of_array_forbidden", NULL);
        return;
    }
    (void)dummy;
    arrval = ns_array_new_with_len(ctx, arr_len, elem_type);
    if (arrval.kind != NS_VAL_ARRAY) {
        ns_release(&arrval);
        return;
    }
    if (ilen == 7 && strncmp(init, "arrfill", 7) == 0) {
        ns_value fv;
        fill_mode = 1;
        dbg_msg(ctx, 2, "dbg_array_arrfill", "arrayName", name, NULL);
        if (elem_type == NS_DT_NUMBER) {
            report_warn_key(ctx, "array_number_fill_0", NULL);
            fv = ns_value_float(0.0);
            fv.kind = NS_VAL_NUMBER;
        } else if (elem_type == NS_DT_INT || elem_type == NS_DT_FLOAT) {
            fv = ns_value_float(0.0);
            fv.kind = NS_VAL_NUMBER;
        } else if (elem_type == NS_DT_STRING) {
            fv = ns_value_string_n(ctx, "", 0);
        } else {
            fv = ns_value_bool(0);
        }
        for (i = 0; i < arr_len; i++) ns_array_set_elem(&arrval, i, ns_value_clone(&fv));
        ns_release(&fv);
        dbg_msg(ctx, 2, "dbg_array_fill_done", NULL);
    } else if (init[0] == '[' && init[ilen - 1] == ']') {
        char *inner;
        char **elems;
        size_t ne;
        dbg_msg(ctx, 2, "dbg_array_manual_init", "arrayName", name, NULL);
        inner = dup_span(ctx, init + 1, init + ilen - 1);
        split_array_elements_raw(ctx, inner ? inner : "", &elems, &ne);
        if (inner) ns_free_mem(&ctx->alloc, inner);
        if (ne != arr_len) {
            char ab[32], eb[32];
            snprintf(ab, sizeof ab, "%lu", (unsigned long)ne);
            snprintf(eb, sizeof eb, "%lu", (unsigned long)arr_len);
            for (i = 0; i < ne; i++) ns_free_mem(&ctx->alloc, elems[i]);
            ns_free_mem(&ctx->alloc, elems);
            ns_release(&arrval);
            ns_report_key(ctx, NS_EXC_RANGE, 0, "array_init_count_mismatch", "actual", ab,
                          "expected", eb, NULL);
            return;
        }
        for (i = 0; i < ne; i++) {
            ns_value ev = ns_value_undefined();
            if (parse_init_value(ctx, elems[i], elem_type, &ev) != 0) {
                size_t k;
                if (ctx->exc_msg) ns_free_mem(&ctx->alloc, ctx->exc_msg);
                ctx->exc_msg = NULL;
                ctx->exc_type = NS_EXC_NONE;
                ns_release(&ev);
                {
                    char ib[32];
                    snprintf(ib, sizeof ib, "%lu", (unsigned long)i);
                    ns_report_key(ctx, NS_EXC_SYNTAX, 0, "array_element_unresolvable", "index", ib,
                                  "value", elems[i], NULL);
                }
                for (k = 0; k < ne; k++) ns_free_mem(&ctx->alloc, elems[k]);
                ns_free_mem(&ctx->alloc, elems);
                ns_release(&arrval);
                return;
            }
            ns_array_set_elem(&arrval, i, ev);
        }
        for (i = 0; i < ne; i++) ns_free_mem(&ctx->alloc, elems[i]);
        ns_free_mem(&ctx->alloc, elems);
    } else {
        ns_release(&arrval);
        ns_report_key(ctx, NS_EXC_SYNTAX, 0, "array_init_format", NULL);
        return;
    }
    (void)fill_mode;
    if (is_global) {
        ns_var *v;
        if (ns_find_global(ctx, name)) {
            ns_release(&arrval);
            ns_report_key(ctx, NS_EXC_REFERENCE, 0, "name_already_defined", "name", name, NULL);
            return;
        }
        if (!push_var_slot(ctx, &ctx->globals, &ctx->nglobals, &ctx->cap_globals)) {
            ns_release(&arrval);
            return;
        }
        v = &ctx->globals[ctx->nglobals - 1];
        v->name = xstrdup(ctx, name);
        if (v->name) v->name_hash = str_hash64(v->name);
        v->value = arrval;
        v->type = NS_DT_ARRAY;
        v->is_global = 1;
        v->is_const = is_const;
        v->start_line = ctx->pc;
        v->end_line = -1;
        v->has_frame = 0;
        v->frame_id = 0;
        v->is_readonly_array = 0;
    } else {
        ns_var *v;
        ns_cf_block *fb = NULL;
        size_t fi;
        for (fi = ctx->ncfs; fi > 0; fi--) {
            if (ctx->cfs[fi - 1].kind == NS_CF_FUNCTION) {
                fb = &ctx->cfs[fi - 1];
                break;
            }
        }
        if (!fb) {
            ns_release(&arrval);
            ns_report_key(ctx, NS_EXC_REFERENCE, 0, "local_array_outside_func", "name", name, NULL);
            return;
        }
        for (fi = ctx->ncfs; fi > 0; fi--) {
            ns_cf_block *b = &ctx->cfs[fi - 1];
            if (b->kind == NS_CF_FUNCTION) break;
            if (b->kind == NS_CF_FOR && b->var_name && strcmp(b->var_name, name) == 0) {
                ns_release(&arrval);
                ns_report_key(ctx, NS_EXC_REFERENCE, 0, "loop_var_shadow_forbidden", "name", name,
                              NULL);
                return;
            }
        }
        for (i = 0; i < ctx->nlocals; i++) {
            ns_var *lv = &ctx->locals[i];
            if (strcmp(lv->name, name) == 0 && lv->frame_id == fb->frame_id &&
                lv->start_line == ctx->pc && lv->end_line == fb->func_end) {
                ns_release(&arrval);
                ns_report_key(ctx, NS_EXC_REFERENCE, 0, "name_defined_same_scope", "name", name,
                              NULL);
                return;
            }
        }
        if (!push_var_slot(ctx, &ctx->locals, &ctx->nlocals, &ctx->cap_locals)) {
            ns_release(&arrval);
            return;
        }
        v = &ctx->locals[ctx->nlocals - 1];
        v->name = xstrdup(ctx, name);
        if (v->name) v->name_hash = str_hash64(v->name);
        v->value = arrval;
        v->type = NS_DT_ARRAY;
        v->is_global = 0;
        v->is_const = is_const;
        v->start_line = ctx->pc;
        v->end_line = fb->func_end;
        v->has_frame = 1;
        v->frame_id = fb->frame_id;
        v->is_readonly_array = 0;
    }
}

static void execute_global(ns_ctx *ctx, const char *params) {
    int is_const = 0;
    const char *rest = params;
    char name[128], typeStr[128];
    const char *valueExpr = NULL;
    ns_dtype type;

    if (starts_with(rest, "const") && ns_is_ws(rest[5])) {
        const char *after = rest + 5;
        while (*after && ns_is_ws(*after)) after++;
        if (*after) {
            is_const = 1;
            rest = after;
        }
    }
    if (starts_with(rest, "array ")) {
        const char *q = rest + 6;
        while (*q && ns_is_ws(*q)) q++;
        execute_array_decl(ctx, q, 1, is_const);
        return;
    }
    if (!parse_decl(rest, name, sizeof name, typeStr, sizeof typeStr, &valueExpr)) {
        ns_report_key(ctx, NS_EXC_SYNTAX, 0, "var_decl_global_format", NULL);
        return;
    }
    if (!is_valid_identifier(name)) {
        ns_report_key(ctx, NS_EXC_REFERENCE, 0, "var_name_invalid", "name", name, NULL);
        return;
    }
    type = get_dtype_from_string(ctx, typeStr);
    if (ctx->ncfs != 0) {
        ns_report_key(ctx, NS_EXC_REFERENCE, 0, "global_var_in_block", NULL);
        return;
    }
    {
        ns_value value = ns_value_undefined();
        int threw = 0;
        if (valueExpr) {
            if (parse_init_value(ctx, valueExpr, type, &value) != 0) threw = 1;
            else if (value.kind == NS_VAL_UNDEFINED) {
                ns_throw_key(ctx, NS_EXC_TYPE, "type_conversion_failed", "value", valueExpr, "type",
                             typeStr, NULL);
                threw = 1;
            }
        }
        if (threw) {
            /* TS executeGlobal catch: 仅 debugLog(1, dbg_exception_msg)；错误不向用户打印 */
            if (ctx->exc_msg) debug_log(ctx, 1, ctx->exc_msg);
            ns_release(&value);
            ctx->exc_type = NS_EXC_NONE;
            if (ctx->exc_msg) {
                ns_free_mem(&ctx->alloc, ctx->exc_msg);
                ctx->exc_msg = NULL;
            }
            return;
        }
        add_variable(ctx, name, &value, type, ctx->pc, -1, 1, is_const);
        ns_release(&value);
    }
}

static void execute_local(ns_ctx *ctx, const char *params) {
    int is_const = 0;
    const char *rest = params;
    char name[128], typeStr[128];
    const char *valueExpr = NULL;
    ns_dtype type;
    ns_value value = ns_value_undefined();
    int startLine, endLine, nested, j;
    const char *target_tag = "";
    const char *block_type = "";
    size_t i;

    if (starts_with(rest, "const") && ns_is_ws(rest[5])) {
        const char *after = rest + 5;
        while (*after && ns_is_ws(*after)) after++;
        if (*after) {
            is_const = 1;
            rest = after;
        }
    }
    if (starts_with(rest, "array ")) {
        const char *q = rest + 6;
        while (*q && ns_is_ws(*q)) q++;
        execute_array_decl(ctx, q, 0, is_const);
        return;
    }
    if (!parse_decl(rest, name, sizeof name, typeStr, sizeof typeStr, &valueExpr)) {
        ns_report_key(ctx, NS_EXC_SYNTAX, 0, "var_decl_local_format", NULL);
        return;
    }
    if (!is_valid_identifier(name)) {
        ns_report_key(ctx, NS_EXC_REFERENCE, 0, "var_name_invalid", "name", name, NULL);
        return;
    }
    type = get_dtype_from_string(ctx, typeStr);
    if (valueExpr) {
        if (parse_init_value(ctx, valueExpr, type, &value) != 0) {
            ns_release(&value);
            return; /* 未捕获：向主循环抛出 */
        }
    }
    startLine = ctx->pc;
    endLine = startLine;
    if (ctx->ncfs == 0) {
        ns_report_key(ctx, NS_EXC_REFERENCE, 0, "local_var_outside_block", NULL);
        ns_release(&value);
        return;
    }
    {
        ns_cf_block *block = &ctx->cfs[ctx->ncfs - 1];
        switch (block->kind) {
        case NS_CF_IF: target_tag = "endif"; block_type = "if"; break;
        case NS_CF_FOR: target_tag = "endfor"; block_type = "for"; break;
        case NS_CF_WHILE: target_tag = "endwhl"; block_type = "while"; break;
        case NS_CF_SWITCH: target_tag = "endswc"; block_type = "switch"; break;
        case NS_CF_TRY: target_tag = "endtry"; block_type = "try"; break;
        case NS_CF_FUNCTION: target_tag = ":end"; block_type = "function"; break;
        default: target_tag = ""; block_type = ""; break;
        }
        {
            char msg[256];
            ns_i18n_format(ctx->cfg.lang, "dbg_block_type", msg, sizeof msg, NULL);
            if (block_type[0]) {
                strncat(msg, " ", sizeof msg - strlen(msg) - 1);
                strncat(msg, block_type, sizeof msg - strlen(msg) - 1);
            }
            debug_log(ctx, 1, msg);
        }
    }
    j = ctx->pc + 1;
    nested = 1;
    while (j < (int)ctx->prog->line_count) {
        const char *line = ctx->prog->lines[j].text;
        size_t blen = strlen(block_type);
        if (blen > 0 && strncmp(line, block_type, blen) == 0 && line[blen] == ' ') {
            nested++;
        } else if (strcmp(line, target_tag) == 0) {
            nested--;
            if (nested == 0) endLine = j;
        }
        j++;
    }
    for (i = ctx->ncfs; i > 0; i--) {
        ns_cf_block *b = &ctx->cfs[i - 1];
        if (b->kind == NS_CF_FUNCTION) break;
        if (b->kind == NS_CF_FOR && b->var_name && strcmp(b->var_name, name) == 0) {
            ns_report_key(ctx, NS_EXC_REFERENCE, 0, "loop_var_shadow_forbidden", "name", name, NULL);
            ns_release(&value);
            return;
        }
    }
    add_variable(ctx, name, &value, type, startLine, endLine, 0, is_const);
    ns_release(&value);
}

static void check_loop_var_writable(ns_ctx *ctx, const char *varName) {
    size_t i;
    if (ctx->n_for_blocks == 0) return;
    if (ctx->for_update_var && strcmp(varName, ctx->for_update_var) == 0) return;
    for (i = ctx->ncfs; i > 0; i--) {
        ns_cf_block *b = &ctx->cfs[i - 1];
        if (b->kind == NS_CF_FOR && b->var_name && strcmp(b->var_name, varName) == 0) {
            ns_var *targetInfo = ns_get_var_info(ctx, varName, ctx->pc, 0);
            if (targetInfo && targetInfo->start_line == b->start) {
                ns_throw_key(ctx, NS_EXC_TYPE, "loop_var_readonly", "name", varName, NULL);
                return;
            }
        }
    }
}

static const char *interp_js_typeof(const ns_value *v) {
    switch (v->kind) {
    case NS_VAL_STRING: return "string";
    case NS_VAL_BOOL: return "boolean";
    case NS_VAL_ARRAY: return "object";
    case NS_VAL_NUMBER:
    case NS_VAL_INT:
    case NS_VAL_FLOAT: return "number";
    default: return "undefined";
    }
}

static int try_array_whole_assignment(ns_ctx *ctx, ns_var *v, const char *target, ns_value *value,
                                      const char *rhs_name, int rhs_readonly) {
    if (!v || v->type != NS_DT_ARRAY || value->kind != NS_VAL_ARRAY) return 0;
    if (v->is_const) {
        ns_throw_key(ctx, NS_EXC_TYPE, "const_array_whole_assignment", "name", target, NULL);
        return 1;
    }
    if (v->is_readonly_array) {
        ns_throw_key(ctx, NS_EXC_TYPE, "readonly_array_whole_assignment", "name", target, NULL);
        return 1;
    }
    check_loop_var_writable(ctx, target);
    if (ctx->exc_type != NS_EXC_NONE) return 1;
    ns_release(&v->value);
    v->value = *value;
    value->kind = NS_VAL_UNDEFINED;
    if (rhs_readonly) v->is_readonly_array = 1;
    dbg_msg(ctx, 1, "dbg_arr_ref_assign", "newTarget", target, "rhsName",
            rhs_name ? rhs_name : "", NULL);
    return 1;
}

static void handle_assignment(ns_ctx *ctx, const char *target_raw, ns_value *value,
                              const ns_allocator *alloc_for_free, const char *rhs_name,
                              int rhs_readonly) {
    const char *target = target_raw;
    int is_global = 0;
    (void)alloc_for_free;
    if (has_global_prefix(target)) {
        target += 7;
        is_global = 1;
    }
    /* 局部槽位快速路径：赋值不做 hasVariable/getVariableInfo/setVariable/validate 调试输出 */
    if (!is_global) {
        size_t i;
        uint64_t th = str_hash64(target);
        for (i = ctx->nlocals; i > 0; i--) {
            ns_var *v = &ctx->locals[i - 1];
            if (v->name_hash != th || !fast_streq(v->name, target) ||
                !ns_var_in_scope(v, ctx->pc))
                continue;
            if (!ns_slot_access_fast(ctx)) {
                ns_var *lv = get_variable_info_logged(ctx, target, ctx->pc, 0);
                if (!lv) {
                    ns_throw_key(ctx, NS_EXC_REFERENCE, "var_undefined_scope", "scope", "局部", "name",
                                 target, NULL);
                    return;
                }
                if (try_array_whole_assignment(ctx, lv, target, value, rhs_name, rhs_readonly)) return;
                check_loop_var_writable(ctx, target);
                if (ctx->exc_type != NS_EXC_NONE) return;
                set_variable(ctx, target, value, ctx->pc, 0);
                return;
            }
            if (try_array_whole_assignment(ctx, v, target, value, rhs_name, rhs_readonly)) return;
            check_loop_var_writable(ctx, target);
            if (ctx->exc_type != NS_EXC_NONE) return;
            if (v->is_const) {
                ns_report_key(ctx, NS_EXC_TYPE, ctx->pc + 1, "const_assignment_forbidden", "name",
                              target, NULL);
                return;
            }
            if (!validate_type(value, v->type)) {
                char vbuf[128];
                ns_value_to_text(ctx, value, vbuf, sizeof vbuf);
                ns_report_key(ctx, NS_EXC_TYPE, ctx->pc + 1, "assign_type_mismatch", "value", vbuf,
                              "name", target, "type", ns_dtype_name(v->type), NULL);
                return;
            }
            ns_release(&v->value);
            v->value = *value;
            value->kind = NS_VAL_UNDEFINED;
            return;
        }
    }
    /* 全局槽位快速路径（debug=0）：与局部一致，跳过 hasVariable/getVariableInfo/setVariable 日志链路 */
    if (ctx->debug_level == 0) {
        ns_var *g;
        check_loop_var_writable(ctx, target);
        if (ctx->exc_type != NS_EXC_NONE) return;
        g = ns_find_global(ctx, target);
        if (!g) {
            ns_throw_key(ctx, NS_EXC_REFERENCE, "var_undefined_scope", "scope",
                         is_global ? "全局" : "局部", "name", target, NULL);
            return;
        }
        if (try_array_whole_assignment(ctx, g, target, value, rhs_name, rhs_readonly)) return;
        check_loop_var_writable(ctx, target);
        if (ctx->exc_type != NS_EXC_NONE) return;
        if (g->is_const) {
            ns_report_key(ctx, NS_EXC_TYPE, ctx->pc + 1, "const_assignment_forbidden", "name",
                          target, NULL);
            return;
        }
        if (!validate_type(value, g->type)) {
            char vbuf[128];
            ns_value_to_text(ctx, value, vbuf, sizeof vbuf);
            ns_report_key(ctx, NS_EXC_TYPE, ctx->pc + 1, "assign_type_mismatch", "value", vbuf,
                          "name", target, "type", ns_dtype_name(g->type), NULL);
            return;
        }
        ns_release(&g->value);
        g->value = *value;
        value->kind = NS_VAL_UNDEFINED;
        return;
    }
    check_loop_var_writable(ctx, target);
    if (ctx->exc_type != NS_EXC_NONE) return;
    if (has_variable_logged(ctx, target, ctx->pc, is_global)) {
        ns_var *lv = get_variable_info_logged(ctx, target, ctx->pc, is_global);
        if (try_array_whole_assignment(ctx, lv, target, value, rhs_name, rhs_readonly)) return;
        check_loop_var_writable(ctx, target);
        if (ctx->exc_type != NS_EXC_NONE) return;
        set_variable(ctx, target, value, ctx->pc, is_global);
    } else {
        ns_throw_key(ctx, NS_EXC_REFERENCE, "var_undefined_scope", "scope",
                     is_global ? "全局" : "局部", "name", target, NULL);
    }
}

/* 数组元素赋值（TS executeOperation arrayAssignment 分支） */
static void handle_array_element_assignment(ns_ctx *ctx, const char *array_name_raw,
                                            double index, ns_value *value) {
    const char *target = array_name_raw;
    int is_global = 0;
    ns_var *v;
    size_t len, idx;
    ns_dtype et;
    int fast_ok = 0, slow_ok = 0;
    char ibuf[32];

    if (has_global_prefix(target)) {
        target += 7;
        is_global = 1;
    }
    ibuf[0] = '\0';
    if (ctx->debug_level >= 1) {
        snprintf(ibuf, sizeof ibuf, "%.0f", index);
        dbg_msg(ctx, 1, "dbg_detect_array_assign", "arrayName", target, "index", ibuf, NULL);
    }
    v = ns_get_var_info(ctx, target, ctx->pc, is_global);
    if (!v) {
        ns_throw_key(ctx, NS_EXC_REFERENCE, "array_undefined", "name", target, NULL);
        return;
    }
    if (ctx->debug_level >= 1) dbg_msg(ctx, 1, "dbg_array_name", "name", v->name, NULL);
    if (v->type != NS_DT_ARRAY) {
        ns_throw_key(ctx, NS_EXC_TYPE, "not_array_type", "name", target, NULL);
        return;
    }
    if (v->is_const) {
        ns_throw_key(ctx, NS_EXC_TYPE, "const_array_assignment", "name", target, NULL);
        return;
    }
    if (v->is_readonly_array) {
        ns_throw_key(ctx, NS_EXC_TYPE, "readonly_array_assignment", "name", target, NULL);
        return;
    }
    len = ns_array_len(&v->value);
    if (index >= (double)len) {
        char lbuf[32];
        snprintf(ibuf, sizeof ibuf, "%.0f", index);
        snprintf(lbuf, sizeof lbuf, "%lu", (unsigned long)len);
        ns_throw_key(ctx, NS_EXC_RANGE, "arr_index_out_of_range", "index", ibuf, "length", lbuf,
                     NULL);
        return;
    }
    idx = (size_t)index;
    et = ns_array_elem_type(&v->value);
    switch (et) {
    case NS_DT_INT:
        if (value->kind == NS_VAL_NUMBER || value->kind == NS_VAL_INT || value->kind == NS_VAL_FLOAT) {
            double d = ns_value_number(value);
            if (isfinite(d) && d == floor(d)) fast_ok = 1;
        }
        break;
    case NS_DT_FLOAT:
    case NS_DT_NUMBER:
        if (value->kind == NS_VAL_NUMBER || value->kind == NS_VAL_INT || value->kind == NS_VAL_FLOAT)
            fast_ok = 1;
        break;
    case NS_DT_STRING:
        if (value->kind == NS_VAL_STRING) fast_ok = 1;
        break;
    case NS_DT_BOOL:
        if (value->kind == NS_VAL_BOOL) fast_ok = 1;
        break;
    default:
        break;
    }
    if (!fast_ok) {
        ns_value converted = ns_value_undefined();
        if (!validate_type(value, et)) {
            ns_throw_key(ctx, NS_EXC_TYPE, "array_element_type_mismatch", "expected",
                         ns_dtype_name(et), "actual", interp_js_typeof(value), NULL);
            return;
        }
        converted = ns_value_clone(value);
        slow_ok = 1;
        if (ctx->debug_level >= 2) {
            char ob[128], nb[128];
            const ns_value *old = ns_array_elem(&v->value, idx);
            if (old) ns_value_to_text(ctx, old, ob, sizeof ob);
            else snprintf(ob, sizeof ob, "undefined");
            ns_value_to_text(ctx, &converted, nb, sizeof nb);
            dbg_msg(ctx, 2, "dbg_update_array_elem", "oldValue", ob, "newValue", nb, NULL);
        }
        ns_array_set_elem(&v->value, idx, converted);
        (void)slow_ok;
        return;
    }
    ns_array_set_elem(&v->value, idx, ns_value_clone(value));
}

static void execute_operation(ns_ctx *ctx, const char *command) {
    ns_expr_result res;
    if (ctx->debug_level >= 1) dbg_msg(ctx, 1, "dbg_exec_op_instr", "content", command, NULL);
    if (ns_expr_evaluate(ctx, command, ctx->pc, &res) != 0) return;
    if (ctx->debug_level >= 1) dbg_msg(ctx, 1, "dbg_parse_result", NULL);
    if (res.kind == NS_EXPR_ASSIGNMENT) {
        if (ctx->debug_level >= 1) dbg_msg(ctx, 1, "dbg_handle_assign", "command", command, NULL);
        handle_assignment(ctx, res.target ? res.target : "", &res.value, &ctx->alloc,
                          res.rhs_array_name, res.rhs_array_readonly);
        ns_expr_result_clear(ctx, &res);
        return;
    }
    if (res.kind == NS_EXPR_ARRAY_ASSIGNMENT) {
        handle_array_element_assignment(ctx, res.array_name ? res.array_name : "", res.array_index,
                                        &res.value);
        ns_expr_result_clear(ctx, &res);
        return;
    }
    /* 非赋值表达式结果（TS 兜底：命令含 '=' 时手动切分） */
    {
        const char *eq = strchr(command, '=');
        if (eq != NULL) {
            char lhsbuf[256];
            dbg_msg(ctx, 1, "dbg_handle_assign_eq", "command", command, NULL);
            const char *lhs0 = command;
            size_t n;
            const char *rhs = eq + 1;
            int is_global = 0;
            char tmp[1024];
            ns_expr_result rr;
            while (*lhs0 && ns_is_ws(*lhs0)) lhs0++;
            n = (size_t)(eq - lhs0);
            while (n > 0 && ns_is_ws(lhs0[n - 1])) n--;
            if (n >= sizeof lhsbuf) n = sizeof lhsbuf - 1;
            memcpy(lhsbuf, lhs0, n);
            lhsbuf[n] = '\0';
            if (starts_with(lhsbuf, "global.")) {
                memmove(lhsbuf, lhsbuf + 7, strlen(lhsbuf + 7) + 1);
                is_global = 1;
            }
            while (*rhs && ns_is_ws(*rhs)) rhs++;
            if (has_variable_logged(ctx, lhsbuf, ctx->pc, is_global)) {
                snprintf(tmp, sizeof tmp, "%s", rhs);
                if (ns_expr_evaluate(ctx, tmp, ctx->pc, &rr) == 0) {
                    check_loop_var_writable(ctx, lhsbuf);
                    if (ctx->exc_type == NS_EXC_NONE)
                        set_variable(ctx, lhsbuf, &rr.value, ctx->pc, is_global);
                    ns_expr_result_clear(ctx, &rr);
                }
            } else {
                ns_throw_key(ctx, NS_EXC_REFERENCE, "var_undefined_scope", "scope",
                             is_global ? "全局" : "局部", "name", lhsbuf, NULL);
            }
            ns_expr_result_clear(ctx, &res);
            return;
        }
    }
    ns_expr_result_clear(ctx, &res);
}

static void execute_print(ns_ctx *ctx, const char *params) {
    ns_expr_result res;
    char buf[4096];
    if (ns_expr_evaluate(ctx, params, ctx->pc, &res) != 0) return;
    if (res.kind == NS_EXPR_ASSIGNMENT || res.kind == NS_EXPR_ARRAY_ASSIGNMENT) {
        snprintf(buf, sizeof buf, "%s", "[object Object]");
    } else {
        ns_value_to_text(ctx, &res.value, buf, sizeof buf);
    }
    {
        char pfx[512];
        module_prefix_buf(ctx, pfx, sizeof pfx);
        if (pfx[0]) emit_output(ctx, pfx, strlen(pfx));
    }
    emit_line(ctx, buf);
    ns_expr_result_clear(ctx, &res);
}

/* ===================== 流程控制 ===================== */

static int is_else_if_line(const char *line) {
    /* /^else\s+if\b/ */
    if (strncmp(line, "else", 4) != 0) return 0;
    if (!ns_is_ws(line[4])) return 0;
    {
        const char *p = line + 5;
        while (*p && ns_is_ws(*p)) p++;
        if (strncmp(p, "if", 2) != 0) return 0;
        return !is_ascii_alnum_(p[2]);
    }
}

static void scan_if_chain(ns_ctx *ctx, int stop_at_chain) {
    int nested = 1;
    int i = ctx->pc + 1;
    while (i < (int)ctx->prog->line_count && nested > 0) {
        const char *line = ctx->prog->lines[i].text;
        if (ns_str_starts_with_ci(line, "if ")) {
            nested++;
        } else if (strcmp(line, "endif") == 0) {
            nested--;
            if (nested == 0) {
                ctx->pc = i;
                if (stop_at_chain) cf_pop(ctx);
                return;
            }
        } else if (stop_at_chain && nested == 1 &&
                   (strcmp(line, "else") == 0 || is_else_if_line(line))) {
            ctx->pc = i - 1;
            return;
        }
        i++;
    }
}

static void execute_if(ns_ctx *ctx, const char *params) {
    const char *p = params;
    size_t len;
    char expr[2048];
    ns_expr_result res;

    while (*p && ns_is_ws(*p)) p++;
    len = strlen(p);
    while (len > 0 && ns_is_ws(p[len - 1])) len--;
    if (len < 2 || p[0] != '(' || p[len - 1] != ')') {
        ns_report_key(ctx, NS_EXC_SYNTAX, 0, "cond_need_parentheses", NULL);
        return;
    }
    if (len - 2 >= sizeof expr) {
        ns_report_key(ctx, NS_EXC_SYNTAX, 0, "cond_invalid", "expr", p, NULL);
        return;
    }
    memcpy(expr, p + 1, len - 2);
    expr[len - 2] = '\0';
    if (ns_expr_evaluate(ctx, expr, ctx->pc, &res) != 0) return;
    if (res.kind != NS_EXPR_VALUE || res.value.kind != NS_VAL_BOOL) {
        ns_report_key(ctx, NS_EXC_TYPE, 0, "cond_must_be_bool", "actualType",
                      ns_typeof_name(&res.value), NULL);
        ns_expr_result_clear(ctx, &res);
        return;
    }
    {
        int cond = res.value.as.b;
        ns_cf_block *b;
        ns_expr_result_clear(ctx, &res);
        b = cf_push(ctx, NS_CF_IF);
        if (!b) return;
        b->cond = cond;
        if (!cond) {
            char lbuf[32];
            snprintf(lbuf, sizeof lbuf, "%d", ctx->pc + 1);
            dbg_msg(ctx, 1, "dbg_if_false_line", "line", lbuf, NULL);
            scan_if_chain(ctx, 1);
        }
    }
}

static void execute_else(ns_ctx *ctx, const char *params) {
    ns_cf_block *top;
    if (ctx->ncfs == 0 || ctx->cfs[ctx->ncfs - 1].kind != NS_CF_IF) return;
    top = &ctx->cfs[ctx->ncfs - 1];
    if (top->cond == 1) {
        cf_pop(ctx);
        scan_if_chain(ctx, 0);
        return;
    }
    {
        const char *p = params;
        while (*p && ns_is_ws(*p)) p++;
        if (starts_with(p, "if")) {
            const char *rest = p + 2;
            size_t len;
            char expr[2048];
            ns_expr_result res;
            while (*rest && ns_is_ws(*rest)) rest++;
            len = strlen(rest);
            while (len > 0 && ns_is_ws(rest[len - 1])) len--;
            if (len < 2 || rest[0] != '(' || rest[len - 1] != ')') {
                ns_report_key(ctx, NS_EXC_SYNTAX, 0, "cond_need_parentheses", NULL);
                return;
            }
            if (len - 2 >= sizeof expr) {
                ns_report_key(ctx, NS_EXC_SYNTAX, 0, "cond_invalid", "expr", rest, NULL);
                return;
            }
            memcpy(expr, rest + 1, len - 2);
            expr[len - 2] = '\0';
            if (ns_expr_evaluate(ctx, expr, ctx->pc, &res) != 0) return;
            if (res.kind != NS_EXPR_VALUE || res.value.kind != NS_VAL_BOOL) {
                ns_report_key(ctx, NS_EXC_TYPE, 0, "cond_must_be_bool", "actualType",
                              ns_typeof_name(&res.value), NULL);
                ns_expr_result_clear(ctx, &res);
                return;
            }
            {
                int cond = res.value.as.b;
                ns_expr_result_clear(ctx, &res);
                ctx->cfs[ctx->ncfs - 1].cond = cond;
                if (!cond) {
                    char lbuf[32];
                    snprintf(lbuf, sizeof lbuf, "%d", ctx->pc + 1);
                    dbg_msg(ctx, 1, "dbg_if_false_line", "line", lbuf, NULL);
                    scan_if_chain(ctx, 1);
                }
            }
        }
    }
}

static int current_func_frame_id(ns_ctx *ctx);

static void execute_while(ns_ctx *ctx, const char *params) {
    const char *p = params;
    size_t len;
    char expr[2048];
    ns_expr_result res;
    int broken_exists = 0;
    int condition = 0;
    int exists = 0;
    int owner_fid = current_func_frame_id(ctx);
    size_t i;

    while (*p && ns_is_ws(*p)) p++;
    len = strlen(p);
    while (len > 0 && ns_is_ws(p[len - 1])) len--;
    if (len < 2 || p[0] != '(' || p[len - 1] != ')') {
        ns_report_key(ctx, NS_EXC_SYNTAX, 0, "cond_need_parentheses", NULL);
        return;
    }
    if (len - 2 >= sizeof expr) {
        ns_report_key(ctx, NS_EXC_SYNTAX, 0, "cond_invalid", "expr", p, NULL);
        return;
    }
    memcpy(expr, p + 1, len - 2);
    expr[len - 2] = '\0';

    for (i = 0; i < ctx->nbroken; i++) {
        ns_cf_block *b = &ctx->broken[i];
        if (b->kind == NS_CF_WHILE && b->start == ctx->pc && b->frame_id == owner_fid) {
            broken_exists = 1;
            break;
        }
    }
    if (ns_expr_evaluate(ctx, expr, ctx->pc, &res) != 0) return;
    if (res.kind != NS_EXPR_VALUE || res.value.kind != NS_VAL_BOOL) {
        ns_report_key(ctx, NS_EXC_TYPE, 0, "cond_must_be_bool", "actualType",
                      ns_typeof_name(&res.value), NULL);
        ns_expr_result_clear(ctx, &res);
        condition = 0;
    } else {
        condition = res.value.as.b && !broken_exists;
        ns_expr_result_clear(ctx, &res);
    }
    for (i = 0; i < ctx->ncfs; i++) {
        ns_cf_block *b = &ctx->cfs[i];
        if (b->kind == NS_CF_WHILE && b->start == ctx->pc && b->frame_id == owner_fid) {
            exists = 1;
            break;
        }
    }
    if (!exists) {
        ns_cf_block *b = cf_push(ctx, NS_CF_WHILE);
        if (!b) return;
        b->start = ctx->pc;
        b->frame_id = owner_fid;
    }
    if (!condition) {
        int nested = 1;
        int j = ctx->pc + 1;
        while (j < (int)ctx->prog->line_count && nested > 0) {
            const char *line = ctx->prog->lines[j].text;
            if (ns_str_starts_with_ci(line, "while ")) {
                nested++;
            } else if (strcmp(line, "endwhl") == 0) {
                nested--;
                if (nested == 0) {
                    ctx->pc = j;
                    cf_pop(ctx);
                    if (broken_exists) broken_pop(ctx);
                    break;
                }
            }
            j++;
        }
    }
}

static void execute_end_while(ns_ctx *ctx) {
    if (ctx->ncfs > 0) {
        ns_cf_block *top = &ctx->cfs[ctx->ncfs - 1];
        if (top->kind == NS_CF_WHILE && top->start < ctx->pc &&
            top->frame_id == current_func_frame_id(ctx)) {
            ctx->pc = top->start - 1;
            return;
        }
    }
    {
        int i = ctx->pc - 1;
        int nested = 1;
        while (i >= 0 && nested > 0) {
            const char *line = ctx->prog->lines[i].text;
            if (strcmp(line, "endwhl") == 0) {
                nested++;
            } else if (ns_str_starts_with_ci(line, "while ")) {
                nested--;
                if (nested == 0) {
                    ctx->pc = i - 1;
                    break;
                }
            }
            i--;
        }
    }
}

/* 解析 for 参数（TS 正则：^local\s+name:type\s*=\s*(.+)\s*;\s*(.+)\s*;\s*(.+)$） */
static int parse_for_params(const char *params, char *varName, size_t vcap, char *typeStr,
                            size_t tcap, char **initOut, char **condOut, char **updOut,
                            const ns_allocator *alloc) {
    const char *p = params;
    const char *semi1, *semi2;
    size_t nlen, tlen;
    const char *q;
    const char *eq;
    if (starts_with(p, "local") && ns_is_ws(p[5])) {
        p += 5;
        while (*p && ns_is_ws(*p)) p++;
    } else {
        return 0;
    }
    nlen = 0;
    while (is_ascii_alnum_(p[nlen])) nlen++;
    if (nlen == 0 || p[nlen] != ':' || nlen >= vcap) return 0;
    memcpy(varName, p, nlen);
    varName[nlen] = '\0';
    p += nlen + 1;
    tlen = 0;
    while (is_ascii_alnum_(p[tlen])) tlen++;
    if (tlen == 0 || tlen >= tcap) return 0;
    memcpy(typeStr, p, tlen);
    typeStr[tlen] = '\0';
    p += tlen;
    while (*p && ns_is_ws(*p)) p++;
    if (*p != '=') return 0;
    p++;
    eq = p;
    /* 贪婪：以最后两个 ';' 切分 */
    semi2 = NULL;
    {
        const char *scan = strrchr(eq, ';');
        if (!scan) return 0;
        semi2 = scan;
        {
            const char *back = scan;
            while (back > eq) {
                back--;
                if (*back == ';') {
                    semi1 = back;
                    goto found;
                }
            }
            return 0;
        }
    }
found:
    (void)q;
    {
        char *init = ns_str_trim_dup(alloc, eq, (size_t)(semi1 - eq));
        char *cond = ns_str_trim_dup(alloc, semi1 + 1, (size_t)(semi2 - (semi1 + 1)));
        char *upd = ns_str_trim_dup(alloc, semi2 + 1, strlen(semi2 + 1));
        if (!init || !cond || !upd) {
            if (init) ns_free_mem(alloc, init);
            if (cond) ns_free_mem(alloc, cond);
            if (upd) ns_free_mem(alloc, upd);
            return 0;
        }
        if (!*init || !*cond || !*upd) {
            ns_free_mem(alloc, init);
            ns_free_mem(alloc, cond);
            ns_free_mem(alloc, upd);
            return 0;
        }
        *initOut = init;
        *condOut = cond;
        *updOut = upd;
        return 1;
    }
}

static void execute_for(ns_ctx *ctx, const char *params_raw) {
    char params[1024];
    char varName[128], typeStr[128];
    char *initStr = NULL, *condStr = NULL, *updStr = NULL;
    ns_dtype type;
    int endForLine;
    ns_value initial;
    int conflict = 0;
    int conflictStart = -1;
    int broken_exists = 0;
    int result = 0;
    int exists = 0;
    int owner_fid;
    size_t i;

    /* 剥一层外层括号（/^\(|\)$/g） */
    {
        const char *start = params_raw;
        size_t len = strlen(start);
        if (len > 0 && start[0] == '(') {
            start++;
            len--;
        }
        if (len > 0 && start[len - 1] == ')') len--;
        if (len >= sizeof params) len = sizeof params - 1;
        memcpy(params, start, len);
        params[len] = '\0';
    }
    if (!parse_for_params(params, varName, sizeof varName, typeStr, sizeof typeStr, &initStr,
                          &condStr, &updStr, &ctx->alloc)) {
        ns_report_key(ctx, NS_EXC_SYNTAX, 0, "for_format", NULL);
        return;
    }
    type = get_dtype_from_string(ctx, typeStr);

    /* 找对应 endfor */
    endForLine = ctx->pc;
    {
        int nested = 1;
        int j;
        for (j = ctx->pc + 1; j < (int)ctx->prog->line_count; j++) {
            const char *line = ctx->prog->lines[j].text;
            const char *sp = strpbrk(line, " \t");
            char firsttok[256];
            size_t flen = sp ? (size_t)(sp - line) : strlen(line);
            if (flen >= sizeof firsttok) flen = sizeof firsttok - 1;
            memcpy(firsttok, line, flen);
            firsttok[flen] = '\0';
            if (strcmp(firsttok, "for") == 0) {
                nested++;
            } else if (strcmp(line, "endfor") == 0) {
                if (nested == 1) {
                    endForLine = j;
                    break;
                }
                nested--;
            }
        }
    }
    if (parse_value(ctx, initStr, type, &initial) != 0) {
        ns_free_mem(&ctx->alloc, initStr);
        ns_free_mem(&ctx->alloc, condStr);
        ns_free_mem(&ctx->alloc, updStr);
        return;
    }
    for (i = ctx->ncfs; i > 0; i--) {
        ns_cf_block *b = &ctx->cfs[i - 1];
        if (b->kind == NS_CF_FUNCTION) break;
        if (b->kind == NS_CF_FOR && b->var_name && strcmp(b->var_name, varName) == 0) {
            conflict = 1;
            conflictStart = b->start;
            break;
        }
    }
    if (conflict && conflictStart != ctx->pc) {
        ns_report_key(ctx, NS_EXC_REFERENCE, 0, "loop_var_shadow_forbidden", "name", varName, NULL);
        ns_release(&initial);
        ns_free_mem(&ctx->alloc, initStr);
        ns_free_mem(&ctx->alloc, condStr);
        ns_free_mem(&ctx->alloc, updStr);
        return;
    }
    if (conflictStart != ctx->pc) {
        add_variable(ctx, varName, &initial, type, ctx->pc, endForLine, 0, 0);
    }
    ns_release(&initial);
    owner_fid = current_func_frame_id(ctx);
    for (i = 0; i < ctx->nbroken; i++) {
        ns_cf_block *b = &ctx->broken[i];
        if (b->kind == NS_CF_FOR && b->start == ctx->pc && b->frame_id == owner_fid &&
            b->var_name && strcmp(b->var_name, varName) == 0 && b->update_expr &&
            strcmp(b->update_expr, updStr) == 0) {
            broken_exists = 1;
            break;
        }
    }
    {
        ns_expr_result res;
        if (ns_expr_evaluate(ctx, condStr, ctx->pc, &res) != 0) {
            ns_free_mem(&ctx->alloc, initStr);
            ns_free_mem(&ctx->alloc, condStr);
            ns_free_mem(&ctx->alloc, updStr);
            return;
        }
        if (res.kind != NS_EXPR_VALUE || res.value.kind != NS_VAL_BOOL) {
            ns_report_key(ctx, NS_EXC_TYPE, 0, "cond_must_be_bool", "actualType",
                          ns_typeof_name(&res.value), NULL);
            ns_expr_result_clear(ctx, &res);
            result = 0;
        } else {
            result = res.value.as.b && !broken_exists;
            ns_expr_result_clear(ctx, &res);
        }
    }
    for (i = 0; i < ctx->ncfs; i++) {
        ns_cf_block *b = &ctx->cfs[i];
        if (b->kind == NS_CF_FOR && b->start == ctx->pc && b->frame_id == owner_fid &&
            b->var_name && strcmp(b->var_name, varName) == 0 && b->update_expr &&
            strcmp(b->update_expr, updStr) == 0) {
            exists = 1;
            break;
        }
    }
    if (!exists) {
        ns_cf_block *b = cf_push(ctx, NS_CF_FOR);
        if (b) {
            b->start = ctx->pc;
            b->var_name = xstrdup(ctx, varName);
            b->update_expr = xstrdup(ctx, updStr);
            b->frame_id = owner_fid;
        }
    }
    if (!result) {
        int nested = 1;
        int j = ctx->pc + 1;
        while (j < (int)ctx->prog->line_count && nested > 0) {
            const char *line = ctx->prog->lines[j].text;
            if (ns_str_starts_with_ci(line, "for ")) {
                nested++;
            } else if (strcmp(line, "endfor") == 0) {
                nested--;
                if (nested == 0) {
                    ctx->pc = j;
                    cf_pop(ctx);
                    if (broken_exists) broken_pop(ctx);
                    {
                        ns_var *vi = get_variable_info_logged(ctx, varName, ctx->pc, 0);
                        if (vi) cleanup_local_var(ctx, vi->name, vi->start_line, vi->end_line);
                    }
                    break;
                }
            }
            j++;
        }
    }
    ns_free_mem(&ctx->alloc, initStr);
    ns_free_mem(&ctx->alloc, condStr);
    ns_free_mem(&ctx->alloc, updStr);
}

static void execute_end_for(ns_ctx *ctx) {
    if (ctx->ncfs > 0 && ctx->cfs[ctx->ncfs - 1].kind == NS_CF_FOR) {
        ns_cf_block *top = &ctx->cfs[ctx->ncfs - 1];
        if (top->update_expr) {
            ctx->for_update_var = top->var_name;
            execute_operation(ctx, top->update_expr);
            ctx->for_update_var = NULL;
            if (ctx->exc_type != NS_EXC_NONE) return;
        }
        ctx->pc = top->start - 1;
    }
}

static const char *cf_type_word(ns_cf_kind k) {
    switch (k) {
    case NS_CF_WHILE: return "while";
    case NS_CF_FOR: return "for";
    case NS_CF_SWITCH: return "switch";
    default: return "";
    }
}

static void execute_break(ns_ctx *ctx) {
    size_t i;
    if (ctx->ncfs == 0) {
        ns_report_key(ctx, NS_EXC_SYNTAX, 0, "break_outside_loop_switch", NULL);
        return;
    }
    for (i = ctx->ncfs; i > 0; i--) {
        ns_cf_block *block = &ctx->cfs[i - 1];
        if (block->kind == NS_CF_FOR || block->kind == NS_CF_SWITCH || block->kind == NS_CF_WHILE) {
            const char *target_tag;
            const char *type_word = cf_type_word(block->kind);
            int nested = 1;
            int j = ctx->pc + 1;
            if (block->kind == NS_CF_SWITCH) target_tag = "endswc";
            else if (block->kind == NS_CF_FOR) {
                target_tag = "endfor";
                broken_push(ctx, block);
            } else {
                target_tag = "endwhl";
                broken_push(ctx, block);
            }
            while (j < (int)ctx->prog->line_count) {
                const char *line = ctx->prog->lines[j].text;
                size_t wl = strlen(type_word);
                if (wl > 0 && strncmp(line, type_word, wl) == 0 && line[wl] == ' ') {
                    nested++;
                } else if (strcmp(line, target_tag) == 0) {
                    nested--;
                    if (nested == 0) {
                        ctx->pc = j - 1;
                        return;
                    }
                }
                j++;
            }
            ns_report_key(ctx, NS_EXC_SYNTAX, 0, "matching_end_tag_not_found", "tag", target_tag,
                          NULL);
        } else {
            cf_pop(ctx);
        }
    }
}

static void execute_continue(ns_ctx *ctx) {
    size_t i;
    if (ctx->ncfs == 0) {
        ns_report_key(ctx, NS_EXC_SYNTAX, 0, "continue_outside_loop", NULL);
        return;
    }
    for (i = ctx->ncfs; i > 0; i--) {
        ns_cf_block *block = &ctx->cfs[i - 1];
        if (block->kind == NS_CF_FOR || block->kind == NS_CF_WHILE) {
            const char *target_tag = (block->kind == NS_CF_FOR) ? "endfor" : "endwhl";
            const char *type_word = cf_type_word(block->kind);
            int nested = 1;
            int j = ctx->pc + 1;
            while (j < (int)ctx->prog->line_count) {
                const char *line = ctx->prog->lines[j].text;
                size_t wl = strlen(type_word);
                if (wl > 0 && strncmp(line, type_word, wl) == 0 && line[wl] == ' ') {
                    nested++;
                } else if (strcmp(line, target_tag) == 0) {
                    nested--;
                    if (nested == 0) {
                        ctx->pc = j - 1;
                        return;
                    }
                }
                j++;
            }
            ns_report_key(ctx, NS_EXC_SYNTAX, 0, "matching_end_tag_not_found", "tag", target_tag,
                          NULL);
        } else {
            cf_pop(ctx);
        }
    }
    ns_report_key(ctx, NS_EXC_SYNTAX, 0, "continue_outside_loop", NULL);
}

static void execute_switch(ns_ctx *ctx, const char *params_raw) {
    char params[1024];
    ns_expr_result res;
    int type_error = 0;

    {
        const char *start = params_raw;
        size_t len = strlen(start);
        if (len > 0 && start[0] == '(') {
            start++;
            len--;
        }
        if (len > 0 && start[len - 1] == ')') len--;
        if (len >= sizeof params) len = sizeof params - 1;
        memcpy(params, start, len);
        params[len] = '\0';
    }
    dbg_msg(ctx, 1, "dbg_exec_switch", "params", params, NULL);
    if (ns_expr_evaluate(ctx, params, ctx->pc, &res) != 0) return;
    if (res.kind == NS_EXPR_VALUE) {
        char vbuf[128];
        ns_debug_value_text(ctx, &res.value, vbuf, sizeof vbuf, 0);
        dbg_msg(ctx, 1, "dbg_switch_cond_value", "value", vbuf, NULL);
    }
    if (res.kind == NS_EXPR_VALUE && ns_val_is_num(&res.value)) {
        double d = ns_val_num(&res.value);
        if (!(isfinite(d) && floor(d) == d)) {
            ns_report_key(ctx, NS_EXC_TYPE, 0, "switch_cond_int_only", NULL);
            type_error = 1;
        }
    } else if (!(res.kind == NS_EXPR_VALUE && res.value.kind == NS_VAL_STRING)) {
        ns_report_key(ctx, NS_EXC_TYPE, 0, "switch_cond_type", NULL);
        type_error = 1;
    }
    if (type_error) {
        int nested = 1;
        int j = ctx->pc + 1;
        ns_expr_result_clear(ctx, &res);
        while (j < (int)ctx->prog->line_count && nested > 0) {
            const char *line = ctx->prog->lines[j].text;
            if (starts_with(line, "switch")) {
                nested++;
            } else if (strcmp(line, "endswc") == 0) {
                nested--;
                if (nested == 0) ctx->pc = j;
            }
            j++;
        }
        return;
    }
    {
        ns_cf_block *b = cf_push(ctx, NS_CF_SWITCH);
        if (!b) {
            ns_expr_result_clear(ctx, &res);
            return;
        }
        b->switch_cond = res.value;
        res.value = ns_value_undefined();
        b->has_matched = 0;
        b->in_case = 0;
        ns_expr_result_clear(ctx, &res);
    }
}

static void execute_case(ns_ctx *ctx, const char *params) {
    ns_cf_block *sw;
    dbg_msg(ctx, 1, "dbg_handle_case", NULL);
    if (ctx->ncfs == 0 || ctx->cfs[ctx->ncfs - 1].kind != NS_CF_SWITCH) {
        ns_report_key(ctx, NS_EXC_SYNTAX, 0, "case_outside_switch", NULL);
        return;
    }
    sw = &ctx->cfs[ctx->ncfs - 1];
    if (sw->has_matched || sw->in_case == 2) {
        int nested = 1;
        int j = ctx->pc + 1;
        while (j < (int)ctx->prog->line_count && nested > 0) {
            const char *line = ctx->prog->lines[j].text;
            if (ns_str_starts_with_ci(line, "switch ")) {
                nested++;
            } else if (strcmp(line, "endswc") == 0) {
                nested--;
                if (nested == 0) {
                    ctx->pc = j - 1;
                    break;
                }
            } else if (strcmp(line, "break") == 0 && nested == 1) {
                ctx->pc = j - 1;
                break;
            }
            j++;
        }
        return;
    }
    {
        ns_expr_result res;
        int matched = 0;
        int type_ok = 1;
        if (ns_expr_evaluate(ctx, params, ctx->pc, &res) != 0) return;
        if (res.kind != NS_EXPR_VALUE) {
            type_ok = 0;
        } else if (ns_val_is_num(&sw->switch_cond)) {
            if (!ns_val_is_num(&res.value)) type_ok = 0;
            else if (ns_val_num(&res.value) == ns_val_num(&sw->switch_cond)) matched = 1;
        } else if (sw->switch_cond.kind == NS_VAL_STRING) {
            if (res.value.kind != NS_VAL_STRING) type_ok = 0;
            else if (strcmp(ns_string_data(res.value.as.s), ns_string_data(sw->switch_cond.as.s)) == 0)
                matched = 1;
        }
        ns_expr_result_clear(ctx, &res);
        if (!type_ok) {
            ns_report_key(ctx, NS_EXC_TYPE, 0, "case_type_mismatch", NULL);
            return;
        }
        if (matched) {
            ctx->cfs[ctx->ncfs - 1].has_matched = 1;
            ctx->cfs[ctx->ncfs - 1].in_case = 1;
        } else {
            int nested = 1;
            int j = ctx->pc + 1;
            while (j < (int)ctx->prog->line_count && nested > 0) {
                const char *line = ctx->prog->lines[j].text;
                if (ns_str_starts_with_ci(line, "switch ")) {
                    nested++;
                } else if (strcmp(line, "endswc") == 0) {
                    nested--;
                } else if (nested == 1 &&
                           (ns_str_starts_with_ci(line, "case ") || strcmp(line, "case") == 0 ||
                            strcmp(line, "default") == 0)) {
                    ctx->pc = j;
                    break;
                } else if (nested == 1 && strcmp(line, "break") == 0) {
                    ctx->pc = j;
                    break;
                }
                j++;
            }
        }
    }
}

static void execute_default(ns_ctx *ctx) {
    ns_cf_block *sw;
    if (ctx->ncfs == 0 || ctx->cfs[ctx->ncfs - 1].kind != NS_CF_SWITCH) {
        ns_report_key(ctx, NS_EXC_SYNTAX, 0, "default_outside_switch", NULL);
        return;
    }
    sw = &ctx->cfs[ctx->ncfs - 1];
    if (sw->has_matched) {
        int nested = 1;
        int j = ctx->pc + 1;
        while (j < (int)ctx->prog->line_count && nested > 0) {
            const char *line = ctx->prog->lines[j].text;
            if (strcmp(line, "switch") == 0) {
                nested++;
            } else if (strcmp(line, "endswc") == 0) {
                nested--;
                if (nested == 0) {
                    ctx->pc = j - 1;
                    break;
                }
            } else if (strcmp(line, "break") == 0 && nested == 1) {
                ctx->pc = j - 1;
                break;
            }
            j++;
        }
        return;
    }
    ctx->cfs[ctx->ncfs - 1].in_case = 2;
}

static void execute_end_switch(ns_ctx *ctx) {
    if (ctx->ncfs == 0 || ctx->cfs[ctx->ncfs - 1].kind != NS_CF_SWITCH) {
        ns_report_key(ctx, NS_EXC_SYNTAX, 0, "endswc_outside_switch", NULL);
        return;
    }
    cf_pop(ctx);
}

static void execute_jump(ns_ctx *ctx, const char *params) {
    const char *open, *close, *p;
    char condExpr[1024];
    char tagName[128];
    size_t clen, tlen;
    ns_expr_result res;

    p = params;
    while (*p && ns_is_ws(*p)) p++;
    if (*p != '(') {
        ns_report_key(ctx, NS_EXC_SYNTAX, 0, "jump_format", NULL);
        return;
    }
    open = p + 1;
    close = strchr(open, ')');
    if (!close || close == open) {
        ns_report_key(ctx, NS_EXC_SYNTAX, 0, "jump_format", NULL);
        return;
    }
    clen = (size_t)(close - open);
    if (clen >= sizeof condExpr) clen = sizeof condExpr - 1;
    memcpy(condExpr, open, clen);
    condExpr[clen] = '\0';
    p = close + 1;
    while (*p && ns_is_ws(*p)) p++;
    if (*p != ':') {
        ns_report_key(ctx, NS_EXC_SYNTAX, 0, "jump_format", NULL);
        return;
    }
    p++;
    while (*p && ns_is_ws(*p)) p++;
    {
        size_t i = 0;
        if (!((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') || *p == '_')) {
            ns_report_key(ctx, NS_EXC_SYNTAX, 0, "jump_format", NULL);
            return;
        }
        while (is_ascii_alnum_(p[i])) i++;
        if (p[i] != '\0' || i >= sizeof tagName) {
            ns_report_key(ctx, NS_EXC_SYNTAX, 0, "jump_format", NULL);
            return;
        }
        tlen = i;
        memcpy(tagName, p, tlen);
        tagName[tlen] = '\0';
    }
    /* trim conditionExpr */
    {
        size_t a = 0, b = strlen(condExpr);
        while (a < b && ns_is_ws(condExpr[a])) a++;
        while (b > a && ns_is_ws(condExpr[b - 1])) b--;
        memmove(condExpr, condExpr + a, b - a);
        condExpr[b - a] = '\0';
    }
    if (condExpr[0] == '\0') {
        ns_report_key(ctx, NS_EXC_SYNTAX, 0, "cond_expr_empty", NULL);
        return;
    }
    if (ns_expr_evaluate(ctx, condExpr, ctx->pc, &res) != 0) return;
    if (res.kind != NS_EXPR_VALUE || res.value.kind != NS_VAL_BOOL) {
        ns_report_key(ctx, NS_EXC_TYPE, 0, "cond_must_be_bool", "actualType",
                      ns_typeof_name(&res.value), NULL);
        ns_expr_result_clear(ctx, &res);
        return;
    }
    {
        int cond = res.value.as.b;
        ns_expr_result_clear(ctx, &res);
        if (!cond) return;
    }
    {
        size_t i;
        int found = -1;
        for (i = ctx->prog->tag_count; i > 0; i--) {
            if (strcmp(ctx->prog->tags[i - 1].name, tagName) == 0) {
                found = (int)ctx->prog->tags[i - 1].line;
                break;
            }
        }
        if (found < 0) {
            ns_report_key(ctx, NS_EXC_REFERENCE, 0, "tag_undefined", "name", tagName, NULL);
            return;
        }
        ctx->pc = found;
    }
}

/* ===================== 命令分派 / 执行主循环 ===================== */

/* ===================== M2：函数 / 异常 / assert / purge ===================== */

static int is_tag_syntax(const char *line) {
    size_t i;
    if (line[0] != ':') return 0;
    if (!((line[1] >= 'a' && line[1] <= 'z') || (line[1] >= 'A' && line[1] <= 'Z') || line[1] == '_'))
        return 0;
    for (i = 2; line[i]; i++) {
        if (!is_ascii_alnum_(line[i])) return 0;
    }
    return 1;
}

static ns_func_info *find_func(ns_ctx *ctx, const char *name) {
    size_t i;
    for (i = 0; i < ctx->nfuncs; i++) {
        if (strcmp(ctx->funcs[i].name, name) == 0) return &ctx->funcs[i];
    }
    return NULL;
}

static int find_func_index(ns_ctx *ctx, const char *name) {
    size_t i;
    for (i = 0; i < ctx->nfuncs; i++) {
        if (strcmp(ctx->funcs[i].name, name) == 0) return (int)i;
    }
    return -1;
}

static int func_register(ns_ctx *ctx, ns_func_info *fi) {
    int idx = find_func_index(ctx, fi->name);
    if (idx >= 0) {
        func_info_dispose(ctx, &ctx->funcs[idx]);
        ctx->funcs[idx] = *fi;
        memset(fi, 0, sizeof *fi);
        return idx;
    }
    if (ctx->nfuncs >= ctx->cap_funcs) {
        size_t ncap = ctx->cap_funcs == 0 ? 8 : ctx->cap_funcs * 2;
        ns_func_info *nf =
            (ns_func_info *)ns_alloc_mem(&ctx->alloc, sizeof(ns_func_info) * ncap);
        if (!nf) return -1;
        if (ctx->funcs && ctx->nfuncs > 0)
            memcpy(nf, ctx->funcs, sizeof(ns_func_info) * ctx->nfuncs);
        if (ctx->funcs) ns_free_mem(&ctx->alloc, ctx->funcs);
        ctx->funcs = nf;
        ctx->cap_funcs = ncap;
    }
    ctx->funcs[ctx->nfuncs] = *fi;
    memset(fi, 0, sizeof *fi);
    return (int)ctx->nfuncs++;
}

static char *dup_span(ns_ctx *ctx, const char *a, const char *b) {
    while (a < b && ns_is_ws(*a)) a++;
    while (b > a && ns_is_ws(b[-1])) b--;
    {
        size_t n = (size_t)(b - a);
        char *out = (char *)ns_alloc_mem(&ctx->alloc, n + 1);
        if (!out) return NULL;
        if (n) memcpy(out, a, n);
        out[n] = '\0';
        return out;
    }
}

/* 解析函数定义行：返回 1 成功写入 *out，0 非函数定义行，-1 已报错（停止扫描） */
static int parse_func_def_line(ns_ctx *ctx, const char *text, int lineno, ns_func_info *out) {
    const char *p = text;
    const char *name_start, *name_end, *lp, *arrow, *rp, *q, *ret_start, *ret_end;
    char *name = NULL;
    ns_func_param *params = NULL;
    size_t nparams = 0, cap_params = 0;
    ns_dtype return_type = NS_DT_UNDEFINED;
    ns_dtype return_array_elem = NS_DT_UNDEFINED;
    int is_void = 0;
    char *return_var = NULL;

    memset(out, 0, sizeof *out);
    if (*p != ':') return 0;
    p++;
    name_start = p;
    while (is_ascii_alnum_(p[0])) p++;
    name_end = p;
    if (name_end == name_start) return 0;
    while (ns_is_ws(*p)) p++;
    if (*p != '(') return 0;
    lp = p + 1;
    arrow = strstr(lp, "->");
    if (!arrow) return 0;
    rp = arrow;
    while (rp > lp && ns_is_ws(rp[-1])) rp--;
    if (rp <= lp || rp[-1] != ')') return 0;
    rp--; /* 指向 ')' */

    name = dup_span(ctx, name_start, name_end);
    if (!name) return -1;
    if (!is_valid_identifier(name)) {
        ns_report_key(ctx, NS_EXC_REFERENCE, lineno + 1, "func_name_invalid", "name", name, NULL);
        ns_free_mem(&ctx->alloc, name);
        return -1;
    }

    /* 返回值部分 */
    q = arrow + 2;
    while (ns_is_ws(*q)) q++;
    ret_start = q;
    ret_end = q + strlen(q);
    while (ret_end > ret_start && ns_is_ws(ret_end[-1])) ret_end--;
    {
        char *rest = dup_span(ctx, ret_start, ret_end);
        if (!rest) {
            ns_free_mem(&ctx->alloc, name);
            return -1;
        }
        if (strcmp(rest, ":void") == 0) {
            is_void = 1;
            return_type = NS_DT_UNDEFINED;
        } else {
            char *colon = strchr(rest, ':');
            /* 允许返回值变量名以 ':' 开头（旧语法） */
            if (rest[0] == ':' && colon == rest) colon = strchr(rest + 1, ':');
            if (!colon || colon == rest) {
                ns_report_key(ctx, NS_EXC_SYNTAX, lineno + 1, "func_return_type_required", NULL);
                ns_free_mem(&ctx->alloc, rest);
                ns_free_mem(&ctx->alloc, name);
                return -1;
            }
            {
                char *lhs = dup_span(ctx, rest, colon);
                char *rhs = dup_span(ctx, colon + 1, rest + strlen(rest));
                size_t llen;
                if (!lhs || !rhs) {
                    if (lhs) ns_free_mem(&ctx->alloc, lhs);
                    if (rhs) ns_free_mem(&ctx->alloc, rhs);
                    ns_free_mem(&ctx->alloc, rest);
                    ns_free_mem(&ctx->alloc, name);
                    return -1;
                }
                if (lhs[0] == ':') memmove(lhs, lhs + 1, strlen(lhs));
                llen = strlen(lhs);
                if (llen >= 2 && strcmp(lhs + llen - 2, "[]") == 0) {
                    ns_dtype elem;
                    if (!rhs[0]) {
                        ns_report_key(ctx, NS_EXC_SYNTAX, lineno + 1,
                                      "func_return_array_need_elem_type", NULL);
                        ns_free_mem(&ctx->alloc, lhs);
                        ns_free_mem(&ctx->alloc, rhs);
                        ns_free_mem(&ctx->alloc, rest);
                        ns_free_mem(&ctx->alloc, name);
                        return -1;
                    }
                    lhs[llen - 2] = '\0';
                    elem = get_dtype_from_string(ctx, rhs);
                    if (elem == NS_DT_UNDEFINED) {
                        ns_free_mem(&ctx->alloc, lhs);
                        ns_free_mem(&ctx->alloc, rhs);
                        ns_free_mem(&ctx->alloc, rest);
                        ns_free_mem(&ctx->alloc, name);
                        return -1;
                    }
                    if (elem == NS_DT_ARRAY) {
                        ns_report_key(ctx, NS_EXC_SYNTAX, lineno + 1, "array_of_array_forbidden",
                                      NULL);
                        ns_free_mem(&ctx->alloc, lhs);
                        ns_free_mem(&ctx->alloc, rhs);
                        ns_free_mem(&ctx->alloc, rest);
                        ns_free_mem(&ctx->alloc, name);
                        return -1;
                    }
                    return_type = NS_DT_ARRAY;
                    return_array_elem = elem;
                    return_var = lhs;
                    lhs = NULL;
                } else {
                    if (!rhs[0]) {
                        ns_report_key(ctx, NS_EXC_SYNTAX, lineno + 1,
                                      "func_return_type_required", NULL);
                        ns_free_mem(&ctx->alloc, lhs);
                        ns_free_mem(&ctx->alloc, rhs);
                        ns_free_mem(&ctx->alloc, rest);
                        ns_free_mem(&ctx->alloc, name);
                        return -1;
                    }
                    return_type = get_dtype_from_string(ctx, rhs);
                    if (return_type == NS_DT_UNDEFINED) {
                        ns_free_mem(&ctx->alloc, lhs);
                        ns_free_mem(&ctx->alloc, rhs);
                        ns_free_mem(&ctx->alloc, rest);
                        ns_free_mem(&ctx->alloc, name);
                        return -1;
                    }
                    if (return_type == NS_DT_ARRAY) {
                        ns_report_key(ctx, NS_EXC_SYNTAX, lineno + 1,
                                      "func_return_array_need_elem_type", NULL);
                        ns_free_mem(&ctx->alloc, lhs);
                        ns_free_mem(&ctx->alloc, rhs);
                        ns_free_mem(&ctx->alloc, rest);
                        ns_free_mem(&ctx->alloc, name);
                        return -1;
                    }
                    return_var = lhs;
                    lhs = NULL;
                }
                if (lhs) ns_free_mem(&ctx->alloc, lhs);
                ns_free_mem(&ctx->alloc, rhs);
            }
        }
        ns_free_mem(&ctx->alloc, rest);
    }

    /* 参数列表 */
    if (rp > lp) {
        const char *seg = lp;
        const char *end = rp;
        const char *cur = seg;
        for (;;) {
            const char *comma = cur;
            while (comma < end && *comma != ',') comma++;
            {
                char *raw = dup_span(ctx, cur, comma);
                char *c1;
                size_t count = 0;
                const char *t;
                if (!raw) goto fail;
                for (t = raw; *t; t++) {
                    if (*t == ':') count++;
                }
                if (count != 1) {
                    ns_report_key(ctx, NS_EXC_SYNTAX, lineno + 1, "func_param_format", "param", raw,
                                  NULL);
                    ns_free_mem(&ctx->alloc, raw);
                    goto fail;
                }
                c1 = strchr(raw, ':');
                {
                    char *left = dup_span(ctx, raw, c1);
                    char *right = dup_span(ctx, c1 + 1, raw + strlen(raw));
                    int is_mut = 0;
                    ns_dtype ptype;
                    ns_dtype elem = NS_DT_UNDEFINED;
                    size_t llen;
                    if (!left || !right) {
                        if (left) ns_free_mem(&ctx->alloc, left);
                        if (right) ns_free_mem(&ctx->alloc, right);
                        ns_free_mem(&ctx->alloc, raw);
                        goto fail;
                    }
                    if (starts_with(left, "mut ")) {
                        is_mut = 1;
                        memmove(left, left + 4, strlen(left + 4) + 1);
                        {
                            char *tr = dup_span(ctx, left, left + strlen(left));
                            if (tr) {
                                ns_free_mem(&ctx->alloc, left);
                                left = tr;
                            }
                        }
                    }
                    ptype = get_dtype_from_string(ctx, right);
                    if (ptype == NS_DT_UNDEFINED) {
                        ns_free_mem(&ctx->alloc, left);
                        ns_free_mem(&ctx->alloc, right);
                        ns_free_mem(&ctx->alloc, raw);
                        goto fail;
                    }
                    llen = strlen(left);
                    if (llen >= 2 && strcmp(left + llen - 2, "[]") == 0) {
                        left[llen - 2] = '\0';
                        if (ptype == NS_DT_ARRAY) {
                            ns_report_key(ctx, NS_EXC_SYNTAX, lineno + 1,
                                          "array_of_array_forbidden", NULL);
                            ns_free_mem(&ctx->alloc, left);
                            ns_free_mem(&ctx->alloc, right);
                            ns_free_mem(&ctx->alloc, raw);
                            goto fail;
                        }
                        elem = ptype;
                        ptype = NS_DT_ARRAY;
                    } else if (ptype == NS_DT_ARRAY) {
                        ns_report_key(ctx, NS_EXC_SYNTAX, lineno + 1,
                                      "func_param_array_need_elem_type", "param", raw, NULL);
                        ns_free_mem(&ctx->alloc, left);
                        ns_free_mem(&ctx->alloc, right);
                        ns_free_mem(&ctx->alloc, raw);
                        goto fail;
                    }
                    if (is_mut && ptype != NS_DT_ARRAY) {
                        ns_report_key(ctx, NS_EXC_SYNTAX, lineno + 1, "func_param_mut_array_only",
                                      "param", raw, NULL);
                        ns_free_mem(&ctx->alloc, left);
                        ns_free_mem(&ctx->alloc, right);
                        ns_free_mem(&ctx->alloc, raw);
                        goto fail;
                    }
                    if (nparams >= cap_params) {
                        size_t ncap = cap_params == 0 ? 4 : cap_params * 2;
                        ns_func_param *np = (ns_func_param *)ns_alloc_mem(
                            &ctx->alloc, sizeof(ns_func_param) * ncap);
                        if (!np) {
                            ns_free_mem(&ctx->alloc, left);
                            ns_free_mem(&ctx->alloc, right);
                            ns_free_mem(&ctx->alloc, raw);
                            goto fail;
                        }
                        if (params && nparams > 0) {
                            memcpy(np, params, sizeof(ns_func_param) * nparams);
                            ns_free_mem(&ctx->alloc, params);
                        }
                        params = np;
                        cap_params = ncap;
                    }
                    memset(&params[nparams], 0, sizeof(ns_func_param));
                    params[nparams].name = left;
                    params[nparams].type = ptype;
                    params[nparams].is_mutable = is_mut;
                    params[nparams].array_elem = elem;
                    nparams++;
                    ns_free_mem(&ctx->alloc, right);
                }
                ns_free_mem(&ctx->alloc, raw);
            }
            if (comma >= end) break;
            cur = comma + 1;
        }
    }

    out->name = name;
    out->params = params;
    out->nparams = nparams;
    out->return_type = return_type;
    out->return_array_elem = return_array_elem;
    out->is_void = is_void;
    out->return_var_name = return_var;
    out->start_line = lineno;
    out->end_line = -1;
    return 1;

fail:
    if (name) ns_free_mem(&ctx->alloc, name);
    if (return_var) ns_free_mem(&ctx->alloc, return_var);
    if (params) {
        size_t i;
        for (i = 0; i < nparams; i++) {
            if (params[i].name) ns_free_mem(&ctx->alloc, params[i].name);
        }
        ns_free_mem(&ctx->alloc, params);
    }
    return -1;
}

static void scan_functions(ns_ctx *ctx) {
    int i;
    int in_func = 0;
    int current_idx = -1;
    int ml = 0;
    int n = (int)ctx->prog->line_count;
    free_all_funcs(ctx);
    dbg_msg(ctx, 1, "dbg_scan_start", NULL);
    for (i = 0; i < n; i++) {
        const char *line = ctx->prog->lines[i].text;
        if (strcmp(line, "///") == 0) {
            ml = !ml;
            continue;
        }
        if (ml) continue;
        if (line[0] == '\0') continue;
        if (line[0] != ':') continue;
        if (strcmp(line, ":end") != 0 && is_tag_syntax(line)) {
            if (ctx->debug_level >= 1) {
                char lbuf[32];
                snprintf(lbuf, sizeof lbuf, "%d", i + 1);
                dbg_msg(ctx, 1, "dbg_tag_found", "name", line + 1, "line", lbuf, NULL);
            }
            continue;
        }
        if (strcmp(line, ":end") == 0) {
            if (!in_func) {
                ns_report_key(ctx, NS_EXC_SYNTAX, i + 1, "func_end_without_def", NULL);
                return;
            }
            if (current_idx >= 0 && (size_t)current_idx < ctx->nfuncs) {
                ns_func_info *f = &ctx->funcs[current_idx];
                int j;
                int has_return = 0;
                int return_line = 0;
                dbg_msg(ctx, 2, "dbg_func_end_tag", NULL);
                f->end_line = i;
                log_register_func(ctx, f);
                log_functions_dump(ctx, 2, "dbg_updated_func_registry");
                for (j = f->start_line + 1; j < i; j++) {
                    const char *fl = ctx->prog->lines[j].text;
                    if (ns_str_starts_with_ci(fl, "return")) {
                        has_return = 1;
                        return_line = j;
                        break;
                    }
                }
                if (!f->is_void) {
                    if (!has_return) {
                        ns_report_key(ctx, NS_EXC_TYPE, i + 1, "func_no_return_stmt", "name",
                                      f->name, "type", ns_dtype_name(f->return_type), NULL);
                    }
                } else {
                    if (has_return) {
                        ns_report_key(ctx, NS_EXC_TYPE, return_line + 1, "func_unexpected_return",
                                      "name", f->name, NULL);
                    }
                }
            }
            in_func = 0;
            current_idx = -1;
            continue;
        }
        if (in_func) {
            ns_report_key(ctx, NS_EXC_SYNTAX, i + 1, "func_nested_def", NULL);
            return;
        }
        {
            ns_func_info fi;
            int r = parse_func_def_line(ctx, line, i, &fi);
            if (r < 0) return;
            if (r > 0) {
                int idx;
                if (ctx->debug_level >= 3) {
                    char pbuf[2048], nbuf[32];
                    params_json(&fi, pbuf, sizeof pbuf);
                    snprintf(nbuf, sizeof nbuf, "%d", i);
                    dbg_msg(ctx, 3, "dbg_parse_func", "name", fi.name ? fi.name : "", "startLine",
                            nbuf, "params", pbuf, NULL);
                }
                idx = func_register(ctx, &fi);
                if (idx < 0) {
                    func_info_dispose(ctx, &fi);
                    return;
                }
                current_idx = idx;
                in_func = 1;
                log_register_func(ctx, &ctx->funcs[idx]);
            }
        }
    }
    if (in_func) {
        ns_report_key(ctx, NS_EXC_SYNTAX, 0, "func_unclosed_at_eof", NULL);
    }
    dbg_msg(ctx, 1, "dbg_scan_end", NULL);
}

/* ---- 异常栈 ---- */
static ns_exc_entry *exc_push(ns_ctx *ctx, ns_exc_entry_kind kind, int line, const char *msg) {
    if (ctx->n_exc >= ctx->cap_exc) {
        size_t ncap = ctx->cap_exc == 0 ? 8 : ctx->cap_exc * 2;
        ns_exc_entry *ne =
            (ns_exc_entry *)ns_alloc_mem(&ctx->alloc, sizeof(ns_exc_entry) * ncap);
        if (!ne) return NULL;
        if (ctx->exc_stack && ctx->n_exc > 0)
            memcpy(ne, ctx->exc_stack, sizeof(ns_exc_entry) * ctx->n_exc);
        if (ctx->exc_stack) ns_free_mem(&ctx->alloc, ctx->exc_stack);
        ctx->exc_stack = ne;
        ctx->cap_exc = ncap;
    }
    memset(&ctx->exc_stack[ctx->n_exc], 0, sizeof(ns_exc_entry));
    ctx->exc_stack[ctx->n_exc].kind = kind;
    ctx->exc_stack[ctx->n_exc].line = line;
    ctx->exc_stack[ctx->n_exc].message = msg ? xstrdup(ctx, msg) : NULL;
    ctx->n_exc++;
    return &ctx->exc_stack[ctx->n_exc - 1];
}

static void exc_pop(ns_ctx *ctx) {
    if (ctx->n_exc == 0) return;
    ctx->n_exc--;
    if (ctx->exc_stack[ctx->n_exc].message)
        ns_free_mem(&ctx->alloc, ctx->exc_stack[ctx->n_exc].message);
}

static void cleanup_function_leak_frames(ns_ctx *ctx, int start_line, int end_line) {
    while (ctx->n_exc > 0) {
        ns_exc_entry *top = &ctx->exc_stack[ctx->n_exc - 1];
        if ((top->kind == NS_EXC_ENTRY_TRY || top->kind == NS_EXC_ENTRY_CATCH) &&
            top->line >= start_line && top->line <= end_line) {
            exc_pop(ctx);
        } else {
            break;
        }
    }
    while (ctx->ncfs > 0) {
        ns_cf_block *top = &ctx->cfs[ctx->ncfs - 1];
        if (top->kind == NS_CF_TRY && top->start >= start_line && top->start <= end_line) {
            cf_pop(ctx);
        } else {
            break;
        }
    }
}

/* ---- 返回值池 ---- */
static void return_pool_clear_func(ns_ctx *ctx, const char *func_name) {
    size_t i = 0;
    while (i < ctx->nreturns) {
        if (strcmp(ctx->returns[i].func_name, func_name) == 0) {
            if (!ctx->returns[i].names_borrowed) {
                ns_free_mem(&ctx->alloc, ctx->returns[i].func_name);
                ns_free_mem(&ctx->alloc, ctx->returns[i].var_name);
            }
            ns_release(&ctx->returns[i].value);
            if (i + 1 < ctx->nreturns)
                memmove(&ctx->returns[i], &ctx->returns[i + 1],
                        sizeof(ns_return_entry) * (ctx->nreturns - i - 1));
            ctx->nreturns--;
        } else {
            i++;
        }
    }
}

static void return_pool_set(ns_ctx *ctx, const char *func_name, const char *var_name,
                            const ns_value *value, int is_readonly_array, int borrow_names) {
    size_t i;
    for (i = 0; i < ctx->nreturns; i++) {
        if (strcmp(ctx->returns[i].func_name, func_name) == 0 &&
            strcmp(ctx->returns[i].var_name, var_name) == 0) {
            ns_release(&ctx->returns[i].value);
            ctx->returns[i].value = ns_value_clone(value);
            ctx->returns[i].is_readonly_array = is_readonly_array;
            return;
        }
    }
    if (ctx->nreturns >= ctx->cap_returns) {
        size_t ncap = ctx->cap_returns == 0 ? 4 : ctx->cap_returns * 2;
        ns_return_entry *nr =
            (ns_return_entry *)ns_alloc_mem(&ctx->alloc, sizeof(ns_return_entry) * ncap);
        if (!nr) return;
        if (ctx->returns && ctx->nreturns > 0)
            memcpy(nr, ctx->returns, sizeof(ns_return_entry) * ctx->nreturns);
        if (ctx->returns) ns_free_mem(&ctx->alloc, ctx->returns);
        ctx->returns = nr;
        ctx->cap_returns = ncap;
    }
    if (borrow_names) {
        ctx->returns[ctx->nreturns].func_name = (char *)func_name;
        ctx->returns[ctx->nreturns].var_name = (char *)var_name;
        ctx->returns[ctx->nreturns].names_borrowed = 1;
    } else {
        ctx->returns[ctx->nreturns].func_name = xstrdup(ctx, func_name);
        ctx->returns[ctx->nreturns].var_name = xstrdup(ctx, var_name);
        ctx->returns[ctx->nreturns].names_borrowed = 0;
    }
    ctx->returns[ctx->nreturns].value = ns_value_clone(value);
    ctx->returns[ctx->nreturns].is_readonly_array = is_readonly_array;
    ctx->nreturns++;
}

static int return_pool_take(ns_ctx *ctx, const char *func_name, const char *var_name,
                            ns_value *out, int *out_readonly) {
    size_t i;
    *out = ns_value_undefined();
    if (out_readonly) *out_readonly = 0;
    if (!var_name) return 0;
    for (i = 0; i < ctx->nreturns; i++) {
        if (strcmp(ctx->returns[i].func_name, func_name) == 0 &&
            strcmp(ctx->returns[i].var_name, var_name) == 0) {
            *out = ctx->returns[i].value;
            if (out_readonly) *out_readonly = ctx->returns[i].is_readonly_array;
            ctx->returns[i].value = ns_value_undefined();
            if (!ctx->returns[i].names_borrowed) {
                ns_free_mem(&ctx->alloc, ctx->returns[i].func_name);
                ns_free_mem(&ctx->alloc, ctx->returns[i].var_name);
            }
            if (i + 1 < ctx->nreturns)
                memmove(&ctx->returns[i], &ctx->returns[i + 1],
                        sizeof(ns_return_entry) * (ctx->nreturns - i - 1));
            ctx->nreturns--;
            return 1;
        }
    }
    return 0;
}

/* ---- M5：模块执行上下文切换 ---- */
static void exec_state_save(ns_ctx *ctx, ns_exec_state *s) {
    s->prog = ctx->prog;
    s->globals = ctx->globals;
    s->nglobals = ctx->nglobals;
    s->cap_globals = ctx->cap_globals;
    s->funcs = ctx->funcs;
    s->nfuncs = ctx->nfuncs;
    s->cap_funcs = ctx->cap_funcs;
    s->returns = ctx->returns;
    s->nreturns = ctx->nreturns;
    s->cap_returns = ctx->cap_returns;
    s->current_module = ctx->current_module;
    s->module_output_ctx = ctx->module_output_ctx;
}

static void exec_state_restore(ns_ctx *ctx, const ns_exec_state *s) {
    ctx->prog = s->prog;
    ctx->globals = s->globals;
    ctx->nglobals = s->nglobals;
    ctx->cap_globals = s->cap_globals;
    ctx->funcs = s->funcs;
    ctx->nfuncs = s->nfuncs;
    ctx->cap_funcs = s->cap_funcs;
    ctx->returns = s->returns;
    ctx->nreturns = s->nreturns;
    ctx->cap_returns = s->cap_returns;
    ctx->current_module = s->current_module;
    ctx->module_output_ctx = s->module_output_ctx;
}

static void module_state_store(ns_ctx *ctx, ns_module *m) {
    m->globals = ctx->globals;
    m->nglobals = ctx->nglobals;
    m->cap_globals = ctx->cap_globals;
    m->funcs = ctx->funcs;
    m->nfuncs = ctx->nfuncs;
    m->cap_funcs = ctx->cap_funcs;
    m->returns = ctx->returns;
    m->nreturns = ctx->nreturns;
    m->cap_returns = ctx->cap_returns;
}

static void module_state_apply(ns_ctx *ctx, ns_module *m) {
    ctx->prog = m->prog;
    ctx->globals = m->globals;
    ctx->nglobals = m->nglobals;
    ctx->cap_globals = m->cap_globals;
    ctx->funcs = m->funcs;
    ctx->nfuncs = m->nfuncs;
    ctx->cap_funcs = m->cap_funcs;
    ctx->returns = m->returns;
    ctx->nreturns = m->nreturns;
    ctx->cap_returns = m->cap_returns;
}

static void module_ctx_push(ns_ctx *ctx, ns_module *m, ns_exec_state *saved) {
    exec_state_save(ctx, saved);
    module_state_apply(ctx, m);
    ctx->current_module = m;
    ctx->slot_cache_valid = 0;
}

static void module_ctx_pop(ns_ctx *ctx, const ns_exec_state *saved) {
    if (ctx->current_module) module_state_store(ctx, ctx->current_module);
    exec_state_restore(ctx, saved);
    ctx->slot_cache_valid = 0;
}

static ns_func_info *find_func_in_module(ns_module *m, const char *name) {
    size_t i;
    if (!m) return NULL;
    for (i = 0; i < m->nfuncs; i++) {
        if (strcmp(m->funcs[i].name, name) == 0) return &m->funcs[i];
    }
    return NULL;
}

static ns_module *registry_find_module(ns_ctx *ctx, const char *key) {
    size_t i;
    for (i = 0; i < ctx->nmodules; i++) {
        if (strcmp(ctx->modules[i]->key, key) == 0) return ctx->modules[i];
    }
    return NULL;
}

static ns_value default_value_for_dtype(ns_ctx *ctx, ns_dtype t) {
    switch (t) {
    case NS_DT_INT:
    case NS_DT_FLOAT:
    case NS_DT_NUMBER: {
        ns_value v = ns_value_float(0.0);
        v.kind = NS_VAL_NUMBER;
        return v;
    }
    case NS_DT_STRING:
        return ns_value_string_n(ctx, "", 0);
    case NS_DT_BOOL:
        return ns_value_bool(0);
    default:
        return ns_value_undefined();
    }
}

static int current_func_frame_id(ns_ctx *ctx) {
    size_t i;
    for (i = ctx->ncfs; i > 0; i--) {
        if (ctx->cfs[i - 1].kind == NS_CF_FUNCTION) return ctx->cfs[i - 1].frame_id;
    }
    return 0;
}

static int push_local_array_raw(ns_ctx *ctx, const char *name, ns_value val, int start_line,
                                int end_line, int frame_id, int is_const, int is_readonly) {
    ns_var *v;
    if (!push_var_slot(ctx, &ctx->locals, &ctx->nlocals, &ctx->cap_locals)) {
        ns_release(&val);
        return 0;
    }
    v = &ctx->locals[ctx->nlocals - 1];
    v->name = xstrdup(ctx, name);
    if (!v->name) {
        ctx->nlocals--;
        ns_release(&val);
        return 0;
    }
    v->name_hash = str_hash64(v->name);
    v->value = val;
    v->type = NS_DT_ARRAY;
    v->is_global = 0;
    v->is_const = is_const;
    v->start_line = start_line;
    v->end_line = end_line;
    v->has_frame = frame_id != 0;
    v->frame_id = frame_id;
    v->is_readonly_array = is_readonly;
    v->owner = ctx->has_frame_owner_override ? ctx->frame_owner_override : ctx->current_module;
    return 1;
}

static void cleanup_frame_locals(ns_ctx *ctx, int frame_id) {
    size_t i = 0;
    while (i < ctx->nlocals) {
        if (ctx->locals[i].frame_id == frame_id) {
            var_dispose(ctx, &ctx->locals[i]);
            if (i + 1 < ctx->nlocals)
                memmove(&ctx->locals[i], &ctx->locals[i + 1],
                        sizeof(ns_var) * (ctx->nlocals - i - 1));
            ctx->nlocals--;
        } else {
            i++;
        }
    }
}

static void handle_return_value_assignment_inner(ns_ctx *ctx, ns_func_info *func,
                                                 const char *result_var, int call_from) {
    if (!result_var) {
        return_pool_clear_func(ctx, func->name);
        return;
    }
    if (func->return_type == NS_DT_ARRAY) {
        ns_value rv;
        int ro = 0;
        int got;
        ns_var *existing;
        got = return_pool_take(ctx, func->name,
                               func->return_var_name ? func->return_var_name : result_var, &rv,
                               &ro);
        if (!got) {
            ns_report_key(ctx, NS_EXC_TYPE, call_from + 1, "func_no_array_return", "name",
                          func->name, NULL);
            return_pool_clear_func(ctx, func->name);
            return;
        }
        if (rv.kind != NS_VAL_ARRAY) {
            ns_release(&rv);
            ns_report_key(ctx, NS_EXC_TYPE, call_from + 1, "func_no_valid_array_return", "name",
                          func->name, NULL);
            return_pool_clear_func(ctx, func->name);
            return;
        }
        if (!has_variable_logged(ctx, result_var, call_from, 0)) {
            int fid = current_func_frame_id(ctx);
            push_local_array_raw(ctx, result_var, rv, call_from, -1, fid, 0, ro);
            dbg_msg(ctx, 2, "dbg_array_ret_new_var", "name", result_var, NULL);
        } else {
            existing = get_variable_info_logged(ctx, result_var, call_from, 0);
            if (existing && existing->type == NS_DT_ARRAY) {
                ns_release(&existing->value);
                existing->value = rv;
                existing->is_readonly_array = ro;
                dbg_msg(ctx, 2, "dbg_array_ret_existing_var", "name", result_var, NULL);
            } else {
                ns_release(&rv);
                ns_report_key(ctx, NS_EXC_TYPE, 0, "result_var_not_array", "name", result_var,
                              NULL);
            }
        }
        return_pool_clear_func(ctx, func->name);
        return;
    }
    if (func->return_type != NS_DT_UNDEFINED) {
        ns_value rv;
        const char *pool_var = func->return_var_name ? func->return_var_name : result_var;
        /* debug=0 快速路径：返回目标已存在时直接校验/写入，跳过日志版查找与 set_variable */
        if (ctx->debug_level == 0) {
            ns_var *ev = ns_get_var_info(ctx, result_var, call_from, 0);
            if (ev && return_pool_take(ctx, func->name, pool_var, &rv, NULL)) {
                if (ev->is_const) {
                    ns_report_key(ctx, NS_EXC_TYPE, call_from + 1, "const_assignment_forbidden",
                                  "name", result_var, NULL);
                    ns_release(&rv);
                } else if (!validate_type(&rv, ev->type)) {
                    char vbuf[128];
                    ns_value_to_text(ctx, &rv, vbuf, sizeof vbuf);
                    ns_report_key(ctx, NS_EXC_TYPE, call_from + 1, "assign_type_mismatch", "value",
                                  vbuf, "name", result_var, "type", ns_dtype_name(ev->type), NULL);
                    ns_release(&rv);
                } else {
                    ns_release(&ev->value);
                    ev->value = rv;
                    rv.kind = NS_VAL_UNDEFINED;
                }
                return_pool_clear_func(ctx, func->name);
                return;
            }
        }
        if (!has_variable_logged(ctx, result_var, call_from, 0)) {
            dbg_msg(ctx, 2, "dbg_result_var_undeclared", "name", result_var, NULL);
            {
                ns_value init = default_value_for_dtype(ctx, func->return_type);
                add_variable(ctx, result_var, &init, func->return_type, call_from, -1, 0, 0);
                ns_release(&init);
            }
        }
        if (return_pool_take(ctx, func->name, pool_var, &rv, NULL)) {
            if (ctx->debug_level >= 2) {
                char vbuf[256];
                ns_debug_value_text(ctx, &rv, vbuf, sizeof vbuf, 0);
                dbg_msg(ctx, 2, "dbg_get_func_return", "funcName", func->name ? func->name : "",
                        "returnVarName", pool_var, "returnValue", vbuf, NULL);
            }
            {
                ns_value tmp = rv;
                if (!set_variable(ctx, result_var, &tmp, call_from, 0)) ns_release(&tmp);
            }
        } else {
            ns_value dv = default_value_for_dtype(ctx, func->return_type);
            if (ctx->debug_level >= 2) {
                char vbuf[256];
                ns_debug_value_text(ctx, &dv, vbuf, sizeof vbuf, 0);
                dbg_msg(ctx, 2, "dbg_func_no_ret_default", "name", result_var, "value", vbuf, NULL);
            }
            {
                ns_value tmp = dv;
                if (!set_variable(ctx, result_var, &tmp, call_from, 0)) ns_release(&tmp);
            }
        }
        return_pool_clear_func(ctx, func->name);
    } else {
        if (!has_variable_logged(ctx, result_var, call_from, 0)) {
            dbg_msg(ctx, 2, "dbg_result_var_undeclared", "name", result_var, NULL);
            {
                ns_value u = ns_value_undefined();
                add_variable(ctx, result_var, &u, NS_DT_UNDEFINED, call_from, -1, 0, 0);
            }
        }
        {
            ns_value u = ns_value_undefined();
            ns_value tmp = u;
            if (!set_variable(ctx, result_var, &tmp, call_from, 0)) ns_release(&tmp);
        }
        return_pool_clear_func(ctx, func->name);
    }
}

/* owner_mod：返回值所属模块（NULL=主程序）；调用方上下文已恢复后临时切到所属模块返回值池 */
static void handle_return_value_assignment(ns_ctx *ctx, ns_func_info *func,
                                           const char *result_var, int call_from,
                                           ns_module *owner_mod) {
    ns_return_entry *save_entries = NULL;
    size_t save_n = 0, save_cap = 0;
    int swapped = 0;
    if (owner_mod && owner_mod != ctx->current_module) {
        save_entries = ctx->returns;
        save_n = ctx->nreturns;
        save_cap = ctx->cap_returns;
        ctx->returns = owner_mod->returns;
        ctx->nreturns = owner_mod->nreturns;
        ctx->cap_returns = owner_mod->cap_returns;
        swapped = 1;
    }
    handle_return_value_assignment_inner(ctx, func, result_var, call_from);
    if (swapped) {
        owner_mod->returns = ctx->returns;
        owner_mod->nreturns = ctx->nreturns;
        owner_mod->cap_returns = ctx->cap_returns;
        ctx->returns = save_entries;
        ctx->nreturns = save_n;
        ctx->cap_returns = save_cap;
    }
}

/* ---- 实参拆分（对齐 TS splitCallArguments：忽略 [] 与引号内逗号） ---- */
static char **split_call_args(ns_ctx *ctx, const char *s, size_t *out_n) {
    size_t cap = 4, n = 0;
    char **parts = (char **)ns_alloc_mem(&ctx->alloc, sizeof(char *) * cap);
    size_t i;
    size_t len = strlen(s);
    size_t start = 0;
    int depth = 0;
    int in_string = 0;
    char delim = 0;
    char *cur = (char *)ns_alloc_mem(&ctx->alloc, len + 1);
    size_t cpos = 0;
    if (!parts || !cur) {
        if (parts) ns_free_mem(&ctx->alloc, parts);
        if (cur) ns_free_mem(&ctx->alloc, cur);
        *out_n = 0;
        return NULL;
    }
    for (i = 0; i < len; i++) {
        char c = s[i];
        if (!in_string && (c == '"' || c == '\'')) {
            in_string = 1;
            delim = c;
            cur[cpos++] = c;
        } else if (in_string && c == delim) {
            in_string = 0;
            cur[cpos++] = c;
        } else if (!in_string && c == '[') {
            depth++;
            cur[cpos++] = c;
        } else if (!in_string && c == ']') {
            depth--;
            cur[cpos++] = c;
        } else if (!in_string && c == ',' && depth == 0) {
            char *pm = dup_span(ctx, cur, cur + cpos);
            if (n >= cap) {
                size_t ncap = cap * 2;
                char **np = (char **)ns_alloc_mem(&ctx->alloc, sizeof(char *) * ncap);
                if (np) {
                    memcpy(np, parts, sizeof(char *) * n);
                    ns_free_mem(&ctx->alloc, parts);
                    parts = np;
                    cap = ncap;
                }
            }
            parts[n++] = pm;
            cpos = 0;
        } else {
            cur[cpos++] = c;
        }
    }
    {
        char *last = dup_span(ctx, cur, cur + cpos);
        if (last && last[0]) {
            if (n >= cap) {
                size_t ncap = cap * 2;
                char **np = (char **)ns_alloc_mem(&ctx->alloc, sizeof(char *) * ncap);
                if (np) {
                    memcpy(np, parts, sizeof(char *) * n);
                    ns_free_mem(&ctx->alloc, parts);
                    parts = np;
                    cap = ncap;
                }
            }
            parts[n++] = last;
        } else if (last) {
            ns_free_mem(&ctx->alloc, last);
        }
    }
    ns_free_mem(&ctx->alloc, cur);
    (void)start;
    *out_n = n;
    return parts;
}

static void free_strv(ns_ctx *ctx, char **v, size_t n) {
    size_t i;
    if (!v) return;
    for (i = 0; i < n; i++) {
        if (v[i]) ns_free_mem(&ctx->alloc, v[i]);
    }
    ns_free_mem(&ctx->alloc, v);
}

static char **split_ws(ns_ctx *ctx, const char *s, size_t *out_n) {
    size_t cap = 4, n = 0;
    char **parts = (char **)ns_alloc_mem(&ctx->alloc, sizeof(char *) * cap);
    const char *p = s;
    *out_n = 0;
    if (!parts) return NULL;
    while (*p) {
        const char *a;
        while (*p && ns_is_ws(*p)) p++;
        if (!*p) break;
        a = p;
        while (*p && !ns_is_ws(*p)) p++;
        if (n >= cap) {
            size_t ncap = cap * 2;
            char **np = (char **)ns_alloc_mem(&ctx->alloc, sizeof(char *) * ncap);
            if (!np) break;
            memcpy(np, parts, sizeof(char *) * n);
            ns_free_mem(&ctx->alloc, parts);
            parts = np;
            cap = ncap;
        }
        parts[n++] = dup_span(ctx, a, p);
    }
    *out_n = n;
    return parts;
}

static void report_warn_key_at(ns_ctx *ctx, int line1based, const char *key, ...) {
    char buf[1024];
    va_list ap;
    char out[2048];
    char pfx[512];
    va_start(ap, key);
    format_key_va(ctx, buf, sizeof buf, key, ap);
    va_end(ap);
    module_prefix_buf(ctx, pfx, sizeof pfx);
    if (ctx->cfg.lang == NS_LANG_EN)
        snprintf(out, sizeof out, "%s[WARN] [Line %d] Warning: %s", pfx, line1based, buf);
    else
        snprintf(out, sizeof out, "%s[WARN] [行 %d] 警告: %s", pfx, line1based, buf);
    {
        size_t n = strlen(out);
        char *tmp = (char *)ns_alloc_mem(&ctx->alloc, n + 2);
        if (tmp) {
            memcpy(tmp, out, n);
            tmp[n] = '\n';
            tmp[n + 1] = '\0';
            /* 警告走 stderr（与 TS console.warn 一致）；CLI 默认合并捕获 */
            fputs(tmp, stderr);
            ns_free_mem(&ctx->alloc, tmp);
        }
    }
}

static void report_warn_key(ns_ctx *ctx, const char *key, ...) {
    char buf[1024];
    va_list ap;
    char out[2048];
    char pfx[512];
    va_start(ap, key);
    format_key_va(ctx, buf, sizeof buf, key, ap);
    va_end(ap);
    module_prefix_buf(ctx, pfx, sizeof pfx);
    if (ctx->cfg.lang == NS_LANG_EN)
        snprintf(out, sizeof out, "%s[WARN] [Line %d] Warning: %s", pfx, ctx->pc + 1, buf);
    else
        snprintf(out, sizeof out, "%s[WARN] [行 %d] 警告: %s", pfx, ctx->pc + 1, buf);
    {
        size_t n = strlen(out);
        char *tmp = (char *)ns_alloc_mem(&ctx->alloc, n + 2);
        if (tmp) {
            memcpy(tmp, out, n);
            tmp[n] = '\n';
            tmp[n + 1] = '\0';
            fputs(tmp, stderr);
            ns_free_mem(&ctx->alloc, tmp);
        }
    }
}

/* ---- 数组实参解析/字面量推断/元素类型兼容（M3，对齐 TS executeCall） ---- */
static int ident_with_dots_len(const char *s, size_t *out_len) {
    size_t i;
    if (!(isalpha((unsigned char)s[0]) || s[0] == '_')) return 0;
    i = 1;
    while (s[i] && (isalnum((unsigned char)s[i]) || s[i] == '_' || s[i] == '.')) i++;
    *out_len = i;
    return 1;
}

/* mode: 0=ref, 1=mut, 2=copy, 3=literal */
static int parse_call_array_arg(ns_ctx *ctx, const char *raw, int *mode, char **name_out) {
    const char *a = raw;
    size_t len;
    *name_out = NULL;
    while (*a && ns_is_ws(*a)) a++;
    len = strlen(a);
    while (len > 0 && ns_is_ws(a[len - 1])) len--;
    if (len >= 2 && a[0] == '[' && a[len - 1] == ']') {
        *mode = 3;
        *name_out = dup_span(ctx, a, a + len);
        return *name_out != NULL;
    }
    if (len > 4 && strncmp(a, "copy", 4) == 0) {
        const char *q = a + 4;
        while (*q && ns_is_ws(*q)) q++;
        if (*q == '(') {
            size_t il;
            const char *ns;
            q++;
            while (*q && ns_is_ws(*q)) q++;
            ns = q;
            if (ident_with_dots_len(q, &il)) {
                q += il;
                while (*q && ns_is_ws(*q)) q++;
                if (*q == ')') {
                    q++;
                    while (*q && ns_is_ws(*q)) q++;
                    if (q == a + len) {
                        *mode = 2;
                        *name_out = dup_span(ctx, ns, ns + il);
                        return *name_out != NULL;
                    }
                }
            }
        }
    }
    if (len > 4 && strncmp(a, "mut", 3) == 0 && ns_is_ws(a[3])) {
        const char *q = a + 3;
        size_t il;
        while (*q && ns_is_ws(*q)) q++;
        if (ident_with_dots_len(q, &il) && q + il == a + len) {
            *mode = 1;
            *name_out = dup_span(ctx, q, q + il);
            return *name_out != NULL;
        }
    }
    {
        size_t il;
        if (ident_with_dots_len(a, &il) && a + il == a + len) {
            *mode = 0;
            *name_out = dup_span(ctx, a, a + len);
            return *name_out != NULL;
        }
    }
    return 0;
}

static int infer_literal_element(ns_ctx *ctx, const char *es, ns_value *out, ns_dtype *type,
                                 char *errbuf, size_t errcap) {
    size_t len = strlen(es);
    if (len >= 2 && es[0] == '"' && es[len - 1] == '"') {
        *out = ns_value_string_n(ctx, es + 1, len - 2);
        *type = NS_DT_STRING;
        return 0;
    }
    if (strcmp(es, "true") == 0) {
        *out = ns_value_bool(1);
        *type = NS_DT_BOOL;
        return 0;
    }
    if (strcmp(es, "false") == 0) {
        *out = ns_value_bool(0);
        *type = NS_DT_BOOL;
        return 0;
    }
    if (len > 0) {
        char *endp = NULL;
        double d = strtod(es, &endp);
        if (endp && *endp == '\0' && endp != es && isfinite(d) && !isnan(d)) {
            *out = ns_value_float(d);
            out->kind = NS_VAL_NUMBER;
            *type = (floor(d) == d) ? NS_DT_INT : NS_DT_FLOAT;
            return 0;
        }
    }
    ns_i18n_format(ctx->cfg.lang, "array_literal_element_unresolvable", errbuf, errcap, "value", es,
                   NULL);
    return -1;
}

static int array_elem_fits(ns_dtype from, ns_dtype to) {
    if (to == NS_DT_NUMBER)
        return from == NS_DT_INT || from == NS_DT_FLOAT || from == NS_DT_NUMBER;
    return from == to;
}

static void warn_number_compat_at(ns_ctx *ctx, ns_dtype from, ns_dtype to, int line0) {
    if (to == NS_DT_NUMBER && from != NS_DT_NUMBER) {
        report_warn_key_at(ctx, line0 + 1, "arr_elem_number_compat", "actual",
                           ns_dtype_name(from), "expected", ns_dtype_name(to), NULL);
    }
}

static const char *array_arg_mode_name(int mode) {
    switch (mode) {
    case 1: return "mut";
    case 2: return "copy";
    default: return "ref";
    }
}

static void execute_call_host(ns_ctx *ctx, const char *name, const char *args_str,
                              const char *result_var);

#define NS_CALL_CACHE_MAX 256

static ns_call_cache_entry *call_cache_find(ns_ctx *ctx, const char *params, ns_module *mod) {
    size_t i;
    for (i = 0; i < ctx->n_call_cache; i++) {
        ns_call_cache_entry *e = &ctx->call_cache[i];
        if (e->params == params && e->module == mod) return e;
    }
    return NULL;
}

static ns_call_cache_entry *call_cache_add(ns_ctx *ctx, const char *params, ns_module *mod) {
    ns_call_cache_entry *e;
    if (ctx->n_call_cache >= NS_CALL_CACHE_MAX) return NULL;
    if (ctx->n_call_cache == ctx->cap_call_cache) {
        size_t ncap = ctx->cap_call_cache ? ctx->cap_call_cache * 2 : 16;
        ns_call_cache_entry *ne =
            (ns_call_cache_entry *)ns_alloc_mem(&ctx->alloc, sizeof(*ne) * ncap);
        if (!ne) return NULL;
        if (ctx->call_cache) {
            if (ctx->n_call_cache > 0) memcpy(ne, ctx->call_cache, sizeof(*ne) * ctx->n_call_cache);
            ns_free_mem(&ctx->alloc, ctx->call_cache);
        }
        ctx->call_cache = ne;
        ctx->cap_call_cache = ncap;
    }
    e = &ctx->call_cache[ctx->n_call_cache++];
    memset(e, 0, sizeof *e);
    e->params = params;
    e->module = mod;
    return e;
}

static void call_cache_drop_last(ns_ctx *ctx) {
    ns_call_cache_entry *e;
    size_t k;
    if (ctx->n_call_cache == 0) return;
    e = &ctx->call_cache[ctx->n_call_cache - 1];
    if (e->name) ns_free_mem(&ctx->alloc, e->name);
    if (e->args_str) ns_free_mem(&ctx->alloc, e->args_str);
    if (e->result_var) ns_free_mem(&ctx->alloc, e->result_var);
    if (e->parts) {
        for (k = 0; k < e->nparts; k++) {
            if (e->parts[k]) ns_free_mem(&ctx->alloc, e->parts[k]);
        }
        ns_free_mem(&ctx->alloc, e->parts);
    }
    ctx->n_call_cache--;
}

static void execute_call(ns_ctx *ctx, const char *params) {
    const char *s = params;
    const char *lp;
    const char *arrow;
    const char *rp;
    const char *name_start, *name_end;
    char *name = NULL;
    char *args_str = NULL;
    char *result_var = NULL;
    char name_stack[256];
    char args_stack[512];
    char result_stack[256];
    int name_heap = 0, args_heap = 0, result_heap = 0, params_heap = 0;
    ns_value vals_stack[8];
    int arg_modes_stack[8];
    char *arg_names_stack[8];
    ns_func_info *func = NULL;
    ns_value *vals = NULL;
    int *arg_modes = NULL;
    char **arg_names = NULL;
    char **parts = NULL;
    size_t nvals = 0;
    ns_call_cache_entry *ce = NULL;
    int from_cache = 0;
    int parts_owned = 0;
    int resolution_cached = 0;
    int old_pc = ctx->pc;
    int frame_id;
    int call_var_start;
    int body_start;
    int i;
    ns_module *target_mod = NULL;
    ns_exec_state saved_ctx;
    int has_saved_ctx = 0;
    memset(&saved_ctx, 0, sizeof saved_ctx);

    if (ctx->debug_level >= 1)
        dbg_msg(ctx, 1, "dbg_start_func_call", "params", params ? params : "", NULL);
    if (ctx->debug_level == 0) {
        ce = call_cache_find(ctx, params, ctx->current_module);
        if (ce) {
            name = ce->name;
            args_str = ce->args_str;
            result_var = ce->result_var;
            from_cache = 1;
            if (ce->resolved) {
                func = ce->func;
                target_mod = ce->target_mod;
                resolution_cached = 1;
            }
        }
    }
    if (from_cache) goto parsed_syntax;
    lp = strchr(s, '(');
    if (!lp) {
        ns_report_key(ctx, NS_EXC_SYNTAX, 0, "call_format", NULL);
        return;
    }
    name_start = s;
    name_end = lp;
    if (name_end == name_start) {
        ns_report_key(ctx, NS_EXC_SYNTAX, 0, "call_format", NULL);
        return;
    }
    {
        const char *t;
        for (t = name_start; t < name_end; t++) {
            char c = *t;
            if (!(is_ascii_alnum_(c) || c == '.')) {
                ns_report_key(ctx, NS_EXC_SYNTAX, 0, "call_format", NULL);
                return;
            }
        }
    }
    arrow = strstr(lp, "->");
    if (arrow) {
        const char *before = arrow;
        while (before > lp + 1 && ns_is_ws(before[-1])) before--;
        if (before <= lp + 1 || before[-1] != ')') {
            ns_report_key(ctx, NS_EXC_SYNTAX, 0, "call_format", NULL);
            return;
        }
        rp = before - 1;
        {
            const char *q = arrow + 2;
            const char *e;
            while (ns_is_ws(*q)) q++;
            e = q;
            while (*e) e++;
            {
                size_t rlen = (size_t)(e - q);
                if (rlen < sizeof result_stack) {
                    memcpy(result_stack, q, rlen);
                    result_stack[rlen] = '\0';
                    result_var = result_stack;
                } else {
                    result_var = dup_span(ctx, q, e);
                    result_heap = 1;
                }
            }
            if (!result_var || !result_var[0]) {
                if (result_heap && result_var) ns_free_mem(&ctx->alloc, result_var);
                ns_report_key(ctx, NS_EXC_SYNTAX, 0, "call_format", NULL);
                return;
            }
            {
                const char *t;
                for (t = result_var; *t; t++) {
                    if (!is_ascii_alnum_(*t)) {
                        if (result_heap) ns_free_mem(&ctx->alloc, result_var);
                        ns_report_key(ctx, NS_EXC_SYNTAX, 0, "call_format", NULL);
                        return;
                    }
                }
            }
        }
    } else {
        size_t slen = strlen(s);
        if (slen == 0 || s[slen - 1] != ')') {
            ns_report_key(ctx, NS_EXC_SYNTAX, 0, "call_format", NULL);
            return;
        }
        rp = s + slen - 1;
        if (rp <= lp) {
            ns_report_key(ctx, NS_EXC_SYNTAX, 0, "call_format", NULL);
            return;
        }
    }
    {
        size_t nlen = (size_t)(name_end - name_start);
        size_t alen = (size_t)(rp - (lp + 1));
        if (nlen < sizeof name_stack) {
            memcpy(name_stack, name_start, nlen);
            name_stack[nlen] = '\0';
            name = name_stack;
        } else {
            name = dup_span(ctx, name_start, name_end);
            name_heap = 1;
        }
        if (alen < sizeof args_stack) {
            memcpy(args_stack, lp + 1, alen);
            args_stack[alen] = '\0';
            args_str = args_stack;
        } else {
            args_str = dup_span(ctx, lp + 1, rp);
            args_heap = 1;
        }
    }
    if (!name || !args_str) goto cleanup;
    if (ctx->debug_level == 0) {
        ce = call_cache_add(ctx, params, ctx->current_module);
        if (ce) {
            ce->name = xstrdup(ctx, name);
            ce->args_str = xstrdup(ctx, args_str);
            ce->result_var = result_var ? xstrdup(ctx, result_var) : NULL;
            if (!ce->name || !ce->args_str || (result_var && !ce->result_var)) {
                call_cache_drop_last(ctx);
                ce = NULL;
            } else if (args_str[0] == '\0') {
                ce->parts_cached = 1;
            }
        }
    }
parsed_syntax:
    if (!resolution_cached) {
        {
            const char *dot = strchr(name, '.');
            if (!dot) {
                func = find_func(ctx, name);
                if (func && ctx->current_module) target_mod = ctx->current_module;
            } else {
                char *obj = dup_span(ctx, name, dot);
                const char *member = dot + 1;
                int obj_found = 0;
                ns_module *objmod = NULL;
                if (obj) {
                    size_t k;
                    if (ctx->current_module) {
                        for (k = 0; k < ctx->current_module->nuses; k++) {
                            if (strcmp(ctx->current_module->uses[k].obj_name, obj) == 0) {
                                objmod = ctx->current_module->uses[k].mod;
                                obj_found = 1;
                                break;
                            }
                        }
                    } else {
                        for (k = 0; k < ctx->nprogram_uses; k++) {
                            if (strcmp(ctx->program_uses[k].obj_name, obj) == 0) {
                                objmod = ctx->program_uses[k].mod;
                                obj_found = 1;
                                break;
                            }
                        }
                    }
                    ns_free_mem(&ctx->alloc, obj);
                }
                if (obj_found) {
                    func = find_func_in_module(objmod, member);
                    target_mod = objmod;
                }
                if (!func && !obj_found && ns_host_func_exists(ctx, name)) {
                    execute_call_host(ctx, name, args_str, result_var);
                    goto cleanup;
                }
                if (!func) {
                    ns_throw_key(ctx, NS_EXC_REFERENCE, "func_undefined", "name", name, NULL);
                    goto cleanup;
                }
            }
        }
        if (!func) {
            if (ns_host_func_exists(ctx, name)) {
                execute_call_host(ctx, name, args_str, result_var);
                goto cleanup;
            }
            ns_throw_key(ctx, NS_EXC_REFERENCE, "func_undefined", "name", name, NULL);
            goto cleanup;
        }
        if (ce) {
            ce->func = func;
            ce->target_mod = target_mod;
            ce->resolved = 1;
        }
    }
    if (ctx->debug_level >= 2) {
        char dump[4096], head[256], msg[4608];
        dump_func_info(ctx, func, dump, sizeof dump);
        ns_i18n_format(ctx->cfg.lang, "dbg_func_info", head, sizeof head, NULL);
        snprintf(msg, sizeof msg, "%s %s", head, dump);
        debug_log(ctx, 2, msg);
    }
    if (!result_var && !func->is_void) {
        ns_report_key(ctx, NS_EXC_TYPE, 0, "func_result_var_missing", "name", name, NULL);
        goto cleanup;
    }
    if (result_var && func->is_void) {
        ns_report_key(ctx, NS_EXC_TYPE, 0, "func_result_var_unexpected", "name", name, NULL);
        goto cleanup;
    }
    if (func->nparams > 0) {
        if (func->nparams <= (int)(sizeof vals_stack / sizeof vals_stack[0])) {
            vals = vals_stack;
            arg_modes = arg_modes_stack;
            arg_names = arg_names_stack;
        } else {
            params_heap = 1;
            vals = (ns_value *)ns_alloc_mem(&ctx->alloc, sizeof(ns_value) * func->nparams);
            arg_modes = (int *)ns_alloc_mem(&ctx->alloc, sizeof(int) * func->nparams);
            arg_names = (char **)ns_alloc_mem(&ctx->alloc, sizeof(char *) * func->nparams);
        }
        if (!vals || !arg_modes || !arg_names) goto cleanup;
        for (i = 0; i < (int)func->nparams; i++) {
            vals[i] = ns_value_undefined();
            arg_modes[i] = -1;
            arg_names[i] = NULL;
        }
    }
    if (from_cache && ce && ce->parts_cached) {
        parts = ce->parts;
        nvals = ce->nparts;
    } else if (args_str[0]) {
        parts = split_call_args(ctx, args_str, &nvals);
        parts_owned = 1;
        if (ce && parts) {
            ce->parts = parts;
            ce->nparts = nvals;
            ce->parts_cached = 1;
            parts_owned = 0;
        }
    }
    if (args_str[0]) {
        size_t nparse;
        if (nvals < func->nparams) {
            char eb[32], ab[32];
            snprintf(eb, sizeof eb, "%lu", (unsigned long)func->nparams);
            snprintf(ab, sizeof ab, "%lu", (unsigned long)nvals);
            ns_report_key(ctx, NS_EXC_TYPE, 0, "func_arg_count_insufficient", "name", name,
                          "expected", eb, "actual", ab, NULL);
            goto cleanup;
        }
        if (nvals > func->nparams) {
            report_warn_key(ctx, "func_extra_args_ignored", "name", name, NULL);
        }
        nparse = nvals < func->nparams ? nvals : func->nparams;
        for (i = 0; i < (int)nparse; i++) {
            ns_func_param *p = &func->params[i];
            if (p->type == NS_DT_ARRAY) {
                int mode = -1;
                char *aname = NULL;
                if (!parse_call_array_arg(ctx, parts[i], &mode, &aname)) {
                    char ib[32];
                    snprintf(ib, sizeof ib, "%d", i + 1);
                    ns_report_key(ctx, NS_EXC_TYPE, 0, "func_array_arg_format", "name", name,
                                  "argIndex", ib, NULL);
                    goto cleanup;
                }
                if (p->is_mutable && mode != 1 && mode != 2) {
                    ns_report_key(ctx, NS_EXC_TYPE, 0, "func_mut_param_requires_mut", "name",
                                  p->name, NULL);
                    ns_free_mem(&ctx->alloc, aname);
                    goto cleanup;
                }
                if (!p->is_mutable && mode == 1) {
                    ns_report_key(ctx, NS_EXC_TYPE, 0, "func_readonly_param_no_mut", "name",
                                  p->name, NULL);
                    ns_free_mem(&ctx->alloc, aname);
                    goto cleanup;
                }
                arg_modes[i] = mode;
                arg_names[i] = aname;
                continue;
            }
            if (parse_value(ctx, parts[i], p->type, &vals[i]) != 0) {
                /* TS parseValue 抛出的参数解析异常统一降级为 func_arg_type_error */
                ctx->exc_type = NS_EXC_NONE;
                if (ctx->exc_msg) {
                    ns_free_mem(&ctx->alloc, ctx->exc_msg);
                    ctx->exc_msg = NULL;
                }
                {
                    char ib[32];
                    snprintf(ib, sizeof ib, "%d", i + 1);
                    ns_report_key(ctx, NS_EXC_TYPE, 0, "func_arg_type_error", "name", name,
                                  "argIndex", ib, NULL);
                }
                goto cleanup;
            }
        }
    } else if (func->nparams > 0) {
        char eb[32];
        snprintf(eb, sizeof eb, "%lu", (unsigned long)func->nparams);
        ns_report_key(ctx, NS_EXC_TYPE, 0, "func_arg_count_missing", "name", name, "expected", eb,
                      NULL);
        goto cleanup;
    }

    frame_id = ++ctx->call_frame_id;
    call_var_start = (int)ctx->nlocals;
    if (ctx->debug_level >= 2) {
        char dump[4096], head[256], msg[4608];
        char argsdump[2048];
        char cbuf[32], lbuf[32];
        size_t argc = func->nparams > 0 ? func->nparams : 0;
        dump_call_args(ctx, func, vals, arg_modes, arg_names, argc, argsdump, sizeof argsdump);
        dbg_msg(ctx, 2, "dbg_func_start_passing", "funcName", name, NULL);
        dump_func_info(ctx, func, dump, sizeof dump);
        ns_i18n_format(ctx->cfg.lang, "dbg_func_info", head, sizeof head, NULL);
        snprintf(msg, sizeof msg, "%s %s", head, dump);
        debug_log(ctx, 2, msg);
        snprintf(cbuf, sizeof cbuf, "%lu", (unsigned long)func->nparams);
        ns_i18n_format(ctx->cfg.lang, "dbg_param_count", head, sizeof head, "count", cbuf, NULL);
        snprintf(msg, sizeof msg, "%s %s", head, argsdump);
        debug_log(ctx, 2, msg);
        dbg_msg(ctx, 2, "dbg_param_loop_start", NULL);
        ns_i18n_format(ctx->cfg.lang, "dbg_func_call_args", head, sizeof head, "funcName",
                       name, NULL);
        snprintf(lbuf, sizeof lbuf, "%d", old_pc + 1);
        ns_i18n_format(ctx->cfg.lang, "dbg_curr_line", cbuf, sizeof cbuf, "line", lbuf, NULL);
        snprintf(msg, sizeof msg, "%s %s %s", head, argsdump, cbuf);
        debug_log(ctx, 2, msg);
    }
    ctx->frame_owner_override = target_mod;
    ctx->has_frame_owner_override = 1;
    for (i = 0; i < (int)func->nparams; i++) {
        char numbuf[32], slotbuf[32];
        if (ctx->debug_level >= 3) {
            snprintf(numbuf, sizeof numbuf, "%d", i);
            dbg_msg(ctx, 3, "dbg_loop_index", "i", numbuf, NULL);
        }
        if (ctx->debug_level >= 2)
            dbg_msg(ctx, 2, "dbg_set_param", "paramName",
                    func->params[i].name ? func->params[i].name : "", "paramType",
                    ns_dtype_name(func->params[i].type), NULL);
        if (func->params[i].type == NS_DT_ARRAY) {
            int mode = arg_modes[i];
            const char *aname = arg_names[i] ? arg_names[i] : "";
            ns_dtype pelem = func->params[i].array_elem;
            ns_value arrv = ns_value_undefined();
            int is_ro = 0;
            if (mode == 3) {
                size_t rawlen = strlen(aname);
                char *inner;
                char **elems = NULL;
                size_t ne = 0, k;
                ns_value *evs = NULL;
                ns_dtype first_type = NS_DT_NUMBER;
                inner = dup_span(ctx, aname + 1, aname + rawlen - 1);
                split_array_elements_raw(ctx, inner ? inner : "", &elems, &ne);
                if (inner) ns_free_mem(&ctx->alloc, inner);
                if (ne > 0) {
                    evs = (ns_value *)ns_alloc_mem(&ctx->alloc, sizeof(ns_value) * ne);
                    if (evs) {
                        for (k = 0; k < ne; k++) evs[k] = ns_value_undefined();
                    }
                }
                for (k = 0; k < ne; k++) {
                    ns_value ev;
                    ns_dtype et;
                    char errbuf[256];
                    size_t j;
                    if (!evs ||
                        infer_literal_element(ctx, elems[k], &ev, &et, errbuf, sizeof errbuf) != 0) {
                        for (j = 0; j < k && evs; j++) ns_release(&evs[j]);
                        if (evs) ns_free_mem(&ctx->alloc, evs);
                        for (j = 0; j < ne; j++) {
                            if (elems[j]) ns_free_mem(&ctx->alloc, elems[j]);
                        }
                        if (elems) ns_free_mem(&ctx->alloc, elems);
                        if (!evs) {
                            char ebuf[128], msg[256];
                            ns_i18n_format(ctx->cfg.lang, "array_literal_element_unresolvable", ebuf,
                                           sizeof ebuf, "value", "", NULL);
                            snprintf(msg, sizeof msg, "%s", ebuf);
                            ns_report_key(ctx, NS_EXC_TYPE, 0, "array_literal_arg_parse_failed",
                                          "error", msg, NULL);
                        } else {
                            ns_report_key(ctx, NS_EXC_TYPE, 0, "array_literal_arg_parse_failed",
                                          "error", errbuf, NULL);
                        }
                        cleanup_frame_locals(ctx, frame_id);
                        goto cleanup;
                    }
                    evs[k] = ev;
                    if (k == 0) first_type = et;
                }
                for (k = 0; k < ne; k++) {
                    if (elems[k]) ns_free_mem(&ctx->alloc, elems[k]);
                }
                if (elems) ns_free_mem(&ctx->alloc, elems);
                if (pelem != NS_DT_UNDEFINED && ne > 0) {
                    if (!array_elem_fits(first_type, pelem)) {
                        for (k = 0; k < ne; k++) ns_release(&evs[k]);
                        ns_free_mem(&ctx->alloc, evs);
                        ns_report_key(ctx, NS_EXC_TYPE, 0, "array_elem_type_mismatch", "expected",
                                      ns_dtype_name(pelem), "actual", ns_dtype_name(first_type),
                                      NULL);
                        cleanup_frame_locals(ctx, frame_id);
                        goto cleanup;
                    }
                    warn_number_compat_at(ctx, first_type, pelem, old_pc);
                }
                arrv = ns_array_new_with_len(ctx, ne, ne > 0 ? first_type : NS_DT_NUMBER);
                for (k = 0; k < ne; k++) ns_array_set_elem(&arrv, k, evs[k]);
                if (evs) ns_free_mem(&ctx->alloc, evs);
                is_ro = 1;
                push_local_array_raw(ctx, func->params[i].name, arrv, func->start_line + 1,
                                     func->end_line, frame_id, 0, is_ro);
                if (ctx->debug_level >= 2) {
                    char lbuf[32];
                    snprintf(lbuf, sizeof lbuf, "%lu", (unsigned long)ne);
                    dbg_msg(ctx, 2, "dbg_array_param_literal", "paramName",
                            func->params[i].name ? func->params[i].name : "", "length", lbuf, NULL);
                }
            } else {
                int is_glb = starts_with(aname, "global.");
                ns_var *av = ns_get_array_var_logged(ctx, aname, old_pc, is_glb);
                ns_dtype aet;
                char lbuf[32];
                if (!av || av->type != NS_DT_ARRAY) {
                    ns_report_key(ctx, NS_EXC_TYPE, 0, "arr_arg_not_array", "name", aname, NULL);
                    cleanup_frame_locals(ctx, frame_id);
                    goto cleanup;
                }
                aet = ns_array_elem_type(&av->value);
                if (pelem != NS_DT_UNDEFINED && aet != NS_DT_UNDEFINED &&
                    !array_elem_fits(aet, pelem)) {
                    ns_report_key(ctx, NS_EXC_TYPE, 0, "array_elem_type_mismatch", "expected",
                                  ns_dtype_name(pelem), "actual", ns_dtype_name(aet), NULL);
                    cleanup_frame_locals(ctx, frame_id);
                    goto cleanup;
                }
                if (pelem != NS_DT_UNDEFINED && aet != NS_DT_UNDEFINED)
                    warn_number_compat_at(ctx, aet, pelem, old_pc);
                if (mode == 2) arrv = ns_array_deep_copy(ctx, &av->value);
                else arrv = ns_value_clone(&av->value);
                is_ro = (mode == 2) ? 0 : !func->params[i].is_mutable;
                push_local_array_raw(ctx, func->params[i].name, arrv, func->start_line + 1,
                                     func->end_line, frame_id, 0, is_ro);
                if (ctx->debug_level >= 2) {
                    snprintf(lbuf, sizeof lbuf, "%lu", (unsigned long)ns_array_len(&av->value));
                    dbg_msg(ctx, 2, "dbg_array_param_bound", "paramName",
                            func->params[i].name ? func->params[i].name : "", "mode",
                            array_arg_mode_name(mode), "length", lbuf, "readonly",
                            is_ro ? "true" : "false", NULL);
                }
            }
            continue;
        }
        add_variable_ex(ctx, func->params[i].name, &vals[i], func->params[i].type,
                        func->start_line + 1, func->end_line, 0, 0, frame_id, 1,
                        ctx->debug_level == 0);
        if (ctx->debug_level >= 2) {
            snprintf(slotbuf, sizeof slotbuf, "%d", i);
            dbg_msg(ctx, 2, "dbg_param_bound_slot", "paramName",
                    func->params[i].name ? func->params[i].name : "", "slot", slotbuf, NULL);
        }
    }
    if (ctx->debug_level >= 2) dbg_msg(ctx, 2, "dbg_param_loop_end", NULL);
    /* M5：参数已在调用方上下文解析/绑定；模块函数体执行前切换上下文（同模块递归不重复切换） */
    if (target_mod && target_mod != ctx->current_module) {
        module_ctx_push(ctx, target_mod, &saved_ctx);
        has_saved_ctx = 1;
    }
    body_start = func->start_line + 1;
    while (body_start < func->end_line) {
        const char *bl = ctx->prog->lines[body_start].text;
        if (bl[0] == '\0' || bl[0] == ':') {
            body_start++;
            continue;
        }
        break;
    }
    if (!func->is_void && func->return_var_name) {
        ns_value u = ns_value_undefined();
        add_variable_ex(ctx, func->return_var_name, &u, func->return_type, body_start,
                        func->end_line, 0, 0, frame_id, 1, ctx->debug_level == 0);
    }
    if (ctx->debug_level >= 3) {
        char dump[4096], head[256], msg[4608];
        dump_local_vars(ctx, dump, sizeof dump);
        ns_i18n_format(ctx->cfg.lang, "dbg_current_local_var_details", head, sizeof head, NULL);
        snprintf(msg, sizeof msg, "%s %s", head, dump);
        debug_log(ctx, 3, msg);
    }
    if (ctx->debug_level >= 2)
        dbg_msg(ctx, 2, "dbg_func_param_done", "funcName", name, NULL);
    if (ctx->debug_level >= 3) dbg_msg(ctx, 3, "dbg_check_params_added", NULL);
    if (ctx->debug_level >= 3) {
        for (i = 0; i < (int)func->nparams; i++) {
            const char *pn = func->params[i].name ? func->params[i].name : "";
            int found = 0;
            int j;
            for (j = 0; j < (int)ctx->nlocals; j++) {
                if (strcmp(ctx->locals[j].name, pn) == 0) {
                    char ibuf[32];
                    snprintf(ibuf, sizeof ibuf, "%d", j);
                    dbg_msg(ctx, 3, "dbg_param_index", "paramName", pn, "index", ibuf, NULL);
                    found = 1;
                    break;
                }
            }
            if (!found) dbg_msg(ctx, 3, "dbg_param_not_found", "paramName", pn, NULL);
        }
        dbg_msg(ctx, 3, "dbg_check_params_detail", NULL);
        for (i = 0; i < (int)func->nparams; i++) {
            const char *pn = func->params[i].name ? func->params[i].name : "";
            int found = 0;
            int j;
            for (j = 0; j < (int)ctx->nlocals; j++) {
                if (strcmp(ctx->locals[j].name, pn) == 0) {
                    char ibuf[32], vbuf[128], sbuf[32], ebuf[16];
                    ns_var *lv = &ctx->locals[j];
                    snprintf(ibuf, sizeof ibuf, "%d", j);
                    ns_debug_value_text(ctx, &lv->value, vbuf, sizeof vbuf, 0);
                    format_scope_bounds(lv, sbuf, sizeof sbuf, ebuf, sizeof ebuf);
                    dbg_msg(ctx, 3, "dbg_param_detail", "paramName", pn, "index", ibuf, "value",
                            vbuf, "type", ns_dtype_name(lv->type), "scopeStart", sbuf, "scopeEnd",
                            ebuf, NULL);
                    if (lv->type != func->params[i].type)
                        dbg_msg(ctx, 3, "dbg_warn_param_type", "paramName", pn, "expected",
                                ns_dtype_name(func->params[i].type), "actual",
                                ns_dtype_name(lv->type), NULL);
                    found = 1;
                    break;
                }
            }
            if (!found) dbg_msg(ctx, 3, "dbg_param_not_found", "paramName", pn, NULL);
        }
    }
    ctx->pc = func->start_line;
    if (ctx->debug_level >= 2) {
        char lbuf[32], sbuf[32], ebuf[16];
        snprintf(lbuf, sizeof lbuf, "%d", body_start + 1);
        snprintf(sbuf, sizeof sbuf, "%d", body_start + 1);
        if (func->end_line == -1) snprintf(ebuf, sizeof ebuf, "%s", "末行");
        else snprintf(ebuf, sizeof ebuf, "%d", func->end_line + 1);
        dbg_msg(ctx, 2, "dbg_func_body_start", "line", lbuf, NULL);
        dbg_msg(ctx, 2, "dbg_func_scope_details", "funcName", name, NULL);
        dbg_msg(ctx, 2, "dbg_return_var_scope", "name", result_var ? result_var : "undefined",
                "scopeStart", sbuf, "scopeEnd", ebuf, NULL);
        dbg_msg(ctx, 2, "dbg_param_scope", "scopeStart", sbuf, "scopeEnd", ebuf, NULL);
    }
    {
        ns_cf_block *b = cf_push(ctx, NS_CF_FUNCTION);
        if (b) {
            if (ctx->debug_level == 0 && ce) {
                b->func_name = func->name;
                b->func_name_borrowed = 1;
                b->return_var_name = ce->result_var;
                b->return_var_name_borrowed = ce->result_var != NULL;
            } else {
                b->func_name = xstrdup(ctx, func->name);
                b->return_var_name = result_var ? xstrdup(ctx, result_var) : NULL;
            }
            b->func_start = func->start_line;
            b->func_end = func->end_line;
            b->start = func->start_line;
            b->call_from = old_pc;
            b->frame_id = frame_id;
            b->frame_var_start = call_var_start;
            b->module = target_mod;
            if (has_saved_ctx) {
                b->has_saved_ctx = 1;
                b->saved_ctx = saved_ctx;
            }
        } else if (has_saved_ctx) {
            module_ctx_pop(ctx, &saved_ctx);
        }
    }
    if (ctx->debug_level >= 2) {
        char dump[4096], head[256], msg[4608];
        dump_control_flow_stack(ctx, dump, sizeof dump);
        ns_i18n_format(ctx->cfg.lang, "dbg_control_flow_stack", head, sizeof head, NULL);
        snprintf(msg, sizeof msg, "%s %s", head, dump);
        debug_log(ctx, 2, msg);
    }

cleanup:
    ctx->has_frame_owner_override = 0;
    ctx->frame_owner_override = NULL;
    if (vals) {
        for (i = 0; i < (int)func->nparams; i++) ns_release(&vals[i]);
        if (params_heap) ns_free_mem(&ctx->alloc, vals);
    }
    if (arg_names) {
        if (func) {
            for (i = 0; i < (int)func->nparams; i++) {
                if (arg_names[i]) ns_free_mem(&ctx->alloc, arg_names[i]);
            }
        }
        if (params_heap) ns_free_mem(&ctx->alloc, arg_names);
    }
    if (params_heap) {
        if (arg_modes) ns_free_mem(&ctx->alloc, arg_modes);
    }
    if (parts && parts_owned) free_strv(ctx, parts, nvals);
    if (name_heap && name) ns_free_mem(&ctx->alloc, name);
    if (args_heap && args_str) ns_free_mem(&ctx->alloc, args_str);
    if (result_heap && result_var) ns_free_mem(&ctx->alloc, result_var);
}

/* 宿主函数调用结果赋给脚本变量（对齐 TS assignJsResult：已存在按类型赋值/数组覆盖；
 * 未声明则新建局部变量；数组结果覆盖已有变量时要求已有变量也是数组） */
static void assign_host_result(ns_ctx *ctx, const char *result_var, ns_value *rv) {
    const char *name = result_var;
    int force_global = 0;
    ns_var *existing;
    if (starts_with(name, "global.")) {
        force_global = 1;
        name += 7;
    }
    existing = ns_get_var_info(ctx, name, ctx->pc, force_global);
    if (existing) {
        if (rv->kind == NS_VAL_ARRAY) {
            if (existing->type != NS_DT_ARRAY) {
                ns_report_key(ctx, NS_EXC_TYPE, 0, "result_var_not_array", "name", result_var, NULL);
                return;
            }
            ns_release(&existing->value);
            existing->value = *rv;
            rv->kind = NS_VAL_UNDEFINED;
            existing->is_readonly_array = 0;
            return;
        }
        if (set_variable(ctx, name, rv, ctx->pc, force_global)) return;
        return;
    }
    if (rv->kind == NS_VAL_ARRAY) {
        ns_value moved = *rv;
        int fid = current_func_frame_id(ctx);
        rv->kind = NS_VAL_UNDEFINED;
        push_local_array_raw(ctx, name, moved, ctx->pc, -1, fid, 0, 0);
        return;
    }
    if (rv->kind == NS_VAL_UNDEFINED) return;
    {
        ns_dtype dt;
        switch (rv->kind) {
        case NS_VAL_INT: dt = NS_DT_INT; break;
        case NS_VAL_FLOAT: dt = NS_DT_FLOAT; break;
        case NS_VAL_NUMBER: {
            double d = ns_value_number(rv);
            dt = (isfinite(d) && floor(d) == d) ? NS_DT_INT : NS_DT_FLOAT;
            break;
        }
        case NS_VAL_STRING: dt = NS_DT_STRING; break;
        case NS_VAL_BOOL: dt = NS_DT_BOOL; break;
        default: dt = NS_DT_UNDEFINED; break;
        }
        add_variable_ex(ctx, name, rv, dt, ctx->pc, -1, 0, 0, -1, 1, 0);
    }
}

static void execute_call_host(ns_ctx *ctx, const char *name, const char *args_str,
                              const char *result_var) {
    char **parts = NULL;
    size_t nparts = 0, i;
    ns_value *argv = NULL;
    ns_value rv = ns_value_undefined();
    int rc;
    if (args_str && args_str[0]) {
        parts = split_call_args(ctx, args_str, &nparts);
        if (nparts > 0) {
            argv = (ns_value *)malloc(sizeof(ns_value) * nparts);
            if (!argv) {
                free_strv(ctx, parts, nparts);
                return;
            }
            for (i = 0; i < nparts; i++) argv[i] = ns_value_undefined();
        }
        for (i = 0; i < nparts; i++) {
            ns_expr_result r;
            memset(&r, 0, sizeof r);
            if (ns_expr_evaluate(ctx, parts[i], ctx->pc, &r) != 0) {
                size_t k;
                for (k = 0; k < i; k++) ns_release(&argv[k]);
                free(argv);
                free_strv(ctx, parts, nparts);
                return;
            }
            if (r.kind != NS_EXPR_VALUE) {
                ns_expr_result_clear(ctx, &r);
                for (i = 0; i < nparts; i++) ns_release(&argv[i]);
                free(argv);
                ns_report_key(ctx, NS_EXC_TYPE, 0, "js_global_arg_error", "arg", args_str, NULL);
                free_strv(ctx, parts, nparts);
                return;
            }
            argv[i] = r.value;
            r.value = ns_value_undefined();
            ns_expr_result_clear(ctx, &r);
        }
    }
    rc = ns_host_call_value(ctx, name, argv, nparts, &rv);
    if (argv) {
        for (i = 0; i < nparts; i++) ns_release(&argv[i]);
        free(argv);
    }
    if (parts) free_strv(ctx, parts, nparts);
    if (rc == 2) {
        ns_throw_key(ctx, NS_EXC_REFERENCE, "func_undefined", "name", name, NULL);
        return;
    }
    if (rc == 1) return; /* 宿主函数抛出的异常已设置 */
    if (result_var && result_var[0]) assign_host_result(ctx, result_var, &rv);
    ns_release(&rv);
}

static ns_func_info *find_func_at_line(ns_ctx *ctx, int line) {
    size_t i;
    for (i = 0; i < ctx->nfuncs; i++) {
        ns_func_info *f = &ctx->funcs[i];
        if (line >= f->start_line && (f->end_line == -1 || line <= f->end_line)) return f;
    }
    return NULL;
}

static int is_void_func_logged(ns_ctx *ctx, ns_func_info *func);

static void execute_return(ns_ctx *ctx, const char *params) {
    const char *var;
    ns_cf_block *blk;
    ns_func_info *func;
    ns_var *v;
    ns_value val;
    int call_from, frame_var_start, func_start, func_end;
    int host_call = 0;
    const char *ret_var_name;
    char ret_var_stack[256];
    int ret_var_heap = 0;
    ns_module *owner_mod = NULL;
    int has_saved_ctx = 0;
    ns_exec_state saved_ctx;
    memset(&saved_ctx, 0, sizeof saved_ctx);

    if (ctx->debug_level >= 2)
        dbg_msg(ctx, 2, "dbg_exec_return", "params", params ? params : "", NULL);
    var = params ? params : "";
    if (!var[0]) {
        ns_report_key(ctx, NS_EXC_SYNTAX, 0, "return_requires_var", NULL);
        return;
    }
    while (ctx->ncfs > 0 && ctx->cfs[ctx->ncfs - 1].kind != NS_CF_FUNCTION) {
        cf_pop(ctx);
    }
    if (ctx->ncfs == 0) {
        ns_report_key(ctx, NS_EXC_SYNTAX, 0, "return_outside_function", NULL);
        return;
    }
    blk = &ctx->cfs[ctx->ncfs - 1];
    (void)ns_slot_access_fast(ctx);
    if (ctx->pc < blk->func_start || ctx->pc > blk->func_end) {
        ns_func_info *cur = find_func_at_line(ctx, ctx->pc);
        if (!cur) {
            ns_report_key(ctx, NS_EXC_SYNTAX, 0, "return_outside_function", NULL);
            return;
        }
        if (!blk->func_name || strcmp(cur->name, blk->func_name) != 0) {
            ns_report_key(ctx, NS_EXC_UNKNOWN, 0, "return_stack_top_mismatch", NULL);
            return;
        }
    }
    func = find_func(ctx, blk->func_name ? blk->func_name : "");
    if (!func) {
        return;
    }
    if (func->return_var_name && strcmp(var, func->return_var_name) != 0) {
        ns_report_key(ctx, NS_EXC_TYPE, 0, "return_var_mismatch", "funcName", func->name,
                      "defReturnVar", func->return_var_name, "returnValue", var, NULL);
        return;
    }
    v = ns_get_var_info(ctx, var, ctx->pc, 0);
    if (!v) {
        if (!is_void_func_logged(ctx, func)) {
            ns_report_key(ctx, NS_EXC_TYPE, 0, "func_return_value_missing", "name", func->name,
                          "type", ns_dtype_name(func->return_type), NULL);
        } else {
            dbg_msg(ctx, 2, "dbg_no_return_undefined", NULL);
        }
        return;
    }
    val = ns_value_clone(&v->value);
    if (ctx->debug_level >= 2) {
        char vbuf[256];
        ns_debug_value_text(ctx, &val, vbuf, sizeof vbuf, 0);
        dbg_msg(ctx, 2, "dbg_return_from_var", "value", vbuf, NULL);
    }
    return_pool_set(ctx, func->name, var, &val, v->is_readonly_array,
                    ctx->debug_level == 0 ? 1 : 0);
    if (ctx->debug_level >= 2) {
        char vbuf[256];
        ns_debug_value_text(ctx, &val, vbuf, sizeof vbuf, 0);
        dbg_msg(ctx, 2, "dbg_store_return", "funcName", func->name ? func->name : "",
                "returnValueStr", var, "returnValue", vbuf, NULL);
        log_return_pool(ctx);
    }
    ns_release(&val);
    call_from = blk->call_from;
    frame_var_start = blk->frame_var_start;
    func_start = blk->func_start;
    func_end = blk->func_end;
    if (blk->return_var_name) {
        size_t rnlen = strlen(blk->return_var_name);
        if (rnlen < sizeof ret_var_stack) {
            memcpy(ret_var_stack, blk->return_var_name, rnlen + 1);
            ret_var_name = ret_var_stack;
        } else {
            ret_var_name = xstrdup(ctx, blk->return_var_name);
            ret_var_heap = 1;
        }
    } else {
        ret_var_name = NULL;
    }
    host_call = blk->is_host_call;
    owner_mod = blk->module;
    has_saved_ctx = blk->has_saved_ctx;
    if (has_saved_ctx) saved_ctx = blk->saved_ctx;
    cf_pop(ctx);
    cleanup_function_leak_frames(ctx, func_start, func_end);
    truncate_locals(ctx, frame_var_start);
    if (ctx->debug_level >= 2) {
        char dump[4096], head[256], msg[4608];
        dump_local_vars(ctx, dump, sizeof dump);
        ns_i18n_format(ctx->cfg.lang, "dbg_local_vars_after_cleanup", head, sizeof head, NULL);
        snprintf(msg, sizeof msg, "%s %s", head, dump);
        debug_log(ctx, 2, msg);
    }
    if (has_saved_ctx) module_ctx_pop(ctx, &saved_ctx);
    if (host_call) {
        ns_value hv;
        int hro = 0;
        if (return_pool_take(ctx, func->name, var, &hv, &hro)) {
            ns_release(&ctx->host_ret);
            ctx->host_ret = hv;
        } else {
            ns_release(&ctx->host_ret);
            ctx->host_ret = ns_value_undefined();
        }
        ctx->host_ret_set = 1;
        return_pool_clear_func(ctx, func->name);
    } else {
        handle_return_value_assignment(ctx, func, ret_var_name, call_from, owner_mod);
    }
    if (ctx->debug_level >= 2) {
        char dump[4096], head[256], msg[4608];
        dump_control_flow_stack(ctx, dump, sizeof dump);
        ns_i18n_format(ctx->cfg.lang, "dbg_control_stack_cleaned", head, sizeof head, NULL);
        snprintf(msg, sizeof msg, "%s %s", head, dump);
        debug_log(ctx, 2, msg);
    }
    if (ret_var_heap && ret_var_name) ns_free_mem(&ctx->alloc, (void *)ret_var_name);
    ctx->pc = call_from;
}

static int is_void_func_logged(ns_ctx *ctx, ns_func_info *func) {
    dbg_msg(ctx, 3, "dbg_check_void_func", "name", func->name ? func->name : "", NULL);
    return func->is_void;
}

static void execute_function_end_tag(ns_ctx *ctx) {
    ns_cf_block *blk;
    ns_func_info *func;
    int call_from, frame_var_start, func_start, func_end;
    int host_call = 0;
    char *ret_var_name;
    ns_module *owner_mod = NULL;
    int has_saved_ctx = 0;
    ns_exec_state saved_ctx;
    memset(&saved_ctx, 0, sizeof saved_ctx);
    if (ctx->ncfs == 0) {
        ns_report_key(ctx, NS_EXC_SYNTAX, 0, "stray_func_end_tag", NULL);
        return;
    }
    blk = &ctx->cfs[ctx->ncfs - 1];
    if (blk->kind != NS_CF_FUNCTION) {
        ns_report_key(ctx, NS_EXC_SYNTAX, 0, "unknown_func_end_tag", NULL);
        return;
    }
    func = find_func(ctx, blk->func_name ? blk->func_name : "");
    call_from = blk->call_from;
    frame_var_start = blk->frame_var_start;
    func_start = blk->func_start;
    func_end = blk->func_end;
    ret_var_name = blk->return_var_name ? xstrdup(ctx, blk->return_var_name) : NULL;
    host_call = blk->is_host_call;
    owner_mod = blk->module;
    has_saved_ctx = blk->has_saved_ctx;
    if (has_saved_ctx) saved_ctx = blk->saved_ctx;
    truncate_locals(ctx, frame_var_start);
    cf_pop(ctx);
    cleanup_function_leak_frames(ctx, func_start, func_end);
    if (has_saved_ctx) module_ctx_pop(ctx, &saved_ctx);
    if (func) {
        char dump[4096], head[512], msg[4608];
        dump_local_vars(ctx, dump, sizeof dump);
        ns_i18n_format(ctx->cfg.lang, "dbg_func_end_local_vars", head, sizeof head, "name",
                       func->name ? func->name : "", NULL);
        snprintf(msg, sizeof msg, "%s %s", head, dump);
        debug_log(ctx, 2, msg);
        if (!is_void_func_logged(ctx, func)) {
            ns_report_key(ctx, NS_EXC_TYPE, 0, "func_reached_end_no_return", "name", func->name,
                          "type", ns_dtype_name(func->return_type), NULL);
        } else {
            dbg_msg(ctx, 1, "dbg_func_void_return", "name", func->name ? func->name : "", NULL);
            if (host_call) {
                ns_release(&ctx->host_ret);
                ctx->host_ret = ns_value_undefined();
                ctx->host_ret_set = 1;
                return_pool_clear_func(ctx, func->name);
            } else {
                handle_return_value_assignment(ctx, func, ret_var_name, call_from, owner_mod);
            }
        }
    }
    if (ret_var_name) ns_free_mem(&ctx->alloc, ret_var_name);
    ctx->pc = call_from;
}

/* ---- try/catch/endtry ---- */
static int find_catch_line_prog(ns_ctx *ctx, ns_program *prog, int try_line) {
    int nested = 0;
    int i;
    if (!prog) prog = ctx->prog;
    for (i = try_line + 1; i < (int)prog->line_count; i++) {
        const char *line = prog->lines[i].text;
        if (strcmp(line, "try") == 0) {
            nested++;
        } else if (starts_with(line, "catch ")) {
            if (nested == 0) return i;
        } else if (strcmp(line, "endtry") == 0) {
            if (nested == 0) return -1;
            nested--;
        }
    }
    return -1;
}

static void execute_try(ns_ctx *ctx) {
    ns_cf_block *b;
    exc_push(ctx, NS_EXC_ENTRY_TRY, ctx->pc, NULL);
    b = cf_push(ctx, NS_CF_TRY);
    if (b) {
        b->start = ctx->pc;
        b->var_start = (int)ctx->nlocals;
        b->try_prog = ctx->prog;
    }
}

static void execute_catch(ns_ctx *ctx, const char *params) {
    char *trimmed = dup_span(ctx, params, params + strlen(params));
    char *error_name = NULL;
    if (!trimmed) return;
    /* 解析 (Exception Name) */
    {
        size_t len = strlen(trimmed);
        const char *p;
        const char *a, *b;
        char *inner = NULL;
        if (len >= 2 && trimmed[0] == '(' && trimmed[len - 1] == ')') {
            inner = dup_span(ctx, trimmed + 1, trimmed + len - 1);
        }
        if (!inner) {
            ns_report_key(ctx, NS_EXC_SYNTAX, 0, "catch_format", NULL);
            ns_free_mem(&ctx->alloc, trimmed);
            return;
        }
        p = inner;
        if (!starts_with(p, "Exception") || !ns_is_ws(p[9])) {
            ns_free_mem(&ctx->alloc, inner);
            ns_free_mem(&ctx->alloc, trimmed);
            ns_report_key(ctx, NS_EXC_SYNTAX, 0, "catch_format", NULL);
            return;
        }
        a = p + 9;
        while (*a && ns_is_ws(*a)) a++;
        b = a;
        while (*b) {
            if (!is_ascii_alnum_(b[0])) break;
            b++;
        }
        if (b == a || *b != '\0') {
            ns_free_mem(&ctx->alloc, inner);
            ns_free_mem(&ctx->alloc, trimmed);
            ns_report_key(ctx, NS_EXC_SYNTAX, 0, "catch_format", NULL);
            return;
        }
        error_name = dup_span(ctx, a, b);
        ns_free_mem(&ctx->alloc, inner);
    }
    ns_free_mem(&ctx->alloc, trimmed);

    if (ctx->has_pending) {
        char *msg = ctx->pending_msg;
        int line_no = ctx->pending_line;
        int endtry_line = -1;
        int nested = 1;
        int i = ctx->pc + 1;
        ctx->has_pending = 0;
        ctx->pending_msg = NULL;
        ctx->pending_type = NS_EXC_NONE;
        while (i < (int)ctx->prog->line_count && nested > 0) {
            const char *line = ctx->prog->lines[i].text;
            if (strcmp(line, "try") == 0) {
                nested++;
            } else if (strcmp(line, "endtry") == 0) {
                nested--;
                if (nested == 0) endtry_line = i;
            }
            i++;
        }
        if (endtry_line != -1) {
            ns_value sv = ns_value_string_n(ctx, msg ? msg : "", msg ? strlen(msg) : 0);
            add_variable(ctx, error_name, &sv, NS_DT_STRING, ctx->pc, endtry_line, 0, 0);
            ns_release(&sv);
        }
        {
            char dbg[1024];
            char numbuf[32];
            snprintf(numbuf, sizeof numbuf, "%d", line_no + 1);
            ns_i18n_format(ctx->cfg.lang, "dbg_catch_exception", dbg, sizeof dbg, "message",
                           msg ? msg : "", "line", numbuf, NULL);
            debug_log(ctx, 1, dbg);
        }
        if (msg) ns_free_mem(&ctx->alloc, msg);
        exc_push(ctx, NS_EXC_ENTRY_CATCH, ctx->pc, error_name);
        if (error_name) ns_free_mem(&ctx->alloc, error_name);
        return;
    }
    if (ctx->n_exc > 0 && ctx->exc_stack[ctx->n_exc - 1].kind == NS_EXC_ENTRY_TRY) {
        int nested = 1;
        int i = ctx->pc + 1;
        exc_pop(ctx);
        if (ctx->ncfs > 0 && ctx->cfs[ctx->ncfs - 1].kind == NS_CF_TRY) cf_pop(ctx);
        while (i < (int)ctx->prog->line_count && nested > 0) {
            const char *line = ctx->prog->lines[i].text;
            if (strcmp(line, "try") == 0) {
                nested++;
            } else if (strcmp(line, "endtry") == 0) {
                nested--;
                if (nested == 0) {
                    ctx->pc = i;
                    break;
                }
            }
            i++;
        }
        if (error_name) ns_free_mem(&ctx->alloc, error_name);
        return;
    }
    ns_report_key(ctx, NS_EXC_SYNTAX, 0, "catch_no_try", NULL);
    {
        int nested = 1;
        int i = ctx->pc + 1;
        while (i < (int)ctx->prog->line_count && nested > 0) {
            const char *line = ctx->prog->lines[i].text;
            if (strcmp(line, "try") == 0) {
                nested++;
            } else if (strcmp(line, "endtry") == 0) {
                nested--;
                if (nested == 0) {
                    ctx->pc = i - 1;
                    break;
                }
            }
            i++;
        }
    }
    if (error_name) ns_free_mem(&ctx->alloc, error_name);
}

static void execute_end_try(ns_ctx *ctx) {
    if (ctx->ncfs > 0 && ctx->cfs[ctx->ncfs - 1].kind == NS_CF_TRY) {
        ns_cf_block *top = &ctx->cfs[ctx->ncfs - 1];
        truncate_locals(ctx, top->var_start);
        cf_pop(ctx);
    }
    if (ctx->n_exc > 0) {
        ns_exc_entry_kind k = ctx->exc_stack[ctx->n_exc - 1].kind;
        if (k == NS_EXC_ENTRY_TRY || k == NS_EXC_ENTRY_CATCH) exc_pop(ctx);
    }
}

/* ---- assert ---- */
static void execute_assert(ns_ctx *ctx, const char *params) {
    char *trimmed = dup_span(ctx, params, params + strlen(params));
    size_t len;
    char *cond_expr;
    char dbg[1024];
    if (!trimmed) return;
    ns_i18n_format(ctx->cfg.lang, "dbg_exec_assert", dbg, sizeof dbg, "params", trimmed, NULL);
    debug_log(ctx, 1, dbg);
    len = strlen(trimmed);
    if (len < 2 || trimmed[0] != '(' || trimmed[len - 1] != ')') {
        ns_report_key(ctx, NS_EXC_SYNTAX, 0, "assert_need_parentheses", NULL);
        ns_free_mem(&ctx->alloc, trimmed);
        return;
    }
    cond_expr = dup_span(ctx, trimmed + 1, trimmed + len - 1);
    ns_free_mem(&ctx->alloc, trimmed);
    if (!cond_expr) return;
    {
        ns_expr_result res;
        if (ns_expr_evaluate(ctx, cond_expr, ctx->pc, &res) != 0) {
            /* TS assert 吞掉除 ASSERTION/input 外的求值异常，降级为 assert_condition_invalid */
            ctx->exc_type = NS_EXC_NONE;
            if (ctx->exc_msg) {
                ns_free_mem(&ctx->alloc, ctx->exc_msg);
                ctx->exc_msg = NULL;
            }
            ns_report_key(ctx, NS_EXC_SYNTAX, 0, "assert_condition_invalid", "expr", cond_expr,
                          NULL);
            ns_free_mem(&ctx->alloc, cond_expr);
            return;
        }
        if (res.kind != NS_EXPR_VALUE || res.value.kind != NS_VAL_BOOL) {
            const char *actual = res.kind != NS_EXPR_VALUE ? "object" : ns_typeof_name(&res.value);
            ns_report_key(ctx, NS_EXC_TYPE, 0, "cond_must_be_bool", "actualType", actual, NULL);
            ns_expr_result_clear(ctx, &res);
            ctx->pc += 2;
            ns_free_mem(&ctx->alloc, cond_expr);
            return;
        }
        if (res.value.as.b) {
            char ab[1024];
            ns_i18n_format(ctx->cfg.lang, "dbg_assert_true", ab, sizeof ab, "expr", cond_expr, NULL);
            debug_log(ctx, 1, ab);
            ns_expr_result_clear(ctx, &res);
            ctx->pc += 2;
            ns_free_mem(&ctx->alloc, cond_expr);
            return;
        }
        ns_expr_result_clear(ctx, &res);
        /* 条件为假：下一行为消息行 */
        ctx->pc++;
        if (ctx->pc < (int)ctx->prog->line_count) {
            const char *ml = ctx->prog->lines[ctx->pc].text;
            size_t mlen = strlen(ml);
            if (mlen < 2 || ml[0] != '"' || ml[mlen - 1] != '"') {
                ns_report_key(ctx, NS_EXC_SYNTAX, 0, "assert_message_quoted", NULL);
                ns_free_mem(&ctx->alloc, cond_expr);
                return;
            }
            ns_free_mem(&ctx->alloc, cond_expr);
            ctx->exc_msg = dup_span(ctx, ml + 1, ml + mlen - 1);
            ctx->exc_type = NS_EXC_ASSERTION;
            return;
        }
        ns_free_mem(&ctx->alloc, cond_expr);
    }
}

/* ---- purge ---- */
static void execute_purge(ns_ctx *ctx, const char *params) {
    char *p = dup_span(ctx, params, params + strlen(params));
    const char *except_pos;
    if (!p) return;
    {
        char dbg[1024];
        ns_i18n_format(ctx->cfg.lang, "dbg_exec_purge", dbg, sizeof dbg, "params", p, NULL);
        debug_log(ctx, 1, dbg);
    }
    except_pos = NULL;
    {
        const char *t = p;
        while ((t = strstr(t, "except")) != NULL) {
            if (t > p && ns_is_ws(t[-1]) && ns_is_ws(t[6])) {
                except_pos = t;
                break;
            }
            t += 6;
        }
    }
    if (strstr(p, "except") != NULL) {
        if (!except_pos) {
            ns_report_key(ctx, NS_EXC_SYNTAX, 0, "except_format_error", NULL);
            ns_free_mem(&ctx->alloc, p);
            return;
        }
        dbg_msg(ctx, 1, "dbg_except_matched", NULL);
        {
            char *before = dup_span(ctx, p, except_pos);
            char *after = dup_span(ctx, except_pos + 6, p + strlen(p));
            size_t nb = 0, na = 0;
            char **bt = split_ws(ctx, before, &nb);
            char **at = split_ws(ctx, after, &na);
            if (nb != 1 || !bt || strcmp(bt[0], "all") != 0) {
                ns_report_key(ctx, NS_EXC_SYNTAX, 0, "except_requires_all", NULL);
                free_strv(ctx, bt, nb);
                free_strv(ctx, at, na);
                ns_free_mem(&ctx->alloc, before);
                ns_free_mem(&ctx->alloc, after);
                ns_free_mem(&ctx->alloc, p);
                return;
            }
            {
                char vars[1024];
                size_t i;
                vars[0] = '\0';
                for (i = 0; i < na; i++) {
                    if (i > 0) strncat(vars, ",", sizeof vars - strlen(vars) - 1);
                    strncat(vars, at[i], sizeof vars - strlen(vars) - 1);
                }
                dbg_msg(ctx, 1, "dbg_except_vars", "vars", vars, NULL);
            }
            if (na == 0) {
                ns_throw_key(ctx, NS_EXC_SYNTAX, "except_requires_var", NULL);
                free_strv(ctx, bt, nb);
                free_strv(ctx, at, na);
                ns_free_mem(&ctx->alloc, before);
                ns_free_mem(&ctx->alloc, after);
                ns_free_mem(&ctx->alloc, p);
                return;
            }
            {
                size_t i;
                for (i = 0; i < na; i++) {
                    if (starts_with(at[i], "global.")) {
                        ns_throw_key(ctx, NS_EXC_SYNTAX, "except_local_only", NULL);
                        free_strv(ctx, bt, nb);
                        free_strv(ctx, at, na);
                        ns_free_mem(&ctx->alloc, before);
                        ns_free_mem(&ctx->alloc, after);
                        ns_free_mem(&ctx->alloc, p);
                        return;
                    }
                }
            }
            /* 收集保留变量（克隆），清空全部局部变量后再恢复 */
            {
                ns_var *keep = NULL;
                size_t nkeep = 0;
                size_t cap_keep = 0;
                size_t i;
                keep = (ns_var *)ns_alloc_mem(&ctx->alloc, sizeof(ns_var) * (na ? na : 1));
                if (keep) cap_keep = na ? na : 1;
                for (i = 0; i < na; i++) {
                    ns_var *v = get_variable_info_logged(ctx, at[i], ctx->pc, 0);
                    if (v && nkeep < cap_keep) {
                        ns_var nv;
                        memset(&nv, 0, sizeof nv);
                        nv.name = xstrdup(ctx, v->name);
                        if (nv.name) nv.name_hash = str_hash64(nv.name);
                        nv.value = ns_value_clone(&v->value);
                        nv.type = v->type;
                        nv.is_global = v->is_global;
                        nv.is_const = v->is_const;
                        nv.start_line = v->start_line;
                        nv.end_line = v->end_line;
                        nv.has_frame = v->has_frame;
                        nv.frame_id = v->frame_id;
                        keep[nkeep++] = nv;
                    }
                }
                clear_all_locals(ctx);
                dbg_msg(ctx, 1, "dbg_all_local_vars_cleared", NULL);
                for (i = 0; i < nkeep; i++) {
                    if (!push_var_slot(ctx, &ctx->locals, &ctx->nlocals, &ctx->cap_locals)) {
                        var_dispose(ctx, &keep[i]);
                        continue;
                    }
                    ctx->locals[ctx->nlocals - 1] = keep[i];
                }
                if (keep) ns_free_mem(&ctx->alloc, keep);
                {
                    char vars[1024];
                    size_t k;
                    vars[0] = '\0';
                    for (k = 0; k < ctx->nlocals; k++) {
                        if (k > 0) strncat(vars, ",", sizeof vars - strlen(vars) - 1);
                        strncat(vars, ctx->locals[k].name, sizeof vars - strlen(vars) - 1);
                    }
                    dbg_msg(ctx, 1, "dbg_except_restored", "vars", vars, NULL);
                }
            }
            free_strv(ctx, bt, nb);
            free_strv(ctx, at, na);
            ns_free_mem(&ctx->alloc, before);
            ns_free_mem(&ctx->alloc, after);
        }
        ns_free_mem(&ctx->alloc, p);
        return;
    }
    if (strcmp(p, "all") == 0) {
        clear_all_locals(ctx);
        dbg_msg(ctx, 1, "dbg_all_local_vars_cleared", NULL);
        dbg_msg(ctx, 1, "dbg_purge_all_done", NULL);
        ns_free_mem(&ctx->alloc, p);
        return;
    }
    if (starts_with(p, "global.")) {
        const char *name = p + 7;
        if (has_variable_logged(ctx, name, ctx->pc, 1)) {
            ns_var *g = ns_find_global(ctx, name);
            if (g) {
                var_dispose(ctx, g);
                {
                    size_t idx = (size_t)(g - ctx->globals);
                    if (idx + 1 < ctx->nglobals)
                        memmove(&ctx->globals[idx], &ctx->globals[idx + 1],
                                sizeof(ns_var) * (ctx->nglobals - idx - 1));
                    ctx->nglobals--;
                }
            }
            dbg_msg(ctx, 1, "dbg_global_var_cleared", "name", name, NULL);
        } else {
            dbg_msg(ctx, 1, "dbg_global_var_not_exists", "name", name, NULL);
        }
        dbg_msg(ctx, 1, "dbg_global_var_cleared", "name", name, NULL);
        ns_free_mem(&ctx->alloc, p);
        return;
    }
    {
        size_t n = 0;
        char **names = split_ws(ctx, p, &n);
        ns_func_info *cf;
        char lbuf[32];
        snprintf(lbuf, sizeof lbuf, "%d", ctx->pc + 1);
        dbg_msg(ctx, 3, "dbg_find_func_for_line", "line", lbuf, NULL);
        cf = find_func_at_line(ctx, ctx->pc);
        if (!cf) {
            ns_report_key(ctx, NS_EXC_SYNTAX, 0, "purge_local_outside_func", NULL);
            free_strv(ctx, names, n);
            ns_free_mem(&ctx->alloc, p);
            return;
        }
        {
            size_t i;
            for (i = 0; i < n; i++) {
                char ibuf[32];
                ns_var *v;
                snprintf(ibuf, sizeof ibuf, "%lu", (unsigned long)i + 1);
                dbg_msg(ctx, 2, "dbg_purge_var_num", "index", ibuf, "name", names[i], NULL);
                v = get_variable_info_logged(ctx, names[i], ctx->pc, 0);
                if (v && v->start_line >= cf->start_line && v->end_line <= cf->end_line) {
                    char sbuf[32], ebuf[16];
                    format_scope_bounds(v, sbuf, sizeof sbuf, ebuf, sizeof ebuf);
                    dbg_msg(ctx, 2, "dbg_clear_local_var", "name", v->name, "scopeStart", sbuf,
                            "scopeEnd", ebuf, NULL);
                    cleanup_local_var(ctx, v->name, v->start_line, v->end_line);
                    dbg_msg(ctx, 2, "dbg_purged_var", "name", v->name, "start", sbuf, "end", ebuf,
                            NULL);
                }
            }
        }
        dbg_msg(ctx, 1, "dbg_purge_done", NULL);
        free_strv(ctx, names, n);
    }
    ns_free_mem(&ctx->alloc, p);
}

static int handle_exception(ns_ctx *ctx) {
    int try_idx = -1;
    int i;
    for (i = (int)ctx->ncfs - 1; i >= 0; i--) {
        if (ctx->cfs[i].kind == NS_CF_TRY) {
            try_idx = i;
            break;
        }
    }
    if (try_idx >= 0) {
        int catch_line = find_catch_line_prog(
            ctx, ctx->cfs[try_idx].try_prog ? ctx->cfs[try_idx].try_prog : ctx->prog,
            ctx->cfs[try_idx].start);
        if (catch_line != -1) {
            int try_start = ctx->cfs[try_idx].start;
            char *msg = ctx->exc_msg;
            int line = ctx->pc;
            ns_exc_type type = ctx->exc_type;
            /* M5：跨模块异常回溯——自顶向下恢复被弹出的模块函数帧上下文 */
            for (i = (int)ctx->ncfs - 1; i > try_idx; i--) {
                if (ctx->cfs[i].kind == NS_CF_FUNCTION && ctx->cfs[i].has_saved_ctx)
                    module_ctx_pop(ctx, &ctx->cfs[i].saved_ctx);
            }
            while ((int)ctx->ncfs - 1 > try_idx) cf_pop(ctx);
            for (i = (int)ctx->n_exc - 1; i >= 0; i--) {
                if (ctx->exc_stack[i].kind == NS_EXC_ENTRY_TRY &&
                    ctx->exc_stack[i].line == try_start) {
                    ctx->n_exc = (size_t)i;
                    break;
                }
            }
            ctx->exc_type = NS_EXC_NONE;
            ctx->exc_msg = NULL;
            ctx->has_pending = 1;
            ctx->pending_type = type;
            ctx->pending_msg = msg;
            ctx->pending_line = line;
            {
                char dbg[1024];
                char numbuf[32];
                snprintf(numbuf, sizeof numbuf, "%d", line + 1);
                ns_i18n_format(ctx->cfg.lang, "dbg_exception_caught", dbg, sizeof dbg, "message",
                               msg ? msg : "", "line", numbuf, NULL);
                debug_log(ctx, 1, dbg);
            }
            ctx->pc = catch_line;
            return 1;
        }
    }
    return 0;
}

static void execute_command(ns_ctx *ctx, const ns_source_line *ln, const char *content) {
    if (ctx->debug_level >= 2) dbg_msg(ctx, 2, "dbg_execute_instr", "content", content, NULL);
    switch (ln->stmt) {
    case NS_STMT_OP:
        execute_operation(ctx, content);
        return;
    case NS_STMT_GLOBAL:
        execute_global(ctx, ln->params);
        return;
    case NS_STMT_LOCAL:
        execute_local(ctx, ln->params);
        return;
    case NS_STMT_PRINT:
        execute_print(ctx, ln->params);
        return;
    case NS_STMT_IF:
        execute_if(ctx, ln->params);
        return;
    case NS_STMT_ELSE:
        execute_else(ctx, ln->params);
        return;
    case NS_STMT_ENDIF:
        if (ctx->ncfs > 0 && ctx->cfs[ctx->ncfs - 1].kind == NS_CF_IF) cf_pop(ctx);
        return;
    case NS_STMT_WHILE:
        execute_while(ctx, ln->params);
        return;
    case NS_STMT_ENDWHL:
        execute_end_while(ctx);
        return;
    case NS_STMT_FOR:
        execute_for(ctx, ln->params);
        return;
    case NS_STMT_ENDFOR:
        execute_end_for(ctx);
        return;
    case NS_STMT_BREAK:
        execute_break(ctx);
        return;
    case NS_STMT_CONTINUE:
        execute_continue(ctx);
        return;
    case NS_STMT_SWITCH:
        execute_switch(ctx, ln->params);
        return;
    case NS_STMT_CASE:
        execute_case(ctx, ln->params);
        return;
    case NS_STMT_DEFAULT:
        execute_default(ctx);
        return;
    case NS_STMT_ENDSWC:
        execute_end_switch(ctx);
        return;
    case NS_STMT_JUMP:
        execute_jump(ctx, ln->params);
        return;
    case NS_STMT_CONST_PREFIX_ERROR:
        ns_report_key(ctx, NS_EXC_SYNTAX, 0, "var_decl_global_local_format", NULL);
        return;
    case NS_STMT_CALL:
        execute_call(ctx, ln->params);
        return;
    case NS_STMT_RETURN:
        execute_return(ctx, ln->params);
        return;
    case NS_STMT_TRY:
        execute_try(ctx);
        return;
    case NS_STMT_CATCH:
        execute_catch(ctx, ln->params);
        return;
    case NS_STMT_ENDTRY:
        execute_end_try(ctx);
        return;
    case NS_STMT_ASSERT:
        execute_assert(ctx, ln->params);
        return;
    case NS_STMT_ENDASRT:
        return;
    case NS_STMT_PURGE:
        execute_purge(ctx, ln->params);
        return;
    case NS_STMT_END_TAG:
        execute_function_end_tag(ctx);
        return;
    case NS_STMT_CMDARGS:
    case NS_STMT_ENDCMDARGS:
    case NS_STMT_PARAM:
    case NS_STMT_AUTOINIT:
    case NS_STMT_ENDAUTOINIT:
        return;
    case NS_STMT_MODULES:
    case NS_STMT_ENDMODULES:
    case NS_STMT_USE:
        return;
    default:
        /* 其余语句（M3 数组/模块头部等）：后续里程碑实现 */
        report_unimpl(ctx, "该语句（M2/M3）");
        return;
    }
}

static long parse_leading_int(const char *s, int *ok) {
    /* 近似 JS parseInt：跳过前导空白，可选符号，读取十进制数字 */
    const char *p = s;
    int neg = 0;
    long v = 0;
    *ok = 0;
    while (*p && ns_is_ws(*p)) p++;
    if (*p == '-') {
        neg = 1;
        p++;
    } else if (*p == '+') {
        p++;
    }
    while (*p >= '0' && *p <= '9') {
        *ok = 1;
        v = v * 10 + (*p - '0');
        if (v > 1000000000L) v = 1000000000L;
        p++;
    }
    return neg ? -v : v;
}

/* ---- M3 头部区块解析 / cmdargs 绑定（对齐 TS parseHeaderBlocks / parseParamDef / bindCmdargs） ---- */
typedef struct ns_cmdarg_def {
    char *name;
    int ptype; /* 0=string 1=bool 2=cast.int 3=cast.float */
    char *def_raw;
    char *short_name;
} ns_cmdarg_def;

typedef struct ns_cmdarg_list {
    ns_cmdarg_def *defs;
    size_t n;
    size_t cap;
    int has_block;
} ns_cmdarg_list;

static const char *hdr_block_name(ns_stmt_type t) {
    switch (t) {
    case NS_STMT_MODULES:
    case NS_STMT_ENDMODULES: return "modules";
    case NS_STMT_CMDARGS:
    case NS_STMT_ENDCMDARGS: return "cmdargs";
    case NS_STMT_AUTOINIT:
    case NS_STMT_ENDAUTOINIT: return "autoinit";
    default: return "";
    }
}

static int hdr_is_block_keyword(ns_stmt_type t) {
    return t == NS_STMT_MODULES || t == NS_STMT_ENDMODULES || t == NS_STMT_CMDARGS ||
           t == NS_STMT_ENDCMDARGS || t == NS_STMT_AUTOINIT || t == NS_STMT_ENDAUTOINIT;
}

static void cmdarg_list_clear(ns_ctx *ctx, ns_cmdarg_list *l) {
    size_t i;
    for (i = 0; i < l->n; i++) {
        if (l->defs[i].name) ns_free_mem(&ctx->alloc, l->defs[i].name);
        if (l->defs[i].def_raw) ns_free_mem(&ctx->alloc, l->defs[i].def_raw);
        if (l->defs[i].short_name) ns_free_mem(&ctx->alloc, l->defs[i].short_name);
    }
    if (l->defs) ns_free_mem(&ctx->alloc, l->defs);
    memset(l, 0, sizeof *l);
}

static int cmdarg_valid_default(int ptype, const char *s) {
    const char *p = s;
    if (ptype == 0) {
        size_t len = strlen(s);
        return len >= 2 && s[0] == '"' && s[len - 1] == '"';
    }
    if (ptype == 1) return strcmp(s, "true") == 0 || strcmp(s, "false") == 0;
    if (*p == '-') p++;
    if (p[0] == '0' && (p[1] == 'x' || p[1] == 'X')) {
        p += 2;
        if (!isxdigit((unsigned char)*p)) return 0;
        while (isxdigit((unsigned char)*p)) p++;
        return *p == '\0';
    }
    if (p[0] == '0' && (p[1] == 'b' || p[1] == 'B')) {
        p += 2;
        if (*p != '0' && *p != '1') return 0;
        while (*p == '0' || *p == '1') p++;
        return *p == '\0';
    }
    if (p[0] == '0' && (p[1] == 'o' || p[1] == 'O')) {
        p += 2;
        if (!(*p >= '0' && *p <= '7')) return 0;
        while (*p >= '0' && *p <= '7') p++;
        return *p == '\0';
    }
    if (!(*p >= '0' && *p <= '9')) return 0;
    while (*p >= '0' && *p <= '9') p++;
    if (ptype == 3 && *p == '.') {
        p++;
        if (!(*p >= '0' && *p <= '9')) return 0;
        while (*p >= '0' && *p <= '9') p++;
    }
    return *p == '\0';
}

/* ---- M5：uses / 头部解析结果 ---- */
typedef struct ns_use_spec {
    char *obj_name;
    char *source; /* inner 为 "" */
    char *pkg;
    char *as_name;
    int is_inner;
} ns_use_spec;

typedef struct ns_use_list {
    ns_use_spec *items;
    size_t n;
    size_t cap;
} ns_use_list;

typedef struct ns_header_result {
    ns_cmdarg_list cmdargs;
    ns_use_list uses;
    int autoinit_start;
    int autoinit_end;
} ns_header_result;

static void use_spec_free(ns_ctx *ctx, ns_use_spec *u) {
    if (u->obj_name) ns_free_mem(&ctx->alloc, u->obj_name);
    if (u->source) ns_free_mem(&ctx->alloc, u->source);
    if (u->pkg) ns_free_mem(&ctx->alloc, u->pkg);
    if (u->as_name) ns_free_mem(&ctx->alloc, u->as_name);
    memset(u, 0, sizeof *u);
}

static void use_list_clear(ns_ctx *ctx, ns_use_list *l) {
    size_t i;
    for (i = 0; i < l->n; i++) use_spec_free(ctx, &l->items[i]);
    if (l->items) ns_free_mem(&ctx->alloc, l->items);
    l->items = NULL;
    l->n = l->cap = 0;
}

static void header_result_clear(ns_ctx *ctx, ns_header_result *h) {
    cmdarg_list_clear(ctx, &h->cmdargs);
    use_list_clear(ctx, &h->uses);
}

/* 头部语法错误：report_as 非 NULL 时按模块语法错误包装（对齐 TS headerError） */
static void hdr_report_key(ns_ctx *ctx, const char *report_as, int line1based, const char *key, ...) {
    char inner[1536];
    va_list ap;
    va_start(ap, key);
    format_key_va(ctx, inner, sizeof inner, key, ap);
    va_end(ap);
    if (report_as) {
        char outer[1792];
        ns_i18n_format(ctx->cfg.lang, "module_syntax_error", outer, sizeof outer, "name", report_as,
                       "err", inner, NULL);
        report_module_error_msg(ctx, outer);
    } else {
        ns_report(ctx, NS_EXC_SYNTAX, line1based, inner);
    }
}

static int use_token_is_ident(const char *s) {
    const char *p = s;
    if (!((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') || *p == '_')) return 0;
    p++;
    while ((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') || (*p >= '0' && *p <= '9') ||
           *p == '_')
        p++;
    return *p == '\0';
}

static int parse_use_line(ns_ctx *ctx, const char *params, int line1based, ns_use_list *list,
                          const char *report_as) {
    char toks[8][128];
    int nt = 0;
    const char *p = params ? params : "";
    const char *source;
    const char *pkg;
    const char *as_name = NULL;
    const char *obj;
    int is_inner = 0;
    int i;
    char key[1024];

    while (*p) {
        const char *s;
        size_t len;
        while (*p && ns_is_ws(*p)) p++;
        if (!*p) break;
        s = p;
        while (*p && !ns_is_ws(*p)) p++;
        len = (size_t)(p - s);
        if (nt >= 8 || len >= sizeof(toks[0])) {
            hdr_report_key(ctx, report_as, line1based, "use_format", NULL);
            return 0;
        }
        memcpy(toks[nt], s, len);
        toks[nt][len] = '\0';
        nt++;
    }
    if (nt == 0) {
        hdr_report_key(ctx, report_as, line1based, "use_format", NULL);
        return 0;
    }
    if (strcmp(toks[0], "inner") == 0 && nt >= 2) {
        is_inner = 1;
        for (i = 1; i < nt; i++) {
            if (strcmp(toks[i], "from") == 0 && i + 1 < nt) {
                hdr_report_key(ctx, report_as, line1based, "use_inner_with_from", NULL);
                return 0;
            }
        }
        if (nt == 2) {
            pkg = toks[1];
        } else if (nt == 4 && strcmp(toks[2], "as") == 0) {
            pkg = toks[1];
            as_name = toks[3];
        } else {
            hdr_report_key(ctx, report_as, line1based, "use_format", NULL);
            return 0;
        }
        source = "";
    } else {
        int idx = 1;
        pkg = toks[0];
        source = "main";
        if (idx < nt && strcmp(toks[idx], "from") == 0) {
            if (idx + 1 >= nt) {
                hdr_report_key(ctx, report_as, line1based, "use_format", NULL);
                return 0;
            }
            source = toks[idx + 1];
            idx += 2;
        }
        if (idx < nt && strcmp(toks[idx], "as") == 0) {
            if (idx + 1 >= nt) {
                hdr_report_key(ctx, report_as, line1based, "use_format", NULL);
                return 0;
            }
            as_name = toks[idx + 1];
            idx += 2;
        }
        if (idx != nt) {
            hdr_report_key(ctx, report_as, line1based, "use_format", NULL);
            return 0;
        }
    }
    if (!use_token_is_ident(pkg) || (as_name && !use_token_is_ident(as_name))) {
        hdr_report_key(ctx, report_as, line1based, "use_format", NULL);
        return 0;
    }
    if (!is_inner && strcmp(source, "main") != 0 && strcmp(source, "extra") != 0 &&
        strcmp(source, "custom") != 0) {
        hdr_report_key(ctx, report_as, line1based, "use_source_invalid", "source", source, NULL);
        return 0;
    }
    if (!is_valid_identifier(pkg)) {
        hdr_report_key(ctx, report_as, line1based, "use_module_invalid", "name", pkg, NULL);
        return 0;
    }
    obj = as_name ? as_name : pkg;
    if (!is_valid_identifier(obj)) {
        hdr_report_key(ctx, report_as, line1based, "use_module_invalid", "name", obj, NULL);
        return 0;
    }
    if (is_inner)
        snprintf(key, sizeof key, "inner:%s", pkg);
    else
        snprintf(key, sizeof key, "%s:%s", source, pkg);
    for (i = 0; i < (int)list->n; i++) {
        ns_use_spec *u = &list->items[i];
        char ekey[1024];
        if (u->is_inner)
            snprintf(ekey, sizeof ekey, "inner:%s", u->pkg);
        else
            snprintf(ekey, sizeof ekey, "%s:%s", u->source, u->pkg);
        if (strcmp(ekey, key) == 0) {
            hdr_report_key(ctx, report_as, line1based, "use_duplicate", "name", pkg, NULL);
            return 0;
        }
    }
    for (i = 0; i < (int)list->n; i++) {
        if (strcmp(list->items[i].obj_name, obj) == 0) {
            hdr_report_key(ctx, report_as, line1based, "use_obj_conflict", "name", obj, NULL);
            return 0;
        }
    }
    if (list->n >= list->cap) {
        size_t ncap = list->cap == 0 ? 4 : list->cap * 2;
        ns_use_spec *ni = (ns_use_spec *)ns_alloc_mem(&ctx->alloc, sizeof(ns_use_spec) * ncap);
        if (!ni) return 0;
        if (list->items && list->n > 0) memcpy(ni, list->items, sizeof(ns_use_spec) * list->n);
        if (list->items) ns_free_mem(&ctx->alloc, list->items);
        list->items = ni;
        list->cap = ncap;
    }
    {
        ns_use_spec *u = &list->items[list->n];
        memset(u, 0, sizeof *u);
        u->obj_name = xstrdup(ctx, obj);
        u->source = xstrdup(ctx, source);
        u->pkg = xstrdup(ctx, pkg);
        u->as_name = as_name ? xstrdup(ctx, as_name) : NULL;
        u->is_inner = is_inner;
        if (!u->obj_name || !u->source || !u->pkg) {
            use_spec_free(ctx, u);
            return 0;
        }
        list->n++;
    }
    return 1;
}

/* 解析 param 声明行（raw_line 为去除首尾空白后的整行）；失败已报告返回 0 */
static int parse_param_def_line(ns_ctx *ctx, const char *raw_line, int line0,
                                ns_cmdarg_list *list, const char *report_as) {
    const char *p = raw_line;
    const char *name_start;
    size_t name_len;
    char *name = NULL, *defraw = NULL, *short_name = NULL;
    int ptype = -1;
    int ok = 0;
    if (strncmp(p, "param", 5) != 0 || !ns_is_ws(p[5])) {
        hdr_report_key(ctx, report_as, line0 + 1, "param_format", NULL);
        return 0;
    }
    p += 5;
    while (*p && ns_is_ws(*p)) p++;
    name_start = p;
    if (!((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') || *p == '_')) {
        hdr_report_key(ctx, report_as, line0 + 1, "param_format", NULL);
        return 0;
    }
    p++;
    while ((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') ||
           (*p >= '0' && *p <= '9') || *p == '_')
        p++;
    name_len = (size_t)(p - name_start);
    if (*p != ':') {
        hdr_report_key(ctx, report_as, line0 + 1, "param_format", NULL);
        return 0;
    }
    p++;
    if (strncmp(p, "cast.float", 10) == 0) {
        ptype = 3;
        p += 10;
    } else if (strncmp(p, "cast.int", 8) == 0) {
        ptype = 2;
        p += 8;
    } else if (strncmp(p, "string", 6) == 0) {
        ptype = 0;
        p += 6;
    } else if (strncmp(p, "bool", 4) == 0) {
        ptype = 1;
        p += 4;
    } else {
        hdr_report_key(ctx, report_as, line0 + 1, "param_format", NULL);
        return 0;
    }
    while (*p && ns_is_ws(*p)) p++;
    if (*p != '=') {
        hdr_report_key(ctx, report_as, line0 + 1, "param_format", NULL);
        return 0;
    }
    p++;
    while (*p && ns_is_ws(*p)) p++;
    name = dup_span(ctx, name_start, name_start + name_len);
    {
        const char *r = p;
        size_t rlen = strlen(r);
        const char *def_end = r + rlen;
        while (def_end > r && ns_is_ws(def_end[-1])) def_end--;
        if (def_end <= r) {
            hdr_report_key(ctx, report_as, line0 + 1, "param_format", NULL);
            if (name) ns_free_mem(&ctx->alloc, name);
            return 0;
        }
        if (def_end[-1] == '"' && def_end - r >= 3) {
            const char *q = def_end - 1; /* 闭合引号 */
            const char *o = NULL;
            const char *scan = q;
            while (scan > r) {
                scan--;
                if (*scan == '"') {
                    o = scan;
                    break;
                }
                if (!((*scan >= 'a' && *scan <= 'z') || (*scan >= 'A' && *scan <= 'Z') ||
                      (*scan >= '0' && *scan <= '9') || *scan == '_'))
                    break;
            }
            if (o && o + 1 < q) {
                const char *k = o;
                while (k > r && ns_is_ws(k[-1])) k--;
                if (k - r >= 2 && k[-2] == 'a' && k[-1] == 's' && k - 2 > r &&
                    ns_is_ws(k[-3])) {
                    const char *as_pos = k - 2;
                    const char *de = as_pos;
                    while (de > r && ns_is_ws(de[-1])) de--;
                    if (de > r) {
                        short_name = dup_span(ctx, o + 1, q);
                        def_end = de;
                    }
                }
            }
        }
        if (!defraw) defraw = dup_span(ctx, r, def_end);
    }
    if (!name || !defraw || !defraw[0]) {
        hdr_report_key(ctx, report_as, line0 + 1, "param_format", NULL);
        if (name) ns_free_mem(&ctx->alloc, name);
        if (defraw) ns_free_mem(&ctx->alloc, defraw);
        if (short_name) ns_free_mem(&ctx->alloc, short_name);
        return 0;
    }
    if (!is_valid_identifier(name)) {
        hdr_report_key(ctx, report_as, line0 + 1, "param_name_invalid", "name", name, NULL);
        goto done;
    }
    if (short_name && strcmp(short_name, name) == 0) {
        hdr_report_key(ctx, report_as, line0 + 1, "param_short_dup_name", "name", name, NULL);
        goto done;
    }
    if (!cmdarg_valid_default(ptype, defraw)) {
        hdr_report_key(ctx, report_as, line0 + 1, "param_default_literal_only", "name", name,
                      NULL);
        goto done;
    }
    {
        size_t i;
        for (i = 0; i < list->n; i++) {
            if (strcmp(list->defs[i].name, name) == 0) {
                hdr_report_key(ctx, report_as, line0 + 1, "param_dup", "name", name, NULL);
                goto done;
            }
            if (short_name &&
                ((list->defs[i].short_name && strcmp(list->defs[i].short_name, short_name) == 0) ||
                 strcmp(list->defs[i].name, short_name) == 0)) {
                hdr_report_key(ctx, report_as, line0 + 1, "param_short_conflict", "short",
                              short_name, NULL);
                goto done;
            }
        }
    }
    if (list->n >= list->cap) {
        size_t ncap = list->cap == 0 ? 4 : list->cap * 2;
        ns_cmdarg_def *nd =
            (ns_cmdarg_def *)ns_alloc_mem(&ctx->alloc, sizeof(ns_cmdarg_def) * ncap);
        if (!nd) goto done;
        if (list->defs && list->n > 0)
            memcpy(nd, list->defs, sizeof(ns_cmdarg_def) * list->n);
        if (list->defs) ns_free_mem(&ctx->alloc, list->defs);
        list->defs = nd;
        list->cap = ncap;
    }
    list->defs[list->n].name = name;
    list->defs[list->n].ptype = ptype;
    list->defs[list->n].def_raw = defraw;
    list->defs[list->n].short_name = short_name;
    list->n++;
    name = NULL;
    defraw = NULL;
    short_name = NULL;
    ok = 1;
done:
    if (name) ns_free_mem(&ctx->alloc, name);
    if (defraw) ns_free_mem(&ctx->alloc, defraw);
    if (short_name) ns_free_mem(&ctx->alloc, short_name);
    return ok;
}

/* 返回 1 成功；0 = 头部语法错误（已报告，整程序不执行） */
static int parse_header_blocks(ns_ctx *ctx, ns_header_result *out, const char *report_as) {
    int n = (int)ctx->prog->line_count;
    int in_block = 0; /* 0 none 1 modules 2 cmdargs 3 autoinit */
    int block_start = 0;
    int seen_modules = 0, seen_cmdargs = 0, seen_autoinit = 0;
    int header_region = 1;
    int in_ml = 0;
    int i;
    memset(out, 0, sizeof *out);
    out->autoinit_start = -1;
    out->autoinit_end = -1;
    for (i = 0; i < n; i++) {
        const ns_source_line *ln = &ctx->prog->lines[i];
        const char *line = ln->text;
        ns_stmt_type t = ln->stmt;
        if (strcmp(line, "///") == 0) {
            in_ml = !in_ml;
            continue;
        }
        if (in_ml || ln->is_empty || ln->is_comment) continue;
        if (i == 0 && starts_with(line, "debug ")) continue;
        if (in_block == 2) {
            if (t == NS_STMT_PARAM) {
                if (!parse_param_def_line(ctx, line, i, &out->cmdargs, report_as)) {
                    header_result_clear(ctx, out);
                    return 0;
                }
                continue;
            }
            if (t == NS_STMT_ENDCMDARGS) {
                in_block = 0;
                continue;
            }
            if (hdr_is_block_keyword(t)) {
                hdr_report_key(ctx, report_as, i + 1, "header_nested", "name", "cmdargs", "other",
                               hdr_block_name(t), NULL);
            } else {
                hdr_report_key(ctx, report_as, i + 1, "cmdargs_block_param_only", NULL);
            }
            header_result_clear(ctx, out);
            return 0;
        }
        if (in_block == 3) {
            if (t == NS_STMT_USE) {
                hdr_report_key(ctx, report_as, i + 1, "use_outside_modules", NULL);
                header_result_clear(ctx, out);
                return 0;
            }
            if (t == NS_STMT_PARAM) {
                hdr_report_key(ctx, report_as, i + 1, "param_outside_cmdargs", NULL);
                header_result_clear(ctx, out);
                return 0;
            }
            if (t == NS_STMT_ENDAUTOINIT) {
                out->autoinit_end = i;
                in_block = 0;
                continue;
            }
            if (hdr_is_block_keyword(t)) {
                hdr_report_key(ctx, report_as, i + 1, "header_nested", "name", "autoinit", "other",
                               hdr_block_name(t), NULL);
                header_result_clear(ctx, out);
                return 0;
            }
            continue;
        }
        if (in_block == 1) {
            if (t == NS_STMT_USE) {
                if (!parse_use_line(ctx, ln->params, i + 1, &out->uses, report_as)) {
                    header_result_clear(ctx, out);
                    return 0;
                }
                continue;
            }
            if (t == NS_STMT_ENDMODULES) {
                in_block = 0;
                continue;
            }
            if (hdr_is_block_keyword(t)) {
                hdr_report_key(ctx, report_as, i + 1, "header_nested", "name", "modules", "other",
                               hdr_block_name(t), NULL);
            } else {
                hdr_report_key(ctx, report_as, i + 1, "modules_block_use_only", NULL);
            }
            header_result_clear(ctx, out);
            return 0;
        }
        /* 块外 */
        if (t == NS_STMT_USE) {
            hdr_report_key(ctx, report_as, i + 1, "use_outside_modules", NULL);
            header_result_clear(ctx, out);
            return 0;
        }
        if (t == NS_STMT_PARAM) {
            hdr_report_key(ctx, report_as, i + 1, "param_outside_cmdargs", NULL);
            header_result_clear(ctx, out);
            return 0;
        }
        if (t == NS_STMT_ENDMODULES || t == NS_STMT_ENDCMDARGS || t == NS_STMT_ENDAUTOINIT) {
            const char *endn = t == NS_STMT_ENDMODULES ? "endmodules"
                               : t == NS_STMT_ENDCMDARGS ? "endcmdargs" : "endautoinit";
            const char *startn = t == NS_STMT_ENDMODULES ? "modules"
                                 : t == NS_STMT_ENDCMDARGS ? "cmdargs" : "autoinit";
            hdr_report_key(ctx, report_as, i + 1, "header_stray_end", "end", endn, "start", startn,
                           NULL);
            header_result_clear(ctx, out);
            return 0;
        }
        if (t == NS_STMT_MODULES || t == NS_STMT_CMDARGS || t == NS_STMT_AUTOINIT) {
            const char *bn = hdr_block_name(t);
            if ((t == NS_STMT_MODULES && seen_modules) ||
                (t == NS_STMT_CMDARGS && seen_cmdargs) || (t == NS_STMT_AUTOINIT && seen_autoinit)) {
                hdr_report_key(ctx, report_as, i + 1, "header_dup", "name", bn, NULL);
                header_result_clear(ctx, out);
                return 0;
            }
            if (!header_region) {
                hdr_report_key(ctx, report_as, i + 1, "header_late", "name", bn, NULL);
                header_result_clear(ctx, out);
                return 0;
            }
            if (t == NS_STMT_MODULES) {
                seen_modules = 1;
                in_block = 1;
            } else if (t == NS_STMT_CMDARGS) {
                seen_cmdargs = 1;
                in_block = 2;
                out->cmdargs.has_block = 1;
            } else {
                seen_autoinit = 1;
                in_block = 3;
                out->autoinit_start = i;
            }
            block_start = i;
            continue;
        }
        header_region = 0;
    }
    if (in_block != 0) {
        const char *bn = in_block == 1 ? "modules" : in_block == 2 ? "cmdargs" : "autoinit";
        const char *en = in_block == 1 ? "endmodules" : in_block == 2 ? "endcmdargs" : "endautoinit";
        hdr_report_key(ctx, report_as, block_start + 1, "header_unclosed", "name", bn, "end", en,
                       NULL);
        header_result_clear(ctx, out);
        return 0;
    }
    return 1;
}

static int cmdarg_default_value(ns_ctx *ctx, const ns_cmdarg_def *d, ns_value *out) {
    ns_dtype dt = d->ptype == 0 ? NS_DT_STRING : d->ptype == 1 ? NS_DT_BOOL
                  : d->ptype == 2 ? NS_DT_INT : NS_DT_FLOAT;
    if (parse_value(ctx, d->def_raw, dt, out) == 0) return 1;
    if (ctx->exc_type != NS_EXC_NONE) {
        ctx->exc_type = NS_EXC_NONE;
        if (ctx->exc_msg) ns_free_mem(&ctx->alloc, ctx->exc_msg);
        ctx->exc_msg = NULL;
    }
    *out = ns_value_undefined();
    return 0;
}

static int cmdarg_parse_int10(const char *raw, double *out) {
    const char *p = raw;
    int neg = 0;
    double v = 0;
    while (*p && ns_is_ws(*p)) p++;
    if (*p == '+' || *p == '-') {
        neg = *p == '-';
        p++;
    }
    if (!(*p >= '0' && *p <= '9')) return 0;
    while (*p >= '0' && *p <= '9') {
        v = v * 10 + (*p - '0');
        p++;
    }
    *out = neg ? -v : v;
    return 1;
}

static int cmdarg_parse_float_js(const char *raw, double *out) {
    const char *p = raw;
    const char *start;
    int digits = 0;
    while (*p && ns_is_ws(*p)) p++;
    start = p;
    if (*p == '+' || *p == '-') p++;
    while (*p >= '0' && *p <= '9') {
        p++;
        digits++;
    }
    if (*p == '.') {
        p++;
        while (*p >= '0' && *p <= '9') {
            p++;
            digits++;
        }
    }
    if (digits == 0) return 0;
    if (*p == 'e' || *p == 'E') {
        const char *q = p + 1;
        if (*q == '+' || *q == '-') q++;
        if (*q >= '0' && *q <= '9') {
            while (*q >= '0' && *q <= '9') q++;
            p = q;
        }
    }
    {
        char buf[256];
        size_t n = (size_t)(p - start);
        if (n >= sizeof buf) n = sizeof buf - 1;
        memcpy(buf, start, n);
        buf[n] = '\0';
        *out = strtod(buf, NULL);
    }
    return 1;
}

static int cmdarg_convert_cli(ns_ctx *ctx, const ns_cmdarg_def *d, const char *raw,
                              ns_value *out) {
    if (d->ptype == 0) {
        *out = ns_value_string_n(ctx, raw, strlen(raw));
        return 1;
    }
    {
        double num = 0;
        int ok = d->ptype == 2 ? cmdarg_parse_int10(raw, &num) : cmdarg_parse_float_js(raw, &num);
        if (!ok) {
            ns_report_key(ctx, NS_EXC_TYPE, 0, "cmdargs_convert_fail", "name", d->name, "value", raw,
                          NULL);
            return 0;
        }
        *out = ns_value_float(num);
        out->kind = NS_VAL_NUMBER;
        return 1;
    }
}

static int find_cmdarg_by_name(const ns_cmdarg_list *l, const char *name) {
    size_t i;
    for (i = 0; i < l->n; i++) {
        if (strcmp(l->defs[i].name, name) == 0) return (int)i;
    }
    return -1;
}

static int find_cmdarg_by_short(const ns_cmdarg_list *l, const char *shortn) {
    size_t i;
    for (i = 0; i < l->n; i++) {
        if (l->defs[i].short_name && strcmp(l->defs[i].short_name, shortn) == 0) return (int)i;
    }
    return -1;
}

/* 返回 1 成功；0 = 绑定错误（已报告，整程序不执行） */
static int bind_cmdargs(ns_ctx *ctx, const ns_cmdarg_list *l) {
    size_t i;
    int n = ctx->cfg.cmdargc > 0 ? ctx->cfg.cmdargc : 0;
    const char **argv = ctx->cfg.cmdargv;
    ns_value *vals = NULL;
    int *assigned = NULL;
    const char **anon = NULL;
    size_t nanon = 0, anon_cap = 0, anon_idx = 0;
    int failed = 0;
    if (!l->has_block || l->n == 0) return 1;
    vals = (ns_value *)ns_alloc_mem(&ctx->alloc, sizeof(ns_value) * l->n);
    assigned = (int *)ns_alloc_mem(&ctx->alloc, sizeof(int) * l->n);
    if (!vals || !assigned) {
        if (vals) ns_free_mem(&ctx->alloc, vals);
        if (assigned) ns_free_mem(&ctx->alloc, assigned);
        return 0;
    }
    for (i = 0; i < l->n; i++) {
        vals[i] = ns_value_undefined();
        assigned[i] = 0;
    }
    if (n > 0) {
        anon = (const char **)ns_alloc_mem(&ctx->alloc, sizeof(char *) * (size_t)n);
        if (!anon) {
            ns_free_mem(&ctx->alloc, vals);
            ns_free_mem(&ctx->alloc, assigned);
            return 0;
        }
        anon_cap = (size_t)n;
    }
    for (i = 0; i < (size_t)n; i++) {
        const char *tok = argv[i];
        int idx = -1;
        if (strcmp(tok, "--") == 0) {
            ns_report_key(ctx, NS_EXC_SYNTAX, 0, "cmdargs_lone_separator", NULL);
            failed = 1;
            break;
        }
        if (strncmp(tok, "--", 2) == 0) {
            idx = find_cmdarg_by_name(l, tok + 2);
            if (idx < 0) {
                ns_report_key(ctx, NS_EXC_SYNTAX, 0, "cmdargs_unknown", "name", tok + 2, NULL);
                failed = 1;
                break;
            }
        } else if (tok[0] == '-' && tok[1] != '\0') {
            idx = find_cmdarg_by_short(l, tok + 1);
            if (idx < 0) {
                ns_report_key(ctx, NS_EXC_SYNTAX, 0, "cmdargs_unknown_short", "short", tok + 1,
                              NULL);
                failed = 1;
                break;
            }
        } else {
            if (nanon >= anon_cap) {
                size_t ncap = anon_cap == 0 ? 4 : anon_cap * 2;
                const char **na = (const char **)ns_alloc_mem(&ctx->alloc, sizeof(char *) * ncap);
                if (na) {
                    if (anon && nanon > 0) memcpy(na, anon, sizeof(char *) * nanon);
                    if (anon) ns_free_mem(&ctx->alloc, anon);
                    anon = na;
                    anon_cap = ncap;
                }
            }
            if (anon && nanon < anon_cap) anon[nanon++] = tok;
            continue;
        }
        if (l->defs[idx].ptype == 1) {
            ns_value defv;
            int flipped = 0;
            if (cmdarg_default_value(ctx, &l->defs[idx], &defv)) {
                flipped = (defv.kind == NS_VAL_BOOL && defv.as.b) ? 0 : 1;
                ns_release(&defv);
            }
            ns_release(&vals[idx]);
            vals[idx] = ns_value_bool(flipped);
            assigned[idx] = 1;
            continue;
        }
        if (i + 1 >= (size_t)n || strcmp(argv[i + 1], "--") == 0) {
            ns_report_key(ctx, NS_EXC_TYPE, 0, "cmdargs_missing_value", "name", l->defs[idx].name,
                          NULL);
            failed = 1;
            break;
        }
        i++;
        {
            ns_value cv;
            if (!cmdarg_convert_cli(ctx, &l->defs[idx], argv[i], &cv)) {
                failed = 1;
                break;
            }
            ns_release(&vals[idx]);
            vals[idx] = cv;
            assigned[idx] = 1;
        }
    }
    if (!failed) {
        for (i = 0; i < l->n; i++) {
            if (assigned[i]) continue;
            if (l->defs[i].ptype == 1) {
                ns_value defv;
                if (!cmdarg_default_value(ctx, &l->defs[i], &defv)) {
                    failed = 1;
                    break;
                }
                vals[i] = defv;
                assigned[i] = 1;
                continue;
            }
            if (anon_idx < nanon) {
                ns_value cv;
                if (!cmdarg_convert_cli(ctx, &l->defs[i], anon[anon_idx++], &cv)) {
                    failed = 1;
                    break;
                }
                vals[i] = cv;
                assigned[i] = 1;
            } else {
                ns_value defv;
                if (!cmdarg_default_value(ctx, &l->defs[i], &defv)) {
                    failed = 1;
                    break;
                }
                vals[i] = defv;
                assigned[i] = 1;
            }
        }
    }
    if (!failed) {
        for (; anon_idx < nanon; anon_idx++) {
            report_warn_key(ctx, "cmdargs_extra_anon", "value", anon[anon_idx], NULL);
        }
        for (i = 0; i < l->n; i++) {
            ns_dtype dt = l->defs[i].ptype == 0 ? NS_DT_STRING
                          : l->defs[i].ptype == 1 ? NS_DT_BOOL
                          : l->defs[i].ptype == 2 ? NS_DT_INT : NS_DT_FLOAT;
            if (!add_variable(ctx, l->defs[i].name, &vals[i], dt, 0, -1, 1, 1)) {
                failed = 1;
                break;
            }
        }
    }
    for (i = 0; i < l->n; i++) ns_release(&vals[i]);
    ns_free_mem(&ctx->alloc, vals);
    ns_free_mem(&ctx->alloc, assigned);
    if (anon) ns_free_mem(&ctx->alloc, anon);
    return !failed;
}

/* ===================== M5：模块系统加载 ===================== */

static char *path_normalize_dup(ns_ctx *ctx, const char *p) {
    size_t n = strlen(p), i;
    char *out = (char *)ns_alloc_mem(&ctx->alloc, n + 1);
    if (!out) return NULL;
    for (i = 0; i <= n; i++) out[i] = p[i] == '\\' ? '/' : p[i];
    return out;
}

static char *path_dirname_dup(ns_ctx *ctx, const char *p) {
    char *norm = path_normalize_dup(ctx, p ? p : "");
    char *slash;
    if (!norm) return NULL;
    slash = strrchr(norm, '/');
    if (!slash) {
        norm[0] = '\0';
    } else if (slash == norm) {
        norm[1] = '\0';
    } else {
        *slash = '\0';
    }
    return norm;
}

static const char *path_basename_ptr(const char *p) {
    const char *s;
    if (!p) return "";
    s = strrchr(p, '/');
    return s ? s + 1 : p;
}

static char *join_path2(ns_ctx *ctx, const char *a, const char *b) {
    size_t la = a ? strlen(a) : 0, lb = b ? strlen(b) : 0;
    int need_sep = (la > 0 && a[la - 1] != '/');
    char *out = (char *)ns_alloc_mem(&ctx->alloc, la + (size_t)need_sep + lb + 1);
    if (!out) return NULL;
    if (la) memcpy(out, a, la);
    if (need_sep) out[la] = '/';
    if (lb) memcpy(out + la + need_sep, b, lb);
    out[la + (size_t)need_sep + lb] = '\0';
    return out;
}

static char *join_path_colon(ns_ctx *ctx, const char *a, const char *b) {
    size_t la = strlen(a), lb = strlen(b);
    char *out = (char *)ns_alloc_mem(&ctx->alloc, la + 1 + lb + 1);
    if (!out) return NULL;
    memcpy(out, a, la);
    out[la] = ':';
    memcpy(out + la + 1, b, lb);
    out[la + 1 + lb] = '\0';
    return out;
}

static char *join_module_path(ns_ctx *ctx, const char *source, const char *pkg) {
    char *p1 = join_path2(ctx, source, pkg);
    char *p2 = p1 ? join_path2(ctx, p1, pkg) : NULL;
    char *file;
    char *p3;
    if (!p2) {
        if (p1) ns_free_mem(&ctx->alloc, p1);
        return NULL;
    }
    ns_free_mem(&ctx->alloc, p1);
    file = (char *)ns_alloc_mem(&ctx->alloc, strlen(pkg) + 4);
    if (!file) {
        ns_free_mem(&ctx->alloc, p2);
        return NULL;
    }
    sprintf(file, "%s.ns", pkg);
    p3 = join_path2(ctx, p2, file);
    ns_free_mem(&ctx->alloc, p2);
    ns_free_mem(&ctx->alloc, file);
    return p3;
}

static void module_path_display(ns_ctx *ctx, const char *name, char *buf, size_t cap) {
    const char *dir = ctx->cfg.module_dir ? ctx->cfg.module_dir : "modules";
    size_t dl = strlen(dir);
    if (name[0] == '/' || (name[0] == '.' && name[1] == '.' && name[2] == '/')) {
        snprintf(buf, cap, "%s", name);
    } else if (dl > 0 && dir[dl - 1] == '/') {
        snprintf(buf, cap, "%s%s", dir, name);
    } else {
        snprintf(buf, cap, "%s/%s", dir, name);
    }
}

static const char *json_skip_ws(const char *p) {
    while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') p++;
    return p;
}

static const char *json_read_string(const char *p, char *out, size_t cap) {
    size_t n = 0;
    if (*p != '"') return NULL;
    p++;
    while (*p && *p != '"') {
        char c = *p;
        if (c == '\\' && p[1]) {
            p++;
            c = *p;
            if (c == 'n') c = '\n';
            else if (c == 't') c = '\t';
            else if (c == 'r') c = '\r';
        }
        if (n + 1 < cap) out[n++] = c;
        p++;
    }
    if (*p != '"') return NULL;
    out[n] = '\0';
    return p + 1;
}

/* 极简 manifest 解析：读 package 非空 + modules 数组是否含 want（对齐 TS JSON.parse 用法，足够单层结构） */
static int manifest_check(ns_ctx *ctx, const char *text, const char *want, int *has_package) {
    const char *k = strstr(text, "\"package\"");
    (void)ctx;
    const char *m;
    char pkg[256];
    const char *q;
    *has_package = 0;
    if (k) {
        q = json_skip_ws(k + 9);
        if (*q == ':') {
            q = json_skip_ws(q + 1);
            if (*q == '"') {
                const char *e = json_read_string(q, pkg, sizeof pkg);
                if (e && pkg[0]) *has_package = 1;
            }
        }
    }
    if (!*has_package) return 0;
    m = strstr(text, "\"modules\"");
    if (!m) return 0;
    q = json_skip_ws(m + 9);
    if (*q != ':') return 0;
    q = json_skip_ws(q + 1);
    if (*q != '[') return 0;
    q++;
    for (;;) {
        q = json_skip_ws(q);
        if (*q == '\0' || *q == ']') break;
        if (*q == ',') {
            q++;
            continue;
        }
        if (*q == '"') {
            char item[256];
            const char *e = json_read_string(q, item, sizeof item);
            if (!e) break;
            if (strcmp(item, want) == 0) return 1;
            q = e;
            continue;
        }
        while (*q && *q != ',' && *q != ']') q++;
    }
    return 0;
}

static char *loader_read_module(ns_ctx *ctx, const char *name) {
    const char *s;
    if (!ctx->cfg.module_loader) return NULL;
    s = ctx->cfg.module_loader(ctx->cfg.module_loader_user, name);
    if (!s) return NULL;
    return xstrdup(ctx, s);
}

typedef struct ns_dep {
    char *key;
    char *path;
    char *source;
    char *pkg;
    char *module;
    char *obj_name;
    ns_program *prog;
    ns_cmdarg_list cmdargs;
    int autoinit_start;
    int autoinit_end;
    struct ns_dep **deps;
    size_t ndeps;
    size_t cap_deps;
} ns_dep;

typedef struct ns_collect_ctx {
    ns_dep **collected;
    size_t ncollected;
    size_t cap_collected;
    char **visiting;
    size_t nvisiting;
    size_t cap_visiting;
} ns_collect_ctx;

static void dep_free(ns_ctx *ctx, ns_dep *d) {
    if (!d) return;
    if (d->prog) ns_program_free(d->prog);
    cmdarg_list_clear(ctx, &d->cmdargs);
    if (d->deps) ns_free_mem(&ctx->alloc, d->deps);
    if (d->key) ns_free_mem(&ctx->alloc, d->key);
    if (d->path) ns_free_mem(&ctx->alloc, d->path);
    if (d->source) ns_free_mem(&ctx->alloc, d->source);
    if (d->pkg) ns_free_mem(&ctx->alloc, d->pkg);
    if (d->module) ns_free_mem(&ctx->alloc, d->module);
    if (d->obj_name) ns_free_mem(&ctx->alloc, d->obj_name);
    ns_free_mem(&ctx->alloc, d);
}

static void collect_ctx_free(ns_ctx *ctx, ns_collect_ctx *cc) {
    size_t i;
    for (i = 0; i < cc->ncollected; i++) dep_free(ctx, cc->collected[i]);
    if (cc->collected) ns_free_mem(&ctx->alloc, cc->collected);
    if (cc->visiting) ns_free_mem(&ctx->alloc, cc->visiting);
    memset(cc, 0, sizeof *cc);
}

static int dep_add_child(ns_ctx *ctx, ns_dep *parent, ns_dep *child) {
    if (parent->ndeps >= parent->cap_deps) {
        size_t ncap = parent->cap_deps == 0 ? 4 : parent->cap_deps * 2;
        ns_dep **nd = (ns_dep **)ns_alloc_mem(&ctx->alloc, sizeof(ns_dep *) * ncap);
        if (!nd) return 0;
        if (parent->deps && parent->ndeps > 0)
            memcpy(nd, parent->deps, sizeof(ns_dep *) * parent->ndeps);
        if (parent->deps) ns_free_mem(&ctx->alloc, parent->deps);
        parent->deps = nd;
        parent->cap_deps = ncap;
    }
    parent->deps[parent->ndeps++] = child;
    return 1;
}

static int collect_push_visiting(ns_ctx *ctx, ns_collect_ctx *cc, char *key) {
    if (cc->nvisiting >= cc->cap_visiting) {
        size_t ncap = cc->cap_visiting == 0 ? 8 : cc->cap_visiting * 2;
        char **nv = (char **)ns_alloc_mem(&ctx->alloc, sizeof(char *) * ncap);
        if (!nv) return 0;
        if (cc->visiting && cc->nvisiting > 0)
            memcpy(nv, cc->visiting, sizeof(char *) * cc->nvisiting);
        if (cc->visiting) ns_free_mem(&ctx->alloc, cc->visiting);
        cc->visiting = nv;
        cc->cap_visiting = ncap;
    }
    cc->visiting[cc->nvisiting++] = key;
    return 1;
}

static ns_dep *collect_dep(ns_ctx *ctx, const ns_use_spec *use, const char *current_file,
                           ns_collect_ctx *cc) {
    char *key = NULL, *path = NULL, *source = NULL, *pkg = NULL, *module = NULL;
    char *src_code = NULL;
    ns_dep *dep = NULL;
    size_t i;

    /* 1. 定位 */
    if (use->is_inner) {
        char *norm, *d1, *pkgroot, *mname, *mtext, *parent;
        int has_pkg = 0, found;
        char disp[1024];
        if (!current_file || !current_file[0]) {
            report_module_error_key(ctx, "module_inner_no_package", NULL);
            return NULL;
        }
        norm = path_normalize_dup(ctx, current_file);
        d1 = path_dirname_dup(ctx, norm ? norm : "");
        pkgroot = path_dirname_dup(ctx, d1 ? d1 : "");
        if (!pkgroot || !pkgroot[0]) {
            if (norm) ns_free_mem(&ctx->alloc, norm);
            if (d1) ns_free_mem(&ctx->alloc, d1);
            if (pkgroot) ns_free_mem(&ctx->alloc, pkgroot);
            report_module_error_key(ctx, "module_inner_no_package", NULL);
            return NULL;
        }
        module_path_display(ctx, pkgroot, disp, sizeof disp);
        mname = join_path2(ctx, pkgroot, "manifest");
        mtext = mname ? loader_read_module(ctx, mname) : NULL;
        if (mname) ns_free_mem(&ctx->alloc, mname);
        if (!mtext) {
            report_module_error_key(ctx, "module_inner_no_manifest", "path", disp, NULL);
            ns_free_mem(&ctx->alloc, norm);
            ns_free_mem(&ctx->alloc, d1);
            ns_free_mem(&ctx->alloc, pkgroot);
            return NULL;
        }
        found = manifest_check(ctx, mtext, use->pkg, &has_pkg);
        ns_free_mem(&ctx->alloc, mtext);
        if (!has_pkg) {
            report_module_error_key(ctx, "module_inner_no_manifest", "path", disp, NULL);
            ns_free_mem(&ctx->alloc, norm);
            ns_free_mem(&ctx->alloc, d1);
            ns_free_mem(&ctx->alloc, pkgroot);
            return NULL;
        }
        if (!found) {
            report_module_error_key(ctx, "module_inner_not_found", "name", use->pkg, "path", disp,
                                    NULL);
            ns_free_mem(&ctx->alloc, norm);
            ns_free_mem(&ctx->alloc, d1);
            ns_free_mem(&ctx->alloc, pkgroot);
            return NULL;
        }
        key = (char *)ns_alloc_mem(&ctx->alloc, strlen(pkgroot) + strlen(use->pkg) + 7);
        if (key) sprintf(key, "inner:%s:%s", pkgroot, use->pkg);
        {
            char *mdir = join_path2(ctx, pkgroot, use->pkg);
            char *mfile = (char *)ns_alloc_mem(&ctx->alloc, strlen(use->pkg) + 4);
            if (mdir && mfile) {
                sprintf(mfile, "%s.ns", use->pkg);
                path = join_path2(ctx, mdir, mfile);
            }
            if (mdir) ns_free_mem(&ctx->alloc, mdir);
            if (mfile) ns_free_mem(&ctx->alloc, mfile);
        }
        pkg = xstrdup(ctx, path_basename_ptr(pkgroot));
        parent = path_dirname_dup(ctx, pkgroot);
        source = xstrdup(ctx, (parent && parent[0]) ? path_basename_ptr(parent)
                                                     : path_basename_ptr(pkgroot));
        if (parent) ns_free_mem(&ctx->alloc, parent);
        module = xstrdup(ctx, use->pkg);
        ns_free_mem(&ctx->alloc, norm);
        ns_free_mem(&ctx->alloc, d1);
        ns_free_mem(&ctx->alloc, pkgroot);
    } else {
        source = xstrdup(ctx, use->source);
        pkg = xstrdup(ctx, use->pkg);
        module = xstrdup(ctx, use->pkg);
        key = join_path_colon(ctx, use->source, use->pkg);
        path = join_module_path(ctx, use->source, use->pkg);
    }
    if (!key || !path || !source || !pkg || !module) goto oom;

    /* 2. 循环检测（含当前键） */
    for (i = 0; i < cc->nvisiting; i++) {
        if (strcmp(cc->visiting[i], key) == 0) {
            char chain[1024];
            size_t off = 0;
            size_t j;
            chain[0] = '\0';
            for (j = i; j < cc->nvisiting; j++) {
                const char *k = cc->visiting[j];
                const char *c = strrchr(k, ':');
                const char *nm = c ? c + 1 : k;
                off += (size_t)snprintf(chain + off, off < sizeof chain ? sizeof chain - off : 0,
                                        "%s%s", off ? " -> " : "", nm);
            }
            {
                const char *c = strrchr(key, ':');
                const char *nm = c ? c + 1 : key;
                snprintf(chain + (off < sizeof chain ? off : sizeof chain - 1),
                         off < sizeof chain ? sizeof chain - off : 1, " -> %s", nm);
            }
            report_module_error_key(ctx, "module_cycle", "chain", chain, NULL);
            goto fail;
        }
    }

    /* 3. 已收集则复用 */
    for (i = 0; i < cc->ncollected; i++) {
        if (strcmp(cc->collected[i]->key, key) == 0) {
            ns_dep *existing = cc->collected[i];
            ns_free_mem(&ctx->alloc, key);
            ns_free_mem(&ctx->alloc, path);
            ns_free_mem(&ctx->alloc, source);
            ns_free_mem(&ctx->alloc, pkg);
            ns_free_mem(&ctx->alloc, module);
            return existing;
        }
    }

    /* 4. 读取源码 */
    src_code = loader_read_module(ctx, path);
    if (!src_code) {
        {
            char disp[1024];
            module_path_display(ctx, path, disp, sizeof disp);
            report_module_error_key(ctx, "module_not_found", "name", use->pkg, "path", disp, NULL);
        }
        goto fail;
    }

    dep = (ns_dep *)ns_alloc_mem(&ctx->alloc, sizeof(ns_dep));
    if (!dep) {
        ns_free_mem(&ctx->alloc, src_code);
        goto oom;
    }
    memset(dep, 0, sizeof *dep);
    dep->key = key;
    dep->path = path;
    dep->source = source;
    dep->pkg = pkg;
    dep->module = module;
    dep->obj_name = xstrdup(ctx, use->obj_name);
    dep->autoinit_start = -1;
    dep->autoinit_end = -1;
    key = path = source = pkg = module = NULL;
    if (!dep->obj_name) {
        ns_free_mem(&ctx->alloc, src_code);
        dep_free(ctx, dep);
        goto oom;
    }
    dep->prog = ns_program_parse(&ctx->alloc, src_code, dep->path);
    ns_free_mem(&ctx->alloc, src_code);
    src_code = NULL;
    if (!dep->prog) {
        dep_free(ctx, dep);
        goto oom;
    }

    /* 5. 解析模块头部（报告前缀用模块名） */
    {
        ns_program *saved_prog = ctx->prog;
        ns_header_result hdr;
        int ok;
        ctx->prog = dep->prog;
        ok = parse_header_blocks(ctx, &hdr, dep->module);
        ctx->prog = saved_prog;
        if (!ok) {
            dep_free(ctx, dep);
            return NULL;
        }
        dep->cmdargs = hdr.cmdargs;
        memset(&hdr.cmdargs, 0, sizeof hdr.cmdargs);
        dep->autoinit_start = hdr.autoinit_start;
        dep->autoinit_end = hdr.autoinit_end;

        /* 6. 加入 collected 后再递归子依赖（diamond 复用/环检测顺序对齐 TS） */
        if (cc->ncollected >= cc->cap_collected) {
            size_t ncap = cc->cap_collected == 0 ? 8 : cc->cap_collected * 2;
            ns_dep **nc = (ns_dep **)ns_alloc_mem(&ctx->alloc, sizeof(ns_dep *) * ncap);
            if (!nc) {
                use_list_clear(ctx, &hdr.uses);
                dep_free(ctx, dep);
                goto oom;
            }
            if (cc->collected && cc->ncollected > 0)
                memcpy(nc, cc->collected, sizeof(ns_dep *) * cc->ncollected);
            if (cc->collected) ns_free_mem(&ctx->alloc, cc->collected);
            cc->collected = nc;
            cc->cap_collected = ncap;
        }
        cc->collected[cc->ncollected++] = dep;
        if (!collect_push_visiting(ctx, cc, dep->key)) {
            use_list_clear(ctx, &hdr.uses);
            goto oom;
        }
        for (i = 0; i < hdr.uses.n; i++) {
            ns_dep *child = collect_dep(ctx, &hdr.uses.items[i], dep->path, cc);
            if (!child) {
                cc->nvisiting--;
                use_list_clear(ctx, &hdr.uses);
                return NULL;
            }
            if (!dep_add_child(ctx, dep, child)) {
                cc->nvisiting--;
                use_list_clear(ctx, &hdr.uses);
                goto oom;
            }
        }
        cc->nvisiting--;
        use_list_clear(ctx, &hdr.uses);
    }
    return dep;

oom:
fail:
    if (key) ns_free_mem(&ctx->alloc, key);
    if (path) ns_free_mem(&ctx->alloc, path);
    if (source) ns_free_mem(&ctx->alloc, source);
    if (pkg) ns_free_mem(&ctx->alloc, pkg);
    if (module) ns_free_mem(&ctx->alloc, module);
    if (src_code) ns_free_mem(&ctx->alloc, src_code);
    return NULL;
}

static int module_add_use(ns_ctx *ctx, ns_module *m, const char *obj_name, ns_module *target) {
    if (m->nuses >= m->cap_uses) {
        size_t ncap = m->cap_uses == 0 ? 4 : m->cap_uses * 2;
        ns_module_use *nu = (ns_module_use *)ns_alloc_mem(&ctx->alloc, sizeof(ns_module_use) * ncap);
        if (!nu) return 0;
        if (m->uses && m->nuses > 0) memcpy(nu, m->uses, sizeof(ns_module_use) * m->nuses);
        if (m->uses) ns_free_mem(&ctx->alloc, m->uses);
        m->uses = nu;
        m->cap_uses = ncap;
    }
    m->uses[m->nuses].obj_name = xstrdup(ctx, obj_name);
    m->uses[m->nuses].mod = target;
    if (!m->uses[m->nuses].obj_name) return 0;
    m->nuses++;
    return 1;
}

static int program_add_use(ns_ctx *ctx, const char *obj_name, ns_module *target) {
    if (ctx->nprogram_uses >= ctx->cap_program_uses) {
        size_t ncap = ctx->cap_program_uses == 0 ? 4 : ctx->cap_program_uses * 2;
        ns_module_use *nu =
            (ns_module_use *)ns_alloc_mem(&ctx->alloc, sizeof(ns_module_use) * ncap);
        if (!nu) return 0;
        if (ctx->program_uses && ctx->nprogram_uses > 0)
            memcpy(nu, ctx->program_uses, sizeof(ns_module_use) * ctx->nprogram_uses);
        if (ctx->program_uses) ns_free_mem(&ctx->alloc, ctx->program_uses);
        ctx->program_uses = nu;
        ctx->cap_program_uses = ncap;
    }
    ctx->program_uses[ctx->nprogram_uses].obj_name = xstrdup(ctx, obj_name);
    ctx->program_uses[ctx->nprogram_uses].mod = target;
    if (!ctx->program_uses[ctx->nprogram_uses].obj_name) return 0;
    ctx->nprogram_uses++;
    return 1;
}

static int autoinit_in_bounds(ns_ctx *ctx, int start, int end) {
    int pc = ctx->pc;
    size_t i;
    if (pc < 0 || pc >= (int)ctx->prog->line_count) return 0;
    if (pc >= start && pc <= end) return 1;
    for (i = ctx->ncfs; i > 0; i--) {
        if (ctx->cfs[i - 1].kind == NS_CF_FUNCTION) return 1;
    }
    return 0;
}

static int execute_module_autoinit(ns_ctx *ctx, ns_dep *dep, ns_module *m) {
    int start = dep->autoinit_start, end = dep->autoinit_end;
    int saved_ml = ctx->multiline_comment;
    if (start < 0) return 1;
    ctx->module_output_ctx = m;
    ctx->multiline_comment = 0;
    ctx->pc = start;
    while (autoinit_in_bounds(ctx, start, end)) {
        const ns_source_line *ln = &ctx->prog->lines[ctx->pc];
        const char *line = ln->text;
        if (strcmp(line, "///") == 0) {
            ctx->multiline_comment = !ctx->multiline_comment;
            ctx->pc++;
            continue;
        }
        if (ctx->multiline_comment) {
            ctx->pc++;
            continue;
        }
        if (ln->is_empty || ln->is_comment) {
            ctx->pc++;
            continue;
        }
        if (ln->stmt == NS_STMT_GLOBAL) {
            ctx->pc++;
            continue;
        }
        if (line[0] == ':') {
            if (ns_line_is_func_def(line)) {
                int endLine = -1, j;
                for (j = ctx->pc + 1; j < (int)ctx->prog->line_count; j++) {
                    if (ctx->prog->lines[j].is_end_tag) {
                        endLine = j;
                        break;
                    }
                }
                if (endLine != -1) {
                    ctx->pc = endLine + 1;
                    continue;
                }
            } else if (ln->is_end_tag) {
                execute_command(ctx, ln, line);
            }
            ctx->pc++;
            continue;
        }
        execute_command(ctx, ln, line);
        if (ctx->exc_type != NS_EXC_NONE) {
            if (handle_exception(ctx)) continue;
            ns_report(ctx, ctx->exc_type, ctx->pc + 1, ctx->exc_msg ? ctx->exc_msg : "");
            ctx->exc_type = NS_EXC_NONE;
            if (ctx->exc_msg) {
                ns_free_mem(&ctx->alloc, ctx->exc_msg);
                ctx->exc_msg = NULL;
            }
            {
                int k;
                for (k = (int)ctx->ncfs - 1; k >= 0; k--) {
                    if (ctx->cfs[k].kind == NS_CF_FUNCTION && ctx->cfs[k].has_saved_ctx)
                        module_ctx_pop(ctx, &ctx->cfs[k].saved_ctx);
                }
                while (ctx->ncfs > 0) cf_pop(ctx);
            }
            ctx->n_exc = 0;
            ctx->has_pending = 0;
            if (ctx->pending_msg) {
                ns_free_mem(&ctx->alloc, ctx->pending_msg);
                ctx->pending_msg = NULL;
            }
            clear_all_locals(ctx);
            ctx->multiline_comment = saved_ml;
            return 0;
        }
        ctx->pc++;
    }
    ctx->multiline_comment = saved_ml;
    return 1;
}

static int load_module_file(ns_ctx *ctx, ns_dep *dep, ns_module *m) {
    ns_exec_state saved;
    int saved_pc = ctx->pc;
    int saved_ml = ctx->multiline_comment;
    int ok = 1;
    size_t i;
    exec_state_save(ctx, &saved);
    ctx->prog = m->prog;
    ctx->globals = NULL;
    ctx->nglobals = ctx->cap_globals = 0;
    ctx->funcs = NULL;
    ctx->nfuncs = ctx->cap_funcs = 0;
    ctx->returns = NULL;
    ctx->nreturns = ctx->cap_returns = 0;
    ctx->current_module = NULL;
    ctx->module_output_ctx = NULL;
    ctx->has_frame_owner_override = 0;
    ctx->frame_owner_override = NULL;
    ctx->slot_cache_valid = 0;
    ctx->pc = saved_pc; /* 对齐 TS：模块加载期扫描/槽位表日志沿用调用方行指针 */
    ctx->multiline_comment = 0;
    ctx->nlocals = 0;
    ctx->ncfs = 0;
    ctx->n_for_blocks = 0;
    ctx->n_exc = 0;
    ctx->nbroken = 0;
    ctx->has_pending = 0;

    scan_functions(ctx);
    log_slot_table_built(ctx);
    ctx->pc = 0;

    /* cmdargs param（模块被 use 时不接收命令行值，按默认值绑定模块私有只读全局） */
    for (i = 0; i < dep->cmdargs.n; i++) {
        ns_cmdarg_def *d = &dep->cmdargs.defs[i];
        ns_value dv = ns_value_undefined();
        if (cmdarg_default_value(ctx, d, &dv)) {
            ns_dtype dt = d->ptype == 0 ? NS_DT_STRING : d->ptype == 1 ? NS_DT_BOOL
                          : d->ptype == 2 ? NS_DT_INT : NS_DT_FLOAT;
            add_variable(ctx, d->name, &dv, dt, 0, -1, 1, 1);
        }
        ns_release(&dv);
    }

    /* 全文件 global 声明统一建立模块私有全局 */
    for (i = 0; i < (size_t)ctx->prog->line_count; i++) {
        ns_source_line *ln = &ctx->prog->lines[i];
        if (ln->stmt != NS_STMT_GLOBAL) continue;
        ctx->pc = (int)i;
        execute_command(ctx, ln, ln->text);
    }
    ctx->pc = 0;

    if (dep->autoinit_start >= 0) {
        if (!execute_module_autoinit(ctx, dep, m)) ok = 0;
    }

    if (ok) {
        m->globals = ctx->globals;
        m->nglobals = ctx->nglobals;
        m->cap_globals = ctx->cap_globals;
        m->funcs = ctx->funcs;
        m->nfuncs = ctx->nfuncs;
        m->cap_funcs = ctx->cap_funcs;
        m->returns = ctx->returns;
        m->nreturns = ctx->nreturns;
        m->cap_returns = ctx->cap_returns;
    } else {
        for (i = 0; i < ctx->nglobals; i++) var_dispose(ctx, &ctx->globals[i]);
        if (ctx->globals) ns_free_mem(&ctx->alloc, ctx->globals);
        for (i = 0; i < ctx->nreturns; i++) {
            if (ctx->returns[i].func_name) ns_free_mem(&ctx->alloc, ctx->returns[i].func_name);
            if (ctx->returns[i].var_name) ns_free_mem(&ctx->alloc, ctx->returns[i].var_name);
            ns_release(&ctx->returns[i].value);
        }
        if (ctx->returns) ns_free_mem(&ctx->alloc, ctx->returns);
        {
            size_t nf = ctx->nfuncs;
            for (i = 0; i < nf; i++) func_info_dispose(ctx, &ctx->funcs[i]);
            if (ctx->funcs) ns_free_mem(&ctx->alloc, ctx->funcs);
        }
        m->globals = NULL;
        m->funcs = NULL;
        m->returns = NULL;
    }
    clear_all_locals(ctx);
    while (ctx->ncfs > 0) cf_pop(ctx);
    ctx->n_exc = 0;
    ctx->nbroken = 0;
    exec_state_restore(ctx, &saved);
    ctx->pc = saved_pc;
    ctx->multiline_comment = saved_ml;
    ctx->slot_cache_valid = 0;
    return ok;
}

static ns_module *load_module_deep(ns_ctx *ctx, ns_dep *dep) {
    ns_module *existing = registry_find_module(ctx, dep->key);
    ns_module *m;
    size_t i;
    if (existing) return existing;
    m = (ns_module *)ns_alloc_mem(&ctx->alloc, sizeof(ns_module));
    if (!m) return NULL;
    memset(m, 0, sizeof *m);
    m->key = xstrdup(ctx, dep->key);
    m->source = xstrdup(ctx, dep->source);
    m->pkg = xstrdup(ctx, dep->pkg);
    m->module = xstrdup(ctx, dep->module);
    m->obj_name = xstrdup(ctx, dep->obj_name);
    m->path = xstrdup(ctx, dep->path);
    m->prog = dep->prog;
    dep->prog = NULL;
    m->autoinit_start = dep->autoinit_start;
    m->autoinit_end = dep->autoinit_end;
    if (!m->key || !m->source || !m->pkg || !m->module || !m->obj_name || !m->path || !m->prog) {
        module_free_one(ctx, m);
        return NULL;
    }
    for (i = 0; i < dep->ndeps; i++) {
        ns_dep *cd = dep->deps[i];
        ns_module *cm = load_module_deep(ctx, cd);
        if (!cm) {
            module_free_one(ctx, m);
            return NULL;
        }
        if (!module_add_use(ctx, m, cd->obj_name, cm)) {
            module_free_one(ctx, m);
            return NULL;
        }
    }
    if (!load_module_file(ctx, dep, m)) {
        module_free_one(ctx, m);
        return NULL;
    }
    if (ctx->nmodules >= ctx->cap_modules) {
        size_t ncap = ctx->cap_modules == 0 ? 4 : ctx->cap_modules * 2;
        ns_module **nm = (ns_module **)ns_alloc_mem(&ctx->alloc, sizeof(ns_module *) * ncap);
        if (!nm) {
            module_free_one(ctx, m);
            return NULL;
        }
        if (ctx->modules && ctx->nmodules > 0)
            memcpy(nm, ctx->modules, sizeof(ns_module *) * ctx->nmodules);
        if (ctx->modules) ns_free_mem(&ctx->alloc, ctx->modules);
        ctx->modules = nm;
        ctx->cap_modules = ncap;
    }
    ctx->modules[ctx->nmodules++] = m;
    return m;
}

static int load_modules(ns_ctx *ctx, ns_header_result *hdr) {
    ns_collect_ctx cc;
    size_t i;
    int ok = 1;
    if (ctx->module_system_ready || ctx->module_load_failed) return !ctx->module_load_failed;
    if (hdr->uses.n == 0) {
        ctx->module_system_ready = 1;
        return 1;
    }
    if (!ctx->cfg.module_loader) {
        report_module_error_key(ctx, "module_loader_missing", NULL);
        ctx->module_load_failed = 1;
        return 0;
    }
    memset(&cc, 0, sizeof cc);
    for (i = 0; i < hdr->uses.n; i++) {
        ns_dep *d;
        ns_module *m;
        d = collect_dep(ctx, &hdr->uses.items[i], ctx->current_file, &cc);
        if (!d) {
            ok = 0;
            break;
        }
        m = load_module_deep(ctx, d);
        if (!m) {
            ok = 0;
            break;
        }
        if (!program_add_use(ctx, hdr->uses.items[i].obj_name, m)) {
            ok = 0;
            break;
        }
    }
    collect_ctx_free(ctx, &cc);
    if (!ok) {
        ctx->module_load_failed = 1;
        return 0;
    }
    ctx->module_system_ready = 1;
    return 1;
}

static void preestablish_entry_globals(ns_ctx *ctx) {
    int i;
    int save_pc = ctx->pc;
    for (i = 0; i < (int)ctx->prog->line_count; i++) {
        const ns_source_line *ln = &ctx->prog->lines[i];
        const char *line = ln->text;
        if (ns_line_is_func_def(line)) {
            int j;
            for (j = i + 1; j < (int)ctx->prog->line_count; j++) {
                if (ctx->prog->lines[j].is_end_tag) {
                    i = j;
                    break;
                }
            }
            continue;
        }
        if (ln->stmt == NS_STMT_GLOBAL) {
            ctx->pc = i;
            execute_command(ctx, ln, line);
            if (ctx->exc_type != NS_EXC_NONE) {
                /* 预建立阶段错误（异常）向主循环传播前先终止：TS 在此未包 catch，
                 * 由 run() 外层 try 捕获？实际 preestablishEntryGlobals 调用在 try 外，
                 * 会直接命中 main 的 catch（CLI 读文件错误分支）。M1 记录为运行时错误并停止。 */
                ctx->pc = save_pc;
                return;
            }
        }
    }
    ctx->pc = save_pc;
}

static void reset_runtime(ns_ctx *ctx) {
    runtime_free(ctx);
    ctx->debug_level = ctx->cfg.debug;
    ctx->multiline_comment = 0;
    ctx->pc = 0;
}

/* 解释主循环（ns_run 与宿主 ns_call 共用）；返回未捕获异常对应状态（无异常 NS_OK） */
static ns_status run_interpreter_loop(ns_ctx *ctx) {
    ns_status loop_status = NS_OK;
    while (ctx->pc < (int)ctx->prog->line_count) {
        const ns_source_line *ln = &ctx->prog->lines[ctx->pc];
        const char *line = ln->text;

        if (line[0] == '/' && strcmp(line, "///") == 0) {
            ctx->multiline_comment = !ctx->multiline_comment;
            ctx->pc++;
            continue;
        }
        if (ctx->multiline_comment) {
            ctx->pc++;
            continue;
        }
        if (ln->is_empty || ln->is_comment) {
            ctx->pc++;
            continue;
        }
        if (line[0] == ':') {
            if (ns_line_is_func_def(line)) {
                int endLine = -1;
                int j;
                for (j = ctx->pc + 1; j < (int)ctx->prog->line_count; j++) {
                    if (ctx->prog->lines[j].is_end_tag) {
                        endLine = j;
                        break;
                    }
                }
                if (endLine != -1) {
                    ctx->pc = endLine + 1;
                    continue;
                }
            } else if (ln->is_end_tag) {
                execute_command(ctx, ln, line);
            }
            ctx->pc++;
            continue;
        }
        if (ln->stmt == NS_STMT_GLOBAL) {
            ctx->pc++;
            continue;
        }

        execute_command(ctx, ln, line);

        if (ctx->exc_type != NS_EXC_NONE) {
            if (handle_exception(ctx)) {
                continue; /* 已跳转到 catch 行，由主循环继续执行 */
            }
            /* 未捕获异常：报告错误并终止执行 */
            loop_status = status_of_exc(ctx->exc_type);
            ns_report(ctx, ctx->exc_type, ctx->pc + 1, ctx->exc_msg ? ctx->exc_msg : "");
            ctx->exc_type = NS_EXC_NONE;
            if (ctx->exc_msg) {
                ns_free_mem(&ctx->alloc, ctx->exc_msg);
                ctx->exc_msg = NULL;
            }
            /* M5：终止前恢复被留在栈上的模块函数上下文（保证后续释放/复用回到主上下文） */
            {
                int k;
                for (k = (int)ctx->ncfs - 1; k >= 0; k--) {
                    if (ctx->cfs[k].kind == NS_CF_FUNCTION && ctx->cfs[k].has_saved_ctx)
                        module_ctx_pop(ctx, &ctx->cfs[k].saved_ctx);
                }
                ctx->has_frame_owner_override = 0;
                ctx->frame_owner_override = NULL;
            }
            ctx->pc = (int)ctx->prog->line_count;
        } else {
            ctx->pc++;
        }
    }
    return loop_status;
}

ns_status ns_run(ns_ctx *ctx) {
    if (!ctx || !ctx->prog) return NS_ERR_BADARG;
    reset_runtime(ctx);
    {
        ns_header_result hdr;
        if (!parse_header_blocks(ctx, &hdr, NULL)) {
            return NS_OK; /* 头部语法错误：已报告，程序不执行 */
        }
        /* 加载期扫描：函数定义/标签与静态检查（对齐 TS scanTagsAndFunctions，先于 debug 级别设置） */
        scan_functions(ctx);
        log_slot_table_built(ctx);

        /* 首行 debug 指令：无论命令行是否显式 --debug，首行 `debug N` 都跳过执行
         * （对齐 TS 实际默认路径 NSVM 编译期跳过首行 debug；仅未指定 --debug 时应用脚本内级别） */
        if (ctx->prog->line_count > 0) {
            const char *first = ctx->prog->lines[0].text;
            if (starts_with(first, "debug ")) {
                if (!ctx->cfg.debug_set) {
                    const char *levelStr = first + 6;
                    int ok = 0;
                    long level = parse_leading_int(levelStr, &ok);
                    if (ok) {
                        char msg[256];
                        char numbuf[32];
                        ctx->debug_level = (int)level;
                        snprintf(numbuf, sizeof numbuf, "%d", ctx->debug_level);
                        ns_i18n_format(ctx->cfg.lang, "dbg_debug_level_set", msg, sizeof msg,
                                       "level", numbuf, NULL);
                        debug_log(ctx, 1, msg);
                    } else {
                        char msg[512];
                        ns_i18n_format(ctx->cfg.lang, "dbg_doc_debug_lower", msg, sizeof msg,
                                       "docLevel", "NaN", "extLevel", "0", NULL);
                        debug_log(ctx, 1, msg);
                    }
                }
                ctx->pc = 1;
            }
        }

        if (!bind_cmdargs(ctx, &hdr.cmdargs)) {
            header_result_clear(ctx, &hdr);
            return NS_OK; /* 绑定错误：已报告，程序不执行 */
        }
        /* M5：两阶段模块加载（依赖图收集 → 按依赖顺序加载）；失败时主程序整体不执行 */
        if (!load_modules(ctx, &hdr)) {
            header_result_clear(ctx, &hdr);
            return NS_OK;
        }
        header_result_clear(ctx, &hdr);
    }

    preestablish_entry_globals(ctx);
    if (ctx->exc_type != NS_EXC_NONE) {
        ns_report(ctx, ctx->exc_type, ctx->pc + 1, ctx->exc_msg ? ctx->exc_msg : "");
        ctx->exc_type = NS_EXC_NONE;
        ctx->pc = (int)ctx->prog->line_count;
    }

    ctx->has_run = 1;
    (void)run_interpreter_loop(ctx);

    /* 结束日志：异常栈非空 → 程序因错误而停止；否则程序执行完毕 */
    {
        char msg[256];
        const char *key = ctx->n_exc > 0 ? "dbg_program_stopped_error" : "dbg_program_finished";
        ns_i18n_format(ctx->cfg.lang, key, msg, sizeof msg, NULL);
        debug_log(ctx, 1, msg);
    }
    return NS_OK;
}

/* ===================== 嵌入接口 ===================== */

ns_status ns_load_source(ns_ctx *ctx, const char *src, const char *name) {
    ns_program *prog;
    if (!ctx || !src) return NS_ERR_BADARG;
    prog = ns_program_parse(&ctx->alloc, src, name);
    if (!prog) return NS_ERR_NOMEM;
    if (ctx->prog) ns_program_free(ctx->prog);
    ctx->prog = prog;
    if (ctx->current_file) {
        ns_free_mem(&ctx->alloc, ctx->current_file);
        ctx->current_file = NULL;
    }
    if (name) ctx->current_file = xstrdup(ctx, name);
    ctx->has_run = 0;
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

static ns_host_func *lookup_host_func(ns_ctx *ctx, const char *full_name) {
    size_t i;
    if (!ctx || !full_name) return NULL;
    for (i = 0; i < ctx->n_host_funcs; i++) {
        if (strcmp(ctx->host_funcs[i].full_name, full_name) == 0) return &ctx->host_funcs[i];
    }
    if (starts_with(full_name, "global.")) {
        const char *shortn = full_name + 7;
        for (i = 0; i < ctx->n_host_funcs; i++) {
            if (strcmp(ctx->host_funcs[i].full_name, shortn) == 0) return &ctx->host_funcs[i];
        }
    }
    return NULL;
}

int ns_host_func_exists(ns_ctx *ctx, const char *full_name) {
    return lookup_host_func(ctx, full_name) != NULL;
}

int ns_host_call_value(ns_ctx *ctx, const char *full_name, const ns_value *args, size_t nargs,
                       ns_value *out) {
    ns_host_func *h = lookup_host_func(ctx, full_name);
    ns_value rv;
    if (!h || !out) return 2;
    rv = h->fn(ctx, h->user, args, nargs);
    if (ctx->exc_type != NS_EXC_NONE) {
        ns_release(&rv);
        return 1;
    }
    *out = rv;
    return 0;
}

void ns_raise_error(ns_ctx *ctx, ns_status status, const char *message) {
    ns_exc_type et;
    if (!ctx) return;
    switch (status) {
    case NS_ERR_SYNTAX: et = NS_EXC_SYNTAX; break;
    case NS_ERR_TYPE: et = NS_EXC_TYPE; break;
    case NS_ERR_REFERENCE: et = NS_EXC_REFERENCE; break;
    case NS_ERR_RANGE: et = NS_EXC_RANGE; break;
    case NS_ERR_ASSERTION: et = NS_EXC_ASSERTION; break;
    case NS_ERR_LOOP_INIT: et = NS_EXC_LOOP_INIT; break;
    case NS_ERR_LOOP_UPDATE: et = NS_EXC_LOOP_UPDATE; break;
    default: et = NS_EXC_UNKNOWN; break;
    }
    ns_throw(ctx, et, message ? message : "");
}

ns_status ns_call(ns_ctx *ctx, const char *name, const ns_value *args, size_t nargs, ns_value *ret) {
    ns_func_info *func;
    size_t i;
    int frame_id, call_var_start, body_start, old_pc;
    int cfs_before;
    ns_cf_block *b;
    ns_status rc;
    if (!ctx || !name || (nargs > 0 && !args)) return NS_ERR_BADARG;
    if (ret) *ret = ns_value_undefined();
    if (!ctx->prog || !ctx->has_run) return NS_ERR_RUNTIME;
    if (ctx->ncfs != 0) return NS_ERR_RUNTIME; /* 非重入：禁止从脚本执行中回调 ns_call */
    func = find_func(ctx, name);
    if (!func) return NS_ERR_REFERENCE;
    if (nargs != func->nparams) return NS_ERR_BADARG;
    /* 先校验全部实参（不改动运行期） */
    for (i = 0; i < func->nparams; i++) {
        const ns_func_param *p = &func->params[i];
        const ns_value *a = &args[i];
        if (a->kind == NS_VAL_UNDEFINED) return NS_ERR_TYPE;
        if (p->type == NS_DT_ARRAY) {
            if (a->kind != NS_VAL_ARRAY) return NS_ERR_TYPE;
            if (ns_array_len(a) > 0 && p->array_elem != NS_DT_UNDEFINED) {
                ns_dtype aet = ns_array_elem_type(a);
                if (aet != NS_DT_UNDEFINED && !array_elem_fits(aet, p->array_elem)) return NS_ERR_TYPE;
            }
        } else if (!validate_type(a, p->type)) {
            return NS_ERR_TYPE;
        }
    }
    old_pc = ctx->pc;
    cfs_before = (int)ctx->ncfs;
    ctx->exc_type = NS_EXC_NONE;
    ns_release(&ctx->host_ret);
    ctx->host_ret = ns_value_undefined();
    ctx->host_ret_set = 0;
    frame_id = ++ctx->call_frame_id;
    call_var_start = (int)ctx->nlocals;
    for (i = 0; i < func->nparams; i++) {
        const ns_func_param *p = &func->params[i];
        if (p->type == NS_DT_ARRAY) {
            ns_value av = ns_value_clone(&args[i]);
            int is_ro = p->is_mutable ? 0 : 1;
            push_local_array_raw(ctx, p->name, av, func->start_line + 1, func->end_line, frame_id, 0,
                                 is_ro);
        } else {
            add_variable_ex(ctx, p->name, &args[i], p->type, func->start_line + 1, func->end_line, 0,
                            0, frame_id, 1, ctx->debug_level == 0);
        }
    }
    body_start = func->start_line + 1;
    while (body_start < func->end_line) {
        const char *bl = ctx->prog->lines[body_start].text;
        if (bl[0] == '\0' || bl[0] == ':') {
            body_start++;
            continue;
        }
        break;
    }
    if (!func->is_void && func->return_var_name) {
        ns_value u = ns_value_undefined();
        add_variable_ex(ctx, func->return_var_name, &u, func->return_type, body_start,
                        func->end_line, 0, 0, frame_id, 1, ctx->debug_level == 0);
    }
    b = cf_push(ctx, NS_CF_FUNCTION);
    if (b) {
        b->func_name = xstrdup(ctx, func->name);
        b->return_var_name = NULL;
        b->func_start = func->start_line;
        b->func_end = func->end_line;
        b->start = func->start_line;
        b->call_from = (int)ctx->prog->line_count;
        b->frame_id = frame_id;
        b->frame_var_start = call_var_start;
        b->is_host_call = 1;
    }
    ctx->pc = func->start_line + 1;
    rc = run_interpreter_loop(ctx);
    if (rc != NS_OK || !ctx->host_ret_set) {
        while ((int)ctx->ncfs > cfs_before) cf_pop(ctx);
        truncate_locals(ctx, call_var_start);
        ns_release(&ctx->host_ret);
        ctx->host_ret = ns_value_undefined();
        ctx->host_ret_set = 0;
        ctx->pc = old_pc;
        return rc != NS_OK ? rc : NS_ERR_RUNTIME;
    }
    while ((int)ctx->ncfs > cfs_before) cf_pop(ctx);
    if (ret) {
        *ret = ctx->host_ret;
        ctx->host_ret = ns_value_undefined();
    } else {
        ns_release(&ctx->host_ret);
        ctx->host_ret = ns_value_undefined();
    }
    ctx->host_ret_set = 0;
    ctx->pc = old_pc;
    return NS_OK;
}

ns_status ns_register_host(ns_ctx *ctx, const char *obj, const char *name, ns_host_fn fn, void *user) {
    char *full;
    size_t i;
    if (!ctx || !name || !fn) return NS_ERR_BADARG;
    if (!is_valid_identifier(name)) return NS_ERR_BADARG;
    if (obj && obj[0]) {
        size_t on, nn;
        if (!is_valid_identifier(obj)) return NS_ERR_BADARG;
        on = strlen(obj);
        nn = strlen(name);
        full = (char *)ns_alloc_mem(&ctx->alloc, on + 1 + nn + 1);
        if (!full) return NS_ERR_NOMEM;
        memcpy(full, obj, on);
        full[on] = '.';
        memcpy(full + on + 1, name, nn + 1);
    } else {
        full = xstrdup(ctx, name);
        if (!full) return NS_ERR_NOMEM;
    }
    for (i = 0; i < ctx->n_host_funcs; i++) {
        if (strcmp(ctx->host_funcs[i].full_name, full) == 0) {
            ctx->host_funcs[i].fn = fn;
            ctx->host_funcs[i].user = user;
            ns_free_mem(&ctx->alloc, full);
            return NS_OK;
        }
    }
    if (ctx->n_host_funcs >= ctx->cap_host_funcs) {
        size_t ncap = ctx->cap_host_funcs == 0 ? 4 : ctx->cap_host_funcs * 2;
        ns_host_func *nh =
            (ns_host_func *)ns_alloc_mem(&ctx->alloc, sizeof(ns_host_func) * ncap);
        if (!nh) {
            ns_free_mem(&ctx->alloc, full);
            return NS_ERR_NOMEM;
        }
        if (ctx->host_funcs && ctx->n_host_funcs > 0)
            memcpy(nh, ctx->host_funcs, sizeof(ns_host_func) * ctx->n_host_funcs);
        if (ctx->host_funcs) ns_free_mem(&ctx->alloc, ctx->host_funcs);
        ctx->host_funcs = nh;
        ctx->cap_host_funcs = ncap;
    }
    ctx->host_funcs[ctx->n_host_funcs].full_name = full;
    ctx->host_funcs[ctx->n_host_funcs].fn = fn;
    ctx->host_funcs[ctx->n_host_funcs].user = user;
    ctx->n_host_funcs++;
    return NS_OK;
}

void ns_set_lang(ns_ctx *ctx, ns_lang lang) {
    if (ctx) ctx->cfg.lang = lang;
}

ns_lang ns_get_lang(const ns_ctx *ctx) {
    return ctx ? ctx->cfg.lang : NS_LANG_ZH;
}

void ns_set_debug(ns_ctx *ctx, int level) {
    if (ctx) {
        ctx->cfg.debug = level;
        ctx->debug_level = level;
    }
}

int ns_get_debug(const ns_ctx *ctx) {
    return ctx ? ctx->cfg.debug : 0;
}
