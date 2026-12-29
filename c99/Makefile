# c99 M0 骨架：libnoething.a + nscli + 单测 + 基线跑测
CC ?= gcc
AR ?= ar
CFLAGS ?= -std=c99 -Wall -Wextra -O2
CPPFLAGS += -Iinclude -Isrc
LDLIBS += -lm

BUILD := build
LIB := $(BUILD)/libnoething.a
CLI := $(BUILD)/nscli
HEADERS := include/noething.h src/arena.h src/i18n.h src/parser.h src/internal.h
LIB_SRCS := src/arena.c src/value.c src/i18n.c src/numfmt.c src/parser.c src/expr.c src/interp.c
LIB_OBJS := $(patsubst src/%.c,$(BUILD)/%.o,$(LIB_SRCS))

.PHONY: all check baseline bench i18n-check clean

all: $(LIB) $(CLI)

$(BUILD):
	mkdir -p $(BUILD)

$(BUILD)/%.o: src/%.c $(HEADERS) | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) -c $< -o $@

$(BUILD)/main.o: cli/main.c $(HEADERS) | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) -c $< -o $@

$(LIB): $(LIB_OBJS)
	$(AR) rcs $@ $^

$(CLI): $(BUILD)/main.o $(LIB)
	$(CC) $(CFLAGS) $^ -o $@ $(LDLIBS)

$(BUILD)/test_core: tests/test_core.c $(LIB) $(HEADERS) | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) $< $(LIB) -o $@ $(LDLIBS)

check: $(CLI) $(BUILD)/test_core
	$(BUILD)/test_core
	$(CLI) --version

$(BUILD)/bench_perf: bench/bench_perf.c $(LIB) $(HEADERS) | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) $< $(LIB) -o $@ $(LDLIBS)

bench: $(BUILD)/bench_perf
	$(BUILD)/bench_perf

baseline: $(CLI)
	STRICT=$(STRICT) bash tests/run_baseline.sh $(CLI)

i18n-check:
	node scripts/gen_i18n.js --check

clean:
	rm -rf $(BUILD)
