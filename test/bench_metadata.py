"""Compare ways to read Windows file metadata for a whole tree. Read only.

Each round walks the same disposable tree with every strategy in a shuffled
order and records wall time and this process's kernel and user CPU time:

  names       Directory enumeration only, through Python's os.scandir.
  find-std    FindFirstFileW / FindNextFileW, as OCaml's Unix.readdir uses.
              They return 8.3 short names too.
  find-basic  FindFirstFileExW with FindExInfoBasic and
              FIND_FIRST_EX_LARGE_FETCH, which skip short names.
  open-query  names, then CreateFileW + NtQueryInformationFile(FileAllInformation)
              + CloseHandle per entry. This is the engine's Windows lstat.
  by-name     names, then GetFileInformationByName(FileStatBasicByNameInfo) per
              entry, where Windows provides it.
  batched     One directory handle per folder and
              GetFileInformationByHandleEx(FileIdExtdDirectoryInfo), which
              returns attributes, times, size, reparse tag and file ID for every
              entry without opening the files.

The probe only measures cost. Whether directory entries are fresh enough to
replace per-file queries is a separate correctness question.
"""

import argparse
import ctypes
from ctypes import wintypes
import hashlib
import json
import os
from pathlib import Path
import random
import statistics
import time
from tempfile import TemporaryDirectory

kernel32 = ctypes.WinDLL("kernel32", use_last_error=True)
ntdll = ctypes.WinDLL("ntdll")
try:  # Windows 11 24H2 and later
    api_set = ctypes.WinDLL("kernelbase", use_last_error=True)
    api_set.GetFileInformationByName.argtypes = [wintypes.LPCWSTR, ctypes.c_int, ctypes.c_void_p, wintypes.ULONG]
    api_set.GetFileInformationByName.restype = wintypes.BOOL
except (OSError, AttributeError):
    api_set = None

kernel32.CreateFileW.argtypes = [wintypes.LPCWSTR, wintypes.DWORD, wintypes.DWORD, ctypes.c_void_p,
                                 wintypes.DWORD, wintypes.DWORD, wintypes.HANDLE]
kernel32.CreateFileW.restype = wintypes.HANDLE
kernel32.CloseHandle.argtypes = [wintypes.HANDLE]
kernel32.GetFileInformationByHandleEx.argtypes = [wintypes.HANDLE, ctypes.c_int, ctypes.c_void_p, wintypes.DWORD]
kernel32.GetFileInformationByHandleEx.restype = wintypes.BOOL
kernel32.GetProcessTimes.argtypes = [wintypes.HANDLE] + [ctypes.POINTER(wintypes.FILETIME)] * 4
kernel32.GetCurrentProcess.restype = wintypes.HANDLE
ntdll.NtQueryInformationFile.argtypes = [wintypes.HANDLE, ctypes.c_void_p, ctypes.c_void_p, wintypes.ULONG, ctypes.c_int]
ntdll.NtQueryInformationFile.restype = ctypes.c_long

INVALID_HANDLE = wintypes.HANDLE(-1).value
FILE_READ_ATTRIBUTES = 0x80
SHARE_ALL = 7
OPEN_EXISTING = 3
FLAG_BACKUP_SEMANTICS = 0x02000000
FLAG_OPEN_REPARSE_POINT = 0x00200000
FILE_LIST_DIRECTORY = 1
FileAllInformation = 18
FileIdExtdDirectoryInfo = 0x13
FileIdExtdDirectoryRestartInfo = 0x14
FileStatBasicByNameInfo = 1
ERROR_NO_MORE_FILES = 18

all_info = ctypes.create_string_buffer(4096)
io_status = ctypes.create_string_buffer(16)
stat_info = ctypes.create_string_buffer(256)
dir_buffer = ctypes.create_string_buffer(64 * 1024)


