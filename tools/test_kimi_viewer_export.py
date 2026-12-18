import csv
import json
import os
import struct
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "tools"))

from PIL import Image

from kimi_viewer import plugins
from kimi_viewer.__main__ import main
from kimi_viewer.exporter import build_plan, parse_exts, parse_nz_types, select_entries
from kimi_viewer.source import Entry, PakSource, load_inventory


def _nz0(payload: bytes) -> bytes:
    return b"NZ" + struct.pack("<HII", 0, len(payload), len(payload)) + payload


def _ap_block(color565: int, w: int = 2, h: int = 2) -> bytes:
    hdr = b"AP" + struct.pack("<HhhhhHBBII", 24, 0, 0, w, h, 0, 1, 0, 2, 0)
    return hdr + struct.pack("<H", color565)


def _apg(colors: list[int]) -> bytes:
    blocks = [_ap_block(c) for c in colors]
    hs = 8 + 8 * len(blocks)
    out = bytearray(b"AG" + struct.pack("<HHHI", hs, len(blocks), 0, 0))
    pos = hs
    for i, blk in enumerate(blocks):
        out += struct.pack("<HHI", i, 0, pos)
        pos += len(blk)
    for blk in blocks:
        out += blk
    return bytes(out)


def _write_pak(path: Path, entries: list[tuple[str, bytes]]):
    header_size = 16 + 48 * len(entries)
    offset = header_size
    index = bytearray()
    data = bytearray()
    for name, payload in entries:
        raw_name = name.encode("latin1")
        index += raw_name.ljust(32, b"\0") + struct.pack("<IIII", offset, len(payload), 0, 0)
        data += payload
        offset += len(payload)
    path.write_bytes(b"PAKF3001" + struct.pack("<II", 0, len(entries)) + index + data)


class ExportPlanTests(unittest.TestCase):
    def test_disambiguates_shared_stems_deterministically(self):
        entries = [
            Entry("demo.pak", "ui/main/largemap.scp", "largemap.scp", ".scp", 0, 12, 0),
            Entry("demo.pak", "ui/main/largemap.csv", "largemap.csv", ".csv", 12, 12, 0),
            Entry("demo.pak", "img/allbg.a16", "allbg.a16", ".a16", 24, 12, 0),
            Entry("demo.pak", "img/allbg.jpg", "allbg.jpg", ".jpg", 36, 12, 0),
            Entry("demo.pak", "a/b.ini", "b.ini", ".ini", 48, 12, 0),
            Entry("demo.pak", "a/b.ini.ini", "b.ini.ini", ".ini", 60, 12, 0),
        ]
        plan = dict((e.path, rel) for e, rel in build_plan(entries, "decoded"))
        self.assertEqual(plan["ui/main/largemap.csv"], "ui/main/largemap.csv")
        self.assertEqual(plan["ui/main/largemap.scp"], "ui/main/largemap.scp")
        self.assertEqual(plan["img/allbg.a16"], "img/allbg.a16")
        self.assertEqual(plan["img/allbg.jpg"], "img/allbg.jpg")
        self.assertEqual(len({rel.lower() for rel in plan.values()}), len(plan))
        self.assertEqual(plan, dict((e.path, rel) for e, rel in build_plan(entries, "decoded")))

    def test_select_filters_and_parsers(self):
        entries = [
            Entry("ui.pak", "a/x.csv", "x.csv", ".csv", 0, 12, 0),
            Entry("player.pak", "body/1/0.apg", "0.apg", ".apg", 0, 12, 11),
            Entry("player1.pak", "head/1/0.apg", "0.apg", ".apg", 0, 12, 10),
            Entry("player1.pak", "CVS/Template", "Template", "<none>", 0, 0, -1),
        ]
        self.assertEqual(parse_exts(["csv,lua", ".apg"]), {".csv", ".lua", ".apg"})
        self.assertEqual(parse_nz_types(["0", "0x0b", "-1"]), {0, 11, -1})
        picked = select_entries(entries, paks=["player*"])
        self.assertEqual([e.pak for e in picked], ["player.pak", "player1.pak", "player1.pak"])
        picked = select_entries(entries, exts={"<none>"})
        self.assertEqual([e.key for e in picked], ["player1.pak/CVS/Template"])
        picked = select_entries(entries, nz_types={10}, match=["HEAD"])
        self.assertEqual([e.key for e in picked], ["player1.pak/head/1/0.apg"])
        picked = select_entries(entries, per_pak_limit=1)
        self.assertEqual(len(picked), 3)


