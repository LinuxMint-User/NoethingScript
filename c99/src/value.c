/* 运行期值对象骨架：ns_value + string/array 引用计数（C-021） */
#include "noething.h"

#include "arena.h"
#include "internal.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

struct ns_string {
    ns_allocator alloc;
    long refs;
    size_t len;
    char data[]; /* NUL 结尾 */
};

struct ns_array {
    ns_allocator alloc;
    long refs;
    size_t len;
    size_t cap;
    ns_value_kind elem_kind;
    ns_dtype elem_type;
    int readonly;
    ns_value *elems;
};

ns_value ns_value_undefined(void) {
    ns_value v;
    memset(&v, 0, sizeof v);
    v.kind = NS_VAL_UNDEFINED;
    return v;
}

ns_value ns_value_int(int64_t x) {
    ns_value v = ns_value_undefined();
    v.kind = NS_VAL_INT;
    v.as.i = x;
    return v;
}

ns_value ns_value_float(double x) {
    ns_value v = ns_value_undefined();
    v.kind = NS_VAL_FLOAT;
    v.as.f = x;
    return v;
}

ns_value ns_value_bool(int x) {
    ns_value v = ns_value_undefined();
    v.kind = NS_VAL_BOOL;
    v.as.b = x ? 1 : 0;
    return v;
}

ns_value ns_value_string_n(ns_ctx *ctx, const char *utf8, size_t len) {
    ns_value v = ns_value_undefined();
    ns_string *s;
    const ns_allocator *alloc;
    void *raw;
    if (!ctx || (!utf8 && len > 0)) return v;
    alloc = ns_ctx_allocator(ctx);
    raw = ns_alloc_mem(alloc, sizeof(ns_string) + len + 1);
    if (!raw) return v;
    s = (ns_string *)raw;
    s->alloc = *alloc;
    s->refs = 1;
    s->len = len;
    if (len > 0) memcpy(s->data, utf8, len);
    s->data[len] = '\0';
    v.kind = NS_VAL_STRING;
    v.as.s = s;
    return v;
}

ns_value ns_value_string(ns_ctx *ctx, const char *utf8) {
    if (!utf8) return ns_value_undefined();
    return ns_value_string_n(ctx, utf8, strlen(utf8));
}

ns_value ns_value_array_empty(ns_ctx *ctx) {
    ns_value v = ns_value_undefined();
    ns_array *a;
    const ns_allocator *alloc;
    void *raw;
    if (!ctx) return v;
    alloc = ns_ctx_allocator(ctx);
    raw = ns_alloc_mem(alloc, sizeof(ns_array));
    if (!raw) return v;
    a = (ns_array *)raw;
    a->alloc = *alloc;
    a->refs = 1;
    a->len = 0;
    a->cap = 0;
    a->elem_kind = NS_VAL_UNDEFINED;
    a->elem_type = NS_DT_UNDEFINED;
    a->readonly = 0;
    a->elems = NULL;
    v.kind = NS_VAL_ARRAY;
    v.as.a = a;
    return v;
}

/* ---- 公共嵌入数组 API（M4） ---- */
ns_value ns_value_array(ns_ctx *ctx, const ns_value *elems, size_t len) {
    ns_value out;
    ns_dtype et = NS_DT_NUMBER;
    size_t i;
    if (!ctx || (!elems && len > 0)) return ns_value_undefined();
    if (len > 0) {
        int all_num = 1, all_str = 1, all_bool = 1, any_nonint = 0;
        for (i = 0; i < len; i++) {
            if (!ns_value_is_number(&elems[i])) all_num = 0;
            else if (elems[i].kind == NS_VAL_INT) {
                /* 整数值 */
            } else if (elems[i].kind == NS_VAL_FLOAT || elems[i].kind == NS_VAL_NUMBER) {
                double d = ns_value_number(&elems[i]);
                if (!isfinite(d) || floor(d) != d) any_nonint = 1;
            }
            if (elems[i].kind != NS_VAL_STRING) all_str = 0;
            if (elems[i].kind != NS_VAL_BOOL) all_bool = 0;
        }
        if (all_num) et = any_nonint ? NS_DT_FLOAT : NS_DT_INT;
        else if (all_str) et = NS_DT_STRING;
        else if (all_bool) et = NS_DT_BOOL;
        else et = NS_DT_UNDEFINED;
        /* 混合时若首元素为数组也保留 UNDEFINED（脚本侧参数校验按兼容处理） */
    }
    out = ns_array_new_with_len(ctx, len, et);
    if (out.kind != NS_VAL_ARRAY) return out;
    for (i = 0; i < len; i++) {
        ns_array_set_elem(&out, i, ns_value_clone(&elems[i]));
    }
    return out;
}

