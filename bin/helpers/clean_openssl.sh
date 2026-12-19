#!/usr/bin/env bash

. etc/build_dir.sh

echo "This script will clear OpenSSL and libdatachannel at $BUILD_DIR"
ask_to_continue

export INSTALL=$BUILD_DIR/install

echo "Cleaning lib/*ssl*"
rm -rf $INSTALL/lib/*ssl*
rm -rf $INSTALL/bin/*ssl*

echo "Cleaning lib/*crypto*"
rm -rf $INSTALL/lib/*crypto*
rm -rf $INSTALL/bin/*crypto*

echo "Cleaning tlRender deps OpenSSL"
rm -rf $BUILD_DIR/deps/OpenSSL

echo "Cleaning tlRender deps libdatachannel"
rm -rf $BUILD_DIR/deps/libdatachannel
