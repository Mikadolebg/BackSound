"""Writes a C file holding a page as a byte array, for daemon/web.c.

    python3 tools/embed_web.py web/index.html OUT.c

The page is served as it is: one file, its styles and script inline.
"""
import sys


def main():
    if len(sys.argv) != 3:
        sys.exit("usage: embed_web.py PAGE OUT.c")
    with open(sys.argv[1], "rb") as f:
        data = f.read()
    lines = []
    for i in range(0, len(data), 16):
        lines.append("    " + ", ".join("0x%02x" % b for b in data[i:i + 16]) + ",")
    with open(sys.argv[2], "w", newline="\n") as f:
        f.write("/* Generated from %s by tools/embed_web.py. */\n" % sys.argv[1])
        f.write("#include <stddef.h>\n\n")
        f.write("const unsigned char web_page[] = {\n%s\n    0};\n" % "\n".join(lines))
        f.write("const size_t web_page_size = %d;\n" % len(data))


if __name__ == "__main__":
    main()
