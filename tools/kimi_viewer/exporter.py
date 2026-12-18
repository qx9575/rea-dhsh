"""kimi_viewer 资源导出引擎（不依赖 Qt，供 CLI 与 GUI 批量导出共用）。

输出布局与查看器「批量导出」一致：``<out>/<pak>/<路径>``。

- ``decoded``（默认）：经插件解码——单帧图像 → ``<stem>.png``；多帧图像 →
  ``<stem>/f000.png``…；地图场景 → 合成 ``<stem>.png``；文本 → ``<stem>.txt``；
  未注册格式或插件解码失败 → 降级写 ``<stem>.bin``（NZ 解码后的字节）。
  同一 PAK 内多个条目共享同一主文件名时，保留原扩展名消歧（如
  ``BangPai_1.ini.txt`` / ``BangPai_1.mlk.txt``），避免互相覆盖。
- ``payload``：仅做 NZ 解码，按原始路径与扩展名写出逻辑字节。
- ``raw``：原样写出存储字节（含 NZ 头），按原始路径与扩展名写出。

默认不覆盖已存在产物（逐文件跳过，中断后可直接续跑）；写入采用
``.part`` 临时文件 + ``os.replace``，避免中断留下半截文件被误判为已完成。
"""
from __future__ import annotations

import csv
import fnmatch
import os
import random
import sys
import time
from collections import Counter
from multiprocessing import Pool

from dhsh.pak import safe_relative_path

from . import plugins
from .source import Entry, PakSource, load_inventory

_INVALID = '<>:"|?*'
MODES = ("decoded", "raw", "payload")
MANIFEST_FIELDS = (
    "pak", "path", "ext", "nz", "mode", "status", "kind",
    "files", "skipped_files", "bytes", "out_path", "error",
)

_WORKER_SRC: PakSource | None = None
_WORKER_CFG: dict = {}


def safe_rel(path: str) -> str:
    rel = safe_relative_path(path)
    out = []
    for seg in rel.split("/"):
        seg = "".join("_" if c in _INVALID or ord(c) < 32 else c for c in seg)
        seg = seg.rstrip(". ") or "_"
        out.append(seg)
    return "/".join(out)


def _stem_of(rel: str) -> str:
    base, ext = os.path.splitext(rel)
    return base if ext else rel


def build_plan(entries: list[Entry], mode: str = "decoded") -> list[tuple[Entry, str]]:
    """为选中条目计算无冲突的相对输出路径（decoded 模式不含最终后缀）。

    按 ``entry.key`` 排序处理，保证同一选择集无论分片/进程顺序如何，
    生成的输出路径完全一致，支持可靠续跑。
    """
    if mode not in MODES:
        raise ValueError(f"unsupported export mode: {mode}")
    ordered = sorted(entries, key=lambda e: e.key)
    if mode in ("raw", "payload"):
        return [(e, safe_rel(e.path)) for e in ordered]

    stems = []
    counts: Counter = Counter()
    for e in ordered:
        stem = _stem_of(safe_rel(e.path))
        stems.append(stem)
        counts[(e.pak.lower(), stem.lower())] += 1

    plan: list[tuple[Entry, str]] = []
    used: set[tuple[str, str]] = set()
    for e, stem in zip(ordered, stems):
        rel = stem
        if counts[(e.pak.lower(), stem.lower())] > 1 and e.ext != "<none>":
            rel = f"{stem}{e.ext}"
        key = (e.pak.lower(), rel.lower())
        n = 2
        while key in used:
            rel = f"{stem}~{n}"
            key = (e.pak.lower(), rel.lower())
            n += 1
        used.add(key)
        plan.append((e, rel))
    return plan


def _split_values(values: list[str] | None) -> list[str]:
    out = []
    for raw in values or []:
        for part in raw.replace(";", ",").replace(" ", ",").split(","):
            part = part.strip()
            if part:
                out.append(part)
    return out


def parse_pak_patterns(values: list[str] | None) -> list[str] | None:
    items = _split_values(values)
    if not items:
        return None
    out = []
    for p in items:
        if p.lower().endswith(".pak"):
            p = p[:-4]
        out.append(p.lower())
    return out


def parse_exts(values: list[str] | None) -> set[str] | None:
    items = _split_values(values)
    if not items:
        return None
    out = set()
    for ext in items:
        ext = ext.lower()
        if ext != "<none>" and not ext.startswith("."):
            ext = "." + ext
        out.add(ext)
    return out


