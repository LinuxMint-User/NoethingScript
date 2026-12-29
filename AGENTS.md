# AGENTS.md

> 本文件只规定“怎么在这个项目里工作”。背景见 `README.md` 与 `docs/STATUS.md`。
> 文档索引统一见 `docs/README.md`。

## 新会话第一步（不要跳过）

0. 跑 `date '+%F %T %Z (%z)'`、`git status --short`、`git log --oneline -5`。
1. 按顺序读：`docs/STATUS.md` → `docs/DECISIONS.md` 的 `active` 行 → 需要时按 ID/小节查历史。读任何目录前先看该目录 `README.md`（没有看上级 README，仍没有就询问用户，不按文件名猜内容）。
2. 向用户复述三句话：**现在做到哪、卡在哪、下一步建议**；仅涉及改文件时需等用户确认再改，纯只读提问直接回答。

## 与用户协作

- “讨论/先看看/想想”只分析不改动；“执行/继续/开工”再动手。
- 引用用户要求用原话；不替用户总结他没说过的话，不揣测动机。
- 用户点名派子代理立刻派；不自己在主上下文啃大文件/长日志。
- 回复简短；一次只给一条可复制命令；不解释显而易见的东西。
- 删除/覆盖用户数据前先列清单并征得同意。
- 不扩大范围；不主动新建文档（journal 除外），确需新建先问。

## 危险操作清单（2026-12-29 用户确认）

默认判据：仓库内、可回退、不碰外部 = 安全（AI 直接做并报告）；出仓库 / 改系统 / 动远端 / 不可逆 = 危险（用户执行或先问）。灰区拿不准先问。

| 类别 | 例子 | 谁执行 |
|---|---|---|
| 危险 | **`git commit` 与 `git push`（含 force push）——须用户同意后再做**（用户要先审查改好的文件）；Gitee 任何本地操作（约定：只推 GitHub，Gitee 走网页“从 GitHub 导入/同步”）；`npm install` / 访问外网；覆盖或删除已发布产物（`NoethingScriptModules/packages/*.zip`、`catalog/`）；改写 `modules/main/*/manifest`；`git reset --hard` / 改历史；删除 `dist/` 或 `.test-baseline/` | 用户执行或先询问 |
| 安全 | 读文件；`npm run build`；跑测试/回归/基准；写改文档；追加 journal；`nsmp pack` 到 `/tmp` 临时目录 | AI 直接执行并报告 |

## 硬规则

- 改文件优先走 Edit/Write；纯追加（`>>` 追加到 journal/日志）默认允许，`>` 覆盖类仍需 Write/Edit。
- 先归因再改；禁止用“写状态/伪造完成”绕过问题；临时补丁带开关并征得同意。
- 产物/交付件版本规则以 `docs/PIPELINE.md` 为准；**未定义时**默认不覆盖已发布版本。
- 完成定义：只有 AI 亲自核实或用户明确实机确认的结果才记 `事实`；转述/听说算 `推断`；涉及运行行为未经确认只写“已改，待验证”。
- 探针/调试开关必须环境变量门控、默认关、不改变被测行为。
- 网络克制：不整仓 clone；查更新用项目脚本（`--check-upgrade` / `nsm refresh`）。
- 时间以系统时钟为准：写日期前跑 `date`；禁止凭记忆推断；文档用绝对日期。
- 阶段性结论及时落盘：新结论进 DECISIONS，状态变化重写 STATUS，**关键结论或实验**追加 journal。
- 更新文档后查一致性（台账状态/取代列/交叉引用/开关默认值/行号/交付物哈希）。

## 实验与验证

- 一次只验一个互斥假设；先给用户判读标准再请用户跑。
- 负结果也写进文档；同一假设或同一处改法连续两次失败就停，列互斥分支让用户选。

## 日志与证据

- 日志按 tag 检索/切片，不整文件读；先看时间线和第一个异常。
- 结论给 `file:line` 或日志行；区分已核实 / 推断 / 不确定。
- 引用 `file:line` 前重新核对；优先引用函数名或小节。
- 冲突以 DECISIONS 的 `active` 行为准；没记录问用户。

