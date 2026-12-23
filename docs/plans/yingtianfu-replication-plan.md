# 应天府复刻执行计划（HUD 弹窗优先）

- 创建：2026-12-22
- 最新收尾（2026-12-23）：第一批 13 项界面修正（fix1..fix8）在 1.50.45 新版基线上全部完成，并通过单进程综合实机验收（见「阶段 4 补丁收尾（13 项全部完成）」节）
- 范围：应天府（YingTianFu，800×600）离线客户端的复刻推进
- 用户指定顺序：**1 NPC 摆放 → 2 SCP/Lua/配置表/资源解析复用 → 3 通用组件 → 4 界面按钮弹窗（仅打开/关闭）**
- 本文只定计划，不改代码、不跑测试、不做全量资源导出

---

## 0. 目标、范围与原则

### 0.1 “打开窗口”的验收定义

一个按钮对应的窗口记为“已复刻打开/关闭”，当且仅当：

1. 加载**原版 SCP 文件**（从 PAK 直读，非重写布局）；
2. 窗口内图像资源按原版解码渲染（A16/APG/TGA/WIC 现有解码链，`client/src/ui/ScpWindow.cpp:476-495`）；
3. 可打开、可关闭（原生关闭控件或再次点击按钮切换）、与既有面板互不吞事件；
4. 该 SCP 所需的最小通用控件已实现（见 §5 工作包）。

**明确不包含**：物品使用/穿戴/拖放、任务接受/追踪、邮件收发、商店买卖等任何业务逻辑与网络往返——由用户以后逐项决定。

### 0.2 原则

- **复用原版资源优先**：SCP、CSV、Lua、贴图一律从 `DHSH_SHDATA` 的 PAK 直读；只有原版不存在的内容才允许程序化替代（先例：点击星标，`client/src/app/App.cpp:1012+`）。
- **面板驱动，不做“支持所有 SCP”**：通用控件只在目标 SCP 实测诊断出现 Unsupported 时才立项。
- **证据三态标注**（贯穿全文）：
  - 【已确认】：有代码运行证据或 2026-12-20 原版采集实证（`docs/formats/net-protocol.md`、`handoff.txt` 补充）；
  - 【待单文件解析】：文件存在于 PAK 索引（`kimi_viewer_data/pak_inventory.json`），但未读取内容，控件/消息构成未知；
  - 【待原版取证】：映射或协议无任何证据，需要原版 Game.exe 侧采集。

---

## 1. 现状映射基线（已接入 HUD）

### 1.1 已加载并交互的 HUD（【已确认】）

| 界面 | 原版文件 | 接入位置 | 程度 |
|---|---|---|---|
| 主 HUD 七件套 | `ui/main/{headwnd,minimap,smallmap,bar,chat,daynight,fucnbtn_shortcut}.scp` | `client/src/app/App.cpp:634-642` | 解析+渲染+交互 |
| 分离聊天窗 | `ui/main/chatmain.scp`（549×590） | `App.cpp:970-974` | 完整（ListViewEx/RichEdit/ComboBox） |
| 表情面板 | `chat_face`（emote.csv 驱动） | `MainPanelHost.cpp:35`、`test_scp_ui.cpp:3500-3507` | 渲染+打开/关闭 |
| 角色面板 | `ui/body/body.scp`（OnFace） | `MainPanelHost.cpp:36` | **仅可见性切换**（`test_scp_ui.cpp:3507`），内部交互未做 |
| 家园按钮列 | `ui/home/home_btnlist.scp` | `MainPanelHost.cpp:37-38` | 打开/关闭 |
| 组队大厅 | `ui/team/team_worldteam.scp` | `MainPanelHost.cpp:39-40` | 打开/关闭 |
| 小地图窗 | `ui/main/smallmap.scp` | `MainPanelHost.cpp:41-42` | 打开/关闭 |
| 最小地图窗 | `ui/main/minimap.scp` | `MainPanelHost.cpp:43-44` | 打开/关闭 |
| 新帮助 | `ui/help/newhelp.scp` | `MainPanelHost.cpp:45-46` | 打开/关闭 |
| 主工具栏（11 钮+子菜单） | 合成 `native/ui/main/toolbar.scp` + `ui/bar/*` 贴图 + 5 个活动钮 SCP | `client/src/platform/MainToolbarHost.cpp:53-83,137-143` | 缩放/子菜单/黄星/提示已复刻 |
| 技能快捷栏 | `ui/user/skillskey.scp` | `MainPanelHost.cpp:172` | 切换 |

### 1.2 工具栏/小地图按钮 → 目标 SCP 映射表（计划主对象）

| 按钮（来源） | 原版消息码（复刻内部 code） | 目标 SCP | 状态 |
|---|---|---|---|
| 人物状态 ALT-W（工具栏 slot0） | OnToolbarAttr | `ui/user/user_main.scp`（组合 `FILE` 子页 `vip/skill2/card/attr/gam`） | 【已确认】原生 ID 8 → 跳表 case 8 切 `user_main` 单例；**不是 body.scp** |
| 物品 ALT-E（slot1） | OnToolbarPocket | `ui/property/normal2.scp`（根 `NormalPropertyBar`，含 `ilProperty` 背包格/分页） | 【已确认】原生 ID 1 → case 1 切 `normal2` 单例（800config 壳→config 基树） |
| 星宫图鉴主钮本体（slot2 点击） | OnToolbarStarPalace | `ui/stargod/palace.scp`（根 `StarPalace`） | 【已确认】原生 ID `0x13` → case 19 加载 `palace.scp`（悬停展开 4 子项） |
| ├ 星宿传说（星宫子项） | OnToolbarStarLegend | `ui/stargod/Legend.scp`（根 `StarLegendMain`） | 【已确认】子 ID `0x12`（父 `0x13`）→ case 18 → 构造 `0x669830`；不在 `ui/star/` |
| ├ 星神降临（星宫子项） | OnToolbarStarGod | `ui/stargod/Main.scp`（根 `FSStarGodMain`） | 【已确认】子 ID `0x10`（父 `0x13`）→ case 16 → 构造 `0x660730`（原生有点击等级 ≥80 检查） |
| ├ 星主/披星戴月（星宫子项） | OnToolbarStarMoon | `ui/stargod/starmoon/starMoonMain.scp`（根 `main`，类 `FSStarMoonMain`） | 【已确认】子 ID `0x16`（父 `0x13`）→ case 22 发 `0x4656(0x15)` 查询，服务端应答后打开星主主窗 |
| └ 星盘（星宫子项） | OnToolbarXingPan | `ui/xingpan/xingpan.scp`（根 `xingpan`） | 【已确认】子 ID `0x18`（父 `0x13`，`0x462600` 动态注册）→ case 24 → 构造 `0x77a0c0` |
| 弹出交易（slot3） | OnToolbarPop1 | 无（悬停容器） | 【已确认】无面板动作（`MainToolbarHost.cpp:185-191`） |
| 魔星降世（slot4） | OnToolbarMagic | `ui/magicstar/main.scp` | 【已确认】原生 ID `0x15` → case 21 → 构造 `0x763d30`；注意原版根 NAME 拼写为 `"nagicstar_main"` |
| 组队 ALT-T（slot5） | OnFindTeam | `ui/team/teamlist_map.scp` + `ui/team/teamlist_captain.scp`（fix7 起替换旧 `team_worldteam.scp`） | 【已确认】原生双单例组合（未组队 / 已组队成员与附近双页签本地预览），见补丁收尾第 8 项 |
| 任务 ALT-Q（slot6） | OnToolbarTask | `ui/task/task_main.scp` | 【已确认】原生 ID 5 → case 5 → 构造 `0x5de0b0`；协议【已确认】`0x4200(0)→0x30a8+0x30a6×20`（12-20 实测） |
| ├ 今日任务（子项） | OnToolbarDailyTask | `ui/task/dailytask_main.scp` | 【已确认】子 ID `0x14` → 发 `0x461c(0x4f)` → s2c `0x3101` 分支 `0x7a6cca` 调单例工厂 `0x5d2980`；**根 NAME 也是 `"task_main"`（与任务主窗同名）** |
| 家族 ALT-J（slot7） | OnToolbarClan | `ui/clan/clanmain.scp` | 【已确认】原生 ID `0xd` → case 13 → 构造 `0x60d9c0` |
| 好友 ALT-F（slot8） | OnToolbarFriend | `ui/friend/friend.scp`（根 `Friend`；800config 壳→config 基树） | 【已确认】原生 ID 7 → case 7 → 构造 `0x4d9a20`；不走 `ui/social/socialfriend.scp` |
| 元宝商店（slot9） | OnToolbarShop | `ui/ib/ib_main3.scp`（根 `ib_main`；App 挂载命中 800config 实体 `0,0,776,592`） | 【已确认】原生 ID `0xb` → case 11 → `0x4639c0` → 构造 `0x57f230`；**否定 shop_buy_base**（shop_buy* 为 NPC/物品购买子窗） |
| 信箱 ALT-L（slot10） | OnToolbarMail | `ui/mail/mail_main.scp`（根 `mail_main`；800config 壳→config 基树） | 【已确认】原生 ID `0xc` → case 12 → `0x536580`（与 12-20 实测一致）→ 构造 `0x5351a0`；协议 `0x4222→0x30bf` |
| 小地图下活动钮×5 | 各自 code | `ui/activity/redenvelope/redenvelopebtn.scp` 等 5 个 | 【已确认】已加载（`MainToolbarHost.cpp:137-143`） |
| daynight 窗按钮 | OnSwitchSmallestMap 等 | 已绑定 sys_map/smallmap | 【已确认】（`MainPanelHost.cpp:43-44`） |

