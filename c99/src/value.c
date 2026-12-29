/* 运行期值对象骨架：ns_value + string/array 引用计数（C-021） */
#include "noething.h"

#include "arena.h"
#include "internal.h"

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
