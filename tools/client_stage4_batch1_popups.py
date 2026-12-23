#!/usr/bin/env python3
"""Offline physical-input acceptance for the 12 stage-4 batch-1 toolbar popups.

Launches the real dhsh_client (never --online), clicks real toolbar buttons and
submenu entries through the OS input queue, verifies MainPanelHost log evidence,
clicks each panel's internal close button and reopens/closes it again, saves
per-window screenshots plus a montage under the chosen output directory, and
closes the client cleanly via WM_CLOSE with no leftover process.
"""

from __future__ import annotations

import argparse
import ctypes
from ctypes import wintypes
import json
from pathlib import Path
import re
import subprocess
import time

from PIL import Image, ImageDraw, ImageGrab


TITLE_RE = re.compile(r"camera=(-?\d+),(-?\d+)")


class PhysicalClient:
    def __init__(self, process: subprocess.Popen, stdout_path: Path):
        self.process = process
        self.stdout_path = stdout_path
        self.hwnd = None
        self.user32 = ctypes.WinDLL("user32", use_last_error=True)
        self.enum_proc = ctypes.WINFUNCTYPE(
            wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)
        self.user32.EnumWindows.argtypes = [self.enum_proc, wintypes.LPARAM]
        self.user32.EnumWindows.restype = wintypes.BOOL
        self.user32.GetWindowThreadProcessId.argtypes = [
            wintypes.HWND, ctypes.POINTER(wintypes.DWORD)]
        self.user32.GetWindowThreadProcessId.restype = wintypes.DWORD
        self.user32.IsWindowVisible.argtypes = [wintypes.HWND]
        self.user32.IsWindowVisible.restype = wintypes.BOOL
        self.user32.GetWindowTextW.argtypes = [
            wintypes.HWND, wintypes.LPWSTR, ctypes.c_int]
        self.user32.GetWindowTextW.restype = wintypes.BOOL
        self.user32.GetClientRect.argtypes = [
            wintypes.HWND, ctypes.POINTER(wintypes.RECT)]
        self.user32.GetClientRect.restype = wintypes.BOOL
        self.user32.ClientToScreen.argtypes = [
            wintypes.HWND, ctypes.POINTER(wintypes.POINT)]
        self.user32.ClientToScreen.restype = wintypes.BOOL
        self.user32.SetForegroundWindow.argtypes = [wintypes.HWND]
        self.user32.SetForegroundWindow.restype = wintypes.BOOL
        self.user32.BringWindowToTop.argtypes = [wintypes.HWND]
        self.user32.BringWindowToTop.restype = wintypes.BOOL
        self.user32.ShowWindow.argtypes = [wintypes.HWND, ctypes.c_int]
        self.user32.ShowWindow.restype = wintypes.BOOL
        self.user32.SetCursorPos.argtypes = [ctypes.c_int, ctypes.c_int]
        self.user32.SetCursorPos.restype = wintypes.BOOL
        self.user32.PostMessageW.argtypes = [
            wintypes.HWND, wintypes.UINT, wintypes.WPARAM, wintypes.LPARAM]
        self.user32.PostMessageW.restype = wintypes.BOOL
        self.user32.SetWindowPos.argtypes = [wintypes.HWND, wintypes.HWND,
            ctypes.c_int, ctypes.c_int, ctypes.c_int, ctypes.c_int, wintypes.UINT]
        self.user32.SetWindowPos.restype = wintypes.BOOL
        self.user32.WindowFromPoint.argtypes = [wintypes.POINT]
        self.user32.WindowFromPoint.restype = wintypes.HWND
        self.user32.GetCursorPos.argtypes = [ctypes.POINTER(wintypes.POINT)]
        self.user32.mouse_event.argtypes = [
            wintypes.DWORD, wintypes.DWORD, wintypes.DWORD,
            wintypes.DWORD, ctypes.c_void_p]

    def find_hwnd(self) -> None:
        def visit(hwnd, _):
            pid = wintypes.DWORD()
            self.user32.GetWindowThreadProcessId(hwnd, ctypes.byref(pid))
            if pid.value == self.process.pid and self.user32.IsWindowVisible(hwnd):
                buf = ctypes.create_unicode_buffer(512)
                self.user32.GetWindowTextW(hwnd, buf, len(buf))
                if buf.value.startswith("dhsh_client") and TITLE_RE.search(buf.value):
                    self.hwnd = hwnd
                    return False
            return True
        self.user32.EnumWindows(self.enum_proc(visit), 0)

    def wait_ready(self, timeout: float = 120.0) -> None:
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            if self.process.poll() is not None:
                raise RuntimeError(f"client exited early with {self.process.returncode}")
            self.find_hwnd()
            if self.hwnd is not None:
                # Place client at (40,40) and set temporary TOPMOST so desktop
                # Chrome/other windows never cover toolbar points. Window exits
                # at the end of this script so no persistent topmost state remains.
                self.user32.SetWindowPos(self.hwnd, wintypes.HWND(-1), 40, 40, 0, 0, 0x0001)
                self.focus()
                time.sleep(2.0)
                return
            time.sleep(0.2)
        raise RuntimeError("client window with camera title did not appear in time")

    def focus(self) -> None:
        self.user32.ShowWindow(self.hwnd, 9)
        self.user32.BringWindowToTop(self.hwnd)
        self.user32.SetForegroundWindow(self.hwnd)

    def client_point(self, logical_x: int, logical_y: int) -> wintypes.POINT:
        rect = wintypes.RECT()
        if not self.user32.GetClientRect(self.hwnd, ctypes.byref(rect)):
            raise ctypes.WinError(ctypes.get_last_error())
        width, height = rect.right - rect.left, rect.bottom - rect.top
        if width * 600 > height * 800:
            logical_height = height
            logical_width = height * 800 // 600
            offset_x, offset_y = (width - logical_width) // 2, 0
        else:
            logical_width = width
            logical_height = width * 600 // 800
            offset_x, offset_y = 0, (height - logical_height) // 2
        point = wintypes.POINT(
            offset_x + round(logical_x * logical_width / 800),
            offset_y + round(logical_y * logical_height / 600))
        if not self.user32.ClientToScreen(self.hwnd, ctypes.byref(point)):
            raise ctypes.WinError(ctypes.get_last_error())
        return point

    def move_logical(self, x: int, y: int, settle: float = 0.08) -> None:
        point = self.client_point(x, y)
        for _ in range(10):
            if self.user32.SetCursorPos(point.x, point.y):
                break
            time.sleep(0.05)
        else:
            raise RuntimeError(f"SetCursorPos failed for logical {x},{y}")
        time.sleep(settle)
        pt_now = wintypes.POINT()
        self.user32.GetCursorPos(ctypes.byref(pt_now))
        owner = self.user32.WindowFromPoint(wintypes.POINT(point.x, point.y))
        if (pt_now.x != point.x or pt_now.y != point.y) or owner != self.hwnd:
            # Retry once if an external actor nudged cursor or focus raced.
            self.user32.SetWindowPos(self.hwnd, wintypes.HWND(-1), 40, 40, 0, 0, 0x0001)
            self.focus()
            self.user32.SetCursorPos(point.x, point.y)
            time.sleep(0.05)
            self.user32.GetCursorPos(ctypes.byref(pt_now))
            owner = self.user32.WindowFromPoint(wintypes.POINT(point.x, point.y))
            if owner != self.hwnd:
                raise RuntimeError(f"target logical ({x},{y}) screen ({point.x},{point.y}) not owned by client (owner={owner})");

    def press_left(self) -> None:
        self.user32.mouse_event(0x0002, 0, 0, 0, 0)
        time.sleep(0.07)
        self.user32.mouse_event(0x0004, 0, 0, 0, 0)
        time.sleep(0.2)

    def click_logical(self, x: int, y: int) -> None:
        self.focus()
        self.move_logical(x, y, settle=0.2)
        self.press_left()

    def capture(self, path: Path) -> Image.Image:
        top_left = self.client_point(0, 0)
        bottom_right = self.client_point(800, 600)
        box = (top_left.x, top_left.y, bottom_right.x, bottom_right.y)
        img = ImageGrab.grab(bbox=box, all_screens=True).convert("RGB")
        img.save(path)
        return img.resize((800, 600), Image.Resampling.NEAREST)


