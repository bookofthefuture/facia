# Branding and cars

Facia is unbranded: with nothing on the card, the splash and top bar say **FACIA**, phones see
"Facia" in Bluetooth, and Android Auto names the car "Facia Car". A **brand pack** and the card's
**car.conf** change that, without rebuilding anything. One image serves every car.

## Brand pack: `/mnt/sd/brand/`

| file | what |
|---|---|
| `brand.conf` | `key = value` lines, below |
| `logo.png` | the logo, with transparency, about 256-300 px tall (scaled to 230 px on the splash, 30 px in the top bar). Optional |
| `bootlogo.jpg` | the power-on logo shown before Linux starts: 1024x600 baseline JPEG, at most 128 KB (`tools/make_bootlogo.py` makes one from the splash). Optional |

`brand.conf` keys (all optional):

| key | default | what |
|---|---|---|
| `name` | Facia | wordmark on the splash and top bar (shown in capitals); empty for none |
| `bluetooth` | name | what phones see in Bluetooth, and Android Auto's name for the head unit |
| `accent` | 2f81f7 | buttons and highlights (hex RGB) |
| `mark` | f85149 | a second colour: the g-meter's dot |
| `ap_prefix` | name | the access point's name for a new unit, `PREFIX-xxxx` (an existing `/mnt/sd/aa/wifi.conf` is kept) |
| `aa_make` | name | Android Auto's make for the car |
| `aa_head_unit_make`, `aa_head_unit_model` | Facia | Android Auto's head-unit maker and model |

**Install a pack:** `tools/brand-install.sh PACK [CAR.conf]` copies the pack to the card over the
network, and adds a car file's settings to the card's `car.conf`. Then reboot, or restart
facia-dash and `facia-up aa`. The boot logo is written to flash as its own step, since the flash is
read-only in normal use: see "Boot logo" in [`final-board.md`](final-board.md). The stock logo
can be kept by saving the flash partition first.

## The car: `/mnt/sd/car.conf`

`name`, `range_miles`, `zero60_target`, `driver_side`, `aa_model` and `aa_vehicle_id`, plus the
reversing camera, supply voltage, home Wi-Fi and GPS settings. See
[`examples/car.conf`](examples/car.conf).

Phones remember a car by Android Auto's identity: make, model and vehicle id. Keep these the same
once a phone has been set up, or the phone treats the display as a new car.

## Making a pack

Keep packs in `assets/brand/NAME/` (or anywhere): `brand.conf`, `logo.png`, `bootlogo.jpg`, and
car files beside them if you like. A private fork can carry its own pack without touching the rest
of the tree.
