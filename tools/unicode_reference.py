"""Regenerate test/unicode_reference.txt with Python's Unicode 16 database."""
from hashlib import blake2b
from pathlib import Path
from unicodedata import normalize, unidata_version

from gen_unicode_tables import is_surrogate, simple_casefold


def plane_digest(plane):
    digest = blake2b(digest_size=32)
    for cp in range(plane << 16, (plane + 1) << 16):
        if is_surrogate(cp):
            continue
        ch = chr(cp)
        nfd = normalize("NFD", ch)
        folded = "".join(chr(simple_casefold(ord(c))) for c in nfd)
        # Exercise combining class order on both sides of the scalar.
        ordered = normalize("NFD", "\u0301" + ch + "\u0327")
        for value in (nfd, normalize("NFC", ch), folded, ordered):
            data = value.encode()
            digest.update(bytes([len(data)]) + data)
        digest.update(ch.encode("utf-16le") + b"\0\0")
    return digest.hexdigest()


if __name__ == "__main__":
    if unidata_version != "16.0.0":
        raise SystemExit(f"Expected Unicode 16.0.0, got {unidata_version}")
    dest = Path(__file__).resolve().parents[1] / "test" / "unicode_reference.txt"
    lines = [unidata_version] + [plane_digest(i) for i in range(17)]
    dest.write_text("\n".join(lines) + "\n", encoding="ascii", newline="\n")
