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
typedef struct ns_module ns_module;

typedef struct ns_var {
    char *name;       /* 默认 ctx alloc 拥有；name_borrowed 时为借用（函数参数/返回变量 debug0 快路径） */
    int name_borrowed;
    uint64_t name_hash; /* 名字缓存哈希，仅用于加速查找 */
    ns_value value;   /* string/array 持有引用 */
    ns_dtype type;
    int is_global;
    int is_const;
    int start_line;   /* 0-based */
    int end_line;     /* 0-based；-1 = 末行 */
    int has_frame;
    int frame_id;
    int is_readonly_array; /* M3：只读引用（数组形参 / 只读传播） */
    ns_module *owner;      /* M5：局部变量所属模块（NULL=主程序/加载期） */
} ns_var;

/* ---- 函数表（M2） ---- */
typedef struct ns_func_param {
    char *name;
    ns_dtype type;
    int is_mutable;
    ns_dtype array_elem; /* type == NS_DT_ARRAY 时有效 */
} ns_func_param;

typedef struct ns_func_info {
    char *name;
    ns_func_param *params;
    size_t nparams;
    ns_dtype return_type;
    ns_dtype return_array_elem;
    int is_void;
    char *return_var_name;
    int start_line;
    int end_line;
} ns_func_info;

typedef struct ns_return_entry {
    char *func_name;
    char *var_name;
    ns_value value;
    int is_readonly_array;
    int names_borrowed; /* debug0 借用函数名/源行返回变量名，不释放 */
} ns_return_entry;

/* 模块执行状态快照（M5：模块函数调用/加载时保存/恢复） */
typedef struct ns_exec_state {
    ns_program *prog;
    ns_var *globals;
    size_t nglobals;
    size_t cap_globals;
    ns_func_info *funcs;
    size_t nfuncs;
    size_t cap_funcs;
    ns_return_entry *returns;
    size_t nreturns;
    size_t cap_returns;
    ns_module *current_module;
    ns_module *module_output_ctx;
} ns_exec_state;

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
    /* try（var_start） */
    int var_start;
    ns_program *try_prog; /* M5：try 所属程序（跨模块异常回溯时按 try 所在程序查找 catch） */
    /* function（M2） */
    char *func_name;
    char *return_var_name;
    int func_name_borrowed;      /* debug0：借用 func->name */
    int return_var_name_borrowed; /* debug0：借用调用缓存中的返回变量名 */
    int func_start;
    int func_end;
    int call_from;
    int frame_var_start;
    int is_host_call; /* M4：宿主 ns_call 发起的调用，返回值捕获到 ctx->host_ret */
    /* M5：模块函数帧上下文恢复 */
    ns_module *module;
    int has_saved_ctx;
    ns_exec_state saved_ctx;
} ns_cf_block;

/* ---- 异常栈条目（M2 try/catch） ---- */
typedef enum ns_exc_entry_kind {
    NS_EXC_ENTRY_TRY = 0,
    NS_EXC_ENTRY_CATCH
} ns_exc_entry_kind;

typedef struct ns_exc_entry {
    ns_exc_entry_kind kind;
    char *message; /* CATCH：异常变量名（ctx alloc 拥有） */
    int line;      /* TRY：try 行；CATCH：catch 行（0-based） */
} ns_exc_entry;

/* debug 解析日志门控：已成功建树的 (line, expr) 集合（对应 TS treeCacheByProgram） */
typedef struct ns_dbg_expr {
    int line;
    char *expr;
} ns_dbg_expr;

/* ---- 宿主函数注册表（M4） ---- */
typedef struct ns_host_func {
    char *full_name; /* 全局: name；对象: obj.name（ctx alloc 拥有） */
    ns_host_fn fn;
    void *user;
} ns_host_func;

/* ---- 模块命名空间（M5） ---- */
typedef struct ns_module_use {
    char *obj_name; /* 父作用域中的对象名（ctx alloc 拥有） */
    ns_module *mod;
} ns_module_use;

