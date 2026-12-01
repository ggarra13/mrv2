#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-3-Clause
# mrv2
# Copyright Contributors to the mrv2 Project. All rights reserved.


if [[ "$CMAKE_TARGET" == "package" ]]; then

    echo "Target is package build.  Will copy packages..."

    #
    # Here we move the installers to the packages location.
    #
    mrv2_NAME=mrv2
    mrv2_ARG=""
    if [[ $MRV2_BACKEND == "VK" ]]; then
	mrv2_NAME=vmrv2
	mrv2_ARG='-vk'
    fi
    
    if [[ $KERNEL == *Windows* ]]; then
	send_to_packages "${mrv2_NAME}-v${mrv2_VERSION}-Windows-${ARCH}.exe"
	send_to_packages "${mrv2_NAME}-v${mrv2_VERSION}-Windows-${ARCH}.zip"
	. etc/windows/signing_installer.sh
    elif [[ $KERNEL == *Darwin* ]]; then
	send_to_packages "${mrv2_NAME}-v${mrv2_VERSION}-Darwin-${ARCH}.dmg"
	# Use the same flag that named the DMG above (mrv2_ARG, derived from
	# MRV2_BACKEND) so codesign_notarize.sh looks in the matching build
	# tree for the matching app/DMG names.
	etc/macos/codesign_notarize.sh sign-dmg ${mrv2_ARG}
	etc/macos/codesign_notarize.sh notarize ${mrv2_ARG}
	etc/macos/codesign_notarize.sh staple ${mrv2_ARG}
    elif [[ $KERNEL == *Linux* ]]; then
	send_to_packages "${mrv2_NAME}-v${mrv2_VERSION}-Linux-${ARCH}.deb"
	send_to_packages "${mrv2_NAME}-v${mrv2_VERSION}-Linux-${ARCH}.rpm"
	send_to_packages "${mrv2_NAME}-v${mrv2_VERSION}-Linux-${ARCH}.tar.gz"
    else
	echo "Kernel not recognized.  Will not move the files to packages/ directory."
    fi
fi

#
# Create symbolic links to start-up shell scripts
#
if [[ $KERNEL != *Windows* ]]; then
    if [[ -e $PWD/$BUILD_DIR/install/bin/mrv2.sh ]]; then
	chmod a+x $PWD/$BUILD_DIR/install/bin/mrv2.sh
	has_hdr=0
	if [[ -e $PWD/$BUILD_DIR/install/bin/hdr.sh ]]; then
	    has_hdr=1
	    chmod a+x $PWD/$BUILD_DIR/install/bin/hdr.sh
	fi
    fi
    if [ -d ~/bin ] && [ -w ~/bin ]; then
	if [[ -e $PWD/$BUILD_DIR/install/bin/license_helper ]]; then
	    run_cmd rm -f ~/bin/license_helper
	    run_cmd ln -s $PWD/$BUILD_DIR/install/bin/license_helper ~/bin/license_helper
	fi
	if [[ $CMAKE_BUILD_TYPE == Debug ]]; then
	    if [ "$MRV2_BACKEND" == "VK" ]; then
		run_cmd rm -f ~/bin/vmrv2-dbg
		run_cmd ln -s $PWD/$BUILD_DIR/install/bin/mrv2.sh ~/bin/vmrv2-dbg
	    elif [ "$MRV2_BACKEND" == "GL" ]; then
		run_cmd rm -f ~/bin/mrv2-dbg
		run_cmd ln -s $PWD/$BUILD_DIR/install/bin/mrv2.sh ~/bin/mrv2-dbg
	    elif [[ -d $PWD/$BUILD_DIR/mrv2/src/mrv2-build/wmrv2 ]]; then
		run_cmd cp $PWD/src/wmrv2/*.js $PWD/$BUILD_DIR/mrv2/src/mrv2-build/wmrv2
	    else
		echo "Unknown MRV2_BACKEND.  Assuming WGPU"
		exit 0
	    fi
	    if [ $has_hdr == 1 ]; then
		run_cmd rm -f ~/bin/hdr-dbg
		run_cmd ln -s $PWD/$BUILD_DIR/install/bin/hdr.sh ~/bin/hdr-dbg
	    fi
	else
	    if [ "$MRV2_BACKEND" == "VK" ]; then
		run_cmd rm -f ~/bin/vmrv2
		run_cmd ln -s $PWD/$BUILD_DIR/install/bin/mrv2.sh ~/bin/vmrv2
	    elif [ "$MRV2_BACKEND" == "GL" ]; then
		run_cmd rm -f ~/bin/mrv2
		run_cmd ln -s $PWD/$BUILD_DIR/install/bin/mrv2.sh ~/bin/mrv2
	    elif [[ -d $PWD/$BUILD_DIR/mrv2/src/mrv2-build/wmrv2 ]]; then
		run_cmd cp $PWD/src/wmrv2/*.js $PWD/$BUILD_DIR/mrv2/src/mrv2-build/wmrv2
	    else
		echo "Unknown MRV2_BACKEND.  Assuming WGPU"
		exit 0
	    fi
	    if [[ $has_hdr == 1 ]]; then
		run_cmd rm -f ~/bin/hdr
		run_cmd ln -s $PWD/$BUILD_DIR/install/bin/hdr.sh ~/bin/hdr
	    fi
	fi
    fi
fi
