/* NoethingScript C99 嵌入接口（公共头）。
 * 首版范围与约束见 c99/PLAN.md；M0 骨架阶段，公共头 M4 前视为 unstable（C-025）。 */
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
    NS_ERR_LOOP_UPDATE = 12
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
} ns_config;

/* 填充默认配置（alloc/free = malloc/free，lang = zh，debug = 0，回调全 NULL） */
void ns_config_default(ns_config *cfg);

ns_ctx *ns_create(const ns_config *cfg);
void ns_destroy(ns_ctx *ctx);

ns_status ns_load_source(ns_ctx *ctx, const char *src, const char *name);
ns_status ns_load_file(ns_ctx *ctx, const char *path);
ns_status ns_run(ns_ctx *ctx);
/* 按名调用脚本函数：返回值（如有）写入 ret，所有权归调用方（用后 ns_release）；M1/M2 接入。 */
ns_status ns_call(ns_ctx *ctx, const char *name, const ns_value *args, size_t nargs, ns_value *ret);
/* 注册宿主函数：obj 为 NULL/空 表示全局；M2/M3 接入。 */
ns_status ns_register_host(ns_ctx *ctx, const char *obj, const char *name, ns_host_fn fn, void *user);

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
ns_value ns_value_array_empty(ns_ctx *ctx);
void ns_retain(ns_value *v);
void ns_release(ns_value *v);
const char *ns_string_data(const ns_string *s);
size_t ns_string_len(const ns_string *s);

/* i18n：固定 zh/en 两套消息（C-022，由 scripts/gen_i18n.js 从 TS LANG_PACKS 生成） */
const char *ns_i18n_get(ns_lang lang, const char *key);

#ifdef __cplusplus
}
#endif

#endif /* NOETHING_H */
