# Standalone SmartClockOS

This fork’s **standalone alarm clock** installs as an application overlay on a Lenovo Smart Clock CD-24501F running Alpine Linux. It replaces the Home Assistant polling, alarm and media services and squeezelite on that installation. The regular rootfs build continues to use the Home Assistant version. Bluetooth, button mappings and automatic brightness are shared.

## Daily use

- Tap the time for Alarms, Music, Forecast, Faces, Night mode and Settings. Swipe sideways or down for the forecast or long-press to open the face gallery.
- Swipe up on the clock face to open **Brightness**. Drag the slider to set a manual level from 1% to 100%. Tap **Use Auto** to restore sensor control. Tap **Auto on** to lock the current level. Manual brightness lasts until you turn Auto back on or reboot. Automatic night mode still follows the light sensor. Tap above the panel, swipe down or wait eight seconds to close it.
- Settings → Style controls weather scenes, clock motion, automatic night mode, static or animated weather icons, analog numerals, time format, temperature and accent. Scenes follow the weather on supported faces. Flip, Orbit, Words, Nixie and Night have dedicated backgrounds. Motion pauses under panels and in automatic or manual night mode. The quick night override clears at the next known sunrise.
- Open **Settings → System → Wi-Fi** on the clock. Choose a visible network, enter its password if prompted and tap **Connect**. Tap **Rescan** to refresh the list. The clock supports open networks and WPA/WPA2 Personal with an 8–63 character printable ASCII password. Use a trusted network. Hidden networks, WPA3-only networks, enterprise sign-in and captive portal login are outside this setup flow.
- The clock saves the network after it connects and receives an IP address. If joining fails, it reloads the previous profiles. Keep a private backup of `/etc/wpa_supplicant/wpa_supplicant.conf` along with your other clock settings. The stock configuration enables the control socket and profile updates with `ctrl_interface=/run/wpa_supplicant` and `update_config=1`.
- Follow [security setup](SECURITY.md) first. On trusted Wi-Fi, open the HTTPS address from Settings → System. Name your phone and enter the pairing code. Sessions expire after 30 days. Remove individual phones and Bluetooth devices or set up timed, PIN-protected Developer Mode in **Privacy & security**.
- From Sounds, upload a WAV, MP3, Ogg, Opus, M4A, AAC or FLAC file under 50 MB. Audio must be decodable by FFmpeg. Choose a different name for a replacement. The built-in chime remains available when a file is missing or fails to play.
- In Spotify Connect, choose **Smart Clock** to pair the go-librespot library. If you installed [Spotify Soloist](SOLOIST.md), also pair **Smart Clock Audio** once for direct playback. Use the same account for both.
- Open **Music** to browse playlists and Liked Songs, search, like a song, add it to a playlist or choose it for an alarm. The clock shows the first 40 playlists and 60 tracks per list. Use search for other songs. With Soloist, a shuffled alarm picks a random song from the library list and repeats it. If streaming fails or stalls, the clock plays a local sound.
- Set up to six alarms. Choose **Wake to** for a sound or Spotify, select the repeat schedule, enable the alarm and save. The phone also supports labels, custom weekdays, fade time and a Spotify fallback sound. The math levels Easy, Medium and Hard require one, two and three answers respectively. A math alarm allows one nine-minute snooze, resetting progress. Without math, snooze is unlimited. During a snooze, tap Alarms to dismiss early or keep snoozing. Editing or deleting a schedule only affects future alarms. Use Stop to cancel a current snooze. Paired phone **Stop** skips math, including during snooze. An unanswered ring ends after 30 minutes.
- Weather comes from Open-Meteo. Weather stays off until you select a city on your phone. The system timezone determines alarm times. This device needs time synchronization after a cold boot. Keep a separate alarm until you have tested the sound, timing and connectivity you rely on.

## Build and update

**Before installing**, complete the [security migration](SECURITY.md). It adds required packages, a certificate, a service account and a change to recovery access. Use Python 3.12 with scrypt for the tests.

