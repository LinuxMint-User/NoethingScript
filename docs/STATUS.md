# 当前状态

> 最后更新：2026-12-30 13:20 CST (+0800)（改本页前用 `date` 核对）。
> 现行结论以 `docs/DECISIONS.md` 的 `active` 行为准；本页只做索引。

## 分支 / 版本
- 当前分支：`c99-port`（TS→C99 移植分支，自 `main` 切出）；解释器版本 **2.8.0**（`noethingScript-Interpreter.ts:3`、`package.json`）
- 交付物与哈希：无固定交付包；模块 zip 在 `NoethingScriptModules/packages/`（独立仓库，`.gitignore` 不入库）

## 里程碑
| 阶段 | 状态 |
|---|---|
| 语言核心 + NSVM 双路径（树遍历 + 字节码 VM） | 通过 |
| 模块系统 M1–M8（2.8.0 全量上线，设计稿定稿） | 通过（2026-12-29 实测：26 项 .ns 基线 0 差异、js_global 14/14、node_inject 7/7；module-test 仅遗留首行 Tip 差异，C-018） |
| 官方模块仓库（GitHub 主 + Gitee 镜像，6 包 v2.8） | 已上线（C-011） |
| 项目架构规范化（`docs/guidelines.md`：AGENTS + 四层记录 + 目录 README） | **通过**（2026-12-29） |
| C99 移植（TS 行解释器 → C99 静态库，`c99/PLAN.md`） | **M0–M7 完成（仅解释器自更新不做，C-030）**：M0 骨架 / M1 语言核心 / M2 函数与作用域 / M3 数组与内置函数 / M4 嵌入接口（公共头定稿）/ M5 模块系统 / M6/M7 宿主适配层（`--inject`、`fs` 23 成员 + `http.download`、nsm/nsmp 命令别名自动注入 fs/http；`cli/caps.{h,c}` + `cli/json.{h,c}`；另修复核心两处对齐缺口：数组元素作 call 实参、递归帧 while/for frame_id，C-031）（2026-12-30 12:44 实测：`make -C c99 clean && make` 零告警；单测 236 项 0 失败（含泄漏检查）；基线 `ns tests: 26, diffs: 0`；`module-test` 基线 11 行逐字节一致（仅忽略首行 Tip，C-018）；`i18n-check` 一致；nsm/nsmp 冒烟与 TS 逐字节一致）；**性能优化步骤①②完成（C-033/C-034/C-035）**：2026-12-30 13:16 最新实测全局循环 94.2ms、局部 133.4ms、函数调用 90.0ms、全局数组 82.1ms、局部数组 98.8ms（C-035 补齐 `execute_call`/`execute_return` 控制流栈日志门控；单测 236/0、26 项基线 0 差异、module-baseline 一致、debug 1/2/3 与 TS 逐字节一致）；TS 基准口径已核对（TS 默认走 NSVM、非同架构；同架构 TS 行解释器下 C99 全局/函数/全局数组更快或持平，局部慢约 22%；±10% 噪声；`dist/` 不入库需先 `npm run build`，C-035） |

## 当前主线
1. C99 移植：M0–M7 已落地（`69d2a5b` M6/M7、`5d251b9` 基准文档、`7c82c9c` C-032、`efd885e` C-033 文档、`a6189c9` 优化①②，分支 `c99-port`，未推送）；C-035 补齐 `execute_call`/`execute_return` 控制流栈日志门控并核对 TS 基准口径（改动 `c99/src/interp.c` 2 行，本轮待提交）；续做方案已定（C-036）：① 先做 `ns_slot_access_fast` debug0 早退并复测；② 视结果再定是否做仅 debug0 的表达式 AST 缓存；哈希索引不做

## 关键否证（勿重试）
- C-016：模块目录按 cwd 解析 → 已由 C-008 取代（解释器文件同目录基准，2.8.0 起）
- C-017：2.8.1 曾本地提交 → 已由 C-012 取代（并入 2.8.0，历史已重写；是否曾推送远程未证实）

## 下一步
1. C99 行解释器性能优化（C-033/C-034/C-035/C-036）：步骤①②已完成；续做按 C-036 两步——① 先做 `ns_slot_access_fast` debug0 早退（1 行）并跑回归/基准；② 视①结果再决定是否做仅 debug0 的源码行级 AST 缓存；哈希索引不做；NSVM 后置（C-032）
2. C99 debug 输出对齐（C-029）：剩余为 TS 表达式求值非槽位路径日志、控制流栈 module/savedCtx dump、循环条件控制流日志；继续对齐前先由用户确认是否值得逐项复刻，或保持当前对齐范围
3. 教程式入门文档（`roadmap.md` 近期项，C-015）——同时体检 doc.md 表述与错误消息友好度

## 冷启动验收（待做）
- [ ] 用全新会话仅凭 `AGENTS.md` 跑完一轮并记录卡点。
