# examples

> 演示项目（可直接运行）。

## 目录 / 文件

| 名称 | 内容 | 入库 |
|---|---|---|
| `2048.ns` | NoethingScript 版 2048 命令行游戏（w/a/s/d 移动，q 退出） | 是 |
| `2048_web.html` | 网页版 2048（浏览器直接打开；引用 `../dist/noethingScript-Interpreter.js`，走 `window.NSI` 交互执行） | 是 |

## 使用

```bash
node dist/noethingScript-Interpreter.js examples/2048.ns
```

- 网页版：浏览器打开 `examples/2048_web.html`（需先 `npm run build`，页面引用 `../dist/noethingScript-Interpreter.js`）。