补充：`ui/body/body.scp`（根 `body`，800config 下 RECT `720,132,96,328`）经实测为 15 格 `IMGLIST` 双列装备条，由原生内部 ID 9（case 9）及 s2c/其它路径打开，不是人物状态或物品主面板。以上映射来自当前 1.50.42 `Game.exe`（SHA-256 `1d630706…`，旧文档 `7a5e…` VA 基线已过期）的静态分支/构造链与真实 PAK `ScpParser::load` 解析双重核实；原版工具栏按数值按钮 ID 在 `toolbar_dispatch`（VA `0x4683a0`）派发，`OnToolbar*` 为复刻端自定义 code。

---

> **现行基线提示**：§1.2 初查表内旧 VA 与旧 `team_worldteam` 映射属 1.50.42 阶段记录；现行代码与验收统一以 **1.50.45.20261222** 为准（下文「阶段 4 补丁收尾」节给出 1.50.45 基线、13 项最终状态与综合验收证据）。

## 2. 阶段计划（按用户指定顺序）

### 阶段 1：NPC 摆放（数据回放）

- **路线（已敲定）**：同一次原版会话的 s2c `0x301e` 帧 → 导出为有界 DHR1 → 客户端现有 `--replay` 回放（`App.cpp:525-536` 的 `NpcReplayDriver`、`client/src/network/NpcReplayDriver.h`）。**不使用** action-correlate/0x30a0 抓属性，**不做**静态名册直接实例化；对象名册仅允许作为该有界 DHR1 的验收统计（对象数/shape/坐标/朝向对账），不得成为第二套运行时来源。
- **现状**：世界 NPC 仅来自 `--replay`（离线无 NPC，日志 “no static roster spawned”）；0x301e 解码与 NPC 动画链（`npc.pak/npc3.pak` 的 `<shape>/<action>/<dir>.apg`）已通（`LocalEntityFactory.cpp:37-86`）。
- **依赖**：F-NPC（见 §5 取证清单）：一次原版进图会话的 0x301e 录制与 DHR1 导出（格式先例 `tools/export_protocol_replay.py`，见 `docs/PROGRESS.md` 11-12..11-23 节）。
- **任务**：
  1. 录制原版进入应天府的同一次会话 s2c 流，筛出 0x301e，按既有 DHR1 格式导出（有界：仅应天府进图段）；
  2. 从该 DHR1 派生对象名册，仅作验收统计；
  3. 离线 `--replay <该 DHR1>` 启动，确认 NPC 场景渲染与位置正确。
- **交付物**：有界 DHR1 数据文件 + 验收统计名册 + 回放启动说明。
- **验收**：离线 `--replay` 下应天府出现与原版同帧同位置同造型的 NPC；全部现有及新增 CTest 通过。
- **不含**：NPC 移动/刷新/删除协议（0x3030 等未闭合项，见 `docs/PROGRESS.md`）。

### 阶段 2：SCP/Lua/配置表/资源解析复用

- **目标**：把阶段 4 目标 SCP 所需的解析面补齐，全部直读原版。
- **任务**（按面板驱动裁剪）：
  1. **SCP**：现有解析器（`ScpParser`：WINDOW/FIXEDPART/#include/BGPIC 内联，`docs/formats/scp.md` §1-3）对目标文件做单文件试解，产出控件/消息/属性诊断清单；
  2. **Lua**：宿主目前仅 `RegMsgCall`/widget `Show/Enable`（`client/src/script/FsLuaHost.cpp:109-217`）。目标 SCP 的 Lua 依赖分两类排查：① SCP **内嵌 LUA 块**（`#script`，公告 3 回调为先例，`App.cpp:658-685`）；② **外部 `#include "*.lua"`**（include 图全库 55 条边，如 `fucnbtn_shortcut.scp → activebtn.lua`，`manifests/batches/scp-include-graph.json`）——目标文件命中外部 Lua 时按其实际调用补齐 API。已知：任务/背包目录下无 .lua（【已确认】）；公告 3 回调为既有上限；
  3. **配置表**：任务 11 个 CSV（taskinfo/taskreward 等，`ui/task/`）与背包 `item/itemspecdata.csv`/`itemtypename.csv`（`ItemDetailOverlay.cpp:664-669` 已有消费先例）按面板需要接入；
  4. **资源**：图像解码链已覆盖 A16/APG/TGA/WIC（`ScpWindow.cpp:476-495`）；缺口主要是 IMGLIST 控件引用的图集贴图（随 WP-C1 一并验证）。解析器与解码器的完整性只用**少量单文件样本 + golden 样本**验证，**不进行全量资源导出**。
- **交付物**：目标 SCP 解析诊断报告（0 解析错误）；按面板需求新增的 CSV/Lua 读取器。
- **验收**：每个目标 SCP 能以原版资源加载出窗口结构（允许存在“已立项待实现”的控件诊断，但不得有解析器错误）；解析/解码正确性以单文件与 golden 样本为准。
- **版本重校准（贯穿）**：`docs/formats/net-protocol.md` 已记录 1.50.31+/1.50.42 的密钥表漂移（`DAT_00a46420`，旧基线 `0xA43EB8`）。任何原版更新后：核对 `Game.exe` SHA → 复核本文引用的 VA/偏移 → 更新 `docs/formats/*` 与采集工具校准（`tools/kimi_action_correlate.py` 32B 前缀自动校准已具备），再进入下一阶段。