struct ns_module {
    char *key;     /* 幂等标识：source:pkg 或 inner:包根:pkg（ctx alloc 拥有） */
    char *source;
    char *pkg;
    char *module;
    char *obj_name;
    char *path;    /* 定位名（加载时） */
    ns_program *prog;
    ns_var *globals;
    size_t nglobals;
    size_t cap_globals;
    ns_func_info *funcs;
    size_t nfuncs;
    size_t cap_funcs;
    ns_return_entry *returns;
    size_t nreturns;
    size_t cap_returns;
    ns_module_use *uses;
    size_t nuses;
    size_t cap_uses;
    int autoinit_start;
    int autoinit_end;
};

typedef struct ns_expr_cache_entry {
    int line;
    char *expr; /* ctx allocator 拥有 */
    ns_arena *ar;
    void *root; /* expr.c 内部 ex_node* */
} ns_expr_cache_entry;

/* C-050：仅 debug=0 的 call 解析缓存（每次 ns_run 重置时清空） */
typedef struct ns_call_cache_entry {
    const char *params; /* key：源码行参数指针（单次运行内稳定，借用） */
    ns_module *module;  /* key：调用方模块上下文（借用） */
    char *name;         /* 以下均 ctx allocator 拥有 */
    char *args_str;
    char *result_var; /* 无返回目标时为 NULL */
    char **parts;
    size_t nparts;
    int parts_cached;
    ns_func_info *func; /* 脚本函数解析结果（resolved=1 时有效） */
    ns_module *target_mod;
    int resolved;
} ns_call_cache_entry;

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
    int n_for_blocks;       /* 当前控制流栈中 NS_CF_FOR 块数量（无则跳过只读循环变量检查） */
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

    /* M2：函数 / 异常 / 返回值池 */
    ns_func_info *funcs;
    size_t nfuncs;
    size_t cap_funcs;
    ns_exc_entry *exc_stack;
    size_t n_exc;
    size_t cap_exc;
    int has_pending;
    ns_exc_type pending_type;
    char *pending_msg;      /* ctx alloc 拥有 */
    int pending_line;       /* 0-based 抛出点行 */
    ns_return_entry *returns;
    size_t nreturns;
    size_t cap_returns;
    int call_frame_id;
    ns_dbg_expr *dbg_exprs;
    size_t n_dbg_exprs;
    size_t cap_dbg_exprs;
    ns_expr_cache_entry *expr_cache;
    size_t n_expr_cache;
    size_t cap_expr_cache;
    ns_call_cache_entry *call_cache;
    size_t n_call_cache;
    size_t cap_call_cache;
    /* M3：局部槽位缓存模拟（对齐 TS readSlot 回退日志行为） */
    int slot_cache_valid;
    char slot_cache_key[512];
    long slot_cache_frame;
    int slot_cache_depth;
    /* M4：嵌入调用与宿主函数 */
    int has_run; /* ns_run 已建立运行期（globals/funcs 可用） */
    ns_host_func *host_funcs;
    size_t n_host_funcs;
    size_t cap_host_funcs;
    ns_value host_ret; /* 宿主 ns_call 返回值捕获（ctx 拥有） */
    int host_ret_set;
    /* M5：模块系统 */
    ns_module *current_module;
    ns_module *module_output_ctx;
    char *current_file; /* 主程序文件路径（ctx alloc 拥有；inner 定位用） */
    ns_module **modules;
    size_t nmodules;
    size_t cap_modules;
    ns_module_use *program_uses;
    size_t nprogram_uses;
    size_t cap_program_uses;
    int module_system_ready;
    int module_load_failed;
    int has_frame_owner_override;
    ns_module *frame_owner_override;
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
/* 内部热路径内联数值判定/读取（等价 ns_value_is_number/ns_value_number，避免跨 TU 调用） */
static inline int ns_val_is_num(const ns_value *v) {
    return v && (v->kind == NS_VAL_NUMBER || v->kind == NS_VAL_INT || v->kind == NS_VAL_FLOAT);
}
static inline double ns_val_num(const ns_value *v) {
    if (!v) return 0;
    if (v->kind == NS_VAL_INT) return (double)v->as.i;
    if (v->kind == NS_VAL_FLOAT || v->kind == NS_VAL_NUMBER) return v->as.f;
    return 0;
}
const char *ns_typeof_name(const ns_value *v);
/* 将值转成 JS String(value) 文本写入 buf（数值走 JS 最短往返格式） */
void ns_value_to_text(ns_ctx *ctx, const ns_value *v, char *buf, size_t cap);

