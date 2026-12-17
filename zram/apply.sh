#!/bin/sh
# Apply the XENO backend to a zram source tree (kernel 6.11+ layout).
#   ./apply.sh /path/to/linux-source
# Idempotent: running it twice does not duplicate the hooks.
set -eu

KDIR=${1:?usage: apply.sh /path/to/linux-source}
HERE=$(cd "$(dirname "$0")" && pwd)
Z="$KDIR/drivers/block/zram"

[ -d "$Z" ] || { echo "not a kernel tree: $KDIR" >&2; exit 1; }

cp "$HERE/backend_xeno.c" "$HERE/backend_xeno.h" "$HERE/../xt_tans.h" "$Z/"

grep -q 'backend_xeno.h' "$Z/zcomp.c" || \
    sed -i 's|#include "backend_842.h"|#include "backend_842.h"\n#include "backend_xeno.h"|' "$Z/zcomp.c"

grep -q '&backend_xeno' "$Z/zcomp.c" || \
    sed -i 's|^\(\t\)NULL$|\1\&backend_xeno,\n\1NULL|' "$Z/zcomp.c"

grep -q 'backend_xeno.o' "$Z/Makefile" || \
    printf 'zram-y\t\t\t\t+= backend_xeno.o\n' >> "$Z/Makefile"

echo "XENO backend applied to $Z"
