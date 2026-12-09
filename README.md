# esphome-daikin-x50a

ESPHome external component that controls Daikin air conditioners through the **X50A** connector, using the serial protocol found on larger and ducted units (e.g. Sky Air FBQ‑C). It gives Home Assistant a climate entity plus optional temperature, fan speed and model sensors, with no cloud and no Daikin Wi‑Fi adapter.

Units with an **S21** port are not covered here; use [esphome-daikin-s21](https://github.com/asund/esphome-daikin-s21) for those.

## Status

Tested on a **Daikin FBQ71C7VEB** (ducted, Sky Air) with an ESP32-C3.

Verified on that unit: power on/off, all modes (auto, cool, heat, dry, fan only), setpoint, fan speed (auto, low, medium, high), temperature sensors.

Other units may map fan speeds differently or round the setpoint to 1 °C. Check the DEBUG log (see [Troubleshooting](#troubleshooting)) and open an issue if your unit behaves differently.

Other units listed as working over X50A in the [Faikout compatibility list](https://codeberg.org/RevK/ESP32-Faikout/wiki/List-of-confirmed-working-air-con-units) (FBQ, FDYQ, FDXM, FFA, ADEA, FVQ, …) should work, but are untested with this component.

## Hardware

> ⚠ **Switch off the unit's mains power before opening the electrical box.** Some connectors on Daikin boards carry dangerous voltages.

- **X50A**: data (TX, RX, GND). Only a **white** X50A port works; on some FBQ/FDYQ boards the **blue** X50A is inactive.
- **X35A**: power for the ESP. Feed it through a buck converter down to 5 V or 3.3 V.
- Check the pinout and voltages with a multimeter before connecting anything. The [Faikout wiring guide](https://codeberg.org/RevK/ESP32-Faikout/wiki) documents the X50A/X35A cables ("Type C" / "Type F").
- ESP32 GPIOs are 3.3 V only. If the unit's TX/RX run at 5 V, add a level shifter.

Any ESP32 with a free hardware UART works (ESP32, S3, C3). On S3/C3, send the logger to `USB_SERIAL_JTAG` so the UART stays free. ESP8266 is not recommended.

## Installation

```yaml
external_components:
  - source: github://edo2313/esphome-daikin-x50a@v1.0.1
    components: [daikin_x50a]

uart:
  id: x50a_uart
  tx_pin: GPIO4        # to the unit's RX
  rx_pin: GPIO5        # from the unit's TX
  baud_rate: 9600
  parity: EVEN
  stop_bits: 1
  data_bits: 8
  rx_buffer_size: 256

climate:
  - platform: daikin_x50a
    name: "Daikin"
    uart_id: x50a_uart
```

Use `@main` instead of a tag to follow the latest, untested changes. A complete configuration is in [`daikin_x50a_example.yaml`](daikin_x50a_example.yaml).

## Configuration

All [climate](https://esphome.io/components/climate/) options are supported, plus:

| Option | Default | Description |
|---|---|---|
| `uart_id` | required | UART bus, must be 9600 baud, 8E1 (checked at validation) |
| `update_interval` | `5s` | Poll interval |
| `read_only` | `false` | Only read the unit's state, never send changes. Recommended for the first test |
| `inlet_temperature` | none | Optional [sensor](https://esphome.io/components/sensor/): return air temperature |
| `room_temperature` | none | Optional sensor: room temperature (0 on units without a remote sensor) |
| `liquid_temperature` | none | Optional sensor: liquid line temperature |
| `fan_rpm` | none | Optional sensor: indoor fan speed in RPM |
| `model` | none | Optional [text sensor](https://esphome.io/components/text_sensor/): model string reported by the unit |

The climate entity shows the room temperature, or the inlet temperature when the room sensor reads 0.

Supported modes: off, heat/cool (auto), cool, heat, fan only, dry. Fan modes: auto, low, medium, high.

## Troubleshooting

Set `logger: level: DEBUG` to log every frame:

```
[D][daikin_x50a]: TX 06.CA.17.01.00...
[D][daikin_x50a]: RX 06.CA.17.01.06...
[D][daikin_x50a]: 0xCA: power=1 mode=2 heating=0 fan=3 slave=0
```

- **`Loopback detected`**: the ESP receives its own frames. Check the TX/RX wiring and that the unit is powered.
- **`reply timeout`**: no answer from the unit. Check the X50A colour (white only), wiring, ground and logic levels.
- **Commands ignored right after power-up**: the unit may still be booting. Wait a minute and try again.
- **Wrong fan speed or mode shown**: change the setting from the wired remote, note the `fan=` / `mode=` values in the `0xCA:` line, and open an issue with them.

## Protocol

9600 baud, 8E1, request/response with the ESP as master. Every frame is:

```
06 <cmd> <total length> 01 <00 tx | 06 rx> <payload…> <~sum of previous bytes>
```

| Cmd | Use |
|---|---|
| `AA` | Init (payload `01`), sent once at startup |
| `BA` | Model name |
| `BB` | Sent at startup, reply unused |
| `BD` | Temperatures (int16 little endian / 128 °C) |
| `BE` | Fan RPM, flap, antifreeze |
| `CA` | Power, mode, setpoint (all-zero payload = read only) |
| `CB` | Fan speed (all-zero payload = read only) |

## Credits

The X50A protocol was reverse engineered by the [Faikout project](https://codeberg.org/RevK/ESP32-Faikout) (RevK and contributors) and its [ESP8266 port](https://github.com/Sonic-Amiga/ESP8266-Faikin). This component is an independent implementation based on that protocol description.

## License

[GPL-3.0-or-later](LICENSE).

Daikin is a trademark of Daikin Industries, Ltd. This project is not affiliated with or endorsed by Daikin.
