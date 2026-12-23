# CAN protocols for the display app

Research notes (2026-12-20) for the app's three jobs:
1. **Manage ZombieVerter parameters** remotely (openinverter SDO protocol).
2. **Diagnostics** for the ZombieVerter, the BMS, the Outlander heater and, later, our own K-bus bridge.
3. **Screen-side controls** for devices such as the heater.

**Tom's builds (the reference):**
- ZombieVerter: [bookofthefuture/zombieverter](https://github.com/bookofthefuture/zombieverter) **v2.42A**. On the car
  Tom runs a close edge build from Damien that tests new motor parameters.
- BMS: [bookofthefuture/BMWPhevBMS-ESP32](https://github.com/bookofthefuture/BMWPhevBMS-ESP32), a SimpBMS
  derivative for BMW PHEV modules on an ESP32. Its own bus map is `docs/can-map.md` in that repo.
- Heater: **run by the ZombieVerter** (`Heater = 4 OutlanderCan`). Tom's controller
  [bookofthefuture/OutlanderHeaterControl](https://github.com/bookofthefuture/OutlanderHeaterControl) (Arduino + MCP2515,
  pot with switch) only sends the VCU a heat request on 0x1FD.

Sources are listed at the end. The code was read at the commits given there. Community-decoded items
(heater) are marked as unverified.

## Bus map (Tom's EV CAN, 500 kbit/s)

Merged from the BMS repo's `docs/can-map.md` and the sources below. **(verify)** = not yet seen on the car.

| ID | From | Content | App use |
|---|---|---|---|
| 0x080-0x086 | BMS | Commands to the BMW PHEV cell modules (CSC), incl. balancing; byte 7 CRC8 | ignore (never send) |
| 0x0A0, 0x0B0 | BMS | CSC broadcast commands / Eltek charger broadcast | ignore |
| 0x100-0x17F | CSC modules | **Cell voltages**: module = (id & 0xF) + 1, frame kind = id & 0xF0. 0x00: error (b0-3), balance status (b4-5); 0x20/0x30/0x40...: three cells each, `b[2n] + (b[2n+1] & 0x3F) * 256` mV | diagnostics: per-cell view |
| 0x180-0x18F | CSC modules | **Cell temperatures**: module = (id & 0xF) + 1, b0-3 = °C + 40 | diagnostics |
| 0x188 | ZombieVerter | Outlander heater command (see section 3) | heater control |
| 0x1FD | Tom's heater controller | Heat request to the VCU every 100 ms: b0 HeatReq (0/1, the pot's switch), b1-2 pot 0-4095 (LE). Picked up by a VCU CAN RX map | heater status; see section 3 |
| 0x285 | ZombieVerter (charger + heater heartbeat); BMS only if `chargertype` = Outlander | Outlander charger enable / heater heartbeat | see section 3 |
| 0x286 | BMS (only if `chargertype` = Outlander), else unused | Outlander charger V/I request | diagnostics |
| 0x351-0x379 | BMS | Victron-style battery status (section 2) | dashboard, diagnostics |
| 0x354 | Chademo | b0 == 1 → rapid charging | diagnostics |
| 0x389, 0x38A | Outlander charger | V/I/temps; status and EVSE duty | diagnostics |
| 0x398 | heater | Outlander heater status | heater status |
| 0x3A1 | ZombieVerter | **VCU state for the BMS** (Tom's fork, every 100 ms on `BMSCan`): b0 opmode (0 Off, 1 Run, 2 Precharge, 3 PchFail, 4 Charge, 5 Preheat, 6 12VMaintain in Tom's fork), b1 charge type (0 Off, 1 AC, 2 DCFC) | dashboard: car state without polling |
| 0x411 | BMS | (verify: not in the BMS map yet) | |
| 0x520-0x528 | ISA shunt | current 0x521, voltages 0x522/0x523, power 0x526, Ah 0x527, Wh 0x528 | dashboard |
| 0x52A | ZombieVerter/other | b0 == 1 → max AC charge current = b1 × 10 | |
| 0x583 / 0x603 | ZombieVerter / tools | openinverter SDO (section 1) | parameters |

The car (vehicle) CAN is a separate bus and not mapped yet. The BMS's CSC and VE-CAN traffic default to the same
interface (`DEFAULT_CAN_INTERFACE_INDEX`), so whether the cell frames reach the display depends on Tom's wiring.

## Bus and adapter

- The ZombieVerter's CAN buses (CAN1 and CAN2 are hard-coded `Baud500` in `stm32_vcu.cpp`; CAN3 on the MCP2515 is set by `CAN3Speed`), SimpBMS and the Outlander heater all run at **500 kbit/s**: the ZombieVerter
  default, the SimpBMS default, and the heater sketch's `CAN_500KBPS`.
- Adapter: FYSETC UCAN on SLCAN firmware → `/dev/ttyACM0` (cdc-acm) → `slcand -o -s6 -t hw -S 3000000
  /dev/ttyACM0 can0` (`-s6` = 500 kbit/s) → `ip link set can0 up` → standard SocketCAN `can0`.
- The FYSETC UCAN is listed as a tested `slcan` adapter for
  [openinverter-can-tool](https://github.com/davefiddes/openinverter-can-tool), our reference implementation.
- On the board (2026-12-20), `can`, `can-raw`, `can-dev`, `slcan`, `gs_usb` and `cdc-acm` load, and static
  `slcand`, `candump` and `cansend` are in `/mnt/sd/bin`. **`vcan` is not in our kernel.** Adding
  `CONFIG_CAN_VCAN=m` would let the whole app stack be tested on the board with no adapter (a simulated
  ZombieVerter on `vcan0`).

## 1. ZombieVerter: openinverter CANopen-style SDO

The ZombieVerter uses Johannes Huebner's [libopeninv](https://github.com/jsphuebner/libopeninv) `CanSdo`.
It is CANopen expedited/segmented SDO with openinverter-specific object indexes.

- **Node ID 3** (`sdo.SetNodeId(3)` in `stm32_vcu.cpp`). Requests go out on **0x603** and replies come back on
  **0x583**. Other openinverter devices default to node 1 (0x601/0x581). Scan nodes 1-127 to discover them.
- Frame (8 bytes, little-endian): `cmd`, `index` (u16), `subindex` (u8), `data` (u32).
  - Read: cmd `0x40`. Reply `0x43` + data.
  - Write: cmd `0x23` + data. Reply `0x60`.
  - Abort: `0x80`, with data `0x06020000` (bad index), `0x06090030` (out of range) or `0x08000000` (general).
- **Values are s32 fixed point with 5 fractional bits** (`FRAC_DIGITS 5`): real = raw / 32.

| Index | Sub | Meaning |
|---|---|---|
| `0x2000` | param number | Read/write by *position*. **Avoid**: positions shift between builds. |
| `0x21xx` | low byte of ID | **Read/write by unique ID**: ID = `(xx << 8) | sub`, e.g. ID 2069 → index 0x2108, sub 0x15. Use this. |
| `0x22xx` | low byte of ID | Parameter flags (read/write) |
| `0x3000` / `0x3001` | | Add a TX / RX CAN mapping (map a parameter onto a CAN frame) |
| `0x3100+n` / `0x3180+n` | | Read/delete TX / RX mapping n |
| `0x5000` | 0-2 | STM32 unique ID words (serial number) |
| `0x5000` | 3 | **Parameter database checksum** (sum of IDs): changes when the firmware's parameter set changes |
| `0x5001` | 0 | **Parameter database as JSON** (segmented upload, toggle bit, 7 bytes per segment; size is reported as 65535, so read until the end-of-transfer bit) |
| `0x5002` | 0-6 | Commands (write): 0 save to flash, 1 load, 2 reset, 3 defaults, 4 start, 5 stop, 6 clear CAN maps |
| `0x5003` / `0x5004` | n | Error log: error number / time of entry n |

**JSON format** (from `TerminalCommands::PrintParamsJson`):
`{"name": {"unit": "...", "id": N, "value": V, ["canid", "canoffset", "canlength", "cangain", "canadd", "isrx" if mapped],
"isparam": true, "minimum": .., "maximum": .., "default": .., "category": "..", "i": position}, ..., "serial": {...}}`.
Live values (`isparam: false`) carry only unit, id and value. **Enums are encoded in `unit`**, e.g.
`"0=Off, 1=Run, 2=Precharge, 3=PchFail, 4=Charge, 5=Preheat"`.

**Design for edge builds** (the parameter list changes often):
1. Read `0x5000.3` (checksum) and the serial number.
2. If the checksum matches a cached database, use the cache. Otherwise download `0x5001.0`, parse it and cache it,
   keyed by checksum. That is what openinverter-can-tool does, and the download is slow (tens of kB at 7 bytes a frame).
3. Build the UI from the JSON: category, enum dropdowns from `unit`, min/max/default.
4. Read and write by unique ID (`0x21xx`). After changes, offer **Save** (`0x5002.0`). Writes take effect
   immediately in RAM but are lost at reset unless saved.
5. Poll live values by ID for the dashboard and diagnostics. For fast data (`opmode`, `udc`, `idc`, speed,
   temperatures), prefer a TX CAN mapping (`0x3000`) so the VCU broadcasts them, rather than polling SDO.

A snapshot of the 135 parameters and 109 values in Tom's v2.42A is in
[`zombieverter-params.md`](zombieverter-params.md), for reference only.

## 2. BMS (Victron-style broadcast)

### Tom's BMWPhevBMS-ESP32 (`VEcan()` in `BMWPhevBMS.ino`)

It follows the SimpBMS layout below, with these differences:
- `0x355` b6-7 = **BMS status** (0 Boot, 1 Ready, 2 Drive, 3 Charge, 4 Precharge, 5 Error; Precharge is reported as
  Charge for the VCU).
- `0x356` b6-7 = **average cell mV**.
- `0x379` is sent with **DLC 4**: capacity Ah (b0-1) and Ah used (b2-3). A range estimate is computed into b4-5
  but not sent, because DLC is 4.
- `0x35A` bytes follow Victron's 2-bit layout (comments: b0 high temp / low V / high V, b1 high discharge I /
  low temp, b2 internal failure / high charge I, b3 cell imbalance; b4-7 the same as warnings).
- `0x378` is commented out. The BMS also has a web server (`BMSWebServer.cpp`) and OTA updates.

### Generic SimpBMS

From [`SimpBMs.dbc`](https://github.com/Tom-evnut/SimpBMS/blob/master/Canbus/SimpBMs.dbc) and the ZombieVerter's
`simpbms.cpp`. All little-endian.

| ID | Name | Contents |
|---|---|---|
| `0x351` | BmsLimits | charge V limit (0.1 V, b0-1), charge I limit (0.1 A, s16, b2-3), discharge I limit (0.1 A, s16, b4-5), discharge V limit (0.1 V, b6-7) |
| `0x355` | BmsSOC | SOC % (b0-1), SOH % (b2-3), SOC high-res (0.01 %, b4-5) |
| `0x356` | BatteryStatus | pack V (0.01 V, b0-1), current (0.1 A, s16, b2-3), temperature (0.1 °C, s16, b4-5) |
| `0x35A` | BMS_AlarmWarning | 2-bit fields: 1 = active, 2 = inactive, 0/3 = not supported. Alarms: over-V b2, under-V b4, over-T b6, under-T b8, BMS comms b22, cell gap b24. Warnings: over-V b34, under-V b36, over-T b38, under-T b40, BMS comms b54, cell gap b56 (bit positions) |
| `0x372` | BMSinfo | number of modules (b0-1) |
| `0x373` | BMS_HighLowValues | min cell mV (b0-1), max cell mV (b2-3), min temp K (b4-5), max temp K (b6-7) (the ZombieVerter subtracts 273) |
| `0x379` | BMS_IO_Cap | installed capacity Ah (b0-1), low-side outputs 1-4 (bits 16-19), high-side outputs 1-4 (bits 24-27), status (b4: 0 Boot, 1 Ready, 2 Drive, 3 Charge, 4 Precharge, 5 Error) |
| `0x309` | BMS_Enable_Request | VCU → BMS: enable (bit 0) |

The ZombieVerter reads 0x351, 0x355, 0x356 and 0x373 (`BMS_Mode = 1 SimpBMS`) and times out after `BMS_Timeout`.
SimpBMS firmware varies by battery type (Outlander, i3, Tesla etc. are separate repositories) and some builds
send extra frames (e.g. a 0x35E name, per-cell data). **Verify against Tom's build with `candump`** when the
adapter is connected. The DBC is from 2022.

## 3. Mitsubishi Outlander PHEV Gen 3 (2016+) water heater

Community-decoded (openinverter wiki, last edited 2026-08-29; jamiejones85's sketch and DBC; the ZombieVerter's
`OutlanderCanHeater.cpp`). **Unverified.**

- LV connector (Sumitomo 6189-0126): 1 = +12 V, 2 = GND, 3 = CAN H, 4 = CAN L. About 60 mA on 12 V. No enable pin.
  About 4 kW. Measured 1.4 kW / 3.5 kW at 267 V.
- **To the heater:**
  - `0x188` every 100 ms (500 ms also reported to work): `03 50 PP 4D 00 00 00 00`, where PP = power:
    `0xA2` high (~3.5 kW), `0x32` low (~1.4 kW). Stop sending to turn it off.
  - `0x285` heartbeat, **required**. The sketch sends `00 00 14 21 90 FE 0C 10` every 10 ms. The ZombieVerter sends
    `00 00 14 39 8F FE 0C 10` every 100 ms in Run (and `00 00 B6 ...` in Charge, for the Outlander charger).
- **From the heater:**
  - `0x398` every 100 ms:
    - b0: status (0 not ready / 1 ready)
    - b3: inlet water temp; b4: outlet water temp
    - b5: heating (0x00 off; 0x40 / non-zero heating)
    - b6: HV status (0x09 no HV, 0x00 HV present)
  - Also `0x630`, `0x62D` and `0x6BD` every 500 ms, all zeros so far.
- **Conflicts to check on the car:**
  - The temperature offset is −40 in the ZombieVerter and the sketch but −50 in the DBC.
  - The wiki's example frame `00 09 00 3B 3B 00 00 00` puts 0x09 in byte 1, but the DBC and both code bases read byte 6.
- **ZombieVerter integration:** `Heater = 4 (OutlanderCan)`, `HeaterCan` picks the bus, `Control` = 0 Disable / 1
  Enable / 2 Timer. The VCU sends 0x188 itself when `HeatReq` is on. The target temperature is hard-coded at 50 °C
  (`SetTargetTemperature(50)`, "TODO: currently does nothing"), and above or below 5 °C of target it chooses
  0xA2 or 0x32. It publishes `tmpheater` (ID 2096), `udcheater` (2097), `powerheater` (2098) and `HeatReq` (2069).

### 0x285 senders on Tom's bus

- **ZombieVerter:** controls the Outlander charger now (Tom, 2026-12-20). Its `OutlanderHeartBeat` sends 0x285 every
  100 ms: `00 00 B6 00 ...` in Charge (charger enable) and `00 00 14 39 8F FE 0C 10` in Run (the heater-style payload).
  This is the 0x285 the heater will rely on once the ZombieVerter runs it.
- **BMS:** `chargercomms()` sends 0x285/0x286 only when its stored `chargertype` setting is 1 (Outlander). The
  firmware default is 2 (Volt). Tom believes it no longer sends them, which fits the ZombieVerter owning the charger.
  The BMS's own `docs/can-map.md` still lists 0x285/0x286 as BMS TX. Confirm with `candump` and the BMS settings menu.
- **Tom's heater controller:** no longer sends 0x285 (removed in `b0f0cc4`, 2026-09-26). Its only frame is 0x1FD.

### Screen-side heater control: design note

**Today's chain:** Tom's controller → 0x1FD every 100 ms → VCU CAN RX map → `HeatReq` (and possibly the pot value) →
the VCU's `OutlanderCanHeater` sends 0x285 + 0x188 → heater → 0x398 → VCU `tmpheater`, `udcheater`, `powerheater`.

- **There must be only one master for 0x188, and it is the VCU.** The display never talks to the heater directly.
- **Reading is free:** the display can show the switch and pot state from 0x1FD, and the heater state from 0x398
  or from the VCU values `tmpheater` (2096), `udcheater` (2097), `powerheater` (2098) and `HeatReq` (2069).
- **Controlling from the screen conflicts with the controller.** `HeatReq` is rewritten from every 0x1FD frame, so a
  screen write (SDO to ID 2069, or a second 0x1FD sender) would be undone within 100 ms. Options:
  1. The display sends its own frame, and the controller's firmware ORs it in (screen *or* switch → HeatReq).
  2. The display takes over 0x1FD and the controller becomes a dumb input (pot/switch read by the display or the VCU).
  3. A VCU patch: a separate CAN-mapped "remote heat request" ORed with the existing input.
  To decide with Tom.
- **The pot does not set a temperature for the Outlander heater:** `OutlanderCanHeater` uses a hard-coded 50 °C target
  (`SetTargetTemperature(50)`, "TODO: currently does nothing") with ±5 °C power steps. `HeatPercnt` is only used by
  the VW heaters. A real thermostat (pot or screen) needs a VCU change: an upstream PR, or Tom's fork.

## 4. Diagnostics: plan

- A raw `candump`-style log with a filter, and DBC-driven decoding (SimpBMS, heater, our bridge) so new
  devices are added as DBC files, not code.
- openinverter: error log (`0x5003/0x5004`), `opmode`, `lasterr`, live values.
- K-bus bridge (to be built): define its frames as a DBC from the start, plus a web view.

## Sources

- Tom's ZombieVerter fork: [bookofthefuture/zombieverter](https://github.com/bookofthefuture/zombieverter) master `a81223b` (2026-10-25), v2.42A (tag `v2.42A-rc1`). Node 3, 500 kbit/s and the SDO layer are the same as upstream.
- Tom's BMS: [bookofthefuture/BMWPhevBMS-ESP32](https://github.com/bookofthefuture/BMWPhevBMS-ESP32) main `efa1009` (2026-10-18): `BMWPhevBMS.ino`, `BMSModule*.cpp`, `docs/can-map.md`, `docs/zombieverter-bms-state-frame.md`
- Upstream ZombieVerter firmware: [damienmaguire/Stm32-vcu](https://github.com/damienmaguire/Stm32-vcu) master `b061f84` (2026-09-10), v2.41A
- [jsphuebner/libopeninv](https://github.com/jsphuebner/libopeninv) `c04ab79` (2026-11-26): `cansdo.cpp`, `sdocommands.cpp`, `terminalcommands.cpp`
- [davefiddes/openinverter-can-tool](https://github.com/davefiddes/openinverter-can-tool) `25e4dc5` (2026-12-13), also on [PyPI](https://pypi.org/project/openinverter-can-tool/)
- [Tom-evnut/SimpBMS](https://github.com/Tom-evnut/SimpBMS) `f9dd73b` (2022-09-26): `Canbus/SimpBMs.dbc`, setup manual V0.29
- [openinverter wiki: Mitsubishi Outlander Water Heater](https://openinverter.org/wiki/Mitsubishi_Outlander_Water_Heater)
- Tom's heater controller: [bookofthefuture/OutlanderHeaterControl](https://github.com/bookofthefuture/OutlanderHeaterControl) main `81115cd` (2026-09-26)
- [jamiejones85/OutlanderHeaterControl](https://github.com/jamiejones85/OutlanderHeaterControl) and [DBC-files/OutlanderWaterHeater.dbc](https://github.com/jamiejones85/DBC-files/blob/master/OutlanderWaterHeater.dbc); also [RPI-PICO-Outlander-HVAC](https://github.com/jamiejones85/RPI-PICO-Outlander-HVAC)
- [High Voltage Beetle blog, Nov 2021](https://highvoltagebeetle.blogspot.com/2021/11/its-getting-cold-we-need-heating.html)
