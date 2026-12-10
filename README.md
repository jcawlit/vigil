# Vigil

A tiny, human-debuggable watchdog for self-hosted Linux servers you reach over SSH.

One ~100 KB C binary replaces a Prometheus + node-exporter + cAdvisor + Grafana + Alertmanager stack for the
questions a home server actually needs answered:

- Is the box healthy? (CPU, memory, swap, load, temperature, uptime)
- Are the disks filling up, and **when will they be full**? Is the backup drive actually **mounted**?
- Are my **Docker containers** running, healthy, not OOM-killed, not crash-looping?
- Do my **services answer** (HTTP status + latency, TCP ports)?
- Did last night's **backup** run, and is it suspiciously **smaller** than the one before?
- Are the **drives** dying (SMART)?

It needs only `gcc`/`clang` + `make` to build: no libcurl, ncurses, sqlite or JSON library. Docker is spoken to as raw
HTTP/1.1 over its Unix socket. The dashboard is plain termios + ANSI. `curl` and `smartctl` are used only if
present, always via `fork()` + `execvp()` with argument arrays (no shell, ever).

## Quickstart

```sh
make                              # -> ./vigil   (~100 KB, stripped)
./vigil init -o vigil.conf        # inspects mounts, docker, block devices
$EDITOR vigil.conf                # add http/tcp/backup checks
./vigil check                     # one-shot report, exit 0/1/2
./vigil top                       # live dashboard (q to quit)
```

## What it looks like

`vigil check` on a real Ubuntu 20.04 box (hostname replaced). It shows a backup drive that isn't mounted, Docker
socket permissions, a 404, a backup that shrank 60%, and `smartctl` not installed:

```
vigil 1.0.0  homelab  2026-12-09 21:02:15
──────────────────────────────────────────────────────────────────────────────
HOST
  OK    host            cpu 2%  mem 26% 2.0/7.5 GB  swap 38%  load 0.92 0.60 0.40  41C  up 29d 5h
DISKS
  OK    /               [####......]  43%  187.7 GB / 456.9 GB  245.9 GB free
  CRIT  /mnt/backups    not available (No such file or directory)
DOCKER
  WARN  audiobookshelf  /var/run/docker.sock: permission denied (run as root or join the docker group)
SERVICES
  OK    fileserver      HTTP 200  2 ms
  CRIT  missing-page    HTTP 404  2 ms  HTTP 404 (expected 200)
  OK    ssh             open  0.2 ms
  OK    smb             open  0.2 ms
BACKUPS
  WARN  media           media-2026-12-09.tar  5.0h ago  1.1 MB  -60% vs prev  size dropped 60% vs previous (max 50%)
SMART
  SKIP  /dev/nvme0n1    smartctl not installed (apt install smartmontools)
──────────────────────────────────────────────────────────────────────────────
10 checks  5 ok  2 warn  2 crit  1 skip    status CRIT
$ echo $?
2
```

`vigil top` (110×30 terminal, colors removed). OK is dim green, WARN amber and CRIT muted red:

```
 VIGIL  homelab   up 29d 5h                                                                next  3s  21:00:33
 CPU [..........]   4%   MEM [###.......]  26%  2.0/7.5 GB   LOAD 0.45 0.44 0.33   TEMP 38C
──────────────────────────────────────────────────────────────────────────────────────────────────────────────
 HOST ────────────────────────────────────────────────────────────────────────────────────────────────────────
   OK    host            cpu 4%  mem 26% 2.0/7.5 GB  swap 38%  load 0.45 0.44 0.33  38C  up 29d 5h

 DISKS ───────────────────────────────────────────────────────────────────────────────────────────────────────
   OK    /               [####......]  43%  187.7 GB / 456.9 GB  245.9 GB free                      100.0% up
   CRIT  /mnt/backups    not available (No such file or directory)                                    0.0% up

 SERVICES ────────────────────────────────────────────────────────────────────────────────────────────────────
   OK    fileserver      HTTP 200  2 ms                                                             100.0% up
   CRIT  missing-page    HTTP 404  2 ms  HTTP 404 (expected 200)                                      0.0% up
   OK    ssh             open  0.1 ms                                                               100.0% up

 [r] refresh  [a] alerts  [f] filter issues  [j/k] scroll  [q] quit                      6 ok  2 warn  2 crit
```

