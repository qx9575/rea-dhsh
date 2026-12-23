#!/usr/bin/env python3
"""Single-process offline physical-input final acceptance for fix1..fix8.

Launches exactly one offline dhsh_client (never --online), drives real OS mouse
input, checks item 1 (task CANDRAG subtree drag), item 2 (new/reopen popups on
top, shop covers task and toolbar incl. input), default states of requested
windows, internal close per window and toolbar reopen without drift, and team
ungrouped/local-create/two-tab flow. Saves full montage and JSON, exits via WM_CLOSE.
"""

from __future__ import annotations

import argparse
import ctypes
import json
from pathlib import Path
import subprocess
import time
import traceback

import numpy as np
from PIL import Image, ImageDraw, ImageFont

from client_stage4_batch1_popups import (
    PhysicalClient,
    click_toolbar_opener,
    running_dhsh_pids,
    tcp_connections_for_pid,
    wait_event,
)

def parse_kv_lines(lines: list[str], prefix: str) -> list[dict]:
    out = []
    for line in lines:
        if not line.startswith(prefix + " "):
            continue
        ev = {}
        for tok in line.split()[1:]:
            if "=" in tok:
                k, v = tok.split("=", 1)
                ev[k] = v
        out.append(ev)
    return out


PLANNED_GROUPS_TOTAL = 17


def diff_px(a: Image.Image, b: Image.Image) -> int:
    ba = np.asarray(a.convert("RGB"), dtype=np.int16)
    bb = np.asarray(b.convert("RGB"), dtype=np.int16)
    if ba.shape != bb.shape:
        raise ValueError(f"image shape mismatch {ba.shape} vs {bb.shape}")
    return int((np.abs(ba - bb).max(axis=2) > 0).sum())


