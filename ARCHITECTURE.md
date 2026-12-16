# Vigil architecture

The aim is that any file can be read top to bottom in a few minutes. Data flows one way:

```
            config.c ──> vg_config (one flat struct, no heap inside)
                              │
   runner.c ── check_host / check_systemd / check_disk / check_docker / check_net / check_backup / check_smart
                              │            (each fills a fixed-size vg_result)
                          explain.c        (attaches "see"/"next" shell commands; checks add "ran")
                              ▼
              runner_enrich: history.tsv ──> uptime %, days-to-full, changes since yesterday
                              │
        ┌─────────────────────┼───────────────────────────┐
     report.c              tui.c                       daemon.c
  (check, --json)        (vigil top)        history_record → alert_step → alert_dispatch
```

## Module map

| File | Role | Pure, unit-tested core |
|---|---|---|
| `vigil.h` | Core types: `vg_status`, `vg_kind`, `vg_result` + per-kind detail union | n/a |
| `util.c` | Bounded strings, strict number parsing, file read/write, monotonic time, status arithmetic | everything |
| `exec.c` | `vg_run()`: `fork` + `execvp`, captured output, stdin=/dev/null, SIGKILL on timeout | |
| `config.c` | Table-driven INI parser (`offsetof` field tables, per-type ranges) | `config_parse` |
| `config_validate.c` | Cross-field rules, safe-name checks; errors cite the section line | `config_validate` |
| `json.c` | jsmn-style tokenizer into a caller-supplied token array; depth limit 64 | `json_parse` |
| `json_query.c` | Path lookup (`State.Health.Status`, `Names.0`), unescape (incl. surrogate pairs), escape | all |
| `sock.c` | Non-blocking TCP/Unix connect, deadline send/recv via `poll()`, URL parser, HTTP response parser (Content-Length + chunked) | URL/response parsing |
| `check_host.c` | `/proc/meminfo`, `/proc/loadavg`, `/proc/uptime`, `/proc/stat`, thermal zones | parsers, `host_cpu_pct`, `host_evaluate` |
| `check_disk.c` | `statvfs`, mount-point test (`st_dev` vs parent), linear forecast | `disk_forecast_days` |
| `check_docker.c` | Raw HTTP/1.1 over `docker.sock`; inspect + list | `docker_eval_inspect` |
| `check_net.c` | TCP connect probe, HTTP status probe, https via curl | (mock servers) |
| `check_backup.c` | Newest / second-newest file scan | `backup_evaluate` |
| `check_smart.c` | `smartctl -H -A` (ATA, NVMe, SCSI formats) | `smart_parse`, `smart_evaluate` |
| `check_systemd.c` | `systemctl list-units --state=running,failed ...`: running services, yours vs system, failed units, watched services | `systemd_parse_units`, `systemd_in_list`, `systemd_is_system`, `systemd_evaluate` |
| `svc.c` | Per-service details for `vigil top`: one `systemctl show -p ... UNIT...` call for all units | `svc_parse_show`, `svc_sort` |
| `cmd.c` | POSIX shell quoting; `vg_cmd` attachments (display only, never executed) | `cmd_quote`, `cmd_join` |
| `explain.c` | Per-check "how do I see this myself" and "where do I look next" commands | all |
| `history.c` | TSV append, load, rotate; time-weighted uptime | `history_parse_line`, `history_uptime_pct` |
| `alert.c` | Notification state machine, `state.conf`, `alerts.log`, curl argv for webhooks | `alert_step`, `alert_build_cmd` |
| `runner.c` | Refreshes discovery, runs checks in section order and compares historical readings | n/a |
| `report.c` | Prioritized text, JSON in runner order and formatting shared with the TUI | gauges, sizes, JSON shape |
| `tui_term.c` | Raw termios, alt screen, guaranteed restore, width-aware line builder | `tui_text_width` |
| `tui.c` | Cursor, view switching (main / open / alerts), refresh, key loop | n/a |
| `tui_views.c` | Screen model (body lines carry a ref so the cursor stays visible), header, check rows, alert log, pinned guide and scrollable check details | n/a |
| `tui_svc.c` | SYSTEMD open view: service table and the pinned command panel | n/a |
| `init.c` | `/proc/mounts` filtering (real fs, dedupe, `\040` unescape), config writer and runtime discovery | `init_merge`, `init_parse_mounts` (round-trips through the parser) |
| `daemon.c` | Signal-driven loop; `daemon_cycle()` is a single testable iteration | `daemon_cycle` (temp-dir test) |
| `main.c` | Argument parsing, command dispatch. The only file not linked into the tests. | n/a |