size_t ns_array_length(const ns_value *arr) {
    return ns_array_len(arr);
}

const ns_value *ns_array_get(const ns_value *arr, size_t index) {
    return ns_array_elem(arr, index);
}

ns_status ns_array_set(ns_value *arr, size_t index, const ns_value *value) {
    if (!arr || !value || arr->kind != NS_VAL_ARRAY || !arr->as.a) return NS_ERR_BADARG;
    if (index >= arr->as.a->len || !arr->as.a->elems) return NS_ERR_RANGE;
    ns_array_set_elem(arr, index, ns_value_clone(value));
    return NS_OK;
}

ns_value ns_array_new_with_len(ns_ctx *ctx, size_t len, ns_dtype elem_type) {
    ns_value v = ns_value_undefined();
    ns_array *a;
    const ns_allocator *alloc;
    void *raw;
    if (!ctx) return v;
    alloc = ns_ctx_allocator(ctx);
    raw = ns_alloc_mem(alloc, sizeof(ns_array));
    if (!raw) return v;
    a = (ns_array *)raw;
    a->alloc = *alloc;
    a->refs = 1;
    a->len = len;
    a->cap = len;
    a->elem_kind = NS_VAL_UNDEFINED;
    a->elem_type = elem_type;
    a->readonly = 0;
    a->elems = NULL;
    if (len > 0) {
        a->elems = (ns_value *)ns_alloc_mem(alloc, sizeof(ns_value) * len);
        if (!a->elems) {
            a->len = 0;
            a->cap = 0;
        } else {
            memset(a->elems, 0, sizeof(ns_value) * len);
        }
    }
    v.kind = NS_VAL_ARRAY;
    v.as.a = a;
    return v;
}

size_t ns_array_len(const ns_value *v) {
    if (!v || v->kind != NS_VAL_ARRAY || !v->as.a) return 0;
    return v->as.a->len;
}

ns_dtype ns_array_elem_type(const ns_value *v) {
    if (!v || v->kind != NS_VAL_ARRAY || !v->as.a) return NS_DT_UNDEFINED;
    return v->as.a->elem_type;
}

const ns_value *ns_array_elem(const ns_value *v, size_t i) {
    if (!v || v->kind != NS_VAL_ARRAY || !v->as.a) return NULL;
    if (i >= v->as.a->len || !v->as.a->elems) return NULL;
    return &v->as.a->elems[i];
}

void ns_array_set_elem(ns_value *v, size_t i, ns_value elem) {
    if (!v || v->kind != NS_VAL_ARRAY || !v->as.a) {
        ns_release(&elem);
        return;
    }
    if (i >= v->as.a->len || !v->as.a->elems) {
        ns_release(&elem);
        return;
    }
    ns_release(&v->as.a->elems[i]);
    v->as.a->elems[i] = elem;
}

ns_value ns_array_deep_copy(ns_ctx *ctx, const ns_value *v) {
    ns_value out;
    size_t i;
    if (!v || v->kind != NS_VAL_ARRAY) return ns_value_undefined();
    out = ns_array_new_with_len(ctx, ns_array_len(v), ns_array_elem_type(v));
    if (out.kind != NS_VAL_ARRAY) return out;
    for (i = 0; i < ns_array_len(v); i++) {
        const ns_value *e = ns_array_elem(v, i);
        ns_array_set_elem(&out, i, e ? ns_value_clone(e) : ns_value_undefined());
    }
    return out;
}

