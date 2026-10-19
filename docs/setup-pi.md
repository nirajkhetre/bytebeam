# Raspberry Pi setup

About 20 minutes. You need a Raspberry Pi 3B or newer, a microSD card and a computer.

## 1. Flash the SD card

1. Install [Raspberry Pi Imager](https://www.raspberrypi.com/software/) and choose
   **Raspberry Pi OS Lite (64-bit)**.
2. Open **Edit settings** (OS customisation) before writing:
   - **Hostname:** `bytebeam` (the dashboard will be `https://bytebeam.local`, and it is the
     default `MQTT_HOST` in the firmware).
   - **Username and password:** your choice. Remember them.
   - **Wi-Fi:** your network and country, or use Ethernet.
   - **Locale:** your time zone. ByteBeam uses it for schedules.
   - **Services:** enable SSH with password authentication.
3. Write the card, put it in the Pi, power it on and wait two minutes.

## 2. Install ByteBeam

From your computer:

```bash
ssh your-user@bytebeam.local
```

On the Pi:

```bash
sudo apt-get update && sudo apt-get install -y git
git clone https://github.com/nirajkhetre/bytebeam.git
cd bytebeam
sudo ./scripts/install.sh
```

The installer takes 5–10 minutes on a Pi 3. It:

- installs Python, Mosquitto (MQTT broker), nginx, OpenSSL and Avahi (`.local` names);
- creates a Python environment and installs the gateway;
- generates the MQTT password, the dashboard password and a local HTTPS certificate in
  `server/data/` (private, never committed);
- configures Mosquitto so only logged-in controllers can connect, each to its own topics;
- installs and starts the `bytebeam` service and the `bytebeam` helper command.

At the end it prints the dashboard address and the **first password, shown only once.** Write it
down, sign in, and change it under **Settings > Dashboard password**.

> The installer replaces nginx's default site and listens on ports 80, 443 and 1883. Use a Pi
> that is not already serving websites on those ports.

## 3. Trust the certificate (once per phone or computer)

The dashboard uses HTTPS with a certificate authority created on your Pi. Browsers only allow the
microphone (voice control) and installing the dashboard as an app on trusted HTTPS, so install the
certificate on each device you use:

Download it from **http://bytebeam.local/ca.crt** (plain `http`), then:

- **iPhone / iPad:** open the link in Safari > *Allow* > Settings > *Profile Downloaded* >
  Install. Then Settings > General > About > Certificate Trust Settings > switch on
  *ByteBeam local CA*.
- **Android:** Settings > Security > More security settings > Encryption & credentials >
  Install a certificate > *CA certificate* > pick `bytebeam-ca.crt`. (Menu names vary by maker;
  search settings for "CA certificate".)
- **Windows:** double-click the file > Install Certificate > *Local Machine* > *Place all
  certificates in the following store* > *Trusted Root Certification Authorities*.
- **macOS:** double-click to open Keychain Access, find *ByteBeam local CA*, open it and set
  *When using this certificate* to *Always Trust*.

Then open **https://bytebeam.local**. There should be no warning. To check you trusted the right
certificate, compare its SHA-256 fingerprint with the one the Pi reports:

```bash
sudo openssl x509 -in ~/bytebeam/server/data/tls/ca.crt -noout -fingerprint -sha256
```

## 4. Give the Pi a fixed address (recommended)

Controllers find the Pi by name (`bytebeam`), and the certificate covers the Pi's name and the IP
addresses it had during install. In your router, reserve the Pi's current IP address (often called
*DHCP reservation* or *static lease*). If the IP changes later, renew the certificate:

```bash
cd ~/bytebeam && sudo RENEW_CERT=1 ./scripts/install.sh
```

## Everyday commands

| Command | What it does |
|---|---|
| `bytebeam status` | Service states and controller health |
| `bytebeam logs` | Follow the gateway log |
| `sudo bytebeam add-controller NAME` | Create a login for a new ESP32 and print its config lines |
| `sudo bytebeam controllers` | List controller logins |
| `sudo bytebeam remove-controller NAME` | Revoke a controller's login |
| `sudo bytebeam reset-password` | New dashboard password (signs everyone out) |
| `sudo bytebeam backup` | Archive the database, keys and certificates (keep it private) |
| `sudo bytebeam homebridge-config` | Print Homebridge accessories for all devices |
| `sudo bytebeam update` | `git pull` and re-run the installer |

## Troubleshooting

- **`bytebeam.local` does not resolve:** use the IP address the installer printed. Some Android
  versions and Windows networks don't support `.local` names.
- **Dashboard says controllers unavailable:** `bytebeam status`, then check the ESP32's serial
  log ([controller guide](setup-controller.md#troubleshooting)). `journalctl -u mosquitto`
  shows rejected logins.
- **Forgot the password:** `sudo bytebeam reset-password`.
- **Gateway won't start:** `journalctl -u bytebeam -n 50`. A message about a missing vault key
  means `server/data/vault.key` was deleted while saved API keys exist; restore it from a backup.
- **Moving to a new SD card:** restore the `server/data` folder from `sudo bytebeam backup`
  into a fresh clone, then run the installer.
