# c99

> C99 移植目录（TS 行解释器 → C99 静态库）。当前 M0 骨架已落地（2026-12-29）：构建、公共头、allocator/arena、value RC、i18n 表、行解析框架、最小 CLI、单测与基线跑测脚本。计划见 `PLAN.md`。

## 目录 / 文件

| 名称 | 内容 | 入库 |
|---|---|---|
| `PLAN.md` | 移植计划（首版范围 M0–M4、里程碑、嵌入接口草案、通用约束、风险清单） | 是 |
| `Makefile` | 构建 `build/libnoething.a` + `build/nscli`；`check` / `baseline` / `i18n-check` | 是 |
| `include/noething.h` | 公共嵌入头（embedding API，M4 前 unstable） | 是 |
| `src/arena.{h,c}` | allocator 钩子 + 解析期 arena | 是 |
| `src/value.c` | `ns_value` + string/array 引用计数骨架（C-021） | 是 |
| `src/i18n.{h,c}`、`src/i18n_packs.inc` | zh/en 消息表（`i18n_packs.inc` 由脚本生成，勿手改） | 是 |
| `src/parser.{h,c}` | 行解析框架（M0：拆行 + 去首尾空白） | 是 |
| `src/interp.c` | 上下文/加载/执行入口（M0：空程序可跑，执行引擎待 M1） | 是 |
| `src/internal.h` | 内部共享声明 | 是 |
| `cli/main.c` | 最小 CLI（`--version`/`--help`/`--lang`/`--debug`、`--` 分隔符） | 是 |
| `scripts/gen_i18n.js` | 从 TS `LANG_PACKS` 生成 `src/i18n_packs.inc`（`--check` 校验一致） | 是 |
| `tests/test_core.c` | C 单测（arena/i18n/parser/value/ctx，含分配泄漏检查） | 是 |
| `tests/run_baseline.sh` | 基线跑测：跑 `tests/*.ns` 对比 `.test-baseline/*.out` 输出 diff 统计 | 是 |
| `build/` | 构建产物（`.gitignore` 排除） | 否 |

## 使用

```bash
make -C c99                    # 构建 build/libnoething.a + build/nscli
make -C c99 check              # C 单测 + --version 冒烟
make -C c99 baseline           # 基线跑测（STRICT=1 时有差异退出 1）
make -C c99 i18n-check         # 校验 i18n_packs.inc 与 TS LANG_PACKS 一致
node c99/scripts/gen_i18n.js   # 重新生成 i18n_packs.inc
```

## M0 现状与已知差异（M1 起消除）

- 空程序（或仅空白行）：与 TS 一致（stderr 首行 Tip，无其他输出），退出码 0。
- 非空程序：行解析后报 `M0 骨架：执行引擎待 M1 接入` 并退出 1；基线 26 项全部 DIFF 属预期度量值。
- CLI 只实现 `--version`/`--help`/`--lang`/`--debug`/`--`；TS 的 `--modules`/`--inject`/`--check-upgrade`/`--upgrade`/`--upgrade-repo`/`--force` 尚未移植，目前落入未知参数报错（帮助文本与 `cli_unknown_args` 文案仍按 TS 逐字对齐展示）。
- 读文件失败错误文本已对齐 TS Node fs 的常见 errno（ENOENT/EACCES/EISDIR）；其他 errno 回退 `strerror`。

## 注意

- 计划、通用约束与决策：`PLAN.md`、`../docs/DECISIONS.md`（C-019–C-025）。
- 分支：`c99-port`；与 `main` 上 TS 解释器并存，`dist/` 不受影响。
- `src/i18n_packs.inc` 不手改；文案从 TS 侧改后重新运行生成脚本。