### 阶段 3：通用组件（控件 + 消息层工作包）

工作包 WP-C1..C5 **全部为本计划内能力**（通用组件完整交付），按对弹窗的阻塞程度排序实施，阻塞大的在前；不以“诊断命中”作为立项条件，WP-C5 为计划内排期项（优先级最低）。排序依据：`docs/formats/scp.md:92-96` 普查 + 当前映射 `client/src/ui/Widget.cpp:52-76`：

| 包 | 内容 | 依据 |
|---|---|---|
| WP-C1 | IMGLIST 控件 + `FSM_IMAGELIST`/`FSM_IMGLISTITEMTIP` 消息 + 图集贴图读取 | **已实现通用能力**：`ImageList`（网格/PICRECT/CLIENTRECT/选中皮肤/AUTOSCROLL/SHOWTYPE 族/滚轮 `FSM_LISTSCROLL`/子 SCROLL 联动）+ 消息门控；剩余限制（`ITEMLIMIT`/`TIPSDELAY` 等）见 18 类矩阵 |
| WP-C2 | 独立 SCROLL 行为 + `FSM_SCROLL`/`FSM_LISTSCROLL`/`FSM_MOUSEWHEEL` | **已实现通用能力**：独立 `ScrollControl`（横竖向、range/page/value 原生校验、按钮/轨道/滑块拖动、滚轮、`SHOWVERSC` 联动、与通用列表双向同步并保留 `ListViewEx`/`ComboBox` 原所有权）；按住自动连发定时器未做 |
| WP-C3 | TWOSTBTN、CHECKBOX + `FSM_CHECKBOX(_CHECK)` | **已实现通用能力**：`CheckBox` 与被动 `TWOSTBTN` 皮肤/状态及 `RADIOGROUP` 互斥复用，bar.scp 等目标诊断清零；键盘勾选未扩展 |
| WP-C4 | `FSM_LIST_SELECTED`、HOVER/DBCLK、SHOW/ENABLE 等消息补全 | **已实现通用能力**：`FSM_LIST_SELECTED`、MOUSE_UP/DBCLK/WHEEL、SHOW/ENABLE、RADIO/TREE/SPIN/SCROLL 等消息按声明与门控派发，声明参数支持跨文件纯数字 `#define` 宏展开 |
| WP-C5 | LISTVIEW / RATEBAR / RICHTEXT / RADIOGROUP / SPIN / TREEVIEW | **已实现通用能力**：6 类均有独立行为类与真实资源 golden；RATEBAR 原版比例裁剪、SPIN 位掩码格式化与按钮步进、合法同 RECT 页签 Z 序命中均已落地；逐类剩余限制见 18 类矩阵 |
| WP-D1 | `FSM_ITEMDOCK` 拖放族（CANDRAG/CANDOCK/CANCHUCK） | **本计划不包含**（属背包业务交互），仅登记占位，等待用户后续决定 |

**18 类通用控件支持矩阵复核（阶段 3 收尾）**：18 类（WIN/BUTTON/STATIC/EDIT/COMBOBOX/LISTVIEWEX/RICHEDIT/TWOSTBTN/CHECKBOX/IMGLIST/TXTLIST/LISTVIEW/RICHTEXT/RADIOGROUP/TREEVIEW/SCROLL/RATEBAR/SPIN）均已进入 `widget_type()` 通用支持映射并有对应实现与测试。26 个探针目标面板在最终 Release 下 `total_diag` 全为 0（诊断前后对比 `.rea/phase3_tail_diag_before_after.txt`）；同 RECT 合法重叠页签（统一同键皮肤且 `FSM_BTN_MSG` CODE 相同或名字前缀+互异数字后缀）按子列表逆序命中、隐藏后落到下一可见页签，不同皮肤且无共同消息的真实重叠仍报 `Unsupported unresolved layout`。完整矩阵（原版 VA、字段、语料节点计数与“完整”剩余的已证实限制）见 `.rea/phase3_control_matrix_18.md`。仍保留的通用限制示例：箭头/轨道按住自动连发定时器、SPIN 子 EDIT 手工键盘输入回写、`SETZORDER` 数值重排命中顺序、`BGPIC` 复合皮肤子件通用实例化，以及计划外 WP-D1（`FSM_ITEMDOCK` 仅解析宏参数声明、从不派发拖放）。

- **交付物**：控件实现 + 真实资源 golden 测试（仿 `test_scp_ui.cpp` real 模式）。
- **验收**：目标 SCP 加载诊断 0 Unsupported；全部现有及新增 CTest 通过。

### 阶段 4：按钮弹窗（仅打开/关闭，分批）

- **第一批（推荐范围）**：任务（task_main）、**今日任务（dailytask_main）**、家族（clanmain）、好友（friend）、信箱（mail_main）、元宝商店（ib_main3，映射已确认）、魔星（magicstar/main）、星宫图鉴 4 子项。

  理由：文件已定位（§1.2）、协议已有 12-20 实证的任务/信箱可降低返工风险、覆盖 IMGLIST/SCROLL/CHECKBOX 高概率诊断面。人物/物品映射已确认为 `user/user_main.scp` 与 `property/normal2.scp`（`body.scp` 仅为装备格条）；因背包交互易越界仍放第二批（批次边界不变）。

- **第二批**：人物/物品（待 F-PKT 取证后）、其余 home_btnlist 二级按钮、help/设置类。
- **任务拆解（每个弹窗）**：
  1. 单文件解析（阶段 2 产出）→ 确认所需 WP 包；
  2. `MainPanelHost` 增绑定（先例：`MainPanelHost.cpp:28-46`）或 `MainToolbarHost` 消息路由（先例：组队 `team_toggle_`，`App.cpp:652-656`）；
  3. 关闭/切换语义：原生 close 控件绑定（先例：`MainPanelHost.cpp:54-59`）、面板间互斥按原版实测；
  4. golden 帧 + 开合交互测试。
- **交付物**：每窗“打开→渲染→关闭→再切换”全链路 + 测试。
- **验收**：离线 `--shdata` 启动后逐个按钮可开合；窗口内容与原版图比对（截图归档 `.rea/`，不宣称像素全等）。

