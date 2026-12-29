/* JS Number::toString 最短往返格式化（对齐 ECMAScript 9.8.1 Number::toString）
 * 与 TS 版 console.log(number) 输出逐字节对齐：1.0→"1"、1.5→"1.5"、1e21→"1e+21"、
 * 1e-7→"1e-7"、NaN→"NaN"、Infinity→"Infinity"、-0→"0"。 */
#include "internal.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void ns_js_number_to_string(double v, char *buf, size_t cap) {
    char tmp[64];
    char digits[32];
    int prec, k, exp10, n, i;
    const char *p;
    char *out = buf;
    size_t left = cap;
    int neg = 0;

    if (cap == 0) return;
    if (isnan(v)) {
        snprintf(buf, cap, "NaN");
        return;
    }
    if (isinf(v)) {
        snprintf(buf, cap, v < 0 ? "-Infinity" : "Infinity");
        return;
    }
    if (v == 0) {
        snprintf(buf, cap, "0"); /* 含 -0 */
        return;
    }
    if (v < 0) {
        neg = 1;
        v = -v;
    }

    /* 找最短有效位数（1..17）使往返解析等于原值 */
    tmp[0] = '\0';
    for (prec = 1; prec <= 17; prec++) {
        snprintf(tmp, sizeof tmp, "%.*e", prec - 1, v);
        if (strtod(tmp, NULL) == v) break;
    }

    /* 解析形如 d.dddde±XX 的尾数与指数 */
    k = 0;
    exp10 = 0;
    p = tmp;
    for (; *p && *p != 'e' && *p != 'E'; p++) {
        if (*p >= '0' && *p <= '9') {
            if (k < (int)sizeof digits) digits[k++] = *p;
        }
    }
    if (*p == 'e' || *p == 'E') exp10 = atoi(p + 1);
    while (k > 1 && digits[k - 1] == '0') k--;
    digits[k] = '\0';
    n = exp10 + 1; /* 小数点位置：value = 0.digits × 10^n */

#define PUT(ch) do { if (left > 1) { *out++ = (ch); left--; } } while (0)
    if (neg) PUT('-');
    if (k <= n && n <= 21) {
        for (i = 0; i < k; i++) PUT(digits[i]);
        for (i = k; i < n; i++) PUT('0');
    } else if (0 < n && n <= 21) {
        for (i = 0; i < n; i++) PUT(digits[i]);
        PUT('.');
        for (i = n; i < k; i++) PUT(digits[i]);
    } else if (-6 < n && n <= 0) {
        PUT('0');
        PUT('.');
        for (i = 0; i < -n; i++) PUT('0');
        for (i = 0; i < k; i++) PUT(digits[i]);
    } else {
        PUT(digits[0]);
        if (k > 1) {
            PUT('.');
            for (i = 1; i < k; i++) PUT(digits[i]);
        }
        PUT('e');
        if (n - 1 >= 0) PUT('+');
        {
            char ebuf[16];
            snprintf(ebuf, sizeof ebuf, "%d", n - 1);
            for (p = ebuf; *p; p++) PUT(*p);
        }
    }
    *out = '\0';
#undef PUT
}
