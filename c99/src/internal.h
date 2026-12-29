/* 内部共享声明（不进公共头） */
#ifndef NS_INTERNAL_H
#define NS_INTERNAL_H

#include "noething.h"
#include "arena.h"
#include "parser.h"

#include <stddef.h>

/* interp.c：取 ctx 的分配器（value.c 创建引用计数对象用） */
const ns_allocator *ns_ctx_allocator(const ns_ctx *ctx);

/* ---- 异常类型（对齐 TS ExceptionType，编号即 ERROR_CODES） ---- */
typedef enum ns_exc_type {
    NS_EXC_NONE = 0,
    NS_EXC_SYNTAX = 1,     /* SyntaxError */
    NS_EXC_TYPE = 2,       /* TypeError */
    NS_EXC_REFERENCE = 3,  /* ReferenceError */
    NS_EXC_RANGE = 4,      /* RangeError */
    NS_EXC_ASSERTION = 5,  /* AssertionError */
    NS_EXC_UNKNOWN = 6,    /* UnknownError */
    NS_EXC_LOOP_INIT = 7,  /* LoopInitError */
    NS_EXC_LOOP_UPDATE = 8 /* LoopUpdateError */
} ns_exc_type;

/* ---- 变量声明类型标签（对齐 TS DataType，字符串值与 TS 枚举一致） ---- */
typedef enum ns_dtype {
    NS_DT_UNDEFINED = 0,
    NS_DT_NUMBER,
    NS_DT_INT,
    NS_DT_FLOAT,
    NS_DT_STRING,
    NS_DT_BOOL,
    NS_DT_ARRAY
} ns_dtype;

const char *ns_dtype_name(ns_dtype t);

/* ---- 变量表条目 ---- */
typedef struct ns_var {
    char *name;       /* ctx alloc 拥有 */
    ns_value value;   /* string/array 持有引用 */
    ns_dtype type;
    int is_global;
    int is_const;
    int start_line;   /* 0-based */
    int end_line;     /* 0-based；-1 = 末行 */
    int has_frame;
    int frame_id;
} ns_var;

/* ---- 控制流栈元素 ---- */
typedef enum ns_cf_kind {
    NS_CF_IF = 0,
    NS_CF_WHILE,
    NS_CF_FOR,
    NS_CF_SWITCH,
    NS_CF_TRY,
    NS_CF_FUNCTION
} ns_cf_kind;

typedef struct ns_cf_block {
    ns_cf_kind kind;
    int cond;           /* if：本分支条件真假 */
    int start;          /* while/for：起始行（0-based） */
    char *update_expr;  /* for：更新表达式（ctx alloc 拥有） */
    char *var_name;     /* for：循环变量名（ctx alloc 拥有） */
    int frame_id;
    /* switch */
    ns_value switch_cond; /* number 或 string（string 持有引用） */
    int has_matched;
    int in_case;          /* 0=未进入, 1=case, 2=default */
} ns_cf_block;

/* ---- 执行上下文 ---- */
struct ns_ctx {
    ns_allocator alloc;
    ns_config cfg;
    ns_program *prog;

    /* 运行期状态（每次 ns_run 重置） */
    ns_var *globals;
    size_t nglobals;
    size_t cap_globals;
    ns_var *locals;
    size_t nlocals;
    size_t cap_locals;
    ns_cf_block *cfs;
    size_t ncfs;
    size_t cap_cfs;
    ns_cf_block *broken;
    size_t nbroken;
    size_t cap_broken;
    int pc;                 /* 当前行指针（0-based，可为 -1 用于回跳） */
    int debug_level;
    int multiline_comment;
    const char *for_update_var; /* 正在执行 for 更新表达式时豁免只读检查的变量名（借用） */
    ns_exc_type exc_type;
    char *exc_msg;          /* ctx alloc 拥有 */
    int had_error;
    int default_error;      /* 非 0：使用核心默认错误输出（按 cfg.lang 选 zh/en 格式） */
};

/* ---- interp.c 提供的工具 ---- */
void ns_throw(ns_ctx *ctx, ns_exc_type type, const char *msg);
/* 抛异常并返回 1（便于 `return ns_throw_key(...)`）；pairs 为 ("k", v, ..., NULL) */
int ns_throw_key(ns_ctx *ctx, ns_exc_type type, const char *key, ...);
void ns_throw_value(ns_ctx *ctx, ns_exc_type type, const char *msg);

/* 直接报告错误（不终止执行） */
void ns_report(ns_ctx *ctx, ns_exc_type type, int line1based, const char *msg);
void ns_report_key(ns_ctx *ctx, ns_exc_type type, int line1based, const char *key, ...);

/* 运行期变量访问（供 expr.c 使用） */
ns_var *ns_find_global(ns_ctx *ctx, const char *name);
/* 查局部（若 !is_global 且 line 在作用域内）再查全局；name 已去除 global. 前缀 */
ns_var *ns_get_var_info(ns_ctx *ctx, const char *name, int line, int is_global);
int ns_var_in_scope(const ns_var *v, int line);

/* 值工具 */
ns_value ns_value_clone(const ns_value *v);
int ns_value_is_number(const ns_value *v);
double ns_value_number(const ns_value *v);
const char *ns_typeof_name(const ns_value *v);
/* 将值转成 JS String(value) 文本写入 buf（数值走 JS 最短往返格式） */
void ns_value_to_text(ns_ctx *ctx, const ns_value *v, char *buf, size_t cap);

/* 表达式求值（expr.c）：成功返回 0，并把结果写入 out；异常时返回 1（ctx->exc_type 已设） */
typedef enum ns_expr_result_kind {
    NS_EXPR_VALUE = 0,
    NS_EXPR_ASSIGNMENT,
    NS_EXPR_ARRAY_ASSIGNMENT
} ns_expr_result_kind;

typedef struct ns_expr_result {
    ns_expr_result_kind kind;
    ns_value value;        /* owned（string 持引用） */
    char *target;          /* ASSIGNMENT：目标名（ctx alloc 拥有） */
    /* ARRAY_ASSIGNMENT（M1 仅产生 array_undefined 错误，不返回） */
    char *array_name;
    double array_index;
} ns_expr_result;

int ns_expr_evaluate(ns_ctx *ctx, const char *expr, int line, ns_expr_result *out);
void ns_expr_result_clear(ns_ctx *ctx, ns_expr_result *r);

/* 值格式化（numfmt.c） */
void ns_js_number_to_string(double v, char *buf, size_t cap);

#endif /* NS_INTERNAL_H */
