# Open-source ESP32 Daikin Floor Heating Controller (Ctrl4Dkn)

> ⚠️ **WARNING: USE AT YOUR OWN RISK**
>
> This project is provided "as-is" and is to be used entirely at your own risk! The controller switches valves of your floor heating system and inputs of your Daikin heat pump. A wiring or configuration error may damage your floor heating, your heat pump or your house (eg. through overheating or water damage). Only build, install and service it if you understand what you are doing.
>
> - The relays may switch mains-powered (110/230 V) valve actuators, which involves voltages that may be lethal. Only wire those if you are qualified to work on mains equipment, and always disconnect the mains before working on the wiring. Low-voltage (eg. 24 V) actuators need their own suitable (safety) transformer.
> - The Daikin zone and preferential kWh rate inputs (X2M, X5M) are low-voltage, potential-free contact inputs. Never connect any (mains or actuator) voltage to them, and keep their wiring separated from mains wiring on the relay board.
> - The software floor protection (`lwtmax`) is not a substitute for a hardware over-temperature protection (eg. a clixon or safety thermostat on the floor heating supply that switches off the floor heating pump). Always keep or install one!
> - Changing the Daikin's wiring or installer settings may void its warranty and, depending on your country, may need to be performed by a qualified installer.

This project is a firmware solution to control a floor heating (/cooling) system together with a Daikin Altherma (hybrid) heat pump. Ctrl4Dkn sits between the heat pump and the floor heating system: it switches the floor heating zone valve, up to four room valves and the Daikin primary/secondary zone heating/cooling on/off inputs. It protects the floor heating against too high leaving water temperatures, and the compressor against short cycling and frequent zone switching.

