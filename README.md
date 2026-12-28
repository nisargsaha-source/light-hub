# Light Hub

![Tests](https://github.com/nisargsaha-source/light-hub/actions/workflows/tests.yml/badge.svg)

Zephyr RTOS firmware for a smart-light hub on RISC-V. The hub receives
lighting commands over a custom binary protocol, validates them, and drives
RGB bulbs through a custom PCA9685 I2C driver. Everything runs in emulation
(QEMU and Zephyr's native_sim), with 35 automated tests in CI.

## Features

- **Binary protocol** with framing, length limits, sequence numbers, CRC-16,
  and status replies ([PROTOCOL.md](PROTOCOL.md))
- **Interrupt-driven UART receive path**: a minimal ISR hands bytes to a
  thread through a queue
- **Byte-by-byte packet state machine** with resync and a mid-packet timeout
- **Custom Zephyr driver** for the PCA9685 PWM chip, with its own devicetree
  binding, supporting any number of chips
- **Board-independent firmware**: devicetree decides whether the driver is
  built, and which chip drives which bulbs
- **Emulated PCA9685** so the driver is tested without hardware
- **35 ztest unit and integration tests**, run by Twister in GitHub Actions,
  plus an end-to-end Python test tool

## Architecture

```mermaid
flowchart LR
    PC["PC: hub_test.py"] -->|UART bytes| ISR["UART ISR"]
    ISR -->|rx_q| RX["rx_thread: pkt_rx_feed"]
    RX --> PROTO["proto_handle"]
    PROTO -->|"SET_COLOR via cmd_q"| MGR["bulb_mgr thread"]
    PROTO -.->|GET_STATE| MGR
    PROTO -->|response| TX["uart_send"]
    TX --> PC
    MGR --> MAP["bulb_map"]
    MAP --> DRV["PCA9685 driver"]
    DRV -->|I2C| CHIPS["PCA9685 chips"]
```

| Module | Job |
|---|---|
| `uart_rx.c` | ISR receives bytes; `rx_thread` feeds them to the packet layer; `uart_send` transmits replies |
| `packet.c` | Framing: receiver state machine, CRC check, building packets. Knows nothing about bulbs |
| `protocol.c` | Meaning: validates commands, queues SET_COLOR, answers GET_STATE, picks status codes |
| `bulb_mgr.c` | Owns bulb state (mutex-protected) and applies commands to hardware |
| `bulb_map.c` | Maps global bulb numbers to a chip and local bulb |
| `drivers/pca9685_led.c` | Zephyr device driver: wakes the chip, converts 0-255 colors to 12-bit PWM registers |

## Repository layout

```
src/                 firmware
src/drivers/         PCA9685 driver
dts/bindings/        devicetree binding for the driver
tests/packet/        packet layer unit tests        (qemu_riscv32)
tests/protocol/      command handler tests, fakes   (qemu_riscv32)
tests/bulb_map/      bulb-to-chip mapping tests     (qemu_riscv32)
tests/led_driver/    driver tests + emulated chip   (native_sim)
tests/bulb_mgr/      integration test, 2 chips      (native_sim)
tools/               Python end-to-end tester, QEMU launcher
PROTOCOL.md          protocol specification
```

## Building and running

Requires Zephyr 4.4 and the Zephyr SDK ([getting started](https://docs.zephyrproject.org/latest/develop/getting_started/index.html)).

```bash
# Firmware for emulated RISC-V
west build -p always -b qemu_riscv32 .

# Run it with a raw serial port, then send real packets from the PC
./tools/run_qemu.sh                        # prints /dev/pts/N
python3 tools/hub_test.py /dev/pts/N       # 10 end-to-end tests
```

## Tests

```bash
west twister -T tests -p qemu_riscv32 -p native_sim
```

| Suite | What it checks |
|---|---|
| `packet` | CRC variant, packet building against a hand-computed golden vector, receiver edge cases |
| `protocol` | Every status code and side effect, using fakes for the bulb manager |
| `bulb_map` | Bulb-to-chip mapping, including chip boundaries and boards with 0 or 1 chips |
| `led_driver` | Exact register bytes written to an emulated chip; two chips stay independent |
| `bulb_mgr` | Commands flow through the real thread and driver to the right chip |

## Design decisions

- **ISR does the minimum.** It only moves bytes into a queue; parsing and I2C
  happen in threads. The ISR never blocks.
- **Framing separate from meaning.** `packet.c` delivers intact packets;
  `protocol.c` decides what they mean. New commands never touch the packet layer.
- **Logic separate from I/O.** The packet layer and bulb mapping have no
  threads or hardware access, so they're tested directly.
- **The receive path never blocks.** A full command queue returns BUSY
  instead of stalling reception.
- **Hardware first, then state.** The bulb table only records colors that
  reached a chip, so GET_STATE reports what the bulb actually shows.
- **Devicetree is the single source of truth.** The driver is built only when
  the board's devicetree has PCA9685 nodes, and a `zephyr,user` list fixes
  which chip drives which bulbs.
- **Copy small messages, protect shared state.** Queues copy commands; the
  bulb table is guarded by a mutex with short critical sections.
- **Applications request power; only the platform changes it.** Modeled on
  Arm SCMI (the RISC-V equivalent is RPMI): `bulb_mgr` is an agent that asks
  for power changes through shared memory and a doorbell, and a separate
  platform thread is the only code that switches power. Each PCA9685 is its
  own power domain and sleeps when all of its bulbs are dark.

## Debugging notes

- **QEMU's console swallowed every `0x01` byte.** Zephyr's QEMU console runs
  in mux mode, where `0x01` is Ctrl+A (QEMU's command key). Packets lost bytes,
  showing up on the hub as "length over 32" and CRC errors. Traced from the
  hub's logs back to the transport; fixed by running QEMU with a raw PTY
  (`tools/run_qemu.sh`). Only the end-to-end test could catch this.

## Known limitations

- `protocol.c` accepts bulbs 0-7 on every board. On a board with fewer chips,
  extra bulbs are acknowledged but only logged by the bulb manager.
- OK means "accepted," not "applied": a GET_STATE sent immediately after
  SET_COLOR may return the previous color.
- In QEMU, logs and protocol packets share one UART.

## Roadmap

- **Version 2:** SCMI-style management channel, bring-up on an ESP32-C6
  (RISC-V) with real PCA9685 boards, BLE GATT replacing UART
- **Version 3 (stretch):** Thread/Matter transport, I3C on a second MCU
