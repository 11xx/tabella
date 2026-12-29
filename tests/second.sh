#!/bin/bash
# second.sh folder: decodes each file with FFmpeg's own decoder and compares the pixels with those kept beside it.
one() { f=$1; b=${f%.webp}; for x in rgba rgb24; do [ -f "$b.$x" ] && { ffmpeg -v error -nostdin -i "$f" -f rawvideo -pix_fmt $x - 2>&1 | cmp -s - "$b.$x" && echo same || echo "differs $f"; }; done; }
export -f one
ls "$1"/*.webp | xargs -P 8 -I{} bash -c 'one {}' | sort | uniq -c | sort -rn | head
