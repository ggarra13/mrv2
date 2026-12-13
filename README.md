[![License](https://img.shields.io/badge/License-BSD%203--Clause-blue.svg)](https://opensource.org/licenses/BSD-3-Clause)
[![Build Status](https://github.com/ggarra13/mrv2/actions/workflows/full_linux.yml/badge.svg)](https://github.com/ggarra13/mrv2/actions/workflows/full_linux.yml)
[![Build Status](https://github.com/ggarra13/mrv2/actions/workflows/full_linux_arm64.yml/badge.svg)](https://github.com/ggarra13/mrv2/actions/workflows/full_linux_arm64.yml)
[![Build Status](https://github.com/ggarra13/mrv2/actions/workflows/full_macos_intel.yml/badge.svg)](https://github.com/ggarra13/mrv2/actions/workflows/full_macos_intel.yml)
[![Build Status](https://github.com/ggarra13/mrv2/actions/workflows/full_win64.yml/badge.svg)](https://github.com/ggarra13/mrv2/actions/workflows/full_win64.yml)
[![Build Status](https://github.com/ggarra13/mrv2/actions/workflows/full_macos_arm64.yml/badge.svg)](https://github.com/ggarra13/mrv2/actions/workflows/full_macos_arm64.yml)
[![Build Status](https://github.com/ggarra13/mrv2/actions/workflows/vulkan_linux.yml/badge.svg)](https://github.com/ggarra13/mrv2/actions/workflows/vulkan_linux.yml)
[![Build Status](https://github.com/ggarra13/mrv2/actions/workflows/vulkan_linux_arm64.yml/badge.svg)](https://github.com/ggarra13/mrv2/actions/workflows/vulkan_linux_arm64.yml)
[![Build Status](https://github.com/ggarra13/mrv2/actions/workflows/vulkan_macos_intel.yml/badge.svg)](https://github.com/ggarra13/mrv2/actions/workflows/vulkan_macos_intel.yml)
[![Build Status](https://github.com/ggarra13/mrv2/actions/workflows/vulkan_win64.yml/badge.svg)](https://github.com/ggarra13/mrv2/actions/workflows/vulkan_win64.yml)
[![Build Status](https://github.com/ggarra13/mrv2/actions/workflows/vulkan_macos14_arm64.yml/badge.svg)](https://github.com/ggarra13/mrv2/actions/workflows/vulkan_macos_arm64.yml)

[![Donate](https://www.paypalobjects.com/en_US/i/btn/btn_donateCC_LG.gif)](https://www.paypal.com/cgi-bin/webscr?cmd=_s-xclick&hosted_button_id=UJMHRRKYCPXYW)
[![Sponsor](https://img.shields.io/badge/Sponsor-ggarra13-blue.svg)](https://github.com/sponsors/ggarra13)

![banner](https://github.com/ggarra13/mrv2/blob/main/assets/images/banner.png)

mrv2
====

mrv2 is an open source professional player and review tool for VFX, animation and computer graphics.

macOS playback supports optional [VideoToolbox hardware decoding](docs/hardware-decoding.md) for ProRes, H.264, and H.265, with automatic software fallback.

![banner](https://github.com/ggarra13/mrv2/blob/main/docs/www/files/Main_UI.png)

Contents:

- [Pre-built Binaries](#pre-built-binaries)
    - [Compatibility](#compatibility) 
    - [Notes on Installation](#notes-on-installation)
- [Features](#features)
- [Running mrv2](#running-mrv2)
    - [macOS and Linux](#macos-and-linux)
    - [Windows](#windows)
- [Tutorials](#tutorials)
- [Documenting](#documenting)

# Pre-built binaries

If you are looking for the latest release with a guided way of selecting the binaries for your platform go to:

[Guided Download](https://mrv2.sourceforge.io/downloads/mrv2-download-page.html)

If you are looking for ALL the binaries, they can be found in:

[GitHub](https://github.com/ggarra13/mrv2/releases)

or in its mirror site at:

[SourceForge](https://sourceforge.net/projects/mrv2/files/)

The source forge site also hosts beta builds (nightly builds with the latest changes):

[SourceForge Betas](https://sourceforge.net/projects/mrv2/files/beta)

The Linux releases are built on Rocky Linux 8.10 using SCL.
The Linux beta builds are built on Ubuntu 24.04.  The preferred OS for
installation on Linux, however is one supporting GNOME 50+.

## Compatibility

mrv2 and vmrv2 **OFFICIAL RELEASE** binaries run on Windows 10+, RedHat 8+ or Ubuntu 22.04+, and macOS 12.0+ Intel or Silicon.

## Notes on installation

- The macOS application is **NOW** notarized and code-signed.
  On macOS you install it by opening the .dmg file and dragging the mrv2/vmrv2
  icon to the Applications Folder.
  When you start it, it will warn you about having downloaded the file from
  the Internet.  Just Select Open and then give permissions to access your
  folders/network.
  
- Windows, like macOS, also protect you from installing files
  from the Internet.
  Windows will popup a Blue box telling you Windows SmartScreen
  prevented the start of an unknown application and that you can place your
  PC at risk.
  Click on the More Information text and a Button that says Run anyway or
  similar should appear.  Click on it and follow the standard instructions
  to any Windows installer.
  Currently, the Windows application is not code signed.  Even with code
  signing, it would not prevent the Windows SmartScreen warning.
  Another way to avoid the SmartScreen is to install from the .zip file, but
  shortcuts and extension links is up to the user in that case.


- On Linux, in order to install the .rpm or .deb packages requires your user to
  have sudo permissions.

  On Debian (Ubuntu, etc) systems, you would install with:

```
  sudo dpkg -i mrv2-v1.0.0-Linux-amd64.deb
```

  On Red Hat (Rocky Linux, etc), you would install it with:
  
```
  sudo rpm -i mrv2-v1.0.0-Linux-amd64.rpm
```

  Once you install it, you can run mrv2 by just typing mrv2 or vmrv2 in the 
  shell, as a symlink to the executable is placed in /usr/bin.  The installers
  will also associate file extensions and install an icon for easy starting 
  up in the Desktop icon of the user that installed it.  For running mrv2 
  with the icon, you need to select it and use the right mouse button to open
  the menu and choose Allow Launch.
  
  If you lack sudo permissions in your organization, you should download the
  .tar.gz file and you can uncompress it with:
  
```
  tar -xf mrv2-v1.0.0-Linux-amd64.tar.gz
```

  That will create a folder in the directory you uncompress it from.  You can
  then run mrv2 by using the mrv2.sh shell script in the bin/ subdirectory.

# Features

The source code is written in C++20 and uses CMake for the build system, with some bash scripts for auxiliary tasks.  
The core of the playback engine is a custom version of tlRender (www.github.com/darbyjohnston/tlRender.git).

Currently supported:

- Movie files (H264, MP4, VPX, WEBM, AV1, etc.) without needing to install FFmpeg binaries.
- Forward and Reverse Playback of both movies and image sequences.
- Image file sequences (Cineon, DPX, JPEG, OpenEXR, PNG, PPM, TIFF, TGA, BMP, PSD)
- Embedded Python and Python Editor to interactively for customizing tools.
- RAW Camera Formats (CR2, CR3, X3F, etc).
- Multi-channel audio
- Color management
- HDR support on the Vulkan backend
- A/B comparison
- Native OpenTimelineIO with dissolves
- .otioz file bundles
- Creation of OpenTimelineIO playlists
- OpenEXR multichannel, multiview, YC, tiled and multipart support
- Environment mapping (Spherical and Cubic)
- Python3 API and Plugin system
- Network connections
- Stereo 3D (Anaglyph, Scanlines, Columns, Checkered, Side by Side)
- PDF Exporting of Annotations and Notes
- Linux Wayland support
- Internationalization (Translations) support
- Editing
- Pen and Tablet support on all platforms
- OpenGL and Vulkan backends
- Linux and Windows aarch64 and macOS arm64
- Link Annotations for attaching an image a description or AI prompt and access can be from Python.
- Voice Annotations for faster review sessions and, in the future, for AI integration without the need for a prompt.
- Video Toolbox support for decoding and encoding under some Macs (Mac Book
  Pros, etc).


# Tutorials

Besides the basic API documentation included, there is a special channel on youtube.com where you can find some tutorials on its basic use:

[Video Tutorials](https://www.youtube.com/watch?v=8JViz-pPCrg&list=PLxJ9NNBdNfRmd8AQ41AJYmb7WhN99G5C-)
