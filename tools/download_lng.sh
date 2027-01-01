#!/bin/bash

## Download languages
REPO_URL="https://github.com/ps2homebrew/Open-PS2-Loader-lang"
REPO_FOLDER="lng_src"
COMMIT="b23b743d9f8c65e7a305db945f442e5755019221"
if test ! -d "$REPO_FOLDER"; then
  git clone --depth 1 --no-checkout $REPO_URL "$REPO_FOLDER" || exit 1
fi
(cd "$REPO_FOLDER" && git fetch --depth 1 origin "$COMMIT" && git reset --hard FETCH_HEAD) || exit 1
