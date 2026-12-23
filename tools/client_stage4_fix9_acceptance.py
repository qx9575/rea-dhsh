#!/usr/bin/env python3
"""Offline physical-input acceptance for fix9 shop radio/text and xingpan tab/close alignment."""

from __future__ import annotations

import argparse
import ctypes
import io
import json
from pathlib import Path
import subprocess
import sys
import time
import traceback

import numpy as np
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

sys.path.insert(0, str(Path(__file__).resolve().parent))
import dhsh.pak as pak_mod  # noqa: E402
import dhsh.nz as nz_mod  # noqa: E402
from dhsh.formats import a16 as a16_mod, apg as apg_mod  # noqa: E402

BS = chr(92)


def diff_px(a: Image.Image, b: Image.Image) -> int:
    ba = np.asarray(a.convert("RGB"), dtype=np.int16)
    bb = np.asarray(b.convert("RGB"), dtype=np.int16)
    return int((np.abs(ba - bb).max(axis=2) > 0).sum())


class NativeAssets:
    def __init__(self, shdata: str):
        self.shdata = Path(shdata)
        self.idx = {}
        for pn in ("800config.pak", "config.pak", "ui.pak"):
            with open(self.shdata / pn, "rb") as f:
                for e in pak_mod.walk_archive(f):
                    n = e.path.replace(BS, "/").lower()
                    self.idx.setdefault((pn, n), (e.offset, e.size))
        self.cache = {}

    def bytes(self, rel: str) -> bytes:
        r = rel.replace(BS, "/").lower()
        cands = [r, r[3:] if r.startswith("ui/") else "ui/" + r, "config/" + r]
        for pn in ("800config.pak", "config.pak", "ui.pak"):
            for c in cands:
                if (pn, c) in self.idx:
                    off, sz = self.idx[(pn, c)]
                    with open(self.shdata / pn, "rb") as f:
                        f.seek(off)
                        d = f.read(sz)
                    if d[:2] == b"NZ":
                        h = nz_mod.parse_header(d)
                        attrs = {k: getattr(h, k) for k in dir(h) if not k.startswith("_")
                                 and not callable(getattr(h, k))}
                        d = nz_mod.decompress(attrs.get("kind", 1), d[12:], attrs.get("size1"))
                    return d
        raise KeyError(rel)

    def tga(self, rel: str) -> Image.Image:
        key = ("tga", rel.lower())
        if key not in self.cache:
            self.cache[key] = Image.open(io.BytesIO(self.bytes(rel))).convert("RGBA")
        return self.cache[key]

    def a16(self, rel: str) -> Image.Image:
        key = ("a16", rel.lower())
        if key not in self.cache:
            self.cache[key] = a16_mod.decode_a16_rgba(self.bytes(rel)).convert("RGBA")
        return self.cache[key]

    def apg(self, rel: str, frame_idx: int) -> Image.Image:
        key = ("apg", rel.lower(), frame_idx)
        if key not in self.cache:
            _, frames = apg_mod.iter_frames(self.bytes(rel))
            self.cache[key] = apg_mod.frame_to_rgba(frames[frame_idx]).convert("RGBA")
        return self.cache[key]


