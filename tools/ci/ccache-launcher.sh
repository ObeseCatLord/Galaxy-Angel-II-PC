#!/bin/sh
# Compiler launcher of the release builds: ccache, except where precompiled headers could go stale.
# ccache can match a compile by its preprocessed text alone, and a header edit that only changes macros leaves that
# text as it was: a precompiled header is therefore always built (it takes seconds), and a file that uses one also
# has the .pch's contents in its cache key.
previous=
for argument in "$@"; do
    [ "$argument" = -emit-pch ] && exec "$@"
    case "$previous:$argument" in
        -include-pch:-Xclang) continue ;;
        -include-pch:*) export CCACHE_EXTRAFILES="$argument" ;;
    esac
    previous="$argument"
done
exec ccache "$@"
