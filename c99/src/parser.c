#include "parser.h"

#include <string.h>

int ns_is_ws(char c) {
    return c == ' ' || c == '\t' || c == '\r' || c == '\v' || c == '\f';
}

int ns_line_is_ws(const char *s) {
    while (*s) {
        if (!ns_is_ws(*s)) return 0;
        s++;
    }
    return 1;
}

char *ns_str_trim_dup(const ns_allocator *alloc, const char *s, size_t n) {
    size_t a = 0, b = n;
    char *out;
    while (a < b && ns_is_ws(s[a])) a++;
    while (b > a && ns_is_ws(s[b - 1])) b--;
    out = (char *)ns_alloc_mem(alloc, (b - a) + 1);
    if (!out) return NULL;
    if (b > a) memcpy(out, s + a, b - a);
    out[b - a] = '\0';
    return out;
}

static void lower_copy(char *dst, size_t cap, const char *s, size_t n) {
    size_t i, lim = n < cap - 1 ? n : cap - 1;
    for (i = 0; i < lim; i++) {
        char c = s[i];
        if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
        dst[i] = c;
    }
    dst[lim] = '\0';
}

int ns_str_starts_with_ci(const char *s, const char *prefix) {
    size_t i;
    for (i = 0; prefix[i]; i++) {
        char a = s[i], b = prefix[i];
        if (a == '\0') return 0;
        if (a >= 'A' && a <= 'Z') a = (char)(a - 'A' + 'a');
        if (b >= 'A' && b <= 'Z') b = (char)(b - 'A' + 'a');
        if (a != b) return 0;
    }
    return 1;
}

static const char *const KEYWORDS[] = {
    "global", "local", "const", "call", "return", "jump", "print",
    "if", "else", "endif", "while", "endwhl", "for", "endfor",
    "break", "continue", "try", "catch", "endtry", "assert", "endasrt",
    "switch", "case", "default", "endswc", "purge", ":end",
    "modules", "endmodules", "use", "cmdargs", "endcmdargs", "param",
    "autoinit", "endautoinit",
    NULL
};

static int is_keyword(const char *lower) {
    int i;
    for (i = 0; KEYWORDS[i]; i++) {
        if (strcmp(lower, KEYWORDS[i]) == 0) return 1;
    }
    return 0;
}

