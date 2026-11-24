;;; magit-server-tests.el --- Integration tests for magit-server -*- lexical-binding:t; -*-

;; Copyright (C) 2025 The Magit Project Contributors

;; SPDX-License-Identifier: GPL-3.0-or-later

;;; Commentary:

;; These tests exercise the libgit2-based magit-server over its msgpack
;; IPC protocol.  They require the magit-server executable; set the
;; MAGIT_SERVER environment variable or `magit-server-program' to point
;; at it.  Tests are skipped when no executable is available.

;;; Code:

(require 'cl-lib)
(require 'ert)
(require 'magit-server-test-utils)

;; Response keys, mirroring enum MAGIT_RES_KEY in src/msgpack_handler.h.
(defconst magit-server-test-key-id 0)
(defconst magit-server-test-key-git-root 1)
(defconst magit-server-test-key-rev-head 2)
(defconst magit-server-test-key-list-z 4)
(defconst magit-server-test-key-branch 5)
(defconst magit-server-test-key-head-log-line 6)
(defconst magit-server-test-key-upstream-subj 8)
(defconst magit-server-test-key-version 11)
(defconst magit-server-test-key-worktree-porcelain 12)
(defconst magit-server-test-key-dot-git-dir 13)
(defconst magit-server-test-key-config-show-untracked 14)
(defconst magit-server-test-key-status 15)
(defconst magit-server-test-key-diff 16)
(defconst magit-server-test-key-staged 17)
(defconst magit-server-test-key-is-bare 18)
(defconst magit-server-test-key-stash 19)
(defconst magit-server-test-key-branches 20)
(defconst magit-server-test-key-rev-idx 21)
(defconst magit-server-test-key-logs 22)
(defconst magit-server-test-key-rev-short-head 23)

;;;###autoload
(ert-deftest magit-server-test-clean-repo ()
  (magit-server-test--skip-unless-server)
  (magit-server-test-with-repo
   (magit-server-test--write "file.txt")
   (magit-server-test--commit-all "initial commit")
   (let ((response (magit-server-test--request default-directory)))
     (should (consp response))
     (should (equal (magit-server-test--get magit-server-test-key-id response) 1))
     (should (equal (magit-server-test--get magit-server-test-key-branch response)
                    "master"))
     (should (string-match-p "\\`[0-9a-f]\\{40\\}\\'"
                             (magit-server-test--get
                              magit-server-test-key-rev-head response)))
     (should (equal (magit-server-test--get magit-server-test-key-is-bare response)
                    0))
     (should (string-empty-p
              (magit-server-test--get magit-server-test-key-status response)))
     (should (string-empty-p
              (magit-server-test--get magit-server-test-key-diff response)))
     (should (string-empty-p
              (magit-server-test--get magit-server-test-key-staged response)))
     (should (string-match-p "initial commit"
                             (magit-server-test--get
                              magit-server-test-key-logs response))))))

(ert-deftest magit-server-test-modified-unstaged ()
  (magit-server-test--skip-unless-server)
  (magit-server-test-with-repo
   (magit-server-test--write "file.txt" "one\n")
   (magit-server-test--commit-all "initial commit")
   (magit-server-test--write "file.txt" "two\n")
   (let ((status (magit-server-test--get
                  magit-server-test-key-status
                  (magit-server-test--request default-directory))))
     (should (string-match-p " M file.txt" status)))))

(ert-deftest magit-server-test-staged ()
  (magit-server-test--skip-unless-server)
  (magit-server-test-with-repo
   (magit-server-test--write "file.txt" "one\n")
   (magit-server-test--commit-all "initial commit")
   (magit-server-test--write "file.txt" "two\n")
   (magit-server-test--git "add" "file.txt")
   (let ((status (magit-server-test--get
                  magit-server-test-key-status
                  (magit-server-test--request default-directory))))
     (should (string-match-p "M  file.txt" status)))))

(ert-deftest magit-server-test-untracked ()
  (magit-server-test--skip-unless-server)
  (magit-server-test-with-repo
   (magit-server-test--write "file.txt")
   (magit-server-test--commit-all "initial commit")
   (magit-server-test--write "new file.txt")
   (let ((status (magit-server-test--get
                  magit-server-test-key-status
                  (magit-server-test--request default-directory))))
     (should (string-match-p "?? new file.txt" status)))))

(ert-deftest magit-server-test-deleted ()
  (magit-server-test--skip-unless-server)
  (magit-server-test-with-repo
   (magit-server-test--write "file.txt")
   (magit-server-test--write "gone.txt")
   (magit-server-test--commit-all "initial commit")
   (delete-file "gone.txt")
   (let ((status (magit-server-test--get
                  magit-server-test-key-status
                  (magit-server-test--request default-directory))))
     (should (string-match-p " D gone.txt" status)))))

