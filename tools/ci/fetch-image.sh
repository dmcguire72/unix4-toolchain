#!/bin/sh
set -eu

dest=${1:?usage: fetch-image.sh <dest-dir>}

SHA256=caf8f7c51f3ee4cc2f99d7ff896a371adb1a6ecf48ff8a3501284d88889368b3
MIRRORS="
https://danielm.pages.dev/useful/unix_v4.tar.xz
https://dmcguire.pages.dev/useful/unix_v4.tar.xz
"

tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
archive=$tmp/unix_v4.tar.xz

ok=
for url in $MIRRORS; do
    echo "fetching $url"
    if ! curl -fsSL --retry 3 --connect-timeout 20 -o "$archive" "$url"; then
        echo "  download failed, trying next mirror" >&2
        continue
    fi
    got=$(sha256sum "$archive" | cut -d' ' -f1)
    if [ "$got" = "$SHA256" ]; then
        ok=1
        break
    fi
    echo "  sha256 mismatch (got $got), trying next mirror" >&2
done

if [ -z "$ok" ]; then
    echo "error: no mirror served an image with sha256 $SHA256" >&2
    exit 1
fi

native=$(cygpath -m "$archive" 2>/dev/null || echo "$archive")

rm -rf "$dest"
mkdir -p "$dest"
${TAR:-tar} -xf "$native" -C "$dest"
echo "image extracted to $dest"