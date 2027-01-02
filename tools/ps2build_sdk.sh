#!/bin/sh
# Install the ps2build SDK listed in .github/ps2build-sdk.txt into DEST, a new folder (Linux, x86-64).
# Usage: tools/ps2build_sdk.sh [--llvm] DEST    (--llvm adds the LLVM compiler)
#
# With PS2BUILD_SDK_TOKEN the packages come from NathanNeurotic/old-ps2build-mirror, a private copy of the
# ps2build releases, otherwise (or when that copy fails) from those releases. A file without its listed SHA-256
# is refused. "fixes", our corrected drivers, goes over the other packages. It is only in the private copy, so
# without the token it is left out.
set -eu

llvm=0
if [ "${1:-}" = --llvm ]; then
    llvm=1
    shift
fi
if [ $# -ne 1 ] || [ -e "$1" ]; then
    echo "usage: $0 [--llvm] DEST (a folder that does not exist yet)" >&2
    exit 2
fi
list=$(dirname "$0")/../.github/ps2build-sdk.txt
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT

check() {
    echo "$sum  $work/$file" | sha256sum -c -
}

while read -r sum component version file; do
    [ "$sum" != '#' ] || continue
    [ "$component" != llvm-toolchain ] || [ "$llvm" = 1 ] || continue
    [ "$component" != fixes ] || [ -n "${PS2BUILD_SDK_TOKEN:-}" ] || continue
    if [ -z "${PS2BUILD_SDK_TOKEN:-}" ] || ! GH_TOKEN=$PS2BUILD_SDK_TOKEN gh release download \
        "rel-ps2build-$component-$version" -R NathanNeurotic/old-ps2build-mirror -p "$file" -O "$work/$file" || ! check; then
        curl -sSfL --retry 5 --retry-delay 5 --retry-all-errors --connect-timeout 20 --speed-limit 1024 --speed-time 60 \
            -o "$work/$file" "https://github.com/ps2build/$component/releases/download/$version/$file"
        check
    fi
    case $file in
        *.zip) unzip -qo "$work/$file" -d "$work/sdk" ;;
        *) install -D -m 755 "$work/$file" "$work/sdk/ps2build" ;;
    esac
    rm "$work/$file"
    echo "    $component: $version" >> "$work/versions"
done < "$list"
{
    echo components:
    sort -u "$work/versions"
} > "$work/sdk/versions.yaml"
mkdir -p "$(dirname "$1")"
mv -T "$work/sdk" "$1"
