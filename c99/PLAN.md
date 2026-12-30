# C99 移植计划（TS 行解释器 → C99 静态库）

> 版本：v1.0（2026-12-29 定稿，用户确认）
> 状态：M0–M5 + M6/M7（仅解释器自更新除外，C-030）已落地（2026-12-30；首版范围 M0–M4 + 模块系统 M5 + M6/M7 宿主适配层；见 `../docs/STATUS.md`）。分支：`c99-port`
> 决策台账：C-019–C-045（`../docs/DECISIONS.md`）

## 目标

把现有 TS 解释器（`noethingScript-Interpreter.ts`，11092 行单文件）的主路径行解释器移植为 C99 静态库 + 公共头，附带最小 CLI/测试入口；行为与 TS 版对齐，以现有 `.test-baseline` 为验收基线。

## 首版范围（M0–M4）：语言核心 + 嵌入接口 + 最小 CLI/测试入口

### 必须移植

- 语言核心：基于行的解析、显式类型、全局与局部作用域、`const`、变量声明与初始化限制、表达式、流程控制、函数、一维数组、异常、调试级别（debug）。
- 数组语义完整保留：定长、`arrfill`、元素读写、整体赋值时的引用共享、`copy` 深拷贝、只读视图与 `mut` 引用。
- 标准内置：`Math`、`String`、`Bit`、`len`、`str`、`int`、`float`、`copy`、`assert`、`print` 等 TS 版已有全部内置函数。
- 语言级特性：`cmdargs`（参数由调用方传入，核心不解析命令行）、`debug`、`input`（宿主回调，核心不直接读终端）。
- 错误信息：类型、行号、消息；zh/en 两套消息模板与 TS 版逐字对齐（现有基线可直接复用；文案由脚本从 TS 的 `LANG_PACKS` 一次性生成 C 头文件，不手抄）。
- 嵌入接口：加载源码、执行、按名调用脚本函数、参数和返回值转换、注册宿主函数、错误回调。
- 内存：解析期 arena，运行期 string/array 引用计数；提供 `retain/release` 与 allocator 接口；不引入 GC。
- 产物：C99 编译为静态库 + 公共头文件；附带最小 CLI/测试入口。
- 验收：现有 26 项 `.test-baseline` 全部通过（M4）。

### M5 再移植

- 模块系统：`use`、`from`、`inner`、`autoinit`、两阶段加载、模块前缀和命名空间。
- 模块根目录或加载器由调用方配置；CLI 默认值可保持“可执行文件同目录”，但核心不能写死为这个位置。

### M6/M7 视需要

- `fs`、`http`、`--inject`、自更新和包管理不属于语言核心，作为可选工具或宿主适配层处理；首版静态库可完全不移植。
- 范围收窄（C-030，2026-12-30）：**仅解释器自更新**（`--check-upgrade`/`--upgrade`/`--upgrade-repo`/`--force`）暂不做（C99 尚属实验性质）；M6/M7 其余照做：`--inject`、`fs`/`http` 注入能力、nsm/nsmp 命令别名与模块管理（模块是 `.ns` 脚本集合、非二进制）。
- 已完成（2026-12-30，C-031）：`cli/caps.{h,c}`（`fs` 23 成员 + `http.download` + 命令别名解析）、`cli/json.{h,c}`（最小 JSON DOM）、CLI `--inject`；单测 236/0；nsm/nsmp 与 TS 逐字节对齐。

### 首版不做

- NSVM 字节码执行器（先只做主路径行解释器）。
- 解释器自更新（C-030：C99 尚属实验性质；`--check-upgrade`/`--upgrade`/`--upgrade-repo`/`--force`）。
- 浏览器绑定。
- 可扩展的多语言框架（只保留 zh/en 两套固定消息）。
- Node 专属能力（核心只用可注册的宿主接口；`fs`/`http` 作为可选宿主适配层在 `cli/` 实现）。

## 已定技术决策

