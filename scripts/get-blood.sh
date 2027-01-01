#!/bin/sh
# Download the Blood release that Bloodcast is built with into the folder $1, and check it against the
# checksum below. Prints the folder to put on PATH.
set -eu
VERSION=0.0.30
DIR=${1:?usage: get-blood.sh FOLDER}
HOST=$(uname -sm)
case "$HOST" in
    "Darwin arm64")
        PLATFORM=macos-arm64
        SHA256=302e8fa1c7cdf15822870f8c4577eb7fd1f4796f06beedba6f545f2ac55007ed
        ;;
    "Linux aarch64")
        PLATFORM=linux-arm64
        SHA256=db755c912a1de54152ba1cb7bebcc0cf7266356416df4f29e650df3bae96a387
        ;;
    "Linux x86_64")
        PLATFORM=linux-x86_64
        SHA256=634709a5df3dcea0b6922ad6d48c426cfe92987f1457c4a13e678ab4915cf1ab
        ;;
    *)
        echo "get-blood.sh: unsupported platform: $HOST" >&2
        exit 1
        ;;
esac
mkdir -p "$DIR"
ARCHIVE="$DIR/blood.tar.gz"
curl --fail --silent --show-error --location --proto '=https' --retry 3 --output "$ARCHIVE" \
    "https://github.com/anomalyco/blood/releases/download/v$VERSION/blood-$VERSION-$PLATFORM.tar.gz"
echo "$SHA256  $ARCHIVE" | shasum -a 256 --check --status || { echo "get-blood.sh: wrong checksum" >&2; exit 1; }
tar -xzf "$ARCHIVE" -C "$DIR"
rm "$ARCHIVE"
BLOOD=$(find "$DIR" -maxdepth 3 -type f -name blood -perm -u+x | head -1)
[ -n "$BLOOD" ] || { echo "get-blood.sh: no blood in the archive" >&2; exit 1; }
dirname "$BLOOD"
