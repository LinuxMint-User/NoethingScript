# c99

> C99 移植目录（TS 行解释器 → C99 静态库）。当前 **M0 骨架 + M1 语言核心 + M2 函数/异常/debug 跟踪 + M3 数组与内置函数 + M4 嵌入接口 + M5 模块系统 + M6/M7 宿主适配层（自更新除外，C-030）**已落地（2026-12-30）：变量/类型/作用域/const、表达式求值、流程控制、`print`、注释、`call/return`/参数/递归/`mut` 校验、`try/catch/endtry`、`assert`、`purge`、`debug` 1/2/3 跟踪日志；数组全语义（`arrfill`/元素读写/整体赋值引用共享/`copy`/只读视图/`mut` 写穿/数组形参与返回值）、`Math`/`String`/`Bit`/`len`/`str`/`int`/`float`/`copy`/`input`/`cmdargs`；公共头定稿：`ns_call`、`ns_register_host`（表达式/`call` 均可调用宿主函数）、`ns_raise_error`、数组构造/访问 API；模块系统：`use`/`from`/`inner`/`autoinit`、两阶段加载、模块私有全局与函数命名空间、模块前缀（输出/警告/错误）、`ns_config.module_loader/module_dir`、`--modules`；宿主适配层：`--inject`、`fs`/`http` 注入能力、nsm/nsmp 命令别名与模块管理。计划见 `PLAN.md`。

## 目录 / 文件

| 名称 | 内容 | 入库 |
|---|---|---|
| `PLAN.md` | 移植计划（首版范围 M0–M4、里程碑、嵌入接口草案、通用约束、风险清单） | 是 |
| `Makefile` | 构建 `build/libnoething.a` + `build/nscli`（链接 `cli/caps.o`/`cli/json.o`）；`check` / `baseline` / `module-baseline` / `i18n-check` | 是 |
| `include/noething.h` | 公共嵌入头（embedding API，M4 起定稿） | 是 |
| `src/arena.{h,c}` | allocator 钩子 + 解析期 arena | 是 |
| `src/value.c` | `ns_value` + string/array 引用计数骨架 + 值工具（clone/typeof/文本化） | 是 |
| `src/i18n.{h,c}`、`src/i18n_packs.inc` | zh/en 消息表（`i18n_packs.inc` 由脚本生成，勿手改）；`ns_i18n_format` / `ns_i18n_vformat` | 是 |
| `src/numfmt.c` | JS `Number::toString` 最短往返格式化（对齐 TS `print` 浮点输出） | 是 |
| `src/parser.{h,c}` | 行解析：拆行（对齐 `split('\n')`）+ 去空白 + 行分类（对齐 `classifyLine`）+ 标签扫描 | 是 |
| `src/expr.{h,c}` | 表达式词法/递归下降语法/求值（优先级、类型规则、错误 i18n） | 是 |
| `src/interp.c` | 上下文、运行期变量/作用域、控制流、声明/赋值/`print`、函数/异常/`assert`/`purge`、debug 跟踪日志、错误汇报、主循环、嵌入接口入口、M5 模块系统（头部 uses 解析、两阶段加载、模块上下文切换、前缀/错误格式） | 是 |
| `src/internal.h` | 内部共享声明（不属公共 API） | 是 |
| `cli/main.c` | 最小 CLI（`--version`/`--help`/`--lang`/`--debug`/`--modules`/`--inject`、`--` 分隔符、stdin `input()` 回调、默认文件模块加载器、命令别名解析与自动注入） | 是 |
| `cli/caps.{h,c}` | M6/M7 宿主适配层：`fs`（23 成员）/`http.download` 能力对象（`ns_register_host` 注册，行为对齐 TS `buildFsCapability`/`buildHttpCapability`）+ 命令别名解析（manifest `command` 字段） | 是 |
| `cli/json.{h,c}` | 最小 JSON DOM 解析（能力层 `readJson*` 与 manifest `command` 解析用；支持转义/`\uXXXX` 代理对/重复键后者覆盖） | 是 |
| `scripts/gen_i18n.js` | 从 TS `LANG_PACKS` 生成 `src/i18n_packs.inc`（`--check` 校验一致） | 是 |
| `tests/test_core.c` | C 单测（arena/i18n/parser/value/ctx + M1 核心 + M2 函数/异常/数组实参与递归回归 + M3 数组/内置/input/cmdargs + M4 ns_call/宿主函数/数组 API/load_file + M5 模块加载/错误/inner + M6 fs 能力 + M7 别名/能力注册，含分配泄漏检查） | 是 |
| `tests/run_baseline.sh` | 基线跑测：跑 `tests/*.ns` 对比 `.test-baseline/*.out` 输出 diff 统计 | 是 |
| `build/` | 构建产物（`.gitignore` 排除） | 否 |

## 使用

```bash
make -C c99                    # 构建 build/libnoething.a + build/nscli
make -C c99 check              # C 单测 + --version 冒烟
make -C c99 baseline           # 基线跑测（STRICT=1 时有差异退出 1）
make -C c99 module-baseline    # M5 验收：module-test/main.ns 对齐基线（忽略首行 Tip，C-018）
make -C c99 i18n-check         # 校验 i18n_packs.inc 与 TS LANG_PACKS 一致
node c99/scripts/gen_i18n.js   # 重新生成 i18n_packs.inc
./c99/build/nscli --modules modules nsm -- list   # M7：命令别名（自动注入 fs/http）
```

## M6/M7 现状（2026-12-30 实测）

- 单测 `test_core`：**236 checks / 0 failures**（新增 24 项：M2 回归 4 [数组元素作标量 call 实参、递归函数帧内 while/if] + M6 9 [fs 文件操作/JSON 辅助/时间环境查询/错误捕获/临时目录清理/泄漏] + M7 11 [命令别名命中与未命中/能力注册错误路径]）。
- 基线：`ns tests: 26, diffs: 0`；`module-baseline` 11 行逐字节一致（C-018）；`i18n-check` 一致（zh 398 / en 398）；`make -C c99 clean && make -C c99` 零告警。
- nsm/nsmp 冒烟（C 与 TS stdout/stderr 逐字节一致）：`nsm -- help/list/repos/badcmd`、`nsm -- init`（生成 `.nsm-mirrors.json` 字节一致）；`nsmp -- help/pack`（回写 manifest 与 zip 字节一致）、`nsmp -- gen-catalog`（生成 catalog JSON 字节一致）。
- 能力对拍：`--inject` 未知能力报错一致；fs 全量能力脚本输出及 `writeManifest`/`writeCatalog`/`writeMirrorsConfig` 生成文件与 TS 逐字节一致；`fs.zip`/`fs.unzip` 与 `http.download`（本地 `file://` 成功 + 无效 URL 失败消息）输出一致。
- 范围：按 C-030，**仅解释器自更新不做**——`--check-upgrade`/`--upgrade`/`--upgrade-repo`/`--force` 仍落入未知参数。

