#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""kimi_action_correlate.py — Game.exe 动作关联运行时采集（移动人物 / 打开面板）。

复用 docs/formats/net-protocol.md 与 help/game_observe.js 的直接定位思路：
  - 网络明文入口（签名校准 + 运行时入口字节复核，拒绝挂到错误地址）：
      c2s       FUN_007a0f60 系列：出站预处理入口 (conn, msg)，msg=[u16 len][u16 cmd][payload]
      c2s_wire  FUN_007a0730 系列：序列化/加密前最终明文 (buf, len, flag)
      s2c       FUN_007a2120 系列：入站总分发器 (msg, len, flag)，本地离线解密
  - UI / 脚本入口：
      luaL_loadbuffer  (L, buf, size, chunkName)：SCP/面板脚本编译（chunkName 为 SCP 文件名）
      RegMsgCall       lua_CFunction(L)：经 lua_tolstring(L, 1, NULL) 读取 Lua 栈索引 1 的回调名
      WFile::Open      (this, filename)：按导出符号动态解析，记录面板/资源按需打开
  - 阶段归桶以 Python 本地 phase_begin/state 为准；JS 的 recv() 为一次性订阅，回调内先行重订阅。
  - 鼠标点击：Python 侧 GetAsyncKeyState + ScreenToClient（零目标进程开销）。

默认 90 秒六阶段：准备(10s) → 静止基线(20s) → 移动人物(20s) → 移动后静止(10s)
→ 打开指定面板(20s) → 关闭面板并静止(10s)。到时自动 unload + detach。

性能约束（防止终端/VSCode 卡顿）：
  - JS 内尽早过滤：s2c 仅解前 4 字节拿明文 cmd 并聚合计数，每命令每阶段最多采样 2 条
    （面板/聊天类 6 条），payload ≤76B；c2s ≤50B 且与 c2s_wire 去重；WFile::Open 按路径去重。
  - 全程 JS→Python 采样事件硬上限 800 条；Python JSONL 默认 ≤2500 条 / ≤4 MiB / ≤120s，
    超限自动提前停止并卸载分离。
  - 采集期间终端只输出阶段提示与倒计时，不逐包/逐点击刷日志；JSONL 64 KiB 缓冲、按阶段 flush。
  - 点击轮询 40 Hz（25ms 可中断等待）；Ctrl+C 或异常均立即 unload + detach。

用法：
  # 1) 只做权限预检 + 磁盘签名校准（不 attach）
  python tools/kimi_action_correlate.py --check-only

  # 2) 短暂 attach 冒烟验证（例如 3 秒，验证挂钩安装/卸载/分离）
  python tools/kimi_action_correlate.py --pid 4356 --probe-seconds 3

  # 3) 正式 90 秒动作关联采集（需与 Game.exe 相同完整性级别运行）
  python tools/kimi_action_correlate.py --pid 4356 --panel-name "邮件或排行榜面板"

  # 4) 快速全流程自测（约 6 秒跑完六阶段并清理）
  python tools/kimi_action_correlate.py --pid 4356 --scale 0.06

  # 5) 30 秒短阶段 + 自机/邮件对象只读差分（4Hz 读取已知字段，仅变化上报）
  python tools/kimi_action_correlate.py --pid 8092 --state-diff

  # 6) 约 39 秒八阶段 UI 点击采集（底部工具栏 / SCP CODE / 小地图与邮件回调）
  python tools/kimi_action_correlate.py --pid 8092 --ui-probe

  # 7) 独立轻量工具栏悬浮观测（10s 倒计时 + 35s 九阶段，仅变化上报；需与游戏同 IL）
  python tools/kimi_action_correlate.py --pid 22260 --toolbar-probe

  # 8) 补缺口 detail 模式（星宫4子项逐个 + 好友 + 魔星 + 任务，与录屏 --detail 同步）
  python tools/kimi_action_correlate.py --pid 22260 --toolbar-probe --detail
"""
from __future__ import annotations

import argparse
import ctypes
import ctypes.wintypes as wt
import io
import json
import os
import re
import struct
import sys
import threading
import time
from collections import Counter, defaultdict
from pathlib import Path

sys.stdout = io.TextIOWrapper(sys.stdout.buffer, encoding="utf-8", errors="replace")
sys.stderr = io.TextIOWrapper(sys.stderr.buffer, encoding="utf-8", errors="replace")

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(Path(__file__).resolve().parent))
from kimi_msg_crypto import decrypt_frame  # noqa: E402

IMAGE_BASE = 0x400000
DEFAULT_EXE = r"F:\tools\dhsh2\shdata\Game.exe"

# (字节签名, 1.50.42 已知 VA 回退值)
SIGNATURES = {
    "c2s": (
        "64 a1 00 00 00 00 6a ff 68 ?? ?? ?? ?? 50 8b 44 24 10 "
        "64 89 25 00 00 00 00 83 ec 1c 57 33 ff 3b c7",
        0x7A2B90,
    ),
    "c2s_wire": (
        "55 8b ec 6a ff 68 ?? ?? ?? ?? 68 ?? ?? ?? ?? "
        "64 a1 00 00 00 00 50 64 89 25 00 00 00 00 83 ec 18 53 56 57 "
        "89 65 e8 8b d9 89 5d e4",
        0x7A25E0,
    ),
    "s2c": (
        "55 8b ec 6a ff 68 ?? ?? ?? ?? 64 a1 00 00 00 00 50 "
        "64 89 25 00 00 00 00 81 ec 20 06 00 00",
        0x7A43E0,
    ),
    "lua_chunk": (
        "83 ec 08 8b 44 24 10 8b 54 24 18 8b 4c 24 14 52",
        0x8EAD60,
    ),
    "reg_msg_call": (
        "51 56 8b 74 24 0c 57 56 e8 ?? ?? ?? ?? 8b f8 83 c4 04 85 ff 74 ?? "
        "8b 87 14 01 00 00 85 c0 74 ?? 6a 01 56 e8 ?? ?? ?? ?? 83 c4 08 85 c0 "
        "89 44 24 08 74 ?? 8d 44 24 08 50 8d 8f 3c 01 00 00",
        0x8FECA0,
    ),
    "lua_tolstring": (
        "56 8b 74 24 08 57 8b 7c 24 10 8b c7 8b ce e8 ?? ?? ?? ?? 83 78 08 04 "
        "74 ?? 50 56 e8 ?? ?? ?? ?? 83 c4 08 85 c0",
        0x8C5610,
    ),
}

# --ui-probe 专用低频 UI 分派/回调锚点（1.50.42 VA；唯一签名 + 运行时入口字节校验）
UI_SIGNATURES = {
    "toolbar_dispatch": (
        "53 56 8b f1 8b 4c 24 10 8b 41 0c 48 83 f8 18 bb 01 00 00 00 "
        "0f 87 ?? ?? ?? ?? ff 24 85 ?? ?? ?? ??",
        0x4683A0,
    ),
    "find_code_handler": (
        "64 a1 00 00 00 00 8b 54 24 08 6a ff 68 ?? ?? ?? ?? 50 "
        "64 89 25 00 00 00 00 83 ec 1c 53 56 33 db 3b d3 57 8b f9",
        0x8F5180,
    ),
    "on_switch_smallmap": (
        "e8 ?? ?? ?? ?? 8b 4c 24 08 8b 54 24 04 51 52 8b c8 "
        "e8 ?? ?? ?? ?? b8 01 00 00 00 c2 08 00",
        0x469B30,
    ),
    "on_switch_smallestmap": (
        "e8 2b 58 fc ff 8b c8 e8 e4 43 fc ff b8 01 00 00 00 c2 08 00",
        0x469B50,
    ),
    "on_open_mail_list": (
        "56 8b f1 8b 8e bc 04 00 00 8b 01 6a 01 6a 01 ff 50 28 "
        "8b 8e c0 04 00 00",
        0x533290,
    ),
}

# --toolbar-probe 专用只读悬浮观测锚点（1.50.42 VA；全部唯一签名 + 运行时入口字节复核）
# 调用约定均已对照反汇编确认（ecx=this，栈参数个数见各钩子 ret N）：
#   WBarWnd::OnMouseMove    0x8ddac0  ret 8   (this, pt1, pt2)
#   WBarWnd::HitTestReflow  0x8dd780  ret 4   (this, packed_xy)
#   WBarWnd::LayoutButton   0x8dc280  ret 0x10(this, btn_idx, cursor_coord, center_coord, mode_ptr)
#   WBarBtn::OnMsg8 Enter   0x8dbcc0  ret 8   (this, x, y) —— vt[+0xa0]，首次进入触发全局 tooltip
#   WBarBtn::OnMsg9 Leave   0x8db560  ret 8   (this, x, y) —— vt[+0x9c]，离开并重置父按钮状态
#   WBarBtn::OnMsg4 State2  0x8dd210  ret 8   (this, x, y) —— vt[+0x90]，子级悬停视觉状态 2
#   WBarBtn::OnMsg5 State1  0x8dd370  ret 8   (this, x, y) —— vt[+0x94]，子级悬停视觉状态 1
#   WBarWnd::Tick           0x8dbb20  ret 0   (this)        —— vt[+0x10c]，[wnd+0x28c]!=0 时翻转悬浮帧
TOOLBAR_SIGNATURES = {
    "tb_on_mouse_move": (
        "51 8b 44 24 08 53 55 8b 6c 24 14 56 57 55 50 8b f1 "
        "e8 ?? ?? ?? ?? 89 44 24",
        0x8DDAC0,
    ),
    "tb_reflow": (
        "83 ec 18 8b 44 24 1c 53 55 56 8b f1 8b ae a0 00 00 00 "
        "0f bf c8 8b d8 57",
        0x8DD780,
    ),
    "tb_layout_btn": (
        "51 53 55 56 8b f1 83 be 78 02 00 00 01 57 8b 7c 24 18",
        0x8DC280,
    ),
    "tb_btn_enter_msg8": (
        "8b 44 24 04 83 ec 08 53 8b 5c 24 14 55 56 57 8b f9 "
        "8b 77 08 53 50 81 e6 80 00 00 00",
        0x8DBCC0,
    ),
    "tb_btn_leave_msg9": (
        "8b 44 24 08 56 57 8b f1 8b 4c 24 0c 50 51 8b ce "
        "e8 ?? ?? ?? ?? 8b f8 8b 46 20",
        0x8DB560,
    ),
    "tb_btn_state2_msg4": (
        "83 ec 0c 53 55 56 8b f1 8b 46 08 8b e8 c1 ed 0d "
        "f7 d5 83 e5 01 a8 02 57",
        0x8DD210,
    ),
    "tb_btn_state1_msg5": (
        "83 ec 20 53 55 8b e9 8b 45 08 8b d8 c1 eb 0d "
        "f7 d3 83 e3 01 a8 02 56 57",
        0x8DD370,
    ),
    "tb_bar_tick": (
        "56 8b f1 8b 86 8c 02 00 00 85 c0 0f 84 ?? ?? ?? ?? "
        "55 57 e8 ?? ?? ?? ?? 8b e8",
        0x8DBB20,
    ),
}

WBAR_BTN_VTABLE_VA = 0xA4AC64

# --toolbar-probe --detail：与 .rea/record_toolbar_hover.py --detail 完全一致的 35 秒补录阶段
DETAIL_PHASE_SPECS = [
    ("idle", "静止基线", 3.0, "鼠标停在画面中部空白处 (400,300)，远离所有按钮，双手离开鼠标"),
    ("starpalace", "星宫图鉴主钮", 5.0, "悬浮星宫图鉴主钮 (515,583) 约 4.5 秒（展开4层子菜单+星宫图鉴提示），最后 0.5 秒准备上移"),
    ("star_sub1", "星宫子项1/4(最下)", 3.0, "光标上移到星宫图鉴最下方第1个子图标（贴近主钮上方），跟随当前图标位置悬停，勿点"),
    ("star_sub2", "星宫子项2/4", 3.0, "光标上移到自下而上第2个子图标（跟随放大后的实际位置），悬停看名称提示"),
    ("star_sub3", "星宫子项3/4", 3.0, "光标上移到自下而上第3个子图标（跟随放大后的实际位置），悬停看名称提示"),
    ("star_sub4", "星宫子项4/4(最上0x18)", 3.0, "光标移到最上方第4个子图标（0x18），悬停确认其名称提示，随后移向好友"),
    ("friend", "好友主钮", 4.0, "悬浮好友主钮 (695,583) 约 3.5 秒（展开家园子项+好友/ALT-F 两行提示）"),
    ("magic", "魔星主钮", 4.0, "悬浮魔星主钮 (575,583) 约 3.5 秒（星命卷子项+魔星降世/#red动态第二行完整提示）"),
    ("task", "任务主钮", 4.0, "途经组队后悬浮任务主钮 (635,583) 约 3.5 秒（今日任务子项+任务/ALT-Q 完整两行提示）"),
    ("leave", "离开收尾", 3.0, "移回 (400,300) 空白处，观察图标缩回 50% 与子菜单/tooltip 消失，静止至结束"),
]

# 仅收录有二进制直接证据的底部工具栏按钮 ID；未知 ID 原样记录数值，不猜名称。
# 内部控件名保留 barwnd_toolbar_*；括号内显示语义按 1.50.42 用户实测修正（含悬停子项）。
TOOLBAR_NAMES = {
    0x01: "barwnd_toolbar_pocket(物品/ALT-E)",
    0x02: "barwnd_toolbar_give(给予/ALT-G)",
    0x03: "barwnd_toolbar_trade(交易/ALT-X)",
    0x04: "barwnd_toolbar_team(组队/ALT-T)",
    0x05: "barwnd_toolbar_task(任务/ALT-Q；悬停子项:今日任务)",
    0x06: "barwnd_toolbar_faction(阵营)",
    0x07: "barwnd_toolbar_friend(好友/ALT-F；悬停子项:家园)",
    0x08: "barwnd_toolbar_attr(人物状态/ALT-W)",
    0x0A: "barwnd_toolbar_home(家园)",
    0x0B: "barwnd_toolbar_shop(元宝商店；悬停子项:畅游特权)",
    0x0C: "barwnd_toolbar_mail(信箱)",
    0x0D: "barwnd_toolbar_clan(家族/ALT-J；悬停子项:帮派和阵营)",
    0x0E: "barwnd_toolbar_pop1(弹出子菜单；悬停子项:交易/给予)",
    0x10: "星神降临(stargod)",
    0x12: "星宿传说(starlegend)",
    0x13: "星宫图鉴(starpalace；悬停子项:星盘/星主/星神/星宿)",
    0x14: "今日任务(dailytask)",
    0x15: "barwnd_toolbar_magic(魔星；悬停子项:星命卷)",
    0x16: "披星戴月(starmoon)",
    0x17: "畅玩特权(enter_changwantequan)",
    0x19: "星命卷(enter_xingmingjuan)",
}

UI_PROBE_SETS = {
    "core": [
        ("prepare", "准备与静止基线", 4.0, "请切回游戏窗口，角色站定，关闭所有面板，双手离开键鼠"),
        ("ui_attr", "底部-人物头像", 5.0, "目标坐标 (455,585)：点击一次，若打开面板2秒后关闭"),
        ("ui_blue_icon", "底部-蓝色未知图标", 5.0, "目标坐标 (545,585)：点击一次，若打开面板2秒后关闭"),
        ("ui_minimap_btn", "小地图-顶排地图图标", 5.0, "目标坐标 (683,9)：点击一次，若打开面板2秒后关闭"),
        ("ui_map_name", "小地图-地图名", 5.0, "目标坐标 (670,28)：点击一次，若打开面板2秒后关闭"),
        ("ui_red_mail", "小地图下-红信封", 5.0, "目标坐标 (648,145)：点击一次，若打开面板2秒后关闭"),
        ("ui_rank", "小地图下-榜", 5.0, "目标坐标 (777,145)：点击一次，若打开面板2秒后关闭"),
        ("ui_expand_row2", "展开-第二排快捷按钮", 5.0, "目标坐标 (791,168)：点击一次展开第二排；本阶段保持展开，不要关闭"),
    ],
    "shortcuts": [
        ("prepare", "准备与静止基线", 3.0, "请确认第二排快捷按钮已展开，角色站定，关闭所有面板，双手离开键鼠"),
        ("sc_jie", "快捷排-节(节日活动)", 4.0, "目标坐标 (491,174)：点击一次，若打开面板约2秒后关闭"),
        ("sc_hua", "快捷排-画", 4.0, "目标坐标 (524,174)：点击一次，若打开面板约2秒后关闭"),
        ("sc_you", "快捷排-友", 4.0, "目标坐标 (557,174)：点击一次，若打开面板约2秒后关闭"),
        ("sc_zhen", "快捷排-阵", 4.0, "目标坐标 (590,174)：点击一次，若打开面板约2秒后关闭"),
        ("sc_zu", "快捷排-族", 4.0, "目标坐标 (623,174)：点击一次，若打开面板约2秒后关闭"),
        ("sc_fu", "快捷排-副", 4.0, "目标坐标 (656,174)：点击一次，若打开面板约2秒后关闭"),
        ("sc_huo", "快捷排-活", 4.0, "目标坐标 (689,174)：点击一次，若打开面板约2秒后关闭"),
        ("sc_sou", "快捷排-搜", 4.0, "目标坐标 (722,174)：点击一次，若打开面板约2秒后关闭"),
        ("r1_yue", "小地图下-金婚/银婚蜜月", 4.0, "目标坐标 (687,144)：点击一次，若打开面板约2秒后关闭"),
        ("r1_gold", "小地图下-幸运砸蛋", 4.0, "目标坐标 (720,144)：点击一次，若打开面板约2秒后关闭"),
        ("r1_tiger", "小地图下-装备状态", 4.0, "目标坐标 (745,144)：悬浮提示“你的装备状态良好”；点击一次观察是否闭环（可能为悬浮状态控件）"),
    ],
    "bottom": [
        ("prepare", "准备与静止基线", 3.0, "请切回游戏窗口，角色站定，关闭所有面板，双手离开键鼠"),
        ("bt_pocket", "底部-物品", 4.0, "目标坐标 (485,585)：点击一次，若打开面板约2秒后关闭"),
        ("bt_green", "底部-星宫图鉴", 4.0, "目标坐标 (515,585)：点击一次，若打开面板约2秒后关闭"),
        ("bt_yellow", "底部-弹出子菜单", 4.0, "目标坐标 (575,585)：点击一次（已知点击无反应，悬停子项为交易/给予）"),
        ("bt_redscroll", "底部-魔星", 4.0, "目标坐标 (605,585)：点击一次，若打开面板约2秒后关闭"),
        ("bt_redflag", "底部-组队", 4.0, "目标坐标 (635,585)：点击一次，若打开面板约2秒后关闭"),
        ("bt_orange", "底部-任务", 4.0, "目标坐标 (665,585)：点击一次，若打开面板约2秒后关闭"),
        ("bt_brown", "底部-家族", 4.0, "目标坐标 (695,585)：点击一次，若打开面板约2秒后关闭"),
        ("bt_badge", "底部-好友", 4.0, "目标坐标 (725,585)：点击一次，若打开面板约2秒后关闭"),
        ("r1_tiger_retry", "小地图下-装备状态复核", 4.0, "目标坐标 (750,148)：悬浮提示“你的装备状态良好”；点击一次观察是否闭环（可能为悬浮状态控件）"),
    ],
}

CMD_NAMES = {
    0x4013: "移动请求",
    0x407b: "寻路/连续移动候选",
    0x4050: "聊天发送",
    0x4210: "反外挂位置校验上报",
    0x4222: "邮件面板查询",
    0x4224: "面板查询(排行榜类)",
    0x4227: "面板查询",
    0x4603: "打开商店",
    0x301e: "角色完整信息/视野刷新",
    0x301f: "角色简要状态",
    0x30a0: "对象完整属性块",
    0x300d: "对象属性增量",
    0x3012: "物品实例同步",
    0x30ad: "位置校验应答",
    0x30bf: "邮件面板应答(0x4222)",
    0x30c0: "面板应答(0x4224)",
    0x30c2: "面板应答(0x4227)",
    0x30ea: "商店商品数据",
}

# 1.50.42 s2c 密钥表前 32 字节（VA 0xa46420 / 文件偏移 0x646420；
# 旧 1.50.22 为 VA 0xa43eb8 / 文件偏移 0x643eb8）。按前缀校准，禁止盲写。
S2C_KEY_SIG = (
    "a6 0b 31 d1 ac b5 df 98 db 72 fd 2f b7 df 1a d0 "
    "ed af e1 b8 96 7e 26 6a 45 90 7c ba 99 7f 2c f1"
)
S2C_KEY_FALLBACK_RVA = 0x646420

JS_TEMPLATE = r"""
'use strict';
const game = Process.findModuleByName('Game.exe');
const IMAGE_BASE = ptr('0x400000');
const HEX = '0123456789abcdef';

