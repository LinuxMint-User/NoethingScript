/* 表达式词法/语法/求值（M1，对齐 TS ExpressionEvaluator 行解释器路径语义） */
#include "internal.h"

#include "i18n.h"

#include <ctype.h>
#include <math.h>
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

static int eval_binary(ns_ctx *ctx, ex_node *n, ns_value *out) {
    const char *op = n->op;
    ns_value left, right;
    if (strcmp(op, "&&") == 0 || strcmp(op, "||") == 0) {
        int lb;
        if (eval_node(ctx, n->a, &left) != 0) return 1;
        if (left.kind != NS_VAL_BOOL) {
            ns_release(&left);
            return throw_type_key(ctx, "logic_op_left_operand_not_bool", "op", op, NULL, NULL);
        }
        lb = left.as.b;
        ns_release(&left);
        if (strcmp(op, "&&") == 0 && !lb) {
            *out = ns_value_bool(0);
            return 0;
        }
        if (strcmp(op, "||") == 0 && lb) {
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
        if (strcmp(op, "+") == 0) { *out = ns_value_float(l + r); out->kind = NS_VAL_NUMBER; return 0; }
        if (strcmp(op, "-") == 0) { *out = ns_value_float(l - r); out->kind = NS_VAL_NUMBER; return 0; }
        if (strcmp(op, "*") == 0) { *out = ns_value_float(l * r); out->kind = NS_VAL_NUMBER; return 0; }
        if (strcmp(op, "/") == 0) {
            if (r == 0) return ns_throw_key(ctx, NS_EXC_RANGE, "division_by_zero", NULL);
            *out = ns_value_float(l / r);
            out->kind = NS_VAL_NUMBER;
            return 0;
        }
        if (strcmp(op, "%") == 0) { *out = ns_value_float(fmod(l, r)); out->kind = NS_VAL_NUMBER; return 0; }
        if (strcmp(op, "**") == 0) { *out = ns_value_float(pow(l, r)); out->kind = NS_VAL_NUMBER; return 0; }
        if (strcmp(op, "==") == 0) { *out = ns_value_bool(l == r); return 0; }
        if (strcmp(op, "!=") == 0) { *out = ns_value_bool(l != r); return 0; }
        if (strcmp(op, "<") == 0) { *out = ns_value_bool(l < r); return 0; }
        if (strcmp(op, ">") == 0) { *out = ns_value_bool(l > r); return 0; }
        if (strcmp(op, "<=") == 0) { *out = ns_value_bool(l <= r); return 0; }
        if (strcmp(op, ">=") == 0) { *out = ns_value_bool(l >= r); return 0; }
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
    if (strcmp(op, "-") == 0 || strcmp(op, "*") == 0 || strcmp(op, "/") == 0 ||
        strcmp(op, "%") == 0 || strcmp(op, "**") == 0 || strcmp(op, "<") == 0 ||
        strcmp(op, ">") == 0 || strcmp(op, "<=") == 0 || strcmp(op, ">=") == 0) {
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
    } else if (strcmp(op, "==") == 0 || strcmp(op, "!=") == 0) {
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
        *out = ns_value_bool(strcmp(op, "==") == 0 ? eq : !eq);
        return 0;
    } else if (strcmp(op, "+") == 0) {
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

static void expr_var_debug(ns_ctx *ctx, int level, const char *key, const ns_var *v,
                           const char *name, const char *scope, int line, int is_return) {
    char lbuf[32];
    snprintf(lbuf, sizeof lbuf, "%d", line + 1);
    if (is_return) {
        char vbuf[256], msg[2048];
        ns_debug_value_text(ctx, &v->value, vbuf, sizeof vbuf, 0);
        ns_i18n_format(ctx->cfg.lang, "dbg_return_var_value", msg, sizeof msg, "scope", scope,
                       "name", name, "value", vbuf, "line", lbuf, NULL);
        ns_debug_log(ctx, level, msg);
    } else {
        char vbuf[256], sbuf[32], ebuf[16], msg[2048];
        ns_debug_value_text(ctx, &v->value, vbuf, sizeof vbuf, 0);
        snprintf(sbuf, sizeof sbuf, "%d", v->start_line + 1);
        if (v->end_line == -1) snprintf(ebuf, sizeof ebuf, "%s", "末行");
        else snprintf(ebuf, sizeof ebuf, "%d", v->end_line + 1);
        ns_i18n_format(ctx->cfg.lang, key, msg, sizeof msg, "name", name, "value", vbuf, "type",
                       ns_dtype_name(v->type), "scopeStart", sbuf, "scopeEnd", ebuf, "line", lbuf,
                       NULL);
        ns_debug_log(ctx, level, msg);
    }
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
            if (strncmp(gName, "global.", 7) == 0) gName += 7;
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
                /* 局部槽位快路径：读值不输出查找/返回日志 */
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
            ns_debug_value_text(ctx, &v->value, vbuf, sizeof vbuf, 0);
            snprintf(sbuf, sizeof sbuf, "%d", v->start_line + 1);
            if (v->end_line == -1) snprintf(ebuf, sizeof ebuf, "%s", "末行");
            else snprintf(ebuf, sizeof ebuf, "%d", v->end_line + 1);
            ns_i18n_format(ctx->cfg.lang, "dbg_get_var_info_global", msg, sizeof msg, "name", name,
                           "value", vbuf, "type", ns_dtype_name(v->type), "scopeStart", sbuf,
                           "scopeEnd", ebuf, "line", lbuf, NULL);
            ns_debug_log(ctx, 1, msg);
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
        {
            char posbuf[32];
            snprintf(posbuf, sizeof posbuf, "%d", n->pos);
            return ns_throw_key(ctx, NS_EXC_TYPE, "array_var_not_array", "name", n->str, "pos",
                                posbuf, NULL);
        }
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
        int i;
        /* M2 前置最小内置：str(x)（函数/异常类用例依赖；其余内置函数在 M3 实现） */
        if (strcmp(n->str, "str") == 0) {
            ns_value a;
            if (n->nargs != 1)
                return ns_throw_key(ctx, NS_EXC_TYPE, "func_needs_1_arg", "func", "str", NULL);
            if (eval_node(ctx, n->args[0], &a) != 0) return 1;
            if (a.kind == NS_VAL_BOOL) {
                ns_release(&a);
                return ns_throw_key(ctx, NS_EXC_TYPE, "convert_bool_not_supported", "func", "str",
                                    NULL);
            }
            if (a.kind == NS_VAL_STRING) {
                *out = ns_value_clone(&a);
                ns_release(&a);
                return 0;
            }
            {
                char buf[128];
                ns_value_to_text(ctx, &a, buf, sizeof buf);
                *out = ns_value_string_n(ctx, buf, strlen(buf));
                ns_release(&a);
                return 0;
            }
        }
        for (i = 0; i < n->nargs; i++) {
            ns_value a;
            if (eval_node(ctx, n->args[i], &a) != 0) return 1;
            ns_release(&a);
        }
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

/* 顶层求值：处理 assignment 结果包装 */
static int eval_top(ns_ctx *ctx, ex_node *root, ns_expr_result *out) {
    if (root->kind == EX_ASSIGN) {
        ns_value val;
        if (eval_node(ctx, root->a, &val) != 0) return 1;
        out->kind = NS_EXPR_ASSIGNMENT;
        out->value = val;
        out->target = (char *)ns_alloc_mem(ns_ctx_allocator(ctx), strlen(root->str) + 1);
        if (!out->target) {
            ns_release(&val);
            return ns_throw_key(ctx, NS_EXC_UNKNOWN, "expr_eval_error", "expr", "", "inner",
                                "out of memory", NULL);
        }
        strcpy(out->target, root->str);
        return 0;
    }
    out->kind = NS_EXPR_VALUE;
    return eval_node(ctx, root, &out->value);
}

int ns_expr_evaluate(ns_ctx *ctx, const char *expr, int line, ns_expr_result *out) {
    parser p;
    ns_arena *ar;
    int rc;

    memset(out, 0, sizeof *out);
    out->value = ns_value_undefined();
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
            ns_debug_expr_mark(ctx, line, expr);
            rc = eval_top(ctx, root, out);
        }
    }
    ns_arena_free(ar);
    return rc;
}

void ns_expr_result_clear(ns_ctx *ctx, ns_expr_result *r) {
    ns_release(&r->value);
    if (r->target) {
        ns_free_mem(&ctx->alloc, r->target);
        r->target = NULL;
    }
    if (r->array_name) {
        ns_free_mem(&ctx->alloc, r->array_name);
        r->array_name = NULL;
    }
}