(ert-deftest magit-server-test-renamed-staged ()
  (magit-server-test--skip-unless-server)
  (magit-server-test-with-repo
   (magit-server-test--write "old.txt")
   (magit-server-test--commit-all "initial commit")
   (magit-server-test--git "mv" "old.txt" "new.txt")
   (let ((status (magit-server-test--get
                  magit-server-test-key-status
                  (magit-server-test--request default-directory))))
     (should (string-match-p "R " status))
     (should (string-match-p "new.txt" status)))))

(ert-deftest magit-server-test-detached-head ()
  (magit-server-test--skip-unless-server)
  (magit-server-test-with-repo
   (magit-server-test--write "file.txt")
   (magit-server-test--commit-all "initial commit")
   (magit-server-test--git "checkout" "-q" "--detach" "HEAD")
   (let ((response (magit-server-test--request default-directory)))
     (should (string-empty-p
              (magit-server-test--get magit-server-test-key-branch response))))))

(ert-deftest magit-server-test-unborn-branch ()
  "A repository with no commits gets no response (known limitation)."
  (magit-server-test--skip-unless-server)
  (magit-server-test-with-repo
   ;; no commits: HEAD is unborn, server drops the request
   (should-error (magit-server-test--request default-directory nil 1 3)
                 :type 'error)))

(ert-deftest magit-server-test-bare-repo ()
  "A bare repository gets no response (known limitation)."
  (magit-server-test--skip-unless-server)
  (let ((dir (file-name-as-directory (make-temp-file "magit-server-test-" t))))
    (unwind-protect
        (progn
          (magit-server-test--git "init" "-q" "--bare" dir)
          (magit-server-start dir)
          (should-error (magit-server-test--request dir nil 1 3)
                        :type 'error))
      (magit-server-stop dir)
      (delete-directory dir t))))

(ert-deftest magit-server-test-subdirectory-pwd ()
  "Requests with PWD in a subdirectory still resolve the repository."
  (magit-server-test--skip-unless-server)
  (magit-server-test-with-repo
   (magit-server-test--write "file.txt")
   (magit-server-test--commit-all "initial commit")
   (make-directory "sub/dir" t)
   ;; the server uses the repository path it was started with, so PWD
   ;; currently only needs to be accepted without breaking the request
   (let ((response (magit-server-test--request default-directory
                                              (expand-file-name "sub/dir"))))
     (should (consp response)))))

(ert-deftest magit-server-test-multiple-requests ()
  "Several sequential requests on one connection all get replies."
  (magit-server-test--skip-unless-server)
  (magit-server-test-with-repo
   (magit-server-test--write "file.txt")
   (magit-server-test--commit-all "initial commit")
   (dotimes (i 3)
     (let ((response (magit-server-test--request default-directory)))
       (should (consp response))
       (should (equal (magit-server-test--get
                       magit-server-test-key-branch response)
                      "master"))))))

(ert-deftest magit-server-test-unknown-command ()
  "Unknown commands get no response (documented limitation)."
  (magit-server-test--skip-unless-server)
  (magit-server-test-with-repo
   (magit-server-test--write "file.txt")
   (magit-server-test--commit-all "initial commit")
   (should-error (magit-server-test--request default-directory nil 99 3)
                 :type 'error)))

(ert-deftest magit-server-test-worktree-diff ()
  "The diff field contains a patch for unstaged changes."
  (magit-server-test--skip-unless-server)
  (magit-server-test-with-repo
   (magit-server-test--write "file.txt" "one\n")
   (magit-server-test--commit-all "initial commit")
   (magit-server-test--write "file.txt" "two\nthree\n")
   (let ((diff (magit-server-test--get
                magit-server-test-key-diff
                (magit-server-test--request default-directory))))
     (should (string-match-p "file.txt" diff)))))

(ert-deftest magit-server-test-merge-conflict ()
  "Conflicted files appear in status (currently reported as UU)."
  (magit-server-test--skip-unless-server)
  (magit-server-test-with-repo
   (magit-server-test--write "file.txt" "base\n")
   (magit-server-test--commit-all "base")
   (magit-server-test--git "checkout" "-q" "-b" "side")
   (magit-server-test--write "file.txt" "side\n")
   (magit-server-test--commit-all "side change")
   (magit-server-test--git "checkout" "-q" "master")
   (magit-server-test--write "file.txt" "master\n")
   (magit-server-test--commit-all "master change")
   ;; merge master into side: some user configs force --ff-only for
   ;; merges into master, so HEAD must not be master here.  The merge
   ;; exits nonzero on conflict; that is expected.
   (magit-server-test--git "checkout" "-q" "side")
   (ignore-errors (magit-server-test--git "merge" "master"))
   (let ((status (magit-server-test--get
                  magit-server-test-key-status
                  (magit-server-test--request default-directory))))
     (should (string-match-p "file.txt" status)))))

(provide 'magit-server-tests)
;;; magit-server-tests.el ends here