def cpu_ms():
    times = [wintypes.FILETIME() for _ in range(4)]
    kernel32.GetProcessTimes(kernel32.GetCurrentProcess(), *[ctypes.byref(t) for t in times])
    as_ms = lambda t: (t.dwHighDateTime << 32 | t.dwLowDateTime) / 1e4
    return as_ms(times[2]), as_ms(times[3])


def walk_names(root):
    stack, entries = [root], []
    while stack:
        with os.scandir(stack.pop()) as it:
            for entry in it:
                entries.append(entry.path)
                if entry.is_dir(follow_symlinks=False):
                    stack.append(entry.path)
    return entries


def open_query(path):
    h = kernel32.CreateFileW(path, FILE_READ_ATTRIBUTES, SHARE_ALL, None, OPEN_EXISTING,
                             FLAG_BACKUP_SEMANTICS | FLAG_OPEN_REPARSE_POINT, None)
    if h == INVALID_HANDLE:
        raise ctypes.WinError(ctypes.get_last_error())
    status = ntdll.NtQueryInformationFile(h, io_status, all_info, len(all_info), FileAllInformation)
    kernel32.CloseHandle(h)
    if status < 0 and status & 0xFFFFFFFF != 0x80000005:  # buffer overflow is a warning
        raise OSError(f"NtQueryInformationFile {status & 0xFFFFFFFF:#x}")


def by_name(path):
    if not api_set.GetFileInformationByName(path, FileStatBasicByNameInfo, stat_info, len(stat_info)):
        raise ctypes.WinError(ctypes.get_last_error())


def batched(root):
    """Return the number of entries read through directory handles."""
    stack, count = [root], 0
    while stack:
        folder = stack.pop()
        h = kernel32.CreateFileW(folder, FILE_LIST_DIRECTORY, SHARE_ALL, None, OPEN_EXISTING,
                                 FLAG_BACKUP_SEMANTICS | FLAG_OPEN_REPARSE_POINT, None)
        if h == INVALID_HANDLE:
            raise ctypes.WinError(ctypes.get_last_error())
        try:
            info_class = FileIdExtdDirectoryRestartInfo
            while kernel32.GetFileInformationByHandleEx(h, info_class, dir_buffer, len(dir_buffer)):
                info_class = FileIdExtdDirectoryInfo
                offset = 0
                while True:
                    # FILE_ID_EXTD_DIR_INFO: NextEntryOffset@0, FileAttributes@56,
                    # FileNameLength@60, FileId@72 (16 bytes), FileName@88.
                    next_offset = int.from_bytes(dir_buffer[offset:offset + 4], "little")
                    attrs = int.from_bytes(dir_buffer[offset + 56:offset + 60], "little")
                    name_len = int.from_bytes(dir_buffer[offset + 60:offset + 64], "little")
                    name = dir_buffer[offset + 88:offset + 88 + name_len].decode("utf-16-le")
                    if name not in (".", ".."):
                        count += 1
                        if attrs & 0x10 and not attrs & 0x400:
                            stack.append(os.path.join(folder, name))
                    if not next_offset:
                        break
                    offset += next_offset
            if ctypes.get_last_error() != ERROR_NO_MORE_FILES:
                raise ctypes.WinError(ctypes.get_last_error())
        finally:
            kernel32.CloseHandle(h)
    return count


class WIN32_FIND_DATAW(ctypes.Structure):
    _fields_ = [("dwFileAttributes", wintypes.DWORD), ("times", wintypes.FILETIME * 3),
                ("nFileSizeHigh", wintypes.DWORD), ("nFileSizeLow", wintypes.DWORD),
                ("dwReserved0", wintypes.DWORD), ("dwReserved1", wintypes.DWORD),
                ("cFileName", wintypes.WCHAR * 260), ("cAlternateFileName", wintypes.WCHAR * 14)]


kernel32.FindFirstFileExW.argtypes = [wintypes.LPCWSTR, ctypes.c_int, ctypes.c_void_p, ctypes.c_int,
                                      ctypes.c_void_p, wintypes.DWORD]
