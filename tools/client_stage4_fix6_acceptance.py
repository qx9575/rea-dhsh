#!/usr/bin/env python3
"""Offline physical-input acceptance for friend local tab and group rules.

Launches real dhsh_client offline (never --online), opens friend via real toolbar
mouse click, clicks group bars (reusing SCP FSM_SHOW) and top 屏蔽/好友 tabs
(LocalRadioGroup) via OS mouse queue, verifies pixel diffs and BatchFix6State
tab logs, closes via aligned X in non-default state and reopens via toolbar,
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
    parser.add_argument("--output-dir", default=".rea/phase4_fix6_evidence/live")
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
    montage_tiles: list[tuple[str, Image.Image, str]] = []
    tcp_end: list[str] = []
    d_g2 = d_g5 = d_bl = 0
    back_g1_diff = reopen_diff = 0

    try:
        client.wait_ready(timeout=150)
        offset = [0]
        read_log_lines(stdout_path, offset)
        time.sleep(0.3)

        src = "ui/friend/friend.scp"
        client.capture(out_dir / "live_friend_before_window.png")
        click_toolbar_opener(client, "barwnd_toolbar_friend", None)
        opened = wait_event(stdout_path, offset, lambda e: e.get("action") == "open" and e.get("source") == src, timeout=15)["event"]
        time.sleep(0.5)
        img0 = client.capture(out_dir / "live_friend_default.png")

        cp_x, cp_y = [int(v) for v in opened["close_pt"].split(",")]
        rx, ry = cp_x - 225, cp_y - 15

        def items() -> dict[str, tuple[int, int, str]]:
            out = {}
            for line in stdout_path.read_bytes().decode("utf-8", errors="replace").splitlines():
                if line.startswith("BatchFix6Item "):
                    ev = parse_kv_lines([line], "BatchFix6Item")[0]
                    out[ev["label"]] = (int(ev["cx"]), int(ev["cy"]), ev["vis"])
            return out

        def wait_tab(val: int, start_pos: int) -> dict:
            deadline = time.monotonic() + 8.0
            local_off = [start_pos]
            while time.monotonic() < deadline:
                for s in parse_kv_lines(read_log_lines(stdout_path, local_off), "BatchFix6State"):
                    if s.get("key") == "friend" and s.get("tab") == str(val):
                        return s
                time.sleep(0.08)
            raise TimeoutError(f"timed out waiting friend tab={val}")

        inner_crop = (rx + 15, ry + 28, rx + 232, ry + 352)

        # 1. Group bar switches via existing SCP FSM_SHOW local messages
        # Group 2 bar in frdgrp1 at rel root y=248 (center y+12)
        client.click_logical(rx + 115, ry + 248 + 12)
        client.move_logical(399, 4, settle=0.15)
        time.sleep(0.3)
        img_g2 = client.capture(out_dir / "live_friend_group2.png")
        d_g2 = changed_pixels(img0.crop(inner_crop), img_g2.crop(inner_crop))
        if d_g2 < 3000:
            raise RuntimeError(f"friend group2 switch pixel diff too small: {d_g2}")

        # In frdgrp2, group 5 bar (信任伙伴) is bottom bar at rel root y=308
        client.click_logical(rx + 115, ry + 308 + 12)
        client.move_logical(399, 4, settle=0.15)
        time.sleep(0.3)
        img_g5 = client.capture(out_dir / "live_friend_group5_trust.png")
        d_g5 = changed_pixels(img_g2.crop(inner_crop), img_g5.crop(inner_crop))
        if d_g5 < 3000:
            raise RuntimeError(f"friend group5 switch pixel diff too small: {d_g5}")

        # In frdgrp5, group 1 bar is top bar at rel root y=50 -> back to default group1
        client.click_logical(rx + 115, ry + 50 + 12)
        client.move_logical(399, 4, settle=0.15)
        time.sleep(0.3)
        img_back_g1 = client.capture(out_dir / "live_friend_back_group1.png")
        back_g1_diff = changed_pixels(img0.crop(inner_crop), img_back_g1.crop(inner_crop))
        if back_g1_diff > 50:
            raise RuntimeError(f"friend returning to group1 did not restore default: diff={back_g1_diff}")

        results.append({"name": "group_switch_via_scp_fsm_show", "pass": True,
                        "group2_diff": d_g2, "group5_diff": d_g5, "back_group1_diff": back_g1_diff})
        print(f"LIVE_FIX6 friend groups OK diffs g2={d_g2} g5={d_g5} back_g1={back_g1_diff}", flush=True)

        # 2. Top tab switches via LocalRadioGroup
        it = items()
        pos = len(stdout_path.read_bytes())
        client.click_logical(*it["friend_tab_bl"][:2])
        wait_tab(0, pos)
        client.move_logical(399, 4, settle=0.15)
        time.sleep(0.25)
        img_bl = client.capture(out_dir / "live_friend_tab_blacklist.png")
        d_bl = changed_pixels(img0.crop(inner_crop), img_bl.crop(inner_crop))
        if d_bl < 3000:
            raise RuntimeError(f"friend blacklist tab switch pixel diff too small: {d_bl}")

        pos = len(stdout_path.read_bytes())
        client.click_logical(*it["friend_tab_fr"][:2])
        wait_tab(1, pos)
        client.move_logical(399, 4, settle=0.15)
        time.sleep(0.25)
        img_back_tab = client.capture(out_dir / "live_friend_tab_back_friend.png")

        results.append({"name": "top_tab_switch_via_local_radio_group", "pass": True,
                        "blacklist_tab_diff": d_bl})
        print(f"LIVE_FIX6 friend tabs OK bl_tab_diff={d_bl}", flush=True)

        # 3. Switch group to 2 (non-default) then close via X and reopen -> must reset default
        client.click_logical(rx + 115, ry + 248 + 12)
        client.move_logical(399, 4, settle=0.15)
        time.sleep(0.3)
        client.click_logical(cp_x, cp_y)
        wait_event(stdout_path, offset, lambda e: e.get("action") == "close" and e.get("source") == src, timeout=8)
        time.sleep(0.4)

        click_toolbar_opener(client, "barwnd_toolbar_friend", None)
        opened2 = wait_event(stdout_path, offset, lambda e: e.get("action") == "open" and e.get("source") == src, timeout=15)["event"]
        time.sleep(0.5)
        img_re = client.capture(out_dir / "live_friend_reopen_default.png")
        reopen_diff = changed_pixels(img0.crop(inner_crop), img_re.crop(inner_crop))
        if reopen_diff > 50:
            raise RuntimeError(f"friend reopen default pixel diff too high: {reopen_diff}")

        # Clean close before WM_CLOSE
        client.click_logical(cp_x, cp_y)
        time.sleep(0.35)

        results.append({"name": "close_and_reopen_restores_default", "pass": True,
                        "reopen_interior_diff": reopen_diff})
        print(f"LIVE_FIX6 friend reopen OK reopen_diff={reopen_diff}", flush=True)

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

    tiles: list[tuple[str, Image.Image, str]] = []
    for fn, title, sub in [
        ("live_friend_default.png", "好友默认（分组1展开）", "好友数量(0/120)+白字组条"),
        ("live_friend_group2.png", "点组条切 好友分组2", f"像素差={d_g2}"),
        ("live_friend_group5_trust.png", "切 信任伙伴组5", f"像素差={d_g5} 底栏换TrustBar"),
        ("live_friend_tab_blacklist.png", "点屏蔽页签", f"LocalRadioGroup切换 像素差={d_bl}"),
        ("live_friend_tab_back_friend.png", "点好友页签切回", "保留当前分组页"),
        ("live_friend_reopen_default.png", "非默认组状态关X后重开", f"内部像素差={reopen_diff}"),
    ]:
        p = out_dir / fn
        if p.exists():
            im = Image.open(p).convert("RGB")
            # Crop around panel center-right area (logical 557,134 is root typical; find via whole image scaled)
            tiles.append((title, im.crop((380, 80, 820, 530)), sub))

    tw, th, hh = 440, 450, 34
    cols = 3
    rows = (len(tiles) + cols - 1) // cols
    canvas = Image.new("RGB", (cols * (tw + 10) + 10, rows * (th + hh + 10) + 10), (18, 22, 30))
    draw = ImageDraw.Draw(canvas)
    label_font = ImageFont.truetype("C:/Windows/Fonts/msyh.ttc", 14)
    for i, (title, img, sub) in enumerate(tiles):
        x0 = 10 + (i % cols) * (tw + 10)
        y0 = 10 + (i // cols) * (th + hh + 10)
        draw.rectangle([x0, y0, x0 + tw, y0 + th + hh], outline=(90, 120, 160))
        draw.text((x0 + 5, y0 + 8), f"{title} | {sub}", fill=(240, 220, 120), font=label_font)
        canvas.paste(img.resize((tw, th), Image.Resampling.LANCZOS), (x0, y0 + hh))
    canvas.save(out_dir / "live_fix6_montage.png")

    print(json.dumps({k: summary[k] for k in (
        "groups_passed", "groups_total", "forced_kill", "exit_code",
        "residual_dhsh_pids", "established_tcp_at_end", "error")}, ensure_ascii=False))
    ok = (summary["groups_passed"] == 3 and summary["forced_kill"] is False
          and summary["exit_code"] == 0 and not residual and not tcp_end)
    return 0 if ok else 1


if __name__ == "__main__":
    raise SystemExit(main())