- **第一批实际实施结果（纯本地预览，已完成）**：按用户指定严格交付 12 个面板的工具栏打开→原版 SCP 可见渲染→关闭/再切换，明确不含业务数据、网络查询包、等级门槛、任务/邮件/商店操作、内部业务页签逻辑或拖放。实际工具栏映射与关闭入口：
  1. 任务 `barwnd_toolbar_task`(`OnToolbarTask`) → `ui/task/task_main.scp`，内部关闭 `task_close` `FSM_BTN_MSG` `OnClose`；
  2. 今日任务 `barwnd_toolbar_dailytask`（任务悬停子菜单，`OnToolbarDailyTask`）→ `ui/task/dailytask_main.scp`（根 NAME 同为 `task_main`，与任务按实例指针隔离不串窗），内部关闭 `give_close`；
  3. 家族 `barwnd_toolbar_clan`(`OnToolbarClan`) → `ui/clan/clanmain.scp`，内部关闭 `clanmain_close` 的 **`FSM_MOUSE_UP -1 CODE "OnClose"`**；
  4. 好友 `barwnd_toolbar_friend`(`OnToolbarFriend`) → `ui/friend/friend.scp`（根 `HIDE="1"` 打开时置根可见，`Friend_sub` 随之显示），关闭 `Friend_sub_close`（亦绑定 `Friend_blacklist_close`）；
  5. 信箱 `barwnd_toolbar_mail`(`OnToolbarMail`) → `ui/mail/mail_main.scp`，关闭 `mail_main_receive_close`/`mail_main_send_close`；初始收信页 `mail_main_receive` 可见、`mail_main_send` 隐藏（原生 `0x533290`：receive `ShowWindow(1,1)` `0x53329f`、send `ShowWindow(0,1)` `0x5332ae`）；
  6. 元宝商店 `barwnd_toolbar_shop`(`OnToolbarShop`) → `ui/ib/ib_main3.scp`，关闭 `ib_main_close`；
  7. 魔星 `barwnd_toolbar_magic`(`OnToolbarMagic`) → `ui/magicstar/main.scp`，关闭 `main_close`；
  8. 星宫主钮 `barwnd_toolbar_starpalace`(`OnToolbarStarPalace`) → `ui/stargod/palace.scp`，无名关闭按钮（SCP 无 `NAME` 的 `OnClose` BUTTON）；初始页显隐 `win_0`/`win_0_0` 显示，`win_1..3`、`win_0_1` 隐藏（原生 `tab_%d`/`win_%d`/`win_%d_%d` 页数组 ctor `0x66e500..0x66e725` 互斥页机制）；
  9. 星宿 `barwnd_toolbar_starlegend`（星宫子菜单 `OnToolbarStarLegend`）→ `ui/stargod/Legend.scp`，无名关闭按钮；
  10. 星神 `barwnd_toolbar_stargod`（`OnToolbarStarGod`）→ `ui/stargod/Main.scp`，关闭 `BtnClose`；
  11. 星主 `barwnd_toolbar_starmoon`（`OnToolbarStarMoon`）→ `ui/stargod/starmoon/starMoonMain.scp`，关闭 `btn_close`；
  12. 星盘 `barwnd_toolbar_xingpan`（`OnToolbarXingPan`）→ `ui/xingpan/xingpan.scp`，关闭 `btn_Close`；初始页 `bg_xingpan` 显示，`bg_xingyuan`/`bg_xingtu`/`bg_tujian`/`bg_XYBB`/`bg_XYCN` 隐藏（原生 ctor `0x776993..0x7769d2` 对四页 `ShowWindow(0,1)`、页 0 方法 `0x77b924` `ShowWindow(1,1)`）。
- **机制与原生依据**：
  - 实例管理：`MainPanelHost` 内 12 个固定槽位记录 `ScpWindow*` 实例与加载次数，按 **source 路径 + 实例指针** 管理，从不在 `windows_` 全局按根 `NAME` 查找；内部关闭经 `UiMessage::source_widget`（`ScpWindow::to_ui_message` 写入源 `Widget*` 指针，`MessageBus` 拷贝透传）精确匹配该实例的关闭控件地址，避免同名/重复控件串窗。关闭/打开仅切根子树显隐（新增 `ScpWindow::set_root_visible`/`root_visible`，保留子控件 `local_visible_`），重复打开复用同一实例、重新打开移到工具栏窗口之前使其置顶且不产生多实例。
  - 原生局部 `FSM_SHOW`/`FSM_SWITCHSHOW`（含 `PARSEARCHMESSAGE`）继续由 `ScpWindow::execute_local_message` 在本窗口内执行，不进 `MessageBus`，不会误触面板级关闭。
  - 通用命中修正（有原生证据，未动页签平局既有顺序）：`TRANSMSG=1`（key `0x55` → handler `0x8f1f50` → `0x8b5a60` 置 flag `0x2000` → `FSWindow::LButtonDown` `0x8b6f80` 默认消费位）的 `WIN` 容器与装饰 `STATIC` 自身不拦截点击（子控件仍可命中）；非容器控件显式 `TOPMOST`/`SETZORDER`（`0x8b5a20`/`0x8b08c0`，zorder 默认 1000 `0x8b053c`）优先于默认控件；同优先级非 `window` 交互控件优先于纯 `window` 背景容器（解决 `frdgrp1` 盖 `Friend_sub_close`）；平局保持客户端既有逆声明顺序，未改聊天/`ListViewEx`/`ComboBox` 所有权。合成工具栏底图 `barwnd_toolbar_bg` 置 `TRANSMSG="1"` 不抢按钮点击；`barwnd_toolbar` 工具栏窗口排 `windows_` 末尾确保打开大面板（如 `ib_main3`）时工具栏仍可点。
  - `FsLuaHost` 仅提供 `SetShow`/`Enable`/`RegMsgCall` 等本地接口，无网络 API；实机验收测得客户端 PID 无任何 established TCP 连接。
- **测试与实机验收证据**：
  - 新增宿主测试：`test_batch_panel_host_synthetic_instances_and_hit_rules`（非真实 `scp_ui` 内，合成 SCP 同名根不串、`TRANSMSG`/`SETZORDER`、clan `FSM_MOUSE_UP`、无名关闭、局部 `FSM_SHOW`、重复打开单实例）；`test_real_app_batch1_toolbar_popups_open_render_close_reopen`（`--real` `scp_ui_real` 内，基于 `RealAppChatFixture` 真实工具栏悬停展开子菜单点击 12 面板，逐窗打开渲染像素变化→内部关闭→重开同实例且首帧像素完全一致→工具栏切换关，外加 task/dailytask 双根同开隔离与 `palace` 局部 `FSM_SWITCHSHOW` 实测）。
  - 构建与全量测试：Release 全量构建 exit 0；保留 `DHSH_SHDATA`、`DHSH_MAP_CACHE` 的顺序全量 CTest **36/36 通过（143.00s）**，日志 `.rea/phase4_analysis/final_full_ctest_phase4.log`（构建日志 `final_full_build_phase4.log`）。
  - **真实客户端物理点击验收**：工具脚本 `tools/client_stage4_batch1_popups.py`（离线 `--shdata` 启动 `dhsh_client`，不设 `--online`；临时置顶 `(40,40)` 并校验 `WindowFromPoint` 归属客户端后用 OS 鼠标队列真实点击工具栏与子菜单、内部关闭按钮、重开与工具栏再关）：**12/12 通过**，客户端自动 `WM_CLOSE` 退出码 **0**、`forced_kill=false`、无残留进程、established TCP 为 0。结果 JSON：`.rea/phase4_batch1/acceptance_result.json`；12 张打开截图 `.rea/phase4_batch1/open_01_*.png`…`open_12_*.png`、12 张关闭后截图 `closed_*.png`、12 张基准截图 `base_*.png`；12 宫格 montage：`.rea/phase4_batch1/batch1_12_live_open_montage.png` 与 `.rea/phase4_batch1_12_live_open_montage.png`。
  - **剩余视觉差异（已实测确认）**：① 未接业务数据/物品/好友/邮件/星宿图标列表填充，列表/格子和数值区为 SCP 默认外观或占位文本（如 `xingpan` 左侧浅色大格区与部分默认文本、`starMoonMain` 局部默认字符串）；② `Legend.scp` 主窗框与星宿节点皮肤由原生 `FSStarLegend` C++ 自绘而非 SCP `BMP` 声明（SCP 内仅关闭按钮 `close3` 与 `WndLevelBG` `lvbk.a16` 有贴图），纯 SCP 预览只显示关闭按钮等静态贴图，关闭可点且已实测生效；③ `dailytask_main.scp` 根 `RECT` 宽 300 与背景 `taskbg.a16` 自然宽 584 不一致，`give_close` 位于相对 `(540,103)` 内嵌位置（保持原 SCP 坐标未擅自挪动）；④ `palace` 底部部分内嵌分类按钮（`win_0_0` 内静态按钮组）存在原生布局重叠外观，未做内部业务页签切换（页签 `CODE` 业务消息不驱动换页）；⑤ 窗口位置按 SCP `RECT` 固定，未实现 `CANDRAG` 拖拽移动与原生 C++ 逐窗屏幕居中偏移。


