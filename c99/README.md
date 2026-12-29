# c99

> C99 移植目录（TS 行解释器 → C99 静态库）。当前 **M0 骨架 + M1 语言核心 + M2 函数/异常/debug 跟踪**已落地（2026-12-29）：变量/类型/作用域/const、表达式求值、流程控制、`print`、注释、`call/return`/参数/递归/`mut` 校验、`try/catch/endtry`、`assert`、`purge`、`debug` 1/2/3 跟踪日志。计划见 `PLAN.md`。

## 目录 / 文件

| 名称 | 内容 | 入库 |
|---|---|---|
| `PLAN.md` | 移植计划（首版范围 M0–M4、里程碑、嵌入接口草案、通用约束、风险清单） | 是 |
| `Makefile` | 构建 `build/libnoething.a` + `build/nscli`；`check` / `baseline` / `i18n-check` | 是 |
| `include/noething.h` | 公共嵌入头（embedding API，M4 前 unstable） | 是 |
| `src/arena.{h,c}` | allocator 钩子 + 解析期 arena | 是 |
| `src/value.c` | `ns_value` + string/array 引用计数骨架 + 值工具（clone/typeof/文本化） | 是 |
| `src/i18n.{h,c}`、`src/i18n_packs.inc` | zh/en 消息表（`i18n_packs.inc` 由脚本生成，勿手改）；`ns_i18n_format` / `ns_i18n_vformat` | 是 |
| `src/numfmt.c` | JS `Number::toString` 最短往返格式化（对齐 TS `print` 浮点输出） | 是 |
| `src/parser.{h,c}` | 行解析：拆行（对齐 `split('\n')`）+ 去空白 + 行分类（对齐 `classifyLine`）+ 标签扫描 | 是 |
| `src/expr.{h,c}` | 表达式词法/递归下降语法/求值（优先级、类型规则、错误 i18n） | 是 |
| `src/interp.c` | 上下文、运行期变量/作用域、控制流、声明/赋值/`print`、函数/异常/`assert`/`purge`、debug 跟踪日志、错误汇报、主循环、嵌入接口入口 | 是 |
| `src/internal.h` | 内部共享声明（不属公共 API） | 是 |
| `cli/main.c` | 最小 CLI（`--version`/`--help`/`--lang`/`--debug`、`--` 分隔符） | 是 |
| `scripts/gen_i18n.js` | 从 TS `LANG_PACKS` 生成 `src/i18n_packs.inc`（`--check` 校验一致） | 是 |
| `tests/test_core.c` | C 单测（arena/i18n/parser/value/ctx + M1 核心 + M2 函数/异常，含分配泄漏检查） | 是 |
| `tests/run_baseline.sh` | 基线跑测：跑 `tests/*.ns` 对比 `.test-baseline/*.out` 输出 diff 统计 | 是 |
| `build/` | 构建产物（`.gitignore` 排除） | 否 |

## 使用

```bash
make -C c99                    # 构建 build/libnoething.a + build/nscli
make -C c99 check              # C 单测 + --version 冒烟
make -C c99 baseline           # 基线跑测（STRICT=1 时有差异退出 1）
make -C c99 i18n-check         # 校验 i18n_packs.inc 与 TS LANG_PACKS 一致
node c99/scripts/gen_i18n.js   # 重新生成 i18n_packs.inc
```

## M2 现状（2026-12-29 实测）

- 单测 `test_core`：**128 checks / 0 failures**（含自定义 allocator 泄漏检查；新增 M2：call/return/递归、帧隔离、try/catch、assert 真/假/非布尔、purge、mut 标量语法错误、debug trace 期望）。
- 基线跑测：`ns tests: 26, diffs: 11`。**diff 0 共 15 项**：`comments_tests`、`edge_cases`、`for_tests`、`function_tests`、`global_vars`、`if_else_tests`、`jump_tests`、`local_vars`、`purge_tests`、`recursion_tests`、`switch_tests`、`try_catch_tests`、`type_verify`、`while_tests`、`assert_tests`。
- 剩余 11 项差异原因：数组声明/元素访问/数组参数（`array_tests`、`array_edge_tests`、`array_param_tests`、`expr_ops_tests`、`demo_test`、`return_tests`、`len_tests`）与内置函数/Math/String/Bit（`math_literals_tests`、`string_bit_tests`）、`cmdargs`（`cmdargs_tests`、`cmdargs_syntax_error`）——均属 M3。

### M2 已实现语义要点

