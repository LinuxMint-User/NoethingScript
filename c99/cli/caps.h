/* M6/M7 宿主适配层：--inject 注入能力对象（fs/http）与命令别名解析。
 * 只依赖公共嵌入头；能力成员经 ns_register_host 注册为 obj.name() 形式（对齐 TS registerGlobal）。 */
#ifndef NS_CLI_CAPS_H
#define NS_CLI_CAPS_H

#include "noething.h"

/* 已支持能力名列表（用于 --inject 未知能力错误提示的 caps 占位符，与 TS 一致） */
#define CLI_CAPS_NAMES "fs, http"

int cli_register_cap(ns_ctx *ctx, const char *name, const char *modules_dir);

/* 命令别名解析（对齐 TS resolveCommandAlias）：遍历 <modules_dir>/{main,extra,custom}/<pkg>/manifest，
 * command 数组含 name 时把入口脚本绝对路径写入 out 并返回 1；未命中返回 0。 */
int cli_resolve_command_alias(const char *modules_dir, const char *name, char *out, size_t cap);

#endif /* NS_CLI_CAPS_H */
