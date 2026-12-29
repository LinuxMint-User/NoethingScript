# bytecode-vm

> NSVM（NoethingScript Virtual Machine）文档：设计蓝图 + 实现说明。

## 目录 / 文件

| 名称 | 内容 | 入库 |
|---|---|---|
| `design.md` | NSVM 指令集设计蓝图（v0.3）：行级预编译 → 表达式字节码 → 寄存器型虚拟机；不改变错误报告/try-catch/对外 API | 是 |
| `guide.md` | 实现说明：实际是什么、怎么跑、在哪看代码 | 是 |

## 注意

- `design.md` 回答“应该是什么”，`guide.md` 回答“实际是什么”；冲突时以 `guide.md` + 代码为准。
- 实现位于 `../noethingScript-Interpreter.ts`（NSVM 编译器与执行器）。
