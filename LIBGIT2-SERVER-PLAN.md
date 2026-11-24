# magit-server (libgit2) refactor plan

Goal: turn the POC into a maintainable read-model server. libgit2 handles
read-only queries (status, diff, log, refs, config, stash); all mutations and
exotic queries stay on the git CLI via the existing `magit-git-*` path (the
`git-info` nil-fallback pattern already in the elisp is the template).

## Phase 0 — correctness fixes (before any refactor)

- [ ] `git_handler.c` `get_status_porcelain_z`: emit C-quoted paths per
      `core.quotePath` (or switch to structured response — see Phase 2).
- [x] Emit real porcelain conflict codes (`DD`, `AU`, `UD`, `UA`, `DU`, `AA`,
      `UU`) — done via index stage lookup (`git_index_get_bypath` stages
      1/2/3), verified against `git status --porcelain` for UU/AA/DU cases.
- [x] Unmerged diffs: elisp detects conflict XY pairs
      (`magit--git-info-unmerged-p`) and falls back to `magit--insert-diff`
      (git CLI) for unstaged/staged sections, because libgit2 cannot
      produce git's combined `diff --cc`/`@@@` output. Revisit if Phase 2
      moves diffs to structured responses.
- [x] `logs`/`head_log_line` format parity: `%h` abbrev via
      `git_object_short_id`, `%D` decorations matching
      `--decorate=full` (HEAD -> refs/heads/X, `tag: refs/tags/X`,
      reverse-refname order), `GIT_SORT_TOPOLOGICAL` fixes equal-timestamp
      ordering. `magit--git-wash-logs` no longer appends a stray newline.
- [x] Empty-string truthiness: server returns `""` for absent
      branch/upstream/subject; `magit-get-current-branch-v2`,
      `magit-get-upstream-branch-v2`/`-master`, `magit-upstream-subj` map
      `""` to nil. Empty diff strings no longer render bogus `(t)`
      sections (`magit-diff.el` guards).
- [ ] Add `GIT_STATUS_OPT_UPDATE_INDEX` to status options so repeated refreshes
      get faster (index stat cache is currently never refreshed).
- [ ] Send an error response (or timeout on the elisp side) when
      `after_git_root` drops a request — today the callback leaks and the
      status buffer silently never opens.
- [~] `magit-client.el`: `magit-server-program` defcustom replaces the
      hardcoded `cmake-build-debug` path (env `MAGIT_SERVER` →
      package-relative → PATH). Still missing: fallback when the server
      binary cannot be started at all.
- [ ] Delete or fix dead files: `src/queue_work.c` (does not compile),
      `src/stub_queue_work.c`, unused `src/{grep,yank,mru,search_helper,timer,json_msg_handler}.c`.
- [ ] `msgpack_handler_recv` returns `ERR_UNEXPECTED_MSG` even on success.

## Phase 1 — mechanical C cleanup (no behavior change)

- [ ] Add cleanup-attribute wrappers for libgit2 types in a new
      `src/cleanup.h`: `git_buf`, `git_diff`, `git_index`, `git_reference`,
      `git_object`, `git_tree`, `git_commit`, `git_status_list`, `git_config`,
      `git_repository` (where ownership is local). Follow the existing
      `STR_CLEANUP` / `GIT_BUF_INIT` pattern in `util.h`.
- [ ] Delete all `goto out` cleanup ladders in `git_handler.c` (~60
      `GH_CHECK_GOTO` sites). `GH_CHECK_*` macros shrink to plain early
      returns once cleanup is automatic.
- [ ] Split `src/git_handler.c` (2100 lines) into:
      - `src/log.h/.c` — logging (`gh_log*`, `gh_log_level_t`, env config)
      - `src/repo.h/.c` — `git_handler_repo_init/deinit`, repo discovery
      - `src/ops/status.c`, `ops/diff.c`, `ops/refs.c`, `ops/log.c`,
        `ops/config.c`, `ops/stash.c` — the `task_*` / `get_*` query functions
      - `src/dispatch.c` — request parsing → op lookup → job enqueue → response
- [ ] Move per-step timing out of individual task functions; time ops in the
      dispatch/runner layer so task bodies stay clean.

## Phase 2 — protocol redesign (behavior change, do as its own commit)

Current: one `CMD_GIT_STATUS` request → eagerly computed 28-key response map
(`magit_res_T` in `msgpack_handler.h`), every field populated every time.

