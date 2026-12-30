# 结论台账

> 只看 `active` 行；历史行不改写，只改状态。`状态` 只管生命周期，验证程度看 `类型`。
> 列：ID | 日期 | 主题 | 结论（≤120 字） | 类型（事实/推断/决定） | 证据 | 状态 | 取代
> 日期=登记日期（`date`）；回填的历史结论原始日期写进证据列。

| ID | 日期 | 主题 | 结论 | 类型 | 证据 | 状态 | 取代 |
|---|---|---|---|---|---|---|---|
| C-001 | 2026-12-29 | 语言特性锁定 | 2.8.0 起语言语法/语义锁定，新特性须新开设计稿；字典/复合类型、字符串 API 扩展一并暂缓 | 决定 | `roadmap.md` 决策原则 1（2026-08-16 讨论） | active | — |
| C-002 | 2026-12-29 | 版本稳定策略 | 2.8.0 起恢复稳定策略：破坏性变更只随 minor 升级发布；2.7.x 为不稳定系列 | 决定 | `README.md` 版本历史-版本策略段 | active | — |
| C-003 | 2026-12-29 | 仓库同步约定 | 只推送 GitHub；Gitee 走网页“从 GitHub 导入/同步”自动拉取，不本地提交/推送 | 决定 | 用户确认 2026-08-16（对话记录） | active | — |
| C-004 | 2026-12-29 | 提交与推送需用户同意 | `git commit` 与 `git push` 归危险操作，须用户审查同意后执行 | 决定 | 用户确认 2026-12-29 | active | — |
| C-005 | 2026-12-29 | 台账验证说法 | 验证程度用默认三级 `事实/推断/决定`；状态只用 `active/superseded/refuted` | 决定 | 用户确认 2026-12-29 | active | — |
| C-006 | 2026-12-29 | 模块书写与调用形态 | 模块只用 NS 写，JS 能力走 `registerGlobal` 注入；函数（用户/模块）只走 `call` 语句，表达式仅服务词法内置对象 | 决定 | `module-system/design.md` 确认记录 #1/#8/#17 | active | — |
| C-007 | 2026-12-29 | 模块加载机制 | 两阶段加载（依赖图检查 → 按序批量加载）+ 同步 loader（不引入 async 加载链）+ 源码缓存每模块只读一次 | 决定 | `module-system/design.md` 确认记录 #20 与 §7 | active | — |
| C-008 | 2026-12-29 | 模块目录基准 | 默认模块目录 = 解释器文件同目录 `modules/`（非 cwd）；`--modules` 支持绝对或相对 cwd，统一转绝对路径保存 | 事实 | `noethingScript-Interpreter.ts` 模块目录设置段；`implementation-deviations.md` #20；2026-08-16 实测 | active | — |
| C-009 | 2026-12-29 | 发布形态 | 发布形态 = 整个 `dist/`（解释器 JS + 模块 + nsm 配置）可整体移动；`npm run build` 自动同步 `modules/ → dist/modules/` | 事实 | `scripts/sync-modules.js`；`implementation-deviations.md` #20 | active | — |
| C-010 | 2026-12-29 | nsm 镜像优先级 | `--repo` > `.nsm-mirrors.json` 配置 > 内置默认双镜像（GitHub 主 + Gitee 镜像按序回退）；解释器自更新镜像写死双镜像 | 事实 | `modules/main/nsm/nsm/nsm.ns`；`design.md` §9.1；2026-08-16 实测 | active | — |
| C-011 | 2026-12-29 | 官方模块仓库 | GitHub `LinuxMint-User/NoethingScriptModules` 主 + Gitee `epix-xhan/NoethingScriptModules` 镜像；6 包 nsm/nsmp/stack/tools/queue/set（适配 v2.8） | 事实 | `NoethingScriptModules/README.md`（独立仓库，`.gitignore` 不入库） | active | — |
| C-012 | 2026-12-30 | 2.8.0 唯一保留版本 | 2.8.0 为唯一保留版本；原 2.8.1 提交经本地 reset+amend 并入 2.8.0（历史已重写）；无本地证据表明曾 force push 覆盖远程 | 事实 | git log `65de0ad`/`b0db4ae`（`b0db4ae` 不在 main/origin/main）；`CHANGELOG.md` 2.8.0 条目；2026-12-30 复核 | active | — |
| C-013 | 2026-12-29 | try/catch 残留帧修复 | 函数内 try/catch 提前 return 残留 EXCEPTION_STACK 标记导致外层误报 catch_no_try；`cleanupFunctionLeakFrames` 在 executeReturn/executeFunctionEndTag 清理 | 事实 | `noethingScript-Interpreter.ts:5820`（调用 5051/6550）；`CHANGELOG.md` 2.8.0 | active | — |
| C-014 | 2026-12-29 | 模块适配段规则 | 适配段 = 解释器版本前两段（2.8.0 → `v2.8`）；zip 命名 `{包}@{版本}-v{适配}.zip` | 事实 | `modules/main/nsmp/nsmp/nsmp.ns`；`implementation-deviations.md` | active | — |
| C-015 | 2026-12-29 | 开发计划优先级 | 近期教程式入门文档（含文档试金石反哺）；中期调试/开发体验优先于 Playground；远期 NSVM 深化按需、npm 发布等有人来用、CI 暂缓；官方模块仓库扩展另行考虑 | 决定 | `roadmap.md`（2026-08-16 讨论） | active | — |
| C-016 | 2026-12-29 | 模块目录曾按 cwd 解析 | 2.8.0 前实现按 cwd 解析 `modules/`，与设计稿 §7.3“解释器同目录”不符 | 事实 | `implementation-deviations.md` #20 | superseded | C-008 |
| C-017 | 2026-12-30 | 2.8.1 曾独立提交 | 2026-08-16 本地曾提交 2.8.1（nsm init 命令等），随后并入 2.8.0 并重写历史；是否曾推送远程无本地证据 | 事实 | git log（`b0db4ae` → `65de0ad`）；2026-12-30 复核 | superseded | C-012 |
| C-018 | 2026-12-29 | 回归现状 | 26 项 .ns 基线 0 差异；js_global 14/14、node_inject 7/7 通过；module-test 仅缺基线首行 Tip 提示（已知遗留） | 事实 | 2026-12-29 实测（`/tmp/reg.tmp` 等） | active | — |
| C-019 | 2026-12-29 | C99 移植首版范围 | 首版 M0–M4 = 语言核心 + 嵌入接口 + 最小 CLI/测试入口；不做 NSVM、包管理/自更新/浏览器绑定、可扩展 i18n 框架、Node 专属能力 | 决定 | 用户确认 2026-12-29（范围清单）；`c99/PLAN.md` | active | — |
| C-020 | 2026-12-29 | C99 执行引擎选择 | 只移植主路径行解释器；行为对齐并稳定后再考虑 NSVM 字节码执行器 | 决定 | 用户确认 2026-12-29 | active | — |
| C-021 | 2026-12-29 | C99 内存模型 | 解析期 arena + 运行期 string/array 引用计数；留 retain/release 与 allocator 接口；不引入 GC | 决定 | 用户确认 2026-12-29 | active | — |
| C-022 | 2026-12-29 | C99 i18n | 固定 zh/en 两套消息模板，与 TS 版逐字对齐（`--lang`）；错误含类型、行号、消息 | 决定 | 用户确认 2026-12-29 | active | — |
| C-023 | 2026-12-29 | C99 嵌入接口与产物 | 产物=C99 静态库+公共头+最小 CLI/测试入口；`input` 宿主回调、`cmdargs` 由调用方传入、宿主函数注册、按名调用脚本函数、错误回调；模块加载器由调用方配置（核心不写死路径） | 决定 | 用户确认 2026-12-29（范围清单） | active | — |
| C-024 | 2026-12-29 | C99 里程碑与验收 | M0 骨架→M1 核心→M2 函数异常→M3 数组与内置→M4 26 项 .test-baseline 全绿；M5 模块系统；M6/M7 fs/http/inject/自更新/包管理视需要 | 决定 | 用户确认 2026-12-29；`c99/PLAN.md` | active | — |
| C-025 | 2026-12-29 | C99 通用约束 | 逐字对齐 TS（bug 记台账不夹带修）；只做本阶段且公共头 M4 前可改；基线外按 TS 补 C 单测不改基线；C99+POSIX+gcc/clang（不对齐 MSVC），默认 allocator 用 malloc/free 钩子；性能基准仿照 TS `benchmarks/`，结果直接追加 | 决定 | 用户确认 2026-12-29（对话）；`c99/PLAN.md` 通用约束节 | active | — |
| C-026 | 2026-12-29 | TS 双引擎观测差异与 C99 对齐口径 | TS 默认优先跑 NSVM，可编译脚本的观测行为与行解释器不同（实测：for 循环变量未遮蔽 global、if 块内 local 报块外）；C99 首版按 C-020 对齐行解释器语义，该差异留待 NSVM 阶段 | 事实 | 2026-12-29 实测 `node dist/noethingScript-Interpreter.js` 对比 `c99/build/nscli`（/tmp/m1chk/t6,t8）；`noethingScript-Interpreter.ts` run() 约 L3414-3424（NSVM prepare 优先） | active | — |
| C-027 | 2026-12-30 | C99 M5 模块配置与错误约定 | 公共头 M5 扩展：`ns_config` 增 `module_loader`/`module_loader_user`/`module_dir`（核心不写死路径），状态增 `NS_ERR_MODULE`（模块加载错误默认输出 `[ERROR] 消息`，对齐 TS reportModuleError）；CLI 默认模块目录=可执行文件同目录 `modules/`，`--modules` 相对 cwd 解析为绝对 | 决定 | `c99/PLAN.md` M5 规格；`c99/include/noething.h`；`c99/cli/main.c`；`c99/README.md` M5 节 | active | — |
| C-028 | 2026-12-30 | C99 M5 差异口径 | 仅“模块实例随单次运行释放、跨 `ns_run` 重新加载/执行 autoinit”属已知行为差异（TS `MODULE_REGISTRY` 跨程序保留）；宿主 `ns_call` 只解析主程序函数属设计边界（模块函数仅脚本可见，非 TS 行为差异）；`autoinit` debug 日志为未验证项 | 决定 | 用户确认 2026-12-30；`noethingScript-Interpreter.ts:169,1982`；`c99/src/interp.c`（runtime_free/ns_call）；`c99/README.md` M5 节 | active | — |
| C-029 | 2026-12-30 | C99 模块 debug 输出差异与对齐范围 | 已对齐（TS 行解释器强制回退 vs C）：加载期扫描/函数注册/槽位表计数日志（debug1/2/3，含 util.inspect 风格 `FUNCTIONS` 与 `FunctionInfo` dump）、模块 autoinit global 的 `执行指令`、模块调用 debug 名用调用写法（`stack.push`）、数组形参 `{ mode, name }` 显示、数组实参查找日志、`len` 数组参数字符串化、返回值池与结果变量声明/取值日志。验证：autoinit 用例 debug2/debug3、简单模块脚本 debug1/2/3、含参数/数组返回/局部/标签的模块 debug3 均与 TS 逐字节一致；单测 212/0、26 项基线 0 差异、module-baseline 通过。残留（`module-test --debug 2` TS 4835 行 vs C 3805 行，且 TS 行解释器在 tools line57 跨模块异常处提前失败）：TS 表达式求值非槽位路径的额外日志（`解析表达式中` token 序列、`查找变量信息`/`返回数组`/`直接返回变量值`）、控制流栈 dump 的 `module`/`savedCtx` 深字段与循环条件处 `当前控制流`、模块命名空间对象 dump 字段；非 debug 行为不受影响 | 事实 | 2026-12-30 实测 `/tmp/nswork`（`ts_line.js` 强制行解释器 vs `c99/build/nscli`）；改动 `c99/src/interp.c`、`c99/src/expr.c`、`c99/src/internal.h` | active | — |
| C-030 | 2026-12-30 | C99 M6/M7 范围（仅解释器自更新不做） | C99 解释器仍属实验性质，**仅解释器自更新**（`--check-upgrade`/`--upgrade`/`--upgrade-repo`/`--force`）暂不做；M6/M7 其余照做：`--inject`、`fs`/`http` 注入能力、nsm/nsmp 命令别名与模块管理（模块是 `.ns` 脚本集合、非二进制） | 决定 | 用户确认 2026-12-30（对话原话：“自更新先不做，C99解释器还是实验性质呢”；更正：“我说的是自更新，没说模块更新也不做啊？模块自己就是个脚本集合不是二进制啊？？？”）；`c99/PLAN.md` M6/M7 节 | active | — |
| C-031 | 2026-12-30 | C99 M6/M7 宿主适配层落地 + 两处核心对齐修复 | `cli/caps.{h,c}` 实现 `fs`（23 成员：POSIX 文件操作/zip-unzip/JSON 辅助/时间环境查询）+ `http.download`（curl）经 `ns_register_host` 注册；`cli/json.{h,c}` 最小 JSON DOM；CLI 支持 `--inject` 与命令别名（manifest `command` → 入口脚本并自动注入 fs/http）；仅解释器自更新不做（C-030）。同时修复两处核心缺口：`parse_value` 支持数组元素作标量 call 实参（对齐 TS `parseValue`）；`while`/`for` 控制流块 `frame_id` 改为所属函数帧 id（`current_func_frame_id`），修复递归帧内循环错乱 | 决定 | 2026-12-30 实测：`make -C c99 clean && make` 零告警；单测 236/0（新增 24：M2 回归 4 + M6 9 + M7 11）；基线 26 项 0 差异；module-baseline 11 行一致；i18n-check 一致；nsm help/list/repos/init 与 nsmp help/pack/gen-catalog 输出及 manifest/catalog/mirrors 与 TS 逐字节一致；fs 全量能力脚本输出与生成 JSON 一致；`c99/README.md` M6/M7 现状 | active | — |
| C-032 | 2026-12-30 | C99 后续优化顺序（先优化行解释器，NSVM 后置） | C99 当前阶段先做行解释器性能优化：profile 定位全局变量查找/函数调用热路径后低风险优化（不改语言语义，靠 26 项基线与 C 单测 236 项防回归）；NSVM 字节码执行器移植后置，待性能需求或正式分发形态明确后再评估范围，避免同时维护两套执行路径的一致性成本 | 决定 | 用户确认 2026-12-30（对话原话：“行吧，那就先优化C99行解释路径”）；依据：`c99/README.md` 基准（全局 146–193k行/s vs 局部 1962–3027k行/s，函数调用 174k行/s）；关联 C-020、C-026 | active | — |
