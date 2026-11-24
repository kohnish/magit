;;; Render both status buffers and print a compact line diff. -*- lexical-binding:t -*-
(setq load-suffixes '(".el"))
(setq-default magit-auto-revert-mode nil)


(require 'cl-lib)
(require 'magit)
(require 'magit-server-test-utils)
(require 'magit-server-ui-tests)

(defun ui--render (dir use-server)
  (let ((default-directory dir)
        (magit-display-buffer-noselect t))
    (let ((buf (if use-server
                   (let ((git-info (magit-server-test--request dir)))
                     (magit-status-setup-buffer-cb git-info))
                 (magit-status-setup-buffer dir))))
      (unwind-protect
          (with-current-buffer buf (buffer-string))
        (dolist (b (buffer-list))
          (with-current-buffer b
            (when (derived-mode-p 'magit-status-mode)
              (kill-buffer b))))))))

(defun ui--diff-lines (old new)
  (let ((ol (split-string old "\n" t))
        (nl (split-string new "\n" t))
        (i 0) (j 0) (shown 0))
    ;; naive LCS-free approach: walk both, report mismatched regions
    (while (or ol nl)
      (let ((a (car ol)) (b (car nl)))
        (if (equal a b)
            (progn (pop ol) (pop nl) (cl-incf i) (cl-incf j))
          ;; look ahead for resync within 3 lines
          (let ((resync nil))
            (dotimes (k 4)
              (unless resync
                (when (and (nth k ol) (equal (nth k ol) b))
                  (setq resync (list :old-only k)))
                (when (and (nth k nl) (equal a (nth k nl)))
                  (setq resync (list :new-only k)))))
            (cond
             ((eq (car resync) :old-only)
              (dotimes (_ (cadr resync))
                (princ (format "  -%4d| %s\n" i (car ol)))
                (pop ol) (cl-incf i) (cl-incf shown))
              (pop nl) (cl-incf j))
             ((eq (car resync) :new-only)
              (dotimes (_ (cadr resync))
                (princ (format "  +%4d| %s\n" j (car nl)))
                (pop nl) (cl-incf j) (cl-incf shown))
              (pop ol) (cl-incf i))
             (t
              (princ (format "  -%4d| %s\n  +%4d| %s\n" i a j b))
              (pop ol) (pop nl) (cl-incf i) (cl-incf j) (cl-incf shown)))))))
    (when (zerop shown) (princ "IDENTICAL (visible)\n"))))

(let* ((scenario (or (cl-find-if (lambda (a) (not (equal a "--")))
                                  command-line-args-left)
                     "clean"))
       (dir (file-name-as-directory (make-temp-file "ui-diff-" t))))
  (unwind-protect
      (progn
        (let ((default-directory dir))
          (magit-server-test--git "init" "-q" ".")
          (pcase scenario
            ("clean"
             (magit-server-test--write "file.txt")
             (magit-server-test--commit-all "initial commit"))
            ("modified"
             (magit-server-test--write "file.txt" "one\n")
             (magit-server-test--commit-all "initial commit")
             (magit-server-test--write "file.txt" "two\n"))
            ("staged"
             (magit-server-test--write "file.txt" "one\n")
             (magit-server-test--commit-all "initial commit")
             (magit-server-test--write "file.txt" "two\n")
             (magit-server-test--git "add" "file.txt"))
            ("untracked"
             (magit-server-test--write "file.txt")
             (magit-server-test--commit-all "initial commit")
             (magit-server-test--write "new file.txt")
             (magit-server-test--write "adir/inner.txt"))
            ("deleted"
             (magit-server-test--write "file.txt")
             (magit-server-test--write "gone.txt")
             (magit-server-test--commit-all "initial commit")
             (delete-file "gone.txt"))
            ("renamed"
             (magit-server-test--write "old.txt")
             (magit-server-test--commit-all "initial commit")
             (magit-server-test--git "mv" "old.txt" "new.txt"))
            ("detached"
             (magit-server-test--write "file.txt")
             (magit-server-test--commit-all "initial commit")
             (magit-server-test--git "checkout" "-q" "--detach" "HEAD"))
            ("conflict"
             (magit-server-test--write "file.txt" "base\n")
             (magit-server-test--commit-all "base")
             (magit-server-test--git "checkout" "-q" "-b" "side")
             (magit-server-test--write "file.txt" "side\n")
             (magit-server-test--commit-all "side change")
             (magit-server-test--git "checkout" "-q" "master")
             (magit-server-test--write "file.txt" "master\n")
             (magit-server-test--commit-all "master change")
             (magit-server-test--git "checkout" "-q" "side")
             (ignore-errors (magit-server-test--git "merge" "master")))
            ("multi"
             (dotimes (i 3)
               (magit-server-test--write (format "file%d.txt" i) (format "v%d\n" i))
               (magit-server-test--commit-all (format "commit %d" i)))
             (magit-server-test--write "file0.txt" "changed\n"))))
        (princ (format "=== %s: %s ===\n" scenario dir))
        (let ((o (ui--render dir nil)) (n (ui--render dir t)))
          (princ (format "lens: %d vs %d equal=%s equal-noprops=%s\n"
                         (length o) (length n) (equal o n)
                         (equal (substring-no-properties o)
                                (substring-no-properties n))))
          (ui--diff-lines (substring-no-properties o)
                          (substring-no-properties n))))
    (magit-server-stop dir)
    (delete-directory dir t)))
