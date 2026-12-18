# CLAUDE.md

本文件为 Claude Code 在 `rea-dhsh` 分析工作区中提供指导。

## 项目定位

本目录是《新水浒Q传》（dhsh）客户端资源的逆向分析工作区，目标是识别、提取并解析 `F:\tools\dhsh` 下的游戏资源。

- **分析对象（只读）**：`F:\tools\dhsh`（约 11 GiB；当前 `shdata/ver.csv` 为 **1.50.42**，与旧基线 1.50.22 不同，见"环境与工具约定"）
- **禁止**修改、删除或重命名该目录下的任何文件；所有解包/转码输出写入本目录。
- 本目录约定：
  - `docs/PLAN.md` — 由简入难的阶段计划（S0–S10）
  - `docs/PROGRESS.md` — 哪些资源已导出/已解析、哪些仍被 codec 或格式阻塞
  - `docs/ROADMAP.md` — 技术路线与原理说明
  - `docs/REA-STATUS.md` — REA/Ghidra 环境检查结果与启用方式
  - `pak_inventory.json` — 已生成的全量 PAK 叶子资源索引（523,213 条，含 189 个 size=0，约 87 MB；2026-12-16 换机后当前工作区缺失，可从 `F:\rea-dhsh.zip` 找回）
  - `tools/dhsh/` — PAK 解析、NZ 统计、按类型/扩展名导出 CLI（已可用）
  - `extracted/` — 已导出资源（当前为非 APG 的 type=0 全量 + 样本）
  - `manifests/` — NZ 统计、导出清单（CSV/JSON）
  - `notes/` — 格式笔记（待建立）

## 原生离线客户端

- 原生复刻代码位于 `client/`。当前已实现：应天府单地图离线 M1、协议回放驱动的 NPC/聊天（`NpcSyncDecoder`/`NpcReplayDriver`/`ChatModel`）、`FSChatMain` 聊天窗、主聊天条与原生面板（`MainChatBar`/`MainPanelHost`），以及显式 `--online` 的有限在线聊天（网关登录 → 角色选择 → `0x2005` 图形码/重试 → `0x2002` 重定向 → 游戏服 `0x4004`/`0x300b` → `0x4050`/`0x303f` 聊天）。**2026-12-17 已在 1.50.42 实网验证登录与双向聊天**（`0x4004 +0x06=0x002a`）；未闭合：分离聊天窗样式不对、established 约 2 分钟后 `operation timed out` 自动退出原因待查。详情见 `docs/PROGRESS.md`、`docs/VERIFY-NATIVE-CLIENT-M1.md` 及 `docs/plans/2026-11-12-chat-npc-replication*.md`、`docs/plans/2026-11-24-online-role-graphkey*.md`。
- **当前无活动 worktree**：`.worktrees/` 为空，`git worktree list` 只有主工作区 `F:\rea-dhsh\rea-dhsh`（`main`，HEAD `b33f8fd`）。`feat/chat-npc-replication` 已与 main 同点并删除本地分支（远端仍存在）；`wip/main-local-20261126`（`05bc49f`）是 11-26 旧快照，其独有文件 `tools/capture_npc_objects.py`、`manifests/batches/npc-objects*.json` 已回收到工作区。不要合并或推送，除非用户明确要求。
- 配置时必须显式提供旧版只读资源和专用缓存，使用 Anaconda Python 注册真实对拍（本机 2026-12-16 仅有 Visual Studio 18 2026，无 VS 2022；`client/build` 是旧机缓存，需清理/换新目录后重新 configure）：

```bash
DHSH_SHDATA='F:/tools/dhsh/shdata' DHSH_MAP_CACHE="$PWD/client/build/map-cache" \
  cmake -S client -B client/build -G 'Visual Studio 18 2026' -A Win32 \
  -DPython3_EXECUTABLE='E:/anaconda3/python.exe'
cmake --build client/build --config Release --parallel 4
ctest --test-dir client/build -C Release --output-on-failure
```

