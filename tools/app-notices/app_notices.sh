#!/usr/bin/env bash
# Write an app's third-party notices, with the license texts in full, to one Markdown file that
# goes with each release of the app.
#   app_notices.sh <app repository> <output file> [app name]
# Joins, in order:
#   1. the app's own LICENSING.md, NOTICE / NOTICE.md and THIRD-PARTY-NOTICES.md (those present),
#   2. the LICENSE / LICENCE / COPYING / NOTICE files at the top of each git submodule of the app
#      (sentinel-components and esp-idf excepted, which part 3 covers),
#   3. sentinel-components' THIRD-PARTY-NOTICES.md and licenses/ (ESP-IDF, its bundled libraries,
#      the registry components the apps use and the third-party code in sentinel-components).
# sentinel-components is the checkout this script is in (as the GitHub action runs it), or
# $SENTINEL_COMPONENTS when set.
set -euo pipefail
app=$(cd "${1:?usage: app_notices.sh <app repository> <output file> [app name]}" && pwd)
out=${2:?usage: app_notices.sh <app repository> <output file> [app name]}
name=${3:-$(basename "$app")}
comp=${SENTINEL_COMPONENTS:-$(cd "$(dirname "$0")/../.." && pwd)}

for f in "$comp/THIRD-PARTY-NOTICES.md" "$comp/licenses/COPYING.NEWLIB" "$comp/licenses/COPYING.picolibc"; do
    [ -f "$f" ] || { echo "app_notices.sh: missing $f" >&2; exit 1; }
done

section() { # title, file
    printf '\n\n## %s\n\n```text\n' "$1"
    cat "$2"
    printf '\n```\n'
}

tmp=$(mktemp)
trap 'rm -f "$tmp"' EXIT
{
    printf '# Third-party notices: %s\n\n' "$name"
    printf 'This file goes with each release of %s. It reproduces the notices and license texts that\n' "$name"
    printf 'the licenses of the third-party software in the app image ask to go with copies in binary\n'
    printf 'form. Part 1 is what only this app carries; part 2 is what Sentinel apps share. An image\n'
    printf 'holds only the parts it links, so part 2 may name software this image does not contain.\n'

    printf '\n\n# Part 1: %s\n' "$name"
    own=0
    for f in LICENSING.md NOTICE NOTICE.md NOTICE.txt THIRD-PARTY-NOTICES.md; do
        [ -f "$app/$f" ] || continue
        section "$name: $f" "$app/$f"
        own=1
    done
    if [ -f "$app/.gitmodules" ]; then
        while read -r _ sub; do
            case "$(basename "$sub")" in sentinel-components|esp-idf) continue ;; esac
            if [ ! -d "$app/$sub" ] || [ -z "$(ls -A "$app/$sub" 2>/dev/null)" ]; then
                echo "app_notices.sh: submodule $sub is not checked out; its license is not included" >&2
                continue
            fi
            for f in "$app/$sub"/LICENSE* "$app/$sub"/LICENCE* "$app/$sub"/COPYING* "$app/$sub"/NOTICE*; do
                [ -f "$f" ] || continue
                section "$sub: $(basename "$f")" "$f"
                own=1
            done
        done < <(git config -f "$app/.gitmodules" --get-regexp '^submodule\..*\.path$' || true)
    fi
    [ "$own" = 1 ] || printf '\nNo third-party code beyond part 2.\n'

    printf '\n\n# Part 2: ESP-IDF, registry components and sentinel-components\n\n'
    sed 's/^#/##/' "$comp/THIRD-PARTY-NOTICES.md"
    section "Newlib: COPYING.NEWLIB" "$comp/licenses/COPYING.NEWLIB"
    section "Picolibc: COPYING.picolibc" "$comp/licenses/COPYING.picolibc"
} > "$tmp"
mkdir -p "$(dirname "$out")"
mv "$tmp" "$out"
trap - EXIT
echo "app_notices.sh: wrote $out ($(wc -l < "$out") lines)"
