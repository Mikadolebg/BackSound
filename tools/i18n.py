"""The languages of BackSound: i18n/languages.json lists them, i18n/<code>.json
holds the texts of each, by key. English (en.json) is the reference: a key
missing from another language shows in English.

    python3 tools/i18n.py c OUT.c        the tables of common/i18n.h, for the
                                         app and the service (the build runs it)
    python3 tools/i18n.py check          what each language lacks

The build stops when the sources use a key English does not have. A
translation whose printf conversions (%s, %u...) differ from English's is
left out, with a warning: it would read the wrong arguments.
"""
import json
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
I18N = os.path.join(ROOT, "i18n")
# Where keys are used: C sources of the app and the renders, the page.
SOURCES = ["app", "tools/render", "web"]
SONY_MAX = 4  # I18N_SONY_MAX
CONVERSION = re.compile(r"%(?:%|[-+ #0]*\d*(?:\.\d+)?(?:hh|h|ll|l|z|j|t|L)?[diouxXcsfeEgGp])")


def load(name):
    with open(os.path.join(I18N, name), encoding="utf-8") as f:
        return json.load(f)


def conversions(text):
    """The printf conversions of text, in order; None when a % starts none
    (printf would read past its arguments)."""
    if "%" in CONVERSION.sub("", text):
        return None
    return [c for c in CONVERSION.findall(text) if c != "%%"]


# Where the sources ask for a text whatever its key looks like: T("..."),
# t("...") and i18n_text(lang, "...") in C and in the page's script, and the
# page's data-i18n attributes. A misspelt namespace is caught there.
TEXT_CALL = re.compile(r'(?:\bT\(|\bt\(|\bi18n_text\([^,()]+,\s*|data-i18n(?:-label|-placeholder)?=)"([^"]*)"')


def used_keys(namespaces):
    """The keys the code uses: every string literal of the sources whose
    first part is a namespace of the keys (written out or in tables), and
    every literal asked for as a text."""
    pattern = re.compile(r'"((?:%s)\.[a-z0-9_]+)"' % "|".join(map(re.escape, sorted(namespaces))))
    used = {}
    for top in SOURCES:
        for dirpath, _, files in os.walk(os.path.join(ROOT, top)):
            for name in files:
                if not name.endswith((".c", ".html")):
                    continue
                path = os.path.join(dirpath, name)
                with open(path, encoding="utf-8") as f:
                    text = f.read()
                for key in pattern.findall(text) + TEXT_CALL.findall(text):
                    used.setdefault(key, os.path.relpath(path, ROOT))
    return used


def languages():
    """English, and the languages in order, each with its texts checked
    against English: (metadata, texts kept, problems, keys missing). A
    language without its file yet shows wholly in English."""
    langs = load("languages.json")
    if not langs or langs[0]["code"] != "en":
        sys.exit("i18n: languages.json must start with English")
    codes = [m["code"] for m in langs]
    sony = [n for m in langs for n in m["sony"]]
    if len(set(codes)) != len(codes) or len(set(sony)) != len(sony):
        sys.exit("i18n: languages.json names a language or a console number twice")
    if any(not 1 <= len(m["sony"]) <= SONY_MAX for m in langs):
        sys.exit("i18n: each language serves 1 to %d console numbers" % SONY_MAX)
    english = load("en.json")
    for key, text in english.items():
        if conversions(text) is None:
            sys.exit("i18n: en.json: %s has a %% that starts no conversion (write %%%%)" % key)
    out = []
    for meta in langs:
        name = meta["code"] + ".json"
        texts = load(name) if os.path.exists(os.path.join(I18N, name)) else {}
        problems = []
        kept = {}
        for key, text in texts.items():
            if key not in english:
                problems.append("unknown key %s" % key)
            elif conversions(text) != conversions(english[key]):
                problems.append("%s: %s instead of %s, shown in English" %
                                (key, conversions(text), conversions(english[key])))
            else:
                kept[key] = text
        missing = [k for k in english if k not in texts]
        out.append((meta, kept, problems, missing))
    return english, out


def c_string(text):
    """text as a C string literal: control characters as octal escapes,
    and "?" escaped too, against trigraphs."""
    out = []
    for ch in text:
        if ch in "\\\"?":
            out.append("\\" + ch)
        elif ord(ch) < 0x20 or ord(ch) == 0x7f:
            out.append("\\%03o" % ord(ch))
        else:
            out.append(ch)
    return '"' + "".join(out) + '"'


def write_c(path):
    english, langs = languages()
    namespaces = {k.split(".", 1)[0] for k in english}
    unknown = {k: where for k, where in used_keys(namespaces).items() if k not in english}
    if unknown:
        for key, where in sorted(unknown.items()):
            print("i18n: %s uses %s, missing from en.json" % (where, key), file=sys.stderr)
        sys.exit(1)
    keys = sorted(english)
    lines = ["/* Generated from i18n/ by tools/i18n.py. */", "#include <stddef.h>", "", '#include "i18n.h"', ""]
    lines.append("const size_t i18n_key_count = %d;" % len(keys))
    lines.append("const char* const i18n_keys[] = {")
    lines += ["    %s," % c_string(k) for k in keys]
    lines.append("};")
    for meta, kept, problems, missing in langs:
        for p in problems:
            print("i18n: %s: %s" % (meta["code"], p), file=sys.stderr)
        ident = meta["code"].replace("-", "_")
        lines.append("")
        lines.append("static const char* const texts_%s[] = {" % ident)
        lines += ["    %s," % (c_string(kept[k]) if k in kept else "NULL") for k in keys]
        lines.append("};")
    lines.append("")
    lines.append("const struct i18n_lang i18n_langs[] = {")
    for meta, _, _, _ in langs:
        sony = (meta["sony"] + [-1] * SONY_MAX)[:SONY_MAX]
        lines.append("    {%s, %s, %d, {%s}, texts_%s}," % (
            c_string(meta["code"]), c_string(meta["name"]), 1 if meta.get("rtl") else 0,
            ", ".join(str(s) for s in sony), meta["code"].replace("-", "_")))
    lines.append("};")
    lines.append("const size_t i18n_lang_count = %d;" % len(langs))
    with open(path, "w", encoding="utf-8", newline="\n") as f:
        f.write("\n".join(lines) + "\n")


def check():
    english, langs = languages()
    namespaces = {k.split(".", 1)[0] for k in english}
    used = used_keys(namespaces)
    unused = sorted(k for k in english if k not in used)
    print("%d keys in English" % len(english))
    if unused:
        print("  not used by the sources: " + ", ".join(unused))
    for meta, kept, problems, missing in langs[1:]:
        print("%-8s %-12s %d/%d" % (meta["code"], meta["name"], len(kept), len(english)))
        for key in missing:
            print("    missing: %s  (English: %s)" % (key, english[key]))
        for p in problems:
            print("    " + p)


def main():
    # The texts are printed as they are, whatever the console's code page.
    sys.stdout.reconfigure(encoding="utf-8")
    sys.stderr.reconfigure(encoding="utf-8")
    if len(sys.argv) == 3 and sys.argv[1] == "c":
        write_c(sys.argv[2])
    elif len(sys.argv) == 2 and sys.argv[1] == "check":
        check()
    else:
        sys.exit(__doc__)


if __name__ == "__main__":
    main()
