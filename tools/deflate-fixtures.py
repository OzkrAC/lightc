#!/usr/bin/env python3
"""lightc: make the fixtures of tests/test_inflate.c in tests/fixtures/deflate/.

Run by hand, from any directory, and commit what it writes:

    python3 tools/deflate-fixtures.py

It makes them all again, byte for byte, with gzip 1.14 and the zlib 1.3.2
of python3's zlib module, the versions they were made with; with others the
encoders may choose other blocks or matches, so it stops unless given
--any-version, and then the test still passes but git shows a diff.

original.bin is the bytes every fixture decodes to, 45,056 bytes made here
from splitmix64's numbers, the same on every machine, in parts that each
exercise the decoder:

  - 2048 bytes of noise, which no encoder can shorten;
  - text of words from a vocabulary of the generator's, matches of every
    distance up to a few KiB;
  - runs of one byte, 1 to 300 long: matches of distance 1 and of the
    longest length, 258;
  - patterns of 3, 5 and 7 bytes repeated: matches shorter than their
    distance's eight bytes;
  - little-endian counters: matches of distance 4 and 8;
  - more text, up to offset 32000, where the 2048 bytes of noise come again:
    matches of distance 32000, as no nearer one can be found, close to the
    farthest that zlib and gzip reach, 32506 (32 KiB less their lookahead
    of 262); tests/test_inflate.c makes one of 32768 itself;
  - text to the end.

The fixtures, each the whole of original.bin:

  gzip-1.gz ... gzip-9.gz   gzip -1 -n to gzip -9 -n: each level, no name or time
  gzip-named.gz             gzip -6 of a file named original.bin with an mtime
                            of 2023-11-14 22:13:20 UTC: FNAME and MTIME set
  gzip-fields.gz            a header made here with FEXTRA (two subfields),
                            FNAME, FCOMMENT and FHCRC, the header CRC from
                            zlib's crc32, then zlib's level 6 and gzip's trailer
  zlib-filtered.deflate     raw DEFLATE from zlib at level 6, Z_FILTERED
  zlib-huffman.deflate      Z_HUFFMAN_ONLY: literals only
  zlib-rle.deflate          Z_RLE: matches of distance 1 only
  zlib-fixed.deflate        Z_FIXED: fixed Huffman codes only
  zlib-stored.deflate       level 0: stored blocks only
"""

import os
import shutil
import struct
import subprocess
import sys
import tempfile
import zlib

GZIP_VERSION = "gzip 1.14"
ZLIB_VERSION = "1.3.2"
SIZE = 45056
MTIME = 1700000000

HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.join(HERE, "..", "tests", "fixtures", "deflate")


class SplitMix64:
    """splitmix64, as tests/test_digest.c's pattern uses it."""

    def __init__(self, seed):
        self.state = seed

    def next(self):
        self.state = (self.state + 0x9E3779B97F4A7C15) & 0xFFFFFFFFFFFFFFFF
        z = self.state
        z = ((z ^ (z >> 30)) * 0xBF58476D1CE4E5B9) & 0xFFFFFFFFFFFFFFFF
        z = ((z ^ (z >> 27)) * 0x94D049BB133111EB) & 0xFFFFFFFFFFFFFFFF
        return z ^ (z >> 31)

    def below(self, n):
        return self.next() % n

    def bytes(self, n):
        out = bytearray()
        while len(out) < n:
            out += self.next().to_bytes(8, "little")
        return bytes(out[:n])


def text(rng, vocabulary, n):
    out = bytearray()
    while len(out) < n:
        sentence = [vocabulary[rng.below(len(vocabulary))] for _ in range(3 + rng.below(12))]
        out += (" ".join(sentence).capitalize() + ". ").encode()
        if rng.below(6) == 0:
            out += b"\n"
    return bytes(out[:n])


