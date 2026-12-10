# Changelog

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
