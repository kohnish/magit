;; -*- lexical-binding: t; -*-

(require 'msgpack)
(require 'cl-lib)

(declare-function magit--git-info-worktree-changes-p "magit-diff" (git-info))
(declare-function magit--git-info-index-changes-p "magit-diff" (git-info))

(defvar magit-server-processes nil)
(defvar magit-server-buffers nil)

(defun magit-pack-message (object)
  (let* ((payload (msgpack-encode object)))
    (when (and payload (multibyte-string-p payload))
      (setq payload (string-as-unibyte payload)))
    (let* ((len (length payload))
           (prefix (string
                    (logand (lsh len -24) #xff)
                    (logand (lsh len -16) #xff)
                    (logand (lsh len -8) #xff)
                    (logand len #xff))))
      (string-as-unibyte (concat prefix payload)))))

(defconst magit-info-error-enum 29
  "Response key carrying an error message instead of git-info fields.
Sent by magit-server when a request cannot be fulfilled; the map then
contains only the request id (key 0) and this key.")

(defvar magit-server-program
  (let ((candidates
         (delq nil
               (list (getenv "MAGIT_SERVER")
                     (and-let* ((lib (locate-library "magit-client.el")))
                       (expand-file-name
                        "cmake-build-debug/src/magit-server"
                        (file-name-directory
                         (directory-file-name
                          (file-name-directory lib)))))
                     (expand-file-name
                      "~/.emacs.d/elpa/magit/cmake-build-debug/src/magit-server")))))
    (or (cl-find-if #'file-exists-p candidates)
        (car candidates)))
  "Path to the magit-server executable.
Can be overridden by the MAGIT_SERVER environment variable or by
setting this variable.")

(defun magit-server-get-process (git-root)
  (cdr (assoc git-root magit-server-processes)))

(defun magit-server-set-process (git-root process)
  (setf (alist-get git-root magit-server-processes nil nil #'equal)
        process))

(defun magit-server-get-buffer (git-root)
  (or (cdr (assoc git-root magit-server-buffers))
      ""))

(defun magit-server-set-buffer (git-root buffer)
  (setf (alist-get git-root magit-server-buffers nil nil #'equal)
        buffer))

(defun magit-server-sentinel (process event git-root)
  (when (memq (process-status process) '(exit signal))
    (magit-server-set-buffer git-root nil)
    (magit-server-set-process git-root nil)))

(defun magit-server-start (git-root)
  (or (magit-server-get-process git-root)
      (let ((process
             (let ((default-directory git-root))
               (make-process
                :name (format "magit-server:%s" git-root)
                :command (list magit-server-program default-directory)
                :coding 'binary
                :connection-type 'pipe
                :filter #'magit-server-filter
                :sentinel (lambda (process event)
                            (magit-server-sentinel process event git-root))))))
        (process-put process 'git-root git-root)
        (magit-server-set-process git-root process)
        (magit-server-set-buffer git-root "")
        process)))

(defun magit-server-stop (git-root)
  (let ((process (magit-server-get-process git-root)))
    (when (process-live-p process)
      (delete-process process)))

  (setf (alist-get git-root magit-server-processes nil nil #'equal)
        nil)

  (setf (alist-get git-root magit-server-buffers nil nil #'equal)
        nil))

(defun magit-server-send-async (root msg callback)
  (let* ((process (magit-server-get-process root))
         (request-id (1+ (or (process-get process 'request-counter) 0)))
         (msg-with-id (cons (cons 0 request-id) msg)))

    (process-put process 'request-counter request-id)

    (process-put
     process
     'pending-callbacks
     (cons (cons request-id callback)
           (process-get process 'pending-callbacks)))

    (process-send-string
     process
     (magit-pack-message msg-with-id))))

(defun magit-server-find-callback (process request-id)
  (let ((entry (assoc request-id (process-get process 'pending-callbacks))))
    (when entry
      (process-put process 'pending-callbacks
                   (delete entry (process-get process 'pending-callbacks)))
      (cdr entry))))

(defun magit-server-filter (process chunk)
  (let* ((git-root (process-get process 'git-root))
         ;; Accumulate raw chunks and only join them once enough
         ;; bytes are pending for a frame header; joining per chunk
         ;; would be quadratic in the response size.
         (pending (cdr (assoc git-root magit-server-buffers)))
         (chunks (if (stringp pending) (list pending) (car pending)))
         (total  (cond ((stringp pending) (length pending))
                       (pending (cdr pending))
                       (t 0)))
         (chunks (cons chunk chunks))
         (total (+ total (length chunk)))
         (buffer (and (>= total 4)
                      (apply #'concat (nreverse chunks)))))

    ;; (message "[%s] received %d bytes"
    ;;          git-root
    ;;          (length chunk))

    (catch 'magit-server-filter-done
      (while (and buffer (>= (length buffer) 4))
        (let ((len (+ (lsh (aref buffer 0) 24)
                      (lsh (aref buffer 1) 16)
                      (lsh (aref buffer 2) 8)
                      (aref buffer 3))))

          (if (< (length buffer) (+ 4 len))
              (throw 'magit-server-filter-done nil)
            (let* ((payload (substring buffer 4 (+ 4 len)))
                   (remaining (substring buffer (+ 4 len)))
                   (msg (msgpack-read-from-string payload)))
              ;; (message "[%s] decoded: %S"
              ;;          git-root
              ;;          msg)
              (let* ((request-id (cdr (assq 0 msg)))
                     (callback
                      (and request-id
                           (magit-server-find-callback
                            process
                            request-id))))
                (when request-id (cl-assert callback))
                (funcall callback msg))
              (setq buffer remaining))))))
    (magit-server-set-buffer
     git-root
     (if buffer
         (cons (list buffer) (length buffer))
       (cons chunks total)))))

(cl-defun make-magit-status-msg (&key cmd-id default-dir)
  (list
   (cons 1 cmd-id)
   (cons 2 default-dir)))

(defun magit-status-req-test ()
  (let ((root (expand-file-name "~/.emacs.d/elpa/magit")))
    (require 'magit-client)
    (magit-server-start root)
    (magit-server-send-async
     root
     (make-magit-status-msg :cmd-id 1 :default-dir default-directory)
     (lambda (response)
       (message "ASYNC RESPONSE: %S" response)))))

;; (defun magit-status-req (root callback)
;;   (require 'magit-client)
;;   (magit-server-start root)
;;   (magit-server-send-async
;;    root
;;    (make-magit-status-msg
;;     :cmd-id 1
;;     :default-dir default-directory)
;;    callback))

(defun magit-status-req (root callback)
  (require 'magit-client)
  (let ((root (expand-file-name root))
        (default-dir (expand-file-name default-directory)))
    (magit-server-start root)
    (magit-server-send-async
     root
     (make-magit-status-msg :cmd-id 1 :default-dir default-dir)
     callback)))

(defun magit-server-request (&optional root cmd-id pwd timeout)
  "Send a request to magit-server and wait for the reply.
ROOT defaults to `default-directory', CMD-ID defaults to 1
(\"git status\"), PWD defaults to ROOT.  TIMEOUT is in seconds and
defaults to 10.  Return the decoded msgpack response, or signal an
error on timeout or if the server process dies."
  (let* ((root (expand-file-name (or root default-directory)))
         (process (magit-server-start root))
         (response nil)
         (done nil))
    (magit-server-send-async
     root
     (make-magit-status-msg :cmd-id (or cmd-id 1)
                            :default-dir (or pwd root))
     (lambda (msg) (setq response msg done t)))
    (magit-server--wait-for-response
     process root (lambda () (cons response done)) timeout)))

(defun magit-server--wait-for-response (process root get-state timeout)
  "Shared wait loop for `magit-server-request*' functions.
PROCESS is the server process, ROOT the repo root, GET-STATE a
thunk returning (RESPONSE . DONE) where DONE is non-nil once a
reply arrived, and TIMEOUT the timeout in seconds."
  (let ((deadline (+ (float-time) (or timeout 10))))
    (while (and (not (cdr (funcall get-state)))
                (process-live-p process)
                (< (float-time) deadline))
      (accept-process-output process 0.05))
    (let ((response (car (funcall get-state))))
      (cond
       ((and (cdr (funcall get-state)) response
             (cdr (assq magit-info-error-enum response)))
        (error "magit-server error: %s"
               (cdr (assq magit-info-error-enum response))))
       ((cdr (funcall get-state)) response)
       ((not (process-live-p process))
        (error "magit-server for %s died while waiting for a reply" root))
       (t
        (error "magit-server request timed out after %s seconds" timeout))))))

(defun magit-server-request-op (op &optional args pwd timeout)
  "Send an OP request to magit-server and wait for the reply.
OP is a string naming a server operation (e.g. \"status\", \"logs\",
\"rev-parse\").  ARGS is an alist of additional arguments encoded as
a msgpack map (e.g. '((\"spec\" . \"HEAD\"))).  PWD defaults to
`default-directory', TIMEOUT is in seconds and defaults to 10.
Return the decoded msgpack `data' value of the response, or signal
an error on failure."
  (let* ((root (expand-file-name default-directory))
         (process (magit-server-start root))
         (response nil)
         (done nil))
    (magit-server-send-async
     root
     (append (list (cons 3 op)
                   (cons 2 (or pwd root)))
             (when args (list (cons 4 args))))
     (lambda (msg) (setq response msg done t)))
    (let ((response (magit-server--wait-for-response
                     process root (lambda () (cons response done))
                     timeout)))
      (cdr (assq 2 response)))))

(defun magit-server-request-op-async (op args callback &optional pwd)
  "Send an OP request without waiting; CALLBACK gets the result.
Like `magit-server-request-op' but asynchronous: CALLBACK is called
with the decoded `data' value, or nil if the server replied with an
error.  ARGS, PWD work as in `magit-server-request-op'."
  (let* ((root (expand-file-name default-directory))
         (process (magit-server-start root)))
    (magit-server-send-async
     root
     (append (list (cons 3 op)
                   (cons 2 (or pwd root)))
             (when args (list (cons 4 args))))
     (lambda (msg)
       (funcall callback
                (and (not (cdr (assq magit-info-error-enum msg)))
                     (cdr (assq 2 msg))))))))


;; WIP: git-info
;; (defun magit-git-info (directory)
;;   `(
;;     (git-root . ,directory)
;;     ;; git --no-pager --literal-pathspecs -c core.preloadindex=true -c log.showSignature=false -c color.ui=false -c color.diff=false config -z --get-all --include magit.extension
;;     (magit-extensions . nil)
;;     ;; git --no-pager --literal-pathspecs -c core.preloadindex=true -c log.showSignature=false -c color.ui=false -c color.diff=false rev-parse --verify HEAD
;;     (head . "090834334dff53ff01eb176f2650bc91e4650d33")
;;     ))
(defconst magit-info-root-enum 1)
(defconst magit-info-head-enum 2)
(defconst magit-info-magit-extensions-enum 3)
(defconst magit-info-list-z-enum 4)
(defconst magit-info-branch-enum 5)
(defconst magit-info-head-log-line-enum 6)
(defconst magit-info-upstream-branch-enum 7)
(defconst magit-info-upstream-subj-enum 8)
(defconst magit-info-tag-desc-enum 9)
(defconst magit-info-opt-tag-desc-head-enum 10)
(defconst magit-info-version-enum 11)
(defconst magit-info-worktree-porcelain-enum 12)
(defconst magit-info-dot-git-dir-enum 13)
(defconst magit-info-config-status-show-untracked-files-enum 14)
(defconst magit-info-status-enum 15)
(defconst magit-info-diff-enum 16)
(defconst magit-info-staged-enum 17)
(defconst magit-info-is-bare-enum 18)
(defconst magit-info-stash-enum 19)
(defconst magit-info-branches-enum 20)
(defconst magit-info-rev-by-idx-enum 21)
(defconst magit-info-logs-enum 22)
(defconst magit-info-rev-short-head-enum 23)
(defconst magit-info-tag-master-enum 24)
(defconst magit-info-tag-origin-master-enum 25)
(defconst magit-info-origin-head-enum 26)
(defconst magit-info-tag-origin-head-enum 27)
(defconst magit-info-upstream-branch-master-enum 28)

(defun magit-info-get (key info)
  (when info
    (let ((cell (assq key info)))
      (when cell
        (let ((v (cdr cell)))
          ;; A spec is a cons whose car is the op name (a string);
          ;; literal values are strings, integers or nil.
          (if (and (consp v) (stringp (car v)))
              (magit-info--force cell info)
            v))))))

(defvar magit-git-info--pending nil
  "Cells of a lazy git-info alist with an in-flight op request.")

(defun magit-git-info--spec-p (v)
  "Non-nil if V is an unresolved (OP . ARGS) git-info spec."
  (and (consp v) (stringp (car v))))

(defun magit-git-info--send (cell info &optional extra-cb)
  "Fire CELL's op request if it isn't resolved or already in flight.
The spec's (:key . KEY) args are resolved through INFO first.
EXTRA-CB, if given, is called with the result after resolution."
  (require 'magit-client)
  (let ((spec (cdr cell))
        (root (magit-info-get magit-info-root-enum info)))
    (when (and root
               (magit-git-info--spec-p spec)
               (not (memq cell magit-git-info--pending)))
      (push cell magit-git-info--pending)
      (pcase-let ((`(,op . ,args) spec))
        (let ((argv (mapcar (lambda (a)
                              (cons (car a)
                                    (if (eq (car-safe (cdr a)) :key)
                                        (magit-info-get (cdr (cdr a)) info)
                                      (cdr a))))
                            args)))
          (let ((default-directory root))
            (magit-server-request-op-async
             op argv
             (lambda (val)
               (setcdr cell val)
               (setq magit-git-info--pending
                     (delq cell magit-git-info--pending))
               (when extra-cb (funcall extra-cb val))))))))))

(defun magit-info--force (cell info)
  "Resolve a lazy git-info spec in CELL via magit-server.
Sends the request if none is in flight, then waits for the reply.
The result is memoized into CELL; failures are memoized as nil so
a dead server doesn't stall every lookup."
  (require 'magit-client)
  (magit-git-info--send cell info)
  (let* ((root (magit-info-get magit-info-root-enum info))
         (process (and root (magit-server-get-process root)))
         (deadline (+ (float-time) 10)))
    (while (and (magit-git-info--spec-p (cdr cell))
                process (process-live-p process)
                (< (float-time) deadline))
      (accept-process-output process 0.05))
    (let ((v (cdr cell)))
      (if (magit-git-info--spec-p v)
          (progn (setcdr cell nil) nil)
        v))))

(defun magit-git-info-new (git-root)
  "Return a lazy git-info alist for GIT-ROOT.
Each entry maps an enum key to either a literal value or an
(OP . ARGS) spec that `magit-info-get' resolves on first access
through `magit-server-request-op'.  Only the fields the status
buffer actually reads are included; unused bundle fields
(magit-extensions, version) are omitted."
  (list
   (cons magit-info-root-enum git-root)
   (cons magit-info-head-enum            `("rev-head"))
   (cons magit-info-list-z-enum          `("config-list"))
   (cons magit-info-branch-enum          `("symbolic-head"))
   (cons magit-info-head-log-line-enum   `("head-log-line"))
   (cons magit-info-upstream-branch-enum
         `("branch-upstream" . (("branch" . (:key . ,magit-info-branch-enum)))))
   (cons magit-info-upstream-subj-enum
         `("upstream-subj" . (("upstream" . (:key . ,magit-info-upstream-branch-enum)))))
   (cons magit-info-tag-desc-enum        `("describe"))
   (cons magit-info-opt-tag-desc-head-enum `("describe-head"))
   (cons magit-info-worktree-porcelain-enum `("worktrees"))
   (cons magit-info-dot-git-dir-enum     `("dot-git-dir"))
   (cons magit-info-config-status-show-untracked-files-enum `("untracked-config"))
   (cons magit-info-status-enum          `("status"))
   (cons magit-info-diff-enum            `("diff-worktree"))
   (cons magit-info-staged-enum          `("diff-staged"))
   (cons magit-info-is-bare-enum         `("is-bare"))
   (cons magit-info-stash-enum           `("stash"))
   (cons magit-info-branches-enum        `("branches"))
   (cons magit-info-rev-by-idx-enum      `("rev-by-idx"))
   (cons magit-info-logs-enum            `("logs"))
   (cons magit-info-rev-short-head-enum  `("rev-short-head"))
   (cons magit-info-tag-master-enum      `("tag-master"))
   (cons magit-info-tag-origin-master-enum `("tag-origin-master"))
   (cons magit-info-origin-head-enum     `("origin-head"))
   (cons magit-info-tag-origin-head-enum `("tag-origin-head"))
   (cons magit-info-upstream-branch-master-enum `("upstream-branch-master"))))

(defconst magit-git-info--no-prefetch
  '("diff-worktree" "diff-staged")
  "Ops left for on-demand fetching: the expensive diff patches are
only computed when the porcelain status says there are changes.")

(defun magit-git-info-prefetch (info)
  "Fire op requests for INFO's specs, asynchronously.
All arg-less ops are sent immediately so the server's threadpool
runs them in parallel; `magit-info-get' then usually finds the
value already resolved.  Specs with args are left for on-demand
resolution (they are cheap ref lookups), as are the diff ops —
those are sent by the status callback only if the porcelain
output shows relevant changes."
  (require 'magit-client)
  (let ((status-cell (assq magit-info-status-enum info)))
    (dolist (cell info)
      (let ((spec (cdr cell)))
        (when (and (magit-git-info--spec-p spec)
                   (null (cdr spec))
                   (not (member (car spec) magit-git-info--no-prefetch))
                   (not (eq cell status-cell)))
          (magit-git-info--send cell info))))
    ;; Status last, with a callback that fires the diff ops only
    ;; when the porcelain output says they are needed.
    (when status-cell
      (magit-git-info--send
       status-cell info
       (lambda (_status)
         (when (magit--git-info-worktree-changes-p info)
           (magit-git-info--send (assq magit-info-diff-enum info) info))
         (when (magit--git-info-index-changes-p info)
           (magit-git-info--send (assq magit-info-staged-enum info) info)))))))

(provide 'magit-client)