### M6/M7 实现要点

- `--inject LIST`：逗号分隔、可多次、去空白；未知能力名按 `cli_inject_unknown`（caps=`fs, http`）退出 1（在 Tip 之前，对齐 TS）；`--inject` 缺参按 TS 记作 `undefined`。
- `fs` 成员（23 个，`obj.name()` 经 `ns_register_host` 注册）：`readFile/writeFile/exists/isDir/listDir/mkdir/remove/rename/copyFile/cwd/join/unzip/zip/readJsonField/readJsonArray/readJsonTable/writeManifest/writeCatalog/writeMirrorsConfig/now/moduleDir/interpVersion/mtime`；`http.download`（`curl -fsSL -o dest url`，120s 超时，消息 `下载失败: url` + `(curl 退出码 N)` / 无后缀）。
- 行为对齐 TS：能力错误经 `js_global_call_error` 包装抛 TypeError，可被 `try/catch`（消息与 TS 逐字一致）；`listDir` 按字母序（对齐 Node/libuv `readdirSync` 实测顺序）；JSON 输出格式 = `JSON.stringify(obj,null,2)+'\n'`（writeManifest 空 description/无 command 省略字段；writeCatalog 按 package 字典序稳定排序）；`zip` 按目录 basename 打包（cwd=父目录）、`unzip -q -o -d`；`readJsonField` 缺字段/`readJsonArray`/`readJsonTable` 非数组错误消息与 TS 一致。
- 命令别名：运行文件不存在时按 `modules_dir/{main,extra,custom}/<pkg>/manifest` 的 `command` 数组匹配，命中则加载 `<dir>/<pkg>/<pkg>/<pkg>.ns` 并自动注入 `fs`/`http`（对齐 TS `resolveCommandAlias`；同源多包按包名字母序）。
- 核心对齐修复（TS 为准，随 M6/M7 一并落地）：① `parse_value` 补数组元素作标量 call 实参 `arr[i]`/`global.arr[i]`（对齐 TS `parseValue` 数组元素分支：非负整数索引、非数组/越界/元素类型错误 i18n 对齐）；② `while`/`for` 控制流块 `frame_id` 由写死 -1 改为所属函数帧 id（`current_func_frame_id`），修复递归函数帧内循环块被外层同源码行循环复用导致控制流栈错乱（nsm `walkFiles` 递归遍历曾因此崩溃）。

### M6/M7 已知差异 / 边界

- 自更新选项仍未实现（C-030）：`--check-upgrade`/`--upgrade`/`--upgrade-repo`/`--force` 落入未知参数。
- `fs.*` 为 POSIX 等价实现：错误文本按常见 errno 对齐 Node（ENOENT/EACCES/EEXIST/ENOTDIR/EISDIR 等），未知 errno 回退 `strerror`；`join` 按 Node `path.posix.join` 常用语义（极端路径边角未逐例覆盖）；`listDir`/别名扫描按字母序对齐 Node libuv 实测顺序。
- JSON 解析器实现标准语法子集（对象/数组/字符串/数字/布尔/null、`\uXXXX` 代理对、重复键后者覆盖）；解析失败消息为近似（`Unexpected ... in JSON at position N`，Node 版本差异细节未逐字复刻）。
- `http.download` 依赖系统 `curl`、`fs.zip`/`fs.unzip` 依赖 `zip`/`unzip`（缺失时错误消息分别为 `下载失败: url` / `(unzip 未安装?)` / `(zip 未安装?)`，与 TS 同规则）。
- `call input() -> x` 在 TS 同样报 `函数 'input' 未定义`（`input()` 仅表达式可用；TS 既有行为，C 对齐保留）。

## M5 现状（2026-12-30 实测）

- 单测 `test_core`：**212 checks / 0 failures**（M5 新增 25 项：模块加载/autoinit 前缀/跨模块调用/`mut` 数组参数/跨模块异常恢复、缺失/循环/语法错误/loader 未配置、`inner` 成功与包内无此模块，均含分配泄漏检查）。
- 26 项基线：`ns tests: 26, diffs: 0`；模块验收：`make -C c99 module-baseline` → 基线 11 行逐字节一致（首行 Tip 差异按 C-018 忽略）；缺失模块报错格式与 TS 逐字一致（`--modules` 实测）。
- 验证：`make -C c99 clean && make -C c99` 零告警。

### M5 已实现语义要点

- 公共头扩展（C-027）：`ns_config.module_loader/module_loader_user/module_dir`（核心不写死模块路径，loader 返回借用源码、核心立即拷贝；`module_dir` 仅作错误路径展示前缀，NULL 按 `modules`）；`ns_status` 增 `NS_ERR_MODULE`（默认输出 `[ERROR] 消息`，对齐 TS `reportModuleError`）。
- 头部与定位：`modules` 块内解析 `use`/`from`/`as`/`inner`（格式/来源/重名/对象名冲突/`inner`+`from`/模块名非法等错误 key 与 TS 对齐）；`inner` 通过主程序文件路径向上两级定包根并读 `manifest`（`package` 非空 + `modules` 含目标，缺失/不匹配错误对齐 TS）。
- 两阶段加载：依赖图收集（定位、源码读取、环链 `a -> b -> a` 报告、diamond 复用、模块头语法错误包 `module_syntax_error`）→ 按依赖序加载（全局声明建立模块私有全局、`cmdargs param` 按默认值绑定只读全局、`autoinit` 按行执行并带模块输出前缀；失败时已报错且主程序不执行）。
- 命名空间与上下文：模块函数调用切换程序/全局/函数/返回值池上下文，模块内非限定调用与 `use` 对象点调用只解析当前模块表；`global.` 指向模块私有全局；局部变量按所属模块隔离；跨模块异常回溯还原模块上下文后由调用方 `try/catch` 捕获；模块输出/警告/错误带 `[模块 source/pkg/module] ` 前缀；`mut` 数组实参在调用方上下文解析并写穿。
- CLI：`--modules DIR`（相对 cwd 解析为绝对）与默认可执行文件同目录 `modules/`；脚本读取前解析绝对路径（供 `inner` 定位）；内置文件模块加载器。

### M5 已知差异

