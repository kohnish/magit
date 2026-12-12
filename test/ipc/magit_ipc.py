#!/usr/bin/env python3
"""IPC client for magit-server (libgit2 backend).

Speaks the length-prefixed msgpack protocol used by lisp/magit-client.el:

    request:  u32be len | msgpack map {0: id, 1: cmd, 2: pwd}
    response: u32be len | msgpack map {key: value, ...}

Only CMD_GIT_STATUS (1) is currently implemented by the server; other
command ids are accepted by the protocol but get no response.
"""

import os
import select
import struct
import subprocess
import sys

import msgpack

CMD_GIT_STATUS = 1

# Response keys, mirroring enum MAGIT_RES_KEY in src/msgpack_handler.h.
KEY_ID = 0
KEY_GIT_ROOT = 1
KEY_REV_HEAD = 2
KEY_LIST_Z = 4
KEY_BRANCH = 5
KEY_HEAD_LOG_LINE = 6
KEY_UPSTREAM_SUBJ = 8
KEY_VERSION = 11
KEY_WORKTREE_PORCELAIN = 12
KEY_DOT_GIT_DIR = 13
KEY_CONFIG_SHOW_UNTRACKED = 14
KEY_STATUS = 15
KEY_DIFF = 16
KEY_STAGED = 17
KEY_IS_BARE = 18
KEY_STASH = 19
KEY_BRANCHES = 20
KEY_REV_IDX = 21
KEY_LOGS = 22
KEY_REV_SHORT_HEAD = 23

_HERE = os.path.dirname(os.path.abspath(__file__))
_REPO_ROOT = os.path.dirname(os.path.dirname(_HERE))


def find_server():
    """Locate the magit-server executable.

    Order: $MAGIT_SERVER, then cmake-build-debug/ and build/ under the
    repo root, then PATH.
    """
    candidates = [os.environ.get("MAGIT_SERVER")]
    for build_dir in ("cmake-build-debug", "build"):
        candidates.append(
            os.path.join(_REPO_ROOT, build_dir, "src", "magit-server"))
    for candidate in candidates:
        if candidate and os.path.exists(candidate):
            return candidate
    from shutil import which
    found = which("magit-server")
    if found:
        return found
    raise FileNotFoundError(
        "magit-server not found; set MAGIT_SERVER or build it "
        "(see CMakeLists.txt)")


class ReplyTimeout(TimeoutError):
    """The server did not send a response within the timeout."""


class ServerDied(RuntimeError):
    """The server process exited while waiting for a reply."""


class MagitServer:
    """One magit-server process bound to a repository.

    Use as a context manager or call close() when done.
    """

    def __init__(self, repo, server=None, valgrind=False,
                 timeout=10.0, env=None):
        self.repo = os.path.abspath(repo)
        self.timeout = timeout
        self._next_id = 0
        self._buf = b""

        server = server or find_server()
        cmd = [server, self.repo]
        if valgrind:
            cmd = [
                "valgrind",
                "--leak-check=full",
                "--show-leak-kinds=all",
                "--track-origins=yes",
                "--log-file=magit-server-valgrind.log",
            ] + cmd

        self.proc = subprocess.Popen(
            cmd,
            stdin=subprocess.PIPE,
            stdout=subprocess.PIPE,
            stderr=None,
            bufsize=0,
            env=env,
        )

    def __enter__(self):
        return self

    def __exit__(self, *exc):
        self.close()

    def close(self):
        if self.proc.poll() is None:
            self.proc.terminate()
        try:
            self.proc.wait(timeout=5)
        except subprocess.TimeoutExpired:
            self.proc.kill()
            self.proc.wait()
        for stream in (self.proc.stdin, self.proc.stdout):
            try:
                stream.close()
            except OSError:
                pass

    def request(self, cmd=CMD_GIT_STATUS, pwd=None, request_id=None,
                **fields):
        """Send a request and return the decoded response map.

        Extra keyword arguments are merged into the request map, so new
        command arguments can be passed without changing this method.
        """
        if request_id is None:
            self._next_id += 1
            request_id = self._next_id

        message = {0: request_id, 1: cmd}
        if pwd is not None:
            message[2] = pwd
        message.update(fields)

        payload = msgpack.packb(message, use_bin_type=True)
        self.proc.stdin.write(struct.pack(">I", len(payload)) + payload)
        self.proc.stdin.flush()

        return self._read_reply()

    def _read_exact(self, n):
        while len(self._buf) < n:
            if self.proc.poll() is not None:
                raise ServerDied(
                    f"magit-server exited with {self.proc.returncode}")
            ready, _, _ = select.select([self.proc.stdout], [], [],
                                        self.timeout)
            if not ready:
                raise ReplyTimeout(
                    f"no reply within {self.timeout}s")
            chunk = os.read(self.proc.stdout.fileno(), 65536)
            if not chunk:
                raise ServerDied("magit-server closed the connection")
            self._buf += chunk
        out, self._buf = self._buf[:n], self._buf[n:]
        return out

    def _read_reply(self):
        (length,) = struct.unpack(">I", self._read_exact(4))
        payload = self._read_exact(length)
        # raw=True: string values come back as bytes so non-UTF-8
        # filenames cannot break decoding.
        return msgpack.unpackb(payload, raw=True, strict_map_key=False)


def get(response, key, default=None):
    """Fetch a response field, decoding bytes as UTF-8 with replace."""
    value = response.get(key, default)
    if isinstance(value, bytes):
        return value.decode("utf-8", errors="replace")
    return value