// 整个采集周期的硬预算：高频包只在 JS 内聚合计数，按阶段采样少数代表包发给 Python。
const LIMIT = {
  sendTotal: 1200,
  c2s: 120,
  c2s_wire: 16,
  s2c: 320,
  lua: 80,
  reg: 80,
  file: 320,
  state: 120,
  state_err: 6,
  ui: 160,
  tb: 600,
  seenPaths: 512,
  s2cPerCmdPhase: 2,
  s2cPanelPerPhase: 6,
  c2sPerCmdPhase: 4,
};
const PANEL_S2C = {0x30bf: 1, 0x30c0: 1, 0x30c2: 1, 0x30ea: 1, 0x303f: 1, 0x305d: 1};
const counts = {c2s_total: 0, c2s_wire_total: 0, s2c_total: 0, lua_total: 0, reg_total: 0, file_total: 0, tb_total: 0};
const sentByKind = {c2s: 0, c2s_wire: 0, s2c: 0, lua: 0, reg: 0, file: 0, state: 0, state_err: 0, ui: 0, tb: 0};
const dropped = {};
let c2sDelta = Object.create(null);
let wireDelta = Object.create(null);
let s2cDelta = Object.create(null);
let perPhase = Object.create(null);
const seenPaths = Object.create(null);
let seenPathCount = 0;
let sentTotal = 0;
let seq = 0;
let currentPhase = 'init';
let s2cKey = null;
let c2sReady = false;

function bump(obj, key) {
  const k = String(key);
  obj[k] = (obj[k] || 0) + 1;
}
function cstr(p, maxLen) {
  try {
    if (p.isNull() || p.address === 0) return null;
    const s = p.readCString(maxLen || 200);
    if (s === null) return null;
    return String(s).split('\0')[0].split('\ufffd')[0].slice(0, maxLen || 200);
  } catch (e) { return '<unreadable>'; }
}
function hexOf(p, n) {
  try {
    const b = new Uint8Array(p.readByteArray(n));
    let s = '';
    for (let i = 0; i < b.length; i++) s += HEX[b[i] >> 4] + HEX[b[i] & 15];
    return s;
  } catch (e) { return null; }
}
function validPtr(p, align) {
  if (!p || p.isNull()) return false;
  const a = p.toUInt32();
  if (a < 0x10000 || a >= 0x80000000) return false;
  return !align || (a % align) === 0;
}
function callerOf(ctx) {
  try {
    const ra = ctx.sp.readPointer();
    const m = Process.findModuleByAddress(ra);
    return m ? m.name + '+0x' + ra.sub(m.base).toString(16).replace(/^0x/, '') : ra.toString();
  } catch (e) { return null; }
}
function ror8(b, s) {
  s &= 7;
  return s ? ((b >>> s) | ((b << (8 - s)) & 0xff)) : b;
}
// s2c 表密码逐字节无状态：只读前 18 字节即可还原明文 cmd（i=0,1），无需整帧解密。
function peekS2cCmd(p, len, flag) {
  if (!flag || !s2cKey || len < 0x14) return p.add(2).readU16();
  const b = new Uint8Array(p.add(2).readByteArray(18));
  let pos = ((b[14] | (b[15] << 8) | (b[16] << 16) | (b[17] << 24)) - 0x0d) & 0xfff;
  const lo = ror8(s2cKey[pos] ^ ror8(b[0], pos & 7), 3);
  pos = (pos + 1) & 0xfff;
  const hi = ror8(s2cKey[pos] ^ ror8(b[1], pos & 7), 3);
  return lo | (hi << 8);
}
function sampleAllowed(key, limit) {
  const n = perPhase[key] || 0;
  if (n >= limit) return false;
  perPhase[key] = n + 1;
  return true;
}
function emitSample(kind, bucket, fields, data) {
  // prepare 倒计时阶段的状态变化只更新 JS 内基线，不消耗正式 tb 事件预算
  if (bucket === 'tb' && currentPhase === 'prepare' && kind !== 'tb_error') {
    bump(counts, 'tb_prepare_filtered');
    return false;
  }
  if (sentTotal >= LIMIT.sendTotal || sentByKind[bucket] >= (LIMIT[bucket] || 50)) {
    bump(dropped, kind + '_cap');
    return false;
  }
  sentTotal++;
  sentByKind[bucket]++;
  send(Object.assign({kind: kind, seq: ++seq, phase: currentPhase, wall: Date.now()}, fields), data || null);
  return true;
}
function flushStats() {
  send({
    kind: 'stats', seq: ++seq, phase: currentPhase, wall: Date.now(),
    counts: counts, dropped: dropped, sentByKind: sentByKind,
    c2s: c2sDelta, c2s_wire: wireDelta, s2c: s2cDelta,
  });
  c2sDelta = Object.create(null);
  wireDelta = Object.create(null);
  s2cDelta = Object.create(null);
}
function vaToPtr(va) {
  return game.base.add(ptr(va).sub(IMAGE_BASE));
}
function install(label, va, expectedHex, callbacks) {
  const p = vaToPtr(va);
  const n = expectedHex.length / 2;
  const actual = hexOf(p, n);
  if (actual !== expectedHex) {
    send({kind: 'hook_skipped', label: label, va: va, addr: p.toString(), expected: expectedHex, actual: actual});
    return false;
  }
  try {
    Interceptor.attach(p, callbacks);
    send({kind: 'hook_installed', label: label, va: va, addr: p.toString()});
    return true;
  } catch (e) {
    send({kind: 'hook_error', label: label, va: va, error: String(e)});
    return false;
  }
}

