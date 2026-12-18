-include ../config.mk
include ../default.mk

test:
	@printf "Testing...\n"
	@$(BATCH) --eval "(progn\
	$$suppress_warnings\
	(load-file \"$(TOP)test/magit-tests.el\")\
	(ert-run-tests-batch-and-exit))"

test-interactive:
	@$(EMACS) -Q $(LOAD_PATH) --eval "(progn\
	(load-file \"$(TOP)test/magit-tests.el\")\
	(ert t))"

test-server:
	@printf "Testing magit-server...\n"
	@$(BATCH) --eval "(progn\
	(add-to-list 'load-path \"$(TOP)test\")\
	$$suppress_warnings\
	(load-file \"$(TOP)test/magit-server-tests.el\")\
	(ert-run-tests-batch-and-exit))"

test-ipc:
	@printf "Testing magit-server IPC (python)...\n"
	@python3 -m unittest discover -s $(TOP)test/ipc -v

test-ui:
	@printf "Testing magit-server UI equivalence...\n"
	@$(BATCH) --eval "(progn\
	(add-to-list 'load-path \"$(TOP)test\")\
	$$suppress_warnings\
	(load-file \"$(TOP)test/magit-server-ui-tests.el\")\
	(ert-run-tests-batch-and-exit \"magit-server-ui\"))"

test-uidiff:
	@$(BATCH) $(LOAD_PATH) -L $(TOP)test \
	  -l $(TOP)test/ui-diff.el -- $(SCENARIO)

bench-status:
	@printf "Benchmarking magit-status vs magit-status-new...\n"
	@$(BATCH) $(LOAD_PATH) -l $(TOP)test/bench-status.el -- $(ARGS)

lisp: magit-tests.elc

%.elc: %.el
	@printf "Compiling $<\n"
	@$(BATCH) --eval "(progn\
	(when (file-exists-p \"$@\")\
	  (delete-file \"$@\"))\
	(setq with-editor-emacsclient-executable nil)\
	$$suppress_warnings)" \
	-f batch-byte-compile $<
