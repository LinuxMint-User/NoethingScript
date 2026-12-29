/* 行解析（M1）：拆行 + 去首尾空白 + 行分类（对齐 TS classifyLine）+ 标签扫描 */
#ifndef NS_PARSER_H
#define NS_PARSER_H

#include "arena.h"

#include <stddef.h>

typedef enum ns_stmt_type {
    NS_STMT_OP = 0,
    NS_STMT_GLOBAL,
    NS_STMT_LOCAL,
    NS_STMT_CALL,
    NS_STMT_RETURN,
    NS_STMT_JUMP,
    NS_STMT_PRINT,
    NS_STMT_IF,
    NS_STMT_ELSE,
    NS_STMT_ENDIF,
    NS_STMT_WHILE,
    NS_STMT_ENDWHL,
    NS_STMT_FOR,
    NS_STMT_ENDFOR,
    NS_STMT_BREAK,
    NS_STMT_CONTINUE,
    NS_STMT_TRY,
    NS_STMT_CATCH,
    NS_STMT_ENDTRY,
    NS_STMT_ASSERT,
    NS_STMT_ENDASRT,
    NS_STMT_SWITCH,
    NS_STMT_CASE,
    NS_STMT_DEFAULT,
    NS_STMT_ENDSWC,
    NS_STMT_PURGE,
    NS_STMT_END_TAG,
    NS_STMT_MODULES,
    NS_STMT_ENDMODULES,
    NS_STMT_USE,
    NS_STMT_CMDARGS,
    NS_STMT_ENDCMDARGS,
    NS_STMT_PARAM,
    NS_STMT_AUTOINIT,
    NS_STMT_ENDAUTOINIT,
    NS_STMT_CONST_PREFIX_ERROR
} ns_stmt_type;

typedef struct ns_source_line {
    int lineno;             /* 1-based 行号 */
    char *text;             /* 去掉首尾空白后的行文本（arena 拥有） */
    int is_empty;
    int is_comment;
    int is_end_tag;
    ns_stmt_type stmt;
    char *params;           /* 归一化参数（空白折叠为单空格；arena 拥有，恒非 NULL） */
} ns_source_line;

typedef struct ns_tag {
    char *name;             /* arena 拥有 */
    size_t line;            /* 0-based 行索引 */
} ns_tag;

typedef struct ns_program {
    ns_arena *arena;
    char *name;
    ns_source_line *lines;
    size_t line_count;
    size_t stmt_count;      /* 非空行数 */
    ns_tag *tags;
    size_t tag_count;
} ns_program;

ns_program *ns_program_parse(const ns_allocator *alloc, const char *src, const char *name);
void ns_program_free(ns_program *prog);

/* 参数辅助（interp/expr 共用） */
int ns_is_ws(char c);
char *ns_str_trim_dup(const ns_allocator *alloc, const char *s, size_t n);
int ns_line_is_ws(const char *s);
int ns_str_starts_with_ci(const char *s, const char *prefix); /* ASCII 大小写不敏感 */
int ns_line_is_func_def(const char *line);

#endif /* NS_PARSER_H */