def best_match(screen: np.ndarray, tmpl: Image.Image, exp_x: int, exp_y: int, win: int = 14):
    ta = np.asarray(tmpl.convert("RGB"), dtype=np.int32)
    m = np.asarray(tmpl.convert("RGBA"), dtype=np.int32)[:, :, 3] > 220
    w, h = tmpl.width, tmpl.height
    best = None
    for y in range(exp_y - win, exp_y + win + 1):
        for x in range(exp_x - win, exp_x + win + 1):
            if x < 0 or y < 0 or y + h > screen.shape[0] or x + w > screen.shape[1]:
                continue
            d = float(np.abs(screen[y:y+h, x:x+w][m] - ta[:, :, :3][m]).mean())
            if best is None or d < best[0]:
                best = (round(d, 3), x, y)
    return best


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--client", default="client/build/Release/dhsh_client.exe")
    parser.add_argument("--shdata", default=r"F:\tools\dhsh\shdata")
    parser.add_argument("--cache", default="client/build/map-cache")
    parser.add_argument("--output-dir", default=".rea/phase4_fix9_evidence/live")
    args = parser.parse_args()

    ctypes.WinDLL("user32").SetProcessDPIAware()
    out_dir = Path(args.output_dir).resolve()
    out_dir.mkdir(parents=True, exist_ok=True)
    stdout_path = out_dir / "client_stdout.log"
    client_log_path = out_dir / "client_offline.log"
    client_exe = Path(args.client).resolve()

    assets = NativeAssets(args.shdata)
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
    shop_metrics = {}
    xp_metrics = {}
    live_shots = {}

    try:
        client.wait_ready(timeout=150)
        time.sleep(0.4)

        def neutral():
            client.move_logical(399, 4, settle=0.15)
            time.sleep(0.2)

        def capture(name: str) -> Image.Image:
            im = client.capture(out_dir / (name + ".png"))
            live_shots[name] = im
            return im

        def slice_lines(pos: int):
            return stdout_path.read_bytes()[pos:].decode("utf-8", errors="replace").splitlines()

        def has_kv(lines, prefix: str, **kv):
            for line in lines:
                if not line.startswith(prefix + " "):
                    continue
                toks = line.split()[1:]
                if all(f"{k}={v}" in toks for k, v in kv.items()):
                    return True
            return False

        def wait_log_kv(pos: int, prefix: str, timeout: float = 6.0, **kv):
            deadline = time.monotonic() + timeout
            while time.monotonic() < deadline:
                if has_kv(slice_lines(pos), prefix, **kv):
                    return
                time.sleep(0.08)
            raise TimeoutError(f"timeout waiting {prefix} {kv}")

        def f2_items():
            out = {}
            for line in slice_lines(0):
                if line.startswith("BatchFix2Item "):
                    ev = {}
                    for t in line.split()[1:]:
                        if "=" in t:
                            k, v = t.split("=", 1)
                            ev[k] = v
                    out[ev["label"]] = (int(ev["cx"]), int(ev["cy"]), ev["vis"])
            return out

        def f3_items():
            out = {}
            for line in slice_lines(0):
                if line.startswith("BatchFix3Item "):
                    ev = {}
                    for t in line.split()[1:]:
                        if "=" in t:
                            k, v = t.split("=", 1)
                            ev[k] = v
                    out[ev["label"]] = (int(ev["cx"]), int(ev["cy"]), ev["vis"])
            return out

        def open_toolbar_verified(main_btn: str, sub_btn: str | None, src: str):
            last_exc = None
            for attempt in range(3):
                pos = len(stdout_path.read_bytes())
                click_toolbar_opener(client, main_btn, sub_btn)
                try:
                    return wait_event(stdout_path, [pos], lambda e: e.get("action") == "open"
                                      and e.get("source") == src, timeout=5.0)["event"]
                except TimeoutError as exc:
                    last_exc = exc
                    time.sleep(0.4)
            raise last_exc

        # ---------------- Shop physical flow ----------------
        shop_src = "ui/ib/ib_main3.scp"
        client.capture(out_dir / "before_shop_desktop.png")
        open_ev = open_toolbar_verified("barwnd_toolbar_shop", None, shop_src)
        time.sleep(0.45)
        neutral()
        scx, scy = [int(v) for v in open_ev["close_pt"].split(",")]
        srx, sry = scx - 759, scy - 28
        shop_def = capture("live_shop_default")

        def check_shop_pixels(img: Image.Image, label: str):
            arr = np.asarray(img.convert("RGB"), dtype=np.int32)
            strip_mad, st_x, st_y = best_match(arr, assets.a16("ui/ib/main3/ib_main_gold800bg.a16"),
                                               srx + 170, sry + 505)
            sil_mad, ss_x, ss_y = best_match(arr, assets.a16("ui/ib/main3/ib_main_silver800bg.a16"),
                                             srx + 170, sry + 529)
            circ_sel_mad, c_x, c_y = best_match(arr, assets.tga("ui/ib/main3/radio/selected.tga"),
                                                srx + 155, sry + 508)
            if (abs(st_x - (srx + 170)) > 1 or abs(st_y - (sry + 505)) > 1
                    or abs(ss_x - (srx + 170)) > 1 or abs(ss_y - (sry + 529)) > 1
                    or abs(c_x - (srx + 155)) > 1 or abs(c_y - (sry + 508)) > 1):
                raise RuntimeError(f"{label}: shop positions off: strip=({st_x},{st_y}) sil=({ss_x},{ss_y}) circle=({c_x},{c_y})")
            if strip_mad > 12 or sil_mad > 12 or circ_sel_mad > 10:
                raise RuntimeError(f"{label}: shop MAD too high (overlap?): strip={strip_mad} sil={sil_mad} circ={circ_sel_mad}")
            return {"strip_xy": [st_x - srx, st_y - sry], "circle_xy": [c_x - srx, c_y - sry],
                    "strip_mad": strip_mad, "circle_mad": circ_sel_mad}

        shop_metrics["default"] = check_shop_pixels(shop_def, "shop default")

        # Physical click silver radio circle center
        pos = len(stdout_path.read_bytes())
        client.click_logical(srx + 163, sry + 541)
        time.sleep(0.35)
        neutral()
        shop_sil = capture("live_shop_silver_selected")
        # Verify silver circle now matches selected.tga at silver position
        arr_sil = np.asarray(shop_sil.convert("RGB"), dtype=np.int32)
        sil_sel_mad, _, _ = best_match(arr_sil, assets.tga("ui/ib/main3/radio/selected.tga"), srx + 155, sry + 533)
        sil_strip_mad, ssx, ssy = best_match(arr_sil, assets.a16("ui/ib/main3/ib_main_silver800bg.a16"), srx + 170, sry + 529)
        if sil_sel_mad > 10 or sil_strip_mad > 12:
            raise RuntimeError(f"silver click state/text check failed: sel_mad={sil_sel_mad} strip_mad={sil_strip_mad}")
        shop_metrics["silver_click"] = {"silver_selected_mad": sil_sel_mad, "silver_strip_mad": sil_strip_mad}

        client.click_logical(srx + 163, sry + 516)
        time.sleep(0.3)
        neutral()
        shop_back_gold = capture("live_shop_gold_reselected")
        if diff_px(shop_back_gold.crop((srx + 150, sry + 500, srx + 330, sry + 560)),
                   shop_def.crop((srx + 150, sry + 500, srx + 330, sry + 560))) > 20:
            raise RuntimeError("reselect gold did not restore default radio area")

        # Top-3 switches: top1 VIP (gold/silver visible and still non-overlapping)
        items = f2_items()
        pos = len(stdout_path.read_bytes())
        client.click_logical(*items["shop_top_1"][:2])
        wait_log_kv(pos, "BatchFix2State", key="shop", tab1="1")
        time.sleep(0.3)
        neutral()
        shop_vip = capture("live_shop_top1_vip")
        shop_metrics["top1_vip"] = check_shop_pixels(shop_vip, "shop top1 VIP")

        pos = len(stdout_path.read_bytes())
        client.click_logical(*items["shop_top_2"][:2])
        wait_log_kv(pos, "BatchFix2State", key="shop", tab1="2")
        time.sleep(0.3)
        neutral()
        shop_bind = capture("live_shop_top2_bind")
        strip_box = (srx + 170, sry + 505, srx + 322, sry + 529)
        d_bind = diff_px(shop_def.crop(strip_box), shop_bind.crop(strip_box))
        if d_bind < 500:
            raise RuntimeError(f"shop top2 bind did not hide gold/silver strip: diff={d_bind}")
        shop_metrics["top2_bind_hides_px"] = d_bind

        pos = len(stdout_path.read_bytes())
        client.click_logical(*items["shop_top_0"][:2])
        wait_log_kv(pos, "BatchFix2State", key="shop", tab1="0")
        time.sleep(0.3)
        neutral()
        shop_back0 = capture("live_shop_top0_back")
        check_shop_pixels(shop_back0, "shop back top0")

        # Internal close and reopen non-drift
        pos = len(stdout_path.read_bytes())
        client.click_logical(scx, scy)
        wait_event(stdout_path, [pos], lambda e: e.get("action") == "close"
                   and e.get("source") == shop_src, timeout=8)
        time.sleep(0.3)
        close_shot = capture("live_shop_after_close")
        shop_closed_diff = diff_px(shop_def.crop((20, 30, 760, 550)), close_shot.crop((20, 30, 760, 550)))
        if shop_closed_diff < 50000:
            raise RuntimeError(f"shop internal close failed: diff={shop_closed_diff}")

        open_toolbar_verified("barwnd_toolbar_shop", None, shop_src)
        time.sleep(0.4)
        neutral()
        shop_re = capture("live_shop_reopen_default")
        shop_re_diff = diff_px(shop_def.crop((10, 15, 765, 560)), shop_re.crop((10, 15, 765, 560)))
        if shop_re_diff > 50:
            raise RuntimeError(f"shop reopen pixel diff too high: {shop_re_diff}")
        shop_metrics["close_px"] = shop_closed_diff
        shop_metrics["reopen_px"] = shop_re_diff
        results.append({"group": "shop_radio_text_alignment_and_top3_and_reopen", "pass": True, **shop_metrics})
        print(f"LIVE_FIX9 shop OK {shop_metrics}", flush=True)

        # Close shop internally before opening xingpan
        pos = len(stdout_path.read_bytes())
        client.click_logical(scx, scy)
        wait_event(stdout_path, [pos], lambda e: e.get("action") == "close"
                   and e.get("source") == shop_src, timeout=8)
        time.sleep(0.3)

        # ---------------- Xingpan physical flow ----------------
        xp_src = "ui/xingpan/xingpan.scp"
        open_toolbar_verified("barwnd_toolbar_starpalace", "barwnd_toolbar_xingpan", xp_src)
        time.sleep(0.45)
        neutral()
        xp_open_events = [e for e in parse_batch_events(slice_lines(0))
                          if e.get("action") == "open" and e.get("source") == xp_src]
        xpcx, xpcy = [int(v) for v in xp_open_events[-1]["close_pt"].split(",")]
        xp_metrics["close_pt"] = [xpcx, xpcy]
        # Expected close bounds after fix: (614,100,32,48) -> hit center (630,124)
        if abs(xpcx - 630) > 1 or abs(xpcy - 124) > 1:
            raise RuntimeError(f"xingpan close_pt mismatch expected ~(630,124): {(xpcx, xpcy)}")

        xp_def = capture("live_xingpan_default")

        def check_xp_buttons(img: Image.Image, label: str, expected_frames):
            arr = np.asarray(img.convert("RGB"), dtype=np.int32)
            cmad, cx, cy = best_match(arr, assets.tga("ui/ComBtn/close4/default.tga"), 614, 100)
            out = {"close_draw": [cx, cy], "close_mad": cmad}
            if abs(cx - 614) > 1 or abs(cy - 100) > 1 or cmad > 6:
                raise RuntimeError(f"{label}: close image draw pos/mad wrong: {(cmad, cx, cy)}")
            for key, apg_rel, fidx, ex, ey in expected_frames:
                mad, tx, ty = best_match(arr, assets.apg(apg_rel, fidx), ex, ey)
                out[key + "_xy"] = [tx, ty]
                out[key + "_mad"] = mad
                if abs(tx - ex) > 1 or abs(ty - ey) > 1 or mad > 10:
                    raise RuntimeError(f"{label}: {key} draw pos/mad wrong: mad={mad} pos={(tx,ty)} exp={(ex,ey)}")
            out["close_rel_rootbmp"] = [cx - (xpcx - 550), cy - (xpcy - 64)]
            return out

        base_tabs = [
            ("tab0", "ui/xingpan/btn_title_xingpan.apg", 3, 614, 130),
            ("tab1", "ui/xingpan/btn_title_xingyuan.apg", 0, 614, 218),
            ("tab2", "ui/xingpan/btn_title_TJ.apg", 0, 614, 306),
        ]
        xp_metrics["default"] = check_xp_buttons(xp_def, "xp default", base_tabs)

        it3 = f3_items()
        for lbl, exp_cx, exp_cy in [("xingpan_tab_0", 630, 174), ("xingpan_tab_1", 630, 262), ("xingpan_tab_2", 630, 350)]:
            if lbl not in it3 or abs(it3[lbl][0] - exp_cx) > 1 or abs(it3[lbl][1] - exp_cy) > 1:
                raise RuntimeError(f"xingpan item {lbl} center {it3.get(lbl)} != {(exp_cx, exp_cy)}")

        # Click tab1 -> page 2
        pos = len(stdout_path.read_bytes())
        client.click_logical(it3["xingpan_tab_1"][0], it3["xingpan_tab_1"][1])
        wait_log_kv(pos, "BatchFix3State", key="xingpan", page="2")
        time.sleep(0.35)
        neutral()
        xp_p2 = capture("live_xingpan_page2")
        d_p2 = diff_px(xp_def.crop((110, 150, 640, 500)), xp_p2.crop((110, 150, 640, 500)))
        xp_metrics["page2_px"] = d_p2
        xp_metrics["page2"] = check_xp_buttons(xp_p2, "xp page2", [
            ("tab0", "ui/xingpan/btn_title_xingpan.apg", 0, 614, 130),
            ("tab1", "ui/xingpan/btn_title_xingyuan.apg", 3, 614, 218),
            ("tab2", "ui/xingpan/btn_title_TJ.apg", 0, 614, 306),
        ])

        # Click tab2 -> page 3
        pos = len(stdout_path.read_bytes())
        client.click_logical(it3["xingpan_tab_2"][0], it3["xingpan_tab_2"][1])
        wait_log_kv(pos, "BatchFix3State", key="xingpan", page="3")
        time.sleep(0.35)
        neutral()
        xp_p3 = capture("live_xingpan_page3")
        d_p3 = diff_px(xp_p2.crop((110, 150, 640, 500)), xp_p3.crop((110, 150, 640, 500)))
        if d_p2 < 20000 or d_p3 < 20000:
            raise RuntimeError(f"xingpan page switch pixel diffs too small: p2={d_p2} p3={d_p3}")
        xp_metrics["page3_px"] = d_p3
        xp_metrics["page3"] = check_xp_buttons(xp_p3, "xp page3", [
            ("tab0", "ui/xingpan/btn_title_xingpan.apg", 0, 614, 130),
            ("tab1", "ui/xingpan/btn_title_xingyuan.apg", 0, 614, 218),
            ("tab2", "ui/xingpan/btn_title_TJ.apg", 3, 614, 306),
        ])

        # Physical click on visible close X icon center (matched close draw pos + (16,16))
        close_draw_x, close_draw_y = xp_metrics["page3"]["close_draw"]
        pos = len(stdout_path.read_bytes())
        client.click_logical(close_draw_x + 16, close_draw_y + 16)
        close_ev = wait_event(stdout_path, [pos], lambda e: e.get("action") == "close"
                              and e.get("source") == xp_src, timeout=8)["event"]
        if close_ev.get("reason") != "close_button":
            raise RuntimeError(f"xingpan close reason wrong: {close_ev}")
        time.sleep(0.3)
        neutral()
        xp_closed = capture("live_xingpan_after_close")
        xp_closed_diff = diff_px(xp_def.crop((100, 70, 660, 530)), xp_closed.crop((100, 70, 660, 530)))
        if xp_closed_diff < 50000:
            raise RuntimeError(f"xingpan close did not hide window: {xp_closed_diff}")
        xp_metrics["close_px"] = xp_closed_diff

        # Reopen via toolbar -> default page 1, no position drift
        pos = len(stdout_path.read_bytes())
        open_toolbar_verified("barwnd_toolbar_starpalace", "barwnd_toolbar_xingpan", xp_src)
        wait_log_kv(pos, "BatchFix3State", key="xingpan", page="1")
        time.sleep(0.3)
        neutral()
        xp_re = capture("live_xingpan_reopen_default")
        xp_re_diff = diff_px(xp_def.crop((90, 65, 665, 535)), xp_re.crop((90, 65, 665, 535)))
        if xp_re_diff > 50:
            raise RuntimeError(f"xingpan reopen pixel diff too high: {xp_re_diff}")
        xp_metrics["reopen_px"] = xp_re_diff
        check_xp_buttons(xp_re, "xp reopen", base_tabs)

        # Leave clean: internal close once more
        pos = len(stdout_path.read_bytes())
        client.click_logical(close_draw_x + 16, close_draw_y + 16)
        wait_event(stdout_path, [pos], lambda e: e.get("action") == "close"
                   and e.get("source") == xp_src, timeout=8)
        time.sleep(0.3)

        tcp_end = tcp_connections_for_pid(process.pid)
        if tcp_end:
            raise RuntimeError(f"established TCP connections detected: {tcp_end}")
        results.append({"group": "xingpan_tabs_close_alignment_pages_xhit_reopen", "pass": True, **xp_metrics})
        print(f"LIVE_FIX9 xingpan OK close_pt={xpcx,xpcy} p2_px={d_p2} p3_px={d_p3} close_px={xp_closed_diff} reopen_px={xp_re_diff}", flush=True)
    except Exception:  # noqa: BLE001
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
        "groups_total": len(results),
        "planned_groups_total": 2,
        "forced_kill": forced_kill,
        "exit_code": process.returncode,
        "residual_dhsh_pids": sorted(residual),
        "established_tcp_at_end": tcp_end,
        "error": error,
        "results": results,
    }
    (out_dir / "live_acceptance_result.json").write_text(
        json.dumps(summary, ensure_ascii=False, indent=2), encoding="utf-8")

    # Build final comparison sheets (reference root PNGs never modified)
    font = ImageFont.truetype("C:/Windows/Fonts/msyh.ttc", 16)
    small = ImageFont.truetype("C:/Windows/Fonts/msyh.ttc", 13)
    ev_root = out_dir.parent

    if "live_shop_default" in live_shots and "live_shop_silver_selected" in live_shots:
        # Align reference by ref mapping ref = widget + (6,9): crop ref at (90+6, 450+9)
        r_crop = Image.open("shop.png").convert("RGB").crop((96, 459, 526, 609))
        bef_crop = Image.open(ev_root / "before" / "shop_leftbottom_crop_before.png").convert("RGB")
        a_crop = live_shots["live_shop_default"].crop((90, 450, 520, 600))
        s_crop = live_shots["live_shop_silver_selected"].crop((90, 450, 520, 600))
        items = [(r_crop, "原版 shop.png（坐标对齐）"), (bef_crop, "修复前（圆圈压字）"),
                 (a_crop, "修复后默认（金选中）"), (s_crop, "物理点击银后（银选中）")]
        w, h = r_crop.width, r_crop.height
        canvas = Image.new("RGB", (4 * (w + 12) + 12, h + 66), (18, 20, 26))
        d = ImageDraw.Draw(canvas)
        for i, (im, title) in enumerate(items):
            x = 12 + i * (w + 12)
            d.text((x, 10), title, font=font, fill=(255, 230, 150))
            canvas.paste(im, (x, 44))
        canvas.save(ev_root / "shop_radio_before_after_ref_compare.png")

    if "live_xingpan_default" in live_shots:
        # Full-window comparison aligned to root bg_mainBG draw origin: ref (22,-5), live (rx,ry)
        # Compute live root origin from close draw (614,100) -> root bmp origin (614-534, 100-40) = (80,60)
        rx, ry = 80, 60
        ref_root = Image.new("RGB", (576, 480), (30, 32, 40))
        ref_im = Image.open("xingpan.png").convert("RGB")
        # paste ref shifted so ref root BMP origin (22,-5) maps to (0,0): ref pixel (22+x, -5+y) -> canvas (x,y)
        ref_root.paste(ref_im, (-22, 5))
        bef_full = Image.open(ev_root / "before" / "xingpan_live_full_before.png").convert("RGB").crop((rx, ry, rx + 576, ry + 480))
        a_full = live_shots["live_xingpan_default"].crop((rx, ry, rx + 576, ry + 480))
        p2_full = live_shots["live_xingpan_page2"].crop((rx, ry, rx + 576, ry + 480))
        p3_full = live_shots["live_xingpan_page3"].crop((rx, ry, rx + 576, ry + 480))
        items = [(ref_root, "原版 xingpan.png（按根图对齐）"), (bef_full, "修复前（页签/关闭偏右）"),
                 (a_full, "修复后默认页1（星盘）"), (p2_full, "物理点右2：页2（星源）"),
                 (p3_full, "物理点右3：页3（图鉴）")]
        tw, th = 380, 317
        canvas = Image.new("RGB", (len(items) * (tw + 10) + 10, th + 66), (18, 20, 26))
        d = ImageDraw.Draw(canvas)
        for i, (im, title) in enumerate(items):
            x = 10 + i * (tw + 10)
            d.text((x, 8), title, font=small, fill=(255, 230, 150))
            canvas.paste(im.resize((tw, th), Image.Resampling.LANCZOS), (x, 44))
        canvas.save(ev_root / "xingpan_before_after_ref_compare.png")

        # Right top zoom strip (close + 3 tabs) with clean labels
        zbox_live = (rx + 510, ry + 0, rx + 586, ry + 315)
        z_ref = ref_root.crop((510, 0, 586, 315))
        z_bef = bef_full.crop((510, 0, 586, 315))
        z_aft = a_full.crop((510, 0, 586, 315))
        z_p2 = p2_full.crop((510, 0, 586, 315))
        z_p3 = p3_full.crop((510, 0, 586, 315))
        zitems = [(z_ref, "原版参考"), (z_bef, "修复前"), (z_aft, "修后页1"), (z_p2, "修后页2"), (z_p3, "修后页3")]
        zw, zh = 114, 472
        zc = Image.new("RGB", (len(zitems) * (zw + 16) + 16, zh + 56), (18, 20, 26))
        zd = ImageDraw.Draw(zc)
        for i, (im, title) in enumerate(zitems):
            x = 16 + i * (zw + 16)
            zd.text((x, 12), title, font=font, fill=(255, 230, 150))
            zc.paste(im.resize((zw, zh), Image.Resampling.NEAREST), (x, 44))
        zc.save(ev_root / "xingpan_right_tabs_zoom_compare.png")

    print(json.dumps({k: summary[k] for k in (
        "groups_passed", "groups_total", "forced_kill", "exit_code",
        "residual_dhsh_pids", "established_tcp_at_end")}, ensure_ascii=False), flush=True)
    if error:
        print("LIVE_FIX9_ERROR:\n" + error, flush=True)
    ok = (summary["groups_passed"] == 2 and summary["forced_kill"] is False
          and summary["exit_code"] == 0 and not residual and not tcp_end)
    return 0 if ok else 1


if __name__ == "__main__":
    raise SystemExit(main())
