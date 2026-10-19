# Hardware guide

This guide covers the parts, the low-voltage wiring between the ESP32 and the relay board, how
to use any number of channels, and the mains side.

## Parts list

| # | Part | Why | Notes |
|---|---|---|---|
| 1 | Raspberry Pi 3B, 3B+, 4 or 5 | Runs the dashboard, assistant and MQTT broker | 1 GB RAM is enough. Use the official power supply. |
| 1 | microSD card, 16 GB or more | Pi operating system | A2 / "high endurance" cards last longer. |
| 1 per board | ESP32 DevKit V1 (ESP-WROOM-32, 30 pins) | Drives the relays over Wi-Fi | 2.4 GHz Wi-Fi only. Make sure the USB cable carries data. |
| 1 per ESP32 | Relay module, 1–8 channels | Switches the loads | 5 V coils, opto-isolated inputs, "SRD-05VDC-SL-C" relays, ideally with a JD-VCC jumper. |
| 1 per ESP32 | 5 V USB power supply, 2 A | Powers the ESP32 and up to 4 relay coils | Weak supplies cause random resets ("BROWNOUT" in the serial log). |
| as needed | Separate 5 V supply | Relay coils when using more than 4 channels | Join its GND to the ESP32 GND. |
| ~10 | Female-female jumper wires | ESP32 ↔ relay board | |
| per load | Fuse holder + fuse, mains-rated wire, terminal blocks, cable glands | Mains side | See [Mains side](#mains-side). |
| per board | Enclosure (plastic, flame-retardant) | Keeps fingers away from mains | Leave room so wires are not under strain. |

## Choosing pins

Not every ESP32 pin can drive a relay. Some decide how the chip boots, some are input-only, two
are the USB serial port. The pin map shows the safe pins and the recommended order:

![ESP32 pin map](images/esp32-pin-map.svg)

List the pins in `RELAY_PINS` in `config.h`, channel 1 first:

| Channels | `RELAY_PINS` |
|---|---|
| 1 | `{32}` |
| 2 | `{32, 33}` |
| 4 | `{32, 33, 25, 26}` |
| 8 | `{32, 33, 25, 26, 27, 13, 23, 22}` |
| 14 (maximum) | `{32, 33, 25, 26, 27, 13, 23, 22, 21, 19, 18, 17, 16, 4}` |

You can list fewer pins than your board has channels (unused inputs stay off) or use any of the
safe pins in a different order. Need more than 14 relays? Add another ESP32 with its own name;
the Pi handles any number of controllers.

## Low-voltage wiring (do this first)

![ESP32 to relay module wiring](images/wiring-esp32-relay.svg)

1. **Unplug everything.** Do this part with no mains connected at all.
2. **Signals:** connect each pin from `RELAY_PINS` to the matching `IN` pin: first pin to `IN1`,
   second to `IN2`, and so on.
3. **Ground:** ESP32 `GND` to the relay board `GND`.
4. **Power, boards with a JD-VCC jumper (recommended):** remove the jumper. Connect `3V3` to
   `VCC` (powers the input side) and `VIN` to `JD-VCC` (5 V for the relay coils). The inputs then
   see the same 3.3 V the ESP32 outputs, so relays switch on and off cleanly.
5. **Power, boards without the jumper:** connect `VIN` to `VCC`.
6. Plug the ESP32 into its USB supply, flash it ([controller guide](setup-controller.md)) and
   switch each relay from the dashboard. Listen for the click and watch its LED.

**Relay on when it should be off?** Your board is active-high: set `RELAY_ACTIVE_LOW false`.
**One relay does nothing?** Check that wire first, then swap two inputs to see whether the
problem follows the wire or the relay.

### Power budget

Each relay coil draws about 70 mA at 5 V and the ESP32 up to 250 mA during Wi-Fi bursts.

| Relays | Supply |
|---|---|
| 1–4 | One 5 V / 2 A USB supply for the ESP32; coils fed from `VIN`. |
| 5–14 | ESP32 on USB as before; coils from a separate 5 V supply into `JD-VCC`, its GND joined to the ESP32 GND. |

The ESP32 prints `BROWNOUT` after boot when its supply sagged. That always means "more power".

## Mains side

> **Danger.** Mains voltage (110–240 V AC) can kill and can start fires. Switch off the breaker
> before touching any wiring, and check it is dead. If you are not qualified to wire mains
> circuits where you live, have an electrician do this part. Practise with a low-voltage lamp
> (for example a 12 V LED strip) first.

![Mains wiring for one relay channel](images/wiring-mains.svg)

For every channel:

- The relay interrupts the **live (L)** wire only: supply live → fuse → `COM`, then `NO` → the
  appliance. Neutral and earth run straight from the supply to the appliance.
- Use `NO` (normally open), so the appliance is off whenever the relay or ESP32 is unpowered.
- Fuse each load. Stay well below the relay's printed rating (usually 10 A at 250 V AC): about
  5 A for lamps and small fans. Motors, compressors, heaters and anything bigger should switch a
  **contactor** rated for the load, with the relay driving only the contactor's coil.
- Keep mains and low-voltage wires apart, put everything in an enclosure, and use cable glands so
  no wire can be pulled out of a terminal.
- Some cheap boards have very little clearance between mains tracks and the low-voltage side.
  Never touch the board while mains is connected.

### After a power cut

`RESTORE_ON_BOOT true` (the default) brings each relay back to its last state when power returns.
Set it to `false` for any controller driving something that must not switch on unattended. The
Pi also re-applies schedules that should have run while it was off (switch-off schedules up to a
day late, switch-on schedules only within five minutes).

## Enclosure checklist

- [ ] Low-voltage wiring tested with nothing on the mains side.
- [ ] Breaker off and verified dead before connecting mains.
- [ ] Live switched through `COM`/`NO`; neutral and earth not through the relay.
- [ ] A fuse per load; wire gauge suitable for the load.
- [ ] Every terminal screw tight; no stray strands; strain relief on every cable.
- [ ] Lid closed before the breaker goes back on.
