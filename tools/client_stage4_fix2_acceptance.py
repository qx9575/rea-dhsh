#!/usr/bin/env python3
"""Offline physical-input acceptance for the 3 narrowed local UI groups.

Groups: palace (item 2 subset), task (item 9), ib_main3 (item 12 subset).
Launches real dhsh_client offline (never --online), clicks real toolbar and
in-panel buttons through the OS mouse queue, checks BatchPanel and BatchFix2State
logs and screenshot pixel diffs, saves before/after and switch screenshots into
--output-dir, and exits cleanly via WM_CLOSE with no residual dhsh_client and no
established TCP connection.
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
    parser.add_argument("--output-dir", default=".rea/phase4_fix2_evidence/live")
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
            if line.startswith("BatchFix2Item "):
                ev = parse_kv_lines([line], "BatchFix2Item")[0]
                items[ev["label"]] = (int(ev["cx"]), int(ev["cy"]), ev["vis"])
        return items

    def wait_state(offset: list[int], predicate, timeout: float = 8.0) -> dict:
        deadline = time.monotonic() + timeout
        seen = []
        while time.monotonic() < deadline:
            states = parse_kv_lines(read_log_lines(stdout_path, offset), "BatchFix2State")
            seen.extend(states)
            for st in states:
                if predicate(st):
                    return st
            time.sleep(0.08)
        raise TimeoutError(f"timed out waiting for BatchFix2State; seen={seen[-6:]}")

    try:
        client.wait_ready(timeout=150)
        offset = [0]
        read_log_lines(stdout_path, offset)
        time.sleep(0.3)

        def check_diff(a: Image.Image, b: Image.Image, min_px: int, label: str,
                       crop=None) -> int:
            if crop is not None:
                a, b = a.crop(crop), b.crop(crop)
            d = changed_pixels(a, b)
            if d < min_px:
                raise RuntimeError(f"{label}: pixel diff too small ({d} < {min_px})")
            return d

        # 1. palace (item 2)
        src = "ui/stargod/palace.scp"
        base_img = client.capture(out_dir / "live_palace_before_raw_window.png")
        click_toolbar_opener(client, "barwnd_toolbar_starpalace", None)
        opened = wait_event(stdout_path, offset, lambda e: e.get("action") == "open" and e.get("source") == src, timeout=15)["event"]
        time.sleep(0.4)
        img0 = client.capture(out_dir / "live_palace_default.png")
        check_diff(base_img, img0, 200, "palace open over desktop scene")
        items = all_items()
        client.click_logical(*items["palace_outer_2"][:2])
        wait_state(offset, lambda s: s.get("key") == "starpalace" and s.get("outer") == "2" and s.get("inner") == "0")
        time.sleep(0.25)
        img1 = client.capture(out_dir / "live_palace_outer2_switch.png")
        d1 = check_diff(img0, img1, 500, "palace outer2 switch")
        client.click_logical(*items["palace_outer_0"][:2])
        time.sleep(0.2)
        client.click_logical(*items["palace_inner_0_1"][:2])
        wait_state(offset, lambda s: s.get("key") == "starpalace" and s.get("outer") == "0" and s.get("inner") == "1")
        time.sleep(0.25)
        img2 = client.capture(out_dir / "live_palace_inner1_switch.png")
        d2 = check_diff(img1, img2, 500, "palace inner1 switch")
        client.click_logical(*tuple(int(v) for v in opened["close_pt"].split(",")))
        time.sleep(0.35)
        results.append({"group": "palace", "pass": True, "outer_switch_px": d1, "inner_switch_px": d2})
        montage_tiles += [("星宫图鉴 默认", img0, "title_0 星宫图鉴/右0顶0"), ("切右 tab_2", img1, f"像素差={d1}"), ("切顶部 tab_0_1", img2, f"像素差={d2}")]
        print(f"LIVE_3GROUP palace OK outer_diff={d1} inner_diff={d2}", flush=True)

        # 2. task (item 9)
        src = "ui/task/task_main.scp"
        base_img = client.capture(out_dir / "live_task_before_window.png")
        click_toolbar_opener(client, "barwnd_toolbar_task", None)
        opened = wait_event(stdout_path, offset, lambda e: e.get("action") == "open" and e.get("source") == src, timeout=15)["event"]
        time.sleep(0.4)
        img0 = client.capture(out_dir / "live_task_default.png")
        items = all_items()
        client.click_logical(*items["task_tab_2"][:2])
        wait_state(offset, lambda s: s.get("key") == "task" and s.get("selected") == "2")
        time.sleep(0.25)
        img1 = client.capture(out_dir / "live_task_switch_daily.png")
        d1 = check_diff(img0, img1, 30, "task switch daily", crop=(100, 35, 520, 90))
        client.click_logical(*tuple(int(v) for v in opened["close_pt"].split(",")))
        time.sleep(0.35)
        results.append({"group": "task", "pass": True, "switch_px": d1})
        montage_tiles += [("任务默认“当前”", img0, "HoverImage 默认高亮"), ("按下切到“日常”", img1, f"页签像素差={d1}")]
        print(f"LIVE_3GROUP task OK switch_diff={d1}", flush=True)

        # 3. shop (item 12 subset)
        src = "ui/ib/ib_main3.scp"
        base_img = client.capture(out_dir / "live_shop_before_window.png")
        click_toolbar_opener(client, "barwnd_toolbar_shop", None)
        opened = wait_event(stdout_path, offset, lambda e: e.get("action") == "open" and e.get("source") == src, timeout=15)["event"]
        time.sleep(0.4)
        img0 = client.capture(out_dir / "live_shop_default.png")
        check_diff(base_img, img0, 200, "shop open over scene")
        items = all_items()
        client.click_logical(*items["shop_tab2_0_1"][:2])
        wait_state(offset, lambda s: s.get("key") == "shop" and s.get("tab1") == "0" and s.get("tab2") == "1")
        time.sleep(0.25)
        img1 = client.capture(out_dir / "live_shop_tab2_switch.png")
        d1 = check_diff(img0, img1, 300, "shop tab2 big icon switch")
        items_now = all_items()
        left_label = "shop_tab3_1" if items_now.get("shop_tab3_1", (0, 0, "0"))[2] == "1" else "shop_tab3_0"
        client.click_logical(*items_now[left_label][:2])
        time.sleep(0.25)
        img_l = client.capture(out_dir / "live_shop_left_filter_switch.png")
        dl = check_diff(img1, img_l, 20, "shop left filter local switch", crop=(155, 148, 275, 300))
        client.click_logical(*items["shop_top_1"][:2])
        wait_state(offset, lambda s: s.get("key") == "shop" and s.get("tab1") == "1")
        time.sleep(0.25)
        img2 = client.capture(out_dir / "live_shop_vip_switch.png")
        d2 = check_diff(img_l, img2, 500, "shop VIP top switch")
        client.click_logical(*items["shop_top_2"][:2])
        wait_state(offset, lambda s: s.get("key") == "shop" and s.get("tab1") == "2")
        time.sleep(0.25)
        img3 = client.capture(out_dir / "live_shop_bind_switch.png")
        client.click_logical(*tuple(int(v) for v in opened["close_pt"].split(",")))
        time.sleep(0.35)
        results.append({"group": "shop", "pass": True, "tab2_px": d1, "left_px": dl, "vip_px": d2})
        montage_tiles += [("商店默认顶3=0", img0, "7大图标+左筛选+居中页号"), ("切 tab2 大图标", img1, f"像素差={d1}"), ("切顶部 VIP", img2, f"像素差={d2}"), ("切顶部 绑定元宝", img3, "tab2grp3 切换")]
        print(f"LIVE_3GROUP shop OK diffs tab2={d1} left={dl} vip={d2}", flush=True)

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

    tw, th, hh = 480, 360, 32
    cols = 3
    rows = (len(montage_tiles) + cols - 1) // cols
    canvas = Image.new("RGB", (cols * (tw + 10) + 10, rows * (th + hh + 10) + 10), (18, 22, 30))
    draw = ImageDraw.Draw(canvas)
    label_font = ImageFont.truetype("C:/Windows/Fonts/msyh.ttc", 14)
    for i, (title, img, sub) in enumerate(montage_tiles):
        x0 = 10 + (i % cols) * (tw + 10)
        y0 = 10 + (i // cols) * (th + hh + 10)
        draw.rectangle([x0, y0, x0 + tw, y0 + th + hh], outline=(90, 120, 160))
        draw.text((x0 + 5, y0 + 6), f"{title} | {sub}", fill=(240, 220, 120), font=label_font)
        canvas.paste(img.resize((tw, th), Image.Resampling.LANCZOS), (x0, y0 + hh))
    montage = out_dir / "live_three_groups_montage.png"
    canvas.save(montage)

    print(json.dumps({k: summary[k] for k in (
        "groups_passed", "groups_total", "forced_kill", "exit_code",
        "residual_dhsh_pids", "established_tcp_at_end", "error")}, ensure_ascii=False))
    ok = (summary["groups_passed"] == 3 and summary["forced_kill"] is False
          and summary["exit_code"] == 0 and not residual and not tcp_end)
    return 0 if ok else 1


if __name__ == "__main__":
    raise SystemExit(main())