- 执行引擎：行解释器先行；行为对齐并稳定后再考虑 NSVM（C-020）。
- 内存：解析期 arena + 运行期 string/array 引用计数；留 `retain/release` 与 allocator 接口；不引入 GC（C-021）。
- i18n：zh/en 固定两套，逐字对齐 TS；CLI 提供 `--lang`（C-022）。
- 后续优化顺序（C-032，2026-12-30）：先优化行解释器热路径（全局变量查找、函数调用），NSVM 字节码执行器后置（待性能需求或正式分发形态明确后再评估移植范围，避免双执行路径一致性成本）。
- 优化三步计划（C-033，2026-12-30，perf 依据见 `README.md` 性能优化节）：① debug=0 时短路纯日志格式化（debug≥1 输出逐字节不变）；② 全局变量赋值走与局部同构的内联快路径（debug>0 保留日志路径）；③ 视复测再定哈希索引/表达式与 for 控制流解析缓存/`ns_i18n_get` 降耗。每步以 `bench_perf` + 单测 + 基线 + debug 对拍验证。进度（C-034）：① ② 已完成（2026-12-30，全局循环 30.4x / 函数调用 8.6x / 全局数组 13.4x，全回归通过，debug1/2/3 与 TS 逐字节一致）；③ 待定。补充（C-035）：补齐调用/返回控制流栈 dump 门控（函数调用 90.0ms）；TS 基准默认走 NSVM、同架构行解释器对照及 ±10% 噪声说明；步骤③候选评估已落盘（slot 缓存早退约 15–20%、AST 缓存约 25–35%、哈希不建议），等待用户决定。续做方案（C-036）：① 已完成（C-037）`ns_slot_access_fast` debug0 早退；② 已完成（C-038）仅 debug0 的源码行级 AST 缓存（上限 256 项，`runtime_free` 释放，debug≥1 走原路径）：全局 25.6ms / 局部 25.3ms / 函数调用 37.1ms / 全局数组 19.9ms / 局部数组 20.3ms，对 TS 行解释器快 3.9–6.7x、对 TS 默认 NSVM 快 3.4–5.4x，全回归/泄漏检查/debug 对拍通过。C-039 复采样：`strcmp` 23.9%、`eval_node` 9.2%、`malloc`+`cfree` 7.2%、`printf_buffer`+`dbg_msg`+`strchrnul` ~6.4%；打算：1) 低风险清理剩余日志格式化（3–5%）；2) 中等给变量/函数/模块查找加哈希或名字驻留，重评旧“哈希不做”结论（10–15%）；3) 分配池化不做；预期 25ms→18–21ms。C-040：步骤1已完成（`EX_ARRAY_ACCESS` 去掉成功路径 `snprintf`、`ns_get_array_var_logged` 去名字拷贝、热点 `dbg_msg` 加门控）：全局 23.8ms / 局部 24.1ms / 函数调用 34.7ms / 全局数组 15.8ms / 局部数组 16.4ms，对 TS 行解释器快 4.4–7.2x、默认 NSVM 快 3.9–5.8x。C-041：步骤2已完成（`ns_var` 名字哈希 + `fast_streq` 查找、`eval_binary` op 分类、缓存 key 内联比较、`global.` 前缀快判、逐行注释 `///` 快判）：全局 22.6ms / 局部 22.2ms / 函数调用 34–37ms / 全局数组 14.9ms / 局部数组 14.8ms，`strcmp` 22.8%→2.4%；步骤3（分配池化）不做。C-042 复采样与打算：热点 `eval_node` 12.4%、`malloc` 7.7%、`execute_operation` 7.1%、`eval_binary` 7.1%、`ns_expr_evaluate` 6.8%、`run_interpreter_loop` 6.5%、`strcpy` 3.9%、`validate_type` 3.8%、`cfree` 3.5%；计划 1) 借用缓存 AST 名字去掉 `eval_top` 目标/数组名 `malloc+strcpy+free`（10–15%）；2) `check_loop_var_writable` 无 `for` 快判（1–2%）；3) 可选 `validate_type` 快路径（3–5%）；不做 `eval_node` 核心/分配池化。C-043：步骤1+2已完成（`ns_expr_result` owned 标志 + `eval_top` 借用 `root->str`；`n_for_blocks` 快判）：全局 20.7ms / 局部 17.5ms / 函数调用 30.9ms / 全局数组 12.5ms / 局部数组 12.8ms，较 C-041 -8%/-21%/-17%/-16%/-14%；对 TS 行解释器快 6.0–8.0x、默认 NSVM 快 5.3–6.5x；步骤3（可选 validate_type 快路径）未做。C-044 跨语言对照：C99 比 CPython 3.15.3 慢 4~12x（4.8/4.2/11.6/3.9/4.0），比 Node 原生 JS 慢 257~2377x（历史 TS NSVM 为比 CPython 慢 20~68x、比 JS 原生慢 1000~9000x），同日比 TS 默认快 5.6–6.4x；LuaJIT 未实测。C-045 剩余优化空间评估（未开工）：1) 容易 `validate_type`/`ns_value_is_number` 合并整数快判（3–5%）；2) 函数调用专题（相对 CPython 最弱 11.6x）需单独 profile，帧/参数/分派特化或帧池可能该路径 15–25%；3) 中等分散（5–10%）：解析期存运算符、热节点内联、行缓存直达、精简 per-line 开销；4) 上限全做约 20→15–17ms（15–25%），仍慢 CPython 3–10x / Node 原生 200x+；再跨数量级需换执行模型（NSVM，C-032 后置）。

