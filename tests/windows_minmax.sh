#!/bin/sh
# Check added lines against HEAD (or a supplied base), including staged files.
# Existing uses in unrelated translation units do not block a change.
set -eu
cd "$(dirname "$0")/.."
changes=$(git diff --no-ext-diff --no-color -U0 "${1:-HEAD}" -- \
    '*.cpp' '*.cc' '*.cxx' '*.h' '*.hpp' '*.hh' '*.inl' ':!include/**')
printf '%s\n' "$changes" | LC_ALL=C awk '
    /^\+\+\+ / { file = substr($0, 5); sub(/^b\//, "", file); next }
    /^@@ / { line = substr($3, 2) + 0; next }
    /^\+/ {
        if ($0 ~ /::[[:space:]]*(min|max)[[:space:]]*\(/) {
            printf "%s:%d: possible Windows min/max macro expansion: %s\n", file, line, substr($0, 2)
            failed = 1
        }
        line++
    }
    END { if (failed) exit 1 }
'
