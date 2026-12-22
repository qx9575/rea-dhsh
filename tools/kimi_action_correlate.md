# kimi_action_correlate.py 使用说明

`tools/kimi_action_correlate.py` 用于对运行中的《新水浒Q传 / 大话水浒》`Game.exe` 做**只读、低负载的动作关联采集**：把用户的鼠标操作与客户端明文网络命令（c2s/s2c）、Lua/SCP 脚本加载、资源打开以及自机/邮件对象内存变化按时间线对齐。

脚本不会修改游戏文件、不写游戏内存、不扫描全内存、不导出资源，也不绕过反作弊或提升权限。

---

## 1. 适用版本、运行权限与终端要求

### 1.1 已验证基线（1.50.42）

- **已实测版本**：`1.50.42`（窗口标题如 `1.50.42.20261207`，`shdata/ver.csv` 为 `1,50,42,release`）。
- **参照可执行文件**：7,123,744 字节，SHA-256 `1d6307065459cc5973b959429bb341b2befbc618affe32e7ffd786aebb6d2a04`。
- **架构**：32 位 x86（`ia32`），ImageBase `0x400000`，SizeOfImage `0x8c3000`。
- **目标路径仅为示例**：脚本默认 `--exe F:\tools\dhsh2\shdata\Game.exe`。若游戏安装在其他目录，用 `--exe <实际路径>\shdata\Game.exe` 指定，用于磁盘签名校准。
- **其他版本**：客户端更新或更换构建后，本文所有 VA 与字段偏移必须先视为**不可用**，按第 6 节流程重新校准，不能直接套用。

### 1.2 管理员同级权限（重要）

- 该客户端通常以**管理员（High IL，`S-1-16-12288`）**运行。
- 普通（Medium IL）终端会受到 Windows 完整性级别隔离：进程路径可读，但 `OpenProcess(VM_READ)` 返回 `err=5`，Frida attach 报 `PermissionDeniedError`；且普通终端的进程枚举可能看不到提升后的 `Game.exe`。
- **正确做法**：右键开始菜单 → **终端(管理员) / 命令提示符(管理员)**，在**独立的管理员 CMD 窗口**中运行本脚本。脚本自身不会提权。
- 若不愿使用管理员终端，可由用户将游戏改为**非管理员方式**启动（不要勾选“以管理员身份运行”），使游戏与终端同级。

### 1.3 避免 VSCode 卡顿与 CMD 暂停

- **不要在 VSCode 集成终端里跑正式采集**：大量控制台输出可能阻塞 ConPTY 并导致 VSCode 无响应。请使用独立的 `cmd.exe` 管理员窗口。
- **采集期间不要点击或框选 CMD 窗口内的文字**：Windows 控制台的 QuickEdit（快速编辑/标记）模式会暂停控制台输出，导致主线程 `print` 阻塞、阶段计时失真（曾实测阻塞约 20 秒）。
- 运行中若想提前结束，在 CMD 窗口按 **`Ctrl+C`**；不要直接点窗口右上角 X 或在任务管理器里强杀。

---

## 2. 快速上手流程

以下命令均可在管理员 CMD 中直接执行。先把 `1234` 替换为实际 PID：

```bat
cd /d F:\rea-dhsh\rea-dhsh

rem 1) 查询当前存活的 Game.exe PID（记下最后一列前的数字 PID）
tasklist | findstr /I Game.exe

rem 2) 设置 PID 变量（把 1234 改成上一步查到的数字）
set GAME_PID=1234

rem 3) 可选：不 attach 的预检（权限 + 磁盘签名校准）
E:\anaconda3\python.exe tools\kimi_action_correlate.py --pid %GAME_PID% --check-only

rem 4) 3 秒 attach 冒烟验证（自动安装/卸载/分离，无需操作游戏）
E:\anaconda3\python.exe tools\kimi_action_correlate.py --pid %GAME_PID% --probe-seconds 3

rem 5) 30 秒短阶段 + 自机/邮件对象只读差分（推荐）
E:\anaconda3\python.exe tools\kimi_action_correlate.py --pid %GAME_PID% --state-diff

rem 6) 约 39 秒八阶段 UI 点击采集（core：底部工具栏 / 小地图 / 邮件回调定位）
E:\anaconda3\python.exe tools\kimi_action_correlate.py --pid %GAME_PID% --ui-probe

rem 7) 约 47 秒十二阶段快捷排与小地图下按钮采集（shortcuts：需先展开第二排）
E:\anaconda3\python.exe tools\kimi_action_correlate.py --pid %GAME_PID% --ui-probe --ui-probe-set shortcuts

rem 8) 约 39 秒十阶段底部按钮排与装备状态复核（bottom）
E:\anaconda3\python.exe tools\kimi_action_correlate.py --pid %GAME_PID% --ui-probe --ui-probe-set bottom
```

