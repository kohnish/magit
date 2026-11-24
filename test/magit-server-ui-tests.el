;;; magit-server-ui-tests.el --- UI equivalence tests for magit-server -*- lexical-binding:t; -*-

;; Copyright (C) 2025 The Magit Project Contributors

;; SPDX-License-Identifier: GPL-3.0-or-later

;;; Commentary:

;; These tests render `magit-status-mode' buffers for repositories in
;; various states twice: once through the classic git-CLI path
;; (`magit-status-setup-buffer') and once through the libgit2
;; magit-server path (`magit-status-setup-buffer-cb').  The resulting
;; buffer contents must be identical.

;;; Code:

;; This checkout contains .elc files that are stale relative to the
;; .el sources; load sources so we test the current code.
(setq load-suffixes '(".el"))

;; `magit-auto-revert-mode' is declared by define-globalized-minor-mode
;; but only bound via the defcustom in magit-autoloads.el, which is not
;; loaded in batch.  Bind it so the init kludge doesn't error out.
(setq-default magit-auto-revert-mode nil)

(require 'cl-lib)
(require 'ert)
(require 'magit)
(require 'magit-server-test-utils)

(defun magit-server-ui-test--render-status (dir use-server)
  "Render a magit-status buffer for DIR and return its contents.
If USE-SERVER is non-nil, go through magit-server (libgit2);
otherwise use the classic git-CLI path.  All magit-status buffers
are killed afterwards."
  (let ((default-directory dir)
        (magit-display-buffer-noselect t))
    (let ((buf (if use-server
                   (let ((git-info (magit-server-test--request dir)))
                     (magit-status-setup-buffer-cb git-info))
                 (magit-status-setup-buffer dir))))
      (unwind-protect
          (with-current-buffer buf
            (buffer-string))
        (dolist (b (buffer-list))
          (with-current-buffer b
            (when (derived-mode-p 'magit-status-mode)
              (kill-buffer b))))))))

(defun magit-server-ui-test--compare (dir)
  "Return (OLD-STRING . NEW-STRING) for DIR's status buffer."
  (cons (magit-server-ui-test--render-status dir nil)
        (magit-server-ui-test--render-status dir t)))

(defun magit-server-ui-test--check-identical (dir)
  "Assert the git-CLI and magit-server status buffers are identical."
  (pcase-let ((`(,old . ,new) (magit-server-ui-test--compare dir)))
    (unless (equal old new)
      ;; Show a readable diff in the failure message.
      (with-temp-buffer
        (insert old)
        (goto-char (point-min))
        (let ((old-lines (split-string (buffer-string) "\n" t)))
          (erase-buffer)
          (insert new)
          (let ((new-lines (split-string (buffer-string) "\n" t)))
            (error "status buffers differ (%d vs %d lines)\n--- git CLI ---\n%s\n--- libgit2 ---\n%s"
                   (length old-lines) (length new-lines)
                   (mapconcat #'identity old-lines "\n")
                   (mapconcat #'identity new-lines "\n"))))))))

;;;###autoload
(ert-deftest magit-server-ui-test-clean-repo ()
  (magit-server-test--skip-unless-server)
  (magit-server-test-with-repo
   (magit-server-test--write "file.txt")
   (magit-server-test--commit-all "initial commit")
   (magit-server-ui-test--check-identical default-directory)))

(ert-deftest magit-server-ui-test-modified-unstaged ()
  (magit-server-test--skip-unless-server)
  (magit-server-test-with-repo
   (magit-server-test--write "file.txt" "one\n")
   (magit-server-test--commit-all "initial commit")
   (magit-server-test--write "file.txt" "two\n")
   (magit-server-ui-test--check-identical default-directory)))

(ert-deftest magit-server-ui-test-staged ()
  (magit-server-test--skip-unless-server)
  (magit-server-test-with-repo
   (magit-server-test--write "file.txt" "one\n")
   (magit-server-test--commit-all "initial commit")
   (magit-server-test--write "file.txt" "two\n")
   (magit-server-test--git "add" "file.txt")
   (magit-server-ui-test--check-identical default-directory)))

(ert-deftest magit-server-ui-test-untracked ()
  (magit-server-test--skip-unless-server)
  (magit-server-test-with-repo
   (magit-server-test--write "file.txt")
   (magit-server-test--commit-all "initial commit")
   (magit-server-test--write "new file.txt")
   (magit-server-test--write "adir/inner.txt")
   (magit-server-ui-test--check-identical default-directory)))

(ert-deftest magit-server-ui-test-deleted ()
  (magit-server-test--skip-unless-server)
  (magit-server-test-with-repo
   (magit-server-test--write "file.txt")
   (magit-server-test--write "gone.txt")
   (magit-server-test--commit-all "initial commit")
   (delete-file "gone.txt")
   (magit-server-ui-test--check-identical default-directory)))

(ert-deftest magit-server-ui-test-renamed-staged ()
  (magit-server-test--skip-unless-server)
  (magit-server-test-with-repo
   (magit-server-test--write "old.txt")
   (magit-server-test--commit-all "initial commit")
   (magit-server-test--git "mv" "old.txt" "new.txt")
   (magit-server-ui-test--check-identical default-directory)))

(ert-deftest magit-server-ui-test-detached-head ()
  (magit-server-test--skip-unless-server)
  (magit-server-test-with-repo
   (magit-server-test--write "file.txt")
   (magit-server-test--commit-all "initial commit")
   (magit-server-test--git "checkout" "-q" "--detach" "HEAD")
   (magit-server-ui-test--check-identical default-directory)))

(ert-deftest magit-server-ui-test-merge-conflict ()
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
   (magit-server-test--git "checkout" "-q" "side")
   (ignore-errors (magit-server-test--git "merge" "master"))
   (magit-server-ui-test--check-identical default-directory)))

(ert-deftest magit-server-ui-test-multiple-commits ()
  (magit-server-test--skip-unless-server)
  (magit-server-test-with-repo
   (dotimes (i 3)
     (magit-server-test--write (format "file%d.txt" i) (format "v%d\n" i))
     (magit-server-test--commit-all (format "commit %d" i)))
   (magit-server-test--write "file0.txt" "changed\n")
   (magit-server-ui-test--check-identical default-directory)))

(ert-deftest magit-server-ui-test-subdirectory ()
  "Status buffer rendered from a subdirectory matches too."
  (magit-server-test--skip-unless-server)
  (magit-server-test-with-repo
   (magit-server-test--write "file.txt" "one\n")
   (magit-server-test--commit-all "initial commit")
   (magit-server-test--write "file.txt" "two\n")
   (make-directory "sub/dir" t)
   (let ((default-directory (expand-file-name "sub/dir")))
     (magit-server-ui-test--check-identical default-directory))))

(provide 'magit-server-ui-tests)
;;; magit-server-ui-tests.el ends here