kernel32.FindFirstFileExW.restype = wintypes.HANDLE
kernel32.FindNextFileW.argtypes = [wintypes.HANDLE, ctypes.c_void_p]
kernel32.FindClose.argtypes = [wintypes.HANDLE]


def find_walk(root, basic):
    stack, count, data = [root], 0, WIN32_FIND_DATAW()
    level, flags = (1, 2) if basic else (0, 0)  # FindExInfoBasic, FIND_FIRST_EX_LARGE_FETCH
    while stack:
        folder = stack.pop()
        h = kernel32.FindFirstFileExW(folder + "\\*", level, ctypes.byref(data), 0, None, flags)
        if h == INVALID_HANDLE:
            raise ctypes.WinError(ctypes.get_last_error())
        try:
            while True:
                name = data.cFileName
                if name not in (".", ".."):
                    count += 1
                    if data.dwFileAttributes & 0x10 and not data.dwFileAttributes & 0x400:
                        stack.append(os.path.join(folder, name))
                if not kernel32.FindNextFileW(h, ctypes.byref(data)):
                    break
        finally:
            kernel32.FindClose(h)
    return count


def make_tree(root, files):
    stamp = int(time.time()) - 86400
    for i in range(files):
        path = root / f"folder-{i // 100:05d}" / f"file-{i:07d}.dat"
        if i % 100 == 0:
            path.parent.mkdir()
        path.write_bytes(hashlib.sha256(str(i).encode()).digest())
        os.utime(path, (stamp, stamp))


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("scratch", type=Path, help="Existing scratch directory")
    parser.add_argument("--target", required=True, help="Storage description, without private paths")
    parser.add_argument("--files", type=int, default=10000)
    parser.add_argument("--rounds", type=int, default=5)
    parser.add_argument("--out", type=Path)
    args = parser.parse_args()
    strategies = ["names", "find-std", "find-basic", "open-query", "batched"] + (["by-name"] if api_set else [])
    with TemporaryDirectory(dir=args.scratch.resolve(strict=True), prefix="velo-metadata-") as tmp:
        root = Path(tmp)
        make_tree(root, args.files)
        expected = len(walk_names(str(root)))  # also the untimed first read
        results = {s: [] for s in strategies}
        for rnd in range(1, args.rounds + 1):
            order = random.sample(strategies, len(strategies))
            for strategy in order:
                k0, u0 = cpu_ms()
                t0 = time.perf_counter()
                if strategy == "batched":
                    count = batched(str(root))
                elif strategy.startswith("find-"):
                    count = find_walk(str(root), strategy == "find-basic")
                else:
                    entries = walk_names(str(root))
                    count = len(entries)
                    query = {"open-query": open_query, "by-name": by_name}.get(strategy)
                    if query:
                        for path in entries:
                            query(path)
                wall = 1000 * (time.perf_counter() - t0)
                k1, u1 = cpu_ms()
                if count != expected:
                    raise RuntimeError(f"{strategy} saw {count} entries, expected {expected}")
                row = dict(target=args.target, files=args.files, entries=count, round=rnd, strategy=strategy,
                           wall_ms=round(wall, 3), kernel_ms=k1 - k0, user_ms=u1 - u0)
                results[strategy].append(row)
                if args.out:
                    with args.out.open("a", encoding="utf-8") as out:
                        print(json.dumps(row), file=out)
    print(f"| Strategy ({expected:,} entries) | Wall ms median [min, max] | Kernel ms | User ms | µs per entry |")
    print("|---|---:|---:|---:|---:|")
    for strategy, rows in results.items():
        wall = [r["wall_ms"] for r in rows]
        med = statistics.median(wall)
        print(f"| {strategy} | {med:,.1f} [{min(wall):,.1f}, {max(wall):,.1f}] | "
              f"{statistics.median(r['kernel_ms'] for r in rows):,.0f} | "
              f"{statistics.median(r['user_ms'] for r in rows):,.0f} | {1000 * med / expected:.1f} |")


if __name__ == "__main__":
    main()