> 也可以省略 `--pid %GAME_PID%` 让脚本按进程名自动查找，但前提是终端与游戏同级且 Frida 能枚举到该进程；管理员运行的游戏建议始终显式传 `--pid`。
> 若本机 Python 已在 PATH 中，可将 `E:\anaconda3\python.exe` 换成 `python`。

### 2.1 `--state-diff` 的 30 秒六阶段操作表

运行命令后，**attach 可能需要 0.6～40 秒**。请等终端打印 **`【阶段 1/6】准备`** 后再开始操作；短阶段模式只打印阶段横幅，不打印逐秒倒计时。

| 阶段横幅 | 时长 | 采集窗口相对时间 | 用户操作 |
|---|---|---|---|
| `【阶段 1/6】准备` | 3s | 0–3s | 切回游戏窗口，角色站定，关闭邮件面板，双手离开键鼠 |
| `【阶段 2/6】静止基线` | 4s | 3–7s | 完全静止，不点鼠标、不按键盘 |
| `【阶段 3/6】移动人物` | 7s | 7–14s | **看到横幅立即**点击附近可行走地面让角色走动，最后 1 秒停下 |
| `【阶段 4/6】移动后静止` | 4s | 14–18s | **看到横幅立即停手**，保持完全静止 |
| `【阶段 5/6】打开邮件面板` | 6s | 18–24s | 打开**邮件面板**，保持打开状态，不做其他操作 |
| `【阶段 6/6】关闭邮件面板` | 6s | 24–30s | 关闭邮件面板，保持完全静止直到自动结束 |

- 时间一到，脚本自动执行 `flush → script.unload() → session.detach()`，打印分阶段摘要并退出。
- 输出日志默认写入：`.rea\action-correlate-<PID>-<yyyymmdd-hhmmss>.jsonl`（可用 `--out <路径>` 指定）。

### 2.2 其他可选参数

- **默认 90 秒六阶段**（不加 `--state-diff` / `--probe-seconds`）：`准备 10s → 静止 20s → 移动 20s → 移动后静止 10s → 开面板 20s → 关面板 10s`，带 5/3/2/1s 倒计时。仅在需要更长观察窗口时使用，**无必要不做长采集**。
- `--panel-name "面板名"`：修改 90 秒模式阶段 5 的提示文案（默认“邮件或排行榜面板”）。
- `--ui-probe` / `--ui-probe-set core|shortcuts|bottom`：见第 2.3 节“UI 点击定位模式”。
- `--scale 0.1`：将所有阶段时长乘以 0.1，仅用于离线/mock 快速自测。
- `--max-events 2500`、`--max-bytes 4194304`、`--max-total-seconds 120`：日志与时长硬上限，超限自动提前停止并清理。

### 2.3 `--ui-probe`：UI 点击定位模式（默认关闭）

用于定位**底部右侧主按钮组、右上小地图、小地图下方按钮**的“点击坐标 → 控件 ID / SCP CODE → C++ 处理函数 → 网络请求”链路。运行前请先用 `tasklist | findstr /I Game.exe` 重查当前 PID（此前截图时的 PID 16288 可能已变化），并确保游戏客户区为 **800×600**、窗口未最小化。

- **新增 5 个低频只读钩子**（仅 `--ui-probe` 时启用，均需磁盘唯一签名 + 运行时入口字节校验，不匹配则跳过该钩子，不盲挂）：

