/* arena / allocator（解析期分配器，C-021） */
#ifndef NS_ARENA_H
#define NS_ARENA_H

#include <stddef.h>

typedef struct ns_allocator {
    void *(*alloc)(void *user, size_t size);
    void (*free)(void *user, void *ptr);
    void *user;
} ns_allocator;

/* 默认分配器：malloc/free */
void ns_allocator_default(ns_allocator *a);
void *ns_alloc_mem(const ns_allocator *a, size_t size);
void ns_free_mem(const ns_allocator *a, void *ptr);

typedef struct ns_arena ns_arena;

ns_arena *ns_arena_new(const ns_allocator *alloc);
void *ns_arena_alloc(ns_arena *a, size_t size);
char *ns_arena_strdup(ns_arena *a, const char *s);
char *ns_arena_strndup(ns_arena *a, const char *s, size_t n);
void ns_arena_free(ns_arena *a);

#endif /* NS_ARENA_H */
