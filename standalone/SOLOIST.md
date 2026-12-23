# Spotify Soloist on the standalone clock

The clock streams directly through Spotify Soloist. The authenticated go-librespot service still provides the library and search. Use **Smart Clock Audio** for playback and reserve **Smart Clock** for library setup. No phone relay is involved.

## Automatic updates

Spotify's [Soloist builds](https://developer.spotify.com/personal/documentation/soloist) expire 90 days after the build date. After you enable Soloist, clockd checks its age one minute after startup and every day thereafter. Once the build is 45 days old the clock looks for a newer [official ARM64 Linux release](https://developer.spotify.com/personal/documentation/soloist/reference/downloads-and-updates). It needs network time, internet access and free space on the data and temporary filesystems.

- Music in progress, an active or snoozed alarm, or an alarm due within 15 minutes postpones the check for 30 minutes. The clock checks again before changing files. Network errors are retried in six hours.
- The clock downloads from Spotify over HTTPS, checks the archive size, runs the staged client's version command with the private loader and checks its platform and build date. It leaves the pairing, cache and audio libraries in place.
- The clock swaps the executable atomically and restarts Soloist. After confirming the new process and login, it keeps the old executable as `/data/soloist/bin/soloist.previous`. If the new client fails its health check, the clock restores the previous one when safe and retries in 12 hours. A pending upgrade is checked again after a restart.
- Review `/var/log/smartclock/clockd.log` for update results and `/var/log/smartclock/soloist.log` for the remaining lifetime at startup. Run `/usr/local/bin/clock-soloist --version` to check the installed build. Keep a local alarm sound available if Spotify or the network is unavailable.

To opt out, create `/data/soloist/disable-updates`. Remove that file to resume daily checks. An unfinished installation still gets its recovery check. If a future release requires different runtime libraries, those need to be updated separately.

## Provision a fresh Alpine ARM64 clock

Install the application overlay and configure the library as in [the standalone instructions](README.md). Use the same Spotify account for both services. The base installation needs ALSA with the clock's default dmix output, the Alpine libpulse package and a working clock and network. The launcher is dormant until `/data/soloist/enabled` exists.

1. Create `/data/soloist` with mode 0700 and subdirectories `bin`, `state` and `cache`. Extract Spotify's official ARM64 archive under `bin`. Keep its license notices. The executable and the API key are never part of the application overlay.
2. Soloist is a glibc program. Use a private ARM64 runtime in `/data/soloist/lib` to avoid replacing Alpine's system loader. On an Ubuntu host with signed Noble ARM64 main and security package indexes, use these commands in an empty working directory. Transfer the resulting lib directory with symlinks intact.

```sh
apt-get download libc6:arm64 libatomic1:arm64 libgcc-s1:arm64 libpulse0:arm64 \
    libsndfile1:arm64 libdbus-1-3:arm64 libx11-xcb1:arm64 libx11-6:arm64 libxcb1:arm64 \
    libsystemd0:arm64 libasyncns0:arm64 libapparmor1:arm64 libvorbisenc2:arm64 \
    libvorbis0a:arm64 libogg0:arm64 libflac12t64:arm64 libmpg123-0t64:arm64 \
    libmp3lame0:arm64 libopus0:arm64 libxau6:arm64 libxdmcp6:arm64 libbsd0:arm64 \
    libmd0:arm64 libcap2:arm64 libgcrypt20:arm64 libgpg-error0:arm64 liblzma5:arm64 \
    liblz4-1:arm64 libzstd1:arm64
for p in *.deb; do dpkg-deb -x "$p" runtime; done
mkdir lib
src=runtime/usr/lib/aarch64-linux-gnu
cp -a "$src"/*.so* "$src"/pulseaudio/libpulsecommon*.so lib/
```

3. Prepare just the PulseAudio server and sink modules in a new temporary directory on Alpine. Use the Alpine package versions matching the installed libpulse. The speaker continues to accept local ALSA alarms independently.

```sh
set -eu
cd "$(mktemp -d)"
apk fetch pulseaudio pulseaudio-alsa libcap2
for p in *.apk; do
    apk verify "$p"
    tar xzf "$p" usr/lib
done
tar xzf pulseaudio-[0-9]*.apk usr/bin/pulseaudio
dest=/data/soloist/pulse
mkdir -p "$dest/lib/modules"
cp usr/bin/pulseaudio "$dest/"
cp -a usr/lib/libcap.so* "$dest/lib/"
for mod in libalsa-util libprotocol-native module-alsa-sink module-native-protocol-unix module-suspend-on-idle; do
    cp "usr/lib/pulseaudio/modules/$mod.so" "$dest/lib/modules/"
done
```

4. Run `clock-prepare` after installing the private runtime to set its ownership. Run `/usr/local/bin/clock-soloist --version`. Use `/usr/local/bin/clock-soloist setup-api-key` and enter your own [Soloist key](https://developer.spotify.com/dashboard/soloist) at the private prompt. Run `touch /data/soloist/enabled`. With the updated inittab loaded, select **Smart Clock Audio** once in Spotify Connect. Check that `/usr/local/bin/clock-soloist ctl status` reports a login.

For a shuffled alarm, the clock selects a random track from the library's returned list and repeats it for the ring. Liked Songs also uses the library to select a playable track. A specific saved song can start without a library query. A failed stream falls back to the configured local sound.
