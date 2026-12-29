/* M0 骨架单测：arena / i18n / 行解析 / value RC / ctx 生命周期（含分配泄漏检查） */
#include "noething.h"

#include "arena.h"
#include "i18n.h"
#include "parser.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_checks = 0;
static int g_failures = 0;

#define CHECK(cond, name) do { \
    g_checks++; \
    if (!(cond)) { \
        g_failures++; \
        fprintf(stderr, "FAIL: %s (%s:%d)\n", name, __FILE__, __LINE__); \
    } \
} while (0)

typedef struct {
    long live;
    long allocs;
} count_state;

static void *count_alloc(void *user, size_t n) {
    count_state *st = (count_state *)user;
    void *p = malloc(n);
    if (p) {
        st->live++;
        st->allocs++;
    }
    return p;
}

static void count_free(void *user, void *p) {
    count_state *st = (count_state *)user;
    if (p) {
        st->live--;
        free(p);
    }
}

typedef struct {
    int count;
    ns_status last_status;
    int last_line;
} err_capture;

static void capture_error(void *user, ns_status status, int line, const char *message) {
    err_capture *c = (err_capture *)user;
    (void)message;
    c->count++;
    c->last_status = status;
    c->last_line = line;
}

static void test_arena(void) {
    count_state st = {0, 0};
    ns_allocator alloc = {count_alloc, count_free, &st};
    ns_arena *a = ns_arena_new(&alloc);
    char *s1;
    char *s2;
    CHECK(a != NULL, "arena new");
    s1 = ns_arena_strdup(a, "hello");
    s2 = ns_arena_strndup(a, "world!!", 5);
    CHECK(s1 && strcmp(s1, "hello") == 0, "arena strdup");
    CHECK(s2 && strcmp(s2, "world") == 0, "arena strndup");
    ns_arena_free(a);
    CHECK(st.live == 0, "arena no leak");
}

static void test_i18n(void) {
    char buf[512];
    const char *zh = ns_i18n_get(NS_LANG_ZH, "cli_usage");
    const char *en = ns_i18n_get(NS_LANG_EN, "cli_usage");
    CHECK(strcmp(zh, "用法: node noethingScript-Interpreter.js <文件名>") == 0, "i18n zh cli_usage");
    CHECK(strcmp(en, "Usage: node noethingScript-Interpreter.js <filename>") == 0, "i18n en cli_usage");
    CHECK(strcmp(ns_i18n_get(NS_LANG_ZH, "no_such_key_xyz"), "no_such_key_xyz") == 0, "i18n unknown key");

    CHECK(ns_i18n_format(NS_LANG_ZH, "cli_unknown_args", buf, sizeof buf,
                         "args", "-h, -x", NULL) == 0, "i18n format ok");
    CHECK(strstr(buf, "-h, -x") != NULL, "i18n format value");
    CHECK(strstr(buf, "{args}") == NULL, "i18n format placeholder replaced");
    CHECK(ns_i18n_format(NS_LANG_EN, "cli_unknown_args", buf, sizeof buf,
                         "args", "-h", NULL) == 0, "i18n format en ok");
    CHECK(strncmp(buf, "Unknown arguments: -h ", 22) == 0, "i18n format en value");

    CHECK(ns_i18n_format(NS_LANG_ZH, "cli_unknown_args", buf, 8, "args", "x", NULL) == -1, "i18n format truncate");
    CHECK(strlen(buf) == 7, "i18n format truncate nul");
}

static void test_parser(void) {
    const char *src = "line1\n\n  line2  \r\n// c\n";
    ns_allocator alloc;
    ns_program *prog;
    ns_program *empty;

    ns_allocator_default(&alloc);
    prog = ns_program_parse(&alloc, src, "sample.ns");
    CHECK(prog != NULL, "parser ok");
    if (prog) {
        CHECK(prog->line_count == 4, "parser line_count");
        CHECK(prog->stmt_count == 3, "parser stmt_count");
        CHECK(prog->lines[0].lineno == 1 && strcmp(prog->lines[0].text, "line1") == 0, "parser line1");
        CHECK(prog->lines[1].lineno == 2 && prog->lines[1].text[0] == '\0', "parser blank line");
        CHECK(prog->lines[2].lineno == 3 && strcmp(prog->lines[2].text, "line2") == 0, "parser trimmed line2");
        CHECK(prog->lines[3].lineno == 4 && strcmp(prog->lines[3].text, "// c") == 0, "parser comment line");
        CHECK(strcmp(prog->name, "sample.ns") == 0, "parser name");
        ns_program_free(prog);
    }

    empty = ns_program_parse(&alloc, "", "empty.ns");
    CHECK(empty != NULL, "parser empty ok");
    if (empty) {
        CHECK(empty->line_count == 0 && empty->stmt_count == 0, "parser empty counts");
        ns_program_free(empty);
    }
}

