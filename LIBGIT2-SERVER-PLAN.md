# magit-server (libgit2) refactor plan

Goal: turn the POC into a maintainable read-model server. libgit2 handles
read-only queries (status, diff, log, refs, config, stash); all mutations and
exotic queries stay on the git CLI via the existing `magit-git-*` path (the
`git-info` nil-fallback pattern already in the elisp is the template).

## Phase 0 — correctness fixes (before any refactor)

- [x] ~~`get_status_porcelain_z`: emit C-quoted paths~~ — verified
      unnecessary: `git status --porcelain -z` emits raw unquoted paths
      (that is the point of `-z`), and the server output is
      byte-identical for quotes/newlines/spaces/non-ASCII (tested).
      Remaining edge case: filenames that are not valid UTF-8 —
      msgpack `str` requires UTF-8; revisit with structured responses
      in Phase 2 (raw bytes or surrogateescape).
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
      reverse-refname order; non-HEAD symrefs listed by name only,
      HEAD's target branch not double-listed). `logs` verified
      byte-identical to `git log --decorate=full` on linux.git.
      `magit--git-wash-logs` no longer appends a stray newline.
- [x] **Never call `git_revwalk_sorting`**: any sort mode sets
      `walk->limited`, making libgit2 eagerly traverse the entire
      reachable history before emitting (~1.5M commits / 20–47s on
      linux.git vs 4ms for `git log`). The default unsorted walk is
      lazy and date-ordered — keep it that way.
- [x] `tag_desc`: `git describe --long --tags HEAD` via
      `run_git_capture` (git CLI). libgit2's `git_describe_commit` is
      ~100x slower without a commit-graph (26s vs 0.3s on linux.git);
      the previous hand-rolled version was O(commits × tags).
      `run_git_capture` now `chdir`s into the repo workdir/gitdir.
- [x] Add `GIT_STATUS_OPT_UPDATE_INDEX` to status options so repeated refreshes
      get faster (index stat cache is currently never refreshed).
- [x] Empty-string truthiness: server returns `""` for absent
      branch/upstream/subject; `magit-get-current-branch-v2`,
      `magit-get-upstream-branch-v2`/`-master`, `magit-upstream-subj` map
      `""` to nil. Empty diff strings no longer render bogus `(t)`
      sections (`magit-diff.el` guards).
- [x] Send an error response when a request would be dropped:
      `msgpack_handler_send_error(id, msg)` packs `{0: id, 29: msg}`
      (`MAGIT_RES_KEY_ERROR` / `magit-info-error-enum`). Sent for unknown
      or missing cmd, queue failures, worker abort/failure, and missing
      repo. `magit-server-request` signals on key 29;
      `magit-status-setup-buffer-new` falls back to the git-CLI path.
      Also fixed `after_git_root` never populating
      `upstream_branch_master` (key 28 was always empty).
- [x] `magit-client.el`: `magit-server-program` defcustom (env
      `MAGIT_SERVER` → package-relative → `~/.emacs.d/elpa/magit/...`
      fallback). `magit-status-setup-buffer-new` wraps the request in
      `condition-case` and falls back to `magit-status-setup-buffer`
      (git CLI) when the binary can't be started.
- [x] Delete or fix dead files: removed all uncompiled vim9-fuzzy
      leftovers (`fuzzy`, `grep`, `yank`, `mru`, `search_helper`,
      `timer`, `json_msg_handler`, `queue_work`, `stub_queue_work`,
      `str_pool`, `vim9-fuzzy.c`, `test-vim9-fuzzy.cxx`,
      `vim9_fuzzy_env.h.in`) and their commented-out CMakeLists
      references. `src/` now builds only `magit_server.c`,
      `msgpack_handler.c`, `util.c`, `git_handler.c` (+ `platform.h`).
- [x] `msgpack_handler_recv` returns `ERR_UNEXPECTED_MSG` even on success —
      now returns 0 on dispatch, `ERR_UNEXPECTED_MSG` only for
      malformed/unknown requests (which also get an error response).

## Phase 1 — mechanical C cleanup (no behavior change)

- [x] Add cleanup-attribute wrappers for libgit2 types in a new
      `src/cleanup.h`: `git_buf`, `git_diff`, `git_index`, `git_reference`,
      `git_object`, `git_tree`, `git_commit`, `git_status_list`, `git_config`,
      `git_repository` (where ownership is local). Follow the existing
      `STR_CLEANUP` / `GIT_BUF_INIT` pattern in `util.h`.
