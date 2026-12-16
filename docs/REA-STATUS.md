# REA 状态检查

- 检查时间：2026-12-16（换机后）
- 检查对象：REA 7.1.0（`rea-agents@7.1.0`，npx 缓存安装）

## 结论

| 项目 | 状态 |
|---|---|
| REA MCP 注册（Claude Code） | ✅ `C:\Users\qx\.claude.json` 的 `mcpServers.rea` 已配置（command/args + `env`），`claude mcp get rea` 显示 User config / Connected |
| Node.js | ✅ 可用（Claude 会话内 REA 7.1.0 正常启动，MCP 工具已加载；`rea doctor` 运行环境 node 26.15.0） |
| REA skill | ✅ `reverse-engineer-anything` v63（已注册） |
| Ghidra | ✅ 12.2 已安装：`E:\ghidra_12.2_PUBLIC`（`ghidra_12.2_PUBLIC_20261016.zip`，569,712,708 B） |
| JDK | ✅ Eclipse Temurin 25.0.5.1+2 LTS：`E:\Java\jdk-25.0.5.1+2` |
| `rea doctor --provider ghidra` | ✅ `healthy: true`，Ghidra 12.2 / JDK 25（64-bit full JDK）/ analyzeHeadless / 原生反编译器全部健康 |
| Ghidra pinned 项目 | ❌ `ghidra-proj/dhsh-7a5e`（旧机）未迁移到本机 |
| Hopper / IDA / JADX / Kuna | ❌ 未配置（Windows PE 分析用 Ghidra 即可） |

## 当前配置（2026-12-16）

- `C:\Users\qx\.claude.json`：`mcpServers.rea`（stdio）：
  - command：`E:\nodejs\node.exe`
  - args：`C:\Users\qx\AppData\Local\npm-cache\_npx\9b9809298fe40d2c\node_modules\rea-agents\scripts\rea.mjs mcp`
  - env：
    - `GHIDRA_INSTALL_DIR=E:\ghidra_12.2_PUBLIC`
    - `JAVA_HOME=E:\Java\jdk-25.0.5.1+2`
- 用户环境变量：`JAVA_HOME=E:\Java\jdk-25.0.5.1+2`、
  `GHIDRA_INSTALL_DIR=E:\ghidra_12.2_PUBLIC`，用户 `PATH` 已追加
  `E:\Java\jdk-25.0.5.1+2\bin`。
- `E:\ghidra_12.2_PUBLIC\support\launch.properties`：
  `JAVA_HOME_OVERRIDE=E:/Java/jdk-25.0.5.1+2`。
- 修改前的配置备份：`C:\Users\qx\.claude.json.bak-rea-*`。

> **注意**：REA 7.1.0 要求 Ghidra ≥ 12.2 + JDK 25+。修改 `mcpServers.rea.env`
> 后需要重启 Claude Code（或重连 MCP），当前会话内已启动的 REA server 才会
> 拿到新的 `GHIDRA_INSTALL_DIR`/`JAVA_HOME`。

## 验证命令与结果

```bash
export JAVA_HOME='E:\Java\jdk-25.0.5.1+2'
export GHIDRA_INSTALL_DIR='E:\ghidra_12.2_PUBLIC'
node "C:/Users/qx/AppData/Local/npm-cache/_npx/9b9809298fe40d2c/node_modules/rea-agents/scripts/rea.mjs" \
  doctor --provider ghidra --json
```

结果摘要：`healthy: true`，`environment_healthy: true`；检查项
`ghidra`（`E:\ghidra_12.2_PUBLIC`）、`ghidra-version`（12.2）、
`ghidra-headless`（`analyzeHeadless.bat`）、`ghidra-java`
（`25.0.5.1; 64-bit; JDK; E:\Java\jdk-25.0.5.1+2`）、
`ghidra-native_decompiler`、`ghidra-native_authority` 全部 healthy。

Ghidra 自身无界面启动实测：

```bash
cd /e/ghidra_12.2_PUBLIC/support
JAVA_HOME="E:/Java/jdk-25.0.5.1+2" ./analyzeHeadless
```

输出 `openjdk version "25.0.5.1" 2026-11-17 LTS`，随后打印 Headless Analyzer
Usage。

## 重新注册/迁移说明

- 若需重建 MCP 注册：

```bash
claude mcp remove rea -s user
claude mcp add rea -s user \
  -e 'GHIDRA_INSTALL_DIR=E:\ghidra_12.2_PUBLIC' \
  -e 'JAVA_HOME=E:\Java\jdk-25.0.5.1+2' \
  -- 'E:\nodejs\node.exe' \
  'C:\Users\qx\AppData\Local\npm-cache\_npx\9b9809298fe40d2c\node_modules\rea-agents\scripts\rea.mjs' mcp
```

- 官方配置说明：<https://rea.tools/zh-CN/get-started/>（JDK 25+、Ghidra 12.2、
  设置 `GHIDRA_INSTALL_DIR` 到含 `ghidraRun.bat` 的目录）。
- 旧机历史记录（2026-10-19）：REA 6.7.0 + Ghidra 12.1.2（`D:\software\...`）；
  本机不再沿用旧路径，旧 pinned 项目需重新导入。

## 对 dhsh 分析的意义

- 原生 PE（`Game.exe`、`Main.exe`、`NEP2.dll` 等）可以用 Ghidra 做静态分析，
  用于定位 PAKF/NZ/APG 读取与解压函数；不需要 IDA/Hopper。
- 资源格式解析仍以 Python 工具链为主；REA 负责原生代码证据与函数级分析。
- 建议把 Ghidra 分析快照放在 `.rea/` 下，并把关键 Evidence ID 记录到
  `docs/formats/*.md`。
