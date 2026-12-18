#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-3-Clause
# mrv2
# Copyright Contributors to the mrv2 Project. All rights reserved.



#
#
# Wrap up script to compile FLTK, tlRender and mrv2
#
#

set +e

BUILD_ROOT=WASM-amd64

. etc/build_dir.sh

dir=$BUILD_DIR/deps/FLTK/src/FLTK-build/
if [[ ! -d $dir ]]; then
    echo "FLTK directory:"
    echo $dir
    echo "does not exist. Please run:"
    echo " $ wasm.sh [sameflags]"
    exit 1
fi

cd $dir

#
#  Rebuild FLTK
#
cmake --build . $FLAGS --config $CMAKE_BUILD_TYPE -t install
if [[ $? != 0 ]]; then
    echo "COMPILATON of FLTK failed"
    cd -
    exit 1
fi
cd -


dir=$BUILD_DIR/deps/tlRender/src/tlRender-build/
if [[ ! -d $dir ]]; then
    echo "tlRender directory:"
    echo $dir
    echo "does not exist. Please run:"
    echo " $ wasm.sh [sameflags]"
    exit 1
fi

cd $dir

#
#  Rebuild tlRender
#
cmake --build . $FLAGS --config $CMAKE_BUILD_TYPE -t install
if [[ $? != 0 ]]; then
    echo "COMPILATON of tlRender failed"
    cd -
    exit 1
fi
cd -

dir=$BUILD_DIR/mrv2/src/mrv2-build

#rm -rf $dir/wmrv2/*

if [[ "$CMAKE_TARGET" == "" ]]; then
    CMAKE_TARGET=install
fi

run_cmd ./runmeq.sh $CMAKE_BUILD_TYPE -t $CMAKE_TARGET
if [[ $? != 0 ]]; then
    echo "COMPILATON of mrv2 failed"
    exit 1
fi