def read_log_lines(path: Path, offset: list[int]) -> list[str]:
    raw = path.read_bytes()
    start = offset[0]
    if len(raw) <= start:
        return []
    chunk = raw[start:]
    end = chunk.rfind(b"\n")
    if end < 0:
        return []
    complete = chunk[:end + 1]
    offset[0] = start + end + 1
    return complete.decode("utf-8", errors="replace").splitlines()


def parse_batch_events(lines: list[str]) -> list[dict]:
    events = []
    for line in lines:
        if not line.startswith("BatchPanel "):
            continue
        parts = line.split()
        ev = {}
        for part in parts[2:]:
            if "=" in part:
                k, v = part.split("=", 1)
                ev[k] = v
        ev["action"] = parts[1]
        events.append(ev)
    return events


def wait_event(stdout_path: Path, offset: list[int], predicate, timeout: float = 12.0) -> dict:
    deadline = time.monotonic() + timeout
    matched = []
    while time.monotonic() < deadline:
        lines = read_log_lines(stdout_path, offset)
        for ev in parse_batch_events(lines):
            matched.append(ev)
            if predicate(ev):
                return {"event": ev, "seen": matched}
        time.sleep(0.1)
    raise TimeoutError(f"timed out waiting for BatchPanel log event; recent={matched[-8:]}")