- [x] Delete all `goto out` cleanup ladders — done in `git_handler.c`
      before the split (all sites converted to `GIT_*_CLEANUP`
      attributes + `GH_CHECK_RET`); `GH_CHECK_GOTO` macro removed.
- [x] Split `src/git_handler.c` (2298 lines) into `src/log.{c,h}`,
      `src/repo.{c,h}`, `src/common.{c,h}` (shared ref/capture helpers),
      `src/ops/{log,refs,status,diff,stash,config}.c` + `src/ops.h`
      (task_* decls), and `src/dispatch.c` (req struct, parallel runner,
      worker, after_git_root, queue). `git_handler.h` remains the public
      API header.
- [x] Per-step timing already lives in the dispatch layer:
      `parallel_task_runner` + `gh_log_step` for fan-out tasks,
      `GH_STEP`/`RUN_TASK*` macros in `git_root_worker` for sequential
      ones. Task bodies contain no timing code.

## Phase 2 — protocol redesign (behavior change, do as its own commit)

Current: one `CMD_GIT_STATUS` request → eagerly computed 28-key response map
(`magit_res_T` in `msgpack_handler.h`), every field populated every time.

Target:

Progress (first pass landed):

- [x] Request = `{id, op, args-map}`. Response = `{id, ok, data}`.
      Implemented in `codes.h`/`msgpack_handler.c`/`dispatch.c`
      (`git_handler_queue_op`, `g_ops[]` table, `magit-server-request-op`).
      Legacy `cmd=1` bundle still works unchanged.
- [x] Op table: `{name, handler}` rows in `dispatch.c`; adding an op =
      one function + one row (`OP_STR_TASK` macro for text-returning
      task getters). `flags` not needed yet — revisit if some ops must
      run inline vs. on the pool.
- [ ] `data` is op-specific structured msgpack (arrays/maps), **not**
      porcelain text. *Current state: ops wrap the existing `task_*`
      getters and return their raw text as a msgpack str — correct but
      not yet structured. Upgrade per-op as elisp consumers migrate.*
- [ ] Status entries return as structured records
      `{x, y, path, old_path?}` instead of `-z` porcelain strings.
- [x] First ops ported (all return text today; structured upgrade TBD):
      `status`, `diff-worktree`, `diff-staged`, `logs`, `branches`,
      `stash`, `worktrees`, `untracked-config`, `config-list`,
      `head-subject`, `symbolic-head`, `rev-short-head`, `rev-by-idx`,
      `origin-head`, `tag-*`, `describe*`, `rev-head`, `rev-parse`,
      `config-get`, `branch-upstream`, `upstream-subj`.
      (`stash-list`/`upstream` covered by `stash`/`branch-upstream`/
      `upstream-subj`; add list/upstream variants when consumers need them.)
- [x] Elisp: `magit-server-request-op`/`-async` in `magit-client.el`;
      `magit-git-info-new` builds a **lazy** git-info alist of
      (enum . (op . args)) specs — `magit-info-get` resolves each op
      on first access and memoizes into the cell. `magit-git-info-
      prefetch` fires all arg-less ops async at setup (parallel on
      the server threadpool, `UV_THREADPOOL_SIZE=16`); the two diff
      ops stay lazy and are only sent when the porcelain status
      shows worktree/index changes (`magit-git-info--no-prefetch`).
      `git-info-for-hooks` is also kept buffer-local so refreshes
      keep using the server path.
- [x] New ops for lazy fields: `head-log-line`, `is-bare`,
      `dot-git-dir`; `upstream-subj` now takes `upstream` (short
      name) and prefixes `refs/remotes/` itself; `OP_STR_TASK` maps
      `GIT_ENOTFOUND` to `""` matching bundle semantics.
- [x] Diff sections (`magit-insert-{un,}staged-changes`) check the
      porcelain XY codes before forcing the diff ops, and call
      `magit-cancel-section` when clean — same rendering as an empty
      `git diff`.

Measured on linux.git (warm): git-CLI 0.55s, legacy bundle 0.64s,
lazy+prefetch **0.42s**; clean repos skip both diff ops entirely.

