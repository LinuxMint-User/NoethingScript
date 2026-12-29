#include "arena.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define NS_ARENA_ALIGN ((size_t)16)
#define NS_ARENA_BLOCK_DEFAULT ((size_t)4096)

static void *default_alloc(void *user, size_t size) {
    (void)user;
    return malloc(size);
}

static void default_free(void *user, void *ptr) {
    (void)user;
    free(ptr);
}

void ns_allocator_default(ns_allocator *a) {
    a->alloc = default_alloc;
    a->free = default_free;
    a->user = NULL;
}

void *ns_alloc_mem(const ns_allocator *a, size_t size) {
    return a->alloc(a->user, size);
}

void ns_free_mem(const ns_allocator *a, void *ptr) {
    if (ptr) a->free(a->user, ptr);
}

typedef struct ns_arena_block {
    struct ns_arena_block *next;
    void *raw;               /* alloc 返回的原始块，释放用 */
    unsigned char *data;     /* 对齐后的可用区起点 */
    size_t used;
    size_t cap;
} ns_arena_block;

struct ns_arena {
    ns_allocator alloc;
    ns_arena_block *head;
};

static size_t align_up(size_t n) {
    return (n + (NS_ARENA_ALIGN - 1)) & ~(NS_ARENA_ALIGN - 1);
}

static ns_arena_block *arena_new_block(ns_arena *a, size_t min_size) {
    size_t cap = min_size > NS_ARENA_BLOCK_DEFAULT ? min_size : NS_ARENA_BLOCK_DEFAULT;
    size_t total = sizeof(ns_arena_block) + NS_ARENA_ALIGN + cap;
    void *raw = ns_alloc_mem(&a->alloc, total);
    ns_arena_block *b;
    if (!raw) return NULL;
    b = (ns_arena_block *)raw;
    b->raw = raw;
    b->next = a->head;
    b->data = (unsigned char *)raw + sizeof(ns_arena_block);
    b->data = (unsigned char *)(((uintptr_t)b->data + (NS_ARENA_ALIGN - 1)) & ~(uintptr_t)(NS_ARENA_ALIGN - 1));
    b->used = 0;
    b->cap = cap;
    a->head = b;
    return b;
}

ns_arena *ns_arena_new(const ns_allocator *alloc) {
    ns_arena *a;
    void *raw;
    if (!alloc) {
        ns_allocator def;
        ns_allocator_default(&def);
        return ns_arena_new(&def);
    }
    raw = ns_alloc_mem(alloc, sizeof(ns_arena));
    if (!raw) return NULL;
    a = (ns_arena *)raw;
    a->alloc = *alloc;
    a->head = NULL;
    return a;
}

void *ns_arena_alloc(ns_arena *a, size_t size) {
    size_t need;
    ns_arena_block *b;
    if (!a) return NULL;
    if (size == 0) size = 1;
    need = align_up(size);
    b = a->head;
    if (!b || b->used + need > b->cap) {
        b = arena_new_block(a, need);
        if (!b) return NULL;
    }
    {
        void *p = b->data + b->used;
        b->used += need;
        memset(p, 0, size);
        return p;
    }
}

char *ns_arena_strndup(ns_arena *a, const char *s, size_t n) {
    char *p;
    if (!s) return NULL;
    p = (char *)ns_arena_alloc(a, n + 1);
    if (!p) return NULL;
    memcpy(p, s, n);
    p[n] = '\0';
    return p;
}

char *ns_arena_strdup(ns_arena *a, const char *s) {
    if (!s) return NULL;
    return ns_arena_strndup(a, s, strlen(s));
}

void ns_arena_free(ns_arena *a) {
    ns_arena_block *b;
    ns_allocator alloc;
    if (!a) return;
    alloc = a->alloc;
    b = a->head;
    while (b) {
        ns_arena_block *next = b->next;
        ns_free_mem(&alloc, b->raw);
        b = next;
    }
    ns_free_mem(&alloc, a);
}
