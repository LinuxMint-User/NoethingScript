/* i18n 内部接口（表数据由 i18n_packs.inc 提供） */
#ifndef NS_I18N_H
#define NS_I18N_H

#include "noething.h"

#include <stdarg.h>
#include <stddef.h>

/* t() 式占位符填充：varargs 为成对的 ("name", value)，以 NULL 结尾。
 * 返回 0 = 完整写入；-1 = 截断（buf 仍以 NUL 结尾）。 */
int ns_i18n_format(ns_lang lang, const char *key, char *buf, size_t cap, ...);
int ns_i18n_vformat(ns_lang lang, const char *key, char *buf, size_t cap, va_list ap);

#endif /* NS_I18N_H */