- 同一 `ns_ctx` 重复 `ns_run` 时模块随运行期释放并重新加载/执行 autoinit（TS `MODULE_REGISTRY` 跨程序保留模块实例；C 当前按每次运行独立重建，未做跨 run 缓存）。仅在多次 `ns_run` 且依赖模块一次性副作用或跨 run 状态时可观察；CLI 单次运行/每次新建 ctx 无影响（C-028）。
- debug 输出残留差异（2026-12-30 实测，对照 TS 行解释器强制回退，C-029）：已对齐加载期扫描/函数注册/槽位表计数日志（debug1/2/3，含 `FUNCTIONS`/`FunctionInfo` util.inspect dump）、模块 autoinit global `执行指令`、模块调用 debug 名（按调用写法如 `stack.push`）、数组形参 `{ mode, name }` 显示与查找日志、`len` 数组参数、返回值池/结果变量日志；autoinit 用例 debug2/debug3、简单模块 debug1/2/3、复杂模块 debug3 均逐字节一致。残留：`module-test --debug 2`（TS 行解释器在 tools 第 57 行跨模块异常处提前失败，非 debug 基线仍通过）TS 4835 行 vs C 3805 行，差在 TS 表达式求值非槽位路径额外日志（`解析表达式中` token 序列、`查找变量信息`/`返回数组`/`直接返回变量值`）、控制流栈 dump 的 `module`/`savedCtx` 深字段与循环条件 `当前控制流`、模块命名空间对象 dump。

### M5 设计边界

- 宿主 `ns_call` 仅按主程序函数表解析：模块函数只对脚本 `call` 可见（模块黑盒），宿主通过主程序包装函数调用；这是嵌入 API 边界，不是与 TS 的脚本行为差异（C-028）。

## M4 现状（2026-12-29 实测）

- 单测 `test_core`：**187 checks / 0 failures**（含自定义 allocator 泄漏检查；M4 新增 `ns_call` 标量/字符串/数组参数与返回值/mut 写穿/错误状态/脚本异常复用、`ns_register_host` 全局与对象函数/表达式与 `call` 调用/返回值与异常捕获/重注册覆盖/重跑保留注册表、公共数组 API、`ns_load_file`）。
- 基线跑测：`ns tests: 26, diffs: 0`（全部 26 项 `.test-baseline` 逐字节一致）。
- 验证：`make -C c99 clean && make -C c99` 零告警；`make -C c99 check` → `187 checks, 0 failures`；`make -C c99 baseline` → `diffs: 0`。

### M4 已实现语义要点

- `ns_call(ctx, name, args, nargs, &ret)`：需先 `ns_run`（未运行返回 `NS_ERR_RUNTIME`，非重入）；仅解析主程序函数表（模块函数仅脚本 `call` 可见，见 M5 设计边界/C-028）；按函数声明校验实参（标量类型兼容、数组元素类型兼容、个数严格相等）；数组按引用共享传入（`mut` 形参元素写穿调用方数组值，非 `mut` 形参在脚本内只读）；返回值所有权归调用方，void 返回 undefined；函数不存在 `NS_ERR_REFERENCE`、参数个数/空参 `NS_ERR_BADARG`、类型不符 `NS_ERR_TYPE`、脚本未捕获异常返回对应 `NS_ERR_*`（错误回调已报告）且运行期可继续复用。函数帧通过 `is_host_call` 捕获返回池值，不污染脚本结果变量。
- `ns_register_host(ctx, obj, name, fn, user)`：`obj` 空为全局（`fn(...)`），否则对象（`obj.fn(...)`）；校验合法标识符（不含点）；重复注册覆盖回调；`ns_run` 重置运行期不丢注册表；表达式与 `call ... -> r` 语句均可调用（未声明结果变量按返回值类型自动建局部变量，数组结果覆盖已有变量时要求已有变量为数组）。
- `ns_raise_error(ctx, status, message)`：宿主函数抛脚本异常（status 映射 TypeError/ReferenceError/RangeError/AssertionError 等），脚本 `try/catch` 可捕获；未捕获经错误回调报告并返回对应状态。
- 公共值 API 扩展：`ns_value_is_number`/`ns_value_number`、`ns_value_array`（构造定长数组并推断元素类型）、`ns_array_length`/`ns_array_get`（借用）/`ns_array_set`（复制写入）；公共头注释明确所有权与回调借用约定。
- 主循环抽取 `run_interpreter_loop` 供 `ns_run` 与 `ns_call` 复用（保持 26 项基线逐字节一致）。

### M3 已实现语义要点

- 数组：声明（`global/local`、`const`、`[长度表达式]`、`arrfill`/手动 `[...]`、类型/长度校验与 debug 日志）；元素读写（索引类型/范围/类型检查、debug1/2/3 站点、越界与类型错误抛异常可被 `try/catch` 捕获）；整体赋值引用共享与只读传播（`is_readonly_array` 变量层粘滞）；`copy` 深拷贝；数组形参绑定（`ref`/`mut`/`copy`/字面量、`func_mut_param_requires_mut`/`func_readonly_param_no_mut`/`arr_arg_not_array`/`array_elem_type_mismatch`/`func_array_arg_format`、`number` 兼容 WARN、数组形参不输出 add_variable 日志）；数组返回值（`return_array_elem`、返回池只读传播、`dbg_array_ret_new_var/existing_var`、结果变量共享引用）。
- 内置函数：`len`（UTF-16 码元长度/数组长度）、`str`/`int`/`float`（bool 不支持转换、JS `parseInt`/`parseFloat` 语义）、`Math.*`（含多参 `max/min`、`random`、`round=floor(x+0.5)`）、`String.*`（`take`/`findFirst`/`findLast`/`has`/`replace`/`toUpper`/`toLower`/`trim`/`char`）、`Bit.*`（`and/or/xor/not/shl/shr`，ToInt32 语义）、`input`（宿主回调）。
- `cmdargs`/头部：`parse_header_blocks` 校验 `cmdargs`/`autoinit`/`modules` 头部区块（嵌套/重复/迟到/未闭合/非法语句/param 位置等错误整程序不执行）、`param` 声明解析（默认字面量、重名/短名冲突/名称非法）、`bind_cmdargs`（默认值、布尔开关翻转默认、`--name`/短名/匿名位置参数、`cast.int`/`cast.float` 转换、全局 `const` 绑定）；主循环跳过头部声明语句，`autoinit` 体按行顺序执行。
- 调试日志对齐：`demo_test` 的 `if` 条件假、`switch` 三类日志、`for` 跳过清理的 `getVariableInfo`、函数重复调用时 TS 槽位缓存回退（`ns_slot_access_fast` 模拟 `readSlot` 失效路径）补齐；`array_tests` 全局对象 dump 键名按合法标识符不加引号。
- CLI：`cfg.input = cli_input`（stdin 读一行并去 CR/LF，静态宿主缓冲，核心只拷贝）。

### M2 已实现语义要点

