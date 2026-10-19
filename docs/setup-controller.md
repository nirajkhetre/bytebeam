# ESP32 controller setup

About 15 minutes per controller. Do the [low-voltage wiring](hardware.md#low-voltage-wiring-do-this-first)
first, with nothing connected to mains.

## 1. Create the controller's login on the Pi

Pick a name: lowercase letters, digits and dashes, such as `living-room` or `garage`.

```bash
sudo bytebeam add-controller living-room
```

It prints three lines for `config.h`:

```c
#define NODE_NAME       "living-room"
#define MQTT_HOST       "bytebeam"
#define MQTT_PASSWORD   "…"
```

## 2. Install the Arduino tools (once)

1. Install the [Arduino IDE 2](https://www.arduino.cc/en/software).
2. **Boards:** File > Preferences > *Additional boards manager URLs*, add
   `https://espressif.github.io/arduino-esp32/package_esp32_index.json`. Then Tools > Board >
   Boards Manager, search **esp32** and install *esp32 by Espressif Systems* (3.x).
3. **Libraries:** Tools > Manage Libraries, install **ArduinoJson** (by Benoit Blanchon, 7.x) and
   **PubSubClient** (by Nick O'Leary).

Prefer the command line? With [arduino-cli](https://arduino.github.io/arduino-cli/):

```bash
arduino-cli core install esp32:esp32 --additional-urls https://espressif.github.io/arduino-esp32/package_esp32_index.json
arduino-cli lib install ArduinoJson PubSubClient
```

## 3. Configure

In `firmware/bytebeam_controller/`, copy `config.example.h` to `config.h` and fill it in:

| Setting | Meaning |
|---|---|
| `WIFI_SSID`, `WIFI_PASSWORD` | Your 2.4 GHz Wi-Fi. |
| `NODE_NAME`, `MQTT_HOST`, `MQTT_PASSWORD` | The three lines from step 1. `MQTT_HOST` can also be the Pi's IP address. |
| `OTA_PASSWORD` | Any password; protects wireless firmware updates. |
| `RELAY_PINS` | One GPIO per relay channel, channel 1 first. See the [pin table](hardware.md#choosing-pins). |
| `RELAY_ACTIVE_LOW` | `true` for most opto-isolated boards. Flip it if relays are inverted. |
| `RESTORE_ON_BOOT` | Restore each relay after a power cut (`true`) or start all off (`false`). |
| `STATIC_IP` … | Optional fixed address. Leave commented to use DHCP. |

`config.h` is git-ignored, so your passwords never end up in a commit.

## 4. Flash

1. Connect the ESP32 by USB.
2. Open `firmware/bytebeam_controller/bytebeam_controller.ino` in the Arduino IDE.
3. Tools > Board > esp32 > **DOIT ESP32 DEVKIT V1** (or your board). Tools > Port > the USB port.
4. Click **Upload**. If it waits at `Connecting…`, hold the **BOOT** button until it starts.
5. Open the Serial Monitor at **115200** baud. You should see:

```
[boot] ByteBeam fw 3.0.0, node living-room, 4 channels, reset: power-on
[wifi] connected, IP 192.168.1.42
[mqtt] connected to 192.168.1.10 as living-room
```

Within a few seconds the relays appear on the dashboard, named `Relay 5`, `Relay 6`… Rename them,
give them rooms and icons with the pencil button.

Command line equivalent:

```bash
arduino-cli compile --fqbn esp32:esp32:esp32doit-devkit-v1 firmware/bytebeam_controller
arduino-cli upload  --fqbn esp32:esp32:esp32doit-devkit-v1 -p /dev/ttyUSB0 firmware/bytebeam_controller
```

## Wireless updates

Once a controller is running, later updates don't need USB: in the Arduino IDE choose the
network port named after `NODE_NAME` under Tools > Port, then Upload and enter `OTA_PASSWORD`.
If relays are connected, they briefly go off while the ESP32 restarts, then return to their last
state when `RESTORE_ON_BOOT` is `true`.

## Changing the number of channels

Edit `RELAY_PINS`, upload again. The Pi adds the new channels as devices automatically. If you
remove channels, delete their devices' schedules first; the leftover devices just show as
unavailable.

## Troubleshooting

| Serial log | Meaning and fix |
|---|---|
| `[wifi] down for …` | Wrong Wi-Fi name/password, a 5 GHz-only network, or weak signal. |
| `[mqtt] cannot resolve bytebeam` | The Pi's name isn't found. Put the Pi's IP address in `MQTT_HOST`. |
| `[mqtt] connect … failed, rc=5` or `rc=4` | Wrong `NODE_NAME` or `MQTT_PASSWORD`. Run `add-controller` again and copy the new password. |
| `[mqtt] connect … failed, rc=-2` | The Pi is unreachable on port 1883. Check it is on the same network and `bytebeam status`. |
| `reset: BROWNOUT` | The power supply is too weak. See the [power budget](hardware.md#power-budget). |
| Relay clicks at boot | That GPIO is a strapping pin or pulses at boot. Use the pins from the pin map. |

## MQTT protocol (for your own devices)

Anything that speaks this protocol can be a ByteBeam controller: another microcontroller,
a Tasmota rule, or a script. Topics are under `bytebeam/<NODE_NAME>/`:

| Topic | Direction | Payload |
|---|---|---|
| `status` | controller → Pi, retained | `online`; set `offline` as the MQTT last will |
| `info` | controller → Pi, retained | JSON with at least `"channels": N`; also `fw`, `ip`, `rssi` |
| `<ch>/state` | controller → Pi, retained | `1` or `0`, channel numbers start at 1 |
| `<ch>/set` | Pi → controller | `1` or `0`; always answer with `<ch>/state`, even if nothing changed |

The Pi counts a command as done only when the matching `state` arrives within three seconds.
