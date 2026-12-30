/* 单测：M0 基础（arena / i18n / 解析 / value RC）+ M1 语言核心（声明/表达式/流程控制/print/错误格式）
 * 全部用例带分配泄漏检查（自定义 allocator 统计 live）。 */
#include "noething.h"

#include "arena.h"
#include "caps.h"
#include "i18n.h"
#include "parser.h"

#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#ifndef PATH_MAX
#define PATH_MAX 4096
#endif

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
    char out[8192];
    size_t out_len;
    int err_count;
    ns_status last_status;
    int last_line;
    char last_msg[512];
} capture;

static void capture_output(void *user, const char *text, size_t len) {
    capture *c = (capture *)user;
    size_t room = sizeof c->out - 1 - c->out_len;
    if (len > room) len = room;
    memcpy(c->out + c->out_len, text, len);
    c->out_len += len;
    c->out[c->out_len] = '\0';
}

static void capture_error(void *user, ns_status status, int line, const char *message) {
    capture *c = (capture *)user;
    c->err_count++;
    c->last_status = status;
    c->last_line = line;
    snprintf(c->last_msg, sizeof c->last_msg, "%s", message ? message : "");
}

/* 跑一段脚本，返回 ns_run 状态；out 输出与错误计数写入 cap；live_out 为销毁后残留分配数 */
static ns_status run_script_ext(const char *src, capture *cap, long *live_out,
                                ns_input_fn input_fn, int cmdargc, const char **cmdargv) {
    count_state st = {0, 0};
    ns_config cfg;
    ns_ctx *ctx;
    ns_status rc;

    memset(cap, 0, sizeof *cap);
    ns_config_default(&cfg);
    cfg.alloc = count_alloc;
    cfg.free = count_free;
    cfg.alloc_user = &st;
    cfg.output = capture_output;
    cfg.error = capture_error;
    cfg.io_user = cap;
    cfg.input = input_fn;
    cfg.cmdargc = cmdargc;
    cfg.cmdargv = cmdargv;
    ctx = ns_create(&cfg);
    if (!ctx) return NS_ERR_NOMEM;
    rc = ns_load_source(ctx, src, "test.ns");
    if (rc == NS_OK) rc = ns_run(ctx);
    ns_destroy(ctx);
    if (live_out) *live_out = st.live;
    return rc;
}

static ns_status run_script(const char *src, capture *cap, long *live_out) {
    return run_script_ext(src, cap, live_out, NULL, 0, NULL);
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
        CHECK(prog->line_count == 5, "parser line_count");
        CHECK(prog->stmt_count == 3, "parser stmt_count");
        CHECK(prog->lines[0].lineno == 1 && strcmp(prog->lines[0].text, "line1") == 0, "parser line1");
        CHECK(prog->lines[1].lineno == 2 && prog->lines[1].text[0] == '\0', "parser blank line");
        CHECK(prog->lines[2].lineno == 3 && strcmp(prog->lines[2].text, "line2") == 0, "parser trimmed line2");
        CHECK(prog->lines[3].lineno == 4 && strcmp(prog->lines[3].text, "// c") == 0, "parser comment line");
        CHECK(prog->lines[3].is_comment && !prog->lines[0].is_comment, "parser is_comment");
        CHECK(prog->lines[4].lineno == 5 && prog->lines[4].is_empty, "parser trailing empty line");
        CHECK(prog->lines[0].stmt == NS_STMT_OP, "parser stmt op default");
        CHECK(strcmp(prog->name, "sample.ns") == 0, "parser name");
        ns_program_free(prog);
    }

    empty = ns_program_parse(&alloc, "", "empty.ns");
    CHECK(empty != NULL, "parser empty ok");
    if (empty) {
        CHECK(empty->line_count == 1 && empty->stmt_count == 0 && empty->lines[0].is_empty,
              "parser empty counts");
        ns_program_free(empty);
    }

    /* 行分类与标签 */
    {
        const char *s2 = "global x:int = 1\n:myTag\nif (true)\nprint x\nendif\njump (false) :myTag\n";
        ns_program *p2 = ns_program_parse(&alloc, s2, "cls.ns");
        CHECK(p2 != NULL, "parser classify ok");
        if (p2) {
            CHECK(p2->lines[0].stmt == NS_STMT_GLOBAL && strcmp(p2->lines[0].params, "x:int = 1") == 0,
                  "classify global params");
            CHECK(p2->lines[1].stmt == NS_STMT_OP && p2->tag_count == 1 &&
                  strcmp(p2->tags[0].name, "myTag") == 0 && p2->tags[0].line == 1,
                  "classify tag scan");
            CHECK(p2->lines[2].stmt == NS_STMT_IF, "classify if");
            CHECK(p2->lines[4].stmt == NS_STMT_ENDIF, "classify endif");
            CHECK(p2->lines[5].stmt == NS_STMT_JUMP && strcmp(p2->lines[5].params, "(false) :myTag") == 0,
                  "classify jump");
            ns_program_free(p2);
        }
    }
}

static void test_ctx_and_values(void) {
    count_state st = {0, 0};
    capture sink;
    ns_config cfg;
    ns_ctx *ctx;
    ns_value s;
    ns_value s2;
    ns_value arr;

    memset(&sink, 0, sizeof sink);
    ns_config_default(&cfg);
    cfg.alloc = count_alloc;
    cfg.free = count_free;
    cfg.alloc_user = &st;
    cfg.output = capture_output;
    cfg.io_user = &sink;

    ctx = ns_create(&cfg);
    CHECK(ctx != NULL, "ctx create");
    if (!ctx) return;
    CHECK(ns_get_lang(ctx) == NS_LANG_ZH && ns_get_debug(ctx) == 0, "ctx defaults");
    ns_set_lang(ctx, NS_LANG_EN);
    ns_set_debug(ctx, 2);
    CHECK(ns_get_lang(ctx) == NS_LANG_EN && ns_get_debug(ctx) == 2, "ctx setters");

    /* 空程序可跑 */
    CHECK(ns_load_source(ctx, "", "empty.ns") == NS_OK, "load empty source");
    CHECK(ns_run(ctx) == NS_OK, "run empty program");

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

    /* 空程序运行后函数表为空：未知函数返回 NS_ERR_REFERENCE */
    CHECK(ns_call(ctx, "foo", NULL, 0, NULL) == NS_ERR_REFERENCE, "ns_call unknown func");

    ns_destroy(ctx);
    CHECK(st.live == 0, "ctx + values no leak");
}

static void test_m1_expr_and_print(void) {
    capture cap;
    long live = 0;

    CHECK(run_script("global x:int = 2\nx = x + 3 * 2\nprint x\n"
                     "global s:string = \"ab\" + \"cd\"\nprint s\n",
                     &cap, &live) == NS_OK, "expr run ok");
    CHECK(strcmp(cap.out, "8\nabcd\n") == 0 && cap.err_count == 0, "expr basic output");
    CHECK(live == 0, "expr no leak");
}