Prerequisites include the [Alpine setup](../README.md#alpine-setup), a backed-up unit, a working /data mount for persistent storage, and the same Linux AArch64 cross compiler and LVGL v9.6.0 tree as the stock build. The host also needs a native C compiler for the bundled Nixie artwork generator.

```sh
python3 -m unittest discover -s standalone -p 'test_*.py'
export BUILD=/path/to/build
sh standalone/build.sh
make -C userspace/clockface LVGL="$BUILD/lvgl" OUT="$BUILD/clockface-out" test-standalone
```

The optional touch test runs under `qemu-aarch64-static` and needs no device. The build result is `build/standalone.tar.gz`. It contains only the application overlay. No disk image, Wi-Fi profiles, SSH keys, Spotify sessions, go-librespot binary or device backups are included.

1. On the clock, verify that `mountpoint /data` succeeds, that its existing mount is recorded in `/etc/fstab`, and that there is room on both filesystems. This overlay does not prepare or format storage.
2. Provide Python 3, FFmpeg, ALSA utilities and jq on Alpine. Provide an AArch64 build of [go-librespot](https://github.com/devgianlu/go-librespot) at `/usr/local/bin/go-librespot` with the local API, search and metadata support. Tested against v0.10.8. Create `/data/sounds` and `/data/spotify` and keep the latter private. For a fresh installation use [config.example.yml](config.example.yml) as `/data/spotify/config.yml`. Preserve existing credentials and configuration on updates.
3. Keep a private backup of `/etc/inittab`, `/etc/clock`, `/usr/local` and the persistent clock data. Wait until no alarm is active. Transfer the archive to `/tmp`, compare SHA-256 with the build output and inspect its contents. Extract into a staging directory. Run its `usr/local/bin/clock-prepare` as root before activating anything. Install inittab last. As root, copy the staged files to the corresponding paths under /, using new files and rename for running executables. Preserve modes. Restart the clock for the new inittab to take effect.
4. Verify the display and network time. Check `/run/clock/app/alarm`, `/run/clock/app/forecast`, `/run/clock/lux` and the service logs in `/var/log/smartclock`. Pair a browser and test an alarm. To revert the app, restore the backed-up files and original inittab and reboot.

On a conversion from Home Assistant, move any old `/etc/clock/ha.conf` to your private backup to turn off volume notifications. Spotify waits for Wi-Fi and network time. The daemon checks the service logs every minute and keeps the last 128 KiB of oversized logs in .prev files.

Persistent settings are in `/data/clock/config.json`. A second copy is kept in `/data/clock/config.json.good` for recovery. Invalid configurations are preserved with a .bad suffix before recovery. The daemon publishes state under `/run/clock` using atomic file replacement. The LVGL process never needs access to Spotify credentials. Keep the player API on loopback. The Barlow and Inter fonts include their respective OFL license files.

### Direct playback with Spotify Soloist

The optional [Spotify Soloist player](https://developer.spotify.com/personal/documentation/soloist) handles playback, transport, volume and alarms locally. The existing go-librespot session still supplies playlists, search and library edits. Select **Smart Clock Audio** in Spotify to pair Soloist once. The older **Smart Clock** entry belongs to go-librespot. A phone does not need to stay connected. Test an alarm with the clock idle after setup. Keep a local alarm sound available for connectivity or player failures.

The application archive contains the launcher and control adapter. Spotify distributes the [ARM64 Linux build](https://developer.spotify.com/personal/documentation/soloist/reference/downloads-and-updates) separately. Soloist builds expire after 90 days. On a configured clock, clockd checks for a replacement automatically once the installed build is 45 days old. Keep the private state directory across updates. Check the version with `clock-soloist --version`, login with `clock-soloist ctl status`, and the expiry at startup in `/var/log/smartclock/soloist.log`. Playback uses the loopback control socket and a private PulseAudio sink on the shared ALSA output.

See [Soloist setup and updates](SOLOIST.md) for the private runtime, pairing and upgrade procedure.
