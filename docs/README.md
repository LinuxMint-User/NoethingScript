# 文档索引

> 最后更新：2026-12-29 13:36 CST (+0800)。
> 权威顺序：`STATUS.md` → `DECISIONS.md` 的 `active` 行 → 其他文档。冲突以台账为准。

## 现行

| 文件 | 用途 |
|---|---|
| `STATUS.md` | 当前事实、里程碑、下一步（重写，≤60 行） |
| `DECISIONS.md` | 结论台账（一行一条，带状态；推翻只改状态） |
| `RECORDING.md` | 记录规范（四层结构、台账规则、时间规范） |
| `PIPELINE.md` | 分层归因（层 1 构建打包 / 层 2 运行时）+ 产物版本规则 + 固定命令 |

## 参考（相对稳定）

| 路径 | 用途 |
|---|---|
| `../README.md` | 项目入口（定位、特性、快速开始、目录结构；英文版 `../README.en.md`） |
| `../AGENTS.md` | 协作规范（危险操作清单、硬规则、常见坑） |
| `../doc.md` | 语言规范手册（语法、内置对象、cmdargs、模块系统章节） |
| `../CHANGELOG.md` | 版本历史（按版本倒序） |
| `../roadmap.md` | 发展计划（路线图、里程碑、决策原则） |
| `../module-system/design.md` | 模块系统设计（定稿 v0.10，含确认记录 #1–#31） |
| `../module-system/implementation-deviations.md` | 实现与设计偏差记录（#1–#20，不删历史） |
| `../module-system/self-host-repo-guide.md` | 自托管模块仓库指南（nsm/nsmp 仓库结构、清单、地址约定） |
| `../bytecode-vm/design.md` | NSVM 指令集设计蓝图（v0.3） |
| `../bytecode-vm/guide.md` | NSVM 实现说明 |
| `../tests/tests_goals.md` | 测试目标清单 |
| `../c99/PLAN.md` | C99 移植计划（首版范围 M0–M4、里程碑、嵌入接口草案、风险清单） |
| `guidelines.md` | 项目规范模板（本仓库规范的来源；非项目现行文档，改造参考用） |
| 各目录 `README.md` | 目录内容、入库规则、重建/使用命令（`../benchmarks/`、`../bytecode-vm/`、`../examples/`、`../module-system/`、`../module-test/`、`../modules/`、`../scripts/`、`../tests/`、`../vscode-extension/`、`../c99/`） |

## 过程与历史

| 路径 | 用途 |
|---|---|
| `journal/` | 按月过程记录（非权威；`journal/YYYY-MM.md`） |
| `../module-system/module-system-conclusions.md` | 2026-08-10 讨论结论存档（已吸收进 design.md，**冻结历史**，顶部有横幅） |

## 阅读建议

- 新会话按 `AGENTS.md` 的“新会话第一步”读；历史文档只按 ID/小节查。
- 增删文档只改本文件；其他位置链接到本文件。
