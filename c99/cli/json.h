/* 最小 JSON DOM 解析（CLI 注入能力与命令别名解析用）。
 * 支持 JSON 标准语法：对象/数组/字符串（含转义与 \uXXXX 代理对）/数字/true/false/null；
 * 重复键后者覆盖前者（对齐 JSON.parse）；失败返回 NULL 并写 err。 */
#ifndef NS_CLI_JSON_H
#define NS_CLI_JSON_H

#include <stddef.h>

typedef enum { JX_NULL, JX_BOOL, JX_NUM, JX_STR, JX_ARR, JX_OBJ } jx_kind;
typedef struct jx_val jx_val;

jx_val *jx_parse(const char *text, size_t len, char *err, size_t errcap);
void jx_free(jx_val *v);
jx_kind jx_kind_of(const jx_val *v);
const jx_val *jx_obj_get(const jx_val *v, const char *key);
size_t jx_arr_len(const jx_val *v);
const jx_val *jx_arr_get(const jx_val *v, size_t i);
const char *jx_str(const jx_val *v);
int jx_bool(const jx_val *v);
double jx_num(const jx_val *v);

#endif /* NS_CLI_JSON_H */
