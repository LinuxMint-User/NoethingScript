/* 表达式词法/语法/求值（M1，对齐 TS ExpressionEvaluator 行解释器路径语义） */
#include "internal.h"

#include "i18n.h"

#include <ctype.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef enum ex_kind {
    EX_NUMBER,
    EX_STRING,
    EX_BOOL,
    EX_VAR,
    EX_UNARY,
    EX_BINARY,
    EX_ASSIGN,
    EX_ARRAY_ACCESS,
    EX_ARRAY_ASSIGN,
    EX_CALL
} ex_kind;

typedef struct ex_node {
    ex_kind kind;
    double num;
    int boolean;
    char *str;   /* 字符串字面量 / 变量名 / 赋值目标 / 调用名 */
    char *op;
    int is_global;
    int pos;     /* 出错消息用 token 位置 */
    struct ex_node *a; /* binary/unary: 左/操作数; array: 索引; assign: 右值 */
    struct ex_node *b; /* binary: 右; arrayAssign: 右值 */
    struct ex_node **args;
    int nargs;
} ex_node;

typedef struct parser {
    ns_ctx *ctx;
    ns_arena *ar;
    char **tok;
    size_t ntok;
    size_t idx;
    int line;
    int log_parse; /* 首次建树：输出 parse trace */
} parser;

static void join_tokens(parser *p, char *buf, size_t cap) {
    size_t i, len = 0;
    if (cap == 0) return;
    buf[0] = '\0';
    for (i = 0; i < p->ntok; i++) {
        const char *t = p->tok[i];
        size_t tl = strlen(t);
        if (len + tl + (i > 0 ? 1 : 0) + 1 > cap) break;
        if (i > 0) buf[len++] = ',';
        memcpy(buf + len, t, tl);
        len += tl;
        buf[len] = '\0';
    }
}

static void parse_log_tokens(parser *p, const char *key) {
    char tb[1024], msg[2048];
    if (!p->log_parse) return;
    join_tokens(p, tb, sizeof tb);
    ns_i18n_format(p->ctx->cfg.lang, key, msg, sizeof msg, "tokens", tb, NULL);
    ns_debug_log(p->ctx, 2, msg);
}

static void parse_log_val(parser *p, const char *key, const char *ph, const char *val) {
    char msg[2048];
    if (!p->log_parse) return;
    ns_i18n_format(p->ctx->cfg.lang, key, msg, sizeof msg, ph, val, NULL);
    ns_debug_log(p->ctx, 2, msg);
}

static void parse_log_plain(parser *p, const char *key) {
    char msg[512];
    if (!p->log_parse) return;
    ns_i18n_format(p->ctx->cfg.lang, key, msg, sizeof msg, NULL);
    ns_debug_log(p->ctx, 2, msg);
}

static char *ar_strdup(ns_arena *ar, const char *s) {
    return ns_arena_strdup(ar, s);
}

static int is_plain_number(const char *t) {
    const char *p = t;
    if (!(*p >= '0' && *p <= '9')) return 0;
    while (*p >= '0' && *p <= '9') p++;
    if (*p == '.') {
        p++;
        if (!(*p >= '0' && *p <= '9')) return 0;
        while (*p >= '0' && *p <= '9') p++;
    }
    return *p == '\0';
}

static int is_radix_number(const char *t, int *radix) {
    const char *p;
    if (t[0] != '0') return 0;
    if (t[1] == 'x' || t[1] == 'X') {
        *radix = 16;
        p = t + 2;
        if (!*p) return 0;
        for (; *p; p++) {
            if (!isxdigit((unsigned char)*p)) return 0;
        }
        return 1;
    }
    if (t[1] == 'b' || t[1] == 'B') {
        *radix = 2;
        p = t + 2;
        if (!*p) return 0;
        for (; *p; p++) {
            if (*p != '0' && *p != '1') return 0;
        }
        return 1;
    }
    if (t[1] == 'o' || t[1] == 'O') {
        *radix = 8;
        p = t + 2;
        if (!*p) return 0;
        for (; *p; p++) {
            if (*p < '0' || *p > '7') return 0;
        }
        return 1;
    }
    return 0;
}

static int is_ident_token(const char *t) {
    size_t i;
    if (!((t[0] >= 'a' && t[0] <= 'z') || (t[0] >= 'A' && t[0] <= 'Z') || t[0] == '_'))
        return 0;
    for (i = 1; t[i]; i++) {
        char c = t[i];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
              c == '_' || c == '.'))
            return 0;
    }
    return 1;
}

static int is_space_code(int code) {
    return code == 9 || code == 10 || code == 11 || code == 12 || code == 13 || code == 32 ||
           code == 160 || code == 5760 || (code >= 8192 && code <= 8202) || code == 8232 ||
           code == 8233 || code == 8239 || code == 8287 || code == 12288 || code == 65279;
}

static int throw_pos_key(ns_ctx *ctx, const char *key, const char *pk, size_t pos) {
    char buf[32];
    snprintf(buf, sizeof buf, "%lu", (unsigned long)pos);
    return ns_throw_key(ctx, NS_EXC_SYNTAX, key, pk, buf, NULL);
}

/* ---- 词法 ---- */
static int tokenize(parser *p, const char *e) {
    size_t len = strlen(e);
    size_t i = 0;
    p->tok = (char **)ns_arena_alloc(p->ar, sizeof(char *) * (len + 2));
    if (!p->tok) return ns_throw_key(p->ctx, NS_EXC_UNKNOWN, "expr_eval_error", "expr", e, "inner", "out of memory", NULL);
    p->ntok = 0;
    while (i < len) {
        unsigned char c = (unsigned char)e[i];
        if (is_space_code((int)c)) {
            i++;
            continue;
        }
        if (c >= '0' && c <= '9') {
            size_t start = i;
            i++;
            if (c == '0' && i < len) {
                char n = e[i];
                if (n == 'x' || n == 'X' || n == 'b' || n == 'B' || n == 'o' || n == 'O') i++;
            }
            {
                char pref = (i - start > 1) ? e[start + 1] : 0;
                int hex = (pref == 'x' || pref == 'X');
                int bin = (pref == 'b' || pref == 'B');
                int oct = (pref == 'o' || pref == 'O');
                while (i < len) {
                    char ch = e[i];
                    int ok = (ch == '.');
                    if (!ok) {
                        if (hex) ok = isxdigit((unsigned char)ch);
                        else if (bin) ok = (ch == '0' || ch == '1');
                        else if (oct) ok = (ch >= '0' && ch <= '7');
                        else ok = (ch >= '0' && ch <= '9');
                    }
                    if (!ok) break;
                    i++;
                }
            }
            p->tok[p->ntok++] = ns_arena_strndup(p->ar, e + start, i - start);
            continue;
        }
        if (c == '"') {
            size_t start = i;
            i++;
            while (i < len && e[i] != '"') i++;
            if (i < len) i++;
            p->tok[p->ntok++] = ns_arena_strndup(p->ar, e + start, i - start);
            continue;
        }
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '_') {
            size_t start = i;
            i++;
            while (i < len) {
                char ch = e[i];
                if ((ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9') ||
                    ch == '.' || ch == '_')
                    i++;
                else
                    break;
            }
            p->tok[p->ntok++] = ns_arena_strndup(p->ar, e + start, i - start);
            continue;
        }
        if (c == '+' || c == '-' || c == '*' || c == '/' || c == '%' || c == '=' || c == '<' ||
            c == '>' || c == '!' || c == '&' || c == '|') {
            size_t start = i;
            i++;
            if (i < len) {
                char n = e[i];
                if ((c == '=' && n == '=') || (c == '!' && n == '=') || (c == '<' && n == '=') ||
                    (c == '>' && n == '=') || (c == '&' && n == '&') || (c == '|' && n == '|') ||
                    (c == '*' && n == '*'))
                    i++;
            }
            p->tok[p->ntok++] = ns_arena_strndup(p->ar, e + start, i - start);
            continue;
        }
        if (c == '(' || c == ')' || c == '[' || c == ']' || c == '{' || c == '}' || c == ',' ||
            c == ':') {
            p->tok[p->ntok++] = ns_arena_strndup(p->ar, e + i, 1);
            i++;
            continue;
        }
        {
            char chbuf[2];
            chbuf[0] = (char)c;
            chbuf[1] = '\0';
            {
                char posbuf[32];
                snprintf(posbuf, sizeof posbuf, "%lu", (unsigned long)i);
                return ns_throw_key(p->ctx, NS_EXC_SYNTAX, "unexpected_char", "char", chbuf,
                                    "pos", posbuf, NULL);
            }
        }
    }
    return 0;
}

static ex_node *new_node(ns_arena *ar, ex_kind k) {
    ex_node *n = (ex_node *)ns_arena_alloc(ar, sizeof *n);
    if (!n) return NULL;
    memset(n, 0, sizeof *n);
    n->kind = k;
    return n;
}

static int parse_expression(parser *p, ex_node **out);

static ex_node *parse_primary(parser *p);
static ex_node *parse_unary(parser *p);
static ex_node *parse_or(parser *p);
static ex_node *parse_and(parser *p);
static ex_node *parse_equality(parser *p);
static ex_node *parse_relational(parser *p);
static ex_node *parse_additive(parser *p);
static ex_node *parse_multiplicative(parser *p);
static ex_node *parse_power(parser *p);

static int contains_input_call(const ex_node *n) {
    if (!n) return 0;
    if (n->kind == EX_CALL && strcmp(n->str, "input") == 0) return 1;
    if (n->kind == EX_BINARY) {
        if (contains_input_call(n->a)) return 1;
        return contains_input_call(n->b);
    }
    if (n->kind == EX_UNARY) return contains_input_call(n->a);
    return 0;
}

static ex_node *parse_or(parser *p) {
    ex_node *left;
    parse_log_tokens(p, "dbg_parse_logic_or");
    left = parse_and(p);
    if (!left) return NULL;
    while (p->idx < p->ntok && strcmp(p->tok[p->idx], "||") == 0) {
        ex_node *right;
        ex_node *bin;
        p->idx++;
        right = parse_and(p);
        if (!right) return NULL;
        if (contains_input_call(right)) {
            ns_throw_key(p->ctx, NS_EXC_SYNTAX, "logic_rhs_no_input", "op", "||", NULL);
            return NULL;
        }
        bin = new_node(p->ar, EX_BINARY);
        if (!bin) return NULL;
        bin->op = ar_strdup(p->ar, "||");
        bin->a = left;
        bin->b = right;
        left = bin;
    }
    return left;
}