static void test_m1_expr_details(void) {
    capture cap;
    long live = 0;

    CHECK(run_script("print 1 + 2 * 3\n", &cap, &live) == NS_OK, "arith run");
    CHECK(strcmp(cap.out, "7\n") == 0 && cap.err_count == 0, "arith precedence");
    CHECK(run_script("print 2 ** 3 ** 2\n", &cap, &live) == NS_OK, "pow run");
    CHECK(strcmp(cap.out, "512\n") == 0, "pow right assoc");
    CHECK(run_script("print 7 % 3\nprint 7 / 2\nprint -7 % 3\n", &cap, &live) == NS_OK, "mod run");
    CHECK(strcmp(cap.out, "1\n3.5\n-1\n") == 0, "mod and div");
    CHECK(run_script("print true\nif (!false)\n print 1\nendif\nprint 1 == 1\nprint \"a\" + \"b\"\n",
                     &cap, &live) == NS_OK, "logic run");
    CHECK(strcmp(cap.out, "true\n1\ntrue\nab\n") == 0, "logic and concat");
    /* 表达式里 undefined/null 字面量被拒（TS 行为） */
    CHECK(run_script("print undefined\n", &cap, &live) == NS_OK, "undefined literal run");
    CHECK(cap.err_count == 1 && cap.last_status == NS_ERR_TYPE, "undefined literal rejected");
    /* 科学计数法不是合法字面量 token（TS 词法行为） */
    CHECK(run_script("print 1e-7\n", &cap, &live) == NS_OK, "exp token run");
    CHECK(cap.err_count == 1 && cap.last_status == NS_ERR_SYNTAX, "exp token unexpected");
    CHECK(live == 0, "expr details no leak");
}

static void test_m1_number_format(void) {
    capture cap;
    long live = 0;
    /* 与 node 实测对齐的 JS Number::toString 输出 */
    CHECK(run_script("print 1.0\nprint 1.5\nprint 0.1 + 0.2\nprint 1000000000000000000000.0\n"
                     "print 0.0000001\nprint -0.0\nprint 1 / 3\n",
                     &cap, &live) == NS_OK, "numfmt1 run");
    CHECK(strcmp(cap.out, "1\n1.5\n0.30000000000000004\n1e+21\n1e-7\n0\n0.3333333333333333\n") == 0,
          "numfmt js formatting");
    CHECK(run_script("print true\nprint false\nprint \"hi\"\n", &cap, &live) == NS_OK,
          "numfmt scalars run");
    CHECK(strcmp(cap.out, "true\nfalse\nhi\n") == 0, "numfmt scalars");
    CHECK(live == 0, "numfmt no leak");
}

static void test_m1_decl_and_scope(void) {
    capture cap;
    long live = 0;

    CHECK(run_script("global x:int = 1\nglobal y:number = 2.5\nprint x + y\n", &cap, &live) == NS_OK,
          "decl int/number run");
    CHECK(strcmp(cap.out, "3.5\n") == 0 && cap.err_count == 0, "decl int/number");

    /* 全局重复声明：报引用错误（非致命，继续执行） */
    CHECK(run_script("global x:int = 1\nglobal x:int = 2\nprint 3\n", &cap, &live) == NS_OK,
          "dup global run");
    CHECK(cap.err_count == 1 && cap.last_status == NS_ERR_REFERENCE && cap.last_line == 2 &&
          strstr(cap.last_msg, "x") != NULL && strcmp(cap.out, "3\n") == 0,
          "dup global error continues");

    /* const 赋值被拒：类型错误，继续执行 */
    CHECK(run_script("global const c:int = 5\nc = 6\nprint c\n", &cap, &live) == NS_OK, "const run");
    CHECK(cap.err_count == 1 && cap.last_status == NS_ERR_TYPE && cap.last_line == 2 &&
          strcmp(cap.out, "5\n") == 0, "const assign forbidden");

    /* local 在块外：引用错误 */
    CHECK(run_script("local y:int = 1\n", &cap, &live) == NS_OK, "local outside run");
    CHECK(cap.err_count == 1 && cap.last_status == NS_ERR_REFERENCE && cap.last_line == 1,
          "local outside block");

    /* 类型不匹配赋值 */
    CHECK(run_script("global x:int = 1\nx = 1.5\nprint x\n", &cap, &live) == NS_OK, "type mismatch run");
    CHECK(cap.err_count == 1 && cap.last_status == NS_ERR_TYPE && cap.last_line == 2 &&
          strcmp(cap.out, "1\n") == 0, "type mismatch keep old value");

    /* 未声明变量赋值：引用错误并终止 */
    CHECK(run_script("nope = 1\nprint 9\n", &cap, &live) == NS_OK, "assign undeclared run");
    CHECK(cap.err_count == 1 && cap.last_status == NS_ERR_REFERENCE && cap.last_line == 1 &&
          cap.out_len == 0, "assign undeclared fatal");

    /* 未声明读取：引用错误并终止 */
    CHECK(run_script("print nope\n", &cap, &live) == NS_OK, "read undeclared run");
    CHECK(cap.err_count == 1 && cap.last_status == NS_ERR_REFERENCE && cap.last_line == 1,
          "read undeclared fatal");

    /* global. 限定访问与局部遮蔽 */
    CHECK(run_script("global v:int = 7\nif (true)\n local v:int = 8\n print v\n print global.v\nendif\n"
                     "print v\n", &cap, &live) == NS_OK, "scope shadow run");
    CHECK(strcmp(cap.out, "8\n7\n7\n") == 0 && cap.err_count == 0, "scope shadow");
    CHECK(live == 0, "decl/scope no leak");
}

static void test_m1_control_flow(void) {
    capture cap;
    long live = 0;

    CHECK(run_script("global x:int = 3\nif (x > 2)\n print 1\nelse\n print 2\nendif\n"
                     "if (x > 5)\n print 3\nelse if (x == 3)\n print 4\nelse\n print 5\nendif\n",
                     &cap, &live) == NS_OK, "if/else run");
    CHECK(strcmp(cap.out, "1\n4\n") == 0 && cap.err_count == 0, "if/else chain");

    CHECK(run_script("global i:int = 0\nglobal sum:int = 0\nwhile (i < 5)\n i = i + 1\n"
                     " if (i == 3)\n  continue\n endif\n sum = sum + i\nendwhl\nprint sum\n",
                     &cap, &live) == NS_OK, "while run");
    CHECK(strcmp(cap.out, "12\n") == 0 && cap.err_count == 0, "while continue");

    CHECK(run_script("for (local i:int = 0; i < 6; i = i + 1)\n if (i == 4)\n  break\n endif\n print i\n"
                     "endfor\n",
                     &cap, &live) == NS_OK, "for run");
    CHECK(strcmp(cap.out, "0\n1\n2\n3\n") == 0 && cap.err_count == 0, "for break");

    CHECK(run_script("global v:int = 2\nswitch (v)\ncase 1\n print 1\n break\ncase 2\n print 2\n break\n"
                     "default\n print 3\n break\nendswc\n",
                     &cap, &live) == NS_OK, "switch run");
    CHECK(strcmp(cap.out, "2\n") == 0 && cap.err_count == 0, "switch default branch");

    CHECK(run_script("print 1\njump (true) :skip\nprint 2\n:skip\nprint 3\n", &cap, &live) == NS_OK,
          "jump run");
    CHECK(strcmp(cap.out, "1\n3\n") == 0 && cap.err_count == 0, "jump skip");

    CHECK(run_script("///\nprint 1\n///\nprint 2\n// line\nprint 3\n", &cap, &live) == NS_OK,
          "comments run");
    CHECK(strcmp(cap.out, "2\n3\n") == 0 && cap.err_count == 0, "multiline comment");

    /* 错误：除零、逻辑类型、条件非布尔 */
    CHECK(run_script("print 1 / 0\n", &cap, &live) == NS_OK, "div zero run");
    CHECK(cap.err_count == 1 && cap.last_status == NS_ERR_RANGE && cap.last_line == 1,
          "division by zero");

    CHECK(run_script("if (1)\nendif\n", &cap, &live) == NS_OK, "cond not bool run");
    CHECK(cap.err_count == 1 && cap.last_status == NS_ERR_TYPE &&
          strstr(cap.last_msg, "number") != NULL, "cond must be bool error");

    CHECK(run_script("print 1 + true\n", &cap, &live) == NS_OK, "add mismatch run");
    CHECK(cap.err_count == 1 && cap.last_status == NS_ERR_TYPE, "add operand mismatch");
    CHECK(live == 0, "control flow no leak");
}

