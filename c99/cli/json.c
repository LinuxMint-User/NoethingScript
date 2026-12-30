#include "json.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct jx_val {
    jx_kind kind;
    union {
        int b;
        double num;
        struct {
            char *data;
            size_t len;
        } str;
        struct {
            jx_val **items;
            size_t len;
        } arr;
        struct {
            char **keys;
            jx_val **vals;
            size_t len;
        } obj;
    } as;
};

typedef struct {
    const char *s;
    size_t len;
    size_t pos;
    char *err;
    size_t errcap;
    int failed;
    int depth;
} jx_parser;

static void jx_fail(jx_parser *p, const char *msg) {
    if (!p->failed) {
        p->failed = 1;
        if (p->err && p->errcap > 0)
            snprintf(p->err, p->errcap, "%s in JSON at position %lu", msg, (unsigned long)p->pos);
    }
}

static jx_val *jx_new(jx_kind k) {
    jx_val *v = (jx_val *)calloc(1, sizeof(jx_val));
    if (v) v->kind = k;
    return v;
}

void jx_free(jx_val *v) {
    size_t i;
    if (!v) return;
    switch (v->kind) {
    case JX_STR:
        free(v->as.str.data);
        break;
    case JX_ARR:
        for (i = 0; i < v->as.arr.len; i++) jx_free(v->as.arr.items[i]);
        free(v->as.arr.items);
        break;
    case JX_OBJ:
        for (i = 0; i < v->as.obj.len; i++) {
            free(v->as.obj.keys[i]);
            jx_free(v->as.obj.vals[i]);
        }
        free(v->as.obj.keys);
        free(v->as.obj.vals);
        break;
    default:
        break;
    }
    free(v);
}

jx_kind jx_kind_of(const jx_val *v) { return v ? v->kind : JX_NULL; }

const jx_val *jx_obj_get(const jx_val *v, const char *key) {
    size_t i;
    if (!v || v->kind != JX_OBJ || !key) return NULL;
    for (i = 0; i < v->as.obj.len; i++) {
        if (strcmp(v->as.obj.keys[i], key) == 0) return v->as.obj.vals[i];
    }
    return NULL;
}

size_t jx_arr_len(const jx_val *v) { return (v && v->kind == JX_ARR) ? v->as.arr.len : 0; }

const jx_val *jx_arr_get(const jx_val *v, size_t i) {
    if (!v || v->kind != JX_ARR || i >= v->as.arr.len) return NULL;
    return v->as.arr.items[i];
}

const char *jx_str(const jx_val *v) {
    return (v && v->kind == JX_STR) ? v->as.str.data : NULL;
}

int jx_bool(const jx_val *v) { return (v && v->kind == JX_BOOL) ? v->as.b : 0; }

double jx_num(const jx_val *v) { return (v && v->kind == JX_NUM) ? v->as.num : 0.0; }

static void jx_skip_ws(jx_parser *p) {
    while (p->pos < p->len) {
        char c = p->s[p->pos];
        if (c == ' ' || c == '\t' || c == '\n' || c == '\r') p->pos++;
        else break;
    }
}

static int jx_hex4(const char *s, unsigned *out) {
    unsigned v = 0;
    int i;
    for (i = 0; i < 4; i++) {
        char c = s[i];
        v <<= 4;
        if (c >= '0' && c <= '9') v |= (unsigned)(c - '0');
        else if (c >= 'a' && c <= 'f') v |= (unsigned)(c - 'a' + 10);
        else if (c >= 'A' && c <= 'F') v |= (unsigned)(c - 'A' + 10);
        else return 0;
    }
    *out = v;
    return 1;
}