## 通用约束（各阶段通用，C-025）

1. **以 TS 为准**：TS 行为（含怪癖/疑似 bug）先逐字对齐；发现真 bug 记 `DECISIONS.md`，不在移植中夹带修复，要修另开。
2. **阶段边界**：只做里程碑表中本阶段的事，验收不过不进入下一阶段；公共头 M4 前视为 unstable 可改。
3. **基线外语义**：26 项基线未覆盖的行为，读 TS 实现对齐并补 C 单测；`.test-baseline` 本身不改。
4. **环境假设**：C99 + POSIX + gcc/clang（以 gcc 为主），不对齐 MSVC；默认 allocator 用 `malloc/free` 钩子。
5. **性能基准**：C 版以后测性能时仿照 TS 版基准（`../benchmarks/`，含 2048 端到端确定性校验思路）；测试结果直接追加记录，不覆盖历史。

## 目录与嵌入接口草案（可再调整）

```text
c99/
├── include/noething.h   # 公共嵌入头
├── src/                 # arena / value / string / array / scope / parser / eval / interp / i18n
├── cli/main.c           # 最小 CLI（--version/--help/--lang/--debug；stdin input）
├── tests/               # C 单测 + 基线跑测（nscli 跑 .ns 对比 .test-baseline/*.out）
└── Makefile             # libnoething.a + nscli + check
```

接口草案（命名可改）：

- `ns_ctx *ns_create(const ns_config *cfg)` / `ns_destroy(ctx)`
- `ns_config`：allocator（malloc/free 钩子）、output、input、error 回调、`cmdargs`（argc/argv）、`lang`、`debug`
- `ns_load_source(ctx, src, name)` / `ns_load_file(ctx, path)` / `ns_run(ctx)` / `ns_call(ctx, name, args, nargs, &ret)`
- `ns_register_host(ctx, obj, name, fn, ...)`（宿主函数注册）
- `ns_value`（tagged union）+ `ns_retain/ns_release` + C↔NS 值转换 API

回调与调用约定（M4 已定稿）：

