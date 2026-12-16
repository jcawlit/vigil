# vigil

Vigil is a small Linux command-line tool for understanding a home server over SSH. It shows what needs
attention, suggests a command to investigate, and explains what to look for in the output.

## Try it

From the source directory, with GCC or Clang and Make installed, run

```sh
make
./vigil
./vigil top
```

No config file or background service is needed. Run `sudo make install` to put `vigil` on your path
and install the optional systemd unit. HTTPS probes use curl. SMART checks use smartctl.

## Read the report

```
$ vigil
vigil 1.0.0  homeserver  2026-12-15 20:15:00
0 crit  1 warn  0 skip  2 ok    status WARN
──────────────────────────────────────────────────────────────────────────────
NEEDS ATTENTION
  WARN  services  [systemd]  not running: jellyfin
        next $ systemctl status jellyfin.service
               Read Active and the last exit status
HOST
  OK    host  cpu 3%  mem 26%  swap 38%  load5 0.34  39C  up 29d 21h
DISKS
  OK    /  [####......]  43%  187.7 GB / 456.9 GB  245.9 GB free
──────────────────────────────────────────────────────────────────────────────
vigil top  explore a check     vigil --commands  learn the commands
```

Critical checks appear first, followed by warnings, skipped checks and healthy checks.
`SKIP` means Vigil couldn't verify the check. Exit codes are `0` for no warning or critical result,
`1` for WARN, `2` for CRIT and `3` for config or usage errors. Use `vigil --json` for scripts.

Run **`vigil --commands`** to see the full readings and command guide, including healthy checks.
Use `--no-commands` for just the readings. In the guide, `ran` shows the command Vigil invoked,
`see` shows how to inspect a reading yourself, and `next` suggests where to investigate.
Vigil displays the suggested commands for you to run yourself.

## Explore with vigil top

Move with `j` / `k` or the arrow keys. The bottom panel explains the selected check and suggests
a command. Press **`o`** or Enter for details, then `q` to go back.

- Open a disk to see space, the fill forecast when available, and how to read `df` and `du`.
- Open a Docker container to see its image, start time, restart policy, published ports and mounts
  when available. Mappings run from host to container. Long lists are abbreviated. The restart
  count is cumulative. Use the suggested `docker stats` command for a live resource sample.
- Open SYSTEMD to browse services with uptime, memory, PID and commands for the selected unit.
  The **yours** group includes watched units and services Vigil doesn't recognize as OS services.

`c` toggles commands · `f` filters out healthy checks · `a` opens the alert log · `r` refreshes · `q` quits

## Optional configuration

Vigil checks host vitals and systemd by default. It discovers mounted filesystems and Docker
containers on each run and refresh, including when a config file exists. Docker discovery needs
access to the configured socket. A missing default socket is normal on hosts without Docker.

Start with just the settings you want, or generate a starter file with your current mounts and containers.

```sh
mkdir -p ~/.config/vigil
vigil init -o ~/.config/vigil/vigil.conf
```

```ini
[systemd]
watch = docker, ssh

[http jellyfin]
url = http://127.0.0.1:8096/health

[backup nightly]
path = /mnt/backups
max_age_hours = 26
```

Explicit disk paths and container settings take precedence. List anything that must stay present
so Vigil can report it missing even after it disappears from discovery. Set `require_mount = yes`
for a dedicated drive. Vigil checks up to 32 disks and 32 containers, including stopped containers.

**Upgrading an existing config** can add checks and daemon alerts for newly discovered items.
To monitor only the disks and containers you list, add these settings to `[general]`.

```ini
[general]
discover_disks = no
discover_docker = no
```

Remove `show_commands = yes` from older generated configs to use the compact report.
The search order is `-c <file>`, `./vigil.conf`, `$XDG_CONFIG_HOME/vigil/vigil.conf`
(default `~/.config/vigil/vigil.conf`), then `/etc/vigil/vigil.conf`.
See [all settings](docs/vigil.conf.example).

## Optional history and alerts

`vigil daemon` requires a config. It records a small local history and can send alerts to ntfy,
Discord or a webhook. After installation, set up the service with

```sh
sudo vigil init -o /etc/vigil/vigil.conf
sudo systemctl daemon-reload
sudo systemctl enable --now vigil
```

With readable history in the same state directory, Vigil estimates disk fill time and shows
changes in disk use of at least 0.1 GB and increases in restart counts. It compares against the
nearest sample 23–25 hours old for the same check name. A missing baseline leaves the comparison
blank. Recreating a container can reset its counter.

## Development

```sh
make test          # AddressSanitizer and UndefinedBehaviorSanitizer
make -B CC=clang test
```

See [ARCHITECTURE.md](ARCHITECTURE.md) for how it fits together.