## Phase 3 — concurrency (libuv-native, no pthreads)

libuv's own threadpool (`uv_queue_work`, `UV_THREADPOOL_SIZE=16` set
in `magit_server.c`) is the worker pool — do **not** hand-roll
`src/pool.c`. Each op already runs as one `uv_work_t`.

- [x] Removed the last pthread users — the server now builds without
      any pthread dependency (libuv threadpool only):
      - `parallel_task_t`/`RUN_PARALLEL_TASKS` in `dispatch.c`
        → `cmd=1` bundle is staged `uv_work_t` fan-out:
        `bundle_task_worker`/`bundle_task_after` run the 19 phase-1
        getters as individual works (each opens its own repo, as
        before); `data->pending` counts down on the loop thread and
        the last completion queues `bundle_phase2_worker`, which runs
        the dependent lookups (rev-head → branch → upstream →
        upstream-subj → head-log-line → gating) on one repo handle.
        `after_git_root` assembles the response as before.
      - `pthread_once`/`pthread_self` in `log.c` → `atomic_int`
        one-shot init (`gh_log_ensure_init`) + `uv_thread_self()`.
- [x] Per-thread `git_repository` caching: **skipped — unnecessary**.
      `git_repository_open_ext` measured ~1 ms/op on linux.git (lazy
      open; refs/objects read on demand). If profiling ever shows it
      mattering, revisit then.
- [x] Cheap lookups already run as single ops on the pool — no
      per-op thread spawn exists anymore (that was pthread-era).
- [ ] Status/diff/scan ops may still fan out internally where
      profitable, but share one index/status scan instead of three
      independent ones (libgit2 `git_status_list_new` reuse).
      Deferred — ops are already parallel via the threadpool; revisit
      if profiling shows scan cost dominating.

## Phase 4 — elisp consolidation & naming unification

Two jobs: (a) collapse the dual git-CLI/server code paths into single
canonical functions, and (b) unify naming. Do this *after* the file
split (Phase 1) and protocol redesign (Phase 2) so renames don't collide
with structural moves. Mechanical changes only — the UI-equivalence
suite (`make -C test test-ui`) must stay byte-identical throughout.

### Elisp consolidation (do before renames)

The POC grew a parallel universe: ~15 functions exist in CLI and
server variants (`magit-get-current-branch`/`-v2`,
`magit-status-setup-buffer`/`-new`/`-cb`, `magit-diff--get-value`/`-new`,
`magit-log--get-value`/`-new`), `git-info` is threaded as an optional
arg, and `git-info-for-hooks` is dynamically bound to smuggle the
server response through ~20 call sites. Some canonical git-CLI
functions even consult `git-info-for-hooks` internally (e.g.
`magit-git.el` `magit-rev-by-idx`, `magit-list-worktrees`) — that
pollution must go.

Design decision (already made): **one pipeline, polymorphic fetch.**
Do NOT fork the rendering tree — presentation (section inserters,
faces, hooks) is identical on both paths; only data acquisition
differs. `magit-status-setup-buffer-cb` remains the server entry
point, but everything below it converges back onto the canonical
functions.

**Status: done.** What landed:

- All `*-v2`/`*-new` duals collapsed into canonical functions with an
  optional trailing `git-info` arg: `magit-get-current-branch`,
  `magit-get-upstream-branch`, `magit-get-current-tag`,
  `magit-diff--get-value`, `magit-log--get-value`,
  `magit-get-mode-buffer` (gained `topdir`),
  `magit-setup-buffer-internal` (gained `git-info`),
  `magit-status-refresh-buffer` (skips `update-index --refresh` when
  `magit-buffer-git-info` is set). `magit-bare-repo-p-new` inlined at
  its single call site; `magit-generate-new-buffer` renamed
  `magit-generate-buffer`; `magit-refresh-buffer-new` and
  `magit-setup-buffer-internal-new` deleted.
- `git-info-for-hooks` → `magit-buffer-git-info`, now `defvar-local`
  **and** `permanent-local` (required: major-mode activation runs
  `kill-all-local-variables`). Deviation from plan: instead of
  threading `git-info` through ~20 hook call sites (hooks can't take
  arguments), it is a buffer-local var — same idiom as
  `magit-buffer-diff-args`. The "smuggling" is gone; reads are
  explicitly buffer-scoped and nil outside server buffers, which
  also satisfies the "purge canonical CLI functions" item by
  construction.