static ex_node *parse_and(parser *p) {
    ex_node *left;
    parse_log_tokens(p, "dbg_parse_logic_and");
    left = parse_equality(p);
    if (!left) return NULL;
    while (p->idx < p->ntok && strcmp(p->tok[p->idx], "&&") == 0) {
        ex_node *right;
        ex_node *bin;
        p->idx++;
        right = parse_equality(p);
        if (!right) return NULL;
        if (contains_input_call(right)) {
            ns_throw_key(p->ctx, NS_EXC_SYNTAX, "logic_rhs_no_input", "op", "&&", NULL);
            return NULL;
        }
        bin = new_node(p->ar, EX_BINARY);
        if (!bin) return NULL;
        bin->op = ar_strdup(p->ar, "&&");
        bin->a = left;
        bin->b = right;
        left = bin;
    }
    return left;
}

static ex_node *parse_equality(parser *p) {
    ex_node *left;
    parse_log_tokens(p, "dbg_parse_equality");
    left = parse_relational(p);
    if (!left) return NULL;
    while (p->idx < p->ntok &&
           (strcmp(p->tok[p->idx], "==") == 0 || strcmp(p->tok[p->idx], "!=") == 0)) {
        const char *op = p->tok[p->idx];
        ex_node *right;
        ex_node *bin;
        p->idx++;
        right = parse_relational(p);
        if (!right) return NULL;
        bin = new_node(p->ar, EX_BINARY);
        if (!bin) return NULL;
        bin->op = ar_strdup(p->ar, op);
        bin->a = left;
        bin->b = right;
        left = bin;
    }
    return left;
}

static ex_node *parse_relational(parser *p) {
    ex_node *left;
    parse_log_tokens(p, "dbg_parse_relational");
    left = parse_additive(p);
    if (!left) return NULL;
    while (p->idx < p->ntok) {
        const char *t = p->tok[p->idx];
        if (strcmp(t, "<") != 0 && strcmp(t, ">") != 0 && strcmp(t, "<=") != 0 && strcmp(t, ">=") != 0)
            break;
        {
            ex_node *right;
            ex_node *bin;
            p->idx++;
            right = parse_additive(p);
            if (!right) return NULL;
            bin = new_node(p->ar, EX_BINARY);
            if (!bin) return NULL;
            bin->op = ar_strdup(p->ar, t);
            bin->a = left;
            bin->b = right;
            left = bin;
        }
    }
    return left;
}

static ex_node *parse_additive(parser *p) {
    ex_node *left;
    parse_log_tokens(p, "dbg_parse_additive");
    left = parse_multiplicative(p);
    if (!left) return NULL;
    while (p->idx < p->ntok &&
           (strcmp(p->tok[p->idx], "+") == 0 || strcmp(p->tok[p->idx], "-") == 0)) {
        const char *op = p->tok[p->idx];
        ex_node *right;
        ex_node *bin;
        p->idx++;
        right = parse_multiplicative(p);
        if (!right) return NULL;
        bin = new_node(p->ar, EX_BINARY);
        if (!bin) return NULL;
        bin->op = ar_strdup(p->ar, op);
        bin->a = left;
        bin->b = right;
        left = bin;
    }
    return left;
}

static ex_node *parse_multiplicative(parser *p) {
    ex_node *left;
    parse_log_tokens(p, "dbg_parse_multiplicative");
    left = parse_power(p);
    if (!left) return NULL;
    while (p->idx < p->ntok) {
        const char *t = p->tok[p->idx];
        ex_node *right;
        ex_node *bin;
        if (strcmp(t, "*") != 0 && strcmp(t, "/") != 0 && strcmp(t, "%") != 0 && strcmp(t, "**") != 0)
            break;
        p->idx++;
        right = parse_power(p);
        if (!right) return NULL;
        bin = new_node(p->ar, EX_BINARY);
        if (!bin) return NULL;
        bin->op = ar_strdup(p->ar, t);
        bin->a = left;
        bin->b = right;
        left = bin;
    }
    return left;
}

static ex_node *parse_power(parser *p) {
    ex_node *left;
    parse_log_tokens(p, "dbg_parse_power");
    left = parse_unary(p);
    if (!left) return NULL;
    while (p->idx < p->ntok && strcmp(p->tok[p->idx], "**") == 0) {
        ex_node *right;
        ex_node *bin;
        p->idx++;
        right = parse_power(p);
        if (!right) return NULL;
        bin = new_node(p->ar, EX_BINARY);
        if (!bin) return NULL;
        bin->op = ar_strdup(p->ar, "**");
        bin->a = left;
        bin->b = right;
        left = bin;
    }
    return left;
}

static ex_node *parse_unary(parser *p) {
    parse_log_tokens(p, "dbg_parse_unary");
    if (p->idx < p->ntok &&
        (strcmp(p->tok[p->idx], "-") == 0 || strcmp(p->tok[p->idx], "+") == 0 ||
         strcmp(p->tok[p->idx], "!") == 0)) {
        const char *op = p->tok[p->idx];
        ex_node *operand;
        ex_node *n;
        p->idx++;
        operand = parse_unary(p);
        if (!operand) return NULL;
        n = new_node(p->ar, EX_UNARY);
        if (!n) return NULL;
        n->op = ar_strdup(p->ar, op);
        n->a = operand;
        return n;
    }
    return parse_primary(p);
}

static ex_node *parse_function_call(parser *p, const char *name) {
    ex_node *n = new_node(p->ar, EX_CALL);
    ex_node **args;
    int cnt = 0;
    parse_log_val(p, "dbg_parse_func_call", "funcName", name);
    if (!n) return NULL;
    n->str = ar_strdup(p->ar, name);
    args = (ex_node **)ns_arena_alloc(p->ar, sizeof(ex_node *) * (p->ntok + 1));
    if (!args) return NULL;
    p->idx++; /* skip '(' */
    if (p->idx < p->ntok && strcmp(p->tok[p->idx], ")") == 0) {
        p->idx++;
    } else {
        for (;;) {
            ex_node *arg;
            parse_log_plain(p, "dbg_parse_args");
            if (parse_expression(p, &arg) != 0) return NULL;
            args[cnt++] = arg;
            if (p->idx < p->ntok && strcmp(p->tok[p->idx], ",") == 0) {
                p->idx++;
                continue;
            }
            break;
        }
        if (p->idx >= p->ntok || strcmp(p->tok[p->idx], ")") != 0) {
            char posbuf[32];
            snprintf(posbuf, sizeof posbuf, "%lu", (unsigned long)p->idx);
            ns_throw_key(p->ctx, NS_EXC_SYNTAX, "func_call_missing_right_paren", "name", name,
                         "pos", posbuf, NULL);
            return NULL;
        }
        p->idx++;
    }
    n->args = args;
    n->nargs = cnt;
    return n;
}

static ex_node *parse_array_access(parser *p, const char *name, int is_global) {
    ex_node *index;
    ex_node *n;
    p->idx++; /* skip '[' */
    if (parse_expression(p, &index) != 0) return NULL;
    if (p->idx >= p->ntok || strcmp(p->tok[p->idx], "]") != 0) {
        char posbuf[32];
        snprintf(posbuf, sizeof posbuf, "%lu", (unsigned long)p->idx);
        ns_throw_key(p->ctx, NS_EXC_SYNTAX, "array_missing_right_bracket", "name", name,
                     "pos", posbuf, NULL);
        return NULL;
    }
    p->idx++;
    n = new_node(p->ar, EX_ARRAY_ACCESS);
    if (!n) return NULL;
    n->str = ar_strdup(p->ar, name);
    n->is_global = is_global;
    n->a = index;
    n->pos = (int)p->idx;
    return n;
}

static ex_node *parse_primary(parser *p) {
    const char *token;
    if (p->idx >= p->ntok) {
        throw_pos_key(p->ctx, "expr_unexpected_end", "pos", p->idx);
        return NULL;
    }
    token = p->tok[p->idx];
    parse_log_tokens(p, "dbg_parse_primary");

    if (is_plain_number(token)) {
        ex_node *n = new_node(p->ar, EX_NUMBER);
        if (!n) return NULL;
        p->idx++;
        n->num = strtod(token, NULL);
        return n;
    }
    {
        int radix = 0;
        if (is_radix_number(token, &radix)) {
            ex_node *n = new_node(p->ar, EX_NUMBER);
            if (!n) return NULL;
            p->idx++;
            n->num = (double)strtoul(token + 2, NULL, radix);
            return n;
        }
    }
    {
        size_t tl = strlen(token);
        if (tl >= 1 && token[0] == '"' && token[tl - 1] == '"') {
            ex_node *n = new_node(p->ar, EX_STRING);
            if (!n) return NULL;
            p->idx++;
            n->str = ns_arena_strndup(p->ar, token + 1, tl >= 2 ? tl - 2 : 0);
            return n;
        }
    }
    if (strcmp(token, "true") == 0 || strcmp(token, "false") == 0) {
        ex_node *n = new_node(p->ar, EX_BOOL);
        if (!n) return NULL;
        p->idx++;
        n->boolean = (strcmp(token, "true") == 0);
        return n;
    }
    if (strcmp(token, "null") == 0) {
        ns_throw_key(p->ctx, NS_EXC_TYPE, "expr_null_not_allowed", NULL);
        return NULL;
    }
    if (strcmp(token, "undefined") == 0) {
        ns_throw_key(p->ctx, NS_EXC_TYPE, "expr_undefined_not_allowed", NULL);
        return NULL;
    }
    if (is_ident_token(token)) {
        int is_global = 0;
        parse_log_val(p, "dbg_check_token", "token", token);
        p->idx++;
        if (p->idx < p->ntok && strcmp(p->tok[p->idx], "(") == 0) {
            parse_log_val(p, "dbg_detect_func_call", "token", token);
            return parse_function_call(p, token);
        }
        if (strncmp(token, "global.", 7) == 0) {
            is_global = 1;
            parse_log_plain(p, "dbg_detect_global_prefix");
        }
        if (p->idx < p->ntok && strcmp(p->tok[p->idx], "[") == 0) {
            parse_log_val(p, "dbg_detect_array_access", "token", token);
            return parse_array_access(p, token, is_global);
        }
        {
            ex_node *n = new_node(p->ar, EX_VAR);
            if (!n) return NULL;
            n->str = ar_strdup(p->ar, token);
            n->is_global = is_global;
            return n;
        }
    }
    if (strcmp(token, "(") == 0) {
        ex_node *expr;
        p->idx++;
        if (parse_expression(p, &expr) != 0) return NULL;
        if (p->idx >= p->ntok || strcmp(p->tok[p->idx], ")") != 0) {
            throw_pos_key(p->ctx, "missing_right_paren", "pos", p->idx);
            return NULL;
        }
        p->idx++;
        return expr;
    }
    {
        char posbuf[32];
        snprintf(posbuf, sizeof posbuf, "%lu", (unsigned long)p->idx);
        ns_throw_key(p->ctx, NS_EXC_SYNTAX, "unexpected_token_primary", "token", token,
                     "pos", posbuf, NULL);
        return NULL;
    }
}

