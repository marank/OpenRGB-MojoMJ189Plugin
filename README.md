# OpenRGB plugin for the MOJO MJ-189

Adds the MOJO MJ-189 mouse (USB ID `260d:1027`) to [OpenRGB](https://openrgb.org) on Linux.

## Features

The mouse appears as one device with two zones:

| Zone | Modes |
| --- | --- |
| Body | Static, Breathing, Rainbow, Reactive, Off |
| Scroll Wheel | Static, Off |

- Changes to the entire device apply to both zones. In Rainbow mode, the wheel keeps its color.
- Settings are stored in the mouse and do not need OpenRGB to keep running.
- The side display (96 × 39 pixels, monochrome) can show text, a picture, the MOJO logo, DPI value, sensor information, polling rate or firmware version, or be turned blank. It is set under **Settings → MOJO MJ-189**.
- The original lighting is backed up before the first change and can be restored under **Settings → MOJO MJ-189**.

## Requirements

- Linux, x86_64
- OpenRGB with plugin API version 5 (developed against OpenRGB 1.1)

## Installation

1. Create a udev rule to allow access to the mouse, then reconnect it:

   ```bash
   echo 'SUBSYSTEM=="hidraw", ATTRS{idVendor}=="260d", ATTRS{idProduct}=="1027", TAG+="uaccess"' | sudo tee /etc/udev/rules.d/70-mojo-mj189.rules
   sudo udevadm control --reload
   ```

2. Download `libMojoMJ189Plugin.so` from the [latest release](https://github.com/marank/OpenRGB-MojoMJ189Plugin/releases/latest).
3. In OpenRGB, open **Settings → Plugins → Install Plugin** and select the file.
4. Restart OpenRGB.

## Display images

The `images` folder contains ready-made pictures for the side display. Select **Picture**, choose a file and click **Send to display**.

![Preview of the included images](docs/images.png)

Your own pictures work best as pure black and white at 96 × 39 pixels. Other sizes and colors are scaled and dithered automatically.

## Building

On Debian, Ubuntu or Linux Mint:

```bash
sudo apt install git build-essential qt6-base-dev
git clone --depth 1 -b release_1.1 https://github.com/CalcProgrammer1/OpenRGB.git
mkdir build && cd build
qmake6 OPENRGB="$PWD/../OpenRGB" ../MojoMJ189Plugin.pro
make
```

The OpenRGB source must match the plugin API of your installed version. The Qt version used for building must not be newer than the one OpenRGB uses.

## Limitations

- No direct mode or software effects. The mouse stores every change permanently, so constant updates could wear out its memory.
- Only device version `0316` is known to work. Writing to other versions is disabled unless you allow it in the plugin settings.
- Changing the wheel sets the same color for all DPI stages.
- The side display cannot be read back, so its previous content cannot be backed up or restored. Animations and live data are not supported.
- DPI and button settings are not supported.

## Troubleshooting

The plugin page under **Settings → MOJO MJ-189** shows the connection status and the last error.

| Message | Solution |
| --- | --- |
| No access to /dev/hidraw… | Create the udev rule (see Installation) and reconnect the mouse. |
| No MOJO MJ-189 found | Check that `lsusb` lists `260d:1027`. |

## Credits and license

The USB protocol is based on [mojo-mouse-macos](https://github.com/mkerkstra/mojo-mouse-macos) by Matt Kerkstra (MIT, see `LICENSE.mojo-mouse-macos`).

This plugin is licensed under GPL-2.0-or-later, see `LICENSE`. It is not affiliated with MOJO or OpenRGB. Use it at your own risk.