### 阶段 4 补丁增量（第一批 13 项修正 · 第 1 轮通用机制，已完成）

- **新基准**：`Game.exe` 已更新为 `1.50.45.20261222`（release `253263404`，`ver.csv` 1.50.45，SHA256 `e5374dc268b4a565c6a88c2ea60e1ad626825b05150a286082e4387aaa7068c9`，大小 `7,123,744`）；`config.pak` 同步更新。PE 头 `ImageBase=0x57e000` 为壳诱饵，代码 VA = `文件偏移 + 0x400000`。本轮所有引用 VA 已在 1.50.45 重校准（完整表见 `.rea/phase4_13_rootcause_and_matrix.md`）。
- **取代上一轮的部分规则与旧 VA 注记**：上文第 144/147/151/155 条里的 VA（如 mail `0x533290`、`0x66e500`、`0x776993`、`0x8f1f50` 等）均为旧版 1.50.42 VA（仅作历史记录，1.50.45 已重钉的在 `.rea/phase4_13_rootcause_and_matrix.md` 第 2 节）；上一轮“工具栏排 `windows_` 末尾永远最上层”和 `barwnd_toolbar_bg` 设 `TRANSMSG="1"` 的做法已撤销（`barwnd_toolbar_bg` 恢复只设 `BMP`）。上文“未实现 CANDRAG 拖拽移动”在本轮已补齐。
- **通用机制落地**：
  1. `CANDRAG` 整棵子树拖动（对齐原生 flag `0x10`/`0x20`、槽 0 `MoveBy` 递归子列表），内层 `WIN`/`STATIC` 背景未消费时向最近 `CANDRAG` 祖先冒泡，按钮/`IMGLIST` 不触发窗口拖动，抬起消费、`input_cancelled` 中止、拖出窗口可继续拖；
  2. 弹窗统一在工具栏/HUD 之上，新打开/重开移到 `windows_` 末尾置顶，移动 `unique_ptr` 不改实例/控件地址；
  3. `SETZORDER` 子节点稳定升序绘制（默认 1000 在 `0x8b083c` 写入，`SETZORDER` setter `0x8b0bc0`）与 `NONEWIN` 穿透，修好了 `ib_main` 左下金银圆点被 `Z=900` 背景组遮挡的问题；
  4. APG `WINDOW TYPE=BUTTON` 图像超出 `RECT` 时 `hit_bounds()` 采用绘制图自然尺寸矩形（不改布局 `bounds()`），`palace` 右 4 命中从 `116x33` 变为贴合皮肤的 `32x88`；
  5. 可复用纯本地单选组件 `LocalRadioGroup`（`client/src/ui/LocalRadioGroup.h/.cpp`），支持 `Auto`/`DisableSelected`（原生 `palace` `SetEnable(i!=selected)` 式）/`HoverImage`（`mouseon` 高亮式）、`allow_uncheck`、`select_on_press` 与 `ScpWindow::add_local_radio_group(_by_code)`，不接网络业务、暂不自动改各面板默认页。
- **测试与证据**：Release 全量构建 exit 0；保留 `DHSH_SHDATA`、`DHSH_MAP_CACHE` 顺序全量 CTest **36/36 通过（225.35s，exit 0）**，日志 `.rea/phase4_analysis/full_build_fix1.log`、`.rea/phase4_analysis/full_ctest_fix1.log`。新增测试覆盖合成 CANDRAG/IMGLIST 隔离、`LocalRadioGroup` 各风格与作用域、真实 `task`/`palace`/`ib_main` 拖动与单选及宿主层级；13 项逐项根因、按钮组通用/宿主规则矩阵与下一轮逐窗顺序详见 `.rea/phase4_13_rootcause_and_matrix.md`，证据图在 `.rea/phase4_fix1_evidence/`。

### 阶段 4 补丁收尾（13 项全部完成 · 1.50.45 基线与综合验收）

#### 1. 1.50.45 新版基线（现行唯一基线）

- 版本：`1.50.45.20261222`（release `253263404`），`ver.csv` 数据行 `1,50,45,release`；原版窗口标题只读核对为 `大话水浒 release253263404 1.50.45.20261222 [电信四区]`。
- 可执行文件：`F:\tools\dhsh\shdata\Game.exe`，大小 `7,123,744` 字节，SHA256 `e5374dc268b4a565c6a88c2ea60e1ad626825b05150a286082e4387aaa7068c9`。
- PE 与地址口径：PE 头 `ImageBase=0x57e000` 为保护壳诱饵，代码 VA 按 **`VA = 文件偏移 + 0x400000`** 换算（`.text` 可执行范围约 `0x401000..0x97edba`）。运行中进程受反作弊驱动保护，分析全部基于磁盘静态反汇编（`npe.py`），未读取/修改/重启运行中的原版 `Game.exe`。
- 资源包同步与挂载：`config.pak` 已随 1.50.45 更新（`ui.pak` 未变）；客户端按 `{800config.pak, config.pak, ui.pak, map.pak}` 顺序挂载读取。`ui/` 下的 `mail_main.scp`、`friend.scp` 等是仅含 `FILE` 或 `#include "config/ui/..."` 的包装壳，真实节点在 `config.pak` 对应内层；`ui.pak` 内图片逻辑路径不带 `ui/` 前缀（代码经回退同时支持两种写法）。
- 旧文档注记：前文 1.50.42 时代的 `mail`/`palace`/`xingpan` 初始 VA 与“工具栏永远最上层”“未实现 CANDRAG”“Legend 只有关闭按钮”等阶段性结论均已被后续通用与宿主规则取代，仅作历史演进记录。

#### 2. 第一批 13 项用户修正完成状态（全部已完成 · 纯本地静态/预览）