static void test_m1_debug_directive(void) {
    capture cap;
    long live = 0;

    /* 首行 debug 0：无调试日志 */
    CHECK(run_script("debug 0\nprint 1\n", &cap, &live) == NS_OK, "debug 0 run");
    CHECK(strcmp(cap.out, "1\n") == 0, "debug 0 no logs");
    /* debug 3：首行设置、print 建树 trace 与结束日志（末尾换行视为多一个空行，结束行号 4） */
    CHECK(run_script("debug 3\nprint 1\n", &cap, &live) == NS_OK, "debug 3 run");
    CHECK(strcmp(cap.out,
                 "[DEBUG 1] [Line 1] Debug级别设置为: 3\n"
                 "[DEBUG 2] [Line 2] 执行指令 print 1\n"
                 "[DEBUG 2] [Line 2] 解析表达式中: 1\n"
                 "[DEBUG 2] [Line 2] 解析逻辑或运算中: 1\n"
                 "[DEBUG 2] [Line 2] 解析逻辑与运算中: 1\n"
                 "[DEBUG 2] [Line 2] 解析相等性运算中: 1\n"
                 "[DEBUG 2] [Line 2] 解析关系运算中: 1\n"
                 "[DEBUG 2] [Line 2] 解析加法和减法运算中: 1\n"
                 "[DEBUG 2] [Line 2] 解析乘法、除法和取模运算中: 1\n"
                 "[DEBUG 2] [Line 2] 解析幂运算中: 1\n"
                 "[DEBUG 2] [Line 2] 解析一元运算符中: 1\n"
                 "[DEBUG 2] [Line 2] 解析基本元素中: 1\n"
                 "1\n"
                 "[DEBUG 1] [Line 4] 程序执行完毕\n") == 0,
          "debug init/parse/finish logs");
    CHECK(live == 0, "debug no leak");
}

static void test_m2_functions_and_exceptions(void) {
    capture cap;
    long live = 0;

    /* 函数参数/返回变量/return/:end */
    CHECK(run_script(":add (a:int, b:int) -> sum:int\nsum = a + b\nreturn sum\n:end\n"
                     "call add(2, 3) -> r\nprint r\n",
                     &cap, &live) == NS_OK, "call/return run");
    CHECK(strcmp(cap.out, "5\n") == 0 && cap.err_count == 0, "call/return value");

    /* 递归 */
    CHECK(run_script(":fact (n:int) -> res:int\n"
                     "if (n <= 1)\n res = 1\n return res\nendif\n"
                     "local m:int = 0\nlocal prev:int = 0\nm = n - 1\n"
                     "call fact(m) -> prev\nres = n * prev\nreturn res\n:end\n"
                     "call fact(5) -> f\nprint f\n",
                     &cap, &live) == NS_OK, "recursion run");
    CHECK(strcmp(cap.out, "120\n") == 0 && cap.err_count == 0, "recursion fact");

    /* 函数帧局部变量隔离与 :end 清理 */
    CHECK(run_script("global x:int = 10\n"
                     ":f () -> :void\n local x:int = 20\n print x\n:end\n"
                     "call f()\nprint x\n",
                     &cap, &live) == NS_OK, "frame isolation run");
    CHECK(strcmp(cap.out, "20\n10\n") == 0 && cap.err_count == 0, "frame isolation");

    /* try/catch/endtry 捕获函数内异常并继续 */
    CHECK(run_script("try\n local x:int = \"abc\"\n print \"no\"\n"
                     "catch (Exception e)\n print \"caught: \" + e\nendtry\nprint \"after\"\n",
                     &cap, &live) == NS_OK, "try/catch run");
    CHECK(cap.err_count == 0 && strncmp(cap.out, "caught: ", 8) == 0 &&
          strstr(cap.out, "after\n") != NULL,
          "try/catch caught and continued");

    /* assert 真：跳过消息行与 endasrt；false 可抛断言异常被 catch */
    CHECK(run_script("assert (true)\n\"should not show\"\nendasrt\nprint \"after\"\n", &cap,
                     &live) == NS_OK,
          "assert true run");
    CHECK(strcmp(cap.out, "after\n") == 0 && cap.err_count == 0, "assert true skips body");
    CHECK(run_script("try\n assert (false)\n \"fail msg\"\n endasrt\n"
                     "catch (Exception e)\n print \"caught: \" + e\nendtry\nprint \"done\"\n",
                     &cap, &live) == NS_OK,
          "assert false catch run");
    CHECK(strcmp(cap.out, "caught: fail msg\ndone\n") == 0 && cap.err_count == 0,
          "assert false caught");
    /* assert 非布尔：类型错误并跳过断言体 */
    CHECK(run_script("global x:int = 1\nassert (x)\n\"msg\"\nendasrt\nprint \"next\"\n", &cap,
                     &live) == NS_OK,
          "assert nonbool run");
    CHECK(cap.err_count == 1 && cap.last_status == NS_ERR_TYPE && strcmp(cap.out, "next\n") == 0,
          "assert nonbool error continues");

    /* purge all except / purge global */
    CHECK(run_script("global g:int = 1\n"
                     ":p () -> :void\n local a:int = 1\n local b:int = 2\n"
                     " purge all except b\n print b\n:end\n"
                     "call p()\npurge global.g\n",
                     &cap, &live) == NS_OK, "purge run");
    CHECK(strcmp(cap.out, "2\n") == 0 && cap.err_count == 0, "purge all except keeps b");

    /* mut 只能用于数组参数（M3）；此处验证语法错误报告 */
    CHECK(run_script(":m (mut x:int) -> :void\n:end\n", &cap, &live) == NS_OK, "mut scalar run");
    CHECK(cap.err_count == 1 && cap.last_status == NS_ERR_SYNTAX, "mut scalar syntax error");

    /* 帧与调试缓存无泄漏 */
    CHECK(live == 0, "M2 no leak");
}

static const char *g_test_in_lines[8];
static int g_test_in_count;
static int g_test_in_pos;

static char *test_input_cb(void *user, const char *prompt) {
    (void)user;
    (void)prompt;
    if (g_test_in_pos >= g_test_in_count) return NULL;
    return (char *)g_test_in_lines[g_test_in_pos++];
}

