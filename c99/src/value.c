/* 运行期值对象骨架：ns_value + string/array 引用计数（C-021） */
#include "noething.h"

#include "arena.h"
#include "internal.h"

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
    a->readonly = 0;
    a->elems = NULL;
    v.kind = NS_VAL_ARRAY;
    v.as.a = a;
    return v;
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