The Daikin state (heating/cooling on, compressor, circulation pump, defrost, room and leaving water temperatures, ...) is read from a [P1P2MQTT](https://github.com/Arnold-n/P1P2Serial) bridge through **MQTT**. Ctrl4Dkn itself is controlled through MQTT as well, targeted to be used with **Home Assistant** (auto-discovery). The firmware was designed for a **LilyGO T-Relay-8 ESP32** board, but may also work on eg. other ESP32 boards with relays, with some adjustments: you may need to modify platformio.ini and the GPIO definitions in [include/system.h](include/system.h) for your specific board.

## Features

- Home Assistant (MQTT) support with auto-discovery
- Primary zone (floor heating) valve, up to four room valves and the Daikin primary/secondary zone heating/cooling on/off inputs
- Rooms and zones controlled through MQTT (eg. a Home Assistant thermostat or automation) and/or optional wired thermostat contacts
- Floor protection: all floor heating valves are closed when the leaving water temperature is too high (configurable `lwtmax`), or when an optional hardware max. temperature input triggers
- Primary zone priority, with a valve close delay before switching to the secondary zone and a leaving water cool down delay before opening the primary zone valve again
- Optional low temperature (floor heating safe) secondary zone
- Short cycle prevention: a zone is temporarily disabled when compressor short cycling is detected
- Secondary zone switching with compressor protection (min. compressor on/off times)
- Heating and cooling support
- Network watchdog: when no P1P2MQTT data has been received for a while (eg. when the network fails), the Daikin zone inputs are switched off instead of controlling the Daikin on stale data. This behaviour can be configured with the `netwdt` and `netwdr` commands
- Configuration via USB serial connection or network terminal connection (port 8000), settings stored in EEPROM
- OTA updates (via PlatformIO)

## Requirements

- A LilyGO T-Relay-8 ESP32 board (or another ESP32 board with relays, see [Hardware Assembly Hints](#hardware-assembly-hints)).
- A Daikin Altherma (hybrid) heat pump with a P1P2MQTT bridge (firmware v0.9.45 or newer; for older bridges see [Build-time configuration](#build-time-configuration)).
- An MQTT broker (eg. Mosquitto), reachable by both the P1P2MQTT bridge and Ctrl4Dkn.
- Optional: Home Assistant with the MQTT integration.
- [PlatformIO](https://platformio.org/) (CLI or the VS Code extension) to build and flash the firmware.

## Hardware Assembly Hints

The pin assignment is set in [include/system.h](include/system.h). The defaults are for the LilyGO T-Relay-8 ESP32 board (relays K1-K8):

| Relay | GPIO | Function | Default |
|-------|------|----------|---------|
| K1 | 33 | Daikin preferential kWh rate input (X5M 3/4), "gas only" (low voltage) | disabled |
| K2 | 32 | Room 4 valve | disabled |
| K3 | 13 | Room 3 valve | enabled |
| K4 | 12 | Room 2 valve | enabled |
| K5 | 21 | Room 1 valve | enabled |
| K6 | 19 | Primary zone (floor heating) valve | enabled |
| K7 | 18 | Daikin secondary zone heating/cooling on/off input (X2M 1a+4) | enabled |
| K8 | 5 | Daikin primary zone heating/cooling on/off input (X2M 1+4), only when the Daikin is configured to use it instead of its wall unit (see below) | enabled |

Optional inputs (all active low, with internal pull-up, disabled by default):

| GPIO | Function |
|------|----------|
| 22 | Secondary zone enable (thermostat contact) |
| 23, 26, 27, 34 | Room 1-4 enable (thermostat contacts) |
| 14 | Hardware max. temperature sensor (eg. a clixon on the floor heating supply) |

1. **Valve actuators** (eg. thermal actuators) can be mains-powered (110 V or 230 V) or low-voltage (eg. 24 V), depending on what you use. The relays only switch the actuator supply; make sure the relay board is rated for it, and keep mains and low-voltage wiring separated.
2. **Valve polarity**: each valve has a `..._VALVE_POLARITY` setting: `1` for a normally closed valve, `0` for a normally open valve. The firmware takes this into account when switching the relay. When idle (Daikin not active or controller disabled) all valve relays are de-energized, so the valves are in their normal (unpowered) position.
3. **Wired thermostats are optional.** Rooms and the secondary zone can be controlled entirely through MQTT, eg. by a Home Assistant thermostat or automation that sets `room_N_enable` / `zone_secondary_enable` (see [Controls](#controls)). When both are used, a valve or zone opens when either one requests heat. Room valves are optional too: comment out the relays of rooms you don't use.
4. **Primary zone (Daikin configuration)**: by default the Daikin's own wall unit controls the primary zone. When the Daikin is configured to use the primary zone heating/cooling on/off input (X2M 1+4) instead, Ctrl4Dkn switches primary zone heating/cooling on and off through K8. Otherwise X2M 1+4 isn't used and K8 can be left unconnected. See the installer manual of your Daikin unit.
5. **Secondary zone (Daikin configuration)**, if used: Ctrl4Dkn switches secondary zone heating/cooling on and off through K7 on the secondary zone on/off input (X2M 1a+4). Using a secondary zone requires changing a setting on the Daikin (enabling the second zone in its installer settings). Otherwise the Daikin ignores X2M 1a+4 and the secondary zone never heats or cools. There's no wall unit option for the secondary zone. The secondary zone normally uses a higher water temperature (eg. for radiators); if it uses a low (floor heating safe) temperature range instead, enable `lowtempsec` (see [Control](#control)).
6. The onboard status LED (GPIO 25) blinks (1 s on / 1 s off) when WiFi and MQTT are connected, and is on steadily when either is not.

## Build-time configuration

Most settings are set at runtime through the terminal (and stored in EEPROM), but some are compile-time
options:

[include/system.h](include/system.h):

- GPIO pins and valve polarity (see [Hardware Assembly Hints](#hardware-assembly-hints)). Comment out a relay or input that isn't used.
- `TERMINAL_PASSWORD`: uncomment to require a password on the network terminal (the serial terminal never
  asks for one).
- `SOCKET_SERVER_PORT`: network terminal port (default 8000). Comment out to disable the network terminal.
- `DEFAULT_HOST_NAME`: hostname used until one is set with the `hostname` command (default `Ctrl4Dkn`).
- `MQTT_P1P2_OLD_BRIDGE`: uncomment when your P1P2MQTT bridge runs firmware older than v0.9.45.
- `WIFI_DEBUG` / `MQTT_DEBUG`: extra debug output on the terminal.

[include/MqttTopics.h](include/MqttTopics.h):

- `MQTT_P1P2_HOST_ID`: the P1P2MQTT bridge ID in its topics (default `P1P2MQTT/bridge0`). Change it if your
  bridge publishes under a different ID.

## First Time Use

1. Flash the ESP32 firmware using PlatformIO. The initial flash needs to be performed using the USB serial connection, with the `usb-esp32` PlatformIO-environment: `pio run -e usb-esp32 -t upload`. You may need to customize `platform` and `board` in your `platformio.ini` for your specific ESP32 board first.
2. After the initial flash, future firmware updates can be done over-the-air (OTA) with the `ota-esp32` PlatformIO-environment: `pio run -e ota-esp32 -t upload`. Note that you *may* need to substitute the controller's IP address (or new hostname) for `ctrl4dkn.local` in `upload_port` of the `ota-esp32` environment in case mDNS is not available in your network (or it's failing somehow), or when you changed the hostname.
3. Connect to the microcontroller's terminal interface, either via the USB connection (115200 baud, eg. `pio device monitor`) or a socket connection to the device's IP at port 8000 (eg. `nc ctrl4dkn.local 8000`), using a terminal program (eg. PuTTY). The network terminal is plain-text and also gives access to the stored WiFi and MQTT credentials, so only use it on a network you trust (or set `TERMINAL_PASSWORD`, see [Build-time configuration](#build-time-configuration)).
4. In the command terminal, `help` (+ `Enter`) will show all available commands with their descriptions. Initially, these operations must be performed:
   - Reset all controller settings to default with the `factoryreset`-command.
   - Set your WiFi network SSID with the `ssid`-command, providing the name of your network as an argument.
   - Set your WiFi network password with the `pass`-command, providing your network's security password as an argument.
   - Use DHCP with `ipaddr dhcp`, or set a static IP address with eg. `ipaddr 192.168.1.50` and `netmask 255.255.255.0`.
   - Set your MQTT server IP with the `serverip`-command, providing the server IP as an argument.
   - Set your MQTT server username with the `mqttuser`-command. You may provide a zero-length value when your server requires no username.
   - Set your MQTT server password with the `mqttpass`-command. You may provide a zero-length value when your server requires no password.
   - Apply the network settings with the `restartnet`-command.
5. Check the result with `info` (settings) and `status` (connection and controller state).

> **Notes**
>
> - Only change other (expert) settings when you understand what they do!
> - To change the hostname (also used as MQTT client ID, topic prefix and OTA/mDNS name), use `hostname <name>` and `reboot`.
> - All settings are stored in EEPROM and kept over reboots and firmware updates.
> - Check the [Daikin configuration](#hardware-assembly-hints) (primary/secondary zone inputs) before putting the controller into use.

## Terminal commands

Commands are case insensitive. Each command replies with `OK` or an error. `help` shows the normal
commands, `exhelp` the expert commands. `!` repeats the previous command.

### General

| Command | Description |
|---------|-------------|
| `help` / `?` | Show help |
| `exhelp` | Show expert help |
| `ver` | Show device version |
| `fw` | Show firmware version (number only) |
| `info` | Show settings |
| `status` | Show connection and controller state |
| `uptime` | Show uptime |
| `echo on\|off` | Terminal local echo |
| `reset` | Reset the controller (clears short cycle history, restarts the secondary zone switching, reloads settings) |
| `reboot` | Reboot the ESP32 |
| `factoryreset` | Reset all controller settings to their defaults (network settings are kept) |

### Network and MQTT

| Command | Description |
|---------|-------------|
| `hostname <h>` | Hostname (requires reboot) |
| `ssid <s>` | WiFi SSID |
| `pass <w>` | WiFi password |
| `ipaddr <ip>\|dhcp` | Device IP address, or `dhcp` |
| `netmask <mask>` | Device IP netmask |
| `serverip <ip>` | MQTT broker IP address |
| `mqttuser <u>` | MQTT user (may be empty) |
| `mqttpass <p>` | MQTT password (may be empty) |
| `mqttinterval <s>` | MQTT update interval: 1-254 s (default 10) |
| `restartnet` | Restart the network (after changing WiFi/IP settings) |
| `netwdt <s>\|off` | Network watchdog timeout: min. 60 s, `0`/`off` = disabled (default 900) |
| `netwdr <s>` | Network watchdog recovery time: min. 60 s (default 900) |

### Control

| Command | Description |
|---------|-------------|
| `lowtempsec 0\|1` | Secondary zone uses a low (floor heating safe) water temperature range (default 0) |
| `scprevent 0\|1` | Short cycle prevention: disable a zone when short cycling is detected (default 1) |

### Expert settings

| Command | Description | Range | Default |
|---------|-------------|-------|---------|
| `lwtmax <t>\|off` | Max. leaving water temperature (floor protection), °C | 25-65, `0`/`off` = disabled | 45 |
| `floordelay <s>` | Floor protection release delay, seconds | min. 1 | 300 |
| `valvedelay <s>` | Primary zone valve close delay (before switching to the secondary zone), seconds | min. 1 | 180 |
| `lwtcooldown <s>` | Leaving water cool down delay (before opening the primary zone valve again), seconds | min. 1 | 300 |
| `scsmallwin <m>` | Short cycle small window, minutes | 1-1440 | 15 |
| `scsmallcount <n>` | Short cycles allowed in the small window | 1-5 | 2 |
| `sclargewin <m>` | Short cycle large window, minutes | 1-1440 | 60 |
| `sclargecount <n>` | Short cycles allowed in the large window | 1-5 | 4 |
| `screcovery <m>` | Short cycle recovery time (zone disabled), minutes | 1-1000 | 30 |
| `secminoff <m>` | Secondary zone min. compressor/relay off time before switching on, minutes | 5-240 | 63 |
| `secminon <m>` | Secondary zone min. relay and compressor on time before switching off, minutes | 5-240 | 63 |
| `secstart <m>` | Secondary zone max. compressor start time after the Daikin secondary relay switched on, minutes | 1-60 | 5 |

## MQTT and Home Assistant

Ctrl4Dkn publishes Home Assistant discovery configs (`homeassistant/<type>/<host>/<item>/config`) when it
connects to the broker, so all entities appear automatically under one device. It republishes its states
when Home Assistant restarts (`homeassistant/status` = `online`).

Topics (`<host>` is the hostname, default `Ctrl4Dkn`):

- `<host>/<item>`: state
- `<host>/<item>/set`: command (Home Assistant publishes these retained, so controls are restored after a
  reboot of the controller)
- `<host>/status`: availability, `online` / `offline` (last will)

### Controls

Switches take `1` / `0` (an empty payload resets to the default):

| Item | Description | Default |
|------|-------------|---------|
| `controller_enable` | Controller on/off. Off: valves idle, Daikin zone inputs off | on |
| `zone_primary_enable` | Primary zone (floor heating) requests heat (eg. from a Home Assistant thermostat) | off |
| `zone_secondary_enable` | **Select**: `on`, `off` or `hold`. Secondary zone requests heat; `hold` (or any other value) keeps the current state. Fed through the secondary zone switching logic (see below). The optional thermostat input (GPIO 22) also switches the zone on, bypassing the switching logic | hold (zone off) |
| `zone_secondary_force` | Force secondary zone heating (closes the primary zone valve) | off |
| `valve_primary_close_force` | Force the primary zone valve closed | off |
| `daikin_disable` | Never enable the Daikin zone inputs | off |
| `room_1_enable` ... `room_4_enable` | Open the room valve (only for configured rooms), eg. from a Home Assistant thermostat. The optional thermostat input also opens it | off |
| `gas_only` | Daikin preferential kWh rate input (only when K1 is configured) | off |

### Sensors

| Item | Description |
|------|-------------|
| `valve_zone_primary_open` | Primary zone valve open |
| `valve_room_1_open` ... `valve_room_4_open` | Room valve open |
| `daikin_primary_enabled` | Daikin primary zone input on |
| `daikin_secondary_enabled` | Daikin secondary zone input on |
| `zone_secondary_allowed` | Secondary zone allowed by the switching logic |
| `leaving_water_too_high` | Floor protection active |
| `short_cycle_zone_primary_detected` | Primary zone short cycling detected (recovery active) |
| `short_cycle_zone_secondary_detected` | Secondary zone short cycling detected (recovery active) |
| `temperature_room_averaged` | Primary zone room temperature, averaged over 30 minutes |

Diagnostic sensors: firmware version, uptime, WiFi SSID/RSSI/channel/connected time, MAC and IP address,
netmask, and all settings from the terminal.

### P1P2MQTT topics used

Ctrl4Dkn subscribes to these topics under `P1P2/P/<MQTT_P1P2_HOST_ID>/`:

| Topic | Used for |
|-------|----------|
| `S/0/Altherma_On` | Daikin on |
| `S/1/Climate_Heating`, `S/1/Climate_Cooling` | Heating / cooling mode |
| `S/1/Circulation_Pump` | Daikin active |
| `S/1/Compressor`, `S/1/Defrost_Active` | Short cycle detection, secondary zone switching |
| `S/1/Valve_Zone_Main` | Daikin main zone valve |
| `T/1/Temperature_Room`, `S/0/Room_Heating_Setpoint` | Primary zone room temperature / set point |
| `T/1/Temperature_R2T_Leaving_Water` | Floor protection |
| `M/9/Date_Time_Daikin` | Network watchdog (bridge alive) |

## How the control works

The control loop runs every second.

### Heating

- When only the **primary zone** requests heat, the primary zone valve is open and the Daikin primary zone
  input is on.
- When the **secondary zone** requests heat and the primary zone doesn't, the primary zone valve is closed
  first. After the valve close delay (`valvedelay`) the Daikin secondary zone input is switched on. The
  primary zone has priority: when it requests heat again, the controller switches back to the primary
  zone and waits for the leaving water to cool down (`lwtcooldown`) before opening the primary zone valve.
- **Low temperature secondary zone** (`lowtempsec 1`): the secondary zone water temperature is safe for floor
  heating, so the room valves may stay open while the secondary zone heats and no cool down delay is used.
  Otherwise, room valves are closed while the (high temperature) secondary zone is active.
- **Room valves** open when requested through MQTT (`room_N_enable`) or through their (optional) wired
  thermostat input; either one is enough.
- When the Daikin is not heating or cooling, both Daikin zone inputs are off.

### Cooling

In cooling mode the state machine is bypassed: the primary zone input follows `zone_primary_enable` (unless
the primary valve is forced closed), and the secondary zone input is used when the primary zone isn't.

### Floor protection

When the leaving water temperature exceeds `lwtmax` (or the hardware max. temperature input triggers), all
floor heating valves are closed. If the primary zone valve is open at that moment, the Daikin zone inputs
are switched off as well. Protection is released when the temperature has dropped 3 °C below `lwtmax` for
`floordelay` seconds.

### Short cycle prevention

Compressor (or defrost) stops are counted per zone. When there are more than `scsmallcount` stops within
`scsmallwin` minutes, or more than `sclargecount` within `sclargewin` minutes, short cycling is detected and,
with `scprevent 1`, that zone is disabled for `screcovery` minutes.

### Secondary zone switching (compressor protection)

`zone_secondary_enable` doesn't switch the secondary zone directly; it goes through a state machine that
protects the compressor against frequent zone switching:

- Switching **on** (`on`) is allowed right away after a (re)start. After the zone was switched off, it is
  only allowed again once either the compressor or the Daikin secondary zone input has been off for at
  least `secminoff` minutes.
- Switching **off** (`off`) is allowed right away when the compressor is off, or when the Daikin secondary
  zone input is off (eg. the primary zone is heating). Otherwise both the Daikin secondary zone input and
  the compressor must have been on for at least `secminon` minutes.
- When switched off while the Daikin secondary zone input is on but the compressor hasn't started yet, the
  controller waits up to `secstart` minutes for the compressor: if it starts, `secminon` applies,
  otherwise the zone is switched off.
- `hold` keeps the current request. The `zone_secondary_allowed` sensor shows the result.
- `zone_secondary_force` switches on right away. When switched off while `zone_secondary_enable` is `on`
  (or `hold`) and allowed, the force stays in effect until switching off is allowed (same rules as above),
  so the primary zone can't take over before `secminon`. With `zone_secondary_enable` `off`, switching
  force off takes effect right away.

### Network watchdog

The P1P2MQTT bridge publishes the Daikin date/time regularly. When it hasn't changed for `netwdt` seconds
(eg. the bridge, broker or WiFi is down), both Daikin zone inputs are switched off until data has been
received again for `netwdr` seconds, so the Daikin isn't controlled on stale data.

## License

GNU General Public License version 2, see [LICENSE](LICENSE).

(C) Copyright 2024-2026 Arno van Amersfoort