| 锚点（1.50.42 VA） | 读取内容 |
|---|---|
| `0x4683a0`（底部工具栏统一分派器） | 入口 `args[1]`（`[esp+8]` 消息指针）→ `[msg+0xc]` 读取 `button_id`，映射 `barwnd_toolbar_*`；未知 ID 仅记录数值 |
| `0x8f5180`（`FindCodeHandler`） | 按静态约定 `window=ecx`、`code=[esp+8]=args[1]`、`out=[esp+4]=args[0]`；`onEnter` 读取 ≤64B 的 CODE 字符串，`onLeave` 从 `out` 读取处理函数 `fn`（模块+RVA） |
| `0x469b30`（`OnSwitchSmallMap`） | 小地图顶排地图按钮交叉验证 |
| `0x469b50`（`OnSwitchSmallestMap`） | 地图名/折叠按钮交叉验证 |
| `0x533290`（`OnOpenMailList`） | 小地图下方红信封回调交叉验证 |

- **不钩 `WWindow::WndProc` / `WM_MOUSEMOVE`**，避免高频鼠标消息；保留原有点击坐标、网络、`WFile::Open`、Lua 事件与全部硬上限（新增 `ui` 事件全程 ≤160 条，每阶段摘要最多 40 条）。
- **采集集选择 `--ui-probe-set core|shortcuts|bottom`**（默认 `core`，只打印阶段提示，不自动点击）：
  - **`core`（默认，8 阶段合计 39 秒）**：

| 阶段 | 标题 | 时长 | 目标坐标（800×600）与操作 |
|---|---|---|---|
| 1 | 准备与静止基线 | 4s | 角色站定，关闭所有面板，双手离开键鼠 |
| 2 | 底部-人物头像 | 5s | `(455,585)`：点击一次，若打开面板 2 秒后关闭 |
| 3 | 底部-蓝色未知图标 | 5s | `(545,585)`：点击一次，若打开面板 2 秒后关闭 |
| 4 | 小地图-顶排地图图标 | 5s | `(683,9)`：点击一次，若打开面板 2 秒后关闭 |
| 5 | 小地图-地图名 | 5s | `(670,28)`：点击一次，若打开面板 2 秒后关闭 |
| 6 | 小地图下-红信封 | 5s | `(648,145)`：点击一次，若打开面板 2 秒后关闭 |
| 7 | 小地图下-榜 | 5s | `(777,145)`：点击一次，若打开面板 2 秒后关闭 |
| 8 | 展开-第二排快捷按钮 | 5s | `(791,168)`：点击一次展开第二排；**本阶段保持展开，不要关闭** |

  - **`shortcuts`（12 阶段合计 47 秒，仅测未闭环的小地图下按钮）**：
    - **前置条件**：第二排快捷按钮（`节/画/友/阵/族/副/活/搜`）**必须已经展开**（若未展开，先单击 `(791,168)` 蓝色 `[▶]`），且游戏客户区为 800×600。
    - 操作顺序（阶段标题按用户实测语义标注；按钮动态显隐/坐标可能变化，以当前截图为准）：`准备/基线 3s` → `节=节日活动(491,174)` → `画(524,174)` → `友(557,174)` → `阵(590,174)` → `族(623,174)` → `副(656,174)` → `活=活动界面(689,174)` → `搜(722,174)` → `金婚/银婚蜜月(687,144)` → `幸运砸蛋(720,144)` → `装备状态(745,144)`（后 11 个阶段各 4s，每阶段点击一次，若打开面板约 2 秒后关闭）。
  - **`bottom`（10 阶段合计 39 秒，底部按钮排收尾 + 装备状态复核）**：
    - **前置条件**：游戏客户区 800×600，底部按钮排可见，关闭所有面板。
    - 操作顺序：`准备/基线 3s` → `物品(485,585)` → `星宫图鉴(515,585)` → `弹出子菜单(575,585)` → `魔星(605,585)` → `组队(635,585)` → `任务(665,585)` → `家族(695,585)` → `好友(725,585)` → `装备状态复核(750,148)`（后 9 个阶段各 4s，点击一次，若打开面板约 2 秒后关闭）。
  - **1.50.42 用户实测按钮语义（协议 ID 与内部 `barwnd_toolbar_*` 控件名不变，仅修正显示名）**：
    - **底部主按钮**：`attr`=人物状态、`pocket`=物品、`id=0x13`=星宫图鉴（悬停子项：星盘/星主/星神/星宿）、`pop1`=弹出子菜单（悬停子项：交易/给予）、`magic`=魔星（悬停子项：星命卷）、`team`=组队、`task`=任务（悬停子项：今日任务）、`clan`=家族（悬停子项：帮派和阵营）、`friend`=好友（悬停子项：家园）、`shop`=元宝商店（悬停子项：畅游特权）、`mail`=信箱。**除弹出子菜单点击无反应外，其余主按钮都有对应界面。**
    - **第二排快捷按钮**：固定顺序为 `节=节日活动、画、友、阵、族、副、活=活动界面、搜`（动态显隐/坐标可能变化）。
    - **小地图下第一排**：红信封（`0x461c(0x5a) → 0x3101`，非信箱）、金婚/银婚蜜月（`OnTabGolden/OnTabSilver`）、幸运砸蛋、**装备状态**（约 `(750,148)`，悬浮提示“你的装备状态良好”；此前点击无事件仅记为**未闭环 / 可能为悬浮状态控件**，不断言无功能）、榜（排行榜）。

