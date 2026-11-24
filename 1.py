#!/usr/bin/env python3
"""Smoke test: run magit-server under valgrind and send one status request.

Usage: python3 1.py [repo] [--server PATH]

Check magit-server-valgrind.log afterwards for leaks and errors.
"""

import os
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                "test", "ipc"))

import magit_ipc as ipc


def main():
    args = [a for a in sys.argv[1:] if not a.startswith("--")]
    repo = os.path.abspath(args[0] if args else ".")
    server = None
    if "--server" in sys.argv:
        server = sys.argv[sys.argv.index("--server") + 1]

    with ipc.MagitServer(repo, server=server, valgrind=True) as srv:
        response = srv.request()
        print(f"request id: {ipc.get(response, ipc.KEY_ID)}")
        print(f"git root:   {ipc.get(response, ipc.KEY_GIT_ROOT)}")
        print(f"branch:     {ipc.get(response, ipc.KEY_BRANCH)}")
        print(f"HEAD:       {ipc.get(response, ipc.KEY_REV_HEAD)}")
        status = ipc.get(response, ipc.KEY_STATUS, "")
        print(f"status:     {status!r}")

    print("\nValgrind log written to magit-server-valgrind.log")


if __name__ == "__main__":
    main()