- 函数：`scan_functions` 扫描函数表/参数/返回类型/嵌套与未闭合报错/静态 return 检查；`execute_call`（实参 parseValue、帧帧号与 `frameVarStart`、参数变量、结果变量、压栈并跳转函数体）；`execute_return`（返回变量校验、返回值池、截断局部变量、弹栈、结果变量赋值）；`execute_function_end_tag`（截断帧变量、泄漏帧检查、void 返回调用位置/非 void 无 return 报错）；递归与帧隔离。
- 异常与作用域：`try/catch/endtry` 异常栈与 `handle_exception`（跨函数帧清理局部变量并跳到 catch）；`assert`（括号条件、非布尔报错跳过断言体、假条件取下一行消息抛断言异常、真条件跳过消息与 `endasrt`）；`purge`（`all`、`all except`、`global.x`、函数内局部名清理，越界与非法 except 报错对齐）。
- debug 跟踪日志：表达式 parse trace 按 `(line, expr)` 首见缓存门控（仅首次建树输出 L2），变量读取/赋值/类型校验/声明、call/return/`:end`、assert/purge、`执行指令`/`执行操作指令`/`获得解析结果` 等站点逐字对齐 TS；函数信息/流程控制栈/空局部变量表按 Node `util.inspect` 风格 dump；局部变量读/写走槽位近似快路径时静默（对齐 TS slotBinding 行为）。

### M2 已知差异 / 待后续

- `mut` 仅允许数组参数（数组 M3），标量 `mut` 报 `func_param_mut_array_only`；`call` 实参含数组/mut 写穿待 M3。
- `return` 语句的部分 debug 站点（返回值池 dump、`handleReturnValueAssignment` 细日志）未由现有 6 个 debug 基线覆盖，待 `return_tests`（M3 数组/len 解阻）一并校验。
- 非空局部变量表/带参数函数的 debug dump 未出现在当前基线，按 `util.inspect` 近似实现，待 M3 用例校准。
- `--lang en` 的 debug 运行路径未单独跑基线（i18n 表已同步生成，文案键与 zh 一致）。

### M1 已实现语义要点（M2 复用的基础）

- 行分类/主循环：`///` 多行注释、`//` 单行注释、`:标签` 跳过与 `jump`、首行 `debug N` 跳过、`global` 预建立后主循环跳过。
- 声明：`global`/`local`/`const`、`:type` 必填、初始化器仅允许字面量/字面量表达式（`parseInitValue` 规则与错误 key 对齐）、局部变量行区间作用域与块闭合扫描、循环变量遮蔽规则。
- 表达式：赋值（含 `global.` 限定、const/类型/只读校验）、`|| && == != < > <= >= + - * / % **`、一元 `+ - !`、字符串拼接、字面量（数字/十六进制/二进制/八进制/字符串/true/false，`null`/`undefined` 字面量按 TS 拒绝）、错误 key 与行号对齐。
- 流程控制：`if/else/else if/endif`（含 `scanIfChain` 链式扫描）、`while/endwhl`、`for (local i:type=...; cond; update)/endfor`、`switch/case/default/endswc`（含 TS 的 `case` 扫描指针怪癖与无 fall-through 行为）、`break/continue`、`jump (cond) :tag`。
- `print`：走 `cfg.output` 回调；数值按 JS 最短往返格式（`1.0→1`、`0.1+0.2→0.30000000000000004`、`1e21→1e+21`、`1e-7→1e-7`），bool/字符串/undefined 对齐 JS `String(value)`。
- 错误模型：直接 `reportError` 类错误打印后继续执行；抛出型异常（表达式/赋值/解析等）打印后终止程序（M1 无 try/catch，M2 接入）；默认退出码 0 对齐 TS。

### 已知差异 / 未实现（按计划留给后续里程碑）

- 数组声明/元素访问、`Math`/`String`/`Bit`/`len`/`str`/`int`/`float`/`copy`/`arrfill`/`input`/`cmdargs`：M3（当前仅最小 `str(x)` 作为 M2 依赖前置）。
- 链式赋值 `a = b = 1`：TS 返回 assignment 描述对象导致外层类型不匹配（非致命）；C 侧暂只求值右值并赋给外层，未复刻该异常路径（边界用例，待 M3 补测）。
- `return_tests` 仍卡数组/`len`（M3）；`demo_test` 卡数组/未初始化警告。
- TS 默认 NSVM 路径与行解释器的观测差异（如 `for` 循环变量与同名 global、`if` 块内 `local`）：C 按 C-026 对齐行解释器语义，NSVM 差异不在首版范围。
- `--modules`/`--inject`/`--check-upgrade`/`--upgrade*` CLI 选项仍落入未知参数；模块系统 M5、外围能力 M6/M7。

## 注意

- 计划、通用约束与决策：`PLAN.md`、`../docs/DECISIONS.md`（C-019–C-026）。
- 分支：`c99-port`；与 `main` 上 TS 解释器并存，`dist/` 不受影响。
- `src/i18n_packs.inc` 不手改；文案从 TS 侧改后重新运行生成脚本。