def parse_nz_types(values: list[str] | None) -> set[int] | None:
    items = _split_values(values)
    if not items:
        return None
    return {int(v, 0) for v in items}


def _match_pak(pak: str, patterns: list[str] | None) -> bool:
    if patterns is None:
        return True
    stem = os.path.splitext(pak)[0].lower()
    for pat in patterns:
        if any(ch in pat for ch in "*?["):
            if fnmatch.fnmatchcase(stem, pat):
                return True
        elif stem == pat:
            return True
    return False


def select_entries(entries: list[Entry], *, paks=None, exts=None, nz_types=None,
                   match: list[str] | None = None, per_pak_limit: int | None = None,
                   limit: int | None = None, sample: int | None = None,
                   seed: int = 1) -> list[Entry]:
    needles = [m.lower() for m in (match or []) if m]
    per: Counter = Counter()
    selected: list[Entry] = []
    for e in entries:
        if not _match_pak(e.pak, paks):
            continue
        if exts is not None and e.ext not in exts:
            continue
        if nz_types is not None and e.nz not in nz_types:
            continue
        if needles:
            hay = e.key.lower()
            if not all(n in hay for n in needles):
                continue
        if per_pak_limit and per[e.pak] >= per_pak_limit:
            continue
        per[e.pak] += 1
        selected.append(e)
    if sample and sample < len(selected):
        selected = random.Random(seed).sample(selected, sample)
        selected.sort(key=lambda e: e.key)
    if limit and limit < len(selected):
        selected = selected[:limit]
    return selected


def _atomic_write(dest: str, write_fn) -> int:
    os.makedirs(os.path.dirname(dest), exist_ok=True)
    tmp = dest + ".part"
    try:
        write_fn(tmp)
        os.replace(tmp, dest)
    except Exception:
        try:
            if os.path.exists(tmp):
                os.remove(tmp)
        except OSError:
            pass
        raise
    return os.path.getsize(dest)


def _write_bytes(dest: str, data: bytes) -> int:
    def _do(tmp: str):
        with open(tmp, "wb") as fh:
            fh.write(data)
    return _atomic_write(dest, _do)


def _write_text(dest: str, text: str) -> int:
    def _do(tmp: str):
        with open(tmp, "w", encoding="utf-8") as fh:
            fh.write(text)
    return _atomic_write(dest, _do)


def _write_png(dest: str, img, png_level: int) -> int:
    def _do(tmp: str):
        img.save(tmp, "PNG", compress_level=png_level, optimize=False)
    return _atomic_write(dest, _do)


def _result(e: Entry, mode: str, status: str, kind: str, out_path: str, *,
            files: int = 0, skipped_files: int = 0, nbytes: int = 0,
            error: str = "") -> dict:
    return {
        "pak": e.pak, "path": e.path, "ext": e.ext, "nz": e.nz,
        "mode": mode, "status": status, "kind": kind,
        "files": files, "skipped_files": skipped_files, "bytes": nbytes,
        "out_path": out_path, "error": error,
    }