- 函数：`scan_functions` 扫描函数表/参数/返回类型/嵌套与未闭合报错/静态 return 检查；`execute_call`（实参 parseValue、帧帧号与 `frameVarStart`、参数变量、结果变量、压栈并跳转函数体）；`execute_return`（返回变量校验、返回值池、截断局部变量、弹栈、结果变量赋值）；`execute_function_end_tag`（截断帧变量、泄漏帧检查、void 返回调用位置/非 void 无 return 报错）；递归与帧隔离。
- 异常与作用域：`try/catch/endtry` 异常栈与 `handle_exception`（跨函数帧清理局部变量并跳到 catch）；`assert`（括号条件、非布尔报错跳过断言体、假条件取下一行消息抛断言异常、真条件跳过消息与 `endasrt`）；`purge`（`all`、`all except`、`global.x`、函数内局部名清理，越界与非法 except 报错对齐）。
- debug 跟踪日志：表达式 parse trace 按 `(line, expr)` 首见缓存门控（仅首次建树输出 L2），变量读取/赋值/类型校验/声明、call/return/`:end`、assert/purge、`执行指令`/`执行操作指令`/`获得解析结果` 等站点逐字对齐 TS；函数信息/流程控制栈/空局部变量表按 Node `util.inspect` 风格 dump；局部变量读/写走槽位近似快路径时静默（对齐 TS slotBinding 行为）。

### M4 已知差异 / 待后续

- 局部槽位回退日志用 `ns_slot_access_fast` 近似 TS `readSlot`（函数重入同帧深时首次变量访问回退、块深变化后刷新），已通过 `demo_test` 与全部基线；极端嵌套/递归 debug 组合的日志细节仍属近似。
- 链式赋值 `a = b = 1` 的 TS 非致命赋值描述对象路径未复刻（M1 已知差异，留给后续边界补测）。
- `--lang en` 的 debug 运行路径未单独跑基线（i18n 表已同步生成，文案键与 zh 一致）。
- `ns_call` 非重入（脚本执行期间宿主回调再调用 `ns_call` 返回 `NS_ERR_RUNTIME`）；宿主函数注册表为单函数级别（同对象多函数按每次 `ns_register_host` 注册）。

### M2 已实现语义要点（M3 复用的基础）

- 行分类/主循环：`///` 多行注释、`//` 单行注释、`:标签` 跳过与 `jump`、首行 `debug N` 跳过、`global` 预建立后主循环跳过。
- 声明：`global`/`local`/`const`、`:type` 必填、初始化器仅允许字面量/字面量表达式（`parseInitValue` 规则与错误 key 对齐）、局部变量行区间作用域与块闭合扫描、循环变量遮蔽规则。
- 表达式：赋值（含 `global.` 限定、const/类型/只读校验）、`|| && == != < > <= >= + - * / % **`、一元 `+ - !`、字符串拼接、字面量（数字/十六进制/二进制/八进制/字符串/true/false，`null`/`undefined` 字面量按 TS 拒绝）、错误 key 与行号对齐。
- 流程控制：`if/else/else if/endif`（含 `scanIfChain` 链式扫描）、`while/endwhl`、`for (local i:type=...; cond; update)/endfor`、`switch/case/default/endswc`（含 TS 的 `case` 扫描指针怪癖与无 fall-through 行为）、`break/continue`、`jump (cond) :tag`。
- `print`：走 `cfg.output` 回调；数值按 JS 最短往返格式（`1.0→1`、`0.1+0.2→0.30000000000000004`、`1e21→1e+21`、`1e-7→1e-7`），bool/字符串/undefined 对齐 JS `String(value)`。
- 错误模型：直接 `reportError` 类错误打印后继续执行；抛出型异常（表达式/赋值/解析等）打印后终止程序（M1 无 try/catch，M2 接入）；默认退出码 0 对齐 TS。

### 已知差异 / 未实现（按计划留给后续里程碑）

- TS 默认 NSVM 路径与行解释器的观测差异（如 `for` 循环变量与同名全局、`if` 块内 `local`）：C 按 C-026 对齐行解释器语义，NSVM 差异不在首版范围。
- `--check-upgrade`/`--upgrade`/`--upgrade-repo`/`--force` CLI 选项仍落入未知参数（C-030：仅解释器自更新不做）；`--inject`、`fs`/`http` 注入能力、nsm/nsmp 命令别名与模块管理已落地（见 M6/M7 现状，C-031）。

## 基准（C99 版）

```bash
make -C c99 bench
```

`bench/bench_perf.c` 直接链接 `libnoething.a`，复用 `benchmarks/ns_perf_bench.js` 的 5 个合成 workload 与行数口径；每轮计时包含 `ns_load_source + ns_run`，预热 1 次 + 3 次取中位。实测（AMD Ryzen 5 5600 / Linux）：
- 2026-12-29 基线：全局变量路径明显偏慢（循环累加 10 万全局约 2806ms / 143k行/s，局部约 126ms / 3185k行/s；函数调用 5 万约 1600ms；数组读写 5 万全局约 1048ms、局部约 98ms）。
- 2026-12-30 复测（M6/M7 后）：

| workload | 中位耗时 | 吞吐 | 行数 |
|---|---:|---:|---:|
| 循环累加10万(全局) | 2749.0ms | 146 k行/s | 400002 |
| 循环累加10万(局部) | 132.2ms | 3027 k行/s | 400006 |
| 函数调用5万 | 1727.2ms | 174 k行/s | 300002 |
| 数组读写5万(全局) | 1035.7ms | 193 k行/s | 200002 |
| 数组读写5万(局部) | 102.0ms | 1962 k行/s | 200006 |

两次数据同量级（波动范围内），全局变量查找与函数调用路径仍比局部慢约 20 倍，优化留待后续迭代。

2026-12-30 优化后（C-034 日志门控与全局快路径、C-037 slot 缓存早退、C-038 AST 缓存、C-040 清理剩余格式化/日志热点、C-041 查找哈希/内联比较、C-043 借用缓存 AST 名字与 for 块快判）：

| workload | 中位耗时 | 吞吐 | 相对优化前 |
|---|---:|---:|---:|
| 循环累加10万(全局) | 20.7ms | 19289 k行/s | 132.8x |
| 循环累加10万(局部) | 17.5ms | 22890 k行/s | 7.6x |
| 函数调用5万 | 30.9ms | 9694 k行/s | 55.9x |
| 数组读写5万(全局) | 12.5ms | 16027 k行/s | 82.9x |
| 数组读写5万(局部) | 12.8ms | 15584 k行/s | 8.0x |

TS 对照口径（C-035，同机同负载，预热1+3中位；注意 TS `NSI.run` 默认走 NSVM 字节码 VM，非行解释器）：
- TS 默认 NSVM（由当前源码新编译）：全局 115.2 / 局部 89.9 / 函数调用 216.6 / 全局数组 75.8 / 局部数组 68.5ms
- TS 强制行解释器（同架构对照，临时禁用 NSVM）：131.3 / 109.2 / 245.1 / 88.2 / 80.9ms
- 同架构下（C-043 后）C99 全部路径显著更快：对 TS 行解释器快 6.0–8.0x，对 TS 默认 NSVM 快 5.3–6.5x。
- `dist/` 不入库（`.gitignore`），跑 TS 基准前先 `npm run build`。

