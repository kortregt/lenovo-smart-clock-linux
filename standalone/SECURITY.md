# SmartClockOS security and migration

This is a standalone overlay for Alpine. The original Home Assistant root filesystem still has its development defaults. Install the complete overlay together. An old display binary, clock daemon or button helper cannot talk to its new counterpart.

## On the clock

Open **Settings → System → Privacy & security**.

- **Developer Mode** is off after every boot. The first enable asks for a new six-digit PIN and confirmation. Enroll while you control physical access to the display. Later enables require that PIN. Five failed attempts start a 30-second delay. Further failures double the delay up to 15 minutes. A restart repeats the delay. The privileged service stores a salted scrypt verifier in the root-only security directory.
- **Lock Developer Mode** closes SSH immediately. Otherwise the clock closes it after 15 minutes, including existing SSH connections. SSH still requires the authorized private key. The PIN only opens the maintenance window. A person who has logged in as root can modify the system, including these controls.
- **Pair Bluetooth** opens discovery and PIN-free pairing for two minutes. End it early with **End pairing**. Scroll to Bluetooth devices, compare the address with the intended device and tap **Trust** to allow reconnection or **Remove** to forget it. Review old pairings after an upgrade. BlueZ can retain previously trusted devices. Do this away from untrusted devices.
- **Paired phones** lists browser names and short IDs. Tap **Unpair** to revoke a browser. A phone can also revoke its own session. Each pairing uses a fresh credential. The clock stores a digest and enforces 30-day expiry. Up to 12 sessions are allowed. Existing HTTP cookies are invalid after upgrade.
- The six-digit **phone pairing code** in System changes every five minutes and after pairing. It is independent of the Developer Mode PIN. Never enter the Developer Mode PIN into a browser.
- Forecasts stay off until you select a city on the phone, including after migration. Searches and coordinates rounded to two decimal places go to Open-Meteo. Use **Turn weather off** to stop refreshes. The microphone ADC is skipped at boot and the service account has no capture device permissions. Keep the hardware switch off.

## Before upgrading

1. Keep an independent alarm. Back up the current boot image, system, persistent data, authorized keys and configuration privately. Verify the explicit USB recovery image and preserve the old files with ownership and modes. Schedule downtime with no alarms active. Keep an existing trusted SSH connection open until the checks below pass.
2. Reserve a stable IPv4 address for the clock. On the Mac, generate a device certificate outside the checkout, substituting the reserved address. Use a fresh output directory for every renewal.

   ```sh
   sh standalone/make-phone-cert.sh 192.0.2.20 "$HOME/.smartclock-tls"
   ```

   The helper signs one leaf and discards the issuer key. Securely transfer only **clock.crt** and **clock.key** to the clock under `/etc/clock/tls/` as root with private permissions. Install only **phone-ca.crt** as a trusted certificate on each phone using a trusted transfer. Verify its SHA-256 fingerprint against the Mac. Trusting a root affects your device beyond this app. You can instead provision an existing trusted server certificate with the correct IP subject alternative name. Never bypass browser security warnings. Renew the generated leaf before 180 days or when the IP changes, replace the trust anchor and remove old trust.
3. Install the additional Alpine packages with `apk add iptables iptables-legacy su-exec curl openssl`. Keep the Python, FFmpeg, ALSA, Bluetooth, Dropbear and other dependencies described in [the build guide](README.md). Python must provide SSL and scrypt. Verify that the existing authorized key works.
4. SSH defaults to the USB network, from **192.168.7.1** to **192.168.7.2**. To allow one development computer over Wi-Fi during the same window, reserve its address and place that single IPv4 address in root-owned `/etc/clock/admin-ip`. Use the computer's IP, distinct from the clock's. There is no USB serial login during normal operation. Password login and SSH forwarding are disabled.
5. Extract the verified archive into a staging directory. Run its `usr/local/bin/clock-prepare` as root **before replacing the running files**. It checks prerequisites, creates the non-login account, copies legacy config and recovery files once into `/data/clock`, and migrates player and sounds directory ownership. Old files remain in the backup locations for rollback. Keep `/data` owned by root and unwritable by the service account. Do not reboot into a partially prepared overlay.
6. Copy the staged files with root ownership and original modes, replacing live executables by atomic rename. Install `/etc/inittab` last. Reboot while idle. The firewall owns the INPUT rules, with default-deny input and forwarding. A firewall startup failure leaves external interfaces down. The web service waits for a plausible system time and a working TLS certificate. Local buttons and the screen use a private Unix socket.
7. The application archive cannot replace the initramfs embedded in the kernel. For the separate rescue hardening, rebuild the kernel and boot image using the revised [init](../initramfs/init) and [kernel guide](../docs/03-kernel.md). Keep a separate `clock.shell` recovery image. An old boot image retains its previous fallback shell and Telnet behavior. Never flash the cpio archive directly as a boot image.

## Acceptance and recovery

- Check time sync, touchscreen, local alarm, hardware volume, snooze, stop and local fallback. Pair two phones at the displayed HTTPS address on port 8443. Revoke one and check that the other still works. Confirm there is no HTTP listener.
- Confirm SSH is closed at startup. Enroll the PIN, check the authorized connection, test manual locking and automatic timeout, then reboot and verify the PIN is still required. A failed PIN must leave SSH unavailable. Test Bluetooth discovery expiry and removal with a known speaker source.
- Check that the clock daemon, FFmpeg and both players use **clocksvc**. They share a UID for player control, recovery and playback. The screen, device drivers, administration service, BlueZ and temporary SSH daemon retain elevated privileges. The volume socket only accepts a volume operation and a number from 0 to 100. Check Spotify discovery, playback, alarm fallback and network time after each change. Spotify Connect ports follow the players' active listeners. The clock still uses internet time and optional Spotify services.
- If the PIN is lost or the overlay fails, use the separately verified physical recovery image, mount the persistent partition and restore the backup. To reset only the PIN, move `security/developer.json` on that partition to a private backup while offline and reboot, then enroll immediately. Never erase the whole data partition. Physical access to an unlocked bootloader can bypass software controls.
