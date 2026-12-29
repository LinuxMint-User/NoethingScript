# benchmarks

> 性能基准脚本（合成基准 / 2048 端到端 / 模块化差异）。脚本入库；基线构建缓存 `.bench-head/` 不入库（`.gitignore`）。

## 目录 / 文件

| 名称 | 内容 | 入库 |
|---|---|---|
| `helpers.js` | 共享工具：`ensureBaseline()`（从 git HEAD 构建基线解释器）、`loadInterp()`（vm sandbox 加载）、JS/NS 计时工具 | 是 |
| `ns_perf_bench.js` | 合成基准：当前版 vs 基线提交 vs 原生 JS（行吞吐口径） | 是 |
| `ns_2048_bench.js` | 2048 端到端基准 + 确定性校验（固定 LCG 种子与按键序列） | 是 |
| `ns_module_bench.js` | 模块化基准：单文件 vs 模块化（`use` + 点分 `call`）执行差异 | 是 |

## 使用

```bash
npm run bench          # node benchmarks/ns_perf_bench.js
npm run bench:head     # 对比基线提交 (默认 HEAD~1)
npm run bench:2048
npm run bench:module
```

## 注意

- 需先 `npm run build`（`dist/` 存在）；`--head` 系选项会从 git 取基线提交构建（仓内操作）。
- `.bench-head/` 为基线构建缓存（`.gitignore` 排除），删除后按需重建。
- 性能记录见 `../README.md` “性能基准” 章节。
