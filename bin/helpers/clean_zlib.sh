#!/usr/bin/env bash

. etc/build_dir.sh

echo "This script will clear ZLIB and PNG at $BUILD_DIR"
ask_to_continue

export INSTALL=$BUILD_DIR/install

echo "Cleaning lib/*libz*"
rm -rf $INSTALL/lib/*libz.*
rm -rf $INSTALL/bin/*zlib*

echo "Cleaning tlRender deps OpenSSL"
rm -rf $BUILD_DIR/deps/ZLIB

echo "Cleaning tlRender deps libdatachannel"
rm -rf $BUILD_DIR/deps/PNG