> 2026-12-16 换机后：旧 `client/build` 的 `CMakeCache.txt` 与生成工程仍指向 `D:/...`，不能直接构建；`client/build/map-cache` 是 1.50.22 旧缓存，需用 `tools/client_map_cache.py` 按当前 1.50.42 数据重新生成；真实资源测试必须在 configure 时带 `DHSH_SHDATA`/`DHSH_MAP_CACHE`。

- `client/README.md` 给出缓存生成、运行、日志和 M1 验收命令；`docs/VERIFY-NATIVE-CLIENT-M1.md` 记录最终实测证据与限制。
- `F:/tools/dhsh2` 是新版动态参照（只读），不能替换只读 PAK 基线，也不能关闭或修改其进程。

## 执行安全规则（重要）

资源规模为 523,213 条索引（非空 523,024）、约 9 GiB。**禁止一次性全量解包、解码、解析或转码**；一旦逻辑有误，会把错误放大成数小时的重复工作。必须遵循：

**代理执行边界（用户确认的长期规则）**：

- **禁止自动批量导出**：禁止代理自动执行大批量资源导出，尤其是预计耗时 **10 分钟以上**的任务。
- **只实现并提供命令**：大批量或长耗时导出只能由代理实现功能并提供命令，由用户手动运行。
- **禁止绕过限制**：不得通过分批、抽样或后台任务等方式绕过上述限制。
- **轻量测试例外**：轻量测试确需导出时，应保持小规模且耗时明确较短。

1. **样本先行**：新格式/新 codec 先取 10–50 个代表性样本，人工/自动验证后再扩大。
2. **小批量递进**：10 → 100 → 1,000 → 按 PAK/类别全量；每批保留独立 manifest 与日志。
3. **按维度分批**：一次只处理一个 PAK、一个扩展名或一个 NZ type；使用 `--pak`、`--exts`、`--types`。
4. **强制限额**：批量命令必须带 `--per-pak-limit` / `--limit` / `--max-size`；先跑 `--dry-run`。
   `extract` 在没有过滤条件时会拒绝执行（防止误导出 52 万文件）。
5. **自动校验**：每批检查数量、输出大小、magic/图片可打开/文本可解码/codec 输出长度；
   失败率超过阈值（建议 1%）立即停止并修正。
6. **可恢复**：批次输出与 manifest 分开命名；重复运行依赖“已存在则跳过”，不要覆盖上一批结果。
7. **长任务**：按上述边界交由用户手动运行（后台运行并写日志，分批检查），不要在前台一次跑完；代理不得自动执行或借后台任务绕过限制。
8. **先验证再合并**：确认批次正确后，才把结果合并到正式目录或继续下一批。

## 客户端标识（已确认）

| 项 | 值 |
|---|---|
| 游戏 | 新水浒Q传（内部产品名亦作“大话水浒”） |
| 引擎 | Hero2D（`Game.exe` 版本信息：Hero2D Application） |
| 运营 | 搜狐畅游 / 火石软件 |
| 客户端版本 | 原分析基线 1.50.22（2026-10-21 更新）；**2026-12-16 换机后** `F:\tools\dhsh\shdata\ver.csv` 为 **1.50.42** |
| 官网 | http://dhsh.changyou.com |
| 更新服 | update.dhsh.changyou.com |
| 最近更新公告 | 2026-10-21（`shdata/save/update.txt`，版本 1.50.22；历史基线） |

可执行文件角色（来自版本信息/文件名观测）：

| 文件 | 角色 |
|---|---|
| `launch.exe` | 启动器（“启动游戏程序”） |
| `shdata/Game.exe` | 主客户端，Hero2D Application，产品名“新水浒Q传客户端” |
| `shdata/Main.exe` | 产品名“大话水浒” v1.2.0.6 |
| `shdata/LaunchHall.exe` / `LaunchHallSk.exe` | 水浒启动检查程序 |
| `shdata/gengxinhero.exe` | 自动更新程序 v3.0.0.3 |
| `shdata/CProtect.exe` / `CProtect1.exe` | CYOU Game Protector 反外挂 |
| `shdata/NEP2.dll`、`NEPDaemon.exe`、`CyouProtect64.sys`、`dhsh.sys`、`dhsken.sys`、`grendsken.sys`、`MemDog.dll` | 保护/反调试组件（推断） |
| `shdata/necrashpad*.dll/exe`、`bugrpt.exe`、`KernelDumpAnalyzer.exe` | 崩溃上报（推断） |