// Frida recv() 只投递一条消息，必须在回调内重新订阅才能持续接收。
function onPhaseMessage(msg) {
  recv('phase', onPhaseMessage);
  try {
    flushStats();
    currentPhase = String((msg && msg.phase) || 'unknown').slice(0, 32);
    perPhase = Object.create(null);
  } catch (e) {}
}
function onFlushMessage() {
  recv('flush', onFlushMessage);
  try { flushStats(); } catch (e) {}
}
recv('phase', onPhaseMessage);
recv('flush', onFlushMessage);

if (!game) {
  send({kind: 'fatal', error: 'Game.exe module not found'});
} else {
  const keyRva = $S2C_KEY_RVA;
  const keyHead = $S2C_KEY_HEAD;
  if (keyRva && keyHead) {
    try {
      const keyPtr = game.base.add(keyRva);
      s2cKey = (hexOf(keyPtr, 16) === keyHead)
        ? new Uint8Array(keyPtr.readByteArray(4096))
        : null;
    } catch (e) {
      s2cKey = null;
    }
  }
  send({
    kind: 'startup', pid: Process.id, arch: Process.arch,
    base: game.base.toString(), size: game.size, path: game.path,
    s2cHeaderPeek: !!s2cKey, s2cKeyRva: keyRva,
  });

  const A = $ADDRS;
  if ($TOOLBAR_PROBE) {
    installToolbarProbeHooks();
  }
  if ($TOOLBAR_ONLY) {
    setInterval(flushStats, 2000);
  } else {
  let luaTolString = null;
  try {
    const ltsPtr = vaToPtr(A.lua_tolstring);
    if (hexOf(ltsPtr, $SIG_lua_tolstring.length / 2) === $SIG_lua_tolstring) {
      luaTolString = new NativeFunction(ltsPtr, 'pointer', ['pointer', 'int', 'pointer']);
    }
  } catch (e) {
    luaTolString = null;
  }
  c2sReady = install('c2s', A.c2s, $SIG_c2s, {
    onEnter(args) {
      try {
        const p = args[1];
        if (p.isNull()) return;
        const len = p.readU16() + 2;
        if (len < 4 || len > 0x8000) return;
        const cmd = p.add(2).readU16();
        bump(counts, 'c2s_total');
        bump(c2sDelta, cmd);
        if (cmd === 0x4004) { bump(dropped, 'c2s_login_redacted'); return; }
        const hot = (cmd === 0x4013 || cmd === 0x407b || cmd === 0x4222 || cmd === 0x4224 || cmd === 0x4227);
        if (!sampleAllowed('c2s:' + cmd, hot ? 6 : LIMIT.c2sPerCmdPhase)) {
          bump(dropped, 'c2s_sample');
          return;
        }
        emitSample('net_c2s', 'c2s', {
          dir: 'c2s', cmd: cmd, len: len, caller: callerOf(this.context),
        }, p.readByteArray(Math.min(len, 50)));
      } catch (e) {}
    }
  });

  install('c2s_wire', A.c2s_wire, $SIG_c2s_wire, {
    onEnter(args) {
      try {
        const p = args[0];
        const len = args[1].toInt32();
        if (p.isNull() || len < 4 || len > 0x10000) return;
        const cmd = p.add(2).readU16();
        bump(counts, 'c2s_wire_total');
        bump(wireDelta, cmd);
        // 移动/面板查询字段在 c2s 已完整内联；wire 仅补聊天内联文本或在 c2s 缺失时兜底
        if (c2sReady && cmd !== 0x4050) { bump(dropped, 'c2s_wire_dedup'); return; }
        if (cmd === 0x4004) return;
        if (!sampleAllowed('wire:' + cmd, 2)) { bump(dropped, 'c2s_wire_sample'); return; }
        emitSample('net_c2s', 'c2s_wire', {
          dir: 'c2s_wire', cmd: cmd, len: len, caller: callerOf(this.context),
        }, p.readByteArray(Math.min(len, 50)));
      } catch (e) {}
    }
  });

  install('s2c', A.s2c, $SIG_s2c, {
    onEnter(args) {
      try {
        const p = args[0];
        const len = args[1].toInt32();
        const flag = args[2].toInt32();
        if (p.isNull() || len < 4 || len > 0x100000) return;
        let cmd = -1;
        try { cmd = peekS2cCmd(p, len, flag); } catch (e) {}
        bump(counts, 's2c_total');
        if (cmd >= 0) bump(s2cDelta, cmd); else bump(s2cDelta, 'unknown');
        const lim = PANEL_S2C[cmd] ? LIMIT.s2cPanelPerPhase : LIMIT.s2cPerCmdPhase;
        if (!sampleAllowed('s2c:' + cmd, lim)) { bump(dropped, 's2c_sample'); return; }
        emitSample('net_s2c', 's2c', {
          dir: 's2c', cmd: cmd, len: len, flag: flag, caller: callerOf(this.context),
        }, p.readByteArray(Math.min(len, 76)));
      } catch (e) {}
    }
  });

  install('luaL_loadbuffer', A.lua_chunk, $SIG_lua_chunk, {
    onEnter(args) {
      try {
        bump(counts, 'lua_total');
        if (sentByKind.lua >= LIMIT.lua) { bump(dropped, 'lua_cap'); return; }
        const sz = args[2].toInt32();
        if (sz < 0 || sz > 0x100000) return;
        emitSample('lua_chunk', 'lua', {
          name: cstr(args[3], 160), size: sz, caller: callerOf(this.context),
        });
      } catch (e) {}
    }
  });

  install('RegMsgCall', A.reg_msg_call, $SIG_reg_msg_call, {
    onEnter(args) {
      try {
        bump(counts, 'reg_total');
        if (sentByKind.reg >= LIMIT.reg) { bump(dropped, 'reg_cap'); return; }
        // RegMsgCall 是 lua_CFunction(L)：args[0] 为 L，回调名在 Lua 栈索引 1
        let cbName = null;
        if (luaTolString) {
          try { cbName = cstr(luaTolString(args[0], 1, ptr(0)), 120); } catch (e) {}
        }
        emitSample('reg_msg_call', 'reg', {
          name: cbName, caller: callerOf(this.context),
        });
      } catch (e) {}
    }
  });

  const openExp = game.enumerateExports().find(e => e.name === '?Open@WFile@@QAEKPBD@Z');
  if (openExp) {
    try {
      Interceptor.attach(openExp.address, {
        onEnter(args) {
          try {
            bump(counts, 'file_total');
            if (sentByKind.file >= LIMIT.file || seenPathCount >= LIMIT.seenPaths) {
              bump(dropped, 'file_cap');
              return;
            }
            const path = cstr(args[0], 200);
            if (!path || seenPaths[path]) { bump(dropped, 'file_dup'); return; }
            seenPaths[path] = 1;
            seenPathCount++;
            emitSample('file_open', 'file', {path: path, caller: callerOf(this.context)});
          } catch (e) {}
        }
      });
      send({kind: 'hook_installed', label: 'WFile::Open', addr: openExp.address.toString()});
    } catch (e) {
      send({kind: 'hook_error', label: 'WFile::Open', error: String(e)});
    }
  } else {
    send({kind: 'hook_skipped', label: 'WFile::Open', reason: 'export not found'});
  }

  setInterval(flushStats, 2000);

  if ($STATE_DIFF) {
    startStateWatcher();
  }
  if ($UI_PROBE) {
    installUiProbeHooks();
  }
  }
}

