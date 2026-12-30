# 当前状态

> 最后更新：2026-12-30 12:32 CST (+0800)（改本页前用 `date` 核对）。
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
| C99 移植（TS 行解释器 → C99 静态库，`c99/PLAN.md`） | **M0–M5 完成**：M0 骨架 / M1 语言核心 / M2 函数与作用域 / M3 数组与内置函数 / M4 嵌入接口（公共头定稿）/ M5 模块系统（`use`/`from`/`inner`/`autoinit`、两阶段加载、模块前缀与命名空间、可配置 loader、CLI `--modules`）（2026-12-30 10:43 实测：`make -C c99 clean && make` 零告警；单测 212 项 0 失败（含泄漏检查）；基线 `ns tests: 26, diffs: 0`；`module-test` 基线 11 行逐字节一致（仅忽略已知首行 Tip，C-018））；M6/M7 范围见 C-030（仅解释器自更新不做） |

## 当前主线
1. C99 移植：M5 模块系统与 C-029 debug 对齐已提交（`443be6c`，分支 `c99-port`，未推送）；`use`/`from`/`inner`/`autoinit`、两阶段加载、模块命名空间/前缀、可配置 loader、`--modules`；单测 212 项 0 失败；26 项基线 0 差异；module-test 对齐基线 11 行，仅忽略首行 Tip；差异口径见 C-028；debug 残留见 C-029；M6/M7 仅解释器自更新不做（C-030），其余（`--inject`/`fs`/`http`/nsm/nsmp 模块管理与命令别名）照做

## 关键否证（勿重试）
- C-016：模块目录按 cwd 解析 → 已由 C-008 取代（解释器文件同目录基准，2.8.0 起）
- C-017：2.8.1 曾本地提交 → 已由 C-012 取代（并入 2.8.0，历史已重写；是否曾推送远程未证实）

## 下一步
1. C99 debug 输出对齐（C-029）：剩余为 TS 表达式求值非槽位路径日志、控制流栈 module/savedCtx dump、循环条件控制流日志；继续对齐前先由用户确认是否值得逐项复刻，或保持当前对齐范围
2. C99 M6/M7（C-030 仅解释器自更新暂不做）：`--inject` + `fs`/`http` 注入能力（POSIX 文件操作/zip-unzip/JSON 辅助/时间环境查询、`curl` 下载）+ nsm/nsmp 命令别名与模块管理（模块为 `.ns` 脚本集合，照常移植并冒烟）；**仅解释器自更新（`--check-upgrade`/`--upgrade`/`--upgrade-repo`/`--force`）暂不做**（C99 尚属实验性质）；性能基准优化（全局变量/函数调用路径）仍为可选项
3. 教程式入门文档（`roadmap.md` 近期项，C-015）——同时体检 doc.md 表述与错误消息友好度

## 冷启动验收（待做）
- [ ] 用全新会话仅凭 `AGENTS.md` 跑完一轮并记录卡点。
