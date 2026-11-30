# NeurOS-Core-Utils

unix utils but I do it and they're shittier

> A few of 'em are already here rest being implemented rn
>
> Update: okay it's more than a few now...but there's still plenty of shit to improve.

---

## What the fuck is this?

A bunch of small C99 utilities for files, streams and system inspection on a
modern Linux desktop. They got the NeurOS netrunner workstation vibe: purple,
blue and mint in the terminal, without making the actual output unreadable.

These are companions to the usual Unix tools, not replacements(tho I start feeling like unix-god ngl) They don't promise GNU compatibility (we're here to
build useful shit, not pretend every flag ever made exists).

---

## The CLI Thingies

> The gang so far (all of 'em have a man page in [`man/man1`](man/man1/)):

- [**scan**](src/scan/scan.c) — Look at files and directories. Long listings, trees, disk usage, human-readable sizes and sorting by name, size or time.

- [**trace**](src/trace/trace.c) — Find files by name, type, size, age and depth. Can follow symlinks, 
and `-0` makes pipelines less cursed when filenames get weird.

- [**signal**](src/signal/signal.c) — Search text with regex or literal strings, show context and follow a growing file. `--help` is help here; `-h` hides filenames.

- [**pulse**](src/pulse/pulse.c) — System monitor with CPU and memory graphs, pressure info and processes. Runs as a live terminal dashboard or gives a snapshot when redirected. (Graphs and shit...in C. Obviously.)

- [**relic**](src/relic/relic.c) — Find and read man pages. Uses `groff` to format them and sends terminal output to shade by default.

- [**shade**](src/shade/shade.c) — Pager for relic or your own text. Purple headings, blue text, scrolling and search. `q` quits, `/` searches, and `j`/`k` or arrows move around.

- [**delta**](src/delta/delta.c) — Copy files and directory trees or move an entry. Dry runs, copy verification, progress and an opt-in merge mode. Existing files don't get overwritten.

- [**vault**](src/vault/vault.c) — Create, list, verify and extract uncompressed tar archives with SHA-256 manifests. Handles directory trees and symlinks, and verifies the archive before extraction.

- [**diffuse**](src/diffuse/diffuse.c) — Compare files or directory trees. Reports differences for text and binary files; it doesn't show a line-by-line diff yet.

- [**beacon**](src/beacon/beacon.c) — See mounted filesystems and free space, with a low-space indicator. It doesn't list unmounted devices yet.

- [**probe**](src/probe/probe.c) — A compact system report without hostnames, interface names or network addresses. Still check the report before sharing it; kernel and hardware details can tell people things too.

- [**chronicle**](src/chronicle/chronicle.c) — A timeline of current file modification times. Handy for poking around a project; not a magic history of every change ever made.

- [**splice**](src/splice/splice.c) — Pick and rearrange fields from delimited text, by number, range or header name. Plain delimited text, not a CSV parser with quote handling.

- [**seal**](src/seal/seal.c) — Generate and check SHA-256 manifests. The manifest is NUL-delimited so filenames with newlines don't get to ruin the party.

---

## Dependencies, Compile and Run

> The part where we feed the compiler before it starts screaming.

You'll need a C99 compiler, `make`, Linux system headers, OpenSSL's libcrypto
and libarchive development files. On Arch, those libraries come from the
`openssl` and `libarchive` packages. `relic` also needs `groff` and, for
redirected output, `col` (from `util-linux`). Reading compressed man pages
needs the matching decompressor (`gzip`, `xz`, `bzip2` or `zstd`).

```bash
make                 # build everything into build/
make check           # run the regression tests too
./build/scan --help
./build/pulse        # live dashboard when run in a terminal; q to quit
```

No need to install anything just to try it. If you *do* want a system-wide
install, there's a script for that now:

```bash
./install.sh              # /usr/local/bin and /usr/local/share/man/man1
./install.sh --force      # replace existing files at those install paths
```

It builds first and uses `sudo` for installation if the destination needs it.
It won't replace an existing binary or man page unless you give it `--force`.
The script prints PATH and MANPATH hints when you're done; it doesn't edit your
shell config. If installation fails halfway through, some files may already be
installed.

For a user-local install or a staged package tree:

```bash
./install.sh --prefix "$HOME/.local"
./install.sh --prefix /usr --destdir /tmp/neuros-stage
```

The user-local install puts the binaries under `~/.local/bin` and the man pages
under `~/.local/share/man/man1`. Add the binary directory to `PATH` if needed.
The Makefile's `make install PREFIX=...` still works too, but it replaces files
with matching names without the script's conflict check.

---

## Show Me The Shit Working

```bash
# Biggest entries first, in human-readable sizes
./build/scan -lH --sort=size src

# Find C files, then search some text
./build/trace -t f -n '*.c' src
./build/signal -in -C 1 'error|failed' src/delta/delta.c

# Read a man page from this repo without installing it
PATH="$PWD/build:$PATH" ./build/relic -M "$PWD/man" 1 scan

# Pick the second and first fields (yeah the order matters)
printf 'name,age\nNeuro,42\n' | ./build/splice -d , -f 2,1
```

A little backup-ish action:

```bash
./build/delta -rn copy project project-copy
./build/delta -rv copy project project-copy

./build/delta -rv --merge --skip-existing copy project project-copy

# Archive a relative path, inspect it, and extract to a new directory
./build/vault create backup.tar project
./build/vault list backup.tar
./build/vault verify backup.tar
./build/vault extract backup.tar restored
```

`delta` can leave a partial copy if something fails; it doesn't promise a
rollback. It also doesn't preserve everything (like ownership, ACLs or
extended attributes), and `delta move` doesn't cross filesystems.

`vault` verifies a temporary snapshot before extraction and won't overwrite an
existing destination. Symlinks are restored as links, including links that point
outside the destination, so check `vault list` before following them. The
embedded hashes catch corruption; they don't prove who made the archive.
Extraction needs temporary space roughly the size of the archive and can leave
a partial destination if writing fails.

---

## Man Pages and Shit

Every utility has a section 1 page(I mean duh...)

```bash
man 1 scan
man 1 delta
```

If `man` doesn't find the pages after a user-local install, point it at them:

```bash
MANPATH="$HOME/.local/share/man:${MANPATH:-}" man 1 scan
```

Without installing them, `relic -M` can read the pages from this repo as shown
above. Use `--help` on a command for the quick version (or `vault --help` for
its commands). Set `NO_COLOR` to disable automatic colors. Redirected output is
plain where the tool is meant for pipelines; use `-0` with `scan` or `trace`
when filenames might contain newlines.

There's still work to do: recursive search and log rotation in `signal`, more
navigation and streaming in `shade`, and more testing across the whole gang.
They're usable, not finished forever. (What even is finished anyway?)

---

## Legal Shit

MIT License. The actual legal words are in [LICENSE](LICENSE), 'cuz apparently
I gotta put those somewhere.