void ns_retain(ns_value *v) {
    if (!v) return;
    if (v->kind == NS_VAL_STRING && v->as.s) v->as.s->refs++;
    else if (v->kind == NS_VAL_ARRAY && v->as.a) v->as.a->refs++;
}

void ns_release(ns_value *v) {
    if (!v) return;
    if (v->kind == NS_VAL_STRING && v->as.s) {
        ns_string *s = v->as.s;
        if (--s->refs <= 0) ns_free_mem(&s->alloc, s);
        v->as.s = NULL;
    } else if (v->kind == NS_VAL_ARRAY && v->as.a) {
        ns_array *a = v->as.a;
        if (--a->refs <= 0) {
            size_t i;
            for (i = 0; i < a->len; i++) ns_release(&a->elems[i]);
            if (a->elems) ns_free_mem(&a->alloc, a->elems);
            ns_free_mem(&a->alloc, a);
        }
        v->as.a = NULL;
    }
    v->kind = NS_VAL_UNDEFINED;
}

const char *ns_string_data(const ns_string *s) {
    return s ? s->data : NULL;
}

size_t ns_string_len(const ns_string *s) {
    return s ? s->len : 0;
}

/* ---- 内部工具（M1 起） ---- */
ns_value ns_value_clone(const ns_value *v) {
    ns_value out;
    if (!v) return ns_value_undefined();
    out = *v;
    if (out.kind == NS_VAL_STRING && out.as.s) out.as.s->refs++;
    else if (out.kind == NS_VAL_ARRAY && out.as.a) out.as.a->refs++;
    return out;
}

int ns_value_is_number(const ns_value *v) {
    return v && (v->kind == NS_VAL_NUMBER || v->kind == NS_VAL_INT || v->kind == NS_VAL_FLOAT);
}

double ns_value_number(const ns_value *v) {
    if (!v) return 0;
    if (v->kind == NS_VAL_INT) return (double)v->as.i;
    if (v->kind == NS_VAL_FLOAT || v->kind == NS_VAL_NUMBER) return v->as.f;
    return 0;
}

const char *ns_typeof_name(const ns_value *v) {
    if (!v) return "undefined";
    switch (v->kind) {
    case NS_VAL_NUMBER:
    case NS_VAL_INT:
    case NS_VAL_FLOAT:
        return "number";
    case NS_VAL_BOOL:
        return "boolean";
    case NS_VAL_STRING:
        return "string";
    case NS_VAL_ARRAY:
        return "object";
    default:
        return "undefined";
    }
}

const char *ns_dtype_name(ns_dtype t) {
    switch (t) {
    case NS_DT_NUMBER: return "number";
    case NS_DT_INT: return "int";
    case NS_DT_FLOAT: return "float";
    case NS_DT_STRING: return "string";
    case NS_DT_BOOL: return "bool";
    case NS_DT_ARRAY: return "array";
    default: return "undefined";
    }
}

void ns_value_to_text(ns_ctx *ctx, const ns_value *v, char *buf, size_t cap) {
    (void)ctx;
    if (cap == 0) return;
    if (!v) {
        snprintf(buf, cap, "undefined");
        return;
    }
    switch (v->kind) {
    case NS_VAL_NUMBER:
    case NS_VAL_FLOAT:
        ns_js_number_to_string(v->as.f, buf, cap);
        break;
    case NS_VAL_INT:
        snprintf(buf, cap, "%lld", (long long)v->as.i);
        break;
    case NS_VAL_BOOL:
        snprintf(buf, cap, "%s", v->as.b ? "true" : "false");
        break;
    case NS_VAL_STRING:
        snprintf(buf, cap, "%s", v->as.s ? ns_string_data(v->as.s) : "");
        break;
    case NS_VAL_ARRAY:
        snprintf(buf, cap, "object");
        break;
    default:
        snprintf(buf, cap, "undefined");
        break;
    }
}