## 目录总览

### 安装根目录 `F:\tools\dhsh`

| 条目 | 大小 | 说明 |
|---|---:|---|
| `launch.exe` | 78 KB | 启动器 |
| `uninst.exe` | 724 KB | 卸载程序（产品名“大话水浒” v1.50.18.1） |
| `VMProtectSDK32.dll` | 62 KB | VMProtect SDK 运行库 |
| `CYFlag.flag` | 40 B | 畅游平台标记文件 |
| `shdata/` | 9.5 GiB | 全部游戏数据 |

### `shdata/` 一级目录

| 目录/文件 | 大小 | 内容 |
|---|---:|---|
| `*.pak`（共 45 个） | 约 9.0 GiB | 资源归档：41 个顶层（40 个 PAKF + `perinfo.pak` APCI），另有 4 个更新补丁包（`update/_tmp`、`update/update`） |
| `sound/` | 128 MB | 435 个 `.wav` + 21 个 `.mp3`，数字 ID 命名（如 `18xxx.wav`、`20120220.mp3`） |
| `update/` | 138 MB | 更新器、`skin/hero1` 更新界面 BMP（41 个文件），`_tmp/` 待应用补丁（含 `Game.exe`、`NEP2.dll`、`ui.pak`、`config.pak`） |
| `font/` | 35 MB | `simsun.ttc`、`SIMYOU.TTF`、`STFANGSO.TTF`、`STXINGKA.TTF`、`ARKai_T.ttf` + `fontinfo.ini` |
| `animation/` | 25 MB | `1/2/3.apg` + 对应 `.dat`（PIF）+ `1.mp3`，推测为开场/登录动画 |
| `save/` | 202 KB | 本地设置 `config.ini`、服务器列表 `svrlist.cfg`、`zoneinfo/*.cfg`、协议/公告文本 |
| `screen/` | 0 | 空目录（运行时截图输出位） |
| `userpic/` | 0 | 空目录（运行时头像输出位） |

`shdata/` 根目录还包含：主程序 `Game.exe`、`Main.exe`、更新器、反外挂/崩溃上报组件、FFmpeg 运行库（`avcodec-52.dll`、`avformat-52.dll` 等）、`fmodex.dll`、配置 `conf.ini`/`ver.csv`，以及若干未解析数据块（`001.cpm`、`ccore.dat`、`cltgp.dat`、`ACDC.dat`(gzip)、`sl.dat`、`rdm.bin`(PE)、`EncryptPara.dll`(PE)、`cltax.xmf` 等）。

### PAK 资源分类

| 类别 | 归档 | 大小 | 叶子资源数 | 主要内容 |
|---|---|---:|---:|---|
| 角色 | `player.pak` + `player1-15.pak` | 4870 MB | 445,999 | `body/head/cloth/weapon/mask/horse` 等 `.apg` 动画 |
| NPC | `npc.pak` + `npc1-9.pak` | 1998 MB | 30,915 | 按 NPC ID 分目录的 `.apg` |
| 技能/特效 | `magic.pak` + `magic1-5.pak` | 1187 MB | 2,695 | 技能特效 `.apg` |
| 地图 | `map.pak`、`map1.pak` | 642 MB | 5,893 | `.map/.man/.cel/.core/.msk` + 地图动画 `.apg` + 背景图 |
| UI/配置/图标 | `ui.pak` | 486 MB | 33,502 | `icon/`、`user/head`、`home/`、`activity/` 等 |
| 配置/数据 | `config.pak` | 10 MB | 2,470 | `.csv/.scp/.ini/.lua` 及嵌套 UI 配置 |
| 头像信息 | `perinfo.pak` | 7.4 MB | 1 | `APCI` 容器（1 个 PAK 级条目；219 条 record、687,229 个 item；已解析） |
| UI 背景 | `cmbgui.pak` | 4.2 MB | 658 | `.tga/.a16/.ini` |
| 插件/UI | `plugins.pak` | 2.6 MB | 165 | `.lua/.scp/.tga` |
| 表情动画 | `emotions.pak` | 0.7 MB | 226 | `.apg/.a16` |
| UI 脚本 | `800config.pak` | 0.5 MB | 689 | `.scp/.txt/.csv` |

