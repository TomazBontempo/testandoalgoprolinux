# kio-rclonemount

A KIO worker for KDE Plasma 6 that shows your rclone remotes in
Dolphin's **Network** view without mounting them. Each remote is
mounted by systemd **only when you actually open it**, and unmounted
automatically after sitting idle.

## The problem

If you manage rclone mounts with systemd automount units, pointing
Dolphin shortcuts directly at the mount paths defeats the whole setup:
just *opening* the Network view makes Dolphin stat those paths to draw
the icons, which triggers the automounts — and suddenly every cloud
remote is mounted, even though you never opened any of them.

## The solution

This project adds a small virtual protocol, `rclonemount:/`, that sits
between Dolphin and the real paths:

```text
Dolphin
   ↓
rclonemount:/MyDrive         (virtual URL — answered from memory)
   ↓
/mnt/cloud/MyDrive           (real path — touched only when you enter)
   ↓
systemd .automount → .mount
   ↓
rclone mount
```

The worker never runs `rclone mount`, `systemctl` or `sudo`. It simply
translates `rclonemount:/...` URLs to the paths under the mount root —
and chooses *when* to touch them:

- **`stat()` on the first level** (what Dolphin does when drawing the
  Network view) is answered synthetically from memory — "it's a folder,
  icon `folder-remote`" — without consulting the real path. No
  automount fires.
- **`listDir()` and reads inside a remote** (when you actually enter
  it) are rewritten to the real path and forwarded to the `file` worker
  via `KIO::ForwardingWorkerBase`. The first access to the path is what
  triggers the systemd `.automount` unit — only that remote's.
- **`listDir()` of the protocol root** (`rclonemount:/`) is a fully
  synthetic listing with one item per remote, touching no mount at all.

Features:

- Lazy, per-remote mounting driven entirely by your existing systemd
  units — nothing about rclone or systemd is changed or duplicated
- Previews and direct file opening keep working (the worker exposes the
  real local path of each file to applications)
- A diagnostic mode (default on fresh installs) that logs every
  operation and refuses to touch the disk, so you can verify the
  behavior before enabling anything
- Path validation: remote names are checked and paths cannot escape the
  mount root

Verified on Fedora KDE Plasma 6 (Qt 6 / KDE Frameworks 6).

Throughout this guide `MyDrive` is a placeholder — substitute the name
of each of your remotes (e.g. `OneDrive`, `GoogleDrive`, `Dropbox`).

**About names**: the names the worker uses are the names of the **mount
directories** (subdirectories of `MountRoot`), not necessarily the
remote names registered in `rclone config`. Example:

```text
rclone remote:     onedrive-personal:
Local mountpoint:  /mnt/cloud/OneDrive
Remotes= entry:    OneDrive
URL in Dolphin:    rclonemount:/OneDrive
```

## 1. Prerequisite: on-demand mounting with systemd

The plugin mounts nothing itself — it assumes that accessing
`/mnt/cloud/<Remote>` already mounts the remote via systemd automount.
If you don't have that yet, set it up first (once per remote):

**a)** Have the remote configured and working in rclone:

```sh
rclone config          # create/verify the remote
rclone config file     # note the rclone.conf path
rclone lsd MyDrive:    # must list the remote's top-level folders
```

Testing with `rclone lsd` before creating the units separates rclone
authentication problems from systemd/KIO problems.

**b)** FUSE notes, depending on your architecture:

- If the units run as **root** (system units, as in the example below)
  and the person accessing the files is your desktop user, the
  `allow_other` option is required in the unit's `Options` — without it
  only the mounting user can see the filesystem.
- `user_allow_other` in `/etc/fuse.conf` is only required when the
  **mounting** process is non-root. For system units you normally don't
  need to touch that file.
- The `mount.rclone` helper is only needed if the unit uses
  `Type=rclone` (as below). If it doesn't exist on your system:

  ```sh
  sudo ln -s "$(which rclone)" /usr/sbin/mount.rclone
  ```

**c)** Create the unit pair. The file names must mirror the path
(`/mnt/cloud/MyDrive` → `mnt-cloud-MyDrive.*`); for paths with spaces
or accents, generate the correct name with:

```sh
systemd-escape --path --suffix=mount /mnt/cloud/MyDrive
systemd-escape --path --suffix=automount /mnt/cloud/MyDrive
```

`/etc/systemd/system/mnt-cloud-MyDrive.mount`:

```ini
[Unit]
Description=rclone mount for MyDrive

[Mount]
What=MyDrive:
Where=/mnt/cloud/MyDrive
Type=rclone
Options=rw,_netdev,allow_other,args2env,vfs-cache-mode=writes,config=/PATH/TO/rclone.conf,cache-dir=/var/cache/rclone
```

`/etc/systemd/system/mnt-cloud-MyDrive.automount`:

```ini
[Unit]
Description=Automount for MyDrive

[Automount]
Where=/mnt/cloud/MyDrive
TimeoutIdleSec=300

[Install]
WantedBy=multi-user.target
```

**d)** Enable the `.automount` (not the `.mount` — the trigger is what
gets enabled):

```sh
sudo systemctl daemon-reload
sudo systemctl enable --now mnt-cloud-MyDrive.automount

systemctl is-active mnt-cloud-MyDrive.automount   # expected: active
systemctl is-active mnt-cloud-MyDrive.mount       # expected: inactive
ls /mnt/cloud/MyDrive                             # mounts on demand and lists
```

> **About `TimeoutIdleSec`**: with `TimeoutIdleSec=300`, systemd will
> **attempt** to unmount the filesystem after roughly five minutes
> without accesses. The actual unmount may happen later — residual
> accesses, open files, directories in use, or simply the cadence of
> the kernel's expiry checks can delay it. In tests on Fedora the
> unmount happened at around 8 minutes. Use ~15 minutes as a practical
> threshold to start investigating — not as a systemd guarantee.

## 2. Building and installing the plugin

Dependencies on Fedora (package names vary on other distributions; you
need CMake, extra-cmake-modules and the Qt 6 + KF6 KIO/KConfig
development headers):

```sh
sudo dnf install git gcc-c++ cmake extra-cmake-modules \
    qt6-qtbase-devel kf6-kio-devel kf6-kconfig-devel
```

(`ninja-build` is optional — add `-G Ninja` to the configure step if
you prefer it. Depending on the KF6 version, configure may also ask for
`kf6-ki18n-devel`, a KF6 ecosystem dependency, not one of this
project.)

Find your system's KIO plugin directory — the plugin must land next to
the official workers:

```sh
find /usr -name 'file.so' -path '*kf6/kio*'
# Fedora/openSUSE: /usr/lib64/qt6/plugins/kf6/kio/
# Arch:            /usr/lib/qt6/plugins/kf6/kio/
# Debian/Ubuntu:   /usr/lib/x86_64-linux-gnu/qt6/plugins/kf6/kio/
```

Clone, build and install. The `/usr` prefix makes KDE's CMake compute
your distribution's plugin directory; with the default (`/usr/local`)
the plugin may end up outside the path KDE searches:

```sh
git clone https://github.com/TomazBontempo/kio-rclonemount.git
cd kio-rclonemount
cmake -B build -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=/usr
cmake --build build
sudo cmake --install build
kbuildsycoca6 --noincremental   # refresh KDE's protocol cache
```

Confirm that `rclonemount.so` appeared in the directory found above.

## 3. Configuration

Create `~/.config/kio_rclonemountrc` listing **your** remotes (the
names of the subdirectories of `MountRoot`):

```ini
[General]
MountRoot=/mnt/cloud
Remotes=MyDrive,OtherDrive
DiagnosticMode=true
```

| Key | Default | Description |
|---|---|---|
| `MountRoot` | `/mnt/cloud` | Root of the automount points. |
| `Remotes` | *(empty)* | Explicit list of mountpoints. **Set**: the worker uses the list, and entries appear in Network even if the directory doesn't exist yet. **Empty**: the worker enumerates the existing subdirectories of `MountRoot` (a read of the parent directory, which triggers no automount) — in that case the directory must exist. |
| `DiagnosticMode` | `true` | Validation phase (below). Set to `false` to activate. |