/* JSON 字符串 → UTF-8（含代理对合并） */
static char *jx_parse_string_raw(jx_parser *p, size_t *out_len) {
    size_t cap = 32, len = 0;
    char *buf;
    if (p->pos >= p->len || p->s[p->pos] != '"') {
        jx_fail(p, "Unexpected token");
        return NULL;
    }
    p->pos++;
    buf = (char *)malloc(cap);
    if (!buf) {
        jx_fail(p, "out of memory");
        return NULL;
    }
    while (p->pos < p->len) {
        unsigned char c = (unsigned char)p->s[p->pos];
        if (c == '"') {
            p->pos++;
            buf[len] = '\0';
            *out_len = len;
            return buf;
        }
        if (c < 0x20) {
            jx_fail(p, "Unexpected token");
            free(buf);
            return NULL;
        }
        if (c == '\\') {
            unsigned cp;
            char tmp[4];
            size_t tn = 0, k;
            p->pos++;
            if (p->pos >= p->len) {
                jx_fail(p, "Unterminated string");
                free(buf);
                return NULL;
            }
            {
                char e = p->s[p->pos++];
                switch (e) {
                case '"': tmp[0] = '"'; tn = 1; break;
                case '\\': tmp[0] = '\\'; tn = 1; break;
                case '/': tmp[0] = '/'; tn = 1; break;
                case 'b': tmp[0] = '\b'; tn = 1; break;
                case 'f': tmp[0] = '\f'; tn = 1; break;
                case 'n': tmp[0] = '\n'; tn = 1; break;
                case 'r': tmp[0] = '\r'; tn = 1; break;
                case 't': tmp[0] = '\t'; tn = 1; break;
                case 'u': {
                    unsigned hi;
                    if (p->pos + 4 > p->len || !jx_hex4(p->s + p->pos, &hi)) {
                        jx_fail(p, "Bad Unicode escape");
                        free(buf);
                        return NULL;
                    }
                    p->pos += 4;
                    cp = hi;
                    if (hi >= 0xD800 && hi <= 0xDBFF && p->pos + 6 <= p->len &&
                        p->s[p->pos] == '\\' && p->s[p->pos + 1] == 'u') {
                        unsigned lo;
                        if (jx_hex4(p->s + p->pos + 2, &lo) && lo >= 0xDC00 && lo <= 0xDFFF) {
                            p->pos += 6;
                            cp = 0x10000 + ((hi - 0xD800) << 10) + (lo - 0xDC00);
                        }
                    }
                    if (cp < 0x80) {
                        tmp[0] = (char)cp;
                        tn = 1;
                    } else if (cp < 0x800) {
                        tmp[0] = (char)(0xC0 | (cp >> 6));
                        tmp[1] = (char)(0x80 | (cp & 0x3F));
                        tn = 2;
                    } else if (cp < 0x10000) {
                        tmp[0] = (char)(0xE0 | (cp >> 12));
                        tmp[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
                        tmp[2] = (char)(0x80 | (cp & 0x3F));
                        tn = 3;
                    } else {
                        tmp[0] = (char)(0xF0 | (cp >> 18));
                        tmp[1] = (char)(0x80 | ((cp >> 12) & 0x3F));
                        tmp[2] = (char)(0x80 | ((cp >> 6) & 0x3F));
                        tmp[3] = (char)(0x80 | (cp & 0x3F));
                        tn = 4;
                    }
                    break;
                }
                default:
                    jx_fail(p, "Bad escaped character");
                    free(buf);
                    return NULL;
                }
            }
            if (len + tn + 1 > cap) {
                size_t ncap = (len + tn + 1) * 2;
                char *nb = (char *)realloc(buf, ncap);
                if (!nb) {
                    free(buf);
                    jx_fail(p, "out of memory");
                    return NULL;
                }
                buf = nb;
                cap = ncap;
            }
            for (k = 0; k < tn; k++) buf[len++] = tmp[k];
        } else {
            if (len + 2 > cap) {
                size_t ncap = cap * 2;
                char *nb = (char *)realloc(buf, ncap);
                if (!nb) {
                    free(buf);
                    jx_fail(p, "out of memory");
                    return NULL;
                }
                buf = nb;
                cap = ncap;
            }
            buf[len++] = (char)c;
            p->pos++;
        }
    }
    jx_fail(p, "Unterminated string");
    free(buf);
    return NULL;
}

static jx_val *jx_parse_value(jx_parser *p);

static jx_val *jx_parse_number(jx_parser *p) {
    size_t start = p->pos;
    char *end = NULL;
    double d;
    jx_val *v;
    if (p->pos < p->len && p->s[p->pos] == '-') p->pos++;
    if (p->pos >= p->len) {
        jx_fail(p, "Unexpected token");
        return NULL;
    }
    if (p->s[p->pos] == '0') {
        p->pos++;
    } else if (p->s[p->pos] >= '1' && p->s[p->pos] <= '9') {
        while (p->pos < p->len && p->s[p->pos] >= '0' && p->s[p->pos] <= '9') p->pos++;
    } else {
        jx_fail(p, "Unexpected token");
        return NULL;
    }
    if (p->pos < p->len && p->s[p->pos] == '.') {
        size_t frac = p->pos + 1;
        if (frac >= p->len || p->s[frac] < '0' || p->s[frac] > '9') {
            jx_fail(p, "Unexpected token");
            return NULL;
        }
        p->pos = frac + 1;
        while (p->pos < p->len && p->s[p->pos] >= '0' && p->s[p->pos] <= '9') p->pos++;
    }
    if (p->pos < p->len && (p->s[p->pos] == 'e' || p->s[p->pos] == 'E')) {
        size_t e = p->pos + 1;
        if (e < p->len && (p->s[e] == '+' || p->s[e] == '-')) e++;
        if (e >= p->len || p->s[e] < '0' || p->s[e] > '9') {
            jx_fail(p, "Unexpected token");
            return NULL;
        }
        p->pos = e + 1;
        while (p->pos < p->len && p->s[p->pos] >= '0' && p->s[p->pos] <= '9') p->pos++;
    }
    {
        char tmp[64];
        size_t n = p->pos - start;
        if (n >= sizeof tmp) {
            jx_fail(p, "Unexpected token");
            return NULL;
        }
        memcpy(tmp, p->s + start, n);
        tmp[n] = '\0';
        errno = 0;
        d = strtod(tmp, &end);
        if (!end || *end != '\0') {
            jx_fail(p, "Unexpected token");
            return NULL;
        }
    }
    v = jx_new(JX_NUM);
    if (!v) {
        jx_fail(p, "out of memory");
        return NULL;
    }
    v->as.num = d;
    return v;
}

static jx_val *jx_parse_array(jx_parser *p) {
    jx_val *arr;
    size_t cap = 0;
    p->pos++; /* '[' */
    arr = jx_new(JX_ARR);
    if (!arr) {
        jx_fail(p, "out of memory");
        return NULL;
    }
    jx_skip_ws(p);
    if (p->pos < p->len && p->s[p->pos] == ']') {
        p->pos++;
        return arr;
    }
    while (p->pos < p->len) {
        jx_val *item;
        jx_skip_ws(p);
        item = jx_parse_value(p);
        if (!item) {
            jx_free(arr);
            return NULL;
        }
        if (arr->as.arr.len >= cap) {
            size_t ncap = cap == 0 ? 4 : cap * 2;
            jx_val **ni = (jx_val **)realloc(arr->as.arr.items, ncap * sizeof(jx_val *));
            if (!ni) {
                jx_free(item);
                jx_free(arr);
                jx_fail(p, "out of memory");
                return NULL;
            }
            arr->as.arr.items = ni;
            cap = ncap;
        }
        arr->as.arr.items[arr->as.arr.len++] = item;
        jx_skip_ws(p);
        if (p->pos < p->len && p->s[p->pos] == ',') {
            p->pos++;
            continue;
        }
        if (p->pos < p->len && p->s[p->pos] == ']') {
            p->pos++;
            return arr;
        }
        jx_fail(p, "Unexpected token");
        jx_free(arr);
        return NULL;
    }
    jx_fail(p, "Unterminated array");
    jx_free(arr);
    return NULL;
}

static jx_val *jx_parse_object(jx_parser *p) {
    jx_val *obj;
    size_t cap = 0;
    p->pos++; /* '{' */
    obj = jx_new(JX_OBJ);
    if (!obj) {
        jx_fail(p, "out of memory");
        return NULL;
    }
    jx_skip_ws(p);
    if (p->pos < p->len && p->s[p->pos] == '}') {
        p->pos++;
        return obj;
    }
    while (p->pos < p->len) {
        size_t klen = 0;
        char *key;
        jx_val *val;
        jx_skip_ws(p);
        key = jx_parse_string_raw(p, &klen);
        if (!key) {
            jx_free(obj);
            return NULL;
        }
        jx_skip_ws(p);
        if (p->pos >= p->len || p->s[p->pos] != ':') {
            free(key);
            jx_fail(p, "Unexpected token");
            jx_free(obj);
            return NULL;
        }
        p->pos++;
        jx_skip_ws(p);
        val = jx_parse_value(p);
        if (!val) {
            free(key);
            jx_free(obj);
            return NULL;
        }
        /* 重复键：后者覆盖前者（对齐 JSON.parse） */
        {
            size_t i;
            int replaced = 0;
            for (i = 0; i < obj->as.obj.len; i++) {
                if (strcmp(obj->as.obj.keys[i], key) == 0) {
                    jx_free(obj->as.obj.vals[i]);
                    obj->as.obj.vals[i] = val;
                    free(key);
                    replaced = 1;
                    break;
                }
            }
            if (!replaced) {
                if (obj->as.obj.len >= cap) {
                    size_t ncap = cap == 0 ? 4 : cap * 2;
                    char **nk = (char **)realloc(obj->as.obj.keys, ncap * sizeof(char *));
                    jx_val **nv;
                    if (!nk) {
                        free(key);
                        jx_free(val);
                        jx_fail(p, "out of memory");
                        jx_free(obj);
                        return NULL;
                    }
                    obj->as.obj.keys = nk;
                    nv = (jx_val **)realloc(obj->as.obj.vals, ncap * sizeof(jx_val *));
                    if (!nv) {
                        free(key);
                        jx_free(val);
                        jx_fail(p, "out of memory");
                        jx_free(obj);
                        return NULL;
                    }
                    obj->as.obj.vals = nv;
                    cap = ncap;
                }
                obj->as.obj.keys[obj->as.obj.len] = key;
                obj->as.obj.vals[obj->as.obj.len] = val;
                obj->as.obj.len++;
            }
        }
        jx_skip_ws(p);
        if (p->pos < p->len && p->s[p->pos] == ',') {
            p->pos++;
            continue;
        }
        if (p->pos < p->len && p->s[p->pos] == '}') {
            p->pos++;
            return obj;
        }
        jx_fail(p, "Unexpected token");
        jx_free(obj);
        return NULL;
    }
    jx_fail(p, "Unterminated object");
    jx_free(obj);
    return NULL;
}

static jx_val *jx_parse_value(jx_parser *p) {
    char c;
    jx_val *v;
    jx_skip_ws(p);
    if (p->pos >= p->len) {
        jx_fail(p, "Unexpected end of JSON input");
        return NULL;
    }
    if (p->depth >= 256) {
        jx_fail(p, "Unexpected token");
        return NULL;
    }
    c = p->s[p->pos];
    if (c == '{') {
        p->depth++;
        v = jx_parse_object(p);
        p->depth--;
        return v;
    }
    if (c == '[') {
        p->depth++;
        v = jx_parse_array(p);
        p->depth--;
        return v;
    }
    if (c == '"') {
        size_t slen = 0;
        char *s = jx_parse_string_raw(p, &slen);
        if (!s) return NULL;
        v = jx_new(JX_STR);
        if (!v) {
            free(s);
            jx_fail(p, "out of memory");
            return NULL;
        }
        v->as.str.data = s;
        v->as.str.len = slen;
        return v;
    }
    if (c == 't' && p->pos + 4 <= p->len && memcmp(p->s + p->pos, "true", 4) == 0) {
        p->pos += 4;
        v = jx_new(JX_BOOL);
        if (v) v->as.b = 1;
        return v;
    }
    if (c == 'f' && p->pos + 5 <= p->len && memcmp(p->s + p->pos, "false", 5) == 0) {
        p->pos += 5;
        v = jx_new(JX_BOOL);
        if (v) v->as.b = 0;
        return v;
    }
    if (c == 'n' && p->pos + 4 <= p->len && memcmp(p->s + p->pos, "null", 4) == 0) {
        p->pos += 4;
        v = jx_new(JX_NULL);
        return v;
    }
    if (c == '-' || (c >= '0' && c <= '9')) return jx_parse_number(p);
    jx_fail(p, "Unexpected token");
    return NULL;
}

jx_val *jx_parse(const char *text, size_t len, char *err, size_t errcap) {
    jx_parser p;
    jx_val *root;
    if (!text) {
        if (err && errcap > 0) snprintf(err, errcap, "Unexpected end of JSON input");
        return NULL;
    }
    memset(&p, 0, sizeof p);
    p.s = text;
    p.len = len;
    p.err = err;
    p.errcap = errcap;
    root = jx_parse_value(&p);
    if (!root) return NULL;
    jx_skip_ws(&p);
    if (p.pos != p.len) {
        jx_fail(&p, "Unexpected token");
        jx_free(root);
        return NULL;
    }
    return root;
}