- **日志对齐**：`click`、`ui_toolbar`（`button_id` + 已知名称）、`ui_code`（`code` + `fn`）、`ui_handler`、`c2s_sample`、`s2c_sample`、`file_open`、`lua_chunk` 均带本地 `phase` 字段，可在 `summary.phases` 中按阶段直接对照，区分纯本地 UI（无新增 c2s）与网络请求型面板（点击后 <500ms 出现 c2s/s2c）。

### 2.4 `--toolbar-probe`：工具栏悬浮只读观测（独立轻量模式）

用于配合 `.rea/record_toolbar_hover.py` 联合采集底部工具栏悬浮态（需**管理员 CMD**，与 High IL 游戏同级）：

```bat
E:\anaconda3\python.exe tools\kimi_action_correlate.py --pid 22260 --toolbar-probe

rem 补缺口 detail 模式（与 .rea\record_toolbar_hover.py --detail 完全同步）
E:\anaconda3\python.exe tools\kimi_action_correlate.py --pid 22260 --toolbar-probe --detail
```

- **时序**：默认 `--countdown 10 --duration 35`，与录屏脚本一致。
  - 默认九阶段：`准备 10s` → `idle 3s` → `starpalace 4s` → `pop1 4s` → `magic 4s` → `task 4s` → `clan 4s` → `friend 4s` → `shop 4s` → `leave 4s`。
  - **`--detail` 补录十阶段**（自动启用 `--toolbar-probe`）：`准备 10s` → `idle 3s` → `starpalace 5s` → `star_sub1 3s`（最下子项）→ `star_sub2 3s` → `star_sub3 3s` → `star_sub4 3s`（最上 `0x18`）→ `friend 4s` → `magic 4s` → `task 4s` → `leave 3s`；子项阶段提示用户跟随当前图标位置，不写死坐标。
  - 阶段 key 与录屏 `manifest.json` 完全相同，可按 `phase` + 相对时间直接对齐。
- **默认独立轻量**：不挂 c2s/s2c/Lua/WFile 钩子（如需同时抓网络加 `--toolbar-with-net`）。仅安装 8 个经磁盘唯一签名 + 运行时入口字节校验的只读钩子：
  - `WBarWnd::OnMouseMove 0x8ddac0`、`HitTestReflow 0x8dd780`、`LayoutButton 0x8dc280`：JS 第一行按 `(this, packed_xy/idx)` 过滤重复调用，仅主工具栏（按钮数 ≥2）读取快照，仅 `hover_idx` / `scale` / 子菜单可见性变化时上报；
  - `WBarBtn` 进入 `0x8dbcc0`（msg 8，触发 tooltip）/ 离开 `0x8db560`（msg 9）/ 视觉状态 `0x8dd210`（msg 4）/ `0x8dd370`（msg 5）：读取 `button_id(+0x31c)`、`scale(+0x320)`、rect、GBK tooltip（`+0x1c4`，Python 端按 GBK 解码）与子菜单可见项；
  - `WBarWnd::Tick 0x8dbb20`：第一行检查 `[wnd+0x28c]==0` 直接返回，仅比较 `[id, frame, frame_ms]`，**忽略 scale**，仅在通知帧翻转时上报。