**Always** start with `DiagnosticMode=true` on a fresh install: in that
mode the worker only logs the operations it receives and **refuses any
disk access** — no mount is ever triggered. For quick tests, the
environment variable `KIO_RCLONEMOUNT_DIAGNOSTIC=1`/`=0` overrides the
setting.

## 4. Shortcuts in the Network view

If you already had shortcuts pointing directly at the real paths, they
will keep mounting everything when Network opens. Back them up and
remove them:

```sh
cp -a ~/.local/share/remoteview ~/.local/share/remoteview.before-kio 2>/dev/null

grep -Rni '^URL=file:///mnt/cloud' ~/.local/share/remoteview 2>/dev/null
# move/delete the files listed; the grep must end up with no results
```

Create one shortcut per remote —
`~/.local/share/remoteview/MyDrive.desktop`:

```ini
[Desktop Entry]
Icon=folder-remote
Name=MyDrive
Type=Link
URL=rclonemount:/MyDrive
```

(Ready-made templates live in `examples/remoteview/`.) Finally run
`kbuildsycoca6 --noincremental` — not strictly required for the
shortcuts, but harmless and it avoids stale cache states.

Note: native entries KDE already shows in Network (e.g. a
"Google Drive" from `kio-gdrive`) are independent from these shortcuts
— keep or hide them as you prefer.

## 5. Validation (diagnostic mode)

With `DiagnosticMode=true`, every operation is logged to
`~/.cache/kio_rclonemount/diagnostic.log` (and to the user journal,
logging category `kf.kio.workers.rclonemount`).

```sh
rm -f ~/.cache/kio_rclonemount/diagnostic.log
# Open Network in Dolphin — WITHOUT clicking the shortcuts
cat ~/.cache/kio_rclonemount/diagnostic.log
systemctl is-active mnt-cloud-MyDrive.mount   # expected: inactive
```

Repeat the `rm -f` before each test round so operations from earlier
runs don't mix in. You can also validate from a terminal, without
Dolphin:

```sh
kioclient ls 'rclonemount:/'         # lists the remotes, mounts nothing
kioclient ls 'rclonemount:/MyDrive'  # in diagnostic mode: only MODO-DIAGNOSTICO.txt
```

Interpreting the result:

- **Only `stat` lines in the log and mounts `inactive`** → perfect.
  Proceed to activation keeping one shortcut per remote.
- **`listDir` lines for a specific remote just from opening Network** →
  some Dolphin/KIO component is listing the targets ahead of time. Use
  the alternative model: remove the individual shortcuts and create a
  single one with `URL=rclonemount:/` (template in
  `examples/remoteview/CloudDrives.desktop`). The root listing is
  synthetic, so nothing mounts; only entering a specific remote mounts
  it.
- If you click a remote while in diagnostic mode, the folder shows only
  a `MODO-DIAGNOSTICO.txt` marker and every other operation is refused
  with an explanatory message — visual confirmation that nothing
  touched the disk.

## 6. Activation

In `~/.config/kio_rclonemountrc`:

```ini
DiagnosticMode=false
```

Then **close all Dolphin windows and reopen**: the configuration is
read when the worker process starts, and KIO keeps workers pooled for a
few minutes — a leftover worker would stay in diagnostic mode until
recycled. (No `kbuildsycoca6` is needed for a configuration change —
only after installing the plugin or changing protocols.)

## 7. Expected behavior

| Action | Result |
|---|---|
| Open Network | Shortcuts appear, no remote mounts |
| Open a remote | Only the accessed remote is mounted (short wait on the first listing) |
| Leave the folder | The mount can be unmounted after becoming truly idle (see the `TimeoutIdleSec` note in step 1) |
| Keep a file open | The mount may stay active — correct behavior |
| Extra entry in the sidebar's "Remote" section | May appear while the FUSE mount is active (observed on Fedora); a visual indicator, not a problem |
| Close Dolphin | Not required for unmounting — in tests the unmount happened with Dolphin open on another folder |

In the tested environment (Fedora KDE Plasma 6), previews of
images/videos/PDFs and direct file opening kept working normally: the
operations are forwarded to the local mount and the worker exposes each
file's real path (`UDS_LOCAL_PATH`). External applications' behavior
may vary depending on their KIO URL integration.