全量索引条目 523,213（2026-10-21 更新后重建；含 189 个 size=0 条目，
非空叶子 523,024；`perinfo.pak` 以 1 个 PAK 级条目计入）：

`.apg` 458,997；`.a16` 29,716；`.cti` 18,387；`.tga` 6,549；`.dat` 4,642；`.scp` 1,940；`.jpg` 544；`.csv` 457；`.map` 305；`.man` 277；`.cel` 275；`.core` 274；`.ini` 231；`.mlk` 228；`.pg2` 150；`.bmp` 84；`.lua` 46；无扩展名 45；`.msk` 26；`.txt` 22；`.psd` 13；`.pak` 1；其余少量（`.zip/.db/.gal` 等）。

## 已确认格式

### 1) PAKF3001 归档（已验证）

小端序，结构如下：

```c
struct PakHeader {          // 16 bytes
    char     magic[8];      // "PAKF3001"
    uint32_t checksum;      // 作用未知（每包不同）
    uint32_t entry_count;   // 索引条目数
};

struct PakEntry {           // 48 bytes
    char     name[32];      // ASCII 文件名，NUL 填充
    uint32_t offset;        // 相对于该归档起始位置的偏移
    uint32_t size;          // 数据大小
    uint32_t type;          // 0 = 原始文件；1 = 嵌套 PAKF3001 归档
    uint32_t reserved;      // 0
};
// 数据区起点 = 0x10 + entry_count * 48
```

- 索引紧跟 16 字节头；第 i 条数据的绝对位置 = `归档基址 + offset`。
- `type=1` 的条目数据仍是 PAKF3001，可递归解析；已观察到 3–4 层嵌套（如 `ui.pak/item/...`）。
- `type=0` 的条目是叶子资源；其数据通常再包一层 NZ（见下）。
- 40 个顶层 PAKF 归档解析后共 523,213 条索引条目（含 189 个 size=0；非空 523,024），索引已写入 `pak_inventory.json`；`perinfo.pak` 以 1 个 PAK 级条目计入该数量。
- 解析注意：`offset` 相对当前归档基址，不是整个文件的绝对偏移；递归时必须传递新的 base。

### 2) NZ 资源封装（大部分叶子资源）

```
0x00  2  "NZ"
0x02  2  type      // 0x0000 / 0x000A / 0x000B ...
0x04  4  size1     // 原始/逻辑大小
0x08  4  size2     // 存储大小（payload 字节数）
0x0C  N  payload
```

- `type=0x0000`：payload 原样存储，`size1 == size2`，payload 以真实文件 magic 开头（如 `PK`、`PG`、`CT`、`MSK`，或纯文本 INI/CSV）。
- `type=0x000B`：**LZO1X 压缩，已破解**（Game.exe VA `0x8a6c90`；实现 `tools/dhsh/nz_lzo.py`）。样本 133/133、B1 100/100 通过。
- `type=0x000A`：16 位 LZW 压缩，**已破解**（Game.exe VA `0x8a6f60`；实现 `tools/dhsh/nz_lzw10.py`），占 59,222 个叶子，已全量导出。
- 文本编码（已验证）：CSV/脚本中的 ASCII 按 UTF-16LE 存储；中文的 GBK 双字节被逐字节扩成 16 位（每个 16 位单元的低字节依次组成 GBK 串）。解析时应取每个 16 位字的低字节再按 GBK 解码，并结合 `size1` 截断。
- 详见 `docs/formats/nz.md`。

### 3) 叶子格式观察（部分）