## Safety guarantees

**Memory**

- No heap inside configs or results. `vg_config` (~90 KB) and result arrays are allocated as single blocks and freed
  as single blocks.
- Every heap allocation is local to one function and freed in it, or explicitly handed off with an ownership comment
  (`docker_resp.raw`, `hist_db.pts`).
- All string writes go through `snprintf` or `vg_strlcpy`; the codebase contains no `strcpy`, `sprintf`, `strcat`,
  `gets` or `system`. Truncation never splits a UTF-8 sequence (`json_str`, `json_escape`, TUI line builder).
- Input-size caps: config 256 KB with 1 KB lines, Docker inspect 512 KB, container list 4 MB, HTTP headers 8 KB,
  helper output 32 KB, JSON depth 64 and token count fixed by the caller.

**Processes and injection**

- External helpers run via `execvp(argv)`. Config strings are never passed to a shell. The test suite runs
  `echo 'hello; $(whoami)'` and checks the output is literal.
- curl gets the URL via `--url` (so a value can't be read as an option) and the body via `--data-raw` (so `@file`
  isn't expanded). CR/LF are removed from header values (`Title:` header injection is tested).
- Container names are restricted to `[A-Za-z0-9_.-]` before being placed in a Docker API path. HTTP URLs with
  whitespace or control characters are rejected at config load, so request lines can't be split.
- Every helper has a timeout and is SIGKILLed and reaped when it expires, with no zombies left behind. Output beyond
  the buffer is drained so the child can't block on a full pipe.

**Syscalls**

- `read`/`write` loops handle `EINTR`/`EAGAIN` and short writes. Network I/O uses `poll()` against one absolute
  monotonic deadline per probe, so a timeout of 300 ms is a 300 ms ceiling end to end (tested: 280–900 ms window).
- State files (`state.conf`, rotated `history.tsv`) are written to `*.tmp` and `rename()`d, which is atomic.
- `SIGPIPE` is ignored (broken sockets surface as `EPIPE`). Signal handlers only set `sig_atomic_t` flags and are
  installed without `SA_RESTART`, so sleeps and `poll()` wake immediately.

**Build**

- `-std=c11 -D_POSIX_C_SOURCE=200809L -Wall -Wextra -Werror -Wpedantic -Wshadow -Wformat=2 -Wstrict-prototypes
  -Wmissing-prototypes -Wvla -Wcast-qual -Wundef` on gcc and clang.
- Release builds add `_FORTIFY_SOURCE=2`, `-fstack-protector-strong`, PIE, `-z relro -z now`.
- `make test` builds with `-fsanitize=address,undefined -fno-sanitize-recover=all` and leak detection, and runs
  all suites. Any sanitizer report aborts the run.

## Design choices

- **Discovery supplements explicit checks.** At the start of each cycle, `init_refresh` replaces entries
  tagged with line -1. Disk paths and Docker names or aliases already in the config take precedence.
  Entries written by `vigil init` are explicit and persist when their targets disappear.
- **Presentation order is separate from execution order.** The CLI and TUI use the same index array
  to put critical, warning and skipped checks first. The TUI tracks the selected check by kind and
  name across refreshes. JSON, history and alerts retain the runner order.

- **One result type for everything.** Every check fills a `vg_result`: a status, a one-line `msg` explaining
  non-OK, a primary `metric` for history, and a detail union. Report, TUI, JSON, history and alerts all consume the
  same struct, so adding a check means adding one module and one runner line.
- **Pure core, thin I/O shell.** Each module splits "gather" (reads `/proc`, sockets, `stat`) from
  "evaluate" (numbers in, verdict out). The evaluators are exercised with fixtures, so thresholds and edge cases
  are tested deterministically.
- **The alert state machine tracks what the user was told, not the previous sample.** That single rule removes alert
  storms (flapping is absorbed), never delays an escalation, and still eventually delivers a held-back recovery.
- **Time-weighted history with change-triggered samples.** Writing on status change plus every
  `history_sample_sec` keeps the file small, while uptime % stays exact: the state between samples is known.
- **Plain-text state.** `history.tsv`, `state.conf` and `alerts.log` can be read and fixed with `cat`, `grep` and
  `vi` over SSH.
- **Muted palette, ASCII gauges.** `[######....]` reads on any terminal and in logs. The only non-ASCII character is
  the `─` rule. Color appears only on a TTY and never with `NO_COLOR` or `TERM=dumb`.
- **Strict config.** Unknown keys are errors, not warnings. A typo like `interval = 30` fails loudly with a line
  number instead of silently using defaults.
