#!/bin/bash
# Reads all tuning files with this library and with libwebp, one at a time.
K=~/.cache/webp-trial/tune
./time_read ${1:-9} $K/*.webp > /tmp/r1.$$; [ -f $K/lib.txt ] || LIBWEBP=1 ./time_read 9 $K/*.webp > $K/lib.txt
paste /tmp/r1.$$ $K/lib.txt | awk '{n=split($1,p,"/"); a+=log($2); b+=log($4); c++; if (v) printf "%-32s %6.2f %6.2f  %.2fx\n",p[n],$2,$4,$4/$2} END {printf "mean %.2f ms, libwebp %.2f, %.2fx\n",exp(a/c),exp(b/c),exp((b-a)/c)}' v=${2:-1}
