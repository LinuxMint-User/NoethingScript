/* C99 嵌入版合成基准：与 benchmarks/ns_perf_bench.js 同 workload / 同口径。
 * 计时每轮包含 ns_load_source + ns_run（对应 TS NSI.run(code) 的重新解析执行），
 * 预热 1 次后跑 3 次取中位；吞吐 = 执行行数 / 中位耗时(ms)（k 行/秒）。 */
#define _POSIX_C_SOURCE 200809L
#include "noething.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

typedef struct {
    int err_count;
    ns_status last_status;
    int last_line;
    char last_msg[512];
} bench_capture;

static void discard_output(void *user, const char *text, size_t len) {
    (void)user;
    (void)text;
    (void)len;
}

static void bench_error(void *user, ns_status status, int line, const char *message) {
    bench_capture *c = (bench_capture *)user;
    c->err_count++;
    c->last_status = status;
    c->last_line = line;
    snprintf(c->last_msg, sizeof c->last_msg, "%s", message ? message : "");
}

static double now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec / 1e6;
}

static int cmp_double(const void *a, const void *b) {
    double x = *(const double *)a, y = *(const double *)b;
    return (x > y) - (x < y);
}

typedef struct {
    const char *name;
    long lines;
    const char *src;
} workload;

static const workload workloads[] = {
    {"循环累加10万(全局)", 400002,
     "global i:int = 0\n"
     "global s:int = 0\n"
     "while (i < 100000)\n"
     "    s = s + i\n"
     "    i = i + 1\n"
     "endwhl\n"},
    {"循环累加10万(局部)", 400006,
     ":locsum () -> r:int\n"
     "    local i:int = 0\n"
     "    local s:int = 0\n"
     "    while (i < 100000)\n"
     "        s = s + i\n"
     "        i = i + 1\n"
     "    endwhl\n"
     "    r = s\n"
     "    return r\n"
     ":end\n"
     "global g:int = 0\n"
     "call locsum() -> g\n"},
    {"函数调用5万", 300002,
     ":add2 (a:int) -> r:int\n"
     "    r = a + 1\n"
     "    return r\n"
     ":end\n"
     "global j:int = 0\n"
     "global t:int = 0\n"
     "while (j < 50000)\n"
     "    call add2(t) -> t\n"
     "    j = j + 1\n"
     "endwhl\n"},
    {"数组读写5万(全局)", 200002,
     "global array arr[16]:int = arrfill\n"
     "global k:int = 0\n"
     "while (k < 50000)\n"
     "    arr[k % 16] = arr[k % 16] + 1\n"
     "    k = k + 1\n"
     "endwhl\n"},
    {"数组读写5万(局部)", 200006,
     ":locarr () -> r:int\n"
     "    local array arr[16]:int = arrfill\n"
     "    local k:int = 0\n"
     "    while (k < 50000)\n"
     "        arr[k % 16] = arr[k % 16] + 1\n"
     "        k = k + 1\n"
     "    endwhl\n"
     "    r = arr[0]\n"
     "    return r\n"
     ":end\n"
     "global g:int = 0\n"
     "call locarr() -> g\n"},
};

static int bench_one(const workload *w, double *median_ms) {
    ns_config cfg;
    bench_capture cap;
    ns_ctx *ctx;
    double times[3];
    int i;

    memset(&cap, 0, sizeof cap);
    ns_config_default(&cfg);
    cfg.output = discard_output;
    cfg.error = bench_error;
    cfg.io_user = &cap;
    ctx = ns_create(&cfg);
    if (!ctx) return 1;

    for (i = 0; i < 4; i++) { /* 0=预热，1..3=计时 */
        double t0, t1;
        ns_status st;
        cap.err_count = 0;
        t0 = now_ms();
        st = ns_load_source(ctx, w->src, "bench.ns");
        if (st == NS_OK) st = ns_run(ctx);
        t1 = now_ms();
        if (st != NS_OK || cap.err_count > 0) {
            fprintf(stderr, "FAIL %s: status=%d errors=%d line=%d msg=%s\n", w->name, (int)st,
                    cap.err_count, cap.last_line, cap.last_msg);
            ns_destroy(ctx);
            return 1;
        }
        if (i > 0) times[i - 1] = t1 - t0;
    }
    ns_destroy(ctx);
    qsort(times, 3, sizeof(double), cmp_double);
    *median_ms = times[1];
    return 0;
}

int main(void) {
    size_t i;
    printf("NoethingScript C99 合成基准（libnoething.a，含 load+run，预热 1 + 3 次取中位）\n");
    printf("%-20s | %10s | %12s | %8s\n", "workload", "中位耗时", "吞吐", "行数");
    printf("--------------------------------------------------------------------\n");
    for (i = 0; i < sizeof workloads / sizeof workloads[0]; i++) {
        double ms = 0;
        if (bench_one(&workloads[i], &ms) != 0) return 1;
        printf("%-20s | %8.1fms | %9ld k行/s | %8ld\n", workloads[i].name, ms,
               (long)((double)workloads[i].lines / ms + 0.5), workloads[i].lines);
    }
    return 0;
}
