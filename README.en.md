# NoethingScript

English | [简体中文](README.md)

A line-based, explicitly typed scripting language. It is provided in two implementations: the TypeScript interpreter NSI (NoethingScript Interpreter, the primary implementation with the full feature set) and a C99 port (static library + CLI, behavior aligned with TS, roughly 6–16x faster, excluding interpreter self-update).

## Features

- **Explicit declarations**: Variables must declare scope (`global`/`local`) and data type (`number`/`int`/`float`/`string`/`bool`/`array`); declaration initializers may only be literal expressions (referencing variables is forbidden).
- **Control flow**: `if`/`else`, `for` (C-style, loop variable read-only), `while`, `switch`, `break`/`continue`.
- **Functions**: Parameters, return variable, immediate `return`; supports `mut` by-reference parameters and `copy` deep copy.
- **Arrays**: Fixed-length declarations, `arrfill` initialization, `len()`; four parameter-passing modes (read-only reference / copy / literal / mutable reference `mut`), whole-array assignment shares references, read-only views are write-protected.
- **Exception handling**: `try`/`catch` can catch all error types (`SyntaxError`/`TypeError`/`ReferenceError`/`RangeError`/`AssertionError`/loop-init/loop-update errors, etc.).
- **Built-in objects**: `Math` (sin/cos/tan/sqrt/abs/pow/floor/ceil/round/max/min/random), `len`/`str`/`int`/`float`/`copy`/`input` (runtime input: CLI reads stdin, browser defaults to a prompt dialog with customizable binding; browser interactive mode supports suspend/resume for scripts with their own main loop).
- **Radix literals**: Binary `0b`, octal `0o`, hexadecimal `0x`.
- **Debug control**: `debug` level controls output verbosity.
- **Module system**: `use` activates cross-file modules declaratively (`modules ... endmodules` header block, three source categories, `call object.func()` dotted calls, module-private namespaces and source tags, `autoinit`, load-time errors are uncatchable); ships with **module manager nsm** (`install`/`update`/`upgrade`/`check-update`/`check-upgrade`/`refresh`/`list`/`search`/`remove`, catalog cache TTL 7 days, recursive dependency install, automatic mirror fallback — official module repository on GitHub `LinuxMint-User/NoethingScriptModules` primary + Gitee `epix-xhan/NoethingScriptModules` mirror, built-in default dual mirrors tried in order, `--repo` temporary override, `nsm -- init` generates a persistent `.nsm-mirrors.json`) and **package tool nsmp** (`pack <pkg-dir>` scans and generates the manifest and zip, `gen-catalog <packages-dir>` aggregates the repository catalog); **interpreter self-update**: `--check-upgrade` checks for a new official version, `--upgrade` pulls source and rebuilds (hard-wired GitHub primary / Gitee mirror fallback with backup rollback on failure). Full design in [module-system/design.md](module-system/design.md).
- **Pre-run arguments (cmdargs)**: Declarative startup arguments — a `cmdargs` block with `param name:type = default [as "short"]`; arguments after the CLI `--` separator are matched by declaration (`--name value` / `-short value` / positional / bool flags / cast conversions), bound as read-only globals and executed before autoinit and the main body; browser equivalent `NSI.setCmdargs(args)`.
- **Internationalization**: `--lang en|zh` switches output language (default Chinese); error/warning/debug messages are all templated and language packs are extensible (l10n-friendly).
- **Unified error reporting**: `[ERROR N] [line X] type: message`, `[WARN]` warnings, `[internal error]` (interpreter defects), and CLI `[error]` are isolated into four layers without mixing.
- **Misc**: Assertions `assert`, jumps `jump`, `purge`, single-line `//` and multi-line `///` (standalone-line) comments.
- **Dual implementations**: TypeScript interpreter NSI (Node.js/browser) and the C99 port (`c99/`, static library `libnoething.a` + public embedding header + CLI `nscli`); the C99 version is byte-for-byte aligned with TS behavior and roughly 6–16x faster than the TS line interpreter (see "C99 Port" below).

## Prerequisites

NoethingScript runs on Node.js. Install Node.js first (`npm` is bundled with Node and needs no separate installation).