// --toolbar-probe：只读观测 WBarWnd / WBarBtn 悬浮态。
// 高频入口（OnMouseMove / HitTestReflow / LayoutButton / Tick）在第一行做指针/坐标/开关过滤，
// 内存快照仅在过滤通过后读取，且与上次快照比较，仅变化时上报。
function installToolbarProbeHooks() {
  const T = $TB_ADDRS;
  const S = $TB_SIGS;
  const btnVt = vaToPtr($TB_BTN_VT).toString();
  const prevKeys = Object.create(null);
  let lastMoveSelf = '', lastMovePt = -1, lastMoveEmit = 0, lastMoveHover = -2;
  let lastRefSelf = '', lastRefPt = -1;
  let lastLayoutKey = '';
  let tbErrSent = 0;

  function i32(p) {
    try { return p.readS32(); } catch (e) { return 0; }
  }
  function u32(p) {
    try { return p.readU32(); } catch (e) { return 0; }
  }
  function gbkHexAt(p, maxLen) {
    try {
      if (!validPtr(p, 1)) return '';
      const b = new Uint8Array(p.readByteArray(maxLen));
      let n = 0;
      while (n < b.length && b[n] !== 0) n++;
      return n > 0 ? (hexOf(p, n) || '') : '';
    } catch (e) { return ''; }
  }
  function tbError(where, e) {
    bump(counts, 'tb_err');
    if (tbErrSent++ < 4) {
      emitSample('tb_error', 'tb', {where: where, error: String(e).slice(0, 120)});
    }
  }
  function readChildInfo(btn) {
    const out = {sub_count: 0, sub_visible: false, sub_ids: [], tip_visible: false, tip_xywh: null};
    try {
      const beg = btn.add(0x14).readPointer();
      const end = btn.add(0x18).readPointer();
      if (!validPtr(beg, 4) || !validPtr(end, 4) || end.toUInt32() < beg.toUInt32()) return out;
      const n = Math.min(16, end.sub(beg).toInt32() >> 2);
      for (let i = 0; i < n; i++) {
        const c = beg.add(i * 4).readPointer();
        if (!validPtr(c, 4)) continue;
        const vt = c.readPointer().toString();
        const vis = (u32(c.add(8)) & 1) !== 0;
        if (vt === btnVt) {
          out.sub_count++;
          if (vis) out.sub_visible = true;
          const cid = i32(c.add(0x31c));
          if (vis) out.sub_ids.push(cid);
        } else {
          if (vis) out.tip_visible = true;
          if (vis && !out.tip_xywh) {
            out.tip_xywh = [i32(c.add(0xa0)), i32(c.add(0xa4)), i32(c.add(0xa8)), i32(c.add(0xac))];
          }
        }
      }
    } catch (e) {}
    return out;
  }
  function snapBtn(btn, withChildren) {
    const b = btn.add(0);
    const tipPtr = b.add(0x1c4).readPointer();
    const s = {
      btn: b.toString(),
      id: i32(b.add(0x31c)),
      scale: i32(b.add(0x320)),
      hover: (u32(b.add(8)) & 0x80) !== 0,
      vis: (u32(b.add(8)) & 1) !== 0,
      xywh: [i32(b.add(0xa0)), i32(b.add(0xa4)), i32(b.add(0xa8)), i32(b.add(0xac))],
      frame: i32(b.add(0x238)),
      frame_ms: i32(b.add(0x32c)),
      tip_hex: gbkHexAt(tipPtr, 96),
    };
    if (withChildren) {
      const ch = readChildInfo(b);
      s.sub_count = ch.sub_count;
      s.sub_visible = ch.sub_visible;
      s.sub_ids = ch.sub_ids;
      s.tip_visible = ch.tip_visible;
      s.tip_xywh = ch.tip_xywh;
    }
    return s;
  }
  function snapBar(wnd) {
    const cnt = Math.max(0, Math.min(24, i32(wnd.add(0x258))));
    const arr = wnd.add(0x254).readPointer();
    const btns = [];
    if (validPtr(arr, 4)) {
      for (let i = 0; i < cnt; i++) {
        const bp = arr.add(i * 4).readPointer();
        if (validPtr(bp, 4)) btns.push(snapBtn(bp, i === i32(wnd.add(0x25c))));
      }
    }
    return {
      wnd: wnd.toString(),
      vis: (u32(wnd.add(8)) & 1) !== 0,
      orient: i32(wnd.add(0x278)),
      hover_idx: i32(wnd.add(0x25c)),
      radius: i32(wnd.add(0x260)),
      max_scale: i32(wnd.add(0x264)),
      base_scale: i32(wnd.add(0x268)),
      timer_on: i32(wnd.add(0x28c)),
      btns: btns,
    };
  }
  function keyOf(obj) {
    return JSON.stringify(obj);
  }
  function emitChanged(evKind, key, obj, extra) {
    const k = keyOf(obj);
    if (prevKeys[key] === k) {
      bump(dropped, 'tb_unchanged');
      return;
    }
    prevKeys[key] = k;
    bump(counts, 'tb_total');
    emitSample(evKind, 'tb', Object.assign({snapshot: obj}, extra || {}));
  }

  // 1) WBarWnd::OnMouseMove(this=ecx, pt1, pt2)，ret 8
  install('tb_on_mouse_move', T.tb_on_mouse_move, S.tb_on_mouse_move, {
    onEnter(args) {
      try {
        const self = this.context.ecx;
        const pt0 = args[0].toInt32();
        const pt1 = args[1].toInt32();
        const s = self.toString();
        if (s === lastMoveSelf && pt1 === lastMovePt) { bump(dropped, 'tb_move_same_xy'); return; }
        lastMoveSelf = s; lastMovePt = pt1;
        if (i32(self.add(0x258)) < 2) return; // 只关心主工具栏（多按钮），跳过单项子菜单
        const hov = i32(self.add(0x25c));
        const now = Date.now();
        if (hov === lastMoveHover && now - lastMoveEmit < 250) { bump(dropped, 'tb_move_throttle'); return; }
        lastMoveHover = hov; lastMoveEmit = now;
        const snap = snapBar(self);
        emitChanged('tb_mouse', 'bar:' + s, snap, {
          x: pt1 << 16 >> 16, y: pt0 >> 16,
        });
      } catch (e) { tbError('on_mouse_move', e); }
    }
  });

  // 2) WBarWnd::HitTestAndReflow(this=ecx, packed_xy)，ret 4
  install('tb_reflow', T.tb_reflow, S.tb_reflow, {
    onEnter(args) {
      try {
        const self = this.context.ecx;
        const pt = args[0].toInt32();
        const s = self.toString();
        if (s === lastRefSelf && pt === lastRefPt) { bump(dropped, 'tb_reflow_same_xy'); return; }
        lastRefSelf = s; lastRefPt = pt;
        this.bar = i32(self.add(0x258)) >= 2 ? self : null;
      } catch (e) { this.bar = null; }
    },
    onLeave() {
      try {
        if (!this.bar) return;
        const snap = snapBar(this.bar);
        emitChanged('tb_reflow', 'bar:' + snap.wnd, snap, {});
      } catch (e) { tbError('reflow', e); }
    }
  });

  // 3) WBarWnd::LayoutButton(this=ecx, idx, cursor, center, modePtr)，ret 0x10
  install('tb_layout_btn', T.tb_layout_btn, S.tb_layout_btn, {
    onEnter(args) {
      try {
        const self = this.context.ecx;
        const idx = args[0].toInt32();
        const cur = args[1].toInt32();
        const ctr = args[2].toInt32();
        const k = self.toString() + ':' + idx + ':' + cur + ':' + ctr;
        if (k === lastLayoutKey) { bump(dropped, 'tb_layout_same'); return; }
        lastLayoutKey = k;
        if (i32(self.add(0x258)) < 2 || idx < 0 || idx >= i32(self.add(0x258))) { this.btn = null; return; }
        this.btn = self.add(0x254).readPointer().add(idx * 4).readPointer();
        this.idx = idx; this.cur = cur; this.ctr = ctr;
      } catch (e) { this.btn = null; }
    },
    onLeave(retval) {
      try {
        if (!this.btn || !validPtr(this.btn, 4)) return;
        const b = snapBtn(this.btn, false);
        if (prevKeys['layout:' + b.btn] === b.scale) { bump(dropped, 'tb_layout_scale_same'); return; }
        prevKeys['layout:' + b.btn] = b.scale;
        bump(counts, 'tb_total');
        emitSample('tb_layout', 'tb', {
          btn: b.btn, index: this.idx, id: b.id, scale: b.scale,
          w: b.xywh[2], h: b.xywh[3], cursor_coord: this.cur, center_coord: this.ctr,
          ret_size: retval.toInt32(),
        });
      } catch (e) { tbError('layout_btn', e); }
    }
  });

  // 4) WBarBtn 进入/离开与视觉状态（msg 8 / msg 9 / msg 4 / msg 5）
  const btnHooks = [
    ['tb_btn_enter_msg8', 'tb_enter'],
    ['tb_btn_leave_msg9', 'tb_leave'],
    ['tb_btn_state2_msg4', 'tb_state2'],
    ['tb_btn_state1_msg5', 'tb_state1'],
  ];
  for (const [hookKey, evKind] of btnHooks) {
    install(hookKey, T[hookKey], S[hookKey], {
      onEnter() {
        try {
          const btn = this.context.ecx;
          const snap = snapBtn(btn, true);
          emitChanged(evKind, 'btn:' + snap.btn, snap, {event: evKind});
        } catch (e) { tbError(evKind, e); }
      }
    });
  }

  // 5) WBarWnd::Tick(this=ecx)：第一行检查 [this+0x28c] 悬浮帧定时器开关
  install('tb_bar_tick', T.tb_bar_tick, S.tb_bar_tick, {
    onEnter() {
      try {
        const self = this.context.ecx;
        if (u32(self.add(0x28c)) === 0) { bump(dropped, 'tb_tick_off'); return; }
        this.bar = self;
      } catch (e) { this.bar = null; }
    },
    onLeave() {
      try {
        if (!this.bar) return;
        const snap = snapBar(this.bar);
        emitChanged('tb_tick', 'tick:' + snap.wnd, {
          wnd: snap.wnd, timer_on: snap.timer_on,
          frames: snap.btns.map(b => [b.id, b.frame, b.frame_ms]),
        }, {});
      } catch (e) { tbError('bar_tick', e); }
    }
  });
}

// --ui-probe：仅钩低频 UI 分派/回调入口，不钩 WndProc / WM_MOUSEMOVE。
function installUiProbeHooks() {
  const U = $UI_ADDRS;
  const S = $UI_SIGS;
  install('toolbar_dispatch', U.toolbar_dispatch, S.toolbar_dispatch, {
    onEnter(args) {
      try {
        const msg = args[1];
        if (msg.isNull()) return;
        const btnId = msg.add(0xc).readU32();
        if (btnId > 0x1000) return;
        emitSample('ui_toolbar', 'ui', {
          button_id: btnId, caller: callerOf(this.context),
        });
      } catch (e) {}
    }
  });

  // FindCodeHandler(window=ecx, code=[esp+8]=args[1], out=[esp+4]=args[0])
  install('find_code_handler', U.find_code_handler, S.find_code_handler, {
    onEnter(args) {
      this.out = args[0];
      this.code = cstr(args[1], 64);
      try { this.win = this.context.ecx.toString(); } catch (e) { this.win = null; }
    },
    onLeave(retval) {
      try {
        if (!this.code || !this.out || this.out.isNull() || retval.isNull()) return;
        const fn = this.out.readPointer();
        if (fn.isNull()) return;
        const m = Process.findModuleByAddress(fn);
        const fnStr = m ? m.name + '+0x' + fn.sub(m.base).toString(16).replace(/^0x/, '') : fn.toString();
        emitSample('ui_code', 'ui', {code: this.code, fn: fnStr, window: this.win});
      } catch (e) {}
    }
  });

  const concrete = [
    ['on_switch_smallmap', 'OnSwitchSmallMap'],
    ['on_switch_smallestmap', 'OnSwitchSmallestMap'],
    ['on_open_mail_list', 'OnOpenMailList'],
  ];
  for (const [key, label] of concrete) {
    install(key, U[key], S[key], {
      onEnter() {
        try {
          emitSample('ui_handler', 'ui', {label: label, caller: callerOf(this.context)});
        } catch (e) {}
      }
    });
  }
}

// 只读对象差分监视：4Hz 读取已知字段，仅变化上报；不扫描、不写内存。
let prevHero = null;
let prevMail = null;
let prevRootBytes = null;
let prevRootHash = null;

