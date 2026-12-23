# SmartClockOS for the Lenovo Smart Clock

SmartClockOS turns the first-generation **Lenovo Smart Clock (CD-24501F)** into a
**[standalone alarm clock](standalone/README.md)** running Alpine Linux. Set alarms on the
touchscreen, wake up to a local sound or Spotify, and manage the clock from a phone
browser. The clock runs its own alarm scheduler without a Home Assistant server.

[Daily use](standalone/README.md#daily-use) ·
[Build and install](standalone/README.md#build-and-update) ·
[Set up Spotify](standalone/SOLOIST.md)

![Flip clock face](standalone/overlay/usr/local/share/clock/thumbs/flip.png)
![Horizon clock face](standalone/overlay/usr/local/share/clock/thumbs/horizon.png)
![Watch Analog clock face](standalone/overlay/usr/local/share/clock/thumbs/watch_analog.png)
![Nixie clock face](standalone/overlay/usr/local/share/clock/thumbs/nixie.png)

## Using the clock

Tap the time to open **Alarms, Music, Forecast, Faces, Night mode** or **Settings**.
Swipe up to adjust **brightness** or turn automatic brightness back on. Swipe
sideways or down for the forecast. Long-press the time to browse [all 12 clock faces](standalone/overlay/usr/local/share/clock/thumbs/).

- **Alarms** — Set up to six alarms. Choose repeat days, a sound and an optional math
  challenge. Each snooze lasts nine minutes. Math alarms allow one snooze.
- **Sounds** — Use a built-in chime or upload your own audio from your phone. If a
  Spotify alarm fails to start or stalls, the clock plays a local sound.
- **Music** — Search Spotify, browse playlists and Liked Songs, then choose **Play now**
  or **Wake to this song**. [Spotify Soloist](standalone/SOLOIST.md) streams directly
  on the clock after pairing. The phone can disconnect. The clock also works as a
  [Bluetooth speaker](standalone/SECURITY.md).
- **Display and weather** — Choose a 12- or 24-hour clock, accent color, weather
  scenes and automatic night mode. The light sensor adjusts the backlight.
  Forecasts come from Open-Meteo.
- **Phone controls** — On the same trusted Wi-Fi network, open the address shown in
  **Settings → System** and enter the six-digit code. You can edit alarms, set the
  alarm fade-in, upload sounds and choose a weather location. Use the HTTPS address on port 8443 after
  [installing the device certificate](standalone/SECURITY.md).

Local alarms can ring offline once the clock has the correct time. After a cold boot,
let it synchronize the time and check the time zone. Test an alarm before relying on it.

## Installation

> **Security migration required.** Follow the [certificate, account, firewall and recovery guide](standalone/SECURITY.md)
> before installing this standalone release. Developer Mode is PIN-protected and SSH is off at startup.

The standalone build is an **application overlay** for Alpine Linux. The base Linux
image still starts the original Home Assistant services. Installing the overlay
replaces those services with the standalone clock.

| Starting point | What to do |
| --- | --- |
| Already running Alpine on this clock | Check that `/data` is mounted and persistent, then [build and install the standalone overlay](standalone/README.md#build-and-update). |
| Still running stock Android Things | Read the [hardware notes](docs/hardware.md) and [back up the full device](docs/02-backup.md) before following the [Alpine setup](#alpine-setup) below. |
| Already running SmartClockOS | See [daily use](standalone/README.md#daily-use), [application updates](standalone/README.md#build-and-update) or [automatic Spotify updates](standalone/SOLOIST.md#automatic-updates). |

### Alpine setup

> [!WARNING]
> Unlocking erases user data. Installing Linux replaces the OS on slot B. Make a
> [full eMMC backup](docs/02-backup.md) first. This project is unofficial and covers
> the first hardware revision only.

The original Linux port was developed on one unit using a Mac and a USB-A-to-USB-A
cable, without opening the case or soldering. The unlock relies on a leaked AVB key.
You need your own backup, unlock credentials and vendor firmware. The root filesystem
build extracts the firmware from your backed-up `vendor_a` partition.

1. Read the [bootloader and AVB notes](docs/01-unlocking.md) and [kernel build guide](docs/03-kernel.md).
2. Follow the [custom boot instructions](docs/04-booting-a-custom-kernel.md) and [USB console and Alpine setup](docs/05-usb-and-alpine.md).
3. Check [Wi-Fi](docs/06-wifi.md), [audio and buttons](docs/07-audio.md) and the [display and touchscreen](docs/08-display.md).
4. Install the [standalone alarm clock](standalone/README.md#build-and-update). The archive
   `build/standalone.tar.gz` contains the application files. Spotify players and
   personal credentials are installed separately.

## Project files

| Component | Source |
| --- | --- |
| Standalone application | [Build script](standalone/build.sh), [services](standalone/overlay/etc/inittab), [alarm scheduler and local API](standalone/overlay/usr/local/bin/clockd.py) |
| Clock and phone interfaces | [LVGL touchscreen](userspace/clockface/standalone/), [phone web app](standalone/overlay/usr/local/share/smartclock/web_ui.html) |
| Spotify | [Library configuration](standalone/config.example.yml), [Soloist playback](standalone/overlay/usr/local/lib/smartclock/soloist.py), [automatic updater](standalone/overlay/usr/local/lib/smartclock/soloist_update.py) |
| Linux and hardware | [Kernel patches](kernel/patches/), [kernel configuration](kernel/smartclock.config), [initramfs](initramfs/), [base filesystem](rootfs-overlay/), [device programs](userspace/), [build tools](tools/) |
| Original Home Assistant version | [Integration guide](docs/09-home-assistant.md), [dashboard and helpers](homeassistant/) |

## Credits

This fork builds on [kortregt's Lenovo Smart Clock Linux port](https://github.com/kortregt/lenovo-smart-clock-linux).
The standalone music features use [go-librespot](https://github.com/devgianlu/go-librespot)
and [Spotify Soloist](https://developer.spotify.com/personal/documentation/soloist).

- deadman96385 on XDA for the unlock guide, kernel source mirror and firmware:
  [Lenovo Smart Clock (Bootloader/AVB unlock, Firmware, Region Changer, Kernel Source)](https://xdaforums.com/t/lenovo-smart-clock-bootloader-avb-unlock-firmware-region-changer-kernel-source.4130295/)
  and [android_kernel_lenovo_mt8167s](https://github.com/deadman96385/android_kernel_lenovo_mt8167s)
- deletescape for the leaked AVB unlock key and stock firmware
- [untocodes/lenovo-cube-hacking](https://github.com/untocodes/lenovo-cube-hacking) for
  collected community notes, including the UART pinout
- [bkerler/mtkclient](https://github.com/bkerler/mtkclient) for BootROM access
- [LVGL](https://lvgl.io), [Inter](https://rsms.me/inter/), Home Assistant's weather icons
  and [Meteocons](https://meteocons.com) (Bas Milius) for the clock face
- [Music Assistant](https://music-assistant.io), [squeezelite](https://github.com/ralph-irving/squeezelite),
  [BlueZ](https://www.bluez.org) and [bluez-alsa](https://github.com/arkq/bluez-alsa) for the audio
- [skylot/jadx](https://github.com/skylot/jadx), used to read the stock app's hardware setup