static int parse_expression(parser *p, ex_node **out) {
    parse_log_tokens(p, "dbg_parse_expr");
    /* 数组元素赋值探测 */
    if (p->idx + 2 < p->ntok && is_ident_token(p->tok[p->idx]) &&
        strcmp(p->tok[p->idx + 1], "[") == 0) {
        size_t saved = p->idx;
        const char *arr_name = p->tok[p->idx];
        ex_node *index;
        p->idx += 2;
        if (parse_expression(p, &index) != 0) return 1;
        if (p->idx < p->ntok && strcmp(p->tok[p->idx], "]") == 0) {
            p->idx++;
            if (p->idx < p->ntok && strcmp(p->tok[p->idx], "=") == 0) {
                ex_node *val;
                ex_node *n;
                p->idx++;
                if (parse_expression(p, &val) != 0) return 1;
                n = new_node(p->ar, EX_ARRAY_ASSIGN);
                if (!n) return 1;
                n->str = ar_strdup(p->ar, arr_name);
                n->a = index;
                n->b = val;
                *out = n;
                return 0;
            }
        }
        p->idx = saved;
        parse_log_tokens(p, "dbg_parse_not_array_assign");
    }
    /* 简单变量赋值探测 */
    if (p->idx + 1 < p->ntok && is_ident_token(p->tok[p->idx]) &&
        strcmp(p->tok[p->idx + 1], "=") == 0) {
        const char *target = p->tok[p->idx];
        ex_node *val;
        ex_node *n;
        p->idx += 2;
        if (parse_expression(p, &val) != 0) return 1;
        n = new_node(p->ar, EX_ASSIGN);
        if (!n) return 1;
        n->str = ar_strdup(p->ar, target);
        n->a = val;
        *out = n;
        return 0;
    }
    {
        ex_node *left = parse_or(p);
        if (!left) return 1;
        if (p->idx < p->ntok && strcmp(p->tok[p->idx], "=") == 0) {
            ex_node *dummy;
            p->idx++;
            if (parse_expression(p, &dummy) != 0) return 1;
            {
                char posbuf[32];
                snprintf(posbuf, sizeof posbuf, "%lu", (unsigned long)p->idx);
                ns_throw_key(p->ctx, NS_EXC_SYNTAX, "assignment_op_in_call_context", "pos", posbuf,
                             NULL);
            }
            return 1;
        }
        *out = left;
        return 0;
    }
}

/* ---- 求值 ---- */
static int eval_node(ns_ctx *ctx, ex_node *n, ns_value *out);
static void json_value_text(ns_ctx *ctx, const ns_value *v, char *buf, size_t cap);

static int throw_type_key(ns_ctx *ctx, const char *key, const char *k1, const char *v1,
                          const char *k2, const char *v2) {
    return ns_throw_key(ctx, NS_EXC_TYPE, key, k1, v1, k2, v2, NULL);
}

enum expr_op_kind {
    EX_OP_UNKNOWN = 0,
    EX_OP_ADD, EX_OP_SUB, EX_OP_MUL, EX_OP_DIV, EX_OP_MOD, EX_OP_POW,
    EX_OP_EQ, EX_OP_NE, EX_OP_LT, EX_OP_GT, EX_OP_LE, EX_OP_GE,
    EX_OP_AND, EX_OP_OR
};

static int expr_op_kind(const char *op) {
    if (!op) return EX_OP_UNKNOWN;
    switch (op[0]) {
    case '+':
        return op[1] == '\0' ? EX_OP_ADD
                             : (op[1] == '+' && op[2] == '\0' ? EX_OP_POW : EX_OP_UNKNOWN);
    case '-': return op[1] == '\0' ? EX_OP_SUB : EX_OP_UNKNOWN;
    case '*':
        return op[1] == '\0' ? EX_OP_MUL
                             : (op[1] == '*' && op[2] == '\0' ? EX_OP_POW : EX_OP_UNKNOWN);
    case '/': return op[1] == '\0' ? EX_OP_DIV : EX_OP_UNKNOWN;
    case '%': return op[1] == '\0' ? EX_OP_MOD : EX_OP_UNKNOWN;
    case '=': return op[1] == '=' && op[2] == '\0' ? EX_OP_EQ : EX_OP_UNKNOWN;
    case '!': return op[1] == '=' && op[2] == '\0' ? EX_OP_NE : EX_OP_UNKNOWN;
    case '<':
        return op[1] == '\0' ? EX_OP_LT
                             : (op[1] == '=' && op[2] == '\0' ? EX_OP_LE : EX_OP_UNKNOWN);
    case '>':
        return op[1] == '\0' ? EX_OP_GT
                             : (op[1] == '=' && op[2] == '\0' ? EX_OP_GE : EX_OP_UNKNOWN);
    case '&': return op[1] == '&' && op[2] == '\0' ? EX_OP_AND : EX_OP_UNKNOWN;
    case '|': return op[1] == '|' && op[2] == '\0' ? EX_OP_OR : EX_OP_UNKNOWN;
    default: return EX_OP_UNKNOWN;
    }
}

static int str_global_prefix(const char *s) {
    return s && s[0] == 'g' && s[1] == 'l' && s[2] == 'o' && s[3] == 'b' && s[4] == 'a' &&
           s[5] == 'l' && s[6] == '.';
}

static int eval_binary(ns_ctx *ctx, ex_node *n, ns_value *out) {
    const char *op = n->op;
    int opk = expr_op_kind(op);
    ns_value left, right;
    if (opk == EX_OP_AND || opk == EX_OP_OR) {
        int lb;
        if (eval_node(ctx, n->a, &left) != 0) return 1;
        if (left.kind != NS_VAL_BOOL) {
            ns_release(&left);
            return throw_type_key(ctx, "logic_op_left_operand_not_bool", "op", op, NULL, NULL);
        }
        lb = left.as.b;
        ns_release(&left);
        if (opk == EX_OP_AND && !lb) {
            *out = ns_value_bool(0);
            return 0;
        }
        if (opk == EX_OP_OR && lb) {
            *out = ns_value_bool(1);
            return 0;
        }
        if (eval_node(ctx, n->b, &right) != 0) return 1;
        if (right.kind != NS_VAL_BOOL) {
            ns_release(&right);
            return throw_type_key(ctx, "logic_op_right_operand_not_bool", "op", op, NULL, NULL);
        }
        *out = right;
        return 0;
    }
    if (eval_node(ctx, n->a, &left) != 0) return 1;
    if (eval_node(ctx, n->b, &right) != 0) {
        ns_release(&left);
        return 1;
    }
    if (ns_value_is_number(&left) && ns_value_is_number(&right)) {
        double l = ns_value_number(&left);
        double r = ns_value_number(&right);
        ns_release(&left);
        ns_release(&right);
        switch (opk) {
        case EX_OP_ADD: *out = ns_value_float(l + r); out->kind = NS_VAL_NUMBER; return 0;
        case EX_OP_SUB: *out = ns_value_float(l - r); out->kind = NS_VAL_NUMBER; return 0;
        case EX_OP_MUL: *out = ns_value_float(l * r); out->kind = NS_VAL_NUMBER; return 0;
        case EX_OP_DIV:
            if (r == 0) return ns_throw_key(ctx, NS_EXC_RANGE, "division_by_zero", NULL);
            *out = ns_value_float(l / r);
            out->kind = NS_VAL_NUMBER;
            return 0;
        case EX_OP_MOD: *out = ns_value_float(fmod(l, r)); out->kind = NS_VAL_NUMBER; return 0;
        case EX_OP_POW: *out = ns_value_float(pow(l, r)); out->kind = NS_VAL_NUMBER; return 0;
        case EX_OP_EQ: *out = ns_value_bool(l == r); return 0;
        case EX_OP_NE: *out = ns_value_bool(l != r); return 0;
        case EX_OP_LT: *out = ns_value_bool(l < r); return 0;
        case EX_OP_GT: *out = ns_value_bool(l > r); return 0;
        case EX_OP_LE: *out = ns_value_bool(l <= r); return 0;
        case EX_OP_GE: *out = ns_value_bool(l >= r); return 0;
        default: break;
        }
    }
    /* evaluateOperation 通用路径（非双数字） */
    if (ctx->debug_level >= 1) {
        char ljb[256], rjb[256], msg[2048];
        json_value_text(ctx, &left, ljb, sizeof ljb);
        json_value_text(ctx, &right, rjb, sizeof rjb);
        ns_i18n_format(ctx->cfg.lang, "dbg_calc_operation", msg, sizeof msg, "operator", op, "left",
                       ljb, "leftType", ns_typeof_name(&left), "right", rjb, "rightType",
                       ns_typeof_name(&right), NULL);
        ns_debug_log(ctx, 1, msg);
    }
    if (opk == EX_OP_SUB || opk == EX_OP_MUL || opk == EX_OP_DIV || opk == EX_OP_MOD ||
        opk == EX_OP_POW || opk == EX_OP_LT || opk == EX_OP_GT || opk == EX_OP_LE ||
        opk == EX_OP_GE) {
        if (!ns_value_is_number(&left)) {
            ns_release(&left);
            ns_release(&right);
            return throw_type_key(ctx, "op_left_operand_not_number", "op", op, NULL, NULL);
        }
        if (!ns_value_is_number(&right)) {
            ns_release(&left);
            ns_release(&right);
            return throw_type_key(ctx, "op_right_operand_not_number", "op", op, NULL, NULL);
        }
        /* 双数字已在上方快捷路径处理，不会到达 */
    } else if (opk == EX_OP_EQ || opk == EX_OP_NE) {
        const char *lt = ns_typeof_name(&left);
        const char *rt = ns_typeof_name(&right);
        int eq = 0;
        if (strcmp(lt, rt) != 0) {
            char ltbuf[16], rtbuf[16];
            snprintf(ltbuf, sizeof ltbuf, "%s", lt);
            snprintf(rtbuf, sizeof rtbuf, "%s", rt);
            ns_release(&left);
            ns_release(&right);
            return ns_throw_key(ctx, NS_EXC_TYPE, "op_cmp_type_mismatch", "op", op, "left", ltbuf,
                                "right", rtbuf, NULL);
        }
        if (left.kind == NS_VAL_STRING && right.kind == NS_VAL_STRING) {
            eq = (strcmp(ns_string_data(left.as.s), ns_string_data(right.as.s)) == 0);
        } else if (left.kind == NS_VAL_BOOL && right.kind == NS_VAL_BOOL) {
            eq = (left.as.b == right.as.b);
        } else if (left.kind == NS_VAL_UNDEFINED && right.kind == NS_VAL_UNDEFINED) {
            eq = 1;
        }
        ns_release(&left);
        ns_release(&right);
        *out = ns_value_bool(opk == EX_OP_EQ ? eq : !eq);
        return 0;
    } else if (opk == EX_OP_ADD) {
        if (left.kind == NS_VAL_STRING && right.kind == NS_VAL_STRING) {
            size_t l1 = ns_string_len(left.as.s);
            size_t l2 = ns_string_len(right.as.s);
            char *tmp = (char *)ns_alloc_mem(ns_ctx_allocator(ctx), l1 + l2 + 1);
            ns_value res;
            if (!tmp) {
                ns_release(&left);
                ns_release(&right);
                return ns_throw_key(ctx, NS_EXC_UNKNOWN, "expr_eval_error", "expr", "", "inner",
                                    "out of memory", NULL);
            }
            memcpy(tmp, ns_string_data(left.as.s), l1);
            memcpy(tmp + l1, ns_string_data(right.as.s), l2);
            tmp[l1 + l2] = '\0';
            res = ns_value_string_n(ctx, tmp, l1 + l2);
            ns_free_mem(ns_ctx_allocator(ctx), tmp);
            ns_release(&left);
            ns_release(&right);
            *out = res;
            return 0;
        }
        {
            const char *lt = ns_typeof_name(&left);
            const char *rt = ns_typeof_name(&right);
            char ltbuf[16], rtbuf[16];
            snprintf(ltbuf, sizeof ltbuf, "%s", lt);
            snprintf(rtbuf, sizeof rtbuf, "%s", rt);
            ns_release(&left);
            ns_release(&right);
            return throw_type_key(ctx, "op_add_operand_mismatch", "left", ltbuf, "right", rtbuf);
        }
    }
    ns_release(&left);
    ns_release(&right);
    {
        char posbuf[32];
        snprintf(posbuf, sizeof posbuf, "%d", n->pos);
        return ns_throw_key(ctx, NS_EXC_SYNTAX, "unknown_operator", "op", op, "pos", posbuf, NULL);
    }
}