| 序号 | 原始修正项 | 状态 | 1.50.45 原生依据与落地要点 | 主要证据路径 |
|---|---|---|---|---|
| 1 | 弹窗可拖动（CANDRAG） | 已完成 | `CANDRAG` key `0x6f` handler `0x8f2330`（flag `0x10`），`LButtonDown 0x8b7280`（`0x8b7533..0x8b7572`）与移动 `0x8b6f70` 调槽 0 `MoveBy`（`0x8b20a0`→`0x8b4230`，子列表递归 `0x8b0660`）整棵子树平移；按钮/IMGLIST 消费按下不抢拖，抬起消费，隐藏窗不拦截 | `.rea/phase4_fix1_evidence/candrag_task_pair.png`；综合验收 `task_candrag_subtree_drag_roundtrip` |
| 2 | 星宫图鉴：顶部标题、右 4 悬浮区、默认星宫图鉴、顶 2 默认星骑图鉴 | 已完成 | 切页 `0x674c60`（`0x674d67` `wndTitle` ShowWindow、`0x674d78` `SetEnable(i!=sel)`、`0x674d83` `win` ShowWindow、内层 `0x674da2/0x674db5`）；`title_0`=`星宫图鉴` 唯一可见，右 4 `DisableSelected` 默认 `outer=0`、内层 `inner=0` 星骑图鉴；`hit_bounds` 通用取 APG 自然尺寸 `32x88` | `.rea/phase4_fix2_evidence/palace_before_vs_after_default.png`、`palace_tab_switch_sequence.png`、`live/live_three_groups_montage.png` |
| 3 | 星宿传说没有内容只有关闭按钮 | 已完成 | `FSStarLegend` vtable `0x9fadd4`、ctor `0x669d20`、`InitChild 0x66a6f0`、刷新 `0x66a050`；根 `SetBMP`（`0x66a107`）`LegendBG{star_id-1}.a16`，节点 `SetRect` 为 CSV `(posX,posY,40,40)`，`state=0` 用 `Phase40/x0.a16`（`0x66a27d`）、`state>=2` 用 `Phase40/{i+1}.a16`（`0x66a220`），连线 `state==2`（`0x66a4ea`）用 `PhaseLine/{star_id-1}-{j}.a16`；通用 `ScpWindow::set_widget_draw_hook` / `set_widget_mouse_passthrough` / `set_widget_drag_bubble` 支撑，默认蓝星精确对齐原生星座顶点 | `.rea/phase4_fix8_evidence/legend_before_vs_after_default.png`、`legend_native_assets_compare.png`、`legend_phase_line_preview.png`、`live/live_legend_montage.png` |
| 4 | 星神降临右侧/顶部单选组 + 缺背景 | 已完成 | 根无 SCP `BMP`，原生按页切换根皮肤：`stargod` 页切换 `0x65ad90`（跳表 `0x65b1a0`）与 `OnSelectTabUsed 0x65b229`、`OnSelectTabPray 0x65b485`、`0x65af87`、`0x65b036`、`0x654cb0`，默认 `right=0` 挂 `ui/stargod/MainUsedBG.a16` 并显 `TabPageUsed`；顶签 `OnAdventSwitchTask 0x654910`/`Davids 0x6549a0`/`Achievement 0x6544a0`，默认 `top=0`；右 5 与顶 3 单选组互斥切子窗口显隐 | `.rea/phase4_fix5_evidence/stargod_before_vs_after_default.png`、`stargod_switch_right_seq1.png`、`stargod_switch_right_seq2.png`、`stargod_switch_top_achievement.png`、`live/live_fix5_montage.png` |
| 5 | 星主：拥有、赐能、关闭错位 | 已完成 | `FSStarMoonMain` vtable `0xa062ec`，`OnTab0/1/2`（`0x6ac270/80/90`）进切页 `0x6ac1b0`，打开重置 `0x6ac2a0`（`0x6ac2af` 压 0）默认 `tab=0`（`page_0` `main_page_0.a16` 高亮星主附体）；选中页签 `ShowWindow(0,1)`（透明命中区叠在页背景烘焙文字上）；`main_page_{0..2}` header `(20,12)` 一次性偏移补偿使 `btn_close` 单 X 与子件精确对齐美术 | `.rea/phase4_fix5_evidence/starmoon_cineng_owned_zoom.png`、`starmoon_top_close_zoom.png`、`starmoon_switch_sequence.png` |
| 6 | 星盘错乱（参考 xingpan.png） | 已完成 | 默认组合 `bg_xingpan`+`bg_xingtu` 显示（页 1），`bg_xingyuan`/`bg_tujian`/`bg_XYBB`/`bg_XYCN` 隐藏；页切换 `0x77baa0`（页 1 `0x77bca4`、页 2 `0x77bbfa`、页 3 `0x77baf8`），init `0x776890` 偏移映射；按根背景 `bg_mainBG` A16 header 与各子件 header 做一次性差值补偿对齐 `xingpan.png` | `.rea/phase4_fix3_evidence/xingpan_before_vs_after_default.png`、`xingpan_vs_reference.png`、`xingpan_switch_sequence.png` |
| 7 | 魔星应为 `moxing.png` 默认态而非二次态 | 已完成 | 原生 `Tab0..3` 是 `bg_1..4.a16` 烘焙标签上的透明命中区（绑定循环 `0x7603e1`；`OnTab1..4` `0x762ad0/0x762b70/0x762c10/0x762cb0` 只调 ShowWindow 不调皮肤），ctor `0x763e2b` 当前页=1 对应 `OnTab1` 最右 `Tab0`=`祭天祈神`；复位助手 `0x761310` 在 `0x761388/0x761458` 隐藏二次覆盖层 `noname`；默认 `tab=0`、`magicstar_1` 显示、`noname` 隐藏 | `.rea/phase4_fix3_evidence/magicstar_before_vs_after_default.png`、`magicstar_vs_reference_moxing.png`、`magicstar_switch_sequence.png` |
| 8 | 组队弹窗应为 team.png（未创建/已创建/另一单选页） | 已完成 | 弃用旧 `team_worldteam.scp`，改接原生双单例 `FSMapTeamList`（getter `0x5e2cc0`）与 `FSHeaderTeamMateList`（`0x5e25a0`）；未组队打开助手 `0x5e2d80` 显示创建/申请/邀请 3 底钮；本地建队按 `OnCreateTeam 0x5e2b20` 本地预览切到 `teamlist_captain`（成员页默认 tab=1），页签按 `OnShowTeamInfo 0x5e2160`（`0x5e2175/0x5e218a` 切 `teamlist_main`/`teamlist_nearby`）与 `OnShowPlayerList 0x5e2370`（`0x5e2383/0x5e23fe`）互斥；`A16` header `(8,0)` 等一次性补偿对齐 `team.png` 三栏，关闭钮与子按钮位置按图核对 | `.rea/phase4_fix7_evidence/team_ungrouped_vs_reference_TR.png`、`team_grouped_member_vs_reference_BL.png`、`team_grouped_nearby_vs_reference_TL.png`、`team_state_flow_montage.png`、`live/live_fix7_montage.png` |
| 9 | 任务顶部按钮打开默认选中“当前” | 已完成 | 顶部 7 钮为各自不同 `FSM_MOUSE_DOWN` CODE，`LocalRadioGroup` `HoverImage`（选中画 `mouseon`）+ `select_on_press=true`，默认 index 0 `task_current`（当前）高亮；`hit_bounds` 对 32x24 RECT 扩到 48x32 图宽不重叠 | `.rea/phase4_fix2_evidence/task_before_vs_after_default.png`、`task_switch_to_daily.png` |
| 10 | 今日任务关闭 X 未对齐、三卡片背景与位置不对 | 已完成 | 根 `RECT` 300x300 与 `taskbg.a16` 自然尺寸 584x448（header `(0,16)`）不一致：根尺寸设为 584x448、直接子件一次性 `-(0,16)` 补偿，使三卡 `task_card1..3` 与背景卡位对齐，`give_close` 对齐到相对 `(540,87)` 呈单 X；另按 `0x5d27e9` 填本地 `0/21` 周计数并保持基类默认黑字（ctor `0x8b8a60` 初始化 RGB565=0） | `.rea/phase4_fix4_evidence/dailytask_before_vs_after_default.png`、`dailytask_vs_reference_jinri.png`、`dailytask_close_x_zoom_compare.png`、`.rea/phase4_fix5_evidence/dailytask_week_black_compare.png` |
| 11 | 好友打开样式错乱（haoyou.png） | 已完成 | `FSFriend` vtable `0x9a8f04`、InitChild `0x4db830`；`OnShowFriendList 0x4d3d50` / `OnShowBlackList 0x4d3d20` 切 `Friend_sub`/`Friend_blacklist`，默认 `Friend_sub` 可见；`SetText` 槽 `+0xd8` 与字色 `0xffffff`（`0x4db99f` 等）写 5 条分组条文字并居中；`frdgrp` A16 header `(0,29)` 一次性偏移补偿 + `bring_widget_to_front` 解决顶栏遮挡；组内展开沿用原生 SCP 局部 `FSM_SHOW`，默认组 1 展开 | `.rea/phase4_fix6_evidence/friend_before_vs_after_default.png`、`friend_vs_reference_haoyou.png`、`friend_group_switch_sequence.png`、`live/live_fix6_montage.png` |
| 12 | 元宝商店 5 子项（最上层/金银单选/顶 3 默认元宝/缺失大图标行与筛选联动/页号居中） | 已完成 | 原生 init `0x580290` 调 `OnSelectTab1 0x57fd40`（`0x580637`）默认顶 3 `tab1=0` 元宝商店；切换助手 `0x57fc90` `SetEnable` 互斥，侧显隐 `0x57fd67..0x57fda5`；`tab2grp1/2/3` 按顶组显隐并做单选大图标联动、左筛选 `tab3` 组（`0x5805b8/0x5805ce` 第 12 钮 `tab3_recent` 常显、`0x57f810` 单选）与页号 `ib_main_whichpage` 居中；通用 `SETZORDER` 稳定升序绘制（默认 1000 `0x8b083c`、setter `0x8b0bc0`）让金银 `RadioGroup`（`ib_main_rg_gold` 默认勾选）不被 `Z=900` `ib_main_goldbg` 盖住；弹窗统一高于工具栏/HUD 且新打开/重开移到 `windows_` 末尾置顶 | `.rea/phase4_fix1_evidence/stacking_shop_over_task_toolbar.png`、`ib_radio_zoom_pair.png`、`.rea/phase4_fix2_evidence/shop_before_vs_after_default.png`、`shop_left_filter_page_radio_zoom.png`、`shop_tab2_tab3_linkage_sequence.png` |
| 13 | 邮件缺少页码（在全收按钮左侧） | 已完成 | 页码控件 `mail_main_receive_pageinfo`（InitChild 查找 `0x53229e` 存 `+0x498`），翻页 `OnListPageup 0x5323b0`/`OnListPagedown 0x532450` 以 `"%d / %d"`（串 VA `0x99f0d4`）经格式槽 `+0xd4` 写入；本地预览按 `1 / 1` 居中放到 `pageup` 右缘与 `receiveall`（全收）左缘之间，不改变其他矩形；收信页默认、发送页隐藏 | `.rea/phase4_fix4_evidence/mail_before_vs_after_default.png`、`mail_pageinfo_bottom_zoom.png` |

