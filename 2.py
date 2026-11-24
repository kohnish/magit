#!/usr/bin/env python3
"""Send one IPC request to magit-server and print the decoded response.

Usage: python3 2.py [repo] [cmd-id] [pwd] [--server PATH]

Defaults: repo = cwd, cmd-id = 1 (git status), pwd = repo.
Only cmd-id 1 is implemented by the server; other ids get no response.
"""

import os
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                "test", "ipc"))

import magit_ipc as ipc


def main():
    positional = []
    server = None
    argv = sys.argv[1:]
    i = 0
    while i < len(argv):
        if argv[i] == "--server" and i + 1 < len(argv):
            server = argv[i + 1]
            i += 2
        else:
            positional.append(argv[i])
            i += 1

    repo = os.path.abspath(positional[0] if positional else ".")
    cmd = int(positional[1]) if len(positional) > 1 else ipc.CMD_GIT_STATUS
    pwd = positional[2] if len(positional) > 2 else None

    with ipc.MagitServer(repo, server=server) as srv:
        try:
            response = srv.request(cmd=cmd, pwd=pwd)
        except (ipc.ReplyTimeout, ipc.ServerDied) as e:
            print(f"error: {e}", file=sys.stderr)
            sys.exit(1)

    for key in sorted(response):
        name = ipc.__dict__.get(f"KEY_{key}", "")
        # reverse-lookup a readable name if we have one
        for attr, val in vars(ipc).items():
            if attr.startswith("KEY_") and val == key:
                name = attr[4:].lower()
                break
        value = response[key]
        if isinstance(value, bytes):
            value = value.decode("utf-8", errors="replace")
        print(f"{name or key} ({key}): {value!r}")


if __name__ == "__main__":
    main()
