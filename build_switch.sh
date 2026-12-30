#!/bin/bash
# Builds foyerlight.nro with the devkitPro Docker image.
cd "$(dirname "$0")" && exec docker run --rm -u "$(id -u):$(id -g)" -v "$PWD":/w -w /w devkitpro/devkita64:latest bash -lc 'export PATH=$DEVKITPRO/devkitA64/bin:$DEVKITPRO/tools/bin:$PATH; make -j8 "$@"' make "$@"