## 工作方式（派发）

- 大范围搜索、定位、读大量代码、长命令 → 派子代理，只要“结论 + 证据 + 不确定项”。
- 子代理硬预算：工具调用 ≤15 次、只查指定范围、单次读取 ≤300 行、禁止全量扫描/整文件读/追串联问题；结尾输出“结论 + 证据 + 不确定项 + 当前卡点”。
- 子代理触顶或跑飞（超预算、重复调用同一工具、输出偏题）→ 立即停止，不 resume；拆成更小的一步重新派。
- 主代理同理：先定位再局部 Read（≤200 行）；上下文用到约 70% 或收到压缩提示时，立即落盘结论并告知用户再切换会话。

## 常见坑（项目特有）

- **NS 语言约束**（写 .ns / 改模块时）：字符串字面量**不转义**（JSON 组装只能由 TS 侧代做，见 `modules/main/nsmp` 注释）；用户函数与模块函数只能 `call` 语句调用；int 拼字符串必须 `str()`；`call` 实参仅限字面量/变量/数组元素（拼接表达式先算局部变量）；顶层不能 `local`（用 `global`）；`use` 必须在 `modules ... endmodules` 头部块内；`mut` 形参调用时实参须显式 `mut x`。
- **模块目录基准**：默认 = 解释器文件同目录的 `modules/`（即 `dist/modules/`，**不是 cwd**）；`--modules` 相对 cwd 解析后存绝对路径（C-008）。改源码 `modules/` 后要 `npm run build`（自动同步 `modules/ → dist/modules/`）。
- **回归范围**：26 项 .ns 对比 `.test-baseline/*.out`；`node tests/js_global_tests.js`（14）；`node tests/node_inject_tests.js`（7）；`node dist/noethingScript-Interpreter.js module-test/main.ns` 对比 `module-test/baseline/main.out`——**module-test 基线缺首行 `Tip:`，该行差异为已知遗留**（C-018），不算失败。命令见 `docs/PIPELINE.md`。
- **打包**：`nsmp pack` 的 `--out` 必须是**绝对路径**（相对路径在 zip spawn cwd 下会错位）；`gen-catalog` 传含空格路径时注意 shell 引号。
- **推送**：GitHub 网络不稳，push 用 `timeout 120 env GIT_HTTP_LOW_SPEED_LIMIT=1000 GIT_HTTP_LOW_SPEED_TIME=30 git push ...` 包装，失败即报告让用户决策，不要无限重试；**提交与推送都须用户同意**（见危险操作清单）。
- **版本号同步位置**：`noethingScript-Interpreter.ts:3`（`NSIVersion`）、`package.json`、`package-lock.json`（2 处）、`README.md`、`CHANGELOG.md`、模块适配段 `v{版本前两段}`；`vscode-extension/package-lock.json` 里的版本号是第三方依赖，勿改。
- **模块源包 manifest**：`modules/main/*/manifest` 的 `ns` 字段 = 适配段（如 `2.8`），`nsmp pack` 会回写源目录 manifest（属“危险”清单里的改写，需注意）。

## 提交与记录

- 完成改动后先在回复里报告改动清单，**经用户同意再 `git commit` / `git push`**（见危险操作清单）；前缀 `docs:` / `fix:` / `chore:` / `refactor:`。
- 里程碑/结论变化更新 STATUS；关键结论或实验追加 journal；新结论进 DECISIONS。
- 文档之间用链接，不复制内容；索引只维护 `docs/README.md` 一份。
- 上下文切换前必须落盘结论。

## 交付格式

中文、简短；结论 + 证据；不确定标明；改完给一条命令。

## 交付前自检（10 秒）

- 归因了吗？依据是什么？
- 验证状态标对了吗？（事实 / 推断；已改待验证）
- 记录写了吗？（DECISIONS / STATUS / journal）
- 涉及交付物时，哈希与产物是否重新核对？
