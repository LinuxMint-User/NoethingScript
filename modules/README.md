# modules

> 模块目录（三分类来源：`main` 官方源 / `custom` 本地源；`extra` 预留）。`use xxx from main` 按 `modules/{来源}/{包}/{模块}/{模块}.ns` 定位。

## 目录 / 文件

| 名称 | 内容 | 入库 |
|---|---|---|
| `main/{包}/manifest` | 源包清单（`package`/`version`/`ns`/`source`/`description`/`modules`/`command`） | 是 |
| `main/{包}/{模块}/{模块}.ns` | 模块源码：nsm / nsmp / stack / tools / queue / set | 是 |
| `custom/` | 本地自定义来源（当前为空） | 是 |

## 注意

- 本目录是**模块源码**（git 跟踪）；运行时模块目录 = 解释器文件同目录 `dist/modules/`（`npm run build` 自动同步，C-008/C-009）。
- 改源码后必须重新 `npm run build` 才生效；`nsm install` 安装的第三方模块落到 `dist/modules/`，不入库。
- `nsmp pack` 会回写 `main/*/manifest` 的 `ns` 字段（适配段，如 `2.8`）——属 AGENTS.md 危险清单里的改写，注意先确认。
- 打包/清单生成命令见 `../docs/PIPELINE.md`；模块仓库维护见 `../module-system/self-host-repo-guide.md`。
