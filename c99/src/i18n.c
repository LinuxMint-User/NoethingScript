/* i18n 表框架：固定 zh/en 两套消息，与 TS 版逐字对齐（C-022）。
 * 数据来自脚本生成的 i18n_packs.inc（源: noethingScript-Interpreter.ts LANG_PACKS）。 */
#include "i18n.h"

#include <stdarg.h>
#include <string.h>

typedef struct ns_i18n_entry {
    const char *key;
    const char *zh;
    const char *en;
} ns_i18n_entry;

#include "i18n_packs.inc"

const char *ns_i18n_get(ns_lang lang, const char *key) {
    size_t i;
    size_t n = sizeof(ns_i18n_entries) / sizeof(ns_i18n_entries[0]);
    if (!key) return "";
    for (i = 0; i < n; i++) {
        if (strcmp(ns_i18n_entries[i].key, key) == 0) {
            const char *msg = (lang == NS_LANG_EN) ? ns_i18n_entries[i].en : ns_i18n_entries[i].zh;
            if (!msg) msg = ns_i18n_entries[i].zh;
            return msg ? msg : key;
        }
    }
    return key;
}

/* 把 src 中所有 "{name}" 替换为 value，写入 dst（cap 含结尾 NUL）；放不下返回 -1 并截断 */
static int replace_placeholder(const char *src, char *dst, size_t cap,
                               const char *name, const char *value) {
    size_t nl = strlen(name);
    size_t vl = strlen(value);
    size_t di = 0;
    int truncated = 0;
    const char *p = src;
    while (*p) {
        int matched = 0;
        if (*p == '{' && strncmp(p + 1, name, nl) == 0 && p[1 + nl] == '}') {
            size_t k;
            for (k = 0; k < vl; k++) {
                if (di + 1 >= cap) { truncated = 1; break; }
                dst[di++] = value[k];
            }
            p += nl + 2;
            matched = 1;
        }
        if (!matched) {
            if (di + 1 >= cap) {
                truncated = 1;
                /* 剩余源串不再写入，跳出 */
                break;
            }
            dst[di++] = *p++;
        }
    }
    dst[di] = '\0';
    return truncated ? -1 : 0;
}

int ns_i18n_vformat(ns_lang lang, const char *key, char *buf, size_t cap, va_list ap) {
    const char *tpl;
    int truncated = 0;
    if (!buf || cap == 0) return -1;
    tpl = ns_i18n_get(lang, key);
    if (strlen(tpl) >= cap) {
        memcpy(buf, tpl, cap - 1);
        buf[cap - 1] = '\0';
        truncated = 1;
    } else {
        memcpy(buf, tpl, strlen(tpl) + 1);
    }
    for (;;) {
        const char *name = va_arg(ap, const char *);
        const char *value;
        char tmp[cap];
        if (!name) break;
        value = va_arg(ap, const char *);
        if (!value) value = "";
        if (replace_placeholder(buf, tmp, cap, name, value) != 0) truncated = 1;
        memcpy(buf, tmp, cap);
    }
    return truncated ? -1 : 0;
}

int ns_i18n_format(ns_lang lang, const char *key, char *buf, size_t cap, ...) {
    va_list ap;
    int rc;
    va_start(ap, cap);
    rc = ns_i18n_vformat(lang, key, buf, cap, ap);
    va_end(ap);
    return rc;
}
