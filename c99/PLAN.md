# C99 移植计划（TS 行解释器 → C99 静态库）

> 版本：v1.0（2026-12-29 定稿，用户确认）
> 状态（2026-12-30）：M0–M7 完成（仅解释器自更新不做，C-030）；行解释器性能优化已收尾（C-052，函数调用达标 60 帧）
> 详见 `../docs/STATUS.md`；分支 `c99-port`；决策台账 C-019–C-052（`../docs/DECISIONS.md`）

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
- **范围（C-030）**：仅解释器自更新（`--check-upgrade`/`--upgrade`/`--upgrade-repo`/`--force`）不做（C99 尚属实验性质）；其余照做，包括 `--inject`、`fs`/`http` 注入能力、nsm/nsmp 命令别名与模块管理（模块是 `.ns` 脚本集合，非二进制）。
- **已完成（C-031）**：`cli/caps.{h,c}`（`fs` 23 成员 + `http.download` + 命令别名解析）、`cli/json.{h,c}`（最小 JSON DOM）、CLI `--inject`；单测 236/0；nsm/nsmp 与 TS 逐字节对齐。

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

### 性能优化记录（C-032–C-052，2026-12-30）

- **总方针（C-032）**：先优化行解释器热路径，NSVM 字节码执行器后置（待性能需求或正式分发形态明确后再评估，避免双执行路径一致性成本）。
- **第一轮（C-033–C-038）**：debug=0 短路纯日志格式化 + 全局赋值内联快路径（C-034）、补控制流栈日志门控（C-035）；随后 `ns_slot_access_fast` 早退（C-037）与仅 debug=0 的源码行级 AST 缓存（C-038，上限 256 项，`runtime_free` 释放）。
- **第二轮（C-039–C-041）**：清理剩余日志格式化/成功路径 `snprintf`（C-040）；变量名哈希 + 内联比较 + 运算符分类/前缀快判（C-041，`strcmp` 22.8%→2.4%）；分配池化不做。
- **第三轮（C-042–C-043）**：`eval_top` 借用缓存 AST 名字去掉目标名/数组名 `malloc+strcpy+free`；`n_for_blocks` 快判（C-043）。
- **收尾（C-044–C-046）**：跨语言对照（C-044）；剩余空间评估（C-045）；完成 `validate_type` 内联 + `ns_val_is_num`/`ns_val_num` 热路径内联（C-046）。
- **C-046 时基准**：全局 16.5ms / 局部 16.8ms / 函数调用 30.1ms / 全局数组 12.0ms / 局部数组 11.6ms；对 TS 行解释器快 7.3–8.3x、对 TS 默认 NSVM 快约 6.1–7.2x；较优化前累计 7.6–132.8x（最新基准见 C-052 结果与 `README.md` 性能总表）。
- **验证约定**：每轮均跑 `make -C c99 check` + `baseline` + `module-baseline` + `i18n-check`，debug 1/2/3 与 TS 逐字节对拍；历史数据与细节见 `README.md` 与 `../docs/DECISIONS.md`（C-033–C-052）。
- **函数调用专题（C-047/C-048，已完成）**：C-048 实施步骤 1–3（call 热路径栈缓冲/栈参数数组、纯标识符 `parse_value` 快路径、返回赋值 debug0 快路径、剩余 `dbg_msg` 门控、`add_variable_ex` 跳过 `validate_type_logged`）：函数调用 30.1→24.1ms（-20%）；其余路径与 C-046 同噪声区间；全回归/泄漏检查/debug 1/2/3 对拍通过。帧/局部池化未做（按行 call 解析缓存与协议去分配后由 C-051/C-052 完成，见下）。
- **NSVM 收益评估（C-049，未开工）**：照搬 TS NSVM 预计仅 1.1–1.4x（TS 实测 NSVM 相对行解释器 1.12–1.25x），需新增数千行且有双路径对齐成本；优化版字节码 VM 预计循环/数组 1.5–2.5x、函数 1.3–1.7x，仍比 CPython 慢 1.5–3x；追平 CPython 接近重写执行引擎。结论：按 C-032 继续后置，除非明确需要该量级性能（明细见 `README.md` 与 `../docs/DECISIONS.md` C-049）。
- **函数调用冲 60 帧方案（C-050，后由 C-051/C-052 完成）**：目标函数调用 24.1ms→≤16.7ms（需 -31%）；仅 debug=0 两步——① 按源码行完整缓存 `call` 解析（name/args/result/实参拆分/脚本函数与目标模块解析，runtime reset 清理，上限 256），预计 -10~20%；② 视结果评估帧/局部池化与参数绑定特化（风险大）。判读：①后 <19.2ms 有效并评估②；否则 60 帧不保证，稳进需帧布局重构（接近 C-049 方案 B）。
- **C-050 步骤①结果（C-051，已完成）**：源码行 `call` 解析缓存（仅 debug=0，上限 256，runtime reset 清理）实测函数调用 24.1→20.3ms（-15.8%）；其余路径同噪声；全回归/debug 对拍通过。未达 <19.2ms 判读线，距 60 帧 16.6ms 还差约 3.7ms；步骤②（后由 C-052 以协议去分配完成，未做池化）。
- **C-050 步骤②结果（C-052，已完成，达标 60 帧）**：消除调用/返回协议每调用 8 次分配（debug0 借用 func/缓存/源行名字：`ns_var.name_borrowed`、`ns_cf_block` 借用标志、`ns_return_entry.names_borrowed`；`execute_return` 借用 params、`ret_var_name` 用 256 栈缓冲）。实测函数调用 20.3→15.5–15.8ms（-23.6%，较 C-048 24.1ms -35.7%），约 63–65fps；其余四路径 16.9–17.3 / 12.1–13.8ms 同噪声；全回归/debug 对拍通过。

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
| M4 | 26 项 `.test-baseline` 全部通过 + 嵌入接口测试（已完成 2026-12-29，C-024） | 单测 187/0；基线 26 项 0 差异 |
| M5 | 模块系统（loader 可配置，核心不写死路径；已完成 2026-12-30，C-025） | 单测 212/0；`module-test/main.ns` 对齐（除首行 Tip 差异，C-018） |
| M6/M7 | `fs`/`http`/`--inject`/包管理（仅解释器自更新不做，C-030；已完成 2026-12-30，C-031） | 单测 236/0；nsm/nsmp 冒烟（help/list/repos/init/pack/gen-catalog）与 TS 逐字节一致 |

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
