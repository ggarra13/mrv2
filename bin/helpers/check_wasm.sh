#/usr/bin/env bash

if [[ "$1" == "" ]]; then
    echo "$0 <fullpath_to_lib.a>"
    exit 1
fi

mkdir -p /tmp/check
cd /tmp/check
emar x $1
file *.o
rm -rf /tmp/check
