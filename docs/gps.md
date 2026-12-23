# GPS

## Hardware

The test receiver is a `HIT-GPS-BK-6MA` sold for car head units: GPS plus BeiDou, standard NMEA
at 9600 baud, about once a second. Its lead ends in a USB plug, but it doesn't speak USB: the four
wires are **GND, 5V, TXD, ACC**, with TXD and ACC on the USB data pins, for head units that read
serial data on that socket. Plugged into a real USB port it confuses the hub (`device descriptor
read/64, error -32`). It needs a **USB-to-serial adapter** (FTDI, CP2102 or CH340, 3.3/5 V TTL):

| GPS lead | adapter |
|---|---|
| TXD | RXD |
| GND | GND |
| 5V  | 5V  |
| ACC | not used |

The lead has no RX wire, so the receiver can't be configured, for example to report 5 or 10 times
a second.

**In the car:** put the adapter next to the module and run USB back to the hub. USB copes with
inverter noise and long runs far better than a bare 3.3 V serial line. GPS goes through
fibreglass, but not through metal, carbon fibre or a metal-coated windscreen. Keep the module's
ceramic patch facing the sky, and keep it sealed and away from the high-voltage cables.

## Software

- **facia-gps** (`tools/gps/facia-gps.c`, in the userland, started and kept running by `facia-up`):
  - Owns the receiver. It finds it on any `/dev/ttyUSB*` or `/dev/ttyACM*` that no other program
    has open, at 9600, 4800, 38400 or 115200 baud.
  - Ports that aren't a GPS are remembered and left alone, until they're replugged.
  - It only listens: it never writes to a port.
  - It publishes `/tmp/facia-gps.state` (key=value lines: port, fix, seq, t, lat, lon, alt, kmh,
    course, used, view, hdop, acc) at each report.
  - It sets the clock from the first fix: the board has no clock battery.
  - `car.conf gps_port` fixes the port.
- **Dashcam** (facia-cam): while there's a receiver, each segment gets `NAME.csv` with a row per fix
  (time, position, speed, course).
- **facia-dash:**
  - Status bar GPS icon: grey (no receiver), amber (looking for satellites), green (fix).
  - Performance screen: GPS speed, 0-60 mph, 30-70 mph and quarter-mile times, with the last and
    best of each this session. With one report a second, each time is interpolated between
    reports. The start comes from working back from the first two moving reports, and the clock
    starts at 1 mph. In a simulated steady pull this was within 0.1 s. A run is dropped if the
    speed falls back by 2 mph or the reports stop.
- **Android Auto** (facia-aa): if a receiver is present when the phone connects, the display offers
  its GPS as the car's location (raw GPS) and sends each fix. Turn this off with
  `car.conf aa_location = off`.

## Accelerometer and the g-meter

The board has a MiraMEMS DA2xx accelerometer on i2c-0 (an SC7A20 on some boards), at ±8 g and
125 Hz.

- **facia-cam owns it.** It uses it for crash detection, and publishes `/tmp/facia-acc.state` for facia-dash
  20 times a second: `SEQ X Y Z`, in g along the board's own axes, each the average of 50 ms. With
  the dashcam turned off there are no readings.
- **facia-dash learns how the board sits in the car,** and saves it in `/mnt/sd/acc-cal`:
  - **Up:** whenever the car stands still (GPS under 0.5 mph for 3 s, and the one-second averages
    steady), the average reading is up. Its length corrects the chip's scale: the test board reads
    1.15 g at rest. Without a GPS fix, the first 10 steady seconds do this once.
  - **Forward:** while the speed changes in a straight line (GPS course steady), each second's
    horizontal reading, weighted by the GPS acceleration, adds to a sum that points forward. It
    takes about 4 s of firm acceleration or braking (0.3 g), more if gentler. The Performance
    screen shows the progress.
  - **Moving the unit:** a change in up of more than 20° means it was moved, so it learns forward
    again.
- **The meter** shows the car's acceleration: accelerating up, braking down, a right-hand bend to
  the right. The outer ring is 1 g. It also shows the current and peak total g. Tap the meter to
  reset the peak.
- **Noise:** the vertical axis reads about ±0.05 g of noise even averaged over 50 ms, against under
  0.01 g sideways. The meter is smoothed over about 0.25 s.