- Server git-info machinery (wire-key enums, `magit-info-get`, lazy
  spec resolution, `magit-git-info-new`, prefetch) moved from
  `magit-status.el` to `magit-client.el` where it belongs.
- Default decided: `magit-status` → `magit-status-setup-buffer` tries
  `magit-status--try-server` first (returns buffer-or-nil), falls
  back to `magit-status--setup-buffer-cli`. `magit-status-new` is now
  a `defalias` of `magit-status`. Server path is skipped for
  remote (`file-remote-p`) directories.
- Per-section fallbacks kept: unmerged diffs, bare/unborn, missing
  binary (try-server's `condition-case` → nil → CLI).

Remaining `-new` names (cosmetic, for the naming pass):
`magit-setup-buffer-new` macro (only caller is the server path),
`magit-version-new`/`magit-startup-asserts-new` (deliberate fork
stubs that skip git calls at startup — keep or inline, low value).

### Naming (after consolidation)

The codebase currently mixes several naming schemes; pick one per layer
and rename mechanically (no behavior change).

C side (`src/`):

- [ ] File names: `git_handler.c` → split per Phase 1; remaining flat
      files use inconsistent styles (`msgpack_handler.c`, `json_msg_handler.c`,
      `queue_work.c`). Pick `<module>.c/.h` pairs, drop `_handler` where it
      adds nothing (`msgpack.c`? or keep `msgpack_handler` consistently —
      decide once).
- [ ] Function prefixes are inconsistent: `get_*` (`get_log`,
      `get_status_porcelain_z`, `get_staged`, `get_diff_patch`),
      `task_*` wrappers, `git_*` (`git_rev_head`, `git_config_list_z`,
      `git_head_subject`), `list_*` (`list_worktrees_porcelain`),
      `magit_*`/`gh_*`/`GH_*`. Standardize on one prefix per module
      (e.g. `status_*`, `diff_*`, `log_*`, `refs_*`) with `gh_` reserved
      for logging helpers.
- [ ] `gh_` vs `GH_`: lowercase for functions (`gh_log`, `gh_now_ms`),
      uppercase only for macros/types (`GH_LOG_*`, `GH_CHECK_*`) — mostly
      already true; enforce in review.
- [ ] Request/response struct fields: `magit_res_T`, `git_root_req_T`,
      `kstring_t *` members named after wire keys (`head_log_line`,
      `rev_by_idx`). Align member names with the Phase 2 op/response
      schema names so `msgpack_handler.c` packing order is self-evident.
- [ ] `MAGIT_RES_KEY_*` enum in `codes.h`/`msgpack_handler.h` vs elisp
      `magit-info-*-enum` constants: after Phase 2 codegen these should
      share generated names (e.g. `MAGIT_KEY_STATUS` ↔
      `magit-key-status`), not hand-maintained parallel lists.

Elisp side (`lisp/`) — after consolidation, what remains is naming:

- [ ] `magit-setup-buffer-new` macro: the only surviving `-new`
      suffix after consolidation — rename once the naming scheme is
      picked (e.g. fold into `magit-setup-buffer` via a git-info
      keyword, or `magit--setup-buffer-server`).
- [ ] `magit--git-wash-*` (logs/diff-lines/staged): these are server-side
      washers parallel to `magit--git-wash`; pick one naming scheme
      (`magit--server-wash-*`?) once consolidation settles which are
      still needed.
- [ ] `magit-info-*-enum` constants (1–28 in `magit-status.el`) are
      positional wire keys — after Phase 5 codegen they become generated;
      consider replacing the numeric enums entirely with keyword keys
      (`:status`, `:diff`) if msgpack maps support them cheaply.
- [ ] `magit-server-*` prefix in `magit-client.el` is fine; ensure new
      per-op senders follow `magit-server-request-<op>` naming.

Ordering note: do renames in dedicated commits *after* each structural
phase lands, so `git log -M`/`git blame` stays readable. Mechanical
renames only — no opportunistic refactors in the same commit.

## Phase 5 — codegen for shared constants

- [x] Single source of truth: `src/protocol.txt` (sections `[keys]`,
      `[request]`, `[opres]`, `[cmd]`, `[ops]`, `[errors]`).
      `src/gen_protocol.py` generates `src/codes.h` (all five enums:
      ERR, MSGKEY, MAGIT_OP_KEY, CMD, MAGIT_RES_KEY — the last two moved
      out of `msgpack_handler.h`, which now just includes `codes.h`)
      and `lisp/magit-protocol.el` (`magit-info-*-enum` defconsts plus
      `magit-op-<name>` op-name strings). Regenerate with
      `python3 src/gen_protocol.py`; both outputs are committed
      generated artifacts (build-time codegen via CMake remains a
      possible later step — the elisp make build is already broken
      upstream of this fork).
- [x] `codes.h` is generated, not hand-edited.

## Phase 6 — elisp-side perf

- [x] `magit-server-filter`: stop `(concat buffer chunk)` per chunk
      (quadratic). Accumulate chunks in a list / unibyte buffer, parse when a
      full frame is present. Done: pending bytes stored as
      `(chunks . total-len)` in `magit-server-buffers`, joined once per
      filter call.
- [x] Request timeout + sentinel cleanup for `pending-callbacks`:
      `magit-server-sentinel` now flushes every pending callback with an
      error map (`{id, 29: "magit-server exited (...)"}`) when the process
      dies, so sync waiters and lazy git-info cells resolve immediately
      instead of polling until their own timeouts.  Sync requests already
      had a timeout via `magit-server--wait-for-response`.

## Phase 7 — cross-platform

Goal: build with MinGW (`cmake/toolchains/windows.cmake`, copied from
vim9-fuzzy pattern) with no runtime platform checks scattered in code.

- [x] `platform.h` — compat shims (`gh_localtime_r`; `localtime_s` on
      `_WIN32`). Add further shims here rather than `#ifdef` in code.
- [x] `run_git_capture` rewritten on libuv: `uv_spawn` + `uv_pipe` stdout/
      stderr capture, `options.cwd` instead of fork+chdir+execvp+poll+
      waitpid. Runs its own private `uv_loop` synchronously (still called
      from worker threads), so the signature is unchanged and `git
      describe` stays non-blocking relative to the IPC loop.
- [x] pthread fan-out in `git_handler.c` (`pthread_once`,
      `pthread_create`/`join` per request) → libuv `uv_queue_work` /
      `call_once`. Overlaps with Phase 3 (thread pool). (Done in Phase 3.)
- [x] Toolchain files: `cmake/toolchains/{windows,gcc,clang}.cmake`.
      `windows.cmake` prefers a real MinGW-w64 toolchain and falls back
      to `zig cc` via generated `x86_64-w64-mingw32-*` wrapper scripts
      (plus a `windres` wrapper around `llvm-windres` for libgit2's
      `git2.rc`). `COMPILE_OPT` propagates the toolchain file (and the
      wrapper bin dir) to ExternalProject sub-builds.
- [x] Windows build: **succeeds** — `magit-server.exe` (PE32+ x86-64)
      links and all deps cross-build. OpenSSL turned out not to be a
      blocker: magit-server performs no network I/O, so libgit2 is built
      with `-DUSE_HTTPS=OFF` on WIN32 and `ext/openssl` is skipped;
      `z`/`pcre`/`ssl`/`crypto` drop off the link line (libgit2 bundles
      zlib objects and uses its builtin regex there). Needed link libs:
      `advapi32 bcrypt dbghelp gdi32 iphlpapi ntdll psapi rpcrt4 secur32
      sspicli userenv ws2_32 wsock32`. Source fixes: `u_int64_t`→`uint64_t`,
      `setenv`→`gh_setenv`, POSIX header includes moved behind
      `platform.h` (`winsock2.h` for `ntohl` on `_WIN32`). libgit2's
      own tests/cli are now disabled (`-DBUILD_TESTS=OFF -DBUILD_CLI=OFF`)
      which also speeds up native builds.
      Build: `cmake -B build-windows -DCMAKE_TOOLCHAIN_FILE=cmake/toolchains/windows.cmake -DENABLE_TESTS=OFF && cmake --build build-windows`.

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
- `test/ipc/valgrind_smoke.py` = valgrind smoke test,
  `test/ipc/ipc_cli.py` = one-shot IPC CLI; both use the shared python
  client and honor `MAGIT_SERVER`.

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
