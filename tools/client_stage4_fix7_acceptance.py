#!/usr/bin/env python3
"""Offline physical-input acceptance for team local preview mapping.

Launches real dhsh_client offline (never --online), opens team via the real main
toolbar team button (slot 5, x=607), verifies default ungrouped teamlist_map (3
bottom buttons, never team_worldteam), clicks 创建队伍 to switch locally to grouped
teamlist_captain, clicks 附近玩家/队伍成员 tabs and 解散队伍, tests internal close
and toolbar reopen/reset, saves evidence into --output-dir, and exits via WM_CLOSE
with no residual dhsh_client and no established TCP connection.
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
    parser.add_argument("--output-dir", default=".rea/phase4_fix7_evidence/live")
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
    d_open = d_create = d_tab_near = d_disband = 0
    back_member_diff = reopen_diff = 0

    try:
        client.wait_ready(timeout=150)
        offset = [0]
        read_log_lines(stdout_path, offset)
        time.sleep(0.3)

        def click_team_toolbar() -> None:
            client.focus()
            client.move_logical(399, 4, settle=0.15)
            client.move_logical(607, 584, settle=0.3)
            client.press_left()
            client.move_logical(399, 4, settle=0.2)

        def all_items() -> dict[str, tuple[int, int]]:
            out = {}
            for line in stdout_path.read_bytes().decode("utf-8", errors="replace").splitlines():
                if line.startswith("BatchTeamItem "):
                    ev = parse_kv_lines([line], "BatchTeamItem")[0]
                    out[ev["label"]] = (int(ev["cx"]), int(ev["cy"]))
            return out

        def wait_team_state(want_state: str, want_tab: str | None, start_pos: int, timeout: float = 8.0) -> dict:
            deadline = time.monotonic() + timeout
            local_off = [start_pos]
            while time.monotonic() < deadline:
                for s in parse_kv_lines(read_log_lines(stdout_path, local_off), "BatchTeamState"):
                    if s.get("state") == want_state and (want_tab is None or s.get("tab") == want_tab):
                        return s
                time.sleep(0.08)
            raise TimeoutError(f"timed out waiting BatchTeamState state={want_state} tab={want_tab}")

        base_img = client.capture(out_dir / "live_team_before_window.png")
        pos = len(stdout_path.read_bytes())
        click_team_toolbar()
        wait_team_state("ungrouped", "0", pos)
        time.sleep(0.3)
        u0 = client.capture(out_dir / "live_team_ungrouped.png")
        d_open = changed_pixels(base_img, u0)
        if d_open < 5000:
            raise RuntimeError(f"team ungrouped open diff too small: {d_open}")
        items = all_items()
        for k in ("map_create", "map_apply", "map_invite", "map_close"):
            if k not in items:
                raise RuntimeError(f"missing map item {k}")

        # 1. Default ungrouped + local create -> grouped member page (tab=1)
        pos = len(stdout_path.read_bytes())
        client.click_logical(*items["map_create"])
        wait_team_state("grouped", "1", pos)
        client.move_logical(399, 4, settle=0.15)
        time.sleep(0.2)
        gm0 = client.capture(out_dir / "live_team_grouped_member.png")
        d_create = changed_pixels(u0, gm0)
        if d_create < 5000:
            raise RuntimeError(f"create-to-grouped diff too small: {d_create}")
        results.append({"group": "ungrouped_default_and_create_grouped", "pass": True, "open_px": d_open, "create_px": d_create})
        print(f"LIVE_FIX7 ungrouped+create OK open_px={d_open} create_px={d_create}", flush=True)

        # 2. Two tabs: 附近玩家 (tab=0) then 队伍成员 (tab=1)
        items = all_items()
        for k in ("cap_tab_nearby", "cap_tab_member", "cap_disband", "cap_close"):
            if k not in items:
                raise RuntimeError(f"missing captain item {k}")
        pos = len(stdout_path.read_bytes())
        client.click_logical(*items["cap_tab_nearby"])
        wait_team_state("grouped", "0", pos)
        client.move_logical(399, 4, settle=0.15)
        time.sleep(0.2)
        near_img = client.capture(out_dir / "live_team_tab_nearby.png")
        d_tab_near = changed_pixels(gm0, near_img)
        if d_tab_near < 5000:
            raise RuntimeError(f"switch to nearby tab diff too small: {d_tab_near}")

        pos = len(stdout_path.read_bytes())
        client.click_logical(*items["cap_tab_member"])
        wait_team_state("grouped", "1", pos)
        client.move_logical(399, 4, settle=0.15)
        time.sleep(0.2)
        back_member = client.capture(out_dir / "live_team_tab_back_member.png")
        back_member_diff = changed_pixels(gm0.crop((230, 115, 625, 515)), back_member.crop((230, 115, 625, 515)))
        if back_member_diff > 100:
            raise RuntimeError(f"return to member tab pixel diff too high: {back_member_diff}")
        results.append({"group": "tab_switch_player_and_member", "pass": True,
                        "nearby_px": d_tab_near, "back_member_px": back_member_diff})
        print(f"LIVE_FIX7 tabs OK near_px={d_tab_near} back_px={back_member_diff}", flush=True)

        # 3. Local disband back to ungrouped default
        pos = len(stdout_path.read_bytes())
        client.click_logical(*items["cap_disband"])
        wait_team_state("ungrouped", "0", pos)
        client.move_logical(399, 4, settle=0.15)
        time.sleep(0.2)
        dis_img = client.capture(out_dir / "live_team_disband_ungrouped.png")
        d_disband = changed_pixels(gm0, dis_img)
        dis_back_diff = changed_pixels(u0.crop((180, 50, 545, 470)), dis_img.crop((180, 50, 545, 470)))
        if d_disband < 5000 or dis_back_diff > 100:
            raise RuntimeError(f"disband back to ungrouped mismatch: diff_from_grouped={d_disband} diff_from_orig_ung={dis_back_diff}")
        results.append({"group": "local_disband_restores_ungrouped", "pass": True, "disband_px": d_disband, "match_orig_px": dis_back_diff})
        print(f"LIVE_FIX7 disband OK diff={d_disband} back_diff={dis_back_diff}", flush=True)

        # 4. Re-enter grouped, internal close (cap_close), toolbar reopen -> default ungrouped
        pos = len(stdout_path.read_bytes())
        client.click_logical(*items["map_create"])
        wait_team_state("grouped", "1", pos)
        time.sleep(0.3)
        pos = len(stdout_path.read_bytes())
        client.click_logical(*items["cap_close"])
        time.sleep(0.5)
        after_close = client.capture(out_dir / "live_team_after_internal_close.png")
        close_px = changed_pixels(gm0, after_close)
        if close_px < 5000:
            raise RuntimeError(f"captain internal close did not hide window (diff={close_px})")

        pos = len(stdout_path.read_bytes())
        click_team_toolbar()
        wait_team_state("ungrouped", "0", pos)
        time.sleep(0.3)
        re_img = client.capture(out_dir / "live_team_reopen_default.png")
        reopen_diff = changed_pixels(u0.crop((165, 45, 545, 465)), re_img.crop((165, 45, 545, 465)))
        if reopen_diff > 100:
            raise RuntimeError(f"toolbar reopen did not restore ungrouped default: diff={reopen_diff}")
        results.append({"group": "internal_close_and_toolbar_reopen", "pass": True,
                        "close_px": close_px, "reopen_diff": reopen_diff})
        print(f"LIVE_FIX7 close+reopen OK close_px={close_px} reopen_diff={reopen_diff}", flush=True)

        # Leave clean: toggle off via toolbar while open and verify no established TCP
        pos = len(stdout_path.read_bytes())
        click_team_toolbar()
        wait_team_state("closed", None, pos)
        time.sleep(0.2)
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
        "groups_total": 4,
        "forced_kill": forced_kill,
        "exit_code": process.returncode,
        "residual_dhsh_pids": sorted(residual),
        "established_tcp_at_end": tcp_end,
        "error": error,
        "results": results,
    }
    (out_dir / "acceptance_result.json").write_text(
        json.dumps(summary, ensure_ascii=False, indent=2), encoding="utf-8")

    all_it = all_items()
    map_rx, map_ry = all_it["map_close"][0] - 323, all_it["map_close"][1] - 15
    cap_rx, cap_ry = all_it["cap_close"][0] - 323, all_it["cap_close"][1] - 15
    tiles = []
    for fn, title, sub, (rx, ry) in [
        ("live_team_ungrouped.png", "默认未组队 teamlist_map", f"3底钮 开页差={d_open}", (map_rx, map_ry)),
        ("live_team_grouped_member.png", "本地建队 -> 已组队成员页", f"差={d_create}", (cap_rx, cap_ry)),
        ("live_team_tab_nearby.png", "点 附近玩家 页签", f"OnShowPlayerList 差={d_tab_near}", (cap_rx, cap_ry)),
        ("live_team_tab_back_member.png", "点 队伍成员 页签", f"OnShowTeamInfo 差={back_member_diff}", (cap_rx, cap_ry)),
        ("live_team_disband_ungrouped.png", "点 解散队伍 回未组队", f"差={d_disband}", (map_rx, map_ry)),
        ("live_team_reopen_default.png", "内部关闭后工具栏重开", f"回默认未组队 差={reopen_diff}", (map_rx, map_ry)),
    ]:
        p = out_dir / fn
        if p.exists():
            im = Image.open(p).convert("RGB")
            tiles.append((title, im.crop((rx - 10, ry - 8, rx + 358, ry + 412)), sub))

    tw, th, hh = 360, 412, 34
    cols = 3
    rows = (len(tiles) + cols - 1) // cols
    canvas = Image.new("RGB", (cols * (tw + 10) + 10, rows * (th + hh + 10) + 10), (18, 22, 30))
    draw = ImageDraw.Draw(canvas)
    label_font = ImageFont.truetype("C:/Windows/Fonts/msyh.ttc", 14)
    for i, (title, img, sub) in enumerate(tiles):
        x0 = 10 + (i % cols) * (tw + 10)
        y0 = 10 + (i // cols) * (th + hh + 10)
        draw.rectangle([x0, y0, x0 + tw, y0 + th + hh], outline=(90, 120, 160))
        draw.text((x0 + 4, y0 + 8), f"{title} | {sub}", fill=(240, 220, 120), font=label_font)
        canvas.paste(img.resize((tw, th), Image.Resampling.LANCZOS), (x0, y0 + hh))
    canvas.save(out_dir / "live_fix7_montage.png")

    print(json.dumps({k: summary[k] for k in (
        "groups_passed", "groups_total", "forced_kill", "exit_code",
        "residual_dhsh_pids", "established_tcp_at_end", "error")}, ensure_ascii=False))
    ok = (summary["groups_passed"] == 4 and summary["forced_kill"] is False
          and summary["exit_code"] == 0 and not residual and not tcp_end)
    return 0 if ok else 1


if __name__ == "__main__":
    raise SystemExit(main())
