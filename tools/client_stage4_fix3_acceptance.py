#!/usr/bin/env python3
"""Offline physical-input acceptance for xingpan and magicstar local UI rules.

Launches real dhsh_client offline (never --online), opens magicstar and xingpan
via real toolbar clicks, clicks right tab / magicstar Tab buttons via OS mouse
queue, verifies BatchFix3State transitions and screenshot pixel diffs, closes via
in-panel close button, saves evidence into --output-dir, and exits cleanly via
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
    parser.add_argument("--output-dir", default=".rea/phase4_fix3_evidence/live")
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
            if line.startswith("BatchFix3Item "):
                ev = parse_kv_lines([line], "BatchFix3Item")[0]
                items[ev["label"]] = (int(ev["cx"]), int(ev["cy"]), ev["vis"])
        return items

    def wait_state(offset: list[int], predicate, timeout: float = 8.0) -> dict:
        deadline = time.monotonic() + timeout
        seen = []
        while time.monotonic() < deadline:
            states = parse_kv_lines(read_log_lines(stdout_path, offset), "BatchFix3State")
            seen.extend(states)
            for st in states:
                if predicate(st):
                    return st
            time.sleep(0.08)
        raise TimeoutError(f"timed out waiting for BatchFix3State; seen={seen[-6:]}")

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

        # 1. magicstar: default Tab0, click Tab1 and Tab3 (Tab3 has no SCP MESSAGE).
        ms_src = "ui/magicstar/main.scp"
        base_ms = client.capture(out_dir / "live_magicstar_before_window.png")
        click_toolbar_opener(client, "barwnd_toolbar_magic", None)
        opened_ms = wait_event(stdout_path, offset, lambda e: e.get("action") == "open" and e.get("source") == ms_src, timeout=15)["event"]
        time.sleep(0.4)
        ms0 = client.capture(out_dir / "live_magicstar_default.png")
        check_diff(base_ms, ms0, 200, "magicstar open over desktop scene")
        items = all_items()
        for k in range(4):
            if f"magicstar_tab_{k}" not in items:
                raise RuntimeError(f"missing BatchFix3Item magicstar_tab_{k}: {sorted(items)}")

        client.click_logical(*items["magicstar_tab_1"][:2])
        wait_state(offset, lambda s: s.get("key") == "magicstar" and s.get("tab") == "1")
        time.sleep(0.25)
        ms1 = client.capture(out_dir / "live_magicstar_tab1.png")
        d_ms1 = check_diff(ms0, ms1, 1000, "magicstar switch to Tab1")

        client.click_logical(*items["magicstar_tab_3"][:2])
        wait_state(offset, lambda s: s.get("key") == "magicstar" and s.get("tab") == "3")
        time.sleep(0.25)
        ms3 = client.capture(out_dir / "live_magicstar_tab3.png")
        d_ms3 = check_diff(ms1, ms3, 1000, "magicstar switch to Tab3 (no MESSAGE)")

        client.click_logical(*tuple(int(v) for v in opened_ms["close_pt"].split(",")))
        wait_event(stdout_path, offset, lambda e: e.get("action") == "close" and e.get("source") == ms_src, timeout=8)
        time.sleep(0.35)
        results.append({"group": "magicstar", "pass": True, "tab1_px": d_ms1, "tab3_px": d_ms3})
        montage_tiles += [
            ("魔星默认 Tab0 祭天祈神", ms0, "bg_1+title_1+供桌4蓝槽"),
            ("点 Tab1 魔星升阶", ms1, f"像素差={d_ms1}"),
            ("点 Tab3 重返天界", ms3, f"像素差={d_ms3}"),
        ]
        print(f"LIVE_FIX3 magicstar OK tab1_diff={d_ms1} tab3_diff={d_ms3}", flush=True)

        # 2. xingpan: default page 1 (xingpan+xingtu), switch to page 2 and page 3.
        xp_src = "ui/xingpan/xingpan.scp"
        base_xp = client.capture(out_dir / "live_xingpan_before_window.png")
        click_toolbar_opener(client, "barwnd_toolbar_starpalace", "barwnd_toolbar_xingpan")
        opened_xp = wait_event(stdout_path, offset, lambda e: e.get("action") == "open" and e.get("source") == xp_src, timeout=15)["event"]
        time.sleep(0.4)
        xp0 = client.capture(out_dir / "live_xingpan_default.png")
        check_diff(base_xp, xp0, 200, "xingpan open over desktop scene")
        items = all_items()
        for k in range(3):
            if f"xingpan_tab_{k}" not in items:
                raise RuntimeError(f"missing BatchFix3Item xingpan_tab_{k}: {sorted(items)}")

        client.click_logical(*items["xingpan_tab_1"][:2])
        wait_state(offset, lambda s: s.get("key") == "xingpan" and s.get("page") == "2")
        time.sleep(0.25)
        xp1 = client.capture(out_dir / "live_xingpan_xingyuan.png")
        d_xp1 = check_diff(xp0, xp1, 1000, "xingpan switch to page 2 xingyuan")

        client.click_logical(*items["xingpan_tab_2"][:2])
        wait_state(offset, lambda s: s.get("key") == "xingpan" and s.get("page") == "3")
        time.sleep(0.25)
        xp2 = client.capture(out_dir / "live_xingpan_tujian.png")
        d_xp2 = check_diff(xp1, xp2, 1000, "xingpan switch to page 3 tujian")

        client.click_logical(*tuple(int(v) for v in opened_xp["close_pt"].split(",")))
        wait_event(stdout_path, offset, lambda e: e.get("action") == "close" and e.get("source") == xp_src, timeout=8)
        time.sleep(0.35)
        results.append({"group": "xingpan", "pass": True, "page2_px": d_xp1, "page3_px": d_xp2})
        montage_tiles += [
            ("星盘默认页1", xp0, "星盘+星图+6锁/星源图鉴隐"),
            ("点右2 星源", xp1, f"像素差={d_xp1}"),
            ("点右3 图鉴", xp2, f"像素差={d_xp2}"),
        ]
        print(f"LIVE_FIX3 xingpan OK page2_diff={d_xp1} page3_diff={d_xp2}", flush=True)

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
    cols = 3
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
    montage = out_dir / "live_fix3_montage.png"
    canvas.save(montage)

    print(json.dumps({k: summary[k] for k in (
        "groups_passed", "groups_total", "forced_kill", "exit_code",
        "residual_dhsh_pids", "established_tcp_at_end", "error")}, ensure_ascii=False))
    ok = (summary["groups_passed"] == 2 and summary["forced_kill"] is False
          and summary["exit_code"] == 0 and not residual and not tcp_end)
    return 0 if ok else 1


if __name__ == "__main__":
    raise SystemExit(main())
