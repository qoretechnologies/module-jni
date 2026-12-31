# Copyright 2026 Qore Technologies, s.r.o.
# SPDX-License-Identifier: MIT
"""Common code of the build-patched-jar.py scripts: pinned downloads and an archive writer that copies the unchanged
members of a release jar with their upstream compressed bytes."""

import hashlib
import shutil
import struct
import urllib.request
import zipfile
import zlib

# seconds without data after which a download fails
DOWNLOAD_TIMEOUT = 60

# ZIP record signatures
LOCAL_HEADER = 0x04034b50
CENTRAL_HEADER = 0x02014b50
END_OF_CENTRAL_DIR = 0x06054b50
# general purpose flag bits: sizes in a data descriptor, UTF-8 names
FLAG_DATA_DESCRIPTOR = 0x08
FLAG_UTF8 = 0x800


def sha256(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for block in iter(lambda: f.read(1 << 20), b""):
            h.update(block)
    return h.hexdigest()


def fetch(item, cache):
    """Returns the cached input (name, URL, sha256), downloading it first if needed; a download is verified before it is cached"""
    name, url, digest = item
    path = cache / name
    if not path.exists():
        tmp = cache / (name + ".part")
        try:
            with urllib.request.urlopen(url, timeout=DOWNLOAD_TIMEOUT) as r, open(tmp, "wb") as f:
                shutil.copyfileobj(r, f)
            actual = sha256(tmp)
            if actual != digest:
                raise SystemExit(f"{url}: sha256 {actual} does not match the pinned {digest}")
            tmp.replace(path)
        finally:
            # a failed or interrupted download leaves no partial file
            tmp.unlink(missing_ok=True)
    actual = sha256(path)
    if actual != digest:
        raise SystemExit(f"{path}: sha256 {actual} does not match the pinned {digest}")
    return path


def dos_time(date_time):
    y, mo, d, h, mi, s = date_time
    return (h << 11) | (mi << 5) | (s // 2), ((y - 1980) << 9) | (mo << 5) | d


class ZipWriter:
    """Writes a ZIP archive: copies members with their compressed bytes, or stores new data uncompressed"""

    def __init__(self, out):
        self.out = out
        self.central = []
        self.offset = 0

    def write(self, b):
        self.out.write(b)
        self.offset += len(b)

    def add(self, info, flags, method, crc, csize, usize, local_extra, data):
        name = info.filename.encode("utf-8")
        t, d = dos_time(info.date_time)
        header_offset = self.offset
        self.write(struct.pack("<IHHHHHIIIHH", LOCAL_HEADER, info.extract_version, flags, method, t, d, crc, csize,
                               usize, len(name), len(local_extra)) + name + local_extra)
        self.write(data)
        comment = info.comment
        self.central.append(struct.pack("<IHHHHHHIIIHHHHHII", CENTRAL_HEADER,
                                        (info.create_system << 8) | info.create_version, info.extract_version, flags,
                                        method, t, d, crc, csize, usize, len(name), len(info.extra), len(comment), 0,
                                        info.internal_attr, info.external_attr, header_offset)
                            + name + info.extra + comment)

    def copy(self, info, src):
        """Copies a member of the source archive with its compressed bytes"""
        src.seek(info.header_offset)
        fixed = src.read(30)
        sig, _, _, _, _, _, _, _, _, name_len, extra_len = struct.unpack("<IHHHHHIIIHH", fixed)
        if sig != LOCAL_HEADER:
            raise SystemExit(f"{info.filename}: no local header")
        src.read(name_len)
        local_extra = src.read(extra_len)
        data = src.read(info.compress_size)
        # the sizes are written in the local header, so no data descriptor follows the data
        self.add(info, info.flag_bits & ~FLAG_DATA_DESCRIPTOR, info.compress_type, info.CRC, info.compress_size,
                 info.file_size, local_extra, data)

    def store(self, info, data):
        """Stores data uncompressed, with the name, time and attributes of the given member"""
        flags = info.flag_bits & FLAG_UTF8
        info.extra = b""
        self.add(info, flags, zipfile.ZIP_STORED, zlib.crc32(data), len(data), len(data), b"", data)

    def close(self):
        cd_offset = self.offset
        for c in self.central:
            self.write(c)
        self.write(struct.pack("<IHHHHIIH", END_OF_CENTRAL_DIR, 0, 0, len(self.central), len(self.central),
                               self.offset - cd_offset, cd_offset, 0))