C-043 后 `perf` 热点（`perf record -F 400`）：`eval_node` 18.9%、`ns_expr_evaluate` 11.2%、`eval_binary` 10.7%、`run_interpreter_loop` 6.6%、`eval_top` 5.6%、`ns_value_is_number` 5.1%、`execute_operation` 4.7%、`ns_get_var_info` 3.8%、`ns_find_global` 3.2%、`__strlen_avx2` 3.0%、`cfree` 2.7%、`__strcmp_avx2` 2.0%、`execute_command` 2.0%、`validate_type` 1.6%、`execute_while` 1.6%；`malloc`/`strcpy` 退出 ≥1% 热点（`strcpy` 由 3.9% 消失，`malloc` 由 7.7% 退出）。

优化顺序（C-032，2026-12-30）：先优化行解释器热路径（全局变量查找、函数调用），NSVM 字节码执行器后置（待性能需求或正式分发形态明确后再评估移植范围）。

### 性能优化：采样结果与计划（C-032 / C-033，2026-12-30）

> 注：本节及以下历史记录中的源码行号、百分比与基准数据均为当时快照，后续改动可能已移位或过时；最新结果以文末“C99 性能总表”和各条 C-0xx 实测结果为准。

`perf record ./build/bench_perf` 采样（自身耗时）：`__strcmp_avx2` **22.8%**、浮点格式化相关（`__printf_fp_buffer_1` 15.1% + `__printf_buffer` 6.7% + `hack_digit`/`mpn_*` 等）约 **30%+**、`strtod` **6.2%**、`ns_i18n_vformat` 4.2%、`ns_i18n_get` 2.2%、`ns_expr_evaluate` 自身仅 0.76%。

热点归因：
- **debug=0 仍在做纯日志格式化**：`expr_var_debug`（`src/expr.c:886`）无级别早退，无条件 `snprintf`/`%.15g`（`src/expr.c:968`）/`ns_i18n_format`，全局读每处调用两次（`src/expr.c:1640/1649`）；`has_variable_logged`/`get_variable_info_logged`（`src/interp.c:1213/1292`）无条件执行 `ns_debug_value_text`/`format_scope_bounds`；`execute_call`（`src/interp.c:4873-4879` 等）无条件 `dump_func_info`/`dump_call_args`/多次 `i18n_format`。
- **全局写入走日志慢路径**：`handle_assignment` 全局分支（`src/interp.c:2572-2579`）一行至少 3 次全表 `strcmp` + 多次 `snprintf`；局部走内联快路径（`src/interp.c:2533-2570`）——全局比局部慢约 20 倍的主因，而非表结构差异。
- **线性表查找与循环重复解析**：`ns_find_global`（`src/interp.c:1181-1187`）、`find_func` 线性 `strcmp`；`execute_for`（`src/interp.c:3065` 一带）每轮重扫 `endfor`、重建表达式 AST、数字 `strtod`。

三步计划（C-033，一次一步；每步跑 `bench_perf` + `make -C c99 check && baseline && module-baseline`，debug 输出另行对拍 TS）：
1. **日志级别短路（debug=0）**：已完成（C-034；C-035 补齐 `execute_call`/`execute_return` 控制流栈日志）。除采样列出的点外，还补齐了未门控项：非前缀全局读的 `dbg_get_var_info_global` 块、数组元素赋值 `%.0f` 索引格式化、`execute_return` 返回值/池 dump/清理后局部 dump、return 赋值路径 `ns_debug_value_text`、参数绑定与函数调用参数检查 dump、`dump_control_flow_stack` 调用/返回两处。
2. **全局赋值内联快路径**：已完成（C-034）。`handle_assignment` 在 `debug_level==0` 时全局赋值（含非 `global.` 前缀写法）走与局部同构的查找+直接写入；debug>0 保留 `has_variable`/`getVariableInfo`/`setVariable` 日志顺序。
3. **结构优化（C-036）**：① 已完成（C-037）——`ns_slot_access_fast` 在 `debug_level==0` 早退（1 行），局部循环 133.4→95.1ms、局部数组 98.8→82.0ms、函数调用 90.0→75.7ms；② 已完成（C-038）——源码行级表达式 AST 缓存（仅 debug=0 启用，上限 256 项，`runtime_free` 释放；debug≥1 走原路径）：全局 96.3→25.6ms、局部 95.1→25.3ms、函数调用 75.7→37.1ms、全局数组 80.6→19.9ms、局部数组 82.0→20.3ms，全回归/泄漏检查/debug 对拍通过。

### C-038 后复采样与后续打算（C-039，2026-12-30 13:35）

`perf record -F 400 ./c99/build/bench_perf`（263 samples，按自身耗时）：`__strcmp_avx2` 23.9%、`eval_node` 9.2%、`run_interpreter_loop` 5.3%、`ns_get_var_info` 5.2%、`eval_binary` 5.1%、`malloc`+`cfree` 7.2%、`__printf_buffer` 3.9% + `dbg_msg` 1.5% + `strchrnul` 1.0%、`execute_operation`/`validate_type`/`eval_top` 各 ~3%、其余单项 ≤2.5%。

后续打算（三档）：
1. **低风险**：已完成（C-040）——`EX_ARRAY_ACCESS` 成功路径去掉无条件 `snprintf(posbuf/namebuf)`（仅错误分支按需格式化）；`ns_get_array_var_logged` 去掉 `snprintf(name)` 拷贝改指针前移；`execute_operation`（3 处）/`execute_command`/`dbg_array_name` 的 `dbg_msg` 加 `debug_level` 门控。基准：全局 25.6→23.8ms、局部 25.3→24.1ms、函数调用 37.1→34.7ms、全局数组 19.9→15.8ms、局部数组 20.3→16.4ms（数组路径 -19~21%，其余 -5~7%）；复采样 `printf_buffer`/`dbg_msg` 退出 ≥1% 热点。
2. **中等**：已完成（C-041）——`ns_var` 增加 `name_hash`（在所有变量创建/异常保留克隆路径写入），`ns_find_global`/`ns_get_var_info`/`handle_assignment` 局部快路径/`ns_get_array_var_logged` 先用哈希过滤再内联 `fast_streq`；`eval_binary` 改 `expr_op_kind` 一次判定 op（去掉每个数值运算多次 `strcmp`）；表达式缓存键比较改内联 `expr_str_eq`；`has_global_prefix`/`str_global_prefix` 替代热路径 `starts_with("global.")`；`run_interpreter_loop` 每行先判 `line[0]=='/'` 再 `strcmp(line,"///")`。基准：全局 22.6ms、局部 22.2ms、函数调用 34–37ms（噪声区间，基本持平）、全局数组 14.9ms、局部数组 14.8ms；较 C-040 大部分路径再快 6–10%；复采样 `__strcmp_avx2` 22.8%→2.4%，`__strncmp_avx2` 退出 ≥1% 热点。
3. **不做**：降 `malloc`/`cfree`（结果克隆/字符串池化，所有权复杂、收益有限）。

