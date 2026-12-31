# Linux desktop prerequisites

Use the desktop build for development and synthetic playback checks. The Pi builds use [LibreELEC](appliance/build-image.md) and its board packages.

On Ubuntu 24.04 enable source repositories for the Ubuntu archive, including Universe, and refresh the APT package lists. The X11 test environment uses the distribution's Kodi build dependencies plus these development and test tools.

```sh
sudo apt-get build-dep --no-install-recommends kodi
sudo apt-get install --no-install-recommends \
  ninja-build xvfb xauth ffmpeg libgtest-dev libavcodec-dev libavfilter-dev \
  libavdevice-dev libpostproc-dev libavformat-dev libswscale-dev libswresample-dev \
  libavutil-dev libspdlog-dev libfmt-dev libdvdread-dev libdvdnav-dev libpcre3-dev \
  libtinyxml2-dev libudfread-dev libcrossguid-dev libfstrcmp-dev
```

Follow the [desktop checks](appliance/handoff.md#desktop-checks) from this checkout. Use a separate build directory and temporary userdata. The [network, packaging and update checks](appliance/handoff.md#network-packaging-and-updates) list their additional prerequisites.
