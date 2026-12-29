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
        if (line > 0) {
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

static void write_default_error(ns_ctx *ctx, ns_status status, int line, const char *message) {
    char buf[2048];
    int code = status_code(status);
    int en = (ctx->cfg.lang == NS_LANG_EN);
    const char *name = en ? status_name_en(status) : status_name_zh(status);
    if (line > 0) {
        snprintf(buf, sizeof buf, en ? "[ERROR %d] [Line %d] %s: %s\n" : "[ERROR %d] [行 %d] %s: %s\n",
                 code, line, name, message ? message : "");
    } else {
        snprintf(buf, sizeof buf, "[ERROR %d] %s: %s\n", code, name, message ? message : "");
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
    char line[2048];
    if (ctx->debug_level < level) return;
    snprintf(line, sizeof line, "[DEBUG %d] [Line %d] %s", level, ctx->pc + 1, msg);
    emit_line(ctx, line);
}

/* ===================== 销毁 / 运行期状态 ===================== */

static void var_dispose(ns_ctx *ctx, ns_var *v) {
    if (v->name) ns_free_mem(&ctx->alloc, v->name);
    ns_release(&v->value);
}

static void cf_dispose(ns_ctx *ctx, ns_cf_block *b) {
    if (b->update_expr) ns_free_mem(&ctx->alloc, b->update_expr);
    if (b->var_name) ns_free_mem(&ctx->alloc, b->var_name);
    ns_release(&b->switch_cond);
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
    ctx->nbroken = ctx->cap_broken = 0;
    if (ctx->exc_msg) {
        ns_free_mem(&ctx->alloc, ctx->exc_msg);
        ctx->exc_msg = NULL;
    }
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
    if (ctx->prog) ns_program_free(ctx->prog);
    ns_free_mem(&alloc, ctx);
}

/* ===================== 变量 / 作用域 ===================== */

static char *xstrdup(ns_ctx *ctx, const char *s) {
    size_t n = strlen(s) + 1;
    char *p = (char *)ns_alloc_mem(&ctx->alloc, n);
    if (p) memcpy(p, s, n);
    return p;
}

ns_var *ns_find_global(ns_ctx *ctx, const char *name) {
    size_t i;
    for (i = ctx->nglobals; i > 0; i--) {
        if (strcmp(ctx->globals[i - 1].name, name) == 0) return &ctx->globals[i - 1];
    }
    return NULL;
}

int ns_var_in_scope(const ns_var *v, int line) {
    return line >= v->start_line && (line <= v->end_line || v->end_line == -1);
}

ns_var *ns_get_var_info(ns_ctx *ctx, const char *name, int line, int is_global) {
    size_t i;
    if (!is_global) {
        for (i = ctx->nlocals; i > 0; i--) {
            ns_var *v = &ctx->locals[i - 1];
            if (strcmp(v->name, name) == 0 && ns_var_in_scope(v, line)) return v;
        }
    }
    return ns_find_global(ctx, name);
}

static int has_variable(ns_ctx *ctx, const char *name, int line, int is_global) {
    return ns_get_var_info(ctx, name, line, is_global) != NULL;
}

static int validate_type(const ns_value *val, ns_dtype type) {
    if (val->kind == NS_VAL_UNDEFINED) return 1;
    switch (type) {
    case NS_DT_NUMBER:
    case NS_DT_FLOAT:
        return ns_value_is_number(val) && !isnan(ns_value_number(val)) &&
               !isinf(ns_value_number(val));
    case NS_DT_INT: {
        double d;
        if (!ns_value_is_number(val)) return 0;
        d = ns_value_number(val);
        return !isnan(d) && !isinf(d) && floor(d) == d;
    }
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

static int add_variable(ns_ctx *ctx, const char *name, const ns_value *value, ns_dtype type,
                        int start_line, int end_line, int is_global, int is_const) {
    ns_var *v;
    size_t i;
    if (!validate_type(value, type)) {
        char vbuf[128];
        ns_value_to_text(ctx, value, vbuf, sizeof vbuf);
        ns_report_key(ctx, NS_EXC_TYPE, start_line + 1, "assign_type_mismatch", "value", vbuf,
                      "name", name, "type", ns_dtype_name(type), NULL);
        return 0;
    }
    if (is_global) {
        if (ns_find_global(ctx, name)) {
            ns_report_key(ctx, NS_EXC_REFERENCE, 0, "name_already_defined", "name", name, NULL);
            return 0;
        }
        if (!push_var_slot(ctx, &ctx->globals, &ctx->nglobals, &ctx->cap_globals)) return 0;
        v = &ctx->globals[ctx->nglobals - 1];
    } else {
        for (i = 0; i < ctx->nlocals; i++) {
            ns_var *lv = &ctx->locals[i];
            if (strcmp(lv->name, name) == 0 && lv->has_frame == 0 && lv->start_line == start_line &&
                lv->end_line == end_line) {
                ns_report_key(ctx, NS_EXC_REFERENCE, 0, "name_defined_same_scope", "name", name,
                              NULL);
                return 0;
            }
        }
        if (!push_var_slot(ctx, &ctx->locals, &ctx->nlocals, &ctx->cap_locals)) return 0;
        v = &ctx->locals[ctx->nlocals - 1];
    }
    v->name = xstrdup(ctx, name);
    if (!v->name) {
        if (is_global) ctx->nglobals--;
        else ctx->nlocals--;
        return 0;
    }
    v->value = ns_value_clone(value);
    v->type = type;
    v->is_global = is_global;
    v->is_const = is_const;
    v->start_line = start_line;
    v->end_line = end_line;
    v->has_frame = 0;
    v->frame_id = 0;
    return 1;
}

static void cleanup_local_var(ns_ctx *ctx, const char *name, int start_line, int end_line) {
    size_t i;
    for (i = ctx->nlocals; i > 0; i--) {
        ns_var *v = &ctx->locals[i - 1];
        if (strcmp(v->name, name) == 0 && v->start_line == start_line && v->end_line == end_line &&
            !v->has_frame) {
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
    if (!is_global) {
        for (i = ctx->nlocals; i > 0; i--) {
            ns_var *v = &ctx->locals[i - 1];
            if (strcmp(v->name, name) == 0 && ns_var_in_scope(v, line)) {
                if (v->is_const) {
                    ns_report_key(ctx, NS_EXC_TYPE, line + 1, "const_assignment_forbidden", "name",
                                  name, NULL);
                    return 0;
                }
                if (!validate_type(val, v->type)) {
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
            if (!validate_type(val, v->type)) {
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
    return &ctx->cfs[ctx->ncfs - 1];
}

static void cf_pop(ns_ctx *ctx) {
    if (ctx->ncfs == 0) return;
    ctx->ncfs--;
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
        report_unimpl(ctx, "数组声明（M3）");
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
        report_unimpl(ctx, "数组声明（M3）");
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

static void handle_assignment(ns_ctx *ctx, const char *target_raw, ns_value *value,
                              const ns_allocator *alloc_for_free) {
    const char *target = target_raw;
    int is_global = 0;
    (void)alloc_for_free;
    if (starts_with(target, "global.")) {
        target += 7;
        is_global = 1;
    }
    check_loop_var_writable(ctx, target);
    if (ctx->exc_type != NS_EXC_NONE) return;
    if (has_variable(ctx, target, ctx->pc, is_global)) {
        check_loop_var_writable(ctx, target);
        if (ctx->exc_type != NS_EXC_NONE) return;
        set_variable(ctx, target, value, ctx->pc, is_global);
    } else {
        ns_throw_key(ctx, NS_EXC_REFERENCE, "var_undefined_scope", "scope",
                     is_global ? "全局" : "局部", "name", target, NULL);
    }
}

static void execute_operation(ns_ctx *ctx, const char *command) {
    ns_expr_result res;
    if (ns_expr_evaluate(ctx, command, ctx->pc, &res) != 0) return;
    if (res.kind == NS_EXPR_ASSIGNMENT) {
        handle_assignment(ctx, res.target ? res.target : "", &res.value, &ctx->alloc);
        ns_expr_result_clear(ctx, &res);
        return;
    }
    if (res.kind == NS_EXPR_ARRAY_ASSIGNMENT) {
        ns_expr_result_clear(ctx, &res);
        return;
    }
    /* 非赋值表达式结果（TS 兜底：命令含 '=' 时手动切分） */
    {
        const char *eq = strchr(command, '=');
        if (eq != NULL) {
            char lhsbuf[256];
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
            if (has_variable(ctx, lhsbuf, ctx->pc, is_global)) {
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
        if (!cond) scan_if_chain(ctx, 1);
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
                if (!cond) scan_if_chain(ctx, 1);
            }
        }
    }
}

static void execute_while(ns_ctx *ctx, const char *params) {
    const char *p = params;
    size_t len;
    char expr[2048];
    ns_expr_result res;
    int broken_exists = 0;
    int condition = 0;
    int exists = 0;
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
        if (b->kind == NS_CF_WHILE && b->start == ctx->pc && b->frame_id == -1) {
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
        if (b->kind == NS_CF_WHILE && b->start == ctx->pc && b->frame_id == -1) {
            exists = 1;
            break;
        }
    }
    if (!exists) {
        ns_cf_block *b = cf_push(ctx, NS_CF_WHILE);
        if (!b) return;
        b->start = ctx->pc;
        b->frame_id = -1;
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
        if (top->kind == NS_CF_WHILE && top->start < ctx->pc && top->frame_id == -1) {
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
    for (i = 0; i < ctx->nbroken; i++) {
        ns_cf_block *b = &ctx->broken[i];
        if (b->kind == NS_CF_FOR && b->start == ctx->pc && b->frame_id == -1 &&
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
        if (b->kind == NS_CF_FOR && b->start == ctx->pc && b->frame_id == -1 && b->var_name &&
            strcmp(b->var_name, varName) == 0 && b->update_expr &&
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
            b->frame_id = -1;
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
                        ns_var *vi = ns_get_var_info(ctx, varName, ctx->pc, 0);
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
    if (ns_expr_evaluate(ctx, params, ctx->pc, &res) != 0) return;
    if (res.kind == NS_EXPR_VALUE && ns_value_is_number(&res.value)) {
        double d = ns_value_number(&res.value);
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
        } else if (ns_value_is_number(&sw->switch_cond)) {
            if (!ns_value_is_number(&res.value)) type_ok = 0;
            else if (ns_value_number(&res.value) == ns_value_number(&sw->switch_cond)) matched = 1;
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

static void execute_command(ns_ctx *ctx, const ns_source_line *ln, const char *content) {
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
    case NS_STMT_END_TAG:
        /* M2 函数系统接入前：顶层 :end 忽略 */
        return;
    default:
        /* M2/M3 语句（call/return/try/catch/assert/purge/模块头部）：M1 尚未实现 */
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

ns_status ns_run(ns_ctx *ctx) {
    if (!ctx || !ctx->prog) return NS_ERR_BADARG;
    reset_runtime(ctx);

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
                    ns_i18n_format(ctx->cfg.lang, "dbg_debug_level_set", msg, sizeof msg, "level",
                                   numbuf, NULL);
                    debug_log(ctx, 1, msg);
                } else {
                    char msg[512];
                    ns_i18n_format(ctx->cfg.lang, "dbg_doc_debug_lower", msg, sizeof msg, "docLevel",
                                   "NaN", "extLevel", "0", NULL);
                    debug_log(ctx, 1, msg);
                }
            }
            ctx->pc = 1;
        }
    }

    preestablish_entry_globals(ctx);
    if (ctx->exc_type != NS_EXC_NONE) {
        ns_report(ctx, ctx->exc_type, ctx->pc + 1, ctx->exc_msg ? ctx->exc_msg : "");
        ctx->exc_type = NS_EXC_NONE;
        ctx->pc = (int)ctx->prog->line_count;
    }

    while (ctx->pc < (int)ctx->prog->line_count) {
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
            /* 未捕获异常（M1 无 try/catch）：报告错误并终止执行 */
            ns_report(ctx, ctx->exc_type, ctx->pc + 1, ctx->exc_msg ? ctx->exc_msg : "");
            ctx->exc_type = NS_EXC_NONE;
            if (ctx->exc_msg) {
                ns_free_mem(&ctx->alloc, ctx->exc_msg);
                ctx->exc_msg = NULL;
            }
            ctx->pc = (int)ctx->prog->line_count;
        } else {
            ctx->pc++;
        }
    }

    /* 结束日志（M1 无 try 栈：恒为「程序执行完毕」） */
    {
        char msg[256];
        ns_i18n_format(ctx->cfg.lang, "dbg_program_finished", msg, sizeof msg, NULL);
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

ns_status ns_call(ns_ctx *ctx, const char *name, const ns_value *args, size_t nargs, ns_value *ret) {
    (void)args;
    (void)nargs;
    (void)ret;
    if (!ctx || !name) return NS_ERR_BADARG;
    return NS_ERR_UNIMPLEMENTED; /* M2 接入 */
}

ns_status ns_register_host(ns_ctx *ctx, const char *obj, const char *name, ns_host_fn fn, void *user) {
    (void)obj;
    (void)user;
    if (!ctx || !name || !fn) return NS_ERR_BADARG;
    return NS_ERR_UNIMPLEMENTED; /* M2/M3 接入 */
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