现实预期：第 1、2 项均已完成，当前已全面领先 TS 4.2–6.7x，继续优化属强迫症工程收益；剩余热点分散在 `eval_node`、分配/释放、`execute_operation` 等，单项收益有限。

### C-041 后复采样与下一步打算（C-042，2026-12-30 13:52）

C-041 后 `perf` 热点：`eval_node` 12.4%、`malloc` 7.7%、`execute_operation` 7.1%、`eval_binary` 7.1%、`ns_expr_evaluate` 6.8%、`run_interpreter_loop` 6.5%、`execute_while` 4.5%、`ns_value_is_number` 3.9%、`strcpy` 3.9%、`validate_type` 3.8%、`ns_get_var_info` 3.7%、`cfree` 3.5%。

后续打算（用户确认先落盘；第 1、2 项已完成 C-043，第 3 项已完成 C-046）：
1. **推荐先做（估计整体再快 10–15%）**：`eval_top` 成功后把目标名/数组名 `malloc + strcpy` 一份、`ns_expr_result_clear` 再 `free`（`expr.c:1943/1958`），循环每条赋值都在做；debug=0 时 AST 已缓存持久，可直接借用 `root->str`（结果结构加“是否拥有”标志，非缓存/debug≥1 仍拷贝），顺带去掉 `eval_top` `EX_ASSIGN` 数组分支里未使用的 `base[512]` `snprintf`；对应 `malloc`+`cfree`+`strcpy` ≈ 15% 大头。→ **已完成（C-043）**：`ns_expr_result` 增 `target_owned`/`array_name_owned`，`eval_top` 增 `persistent` 参数（缓存命中与首次入缓存均借用 `root->str`，非缓存/debug≥1 仍拷贝），`ns_expr_result_clear` 按拥有标志释放；删除未用 `base` snprintf 改 `str_global_prefix`。
2. **顺手低风险（估计 1–2%）**：`check_loop_var_writable` 每次赋值扫控制流栈找 `for` 循环变量，加 `for` 块计数器，无 `for` 时直接跳过。→ **已完成（C-043）**：`ctx->n_for_blocks` 在 `cf_push`/`cf_pop` 增减、`runtime_free`/模块 reset 清零，`check_loop_var_writable` 首行 `if (n_for_blocks==0) return`。
3. **可选（估计 3–5%，已完成 C-046）**：`validate_type`+`ns_value_is_number`（C-043 后仍合计 ~6.7%）每次赋值重复类型/整数判断，可对已是整数值的快速路径减少重复 `floor/isnan/isinf`。
4. **不做/不建议**：`eval_node` 核心求值（18.9%）；`ns_expr_evaluate`/`execute_operation` 自身开销（合计 ~16%，改动较大）；分配池化（C-039 步骤3 原定不做）。

C-043 实测结果（2026-12-30 13:53）：全局 20.7ms（19289 k行/s）、局部 17.5ms（22890）、函数调用 30.9ms（9694）、全局数组 12.5ms（16027）、局部数组 12.8ms（15584）；较 C-041：-8%/-21%/-17%/-16%/-14%；对 TS 行解释器快 6.0–8.0x、默认 NSVM 快 5.3–6.5x；全回归/泄漏检查/debug 1/2/3 对拍通过。原预期只做 1+2 改善 10% 量级，实际超出（局部/函数/数组 14–21%）。

C-046 实测结果（2026-12-30 14:07）：C-042 第 3 步完成——`validate_type` 改 `static inline` 并直接按 `ns_value` kind/字段判定（`NS_VAL_INT` 直接通过，NUMBER/FLOAT 一次 `as.f` 检查），`internal.h` 新增热路径内联 `ns_val_is_num`/`ns_val_num` 替换 expr.c/interp.c/value.c 热调用（公共 `ns_value_is_number`/`ns_value_number` 保留）。基准：全局 16.5ms（24297 k行/s）、局部 16.8ms（23827）、函数调用 30.1ms（9973）、全局数组 12.0ms（16735）、局部数组 11.6ms（17225）；较 C-043：-20%/-4%/-3%/-4%/-9%；对 TS 行解释器快 7.3–8.3x，对同日 TS 默认 NSVM 快约 6.1–7.2x；全回归/泄漏检查/debug 1/2/3 与 TS 逐字节一致。

### 跨语言对照（C-044，2026-12-30 14:02）

同机（AMD Ryzen 5 5600 / linux）同 5 个合成负载；C99 为 `make -C c99 bench`（1 预热+3 中位，含 load+run）；CPython 为临时同构脚本（Python 3.15.3，1 预热+3 中位，定义与预热不计入）；Node 原生 JS 取 `node benchmarks/ns_perf_bench.js` 稳态中位（200 预热+100 次，微秒级，倍率仅供参考）；TS 默认取同一脚本 CURR（Node v24.22.3）。历史口径见 `../bytecode-vm/guide.md`：TS NSVM 当时比 CPython 慢 20~68x、比 LuaJIT/JS 原生慢 1000~9000x。

| workload | C99 现在 | CPython 3.15 | C99 比 CPython | Node 原生 JS | C99 比 JS 原生 | TS 默认（同日） | C99 比 TS |
|---|---:|---:|---:|---:|---:|---:|---:|
| 循环累加10万(全局) | 20.7ms | 4.33ms | 慢 4.8x | 0.068ms | 慢 304x | 118.7ms | 快 5.7x |
| 循环累加10万(局部) | 17.5ms | 4.17ms | 慢 4.2x | 0.068ms | 慢 257x | 101.7ms | 快 5.8x |
| 函数调用5万 | 30.9ms | 2.67ms | 慢 11.6x | 0.013ms | 慢 2377x | 198.9ms | 快 6.4x |
| 数组读写5万(全局) | 12.5ms | 3.18ms | 慢 3.9x | 0.034ms | 慢 368x | 78.0ms | 快 6.2x |
| 数组读写5万(局部) | 12.8ms | 3.23ms | 慢 4.0x | 0.034ms | 慢 376x | 71.1ms | 快 5.6x |

结论：对 CPython 从 TS 时代“慢 20~68x”缩到 **慢 4~12x**（循环/数组约 4x，函数调用最弱 ~11.6x）；对 Node 原生 JS 从“慢 1000~9000x”缩到 **慢约 257~2377x**（函数调用因 V8 内联到 0.013ms 被放大）；LuaJIT 未实测，按 C99 比 TS 快 ~6x 推算仍慢数百至上千倍。本质上仍受“行解释器 vs JIT/成熟字节码”限制——从非常慢到一般慢，函数调用是最弱项。

### C99 性能总表（C-052 后，2026-12-30 14:36）

单位 ms（越小越快）；C99 最新为 C-052 后两次测量区间；初始 C99 为优化前基线（C-034 前）；TS 行解释器/TS 默认 NSVM 为同日实测；CPython 3.15.3 与 Node 原生 JS 为 C-044 同日口径。口径备注同上一节（C99/TS/CPython 1 预热+3 中位、C99 含 load+run；Node JS 为项目稳态中位微秒级、倍率仅供参考；噪声 ±10%）。