static void test_m3_arrays_and_builtins(void) {
    capture cap;
    long live = 0;

    /* 数组 mut 写穿 + 只读引用捕获写错误 */
    CHECK(run_script(":mutFirst (mut a[]:int) -> :void\n a[0] = 9\n:end\n"
                     ":roCheck (a[]:int) -> :void\n try\n  a[0] = 1\n catch (Exception e)\n"
                     "  print \"ro\"\n endtry\n:end\n"
                     "global array g[2]:int = [1, 2]\n"
                     "call mutFirst(mut g)\nprint g[0]\n"
                     "call roCheck(g)\nprint g[0]\n",
                     &cap, &live) == NS_OK, "array mut/ro run");
    CHECK(strcmp(cap.out, "9\nro\n9\n") == 0 && cap.err_count == 0, "array mut/ro semantics");

    /* 内置函数：len/Math/String/Bit/转换 */
    CHECK(run_script("print len(\"hello\")\nprint Math.max(1, 7, 3)\nprint String.toUpper(\"ab\")\n"
                     "print Bit.shl(1, 3)\n"
                     "print int(\"12\") + float(\"1.5\")\n",
                     &cap, &live) == NS_OK, "builtins run");
    CHECK(strcmp(cap.out, "5\n7\nAB\n8\n13.5\n") == 0 && cap.err_count == 0, "builtins output");
    CHECK(live == 0, "M3 arrays/builtins no leak");
}

static void test_m3_input_and_cmdargs(void) {
    capture cap;
    long live = 0;

    /* input 宿主回调：返回串由宿主管理，核心拷贝 */
    g_test_in_lines[0] = "hello";
    g_test_in_lines[1] = "world";
    g_test_in_count = 2;
    g_test_in_pos = 0;
    CHECK(run_script_ext("global a:string = \"\"\nglobal b:string = \"\"\n"
                         "a = input()\nb = input()\n"
                         "print a + \"/\" + b\n",
                         &cap, &live, test_input_cb, 0, NULL) == NS_OK,
          "input callback run");
    CHECK(strcmp(cap.out, "hello/world\n") == 0 && cap.err_count == 0, "input callback output");
    /* 无回调：input 报类型错误（可捕获） */
    CHECK(run_script("global a:string = \"\"\ntry\n a = input()\ncatch (Exception e)\n print \"noinput\"\n"
                     "endtry\n",
                     &cap, &live) == NS_OK,
          "input unavailable run");
    CHECK(cap.err_count == 0 && strcmp(cap.out, "noinput\n") == 0, "input unavailable caught");

    /* cmdargs：默认值 + --name / -c / 布尔开关翻转默认 */
    {
        const char *src = "cmdargs\n"
                          "param name:string = \"world\" as \"n\"\n"
                          "param count:cast.int = 2 as \"c\"\n"
                          "param flag:bool = false as \"f\"\n"
                          "endcmdargs\n"
                          "autoinit\nprint \"init\"\nendautoinit\n"
                          "print name + \":\" + str(count)\nprint flag\n";
        const char *args[] = {"--name", "Alice", "-c", "5", "-f"};
        CHECK(run_script_ext(src, &cap, &live, NULL, 0, NULL) == NS_OK, "cmdargs defaults run");
        CHECK(strcmp(cap.out, "init\nworld:2\nfalse\n") == 0 && cap.err_count == 0,
              "cmdargs defaults output");
        CHECK(run_script_ext(src, &cap, &live, NULL, 5, args) == NS_OK, "cmdargs args run");
        CHECK(strcmp(cap.out, "init\nAlice:5\ntrue\n") == 0 && cap.err_count == 0,
              "cmdargs parsed args output");
    }
    /* cmdargs 语法错误：整程序不执行 */
    CHECK(run_script("cmdargs\nparam x:int = bad\nendcmdargs\nprint \"no\"\n", &cap, &live) ==
              NS_OK,
          "cmdargs syntax error run");
    CHECK(cap.err_count == 1 && cap.last_status == NS_ERR_SYNTAX && cap.last_line == 2 &&
          cap.out_len == 0,
          "cmdargs syntax error stops program");
    CHECK(live == 0, "M3 input/cmdargs no leak");
}

static ns_value host_add_cb(ns_ctx *ctx, void *user, const ns_value *args, size_t nargs) {
    int bump = user ? *(int *)user : 0;
    if (nargs != 2 || !ns_value_is_number(&args[0]) || !ns_value_is_number(&args[1])) {
        ns_raise_error(ctx, NS_ERR_TYPE, "hostAdd expects two numbers");
        return ns_value_undefined();
    }
    return ns_value_float(ns_value_number(&args[0]) + ns_value_number(&args[1]) + bump);
}

static ns_value host_mul_cb(ns_ctx *ctx, void *user, const ns_value *args, size_t nargs) {
    (void)ctx;
    (void)user;
    if (nargs != 2) return ns_value_undefined();
    return ns_value_float(ns_value_number(&args[0]) * ns_value_number(&args[1]));
}

static ns_value host_name_cb(ns_ctx *ctx, void *user, const ns_value *args, size_t nargs) {
    char buf[128];
    (void)user;
    if (nargs < 1 || args[0].kind != NS_VAL_STRING) return ns_value_undefined();
    snprintf(buf, sizeof buf, "hi %s", ns_string_data(args[0].as.s));
    return ns_value_string(ctx, buf);
}

static ns_value host_pair_cb(ns_ctx *ctx, void *user, const ns_value *args, size_t nargs) {
    ns_value elems[2];
    (void)user;
    (void)args;
    (void)nargs;
    elems[0] = ns_value_int(7);
    elems[1] = ns_value_int(8);
    return ns_value_array(ctx, elems, 2);
}

static ns_value host_fail_cb(ns_ctx *ctx, void *user, const ns_value *args, size_t nargs) {
    (void)user;
    (void)args;
    (void)nargs;
    ns_raise_error(ctx, NS_ERR_TYPE, "host boom");
    return ns_value_undefined();
}

