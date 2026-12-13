"""Check when NTFS directory entries disagree with the file's own metadata.

Compare could read size, times, attributes and file ID for a whole folder
through GetFileInformationByHandleEx(FileIdExtdDirectoryInfo) instead of
opening each file. NTFS keeps a copy of those fields in the directory entry
and updates it lazily. Each case below changes a file in a disposable folder,
then compares the directory entry with NtQueryInformationFile on the file.
A case is "stale" if Compare would read a different size, modification time,
change time, attribute set or file ID from the entry.

Writes only inside a new temporary folder under the given scratch directory.
"""

import argparse
import ctypes
from ctypes import wintypes
import json
import mmap
import os
from pathlib import Path
import platform
import subprocess
import time
from tempfile import TemporaryDirectory

kernel32 = ctypes.WinDLL("kernel32", use_last_error=True)
ntdll = ctypes.WinDLL("ntdll")
kernel32.CreateFileW.argtypes = [wintypes.LPCWSTR, wintypes.DWORD, wintypes.DWORD, ctypes.c_void_p,
                                 wintypes.DWORD, wintypes.DWORD, wintypes.HANDLE]
kernel32.CreateFileW.restype = wintypes.HANDLE
kernel32.CloseHandle.argtypes = [wintypes.HANDLE]
kernel32.GetFileInformationByHandleEx.argtypes = [wintypes.HANDLE, ctypes.c_int, ctypes.c_void_p, wintypes.DWORD]
kernel32.GetFileInformationByHandleEx.restype = wintypes.BOOL
kernel32.WriteFile.argtypes = [wintypes.HANDLE, ctypes.c_void_p, wintypes.DWORD,
                               ctypes.POINTER(wintypes.DWORD), ctypes.c_void_p]
kernel32.SetFileTime.argtypes = [wintypes.HANDLE, ctypes.c_void_p, ctypes.c_void_p, ctypes.c_void_p]
kernel32.SetEndOfFile.argtypes = [wintypes.HANDLE]
kernel32.SetFilePointerEx.argtypes = [wintypes.HANDLE, ctypes.c_int64, ctypes.c_void_p, wintypes.DWORD]
kernel32.FlushFileBuffers.argtypes = [wintypes.HANDLE]
kernel32.CreateHardLinkW.argtypes = [wintypes.LPCWSTR, wintypes.LPCWSTR, ctypes.c_void_p]
kernel32.CreateHardLinkW.restype = wintypes.BOOL
ntdll.NtQueryInformationFile.argtypes = [wintypes.HANDLE, ctypes.c_void_p, ctypes.c_void_p, wintypes.ULONG, ctypes.c_int]
ntdll.NtQueryInformationFile.restype = ctypes.c_long

INVALID_HANDLE = wintypes.HANDLE(-1).value
GENERIC_READ, GENERIC_WRITE = 0x80000000, 0x40000000
FILE_READ_ATTRIBUTES, FILE_WRITE_ATTRIBUTES, FILE_LIST_DIRECTORY = 0x80, 0x100, 1
SHARE_ALL, OPEN_EXISTING = 7, 3
FLAG_BACKUP_SEMANTICS, FLAG_OPEN_REPARSE_POINT = 0x02000000, 0x00200000
FileAllInformation = 18
FileIdExtdDirectoryInfo, FileIdExtdDirectoryRestartInfo = 0x13, 0x14
ERROR_NO_MORE_FILES = 18
FIELDS = ("size", "mtime", "ctime", "attrs", "file_id", "links")


def check(ok, what):
    if not ok:
        raise ctypes.WinError(ctypes.get_last_error(), what)


def u(buf, offset, size):
    return int.from_bytes(buf[offset:offset + size], "little")


def open_handle(path, access, flags=0):
    h = kernel32.CreateFileW(str(path), access, SHARE_ALL, None, OPEN_EXISTING,
                             FLAG_BACKUP_SEMANTICS | FLAG_OPEN_REPARSE_POINT | flags, None)
    check(h != INVALID_HANDLE, f"open {path}")
    return h


