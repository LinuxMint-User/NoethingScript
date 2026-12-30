/* NoethingScript C99 嵌入接口（公共头）。
 * 首版范围与约束见 c99/PLAN.md；M4 起接口定稿（C-025）。
 * 典型用法：ns_create → ns_register_host* → ns_load_source/ns_load_file → ns_run → ns_call… → ns_destroy。
 * 值所有权：ns_value_string / ns_value_array 返回新引用，调用方用 ns_release 释放；
 * ns_array_get 返回借用指针（随数组存活）；宿主函数回调的 args 仅回调期间借用，
 * 返回值所有权转移给核心（核心会 release；返回已有值时先 ns_retain）。 */
#ifndef NOETHING_H
#define NOETHING_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define NS_VERSION "2.8.0"

typedef enum ns_lang {
    NS_LANG_ZH = 0,
    NS_LANG_EN = 1
} ns_lang;

/* 值类型标签，对齐 TS 版 DataType（number/int/float/string/bool/array/undefined） */
typedef enum ns_value_kind {
    NS_VAL_UNDEFINED = 0,
    NS_VAL_INT,
    NS_VAL_FLOAT,
    NS_VAL_BOOL,
    NS_VAL_STRING,
    NS_VAL_ARRAY,
    NS_VAL_NUMBER
} ns_value_kind;

typedef enum ns_status {
    NS_OK = 0,
    NS_ERR_IO = 1,
    NS_ERR_SYNTAX = 2,
    NS_ERR_RUNTIME = 3,
    NS_ERR_UNIMPLEMENTED = 4,
    NS_ERR_NOMEM = 5,
    NS_ERR_BADARG = 6,
    /* 脚本运行期错误细分类（对齐 TS ExceptionType；M1 起使用） */
    NS_ERR_TYPE = 7,
    NS_ERR_REFERENCE = 8,
    NS_ERR_RANGE = 9,
    NS_ERR_ASSERTION = 10,
    NS_ERR_LOOP_INIT = 11,
    NS_ERR_LOOP_UPDATE = 12,
    /* 模块加载期错误（M5；对齐 TS reportModuleError：无行号/类型码，默认输出 "[ERROR] 消息"） */
    NS_ERR_MODULE = 13
} ns_status;

typedef struct ns_ctx ns_ctx;
typedef struct ns_string ns_string;
typedef struct ns_array ns_array;
typedef struct ns_value ns_value;

struct ns_value {
    ns_value_kind kind;
    union {
        int64_t i;
        double f;
        int b;
        ns_string *s;
        ns_array *a;
    } as;
};

/* 回调约定（c99/PLAN.md 回调与调用约定草案）：
 * - output: text 为借用指针，仅回调期间有效（核心不释放）；未设置时默认写 stdout。
 * - input:  返回串归宿主管理，核心只拷贝读取；未设置时视为无输入（M3 接入）。
 * - error:  message 为借用指针（裸消息，不含错误码/类型前缀）；未设置时默认按 TS 格式写 stderr
 *           （zh: "[ERROR N] [行 X] 类型: 消息"，en: "[ERROR N] [Line X] Name: msg"）。
 *           status 区分 NS_ERR_SYNTAX / NS_ERR_TYPE / NS_ERR_REFERENCE / NS_ERR_RANGE 等；line <= 0 表示无行号。 */
typedef void (*ns_output_fn)(void *user, const char *text, size_t len);
typedef char *(*ns_input_fn)(void *user, const char *prompt);
typedef void (*ns_error_fn)(void *user, ns_status status, int line, const char *message);
typedef ns_value (*ns_host_fn)(ns_ctx *ctx, void *user, const ns_value *args, size_t nargs);
/* 模块加载器（M5）：name 为模块逻辑定位名（如 "main/tools/tools/tools.ns"；inner 为
 * "{包根}/manifest" 或 "{包根}/{模块}/{模块}.ns"）。返回模块源码字符串（借用，核心立即拷贝）；
 * 不存在/读取失败返回 NULL。核心不写死模块根目录，由调用方配置本回调。 */
typedef const char *(*ns_module_loader_fn)(void *user, const char *name);

typedef struct ns_config {
    void *(*alloc)(void *user, size_t size); /* NULL 时默认 malloc/free 钩子 */
    void (*free)(void *user, void *ptr);
    void *alloc_user;
    ns_lang lang;
    int debug;
    int debug_set;            /* 非 0：命令行显式指定 --debug，忽略脚本首行 `debug N` 指令 */
    int cmdargc;              /* 脚本参数（CLI 分隔符 `--` 之后），由调用方传入 */
    const char **cmdargv;
    ns_output_fn output;
    ns_input_fn input;
    ns_error_fn error;
    void *io_user;
    /* 模块系统（M5）：加载器与模块路径展示前缀（错误消息用；NULL 按 "modules"） */
    ns_module_loader_fn module_loader;
    void *module_loader_user;
    const char *module_dir;
} ns_config;

