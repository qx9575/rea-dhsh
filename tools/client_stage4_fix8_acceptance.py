#!/usr/bin/env python3
"""Offline physical-input acceptance for FSStarLegend (Legend.scp) static preview."""

from __future__ import annotations

import argparse
import ctypes
import json
import numpy as np
from pathlib import Path
import subprocess
import time

from PIL import Image, ImageDraw, ImageFont

from client_stage4_batch1_popups import (
    PhysicalClient,
    click_toolbar_opener,
    parse_batch_events,
    read_log_lines,
    running_dhsh_pids,
    tcp_connections_for_pid,
    wait_event,
)

def diff_px(a: Image.Image, b: Image.Image) -> int:
    ba = np.asarray(a.convert("RGB"), dtype=np.int16)
    bb = np.asarray(b.convert("RGB"), dtype=np.int16)
    return int((np.abs(ba - bb).max(axis=2) > 0).sum())


SRC = "ui/stargod/Legend.scp"


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--client", default="client/build/Release/dhsh_client.exe")
    parser.add_argument("--shdata", default=r"F:\tools\dhsh\shdata")
    parser.add_argument("--cache", default="client/build/map-cache")
    parser.add_argument("--output-dir", default=".rea/phase4_fix8_evidence/live")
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
    tcp_end: list[str] = []
    d_open = d_lines = d_toggle_back = reopen_diff = close_px = 0
    rx = ry = 0

    try:
        client.wait_ready(timeout=150)
        offset = [0]
        read_log_lines(stdout_path, offset)
        time.sleep(0.3)

        def open_legend() -> dict:
            pos = len(stdout_path.read_bytes())
            click_toolbar_opener(client, "barwnd_toolbar_starpalace", "barwnd_toolbar_starlegend")
            ev = wait_event(stdout_path, [pos], lambda e: e.get("action") == "open"
                            and e.get("source") == SRC, timeout=12.0)["event"]
            time.sleep(0.35)
            return ev

        def legend_items() -> dict[str, tuple[int, int]]:
            out = {}
            for line in stdout_path.read_bytes().decode("utf-8", errors="replace").splitlines():
                if line.startswith("BatchLegendItem ") and " label=" in line:
                    kv = {}
                    for tok in line.split()[1:]:
                        if "=" in tok:
                            k, v = tok.split("=", 1)
                            kv[k] = v
                    out[kv["label"]] = (int(kv["cx"]), int(kv["cy"]))
            return out

        def wait_mask(want: str, start_pos: int, timeout: float = 8.0) -> None:
            deadline = time.monotonic() + timeout
            local_off = [start_pos]
            while time.monotonic() < deadline:
                for line in read_log_lines(stdout_path, local_off):
                    if line.startswith("BatchLegendState ") and f"mask={want}" in line.split():
                        return
                time.sleep(0.08)
            raise TimeoutError(f"timed out waiting BatchLegendState mask={want}")

        before = client.capture(out_dir / "live_legend_before.png")
        open_ev = open_legend()
        cx_s, cy_s = open_ev["close_pt"].split(",")
        close_pt = (int(cx_s), int(cy_s))
        rx, ry = close_pt[0] - 461, close_pt[1] - 15
        print(f"LIVE_FIX8 open root=({rx},{ry}) close_pt={close_pt}", flush=True)
        client.move_logical(399, 4, settle=0.15)
        u0 = client.capture(out_dir / "live_legend_default.png")
        d_open = diff_px(before.crop((rx, ry, rx + 480, ry + 352)),
                                u0.crop((rx, ry, rx + 480, ry + 352)))
        if d_open < 40000:
            raise RuntimeError(f"legend open pixel diff too small: {d_open}")
        items = legend_items()
        for k in ("legend_phase_0", "legend_phase_1", "legend_phase_2"):
            if k not in items:
                raise RuntimeError(f"missing BatchLegendItem {k}")
        results.append({"group": "open_default_native_legend_bg_stars", "pass": True, "open_px": d_open})
        print(f"LIVE_FIX8 default OK open_px={d_open} items={items}", flush=True)

        # Local phase preview: click phase 0 -> mask=1, phase 1 -> mask=3, then toggle back -> 0
        inner_box = (rx + 30, ry + 45, rx + 360, ry + 300)
        pos = len(stdout_path.read_bytes())
        client.click_logical(*items["legend_phase_0"])
        wait_mask("1", pos)
        pos = len(stdout_path.read_bytes())
        client.click_logical(*items["legend_phase_1"])
        wait_mask("3", pos)
        client.move_logical(399, 4, settle=0.15)
        time.sleep(0.2)
        pl_img = client.capture(out_dir / "live_legend_phase_lines.png")
        d_lines = diff_px(u0.crop(inner_box), pl_img.crop(inner_box))
        if d_lines < 800:
            raise RuntimeError(f"phase line preview diff too small: {d_lines}")

        pos = len(stdout_path.read_bytes())
        client.click_logical(*items["legend_phase_1"])
        wait_mask("1", pos)
        pos = len(stdout_path.read_bytes())
        client.click_logical(*items["legend_phase_0"])
        wait_mask("0", pos)
        client.move_logical(399, 4, settle=0.15)
        time.sleep(0.2)
        back_img = client.capture(out_dir / "live_legend_toggle_back.png")
        d_toggle_back = diff_px(u0.crop(inner_box), back_img.crop(inner_box))
        if d_toggle_back > 50:
            raise RuntimeError(f"toggle back to mask=0 did not restore default interior: diff={d_toggle_back}")
        results.append({"group": "phase_click_lines_preview_and_toggle_back", "pass": True,
                        "lines_px": d_lines, "toggle_back_px": d_toggle_back})
        print(f"LIVE_FIX8 lines OK lines_px={d_lines} back_px={d_toggle_back}", flush=True)

        # Leave non-default (phase 2 active), internal close, toolbar reopen -> default mask=0
        pos = len(stdout_path.read_bytes())
        client.click_logical(*items["legend_phase_2"])
        wait_mask("4", pos)
        client.move_logical(399, 4, settle=0.15)
        pos = len(stdout_path.read_bytes())
        client.click_logical(*close_pt)
        ev_close = wait_event(stdout_path, [pos], lambda e: e.get("action") == "close"
                              and e.get("source") == SRC, timeout=8.0)["event"]
        time.sleep(0.3)
        closed_img = client.capture(out_dir / "live_legend_after_internal_close.png")
        close_px = diff_px(pl_img.crop(inner_box), closed_img.crop(inner_box))
        if close_px < 20000:
            raise RuntimeError(f"internal close did not hide legend window (close_px={close_px}, ev={ev_close})")

        pos = len(stdout_path.read_bytes())
        re_ev = open_legend()
        wait_mask("0", pos)
        client.move_logical(399, 4, settle=0.15)
        time.sleep(0.2)
        re_img = client.capture(out_dir / "live_legend_reopen_default.png")
        reopen_diff = diff_px(u0.crop(inner_box), re_img.crop(inner_box))
        if reopen_diff > 50:
            raise RuntimeError(f"reopen default interior mismatch: diff={reopen_diff}")
        results.append({"group": "internal_close_and_toolbar_reopen_default", "pass": True,
                        "close_px": close_px, "reopen_diff": reopen_diff})
        print(f"LIVE_FIX8 close+reopen OK close_px={close_px} reopen_diff={reopen_diff}", flush=True)

        # Toggle off cleanly via toolbar while open.
        pos = len(stdout_path.read_bytes())
        click_toolbar_opener(client, "barwnd_toolbar_starpalace", "barwnd_toolbar_starlegend")
        wait_event(stdout_path, [pos], lambda e: e.get("action") == "close"
                   and e.get("source") == SRC, timeout=8.0)
        time.sleep(0.3)
        tcp_end = tcp_connections_for_pid(process.pid)
        if tcp_end:
            raise RuntimeError(f"established TCP connections detected: {tcp_end}")
    except Exception as exc:  # noqa: BLE001
        import traceback
        error = traceback.format_exc()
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

    tiles = []
    for fn, title, sub in [
        ("live_legend_default.png", "默认静态预览（破军星 LegendBG0）", f"7 蓝星顶点对齐 开页差={d_open}"),
        ("live_legend_phase_lines.png", "本地点击相位 0/1（连线与彩珠预览）", f"原生 PhaseLine/Phase40 差={d_lines}"),
        ("live_legend_toggle_back.png", "再次点击切回全部蓝星 mask=0", f"回默认内区差={d_toggle_back}"),
        ("live_legend_after_internal_close.png", "内部关闭按钮关闭窗口", f"关窗差={close_px}"),
        ("live_legend_reopen_default.png", "工具栏重开恢复默认预览", f"重开内区差={reopen_diff}"),
        ("live_legend_before.png", "打开前桌面参照", "离线物理鼠标队列验收"),
    ]:
        p = out_dir / fn
        if p.exists():
            im = Image.open(p).convert("RGB")
            crop = im.crop((rx - 6, ry - 6, rx + 486, ry + 358)) if fn != "live_legend_before.png" else im.crop((max(0, rx - 40), max(0, ry - 30), max(0, rx - 40) + 492, max(0, ry - 30) + 364))
            tiles.append((title, crop, sub))

    tw, th, hh = 492, 364, 36
    cols = 3
    rows = (len(tiles) + cols - 1) // cols
    canvas = Image.new("RGB", (cols * (tw + 10) + 10, rows * (th + hh + 10) + 10), (18, 22, 30))
    draw = ImageDraw.Draw(canvas)
    label_font = ImageFont.truetype("C:/Windows/Fonts/msyh.ttc", 14)
    for i, (title, img, sub) in enumerate(tiles):
        x0 = 10 + (i % cols) * (tw + 10)
        y0 = 10 + (i // cols) * (th + hh + 10)
        draw.rectangle([x0, y0, x0 + tw, y0 + th + hh], outline=(90, 120, 160))
        draw.text((x0 + 4, y0 + 9), f"{title} | {sub}", fill=(240, 220, 120), font=label_font)
        canvas.paste(img, (x0, y0 + hh))
    canvas.save(out_dir / "live_legend_montage.png")

    print(json.dumps({k: summary[k] for k in (
        "groups_passed", "groups_total", "forced_kill", "exit_code",
        "residual_dhsh_pids", "established_tcp_at_end", "error")}, ensure_ascii=False))
    ok = (summary["groups_passed"] == 3 and summary["forced_kill"] is False
          and summary["exit_code"] == 0 and not residual and not tcp_end)
    return 0 if ok else 1


if __name__ == "__main__":
    raise SystemExit(main())