static void test_m4_embedding_call(void) {
    count_state st = {0, 0};
    ns_config cfg;
    ns_ctx *ctx;
    capture cap;
    ns_value r = ns_value_undefined();
    const char *src =
        ":add (a:int, b:int) -> sum:int\nsum = a + b\nreturn sum\n:end\n"
        ":greet (who:string) -> msg:string\nmsg = \"hi \" + who\nreturn msg\n:end\n"
        ":mark (mut arr[]:int) -> :void\narr[0] = 42\n:end\n"
        ":readArr (arr[]:int) -> total:int\ntotal = arr[0] + arr[1]\nreturn total\n:end\n"
        ":makeArr () -> out[]:int\nlocal array tmp[2]:int = [7, 8]\nout = tmp\n"
        "return out\n:end\n"
        ":fail () -> :void\nassert (1 == 2)\n\"boom\"\n:end\n";

    memset(&cap, 0, sizeof cap);
    ns_config_default(&cfg);
    cfg.alloc = count_alloc;
    cfg.free = count_free;
    cfg.alloc_user = &st;
    cfg.output = capture_output;
    cfg.error = capture_error;
    cfg.io_user = &cap;
    ctx = ns_create(&cfg);
    CHECK(ctx != NULL, "embedding create");
    if (!ctx) return;
    CHECK(ns_load_source(ctx, src, "emb.ns") == NS_OK, "embedding load");
    CHECK(ns_call(ctx, "add", NULL, 0, &r) == NS_ERR_RUNTIME, "embedding call before run");
    CHECK(ns_run(ctx) == NS_OK, "embedding run");
    CHECK(cap.err_count == 0 && cap.out_len == 0, "embedding run clean");

    {
        ns_value a[2];
        a[0] = ns_value_int(3);
        a[1] = ns_value_int(4);
        CHECK(ns_call(ctx, "add", a, 2, &r) == NS_OK && ns_value_is_number(&r) &&
                  ns_value_number(&r) == 7,
              "embedding call int sum");
        CHECK(ns_call(ctx, "add", a, 1, &r) == NS_ERR_BADARG, "embedding call bad argc");
        a[1] = ns_value_string(ctx, "bad");
        CHECK(ns_call(ctx, "add", a, 2, &r) == NS_ERR_TYPE, "embedding call bad arg type");
        ns_release(&a[1]);
        ns_release(&r);
    }
    CHECK(ns_call(ctx, "nope", NULL, 0, &r) == NS_ERR_REFERENCE, "embedding call unknown func");
    {
        ns_value g = ns_value_string(ctx, "Bob");
        CHECK(ns_call(ctx, "greet", &g, 1, &r) == NS_OK && r.kind == NS_VAL_STRING &&
                  strcmp(ns_string_data(r.as.s), "hi Bob") == 0,
              "embedding call string return");
        ns_release(&g);
        ns_release(&r);
    }
    {
        ns_value e[2], arr;
        e[0] = ns_value_int(5);
        e[1] = ns_value_int(6);
        arr = ns_value_array(ctx, e, 2);
        CHECK(arr.kind == NS_VAL_ARRAY && ns_array_length(&arr) == 2 &&
                  ns_array_get(&arr, 0) && ns_value_number(ns_array_get(&arr, 0)) == 5,
              "embedding array construct/access");
        CHECK(ns_call(ctx, "readArr", &arr, 1, &r) == NS_OK && ns_value_number(&r) == 11,
              "embedding array arg");
        ns_release(&r);
        CHECK(ns_call(ctx, "mark", &arr, 1, &r) == NS_OK && ns_array_get(&arr, 0) &&
                  ns_value_number(ns_array_get(&arr, 0)) == 42,
              "embedding mut array write-through");
        ns_release(&r);
        CHECK(ns_array_set(&arr, 1, &e[0]) == NS_OK && ns_value_number(ns_array_get(&arr, 1)) == 5,
              "embedding array set");
        CHECK(ns_array_set(&arr, 9, &e[0]) == NS_ERR_RANGE, "embedding array set range");
        ns_release(&arr);
    }
    {
        CHECK(ns_call(ctx, "makeArr", NULL, 0, &r) == NS_OK && r.kind == NS_VAL_ARRAY &&
                  ns_array_length(&r) == 2 && ns_value_number(ns_array_get(&r, 0)) == 7 &&
                  ns_value_number(ns_array_get(&r, 1)) == 8,
              "embedding array return");
        ns_release(&r);
    }
    {
        ns_value a[2];
        a[0] = ns_value_int(1);
        a[1] = ns_value_string(ctx, "x");
        CHECK(ns_call(ctx, "add", a, 2, &r) == NS_ERR_TYPE, "embedding call type mismatch");
        ns_release(&a[1]);
        ns_release(&r);
    }
    {
        cap.err_count = 0;
        CHECK(ns_call(ctx, "fail", NULL, 0, &r) == NS_ERR_ASSERTION, "embedding call assertion");
        CHECK(cap.err_count == 1 && cap.last_status == NS_ERR_ASSERTION, "embedding assertion reported");
        ns_release(&r);
        {
            ns_value a[2];
            a[0] = ns_value_int(1);
            a[1] = ns_value_int(2);
            CHECK(ns_call(ctx, "add", a, 2, &r) == NS_OK && ns_value_number(&r) == 3,
                  "embedding reusable after failure");
            ns_release(&r);
        }
    }
    ns_destroy(ctx);
    CHECK(st.live == 0, "embedding call no leak");
}

static void test_m4_host_functions(void) {
    count_state st = {0, 0};
    ns_config cfg;
    ns_ctx *ctx;
    capture cap;
    int bump = 10;
    const char *src =
        "global r:int = 0\n"
        "global s:string = \"\"\n"
        "global array arr[2]:int = [0, 0]\n"
        "r = hostAdd(2, 3)\nprint r\n"
        "s = hostName(\"Bob\")\nprint s\n"
        "arr = hostPair()\nprint arr[0] + arr[1]\n"
        "print HOST.mul(4, 5)\n"
        "call HOST.mul(2, 6) -> r\nprint r\n"
        "try\n r = hostFail()\ncatch (Exception e)\n print \"caught\"\nendtry\n";

    memset(&cap, 0, sizeof cap);
    ns_config_default(&cfg);
    cfg.alloc = count_alloc;
    cfg.free = count_free;
    cfg.alloc_user = &st;
    cfg.output = capture_output;
    cfg.error = capture_error;
    cfg.io_user = &cap;
    ctx = ns_create(&cfg);
    CHECK(ctx != NULL, "host create");
    if (!ctx) return;
    CHECK(ns_register_host(ctx, NULL, "hostAdd", host_add_cb, &bump) == NS_OK, "register global host");
    CHECK(ns_register_host(ctx, "HOST", "mul", host_mul_cb, NULL) == NS_OK, "register obj host");
    CHECK(ns_register_host(ctx, NULL, "hostName", host_name_cb, NULL) == NS_OK, "register hostName");
    CHECK(ns_register_host(ctx, NULL, "hostPair", host_pair_cb, NULL) == NS_OK, "register hostPair");
    CHECK(ns_register_host(ctx, NULL, "hostFail", host_fail_cb, NULL) == NS_OK, "register hostFail");
    CHECK(ns_register_host(ctx, NULL, "1bad", host_add_cb, NULL) == NS_ERR_BADARG, "register bad name");
    CHECK(ns_register_host(ctx, "bad.obj", "x", host_add_cb, NULL) == NS_ERR_BADARG, "register bad obj");
    CHECK(ns_load_source(ctx, src, "host.ns") == NS_OK, "host load");
    CHECK(ns_run(ctx) == NS_OK, "host run");
    CHECK(strcmp(cap.out, "15\nhi Bob\n15\n20\n12\ncaught\n") == 0, "host function output");
    CHECK(cap.err_count == 0, "host caught error no report");
    /* 重新注册覆盖旧回调；ns_run 重置运行期但保留宿主注册表 */
    bump = 0;
    CHECK(ns_register_host(ctx, NULL, "hostAdd", host_add_cb, &bump) == NS_OK, "re-register host");
    cap.out_len = 0;
    cap.out[0] = '\0';
    cap.err_count = 0;
    CHECK(ns_run(ctx) == NS_OK, "host re-run");
    CHECK(strcmp(cap.out, "5\nhi Bob\n15\n20\n12\ncaught\n") == 0 && cap.err_count == 0,
          "host registry persists and overwrite works");
    ns_destroy(ctx);
    CHECK(st.live == 0, "host no leak");
}

static void test_m4_load_file(void) {
    const char *path = "/tmp/noething_m4_load_file_test.ns";
    FILE *f = fopen(path, "wb");
    count_state st = {0, 0};
    ns_config cfg;
    ns_ctx *ctx;
    capture cap;
    CHECK(f != NULL, "load_file create temp");
    if (!f) return;
    fputs("print \"fromfile\"\n", f);
    fclose(f);
    memset(&cap, 0, sizeof cap);
    ns_config_default(&cfg);
    cfg.alloc = count_alloc;
    cfg.free = count_free;
    cfg.alloc_user = &st;
    cfg.output = capture_output;
    cfg.error = capture_error;
    cfg.io_user = &cap;
    ctx = ns_create(&cfg);
    CHECK(ctx != NULL, "load_file create ctx");
    if (ctx) {
        CHECK(ns_load_file(ctx, path) == NS_OK, "load_file load");
        CHECK(ns_run(ctx) == NS_OK, "load_file run");
        CHECK(strcmp(cap.out, "fromfile\n") == 0 && cap.err_count == 0, "load_file output");
        ns_destroy(ctx);
        CHECK(st.live == 0, "load_file no leak");
    }
    remove(path);
}

