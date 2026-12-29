# scripts

> 构建辅助脚本（`npm run build` 调用）。

## 目录 / 文件

| 名称 | 内容 | 入库 |
|---|---|---|
| `sync-modules.js` | 构建后把源码 `modules/` 同步到 `dist/modules/`（`fs.cpSync` 递归覆盖） | 是 |

## 使用

```bash
npm run build   # tsc && node scripts/sync-modules.js
```

## 注意

- 同步是**覆盖式**：`dist/modules/` 里手工放的临时内容会被覆盖（安装的第三方模块由 `nsm install` 管，不在本脚本范围）。
