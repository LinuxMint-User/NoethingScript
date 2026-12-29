#include "parser.h"

#include <string.h>

static int is_blank(char c) {
    return c == ' ' || c == '\t' || c == '\r' || c == '\v' || c == '\f';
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
    prog->arena = arena;
    prog->name = ns_arena_strdup(arena, name ? name : "");
    prog->lines = NULL;
    prog->line_count = 0;
    prog->stmt_count = 0;

    len = strlen(src);
    nlines = 0;
    if (len > 0) {
        for (i = 0; i < len; i++) {
            if (src[i] == '\n') nlines++;
        }
        if (src[len - 1] != '\n') nlines++;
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
        size_t end = pos;
        size_t s, e;
        while (end < len && src[end] != '\n') end++;
        s = pos;
        e = end;
        while (s < e && is_blank(src[s])) s++;
        while (e > s && is_blank(src[e - 1])) e--;
        prog->lines[i].lineno = (int)i + 1;
        prog->lines[i].text = ns_arena_strndup(arena, src + s, e - s);
        if (!prog->lines[i].text) {
            ns_arena_free(arena);
            return NULL;
        }
        if (e > s) prog->stmt_count++;
        pos = end + 1;
    }
    prog->line_count = nlines;
    return prog;
}

void ns_program_free(ns_program *prog) {
    if (!prog) return;
    ns_arena_free(prog->arena);
}
