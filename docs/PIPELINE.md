# 分层归因 / 产物版本 / 固定命令

> 启用自 `docs/guidelines.md` §3.1（分层归因）+ §3.2（产物版本与固定命令）。

## 1. 层定义

| 层 | 内容 | 何时重做 |
|---|---|---|
| 层 1 = 生成/构建 | `noethingScript-Interpreter.ts` --`tsc`--> `dist/noethingScript-Interpreter.js`；`scripts/sync-modules.js` 同步 `modules/ → dist/modules/`；`modules/main/<包>/` --`nsmp pack`--> `NoethingScriptModules/packages/{包}@{版本}-v{适配}.zip`；`packages/*.zip` --`nsmp gen-catalog`--> `catalog/main.manifest.json` | 改源码/改模块源后重新生成 |
| 层 2 = 运行时/框架 | 解释器本体（行解释器 + NSVM 字节码）、模块加载器、`nsm`/`nsmp` 运行时脚本 | 只补平台能力，禁止兜底层 1 |

归因三问：① 产物有对应项？② 运行证据触发？③ 产物与输入一致？三问都为“是”仍卡 → 沿调用链查“谁应该调它”，排除后再判层 2。

## 2. 产物版本规则

- `dist/`：构建产物，每次 `npm run build` **覆盖**，不入库（`.gitignore`）；从零重建 = `npm install && npm run build`（含 `modules/ → dist/modules/` 同步）。
- 模块 zip（`NoethingScriptModules/packages/`）：`{包}@{版本}-v{适配}.zip`，适配段 = 解释器版本前两段（2.8.0 → `v2.8`）；**新版发布时替换旧适配段 zip，历史靠 NoethingScriptModules 仓库 git 留档**（覆盖式发布，C-014）。
- `vscode-extension/*.vsix`：`.gitignore` 排除，本地产物。
- `.test-baseline/*.out`、`module-test/baseline/main.out`：回归基线（入库，随测试有意更新）。
- `NoethingScriptModules/`：独立 git 仓库（`.gitignore` 排除）；从零重建 = clone 官方模块仓库，或用 `nsmp pack` + `gen-catalog` 重新生成（C-011）。

## 3. 固定命令

```bash
# 安装依赖 / 构建（tsc + 同步 modules → dist/modules）
npm install
npm run build

# 运行脚本
node dist/noethingScript-Interpreter.js <script.ns>

# 回归：26 项 .ns 逐字节对比 .test-baseline/*.out（diffs: 0 为通过；2026-12-29 实测 0 差异）
fail=0; cnt=0; for out in .test-baseline/*.out; do base=$(basename "$out" .out); \
  node dist/noethingScript-Interpreter.js "tests/$base.ns" > /tmp/reg.tmp 2>&1; \
  cnt=$((cnt+1)); if ! diff -q "$out" /tmp/reg.tmp >/dev/null 2>&1; then echo "DIFF: $base"; fail=$((fail+1)); fi; done; \
echo "ns tests: $cnt, diffs: $fail"

# 注入能力测试（14 / 7 项）
node tests/js_global_tests.js
node tests/node_inject_tests.js

# 模块专项（对照 module-test/baseline/main.out；已知首行 Tip 差异，C-018）
node dist/noethingScript-Interpreter.js module-test/main.ns

# 基准
npm run bench        # 合成基准
npm run bench:head   # 对比 HEAD~1 基线
npm run bench:2048
npm run bench:module

# 模块打包 / 清单（--out 必须是绝对路径；2026-08-16 实际执行形态）
node dist/noethingScript-Interpreter.js nsmp -- pack modules/main/<包> --ns 2.8 --out <仓库根绝对路径>/NoethingScriptModules/packages -y
cd NoethingScriptModules && node ../dist/noethingScript-Interpreter.js --modules ../modules nsmp -- gen-catalog ./packages --out ./catalog --source main -y
```

## 4. 交付校验

- 核对 `STATUS.md`/清单中记录的哈希与磁盘/交付包一致；源码变了必须重新打包。
- 模块 zip 重打包后跑一次 `gen-catalog`，核对 `catalog/main.manifest.json` 的 `ns`/`version`/`file` 字段。