def export_entry(src: PakSource, e: Entry, out_dir: str, rel_out: str, *,
                 mode: str = "decoded", png_level: int = 3,
                 overwrite: bool = False) -> dict:
    """导出单个条目；所有异常都收敛为 status='failed'，不中断整批任务。"""
    try:
        pak_dir = safe_rel(e.pak)
        rel_os = rel_out.replace("/", os.sep)
        if mode in ("raw", "payload"):
            dest = os.path.join(out_dir, pak_dir, rel_os)
            if not overwrite and os.path.exists(dest):
                return _result(e, mode, "skipped", mode, dest,
                               skipped_files=1, nbytes=os.path.getsize(dest))
            data = src.raw_entry(e) if mode == "raw" else src.decode_entry(e)[0]
            n = _write_bytes(dest, data)
            return _result(e, mode, "written", mode, dest, files=1, nbytes=n)

        raw = src.raw_entry(e)
        payload, _ = src.decode_entry(e)
        plugin = plugins.get_plugin(e.ext)
        err = ""
        try:
            res = plugin.load(payload, raw, e, src)
        except Exception as ex:  # noqa: BLE001 — 与预览一致，失败降级 hex/原始字节
            err = f"{type(ex).__name__}: {ex}"
            res = plugins.get_fallback().load(payload, raw, e, src)
        kind = res["kind"]
        base = os.path.join(out_dir, pak_dir, rel_os)
        files = skipped = nbytes = 0

        def _one(dest: str, write_fn):
            nonlocal files, skipped, nbytes
            if not overwrite and os.path.exists(dest):
                skipped += 1
                nbytes += os.path.getsize(dest)
            else:
                nbytes += write_fn(dest)
                files += 1

        if kind == "scene":
            from .scene import composite
            dest = base + ".png"
            _one(dest, lambda p: _write_png(p, composite(res["scene"]), png_level))
            out_path = dest
        elif kind == "image":
            frames = res["frames"]
            if len(frames) == 1:
                dest = base + ".png"
                _one(dest, lambda p: _write_png(p, frames[0], png_level))
                out_path = dest
            else:
                out_path = base
                for j, fr in enumerate(frames):
                    fp = os.path.join(base, f"f{j:03d}.png")
                    _one(fp, lambda p, im=fr: _write_png(p, im, png_level))
        elif kind == "text":
            dest = base + ".txt"
            _one(dest, lambda p: _write_text(p, res["text"]))
            out_path = dest
        else:
            dest = base + ".bin"
            _one(dest, lambda p: _write_bytes(p, payload))
            out_path = dest

        if files == 0 and skipped > 0:
            status = "skipped"
        elif err:
            status = "fallback"
        else:
            status = "written"
        return _result(e, mode, status, kind, out_path, files=files,
                       skipped_files=skipped, nbytes=nbytes, error=err)
    except Exception as ex:  # noqa: BLE001
        return _result(e, mode, "failed", "", "", error=f"{type(ex).__name__}: {ex}")


def _init_worker(inventory: str, cache_dir: str, shdata_dir: str, cfg: dict):
    global _WORKER_SRC, _WORKER_CFG
    entries, _ = load_inventory(inventory, cache_dir, shdata_dir)
    src = PakSource(entries, shdata_dir, cache_bytes=64 * 1024 * 1024)
    src.export_full = True
    src.imgcache_dir = os.path.join(cache_dir, "imgcache")
    cfg_path = os.path.join(cache_dir, "kimi_viewer_config.json")
    if os.path.exists(cfg_path):
        plugins.load_config(cfg_path)
    _WORKER_SRC = src
    _WORKER_CFG = cfg


def _run_chunk(task: list[tuple]) -> list[dict]:
    assert _WORKER_SRC is not None
    out = []
    for row in task:
        e = Entry(*row[:7])
        out.append(export_entry(_WORKER_SRC, e, rel_out=row[7], **_WORKER_CFG))
    return out


def _entry_row(e: Entry, rel_out: str) -> tuple:
    return (e.pak, e.path, e.name, e.ext, e.offset, e.size, e.nz, rel_out)


def write_manifest(path: str, rows: list[dict]):
    os.makedirs(os.path.dirname(os.path.abspath(path)), exist_ok=True)
    ordered = sorted(rows, key=lambda r: (r["pak"], r["path"]))
    with open(path, "w", newline="", encoding="utf-8") as fh:
        writer = csv.DictWriter(fh, fieldnames=MANIFEST_FIELDS, lineterminator="\n")
        writer.writeheader()
        writer.writerows(ordered)


