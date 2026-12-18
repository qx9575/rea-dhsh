"""入口：python tools/kimi_viewer.py [gui|export] ...（无子命令时默认打开 GUI）"""
from __future__ import annotations

import argparse
import os
import sys
import time

# __main__.py 位于 <repo>/tools/kimi_viewer/ 下，仓库根 = 向上三层
ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
sys.path.insert(0, os.path.join(ROOT, "tools"))

# 索引与缓存默认放在「当前工作目录」下的专门目录，不找仓库根
DATA_DIR_NAME = "kimi_viewer_data"
DEFAULT_SHDATA = r"D:\software\dhsh\shdata"


def build_parser() -> argparse.ArgumentParser:
    data_dir = os.path.join(os.getcwd(), DATA_DIR_NAME)
    common = argparse.ArgumentParser(add_help=False)
    common.add_argument("--shdata", default=DEFAULT_SHDATA, help="PAK 所在目录")
    common.add_argument("--inventory", default=None,
                        help=f"索引路径（默认 <当前目录>/{DATA_DIR_NAME}/pak_inventory.json）")
    common.add_argument("--cache-dir", default=None,
                        help=f"缓存/配置目录（默认 <当前目录>/{DATA_DIR_NAME}）")

    ap = argparse.ArgumentParser(
        prog="kimi_viewer",
        description="kimi_viewer — PAK 资源查看器与命令行导出工具",
    )
    sub = ap.add_subparsers(dest="command")

    gui = sub.add_parser("gui", parents=[common],
                         help="打开图形查看器（不带子命令时的默认行为）")
    gui.set_defaults(command="gui")

    ex = sub.add_parser(
        "export", parents=[common],
        help="命令行导出资源（无需窗口，支持多进程全量导出与断点续跑）",
        description="命令行导出 PAK 资源；未指定过滤条件时需显式加 --all。",
    )
    ex.add_argument("--out", default=None,
                    help="输出根目录（默认 <当前目录>/kimi_viewer_export）")
    ex.add_argument("--all", action="store_true",
                    help="显式导出全部 PAK 的全部资源")
    ex.add_argument("--pak", nargs="*",
                    help="PAK 主名/通配符，如 ui config 或 'player*'（不带 .pak 也可）")
    ex.add_argument("--exts", nargs="*",
                    help="扩展名过滤，如 .apg,.a16 或 csv lua（<none> 表示无扩展名）")
    ex.add_argument("--nz-types", nargs="*",
                    help="NZ 类型过滤，如 0 0x0a 0x0b -1（-1 为非 NZ）")
    ex.add_argument("--match", action="append",
                    help="路径子串过滤（不区分大小写，可重复，需全部命中）")
    ex.add_argument("--limit", type=int, help="最多导出的条目数")
    ex.add_argument("--per-pak-limit", type=int, help="每个 PAK 最多导出的条目数")
    ex.add_argument("--sample", type=int, help="过滤后随机抽样 N 条")
    ex.add_argument("--seed", type=int, default=1, help="抽样随机种子（默认 1）")
    ex.add_argument("--mode", choices=("decoded", "raw", "payload"), default="decoded",
                    help="decoded=插件解码(默认)；payload=仅 NZ 解压；raw=原始存储字节")
    ex.add_argument("--jobs", type=int, default=min(8, os.cpu_count() or 4),
                    help="并行进程数（默认 min(8, CPU 核数)）；1 表示当前进程内执行")
    ex.add_argument("--chunk", type=int, default=100, help="每个任务分片的条目数（默认 100）")
    ex.add_argument("--png-level", type=int, default=3, choices=range(0, 10),
                    metavar="0-9", help="PNG 压缩级别（默认 3）")
    ex.add_argument("--overwrite", action="store_true",
                    help="覆盖已存在产物（默认逐文件跳过，支持中断续跑）")
    ex.add_argument("--manifest", default=None,
                    help="CSV 清单路径（默认 <out>/export_manifest.csv）")
    ex.add_argument("--dry-run", action="store_true",
                    help="只统计选中条目与分布，不写出任何文件")
    ex.set_defaults(command="export")
    return ap


