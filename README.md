<img src="share/icons/lens-128.png" alt="" width="96" align="right">

# Lens

![Lens showing a capture card in compatibility mode](docs/screenshot.png)

Lens shows the cameras on an Omarchy machine: their real format, which app is
using each one, and which is the default. It also fixes the camera browsers
refuse: capture cards such as the Elgato Cam Link 4K send 59.94 fps, which
Chrome's camera support can't take. **Compatibility mode** offers such a camera
again, at 30 fps, as a separate camera ("Cam Link 4K (Lens)") that works
everywhere.

A bar widget shows when a camera is in use and changes the default camera and
compatibility mode without opening the window.

## Shortcuts

| Key   | Action                              |
|-------|-------------------------------------|
| ↑ ↓   | Choose a camera                     |
| Space | Show or hide the preview            |
| C     | Turn compatibility mode on or off   |
| P     | Pause or resume compatibility mode  |
| D     | Make it the default camera          |
| R     | Look again                          |
| ?     | Show or hide the shortcuts          |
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

`bar-widget/` is the Omarchy shell plugin. Until it's packaged, copy it to
`~/.config/omarchy/plugins/<username>.lens/` (set its `id` to match) and run
`omarchy bar put <username>.lens --section right`. Left click opens the card,
right click opens Lens.

## Building

```
bin/build
bin/test
cmake --install build --prefix ~/.local
```
