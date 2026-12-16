#!/usr/bin/env bash
set -euo pipefail

repo=ps2max32/neutrino
tmp_json=$(mktemp)
trap 'rm -f "$tmp_json"' EXIT

fetch_releases() {
  local attempt delay
  for attempt in 1 2 3; do
    if gh api --paginate "repos/$repo/releases?per_page=100" >"$tmp_json"; then
      return 0
    fi
    if (( attempt == 3 )); then
      return 1
    fi
    delay=$((attempt * 10))
    echo "gh api releases query failed (attempt $attempt/3); retrying in ${delay}s" >&2
    sleep "$delay"
  done
}

download_release() {
  local dir=$1 tag=$2 asset=$3
  local attempt delay
  for attempt in 1 2 3; do
    if gh release download "$tag" --repo "$repo" --dir "$dir" --pattern "$asset" --clobber >&2; then
      return 0
    fi
    if (( attempt == 3 )); then
      return 1
    fi
    delay=$((attempt * 10))
    echo "gh release download failed (attempt $attempt/3); retrying in ${delay}s" >&2
    sleep "$delay"
  done
}

# The development build uses a moving `latest` tag. Tagged betas and stable releases can be published
# independently, and moving tags can replace their asset in place. tools/neutrino_archive.py holds the
# naming rules; it exits 3 when no archive is usable, and, with NEUTRINO_STRICT=1 (Neutrino Watch), also
# when a newer release has files it does not recognise.
fetch_releases
strict=()
[[ "${NEUTRINO_STRICT:-}" == 1 ]] && strict=(--strict)
here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
release=$(python3 "$here/../../tools/neutrino_archive.py" select "$tmp_json" "${strict[@]}")
IFS=$'\t' read -r tag asset digest <<< "$release"

if [[ $# == 0 ]]; then
  printf '%s\t%s\t%s\n' "$tag" "$asset" "$digest"
else
  mkdir -p "$1"
  download_release "$1" "$tag" "$asset"
  printf '%s  %s\n' "$digest" "$1/$asset" | sha256sum --check >&2
  printf '%s\n' "$1/$asset"
fi
