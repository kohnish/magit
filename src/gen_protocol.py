#!/usr/bin/env python3
"""Generate protocol constants from src/protocol.txt.

Outputs:
  - codes.h                  C enums (written next to this script;
                             CMake copies it into the build dir)
  - lisp/magit-protocol.el   elisp defconsts

Usage: python3 src/gen_protocol.py
"""
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
TOP = os.path.dirname(HERE)
SPEC = os.path.join(HERE, "protocol.txt")


def parse_spec(path):
    sections = {}
    current = None
    for raw in open(path):
        line = raw.split("#", 1)[0].strip()
        if not line:
            continue
        if line.startswith("[") and line.endswith("]"):
            current = line[1:-1]
            sections[current] = []
            continue
        if current is None:
            sys.exit(f"protocol.txt:{raw!r}: data outside a section")
        sections[current].append(line.split("\t"))
    return sections


def gen_codes_h(spec):
    out = ["/* Generated from src/protocol.txt by src/gen_protocol.py. */",
           "#ifndef MAGIT_CODES_H", "#define MAGIT_CODES_H", ""]

    def enum(name, rows, prefix):
        out.append(f"enum {name} {{")
        for i, row in enumerate(rows):
            suffix = row[1] if len(row) > 1 else row[0]
            # explicit numeric key if the row carries one (keys sections)
            if row[0].isdigit():
                out.append(f"    {prefix}{suffix} = {row[0]},")
            else:
                out.append(f"    {prefix}{suffix} = {i},")
        out.append("};\n")

    # [errors] rows have no leading wire key: assign 1..n explicitly.
    errors = spec["errors"]
    out.append("enum ERR {")
    for i, row in enumerate(errors):
        num = row[0] if row[0].isdigit() else i + 1
        out.append(f"    ERR_{row[1]} = {num},")
    out.append("};\n")

    # [request], [opres], [cmd]: rows are <key> <SUFFIX> [elisp].
    for sec, prefix in (("request", "MSGKEY_"), ("opres", "MAGIT_OP_KEY_"),
                        ("cmd", "CMD_")):
        out.append(f"enum {'MSGKEY' if sec == 'request' else 'MAGIT_OP_KEY' if sec == 'opres' else 'CMD'} {{")
        for row in spec[sec]:
            out.append(f"    {prefix}{row[1]} = {row[0]},")
        out.append("};\n")

    # [keys]: legacy bundle response fields + git-info alist keys.
    out.append("enum MAGIT_RES_KEY {")
    for row in spec["keys"]:
        out.append(f"    MAGIT_RES_KEY_{row[1]} = {row[0]},")
    out.append("};\n")

    out.append("#endif /* MAGIT_CODES_H */")
    return "\n".join(out) + "\n"


def elisp_name(suffix):
    return "magit-info-" + suffix.replace("_", "-") + "-enum"


def gen_elisp(spec):
    out = [";;; magit-protocol.el --- generated protocol constants -*- lexical-binding: t -*-",
           ";;; Code:",
           ";;; Generated from src/protocol.txt by src/gen_protocol.py.",
           ";;; Do not edit by hand.",
           "",
           "(defconst magit-protocol-version 1)",
           ""]
    for row in spec["keys"]:
        out.append(f"(defconst {elisp_name(row[2])} {row[0]})")
    out.append("")
    # Op names as strings, for specs/request-op call sites.
    for row in spec["ops"]:
        cname = "magit-op-" + row[0].replace("-", "-")
        out.append(f'(defconst {cname} "{row[0]}")')
    out.append("")
    out.append("(provide 'magit-protocol)")
    out.append(";;; magit-protocol.el ends here")
    return "\n".join(out) + "\n"


def main():
    spec = parse_spec(SPEC)
    codes = gen_codes_h(spec)
    elisp = gen_elisp(spec)

    codes_path = os.path.join(HERE, "codes.h")
    with open(codes_path, "w") as f:
        f.write(codes)
    elisp_path = os.path.join(TOP, "lisp", "magit-protocol.el")
    with open(elisp_path, "w") as f:
        f.write(elisp)
    print(f"wrote {codes_path}")
    print(f"wrote {elisp_path}")


if __name__ == "__main__":
    main()