| 扩展名 | 数量 | 观察/推断 |
|---|---:|---|
| `.apg` | 458,997 | Hero2D 动画包。`AG` 头 + `AP`/`AI` 图像块；`AP`=RGB565/JPEG，`AI`=RLE8 索引+CTI；B2 134 动画/1,000 帧全部解码；metadata/blend 待解；详见 `docs/formats/apg.md` |
| `.a16` | 29,716 | 16 位位图。头 `AP`，RGB565 + RLE16 + RLE8 alpha；解析器已实现（`tools/dhsh/formats/a16.py`），B1 100/100；详见 `docs/formats/a16-cti.md` |
| `.cti` | 18,387 | 调色板：20 字节头 + 256×u16 + 256×u32；头部已验证，table 语义待定 |
| `.tga` | 6,549 | TGA 纹理（UI/插件） |
| `.dat` | 4,642 | PIF 容器：20 字节头 + width×height 字节；type 0/0x0B 已解析（`tools/dhsh/formats/pif.py`）；width=帧数或同目录 APG 动作数；字段语义待定；详见 `docs/formats/pif.md` |
| `.scp` | 1,940 | UI 脚本/布局；已解析为 JSON（WINDOW/FIXEDPART 树、BGPIC、include 图）；详见 `docs/formats/scp.md` |
| `.map` | 305 | 纯文本 INI（`WIDTH`/`HEIGHT`/`BACKGROUND` 等） |
| `.man`/`.cel`/`.core` | 277/275/274 | `MAN` 动画路径 / `CEL` 碰撞位图 / `MSK` 容器前景遮罩；`.core` 是活动格式，遮罩 RLE 已破解并全量导出；详见 `docs/formats/map.md` |
| `.mlk` | 228 | 地图跳转/链接脚本，payload 以 `lnk` 开头 |
| `.pg2` | 150 | PG 图片容器（大图），payload 以 `PG` 开头 |
| `.csv/.ini/.lua/.txt` | 457/231/46/22 | 配置与脚本 |
| `.msk` | 26 | 旧版地图遮罩（同名 `.core` 才是当前客户端加载的格式）；`MSK` 头 + 名称 + RLE 遮罩，已解析 |

### 4) 其他容器

- `perinfo.pak`：`APCI` 头（非 PAKF），头像/装备图集索引；布局为
  group(u16 id + u16 count) → record(36B) → entry(8B) → mid(4B) →
  item(u32 x/u32 y + 可选 blob)；已完整解析并导出（`docs/formats/apci.md`）。
- `animation/*.dat`：`PIF` 头，与同名 `.apg` 配对，记录帧尺寸/锚点等元数据。
- `ACDC.dat`：gzip 流（`1F 8B`）。
- `rdm.bin`、`EncryptPara.dll`：PE 文件（MZ）。
- `001.cpm`、`ccore.dat`、`cltgp.dat`、`sl.dat`：高熵/加密数据块，待定位用途。

## 环境与工具约定

- 工作目录：`F:\rea-dhsh\rea-dhsh`；平台 Windows 11，shell 为 Git Bash。
- 原分析基线客户端 1.50.22（`Game.exe` SHA-256 `7a5e2c08…`，旧基线 `f6bf66d2…`），对应 `docs/`、`pak_inventory.json` 与既有证据。
  **2026-12-16 换机后**：只读数据目录改为 `F:\tools\dhsh`，`shdata/ver.csv`/`conf.ini` 为 **1.50.42**，`Game.exe` SHA-256 `1d630706…`。
  新版本 PAK/资源与 1.50.22 基线可能不同：旧地址/基线结论须先核对差异再沿用，不能直接套用。
  **注意：Game.exe 可能在每次运行后被启动器/保护组件改写**，磁盘 SHA 不是稳定基线；运行后先执行
  `python tools/snapshot_gameexe.py`，以 `extracted/gameexe-snapshots/`
  中的 pinned 副本和差异报告为准，再判断静态地址是否仍可用。
  静态地址迁移与 overclaim 修正见 `docs/VERIFY-2026-10-23.md`。
