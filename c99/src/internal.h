/* 内部共享声明（不进公共头） */
#ifndef NS_INTERNAL_H
#define NS_INTERNAL_H

#include "noething.h"
#include "arena.h"

/* interp.c：取 ctx 的分配器（value.c 创建引用计数对象用） */
const ns_allocator *ns_ctx_allocator(const ns_ctx *ctx);

#endif /* NS_INTERNAL_H */
