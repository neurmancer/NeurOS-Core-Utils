#!/usr/bin/env bash

set -euo pipefail

usage()
{
    cat <<'USAGE'
Usage: ./install.sh [--prefix PATH] [--destdir PATH] [--force]

Build and install the utilities and their section 1 man pages.

  --prefix PATH   installation prefix (default: /usr/local)
  --destdir PATH  stage the installation under an absolute directory
  --force         replace existing files at the installation paths
  -h, --help      show this help

Binaries go to PREFIX/bin and man pages to PREFIX/share/man/man1.
The script uses sudo for installation if the destination is not writable.
USAGE
}

writable_destination()
{
    local current=$1

    while [[ ! -e "$current" && ! -L "$current" ]]; do
        current=${current%/*}
        [[ -n "$current" ]] || current=/
    done
    if [[ ! -d "$current" ]]; then
        printf 'install: not a directory: %s\n' "$current" >&2
        return 2
    fi
    [[ -w "$current" && -x "$current" ]]
}

ensure_directory()
{
    local current=$1 index
    local -a missing=()

    while [[ ! -e "$current" && ! -L "$current" ]]; do
        missing+=("$current")
        current=${current%/*}
        [[ -n "$current" ]] || current=/
    done
    if [[ ! -d "$current" ]]; then printf 'install: not a directory: %s\n' "$current" >&2; return 1; fi
    for ((index=${#missing[@]} - 1; index >= 0; index--)); do
        if ! "${privilege[@]}" mkdir -m 755 -- "${missing[index]}" && [[ ! -d "${missing[index]}" ]]; then
            printf 'install: cannot create directory: %s\n' "${missing[index]}" >&2
            return 1
        fi
    done
}

install_one()
{
    local source=$1 destination=$2 mode=$3 directory temporary

    directory=${destination%/*}
    if ! temporary=$("${privilege[@]}" mktemp -- "$directory/.neuros-install.XXXXXXXX"); then
        printf 'install: cannot create temporary file in %s\n' "$directory" >&2
        return 1
    fi
    if ! "${privilege[@]}" install -m "$mode" -- "$source" "$temporary"; then
        "${privilege[@]}" rm -f -- "$temporary"
        return 1
    fi
    if ((force)); then
        if ! "${privilege[@]}" mv -fT -- "$temporary" "$destination"; then
            "${privilege[@]}" rm -f -- "$temporary"
            return 1
        fi
    else
        if ! "${privilege[@]}" ln -T -- "$temporary" "$destination"; then
            "${privilege[@]}" rm -f -- "$temporary"
            printf 'install: destination could not be created: %s\n' "$destination" >&2
            return 1
        fi
        "${privilege[@]}" rm -f -- "$temporary"
    fi
}

main()
{
    local project_dir prefix=/usr/local destdir= option program target
    local programs_text bin_dir man_dir prefix_base conflict=0 needs_sudo=0 status
    local -a programs=() binaries=() privilege=()
    local force=0

    while (($#)); do
        option=$1
        case "$option" in
            --prefix|--destdir)
                if (($# < 2)) || [[ -z "$2" || "$2" == --* ]]; then
                    printf 'install: %s requires a path\n' "$option" >&2
                    return 2
                fi
                if [[ "$option" == --prefix ]]; then prefix=$2; else destdir=$2; fi
                shift 2
                ;;
            --prefix=*) prefix=${option#*=}; shift ;;
            --destdir=*)
                destdir=${option#*=}
                if [[ -z "$destdir" ]]; then printf 'install: --destdir requires a path\n' >&2; return 2; fi
                shift
                ;;
            --force) force=1; shift ;;
            -h|--help) usage; return 0 ;;
            *) printf 'install: unknown option: %s\n' "$option" >&2; usage >&2; return 2 ;;
        esac
    done
    if [[ "$prefix" != /* || "$prefix" == *:* || "/${prefix#/}/" == *'/../'* || "/${prefix#/}/" == *'/./'* ]]; then
        printf 'install: prefix must be an absolute path without colon, . or .. components\n' >&2
        return 2
    fi
    if [[ -n "$destdir" && "$destdir" != /* ]]; then
        printf 'install: staging directory must be an absolute path\n' >&2
        return 2
    fi
    while [[ "$prefix" != / && "$prefix" == */ ]]; do prefix=${prefix%/}; done
    while [[ -n "$destdir" && "$destdir" != / && "$destdir" == */ ]]; do destdir=${destdir%/}; done
    project_dir=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd -P)
    prefix_base=$prefix
    if [[ "$prefix_base" == / ]]; then prefix_base=; fi
    bin_dir="${destdir}${prefix_base}/bin"
    man_dir="${destdir}${prefix_base}/share/man/man1"

    programs_text=$(make --no-print-directory -s -C "$project_dir" list-programs)
    if [[ -z "$programs_text" ]]; then printf 'install: no programs found in Makefile\n' >&2; return 1; fi
    mapfile -t programs <<< "$programs_text"
    for program in "${programs[@]}"; do
        if [[ ! "$program" =~ ^[a-zA-Z0-9][a-zA-Z0-9_-]*$ || ! -f "$project_dir/src/$program/$program.c" || ! -f "$project_dir/man/man1/$program.1" ]]; then
            printf 'install: invalid program or missing source/man page: %s\n' "$program" >&2
            return 1
        fi
        for target in "$bin_dir/$program" "$man_dir/$program.1"; do
            if [[ -d "$target" && ! -L "$target" ]]; then
                printf 'install: destination is a directory: %s\n' "$target" >&2
                return 1
            fi
            if [[ -e "$target" || -L "$target" ]]; then
                printf 'install: existing destination: %s\n' "$target" >&2
                conflict=1
            fi
        done
        binaries+=("$project_dir/build/$program")
    done
    if ((conflict && !force)); then
        printf 'install: nothing installed; use --force to replace these destinations\n' >&2
        return 1
    fi
    printf 'Building NeurOS Core Utils...\n'
    make --no-print-directory -C "$project_dir" all
    for target in "${binaries[@]}"; do
        if [[ ! -f "$target" || ! -x "$target" ]]; then printf 'install: missing executable: %s\n' "$target" >&2; return 1; fi
    done
    for target in "$bin_dir" "$man_dir"; do
        if writable_destination "$target"; then continue; else status=$?; fi
        if ((status == 2)); then return 1; fi
        needs_sudo=1
    done
    if ((needs_sudo)); then
        if ! command -v sudo >/dev/null 2>&1; then printf 'install: destination is not writable and sudo is unavailable\n' >&2; return 1; fi
        privilege=(sudo --)
        printf 'Installation needs elevated permissions.\n'
        sudo -v
    fi
    printf 'Installing binaries to %s\n' "$bin_dir"
    printf 'Installing man pages to %s\n' "$man_dir"
    if ! ensure_directory "$bin_dir" || ! ensure_directory "$man_dir"; then
        printf 'install: failed to create destination directories\n' >&2
        return 1
    fi
    for program in "${programs[@]}"; do
        if ! install_one "$project_dir/build/$program" "$bin_dir/$program" 755 ||
           ! install_one "$project_dir/man/man1/$program.1" "$man_dir/$program.1" 644; then
            printf 'install: installation failed; some files may have been installed\n' >&2
            return 1
        fi
    done
    if [[ -n "$destdir" ]]; then
        printf 'Staged installation complete under %s.\n' "$destdir"
    else
        printf 'Installation complete.\n'
        case ":${PATH:-}:" in
            *":${prefix_base}/bin:"*) ;;
            *) printf 'Add the binary directory to PATH if needed:\n  export PATH=%q:"$PATH"\n' "${prefix_base}/bin" ;;
        esac
        printf 'If man cannot find the pages, add the man directory:\n  export MANPATH=%q:"${MANPATH:-}"\n' "${prefix_base}/share/man"
    fi
}

main "$@"
