# 当前状态

> 最后更新：2026-12-29 21:40 CST (+0800)（改本页前用 `date` 核对）。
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
| C99 移植（TS 行解释器 → C99 静态库，`c99/PLAN.md`） | **M0 骨架 / M1 语言核心 / M2 函数与作用域完成**（2026-12-29 21:40 实测：单测 128 项 0 失败（含泄漏检查）；基线 26 项 diffs 11，15 项 diff 0：assert_tests/comments/edge/for/function_tests/global_vars/if/jump/local_vars/purge_tests/recursion/switch/try_catch/type_verify/while；剩余 11 项因数组/内置函数/Math/String/Bit/len/cmdargs 属 M3；`return_tests` 卡数组/len 属 M3） |

## 当前主线
1. C99 移植：M2 已完成（函数/异常/purge/debug 1/2/3 跟踪日志对齐 + 单测/文档），等待用户审查改动后提交；下一步 M3（数组与内置函数）

## 关键否证（勿重试）
- C-016：模块目录按 cwd 解析 → 已由 C-008 取代（解释器文件同目录基准，2.8.0 起）
- C-017：2.8.1 独立版本 → 已由 C-012 取代（并入 2.8.0，历史已重写）

## 下一步
1. C99 移植 M3：数组声明/元素访问/数组参数（`mut` 写穿）、`Math`/`String`/`Bit`/`len`/`str`/`int`/`float`/`copy`/`arrfill`/`input`/`cmdargs`（验收：剩余 11 项基线清零；`return_tests` 解阻后校准 return debug 日志）
2. 教程式入门文档（`roadmap.md` 近期项，C-015）——同时体检 doc.md 表述与错误消息友好度

## 冷启动验收（待做）
- [ ] 用全新会话仅凭 `AGENTS.md` 跑完一轮并记录卡点。
