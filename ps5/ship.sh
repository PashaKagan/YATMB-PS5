#!/bin/sh
# split the gzipped eboot into <=24 MB parts for the Loki bridge
set -e
eval "$(python3 "$(dirname "$0")/paths.py" --sh)"
rm -f /mnt/user-data/outputs/eb_*
gzip -6 -c $PS5_WORK/PPSA99260/eboot.bin | split -b 24000000 -d - /mnt/user-data/outputs/eb_
ls /mnt/user-data/outputs/eb_*; cat /mnt/user-data/outputs/eb_* | md5sum
