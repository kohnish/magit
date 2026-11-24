;; -*- lexical-binding: t; -*-

(require 'msgpack)
(require 'cl-lib)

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
         (buffer (concat (magit-server-get-buffer git-root)
                         chunk)))

    ;; (message "[%s] received %d bytes"
    ;;          git-root
    ;;          (length chunk))

    (catch 'magit-server-filter-done
      (while (>= (length buffer) 4)
        (let ((len (+ (lsh (aref buffer 0) 24)
                      (lsh (aref buffer 1) 16)
                      (lsh (aref buffer 2) 8)
                      (aref buffer 3))))

          (if (< (length buffer) (+ 4 len))
              (progn
                (magit-server-set-buffer git-root buffer)
                (throw 'magit-server-filter-done nil))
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
    (magit-server-set-buffer git-root buffer)))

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

(provide 'magit-client)