def file_query(path):
    """What the engine's Windows lstat reads, through a handle to the file."""
    buf, iosb = ctypes.create_string_buffer(4096), ctypes.create_string_buffer(16)
    h = open_handle(path, FILE_READ_ATTRIBUTES)
    try:
        status = ntdll.NtQueryInformationFile(h, iosb, buf, len(buf), FileAllInformation)
        if status < 0 and status & 0xFFFFFFFF != 0x80000005:
            raise OSError(f"NtQueryInformationFile {status & 0xFFFFFFFF:#x}")
    finally:
        kernel32.CloseHandle(h)
    # FILE_ALL_INFORMATION: Basic (times @0..31, attrs @32), Standard
    # (EndOfFile @48, NumberOfLinks @56), Internal (IndexNumber @64).
    return dict(mtime=u(buf, 16, 8), ctime=u(buf, 24, 8), attrs=u(buf, 32, 4),
                size=u(buf, 48, 8), links=u(buf, 56, 4), file_id=u(buf, 64, 8))


def directory_entries(folder):
    """Every entry of [folder] from FileIdExtdDirectoryInfo, by name."""
    buf, result = ctypes.create_string_buffer(64 * 1024), {}
    h = open_handle(folder, FILE_LIST_DIRECTORY)
    try:
        info_class = FileIdExtdDirectoryRestartInfo
        while kernel32.GetFileInformationByHandleEx(h, info_class, buf, len(buf)):
            info_class, offset = FileIdExtdDirectoryInfo, 0
            while True:
                name_len = u(buf, offset + 60, 4)
                name = buf[offset + 88:offset + 88 + name_len].decode("utf-16-le")
                # FILE_ID_EXTD_DIR_INFO has no link count.
                result[name] = dict(mtime=u(buf, offset + 24, 8), ctime=u(buf, offset + 32, 8),
                                    size=u(buf, offset + 40, 8), attrs=u(buf, offset + 56, 4),
                                    reparse_tag=u(buf, offset + 68, 4), file_id=u(buf, offset + 72, 16),
                                    links=None)
                if not u(buf, offset, 4):
                    break
                offset += u(buf, offset, 4)
        check(ctypes.get_last_error() == ERROR_NO_MORE_FILES, f"list {folder}")
    finally:
        kernel32.CloseHandle(h)
    return result


def compare(path):
    entry = directory_entries(path.parent)[path.name]
    real = file_query(path)
    # Compare ignores the archive bit and NTFS's own indexing flags.
    mask = ~(0x20 | 0x2000)
    differ = [f for f in FIELDS if f != "links" and
              ((entry[f] & mask) != (real[f] & mask) if f == "attrs" else entry[f] != real[f])]
    return differ, entry, real


def win_write(h, data):
    written = wintypes.DWORD()
    check(kernel32.WriteFile(h, data, len(data), ctypes.byref(written), None), "write")