def run_export(entries: list[Entry], args, *, inventory: str, cache_dir: str) -> int:
    paks = parse_pak_patterns(args.pak)
    exts = parse_exts(args.exts)
    nz_types = parse_nz_types(args.nz_types)
    has_filter = any([paks, exts, nz_types, args.match, args.limit,
                      args.per_pak_limit, args.sample])
    if not has_filter and not args.all and not args.dry_run:
        print("拒绝无过滤全量导出：请指定 --pak/--exts/--nz-types/--match/--limit "
              "等过滤条件，或显式加 --all 导出全部资源（可先用 --dry-run 预览）。",
              file=sys.stderr)
        return 2

    selected = select_entries(
        entries, paks=paks, exts=exts, nz_types=nz_types, match=args.match,
        per_pak_limit=args.per_pak_limit, limit=args.limit,
        sample=args.sample, seed=args.seed,
    )
    if not selected:
        print("没有符合条件的资源条目。", file=sys.stderr)
        return 2

    plan = build_plan(selected, args.mode)
    total = len(plan)
    stored_bytes = sum(e.size for e, _ in plan)
    out_dir = os.path.abspath(args.out) if args.out else os.path.abspath(
        os.path.join(os.getcwd(), "kimi_viewer_export"))
    disambiguated = sum(
        1 for e, rel in plan
        if args.mode == "decoded" and _stem_of(safe_rel(e.path)) != rel
    )
    print(f"选中 {total:,} 个条目（存储 {stored_bytes / 1048576:.1f} MiB），"
          f"模式={args.mode}，进程数={args.jobs}，输出={out_dir}", flush=True)
    if disambiguated:
        print(f"      其中 {disambiguated:,} 个条目与同 PAK 其他资源主文件名相同，"
              f"已保留原扩展名消歧。", flush=True)

    if args.dry_run:
        by_pak = Counter(e.pak for e, _ in plan)
        by_ext = Counter(e.ext for e, _ in plan)
        print(f"dry-run：PAK {len(by_pak)} 个，扩展名 {len(by_ext)} 种，未写出任何文件。")
        for pak, n in by_pak.most_common(10):
            print(f"  {pak:20s} {n:,}")
        if len(by_pak) > 10:
            print(f"  … 其余 {len(by_pak) - 10} 个 PAK")
        print("  扩展名 Top 10：" + ", ".join(f"{k}={v:,}" for k, v in by_ext.most_common(10)))
        return 0

    os.makedirs(out_dir, exist_ok=True)
    manifest = os.path.abspath(args.manifest) if args.manifest else os.path.join(
        out_dir, "export_manifest.csv")
    cfg = {
        "out_dir": out_dir,
        "mode": args.mode,
        "png_level": args.png_level,
        "overwrite": args.overwrite,
    }
    started = time.perf_counter()
    rows: list[dict] = []
    counts: Counter = Counter()
    last_log = 0.0

    def _collect(chunk_rows: list[dict]):
        nonlocal last_log
        rows.extend(chunk_rows)
        for r in chunk_rows:
            counts[r["status"]] += 1
            counts["files"] += r["files"]
            counts["skipped_files"] += r["skipped_files"]
            counts["bytes"] += r["bytes"] if r["status"] in ("written", "fallback") else 0
        now = time.perf_counter()
        done = len(rows)
        failed = counts["failed"]
        if done == total or now - last_log >= 1.0:
            last_log = now
            print(f"  [{done:,}/{total:,}] 写入={counts['written']:,} "
                  f"跳过={counts['skipped']:,} 降级={counts['fallback']:,} "
                  f"失败={failed:,} 文件={counts['files']:,} "
                  f"新写={counts['bytes'] / 1048576:.1f} MiB "
                  f"耗时={now - started:.1f}s", flush=True)

    if args.jobs <= 1:
        src = PakSource(entries, args.shdata)
        src.export_full = True
        src.imgcache_dir = os.path.join(cache_dir, "imgcache")
        cfg_path = os.path.join(cache_dir, "kimi_viewer_config.json")
        if os.path.exists(cfg_path):
            plugins.load_config(cfg_path)
        try:
            for i in range(0, total, args.chunk):
                batch = plan[i:i + args.chunk]
                _collect([export_entry(src, e, rel_out=rel, **cfg)
                          for e, rel in batch])
        finally:
            src.close()
    else:
        tasks = [
            [_entry_row(e, rel) for e, rel in plan[i:i + args.chunk]]
            for i in range(0, total, args.chunk)
        ]
        with Pool(processes=args.jobs, initializer=_init_worker,
                  initargs=(inventory, cache_dir, args.shdata, cfg)) as pool:
            for chunk_rows in pool.imap_unordered(_run_chunk, tasks):
                _collect(chunk_rows)

    write_manifest(manifest, rows)
    elapsed = time.perf_counter() - started
    failed_rows = [r for r in rows if r["status"] == "failed"]
    fallback_rows = [r for r in rows if r["status"] == "fallback"]
    print(f"导出完成：共 {total:,} 条，写入 {counts['written']:,}，"
          f"跳过 {counts['skipped']:,}，降级 {counts['fallback']:,}，"
          f"失败 {counts['failed']:,}；新写文件 {counts['files']:,} 个 "
          f"({counts['bytes'] / 1048576:.1f} MiB)，耗时 {elapsed:.1f}s。", flush=True)
    print(f"清单：{manifest}", flush=True)
    for r in fallback_rows[:10]:
        print(f"  降级 {r['pak']}/{r['path']}: {r['error']}", flush=True)
    for r in failed_rows[:20]:
        print(f"  失败 {r['pak']}/{r['path']}: {r['error']}", file=sys.stderr, flush=True)
    return 1 if failed_rows else 0