def best_shift(before_arr: np.ndarray, after_arr: np.ndarray, box, exp_dx: int, exp_dy: int, search: int = 24):
    x0, y0, x1, y1 = box
    patch = before_arr[y0:y1, x0:x1].astype(np.int16)
    best = None
    for dy in range(exp_dy - search, exp_dy + search + 1):
        for dx in range(exp_dx - search, exp_dx + search + 1):
            cand = after_arr[y0 + dy:y1 + dy, x0 + dx:x1 + dx].astype(np.int16)
            if cand.shape != patch.shape:
                continue
            mad = float(np.abs(patch - cand).mean())
            if best is None or mad < best[0]:
                best = (mad, dx, dy)
    if best is None:
        raise RuntimeError("template search produced no candidate")
    return best


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--client", default="client/build/Release/dhsh_client.exe")
    parser.add_argument("--shdata", default=r"F:\tools\dhsh\shdata")
    parser.add_argument("--cache", default="client/build/map-cache")
    parser.add_argument("--output-dir", default=".rea/phase4_final_acceptance")
    args = parser.parse_args()

    ctypes.WinDLL("user32").SetProcessDPIAware()
    out_dir = Path(args.output_dir).resolve()
    shots_dir = out_dir / "shots"
    shots_dir.mkdir(parents=True, exist_ok=True)
    stdout_path = out_dir / "client_stdout.log"
    client_log_path = out_dir / "client_offline.log"
    client_exe = Path(args.client).resolve()

    baseline_pids = running_dhsh_pids()
    stdout_file = open(stdout_path, "wb")
    process = subprocess.Popen(
        [str(client_exe), "--shdata", args.shdata, "--cache", str(Path(args.cache).resolve()),
         "--log", str(client_log_path)],
        stdout=stdout_file, stderr=subprocess.STDOUT)
    client = PhysicalClient(process, stdout_path)

    forced_kill = False
    error = None
    results: list[dict] = []
    tiles: list[tuple[str, str, Image.Image]] = []
    tcp_end: list[str] = []
    client_pid = process.pid

    try:
        client.wait_ready(timeout=150)
        time.sleep(0.5)
        client.capture(shots_dir / "00_initial_scene.png")

        def capture(name: str) -> Image.Image:
            return client.capture(shots_dir / (name + ".png"))

        def neutral() -> None:
            client.move_logical(399, 4, settle=0.15)
            time.sleep(0.2)

        def slice_lines(pos: int) -> list[str]:
            raw = stdout_path.read_bytes()
            return raw[pos:].decode("utf-8", errors="replace").splitlines()

        def has_kv(lines: list[str], prefix: str, **kv) -> bool:
            for line in lines:
                if not line.startswith(prefix + " "):
                    continue
                toks = line.split()[1:]
                if all(f"{k}={v}" in toks for k, v in kv.items()):
                    return True
            return False

        def all_kv(prefix: str) -> list[dict]:
            lines = stdout_path.read_bytes().decode("utf-8", errors="replace").splitlines()
            return parse_kv_lines([l for l in lines if l.startswith(prefix + " ")], prefix)

        def f2_items() -> dict:
            out = {}
            for ev in all_kv("BatchFix2Item"):
                out[ev["label"]] = {
                    "cx": int(ev["cx"]), "cy": int(ev["cy"]), "vis": ev["vis"],
                    "x": int(ev["x"]), "y": int(ev["y"]),
                    "w": int(ev["w"]), "h": int(ev["h"]),
                }
            return out

        def gen_items() -> dict:
            out = {}
            for prefix in ("BatchFix3Item", "BatchFix4Item", "BatchFix5Item", "BatchFix6Item"):
                for ev in all_kv(prefix):
                    out[ev["label"]] = (int(ev["cx"]), int(ev["cy"]), ev["vis"])
            return out

        def team_items() -> dict:
            return {ev["label"]: (int(ev["cx"]), int(ev["cy"])) for ev in all_kv("BatchTeamItem")}

        def legend_items() -> dict:
            return {ev["label"]: (int(ev["cx"]), int(ev["cy"])) for ev in all_kv("BatchLegendItem")}

        def open_batch(src: str, main_btn: str, sub_btn: str | None, saved_close=None):
            pos = len(stdout_path.read_bytes())
            click_toolbar_opener(client, main_btn, sub_btn)
            ev = wait_event(stdout_path, [pos], lambda e: e.get("action") == "open"
                            and e.get("source") == src, timeout=15.0)["event"]
            time.sleep(0.4)
            neutral()
            close_xy = saved_close
            if close_xy is None:
                cx_s, cy_s = ev["close_pt"].split(",")
                close_xy = (int(cx_s), int(cy_s))
            return capture(src.replace("/", "_").replace(".", "_") + f"_open_{pos}"), close_xy, pos, slice_lines(pos)

        def close_batch(src: str, close_xy, label: str) -> Image.Image:
            pos = len(stdout_path.read_bytes())
            client.click_logical(*close_xy)
            ev = wait_event(stdout_path, [pos], lambda e: e.get("action") == "close"
                            and e.get("source") == src, timeout=8.0)["event"]
            if ev.get("reason") != "close_button":
                raise RuntimeError(f"{label}: close reason={ev.get('reason')} not close_button")
            time.sleep(0.3)
            neutral()
            return capture(label + "_closed")

        def ref_diff(img: Image.Image, ref_path: str, box) -> int:
            p = Path(ref_path)
            if not p.exists():
                return -1
            ref = Image.open(p).convert("RGB")
            return diff_px(img.crop(box), ref.crop(box))

        ROOTS = {
            "palace": (10, 10), "legend": (10, 10), "stargod": (80, 48),
            "starmoon": (80, 60), "xingpan": (80, 60), "magicstar": (216, 84),
            "task": (100, 50), "dailytask": (120, 20), "friend": (557, 134),
            "shop": (0, 0), "mail": (268, 136),
        }

        # ---------------- Item 1 + task default 当前 ----------------
        task_src = "ui/task/task_main.scp"
        task_def, task_close, _, _ = open_batch(task_src, "barwnd_toolbar_task", None)
        tx0, ty0 = ROOTS["task"]
        t_items = f2_items()
        if "task_tab_0" not in t_items or t_items["task_tab_0"]["w"] != 48:
            raise RuntimeError(f"task_tab_0 item missing or wrong width: {t_items.get('task_tab_0')}")

        def wait_f2_task_selected(val: str, pos: int) -> None:
            deadline = time.monotonic() + 6
            while time.monotonic() < deadline:
                if has_kv(slice_lines(pos), "BatchFix2State", key="task", selected=val):
                    return
                time.sleep(0.08)
            raise RuntimeError(f"task selected={val} state timeout")

        pos = len(stdout_path.read_bytes())
        client.click_logical(t_items["task_tab_2"]["cx"], t_items["task_tab_2"]["cy"])
        wait_f2_task_selected("2", pos)
        time.sleep(0.2)
        neutral()
        task_tab2 = capture("task_tab2_daily")
        tab_strip = (tx0 + 25, ty0 - 2, tx0 + 405, ty0 + 34)
        d_to_tab2 = diff_px(task_def.crop(tab_strip), task_tab2.crop(tab_strip))

        pos = len(stdout_path.read_bytes())
        client.click_logical(t_items["task_tab_0"]["cx"], t_items["task_tab_0"]["cy"])
        wait_f2_task_selected("0", pos)
        neutral()
        task_back0 = capture("task_back_to_current0")
        back_tab_diff = diff_px(task_def.crop(tab_strip), task_back0.crop(tab_strip))
        if d_to_tab2 < 30 or back_tab_diff > 50:
            raise RuntimeError(f"task default current verification failed: to_tab2={d_to_tab2} back={back_tab_diff}")
        ref_task = ref_diff(task_def, ".rea/phase4_fix2_evidence/live/live_task_default.png",
                            (tx0 + 20, ty0 + 45, tx0 + 420, ty0 + 300))
        results.append({"group": "task_default_current_and_tab_switch", "pass": True,
                        "to_tab2_px": d_to_tab2, "back_to_0_px": back_tab_diff, "ref_px": ref_task})
        tiles.append(("任务默认“当前”", f"tab2往返差={back_tab_diff} 默认高亮还原", task_back0.crop((tx0 - 6, ty0 - 6, tx0 + 446, ty0 + 319))))
        print(f"FINAL task default current OK back={back_tab_diff} ref={ref_task}", flush=True)

        def drag_logical(x0: int, y0: int, dx: int, dy: int, steps: int = 10) -> None:
            client.focus()
            client.move_logical(x0, y0, settle=0.2)
            client.user32.mouse_event(0x0002, 0, 0, 0, 0)
            time.sleep(0.12)
            for i in range(1, steps + 1):
                client.move_logical(round(x0 + dx * i / steps), round(y0 + dy * i / steps), settle=0.05)
            time.sleep(0.12)
            client.user32.mouse_event(0x0004, 0, 0, 0, 0)
            time.sleep(0.25)
            neutral()

        drag_start = (tx0 + 12, ty0 + 16)
        drag_dx, drag_dy = 140, 70
        drag_logical(*drag_start, drag_dx, drag_dy)
        task_dragged = capture("task_dragged_140_70")
        b_arr = np.asarray(task_def.convert("RGB"))
        a_arr = np.asarray(task_dragged.convert("RGB"))
        tabs_box = (tx0 + 27, ty0 + 2, tx0 + 405, ty0 + 32)
        close_box = (tx0 + 405, ty0 + 2, tx0 + 440, ty0 + 32)
        mad_t, m_dx1, m_dy1 = best_shift(b_arr, a_arr, tabs_box, drag_dx, drag_dy)
        mad_c, c_dx1, c_dy1 = best_shift(b_arr, a_arr, close_box, drag_dx, drag_dy)
        if (abs(m_dx1 - drag_dx) > 3 or abs(m_dy1 - drag_dy) > 3
                or (c_dx1, c_dy1) != (m_dx1, m_dy1) or mad_t > 12 or mad_c > 12):
            raise RuntimeError(f"task CANDRAG subtree drag mismatch: tabs=({m_dx1},{m_dy1},mad={mad_t:.2f}) close=({c_dx1},{c_dy1},mad={mad_c:.2f})")

        drag_logical(drag_start[0] + m_dx1, drag_start[1] + m_dy1, -m_dx1, -m_dy1)
        task_drag_back = capture("task_after_drag_back")
        inner_task = (tx0 + 20, ty0 + 45, tx0 + 420, ty0 + 300)
        drag_back_diff = diff_px(task_def.crop(inner_task), task_drag_back.crop(inner_task))
        if drag_back_diff > 50:
            raise RuntimeError(f"task drag back did not restore original position: diff={drag_back_diff}")
        results.append({"group": "task_candrag_subtree_drag_roundtrip", "pass": True,
                        "subtree_shift": [m_dx1, m_dy1], "tabs_patch_mad": round(mad_t, 3),
                        "close_patch_mad": round(mad_c, 3), "drag_back_px": drag_back_diff})
        tiles.append(("任务 CANDRAG 整棵子树拖动", f"位移=({m_dx1},{m_dy1}) 页签+关闭同步", task_dragged.crop((tx0 + drag_dx - 10, ty0 + drag_dy - 10, tx0 + drag_dx + 446, ty0 + drag_dy + 319))))
        print(f"FINAL task CANDRAG OK shift=({m_dx1},{m_dy1}) back_px={drag_back_diff}", flush=True)

        task_closed_img = close_batch(task_src, task_close, "task_close1")
        d_task_closed = diff_px(task_def.crop(inner_task), task_closed_img.crop(inner_task))
        if d_task_closed < 20000:
            raise RuntimeError(f"task internal close did not hide window: diff={d_task_closed}")
        task_re, task_close, _, _ = open_batch(task_src, "barwnd_toolbar_task", None, task_close)
        d_task_reopen = diff_px(task_def.crop(inner_task), task_re.crop(inner_task))
        if d_task_reopen > 50:
            raise RuntimeError(f"task reopen pixel diff too high: {d_task_reopen}")
        results.append({"group": "task_internal_close_reopen_no_drift", "pass": True,
                        "close_px": d_task_closed, "reopen_px": d_task_reopen})
        tiles.append(("任务内部关闭后重开", f"关窗差={d_task_closed} 重开差={d_task_reopen}", task_re.crop((tx0 - 6, ty0 - 6, tx0 + 446, ty0 + 319))))
        print(f"FINAL task close/reopen OK close={d_task_closed} reopen={d_task_reopen}", flush=True)
        task_only = task_re  # task currently OPEN

        # ---------------- Shop default + item 2 stacking ----------------
        shop_src = "ui/ib/ib_main3.scp"
        shop_def, shop_close, _, shop_lines = open_batch(shop_src, "barwnd_toolbar_shop", None)
        sx0, sy0 = ROOTS["shop"]
        s_items = f2_items()
        if not has_kv(shop_lines, "BatchFix2State", key="shop", tab1="0", tab2="0"):
            raise RuntimeError("shop default BatchFix2State tab1=0 tab2=0 missing")
        big_icons = [f"shop_tab2_0_{i}" for i in range(7)]
        if not all(k in s_items and s_items[k]["vis"] == "1" for k in big_icons):
            raise RuntimeError("shop default group0 7 big icons not all visible")
        if "shop_tab2_1_0" in s_items and s_items["shop_tab2_1_0"]["vis"] != "0":
            raise RuntimeError("shop default group1 icons should be hidden")
        if not (s_items.get("shop_tab3_0", {}).get("vis") == "1"
                and s_items.get("shop_tab3_11", {}).get("vis") == "1"
                and s_items.get("shop_whichpage", {}).get("vis") == "1"):
            raise RuntimeError("shop default left filter or page number visibility mismatch")

        gold_box = (sx0 + 148, sy0 + 502, sx0 + 178, sy0 + 556)
        g0 = shop_def.crop(gold_box)
        client.click_logical(sx0 + 163, sy0 + 541)
        neutral()
        shop_sil = capture("shop_gold_to_silver")
        d_sil = diff_px(g0, shop_sil.crop(gold_box))
        client.click_logical(sx0 + 163, sy0 + 516)
        neutral()
        shop_gold_back = capture("shop_silver_back_to_gold")
        d_gold_back = diff_px(g0, shop_gold_back.crop(gold_box))
        if d_sil < 10 or d_gold_back > 5:
            raise RuntimeError(f"shop gold/silver radio check failed: silver_diff={d_sil} back_diff={d_gold_back}")
        ref_shop = ref_diff(shop_def, ".rea/phase4_fix2_evidence/live/live_shop_default.png",
                            (sx0 + 40, sy0 + 60, sx0 + 720, sy0 + 490))
        results.append({"group": "shop_default_top0_icons_filter_page_goldsilver", "pass": True,
                        "silver_switch_px": d_sil, "gold_restore_px": d_gold_back, "ref_px": ref_shop})
        tiles.append(("商店默认 顶0/大图标/筛选/页号/金银", f"金银切换差={d_sil} 还原={d_gold_back}", shop_def.crop((sx0 + 10, sy0 + 10, sx0 + 770, sy0 + 580))))
        print(f"FINAL shop default OK sil={d_sil} back={d_gold_back} ref={ref_shop}", flush=True)

        # shop_def was captured while task_only open -> new shop already covers task
        inner_shop_task_overlap = (sx0 + 160, sy0 + 120, sx0 + 500, sy0 + 320)
        d_new_shop_covers_task = diff_px(task_only.crop(inner_shop_task_overlap), shop_def.crop(inner_shop_task_overlap))
        if d_new_shop_covers_task < 20000:
            raise RuntimeError(f"new shop did not cover open task: diff={d_new_shop_covers_task}")
        results.append({"group": "item2_new_shop_on_top_of_open_task", "pass": True,
                        "cover_task_px": d_new_shop_covers_task})
        tiles.append(("新开商店盖在已开任务上", f"重叠区差={d_new_shop_covers_task} 新窗置顶", shop_def.crop((20, 40, 780, 600))))

        after_shop_close = close_batch(shop_src, shop_close, "shop_close1")
        d_task_after_shop = diff_px(task_only.crop(inner_task), after_shop_close.crop(inner_task))
        if d_task_after_shop > 50:
            raise RuntimeError(f"task under closed shop changed: diff={d_task_after_shop}")

        shop_re_over_task, shop_close, _, _ = open_batch(shop_src, "barwnd_toolbar_shop", None, shop_close)
        shop_inner = (sx0 + 40, sy0 + 60, sx0 + 720, sy0 + 490)
        reopen_shop_vs_alone = diff_px(shop_def.crop(shop_inner), shop_re_over_task.crop(shop_inner))
        toolbar_overlap_box = (sx0 + 445, sy0 + 569, sx0 + 640, sy0 + 590)
        toolbar_strip_diff = diff_px(shop_def.crop(toolbar_overlap_box), shop_re_over_task.crop(toolbar_overlap_box))
        if reopen_shop_vs_alone > 50 or toolbar_strip_diff > 20:
            raise RuntimeError(f"reopen shop not identical on top: inner={reopen_shop_vs_alone} toolbar_strip={toolbar_strip_diff}")

        pos = len(stdout_path.read_bytes())
        client.click_logical(638, 588)
        time.sleep(0.9)
        neutral()
        after_blocked_click = capture("shop_covers_toolbar_click_blocked")
        opened_task_lines = [l for l in slice_lines(pos)
                             if l.startswith("BatchPanel open ") and f"source={task_src}" in l]
        still_covered_diff = diff_px(shop_def.crop(shop_inner), after_blocked_click.crop(shop_inner))
        if opened_task_lines or still_covered_diff > 50:
            raise RuntimeError(f"click under shop reached toolbar task or shop displaced: lines={opened_task_lines} diff={still_covered_diff}")
        results.append({"group": "item2_reopen_shop_top_and_covers_toolbar_input", "pass": True,
                        "reopen_vs_shop_alone_px": reopen_shop_vs_alone,
                        "toolbar_strip_px": toolbar_strip_diff,
                        "blocked_toolbar_click_px": still_covered_diff})
        tiles.append(("重开商店置顶：盖任务+工具栏", f"与单开商店差={reopen_shop_vs_alone} 拦下工具栏点击", shop_re_over_task.crop((0, 0, 800, 600))))
        print(f"FINAL item2 shop top OK inner={reopen_shop_vs_alone} tbar={toolbar_strip_diff}", flush=True)

        close_batch(shop_src, shop_close, "shop_close2")
        close_batch(task_src, task_close, "task_close2")

        # ---------------- Palace default + new on top of task ----------------
        task_for_palace, task_close, _, _ = open_batch(task_src, "barwnd_toolbar_task", None, task_close)
        pal_src = "ui/stargod/palace.scp"
        pal_def, pal_close, _, pal_lines = open_batch(pal_src, "barwnd_toolbar_starpalace", None)
        px0, py0 = ROOTS["palace"]
        if not has_kv(pal_lines, "BatchFix2State", key="starpalace", outer="0", inner="0", title0_vis="1", title1_vis="0"):
            raise RuntimeError("palace default outer=0 inner=0 title0_vis=1 title1_vis=0 missing")
        p_items = f2_items()
        if not all(p_items[f"palace_outer_{i}"]["w"] == 32 and p_items[f"palace_outer_{i}"]["h"] == 88 for i in range(4)):
            raise RuntimeError("palace right 4 outer hit bounds not 32x88")
        if p_items["palace_inner_0_0"]["vis"] != "1" or p_items["palace_inner_0_1"]["vis"] != "1" or p_items["palace_inner_1_0"]["vis"] != "0":
            raise RuntimeError("palace inner 星骑图鉴 visibility mismatch")
        overlap_box = (px0 + 80, py0 + 110, px0 + 520, py0 + 330)
        d_pal_covers_task = diff_px(task_for_palace.crop(overlap_box), pal_def.crop(overlap_box))
        if d_pal_covers_task < 20000:
            raise RuntimeError(f"new palace did not cover task: diff={d_pal_covers_task}")
        pal_inner = (px0 + 40, py0 + 140, px0 + 550, py0 + 430)
        ref_pal = ref_diff(pal_def, ".rea/phase4_fix2_evidence/live/live_palace_default.png", pal_inner)
        results.append({"group": "palace_default_titles_and_starhorse_new_on_top", "pass": True,
                        "cover_task_px": d_pal_covers_task, "ref_px": ref_pal})
        tiles.append(("星宫默认 星宫图鉴+星骑图鉴", f"右4命中32x88 盖任务差={d_pal_covers_task}", pal_def.crop((px0 - 6, py0 - 6, px0 + 641, py0 + 526))))

        close_batch(pal_src, pal_close, "palace_close_over_task")
        close_batch(task_src, task_close, "task_close3")
        pal_re_alone, pal_close, _, _ = open_batch(pal_src, "barwnd_toolbar_starpalace", None, pal_close)
        pal_reopen_diff = diff_px(pal_def.crop(pal_inner), pal_re_alone.crop(pal_inner))
        if pal_reopen_diff > 500:
            raise RuntimeError(f"palace reopen diff too high: {pal_reopen_diff}")
        close_batch(pal_src, pal_close, "palace_close2")
        results.append({"group": "palace_internal_close_reopen_no_drift", "pass": True,
                        "reopen_px": pal_reopen_diff})
        tiles.append(("星宫内部关闭后重开", f"重开内区差={pal_reopen_diff}", pal_re_alone.crop((px0 - 6, py0 - 6, px0 + 641, py0 + 526))))
        print(f"FINAL palace OK reopen={pal_reopen_diff} ref={ref_pal}", flush=True)

        # ---------------- Generic one-window default + close/reopen flow ----------------
        def run_simple_panel(name, title, sub_title, src, main_btn, sub_btn, opts, inner_box, ref_path, state_checks, extra_default=None):
            def_img, close_xy, _, lines = open_batch(src, main_btn, sub_btn)
            for st_prefix, kv in state_checks:
                if not has_kv(lines, st_prefix, **kv):
                    raise RuntimeError(f"{name} default state missing {st_prefix} {kv}")
            gi = gen_items()
            for label in opts.get("vis_labels", ()):
                if label not in gi or gi[label][2] != "1":
                    raise RuntimeError(f"{name} expected visible item {label} missing/hidden: {gi.get(label)}")
            box = inner_box(gi) if callable(inner_box) else inner_box
            cxy = close_xy if opts.get("use_close_pt", True) else gi[opts["item"]][:2]

            closed_img = close_batch(src, cxy, name + "_close1")
            close_diff = diff_px(def_img.crop(box), closed_img.crop(box))
            if close_diff < max(300, int(0.1 * (box[2] - box[0]) * (box[3] - box[1]))):
                raise RuntimeError(f"{name} internal close did not hide window: diff={close_diff}")

            re_img, _, _, re_lines = open_batch(src, main_btn, sub_btn, cxy)
            for st_prefix, kv in state_checks:
                if not has_kv(re_lines, st_prefix, **kv):
                    raise RuntimeError(f"{name} reopen did not restore default state {st_prefix} {kv}")
            reopen_diff = diff_px(def_img.crop(box), re_img.crop(box))
            if reopen_diff > opts.get("reopen_max", 50):
                raise RuntimeError(f"{name} reopen interior diff too high: {reopen_diff}")

            nondef_reopen_diff = None
            if opts.get("make_nondefault"):
                opts["make_nondefault"](gi, re_img)
                close_batch(src, cxy, name + "_close_nondefault")
                nd_img, _, _, nd_lines = open_batch(src, main_btn, sub_btn, cxy)
                for st_prefix, kv in state_checks:
                    if not has_kv(nd_lines, st_prefix, **kv):
                        raise RuntimeError(f"{name} non-default reopen missing default state {kv}")
                nondef_reopen_diff = diff_px(def_img.crop(box), nd_img.crop(box))
                if nondef_reopen_diff > opts.get("reopen_max", 50):
                    raise RuntimeError(f"{name} non-default reopen did not restore default: {nondef_reopen_diff}")
                close_batch(src, cxy, name + "_close_final")
            else:
                close_batch(src, cxy, name + "_close_final")

            extra_metric = extra_default(gi, def_img, lines) if extra_default else {}
            rd = ref_diff(def_img, ref_path, box) if ref_path else -1
            metric = {"close_px": close_diff, "reopen_px": reopen_diff, "ref_px": rd}
            metric.update(extra_metric)
            if nondef_reopen_diff is not None:
                metric["nondefault_reopen_px"] = nondef_reopen_diff
            results.append({"group": name, "pass": True, **metric})
            sub_txt = sub_title.format(**metric)
            tiles.append((title, sub_txt, def_img.crop(box)))
            print(f"FINAL {name} OK reopen={reopen_diff} close={close_diff} extra={extra_metric}", flush=True)

        def legend_extra(gi, def_img, lines):
            li = legend_items()
            arr = np.asarray(def_img.convert("RGB"), dtype=np.int32)
            star_blue_counts = []
            for i in range(7):
                cx, cy = li[f"legend_phase_{i}"]
                patch = arr[cy - 12:cy + 13, cx - 12:cx + 13]
                blue = ((patch[:, :, 2] > 120) & (patch[:, :, 2] > patch[:, :, 0] + 30)).sum()
                star_blue_counts.append(int(blue))
            bg_nonblack = int((arr[120:180, 30:90].max(axis=2) > 20).sum())
            if min(star_blue_counts) < 60 or bg_nonblack < 2000:
                raise RuntimeError(f"Legend 7 blue stars / background check failed: stars={star_blue_counts} bg={bg_nonblack}")
            if not has_kv(lines, "BatchLegendCsv", ok="1", star="1"):
                raise RuntimeError("Legend CSV star=1 log missing")
            return {"star_blue_px": star_blue_counts, "bg_nonblack": bg_nonblack}

        run_simple_panel("legend_bg_7stars", "Legend 背景+7蓝星", "7星蓝像素齐 重开差={reopen_px}",
                         "ui/stargod/Legend.scp", "barwnd_toolbar_starpalace", "barwnd_toolbar_starlegend",
                         {"use_close_pt": True, "reopen_max": 50}, (40, 40, 440, 330),
                         ".rea/phase4_fix8_evidence/live/live_legend_default.png",
                         [("BatchLegendState", {"key": "starlegend", "mask": "0"})], legend_extra)

        def stargod_extra(gi, def_img, lines):
            arr = np.asarray(def_img.convert("RGB"), dtype=np.int32)
            if int((arr[200:400, 150:500].max(axis=2) > 25).sum()) < 20000:
                raise RuntimeError("stargod background appears empty")
            return {"bg_present": True}

        run_simple_panel("stargod_bg_right0_top0", "星神 背景+右0顶0", "MainUsedBG 右0顶0 重开差={reopen_px}",
                         "ui/stargod/Main.scp", "barwnd_toolbar_starpalace", "barwnd_toolbar_stargod",
                         {"use_close_pt": False, "item": "stargod_close", "reopen_max": 100,
                          "vis_labels": ("stargod_close",)},
                         (120, 160, 620, 470),
                         ".rea/phase4_fix5_evidence/live/live_stargod_default_used.png",
                         [("BatchFix5State", {"key": "stargod", "right": "0"}),
                          ("BatchFix5State", {"key": "stargod_top", "top": "0"})], stargod_extra)

        def sm_box_fn(gi):
            t1 = gi["starmoon_tab_1"]
            return (t1[0] - 150, t1[1] + 80, t1[0] + 40, t1[1] + 260)

        run_simple_panel("starmoon_aligned_tab0", "星主默认对齐 页0/单X", "点X关重开差={reopen_px} 单X对齐可点",
                         "ui/stargod/starmoon/starMoonMain.scp", "barwnd_toolbar_starpalace", "barwnd_toolbar_starmoon",
                         {"use_close_pt": False, "item": "starmoon_close", "reopen_max": 50,
                          "vis_labels": ("starmoon_tab_1", "starmoon_tab_2", "starmoon_close")},
                         sm_box_fn,
                         ".rea/phase4_fix5_evidence/live/live_starmoon_default.png",
                         [("BatchFix5State", {"key": "starmoon", "tab": "0"})])

        run_simple_panel("xingpan_default_combo", "星盘默认组合 星盘+星图", "page1 bg_pan=1 bg_tu=1 重开差={reopen_px}",
                         "ui/xingpan/xingpan.scp", "barwnd_toolbar_starpalace", "barwnd_toolbar_xingpan",
                         {"use_close_pt": True, "reopen_max": 100}, (120, 150, 640, 480),
                         ".rea/phase4_fix3_evidence/live/live_xingpan_default.png",
                         [("BatchFix3State", {"key": "xingpan", "page": "1", "bg_pan": "1", "bg_tu": "1"})])

        def magicstar_extra(gi, def_img, lines):
            cxs = {i: gi[f"magicstar_tab_{i}"][0] for i in range(4)}
            if not (cxs[0] > cxs[1] > cxs[2] > cxs[3]):
                raise RuntimeError(f"magicstar Tab0 not rightmost 祭天祈神: {cxs}")
            return {"tab_cx": cxs}

        run_simple_panel("magicstar_default_jitian", "魔星默认 祭天祈神(Tab0)", "tab0最右祭天祈神 重开差={reopen_px}",
                         "ui/magicstar/main.scp", "barwnd_toolbar_magic", None,
                         {"use_close_pt": True, "reopen_max": 100}, (246, 144, 566, 444),
                         ".rea/phase4_fix3_evidence/live/live_magicstar_default.png",
                         [("BatchFix3State", {"key": "magicstar", "tab": "0", "page_vis": "1"})], magicstar_extra)

        def friend_box_fn(gi):
            rx, ry = gi["friend_close"][0] - 225, gi["friend_close"][1] - 15
            return (rx + 15, ry + 28, rx + 232, ry + 352)

        def friend_nondefault(gi, re_img):
            cx0, cy0 = gi["friend_close"][0] - 225, gi["friend_close"][1] - 15
            client.click_logical(cx0 + 115, cy0 + 248 + 12)
            neutral()
            g2_img = capture("friend_group2_before_close")
            d_g2 = diff_px(re_img.crop(friend_box_fn(gi)), g2_img.crop(friend_box_fn(gi)))
            if d_g2 < 3000:
                raise RuntimeError(f"friend group2 switch diff too small: {d_g2}")

        run_simple_panel("friend_default_group1", "好友默认组1", "默认组1 组2关后重开回组1差={reopen_px}",
                         "ui/friend/friend.scp", "barwnd_toolbar_friend", None,
                         {"use_close_pt": False, "item": "friend_close", "reopen_max": 50,
                          "vis_labels": ("friend_close", "friend_tab_bl"),
                          "make_nondefault": friend_nondefault},
                         friend_box_fn,
                         ".rea/phase4_fix6_evidence/live/live_friend_default.png",
                         [("BatchFix6State", {"key": "friend", "tab": "1"})])

        def dailytask_extra(gi, def_img, lines):
            st = [l for l in lines if l.startswith("BatchFix4State key=dailytask")]
            if not st:
                raise RuntimeError("dailytask BatchFix4State missing")
            kv = {t.split("=", 1)[0]: t.split("=", 1)[1] for t in st[-1].split()[2:] if "=" in t}
            if not (kv.get("root_w") == "584" and kv.get("root_h") == "448"
                    and kv.get("close_rel_x") == "540" and kv.get("close_rel_y") == "87"):
                raise RuntimeError(f"dailytask geometry state mismatch: {kv}")
            return {"close_rel": [int(kv["close_rel_x"]), int(kv["close_rel_y"])]}

        def dt_box_fn(gi):
            c0, c2 = gi["dailytask_card_0"], gi["dailytask_card_2"]
            return (c0[0] - 60, c0[1] - 120, c2[0] + 90, c2[1] + 140)

        run_simple_panel("dailytask_3cards_1x", "今日任务 三卡+单X", "3卡可见 单X对齐 重开差={reopen_px}",
                         "ui/task/dailytask_main.scp", "barwnd_toolbar_task", "barwnd_toolbar_dailytask",
                         {"use_close_pt": False, "item": "dailytask_close", "reopen_max": 50,
                          "vis_labels": ("dailytask_close", "dailytask_card_0", "dailytask_card_1", "dailytask_card_2")},
                         dt_box_fn,
                         ".rea/phase4_fix4_evidence/live/live_dailytask_default.png",
                         [], dailytask_extra)

        def mail_extra(gi, def_img, lines):
            mst = [l for l in lines if l.startswith("BatchFix4State key=mail")]
            if not mst:
                raise RuntimeError("mail state missing")
            kv = {t.split("=", 1)[0]: int(t.split("=", 1)[1]) for t in mst[-1].split()[2:] if "=" in t}
            if not (kv["pi_x"] >= kv["pu_right"] and kv["pi_x"] + kv["pi_w"] <= kv["ra_x"] and kv["pi_x"] < kv["ra_x"]):
                raise RuntimeError(f"mail pageinfo position mismatch: {kv}")
            return {"pageinfo_x": kv["pi_x"]}

        def mail_box_fn(gi):
            mst = [l for l in stdout_path.read_bytes().decode("utf-8", errors="replace").splitlines()
                   if l.startswith("BatchFix4State key=mail")][-1]
            kv = {t.split("=", 1)[0]: int(t.split("=", 1)[1]) for t in mst.split()[2:] if "=" in t}
            pu_cy = gi["mail_pageup"][1]
            return (kv["pu_right"] - 5, pu_cy - 14, kv["ra_x"] + 30, pu_cy + 14)

        run_simple_panel("mail_pageinfo", "信箱页码位置", "页码居中于翻页与全收间 底栏差={reopen_px}",
                         "ui/mail/mail_main.scp", "barwnd_toolbar_mail", None,
                         {"use_close_pt": False, "item": "mail_close", "reopen_max": 20,
                          "vis_labels": ("mail_close",)},
                         mail_box_fn,
                         ".rea/phase4_fix4_evidence/live/live_mail_default.png",
                         [], mail_extra)

        # ---------------- Team flow ----------------
        t_pos0 = len(stdout_path.read_bytes())
        client.click_logical(607, 584)
        time.sleep(0.5)
        if not has_kv(slice_lines(t_pos0), "BatchTeamState", state="ungrouped", tab="0"):
            raise RuntimeError("team toolbar did not open ungrouped state")
        neutral()
        tm_items = team_items()
        team_ung0 = capture("team_ungrouped_default")
        map_close_xy = tm_items["map_close"]
        mrx, mry = map_close_xy[0] - 323, map_close_xy[1] - 15
        map_inner = (mrx + 20, mry + 30, mrx + 324, mry + 350)
        cap_inner = (230, 115, 625, 515)
        t_ref = ref_diff(team_ung0, ".rea/phase4_fix7_evidence/live/live_team_ungrouped.png", map_inner)

        t_pos1 = len(stdout_path.read_bytes())
        client.click_logical(*tm_items["map_create"])
        time.sleep(0.4)
        if not has_kv(slice_lines(t_pos1), "BatchTeamState", state="grouped", tab="1"):
            raise RuntimeError("local create team did not switch to grouped tab=1")
        neutral()
        tm_items = team_items()
        team_gm = capture("team_grouped_member_tab1")
        d_gm = diff_px(team_ung0.crop(map_inner), team_gm.crop(map_inner))

        t_pos2 = len(stdout_path.read_bytes())
        client.click_logical(*tm_items["cap_tab_nearby"])
        time.sleep(0.35)
        if not has_kv(slice_lines(t_pos2), "BatchTeamState", state="grouped", tab="0"):
            raise RuntimeError("nearby tab click did not emit grouped tab=0")
        neutral()
        team_near = capture("team_nearby_tab0")
        d_near = diff_px(team_gm.crop(cap_inner), team_near.crop(cap_inner))

        t_pos3 = len(stdout_path.read_bytes())
        client.click_logical(*tm_items["cap_tab_member"])
        time.sleep(0.35)
        if not has_kv(slice_lines(t_pos3), "BatchTeamState", state="grouped", tab="1"):
            raise RuntimeError("member tab click did not emit grouped tab=1")
        neutral()
        team_member_back = capture("team_member_tab1_again")
        d_back_member = diff_px(team_gm.crop(cap_inner), team_member_back.crop(cap_inner))
        if d_gm < 5000 or d_near < 5000 or d_back_member > 100:
            raise RuntimeError(f"team create/two-tab check failed: gm={d_gm} near={d_near} back={d_back_member}")

        client.click_logical(*tm_items["cap_close"])
        time.sleep(0.4)
        neutral()
        after_cap_close = capture("team_after_captain_internal_close")
        d_cap_closed = diff_px(team_member_back.crop(cap_inner), after_cap_close.crop(cap_inner))
        if d_cap_closed < 20000:
            raise RuntimeError(f"captain internal close did not hide window: diff={d_cap_closed}")

        t_pos4 = len(stdout_path.read_bytes())
        client.click_logical(607, 584)
        time.sleep(0.5)
        if not has_kv(slice_lines(t_pos4), "BatchTeamState", state="ungrouped", tab="0"):
            raise RuntimeError("team toolbar after captain close did not reopen ungrouped")
        neutral()
        team_re_ung = capture("team_reopen_ungrouped")
        team_reopen_diff = diff_px(team_ung0.crop(map_inner), team_re_ung.crop(map_inner))
        if team_reopen_diff > 50:
            raise RuntimeError(f"team reopen ungrouped pixel diff too high: {team_reopen_diff}")

        t_pos5 = len(stdout_path.read_bytes())
        client.click_logical(*map_close_xy)
        time.sleep(0.4)
        if not has_kv(slice_lines(t_pos5), "BatchTeamState", state="closed", source="teamlist_map"):
            raise RuntimeError("map internal close did not emit team closed state")
        neutral()
        after_team_all_closed = capture("team_all_closed_desktop")
        d_map_closed = diff_px(team_re_ung.crop(map_inner), after_team_all_closed.crop(map_inner))
        if d_map_closed < 20000:
            raise RuntimeError(f"map internal close did not hide map window: {d_map_closed}")

        results.append({"group": "team_ungrouped_create_twotabs_close_reopen", "pass": True,
                        "grouped_px": d_gm, "tab_near_px": d_near, "tab_member_back_px": d_back_member,
                        "cap_close_px": d_cap_closed, "reopen_ung_px": team_reopen_diff,
                        "map_close_px": d_map_closed, "ref_px": t_ref})
        for title, sub, im in [
            ("组队默认未组队 teamlist_map", f"3底钮 重开内区差={team_reopen_diff}", team_ung0.crop((mrx - 4, mry - 4, mrx + 348, mry + 404))),
            ("本地建队 -> 已组队默认成员页", f"差={d_gm} 切附近差={d_near}", team_gm.crop((mrx - 4, mry - 4, mrx + 348, mry + 404))),
            ("组队双页签 附近玩家页", f"附近差={d_near} 回成员差={d_back_member}", team_near.crop((mrx - 4, mry - 4, mrx + 348, mry + 404))),
        ]:
            tiles.append((title, sub, im))
        print(f"FINAL team OK near={d_near} back={d_back_member} reopen={team_reopen_diff}", flush=True)

        tcp_end = tcp_connections_for_pid(client_pid)
        if tcp_end:
            raise RuntimeError(f"established TCP connections detected before exit: {tcp_end}")
    except Exception:  # noqa: BLE001
        error = traceback.format_exc()
    finally:
        tcp_end = tcp_connections_for_pid(client_pid)
        if process.poll() is None:
            if client.hwnd is not None:
                client.user32.PostMessageW(client.hwnd, 0x0010, 0, 0)
            try:
                process.wait(timeout=45)
            except subprocess.TimeoutExpired:
                forced_kill = True
                process.kill()
                process.wait(timeout=15)
        stdout_file.close()
        time.sleep(0.8)
        residual = running_dhsh_pids() - baseline_pids

    summary = {
        "client": str(client_exe),
        "online_flag_passed": False,
        "single_process": True,
        "client_pid": client_pid,
        "groups_passed": sum(1 for r in results if r.get("pass")),
        "groups_total": len(results),
        "planned_groups_total": PLANNED_GROUPS_TOTAL,
        "forced_kill": forced_kill,
        "exit_code": process.returncode,
        "residual_dhsh_pids": sorted(residual),
        "established_tcp_at_end": tcp_end,
        "error": error,
        "results": results,
    }
    for fn in ("final_acceptance_result.json", "acceptance_result.json"):
        (out_dir / fn).write_text(json.dumps(summary, ensure_ascii=False, indent=2), encoding="utf-8")

    if tiles:
        tw, th, hh = 390, 300, 40
        cols = 4
        rows = (len(tiles) + cols - 1) // cols
        canvas = Image.new("RGB", (cols * (tw + 10) + 10, rows * (th + hh + 10) + 10), (16, 20, 28))
        draw = ImageDraw.Draw(canvas)
        label_font = ImageFont.truetype("C:/Windows/Fonts/msyh.ttc", 14)
        sub_font = ImageFont.truetype("C:/Windows/Fonts/msyh.ttc", 12)
        for i, (title, sub, im) in enumerate(tiles):
            x0 = 10 + (i % cols) * (tw + 10)
            y0 = 10 + (i // cols) * (th + hh + 10)
            draw.rectangle([x0, y0, x0 + tw, y0 + th + hh], outline=(90, 120, 160))
            draw.text((x0 + 5, y0 + 3), title, fill=(245, 230, 140), font=label_font)
            draw.text((x0 + 5, y0 + 22), sub[:44], fill=(180, 210, 240), font=sub_font)
            scale = min(tw / im.width, th / im.height)
            nw, nh = max(1, int(im.width * scale)), max(1, int(im.height * scale))
            rimg = im.convert("RGB").resize((nw, nh), Image.Resampling.LANCZOS)
            canvas.paste(rimg, (x0 + (tw - nw) // 2, y0 + hh + (th - nh) // 2))
        canvas.save(out_dir / "final_live_montage.png")

    print(json.dumps({k: summary[k] for k in (
        "groups_passed", "groups_total", "forced_kill", "exit_code",
        "residual_dhsh_pids", "established_tcp_at_end")}, ensure_ascii=False), flush=True)
    if error:
        print("FINAL_ERROR:\n" + error, flush=True)
    ok = (summary["groups_passed"] == PLANNED_GROUPS_TOTAL
          and summary["groups_total"] == PLANNED_GROUPS_TOTAL
          and summary["forced_kill"] is False and summary["exit_code"] == 0
          and not residual and not tcp_end)
    return 0 if ok else 1


if __name__ == "__main__":
    raise SystemExit(main())