class CliExportTests(unittest.TestCase):
    def setUp(self):
        self._tmp = tempfile.TemporaryDirectory()
        self.root = Path(self._tmp.name)
        self.shdata = self.root / "shdata"
        self.shdata.mkdir()
        self.inv = self.root / "cache" / "pak_inventory.json"
        self.cache = self.root / "cache"
        self.out = self.root / "out"
        big_text = ("line-" + "x" * 95 + "\n") * 21_000
        self.big_text_len = len(big_text)
        entries = [
            ("ui/main/largemap.csv", _nz0("id,name\n1,测试\n".encode("gbk"))),
            ("ui/main/largemap.scp", _nz0(b"WINDOW MAIN\nEND\n")),
            ("anim/walk.apg", _nz0(_apg([0xF800, 0x07E0, 0x001F]))),
            ("img/dot.a16", _nz0(_ap_block(0xFFFF))),
            ("misc/city.dat", _nz0(b"not a pif payload")),
            ("misc/blob.xyz", _nz0(b"\x01\x02\x03\x04")),
            ("text/big.txt", _nz0(big_text.encode("utf-8"))),
        ]
        _write_pak(self.shdata / "demo.pak", entries)
        _write_pak(self.shdata / "player1.pak", [("body/1/0.apg", _nz0(_apg([0xF800])))])

    def tearDown(self):
        self._tmp.cleanup()

    def _cli(self, *extra: str) -> int:
        return main([
            "export", "--shdata", str(self.shdata),
            "--inventory", str(self.inv), "--cache-dir", str(self.cache),
            *extra,
        ])

    def test_rebuilds_missing_and_corrupt_inventory(self):
        self.assertFalse(self.inv.exists())
        self.assertEqual(self._cli("--pak", "demo", "--dry-run"), 0)
        self.assertTrue(self.inv.exists())
        data = json.loads(self.inv.read_text(encoding="utf-8"))
        self.assertEqual(len(data["demo.pak"]), 7)
        self.inv.write_text("{broken json", encoding="utf-8")
        cache_file = self.cache / "kimi_viewer_inv.cache"
        if cache_file.exists():
            cache_file.unlink()
        self.assertEqual(self._cli("--pak", "demo", "--dry-run"), 0)
        self.assertEqual(len(json.loads(self.inv.read_text(encoding="utf-8"))["demo.pak"]), 7)

    def test_refuses_unfiltered_export_without_all_and_dry_run_writes_nothing(self):
        self.assertEqual(self._cli("--out", str(self.out)), 2)
        self.assertFalse(self.out.exists())
        self.assertEqual(self._cli("--all", "--dry-run", "--out", str(self.out)), 0)
        self.assertFalse(self.out.exists())
        self.assertEqual(main(["export", "--shdata", str(self.root / "missing"),
                               "--all", "--dry-run"]), 2)

    def test_decoded_export_full_fidelity_fallback_and_resume(self):
        self.assertEqual(self._cli("--pak", "demo", "--out", str(self.out), "--jobs", "1"), 0)
        pak_out = self.out / "demo.pak"
        self.assertTrue((pak_out / "ui/main/largemap.csv.txt").is_file())
        self.assertTrue((pak_out / "ui/main/largemap.scp.txt").is_file())
        self.assertIn("测试", (pak_out / "ui/main/largemap.csv.txt").read_text(encoding="utf-8"))
        frames = sorted(p.name for p in (pak_out / "anim/walk").glob("f*.png"))
        self.assertEqual(frames, ["f000.png", "f001.png", "f002.png"])
        with Image.open(pak_out / "anim/walk/f001.png") as im:
            self.assertEqual(im.convert("RGBA").getpixel((0, 0)), (0, 255, 0, 255))
        with Image.open(pak_out / "img/dot.png") as im:
            self.assertEqual(im.size, (2, 2))
        self.assertEqual((pak_out / "misc/city.bin").read_bytes(), b"not a pif payload")
        self.assertEqual((pak_out / "misc/blob.bin").read_bytes(), b"\x01\x02\x03\x04")
        self.assertEqual(len((pak_out / "text/big.txt").read_text(encoding="utf-8")),
                         self.big_text_len)
        manifest = self.out / "export_manifest.csv"
        self.assertTrue(manifest.is_file())
        first_mtime = (pak_out / "anim/walk/f000.png").stat().st_mtime_ns

        self.assertEqual(self._cli("--pak", "demo", "--out", str(self.out), "--jobs", "1"), 0)
        self.assertEqual((pak_out / "anim/walk/f000.png").stat().st_mtime_ns, first_mtime)
        rows = list(csv.DictReader(manifest.open(encoding="utf-8")))
        self.assertEqual(len(rows), 7)
        self.assertEqual(sum(r["status"] == "skipped" for r in rows), 7)

    def test_raw_payload_and_all_modes(self):
        self.assertEqual(self._cli("--all", "--mode", "raw", "--out", str(self.out / "raw"),
                                   "--jobs", "1"), 0)
        raw_csv = (self.out / "raw/demo.pak/ui/main/largemap.csv").read_bytes()
        self.assertTrue(raw_csv.startswith(b"NZ\x00\x00"))
        self.assertEqual(self._cli("--all", "--mode", "payload", "--out", str(self.out / "payload"),
                                   "--jobs", "1"), 0)
        pay_csv = (self.out / "payload/demo.pak/ui/main/largemap.csv").read_bytes()
        self.assertTrue(pay_csv.startswith(b"id,name"))
        self.assertTrue((self.out / "payload/player1.pak/body/1/0.apg").read_bytes().startswith(b"AG"))

    def test_gui_batch_job_falls_back_for_non_pif_dat(self):
        os.environ.setdefault("QT_QPA_PLATFORM", "offscreen")
        try:
            from kimi_viewer.app import BatchExportJob
        except ImportError as ex:
            self.skipTest(f"Qt unavailable: {ex}")
        entries, _ = load_inventory(str(self.inv), str(self.cache), str(self.shdata))
        src = PakSource(entries, str(self.shdata))
        try:
            target = [e for e in entries if e.ext == ".dat"]
            job = BatchExportJob(src, target, str(self.root / "gui_out"))
            results = []
            job.signals.finished.connect(results.append)
            job.run()
            self.assertEqual(results[0]["fail"], 0)
            self.assertEqual(results[0]["ok"], 1)
            self.assertTrue((self.root / "gui_out/demo.pak/misc/city.bin").is_file())
        finally:
            src.close()


if __name__ == "__main__":
    unittest.main()