- Python 3.13 可用（本机 `E:\anaconda3\python.exe`，3.13.9），命令名是 `python`；`python3` 是 Windows Store 存根（exit 49），不要使用。已装 Pillow/numpy/numba/fontTools/Capstone（2026-12-16 复测 `import capstone` 成功，5.0.7）。CMake 位于 `E:\CMake\bin`（v4.3.2）；本机 Visual Studio 为 18 2026（`C:\Program Files\Microsoft Visual Studio\18\Community`），无 VS 2022。
- 控制台默认 GBK，输出中文时用 `PYTHONIOENCODING=utf-8`，避免乱码；外部 `.ini/.cfg/.txt` 多为 GBK，读取时用 `iconv -f GBK -t UTF-8`。
- `F:\rea-dhsh.zip`（约 45 GiB，2026-12-08）是旧机整工作区备份（含 `pak_inventory.json`、`extracted/`、`ghidra-proj/` 等 ignored 资产）。Python 标准库 `zipfile` 读取会报 `Corrupt extra field ffff`；需要时用 `unzip`/`7z` 按路径选择性解压，不要整包展开。
- 已生成 `pak_inventory.json`：按 pak 分组的叶子资源列表，字段 `name/path/offset/size/depth/head`（`offset` 为文件内绝对偏移，`head` 为前 16 字节 hex）。
- 工具：`tools/dhsh/nz_lzo.py`（NZ 0x0B LZO1X）、`tools/dhsh/nz_lzw10.py`（NZ 0x0A）、`tools/dhsh/formats/a16.py`（A16/CTI）、`tools/dhsh/formats/apg.py`（APG）、`tools/dhsh/formats/pif.py`（PIF）、`tools/dhsh/formats/pg2.py`（PG2）、`tools/dhsh/formats/map.py`（地图侧，含 MSK/core 遮罩 RLE、MAN 位置表与 MLK 跳转记录）、`tools/dhsh/formats/scp.py`（SCP UI）、`tools/dhsh/formats/apci.py`（APCI）、`tools/dhsh/formats/special_jpg.py`（特殊 JPG）；导出器 `tools/export_*.py`（含 `export_core_masks.py`、`export_gal.py`）；地图预览 `tools/map_preview.py`（`--man` 动画首帧、`--links` 跳转框）；MAN/MLK 扫描 `tools/scan_map_anim.py`；非 PAK 索引 `tools/scan_nonpak.py`；APCI entry.a 家族分类 `tools/classify_apci_entry_a.py`；遮罩放置扫描 `tools/scan_core_placements.py`；更新重导 `tools/reexport_changed.py`；Game.exe 漂移快照 `tools/snapshot_gameexe.py`；运行时遮罩复跑 `tools/run_mask_peek.py`（或 `tools/kimi_peek_masks.py`）。
- Python 依赖（2026-12-16 实测）：Pillow 12.0.0、Capstone 5.0.7（定点反汇编）、fontTools 4.60.1、numpy 2.3.5、numba 0.62.1（后两者为可选 JIT 加速，缺失时自动回退纯 Python）。
- 格式文档：`docs/formats/nz.md`、`docs/formats/a16-cti.md`、`docs/formats/apg.md`、`docs/formats/pif.md`、`docs/formats/pg2.md`、`docs/formats/map.md`、`docs/formats/scp.md`、`docs/formats/apci.md`、`docs/formats/special-jpg.md`、`docs/formats/nonpak.md`。
- Ghidra 12.2 已安装于 `E:\ghidra_12.2_PUBLIC`（2026-12-16 换机后重装；REA 7.1.0 要求 Ghidra ≥12.2 + JDK 25+），JDK 25（Temurin 25.0.5.1+2）位于 `E:\Java\jdk-25.0.5.1+2`；`support/launch.properties` 已设 `JAVA_HOME_OVERRIDE`，用户环境变量 `JAVA_HOME`/`GHIDRA_INSTALL_DIR` 已设，`E:\Java\jdk-25.0.5.1+2\bin` 已加入用户 PATH。REA 7.1.0 的 `rea` MCP 已在 `C:\Users\qx\.claude.json` 注册并带 `env`（`GHIDRA_INSTALL_DIR`/`JAVA_HOME`）；`rea doctor --provider ghidra` 全部 healthy。修改 env 后需重启 Claude Code 才会生效。旧 pinned 项目 `ghidra-proj/dhsh-7a5e` 未迁移；详见 `docs/REA-STATUS.md`。
  Git Bash 下需 `MSYS_NO_PATHCONV=1`，程序名不要带前导 `/`。

## Git 管理