补充说明：
- 根目录 `team.png`、`xingpan.png`、`moxing.png`、`jinri.png`、`haoyou.png`、`shop.png` 为用户提供的对照基准图，全程未做任何修改（SHA256 在收尾复验中保持不变）。
- 阶段 3 通用能力继续保留：18 类通用控件全部进入通用映射并有 golden 测试，矩阵见 `.rea/phase3_control_matrix_18.md`，26 个探针面板诊断清零对比 `.rea/phase3_tail_diag_before_after.txt`；13 项根因与按钮组“通用 vs 宿主”矩阵见 `.rea/phase4_13_rootcause_and_matrix.md`。
- 12 批次面板工具栏/子菜单原始打开→关闭→重开基线证据保留在 `.rea/phase4_batch1/batch1_12_live_open_montage.png` 与 `.rea/phase4_batch1/acceptance_result.json`（属早期批次基线；后续单窗修正以 fix1..fix8 各批对照图与实机 montage 为准）。

#### 3. 测试、构建与最终单进程综合验收记录

- 各批宿主真实资源测试与实机验收 JSON（全部通过）：
  - fix1：Release 构建与顺序全量 CTest 36/36 日志 `.rea/phase4_analysis/full_build_fix1.log`、`.rea/phase4_analysis/full_ctest_fix1.log`。
  - fix2..fix6 实机结果：`.rea/phase4_fix2_evidence/live/acceptance_result.json`、`.rea/phase4_fix3_evidence/live/acceptance_result.json`、`.rea/phase4_fix4_evidence/live/acceptance_result.json`、`.rea/phase4_fix5_evidence/live/acceptance_result.json`、`.rea/phase4_fix6_evidence/live/acceptance_result.json`（对应 montage 为各自 `live/live_*montage.png`）。
  - fix7：`.rea/phase4_fix7_evidence/live/acceptance_result.json`（`live/live_fix7_montage.png`）。
  - fix8：`.rea/phase4_fix8_evidence/test_nonreal.log`、`test_real.log`、`live/acceptance_result.json`（`live/live_legend_montage.png`）；最近一次 Release 全量构建与保留 `DHSH_SHDATA`/`DHSH_MAP_CACHE` 顺序全量 CTest 日志为 `.rea/phase4_fix8_evidence/full_build_fix8.log` 与 `full_ctest_fix8.log`（**36/36 通过，132.41s，exit 0**）。
- **最终综合实机验收（同一真实离线客户端进程）**：脚本 `tools/client_stage4_final_acceptance.py`，只用 **1 个** `dhsh_client.exe`（不加 `--online`）经 OS 物理鼠标队列依次执行：
  1. 任务默认“当前”往返、任务 `CANDRAG` 背景点物理拖拽 `(dx,dy)=(140,70)` 子树同步平移（页签条与关闭钮模板匹配同一位移）并精确拖回、内部关闭与重开无漂移；
  2. 新开商店盖在已开任务上；商店内部关闭后任务无损；重开商店移到 `windows_` 末尾置顶，内区与单开商店像素一致、工具栏重叠条一致，且商店覆盖下的工具栏任务按钮物理点击被商店拦截不触发任务；新开星宫盖在任务上且关闭后任务无损；
  3. 逐窗口核对默认状态（星宫星宫图鉴+星骑图鉴、Legend 背景+7 蓝星、星神背景+右0顶0、星主默认对齐 tab0 单 X、星盘默认星盘+星图组合、魔星默认最右祭天祈神、好友默认组 1、任务当前、今日任务三卡单 X、商店顶0/大图标/筛选/页号/金银、邮件页码在全收左侧），每窗**内部关闭**（验证 `reason=close_button` 或组队本地显隐）后工具栏重开，重开默认状态恢复且内区像素不漂移；组队另验未组队→本地建队→附近玩家/队伍成员双页签→队长窗内部关闭→工具栏重开回未组队→地图窗内部关闭。
  - 结果：**17/17 组通过（通过率 100.0%）**，单进程客户端 PID `9444` 经 `WM_CLOSE` 正常退出 `exit_code=0`，`forced_kill=false`，`residual_dhsh_pids=[]`，`established_tcp_at_end=[]`。
  - 汇总文件：`.rea/phase4_final_acceptance/final_acceptance_result.json`（与 `acceptance_result.json` 同内容）、全量 montage `.rea/phase4_final_acceptance/final_live_montage.png`、各步骤全屏截图 `.rea/phase4_final_acceptance/shots/` 与日志 `client_stdout.log`。