def tcp_connections_for_pid(pid: int) -> list[str]:
    out = subprocess.run(["netstat", "-ano", "-p", "tcp"], capture_output=True,
                         text=True, timeout=20).stdout
    lines = []
    for line in out.splitlines():
        cols = line.split()
        if len(cols) >= 5 and cols[-1] == str(pid) and cols[3] == "ESTABLISHED":
            lines.append(line.strip())
    return lines


def running_dhsh_pids() -> set[int]:
    out = subprocess.run(["tasklist", "/FI", "IMAGENAME eq dhsh_client.exe", "/FO", "CSV", "/NH"],
                         capture_output=True, text=True, timeout=20).stdout
    pids = set()
    for line in out.splitlines():
        parts = [p.strip('"') for p in line.split('","')]
        if len(parts) >= 2 and parts[0].lower() == "dhsh_client.exe" and parts[1].isdigit():
            pids.add(int(parts[1]))
    return pids


def changed_pixels(a: Image.Image, b: Image.Image) -> int:
    ba, bb = a.tobytes(), b.tobytes()
    count = 0
    for i in range(0, len(ba), 4):
        if ba[i] != bb[i] or ba[i + 1] != bb[i + 1] or ba[i + 2] != bb[i + 2]:
            count += 1
    return count


# Toolbar geometry from MainToolbarHost.cpp: kOriginX=437, kSlotW=31, kToolbarWndY=568.
MAIN_SLOTS = {
    "barwnd_toolbar_starpalace": 2,
    "barwnd_toolbar_magic": 4,
    "barwnd_toolbar_task": 6,
    "barwnd_toolbar_clan": 7,
    "barwnd_toolbar_friend": 8,
    "barwnd_toolbar_shop": 9,
    "barwnd_toolbar_mail": 10,
}
SUBMENU_K = {
    "barwnd_toolbar_dailytask": 0,
    "barwnd_toolbar_starlegend": 0,
    "barwnd_toolbar_stargod": 1,
    "barwnd_toolbar_starmoon": 2,
    "barwnd_toolbar_xingpan": 3,
}