- 远程：`git@github.com:qx9575/rea-dhsh.git`（`origin`，分支 `main`）
- SSH key：`C:/Users/qx/.ssh/id_rsa`（2026-12-16 换机后更新），已写入本仓库本地配置：

```text
core.sshCommand = ssh -i C:/Users/qx/.ssh/id_rsa -o IdentitiesOnly=yes -o BatchMode=yes
```

- 已忽略（不提交）：`extracted/`、`pak_inventory.json`、`.rea/`、`.claude/`、`__pycache__/`、`*.log`
- 提交内容：`docs/`、`tools/`、`manifests/`、`CLAUDE.md`、`.gitignore`、`.vscode/settings.json`
- 常用命令：`git status` → `git add .` → `git commit -m "..."` → `git push`
- 不要把 `F:\tools\dhsh` 原始资源或 `extracted/` 大文件加入 Git；大文件需要版本化时使用 Git LFS 或外部存储。

## 下一步建议

1. **地图侧消费端语义基本闭合**（f2/f6 地线排序；`group/frame` 是帮派建筑状态选择，见 `docs/formats/map.md` §4.9）；地图预览已完成（`tools/map_preview.py`，§8），`--man`/`--links` 可叠动画首帧与跳转框；CEL 地面层、左上补齐与 `TingYuan_*` 的 (0,0) 背景偏移均已确认（§2）；MAN x/y=左上、MLK `paired`=反向链路 id（308/308）已闭合（§3/§5，扫描 `tools/scan_map_anim.py`）。剩余：MAN `f54`（未发现读取点，疑遗留）、第二张 CEL 辅助层用途（已排除玩家碰撞/地面坐骑；飞行或 NPC 层待测）；`JiaYuan_1_1` 已确认左上裁剪；MLK 字段语义已闭合。
2. **加密/未知数据块**：`ACDC.dat`(gzip)、`ccore.dat`、`cltgp.dat`、`sl.dat`、`001.cpm`。
3. 语义深化：AG offset、CTI table2、混合模式、Lua/CSV、SCP 消息绑定已闭合；APCI `entry.a` 已按 record 家族分类（NPC 用 10k–39k 段；清单 `manifests/batches/apci-entry-a-families.csv`），12B 单元 = PIF 行重排 `[f0,f1,f4,f5,f2,f3]` 且主消费链 `FUN_00827be0`→`FUN_0043f380` 已定位（`+8/+a`=x/y，`+a` 另作时序，`+6` 未用）；MAN `f48/f50/f58/f4c/f5c/f60` 与 PIF 行布局已闭合并经 YingTianFu 运行时多重集验证（103/103，`manifests/batches/man-runtime-YingTianFu.json`）；MLK `dest`/`extra0`/`extra1/2` 已运行时确认（出生格/出生朝向/帮派入口类型与建筑类型）。剩余 APCI 12B `+6`/PIF 延时与其他消费路径、各家族 lookup 表、AI 锚点复核、混合模式证据表述修正、MAN `f54`（疑遗留）。
4. ~~非 PAK 资源索引~~ **已完成**：`sound/`、`font/`、`animation/`、`update/skin/` 共 510 文件 / 189.5 MiB，清单 `manifests/batches/nonpak-index.json`（`tools/scan_nonpak.py`，`docs/formats/nonpak.md`）；剩余音效/音乐 ID 与 MAP/SCP 的绑定。
5. 资源查看器（TGA/PG2/A16/APG 自动匹配，单文件/目录浏览）——滞后。

## 重要约束

- 分析结论必须区分“观察到的字节/结构”与“推断”；不要把猜测写成格式定论。
- 不运行旧版游戏或其保护组件；静态分析优先。新版参照 `F:\tools\dhsh2` 仅在用户明确提供运行实例时做只读动态对照，不启动、关闭或修改它。
- `F:\tools\dhsh` 为只读目标，任何写操作限制在 `F:\rea-dhsh\rea-dhsh`。
- **导出资源不要带版本号/SHA**：解压/转码产物按 PAK 内原始路径命名；版本或
  SHA 只写在 JSON 字段、分析专用目录/清单中，避免干扰复刻。