- `output`/`input` 回调传递的字符串均为**借用**指针（仅回调期间有效，核心不释放）；`input` 返回的字符串由调用方（宿主）管理内存，核心内部拷贝。
- `print` 统一走 `output` 回调（CLI 默认写 stdout，嵌入方可覆盖），不另开直写路径。
- `ns_call` 返回的 `ns_value` 所有权归调用方（用后 `ns_release`）；实参按 `ns_value` 数组逐个按函数声明转换校验。
- `mut` 形参实参传递方式定为 `ns_value` 数组共享引用：宿主传入数组 `ns_value`，`mut` 形参元素写入直接写穿调用方数组值；非 `mut` 形参在脚本内只读；无需额外可写包装类型。
- 宿主函数注册：`ns_register_host(ctx, obj, name, fn, user)` 的 `obj` 为 NULL/空表示全局（脚本 `name(...)`），否则对象调用（`obj.name(...)`）；`args` 仅回调期间借用，返回值所有权转移给核心（核心会 `ns_release`；返回已有值先 `ns_retain`）；宿主可调用 `ns_raise_error` 抛出可被脚本 `try/catch` 捕获的异常。

## 里程碑

| 阶段 | 内容 | 验收 |
|---|---|---|
| M0 | 骨架：Makefile、嵌入接口头、arena/allocator、value RC 骨架、i18n 表框架（脚本从 TS 生成）、行解析框架、最小 CLI、基线跑测脚本（跑 `tests/*.ns` 对比 `.test-baseline/*.out`，输出 diff 统计） | `--version`/`--help` 与 TS 版对齐；空程序可跑；基线跑测可执行并给出差异数（此时非 0 仅作度量） |
| M1 | 语言核心：变量/类型/作用域/const/表达式/流程控制/`print` 等 | 基础用例与 TS 输出 diff 0 |
| M2 | 函数与作用域：`call`、`mut` 形参、返回值、递归；`try/catch/endtry` 异常；debug 级别 | 函数/异常类用例通过 |
| M3 | 数组全语义 + 内置函数全集 + `input` 回调 + `cmdargs` 传入 | 数组/内置/输入类用例通过 |
| M4 | 26 项 `.test-baseline` 全部通过 + 嵌入接口测试（已完成 2026-12-29：`ns_call`/`ns_register_host`/`ns_raise_error`/数组 API；单测 187 项 0 失败；基线 26 项 0 差异） | 基线 0 差异 |
| M5 | 模块系统（loader 可配置，核心不写死路径）——已完成 2026-12-30（`ns_config.module_loader/module_dir`、`NS_ERR_MODULE`；单测 212/0；module-test 基线 11 行一致，仅忽略首行 Tip） | `module-test/main.ns` 对齐（除已知首行 Tip 差异，C-018） |
| M6/M7 | `fs`/`http`/`--inject`/包管理（可选外围；仅解释器自更新不做，C-030）——已完成 2026-12-30：`cli/caps.{h,c}`/`cli/json.{h,c}`、`--inject`、nsm/nsmp 命令别名自动注入 fs/http；另修复两处核心对齐缺口（数组元素作 call 实参、递归帧 while/for frame_id）；单测 236/0（C-031） | nsm/nsmp 冒烟（help/list/repos/init/pack/gen-catalog 与 TS 逐字节一致） |

## 风险与对齐清单

- JS number vs C int64/double：整数 53 位语义、浮点打印格式需逐字节对齐。
- 字符串长度语义（TS 的 UTF-16 码元 vs C 的 UTF-8）需在 M1 前核对 `len`/`String.take` 等实现。
- 隐式类型转换规则（INT/FLOAT/NUMBER 混合）逐条对照 TS。
- 大量 zh/en i18n 文案逐字搬运（`LANG_PACKS`）。
- 异常与控制流栈清理语义（含 TS `cleanupFunctionLeakFrames`，C-013）。

## 参考

- 源实现：`../noethingScript-Interpreter.ts`
- 语言规范：`../doc.md`
- 基线：`../.test-baseline/*.out`、`../module-test/baseline/main.out`
- 回归命令：`../docs/PIPELINE.md`