static void test_ctx_and_values(void) {
    count_state st = {0, 0};
    err_capture cap = {0, NS_OK, 0};
    ns_config cfg;
    ns_ctx *ctx;
    ns_value s;
    ns_value s2;
    ns_value arr;

    ns_config_default(&cfg);
    cfg.alloc = count_alloc;
    cfg.free = count_free;
    cfg.alloc_user = &st;
    cfg.error = capture_error;
    cfg.io_user = &cap;

    ctx = ns_create(&cfg);
    CHECK(ctx != NULL, "ctx create");
    if (!ctx) return;
    CHECK(ns_get_lang(ctx) == NS_LANG_ZH && ns_get_debug(ctx) == 0, "ctx defaults");
    ns_set_lang(ctx, NS_LANG_EN);
    ns_set_debug(ctx, 2);
    CHECK(ns_get_lang(ctx) == NS_LANG_EN && ns_get_debug(ctx) == 2, "ctx setters");

    /* 空程序可跑：无错误回调、无输出 */
    CHECK(ns_load_source(ctx, "", "empty.ns") == NS_OK, "load empty source");
    CHECK(ns_run(ctx) == NS_OK, "run empty program");
    CHECK(cap.count == 0, "empty program no error");

    /* 非空程序：M0 报未实现（占位，M1 接入执行引擎） */
    CHECK(ns_load_source(ctx, "\nprint 1\n", "x.ns") == NS_OK, "load non-empty source");
    CHECK(ns_run(ctx) == NS_ERR_UNIMPLEMENTED, "run non-empty returns unimplemented");
    CHECK(cap.count == 1 && cap.last_status == NS_ERR_UNIMPLEMENTED && cap.last_line == 2, "error callback line 2");

    /* string RC：retain/release 平衡后对象释放（由分配计数验证无泄漏） */
    s = ns_value_string(ctx, "\xE4\xBD\xA0\xE5\xA5\xBD");
    CHECK(s.kind == NS_VAL_STRING && s.as.s != NULL, "string value created");
    CHECK(ns_string_len(s.as.s) == 6, "string byte length");
    CHECK(strcmp(ns_string_data(s.as.s), "\xE4\xBD\xA0\xE5\xA5\xBD") == 0, "string data");
    s2 = s;
    ns_retain(&s2);
    ns_release(&s);
    CHECK(s.kind == NS_VAL_UNDEFINED && s2.kind == NS_VAL_STRING, "release after retain keeps object");
    ns_release(&s2);
    CHECK(s2.kind == NS_VAL_UNDEFINED, "release clears value");

    s = ns_value_string_n(ctx, "abcdef", 3);
    CHECK(s.kind == NS_VAL_STRING && ns_string_len(s.as.s) == 3 &&
          strcmp(ns_string_data(s.as.s), "abc") == 0, "string_n");
    ns_release(&s);

    arr = ns_value_array_empty(ctx);
    CHECK(arr.kind == NS_VAL_ARRAY && arr.as.a != NULL, "array value created");
    ns_release(&arr);

    /* 嵌入接口骨架：未实现返回 */
    CHECK(ns_call(ctx, "foo", NULL, 0, NULL) == NS_ERR_UNIMPLEMENTED, "ns_call skeleton");

    ns_destroy(ctx);
    CHECK(st.live == 0, "ctx + values no leak");
}

int main(void) {
    test_arena();
    test_i18n();
    test_parser();
    test_ctx_and_values();
    printf("test_core: %d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
