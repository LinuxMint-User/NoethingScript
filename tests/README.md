# tests

> 功能测试用例与测试目标清单。回归基线在仓库根 `.test-baseline/`（入库，26 项 `.ns` 的逐字节预期输出）。

## 目录 / 文件

| 名称 | 内容 | 入库 |
|---|---|---|
| `*.ns` | 语言功能测试（26 项有基线；另有 `input_demo.ns`、`cmdargs_*` 等） | 是 |
| `js_global_tests.js` | JS 能力注入（`registerGlobal`）测试（14 项） | 是 |
| `node_inject_tests.js` | Node/CLI 注入入口（`--inject fs,http`）测试（7 项） | 是 |
| `tests_goals.md` | 测试目标清单（勾选状态） | 是 |
| `input_browser_demo.html` | 浏览器 `input` 交互演示 | 是 |

## 使用

回归命令见 `../docs/PIPELINE.md` “固定命令”（26 项 .ns diff `.test-baseline/*.out`；js_global / node_inject 直接 `node` 跑）。

## 注意

- 基线 `.test-baseline/*.out` 在仓库根目录（不在本目录）；有意改行为时同步更新基线。

## 重建

```bash
npm run build   # 回归前需构建 dist/
```
