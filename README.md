# RS485 bridge: single-ID filter for a VSP

Sits between a pool controller (Jandy or Pentair RS485 master) and a VSP whose firmware answers
*every* pump ID. The bridge forwards only frames addressed to one configured ID, and relays the
VSP's reply back. Configuration is through a WiFi web page.

```
 controller ──RS485 bus 1──[ isolated xcvr ]─ ESP32-S3 ─[ isolated xcvr ]──RS485 bus 2── VSP
  (master)                                         │ WiFi: config, log, OTA
```

## What it does

* Parses both protocols byte by byte (same framing rules as AqualinkD `get_packet()`): Jandy
  `DLE STX … DLE ETX` with `DLE NUL` escapes, Pentair `FF 00 FF A5` + length byte.
* **Cut-through forwarding.** It decides on the destination byte alone (3 bytes into a Jandy frame,
  6 into a Pentair frame), then streams the rest straight through. Added delay is a constant
  3 byte-times (~3 ms) for Jandy, 6 (~6 ms) for Pentair. It never waits for the whole frame.
* **No checksum checks.** Real buses contain frames with known-bad checksums, so frames pass untouched.
* **Reply window.** After a forwarded request the VSP's reply is relayed byte-for-byte. A reply is
  dropped if the master has already moved on or the reply would start after the cutoff
  (default 30 ms Jandy; the controller gives up on a silent probe after roughly 47-52 ms).
* **Never transmits on bus 2 for any other ID**, and refuses a new request while the VSP bus is busy.
* Boots in **Sniff only** mode: it listens and logs but never transmits, until you switch to Bridge.

## Hardware

| Part | Notes |
|---|---|
| ESP32-S3 devkit | UART1 = master bus, UART2 = VSP bus (see `main/board.h`) |
| 2 × isolated RS485 transceiver | e.g. ADM2483 / ADM2587E (integrated isolated supply) |
| TVS on A/B, both buses | SM712 or similar |
| Termination + bias | Jumper-selectable. **Enable bias on bus 2** (bridge + VSP only): the transmitter releases the line briefly if the bridge's TX buffer ever runs dry mid-frame |

Wiring per transceiver: `TXD→DI`, `RXD→RO`, and **DE and /RE tied together to the RTS pin**
(GPIO 8 for bus 1, GPIO 7 for bus 2). The receiver is then off while transmitting, so no echo.
Default pins: bus 1 TX 17 / RX 18 / DE 8, bus 2 TX 15 / RX 16 / DE 7.

## Build and flash

ESP-IDF 5.1 or newer:

```
idf.py set-target esp32s3
idf.py build flash monitor
```

First run: connect to WiFi **RS485Bridge-XXXXXX** (password `rs485bridge`), open `http://192.168.4.1`,
enter your WiFi under *Network*. Afterwards use `http://rs485bridge.local` (or the IP shown).

The `sdkconfig.defaults` set a 1 kHz tick (required: the bridge task wakes every millisecond),
keep the UART interrupt in IRAM so flash writes cannot lose bytes, and enable two OTA slots.

## Host tests (no hardware, no ESP-IDF)

```
make -C test && ./test/host_test
```

Replays real Jandy and Pentair frames from your AqualinkD logs through the tracker and bridge core at
true 9600-baud timing. Covers the filter, DLE escaping, frame restarts, late replies, the master moving
on, a busy VSP bus, and sniff mode never transmitting.

## Recommended bring-up order

1. **Sniff only, everything connected normally.** Put the bridge in sniff mode with *Log frames for
   every device* ticked. The log's **Gap** column gives the controller's real silent-probe window
   (the gap before the next frame after an unanswered probe) and, for answered requests, the VSP's
   turnaround. Download the CSV.
2. **Pentair:** capture a few exchanges. Your logs so far had none, and a 26-byte status reply takes
   27 ms on the wire, so the controller's tolerance there matters.
3. **Bridge mode** with the VSP alone on bus 2. Watch *Last exchange* and the counters.
4. **Find the limit.** Raise *Test delay added to every reply* until the controller drops the pump,
   then set the delay back to 0 and put the cutoff a few ms below that point.

## Known limits

* Leading/trailing `0x00` padding around a master request is not forwarded (frames are re-built from
  their start sequence). The VSP's reply *is* relayed byte for byte, padding included.
* *Drop replies the master has given up on* off (permissive) relays any reply while the master is
  mid-silence. That can collide with another device's reply, so keep it on for Jandy.
* Byte timestamps are taken when the UART event is serviced, so they are good to roughly ±0.2 ms.
* Web login is HTTP Basic over plain HTTP: fine on a home LAN, not a security boundary.
* Writing config or firmware to flash briefly stalls the CPU. Change settings while the pump is idle.
* The ESP-IDF layer has not been compiled here. Only the hardware-independent core is covered by the
  host tests, so expect to fix a typo or two on first build.