## Commands

| Command | What it does |
|---|---|
| `vigil init [-o path] [--force]` | Writes a starter config from `/proc/mounts` (real local filesystems), running containers (if `docker.sock` is readable) and `/sys/block`. Prints to stdout without `-o`; refuses to overwrite without `--force`. |
| `vigil check [-c conf] [--json]` | Runs every check once. Aligned report (colors only on a TTY, never with `NO_COLOR`) or JSON. Side-effect free: reads history for forecasts, never writes. |
| `vigil top [-c conf] [--interval s]` | Live dashboard for SSH sessions. `r` refresh, `a` alert log, `f` only issues, `j`/`k`/arrows scroll, `q` quit. Handles resize; the terminal is restored on `q`, Ctrl-C, SIGTERM and SIGHUP. |
| `vigil daemon [-c conf]` | Checks every `interval_sec`, records history, sends alerts on transitions. `SIGHUP` reloads the config (an invalid new config is rejected and the old one kept); `SIGTERM`/`SIGINT` exit cleanly. |

Config lookup: `-c <path>`, else `./vigil.conf`, else `/etc/vigil/vigil.conf`.

**Exit codes:** `0` OK · `1` WARN · `2` CRIT · `3` config or usage error. SKIP counts as OK.

## Configuration

A fully annotated file with every key and its default is in [`docs/vigil.conf.example`](docs/vigil.conf.example).
Unknown keys, unknown sections, out-of-range numbers and contradictory thresholds are errors with a line number:

```
$ vigil check -c vigil.conf
vigil: vigil.conf:2: unknown key 'interval' in [general]
$ echo $?
3
```

| Section | Keys (defaults) | Verdicts |
|---|---|---|
| `[general]` | `interval_sec` 30, `state_dir` /var/lib/vigil, `alert_cooldown_sec` 1800, `history_sample_sec` 900, `history_max_kb` 512, `docker_socket`, `webhook_type` none\|ntfy\|discord\|generic, `webhook_url` | n/a |
| `[host]` | `mem_warn_pct` 80 / `mem_crit_pct` 92, `cpu_warn_pct` 85 / `cpu_crit_pct` 97, `swap_warn_pct` 80, `load_warn` / `load_crit` (0 = 1.5× / 3× CPUs, vs. 5-min load), `temp_warn_c` 80 / `temp_crit_c` 90, `enabled` yes | thresholds |
| `[disk <path>]` | `warn_pct` 80, `crit_pct` 90, `require_mount` no, `full_warn_days` 7 | missing path → CRIT; not a mount point (with `require_mount`) → CRIT; projected full within N days → WARN |
| `[docker <name>]` | `container` (= name), `max_restarts` 3 | exited/dead/restarting → CRIT; OOM-killed → CRIT; unhealthy → CRIT; paused/health starting → WARN; RestartCount > max → WARN |
| `[http <name>]` | `url`, `expect_status` 200, `timeout_ms` 3000, `warn_ms` 0 | refused/timeout/wrong status → CRIT; slow → WARN |
| `[tcp <name>]` | `host`, `port`, `timeout_ms` 2000, `warn_ms` 0 | refused/timeout → CRIT; slow → WARN |
| `[backup <name>]` | `path` (dir or file), `max_age_hours` 26, `min_size_mb` 0, `max_drop_pct` 0 | no files/too old/too small → CRIT; shrank > max_drop_pct vs previous → WARN |
| `[smart <device>]` | `temp_warn_c` 55, `temp_crit_c` 65, `realloc_warn` 1, `timeout_ms` 15000 | FAILED → CRIT; hot/reallocated/pending sectors → WARN; no smartctl → SKIP; no permission → WARN |

