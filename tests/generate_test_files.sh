#!/bin/sh
# POSIX tools only; repeatable byte fixtures, no Python required.
set -eu
cd "$(dirname "$0")/.."
for user in Ken Barbie Alice Bob David Carol; do
    mkdir -p "client_files/$user"
    printf 'Operating Systems HW2: %s\n' "$user" > "client_files/$user/note.txt"
    : > "client_files/$user/empty.bin"
    dd if=/dev/zero of="client_files/$user/data.bin" bs=1048576 count=10 2>/dev/null
    printf '%s\n' "Generated note.txt, empty.bin, data.bin (10 MiB) for $user"
done