static void classify_line(const char *content, ns_stmt_type *out_type, char **out_params,
                          ns_arena *arena) {
    const char *sp = strchr(content, ' ');
    size_t first_len = sp ? (size_t)(sp - content) : strlen(content);
    char first[64];
    char p0[64], p1[64];
    size_t nparts;
    const char *rest;

    lower_copy(first, sizeof first, content, first_len);
    if (!is_keyword(first)) {
        *out_type = NS_STMT_OP;
        *out_params = ns_arena_strdup(arena, "");
        return;
    }

    /* 归一化参数：split(/\s+/) 后 join(' ')；行文本可能较长，动态分配保证不截断 */
    {
        size_t cap = strlen(content) + 2;
        char *dyn = (char *)ns_arena_alloc(arena, cap);
        if (!dyn) {
            *out_type = NS_STMT_OP;
            *out_params = ns_arena_strdup(arena, "");
            return;
        }
        rest = content;
        {
            /* 统计 token 数并写入动态缓冲 */
            const char *q = rest;
            size_t pos = 0, cnt = 0;
            while (*q) {
                const char *start;
                size_t len;
                while (*q && ns_is_ws(*q)) q++;
                if (!*q) break;
                start = q;
                while (*q && !ns_is_ws(*q)) q++;
                len = (size_t)(q - start);
                if (cnt > 0) dyn[pos++] = ' ';
                memcpy(dyn + pos, start, len);
                pos += len;
                cnt++;
            }
            dyn[pos] = '\0';
        }
        /* 拆 p0/p1（仅取前两个 token 用于 const 判定） */
        {
            const char *q = dyn;
            size_t cnt = 0;
            p0[0] = '\0';
            p1[0] = '\0';
            while (*q) {
                const char *start;
                size_t len;
                while (*q && ns_is_ws(*q)) q++;
                if (!*q) break;
                start = q;
                while (*q && !ns_is_ws(*q)) q++;
                len = (size_t)(q - start);
                if (cnt == 0) lower_copy(p0, sizeof p0, start, len);
                else if (cnt == 1) lower_copy(p1, sizeof p1, start, len);
                cnt++;
            }
            nparts = cnt;
        }
        /* 参数 = 去掉首个 token 后的剩余部分 */
        {
            const char *q = dyn;
            while (*q && !ns_is_ws(*q)) q++;
            while (*q && ns_is_ws(*q)) q++;
            *out_params = ns_arena_strdup(arena, q);
        }
    }

    if (strcmp(p0, "global") == 0) *out_type = NS_STMT_GLOBAL;
    else if (strcmp(p0, "local") == 0) *out_type = NS_STMT_LOCAL;
    else if (strcmp(p0, "call") == 0) *out_type = NS_STMT_CALL;
    else if (strcmp(p0, "return") == 0) *out_type = NS_STMT_RETURN;
    else if (strcmp(p0, "jump") == 0) *out_type = NS_STMT_JUMP;
    else if (strcmp(p0, "print") == 0) *out_type = NS_STMT_PRINT;
    else if (strcmp(p0, "if") == 0) *out_type = NS_STMT_IF;
    else if (strcmp(p0, "else") == 0) *out_type = NS_STMT_ELSE;
    else if (strcmp(p0, "endif") == 0) *out_type = NS_STMT_ENDIF;
    else if (strcmp(p0, "while") == 0) *out_type = NS_STMT_WHILE;
    else if (strcmp(p0, "endwhl") == 0) *out_type = NS_STMT_ENDWHL;
    else if (strcmp(p0, "for") == 0) *out_type = NS_STMT_FOR;
    else if (strcmp(p0, "endfor") == 0) *out_type = NS_STMT_ENDFOR;
    else if (strcmp(p0, "break") == 0) *out_type = NS_STMT_BREAK;
    else if (strcmp(p0, "continue") == 0) *out_type = NS_STMT_CONTINUE;
    else if (strcmp(p0, "try") == 0) *out_type = NS_STMT_TRY;
    else if (strcmp(p0, "catch") == 0) *out_type = NS_STMT_CATCH;
    else if (strcmp(p0, "endtry") == 0) *out_type = NS_STMT_ENDTRY;
    else if (strcmp(p0, "assert") == 0) *out_type = NS_STMT_ASSERT;
    else if (strcmp(p0, "endasrt") == 0) *out_type = NS_STMT_ENDASRT;
    else if (strcmp(p0, "switch") == 0) *out_type = NS_STMT_SWITCH;
    else if (strcmp(p0, "case") == 0) *out_type = NS_STMT_CASE;
    else if (strcmp(p0, "default") == 0) *out_type = NS_STMT_DEFAULT;
    else if (strcmp(p0, "endswc") == 0) *out_type = NS_STMT_ENDSWC;
    else if (strcmp(p0, "purge") == 0) *out_type = NS_STMT_PURGE;
    else if (strcmp(p0, ":end") == 0) *out_type = NS_STMT_END_TAG;
    else if (strcmp(p0, "modules") == 0) *out_type = NS_STMT_MODULES;
    else if (strcmp(p0, "endmodules") == 0) *out_type = NS_STMT_ENDMODULES;
    else if (strcmp(p0, "use") == 0) *out_type = NS_STMT_USE;
    else if (strcmp(p0, "cmdargs") == 0) *out_type = NS_STMT_CMDARGS;
    else if (strcmp(p0, "endcmdargs") == 0) *out_type = NS_STMT_ENDCMDARGS;
    else if (strcmp(p0, "param") == 0) *out_type = NS_STMT_PARAM;
    else if (strcmp(p0, "autoinit") == 0) *out_type = NS_STMT_AUTOINIT;
    else if (strcmp(p0, "endautoinit") == 0) *out_type = NS_STMT_ENDAUTOINIT;
    else if (strcmp(p0, "const") == 0) {
        if (nparts > 1 && (strcmp(p1, "global") == 0 || strcmp(p1, "local") == 0))
            *out_type = NS_STMT_CONST_PREFIX_ERROR;
        else
            *out_type = NS_STMT_OP;
        if (*out_type == NS_STMT_OP) *out_params = ns_arena_strdup(arena, "");
    } else {
        *out_type = NS_STMT_OP;
        *out_params = ns_arena_strdup(arena, "");
    }
    /* endif/endwhl/endfor/break/continue/default/endswc/try/endtry/endasrt/endautoinit 等 params 置空 */
    switch (*out_type) {
    case NS_STMT_ENDIF:
    case NS_STMT_ENDWHL:
    case NS_STMT_ENDFOR:
    case NS_STMT_BREAK:
    case NS_STMT_CONTINUE:
    case NS_STMT_TRY:
    case NS_STMT_ENDTRY:
    case NS_STMT_ENDASRT:
    case NS_STMT_DEFAULT:
    case NS_STMT_ENDSWC:
    case NS_STMT_END_TAG:
    case NS_STMT_MODULES:
    case NS_STMT_ENDMODULES:
    case NS_STMT_CMDARGS:
    case NS_STMT_ENDCMDARGS:
    case NS_STMT_AUTOINIT:
    case NS_STMT_ENDAUTOINIT:
    case NS_STMT_CONST_PREFIX_ERROR:
        *out_params = ns_arena_strdup(arena, "");
        break;
    default:
        break;
    }
}