- **预算与硬上限**：
  - **`prepare` 倒计时阶段不消耗正式 `tb` 预算**：仅更新 JS 内快照基线，过滤计数记入 `counts.tb_prepare_filtered`。
  - 正式 `tb` 事件全程 **≤600 条**（`LIMIT.sendTotal=1200`），每阶段摘要最多保留 60 条；JSONL 仍受 `--max-events 2500 / --max-bytes 4 MiB / --max-total-seconds 120s` 约束，结束自动 `unload + detach`。
  - 录屏端截图采用 `ClientToScreen` 实时获取客户区原点 + 屏幕 DC `BitBlt`，窗口模式下不带标题栏、不裁底部。

---

## 3. 日志验收要点与常见故障

### 3.1 一份合格日志应满足

1. **`preflight`**：`pid` 正确，`path` 指向真实目标 `Game.exe`，`self_il` 与 `target_il` 一致，`vm_read_allowed=true`，窗口矩形不是最小化的 `-32000,-32000`。
2. **`startup`**：`arch="ia32"`，`base="0x400000"`，`s2cHeaderPeek=true`（表示 JS 在目标进程内读取 s2c 密钥表头 16 字节校验通过）。
3. **6 个 `hook_installed`**：`c2s`、`c2s_wire`、`s2c`、`luaL_loadbuffer`、`RegMsgCall`、`WFile::Open` 全部就位，无 `hook_skipped` / `hook_error`。
4. **正常结束**：`summary.stop_reason == "completed"`，`handler_errors == 0`、`script_errors == 0`、`state_ptr_err` 为 0（或不存在）、所有 `s2c_sample` 的 `peek_mismatch == false`。
5. **预算与清理**：`jsonl_events ≤ 2500`、`jsonl_bytes ≤ 4 MiB`、`t ≤ 120s`；无 `budget_stop`；日志末尾有完整 `summary`。
6. **有真实动作数据**：`clicks > 0`，移动阶段有 `0x4013`，`--state-diff` 下 `hero_track` 非空。

### 3.2 常见问题与处理

| 现象 / 错误 | 原因 | 处理方法 |
|---|---|---|
| `ProcessNotFoundError: unable to find process with pid ...` | 游戏已退出、重登换了 PID，或跨会话不可见 | 重新执行 `tasklist \| findstr /I Game.exe` 获取新 PID 后再运行 |
| `PermissionDeniedError` / `--check-only` 返回码 2（`err=5`） | 游戏是管理员（High IL），当前终端是普通权限 | 改用**管理员 CMD** 运行；或将游戏改为非管理员启动 |
| `--check-only` 提示签名命中 0 处 / 多处，或 `s2cHeaderPeek=false` | 客户端已更新，旧签名/密钥表偏移失效 | **停止正式采集**，按第 6 节重新校准 |
| 网络计数全为 0、点击为 0 | 采集期间未在游戏内操作，或 attach 等待期间就提前操作完了 | 等 `【阶段 1/6】` 出现后再按阶段表操作 |
| `state_events=0`、`state_ptr_err` 很高 | 对象指针校验失败或旧版脚本 `p.address` 类型问题 | 确认使用含 `p.toUInt32()` 修复的当前脚本；检查 `state_error` 中的 `where/addr` |
| 阶段时间异常拉长、某阶段时长为 0s | 采集时点击/框选了 CMD 窗口文字，触发 QuickEdit 暂停 | 采集中不要碰 CMD 窗口；如发生，等恢复后重采一次 |

---

## 4. 当前已实证结果速查（仅限 1.50.42）

> 以下地址均为 **1.50.42 的 VA**（ImageBase `0x400000`）。**指针、`object_id`、窗口句柄都是运行时动态值**，下表数值仅用于理解布局，禁止跨会话写死。

### 4.1 网络与协议入口

| 锚点 | 1.50.42 VA | 说明 |
|---|---|---|
| `c2s` 出站预处理 | `0x7a2b90` | `(conn, msg)`，`msg = [u16 len][u16 cmd][payload]` |
| `c2s_wire` 序列化发送 | `0x7a25e0` | `(buf, len, 0)`，加密前最终线上明文 |
| `s2c` 入站总分发器 | `0x7a43e0` | `(msg, len, flag)`；`0x30xx` 主跳转表在 `0x7a88b8` |
| s2c 密钥表 | VA `0xa46420`（文件偏移 `0x646420`） | 4096 字节，逐帧自包含表密码（脚本自动校准） |
| `luaL_loadbuffer` | `0x8ead60` | `(L, buf, size, chunkName)` |
| `RegMsgCall` | `0x8feca0` | `lua_CFunction(L)`，回调名在 Lua 栈索引 1（经 `0x8c5610` `lua_tolstring` 读取） |
| `WFile::Open` | 导出 `?Open@WFile@@QAEKPBD@Z`（`0x811d30`） | 按导出名动态解析 |