Target:

- [ ] Request = `{id, op, args-map}`. Response = `{id, ok, data}` where `data`
      is op-specific structured msgpack (arrays/maps), **not** porcelain text.
      Elisp formats/displays; this eliminates all quoting/format-drift issues.
- [ ] Replace `enum CMD` + positional `tasks[]` array with an op table:
      `{name, handler, flags}` — adding an op = one function + one row.
- [ ] Status entries return as structured records
      `{x, y, path, old_path?}` instead of `-z` porcelain strings.
- [ ] First ops to port (read-only, hot paths):
      `status`, `diff-worktree`, `diff-staged`, `log`, `branches`,
      `stash-list`, `config-get`, `rev-parse`, `describe`, `upstream`.
- [ ] Elisp: extend `magit-client.el` with per-op send functions; keep the
      `git-info`-nil → git-CLI fallback in each `magit-*` accessor.

## Phase 3 — concurrency

- [ ] Replace per-request `pthread_create` ×19 + per-task
      `git_repository_open_ext` with a persistent worker pool
      (`src/pool.c`): N threads (default `min(8, nproc())`), each lazily opens
      and caches its own `git_repository` (libgit2 objects are not shareable
      across threads). Dispatch via mutex + condvar job queue.
- [ ] Cheap lookups (rev-parse, tag oids, config) run inline on the worker or
      are batched — they should not each spawn a thread.
- [ ] Status/diff/scan ops may still fan out internally where profitable,
      but share one index/status scan instead of three independent ones.

## Phase 4 — codegen for shared constants

- [ ] Single source of truth for protocol constants (op names, response keys,
      error codes). Generate `src/codes.h` via CMake `configure_file` or a
      small script; generate the matching elisp `defconst`s (e.g.
      `magit-info-*-enum` in `magit-status.el`) from the same source so the
      two sides cannot drift.
- [ ] `codes.h` is currently checked in and hand-edited — make it generated.

## Phase 5 — elisp-side perf

- [ ] `magit-server-filter`: stop `(concat buffer chunk)` per chunk
      (quadratic). Accumulate chunks in a list / unibyte buffer, parse when a
      full frame is present.
- [ ] Request timeout + sentinel cleanup for `pending-callbacks`.
- [ ] Server lifecycle: one process per repo root is fine; ensure restart on
      crash mid-request doesn't lose pending callbacks silently.

## Verification

Integration tests exist in two harnesses (14 tests each, same scenarios):

- Elisp/ERT: `test/magit-server-tests.el` — `make -C test test-server`
  (skips automatically when no magit-server binary is found; override with
  `MAGIT_SERVER` env var or `magit-server-program`).
- Python/unittest: `test/ipc/magit_ipc.py` client +
  `test/ipc/test_magit_server.py` — `make -C test test-ipc` or
  `python3 -m unittest discover -s test/ipc`.
- UI equivalence (ERT): `test/magit-server-ui-tests.el` renders
  `magit-status-mode` buffers via the git-CLI path
  (`magit-status-setup-buffer`) and the libgit2 path
  (`magit-status-setup-buffer-cb`) and asserts the buffer strings are
  `equal` — including text properties. `make -C test test-ui`.
  `make -C test test-uidiff SCENARIO=<name>` prints a compact line diff
  for one scenario (`test/ui-diff.el`).
- `1.py` = valgrind smoke test, `2.py` = one-shot IPC CLI; both use the
  shared python client and honor `MAGIT_SERVER`.

Covered states: clean, modified, staged, untracked, deleted, renamed,
detached HEAD, merge conflict, subdirectory pwd, sequential requests,
unborn branch / bare repo / unknown command (all currently get *no*
response — documented limitations), worktree diff contents.

UI-equivalence status: all 10 scenarios produce byte-identical status
buffers (verified `equal` on `buffer-string`, properties included).

`GIT_HANDLER_LOG_LEVEL=debug GIT_HANDLER_LOG_FILE=...` per-op timing
      already exists — benchmark `magit-status` open/refresh old vs new on
      small and large dirty repos before/after each phase.
- [ ] `test/magit-tests.el` + manual: status buffer, diff, log, stash, branch
      ops, detached HEAD, unborn branch, bare repo, worktrees, filenames with
      spaces/quotes/non-ASCII, merge conflicts.