int ns_line_is_func_def(const char *line) {
    /* 对齐 TS 主循环判定 /^:[a-zA-Z0-9_]+\s*\(.*\)/：不要求行尾是 ')'（函数定义带 -> 返回） */
    size_t i = 1;
    if (line[0] != ':') return 0;
    if (!((line[i] >= 'a' && line[i] <= 'z') || (line[i] >= 'A' && line[i] <= 'Z') ||
          (line[i] >= '0' && line[i] <= '9') || line[i] == '_'))
        return 0;
    while ((line[i] >= 'a' && line[i] <= 'z') || (line[i] >= 'A' && line[i] <= 'Z') ||
           (line[i] >= '0' && line[i] <= '9') || line[i] == '_')
        i++;
    while (ns_is_ws(line[i])) i++;
    if (line[i] != '(') return 0;
    return strchr(line + i, ')') != NULL;
}

static int is_tag_line(const char *line) {
    size_t i = 1;
    if (line[0] != ':') return 0;
    if (!((line[i] >= 'a' && line[i] <= 'z') || (line[i] >= 'A' && line[i] <= 'Z') || line[i] == '_'))
        return 0;
    i++;
    while ((line[i] >= 'a' && line[i] <= 'z') || (line[i] >= 'A' && line[i] <= 'Z') ||
           (line[i] >= '0' && line[i] <= '9') || line[i] == '_')
        i++;
    return line[i] == '\0';
}

ns_program *ns_program_parse(const ns_allocator *alloc, const char *src, const char *name) {
    ns_arena *arena;
    ns_program *prog;
    size_t len, nlines, i, pos;

    if (!src) return NULL;
    arena = ns_arena_new(alloc);
    if (!arena) return NULL;

    prog = (ns_program *)ns_arena_alloc(arena, sizeof *prog);
    if (!prog) {
        ns_arena_free(arena);
        return NULL;
    }
    memset(prog, 0, sizeof *prog);
    prog->arena = arena;
    prog->name = ns_arena_strdup(arena, name ? name : "");

    /* 对齐 TS 的 programLines = code.split('\n')：末尾换行会产生一个空行，空源码为 1 个空行 */
    len = strlen(src);
    nlines = 1;
    for (i = 0; i < len; i++) {
        if (src[i] == '\n') nlines++;
    }
    if (nlines > 0) {
        prog->lines = (ns_source_line *)ns_arena_alloc(arena, sizeof(ns_source_line) * nlines);
        if (!prog->lines || !prog->name) {
            ns_arena_free(arena);
            return NULL;
        }
    }

    pos = 0;
    for (i = 0; i < nlines; i++) {
        size_t end;
        size_t s, e;
        char *trimmed;
        if (pos > len) pos = len;
        end = pos;
        while (end < len && src[end] != '\n') end++;
        s = pos;
        e = end;
        while (s < e && ns_is_ws(src[s])) s++;
        while (e > s && ns_is_ws(src[e - 1])) e--;
        trimmed = ns_arena_strndup(arena, src + s, e - s);
        if (!trimmed) {
            ns_arena_free(arena);
            return NULL;
        }
        prog->lines[i].lineno = (int)i + 1;
        prog->lines[i].text = trimmed;
        prog->lines[i].is_empty = (e == s);
        prog->lines[i].is_comment = (trimmed[0] == '/' && trimmed[1] == '/');
        prog->lines[i].is_end_tag = (strcmp(trimmed, ":end") == 0);
        classify_line(trimmed, &prog->lines[i].stmt, &prog->lines[i].params, arena);
        if (!prog->lines[i].params) {
            ns_arena_free(arena);
            return NULL;
        }
        if (e > s) prog->stmt_count++;
        pos = end + 1;
    }
    prog->line_count = nlines;

    /* 标签扫描（对齐 scanTagsAndFunctions 的标签部分：跳过 /// 多行注释区间） */
    {
        int in_ml = 0;
        size_t tag_count = 0;
        for (i = 0; i < nlines; i++) {
            const char *line = prog->lines[i].text;
            if (strcmp(line, "///") == 0) {
                in_ml = !in_ml;
                continue;
            }
            if (in_ml) continue;
            if (line[0] == '\0') continue;
            if (strcmp(line, ":end") != 0 && is_tag_line(line)) tag_count++;
        }
        if (tag_count > 0) {
            prog->tags = (ns_tag *)ns_arena_alloc(arena, sizeof(ns_tag) * tag_count);
            if (!prog->tags) {
                ns_arena_free(arena);
                return NULL;
            }
        }
        in_ml = 0;
        for (i = 0; i < nlines; i++) {
            const char *line = prog->lines[i].text;
            if (strcmp(line, "///") == 0) {
                in_ml = !in_ml;
                continue;
            }
            if (in_ml) continue;
            if (line[0] == '\0') continue;
            if (strcmp(line, ":end") != 0 && is_tag_line(line)) {
                prog->tags[prog->tag_count].name = ns_arena_strdup(arena, line + 1);
                prog->tags[prog->tag_count].line = i;
                prog->tag_count++;
            }
        }
    }
    return prog;
}

void ns_program_free(ns_program *prog) {
    if (!prog) return;
    ns_arena_free(prog->arena);
}
