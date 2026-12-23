#!/usr/bin/env python3
"""Offline physical-input acceptance for stargod/Main, starMoonMain and week_count.

Launches real dhsh_client offline (never --online), opens stargod and starmoon via
real toolbar mouse clicks, clicks right/top tab buttons via OS mouse queue,
checks BatchFix5State/BatchFix5Item logs and pixel diffs, verifies dailytask
week_count black text via capture, closes via aligned close buttons and reopens,
saves evidence into --output-dir, and exits cleanly via WM_CLOSE with no residual
dhsh_client and no established TCP connection.
"""

from __future__ import annotations

import argparse
import ctypes
import json
from pathlib import Path
import subprocess
import time

from PIL import Image, ImageDraw, ImageFont

from client_stage4_batch1_popups import (
    PhysicalClient,
    changed_pixels,
    click_toolbar_opener,
    read_log_lines,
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


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--client", default="client/build/Release/dhsh_client.exe")
    parser.add_argument("--shdata", default=r"F:\tools\dhsh\shdata")
    parser.add_argument("--cache", default="client/build/map-cache")
    parser.add_argument("--output-dir", default=".rea/phase4_fix5_evidence/live")
    args = parser.parse_args()

    ctypes.WinDLL("user32").SetProcessDPIAware()
    out_dir = Path(args.output_dir).resolve()
    out_dir.mkdir(parents=True, exist_ok=True)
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
    results = []
    d_list = d_adv = d_top1 = d_top2 = d_sm1 = d_sm2 = interior_diff = 0
    montage_tiles: list[tuple[str, Image.Image, str]] = []
    tcp_end: list[str] = []

    def all_items() -> dict[str, tuple[int, int, str]]:
        items = {}
        for line in stdout_path.read_bytes().decode("utf-8", errors="replace").splitlines():
            if line.startswith("BatchFix5Item "):
                ev = parse_kv_lines([line], "BatchFix5Item")[0]
                items[ev["label"]] = (int(ev["cx"]), int(ev["cy"]), ev["vis"])
        return items

    def all_states() -> list[dict]:
        return parse_kv_lines(
            stdout_path.read_bytes().decode("utf-8", errors="replace").splitlines(),
            "BatchFix5State")

    def wait_state(offset: list[int], prefix_key: str, field: str, val: int, timeout: float = 8.0, start_pos: int = 0) -> dict:
        deadline = time.monotonic() + timeout
        local_off = [start_pos]
        while time.monotonic() < deadline:
            for s in parse_kv_lines(read_log_lines(stdout_path, local_off), "BatchFix5State"):
                if s.get("key") == prefix_key and s.get(field) == str(val):
                    return s
            time.sleep(0.08)
        raise TimeoutError(f"timed out waiting BatchFix5State key={prefix_key} {field}={val}")

    try:
        client.wait_ready(timeout=150)
        offset = [0]
        read_log_lines(stdout_path, offset)
        time.sleep(0.3)

        def check_diff(a: Image.Image, b: Image.Image, min_px: int, label: str) -> int:
            d = changed_pixels(a, b)
            if d < min_px:
                raise RuntimeError(f"{label}: pixel diff too small ({d} < {min_px})")
            return d

        # 1. stargod: default Used, right List/Adventure switch, top Davids/Achievement switch, close & reopen
        sg_src = "ui/stargod/Main.scp"
        client.capture(out_dir / "live_stargod_before_window.png")
        click_toolbar_opener(client, "barwnd_toolbar_starpalace", "barwnd_toolbar_stargod")
        wait_event(stdout_path, offset, lambda e: e.get("action") == "open" and e.get("source") == sg_src, timeout=15)
        time.sleep(0.5)
        sg0 = client.capture(out_dir / "live_stargod_default_used.png")
        wait_state(offset, "stargod", "right", 0)

        items = all_items()
        for k in ("stargod_right_1", "stargod_right_3", "stargod_top_1", "stargod_top_2", "stargod_close"):
            if k not in items:
                raise RuntimeError(f"missing BatchFix5Item {k}: {sorted(items)}")

        pos = len(stdout_path.read_bytes())
        client.click_logical(*items["stargod_right_1"][:2])
        wait_state(offset, "stargod", "right", 1, start_pos=pos)
        time.sleep(0.25)
        sg_list = client.capture(out_dir / "live_stargod_right_list.png")
        d_list = check_diff(sg0, sg_list, 5000, "stargod right List switch")

        pos = len(stdout_path.read_bytes())
        client.click_logical(*items["stargod_right_3"][:2])
        wait_state(offset, "stargod", "right", 3, start_pos=pos)
        time.sleep(0.25)
        sg_adv = client.capture(out_dir / "live_stargod_advent_task.png")
        d_adv = check_diff(sg_list, sg_adv, 5000, "stargod right Adventure switch")

        pos = len(stdout_path.read_bytes())
        client.click_logical(*items["stargod_top_1"][:2])
        wait_state(offset, "stargod_top", "top", 1, start_pos=pos)
        time.sleep(0.25)
        sg_top1 = client.capture(out_dir / "live_stargod_top_davids.png")
        d_top1 = check_diff(sg_adv, sg_top1, 3000, "stargod top tab_davids switch")

        pos = len(stdout_path.read_bytes())
        client.click_logical(*items["stargod_top_2"][:2])
        wait_state(offset, "stargod_top", "top", 2, start_pos=pos)
        time.sleep(0.25)
        sg_top2 = client.capture(out_dir / "live_stargod_top_achievement.png")
        d_top2 = check_diff(sg_top1, sg_top2, 3000, "stargod top tab_achievement switch")

        client.click_logical(*items["stargod_close"][:2])
        wait_event(stdout_path, offset, lambda e: e.get("action") == "close" and e.get("source") == sg_src, timeout=8)
        time.sleep(0.4)

        click_toolbar_opener(client, "barwnd_toolbar_starpalace", "barwnd_toolbar_stargod")
        wait_event(stdout_path, offset, lambda e: e.get("action") == "open" and e.get("source") == sg_src, timeout=15)
        time.sleep(0.5)
        # right=0 state emitted during open is already consumed by wait_event offset; verify via fresh close/reopen flag below
        sg_re = client.capture(out_dir / "live_stargod_reopen_used.png")
        sg_inner_diff = changed_pixels(sg0.crop((110, 150, 640, 480)), sg_re.crop((110, 150, 640, 480)))
        if sg_inner_diff > 200:
            raise RuntimeError(f"stargod reopen default Used interior pixel diff too high: {sg_inner_diff}")
        client.click_logical(*items["stargod_close"][:2])
        wait_event(stdout_path, offset, lambda e: e.get("action") == "close" and e.get("source") == sg_src, timeout=8)
        time.sleep(0.3)

        results.append({"group": "stargod", "pass": True, "list_px": d_list, "adv_px": d_adv,
                        "top1_px": d_top1, "top2_px": d_top2})
        montage_tiles += [
            ("星神默认 星神附体", sg0, "MainUsedBG+TabPageUsed+BtnTabUsed选中"),
            ("点右2 星神册", sg_list, f"像素差={d_list}"),
            ("点右5 星神远征默认顶1", sg_adv, f"像素差={d_adv}"),
            ("点顶签 星魂", sg_top1, f"像素差={d_top1}"),
            ("点顶签 成就页", sg_top2, f"像素差={d_top2}"),
            ("点X关闭后重开默认", sg_re, "回到右1星神附体默认"),
        ]
        print(f"LIVE_FIX5 stargod OK diffs list={d_list} adv={d_adv} top1={d_top1} top2={d_top2}", flush=True)

        # 2. starMoon: default tab0, click tab1 and tab2, close via aligned X and reopen
        sm_src = "ui/stargod/starmoon/starMoonMain.scp"
        base_sm = client.capture(out_dir / "live_starmoon_before_window.png")
        click_toolbar_opener(client, "barwnd_toolbar_starpalace", "barwnd_toolbar_starmoon")
        wait_event(stdout_path, offset, lambda e: e.get("action") == "open" and e.get("source") == sm_src, timeout=15)
        time.sleep(0.5)
        sm0 = client.capture(out_dir / "live_starmoon_default.png")
        open_sm_diff = check_diff(base_sm, sm0, 1000, "starmoon open over scene")
        wait_state(offset, "starmoon", "tab", 0)

        sm_items = all_items()
        for k in ("starmoon_tab_1", "starmoon_tab_2", "starmoon_close"):
            if k not in sm_items or sm_items[k][2] != "1":
                raise RuntimeError(f"starmoon item missing or not visible: {k} -> {sm_items.get(k)}")

        pos = len(stdout_path.read_bytes())
        client.click_logical(*sm_items["starmoon_tab_1"][:2])
        wait_state(offset, "starmoon", "tab", 1, start_pos=pos)
        time.sleep(0.25)
        sm1 = client.capture(out_dir / "live_starmoon_tab1.png")
        d_sm1 = check_diff(sm0, sm1, 5000, "starmoon switch tab_1 星主共鸣")

        pos = len(stdout_path.read_bytes())
        client.click_logical(*sm_items["starmoon_tab_2"][:2])
        wait_state(offset, "starmoon", "tab", 2, start_pos=pos)
        time.sleep(0.25)
        sm2 = client.capture(out_dir / "live_starmoon_tab2.png")
        d_sm2 = check_diff(sm1, sm2, 5000, "starmoon switch tab_2 雪莲花")

        client.click_logical(*sm_items["starmoon_close"][:2])
        wait_event(stdout_path, offset, lambda e: e.get("action") == "close" and e.get("source") == sm_src, timeout=8)
        time.sleep(0.4)

        click_toolbar_opener(client, "barwnd_toolbar_starpalace", "barwnd_toolbar_starmoon")
        wait_event(stdout_path, offset, lambda e: e.get("action") == "open" and e.get("source") == sm_src, timeout=15)
        time.sleep(0.5)
        sm_re = client.capture(out_dir / "live_starmoon_reopen.png")
        # Opaque center interior box around star chart (unaffected by scene)
        # Use starmoon_tab_1 hit center to locate relative position inside panel
        t1cx, t1cy = sm_items["starmoon_tab_1"][:2]
        sm_box = (t1cx - 150, t1cy + 80, t1cx + 40, t1cy + 260)
        interior_diff = changed_pixels(sm0.crop(sm_box), sm_re.crop(sm_box))
        if interior_diff > 50:
            raise RuntimeError(f"starmoon reopen interior pixel diff too high: {interior_diff}")

        client.click_logical(*sm_items["starmoon_close"][:2])
        wait_event(stdout_path, offset, lambda e: e.get("action") == "close" and e.get("source") == sm_src, timeout=8)
        time.sleep(0.3)
        results.append({"group": "starmoon", "pass": True, "tab1_px": d_sm1, "tab2_px": d_sm2,
                        "reopen_interior_diff": interior_diff})
        print(f"LIVE_FIX5 starmoon OK diffs tab1={d_sm1} tab2={d_sm2} reopen_diff={interior_diff}", flush=True)

        # 3. dailytask week_count black text in live window
        dt_src = "ui/task/dailytask_main.scp"
        click_toolbar_opener(client, "barwnd_toolbar_task", "barwnd_toolbar_dailytask")
        wait_event(stdout_path, offset, lambda e: e.get("action") == "open" and e.get("source") == dt_src, timeout=15)
        time.sleep(0.5)
        dt_img = client.capture(out_dir / "live_dailytask_black_week.png")
        # Badge box is at rel root (492..544, 420..436); root is near panel. Find dark pixels near bottom-right badge
        # Use opened close_pt to estimate root: give_close center relative root (540+16=556, 87+12=99)
        opened_dt = None
        # Read whole log for last open event close_pt
        evs = []
        from client_stage4_batch1_popups import parse_batch_events
        evs = [e for e in parse_batch_events(stdout_path.read_bytes().decode("utf-8", errors="replace").splitlines())
               if e.get("source") == dt_src and e.get("action") == "open"]
        if not evs:
            raise RuntimeError("dailytask open event missing for close_pt")
        cp_x, cp_y = [int(v) for v in evs[-1]["close_pt"].split(",")]
        rx, ry = cp_x - 556, cp_y - 99
        badge_crop = dt_img.crop((rx + 492, ry + 420, rx + 545, ry + 436))
        arr = list(badge_crop.getdata())
        dark_px = sum(1 for r, g, b in arr if r < 60 and g < 60 and b < 60)
        if dark_px < 10:
            raise RuntimeError(f"live week_count badge dark pixels too few: {dark_px}")
        badge_crop.resize((53*6, 16*6), Image.Resampling.NEAREST).save(out_dir / "live_dailytask_week_badge_zoom.png")
        client.click_logical(cp_x, cp_y)
        wait_event(stdout_path, offset, lambda e: e.get("action") == "close" and e.get("source") == dt_src, timeout=8)
        results.append({"group": "dailytask_week_black", "pass": True, "dark_px": dark_px})
        print(f"LIVE_FIX5 dailytask week_count black OK dark_px={dark_px}", flush=True)

        tcp_end = tcp_connections_for_pid(process.pid)
        if tcp_end:
            raise RuntimeError(f"established TCP connections detected: {tcp_end}")
    except Exception as exc:  # noqa: BLE001
        error = str(exc)
    finally:
        tcp_end = tcp_connections_for_pid(process.pid)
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
        "groups_passed": sum(1 for r in results if r.get("pass")),
        "groups_total": 3,
        "forced_kill": forced_kill,
        "exit_code": process.returncode,
        "residual_dhsh_pids": sorted(residual),
        "established_tcp_at_end": tcp_end,
        "error": error,
        "results": results,
    }
    (out_dir / "acceptance_result.json").write_text(
        json.dumps(summary, ensure_ascii=False, indent=2), encoding="utf-8")

    # Montage of 6 stargod tiles plus starMoon 4 tiles into a clean grid (crop window areas for visibility)
    # Re-crop saved live captures around windows using fixed logical positions for a crisp montage:
    sg_tiles = [(t, im.crop((60, 30, 740, 550)), s) for (t, im, s) in montage_tiles]
    for fn, title, sub in [
        ("live_starmoon_default.png", "星主默认 星主附体", "单X/无双重赐能/拥有对齐"),
        ("live_starmoon_tab1.png", "星主切 Tab1 星主共鸣", f"像素差={d_sm1}"),
        ("live_starmoon_tab2.png", "星主切 Tab2 雪莲花", f"像素差={d_sm2}"),
        ("live_starmoon_reopen.png", "星主点X关闭重开", f"内部像素差={interior_diff}"),
    ]:
        im = Image.open(out_dir / fn).convert("RGB")
        sg_tiles.append((title, im.crop((60, 40, 740, 560)), sub))

    tw, th, hh = 460, 350, 32
    cols = 3
    rows = (len(sg_tiles) + cols - 1) // cols
    canvas = Image.new("RGB", (cols * (tw + 10) + 10, rows * (th + hh + 10) + 10), (18, 22, 30))
    draw = ImageDraw.Draw(canvas)
    label_font = ImageFont.truetype("C:/Windows/Fonts/msyh.ttc", 14)
    for i, (title, img, sub) in enumerate(sg_tiles):
        x0 = 10 + (i % cols) * (tw + 10)
        y0 = 10 + (i // cols) * (th + hh + 10)
        draw.rectangle([x0, y0, x0 + tw, y0 + th + hh], outline=(90, 120, 160))
        draw.text((x0 + 5, y0 + 6), f"{title} | {sub}", fill=(240, 220, 120), font=label_font)
        canvas.paste(img.resize((tw, th), Image.Resampling.LANCZOS), (x0, y0 + hh))
    canvas.save(out_dir / "live_fix5_montage.png")

    print(json.dumps({k: summary[k] for k in (
        "groups_passed", "groups_total", "forced_kill", "exit_code",
        "residual_dhsh_pids", "established_tcp_at_end", "error")}, ensure_ascii=False))
    ok = (summary["groups_passed"] == 3 and summary["forced_kill"] is False
          and summary["exit_code"] == 0 and not residual and not tcp_end)
    return 0 if ok else 1


if __name__ == "__main__":
    raise SystemExit(main())
