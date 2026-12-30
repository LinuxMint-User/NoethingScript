# c99 M0 骨架：libnoething.a + nscli + 单测 + 基线跑测
CC ?= gcc
AR ?= ar
CFLAGS ?= -std=c99 -Wall -Wextra -O2
CPPFLAGS += -Iinclude -Isrc -Icli
LDLIBS += -lm

BUILD := build
LIB := $(BUILD)/libnoething.a
CLI := $(BUILD)/nscli
HEADERS := include/noething.h src/arena.h src/i18n.h src/parser.h src/internal.h
LIB_SRCS := src/arena.c src/value.c src/i18n.c src/numfmt.c src/parser.c src/expr.c src/interp.c
LIB_OBJS := $(patsubst src/%.c,$(BUILD)/%.o,$(LIB_SRCS))

.PHONY: all check baseline module-baseline bench i18n-check clean

all: $(LIB) $(CLI)

$(BUILD):
	mkdir -p $(BUILD)

$(BUILD)/%.o: src/%.c $(HEADERS) | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) -c $< -o $@

$(BUILD)/main.o: cli/main.c cli/caps.h $(HEADERS) | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) -c $< -o $@

$(BUILD)/caps.o: cli/caps.c cli/caps.h cli/json.h $(HEADERS) | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) -c $< -o $@

$(BUILD)/json.o: cli/json.c cli/json.h | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) -c $< -o $@

$(LIB): $(LIB_OBJS)
	$(AR) rcs $@ $^

$(CLI): $(BUILD)/main.o $(BUILD)/caps.o $(BUILD)/json.o $(LIB)
	$(CC) $(CFLAGS) $^ -o $@ $(LDLIBS)

$(BUILD)/test_core: tests/test_core.c $(BUILD)/caps.o $(BUILD)/json.o $(LIB) $(HEADERS) | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) $< $(BUILD)/caps.o $(BUILD)/json.o $(LIB) -o $@ $(LDLIBS)

check: $(CLI) $(BUILD)/test_core
	$(BUILD)/test_core
	$(CLI) --version

$(BUILD)/bench_perf: bench/bench_perf.c $(LIB) $(HEADERS) | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) $< $(LIB) -o $@ $(LDLIBS)

bench: $(BUILD)/bench_perf
	$(BUILD)/bench_perf

baseline: $(CLI)
	STRICT=$(STRICT) bash tests/run_baseline.sh $(CLI)

# M5 验收：module-test/main.ns 对齐（忽略首行 Tip 已知差异，C-018）
module-baseline: $(CLI)
	@out=$$(mktemp); got=$$(mktemp); \
	$(CLI) --modules ../modules ../module-test/main.ns >"$$out" 2>&1; rc=$$?; \
	awk 'NR==1 && $$0 ~ /^Tip:/ {next} {print}' "$$out" >"$$got"; \
	if [ $$rc -ne 0 ]; then echo "module-test: CLI exit $$rc"; rm -f "$$out" "$$got"; exit 1; fi; \
	if diff -u ../module-test/baseline/main.out "$$got"; then \
		echo "module-test: OK（基线 11 行逐字节一致；首行 Tip 差异按 C-018 忽略）"; \
	else \
		echo "module-test: DIFF"; rm -f "$$out" "$$got"; exit 1; \
	fi; \
	rm -f "$$out" "$$got"

i18n-check:
	node scripts/gen_i18n.js --check

clean:
	rm -rf $(BUILD)
