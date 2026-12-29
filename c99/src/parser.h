/* 行解析框架（M0 骨架：拆行 + 去首尾空白；语义解析在 M1 展开） */
#ifndef NS_PARSER_H
#define NS_PARSER_H

#include "arena.h"

#include <stddef.h>

typedef struct ns_source_line {
    int lineno;  /* 1-based 行号 */
    char *text;  /* 去掉首尾空白后的行文本（arena 拥有） */
} ns_source_line;

typedef struct ns_program {
    ns_arena *arena;
    char *name;
    ns_source_line *lines;
    size_t line_count;
    size_t stmt_count; /* 非空行数（M0 仅按空白裁剪判断） */
} ns_program;

ns_program *ns_program_parse(const ns_allocator *alloc, const char *src, const char *name);
void ns_program_free(ns_program *prog);

#endif /* NS_PARSER_H */
