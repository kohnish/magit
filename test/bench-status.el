;;; bench-status.el --- benchmark magit-status vs magit-status-new -*- lexical-binding: t; -*-

;; Benchmark the two status-buffer backends:
;;   magit-status-setup-buffer       -- git-CLI path (magit-status)
;;   magit-status-new-setup-buffer   -- magit-server/libgit2 (magit-status-new)
;;
;; Usage:
;;   make -C test bench-status ARGS="/path/to/repo [iterations]"
;; or directly:
;;   emacs -Q --batch <load-path> -l test/bench-status.el -- /path/to/repo 15

(setq load-suffixes '(".el"))
(setq-default magit-auto-revert-mode nil)
(setq magit-display-buffer-noselect t)

(require 'cl-lib)
(require 'magit)
(require 'magit-client)

(defun bench-status--render (fn dir)
  (let ((default-directory dir))
    (funcall fn dir)))

(defun bench-status--kill-buffers ()
  (dolist (b (buffer-list))
    (with-current-buffer b
      (when (derived-mode-p 'magit-status-mode)
        (kill-buffer b)))))

(defun bench-status--time (label fn dir kill-each iters)
  (dotimes (_ 3) ; warmup
    (let ((buf (bench-status--render fn dir)))
      (when kill-each (kill-buffer buf))))
  (let ((times nil))
    (dotimes (_ iters)
      (let ((t0 (float-time)))
        (let ((buf (bench-status--render fn dir)))
          (push (- (float-time) t0) times)
          (when kill-each (kill-buffer buf)))))
    (setq times (nreverse times))
    (let ((mean (/ (apply #'+ times) (length times)))
          (sorted (sort (copy-sequence times) #'<)))
      (princ (format "%-46s mean=%7.3fs  min=%7.3fs  max=%7.3fs\n"
                     label mean (car sorted) (car (last sorted))))
      (princ (format "%-46s   all: %s\n" ""
                     (mapconcat (lambda (x) (format "%.2f" x)) times " "))))))

(let* ((args (or command-line-args-left nil))
       (args (if (equal (car args) "--") (cdr args) args))
       (dir (expand-file-name (or (car args) default-directory)))
       (iters (string-to-number (or (cadr args) "15"))))
  (unless (file-directory-p dir)
    (error "Not a directory: %s" dir))
  (princ (format "repo: %s\niterations: %d\n\n" dir iters))
  (princ (format "magit-server-program: %s (exists: %s)\n\n"
                 magit-server-program
                 (and (file-exists-p magit-server-program) t)))

  ;; Sanity: confirm which backend each path actually uses.
  (let ((buf (bench-status--render #'magit-status-setup-buffer dir)))
    (princ (format "magit-status        -> git-info: %s\n"
                   (with-current-buffer buf
                     (and (bound-and-true-p magit-buffer-git-info) t))))
    (kill-buffer buf))
  (let ((buf (bench-status--render #'magit-status-new-setup-buffer dir)))
    (princ (format "magit-status-new    -> git-info: %s\n\n"
                   (with-current-buffer buf
                     (and (bound-and-true-p magit-buffer-git-info) t))))
    (kill-buffer buf))

  (bench-status--kill-buffers)
  (bench-status--time "magit-status (git CLI, fresh buffer)"
                      #'magit-status-setup-buffer dir t iters)
  (bench-status--kill-buffers)
  (bench-status--time "magit-status-new (server, fresh buffer)"
                      #'magit-status-new-setup-buffer dir t iters)
  (bench-status--kill-buffers)
  (bench-status--time "magit-status (git CLI, reuse buffer)"
                      #'magit-status-setup-buffer dir nil iters)
  (bench-status--kill-buffers)
  (bench-status--time "magit-status-new (server, reuse buffer)"
                      #'magit-status-new-setup-buffer dir nil iters))

(kill-emacs 0)