### 4.2 已闭环的动作协议

- **移动人物**：c2s **`0x4013`**（帧长 20B：`[u16 len=18][u16 cmd=0x4013][u32 flag=1][u32 0][u16 cell_x][u16 cell_y][u32 0]`）。
  - 携带路径下一格/校验格坐标；角色像素坐标以约 120–130 px/s 插值跟随。
- **打开邮件面板**：c2s **`0x4222`**（20B，16B 载荷全零）→ 约 **186–188ms** 后收到 s2c **`0x30bf`**（76B，含 GBK 邮件条目，如“系统邮件 / 欢迎重回大话水浒”）。
- **关闭邮件面板**：**无任何上行网络包**（纯本地 UI 显隐）。
- **常见背景噪声**：`0x4210 ↔ 0x30ad`（约 30s 一次位置校验）、`0x3001`（服务器 Unix 对时）、`0x3023`（周围对象周期刷新）、`0x303f`（聊天广播）、`0x30a0`（完整外观/属性块）、`0x300d`（40B 状态位块，写入 `Hero+0x704`）。

### 4.3 自机与邮件对象布局（1.50.42）

```text
App     = u32 [0xabc1d0]
Hero    = u32 [App + 0x908]        ; WorldObject*，1.50.42 大小 0x774 字节
MailMgr = u32 [0xac1018]           ; 邮件管理器单例，1.50.42 大小 0x9b0 字节
```

| 对象 | 偏移 | 类型 | 含义 |
|---|---|---|---|
| `Hero` | `+0x04` | char[] 内联 | GBK 角色名（NUL 结尾，辅助校验用） |
| `Hero` | `+0x24` | u32 | **`object_id`**（自机身份主键） |
| `Hero` | `+0x28` | u16 | `shape`（基础外观 ID） |
| `Hero` | `+0x2a` | u32 | **`pixel_x`**（实时像素 X） |
| `Hero` | `+0x2e` | u32 | **`pixel_y`**（实时像素 Y） |
| `Hero` | `+0x32` | u8 | `direction`（朝向 0..7） |
| `Hero` | `+0x4c` / `+0x50` | u32×2 | `target_x` / `target_y`（逻辑/目标坐标） |
| `MailMgr` | `+0x470` | u32 | SCP 加载临时指针（**实测运行时为 0，不是常驻根窗口**） |
| `MailMgr` | `+0x498` / `+0x4a8` | u32×2 | `PageCtrl`（页码控件）/ `ListCtrl`（列表控件） |
| `MailMgr` | `+0x954` / `+0x958` | u32×2 | `Total`（总邮件数）/ `New`（新邮件数） |

- **像素与格换算**：`pixel = (cell << 4) + 8`；`cell_x = (pixel_x - 8) >> 4`，`cell_y = (pixel_y - 8) >> 4`。

---

## 5. 登录其他角色、重登与跨图时怎么用

1. **PID 可能不变，但对象已全部失效**：在同一 `Game.exe` 进程内重新登录、切换角色或跨图后，`Hero`、`MailMgr`、窗口控件指针以及 **`object_id` 都可能重新分配**（实测同一 PID 下出现过不同自机 ID）。
2. **禁止沿用旧动态值**：不要把历史日志里的 `Hero=0x...`、`object_id=0x015fcc26` 等写进脚本或分析结论。
3. **每次重新解析指针链**：
   - 先读 `App = u32[0xabc1d0]` → `Hero = u32[App + 0x908]` → 再读 `Hero+0x24` 的 `object_id`。
   - 角色名（`Hero+0x04`）只作辅助核对，不能作为唯一身份键。
4. **游戏重启后必须用新 PID**：先 `tasklist | findstr /I Game.exe` 查新 PID，旧日志仅作历史对照。
5. **推荐节奏**：换角色/重登/跨图后，先跑一次 **3 秒 `--probe-seconds 3`** 确认钩子与密钥校验正常，再跑一次 **30 秒 `--state-diff`** 获取该角色的新鲜基线。