| 负载 | C99 最新 | 初始 C99 | TS 行解释器 | TS 默认 NSVM | CPython 3.15.3 | Node 原生 JS |
|---|---:|---:|---:|---:|---:|---:|
| 循环累加10万(全局) | 16.9–17.3 | 2749.0 | 131.9 | 116.5 | 4.33 | 0.068 |
| 循环累加10万(局部) | 17.1–17.3 | 132.2 | 105.7 | 93.4 | 4.17 | 0.068 |
| 函数调用5万 | **15.5–15.8** | 1727.2 | 248.5 | 199.6 | 2.67 | 0.013 |
| 数组读写5万(全局) | 12.1–12.3 | 1035.7 | 87.4 | 74.7 | 3.18 | 0.034 |
| 数组读写5万(局部) | 12.4–13.8 | 102.0 | 79.9 | 68.5 | 3.23 | 0.034 |

C99 最新相对各列的倍率：

| 对比对象 | 全局循环 | 局部循环 | 函数调用 | 全局数组 | 局部数组 | 区间 |
|---|---:|---:|---:|---:|---:|---:|
| 相比初始 C99 提速 | 约 163x | 约 7.7x | 约 111x | 约 86x | 约 8.2x | 7.7–163x |
| 比 TS 行解释器快 | 7.8x | 6.2x | 16.0x | 7.2x | 6.4x | 6.2–16.0x |
| 比 TS 默认 NSVM 快 | 6.9x | 5.5x | 12.9x | 6.2x | 5.5x | 5.5–12.9x |
| 比 CPython 慢 | 3.9x | 4.1x | 5.8x | 3.8x | 3.8x | 3.8–5.8x |
| 比 Node 原生 JS 慢 | 249x | 251x | 1192x | 356x | 365x | 249–1192x |

结论：函数调用与数组读写已在 60 帧（16.67ms）内，循环约 17ms 在 60 帧边界附近；相对 C-044 时函数调用对 CPython 差距由约 11.6x 缩至约 5.8x。

### 剩余优化空间评估（C-045，2026-12-30 14:04；第 1 档后由 C-046 完成）

当前 perf 热点（C-043 后）：`eval_node` 18.9%、`ns_expr_evaluate` 11.2%、`eval_binary` 10.7%、`run_interpreter_loop` 6.6%、`eval_top` 5.6%、`ns_value_is_number` 5.1%、`execute_operation` 4.7%、`ns_get_var_info` 3.8%、`ns_find_global` 3.2%、`__strlen_avx2` 3.0%、`cfree` 2.7%、`__strcmp_avx2` 2.0%、`execute_command` 2.0%、`validate_type` 1.6%、`execute_while` 1.6%。

分档评估：
1. **容易（预计整体 3–5%）**：C-042 第 3 步——`validate_type`+`ns_value_is_number` 合计 6.7%，赋值处已为整数时跳过重复 `floor/isnan/isinf` 判断；改动小风险低。
2. **单独看函数调用（相对 CPython 最弱 11.6x）**：当前 30.9ms（5 万次）vs CPython 2.67ms；瓶颈大概率在帧创建/销毁、参数绑定、分派与查找；若做函数调用特化/帧池，可能该路径再快 15–25%，但需先按该 workload 单独 profile，中等改动。
3. **中等分散（整体 5–10%）**：`eval_node`/`eval_binary` 把运算符类型在解析期存入 AST 节点（现每轮 `expr_op_kind` 重判）、热节点内联；`ns_expr_evaluate`/`run_interpreter_loop` 行缓存改按行号直达、精简结果结构 `memset`/每行分发。
4. **量级上限**：全部做完乐观估计 5 个基准从 ~20ms 压到 15–17ms（再快 15–25%），仍比 CPython 慢 3–10x、比 Node 原生 JS 慢 200x+；要再跨数量级只能换执行模型（NSVM 字节码/编译式），C-032 已后置；当前“行解释器 + 缓存 AST”架构收益接近上限。

建议：只做第 1 档收尾，或转去剩余功能/对齐事项（C-029 调试输出对齐等）；函数调用专题优化需先单独 profile 再定方案。

### 函数调用专题调查（C-047，2026-12-30 14:12；步骤 1–3 后由 C-048 完成）

方法：perf 被 `perf_event_paranoid=2` 拒绝，改用 gprof（`-O2 -pg`，临时 harness `/tmp/bench_fn.c` 重复 30 轮，仅测 `函数调用5万` 负载）；并用拆分脚本测空循环/无加法函数体确认瓶颈。事实：空循环 5.7ms/轮、函数体仅 `r=a` 29ms/轮、完整 `r=a+1` 30ms/轮 → 函数体本身不是瓶颈，约 24ms（80%）为调用/返回协议开销。

gprof 占比（采样近似，每 5 万次调用）：
- `execute_call` inclusive 38%（自身 9.5%）：每次调用重跑 `parse_value`（6%）`解析 add2(t)`，连带 3 次 `dup_span`（5.2% 全程序）、`is_pure_string_literal`/`match_decl_number_regex` 正则、重复查变量；每次调用 2 次 `add_variable_ex`（7.7%：参数 `a` 与返回变量 `r`）、1 次 `default_value_for_dtype`（3.9%）；30 轮共 25.5M 次分配/释放（约 17 次 `malloc`/`free` per call）；`dbg_msg` 仍调 4.5M 次（4.5%，debug=0 空调用）。
- `execute_return` inclusive 19%：`handle_return_value_assignment_inner` 11%（内部 `has_variable_logged` 3% + `set_variable` 等日志慢路径）、`return_pool_take` 2.8%、`truncate_locals`/`cleanup_function_leak_frames`、2 次 `ns_value_clone`/调用。
- 表达式 AST 缓存覆盖不到 `call` 语句的参数解析，是 call 路径仍慢的根因。

方案（均仅 debug=0，debug≥1 走原路径）：
1. 按源码行缓存 `call` 语句解析结果（函数名、实参 AST、返回目标），去掉每次调用的 `parse_value`/`dup_span`/正则（预计该路径 -15~20%）；
2. 返回赋值接入 debug0 快速路径（仿 `handle_assignment` 直接查找+校验+写入，跳过 `has_variable_logged`/`set_variable`）（预计 -8~12%）；
3. 门控剩余 `dbg_msg` 热点调用 + 简单函数参数/返回槽初始化去冗余（预计 -5~8%）；
4. 帧/局部变量池化：风险较大、收益不确定，暂不做。

预期：合计乐观 30.1ms → 约 22–25ms（-17~27%），仍到不了 CPython 的 2.67ms（需帧布局/调用约定整体重写）。风险：call 缓存生命周期须随源重载清理；返回快路径要严格对齐现有查找/报错/模块 owner 顺序；由 236 单测、26 基线、module-baseline、debug 1/2/3 对拍兜底。后由用户确认实施（见下 C-048 结果）。

