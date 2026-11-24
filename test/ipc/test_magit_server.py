#!/usr/bin/env python3
"""Integration tests for magit-server over IPC.

Each test builds a temporary git repository in a specific state, starts
magit-server against it, sends a CMD_GIT_STATUS request, and checks the
decoded msgpack response.  Run with:

    python3 -m unittest discover -s test/ipc -v
"""

import os
import subprocess
import sys
import tempfile
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

import magit_ipc as ipc

GIT_ENV = dict(os.environ, GIT_CONFIG_NOSYSTEM="1")
GIT_ARGS = [
    "-c", "user.name=Test",
    "-c", "user.email=test@example.com",
    "-c", "init.defaultBranch=master",
]


def git(repo, *args, check=True):
    proc = subprocess.run(
        ["git", *GIT_ARGS, *args],
        cwd=repo, env=GIT_ENV,
        stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    if check and proc.returncode != 0:
        raise AssertionError(
            f"git {' '.join(args)} failed:\n{proc.stdout.decode()}")
    return proc


def write(repo, name, content="content\n"):
    path = os.path.join(repo, name)
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "w") as f:
        f.write(content)


def commit_all(repo, message):
    git(repo, "add", "-A", ".")
    git(repo, "commit", "-q", "-m", message)


class RepoCase(unittest.TestCase):
    """Base class: one temp repo + one server per test."""

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.repo = self.tmp.name
        self.addCleanup(self.tmp.cleanup)
        git(self.repo, "init", "-q", ".")
        try:
            self.server = ipc.MagitServer(self.repo, timeout=10)
        except FileNotFoundError as e:
            self.skipTest(str(e))
        self.addCleanup(self.server.close)

    def status(self, **kwargs):
        return ipc.get(self.server.request(**kwargs), ipc.KEY_STATUS, "")

    def request(self, **kwargs):
        return self.server.request(**kwargs)


class TestStatus(RepoCase):

    def test_clean_repo(self):
        write(self.repo, "file.txt")
        commit_all(self.repo, "initial commit")
        response = self.request()
        self.assertEqual(ipc.get(response, ipc.KEY_ID), 1)
        self.assertEqual(ipc.get(response, ipc.KEY_BRANCH), "master")
        self.assertRegex(ipc.get(response, ipc.KEY_REV_HEAD),
                         r"^[0-9a-f]{40}$")
        self.assertEqual(ipc.get(response, ipc.KEY_IS_BARE), 0)
        self.assertEqual(self.status(), "")
        self.assertEqual(ipc.get(response, ipc.KEY_DIFF, ""), "")
        self.assertEqual(ipc.get(response, ipc.KEY_STAGED, ""), "")
        self.assertIn("initial commit",
                      ipc.get(response, ipc.KEY_LOGS, ""))

    def test_modified_unstaged(self):
        write(self.repo, "file.txt", "one\n")
        commit_all(self.repo, "initial commit")
        write(self.repo, "file.txt", "two\n")
        self.assertIn(" M file.txt", self.status())

    def test_staged(self):
        write(self.repo, "file.txt", "one\n")
        commit_all(self.repo, "initial commit")
        write(self.repo, "file.txt", "two\n")
        git(self.repo, "add", "file.txt")
        self.assertIn("M  file.txt", self.status())

    def test_untracked(self):
        write(self.repo, "file.txt")
        commit_all(self.repo, "initial commit")
        write(self.repo, "new file.txt")
        self.assertIn("?? new file.txt", self.status())

    def test_deleted(self):
        write(self.repo, "file.txt")
        write(self.repo, "gone.txt")
        commit_all(self.repo, "initial commit")
        os.remove(os.path.join(self.repo, "gone.txt"))
        self.assertIn(" D gone.txt", self.status())

    def test_renamed_staged(self):
        write(self.repo, "old.txt")
        commit_all(self.repo, "initial commit")
        git(self.repo, "mv", "old.txt", "new.txt")
        status = self.status()
        self.assertIn("R ", status)
        self.assertIn("new.txt", status)

    def test_detached_head(self):
        write(self.repo, "file.txt")
        commit_all(self.repo, "initial commit")
        git(self.repo, "checkout", "-q", "--detach", "HEAD")
        self.assertEqual(ipc.get(self.request(), ipc.KEY_BRANCH), "")

    def test_merge_conflict(self):
        write(self.repo, "file.txt", "base\n")
        commit_all(self.repo, "base")
        git(self.repo, "checkout", "-q", "-b", "side")
        write(self.repo, "file.txt", "side\n")
        commit_all(self.repo, "side change")
        git(self.repo, "checkout", "-q", "master")
        write(self.repo, "file.txt", "master\n")
        commit_all(self.repo, "master change")
        # merge into side: user configs may force --ff-only for master
        git(self.repo, "checkout", "-q", "side")
        git(self.repo, "merge", "master", check=False)
        self.assertIn("file.txt", self.status())

    def test_worktree_diff(self):
        write(self.repo, "file.txt", "one\n")
        commit_all(self.repo, "initial commit")
        write(self.repo, "file.txt", "two\nthree\n")
        diff = ipc.get(self.request(), ipc.KEY_DIFF, "")
        self.assertIn("file.txt", diff)

    def test_multiple_requests(self):
        write(self.repo, "file.txt")
        commit_all(self.repo, "initial commit")
        for _ in range(3):
            self.assertEqual(
                ipc.get(self.request(), ipc.KEY_BRANCH), "master")

    def test_subdirectory_pwd(self):
        write(self.repo, "file.txt")
        commit_all(self.repo, "initial commit")
        os.makedirs(os.path.join(self.repo, "sub", "dir"))
        response = self.server.request(
            pwd=os.path.join(self.repo, "sub", "dir"))
        self.assertTrue(response)


class TestProtocol(RepoCase):
    """Behavior that does not depend on repository contents."""

    def test_unborn_branch_gets_no_response(self):
        # HEAD is unborn: the server drops the request (known limitation)
        with self.assertRaises(ipc.ReplyTimeout):
            self.server.request(timeout=3)

    def test_unknown_command_gets_no_response(self):
        write(self.repo, "file.txt")
        commit_all(self.repo, "initial commit")
        with self.assertRaises(ipc.ReplyTimeout):
            self.server.request(cmd=99, timeout=3)

    def test_bare_repo_gets_no_response(self):
        # spawn a second server against a bare repo
        bare = tempfile.TemporaryDirectory()
        self.addCleanup(bare.cleanup)
        git(self.repo, "init", "-q", "--bare", bare.name)
        with ipc.MagitServer(bare.name, timeout=3) as server:
            with self.assertRaises(ipc.ReplyTimeout):
                server.request(timeout=3)


if __name__ == "__main__":
    unittest.main()