def _resolve_paths(args) -> tuple[str, str]:
    data_dir = os.path.join(os.getcwd(), DATA_DIR_NAME)
    inventory = args.inventory or os.path.join(data_dir, "pak_inventory.json")
    cache_dir = args.cache_dir or data_dir
    return inventory, cache_dir


def _load_entries(args):
    from kimi_viewer.source import load_inventory

    inventory, cache_dir = _resolve_paths(args)
    t0 = time.perf_counter()

    def _progress(fn, i, total):
        print(f"      [{i}/{total}] {fn}（已耗时 {time.perf_counter() - t0:.1f}s）",
              flush=True)

    if not os.path.exists(inventory):
        print(f"索引 {inventory} 不存在：将直接扫描 {args.shdata} 下的 .pak "
              f"全量重建（一次性，逐包打印进度），并重新生成该索引文件。", flush=True)
    else:
        print(f"加载索引 {inventory} …", flush=True)
    entries, stale = load_inventory(
        inventory, cache_dir, args.shdata, progress=_progress)
    print(f"      索引就绪：{len(entries):,} 个条目，耗时 {time.perf_counter() - t0:.1f}s",
          flush=True)
    if stale:
        print(f"      注意：{len(stale)} 个 PAK 在索引生成后被更新，已实时重建："
              f"{', '.join(stale)}", flush=True)
    return entries, inventory, cache_dir


def _cmd_gui(args) -> int:
    if args.inventory is None or args.cache_dir is None:
        args.inventory, args.cache_dir = _resolve_paths(args)

    from kimi_viewer.qtcompat import QT_BIND
    from kimi_viewer.source import PakSource

    print(f"[1/3] Qt 绑定：{QT_BIND}", flush=True)
    print("[2/3] 准备资源索引 …（缓存命中约 2s；缺失时全量重建并打印进度）", flush=True)
    entries, _, _ = _load_entries(args)
    src = PakSource(entries, args.shdata)
    src.config_path = os.path.join(args.cache_dir, "kimi_viewer_config.json")
    src.imgcache_dir = os.path.join(args.cache_dir, "imgcache")

    print("[3/3] 打开主窗口 …", flush=True)
    from kimi_viewer.app import run

    code = run(src)
    print("窗口已关闭，退出。", flush=True)
    return code


def _cmd_export(args) -> int:
    if args.limit is not None and args.limit < 1:
        print("错误：--limit 必须 >= 1", file=sys.stderr)
        return 2
    if args.per_pak_limit is not None and args.per_pak_limit < 1:
        print("错误：--per-pak-limit 必须 >= 1", file=sys.stderr)
        return 2
    if args.sample is not None and args.sample < 1:
        print("错误：--sample 必须 >= 1", file=sys.stderr)
        return 2
    args.jobs = max(1, args.jobs)
    args.chunk = max(1, args.chunk)

    from kimi_viewer.exporter import run_export

    entries, inventory, cache_dir = _load_entries(args)
    return run_export(entries, args, inventory=inventory, cache_dir=cache_dir)


def main(argv: list[str] | None = None) -> int:
    argv = list(sys.argv[1:] if argv is None else argv)
    if not argv or argv[0] not in ("gui", "export", "-h", "--help"):
        argv = ["gui", *argv]
    ap = build_parser()
    args = ap.parse_args(argv)
    if not os.path.isdir(args.shdata):
        print(f"错误：PAK 目录不存在：{args.shdata}（可用 --shdata 指定）",
              file=sys.stderr)
        return 2
    if args.command == "export":
        return _cmd_export(args)
    return _cmd_gui(args)


if __name__ == "__main__":
    sys.exit(main())
