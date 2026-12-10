# Changelog

## Unreleased

- Each release also has an AppImage, `Lens-<version>-x86_64.AppImage`,
  built by `scripts/build-appimage`. It bundles Qt with Qt Multimedia's
  GStreamer backend, and uses the system's GStreamer, PipeWire, and
  v4l2loopback. Compatibility mode's service runs the AppImage itself.

## 0.0.2

- The preview shows what apps get from compatibility mode, and follows a
  change to mirror, flip, rotation, or size instead of switching to the raw
  camera and taking it from the relay. That had left the relay stuck and
  the preview scrambled.
- Turning on mirror, flip, or rotation no longer stops compatibility mode
  (v4l2loopback refused the frames videoflip handed it).
- A mirror or flip change no longer cuts off an app that is using the camera.
- A relay that is restarting shows as starting, not paused.
- The preview reads the camera with V4L2 directly instead of through Qt's
  camera, so it follows a mirror or flip at once (no reconnect), a new size
  within about a second, and no longer draws a YUYV camera scrambled.
- A relay that couldn't start tries again after one second, not ten.
- The window shows which version is running, at the bottom of the camera
  list and in the shortcuts (`?`). A build from git between releases says
  how far past the release it is, such as `0.0.2+6.gabc1234`.

## 0.0.1

The first release.

- Lists the cameras on the machine with their real format, the apps using each
  one, and which is the default, and changes the default.
- **Compatibility mode** offers a camera that browsers refuse (a capture
  card's 59.94 fps, such as the Elgato Cam Link 4K's) again as a separate
  camera at a whole frame rate. After a one-time setup it needs no password,
  and it comes back by itself after a reboot or a replug.
- **Output** settings choose what compatibility mode offers apps: size, frame
  rate, rotation, mirror, and flip.
- **Capture** chooses the mode compatibility mode asks the camera for, when it
  offers more than one. MJPG modes are decoded.
- **Image** controls set what the camera itself offers (brightness, contrast,
  white balance, exposure, focus, zoom), for every app. Lens keeps them per
  camera and sets them again when the camera is plugged back in.
- A bar widget for the Omarchy shell shows when a camera is in use and changes
  the default camera, compatibility mode, its size, and its frame rate.
- A command line for all of it (`lens status`, `lens relay`, `lens controls`,
  `lens modes`), which needs no display.
- English and Danish.
