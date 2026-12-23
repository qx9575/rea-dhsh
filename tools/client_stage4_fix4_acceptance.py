#!/usr/bin/env python3
"""Offline physical-input acceptance for dailytask and mail local UI rules.

Launches real dhsh_client offline (never --online), opens dailytask and mail via
real toolbar mouse clicks, verifies BatchFix4State/BatchFix4Item geometry logs,
clicks the aligned close X buttons via the OS mouse queue, reopens via toolbar,
checks interior pixel stability, saves evidence into --output-dir, and exits via
WM_CLOSE with no residual dhsh_client and no established TCP connection.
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
    parser.add_argument("--output-dir", default=".rea/phase4_fix4_evidence/live")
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

    def all_items() -> dict[str, tuple[int, int, str]]:
        items = {}
        for line in stdout_path.read_bytes().decode("utf-8", errors="replace").splitlines():
            if line.startswith("BatchFix4Item "):
                ev = parse_kv_lines([line], "BatchFix4Item")[0]
                items[ev["label"]] = (int(ev["cx"]), int(ev["cy"]), ev["vis"])
        return items

    def all_states() -> list[dict]:
        return parse_kv_lines(
            stdout_path.read_bytes().decode("utf-8", errors="replace").splitlines(),
            "BatchFix4State")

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

        # 1. dailytask: static default, aligned close X click, toolbar reopen
        dt_src = "ui/task/dailytask_main.scp"
        client.capture(out_dir / "live_dailytask_before_window.png")
        click_toolbar_opener(client, "barwnd_toolbar_task", "barwnd_toolbar_dailytask")
        opened_dt = wait_event(stdout_path, offset, lambda e: e.get("action") == "open" and e.get("source") == dt_src, timeout=15)["event"]
        time.sleep(0.5)
        dt0 = client.capture(out_dir / "live_dailytask_default.png")

        states = [s for s in all_states() if s.get("key") == "dailytask"]
        if not states:
            raise RuntimeError("missing BatchFix4State key=dailytask")
        st = states[0]
        if st.get("root_w") != "584" or st.get("root_h") != "448" or st.get("close_rel_x") != "540" or st.get("close_rel_y") != "87":
            raise RuntimeError(f"dailytask BatchFix4State mismatch: {st}")
        items = all_items()
        for key in ("dailytask_close", "dailytask_card_0", "dailytask_card_1", "dailytask_card_2"):
            if key not in items or items[key][2] != "1":
                raise RuntimeError(f"dailytask item missing or invisible: {key} -> {items.get(key)}")

        # Interior opaque crop around card 1..3 area (unaffected by scene animation)
        c0 = items["dailytask_card_0"]
        c2 = items["dailytask_card_2"]
        interior_box = (c0[0] - 60, c0[1] - 120, c2[0] + 90, c2[1] + 140)
        # Close by physically clicking the aligned dark-blue close X button
        client.click_logical(*items["dailytask_close"][:2])
        wait_event(stdout_path, offset, lambda e: e.get("action") == "close" and e.get("source") == dt_src, timeout=8)
        time.sleep(0.4)

        click_toolbar_opener(client, "barwnd_toolbar_task", "barwnd_toolbar_dailytask")
        wait_event(stdout_path, offset, lambda e: e.get("action") == "open" and e.get("source") == dt_src, timeout=15)
        time.sleep(0.4)
        dt_re = client.capture(out_dir / "live_dailytask_reopen.png")
        interior_diff = changed_pixels(dt0.crop(interior_box), dt_re.crop(interior_box))
        if interior_diff > 50:
            raise RuntimeError(f"dailytask reopen interior pixel diff too high: {interior_diff}")
        client.click_logical(*items["dailytask_close"][:2])
        wait_event(stdout_path, offset, lambda e: e.get("action") == "close" and e.get("source") == dt_src, timeout=8)
        time.sleep(0.3)
        results.append({"group": "dailytask", "pass": True, "reopen_interior_diff": interior_diff})
        montage_tiles += [
            ("今日任务默认", dt0, "3张深蓝cardup卡底/单X/0/21"),
            ("物理点单X关闭后重开", dt_re, f"内部像素差={interior_diff}"),
        ]
        print(f"LIVE_FIX4 dailytask OK reopen_interior_diff={interior_diff}", flush=True)

        # 2. mail: default receive page with pageinfo left of receiveall, close & reopen
        ms_src = "ui/mail/mail_main.scp"
        base_m = client.capture(out_dir / "live_mail_before_window.png")
        click_toolbar_opener(client, "barwnd_toolbar_mail", None)
        opened_m = wait_event(stdout_path, offset, lambda e: e.get("action") == "open" and e.get("source") == ms_src, timeout=15)["event"]
        time.sleep(0.5)
        m0 = client.capture(out_dir / "live_mail_default.png")
        open_diff = check_diff(base_m, m0, 1000, "mail open over desktop scene")

        mstates = [s for s in all_states() if s.get("key") == "mail"]
        if not mstates:
            raise RuntimeError("missing BatchFix4State key=mail")
        mst = mstates[0]
        pi_x, pi_w, pu_right, ra_x = (int(mst["pi_x"]), int(mst["pi_w"]), int(mst["pu_right"]), int(mst["ra_x"]))
        if not (pi_x >= pu_right and pi_x + pi_w <= ra_x and pi_x < ra_x):
            raise RuntimeError(f"mail pageinfo gap state mismatch: {mst}")
        mitems = all_items()
        if "mail_close" not in mitems or mitems["mail_close"][2] != "1":
            raise RuntimeError("mail_close item missing or invisible")

        client.click_logical(*mitems["mail_close"][:2])
        wait_event(stdout_path, offset, lambda e: e.get("action") == "close" and e.get("source") == ms_src, timeout=8)
        time.sleep(0.4)

        click_toolbar_opener(client, "barwnd_toolbar_mail", None)
        wait_event(stdout_path, offset, lambda e: e.get("action") == "open" and e.get("source") == ms_src, timeout=15)
        time.sleep(0.4)
        m_re = client.capture(out_dir / "live_mail_reopen.png")
        # Bottom bar strip between pageup and receiveall (logical coords from BatchFix4State/Item)
        pu_cy = mitems["mail_pageup"][1]
        bar_box = (pu_right - 5, pu_cy - 14, ra_x + 30, pu_cy + 14)
        mbar_diff = changed_pixels(m0.crop(bar_box), m_re.crop(bar_box))
        if mbar_diff > 20:
            raise RuntimeError(f"mail reopen bottom-bar pixel diff too high: {mbar_diff}")
        client.click_logical(*mitems["mail_close"][:2])
        wait_event(stdout_path, offset, lambda e: e.get("action") == "close" and e.get("source") == ms_src, timeout=8)
        time.sleep(0.3)
        results.append({"group": "mail", "pass": True, "open_diff": open_diff, "reopen_bar_diff": mbar_diff})
        montage_tiles += [
            ("信箱默认收信页", m0, f"全收左侧居中1/1 开页差={open_diff}"),
            ("点X关闭后重开", m_re, f"底栏像素差={mbar_diff}"),
        ]
        print(f"LIVE_FIX4 mail OK open_diff={open_diff} reopen_bar_diff={mbar_diff}", flush=True)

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
        "groups_total": 2,
        "forced_kill": forced_kill,
        "exit_code": process.returncode,
        "residual_dhsh_pids": sorted(residual),
        "established_tcp_at_end": tcp_end,
        "error": error,
        "results": results,
    }
    (out_dir / "acceptance_result.json").write_text(
        json.dumps(summary, ensure_ascii=False, indent=2), encoding="utf-8")

    tw, th, hh = 640, 480, 34
    cols = 2
    rows = (len(montage_tiles) + cols - 1) // cols
    canvas = Image.new("RGB", (cols * (tw + 10) + 10, rows * (th + hh + 10) + 10), (18, 22, 30))
    draw = ImageDraw.Draw(canvas)
    label_font = ImageFont.truetype("C:/Windows/Fonts/msyh.ttc", 15)
    for i, (title, img, sub) in enumerate(montage_tiles):
        x0 = 10 + (i % cols) * (tw + 10)
        y0 = 10 + (i // cols) * (th + hh + 10)
        draw.rectangle([x0, y0, x0 + tw, y0 + th + hh], outline=(90, 120, 160))
        draw.text((x0 + 5, y0 + 7), f"{title} | {sub}", fill=(240, 220, 120), font=label_font)
        canvas.paste(img.resize((tw, th), Image.Resampling.LANCZOS), (x0, y0 + hh))
    montage = out_dir / "live_fix4_montage.png"
    canvas.save(montage)

    print(json.dumps({k: summary[k] for k in (
        "groups_passed", "groups_total", "forced_kill", "exit_code",
        "residual_dhsh_pids", "established_tcp_at_end", "error")}, ensure_ascii=False))
    ok = (summary["groups_passed"] == 2 and summary["forced_kill"] is False
          and summary["exit_code"] == 0 and not residual and not tcp_end)
    return 0 if ok else 1


if __name__ == "__main__":
    raise SystemExit(main())
