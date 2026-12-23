# Board UART (`RX`/`TX` pads on underside)

115200 8N1. **This is the Bluetooth/FM chip's UART, not the Linux SoC console.** On power-up it
prints a short text log (`app_bt_task`, `bt_task_start`, `BT_STATUS_INIT_OK`, `bt init ok!`,
`power_reset_src:0x02`) — the style of a JieLi-type Bluetooth audio SoC SDK — then binary
host-protocol packets. Probably the SSOP-28 next to the PCB antenna on the top side.
Build date reported: `Jun21 24 19:08`. BT name: `CAR-BT-A98B`. Captures: `logs/boot-01.log`.

The text log repeated three times during one power-up (BT chip reset by the host?).

## Frame

```
ff aa | len | payload[len] | chk | ?? ??
```

- `chk` = `(0x100 - (len + sum(payload))) & 0xff` — verified on every packet seen.
- The 2 trailing bytes depend on the payload but don't match any common CRC-16 variant
  (any poly/init/reflection, over the header, payload, or payload + chk).

## Observed packets

| Payload    | chk  | Trailer | Notes |
|------------|------|---------|-------|
| `a1 00 01` | `5b` | `a8 18` | |
| `a1 00 03` | `59` | `e4 86` | |
| `ef 01`    | `0e` | `12 44` | alternates with `ef 00` — heartbeat / toggle? |
| `ef 00`    | `0f` | `34 0b` | |
| `a1 00 00` | `5c` | `46 47` | |
| `a2 00 01` | `5a` | `f8 f7` | |
| `a4 00`    | `5a` | `5e ce` | |
| `a5` + `"Jun21 24 19:08\n"` | `80` | — | firmware build date |
| `a8 17 01 01` | `3b` | `14 f8` | |
| `ac 0a 14 43 6e ff fd 8c 00` | `f4` | `22 67` | then text `CAR-BT-A98B` — BT name |

Direction (which chip is talking) not yet confirmed.
