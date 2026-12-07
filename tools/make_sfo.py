"""Writes the app's param.sfo.

    python3 tools/make_sfo.py OUT

The keys and sizes are those of ps4-hamachi's param.sfo. The category
"gdn" has ShellCore give the app, at install, a title for its companion,
the service (eboot2.bin of the package, daemon/core.h), as Spotify's
package does.
"""
import struct
import sys

UTF8 = 0x0204
INT32 = 0x0404

# The version the system shows.
VERSION = "1.00"

# key: (format, maximum length, value)
APP = {
    "APP_TYPE": (INT32, 4, 1),
    "APP_VER": (UTF8, 8, VERSION),
    "ATTRIBUTE": (INT32, 4, 2),
    "CATEGORY": (UTF8, 4, "gdn"),
    "CONTENT_ID": (UTF8, 48, "IV0000-BKSN00001_00-BACKSOUND0000000"),
    "DOWNLOAD_DATA_SIZE": (INT32, 4, 0),
    "SYSTEM_VER": (INT32, 4, 0),
    "TITLE": (UTF8, 128, "BackSound"),
    "TITLE_ID": (UTF8, 12, "BKSN00001"),
    "VERSION": (UTF8, 8, VERSION),
}

def build(entries):
    """PSF 1.1: header, index (sorted keys), key table padded to 4 bytes,
    then each value in a slot of its maximum length."""
    keys = sorted(entries)
    key_table = b""
    key_offsets = []
    for k in keys:
        key_offsets.append(len(key_table))
        key_table += k.encode() + b"\0"
    key_table += b"\0" * (-len(key_table) % 4)
    index = b""
    data = b""
    for k, koff in zip(keys, key_offsets):
        fmt, max_len, value = entries[k]
        if fmt == INT32:
            raw = struct.pack("<I", value)
        else:
            raw = value.encode() + b"\0"
        if len(raw) > max_len:
            raise ValueError(f"{k}: value longer than {max_len} bytes")
        index += struct.pack("<HHIII", koff, fmt, len(raw), max_len, len(data))
        data += raw + b"\0" * (max_len - len(raw))
    key_start = 20 + len(index)
    data_start = key_start + len(key_table)
    header = struct.pack("<4sIIII", b"\0PSF", 0x101, key_start, data_start, len(keys))
    return header + index + key_table + data


def main():
    if len(sys.argv) != 2:
        sys.exit("usage: make_sfo.py OUT")
    with open(sys.argv[1], "wb") as f:
        f.write(build(APP))


if __name__ == "__main__":
    main()