/* 数组运行期辅助（value.c，M3） */
ns_value ns_array_new_with_len(ns_ctx *ctx, size_t len, ns_dtype elem_type);
size_t ns_array_len(const ns_value *v);
ns_dtype ns_array_elem_type(const ns_value *v);
const ns_value *ns_array_elem(const ns_value *v, size_t i);
void ns_array_set_elem(ns_value *v, size_t i, ns_value elem);
ns_value ns_array_deep_copy(ns_ctx *ctx, const ns_value *v);

/* debug 变量表 dump（interp.c；array 元素访问路径用） */
void ns_debug_dump_local_table(ns_ctx *ctx);
void ns_debug_dump_global_table(ns_ctx *ctx);
/* ScopeManager.getVariable(name, line, isArray=true, isGlobal) 的可观测日志版（返回数组变量或 NULL） */
ns_var *ns_get_array_var_logged(ns_ctx *ctx, const char *vname, int line, int is_global);

/* 局部槽位缓存模拟（M3）：返回 1 表示走静默快路径，0 表示 TS readSlot 回退需打日志 */
int ns_slot_access_fast(ns_ctx *ctx);
/* 槽位回退读：打印 getVariableInfo 日志并返回局部/全局变量 */
ns_var *ns_var_info_logged(ns_ctx *ctx, const char *name, int line);
/* 宿主函数分发（M4）：返回 0 成功写入 out；1 已抛异常；2 未注册 */
int ns_host_call_value(ns_ctx *ctx, const char *full_name, const ns_value *args, size_t nargs,
                       ns_value *out);
int ns_host_func_exists(ns_ctx *ctx, const char *full_name);

/* 表达式求值（expr.c）：成功返回 0，并把结果写入 out；异常时返回 1（ctx->exc_type 已设） */
typedef enum ns_expr_result_kind {
    NS_EXPR_VALUE = 0,
    NS_EXPR_ASSIGNMENT,
    NS_EXPR_ARRAY_ASSIGNMENT
} ns_expr_result_kind;

typedef struct ns_expr_result {
    ns_expr_result_kind kind;
    ns_value value;        /* owned（string 持引用） */
    char *target;          /* ASSIGNMENT：目标名（ctx alloc 拥有，或借用持久 AST） */
    int target_owned;      /* 1=ctx alloc 拥有需释放，0=借用 AST 缓存 */
    /* ARRAY_ASSIGNMENT（M3） */
    char *array_name;
    int array_name_owned;  /* 1=ctx alloc 拥有需释放，0=借用 AST 缓存 */
    double array_index;
    /* ASSIGNMENT 的右值为数组变量引用时（M3 整体赋值/只读传播/debug） */
    int rhs_is_array_var;
    char *rhs_array_name;  /* ctx alloc 拥有 */
    int rhs_array_readonly;
} ns_expr_result;

int ns_expr_evaluate(ns_ctx *ctx, const char *expr, int line, ns_expr_result *out);
void ns_expr_result_clear(ns_ctx *ctx, ns_expr_result *r);
void ns_expr_cache_clear(ns_ctx *ctx);

/* 值格式化（numfmt.c） */
void ns_js_number_to_string(double v, char *buf, size_t cap);

/* M2 debug 跟踪日志（expr.c 使用；interp.c 实现） */
void ns_debug_log(ns_ctx *ctx, int level, const char *msg);
int ns_debug_expr_seen(ns_ctx *ctx, int line, const char *expr);
void ns_debug_expr_mark(ns_ctx *ctx, int line, const char *expr);
/* 调试消息内联值文本：字符串选 quote_empty 时空串输出 ""，undefined 输出 undefined */
void ns_debug_value_text(ns_ctx *ctx, const ns_value *v, char *buf, size_t cap, int quote_empty);

#endif /* NS_INTERNAL_H */