/* ---- M5：模块系统 ---- */
typedef struct {
    const char *name;
    const char *src;
} mod_entry;

typedef struct {
    const mod_entry *files;
    size_t n;
} mod_loader_state;

static const char *test_module_loader(void *user, const char *name) {
    mod_loader_state *st = (mod_loader_state *)user;
    size_t i;
    for (i = 0; i < st->n; i++) {
        if (strcmp(st->files[i].name, name) == 0) return st->files[i].src;
    }
    return NULL;
}

static ns_status run_script_mod(const char *src, const char *src_name, const mod_entry *files,
                                size_t nfiles, int use_loader, capture *cap, long *live_out) {
    count_state st = {0, 0};
    mod_loader_state loader;
    ns_config cfg;
    ns_ctx *ctx;
    ns_status rc;
    loader.files = files;
    loader.n = nfiles;
    memset(cap, 0, sizeof *cap);
    ns_config_default(&cfg);
    cfg.alloc = count_alloc;
    cfg.free = count_free;
    cfg.alloc_user = &st;
    cfg.output = capture_output;
    cfg.error = capture_error;
    cfg.io_user = cap;
    if (use_loader) {
        cfg.module_loader = test_module_loader;
        cfg.module_loader_user = &loader;
    }
    ctx = ns_create(&cfg);
    if (!ctx) return NS_ERR_NOMEM;
    rc = ns_load_source(ctx, src, src_name);
    if (rc == NS_OK) rc = ns_run(ctx);
    ns_destroy(ctx);
    if (live_out) *live_out = st.live;
    return rc;
}

static void test_m5_modules(void) {
    const char *main_src =
        "modules\n"
        "use math from main\n"
        "endmodules\n"
        "\n"
        "autoinit\n"
        "print \"main-auto\"\n"
        "endautoinit\n"
        "\n"
        "global array arr[2]:int = arrfill\n"
        "\n"
        "print \"start\"\n"
        "call math.add(2, 3) -> r\n"
        "print r\n"
        "call math.inc() -> c1\n"
        "call math.inc() -> c2\n"
        "print c1\n"
        "print c2\n"
        "arr[0] = 7\n"
        "call math.bump(mut arr) -> b\n"
        "print b\n"
        "print arr[0]\n"
        "try\n"
        "    call math.fail()\n"
        "catch (Exception e)\n"
        "    print \"caught module error\"\n"
        "endtry\n"
        "print \"done\"\n";
    const char *math_src =
        "modules\n"
        "use stack from main\n"
        "endmodules\n"
        "\n"
        "autoinit\n"
        "print \"math init\"\n"
        "endautoinit\n"
        "\n"
        "global counter:int = 1\n"
        "\n"
        ":add (a:int, b:int) -> s:int\n"
        "call stack.sum(a, b) -> s\n"
        "return s\n"
        ":end\n"
        "\n"
        ":inc () -> r:int\n"
        "counter = counter + 1\n"
        "r = counter\n"
        "return r\n"
        ":end\n"
        "\n"
        ":bump (mut a[]:int) -> r:int\n"
        "a[0] = a[0] + 1\n"
        "r = a[0]\n"
        "return r\n"
        ":end\n"
        "\n"
        ":fail () -> :void\n"
        "local x:int = 0\n"
        "badName = x + 1\n"
        ":end\n";
    const char *stack_src =
        ":sum (a:int, b:int) -> s:int\n"
        "s = a + b\n"
        "return s\n"
        ":end\n";
    mod_entry files[3];
    capture cap;
    long live = -1;
    ns_status rc;
    files[0].name = "main/math/math/math.ns";
    files[0].src = math_src;
    files[1].name = "main/stack/stack/stack.ns";
    files[1].src = stack_src;
    rc = run_script_mod(main_src, "test.ns", files, 2, 1, &cap, &live);
    CHECK(rc == NS_OK, "m5 modules run ok");
    CHECK(cap.err_count == 0, "m5 modules no error");
    CHECK(strcmp(cap.out,
                 "[模块 main/math/math] math init\n"
                 "main-auto\n"
                 "start\n"
                 "5\n"
                 "2\n"
                 "3\n"
                 "8\n"
                 "8\n"
                 "caught module error\n"
                 "done\n") == 0,
          "m5 modules output");
    CHECK(live == 0, "m5 modules no leak");
}

static void test_m5_module_errors(void) {
    capture cap;
    long live = -1;
    ns_status rc;
    /* 模块不存在 */
    rc = run_script_mod("modules\nuse nope from main\nendmodules\nprint \"x\"\n", "test.ns",
                        NULL, 0, 1, &cap, &live);
    CHECK(rc == NS_OK, "m5 missing run returns ok");
    CHECK(cap.err_count == 1 && cap.last_status == NS_ERR_MODULE, "m5 missing module status");
    CHECK(strstr(cap.last_msg, "模块 'nope' 不存在") != NULL, "m5 missing module message");
    CHECK(cap.out_len == 0, "m5 missing main not executed");
    CHECK(live == 0, "m5 missing no leak");

    /* 循环依赖 */
    {
        mod_entry files[2];
        files[0].name = "main/a/a/a.ns";
        files[0].src = "modules\nuse b from main\nendmodules\n";
        files[1].name = "main/b/b/b.ns";
        files[1].src = "modules\nuse a from main\nendmodules\n";
        rc = run_script_mod("modules\nuse a from main\nendmodules\nprint \"x\"\n", "test.ns",
                            files, 2, 1, &cap, &live);
        CHECK(cap.err_count == 1 && cap.last_status == NS_ERR_MODULE, "m5 cycle status");
        CHECK(strstr(cap.last_msg, "模块依赖循环: a -> b -> a") != NULL, "m5 cycle message");
        CHECK(cap.out_len == 0, "m5 cycle main not executed");
        CHECK(live == 0, "m5 cycle no leak");
    }

    /* 模块语法错误 */
    {
        mod_entry files[1];
        files[0].name = "main/broken/broken/broken.ns";
        files[0].src = "modules\nuse from main\nendmodules\n";
        rc = run_script_mod("modules\nuse broken from main\nendmodules\n", "test.ns", files, 1,
                            1, &cap, &live);
        CHECK(cap.err_count == 1 && cap.last_status == NS_ERR_MODULE, "m5 module syntax status");
        CHECK(strstr(cap.last_msg, "模块 'broken' 语法错误") != NULL, "m5 module syntax message");
        CHECK(live == 0, "m5 module syntax no leak");
    }

    /* loader 未配置 */
    rc = run_script_mod("modules\nuse nope from main\nendmodules\n", "test.ns", NULL, 0, 0, &cap,
                        &live);
    CHECK(cap.err_count == 1 && cap.last_status == NS_ERR_MODULE, "m5 loader missing status");
    CHECK(strstr(cap.last_msg, "模块加载器未配置") != NULL, "m5 loader missing message");
    CHECK(live == 0, "m5 loader missing no leak");
}