static void json_value_text(ns_ctx *ctx, const ns_value *v, char *buf, size_t cap) {
    size_t len = 0;
    if (cap == 0) return;
    if (!v || v->kind == NS_VAL_UNDEFINED) {
        snprintf(buf, cap, "undefined");
        return;
    }
    if (v->kind == NS_VAL_STRING) {
        const char *s = ns_string_data(v->as.s);
        buf[len++] = '"';
        for (; s && *s && len + 4 < cap; s++) {
            if (*s == '"' || *s == '\\') buf[len++] = '\\';
            if (*s == '\n') {
                buf[len++] = '\\';
                buf[len++] = 'n';
            } else {
                buf[len++] = *s;
            }
        }
        buf[len++] = '"';
        buf[len] = '\0';
        return;
    }
    ns_value_to_text(ctx, v, buf, cap);
}

static void var_debug_value_text(ns_ctx *ctx, const ns_var *v, char *buf, size_t cap) {
    if (!buf || cap == 0) return;
    if (v->type == NS_DT_ARRAY) {
        snprintf(buf, cap, "请使用arrayElements属性访问数组元素");
        return;
    }
    ns_debug_value_text(ctx, &v->value, buf, cap, 0);
}

static void expr_var_debug(ns_ctx *ctx, int level, const char *key, const ns_var *v,
                           const char *name, const char *scope, int line, int is_return) {
    char lbuf[32];
    if (ctx->debug_level < level) return;
    snprintf(lbuf, sizeof lbuf, "%d", line + 1);
    if (is_return) {
        char vbuf[256], msg[2048];
        var_debug_value_text(ctx, v, vbuf, sizeof vbuf);
        ns_i18n_format(ctx->cfg.lang, "dbg_return_var_value", msg, sizeof msg, "scope", scope,
                       "name", name, "value", vbuf, "line", lbuf, NULL);
        ns_debug_log(ctx, level, msg);
    } else {
        char vbuf[256], sbuf[32], ebuf[16], msg[2048];
        var_debug_value_text(ctx, v, vbuf, sizeof vbuf);
        snprintf(sbuf, sizeof sbuf, "%d", v->start_line + 1);
        if (v->end_line == -1) snprintf(ebuf, sizeof ebuf, "%s", "末行");
        else snprintf(ebuf, sizeof ebuf, "%d", v->end_line + 1);
        ns_i18n_format(ctx->cfg.lang, key, msg, sizeof msg, "name", name, "value", vbuf, "type",
                       ns_dtype_name(v->type), "scopeStart", sbuf, "scopeEnd", ebuf, "line", lbuf,
                       NULL);
        ns_debug_log(ctx, level, msg);
    }
}

static void expr_return_array_debug(ns_ctx *ctx, const char *scope, const char *name) {
    char lbuf[32], msg[2048];
    if (ctx->debug_level < 2) return;
    snprintf(lbuf, sizeof lbuf, "%d", ctx->pc + 1);
    ns_i18n_format(ctx->cfg.lang, "dbg_return_array", msg, sizeof msg, "scope", scope, "name",
                   name, "line", lbuf, NULL);
    ns_debug_log(ctx, 2, msg);
}

/* ---- M3 内置函数辅助 ---- */