def run_cases(root):
    results = []

    def record(case, path, note=""):
        differ, entry, real = compare(path)
        results.append(dict(case=case, stale=differ, links=real["links"], note=note,
                            entry={k: entry[k] for k in FIELDS if k != "links"},
                            file={k: real[k] for k in FIELDS}))

    def new_file(name, data=b"x" * 32, folder=root):
        path = folder / name
        path.write_bytes(data)
        past = time.time() - 86400
        os.utime(path, (past, past))
        return path

    # 1. Written and closed: the baseline Compare relies on.
    p = new_file("closed.dat")
    p.write_bytes(b"y" * 100)
    record("write then close", p)

    # 2. A writer still has the file open.
    p = new_file("open-writer.dat")
    h = open_handle(p, GENERIC_WRITE)
    try:
        kernel32.SetFilePointerEx(h, 0, None, 2)
        win_write(h, b"z" * 4096)
        record("append, handle still open", p)
        kernel32.FlushFileBuffers(h)
        record("append, flushed, handle still open", p)
    finally:
        kernel32.CloseHandle(h)
    record("append, then closed", p)

    # 3. Same size, new content and time, writer still open.
    p = new_file("same-size.dat")
    h = open_handle(p, GENERIC_WRITE)
    try:
        win_write(h, b"q" * 32)
        record("overwrite same size, handle still open", p)
    finally:
        kernel32.CloseHandle(h)
    record("overwrite same size, then closed", p)

    # 4. Another program keeps a read handle open while a writer closes.
    p = new_file("reader-open.dat")
    reader = open_handle(p, GENERIC_READ)
    try:
        with open(p, "ab") as f:
            f.write(b"r" * 1000)
        record("append and close while a reader stays open", p)
    finally:
        kernel32.CloseHandle(reader)
    record("append, after the reader closed", p)

    # 5. Times and attributes set through a handle.
    p = new_file("settime.dat")
    h = open_handle(p, FILE_WRITE_ATTRIBUTES)
    try:
        t = ctypes.c_int64(133_000_000_000_000_000)
        check(kernel32.SetFileTime(h, None, None, ctypes.byref(t)), "SetFileTime")
        record("SetFileTime, handle still open", p)
    finally:
        kernel32.CloseHandle(h)
    record("SetFileTime, then closed", p)
    p = new_file("readonly.dat")
    os.chmod(p, 0o444)
    record("set read-only", p)
    os.chmod(p, 0o666)

    # 6. Truncate through an open handle.
    p = new_file("truncate.dat", b"t" * 5000)
    h = open_handle(p, GENERIC_WRITE)
    try:
        kernel32.SetFilePointerEx(h, 10, None, 0)
        check(kernel32.SetEndOfFile(h), "SetEndOfFile")
        record("truncate, handle still open", p)
    finally:
        kernel32.CloseHandle(h)
    record("truncate, then closed", p)

    # 7. A memory-mapped writer.
    p = new_file("mapped.dat", b"m" * 8192)
    with open(p, "r+b") as f:
        with mmap.mmap(f.fileno(), 0) as m:
            m[0:4] = b"MMMM"
            m.flush()
            record("mapped write, mapping open", p)
    record("mapped write, then closed", p)

    # 8. Hard links: change the file through the other name.
    a, b = root / "links-a", root / "links-b"
    a.mkdir()
    b.mkdir()
    p = new_file("linked.dat", folder=a)
    other = b / "linked.dat"
    check(kernel32.CreateHardLinkW(str(other), str(p), None), "CreateHardLinkW")
    record("hard link created", p)
    with open(other, "ab") as f:
        f.write(b"h" * 777)
    record("hard link, other name appended and closed", p)
    file_query(p)
    record("hard link, after a query through this name", p)
    with open(p, "rb") as f:
        f.read()
    record("hard link, after reading through this name", p)
    with open(other, "r+b") as f:
        f.write(b"H")
    os.utime(other, (time.time() - 3600, time.time() - 3600))
    record("hard link, other name same-size edit and time reset", p)
    os.unlink(other)
    record("hard link, other name deleted", p)

    # 9. Replacement by rename keeps the entry consistent with the new file.
    p = new_file("renamed.dat")
    tmp = new_file("renamed.tmp", b"n" * 64)
    os.replace(tmp, p)
    record("replace by rename", p)

    # 10. Symbolic links and junctions: the entry reports the reparse tag.
    target = new_file("target.dat")
    link = root / "symlink.dat"
    try:
        os.symlink(target, link)
        entry = directory_entries(root)[link.name]
        results.append(dict(case="symbolic link", stale=[], note=f"reparse tag {entry['reparse_tag']:#x}",
                            entry={k: entry[k] for k in FIELDS if k != "links"}, file=file_query(link)))
    except OSError as e:
        results.append(dict(case="symbolic link", stale=None, note=f"not created: {e.strerror}"))
    junction = root / "junction"
    run = subprocess.run(["cmd", "/c", "mklink", "/J", str(junction), str(a)], capture_output=True)
    if run.returncode == 0:
        entry = directory_entries(root)[junction.name]
        results.append(dict(case="junction", stale=[], note=f"reparse tag {entry['reparse_tag']:#x}"))
    return results


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("scratch", type=Path, help="Existing scratch directory")
    parser.add_argument("--target", required=True, help="Storage description, without private paths")
    parser.add_argument("--out", type=Path)
    args = parser.parse_args()
    with TemporaryDirectory(dir=args.scratch.resolve(strict=True), prefix="velo-entries-") as tmp:
        results = run_cases(Path(tmp))
    print(f"| Case ({args.target}, Windows {platform.version()}) | Entry differs in | Links |")
    print("|---|---|---:|")
    for r in results:
        stale = "not run" if r["stale"] is None else (", ".join(r["stale"]) or "nothing")
        print(f"| {r['case']} | {stale}{' (' + r['note'] + ')' if r.get('note') else ''} | {r.get('links', '')} |")
        if args.out:
            with args.out.open("a", encoding="utf-8") as out:
                print(json.dumps(dict(target=args.target, windows=platform.version(), **r)), file=out)


if __name__ == "__main__":
    main()