C-048 实施结果（2026-12-30 14:22）：完成上述 1–3 项（call 热路径栈缓冲/栈参数数组、纯标识符 `parse_value` 快路径、返回赋值 debug0 快路径、剩余 `dbg_msg` 门控、`add_variable_ex` debug0 跳过 `validate_type_logged`）。基准：函数调用 **30.1→24.1ms（-20%，12446 k行/s）**，其余全局 16.6 / 局部 16.2 / 全局数组 11.8 / 局部数组 12.1ms（与 C-046 同噪声区间）；对 TS 行解释器快约 7.4–10.3x、对同日 TS 默认 NSVM 快约 6.2–9.1x。全回归/泄漏检查/debug 1/2/3 与 TS 逐字节一致。帧/局部池化与按行 call 全量缓存未做。

原则：不改语言语义；每步先写假设与判读标准；负结果也落盘；同一假设连续两次失败即停下列分支。待核对观察（本次不修）：局部赋值快路径（`src/interp.c:2650-2654`）未做模块 owner 过滤，与慢路径（`src/interp.c:1250`）可能不一致。

### NSVM 引入收益评估（C-049，2026-12-30，未开工）

依据：同日 TS 行解释器 131.9/105.7/248.5/87.4/79.9ms vs TS 默认 NSVM 116.5/93.4/199.6/74.7/68.5ms → NSVM 相对 TS 行解释器仅快 **1.12–1.25x**；C99 当前已靠 debug0 门控 + 行级 AST 缓存省掉 TS NSVM 能省的大部分解释开销，且行解释器已全面领先 TS 两引擎 6–10x。分三档评估：

| 方案 | 内容 | 预计收益 | 预计落点（5 负载） | 代价 / 风险 |
|---|---|---|---|---|
| A 照搬 TS NSVM | 复刻 TS 字节码 VM | 1.1–1.4x（耗时 -10~30%） | 循环 12–15ms、函数 19–22ms、数组 9–11ms | 新增数千行 C + 双执行路径语义对齐风险；比 TS 能省的少 |
| B 优化版字节码 VM | 局部/全局槽位索引、值栈、热操作内联，摆脱字符串查找 | 循环/数组 1.5–2.5x、函数调用 1.3–1.7x | 循环 7–11ms、函数 14–18ms、数组 5–8ms | 工作量大，接近重写执行核心；仍比 CPython 慢 1.5–3x |
| C 追平/超过 CPython | B + 帧/变量槽重构 + 值表示优化 | 需再跨数量级 | — | 基本是重写执行引擎 |

结论：建议按 C-032 继续后置 NSVM；A 投入产出比低，B 仅在明确需要该量级性能时再立项，C 视作新项目级工作。评估结论已落盘 `../docs/DECISIONS.md`（C-049）。

### 函数调用进一步优化方案（C-050，2026-12-30，先落盘）

目标：函数调用从 24.1ms 压到 ≤16.6ms（60 帧，需再降 31%）。仅 debug=0，两步推进：

1. **按源码行完整缓存 `call` 解析**（先做）：以源码行参数指针 + 调用方模块为 key，缓存解析出的函数名、实参字符串、返回目标、拆分后的实参字符串数组，以及脚本函数/目标模块解析结果；缓存随 `runtime_free` 清理（每次 `ns_run` 重置），上限 256 项。预计 24.1→19–22ms（-10~20%）。
2. **帧/局部变量池化与参数绑定特化**（视第 1 步结果再定）：风险较大、收益不确定，需单独 profile 后定范围；预计再 -10~20%，与第 1 步叠加乐观约 16–18ms。

判读标准：第 1 步后 <19.2ms（-20%）视为明显有效并继续评估第 2 步；若第 1 步仅 -5~10% 或第 2 步收益不足，则 60 帧不保证，稳进需帧布局重构（接近 C-049 方案 B）。每步跑全回归（236 单测/26 基线/module-baseline/i18n-check）与 debug 1/2/3 对拍，不改语言语义。

第 1 步实施结果（C-051，2026-12-30 14:31）：`internal.h` 增 `ns_call_cache_entry`/`ctx->call_cache`，`interp.c` 实现源码行指针+调用方模块为 key 的解析缓存（name/args_str/result_var、split 实参、脚本函数/target_mod，上限 256，`runtime_free` 清理）。基准：**函数调用 24.1→20.3ms（-15.8%，14792 k行/s）**，其余全局 16.6 / 局部 16.4 / 全局数组 11.8 / 局部数组 11.8ms（同噪声）。未达判读线 <19.2ms；距 60 帧 16.6ms 还差约 3.7ms（-18%），第 2 步（帧/局部池化等）待定。全回归/泄漏检查/debug 1/2/3 对拍通过。

第 2 步实施结果（C-052，2026-12-30 14:36）：针对 gprof 剩余热点（`add_variable_ex` 12.9%、malloc/free 12.9%、`execute_return` 6.5%）消除调用/返回协议每调用约 8 次分配：
- `ns_var.name_borrowed` + `add_variable_ex(..., borrow_name)`：debug0 形参与返回变量槽借用 `func` 内稳定名字（去掉 2 次 `xstrdup`/`free`）；
- `ns_cf_block` 借用标志：debug0 函数帧借用 `func->name` 与调用缓存中的返回变量名（去 2 次分配）；
- `ns_return_entry.names_borrowed`：debug0 返回值池借用函数名与 return 源行变量名（去 2 次分配+释放）；
- `execute_return`：返回值变量名直接借用源行 params（去 `dup_span`/`free`），`ret_var_name` 改 256 字节栈缓冲（超长才堆分配，去 `xstrdup`）。

基准（两次）：**函数调用 20.3→15.5–15.8ms（-23.6%，19318 k行/s；较 C-048 24.1ms -35.7%）**，达到 60 帧（15.5–15.8 < 16.67ms，约 63–65fps）；其余全局 16.9–17.3 / 局部 17.1–17.3 / 全局数组 12.1–12.3 / 局部数组 12.4–13.8ms（同噪声/±10% 内）。对 TS 行解释器（131.9/105.7/248.5/87.4/79.9ms）快约 6.2–16.0x、对 TS 默认 NSVM（116.5/93.4/199.6/74.7/68.5ms）约 5.5–12.9x；对 CPython 函数调用差距缩至约 5.8x（原 11.6x）。全回归/泄漏检查/debug 1/2/3 对拍通过。

## 注意

- 计划、通用约束与决策：`PLAN.md`、`../docs/DECISIONS.md`（C-019–C-052）。
- 分支：`c99-port`；与 `main` 上 TS 解释器并存，`dist/` 不受影响。
- `src/i18n_packs.inc` 不手改；文案从 TS 侧改后重新运行生成脚本。