Notes:

- `http://` is spoken natively (non-blocking connect + `poll()`, latency is measured to the status line). `https://`
  URLs are probed with `curl` if it is installed.
- Backups: the newest non-hidden regular file in the directory (by mtime) is compared with the second newest.

## Alerts

The daemon remembers, per check, the status you were last **notified** about (`state.conf`). It notifies when the
current status differs from that, and either:

- it is an **escalation** (OK→WARN, OK→CRIT, WARN→CRIT): sent immediately, or
- `alert_cooldown_sec` has passed since the last notification (this covers recoveries and de-escalations).

A service flapping between OK and WARN therefore produces one alert per cooldown, not one per check interval. A
recovery held back by the cooldown is still delivered once the cooldown expires. Every alert, held-back transition
and failed webhook is appended to `<state_dir>/alerts.log`, which you can view with `vigil top` → `a`.

| `webhook_type` | Request (via `curl --data-raw … --url <url>`) |
|---|---|
| `ntfy` | text body, `Title:` header, `Priority:` high/default/low |
| `discord` | `{"content": "**vigil** host disk//: OK -> CRIT - 93% used"}` |
| `generic` | `{"host","kind","name","status","previous","recovered","message","title"}` |

## History and forecasts

`<state_dir>/history.tsv` is plain text (`epoch  kind:name  status  value`). A sample is written when a check
changes status, or at least every `history_sample_sec`. When the file passes `history_max_kb` it is rewritten
keeping the newest half, so it stays a few hundred KB.

- **Uptime %** is time-weighted over the last 7 days: each sample's status holds until the next one.
- **Days to full** is a least-squares fit of used GB over time (≥3 samples spanning ≥6 h), projected against free
  space. It is shown only when usage is growing.

## Install as a service

```sh
sudo make install                                  # /usr/local/bin/vigil + /etc/systemd/system/vigil.service
sudo vigil init -o /etc/vigil/vigil.conf && sudoedit /etc/vigil/vigil.conf
sudo systemctl daemon-reload && sudo systemctl enable --now vigil
journalctl -u vigil -f                             # startup, transitions, reloads
sudo systemctl reload vigil                        # SIGHUP: re-read config
```

[`deploy/vigil.service`](deploy/vigil.service) runs as root only because `docker.sock` and `smartctl` need it, and
locks everything else down: `ProtectSystem=strict` with only `/var/lib/vigil` writable, `NoNewPrivileges`, a
capability set of just `CAP_SYS_RAWIO CAP_DAC_READ_SEARCH`, `MemoryDenyWriteExecute`, a `@system-service` syscall
filter, and `MemoryMax=64M`. The daemon uses about 2.5 MB of RSS.

## Building and testing

```sh
make            # release: -O2, -Werror, FORTIFY_SOURCE, stack protector, PIE, full RELRO, stripped
make debug      # ./vigil-debug with ASan + UBSan
make test       # 513 checks across 17 suites, under -fsanitize=address,undefined
make CC=clang test
make install / uninstall / clean
```

The tests include a mock Docker Engine on a Unix socket (content-length, chunked, 404 and garbage responses), and a
mock loopback HTTP server (200/503, non-HTTP replies, hang-ups, and a server that never answers to verify the exact
timeout). They also cover JSON fuzzing (every truncated prefix and 5,000 random corruptions), the alert state
machine, history rotation, and a full daemon cycle writing history, state and alert logs.

## Limitations (v1.0)

- Checks run sequentially; a run's worst case is the sum of the configured timeouts.
- Backup directories are scanned non-recursively.
- `statvfs()` on a hung NFS mount can block. Prefer local mounts or a `tcp` check of the NFS server.
- `vigil check` and `vigil top` don't write history; forecasts and uptime come from the daemon.

See [ARCHITECTURE.md](ARCHITECTURE.md) for the module map and safety guarantees.