---

## 6. 客户端更新后的标准处理流程

**原则：版本一变，旧 VA 与偏移先全部视为不可用；校验不过就停止，不盲挂、不盲读。**

1. **冻结旧基线**：不要直接对更新后的客户端运行正式采集。
2. **记录新构建身份**：
   - 文件大小、SHA-256、`shdata/ver.csv`、窗口标题版本号；
   - 用 PE 工具确认位数（x86/x64）、`ImageBase`、`SizeOfImage`。
3. **仅运行预检**：
   ```bat
   E:\anaconda3\python.exe tools\kimi_action_correlate.py --pid %GAME_PID% --exe <新路径>\shdata\Game.exe --check-only
   ```
   `--check-only` 只做权限检查与磁盘签名校准，不 attach。
4. **重新定位并双重核验全部锚点**：
   - 在磁盘新 EXE 中重新定位 `c2s`、`c2s_wire`、`s2c`、`luaL_loadbuffer`、`RegMsgCall`、`lua_tolstring`、`WFile::Open` 以及 **s2c 密钥表**。
   - 每个函数锚点必须满足：**唯一字节签名命中 + 运行时入口字节复核一致**；`WFile::Open` 优先按导出名解析；s2c 密钥表还需**运行时头 16 字节校验**。
   - 任一签名为 0 处/多处命中且回退字节不符时，脚本会跳过该钩子或禁用 s2c 头解密；此时应**停止采集并保留日志**，重新做静态分析，不要强行使用旧地址。
5. **重新验证内存布局与协议（不能只替换全局地址）**：
   - 全局指针：`[0xabc1d0]`（App）、`[0xac1018]`（MailMgr）是否仍指向对应单例；
   - 对象大小与 vtable：`WorldObject`（旧 `0x774`）、`MailManager`（旧 `0x9b0`）；
   - 字段偏移：`Hero+0x04/+0x24/+0x28/+0x2a/+0x2e/+0x32/+0x4c/+0x50` 是否仍由 `WorldObject::InitFromPacket`（旧 `0x826c70`）写入；
   - 邮件成员：`MailMgr` 的列表/页码控件、邮件计数字段，以及**常驻根窗口真实成员**（旧 `+0x470` 已证实为 0，勿沿用）；
   - 协议命令号与帧布局：`0x4013`、`0x4222 → 0x30bf` 等是否变化。
6. **分级恢复采集**：
   - 先跑 **3 秒空闲 `--probe-seconds 3`**，确认 `s2cHeaderPeek=true`、6 个钩子安装成功、无 `hook_skipped`；
   - 再跑 **30 秒 `--state-diff`** 小采集，对照静止基线与 `Hero` 实际字节验证字段含义；
   - 若出现版本不匹配、持续 `state_error` 或 `peek_mismatch=true`，立即停止并保留 JSONL 日志供排查。

---

## 7. 性能与安全边界

- **只读已知字段**：`--state-diff` 以 **4Hz（250ms）** 读取已知自机/邮件字段（每 tick 约 1.4 KB），**仅变化时上报**；不做全内存扫描、不写游戏内存。
- **网络早过滤**：JS 内仅解 s2c 前 4 字节获取命令号并聚合计数，按命令每阶段最多采样 2 条（面板/聊天类 6 条）；`c2s_wire` 去重；`WFile::Open` 按路径去重；登录帧 `0x4004` 自动脱敏。
- **硬上限**：
  - JS → Python 采样事件：全程 **≤ 800 条**（其中 `c2s ≤120`、`c2s_wire ≤16`、`s2c ≤320`、`lua ≤80`、`reg ≤80`、`file ≤320`、`state ≤120`、`state_err ≤6`、`ui ≤160`）；
  - 单包采样上限：`s2c ≤ 76B`，`c2s / c2s_wire ≤ 50B`；
  - Python JSONL：默认 **≤ 2500 条 / ≤ 4 MiB / ≤ 120s**，64 KiB 缓冲、按阶段落盘。
- **终端低输出**：采集期间不逐包、不逐点击打印；`--state-diff` 仅输出阶段横幅与最终摘要。
- **无自动批量任务**：脚本不进行任何资源导出或大批量文件写入；日志仅写入 `.rea\`（已被 Git 忽略）。