function tryReadBytes(p, n) {
  try { return new Uint8Array(p.readByteArray(n)); } catch (e) { return null; }
}
function u16le(b, o) { return b[o] | (b[o + 1] << 8); }
function u32le(b, o) {
  return (b[o] | (b[o + 1] << 8) | (b[o + 2] << 16) | (b[o + 3] << 24)) >>> 0;
}
function hexBytes(b) {
  let s = '';
  for (let i = 0; i < b.length; i++) s += HEX[b[i] >> 4] + HEX[b[i] & 15];
  return s;
}
function fnv1a(b) {
  let h = 0x811c9dc5;
  for (let i = 0; i < b.length; i++) { h ^= b[i]; h = Math.imul(h, 0x01000193) >>> 0; }
  return h >>> 0;
}
function reportStateError(where, p) {
  bump(counts, 'state_ptr_err');
  if (sentByKind.state_err >= LIMIT.state_err) return;
  emitSample('state_error', 'state_err', {
    where: where, addr: p ? p.toString() : 'null',
  });
}
function diffFields(prev, cur, keys) {
  const changed = [];
  const diff = {};
  for (const k of keys) {
    if (!prev || prev[k] !== cur[k]) {
      changed.push(k);
      diff[k] = prev ? [prev[k], cur[k]] : [null, cur[k]];
    }
  }
  return {changed: changed, diff: diff};
}
function tickState() {
  try {
    const appB = tryReadBytes(ptr('0xabc1d0'), 4);
    const app = appB ? makePtrFromBytes(appB, 0) : ptr(0);
    if (appB && !validPtr(app, 4)) reportStateError('app', app);
    if (validPtr(app, 4)) {
      const hero = app.add(0x908).readPointer();
      if (!validPtr(hero, 4)) {
        reportStateError('hero', hero);
      } else {
        const hb = tryReadBytes(hero.add(4), 80);
        if (!hb) {
          reportStateError('hero_body', hero);
        } else {
          const cur = {
            ptr: hero.toString(),
            name_hex: hexBytes(hb.subarray(0, 32)),
            object_id: u32le(hb, 0x20),
            shape: u16le(hb, 0x24),
            pixel_x: u32le(hb, 0x26),
            pixel_y: u32le(hb, 0x2a),
            direction: hb[0x2e],
            target_x: u32le(hb, 0x48),
            target_y: u32le(hb, 0x4c),
          };
          const keys = ['ptr', 'object_id', 'shape', 'pixel_x', 'pixel_y', 'direction', 'target_x', 'target_y'];
          const d = diffFields(prevHero, cur, keys);
          if (d.changed.length > 0) {
            if (emitSample('state_diff', 'state', {
              what: 'hero', hero: cur, changed: d.changed, diff: d.diff,
            })) {
              prevHero = cur;
            }
          }
        }
      }
    }

    const mailB = tryReadBytes(ptr('0xac1018'), 4);
    const mail = mailB ? makePtrFromBytes(mailB, 0) : ptr(0);
    if (validPtr(mail, 4)) {
      const mb = tryReadBytes(mail.add(0x470), 0x4ec);
      if (!mb) {
        reportStateError('mail_mgr', mail);
      } else {
        const curMail = {
          ptr: mail.toString(),
          root_wnd: hexBytes(mb.subarray(0, 4)),
          root_wnd_val: u32le(mb, 0),
          page_ctrl: u32le(mb, 0x28),
          list_ctrl: u32le(mb, 0x38),
          total: u32le(mb, 0x4e4),
          new_mail: u32le(mb, 0x4e8),
        };
        const mk = ['ptr', 'root_wnd_val', 'page_ctrl', 'list_ctrl', 'total', 'new_mail'];
        const md = diffFields(prevMail, curMail, mk);
        if (md.changed.length > 0) {
          emitSample('state_diff', 'state', {what: 'mail', mail: curMail, changed: md.changed});
          prevMail = curMail;
        }
        const rootWnd = ptr(curMail.root_wnd_val);
        if (curMail.root_wnd_val !== 0 && !validPtr(rootWnd, 4)) {
          reportStateError('mail_root', rootWnd);
        } else if (validPtr(rootWnd, 4)) {
          const rb = tryReadBytes(rootWnd, 64);
          if (!rb) {
            reportStateError('mail_root_hdr', rootWnd);
          } else {
            const rh = fnv1a(rb);
            if (!prevRootBytes) {
              if (emitSample('state_diff', 'state', {
                what: 'mail_root_hdr', root_wnd: rootWnd.toString(), hash: rh, init: true, changes: [],
              })) {
                prevRootBytes = rb;
                prevRootHash = rh;
              }
            } else if (rh !== prevRootHash) {
              const changes = [];
              for (let i = 0; i < 64 && changes.length < 16; i++) {
                if (rb[i] !== prevRootBytes[i]) changes.push([i, prevRootBytes[i], rb[i]]);
              }
              if (emitSample('state_diff', 'state', {
                what: 'mail_root_hdr', root_wnd: rootWnd.toString(), hash: rh, prev_hash: prevRootHash, changes: changes,
              })) {
                prevRootBytes = rb;
                prevRootHash = rh;
              }
            }
          }
        }
      }
    }
  } catch (e) {
    bump(dropped, 'state_tick_err');
  }
}
function makePtrFromBytes(b, o) {
  return ptr('0x' + u32le(b, o).toString(16));
}
function startStateWatcher() {
  send({kind: 'state_watcher_started', interval_ms: 250, root_hdr_bytes: 64});
  setInterval(tickState, 250);
}
"""

k32 = ctypes.WinDLL("kernel32", use_last_error=True)
adv = ctypes.WinDLL("advapi32", use_last_error=True)
user32 = ctypes.WinDLL("user32", use_last_error=True)

k32.OpenProcess.restype = wt.HANDLE
k32.OpenProcess.argtypes = [wt.DWORD, wt.BOOL, wt.DWORD]
k32.CloseHandle.argtypes = [wt.HANDLE]
k32.GetCurrentProcess.restype = wt.HANDLE
k32.QueryFullProcessImageNameW.argtypes = [
    wt.HANDLE, wt.DWORD, wt.LPWSTR, ctypes.POINTER(wt.DWORD)]
k32.LocalFree.argtypes = [ctypes.c_void_p]
adv.OpenProcessToken.argtypes = [
    wt.HANDLE, wt.DWORD, ctypes.POINTER(wt.HANDLE)]
adv.GetTokenInformation.argtypes = [
    wt.HANDLE, wt.DWORD, ctypes.c_void_p, wt.DWORD, ctypes.POINTER(wt.DWORD)]
adv.ConvertSidToStringSidW.argtypes = [ctypes.c_void_p, ctypes.POINTER(wt.LPWSTR)]

EnumProc = ctypes.WINFUNCTYPE(wt.BOOL, wt.HWND, wt.LPARAM)


def sig_search(data: bytes, pattern: str) -> list[int]:
    rx = b"".join(b"." if p == "??" else re.escape(bytes([int(p, 16)]))
                  for p in pattern.split())
    return [m.start() for m in re.finditer(b"(?=" + rx + b")", data)]


def calibrate(exe_path: str, signatures: dict | None = None) -> dict[str, dict]:
    data = Path(exe_path).read_bytes()
    out = {}
    for name, (sig, fallback) in (signatures or SIGNATURES).items():
        hits = sig_search(data, sig)
        unique = len(hits) == 1
        va = hits[0] + IMAGE_BASE if unique else fallback
        out[name] = {
            "va": va,
            "calibrated": unique,
            "hits": len(hits),
            "sig_hex": sig.replace(" ", "").replace("??", ""),
            "expected_hex": data[va - IMAGE_BASE:va - IMAGE_BASE + len(sig.split())].hex()
            if IMAGE_BASE <= va < IMAGE_BASE + len(data) else "",
        }
    return out


def calibrate_s2c_key(data: bytes) -> tuple[dict, bytes | None]:
    """按 32B 前缀定位 s2c 密钥表；签名不唯一且回退地址字节不符时禁用，绝不盲用。"""
    expected = bytes.fromhex(S2C_KEY_SIG.replace(" ", ""))
    hits = sig_search(data, S2C_KEY_SIG)
    unique = len(hits) == 1
    rva = hits[0] if unique else S2C_KEY_FALLBACK_RVA
    verified = 0 <= rva <= len(data) - 4096 and data[rva:rva + len(expected)] == expected
    if not verified:
        return {
            "rva": None, "va": None, "calibrated": unique, "verified": False,
            "hits": len(hits), "head_hex": "",
        }, None
    key = data[rva:rva + 4096]
    return {
        "rva": rva, "va": rva + IMAGE_BASE, "calibrated": unique, "verified": True,
        "hits": len(hits), "head_hex": key[:16].hex(),
    }, key


def _token_il_sid(hproc: wt.HANDLE) -> str | None:
    tok = wt.HANDLE()
    if not adv.OpenProcessToken(hproc, 0x0008, ctypes.byref(tok)):
        return None
    try:
        buf = (ctypes.c_byte * 256)()
        sz = wt.DWORD()
        if not adv.GetTokenInformation(tok, 25, buf, 256, ctypes.byref(sz)):
            return None
        sid = ctypes.cast(buf, ctypes.POINTER(ctypes.c_void_p))[0]
        s = wt.LPWSTR()
        if not adv.ConvertSidToStringSidW(sid, ctypes.byref(s)):
            return None
        try:
            return s.value
        finally:
            k32.LocalFree(s)
    finally:
        k32.CloseHandle(tok)


def preflight(pid: int) -> dict:
    info: dict = {"pid": pid, "self_il": _token_il_sid(k32.GetCurrentProcess())}
    h = k32.OpenProcess(0x1000, False, pid)  # PROCESS_QUERY_LIMITED_INFORMATION
    if not h:
        info["error"] = f"OpenProcess(QUERY_LIMITED) err={ctypes.get_last_error()}"
        return info
    try:
        buf = ctypes.create_unicode_buffer(1024)
        n = wt.DWORD(1024)
        if k32.QueryFullProcessImageNameW(h, 0, buf, ctypes.byref(n)):
            info["path"] = buf.value
        info["target_il"] = _token_il_sid(h)
    finally:
        k32.CloseHandle(h)

    ctypes.set_last_error(0)
    hv = k32.OpenProcess(0x0410, False, pid)  # VM_READ | QUERY_INFORMATION
    info["vm_read_err"] = 0 if hv else ctypes.get_last_error()
    info["vm_read_allowed"] = bool(hv)
    if hv:
        k32.CloseHandle(hv)

    hwnds = []

    def cb(hwnd, _):
        wp = wt.DWORD()
        user32.GetWindowThreadProcessId(hwnd, ctypes.byref(wp))
        if wp.value == pid and user32.IsWindowVisible(hwnd):
            ln = user32.GetWindowTextLengthW(hwnd)
            if ln:
                b = ctypes.create_unicode_buffer(ln + 1)
                user32.GetWindowTextW(hwnd, b, ln + 1)
                rc = wt.RECT()
                user32.GetWindowRect(hwnd, ctypes.byref(rc))
                hwnds.append({
                    "hwnd": hwnd, "title": b.value,
                    "rect": [rc.left, rc.top, rc.right, rc.bottom],
                })
        return True

    user32.EnumWindows(EnumProc(cb), 0)
    info["windows"] = hwnds
    return info


def find_game_pid() -> int | None:
    import frida
    for p in frida.get_local_device().enumerate_processes():
        if p.name.lower() == "game.exe":
            return p.pid
    return None


def cmd_label(cmd) -> str:
    if not isinstance(cmd, int):
        return str(cmd)
    name = CMD_NAMES.get(cmd)
    return f"0x{cmd:04x}({name})" if name else f"0x{cmd:04x}"


def toolbar_label(btn_id: int) -> str:
    return TOOLBAR_NAMES.get(btn_id, f"unknown(0x{btn_id:x})")


def add_bounded(counter: Counter, key, n: int = 1, limit: int = 128) -> None:
    if key not in counter and len(counter) >= limit:
        key = "<other>"
    counter[key] += n


def decode_gbk_hex(hex_str: str | None) -> str | None:
    if not hex_str:
        return None
    try:
        raw = bytes.fromhex(str(hex_str)[:192])
        txt = raw.split(b"\x00", 1)[0].decode("gbk", errors="replace")
        return txt.replace("\r\n", "\n").strip() or None
    except Exception:
        return None


def summarize_tb_snapshot(snap: dict | None) -> dict:
    if not isinstance(snap, dict):
        return {}
    btns = []
    for b in (snap.get("btns") or [])[:24]:
        if not isinstance(b, dict):
            continue
        btns.append({
            "id": b.get("id"),
            "scale": b.get("scale"),
            "xywh": b.get("xywh"),
            "sub_visible": b.get("sub_visible"),
            "sub_ids": b.get("sub_ids"),
            "tip": decode_gbk_hex(b.get("tip_hex")),
        })
    return {
        "wnd": snap.get("wnd"),
        "orient": snap.get("orient"),
        "hover_idx": snap.get("hover_idx"),
        "timer_on": snap.get("timer_on"),
        "btns": btns,
    }


def preview_gbk(raw: bytes, limit: int = 32) -> str:
    chunk = raw[:limit]
    asc = "".join(chr(b) if 32 <= b < 127 else "." for b in chunk)
    try:
        gbk = raw.split(b"\x00", 1)[0].decode("gbk", errors="ignore")
        gbk = "".join(ch if ch.isprintable() else "." for ch in gbk)[:24]
    except Exception:
        gbk = ""
    return f"{asc} | {gbk}" if gbk else asc


def main() -> int:
    ap = argparse.ArgumentParser(description="Game.exe 动作关联采集（移动 / 打开面板）")
    ap.add_argument("--pid", type=int, default=None, help="Game.exe PID（默认自动查找）")
    ap.add_argument("--exe", default=DEFAULT_EXE, help="Game.exe 磁盘路径（签名校准用）")
    ap.add_argument("--panel-name", default="邮件或排行榜面板",
                    help="阶段 5 提示用户打开的面板名称")
    ap.add_argument("--scale", type=float, default=1.0,
                    help="阶段时长倍率（默认 1.0 = 90 秒；自测可用 0.06）")
    ap.add_argument("--check-only", action="store_true",
                    help="仅做权限预检与签名校准，不 attach")
    ap.add_argument("--probe-seconds", type=float, default=0.0,
                    help="短暂 attach N 秒后自动卸载分离（冒烟验证用）")
    ap.add_argument("--state-diff", action="store_true",
                    help="启用 30 秒短阶段 + 自机/邮件对象只读差分监视（4Hz 读取、仅变化上报）")
    ap.add_argument("--ui-probe", action="store_true",
                    help="启用 UI 点击采集 + 底部工具栏/SCP CODE/小地图与邮件回调钩子")
    ap.add_argument("--ui-probe-set", choices=tuple(UI_PROBE_SETS), default="core",
                    help="--ui-probe 采集集：core=首轮8阶段(39s，默认)；shortcuts=快捷排与小地图下12阶段(47s)；bottom=底部排与装备状态复核10阶段(39s)")
    ap.add_argument("--toolbar-probe", action="store_true",
                    help="独立轻量工具栏悬浮观测：10s倒计时+35s九阶段，钩WBarWnd/WBarBtn仅变化上报")
    ap.add_argument("--detail", action="store_true",
                    help="补录阶段模式（自动启用 --toolbar-probe）：星宫4子项逐个+好友+魔星+任务，与录屏 --detail 对齐")
    ap.add_argument("--toolbar-with-net", action="store_true",
                    help="--toolbar-probe 时同时保留 c2s/s2c/Lua/WFile 钩子（默认独立模式不挂网络/Lua钩子）")
    ap.add_argument("--countdown", type=float, default=10.0,
                    help="--toolbar-probe 准备倒计时秒数（默认 10，与 record_toolbar_hover.py 对齐）")
    ap.add_argument("--duration", type=float, default=35.0,
                    help="--toolbar-probe 悬浮采集秒数（默认 35，与 record_toolbar_hover.py 对齐）")
    ap.add_argument("--out", default="", help="JSONL 输出路径（默认 .rea/action-correlate-*.jsonl）")
    ap.add_argument("--max-events", type=int, default=2500, help="JSONL 最大记录数硬上限")
    ap.add_argument("--max-bytes", type=int, default=4 * 1024 * 1024, help="JSONL 最大字节数硬上限（默认 4 MiB）")
    ap.add_argument("--max-total-seconds", type=float, default=120.0, help="采集总时长硬上限（默认 120s）")
    args = ap.parse_args()
    if args.detail:
        args.toolbar_probe = True

    import frida

    pid = args.pid if args.pid is not None else find_game_pid()
    if pid is None:
        print("未找到运行中的 Game.exe", flush=True)
        return 1

    pre = preflight(pid)
    print(f"目标进程 PID={pid} path={pre.get('path')!r}", flush=True)
    print(f"完整性级别: self={pre.get('self_il')} target={pre.get('target_il')}", flush=True)
    for w in pre.get("windows", []):
        print(f"  窗口 hwnd={w['hwnd']} rect={w['rect']} title={w['title']}", flush=True)

    print("磁盘签名校准:", flush=True)
    exe_bytes = Path(args.exe).read_bytes()
    cal = calibrate(args.exe)
    for name, c in cal.items():
        tag = "唯一命中" if c["calibrated"] else f"命中 {c['hits']} 处→回退"
        print(f"  {name:14s} VA={c['va']:#010x} ({tag})", flush=True)
    key_cal, s2c_key_bytes = calibrate_s2c_key(exe_bytes)
    if key_cal["verified"]:
        ktag = "唯一命中" if key_cal["calibrated"] else "回退地址字节复核通过"
        print(f"  s2c_key_table VA={key_cal['va']:#010x} 文件偏移={key_cal['rva']:#x} ({ktag})", flush=True)
    else:
        print(f"  [警告] s2c_key_table 签名校验失败（命中 {key_cal['hits']} 处），已禁用头解密", flush=True)
    ui_cal = calibrate(args.exe, UI_SIGNATURES) if args.ui_probe else {}
    if args.ui_probe:
        for name, c in ui_cal.items():
            tag = "唯一命中" if c["calibrated"] else f"命中 {c['hits']} 处→回退待运行时复核"
            print(f"  ui:{name:22s} VA={c['va']:#010x} ({tag})", flush=True)
    tb_cal = calibrate(args.exe, TOOLBAR_SIGNATURES) if args.toolbar_probe else {}
    if args.toolbar_probe:
        for name, c in tb_cal.items():
            tag = "唯一命中" if c["calibrated"] else f"命中 {c['hits']} 处→回退待运行时复核"
            print(f"  tb:{name:20s} VA={c['va']:#010x} ({tag})", flush=True)

    if args.check_only:
        if not pre.get("vm_read_allowed"):
            print(f"预检结果: 当前无法打开 VM_READ (err={pre.get('vm_read_err')})。"
                  "若 target 为 High IL (S-1-16-12288) 而 self 为 Medium IL (S-1-16-8192)，"
                  "请用管理员终端运行本脚本，或将游戏改为非管理员启动。", flush=True)
            return 2
        print("预检结果: 权限与签名检查通过", flush=True)
        return 0

    phases = [
        ("prepare", "准备倒计时", 10.0, "请切换到游戏窗口，角色站定，关闭其他面板，双手离开键鼠"),
        ("baseline_idle", "静止基线", 20.0, "请保持角色完全静止，不要点击鼠标或按键盘"),
        ("move", "移动人物", 20.0, "请在附近可行走地面连续点击移动（或按住鼠标走动），最后 2 秒停下"),
        ("post_move_idle", "移动后静止", 10.0, "请再次保持角色完全静止，不要操作"),
        ("open_panel", "打开指定面板", 20.0, f"请打开【{args.panel_name}】，保持打开状态不要其他操作"),
        ("close_panel", "关闭面板并静止", 10.0, "请关闭刚才的面板，然后保持完全静止直到结束"),
    ]
    if args.probe_seconds > 0:
        phases = [("probe", "attach 冒烟验证", args.probe_seconds,
                   "仅验证挂钩安装/卸载/分离，无需操作游戏")]
    elif args.state_diff:
        phases = [
            ("prepare", "准备", 3.0, "请切回游戏窗口，角色站定，关闭邮件面板，双手离开键鼠"),
            ("baseline_idle", "静止基线", 4.0, "请保持角色完全静止，不要操作"),
            ("move", "移动人物", 7.0, "请点击附近可行走地面让角色走动，最后 1 秒停下"),
            ("post_move_idle", "移动后静止", 4.0, "请保持角色完全静止，不要操作"),
            ("open_panel", "打开邮件面板", 6.0, "请打开【邮件面板】，保持打开状态不要其他操作"),
            ("close_panel", "关闭邮件面板", 6.0, "请关闭邮件面板，保持完全静止直到结束"),
        ]
    elif args.ui_probe:
        phases = list(UI_PROBE_SETS[args.ui_probe_set])
    elif args.toolbar_probe:
        dur_scale = args.duration / 35.0
        if args.detail:
            hover_phases = [(k, t, d * dur_scale, tip) for k, t, d, tip in DETAIL_PHASE_SPECS]
        else:
            hover_phases = [
                ("idle", "静止基线", 3.0 * dur_scale, "鼠标停在 (400,300) 空白处，远离所有按钮"),
                ("starpalace", "星宫图鉴", 4.0 * dur_scale, "悬浮 (515,583) 约 3 秒，最后 1 秒移向下一项"),
                ("pop1", "弹出子菜单", 4.0 * dur_scale, "悬浮 (545,583) 约 3 秒（交易/给予），最后 1 秒移向下一项"),
                ("magic", "魔星", 4.0 * dur_scale, "悬浮 (575,583) 约 3 秒（星命卷），最后 1 秒移向下一项"),
                ("task", "任务", 4.0 * dur_scale, "途经组队后悬浮任务 (635,583) 约 3 秒（今日任务+ALT-Q）"),
                ("clan", "家族", 4.0 * dur_scale, "悬浮 (665,583) 约 3 秒（帮派/阵营），最后 1 秒移向下一项"),
                ("friend", "好友", 4.0 * dur_scale, "悬浮 (695,583) 约 3 秒（家园），最后 1 秒移向下一项"),
                ("shop", "元宝商店", 4.0 * dur_scale, "悬浮 (725,583) 约 3 秒（畅玩特权）"),
                ("leave", "离开收尾", 4.0 * dur_scale, "移回 (400,300) 空白处，观察缩回与子菜单/tooltip 消失"),
            ]
        phases = [
            ("prepare", "准备倒计时", args.countdown,
             "请切回游戏窗口保持前台，鼠标移到 (400,300) 空白处；倒计时结束后开始 35 秒悬浮（只悬浮不点击）"),
            *hover_phases,
        ]

    toolbar_only = bool(args.toolbar_probe and not args.toolbar_with_net)
    base_hook_count = 0 if toolbar_only else (len(SIGNATURES) + 1)
    expected_hook_count = (base_hook_count
                           + (len(UI_SIGNATURES) if args.ui_probe else 0)
                           + (len(TOOLBAR_SIGNATURES) if args.toolbar_probe else 0))

    ts = time.strftime("%Y%m%d-%H%M%S")
    out = Path(args.out or ROOT / ".rea" / f"action-correlate-{pid}-{ts}.jsonl")
    out.parent.mkdir(parents=True, exist_ok=True)

    lock = threading.Lock()
    t0 = time.perf_counter()
    hard_stop_at = t0 + max(1.0, args.max_total_seconds)
    stop_event = threading.Event()
    stop_clicks = threading.Event()
    flush_done = threading.Event()
    ready_event = threading.Event()
    state = {"phase": "init", "phase_started_t": 0.0, "stopped": False,
             "stop_reason": "completed", "script_loaded": False}
    budget = {"events": 0, "bytes": 0, "exceeded": False}
    hook_status: dict[str, str] = {}
    startup_info: dict = {}
    counters_guard = {"script_errors": 0, "handler_errors": 0, "tb_events_written": 0}
    phase_order = [p[0] for p in phases]
    stats: dict[str, dict] = {
        key: {
            "title": title,
            "c2s": Counter(),
            "c2s_wire": Counter(),
            "s2c": Counter(),
            "lua_chunks": Counter(),
            "reg_calls": Counter(),
            "file_opens": Counter(),
            "clicks": 0,
            "click_samples": [],
            "s2c_samples": 0,
            "c2s_samples": 0,
            "state_events": 0,
            "state_errors": 0,
            "hero_track": [],
            "mail_root_offsets": Counter(),
            "mail_last": None,
            "ui_events": [],
            "ui_toolbar": Counter(),
            "ui_codes": Counter(),
            "ui_handlers": Counter(),
            "tb_events": [],
            "tb_enters": Counter(),
            "tb_leaves": Counter(),
            "tb_max_scale": {},
            "tb_submenus": set(),
            "tb_tooltips": {},
            "tb_ticks": 0,
            "tb_errors": 0,
        }
        for key, title, _, _ in phases
    }
    global_counts: dict = {}
    global_dropped: dict = {}

    fh = out.open("w", encoding="utf-8", buffering=65536)

    def write_rec(rec: dict, force: bool = False) -> bool:
        line = json.dumps(rec, ensure_ascii=False, separators=(",", ":")) + "\n"
        size = len(line.encode("utf-8"))
        with lock:
            if not force and (budget["events"] >= args.max_events
                              or budget["bytes"] + size > args.max_bytes):
                if not budget["exceeded"]:
                    budget["exceeded"] = True
                    state["stop_reason"] = "budget_exceeded"
                    marker = json.dumps({
                        "kind": "budget_stop", "t": round(time.perf_counter() - t0, 3),
                        "events": budget["events"], "bytes": budget["bytes"],
                    }, separators=(",", ":")) + "\n"
                    fh.write(marker)
                    stop_event.set()
                return False
            fh.write(line)
            budget["events"] += 1
            budget["bytes"] += size
            return True

    def on_message(message, data) -> None:
        try:
            if message.get("type") != "send":
                counters_guard["script_errors"] += 1
                write_rec({"kind": "script_error", "t": round(time.perf_counter() - t0, 3),
                           "phase": state["phase"],
                           "description": str(message.get("description", message))[:300]})
                if counters_guard["script_errors"] <= 2:
                    print(f"[脚本错误] {str(message.get('description', message))[:200]}", flush=True)
                return

            pl = message["payload"]
            kind = pl.get("kind", "unknown")
            t = round(time.perf_counter() - t0, 3)
            # 以 Python 本地 phase_begin/state 归桶；仅阶段切换后 0.5s 内到达的 JS 旧阶段
            # 边界 flushStats 归入刚结束的阶段，避免 JS phase 卡住时污染后续阶段
            ph = state["phase"]
            js_ph = pl.get("phase")
            if (kind == "stats" and js_ph in stats and js_ph != ph
                    and (t - state["phase_started_t"]) < 0.5):
                ph = js_ph
            st = stats.get(ph)

            if kind == "stats":
                global_counts.clear()
                global_counts.update(pl.get("counts", {}))
                global_dropped.clear()
                global_dropped.update(pl.get("dropped", {}))
                if st is not None:
                    for k, n in pl.get("c2s", {}).items():
                        add_bounded(st["c2s"], int(k) if str(k).isdigit() else str(k), int(n), 256)
                    for k, n in pl.get("c2s_wire", {}).items():
                        add_bounded(st["c2s_wire"], int(k) if str(k).isdigit() else str(k), int(n), 256)
                    for k, n in pl.get("s2c", {}).items():
                        add_bounded(st["s2c"], int(k) if str(k).isdigit() else str(k), int(n), 256)
                write_rec({"kind": "stats", "t": t, "phase": ph, "js_phase": js_ph,
                           "counts": pl.get("counts"), "dropped": pl.get("dropped"),
                           "c2s": pl.get("c2s"), "c2s_wire": pl.get("c2s_wire"),
                           "s2c": pl.get("s2c")})
                flush_done.set()
                return

            if kind == "net_s2c":
                raw = bytes(data)[:76] if data else b""
                cmd = pl.get("cmd")
                body = raw[4:]
                mismatch = False
                if pl.get("flag") and len(raw) >= 4:
                    try:
                        dec = decrypt_frame(raw, key=s2c_key_bytes) if s2c_key_bytes is not None else decrypt_frame(raw)
                        cmd = struct.unpack_from("<H", dec, 2)[0]
                        body = dec[4:]
                        mismatch = (cmd != pl.get("cmd"))
                    except Exception as e:
                        write_rec({"kind": "decrypt_error", "t": t, "phase": ph,
                                   "error": str(e)[:120]})
                if st is not None:
                    st["s2c_samples"] += 1
                write_rec({"kind": "s2c_sample", "t": t, "phase": ph, "js_phase": js_ph, "cmd": cmd,
                           "cmd_name": CMD_NAMES.get(cmd), "len": pl.get("len"),
                           "peek_mismatch": mismatch,
                           "plain_hex": body[:72].hex(), "preview": preview_gbk(body)})
                return

            if kind == "net_c2s":
                raw = bytes(data)[:50] if data else b""
                body = raw[4:]
                cmd = pl.get("cmd")
                if st is not None:
                    st["c2s_samples"] += 1
                write_rec({"kind": "c2s_sample", "dir": pl.get("dir"), "t": t, "phase": ph,
                           "cmd": cmd, "cmd_name": CMD_NAMES.get(cmd), "len": pl.get("len"),
                           "plain_hex": body.hex(), "preview": preview_gbk(body)})
                return

            if kind in ("lua_chunk", "reg_msg_call", "file_open"):
                if st is not None:
                    if kind == "lua_chunk":
                        add_bounded(st["lua_chunks"], pl.get("name") or "<anon>", 1, 64)
                    elif kind == "reg_msg_call":
                        add_bounded(st["reg_calls"], pl.get("name") or "<anon>", 1, 64)
                    else:
                        add_bounded(st["file_opens"], pl.get("path") or "<null>", 1, 64)
                rec = {"kind": kind, "t": t, "phase": ph,
                       "name": pl.get("name"), "path": pl.get("path"),
                       "size": pl.get("size"), "caller": pl.get("caller")}
                write_rec(rec)
                return

            if kind == "state_diff":
                what = pl.get("what")
                if st is not None:
                    st["state_events"] += 1
                    if what == "hero":
                        h = pl.get("hero", {})
                        if len(st["hero_track"]) < 24:
                            px, py = h.get("pixel_x", 0), h.get("pixel_y", 0)
                            st["hero_track"].append([
                                t, h.get("object_id"), h.get("shape"),
                                px, py, (px - 8) >> 4, (py - 8) >> 4,
                                h.get("target_x"), h.get("target_y"), h.get("direction"),
                            ])
                    elif what == "mail":
                        st["mail_last"] = pl.get("mail")
                    elif what == "mail_root_hdr":
                        for ch in pl.get("changes", []):
                            if isinstance(ch, list) and ch and isinstance(ch[0], int):
                                st["mail_root_offsets"][ch[0]] += 1
                name_gbk = None
                if what == "hero":
                    try:
                        nh = pl.get("hero", {}).get("name_hex", "")
                        raw_name = bytes.fromhex(nh).split(b"\x00", 1)[0]
                        name_gbk = raw_name.decode("gbk", errors="replace")
                    except Exception:
                        name_gbk = None
                write_rec({"kind": "state_diff", "t": t, "phase": ph, "what": what,
                           "hero": pl.get("hero"), "hero_name": name_gbk,
                           "mail": pl.get("mail"), "changed": pl.get("changed"),
                           "diff": pl.get("diff"), "root_wnd": pl.get("root_wnd"),
                           "hash": pl.get("hash"), "init": pl.get("init"),
                           "changes": pl.get("changes")})
                return

            if kind == "state_error":
                if st is not None:
                    st["state_errors"] += 1
                write_rec({"kind": "state_error", "t": t, "phase": ph,
                           "where": pl.get("where"), "addr": pl.get("addr")})
                return

            if kind in ("ui_toolbar", "ui_code", "ui_handler"):
                if st is not None:
                    if len(st["ui_events"]) < 40:
                        st["ui_events"].append({"t": t, "kind": kind,
                                                **{k: pl.get(k) for k in ("button_id", "code", "fn", "label", "caller")}})
                    if kind == "ui_toolbar":
                        bid = int(pl.get("button_id", -1))
                        add_bounded(st["ui_toolbar"], toolbar_label(bid) if bid >= 0 else "invalid", 1, 32)
                    elif kind == "ui_code":
                        add_bounded(st["ui_codes"], f"{pl.get('code')}->{pl.get('fn')}", 1, 32)
                    else:
                        add_bounded(st["ui_handlers"], str(pl.get("label")), 1, 32)
                write_rec({"kind": kind, "t": t, "phase": ph,
                           "button_id": pl.get("button_id"),
                           "toolbar_name": toolbar_label(pl["button_id"]) if kind == "ui_toolbar" and isinstance(pl.get("button_id"), int) else None,
                           "code": (str(pl.get("code"))[:64] if pl.get("code") is not None else None),
                           "fn": pl.get("fn"), "label": pl.get("label"), "caller": pl.get("caller")})
                return

            if kind.startswith("tb_"):
                counters_guard["tb_events_written"] += 1
                if kind == "tb_error":
                    if st is not None:
                        st["tb_errors"] += 1
                    write_rec({"kind": "tb_error", "t": t, "phase": ph,
                               "where": pl.get("where"), "error": pl.get("error")})
                    return
                snap = pl.get("snapshot")
                bid = pl.get("id")
                scale = pl.get("scale")
                tip_txt = None
                sub_ids = []
                if isinstance(snap, dict) and "btns" in snap:
                    for b in snap.get("btns") or []:
                        if not isinstance(b, dict):
                            continue
                        bid_b = b.get("id")
                        if isinstance(bid_b, int) and isinstance(b.get("scale"), int) and st is not None:
                            st["tb_max_scale"][bid_b] = max(st["tb_max_scale"].get(bid_b, 0), b["scale"])
                        if b.get("sub_visible") and bid_b is not None and st is not None:
                            for sid in (b.get("sub_ids") or []):
                                st["tb_submenus"].add((bid_b, sid))
                        tip_b = decode_gbk_hex(b.get("tip_hex"))
                        if tip_b and bid_b is not None and st is not None:
                            st["tb_tooltips"][bid_b] = tip_b
                    slim = summarize_tb_snapshot(snap)
                else:
                    slim = None
                    if isinstance(snap, dict) and "btns" not in snap and "id" in snap:
                        bid = snap.get("id")
                        scale = snap.get("scale")
                        tip_txt = decode_gbk_hex(snap.get("tip_hex"))
                        sub_ids = snap.get("sub_ids") or []
                if st is not None:
                    if kind == "tb_enter" and bid is not None:
                        add_bounded(st["tb_enters"], toolbar_label(bid) if isinstance(bid, int) else str(bid), 1, 32)
                    elif kind == "tb_leave" and bid is not None:
                        add_bounded(st["tb_leaves"], toolbar_label(bid) if isinstance(bid, int) else str(bid), 1, 32)
                    elif kind == "tb_tick":
                        st["tb_ticks"] += 1
                    if isinstance(bid, int) and isinstance(scale, int):
                        st["tb_max_scale"][bid] = max(st["tb_max_scale"].get(bid, 0), scale)
                    if bid is not None and sub_ids:
                        for sid in sub_ids:
                            st["tb_submenus"].add((bid, sid))
                    if tip_txt and bid is not None:
                        st["tb_tooltips"][bid] = tip_txt
                    if len(st["tb_events"]) < 60:
                        st["tb_events"].append({
                            "t": t, "event": kind, "id": bid, "scale": scale,
                            "tip": tip_txt, "sub_ids": sub_ids,
                        })
                write_rec({
                    "kind": "tb_event", "event": kind, "t": t, "phase": ph, "js_phase": js_ph,
                    "x": pl.get("x"), "y": pl.get("y"), "id": bid, "scale": scale,
                    "tip": tip_txt, "sub_ids": sub_ids, "snapshot": slim or snap,
                    "ret_size": pl.get("ret_size"),
                })
                return

            if kind in ("hook_installed", "hook_skipped", "hook_error", "fatal", "startup",
                        "state_watcher_started"):
                if kind == "hook_installed":
                    hook_status[pl.get("label", "?")] = f"OK@{pl.get('addr')}"
                elif kind in ("hook_skipped", "hook_error"):
                    hook_status[pl.get("label", "?")] = kind
                elif kind == "fatal":
                    state["stop_reason"] = "fatal:" + str(pl.get("error", ""))[:80]
                    stop_event.set()
                else:
                    startup_info.update(pl)
                write_rec({"kind": kind, "t": t, **{k: v for k, v in pl.items() if k != "kind"}})
                if len(hook_status) >= expected_hook_count:
                    ready_event.set()
                return

            write_rec({"kind": kind, "t": t, "phase": ph})
        except Exception:
            counters_guard["handler_errors"] += 1

    session = None
    script = None
    click_thread = None
    exit_code = 0

    try:
        session = frida.get_local_device().attach(pid)
        write_rec({"kind": "preflight", "t": 0.0, "data": pre, "calibration": cal,
                   "s2c_key": key_cal, "ui_calibration": ui_cal, "tb_calibration": tb_cal,
                   "toolbar_only": toolbar_only, "detail_mode": args.detail,
                   "timeline_keys": [p[0] for p in phases if p[0] != "prepare"],
                   "timeline_durations_s": [round(p[2], 4) for p in phases if p[0] != "prepare"],
                   "countdown_s": args.countdown if args.toolbar_probe else None,
                   "tb_event_cap": 600}, force=True)
        addrs = {k: c["va"] for k, c in cal.items()}
        key_rva_js = hex(key_cal["rva"]) if key_cal["rva"] is not None else "0"
        ui_addrs = {k: c["va"] for k, c in ui_cal.items()}
        ui_sigs = {k: c["expected_hex"] for k, c in ui_cal.items()}
        tb_addrs = {k: c["va"] for k, c in tb_cal.items()}
        tb_sigs = {k: c["expected_hex"] for k, c in tb_cal.items()}
        js = (JS_TEMPLATE.replace("$ADDRS", json.dumps(addrs))
              .replace("$S2C_KEY_RVA", key_rva_js)
              .replace("$S2C_KEY_HEAD", json.dumps(key_cal["head_hex"]))
              .replace("$STATE_DIFF", "true" if args.state_diff else "false")
              .replace("$UI_PROBE", "true" if args.ui_probe else "false")
              .replace("$UI_ADDRS", json.dumps(ui_addrs))
              .replace("$UI_SIGS", json.dumps(ui_sigs))
              .replace("$TOOLBAR_PROBE", "true" if args.toolbar_probe else "false")
              .replace("$TOOLBAR_ONLY", "true" if toolbar_only else "false")
              .replace("$TB_ADDRS", json.dumps(tb_addrs))
              .replace("$TB_SIGS", json.dumps(tb_sigs))
              .replace("$TB_BTN_VT", hex(WBAR_BTN_VTABLE_VA)))
        for k in sorted(SIGNATURES, key=len, reverse=True):
            js = js.replace(f"$SIG_{k}", json.dumps(cal[k]["expected_hex"]))
        if ("$SIG_" in js or "$ADDRS" in js or "$S2C_KEY_" in js or "$STATE_DIFF" in js
                or "$UI_" in js or "$TB_" in js or "$TOOLBAR_" in js):
            raise RuntimeError("unreplaced JS placeholder")
        script = session.create_script(js)
        script.on("message", on_message)
        script.load()
        state["script_loaded"] = True
        ready_event.wait(timeout=1.0)
        ok_hooks = sum(1 for v in hook_status.values() if v.startswith("OK@"))
        total_hooks = expected_hook_count
        print(f"已附加 PID={pid}：{ok_hooks}/{total_hooks} 个钩子就绪，"
              f"s2c头解密={'开启' if startup_info.get('s2cHeaderPeek') else '回退'}；"
              f"日志: {out}", flush=True)
        for label, st_text in hook_status.items():
            if not st_text.startswith("OK@"):
                print(f"  [警告] {label}: {st_text}", flush=True)

        win = pre["windows"][0] if pre.get("windows") else None
        hwnd = win["hwnd"] if win else None

        def poll_clicks() -> None:
            prev = {0x01: False, 0x02: False}
            names = {0x01: "left", 0x02: "right"}
            while not stop_clicks.is_set():
                try:
                    for vk, btn in names.items():
                        down = bool(user32.GetAsyncKeyState(vk) & 0x8000)
                        if down and not prev[vk]:
                            pt = wt.POINT()
                            user32.GetCursorPos(ctypes.byref(pt))
                            cx, cy = pt.x, pt.y
                            inside = False
                            if hwnd:
                                rc = wt.RECT()
                                user32.GetWindowRect(hwnd, ctypes.byref(rc))
                                inside = rc.left <= pt.x < rc.right and rc.top <= pt.y < rc.bottom
                                cp = wt.POINT(pt.x, pt.y)
                                user32.ScreenToClient(hwnd, ctypes.byref(cp))
                                cx, cy = cp.x, cp.y
                            ph = state["phase"]
                            ev = {
                                "kind": "click", "t": round(time.perf_counter() - t0, 3),
                                "phase": ph, "button": btn,
                                "x": cx, "y": cy, "inside": inside,
                            }
                            st = stats.get(ph)
                            if st is not None:
                                st["clicks"] += 1
                                if len(st["click_samples"]) < 32:
                                    st["click_samples"].append(
                                        [ev["t"], btn, cx, cy, inside])
                            write_rec(ev)
                        prev[vk] = down
                except Exception:
                    counters_guard["handler_errors"] += 1
                stop_clicks.wait(0.025)

        click_thread = threading.Thread(target=poll_clicks, daemon=True)
        click_thread.start()

        total_dur = sum(d * args.scale for _, _, d, _ in phases)
        print(f"\n开始分阶段采集，总时长约 {total_dur:.1f}s"
              f"（硬上限 {args.max_total_seconds:.0f}s / {args.max_events} 事件 / "
              f"{args.max_bytes // 1024} KiB；Ctrl+C 立即停止并清理）", flush=True)
        for idx, (key, title, dur, tip) in enumerate(phases, 1):
            if stop_event.is_set() or time.perf_counter() >= hard_stop_at:
                break
            # 先通知 JS 切换阶段（触发旧阶段 flushStats），再更新本地 state["phase"]
            if state["script_loaded"]:
                script.post({"type": "phase", "phase": key})
            state["phase"] = key
            state["phase_started_t"] = time.perf_counter() - t0
            d = dur * args.scale
            end = min(time.perf_counter() + d, hard_stop_at)
            print("\n" + "=" * 72, flush=True)
            print(f"【阶段 {idx}/{len(phases)}】{title}（{d:.1f}s）", flush=True)
            print(f"  → {tip}", flush=True)
            print("=" * 72, flush=True)
            write_rec({"kind": "phase_begin", "t": round(time.perf_counter() - t0, 3),
                       "phase": key, "title": title, "duration": d, "tip": tip}, force=True)
            fh.flush()
            last_mark = None
            while not stop_event.is_set():
                now = time.perf_counter()
                if now >= hard_stop_at:
                    state["stop_reason"] = "max_total_seconds"
                    stop_event.set()
                    break
                rem = end - now
                if rem <= 0:
                    break
                marks = [] if (args.state_diff or args.ui_probe) else ([5, 3, 2, 1] if d > 8 else ([3, 2, 1] if d >= 3 else []))
                for m in marks:
                    if rem <= m and (last_mark is None or m < last_mark):
                        print(f"  [{title}] 剩余 {m}s …", flush=True)
                        last_mark = m
                        break
                stop_event.wait(min(0.2, max(0.01, rem)))
            write_rec({"kind": "phase_end", "t": round(time.perf_counter() - t0, 3),
                       "phase": key}, force=True)
            fh.flush()

    except frida.PermissionDeniedError as e:
        exit_code = 2
        state["stop_reason"] = "attach_denied"
        msg = (f"Frida attach 被拒绝: {e}。"
               f"self_il={pre.get('self_il')} target_il={pre.get('target_il')}。"
               "若目标为 High IL (S-1-16-12288)，请在管理员终端中运行同一命令，"
               "或由用户将游戏改为非管理员模式重启；本脚本不会提权或绕过保护。")
        print(msg, flush=True)
        write_rec({"kind": "attach_denied", "t": round(time.perf_counter() - t0, 3),
                   "error": msg}, force=True)
    except KeyboardInterrupt:
        state["stop_reason"] = "user_ctrl_c"
        print("\n收到 Ctrl+C，立即卸载并分离…", flush=True)
    except Exception as e:
        exit_code = 1
        state["stop_reason"] = f"exception:{type(e).__name__}"
        print(f"运行异常: {type(e).__name__}: {e}", flush=True)
        write_rec({"kind": "exception", "error": f"{type(e).__name__}: {e}"}, force=True)
    finally:
        state["stopped"] = True
        stop_event.set()
        stop_clicks.set()
        if click_thread is not None:
            click_thread.join(timeout=0.5)
        if script is not None and state["script_loaded"]:
            try:
                flush_done.clear()
                script.post({"type": "flush"})
                flush_done.wait(timeout=0.3)
            except Exception:
                pass
            try:
                script.unload()
            except Exception as e:
                print(f"script unload: {e}", flush=True)
        if session is not None:
            try:
                session.detach()
                print("Frida script unloaded, session detached.", flush=True)
            except Exception as e:
                print(f"session detach: {e}", flush=True)

        summary = {
            "kind": "summary",
            "t": round(time.perf_counter() - t0, 3),
            "stop_reason": state["stop_reason"],
            "jsonl_events": budget["events"],
            "jsonl_bytes": budget["bytes"],
            "handler_errors": counters_guard["handler_errors"],
            "script_errors": counters_guard["script_errors"],
            "counts": dict(global_counts),
            "dropped": dict(global_dropped),
            "detail_mode": args.detail,
            "timeline_keys": [p[0] for p in phases if p[0] != "prepare"],
            "timeline_durations_s": [round(p[2], 4) for p in phases if p[0] != "prepare"],
            "tb_event_cap": 600,
            "tb_events_sent": counters_guard["tb_events_written"] if args.toolbar_probe else None,
            "hooks": dict(hook_status),
            "phases": {
                k: {
                    "title": v["title"],
                    "c2s": {cmd_label(c): n for c, n in v["c2s"].most_common(12)},
                    "c2s_wire": {cmd_label(c): n for c, n in v["c2s_wire"].most_common(10)},
                    "s2c": {cmd_label(c): n for c, n in v["s2c"].most_common(12)},
                    "lua_chunks": dict(v["lua_chunks"].most_common(10)),
                    "reg_calls": dict(v["reg_calls"].most_common(10)),
                    "file_opens": dict(v["file_opens"].most_common(10)),
                    "clicks": v["clicks"],
                    "click_samples": v["click_samples"],
                    "s2c_samples": v["s2c_samples"],
                    "c2s_samples": v["c2s_samples"],
                    "state_events": v["state_events"],
                    "state_errors": v["state_errors"],
                    "hero_track": v["hero_track"],
                    "mail_root_offsets": {
                        f"+0x{off:02x}": n for off, n in v["mail_root_offsets"].most_common(16)
                    },
                    "mail_last": v["mail_last"],
                    "ui_events": v["ui_events"],
                    "ui_toolbar": dict(v["ui_toolbar"].most_common(16)),
                    "ui_codes": dict(v["ui_codes"].most_common(16)),
                    "ui_handlers": dict(v["ui_handlers"].most_common(16)),
                    "tb_events": v["tb_events"],
                    "tb_enters": dict(v["tb_enters"].most_common(16)),
                    "tb_leaves": dict(v["tb_leaves"].most_common(16)),
                    "tb_max_scale": {
                        toolbar_label(k): val for k, val in sorted(v["tb_max_scale"].items())
                    },
                    "tb_submenus": [
                        {"parent": toolbar_label(p), "child": toolbar_label(c)}
                        for p, c in sorted(v["tb_submenus"])
                    ],
                    "tb_tooltips": {
                        toolbar_label(k): val for k, val in sorted(v["tb_tooltips"].items())
                    },
                    "tb_ticks": v["tb_ticks"],
                    "tb_errors": v["tb_errors"],
                }
                for k, v in stats.items()
            },
        }
        write_rec(summary, force=True)
        fh.flush()
        fh.close()

        print("\n" + "=" * 72, flush=True)
        print(f"分阶段动作关联汇总（停止原因: {state['stop_reason']}，"
              f"JSONL {budget['events']} 条 / {budget['bytes'] / 1024:.1f} KiB）", flush=True)
        print("=" * 72, flush=True)
        for key in phase_order:
            s = summary["phases"][key]
            if args.toolbar_probe:
                print(f"\n[{key}] {s['title']} | tb事件={len(s['tb_events'])} "
                      f"enter={sum(s['tb_enters'].values())} leave={sum(s['tb_leaves'].values())} "
                      f"tick={s['tb_ticks']} err={s['tb_errors']}", flush=True)
                if s["tb_enters"]:
                    print("  enter: " + ", ".join(f"{k}×{n}" for k, n in s["tb_enters"].items()), flush=True)
                if s["tb_leaves"]:
                    print("  leave: " + ", ".join(f"{k}×{n}" for k, n in s["tb_leaves"].items()), flush=True)
                if s["tb_max_scale"]:
                    print("  max_scale: " + ", ".join(f"{k}={v}" for k, v in s["tb_max_scale"].items()), flush=True)
                if s["tb_submenus"]:
                    print("  submenu_visible: " + ", ".join(
                        f"{x['parent']}→{x['child']}" for x in s["tb_submenus"][:8]), flush=True)
                if s["tb_tooltips"]:
                    print("  tooltips: " + " | ".join(
                        f"{k}:{v!r}" for k, v in list(s["tb_tooltips"].items())[:6]), flush=True)
                continue
            print(f"\n[{key}] {s['title']} | 点击={s['clicks']} | "
                  f"样本 c2s={s['c2s_samples']} s2c={s['s2c_samples']}", flush=True)
            if s["c2s"]:
                print("  c2s: " + ", ".join(f"{k}×{n}" for k, n in s["c2s"].items()), flush=True)
            if s["s2c"]:
                print("  s2c: " + ", ".join(f"{k}×{n}" for k, n in list(s["s2c"].items())[:10]), flush=True)
            if s["lua_chunks"]:
                print("  lua_chunk: " + ", ".join(f"{k}×{n}" for k, n in s["lua_chunks"].items()), flush=True)
            if s["reg_calls"]:
                print("  RegMsgCall: " + ", ".join(f"{k}×{n}" for k, n in s["reg_calls"].items()), flush=True)
            if s["file_opens"]:
                print("  WFile::Open(新路径): " + ", ".join(f"{k}×{n}" for k, n in list(s["file_opens"].items())[:8]), flush=True)
            if args.state_diff:
                print(f"  state_diff={s['state_events']} state_err={s['state_errors']}", flush=True)
                if s["hero_track"]:
                    tr = s["hero_track"]
                    xs = [r[3] for r in tr]; ys = [r[4] for r in tr]
                    first, last = tr[0], tr[-1]
                    print(f"    hero oid={first[1]:#x} shape={first[2]} "
                          f"pixel_x=[{min(xs)}..{max(xs)}] pixel_y=[{min(ys)}..{max(ys)}] "
                          f"cell=({first[5]},{first[6]})->({last[5]},{last[6]}) dir={last[9]}", flush=True)
                if s["mail_last"]:
                    m = s["mail_last"]
                    print(f"    mail total={m['total']} new={m['new_mail']} "
                          f"root={m['root_wnd_val']:#x} list={m['list_ctrl']:#x} page={m['page_ctrl']:#x}", flush=True)
                if s["mail_root_offsets"]:
                    print("    mail_root_hdr_changed: " + ", ".join(
                        f"{k}×{n}" for k, n in s["mail_root_offsets"].items()), flush=True)
            if args.ui_probe:
                if s["ui_toolbar"]:
                    print("  toolbar: " + ", ".join(f"{k}×{n}" for k, n in s["ui_toolbar"].items()), flush=True)
                if s["ui_codes"]:
                    print("  scp_code: " + ", ".join(f"{k}×{n}" for k, n in s["ui_codes"].items()), flush=True)
                if s["ui_handlers"]:
                    print("  handlers: " + ", ".join(f"{k}×{n}" for k, n in s["ui_handlers"].items()), flush=True)
        if args.toolbar_probe:
            print(f"\n[工具栏观测预算] tb事件落盘={counters_guard['tb_events_written']} / 上限 600 | "
                  f"prepare阶段过滤={global_counts.get('tb_prepare_filtered', 0)} 次（不占正式预算）",
                  flush=True)
        if global_dropped:
            print(f"\n[JS 采样/去重计数] {dict(global_dropped)}", flush=True)
        if counters_guard["handler_errors"] or counters_guard["script_errors"]:
            print(f"[异常计数] handler={counters_guard['handler_errors']} "
                  f"script={counters_guard['script_errors']}", flush=True)
        print(f"\n完整 JSONL: {out}", flush=True)

    return exit_code


if __name__ == "__main__":
    raise SystemExit(main())
