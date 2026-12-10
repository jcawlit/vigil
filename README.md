# vigil

A small Linux server health check for when you're ssh'd in. One ~130 KB C binary, no dependencies.

Type `vigil` and see host vitals, disks, systemd services, Docker containers, HTTP/TCP services, backups and SMART
in one screen. Under each check is the shell command behind it, so you learn the standard tools as you go.

```
$ vigil
HOST
  OK    host      cpu 3%  mem 26% 1.9/7.5 GB  swap 38%  load 0.49 0.34 0.23  39C  up 29d 21h
        see  $ top -bn1 | head -n 5  # load, CPU, memory and swap in one screen
SYSTEMD
  WARN  services  42 running (8 yours)  2 failed: clamav-freshclam.service, logrotate.service
        ran  $ systemctl list-units --state=running,failed --plain --no-legend --no-pager
        next $ systemctl status clamav-freshclam.service  # its state and newest log lines
        next $ journalctl -u clamav-freshclam.service -b -n 50 --no-pager  # why it failed
DISKS
  OK    /         [####......]  43%  187.7 GB / 456.9 GB  245.9 GB free
        see  $ df -h /  # size, used and free space of this filesystem
```

- **ran**: the exact command vigil ran
- **see**: vigil read the data directly; this command shows the same thing
- **next**: shown only when something is wrong; where to look first

Exit code is `0` OK, `1` WARN, `2` CRIT, `3` config error.

## Install

```sh
make && sudo make install
vigil              # one-shot report
vigil top          # live dashboard
```

Needs only `gcc` or `clang` and `make`. `curl` (for `https://` checks) and `smartctl` are used if present.

## vigil top

Move with `j`/`k`, press `o` to open the section under the cursor, `q` to close it. Opening SYSTEMD lists every
service with uptime, memory and PID, grouped into **yours**, **failed** and **system**, with the commands for the
selected service pinned at the bottom.

`c` show/hide commands · `f` only problems · `a` alert log · `r` refresh · `q` quit

## Config

None needed: vigil auto-detects your disks and containers. To add service probes, backups or SMART:

```sh
vigil init -o ~/.config/vigil/vigil.conf
```

Lookup order: `-c <file>`, `./vigil.conf`, `~/.config/vigil/vigil.conf`, `/etc/vigil/vigil.conf`.
Every key is documented in [docs/vigil.conf.example](docs/vigil.conf.example).

```ini
[systemd]
watch = docker, ssh        # alert if these stop
ignore = clamav-freshclam  # don't care if this fails

[http jellyfin]
url = http://127.0.0.1:8096/health

[backup nightly]
path = /mnt/backups
max_age_hours = 26
```

Hide the commands once you know them: `--no-commands` or `show_commands = no`.

## Background service (optional)

`vigil daemon` checks on an interval, keeps a small history (uptime %, days until a disk is full) and sends alerts
to ntfy, Discord or a webhook.

```sh
sudo vigil init -o /etc/vigil/vigil.conf
sudo systemctl daemon-reload && sudo systemctl enable --now vigil
```

## Development

```sh
make test          # full suite under AddressSanitizer + UndefinedBehaviorSanitizer
make CC=clang test
```

See [ARCHITECTURE.md](ARCHITECTURE.md) for how it fits together.