static const char *js_typeof_value(const ns_value *v) {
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

/* JS String(value) 文本（数组对象 → "[object Object]"，供 debug 模板插值对齐） */
static void js_string_value(ns_ctx *ctx, const ns_value *v, char *buf, size_t cap) {
    if (!v || v->kind == NS_VAL_ARRAY) {
        snprintf(buf, cap, "[object Object]");
        return;
    }
    if (v->kind == NS_VAL_UNDEFINED) {
        snprintf(buf, cap, "undefined");
        return;
    }
    ns_value_to_text(ctx, v, buf, cap);
}

static int is_js_number_value(const ns_value *v) {
    return v->kind == NS_VAL_NUMBER || v->kind == NS_VAL_INT || v->kind == NS_VAL_FLOAT;
}

static ns_value mk_num(double d) {
    ns_value v = ns_value_float(d);
    v.kind = NS_VAL_NUMBER;
    return v;
}

static const char *val_s(const ns_value *v) {
    if (v && v->kind == NS_VAL_STRING && v->as.s) return ns_string_data(v->as.s);
    return "";
}

static size_t val_slen(const ns_value *v) {
    if (v && v->kind == NS_VAL_STRING && v->as.s) return ns_string_len(v->as.s);
    return 0;
}

static void fmt_num_ph(double d, char *buf, size_t cap) {
    if (isnan(d)) snprintf(buf, cap, "NaN");
    else if (isinf(d)) snprintf(buf, cap, d < 0 ? "-Infinity" : "Infinity");
    else if (d == floor(d) && fabs(d) < 1e15) snprintf(buf, cap, "%.0f", d);
    else snprintf(buf, cap, "%.15g", d);
}

/* UTF-8 → UTF-16 码元 */
static uint16_t *utf8_to_utf16(const char *s, size_t nbytes, size_t *out_len) {
    size_t i = 0, n = 0;
    uint16_t *u = (uint16_t *)malloc((nbytes + 1) * sizeof(uint16_t));
    if (!u) { *out_len = 0; return NULL; }
    while (i < nbytes) {
        unsigned char c = (unsigned char)s[i];
        uint32_t cp;
        size_t adv;
        if (c < 0x80) { cp = c; adv = 1; }
        else if ((c & 0xE0) == 0xC0 && i + 1 < nbytes) {
            cp = ((uint32_t)(c & 0x1F) << 6) | ((unsigned char)s[i + 1] & 0x3F);
            adv = 2;
        } else if ((c & 0xF0) == 0xE0 && i + 2 < nbytes) {
            cp = ((uint32_t)(c & 0x0F) << 12) | ((uint32_t)((unsigned char)s[i + 1] & 0x3F) << 6) |
                 ((unsigned char)s[i + 2] & 0x3F);
            adv = 3;
        } else if ((c & 0xF8) == 0xF0 && i + 3 < nbytes) {
            cp = ((uint32_t)(c & 0x07) << 18) | ((uint32_t)((unsigned char)s[i + 1] & 0x3F) << 12) |
                 ((uint32_t)((unsigned char)s[i + 2] & 0x3F) << 6) |
                 ((unsigned char)s[i + 3] & 0x3F);
            adv = 4;
        } else { cp = 0xFFFD; adv = 1; }
        i += adv;
        if (cp <= 0xFFFF) {
            u[n++] = (uint16_t)cp;
        } else {
            cp -= 0x10000;
            u[n++] = (uint16_t)(0xD800 + (cp >> 10));
            u[n++] = (uint16_t)(0xDC00 + (cp & 0x3FF));
        }
    }
    *out_len = n;
    return u;
}

static ns_value utf16_to_ns_string(ns_ctx *ctx, const uint16_t *u, size_t n) {
    char *buf = (char *)malloc(n * 3 + 1);
    size_t i, o = 0;
    ns_value v;
    if (!buf) return ns_value_undefined();
    for (i = 0; i < n; i++) {
        uint32_t cp = u[i];
        if (cp >= 0xD800 && cp <= 0xDBFF && i + 1 < n && u[i + 1] >= 0xDC00 && u[i + 1] <= 0xDFFF) {
            cp = 0x10000 + ((cp - 0xD800) << 10) + (u[i + 1] - 0xDC00);
            i++;
        }
        if (cp < 0x80) buf[o++] = (char)cp;
        else if (cp < 0x800) {
            buf[o++] = (char)(0xC0 | (cp >> 6));
            buf[o++] = (char)(0x80 | (cp & 0x3F));
        } else if (cp < 0x10000) {
            buf[o++] = (char)(0xE0 | (cp >> 12));
            buf[o++] = (char)(0x80 | ((cp >> 6) & 0x3F));
            buf[o++] = (char)(0x80 | (cp & 0x3F));
        } else {
            buf[o++] = (char)(0xF0 | (cp >> 18));
            buf[o++] = (char)(0x80 | ((cp >> 12) & 0x3F));
            buf[o++] = (char)(0x80 | ((cp >> 6) & 0x3F));
            buf[o++] = (char)(0x80 | (cp & 0x3F));
        }
    }
    v = ns_value_string_n(ctx, buf, o);
    free(buf);
    return v;
}

static double js_parse_int_str(const char *s) {
    const char *p = s;
    int neg = 0, base = 10, any = 0;
    double acc = 0;
    while (*p && isspace((unsigned char)*p)) p++;
    if (*p == '+' || *p == '-') { neg = (*p == '-'); p++; }
    if (p[0] == '0' && (p[1] == 'x' || p[1] == 'X')) { base = 16; p += 2; }
    for (;;) {
        int d;
        unsigned char c = (unsigned char)*p;
        if (c >= '0' && c <= '9') d = c - '0';
        else if (base == 16 && c >= 'a' && c <= 'f') d = c - 'a' + 10;
        else if (base == 16 && c >= 'A' && c <= 'F') d = c - 'A' + 10;
        else break;
        if (d >= base) break;
        acc = acc * base + d;
        any = 1;
        p++;
    }
    if (!any) return NAN;
    return neg ? -acc : acc;
}

static double js_parse_float_str(const char *s) {
    const char *p = s;
    const char *start;
    char tmp[128];
    size_t n;
    while (*p && isspace((unsigned char)*p)) p++;
    start = p;
    if (*p == '+' || *p == '-') p++;
    if (p[0] == 'I' && strncmp(p, "Infinity", 8) == 0) {
        return start[0] == '-' ? -INFINITY : INFINITY;
    }
    {
        int digits = 0;
        while (*p >= '0' && *p <= '9') { p++; digits++; }
        if (*p == '.') {
            p++;
            while (*p >= '0' && *p <= '9') { p++; digits++; }
        }
        if (!digits) return NAN;
        if (*p == 'e' || *p == 'E') {
            const char *q = p + 1;
            if (*q == '+' || *q == '-') q++;
            if (*q >= '0' && *q <= '9') {
                p = q;
                while (*p >= '0' && *p <= '9') p++;
            }
        }
    }
    n = (size_t)(p - start);
    if (n >= sizeof tmp) n = sizeof tmp - 1;
    memcpy(tmp, start, n);
    tmp[n] = '\0';
    return strtod(tmp, NULL);
}

static int32_t js_to_int32(double d) {
    double r;
    if (!isfinite(d) || d == 0.0) return 0;
    r = fmod(trunc(d), 4294967296.0);
    if (r < 0) r += 4294967296.0;
    return (int32_t)(uint32_t)r;
}

static int check_number_arg(ns_ctx *ctx, const char *name, ns_value *argv, int idx) {
    char ibuf[32];
    if (is_js_number_value(&argv[idx])) return 0;
    snprintf(ibuf, sizeof ibuf, "%d", idx + 1);
    return ns_throw_key(ctx, NS_EXC_TYPE, "func_arg_type_mismatch", "name", name, "argIndex",
                        ibuf, "expected", "number", "actual", js_typeof_value(&argv[idx]), NULL);
}

static int check_string_arg(ns_ctx *ctx, const char *name, ns_value *argv, int idx) {
    char ibuf[32];
    if (argv[idx].kind == NS_VAL_STRING) return 0;
    snprintf(ibuf, sizeof ibuf, "%d", idx + 1);
    return ns_throw_key(ctx, NS_EXC_TYPE, "func_arg_type_mismatch", "name", name, "argIndex",
                        ibuf, "expected", "string", "actual", js_typeof_value(&argv[idx]), NULL);
}

static int check_argc(ns_ctx *ctx, const char *name, int actual, int expected) {
    const char *key = NULL;
    if (expected == 0) key = "func_no_arg_expected";
    else if (expected == 1) key = "func_needs_1_arg";
    else if (expected == 2) key = "func_needs_2_args";
    else if (expected == 3) key = "func_needs_3_args";
    if (actual == expected) return 0;
    if (key) return ns_throw_key(ctx, NS_EXC_TYPE, key, "func", name, NULL);
    return 0;
}

/* 返回 0 成功（out 已赋值），1 错误（ctx 已抛），2 未识别的内置名 */
static int call_builtin(ns_ctx *ctx, ex_node *n, ns_value *argv, ns_value *out) {
    const char *name = n->str;
    int argc = (int)n->nargs;
    if (strcmp(name, "len") == 0) {
        char msg[2048], abuf[256];
        if (argc != 1) {
            check_argc(ctx, name, argc, 1);
            return 1;
        }
        js_string_value(ctx, &argv[0], abuf, sizeof abuf);
        if (ctx->debug_level >= 2) {
            ns_i18n_format(ctx->cfg.lang, "dbg_len_arg", msg, sizeof msg, "arg", abuf, NULL);
            ns_debug_log(ctx, 2, msg);
        }
        if (argv[0].kind == NS_VAL_STRING) {
            size_t u16len = 0;
            uint16_t *tmp = utf8_to_utf16(val_s(&argv[0]), val_slen(&argv[0]), &u16len);
            free(tmp);
            if (ctx->debug_level >= 2) {
                ns_i18n_format(ctx->cfg.lang, "dbg_arg_string_type", msg, sizeof msg, NULL);
                ns_debug_log(ctx, 2, msg);
            }
            *out = mk_num((double)u16len);
            return 0;
        }
        if (argv[0].kind == NS_VAL_ARRAY) {
            if (ctx->debug_level >= 2) {
                ns_i18n_format(ctx->cfg.lang, "dbg_arg_array_type", msg, sizeof msg, "arg", abuf,
                               NULL);
                ns_debug_log(ctx, 2, msg);
            }
            *out = mk_num((double)ns_array_len(&argv[0]));
            return 0;
        }
        ns_throw_key(ctx, NS_EXC_TYPE, "len_only_str_or_array", NULL);
        return 1;
    }
    if (strcmp(name, "str") == 0) {
        char buf[256];
        if (argc != 1) {
            check_argc(ctx, name, argc, 1);
            return 1;
        }
        if (argv[0].kind == NS_VAL_BOOL) {
            ns_throw_key(ctx, NS_EXC_TYPE, "convert_bool_not_supported", "func", "str", NULL);
            return 1;
        }
        if (argv[0].kind == NS_VAL_STRING) {
            *out = ns_value_clone(&argv[0]);
            return 0;
        }
        ns_value_to_text(ctx, &argv[0], buf, sizeof buf);
        *out = ns_value_string_n(ctx, buf, strlen(buf));
        return 0;
    }
    if (strcmp(name, "int") == 0) {
        char buf[256];
        if (argc != 1) {
            check_argc(ctx, name, argc, 1);
            return 1;
        }
        if (argv[0].kind == NS_VAL_BOOL) {
            ns_throw_key(ctx, NS_EXC_TYPE, "convert_bool_not_supported", "func", "int", NULL);
            return 1;
        }
        ns_value_to_text(ctx, &argv[0], buf, sizeof buf);
        *out = mk_num(js_parse_int_str(buf));
        return 0;
    }
    if (strcmp(name, "float") == 0) {
        char buf[256];
        if (argc != 1) {
            check_argc(ctx, name, argc, 1);
            return 1;
        }
        if (argv[0].kind == NS_VAL_BOOL) {
            ns_throw_key(ctx, NS_EXC_TYPE, "convert_bool_not_supported", "func", "float", NULL);
            return 1;
        }
        ns_value_to_text(ctx, &argv[0], buf, sizeof buf);
        *out = mk_num(js_parse_float_str(buf));
        return 0;
    }
    if (strcmp(name, "copy") == 0) {
        ns_value src = ns_value_undefined();
        const char *srcname = "";
        ns_var *v = NULL;
        if (argc != 1) {
            check_argc(ctx, name, argc, 1);
            return 1;
        }
        if (argv[0].kind == NS_VAL_ARRAY) {
            src = ns_value_clone(&argv[0]);
            if (n->args[0]->kind == EX_VAR) {
                srcname = n->args[0]->str;
                if (n->args[0]->is_global && strncmp(srcname, "global.", 7) == 0) srcname += 7;
            }
        } else if (argv[0].kind == NS_VAL_STRING) {
            const char *vn = val_s(&argv[0]);
            if (strncmp(vn, "global.", 7) == 0)
                v = ns_get_var_info(ctx, vn + 7, ctx->pc, 1);
            else
                v = ns_get_var_info(ctx, vn, ctx->pc, 0);
            if (v && v->type == NS_DT_ARRAY) {
                src = ns_value_clone(&v->value);
                srcname = vn;
            }
        }
        if (src.kind != NS_VAL_ARRAY) {
            ns_release(&src);
            ns_throw_key(ctx, NS_EXC_TYPE, "copy_arg_must_be_array", NULL);
            return 1;
        }
        *out = ns_array_deep_copy(ctx, &src);
        ns_release(&src);
        if (ctx->debug_level >= 1) {
            char lbuf[32], msg[2048];
            snprintf(lbuf, sizeof lbuf, "%ld", (long)ns_array_len(out));
            ns_i18n_format(ctx->cfg.lang, "dbg_copy_array", msg, sizeof msg, "name", srcname,
                           "length", lbuf, NULL);
            ns_debug_log(ctx, 1, msg);
        }
        return 0;
    }
    if (strcmp(name, "input") == 0) {
        char *s;
        if (argc != 0) {
            check_argc(ctx, name, argc, 0);
            return 1;
        }
        if (!ctx->cfg.input) {
            ns_throw_key(ctx, NS_EXC_TYPE, "input_unavailable", NULL);
            return 1;
        }
        s = ctx->cfg.input(ctx->cfg.io_user, "");
        if (!s) *out = ns_value_string_n(ctx, "", 0);
        else *out = ns_value_string_n(ctx, s, strlen(s));
        return 0;
    }
    if (strncmp(name, "Math.", 5) == 0) {
        const char *fn = name + 5;
        double a, b;
        if (strcmp(fn, "random") == 0) {
            if (argc != 0) {
                check_argc(ctx, name, argc, 0);
                return 1;
            }
            *out = mk_num((double)rand() / ((double)RAND_MAX + 1.0));
            return 0;
        }
        if (strcmp(fn, "max") == 0 || strcmp(fn, "min") == 0) {
            int i;
            double acc = 0.0;
            int is_max = (strcmp(fn, "max") == 0);
            for (i = 0; i < argc; i++) {
                if (check_number_arg(ctx, name, argv, i)) return 1;
                a = ns_value_number(&argv[i]);
                if (i == 0) acc = a;
                else if (is_max ? (a > acc) : (a < acc)) acc = a;
            }
            if (argc == 0) acc = is_max ? -INFINITY : INFINITY;
            *out = mk_num(acc);
            return 0;
        }
        if (strcmp(fn, "pow") == 0) {
            if (argc != 2) {
                check_argc(ctx, name, argc, 2);
                return 1;
            }
            if (check_number_arg(ctx, name, argv, 0)) return 1;
            if (check_number_arg(ctx, name, argv, 1)) return 1;
            *out = mk_num(pow(ns_value_number(&argv[0]), ns_value_number(&argv[1])));
            return 0;
        }
        if (argc != 1) {
            check_argc(ctx, name, argc, 1);
            return 1;
        }
        if (check_number_arg(ctx, name, argv, 0)) return 1;
        a = ns_value_number(&argv[0]);
        b = 0.0;
        if (strcmp(fn, "sin") == 0) b = sin(a);
        else if (strcmp(fn, "cos") == 0) b = cos(a);
        else if (strcmp(fn, "tan") == 0) b = tan(a);
        else if (strcmp(fn, "sqrt") == 0) b = sqrt(a);
        else if (strcmp(fn, "abs") == 0) b = fabs(a);
        else if (strcmp(fn, "floor") == 0) b = floor(a);
        else if (strcmp(fn, "ceil") == 0) b = ceil(a);
        else if (strcmp(fn, "round") == 0) b = floor(a + 0.5);
        else return 2;
        *out = mk_num(b);
        return 0;
    }
    if (strncmp(name, "String.", 7) == 0) {
        const char *fn = name + 7;
        if (strcmp(fn, "take") == 0) {
            uint16_t *u;
            size_t ulen = 0;
            long long st, cnt;
            double ds, dc;
            if (argc != 3) {
                check_argc(ctx, name, argc, 3);
                return 1;
            }
            if (check_string_arg(ctx, name, argv, 0)) return 1;
            if (check_number_arg(ctx, name, argv, 1)) return 1;
            if (check_number_arg(ctx, name, argv, 2)) return 1;
            u = utf8_to_utf16(val_s(&argv[0]), val_slen(&argv[0]), &ulen);
            ds = ns_value_number(&argv[1]);
            dc = ns_value_number(&argv[2]);
            st = (long long)ds;
            cnt = (long long)dc;
            if (ds < 0 || ds != floor(ds) || ds >= (double)ulen || dc < 0 ||
                dc != floor(dc) || dc > (double)ulen - ds) {
                char sb[32], cb[32], lb[32];
                fmt_num_ph(ds, sb, sizeof sb);
                fmt_num_ph(dc, cb, sizeof cb);
                snprintf(lb, sizeof lb, "%lu", (unsigned long)ulen);
                free(u);
                ns_throw_key(ctx, NS_EXC_RANGE, "str_take_out_of_range", "func", name, "start", sb,
                             "count", cb, "length", lb, NULL);
                return 1;
            }
            if (cnt == 0) *out = ns_value_string_n(ctx, "", 0);
            else *out = utf16_to_ns_string(ctx, u + st, (size_t)cnt);
            free(u);
            return 0;
        }
        if (strcmp(fn, "findFirst") == 0) {
            uint16_t *hs, *hn;
            size_t hl = 0, nl = 0, i;
            long long from = 0, found = -1;
            if (argc != 2 && argc != 3) {
                ns_throw_key(ctx, NS_EXC_TYPE, "func_needs_2_or_3_args", "func", name, NULL);
                return 1;
            }
            if (check_string_arg(ctx, name, argv, 0)) return 1;
            if (check_string_arg(ctx, name, argv, 1)) return 1;
            if (argc == 3 && check_number_arg(ctx, name, argv, 2)) return 1;
            if (argc == 3) from = (long long)ns_value_number(&argv[2]);
            if (from < 0) from = 0;
            hs = utf8_to_utf16(val_s(&argv[0]), val_slen(&argv[0]), &hl);
            hn = utf8_to_utf16(val_s(&argv[1]), val_slen(&argv[1]), &nl);
            if (from <= (long long)hl) {
                for (i = (size_t)from; i + nl <= hl; i++) {
                    if (memcmp(hs + i, hn, nl * sizeof(uint16_t)) == 0) {
                        found = (long long)i;
                        break;
                    }
                }
            }
            free(hs);
            free(hn);
            if (found < 0) *out = ns_value_bool(0);
            else *out = mk_num((double)found);
            return 0;
        }
        if (strcmp(fn, "findLast") == 0) {
            uint16_t *hs, *hn;
            size_t hl = 0, nl = 0;
            long long found = -1;
            if (argc != 2) {
                check_argc(ctx, name, argc, 2);
                return 1;
            }
            if (check_string_arg(ctx, name, argv, 0)) return 1;
            if (check_string_arg(ctx, name, argv, 1)) return 1;
            hs = utf8_to_utf16(val_s(&argv[0]), val_slen(&argv[0]), &hl);
            hn = utf8_to_utf16(val_s(&argv[1]), val_slen(&argv[1]), &nl);
            if (nl <= hl) {
                size_t i = hl - nl + 1;
                while (i > 0) {
                    i--;
                    if (memcmp(hs + i, hn, nl * sizeof(uint16_t)) == 0) {
                        found = (long long)i;
                        break;
                    }
                }
            }
            free(hs);
            free(hn);
            if (found < 0) *out = ns_value_bool(0);
            else *out = mk_num((double)found);
            return 0;
        }
        if (strcmp(fn, "has") == 0) {
            if (argc != 2) {
                check_argc(ctx, name, argc, 2);
                return 1;
            }
            if (check_string_arg(ctx, name, argv, 0)) return 1;
            if (check_string_arg(ctx, name, argv, 1)) return 1;
            *out = ns_value_bool(strstr(val_s(&argv[0]), val_s(&argv[1])) != NULL);
            return 0;
        }
        if (strcmp(fn, "replace") == 0) {
            const char *s, *old, *neu;
            int all = 0;
            if (argc != 3 && argc != 4) {
                ns_throw_key(ctx, NS_EXC_TYPE, "func_needs_3_or_4_args", "func", name, NULL);
                return 1;
            }
            if (check_string_arg(ctx, name, argv, 0)) return 1;
            if (check_string_arg(ctx, name, argv, 1)) return 1;
            if (check_string_arg(ctx, name, argv, 2)) return 1;
            if (argc == 4) {
                if (argv[3].kind != NS_VAL_BOOL) {
                    ns_throw_key(ctx, NS_EXC_TYPE, "func_arg_type_error", "name", "String.replace",
                                 "argIndex", "4", NULL);
                    return 1;
                }
                all = argv[3].as.b;
            }
            s = val_s(&argv[0]);
            old = val_s(&argv[1]);
            neu = val_s(&argv[2]);
            {
                size_t sl = strlen(s), ol = strlen(old), nl = strlen(neu);
                char *res;
                size_t cap, o = 0;
                const char *p = s;
                const char *hit;
                if (ol == 0) {
                    size_t i;
                    cap = sl * (nl + 1) + 1;
                    res = (char *)malloc(cap);
                    if (!res) {
                        ns_throw_key(ctx, NS_EXC_UNKNOWN, "expr_eval_error", "expr", "", "inner",
                                     "out of memory", NULL);
                        return 1;
                    }
                    if (!all) {
                        memcpy(res, neu, nl);
                        o = nl;
                        memcpy(res + o, s, sl);
                        o += sl;
                    } else {
                        for (i = 0; i <= sl; i++) {
                            memcpy(res + o, neu, nl);
                            o += nl;
                            if (i < sl) res[o++] = s[i];
                        }
                    }
                } else {
                    cap = sl + nl * (sl / ol + 2) + 1;
                    res = (char *)malloc(cap);
                    if (!res) {
                        ns_throw_key(ctx, NS_EXC_UNKNOWN, "expr_eval_error", "expr", "", "inner",
                                     "out of memory", NULL);
                        return 1;
                    }
                    while ((hit = strstr(p, old)) != NULL) {
                        size_t pre = (size_t)(hit - p);
                        memcpy(res + o, p, pre);
                        o += pre;
                        memcpy(res + o, neu, nl);
                        o += nl;
                        p = hit + ol;
                        if (!all) break;
                    }
                    memcpy(res + o, p, strlen(p));
                    o += strlen(p);
                }
                *out = ns_value_string_n(ctx, res, o);
                free(res);
                return 0;
            }
        }
        if (strcmp(fn, "toUpper") == 0 || strcmp(fn, "toLower") == 0) {
            size_t n, i;
            char *res;
            if (argc != 1) {
                check_argc(ctx, name, argc, 1);
                return 1;
            }
            if (check_string_arg(ctx, name, argv, 0)) return 1;
            n = val_slen(&argv[0]);
            res = (char *)malloc(n + 1);
            if (!res) {
                ns_throw_key(ctx, NS_EXC_UNKNOWN, "expr_eval_error", "expr", "", "inner",
                             "out of memory", NULL);
                return 1;
            }
            for (i = 0; i < n; i++) {
                unsigned char c = (unsigned char)val_s(&argv[0])[i];
                res[i] = (char)(fn[2] == 'U' ? toupper(c) : tolower(c));
            }
            res[n] = '\0';
            *out = ns_value_string_n(ctx, res, n);
            free(res);
            return 0;
        }
        if (strcmp(fn, "trim") == 0) {
            const char *s, *e;
            if (argc != 1) {
                check_argc(ctx, name, argc, 1);
                return 1;
            }
            if (check_string_arg(ctx, name, argv, 0)) return 1;
            s = val_s(&argv[0]);
            e = s + val_slen(&argv[0]);
            while (s < e && isspace((unsigned char)*s)) s++;
            while (e > s && isspace((unsigned char)e[-1])) e--;
            *out = ns_value_string_n(ctx, s, (size_t)(e - s));
            return 0;
        }
        if (strcmp(fn, "char") == 0) {
            double cp;
            uint16_t u[2];
            size_t need = 0;
            if (argc != 1) {
                check_argc(ctx, name, argc, 1);
                return 1;
            }
            if (check_number_arg(ctx, name, argv, 0)) return 1;
            cp = ns_value_number(&argv[0]);
            if (!(cp >= 0 && cp <= 0x10FFFF && cp == floor(cp))) {
                char cb[32];
                fmt_num_ph(cp, cb, sizeof cb);
                ns_throw_key(ctx, NS_EXC_RANGE, "str_char_out_of_range", "func", name, "code", cb,
                             NULL);
                return 1;
            }
            if (cp <= 0xFFFF) {
                u[0] = (uint16_t)cp;
                need = 1;
            } else {
                uint32_t v = (uint32_t)cp - 0x10000;
                u[0] = (uint16_t)(0xD800 + (v >> 10));
                u[1] = (uint16_t)(0xDC00 + (v & 0x3FF));
                need = 2;
            }
            *out = utf16_to_ns_string(ctx, u, need);
            return 0;
        }
        return 2;
    }
    if (strncmp(name, "Bit.", 4) == 0) {
        const char *fn = name + 4;
        int32_t x, y, r;
        if (strcmp(fn, "not") == 0) {
            if (argc != 1) {
                check_argc(ctx, name, argc, 1);
                return 1;
            }
            if (check_number_arg(ctx, name, argv, 0)) return 1;
            x = js_to_int32(ns_value_number(&argv[0]));
            *out = mk_num((double)(~x));
            return 0;
        }
        if (argc != 2) {
            check_argc(ctx, name, argc, 2);
            return 1;
        }
        if (check_number_arg(ctx, name, argv, 0)) return 1;
        if (check_number_arg(ctx, name, argv, 1)) return 1;
        x = js_to_int32(ns_value_number(&argv[0]));
        y = js_to_int32(ns_value_number(&argv[1]));
        if (strcmp(fn, "and") == 0) r = x & y;
        else if (strcmp(fn, "or") == 0) r = x | y;
        else if (strcmp(fn, "xor") == 0) r = x ^ y;
        else if (strcmp(fn, "shl") == 0) r = (int32_t)((uint32_t)x << (y & 31));
        else if (strcmp(fn, "shr") == 0) r = (int32_t)(x >> (y & 31));
        else return 2;
        *out = mk_num((double)r);
        return 0;
    }
    return 2;
}

static int eval_node(ns_ctx *ctx, ex_node *n, ns_value *out) {
    *out = ns_value_undefined();
    switch (n->kind) {
    case EX_NUMBER:
        *out = ns_value_float(n->num);
        out->kind = NS_VAL_NUMBER;
        return 0;
    case EX_STRING:
        *out = ns_value_string(ctx, n->str ? n->str : "");
        return 0;
    case EX_BOOL:
        *out = ns_value_bool(n->boolean);
        return 0;
    case EX_VAR: {
        const char *name = n->str;
        char lbuf[32];
        if (ctx->debug_level >= 1) snprintf(lbuf, sizeof lbuf, "%d", ctx->pc + 1);
        if (n->is_global) {
            const char *gName = name;
            ns_var *v;
            char msg[2048];
            if (ctx->debug_level >= 2) {
                ns_i18n_format(ctx->cfg.lang, "dbg_lookup_var_info", msg, sizeof msg, "scope", "全局",
                               "name", name, "line", lbuf, NULL);
                ns_debug_log(ctx, 2, msg);
            }
            if (str_global_prefix(gName)) gName += 7;
            v = ns_find_global(ctx, gName);
            if (!v) {
                if (ctx->debug_level >= 1) {
                    ns_i18n_format(ctx->cfg.lang, "dbg_warn_var_undefined", msg, sizeof msg, "name",
                                   name, "line", lbuf, NULL);
                    ns_debug_log(ctx, 1, msg);
                }
                return ns_throw_key(ctx, NS_EXC_REFERENCE, "var_undefined_expr_global", "name",
                                    name, NULL);
            }
            expr_var_debug(ctx, 1, "dbg_get_var_info_global", v, gName, "全局", ctx->pc, 0);
            if (v->type == NS_DT_ARRAY) {
                expr_return_array_debug(ctx, "全局", gName);
                *out = ns_value_clone(&v->value);
                return 0;
            }
            if (v->value.kind == NS_VAL_UNDEFINED) {
                return ns_throw_key(ctx, NS_EXC_TYPE, "var_value_undefined", "name", name, NULL);
            }
            expr_var_debug(ctx, 2, NULL, v, name, "全局", ctx->pc, 1);
            *out = ns_value_clone(&v->value);
            return 0;
        } else {
            ns_var *v = ns_get_var_info(ctx, name, ctx->pc, 0);
            char msg[2048], vbuf[256], sbuf[32], ebuf[16];
            if (v && !v->is_global) {
                if (!ns_slot_access_fast(ctx)) {
                    ns_var *lv = ns_var_info_logged(ctx, name, ctx->pc);
                    if (lv) v = lv;
                }
                /* 局部槽位快路径：读值不输出查找/返回日志 */
                if (v->type == NS_DT_ARRAY) {
                    *out = ns_value_clone(&v->value);
                    return 0;
                }
                if (v->value.kind == NS_VAL_UNDEFINED) {
                    return ns_throw_key(ctx, NS_EXC_TYPE, "var_value_undefined", "name", name, NULL);
                }
                *out = ns_value_clone(&v->value);
                return 0;
            }
            if (ctx->debug_level >= 2) {
                ns_i18n_format(ctx->cfg.lang, "dbg_lookup_var_info", msg, sizeof msg, "scope", "",
                               "name", name, "line", lbuf, NULL);
                ns_debug_log(ctx, 2, msg);
            }
            if (!v) {
                if (ctx->debug_level >= 1) {
                    ns_i18n_format(ctx->cfg.lang, "dbg_warn_var_undefined", msg, sizeof msg, "name",
                                   name, "line", lbuf, NULL);
                    ns_debug_log(ctx, 1, msg);
                }
                return ns_throw_key(ctx, NS_EXC_REFERENCE, "var_undefined_expr_local", "name", name,
                                    NULL);
            }
            if (ctx->debug_level >= 1) {
                var_debug_value_text(ctx, v, vbuf, sizeof vbuf);
                snprintf(sbuf, sizeof sbuf, "%d", v->start_line + 1);
                if (v->end_line == -1) snprintf(ebuf, sizeof ebuf, "%s", "末行");
                else snprintf(ebuf, sizeof ebuf, "%d", v->end_line + 1);
                ns_i18n_format(ctx->cfg.lang, "dbg_get_var_info_global", msg, sizeof msg, "name",
                               name, "value", vbuf, "type", ns_dtype_name(v->type), "scopeStart",
                               sbuf, "scopeEnd", ebuf, "line", lbuf, NULL);
                ns_debug_log(ctx, 1, msg);
            }
            if (v->type == NS_DT_ARRAY) {
                expr_return_array_debug(ctx, "", name);
                *out = ns_value_clone(&v->value);
                return 0;
            }
            if (v->value.kind == NS_VAL_UNDEFINED) {
                return ns_throw_key(ctx, NS_EXC_TYPE, "var_value_undefined", "name", name, NULL);
            }
            expr_var_debug(ctx, 2, NULL, v, name, "", ctx->pc, 1);
            *out = ns_value_clone(&v->value);
            return 0;
        }
    }
    case EX_UNARY: {
        ns_value operand;
        if (eval_node(ctx, n->a, &operand) != 0) return 1;
        if (strcmp(n->op, "+") == 0 || strcmp(n->op, "-") == 0) {
            if (!ns_value_is_number(&operand)) {
                ns_release(&operand);
                return throw_type_key(ctx, "unary_operand_not_number", "op", n->op, NULL, NULL);
            }
            {
                double v = ns_value_number(&operand);
                ns_release(&operand);
                *out = ns_value_float(strcmp(n->op, "-") == 0 ? -v : v);
                out->kind = NS_VAL_NUMBER;
                return 0;
            }
        }
        if (strcmp(n->op, "!") == 0) {
            int b;
            if (operand.kind != NS_VAL_BOOL) {
                ns_release(&operand);
                return throw_type_key(ctx, "unary_operand_not_bool", "op", n->op, NULL, NULL);
            }
            b = operand.as.b;
            ns_release(&operand);
            *out = ns_value_bool(!b);
            return 0;
        }
        ns_release(&operand);
        {
            char posbuf[32];
            snprintf(posbuf, sizeof posbuf, "%d", n->pos);
            return ns_throw_key(ctx, NS_EXC_SYNTAX, "unknown_unary_operator", "op", n->op, "pos",
                                posbuf, NULL);
        }
    }
    case EX_BINARY:
        return eval_binary(ctx, n, out);
    case EX_ASSIGN: {
        /* 嵌套赋值（链式赋值）：TS 返回 assignment 描述对象，外层按类型不匹配报错。
         * M1 已知差异：此处只求值右值并返回（见 docs 记录），不写入内层目标。 */
        return eval_node(ctx, n->a, out);
    }
    case EX_ARRAY_ACCESS: {
        ns_value idx;
        double d;
        const char *lookup_name;
        ns_var *v;
        size_t len;
        const ns_value *e;
        if (eval_node(ctx, n->a, &idx) != 0) return 1;
        if (idx.kind != NS_VAL_NUMBER && idx.kind != NS_VAL_INT && idx.kind != NS_VAL_FLOAT) {
            char posbuf[32];
            ns_release(&idx);
            snprintf(posbuf, sizeof posbuf, "%d", n->pos);
            (void)ns_throw_key(ctx, NS_EXC_TYPE, "array_index_not_number", "pos", posbuf, NULL);
            return 1;
        }
        d = ns_value_number(&idx);
        ns_release(&idx);
        if (!(d >= 0) || d != floor(d) || isinf(d)) {
            char posbuf[32];
            snprintf(posbuf, sizeof posbuf, "%d", n->pos);
            return ns_throw_key(ctx, NS_EXC_RANGE, "array_index_not_nonneg_int", "pos", posbuf,
                                NULL);
        }
        lookup_name = n->str ? n->str : "";
        if (n->is_global && str_global_prefix(lookup_name)) lookup_name += 7;
        v = ns_get_array_var_logged(ctx, lookup_name, ctx->pc, n->is_global);
        if (!v || v->type != NS_DT_ARRAY) {
            char posbuf[32];
            snprintf(posbuf, sizeof posbuf, "%d", n->pos);
            return ns_throw_key(ctx, NS_EXC_TYPE, "array_var_not_array", "name", lookup_name,
                                "pos", posbuf, NULL);
        }
        len = ns_array_len(&v->value);
        if (d >= (double)len) {
            char posbuf[32], ibuf[32], mbuf[32];
            snprintf(posbuf, sizeof posbuf, "%d", n->pos);
            snprintf(ibuf, sizeof ibuf, "%.0f", d);
            snprintf(mbuf, sizeof mbuf, "%ld", len > 0 ? (long)(len - 1) : -1L);
            return ns_throw_key(ctx, NS_EXC_RANGE, "array_index_out_of_range_access", "index",
                                ibuf, "name", lookup_name, "max", mbuf, "pos", posbuf, NULL);
        }
        e = ns_array_elem(&v->value, (size_t)d);
        if (!e) {
            char posbuf[32], ibuf[32];
            snprintf(posbuf, sizeof posbuf, "%d", n->pos);
            snprintf(ibuf, sizeof ibuf, "%.0f", d);
            return ns_throw_key(ctx, NS_EXC_UNKNOWN, "array_element_access_error", "name",
                                lookup_name, "index", ibuf, "pos", posbuf, NULL);
        }
        *out = ns_value_clone(e);
        return 0;
    }
    case EX_ARRAY_ASSIGN: {
        ns_value idx, val;
        if (eval_node(ctx, n->a, &idx) != 0) return 1;
        if (idx.kind != NS_VAL_NUMBER && idx.kind != NS_VAL_INT && idx.kind != NS_VAL_FLOAT) {
            ns_release(&idx);
            {
                char posbuf[32];
                snprintf(posbuf, sizeof posbuf, "%d", n->pos);
                ns_throw_key(ctx, NS_EXC_TYPE, "array_index_not_number", "pos", posbuf, NULL);
            }
            return 1;
        }
        {
            double d = ns_value_number(&idx);
            ns_release(&idx);
            if (!(d >= 0) || d != floor(d) || isinf(d)) {
                char posbuf[32];
                snprintf(posbuf, sizeof posbuf, "%d", n->pos);
                return ns_throw_key(ctx, NS_EXC_RANGE, "array_index_not_nonneg_int", "pos", posbuf,
                                    NULL);
            }
        }
        if (eval_node(ctx, n->b, &val) != 0) return 1;
        ns_release(&val);
        return ns_throw_key(ctx, NS_EXC_REFERENCE, "array_undefined", "name", n->str, NULL);
    }
    case EX_CALL: {
        int i, rc;
        ns_value *argv = NULL;
        if (n->nargs > 0) {
            argv = (ns_value *)malloc(sizeof(ns_value) * n->nargs);
            if (!argv) {
                return ns_throw_key(ctx, NS_EXC_UNKNOWN, "expr_eval_error", "expr", "", "inner",
                                    "out of memory", NULL);
            }
            for (i = 0; i < (int)n->nargs; i++) argv[i] = ns_value_undefined();
            for (i = 0; i < (int)n->nargs; i++) {
                if (eval_node(ctx, n->args[i], &argv[i]) != 0) {
                    int k;
                    for (k = 0; k < i; k++) ns_release(&argv[k]);
                    free(argv);
                    return 1;
                }
            }
        }
        if (ctx->debug_level >= 2) {
            char abuf[1024], tmp[256], msg[2048];
            size_t used = 0;
            abuf[0] = '\0';
            for (i = 0; i < (int)n->nargs; i++) {
                js_string_value(ctx, &argv[i], tmp, sizeof tmp);
                used += (size_t)snprintf(abuf + used, used < sizeof abuf ? sizeof abuf - used : 0,
                                         "%s%s", i ? "," : "", tmp);
                if (used >= sizeof abuf) break;
            }
            ns_i18n_format(ctx->cfg.lang, "dbg_exec_func_call", msg, sizeof msg, "funcName", n->str,
                           "args", abuf, NULL);
            ns_debug_log(ctx, 2, msg);
        }
        rc = call_builtin(ctx, n, argv, out);
        if (rc == 2) rc = ns_host_call_value(ctx, n->str, argv, (size_t)n->nargs, out);
        for (i = 0; i < (int)n->nargs; i++) ns_release(&argv[i]);
        free(argv);
        if (rc == 0) return 0;
        if (rc == 1) return 1;
        {
            char posbuf[32];
            snprintf(posbuf, sizeof posbuf, "%d", n->pos);
            return ns_throw_key(ctx, NS_EXC_REFERENCE, "unknown_function", "name", n->str, "pos",
                                posbuf, NULL);
        }
    }
    }
    return 0;
}

/* 顶层求值：处理 assignment 结果包装；persistent=1 表示 root 属于持久 AST 缓存，可借用名字 */
static int eval_top(ns_ctx *ctx, ex_node *root, ns_expr_result *out, int persistent) {
    if (root->kind == EX_ARRAY_ASSIGN) {
        ns_value idx, val;
        double d;
        char posbuf[32];
        if (eval_node(ctx, root->a, &idx) != 0) return 1;
        if (idx.kind != NS_VAL_NUMBER && idx.kind != NS_VAL_INT && idx.kind != NS_VAL_FLOAT) {
            ns_release(&idx);
            snprintf(posbuf, sizeof posbuf, "%d", root->pos);
            (void)ns_throw_key(ctx, NS_EXC_TYPE, "array_index_not_number", "pos", posbuf, NULL);
            return 1;
        }
        d = ns_value_number(&idx);
        ns_release(&idx);
        if (!(d >= 0) || d != floor(d) || isinf(d)) {
            snprintf(posbuf, sizeof posbuf, "%d", root->pos);
            return ns_throw_key(ctx, NS_EXC_RANGE, "array_index_not_nonneg_int", "pos", posbuf,
                                NULL);
        }
        if (eval_node(ctx, root->b, &val) != 0) return 1;
        out->kind = NS_EXPR_ARRAY_ASSIGNMENT;
        out->value = val;
        if (persistent) {
            out->array_name = root->str;
            out->array_name_owned = 0;
        } else {
            out->array_name = (char *)ns_alloc_mem(ns_ctx_allocator(ctx), strlen(root->str) + 1);
            if (!out->array_name) {
                ns_release(&val);
                return ns_throw_key(ctx, NS_EXC_UNKNOWN, "expr_eval_error", "expr", "", "inner",
                                    "out of memory", NULL);
            }
            strcpy(out->array_name, root->str);
            out->array_name_owned = 1;
        }
        out->array_index = d;
        return 0;
    }
    if (root->kind == EX_ASSIGN) {
        ns_value val;
        if (eval_node(ctx, root->a, &val) != 0) return 1;
        out->kind = NS_EXPR_ASSIGNMENT;
        out->value = val;
        if (persistent) {
            out->target = root->str;
            out->target_owned = 0;
        } else {
            out->target = (char *)ns_alloc_mem(ns_ctx_allocator(ctx), strlen(root->str) + 1);
            if (!out->target) {
                ns_release(&val);
                return ns_throw_key(ctx, NS_EXC_UNKNOWN, "expr_eval_error", "expr", "", "inner",
                                    "out of memory", NULL);
            }
            strcpy(out->target, root->str);
            out->target_owned = 1;
        }
        if (root->a->kind == EX_VAR && val.kind == NS_VAL_ARRAY) {
            const char *nm = root->a->str;
            ns_var *rv;
            if (root->a->is_global && str_global_prefix(nm)) nm += 7;
            rv = ns_get_var_info(ctx, nm, ctx->pc, root->a->is_global ? 1 : 0);
            if (rv && rv->type == NS_DT_ARRAY) {
                out->rhs_is_array_var = 1;
                out->rhs_array_readonly = rv->is_readonly_array;
                out->rhs_array_name =
                    (char *)ns_alloc_mem(ns_ctx_allocator(ctx), strlen(rv->name) + 1);
                if (out->rhs_array_name) strcpy(out->rhs_array_name, rv->name);
            }
        }
        return 0;
    }
    out->kind = NS_EXPR_VALUE;
    return eval_node(ctx, root, &out->value);
}

#define NS_EXPR_CACHE_MAX 256

void ns_expr_cache_clear(ns_ctx *ctx) {
    size_t i;
    if (!ctx) return;
    for (i = 0; i < ctx->n_expr_cache; i++) {
        ns_expr_cache_entry *e = &ctx->expr_cache[i];
        if (e->expr) ns_free_mem(&ctx->alloc, e->expr);
        if (e->ar) ns_arena_free(e->ar);
    }
    if (ctx->expr_cache) ns_free_mem(&ctx->alloc, ctx->expr_cache);
    ctx->expr_cache = NULL;
    ctx->n_expr_cache = ctx->cap_expr_cache = 0;
}

static int expr_str_eq(const char *a, const char *b) {
    for (;;) {
        unsigned char ca = (unsigned char)*a;
        unsigned char cb = (unsigned char)*b;
        if (ca != cb) return 0;
        if (!ca) return 1;
        a++;
        b++;
    }
}

static ex_node *expr_cache_find(ns_ctx *ctx, int line, const char *expr) {
    size_t i;
    for (i = 0; i < ctx->n_expr_cache; i++) {
        if (ctx->expr_cache[i].line == line && expr_str_eq(ctx->expr_cache[i].expr, expr))
            return (ex_node *)ctx->expr_cache[i].root;
    }
    return NULL;
}

static int expr_cache_put(ns_ctx *ctx, int line, const char *expr, ns_arena *ar, ex_node *root) {
    size_t n = ctx->n_expr_cache;
    char *key;
    if (n >= NS_EXPR_CACHE_MAX) return 0;
    if (n == ctx->cap_expr_cache) {
        size_t ncap = ctx->cap_expr_cache ? ctx->cap_expr_cache * 2 : 16;
        ns_expr_cache_entry *ne =
            (ns_expr_cache_entry *)ns_alloc_mem(&ctx->alloc, sizeof(*ne) * ncap);
        if (!ne) return 0;
        if (ctx->expr_cache) {
            memcpy(ne, ctx->expr_cache, sizeof(*ne) * n);
            ns_free_mem(&ctx->alloc, ctx->expr_cache);
        }
        ctx->expr_cache = ne;
        ctx->cap_expr_cache = ncap;
    }
    key = (char *)ns_alloc_mem(&ctx->alloc, strlen(expr) + 1);
    if (!key) return 0;
    strcpy(key, expr);
    ctx->expr_cache[n].line = line;
    ctx->expr_cache[n].expr = key;
    ctx->expr_cache[n].ar = ar;
    ctx->expr_cache[n].root = root;
    ctx->n_expr_cache++;
    return 1;
}

int ns_expr_evaluate(ns_ctx *ctx, const char *expr, int line, ns_expr_result *out) {
    parser p;
    ns_arena *ar;
    int rc;
    int cached_by_put = 0;

    memset(out, 0, sizeof *out);
    out->value = ns_value_undefined();
    if (ctx->debug_level == 0) {
        ex_node *cached = expr_cache_find(ctx, line, expr);
        if (cached) return eval_top(ctx, cached, out, 1);
    }
    ar = ns_arena_new(&ctx->alloc);
    if (!ar) {
        ns_throw(ctx, NS_EXC_UNKNOWN, "out of memory");
        return 1;
    }
    memset(&p, 0, sizeof p);
    p.ctx = ctx;
    p.ar = ar;
    p.line = line;
    rc = tokenize(&p, expr);
    if (rc == 0 && p.ntok == 0) {
        ns_arena_free(ar);
        return 0;
    }
    if (rc == 0) {
        p.log_parse = (ctx->debug_level >= 2 && !ns_debug_expr_seen(ctx, line, expr));
    }
    if (rc == 0) {
        ex_node *root = NULL;
        if (parse_expression(&p, &root) != 0) {
            rc = 1;
        } else if (p.idx < p.ntok) {
            ns_throw_key(ctx, NS_EXC_SYNTAX, "unexpected_token_after_parse", "token",
                         p.tok[p.idx], NULL);
            rc = 1;
        } else {
            if (ctx->debug_level == 0 && expr_cache_put(ctx, line, expr, ar, root))
                cached_by_put = 1;
            if (!cached_by_put) ns_debug_expr_mark(ctx, line, expr);
            rc = eval_top(ctx, root, out, cached_by_put);
        }
    }
    if (!cached_by_put) ns_arena_free(ar);
    return rc;
}

void ns_expr_result_clear(ns_ctx *ctx, ns_expr_result *r) {
    ns_release(&r->value);
    if (r->target) {
        if (r->target_owned) ns_free_mem(&ctx->alloc, r->target);
        r->target = NULL;
    }
    if (r->array_name) {
        if (r->array_name_owned) ns_free_mem(&ctx->alloc, r->array_name);
        r->array_name = NULL;
    }
    if (r->rhs_array_name) {
        ns_free_mem(&ctx->alloc, r->rhs_array_name);
        r->rhs_array_name = NULL;
    }
    r->target_owned = 0;
    r->array_name_owned = 0;
    r->rhs_is_array_var = 0;
    r->rhs_array_readonly = 0;
}