- **Windows**: Download the **LTS** installer from [nodejs.org](https://nodejs.org) and click through the wizard; open Command Prompt or PowerShell and run `node -v` — if a version prints, you are set.
- **macOS**: Install [Homebrew](https://brew.sh/) and run `brew install node`.
- **Linux**: Use your system package manager, e.g. `sudo apt install nodejs npm` on Debian/Ubuntu; or use [nvm](https://github.com/nvm/nvm) to manage versions.

Verify with `node -v` and `npm -v` in any terminal.

> The C99 port does not depend on Node.js; building it requires a C99 compiler (gcc/clang) and `make`. See "C99 Port".

## Quick Start

```bash
# Install dependencies (including TypeScript)
npm install

# Build to dist/
npm run build

# Run a script (Chinese output by default)
node dist/noethingScript-Interpreter.js script.ns

# English output
node dist/noethingScript-Interpreter.js script.ns --lang en

# Run with debug level (0-3)
node dist/noethingScript-Interpreter.js script.ns --debug 2

# Help and version
node dist/noethingScript-Interpreter.js --help
node dist/noethingScript-Interpreter.js --version

# Script argument region: arguments after -- belong to the script,
# matched by the entry file's cmdargs declarations (see doc.md "运行前参数")
node dist/noethingScript-Interpreter.js script.ns -- --cmd build -v -n 42

# Inject Node built-in capabilities (fs/http); callable as name.func() in scripts
# (see doc.md "Node/CLI 注入入口")
node dist/noethingScript-Interpreter.js --inject fs,http script.ns

# Module manager nsm / package tool nsmp (command aliases; fs/http auto-injected;
# see doc.md "模块管理器 nsm" and "打包工具 nsmp")
node dist/noethingScript-Interpreter.js nsm -- list
node dist/noethingScript-Interpreter.js nsmp -- pack modules/main/nsm --out /tmp

# Interpreter self-update (see doc.md "解释器自更新")
node dist/noethingScript-Interpreter.js --check-upgrade
node dist/noethingScript-Interpreter.js --upgrade
```

> Note: Short flags (such as `-h`) are not supported; unknown arguments starting with `-` report "unknown argument" instead of being treated as a filename.

## C99 Port

`c99/` is a C99 port of the TS line interpreter (development branch `c99-port`): it provides the static library `libnoething.a`, the public embedding header `include/noething.h`, and the CLI `nscli`. Behavior is byte-for-byte aligned with TS (language core, functions/exceptions/arrays, module system, `--inject`/`fs`/`http` host adapters, nsm/nsmp command aliases; only interpreter self-update is not implemented).

```bash
make -C c99                    # build c99/build/libnoething.a + c99/build/nscli
./c99/build/nscli script.ns    # run a script (--lang/--debug/--modules/--inject/-- aligned with TS CLI)
make -C c99 check              # C unit tests + --version smoke test (236 checks)
make -C c99 baseline           # 26 .ns baseline regressions
make -C c99 module-baseline    # module baseline (module-test/main.ns)
make -C c99 i18n-check         # bilingual message table consistency against TS
```

- **Status**: M0–M7 complete (2026-12-30; only interpreter self-update is excluded). Unit tests 236/236, 26 `.ns` baseline tests with 0 diffs, module baseline, i18n (zh 398 / en 398), and debug 1/2/3 output all match TS byte-for-byte.
- **Performance**: The C99 line interpreter is 6.2–16.0x faster than the TS line interpreter and 5.5–12.9x faster than the default TS NSVM; function calls take 15.5–15.8ms (meeting 60 fps, about 63–65 fps); it is 3.8–5.8x slower than CPython 3.15.3. See [c99/README.md](c99/README.md) for the cross-language table, benchmarks, and optimization log, and [c99/PLAN.md](c99/PLAN.md) for the port plan.
- **Embedding and differences**: Public embedding API (`ns_run`/`ns_call`/`ns_register_host`, etc.) and known differences/boundaries are documented in [c99/README.md](c99/README.md).

## Browser Usage

The interpreter core is pure TypeScript with no Node.js API dependency. Load `dist/noethingScript-Interpreter.js` directly in a browser and use the global `window.NSI`:

```html
<script src="dist/noethingScript-Interpreter.js"></script>
<script>
    // Run NoethingScript code (output goes to console, same as Node)
    window.NSI.run("global x:int = 42\nprint x * 2");

    // Switch output language ('zh' | 'en', default zh)
    window.NSI.setLanguage('en');
    window.NSI.getLanguage();

    // Bind custom input: input() calls this sync function instead of the default prompt
    window.NSI.setInput(() => document.getElementById('inputBox').value);
    window.NSI.setInput(null); // restore default prompt

    // Interactive execution (program mode): the script owns its main loop;
    // reaching input() suspends and returns 'suspended'; JS feeds input to resume
    // until the script finishes and returns 'finished'
    const status = window.NSI.runInteractive(NS_SCRIPT, () => {});   // start/restart
    function onKey(key) { window.NSI.resumeInput(key); }             // feed one key per press
</script>
```

`window.NSI` (i.e. `globalThis.NSI`) provides: `version`, `run(code)`, `runInteractive(code, onInput?)`, `resumeInput(value)`, `setLanguage(lang)`, `getLanguage()`, `setInput(handler)`, `setCmdargs(args)` (the script argument region, corresponding to CLI arguments after `--`), `setModuleLoader(loader)`/`setModuleDir(dir)`/`setCurrentFilePath(path)` (module loading capability injection), `registerGlobal(name, obj)` (host JS object injection, callable as `name.func()` in NS; return values limited to `number`/`string`/`boolean`/`Array`; see doc.md "JS 能力注入"), as well as low-level classes `Interpreter`/`ExpressionEvaluator`/`ScopeManager` and `LANG_PACKS`. In Node, `globalThis.NSI` is also mounted, and `require('./dist/noethingScript-Interpreter.js')` returns the NSI object directly (without triggering the CLI entry); use `--inject fs,http` on the command line for built-in capabilities (see doc.md "Node/CLI 注入入口"). A complete interactive example is in `examples/2048_web.html` (same script structure as the CLI version `examples/2048.ns`, with its own main loop).

## Example

Save the following as `example.ns` and run it:

```ns
global message:string = "Hello, NoethingScript!"
print message

global array data[5]:int = [10, 20, 30, 40, 50]
for (local i:int = 0; i < len(data); i = i + 1)
    print data[i]
endfor

:add (a:int, b:int) -> sum:int
    sum = a + b
    return sum
:end

call add(3, 4) -> result
print result

try
    print undefinedVar
catch (Exception err)
    print "caught: " + err
endtry
```

## Performance Benchmarks

Built-in synthetic benchmarks and a 2048 end-to-end benchmark (`benchmarks/`) can compare the current build against any baseline commit:

```bash
npm run bench          # synthetic: current vs native JS (global/local loops, function calls, array access)
npm run bench:head     # synthetic: compare against a baseline commit (default HEAD~1, auto-builds baseline, includes line throughput)
npm run bench:2048     # 2048 end-to-end timing + fixed-seed determinism check (zero semantic regression)
npm run bench:module   # module benchmark: single-file (inlined funcs) vs modular (use + dotted call), byte-verified output
node benchmarks/ns_perf_bench.js --base=<rev>   # compare any commit (e.g. --base=7fc14c5)
```

Notes: line throughput counts 4 lines per loop iteration (`while` condition line + body + `endwhl` structural line); speedups are relative to the native JS steady-state median (200 warmup + 100 timed runs). JS timings are in microseconds, so absolute speedups are informational only; keep the same script and methodology for relative/historical comparisons. Baseline artifacts are cached in `.bench-head/` (gitignored) and rebuilt when the baseline commit changes.

### Runtime Environment

Benchmark results depend heavily on CPU and Node version. Both benchmark scripts print the runtime environment (`printEnv()`) on every run; check that environments match before comparing numbers:

```text
运行环境: Node v22.23.1 / AMD Ryzen 5 5600 6-Core Processor (12 线程) / linux 7.1.6-201.fc44.x86_64
```

The reference data recorded in 2026-08 (measured on the author's machine) used the environment above. Across environments, faster CPUs or newer Node versions improve absolute numbers, but relative changes (current vs baseline commit) are generally comparable.

### Historical Performance Record

All numbers below come from commit messages and were measured on the **reference environment (Node/CPU above)**; relative changes were measured under the same environment and benchmark methodology and are traceable:

| Commit | Baseline | Relative change |
|---|---|---|
| `b881828` Stage 3 full NSVM instruction coverage | `ee5e79b` | All 23 tests byte-identical; 2048 end-to-end -17.5% |
| `7fc14c5` Interpreter-wide speedup | initial version | loops -56%, functions -42%, arrays -74%; speedup vs JS ~11800x → ~4600x |
| `8bee034` Local variable slotting | `7fc14c5` | local loops -26%, local arrays -20%; 2048 end-to-end -11% |
| `347d7c3` Function/expression/array specialization | `71c997d` | local loops -29%, local arrays -28%, global loops -18%, global arrays -23%, function calls -10%; 2048 end-to-end -19% |

To reproduce absolute numbers for a historical revision: retrieve the source with `git show <rev>:noethingScript-Interpreter.ts`, compile it, and rerun the current benchmark scripts on the reference environment. Note: automatic environment printing (`printEnv()`) was added after `347d7c3`, so earlier commits have no environment record; the reference environment above applies throughout.

### C99 Cross-Language and Historical Optimization Record

Latest C99 port timings on five synthetic workloads (after C-052, same machine): global loop 16.9–17.3ms, local loop 17.1–17.3ms, function calls 15.5–15.8ms, global array 12.1–12.3ms, local array 12.4–13.8ms. Relative to the TS line interpreter it is 6.2–16.0x faster; relative to the default TS NSVM, 5.5–12.9x faster; relative to CPython 3.15.3 it is 3.8–5.8x slower. See [c99/README.md](c99/README.md) for the full comparison table and round-by-round optimization log (C-033–C-052).

## Repository Structure

```
NoethingScript/
├── noethingScript-Interpreter.ts   # Interpreter source (includes NSVM bytecode compiler and executor)
├── c99/                            # C99 port (static library libnoething.a + public embedding header + CLI nscli; see c99/README.md)
├── benchmarks/                     # Benchmarks (synthetic + 2048 end-to-end + module diff, baseline comparison; npm run bench*)
├── doc.md                          # Language specification manual (includes cmdargs and module system chapters)
├── bytecode-vm/                    # Bytecode VM docs: design.md blueprint + guide.md implementation notes
├── module-system/                  # Module system design: design.md (finalized) + conclusions record + implementation deviations + self-host repo guide (nsm/nsmp)
├── modules/                        # Module directory (three source categories: main/extra/custom), located by `use`
├── module-test/                    # Module system verification (main.ns entry + baseline, min.ns minimal test)
├── tests/                          # Functional test cases (.ns) and goals (tests_goals.md), including input demos
├── .test-baseline/                 # Byte-exact expected output baseline for the 26 regression tests
├── examples/                       # Demo projects: 2048 CLI game (examples/2048.ns) and web version (examples/2048_web.html)
├── vscode-extension/               # VSCode syntax highlighting extension (NoethingScript Language Support)
├── scripts/                        # Build helpers (sync-modules.js: sync modules/ → dist/modules/ after build)
├── docs/                           # Project governance and records (index in docs/README.md: STATUS/DECISIONS/RECORDING/PIPELINE/journal)
├── AGENTS.md                       # Collaboration rules (new-session workflow, dangerous-operation list, pitfalls)
├── README.md                       # Chinese README
├── README.en.md                    # This file (English)
├── package.json                    # npm scripts (build/bench/bench:2048/bench:module) and dependencies
├── package-lock.json               # npm dependency lock (generated by npm install)
├── CHANGELOG.md                    # Version history (newest first)
├── roadmap.md                      # Roadmap (milestones and direction decisions during the language freeze)
├── tsconfig.json
└── LICENSE
```

> Note: The table lists repository contents (git-tracked files). `dist/` (build output), `node_modules/`, and `c99/build/` (C99 build output) are gitignored and not committed; generate them locally with `npm install && npm run build` or `make -C c99`.

## Language Specification

Full grammar rules: [doc.md](doc.md) (Chinese).

Bytecode VM design blueprint: [bytecode-vm/design.md](bytecode-vm/design.md); implementation notes: [bytecode-vm/guide.md](bytecode-vm/guide.md).

Module system design: [module-system/design.md](module-system/design.md); verification in `module-test/` (`main.ns` entry, baseline `module-test/baseline/main.out`).

**Official module repository**: [GitHub LinuxMint-User/NoethingScriptModules](https://github.com/LinuxMint-User/NoethingScriptModules) (primary) + [Gitee epix-xhan/NoethingScriptModules](https://gitee.com/epix-xhan/NoethingScriptModules) (mirror, fallback in order) — install official modules with `nsm -- install <package>` (the interpreter has both default mirrors built in, no configuration needed). See that repository's README for the package list and maintenance workflow.

## Project Docs (Collaboration and Records)

> Most project docs are written in Chinese.

- Documentation index: [docs/README.md](docs/README.md) (authority order: `STATUS.md` → active rows of `DECISIONS.md` → others)
- Collaboration rules: [AGENTS.md](AGENTS.md) (new-session workflow, dangerous-operation list, pitfalls)
- Current status and decision ledger: [docs/STATUS.md](docs/STATUS.md), [docs/DECISIONS.md](docs/DECISIONS.md), [docs/RECORDING.md](docs/RECORDING.md)
- Build/artifacts and fixed commands: [docs/PIPELINE.md](docs/PIPELINE.md)
- Roadmap: [roadmap.md](roadmap.md)

## Version History

Current version: **2.8.0**.

> **Versioning policy**: The 2.7.x series was unstable (patch releases could carry breaking changes, batched together). With 2.8.0, the module system is fully released and the stable policy is restored — breaking changes ship only in minor releases. See [CHANGELOG.md](CHANGELOG.md) for each release's changes.

Full changelog: [CHANGELOG.md](CHANGELOG.md).

## License

[Apache License 2.0](LICENSE)
