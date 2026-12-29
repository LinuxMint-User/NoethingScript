# module-test

> 模块系统专项验证（模块加载 / 点分 call / 返回值 / 来源标识等）。

## 目录 / 文件

| 名称 | 内容 | 入库 |
|---|---|---|
| `main.ns` | 主入口：`use tools from main`、`use stack from main` 等，验证模块调用管道 | 是 |
| `min.ns` | 最小验证用例 | 是 |
| `baseline/main.out` | `main.ns` 的预期输出基线（回归比对） | 是 |

## 使用

```bash
node dist/noethingScript-Interpreter.js module-test/main.ns > /tmp/mt.out 2>&1
diff module-test/baseline/main.out /tmp/mt.out
```

## 注意

- 已知遗留差异：输出首行 `Tip: Run with --lang en for English messages.` 在 2.7.3 旧基线里没有（C-018）；除该行外应无差异。
- 运行前需 `npm run build` 且 `dist/modules/` 已同步（含 `modules/main/*` 源包）。