/* 填充默认配置（alloc/free = malloc/free，lang = zh，debug = 0，回调全 NULL） */
void ns_config_default(ns_config *cfg);

ns_ctx *ns_create(const ns_config *cfg);
void ns_destroy(ns_ctx *ctx);

ns_status ns_load_source(ns_ctx *ctx, const char *src, const char *name);
ns_status ns_load_file(ns_ctx *ctx, const char *path);
ns_status ns_run(ns_ctx *ctx);
/* 按名调用脚本函数（需先 ns_run 建立函数表/全局；可在 ns_run 后多次调用，非重入）。
 * - args 按函数声明逐个转换校验：标量须类型兼容（数值兼容 int/float/number），数组须为数组且元素类型兼容；
 *   数组按值引用共享传入：mut 形参元素写入调用方数组值，非 mut 形参在脚本内只读；nargs 必须等于形参个数。
 * - 返回值（如有）写入 ret（所有权归调用方，用后 ns_release；ret 可为 NULL 丢弃）；void 函数返回 undefined。
 * - 返回 NS_OK 成功；NS_ERR_BADARG 参数/个数错误或未运行；NS_ERR_REFERENCE 函数不存在；
 *   NS_ERR_TYPE 参数类型不匹配；脚本未捕获异常返回对应 NS_ERR_*（错误回调已收到报告）。 */
ns_status ns_call(ns_ctx *ctx, const char *name, const ns_value *args, size_t nargs, ns_value *ret);
/* 注册宿主函数（表达式或 call 语句均可调用）：obj 为 NULL/空 表示全局（脚本 `name(...)`），
 * 否则为对象名（脚本 `obj.name(...)`）；obj/name 须为合法标识符（不含点）。同名重复注册覆盖旧回调。
 * 宿主函数内可调用 ns_raise_error 抛出可被脚本 try/catch 捕获的异常。 */
ns_status ns_register_host(ns_ctx *ctx, const char *obj, const char *name, ns_host_fn fn, void *user);
/* 宿主函数内抛出脚本异常（status 映射为 TypeError/ReferenceError/RangeError 等；message 被深拷贝）。 */
void ns_raise_error(ns_ctx *ctx, ns_status status, const char *message);

void ns_set_lang(ns_ctx *ctx, ns_lang lang);
ns_lang ns_get_lang(const ns_ctx *ctx);
void ns_set_debug(ns_ctx *ctx, int level);
int ns_get_debug(const ns_ctx *ctx);

/* 值构造与引用计数：string/array 为引用计数对象，undefined/int/float/bool 为值类型 */
ns_value ns_value_undefined(void);
ns_value ns_value_int(int64_t v);
ns_value ns_value_float(double v);
ns_value ns_value_bool(int v);
ns_value ns_value_string(ns_ctx *ctx, const char *utf8);
ns_value ns_value_string_n(ns_ctx *ctx, const char *utf8, size_t len);
/* 数值判定与读取：脚本数值可能为 NS_VAL_NUMBER/INT/FLOAT，统一读取为 double。 */
int ns_value_is_number(const ns_value *v);
double ns_value_number(const ns_value *v);
ns_value ns_value_array_empty(ns_ctx *ctx);
/* 从元素数组构造定长数组（保留/克隆每个元素并推断元素类型：全数值→INT/FLOAT、全串→STRING、
 * 全布尔→BOOL、混合→未定；空数组元素类型按 NUMBER）。 */
ns_value ns_value_array(ns_ctx *ctx, const ns_value *elems, size_t len);
void ns_retain(ns_value *v);
void ns_release(ns_value *v);
const char *ns_string_data(const ns_string *s);
size_t ns_string_len(const ns_string *s);
/* 数组访问（借用数组）：length 返回元素个数；get 返回借用元素指针（越界/非数组返回 NULL）。 */
size_t ns_array_length(const ns_value *arr);
const ns_value *ns_array_get(const ns_value *arr, size_t index);
/* 写数组元素：复制/保留 value 写入 arr[index]（调用方仍拥有 value，用后自行 release）。
 * 非数组/空指针返回 NS_ERR_BADARG，越界返回 NS_ERR_RANGE。 */
ns_status ns_array_set(ns_value *arr, size_t index, const ns_value *value);

/* i18n：固定 zh/en 两套消息（C-022，由 scripts/gen_i18n.js 从 TS LANG_PACKS 生成） */
const char *ns_i18n_get(ns_lang lang, const char *key);

#ifdef __cplusplus
}
#endif

#endif /* NOETHING_H */