static void test_m5_module_inner(void) {
    const char *main_src =
        "modules\n"
        "use inner helper\n"
        "endmodules\n"
        "call helper.hi() -> m\n"
        "print m\n";
    const char *helper_src =
        "autoinit\n"
        "print \"helper init\"\n"
        "endautoinit\n"
        "\n"
        ":hi () -> r:string\n"
        "r = \"hi\"\n"
        "return r\n"
        ":end\n";
    mod_entry files[2];
    capture cap;
    long live = -1;
    files[0].name = "/tmp/noething_m5_pkg/manifest";
    files[0].src = "{\n  \"package\": \"pkgdir\",\n  \"modules\": [\"helper\"]\n}\n";
    files[1].name = "/tmp/noething_m5_pkg/helper/helper.ns";
    files[1].src = helper_src;
    run_script_mod(main_src, "/tmp/noething_m5_pkg/pkgdir/main.ns", files, 2, 1, &cap, &live);
    CHECK(cap.err_count == 0, "m5 inner no error");
    CHECK(strstr(cap.out, "[模块 tmp/noething_m5_pkg/helper] helper init\nhi\n") != NULL,
          "m5 inner output");
    CHECK(live == 0, "m5 inner no leak");

    /* 包内无此模块 */
    files[0].src = "{\n  \"package\": \"pkgdir\",\n  \"modules\": [\"other\"]\n}\n";
    run_script_mod(main_src, "/tmp/noething_m5_pkg/pkgdir/main.ns", files, 2, 1, &cap, &live);
    CHECK(cap.err_count == 1 && cap.last_status == NS_ERR_MODULE, "m5 inner not found status");
    CHECK(strstr(cap.last_msg, "包内无此模块 helper") != NULL, "m5 inner not found message");
    CHECK(live == 0, "m5 inner not found no leak");
}

/* M2 回归：数组元素作 call 实参（arr[i] / global.arr[i]）+ 递归帧内 while/if 块（frame_id） */
static void test_m2_call_args_and_recursion(void) {
    static const char src[] =
        ":addOne (x:int) -> r:int\n"
        "r = x + 1\n"
        "return r\n"
        ":end\n"
        ":walk (d:string, depth:int) -> :void\n"
        "local j:int = 0\n"
        "local b:bool = false\n"
        "local nd:int = 0\n"
        "if (d == \"x\")\n"
        "    b = true\n"
        "endif\n"
        "while (j < 2)\n"
        "    if (b)\n"
        "        print \"e\" + str(depth)\n"
        "        if (depth < 2 && j == 0)\n"
        "            nd = depth + 1\n"
        "            call walk(\"x\", nd)\n"
        "        endif\n"
        "        print \"l\" + str(depth)\n"
        "    else\n"
        "        print \"n\"\n"
        "    endif\n"
        "    j = j + 1\n"
        "endwhl\n"
        ":end\n"
        ":arrArgs () -> :void\n"
        "local array srcs[3]:string = [\"main\", \"extra\", \"custom\"]\n"
        "local i:int = 0\n"
        "while (i < 3)\n"
        "    call addOne(i) -> r\n"
        "    print srcs[i] + \"=\" + str(r)\n"
        "    i = i + 1\n"
        "endwhl\n"
        ":end\n"
        "call arrArgs()\n"
        "call walk(\"x\", 1)\n";
    static const char expect[] =
        "main=1\n"
        "extra=2\n"
        "custom=3\n"
        "e1\n"
        "e2\n"
        "l2\n"
        "e2\n"
        "l2\n"
        "l1\n"
        "e1\n"
        "l1\n";
    capture cap;
    long live = -1;
    ns_status rc = run_script(src, &cap, &live);
    CHECK(rc == NS_OK, "m2 extra run ok");
    CHECK(cap.err_count == 0, "m2 extra no error");
    CHECK(strcmp(cap.out, expect) == 0, "m2 extra output");
    CHECK(live == 0, "m2 extra no leak");
}

/* 跑一段注册了 fs 能力的脚本（modules_dir 兼作 fs.moduleDir 返回值） */
static ns_status run_caps_script(const char *src, const char *modules_dir, capture *cap,
                                 long *live_out) {
    count_state st = {0, 0};
    ns_config cfg;
    ns_ctx *ctx;
    ns_status rc;
    memset(cap, 0, sizeof *cap);
    ns_config_default(&cfg);
    cfg.alloc = count_alloc;
    cfg.free = count_free;
    cfg.alloc_user = &st;
    cfg.output = capture_output;
    cfg.error = capture_error;
    cfg.io_user = cap;
    ctx = ns_create(&cfg);
    if (!ctx) return NS_ERR_NOMEM;
    if (!cli_register_cap(ctx, "fs", modules_dir)) {
        ns_destroy(ctx);
        return NS_ERR_BADARG;
    }
    rc = ns_load_source(ctx, src, "caps.ns");
    if (rc == NS_OK) rc = ns_run(ctx);
    ns_destroy(ctx);
    if (live_out) *live_out = st.live;
    return rc;
}