## 8. Maintenance

- **Adding a remote**: repeat step 1c–1d for the new path, add the name
  to `Remotes=` and create the matching `.desktop` shortcut.
- **After a relevant Qt/KDE Frameworks upgrade**: if the worker stops
  loading ("unknown protocol") or shows binary incompatibility, rebuild
  and reinstall (step 2). No need to rebuild preventively after every
  minor update.
- **Logs in production**: operations go to the user journal —

  ```sh
  journalctl --user -f | grep --line-buffered rclonemount
  ```

  The `~/.cache/kio_rclonemount/diagnostic.log` file is only written in
  diagnostic mode.

## 9. Uninstalling

Removing the plugin does not change or remove the rclone and systemd
configuration. There are two levels:

### Removing only the KIO worker

```sh
# 1. Restore/remove the rclonemount:/ shortcuts
rm -f ~/.local/share/remoteview/*.desktop
cp -a ~/.local/share/remoteview.before-kio/. ~/.local/share/remoteview/ 2>/dev/null

# 2. Remove the plugin (directory found in step 2)
sudo rm /usr/lib64/qt6/plugins/kf6/kio/rclonemount.so

# 3. Remove configuration and log
rm -f ~/.config/kio_rclonemountrc
rm -rf ~/.cache/kio_rclonemount

# 4. Refresh the cache and reopen Dolphin
kbuildsycoca6 --noincremental
```

On-demand mounting keeps working by path (`/mnt/cloud/...`) — only
Dolphin's visual layer is removed.

### Reverting on-demand mounting too

Only if you also want to undo step 1 entirely:

```sh
sudo systemctl disable --now mnt-cloud-MyDrive.automount
sudo systemctl stop mnt-cloud-MyDrive.mount
sudo rm /etc/systemd/system/mnt-cloud-MyDrive.{mount,automount}
sudo systemctl daemon-reload
```

Also remove the `mount.rclone` symlink (if created only for this) and
any `/etc/fuse.conf` changes (if no other service uses them). The
remotes in `rclone config` are independent and only need removing if
you're abandoning rclone altogether.

## 10. Troubleshooting

| Symptom | Likely cause / action |
|---|---|
| "Unknown protocol: rclonemount" | Run `kbuildsycoca6 --noincremental` and reopen Dolphin; confirm the `.so` is in the plugin directory (`find /usr -name rclonemount.so`) |
| Opening Network mounts every remote | Most likely cause: a leftover old shortcut — `grep -Rni '^URL=file:///mnt/cloud' ~/.local/share/remoteview` |
| Remote opens empty with `MODO-DIAGNOSTICO.txt` | `DiagnosticMode` is still `true` — step 6 |
| Remote missing from Network | Name missing/wrong in `Remotes=`; if `Remotes=` is **empty**, the directory must exist under `MountRoot` (auto-discovery mode) |
| Idle mount not releasing after ~15 min | Find out what touches the path (log to a file — printing to a terminal can generate extra accesses, and events without a resolved path would slip past a live grep): |

```sh
sudo fatrace -t -o /tmp/fatrace-cloud.log
# reproduce the scenario for 10–15 minutes, then Ctrl+C and:
grep -F '/mnt/cloud' /tmp/fatrace-cloud.log

# held references (fd, cwd, mmap) while mounted:
sudo fuser -vm /mnt/cloud/MyDrive
```

On Btrfs systems (Fedora), `fatrace` may print
`Failed to add watch for /` and `/home` ("Invalid cross-device link") —
these are subvolume-related warnings and harmless: every other
filesystem, including the FUSE mount, is still monitored.

## Project layout

```text
.
├── CMakeLists.txt
├── rclonemount.json          # protocol registration (embedded in the plugin)
├── examples/                 # sample config and .desktop shortcuts
└── src/
    ├── CMakeLists.txt
    ├── main.cpp              # kdemain + plugin metadata
    ├── rclonemountworker.h
    └── rclonemountworker.cpp # synthetic stat/listDir + ForwardingWorkerBase
```

License: GPL-2.0-or-later.
