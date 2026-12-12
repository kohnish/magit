;;; magit-server-test-utils.el --- Helpers for magit-server tests -*- lexical-binding:t; -*-

;; Copyright (C) 2025 The Magit Project Contributors

;; SPDX-License-Identifier: GPL-3.0-or-later

;;; Commentary:

;; Shared helpers for the magit-server integration tests: temporary
;; git repositories, git invocations, and synchronous IPC requests.

;;; Code:

(require 'cl-lib)
(require 'magit-client)

(defun magit-server-test--git (&rest args)
  "Run git ARGS in `default-directory', return its output.
Uses fixed identity config so commits work in fresh repositories."
  (with-temp-buffer
    (let ((status (apply #'call-process "git" nil (current-buffer) nil
                         "-c" "user.name=Test"
                         "-c" "user.email=test@example.com"
                         "-c" "init.defaultBranch=master"
                         args)))
      (unless (zerop status)
        (error "git %s exited with %s: %s" args status (buffer-string)))
      (buffer-string))))

(defun magit-server-test--write (file &optional content)
  (let ((path (expand-file-name file default-directory)))
    (make-directory (file-name-directory path) t)
    (with-temp-file path
      (insert (or content "content\n")))))

(defun magit-server-test--commit-all (message)
  (magit-server-test--git "add" "-A" ".")
  (magit-server-test--git "commit" "-q" "-m" message))

(defun magit-server-test--request (root &optional pwd cmd-id timeout)
  "Send a status request for ROOT and return the decoded response.
PWD defaults to ROOT, CMD-ID defaults to 1, TIMEOUT defaults to 10
seconds.  Signals an error if the server does not reply in time."
  (magit-server-request root cmd-id (or pwd root) (or timeout 10)))

(defun magit-server-test--get (key response)
  (cdr (assq key response)))

(defmacro magit-server-test-with-repo (&rest body)
  "Create a temporary git repository and evaluate BODY inside it.
The server process for the repository is stopped on exit."
  (declare (indent 0) (debug t))
  (let ((dir (make-symbol "dir")))
    `(let ((,dir (file-name-as-directory (make-temp-file "magit-server-test-" t))))
       (unwind-protect
           (let ((default-directory ,dir))
             (magit-server-test--git "init" "-q" ".")
             ,@body)
         (magit-server-stop ,dir)
         (delete-directory ,dir t)))))

(defun magit-server-test--skip-unless-server ()
  (unless (file-exists-p magit-server-program)
    (ert-skip "magit-server executable not found")))

(provide 'magit-server-test-utils)
;;; magit-server-test-utils.el ends here