/* M6 回归：fs/http 注入能力（文件操作/JSON 辅助/时间环境查询 + 错误可 try-catch） */
static void test_m6_fs_capability(void) {
    static const char src[] =
        "global array mods[2]:string = arrfill\n"
        "global array cmds[1]:string = arrfill\n"
        "global array pkgs[2]:string = arrfill\n"
        "global array vers[2]:string = arrfill\n"
        "global array nss[2]:string = arrfill\n"
        "global array zips[2]:string = arrfill\n"
        "mods[0] = \"alpha\"\n"
        "mods[1] = \"beta\"\n"
        "cmds[0] = \"demo\"\n"
        "pkgs[0] = \"zpkg\"\n"
        "pkgs[1] = \"apkg\"\n"
        "vers[0] = \"0.2.0\"\n"
        "vers[1] = \"0.1.0\"\n"
        "nss[0] = \"2.8\"\n"
        "nss[1] = \"2.8\"\n"
        "zips[0] = \"zpkg@0.2.0-v2.8.zip\"\n"
        "zips[1] = \"apkg@0.1.0-v2.8.zip\"\n"
        "call fs.moduleDir() -> md\n"
        "print md\n"
        "call fs.cwd() -> cw\n"
        "print (md == cw)\n"
        "call fs.join(\"a\", \"b\", \"..\", \"c\") -> j1\n"
        "print j1\n"
        "call fs.writeFile(\"a.txt\", \"hello\") -> w\n"
        "print w\n"
        "call fs.readFile(\"a.txt\") -> c\n"
        "print c\n"
        "call fs.exists(\"a.txt\") -> e\n"
        "print e\n"
        "call fs.isDir(\"sub\") -> d0\n"
        "print d0\n"
        "call fs.mkdir(\"sub/deep\") -> m\n"
        "call fs.isDir(\"sub/deep\") -> d1\n"
        "print d1\n"
        "call fs.copyFile(\"a.txt\", \"sub/b.txt\") -> cp\n"
        "call fs.rename(\"sub/b.txt\", \"sub/c.txt\") -> rn\n"
        "call fs.listDir(\"sub\") -> ls\n"
        "print ls[0]\n"
        "call fs.mtime(\"a.txt\") -> mt\n"
        "if (mt > 0)\n"
        "    print \"mt\"\n"
        "endif\n"
        "call fs.now() -> nw\n"
        "if (nw >= mt)\n"
        "    print \"now\"\n"
        "endif\n"
        "call fs.interpVersion() -> iv\n"
        "print iv\n"
        "call fs.writeManifest(\"mf.json\", \"demo\", \"0.1.0\", \"2.8\", \"main\", \"描述\", mods, 2, cmds, 1) -> wm\n"
        "print wm\n"
        "call fs.readJsonField(\"mf.json\", \"package\") -> f1\n"
        "print f1\n"
        "call fs.readJsonField(\"mf.json\", \"description\") -> f2\n"
        "print f2\n"
        "call fs.readJsonArray(\"mf.json\", \"modules\") -> marr\n"
        "print marr[1]\n"
        "call fs.writeCatalog(\"cat.json\", pkgs, vers, nss, zips, 2) -> wc\n"
        "print wc\n"
        "call fs.readJsonTable(\"cat.json\", \"packages\", \"package\") -> tbl\n"
        "print tbl[0]\n"
        "print tbl[1]\n"
        "call fs.writeMirrorsConfig(\"mir.json\", pkgs, 1) -> wmi\n"
        "print wmi\n"
        "call fs.readJsonArray(\"mir.json\", \"mirrors\") -> mr\n"
        "print mr[0]\n"
        "try\n"
        "    call fs.readJsonField(\"mf.json\", \"nope\") -> bad1\n"
        "catch (Exception ex)\n"
        "    print \"err1\"\n"
        "endtry\n"
        "try\n"
        "    call fs.readJsonArray(\"mf.json\", \"package\") -> bad2\n"
        "catch (Exception ex)\n"
        "    print \"err2\"\n"
        "endtry\n"
        "try\n"
        "    call fs.readFile(\"missing.txt\") -> bad3\n"
        "catch (Exception ex)\n"
        "    print \"err3\"\n"
        "endtry\n"
        "call fs.remove(\"sub\") -> r1\n"
        "print r1\n"
        "call fs.exists(\"sub\") -> ex2\n"
        "print ex2\n"
        "call fs.remove(\"a.txt\") -> r2\n"
        "call fs.remove(\"mf.json\") -> r3\n"
        "call fs.remove(\"cat.json\") -> r4\n"
        "call fs.remove(\"mir.json\") -> r5\n"
        "print r5\n";
    char tmp[128];
    char cwd[PATH_MAX];
    char expect[1024];
    char mf[1024];
    FILE *f;
    capture cap;
    long live = -1;
    ns_status rc;
    size_t mf_len = 0;
    snprintf(tmp, sizeof tmp, "/tmp/ns_c99_m6_%ld", (long)getpid());
    snprintf(expect, sizeof expect,
             "%s\n"
             "true\n"
             "a/c\n"
             "true\n"
             "hello\n"
             "true\n"
             "false\n"
             "true\n"
             "c.txt\n"
             "mt\n"
             "now\n"
             "2.8.0\n"
             "true\n"
             "demo\n"
             "描述\n"
             "beta\n"
             "true\n"
             "apkg\n"
             "zpkg\n"
             "true\n"
             "zpkg\n"
             "err1\n"
             "err2\n"
             "err3\n"
             "true\n"
             "false\n"
             "true\n",
             tmp);
    CHECK(getcwd(cwd, sizeof cwd) != NULL, "m6 getcwd");
    CHECK(mkdir(tmp, 0777) == 0 && chdir(tmp) == 0, "m6 temp dir");
    rc = run_caps_script(src, tmp, &cap, &live);
    CHECK(rc == NS_OK, "m6 run ok");
    CHECK(cap.err_count == 0, "m6 no error");
    CHECK(strcmp(cap.out, expect) == 0, "m6 output");
    CHECK(live == 0, "m6 no leak");
    /* 生成文件应被脚本清理干净（仅剩空目录） */
    f = fopen("mf.json", "rb");
    if (f) {
        size_t n = fread(mf, 1, sizeof mf - 1, f);
        mf[n] = '\0';
        mf_len = n;
        fclose(f);
    }
    CHECK(f == NULL && mf_len == 0, "m6 files cleaned");
    CHECK(chdir(cwd) == 0, "m6 restore cwd");
    CHECK(rmdir(tmp) == 0, "m6 rmdir temp");
}

/* M7 回归：命令别名解析（manifest command 字段）+ 能力注册错误路径 */
static void test_m7_alias_and_caps_reg(void) {
    char tmp[128];
    char dir1[PATH_MAX], dir2[PATH_MAX], mf[PATH_MAX];
    char out[PATH_MAX * 2];
    FILE *f;
    ns_ctx *ctx;
    ns_config cfg;
    snprintf(tmp, sizeof tmp, "/tmp/ns_c99_m7_%ld", (long)getpid());
    snprintf(dir1, sizeof dir1, "%s/main", tmp);
    snprintf(dir2, sizeof dir2, "%s/main/foo", tmp);
    snprintf(mf, sizeof mf, "%s/main/foo/manifest", tmp);
    CHECK(mkdir(tmp, 0777) == 0, "m7 mkdir tmp");
    CHECK(mkdir(dir1, 0777) == 0, "m7 mkdir main");
    CHECK(mkdir(dir2, 0777) == 0, "m7 mkdir foo");
    {
        char pkgdir[PATH_MAX];
        snprintf(pkgdir, sizeof pkgdir, "%s/main/foo/foo", tmp);
        CHECK(mkdir(pkgdir, 0777) == 0, "m7 mkdir pkgdir");
    }
    f = fopen(mf, "wb");
    CHECK(f != NULL, "m7 manifest create");
    if (f) {
        fputs("{\n  \"package\": \"foo\",\n  \"version\": \"0.1.0\",\n  \"ns\": \"2.8\",\n"
              "  \"source\": \"main\",\n  \"modules\": [\"foo\"],\n  \"command\": [\"foo\"]\n}\n",
              f);
        fclose(f);
    }
    CHECK(cli_resolve_command_alias(tmp, "foo", out, sizeof out) == 1, "m7 alias hit");
    {
        char want[PATH_MAX * 2];
        snprintf(want, sizeof want, "%s/main/foo/foo/foo.ns", tmp);
        CHECK(strcmp(out, want) == 0, "m7 alias path");
    }
    CHECK(cli_resolve_command_alias(tmp, "bar", out, sizeof out) == 0, "m7 alias miss");

    /* 能力注册：未知能力返回 0；http 可注册 */
    ns_config_default(&cfg);
    ctx = ns_create(&cfg);
    CHECK(ctx != NULL, "m7 caps ctx");
    if (ctx) {
        CHECK(cli_register_cap(ctx, "nope", tmp) == 0, "m7 unknown cap");
        CHECK(cli_register_cap(ctx, "http", tmp) == 1, "m7 http cap");
        ns_destroy(ctx);
    }
    unlink(mf);
    {
        char pkgdir[PATH_MAX];
        snprintf(pkgdir, sizeof pkgdir, "%s/main/foo/foo", tmp);
        rmdir(pkgdir);
    }
    rmdir(dir2);
    rmdir(dir1);
    rmdir(tmp);
}

int main(void) {
    test_arena();
    test_i18n();
    test_parser();
    test_ctx_and_values();
    test_m1_expr_and_print();
    test_m1_expr_details();
    test_m1_number_format();
    test_m1_decl_and_scope();
    test_m1_control_flow();
    test_m1_debug_directive();
    test_m2_functions_and_exceptions();
    test_m3_arrays_and_builtins();
    test_m3_input_and_cmdargs();
    test_m4_embedding_call();
    test_m4_host_functions();
    test_m4_load_file();
    test_m5_modules();
    test_m5_module_errors();
    test_m5_module_inner();
    test_m2_call_args_and_recursion();
    test_m6_fs_capability();
    test_m7_alias_and_caps_reg();
    printf("test_core: %d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