def original():
    rng = SplitMix64(20261203)
    letters = "etaoinshrdlucmfwypvbgkjqxz"
    vocabulary = []
    for _ in range(300):
        word = "".join(letters[min(rng.below(26), rng.below(26))] for _ in range(1 + rng.below(9)))
        vocabulary.append(word)
    noise = rng.bytes(2048)
    data = bytearray(noise)
    data += text(rng, vocabulary, 10000)
    for _ in range(40):
        data += bytes([rng.below(256)]) * (1 + rng.below(300))
    for size in (3, 5, 7):
        data += rng.bytes(size) * (200 // size + rng.below(200))
    for i in range(1024):
        data += struct.pack("<I", 0x01000000 + i * 3)
    data += text(rng, vocabulary, 32000 - len(data))
    assert len(data) == 32000
    data += noise
    data += text(rng, vocabulary, SIZE - len(data))
    assert len(data) == SIZE
    return bytes(data)


def deflate(data, level, strategy):
    c = zlib.compressobj(level, zlib.DEFLATED, -15, 8, strategy)
    return c.compress(data) + c.flush()


def gzip_fields(data):
    """A gzip member with every optional header field."""
    flags = 2 | 4 | 8 | 16  # FHCRC, FEXTRA, FNAME, FCOMMENT
    header = bytearray(b"\x1f\x8b\x08" + bytes([flags]) + struct.pack("<I", MTIME) + b"\x00\x03")
    extra = b"lc" + struct.pack("<H", 5) + b"hello" + b"x\x00" + struct.pack("<H", 0)
    header += struct.pack("<H", len(extra)) + extra
    header += b"original.bin\x00"
    header += b"a member with every field of the header\x00"
    header += struct.pack("<H", zlib.crc32(header) & 0xFFFF)
    trailer = struct.pack("<II", zlib.crc32(data), len(data) & 0xFFFFFFFF)
    return bytes(header) + deflate(data, 6, zlib.Z_DEFAULT_STRATEGY) + trailer


def gzip_of(args, path):
    return subprocess.run(["gzip"] + args + ["-c", path], check=True, capture_output=True).stdout


def main():
    gzip_version = subprocess.run(["gzip", "--version"], check=True, capture_output=True,
                                  text=True).stdout.splitlines()[0]
    versions_ok = gzip_version == GZIP_VERSION and zlib.ZLIB_RUNTIME_VERSION == ZLIB_VERSION
    if not versions_ok and "--any-version" not in sys.argv[1:]:
        sys.exit(f"deflate-fixtures.py: {gzip_version} and zlib {zlib.ZLIB_RUNTIME_VERSION}, "
                 f"not {GZIP_VERSION} and zlib {ZLIB_VERSION}, would make other fixtures; "
                 "give --any-version to make them anyway")

    data = original()
    os.makedirs(OUT, exist_ok=True)
    files = {"original.bin": data}

    work = tempfile.mkdtemp()
    try:
        path = os.path.join(work, "original.bin")
        with open(path, "wb") as f:
            f.write(data)
        os.utime(path, (MTIME, MTIME))
        for level in range(1, 10):
            files[f"gzip-{level}.gz"] = gzip_of([f"-{level}", "-n"], path)
        files["gzip-named.gz"] = gzip_of(["-6", "-N"], path)
    finally:
        shutil.rmtree(work)

    files["gzip-fields.gz"] = gzip_fields(data)
    files["zlib-filtered.deflate"] = deflate(data, 6, zlib.Z_FILTERED)
    files["zlib-huffman.deflate"] = deflate(data, 6, zlib.Z_HUFFMAN_ONLY)
    files["zlib-rle.deflate"] = deflate(data, 6, zlib.Z_RLE)
    files["zlib-fixed.deflate"] = deflate(data, 6, zlib.Z_FIXED)
    files["zlib-stored.deflate"] = deflate(data, 0, zlib.Z_DEFAULT_STRATEGY)

    # Each must decode to data, by zlib, before it is written.
    for name, blob in files.items():
        if name == "original.bin":
            continue
        wbits = 31 if name.endswith(".gz") else -15
        assert zlib.decompress(blob, wbits) == data, name

    total = 0
    for name, blob in sorted(files.items()):
        with open(os.path.join(OUT, name), "wb") as f:
            f.write(blob)
        total += len(blob)
        print(f"{len(blob):8d}  {name}")
    print(f"{total:8d}  in all")


if __name__ == "__main__":
    main()
