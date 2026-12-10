<img src="share/icons/lens-128.png" alt="" width="96" align="right">

# Lens

![Lens showing a capture card in compatibility mode, with its output settings and image controls](docs/screenshot.png)

Lens shows the cameras on an Omarchy machine: their real format, which app is
using each one, and which is the default. It also fixes the camera browsers
refuse: capture cards such as the Elgato Cam Link 4K send 59.94 fps, which
Chrome's camera support can't take. **Compatibility mode** offers such a camera
again, at 30 fps, as a separate camera ("Cam Link 4K (Lens)") that works
everywhere.

- **Output** chooses what compatibility mode offers apps: size, frame rate,
  rotation, mirror, and flip.
- **Capture** chooses the mode it asks the camera for, when the camera offers
  more than one.
- **Image** has the camera's own controls (brightness, contrast, white
  balance, exposure, focus, zoom, whatever it has), for every app, kept per
  camera and set again when it's plugged back in.

A bar widget shows when a camera is in use and changes the default camera,
compatibility mode, and its size and frame rate without opening the window.

## Install

Lens isn't in Omarchy's package repository yet. Each
[release](https://github.com/ttiimmaahh/lens/releases) has a build for Arch
(and so Omarchy) that unpacks into `~/.local`:

```
curl -LO https://github.com/ttiimmaahh/lens/releases/download/v0.0.2/lens-0.0.2-x86_64.tar.gz
tar -xzf lens-0.0.2-x86_64.tar.gz -C ~/.local --strip-components=1
```

It needs Qt 6 (`qt6-base`, `qt6-declarative`, `qt6-multimedia`, `qt6-wayland`)
and GStreamer's good plugins, which Omarchy has, and for compatibility mode
`v4l2loopback-dkms` and `v4l2loopback-utils`:

```
omarchy-pkg-add v4l2loopback-dkms v4l2loopback-utils
```

Lens is then in the app launcher, and `lens` on the command line.

### AppImage

From 0.0.3, each release also has an AppImage, which carries its own Qt, so
it doesn't need Qt installed or to match the system's. Save it as `lens` on
your `PATH`, so the bar widget and the launcher find it:

```
curl -Lo ~/.local/bin/lens https://github.com/ttiimmaahh/lens/releases/download/v0.0.3/Lens-0.0.3-x86_64.AppImage
chmod +x ~/.local/bin/lens
```

To have it in the app launcher too, copy out its desktop entry and icons:

```
cd /tmp && ~/.local/bin/lens --appimage-extract 'usr/share/*' >/dev/null
cp -r squashfs-root/usr/share/{applications,icons} ~/.local/share/ && rm -rf squashfs-root
```

What Lens drives stays on the system: GStreamer's good plugins, PipeWire,
and v4l2loopback as above. Compatibility mode's background service runs the
AppImage from where it was when you turned compatibility mode on, so keep it
there, or open Lens once after moving it. The AppImage is built on Arch, so
it wants a current glibc.

## Shortcuts

| Key   | Action                              |
|-------|-------------------------------------|
| ↑ ↓   | Choose a camera                     |
| Space | Show or hide the preview            |
| C     | Turn compatibility mode on or off   |
| P     | Pause or resume compatibility mode  |
| D     | Make it the default camera          |
| R     | Look again                          |
| ?     | Show or hide the shortcuts, and the version |
| Q     | Quit                                |

## Command line

```
lens [open]                       open the window
lens status [--json]              list the cameras
lens watch                        print the status as a JSON line now and on every change
lens relay on|off <camera>        turn compatibility mode on or off
lens relay pause|resume <camera>  free the camera for another app, or take it back
lens relay set <camera> key=value change what compatibility mode offers apps
lens modes <camera> [--json]      list the modes the camera can capture in
lens controls <camera> [--json]   list the camera's image controls
lens controls <camera> key=value  change them (a number, on|off, a menu entry, or default)
lens controls <camera> reset      put them all back to the camera's defaults
lens setup                        the one-time setup compatibility mode needs (asks for a password once)
lens default <camera>             make it the default camera
```

A `<camera>` is its number in `lens status`, its id, or its `/dev/video` path.
None of these need a display.

`lens relay set` takes `size=camera|1080|720|540|360` (or any even height),
`fps=1…120`, `mirror=on|off`, `flip=on|off`, `rotate=0|90|180|270`, and
`mode=camera` or a mode from `lens modes` (`MJPG:1280x720@30`, which the relay
decodes), for example `lens relay set 1 size=720 fps=24 mirror=on`. The window's Output
section and the bar card change the same settings.

## Image controls

The window's Image section has the controls the camera itself offers
(brightness, contrast, white balance, exposure, focus, zoom, whatever its
driver has), the same ones `v4l2-ctl --list-ctrls` shows. They change the
camera for every app, need no password, and are kept per camera in
`~/.config/lens/controls.json`. UVC cameras forget them when unplugged, so Lens
sets them again whenever the camera appears: the window does, the bar widget's
`lens watch` does, and the compatibility relay does as it starts.

## How compatibility mode works

- A v4l2loopback camera, `/dev/video60` and up, which the relay makes itself
  when it starts, so it comes back after a reboot. Making one takes
  `/dev/v4l2loopback`, which is root's, so the first time compatibility mode is
  turned on Lens runs a one-time setup (`lens setup`, one password prompt): a
  udev rule giving that device to the person at the machine (not a remote
  login), and v4l2loopback loaded at boot. After that nothing asks for a
  password.
- The user unit `lens-relay@60.service` runs `lens relay run 60`, a GStreamer
  pipeline from the camera into the loopback at 30 fps, or at the size,
  rate, and orientation chosen under Output. Pausing it frees the
  camera (for OBS at full rate, say) without a password.
- `~/.config/wireplumber/wireplumber.conf.d/60-lens-relays.conf` hides the
  original camera, by USB serial, so apps don't pick the feed that fails.
- `~/.config/lens/relays.json` lists the relays.

It needs `v4l2loopback-dkms`, `v4l2loopback-utils`, and GStreamer's good plugins.

## Bar widget

`bar-widget/` is the Omarchy shell plugin, installed with Lens to
`share/lens/bar-widget`. Until it's in the plugin marketplace, copy it to
`~/.config/omarchy/plugins/<username>.lens/`, set its `id` in `manifest.json`
to match, and put it on the bar:

```
cp -r ~/.local/share/lens/bar-widget ~/.config/omarchy/plugins/$USER.lens
sed -i "s/\"ttiimmaahh.lens\"/\"$USER.lens\"/" ~/.config/omarchy/plugins/$USER.lens/manifest.json
omarchy bar put $USER.lens --section right
```

Left click opens the card; right click opens Lens.

## Building

```
bin/build
bin/test
cmake --install build --prefix ~/.local
```

It needs `cmake`, a C++ compiler, and Qt 6's base, declarative, multimedia,
SVG, and Wayland modules. CI builds and tests every push on Arch.

`scripts/build-appimage` turns that build into an AppImage in `build/`. It
needs `qt6-multimedia-gstreamer`, and downloads linuxdeploy and appimagetool
the first time.

## Releasing

The version lives in `CMakeLists.txt`. A build from git between releases
reports how far past the last release it is (`lens --version` gives
`lens 0.0.2+6.gabc1234`); a build of a release tag reports the version alone. To release, set it there and in
`bar-widget/manifest.json`, add its entry to `CHANGELOG.md`, commit, and push a
tag: `git tag v0.0.3 && git push origin v0.0.3`. The release workflow checks
the tag matches the version, builds, tests, and publishes the release with the
tarball, the AppImage, their checksums, and the changelog entry as the notes.