- 综合验收未改生产代码，因此不重复运行已通过的 CTest；测试结论直接引用上述最近一次 Release 全量构建与 36/36 顺序全量 CTest 通过日志。未执行任何 git 索引/配置操作、未提交、未批量导出资源。

#### 4. 静态预览边界与剩余业务 / 动态光效 / 服务器状态限制

当前交付定位是**原版 SCP 加载渲染 + 纯本地默认静态预览（含部分已钉死原生规则的本地单选/页签/预览开关）**，明确保留以下边界：

1. **不含任何业务操作与网络往返**：
   - 不含物品购买/出售/穿戴/使用/拖放（WP-D1 `FSM_ITEMDOCK` 仅占位）、任务接受/提交/追踪、邮件收发/附件提取/真实全收、好友添加删除/分组业务写入、真实组队创建与队员招募、星宿解锁升星、星神/魔星/星盘养成等业务逻辑。
   - 背包格子/商品列表/好友成员/邮件列表/任务条目等依赖服务器的列表保持 SCP 空列表或本地空态预览，不伪造物品名、好友昵称、邮件正文或任务数据；`FSStarLegendPhaseView`、`FSStarLegendActive`、`FSStarLegendPractice` 等点相位后的业务弹窗不在主窗默认预览中打开。
2. **服务器状态与原生开启条件限制**：
   - 原生多数窗口由工具栏发协议查询、等服务端响应后再填充并 `ShowWindow`（如星宿协议 `0x4635`（`0x669f70`）、星主 `0x4656(0x15)` 查询应答、任务 `0x4200` 族、今日任务 `0x461c(0x4f)`、信箱 `0x4222`）；离线客户端没有这些应答，默认状态只能来自 SCP 声明、CSV 静态表与 1.50.45 本地初始化分支。
   - 原生打开门槛（如星宿 `[0xac338c]` 等级/转职/功能开启判断及提示“需要等级达到80…” VA `0x9faf70`，星神点击等级检查）在离线本地预览中被绕过，不代表真实账号已满足开启条件。
   - Legend 的 `star_id` 与 7 相位业务状态由服务器包写入 `this+0x498`（`0x66ab80`），离线默认固定取 `Legend.csv` 首行 `Id=1`（`破军星` → `LegendBG0.a16`）和原生 `state=0` 蓝星；点击相位的彩珠与黄线切换只是本地把选中相位映射到原生 `state>=2`/`state==2` 贴图规则，重开即复位，不持久化也不代表真实相位等级。
   - 组队“创建队伍/双页签/解散”只切 `teamlist_map` 与 `teamlist_captain` 本地窗口预览（附近/成员列表与角标无真实数据）；商店金银 `RadioGroup` 切换只是本地勾选态（对应原生 `tab1!=2` 显示货币组），不改余额或商品价格显示；邮件页码固定本地 `1 / 1`、今日任务周计数固定 `0/21`，不随业务数据变化。
3. **动态光效与循环动画限制**：
   - Legend 的 `ui/stargod/LegendEffect/MainBG.apg`、`LegendEffect/Main/*`、`LegendEffect/Phase/%d-%d.apg` 等动态光效覆盖层在静态预览中不播放，`WndAnim` 按原生无激活动效分支 `ShowWindow(0,1)` 隐藏；节点只画静态 `.a16` 贴图。
   - 其他面板内嵌的装饰性多帧 APG 按既有静态皮肤规则取普通帧（按钮 4 帧 APG 取 normal/hover/pressed/disabled 状态帧，非按钮动画 APG 取首帧），不驱动原生逐帧 `SetBMP`/`Play` 光效时间线；具体如商店/星宫局部装饰动效若有首帧静态差异以各对照图为准。
   - 通用控件层仍保留 `.rea/phase3_control_matrix_18.md` 中列明的通用限制（按住箭头自动连发定时器、SPIN 子 EDIT 手工键盘回写、`SETZORDER` 对命中顺序的数值重排、`BGPIC` 复合皮肤子件通用实例化、计划外 WP-D1 等）。
4. **几何与屏幕居中口径**：批次窗口根位置保持各自 SCP `RECT`（宿主只一次性补偿背景/页 A16 header 偏移与关闭按钮对齐），已支持 `CANDRAG` 子树拖动；原生 C++ 各类构造后的逐窗屏幕居中偏移不做完整在线复刻，本地验收以“关闭→重开位置与内区像素不漂移”为准。

### 阶段 5（补录）：店铺 NPC

- **目标**：应天府店铺 NPC 补录，**沿用阶段 1 的同次 0x301e → 有界 DHR1 → `--replay` 机制**（不得改用其他来源）。
- **触发条件**：阶段 1 完成后用户要求时启动；取证项 F-NPC 同步覆盖店铺 NPC（录段含店铺区域即可）。
- **不含**：商店买卖界面业务（属阶段 4 弹窗的后续业务，由用户另定）。

### 阶段 6：回归锁定

- 全量 Release CTest + `--acceptance` 诊断；更新 `docs/PROGRESS.md` 与 `docs/formats/net-protocol.md`（若有新协议实证）。

---

## 3. 依赖关系

```
F-VER(版本核对) → F-NPC(NPC采集) → 阶段1 → 阶段2(目标SCP单文件解析) ⇄ 阶段3(WP包)
                                                      ↓
                                              阶段4(分批弹窗) → 阶段6
F-SCP(背包/属性映射取证 F-PKT) ─────────────────────→ 阶段4第二批
阶段5(店铺NPC) ← 阶段1 + F-NPC 扩展
```

## 4. 风险与边界

- **映射与开合差异**：§1.2 按钮→SCP 已静态确认（星宫 4 子项全在 stargod/xingpan 目录，元宝商店为 `ib_main3`）；剩余风险在离线无协议数据时的空态渲染及关闭入口异构（`task_main`/`dailytask_main` 根同名、`palace`/`Legend` 关闭钮无 NAME、`clanmain_close` 用 `FSM_MOUSE_UP`、`body_close`/`normal2` 用局部 `FSM_SHOW`）。
- **控件风险**：IMGLIST（WP-C1）工作量最大且阻塞背包/商店类面板；若第一阶段诊断显示任务/家族仅需 LISTVIEW+SCROLL，则可按 WP-C2→WP-C1 重排。
- **范围纪律**：阶段 4 只做开合。任何“点击列表项要响应”的业务需求出现时，走新立项，不回填本计划。
- **证据纪律**：凡标注【待原版取证】的条目，未取证前不得写死映射。

## 5. 最小取证清单（汇总）

| 编号 | 项 | 状态 | 用途 |
|---|---|---|---|
| F-VER | Game.exe SHA 与 VA 基线核对 | 每次原版更新后必做 | 全部阶段 |
| F-NPC | 应天府 NPC 名册采集（correlate 只读） | 【待原版取证】 | 阶段 1/5 |
| F-SCP | 单文件解析：task_main、dailytask_main、clanmain、friend、mail_main、magicstar/main、body、ib_main3、stargod(Main/Legend/palace/starmoon)、xingpan，及 user_main/normal2/body 对照 | 【已确认】已完成有界解析（修复 800config 壳 include cycle 与 `FILE=` 叶子语法后 0 解析错误） | 阶段 2/3/4 |
| F-PKT | pocket/attr 点击 → 面板映射 + 上行命令一次采集 | 【待原版取证】 | 阶段 4 第二批 |