def click_toolbar_opener(client: PhysicalClient, main_control: str, sub_control: str | None) -> None:
    slot = MAIN_SLOTS[main_control]
    main_x = 437 + slot * 31 + 15
    client.focus()
    # Reset any prior hover state away from toolbar first.
    client.move_logical(399, 4, settle=0.15)
    client.move_logical(main_x, 584, settle=0.35)
    if sub_control is None:
        client.press_left()
        client.move_logical(399, 4, settle=0.2)
        return
    k = SUBMENU_K[sub_control]
    child_y = (528 - 40 * k) + 16
    # Walk straight up inside parent/child union so hover submenu stays open.
    for step in (1, 2, 3):
        y = round(584 + (child_y - 584) * step / 3)
        client.move_logical(main_x, y, settle=0.1)
    client.move_logical(main_x, child_y, settle=0.2)
    client.press_left()
    client.move_logical(399, 4, settle=0.2)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--client", default="client/build/Release/dhsh_client.exe")
    parser.add_argument("--shdata", default=r"F:\tools\dhsh\shdata")
    parser.add_argument("--cache", default="client/build/map-cache")
    parser.add_argument("--output-dir", default=".rea/phase4_batch1")
    args = parser.parse_args()

    ctypes.WinDLL("user32").SetProcessDPIAware()
    out_dir = Path(args.output_dir).resolve()
    out_dir.mkdir(parents=True, exist_ok=True)
    stdout_path = out_dir / "client_stdout.log"
    client_log_path = out_dir / "client_offline.log"
    client_exe = Path(args.client).resolve()

    specs = [
        {"key": "task", "label": "任务 task_main", "source": "ui/task/task_main.scp",
         "main": "barwnd_toolbar_task", "sub": None},
        {"key": "dailytask", "label": "今日任务 dailytask_main (root task_main)", "source": "ui/task/dailytask_main.scp",
         "main": "barwnd_toolbar_task", "sub": "barwnd_toolbar_dailytask"},
        {"key": "clan", "label": "家族 clanmain (FSM_MOUSE_UP close)", "source": "ui/clan/clanmain.scp",
         "main": "barwnd_toolbar_clan", "sub": None},
        {"key": "friend", "label": "好友 friend (Friend_sub_close)", "source": "ui/friend/friend.scp",
         "main": "barwnd_toolbar_friend", "sub": None},
        {"key": "mail", "label": "信箱 mail_main (receive)", "source": "ui/mail/mail_main.scp",
         "main": "barwnd_toolbar_mail", "sub": None},
        {"key": "shop", "label": "元宝商店 ib_main3", "source": "ui/ib/ib_main3.scp",
         "main": "barwnd_toolbar_shop", "sub": None},
        {"key": "magicstar", "label": "魔星 magicstar/main", "source": "ui/magicstar/main.scp",
         "main": "barwnd_toolbar_magic", "sub": None},
        {"key": "starpalace", "label": "星宫主钮 palace (unnamed close)", "source": "ui/stargod/palace.scp",
         "main": "barwnd_toolbar_starpalace", "sub": None},
        {"key": "starlegend", "label": "星宿 Legend (unnamed close)", "source": "ui/stargod/Legend.scp",
         "main": "barwnd_toolbar_starpalace", "sub": "barwnd_toolbar_starlegend"},
        {"key": "stargod", "label": "星神 Main", "source": "ui/stargod/Main.scp",
         "main": "barwnd_toolbar_starpalace", "sub": "barwnd_toolbar_stargod"},
        {"key": "starmoon", "label": "星主 starMoonMain", "source": "ui/stargod/starmoon/starMoonMain.scp",
         "main": "barwnd_toolbar_starpalace", "sub": "barwnd_toolbar_starmoon"},
        {"key": "xingpan", "label": "星盘 xingpan", "source": "ui/xingpan/xingpan.scp",
         "main": "barwnd_toolbar_starpalace", "sub": "barwnd_toolbar_xingpan"},
    ]

    baseline_pids = running_dhsh_pids()
    stdout_file = open(stdout_path, "wb")
    process = subprocess.Popen(
        [str(client_exe), "--shdata", args.shdata, "--cache", str(Path(args.cache).resolve()),
         "--log", str(client_log_path)],
        stdout=stdout_file, stderr=subprocess.STDOUT)
    results = []
    client = PhysicalClient(process, stdout_path)
    forced_kill = False
    error = None
    tcp_established_seen = []
    try:
        client.wait_ready(timeout=150)
        offset = [0]
        # Drain startup output (batch panels never load at startup).
        read_log_lines(stdout_path, offset)
        results_open_images = []
        for idx, spec in enumerate(specs, start=1):
            src = spec["source"]
            entry = {"key": spec["key"], "source": src, "label": spec["label"]}
            base_img = client.capture(out_dir / f"base_{idx:02d}_{spec['key']}.png")

            # 1. Open via real toolbar click.
            click_toolbar_opener(client, spec["main"], spec["sub"])
            opened = wait_event(stdout_path, offset,
                lambda e: e.get("action") == "open" and e.get("source") == src
                          and e.get("loads") == "1", timeout=15)["event"]
            time.sleep(0.45)
            open_path = out_dir / f"open_{idx:02d}_{spec['key']}.png"
            open_img = client.capture(open_path)
            diff_open = changed_pixels(base_img, open_img)
            entry["open_event"] = opened
            entry["open_diff_pixels"] = diff_open
            entry["open_screenshot"] = str(open_path)
            # Host log already proved open; pixel check is secondary visual evidence.
            # Legend.scp declares only close + level-bg BMPs (native frame is C++-drawn).
            if diff_open < 300:
                raise RuntimeError(f"{src} open frame barely changed: {diff_open}")

            # 2. Close via real internal close button click at runtime close_pt.
            close_pt = opened["close_pt"].split(",")
            cx, cy = int(close_pt[0]), int(close_pt[1])
            client.click_logical(cx, cy)
            closed_ev = wait_event(stdout_path, offset,
                lambda e: e.get("action") == "close" and e.get("source") == src
                          and e.get("reason") == "close_button", timeout=10)["event"]
            time.sleep(0.4)
            closed_path = out_dir / f"closed_{idx:02d}_{spec['key']}.png"
            closed_img = client.capture(closed_path)
            diff_closed = changed_pixels(open_img, closed_img)
            entry["close_button_event"] = closed_ev
            entry["closed_diff_pixels"] = diff_closed
            entry["closed_screenshot"] = str(closed_path)
            if diff_closed < 200:
                raise RuntimeError(f"{src} closed frame did not remove panel pixels: {diff_closed}")

            # 3. Reopen via toolbar: must reuse instance and loader count stays 1.
            click_toolbar_opener(client, spec["main"], spec["sub"])
            reopened = wait_event(stdout_path, offset,
                lambda e: e.get("action") == "open" and e.get("source") == src, timeout=10)["event"]
            entry["reopen_event"] = reopened
            if reopened["instance"] != opened["instance"] or reopened["loads"] != "1":
                raise RuntimeError(f"{src} reopen did not reuse instance: {opened} vs {reopened}")
            if reopened["windows"] != opened["windows"]:
                raise RuntimeError(f"{src} windows count changed on reopen: {opened} vs {reopened}")

            # 4. Close again via toolbar toggle.
            click_toolbar_opener(client, spec["main"], spec["sub"])
            toggle_closed = wait_event(stdout_path, offset,
                lambda e: e.get("action") == "close" and e.get("source") == src
                          and e.get("reason") == "toolbar", timeout=10)["event"]
            entry["toggle_close_event"] = toggle_closed
            entry["pass"] = True
            results.append(entry)
            results_open_images.append((spec["label"], open_img, diff_open, diff_closed))
            print(f"LIVE_OK {idx}/12 {src} open_diff={diff_open} close_diff={diff_closed} "
                  f"instance={opened['instance']} loads={reopened['loads']} windows={reopened['windows']}",
                  flush=True)
            tcp_established_seen = tcp_connections_for_pid(process.pid)

    except Exception as exc:  # noqa: BLE001
        error = str(exc)
    finally:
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
        "windows_passed": sum(1 for r in results if r.get("pass")),
        "windows_total": len(specs),
        "forced_kill": forced_kill,
        "exit_code": process.returncode,
        "residual_dhsh_pids": sorted(residual),
        "established_tcp_at_end": tcp_established_seen,
        "error": error,
        "results": results,
    }
    (out_dir / "acceptance_result.json").write_text(
        json.dumps(summary, ensure_ascii=False, indent=2), encoding="utf-8")

    # Montage of the 12 real client open frames (3x4, 560x420 per tile).
    cols, rows = 3, 4
    tw, th, header = 560, 420, 28
    canvas = Image.new("RGB", (cols * (tw + 8), rows * (th + header + 8)), (18, 22, 30))
    draw = ImageDraw.Draw(canvas)
    for i, (label, img, d_open, d_close) in enumerate(results_open_images):
        x0 = (i % cols) * (tw + 8) + 4
        y0 = (i // cols) * (th + header + 8) + 4
        draw.rectangle([x0, y0, x0 + tw, y0 + th + header], outline=(90, 120, 160))
        draw.text((x0 + 6, y0 + 6),
                  f"{i + 1}. {label} | open+{d_open}px close-{d_close}px", fill=(240, 220, 120))
        canvas.paste(img.resize((tw, th), Image.Resampling.LANCZOS), (x0, y0 + header))
    montage_path = out_dir / "batch1_12_live_open_montage.png"
    canvas.save(montage_path)
    canvas.save(Path(".rea/phase4_batch1_12_live_open_montage.png").resolve())

    print(json.dumps({k: summary[k] for k in (
        "windows_passed", "windows_total", "forced_kill", "exit_code",
        "residual_dhsh_pids", "established_tcp_at_end", "error")}, ensure_ascii=False))
    print("MONTAGE", montage_path)
    ok = (summary["windows_passed"] == 12 and summary["forced_kill"] is False
          and summary["exit_code"] == 0 and not residual)
    return 0 if ok else 1


if __name__ == "__main__":
    raise SystemExit(main())
