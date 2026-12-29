# vscode-extension

> VSCode 语法高亮扩展（NoethingScript Language Support，`.ns` 文件与 Markdown 代码块）。

## 目录 / 文件

| 名称 | 内容 | 入库 |
|---|---|---|
| `package.json` | 扩展清单（name `noethingscript-syntax`，v0.1.2，`@vscode/vsce` devDep） | 是 |
| `syntaxes/noethingscript.tmLanguage.json` | TextMate 语法高亮 | 是 |
| `language-configuration.json` | 括号配对/注释等语言配置 | 是 |
| `themes/` | 当前为空（预留） | 是 |
| `*.vsix` | 打包产物（`.gitignore` 排除） | 否 |
| `node_modules/` | 依赖（`.gitignore` 排除） | 否 |

## 重建

```bash
cd vscode-extension && npm install && npx vsce package
```

## 注意

- 本目录 `package-lock.json` 里的版本号是第三方依赖版本，**不是**本项目解释器版本，勿随版本号同步改动。
