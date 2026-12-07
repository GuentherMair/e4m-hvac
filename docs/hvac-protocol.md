# CN105 heat pump protocol: byte-level specification

This file specifies the serial protocol between the ESP32 and the Mitsubishi heat pump (CN105 port), exactly as the SwiCago `HeatPump` library (used by the legacy firmware) implements it. It is enough to write a packet codec, a driver state machine and a fake heat pump, and to test them with the golden vectors in "Golden vectors".

Key facts: 2400 baud 8E1; every packet starts with `FC`, ends with a checksum `(0xFC - sum of preceding bytes) & 0xFF`; the host sends requests and the unit answers with one packet each; set/info packets are 22 bytes.

Conventions: all numbers are hex (`0x..`) unless noted. `P[n]` is payload index n (packet offset `n + 5`). "Library" means SwiCago `HeatPump.cpp`/`.h`. Behaviour that is a library defect is marked "(defect)" and cross-referenced to `issues.md` (H-nn).

## Quick reference

| Item | Value |
|---|---|
| UART | 2400 baud, 8 data bits, even parity, 1 stop bit (8E1), no flow control |
| Fallback UART | 9600 baud 8E1 (only when baud is "auto") |
| Start byte | `FC` |
| Fixed header bytes | offset 2 = `01`, offset 3 = `30` |
| Host to unit types | `5A` connect, `41` set, `42` info request |
| Unit to host types | `7A` connect reply, `61` set reply, `62` info reply (host type + `0x20`) |
| Standard packet length | 22 bytes (payload length byte = `0x10`) |
| Connect packet length | 8 bytes (request), 7 bytes (typical reply) |
| Send spacing | 1000 ms (set), 2000 ms (info) |
| Liveness timeout | 10 000 ms without a valid packet |

## UART parameters and baud fallback

| Parameter | Value |
|---|---|
| Legacy port | `Serial0` (UART0) of the ESP32-S3 on the M5Stack Atom S3 Lite |
| Legacy pins | RX = GPIO2, TX = GPIO1 (`config.h`) |
| Frame | start + 8 data + even parity + stop = 11 bits |
| Byte time at 2400 baud | 4.583 ms |
| 22-byte packet on the wire | 100.8 ms |
| 8-byte connect packet on the wire | 36.7 ms |

Electrical levels (CN105 is a 5 V port) and wiring are not covered by the sources.

The library's `connect(serial, bitrate, rx, tx)` treats the bitrate argument as follows:

| `bitrate` argument | Behaviour |
|---|---|
| non-zero | One attempt at exactly that rate. If the connect reply is missing, `connected = false`. No fallback. |
| `0` (auto) | Attempt at 2400. If no valid connect reply, reopen the UART at 9600 and attempt once more. Result of the second attempt is final. |

The library does not remember which rate worked. Every reconnect started from `sync()` uses `bitrate = 0`, so it always starts at 2400, then falls back to 9600.

Legacy firmware quirk: `config.h` sets `HVAC_BITRATE = 2048` for the Atom S3 (almost certainly a typo for 2400). The first connect at boot therefore runs at 2048 baud, no fallback, and is expected to fail. The device still works because the main loop then calls `sync()`, which sees `connected == false`, reconnects with `bitrate = 0` (2400) and succeeds (H-07). This chain is inferred from the code, not tested on hardware. The rewrite should use 2400 with a 9600 fallback.

## Packet framing

### Layout

| Offset | Size | Field | Value |
|---|---|---|---|
| 0 | 1 | Start | `FC` |
| 1 | 1 | Type | see "Packet types" |
| 2 | 1 | Fixed | `01` |
| 3 | 1 | Fixed | `30` |
| 4 | 1 | Payload length N | number of payload bytes (excludes header and checksum) |
| 5 | N | Payload | type specific |
| 5 + N | 1 | Checksum | see below |

Total packet length = N + 6.

### Packet types

| Type | Direction | Name | N | Total |
|---|---|---|---|---|
| `5A` | host to unit | Connect request | 2 | 8 |
| `7A` | unit to host | Connect reply | 1 (typical) | 7 |
| `41` | host to unit | Set / remote-temperature / function-set request | 16 | 22 |
| `61` | unit to host | Set reply (acknowledge) | any | any |
| `42` | host to unit | Info request | 16 | 22 |
| `62` | unit to host | Info reply | 16 | 22 |

The library only requires: checksum valid, offset 2 = `01`, offset 3 = `30`. The N of `7A` and `61` replies is not constrained by the library (see Open questions).

### Checksum

`checksum = (0xFC - (sum of all bytes before the checksum)) & 0xFF`, with the sum taken over bytes 0 to 4+N including the start byte. Equivalent check on receive: the sum of all bytes including the checksum equals `0xFC` modulo 256.

Worked example, connect request `FC 5A 01 30 02 CA 01 ??`:

```text
FC + 5A + 01 + 30 + 02 + CA + 01 = 0x254
0x254 & 0xFF                     = 0x54
0xFC - 0x54                      = 0xA8   -> packet: FC 5A 01 30 02 CA 01 A8
```

Worked example, set packet from "Golden vectors" (V4): `FC+41+01+30+10+01+0F+00+01+03+09+03 = 0x19E`, low byte `9E`, `0xFC - 0x9E = 0x5E`.

### Receive rules (library behaviour)

1. Discard bytes until `FC` is seen.
2. Library waits 100 ms after the start byte (equal to one packet time at 2400 baud). A new implementation should instead buffer until N + 6 bytes arrived or a byte timeout expires.
3. Read 4 header bytes. Accept only if offset 2 = `01` and offset 3 = `30`. Offset 1 is not checked here. On rejection the call ends at once; the bytes after the header stay in the UART and the next call scans them for `FC`.
4. Read N payload bytes and the checksum byte. If bytes are missing, the library reads `0xFF` fill and the checksum fails.
5. Checksum mismatch: drop the packet. The consumed bytes are not re-scanned for a start byte.
6. Checksum match: record "last valid packet" time (`lastRecv`), then dispatch on type and `P[0]`. A valid packet of any other type, or a `62` whose `P[0]` is not in the "Info type" table, only refreshes `lastRecv`.

Defect (H-23): the library copies N bytes (N comes from the wire, up to 255) into a 22-byte buffer, so any N of 22 or more overflows it (its debug copy buffer overflows from N = 32). Intended: reject any packet whose N does not fit the receive buffer (known packets have N <= `10`) before reading the payload.

## Connect handshake

Host to unit, once per attempt:

```text
FC 5A 01 30 02 CA 01 A8
```

Unit to host:

```text
FC 7A 01 30 01 00 54
```

Procedure (library `connect()`, ESP32 build):

1. Open the UART (see "Baud fallback"). The library then calls an optional on-connect callback; the legacy firmware sets none.
2. Wait 1000 ms (settle delay).
3. Send the connect request once. (The source contains a commented-out loop for sending it twice; it is not active.)
4. Wait until at least 1000 ms after the send, then read one packet.
5. Success if that packet has type `7A` with a valid checksum. The reply payload is not inspected. `connected = true`.
6. Otherwise `connected = false`, or the 9600 retry (steps 1 to 5) when the baud was auto.

A failed attempt blocks about 2 s (1 s settle + 1 s wait); with the 9600 retry about 4 s. The call never loops forever (H-06).

After a successful connect there is no further setup packet. Polling starts immediately (see "Polling and timing").

## Info requests and replies

### Request

| Offset | Value |
|---|---|
| 0-4 | `FC 42 01 30 10` |
| 5 | info type (table below) |
| 6-20 | `00` x 15 |
| 21 | checksum |

| Info type | Library name | Reply `P[0]` | Decoded by library |
|---|---|---|---|
| `02` | settings | `02` | yes |
| `03` | room temperature | `03` | yes |
| `04` | unknown | `04` | no (ignored) |
| `05` | timers | `05` | yes |
| `06` | status | `06` | yes |
| `09` | standby ("maybe") | `09` | no (ignored) |
| `20`, `22` | function codes part 1 / 2 | `20` / `22` | yes, out of scope |

### Reply envelope

Header `FC 62 01 30 10`, then 16 payload bytes, then checksum (22 bytes). `P[0]` echoes the info type. Bytes not listed below are not decoded by the library.

### Settings reply (`P[0] = 02`)

| P idx | Offset | Meaning | Decoding |
|---|---|---|---|
| 3 | 8 | power | "Power map". Unknown byte gives `OFF`. |
| 4 | 9 | mode and iSee | If `P[4] > 0x08`: `iSee = true` and the mode byte is `P[4] - 0x08`. Else `iSee = false`, mode byte = `P[4]`. Then "Mode map". |
| 5 | 10 | setpoint, legacy encoding | `31 - P[5]` (see "Temperature encodings"). Used only when `P[11] == 0`. |
| 6 | 11 | fan | "Fan map" |
| 7 | 12 | vane | "Vane map" |
| 10 | 15 | wide vane | Low nibble = position ("Wide vane map"). High nibble `8` sets the "wide vane adjustment" flag (see "Quirks"). |
| 11 | 16 | setpoint, extended encoding | If non-zero: `(P[11] - 128) / 2` degrees C, and the extended mode latches on. |
| 1, 2, 8, 9, 12-15 | | not decoded | |

### Room temperature reply (`P[0] = 03`)

| P idx | Offset | Meaning | Decoding |
|---|---|---|---|
| 3 | 8 | room temp, legacy | `10 + P[3]` degrees C for `P[3]` 0..31 (10..41 C). Unknown byte gives 10. |
| 6 | 11 | room temp, extended | If non-zero: `(P[6] - 128) / 2` degrees C. Takes precedence over `P[3]`. |

### Timers reply (`P[0] = 05`)

| P idx | Offset | Field | Decoding |
|---|---|---|---|
| 3 | 8 | timer mode | "Timer mode map" |
| 4 | 9 | on-timer, set | `P[4] x 10` minutes |
| 5 | 10 | off-timer, set | `P[5] x 10` minutes |
| 6 | 11 | on-timer, remaining | `P[6] x 10` minutes |
| 7 | 12 | off-timer, remaining | `P[7] x 10` minutes |

Note the order: on-set (P[4]), off-set (P[5]), on-remaining (P[6]), off-remaining (P[7]).

### Status reply (`P[0] = 06`)

| P idx | Offset | Field | Decoding |
|---|---|---|---|
| 3 | 8 | compressor frequency | raw byte as integer (0..255) |
| 4 | 9 | operating | non-zero is `true` |

### Replies `04` and `09`

Accepted (they refresh the liveness timer) but their content is discarded. Their meaning is unknown to the library.

## Set packet (settings change)

### Layout

| Offset | Value | Notes |
|---|---|---|
| 0-4 | `FC 41 01 30 10` | |
| 5 | `01` | command: set settings |
| 6 | control flags 1 | sum of the bits below |
| 7 | control flags 2 | `01` when wide vane is set |
| 8 | power | "Power map" byte |
| 9 | mode | "Mode map" byte |
| 10 | setpoint, legacy | `31 - degrees C` |
| 11 | fan | "Fan map" byte |
| 12 | vane | "Vane map" byte |
| 13-17 | `00` | |
| 18 | wide vane | "Wide vane map" byte, OR `0x80` if the adjustment flag is latched |
| 19 | setpoint, extended | `degrees C x 2 + 128` |
| 20 | `00` | |
| 21 | checksum | |

### Control flags

| Byte | Bit | Field |
|---|---|---|
| flags 1 (offset 6) | `0x01` | power |
| flags 1 | `0x02` | mode |
| flags 1 | `0x04` | temperature |
| flags 1 | `0x08` | fan |
| flags 1 | `0x10` | vane |
| flags 2 (offset 7) | `0x01` | wide vane |

### Rules implemented by the library

- Delta packet: a field is included (flag set, value byte written) only if the wanted value differs from the last settings reply (the "current" settings). Value bytes of unflagged fields stay `00`.
- Temperature: legacy mode writes offset 10 only; extended mode (latched, see "Temperature encodings") writes offset 19 only and leaves offset 10 at `00`. Both set flag `0x04`.
- The packet is built from the current settings at send time, so a field that already matches is never resent.
- Reply: the unit answers with a type `61` packet. The library treats any valid `61` packet as success. It does not check which fields were acknowledged. No reply (or any other type) within the wait is a failure.

## Remote temperature packet

Lets the host feed an external room temperature to the unit. The legacy firmware never sends it (H-31); it is documented because the library supports it.

| Offset | Value |
|---|---|
| 0-4 | `FC 41 01 30 10` |
| 5 | `07` |
| 6 | `01` = use remote value, `00` = revert to the internal sensor |
| 7 | `(int)(3 + (T - 10) x 2)` where T is rounded to the nearest 0.5 first. `00` when disabling. |
| 8 | `(int)(T x 2 + 128)`. `80` when disabling. |
| 9-20 | `00` |
| 21 | checksum |

- Enabled when `T > 0`; any `T <= 0` produces the disable packet.
- No range check (defect): `T < 10` makes offset 7 negative and it wraps to a byte; `T > 63.5` overflows offset 8. Intended: clamp to the unit's room-temperature range (the library's room-temperature map spans 10 to 41 C).
- The library sends this packet after waiting for the 1000 ms send gap and does not read or check the reply; a reply, if the unit sends one, is consumed by the next normal read. The sources do not show whether the unit answers.
- How often a remote value must be refreshed is not in the sources (Open questions).

## Value maps

Unknown wire bytes decode to the first entry of each table (defect, H-28). Unknown strings on the set side are coerced to the first entry by the library setters (see `hvac-control-model.md`).

### Power

| Byte | String |
|---|---|
| `00` | `OFF` |
| `01` | `ON` |

### Mode

| Byte | String |
|---|---|
| `01` | `HEAT` |
| `02` | `DRY` |
| `03` | `COOL` |
| `07` | `FAN` |
| `08` | `AUTO` |

On receive, subtract `0x08` first when the byte is above `0x08` (iSee). So `09` = HEAT+iSee, `0A` = DRY+iSee, `0B` = COOL+iSee, `0F` = FAN+iSee, `10` = AUTO+iSee. On send the library never adds the iSee offset.

### Fan

| Byte | String |
|---|---|
| `00` | `AUTO` |
| `01` | `QUIET` |
| `02` | `1` |
| `03` | `2` |
| `05` | `3` |
| `06` | `4` |

`04` is unmapped (decodes as `AUTO`).

### Vane (vertical)

| Byte | String |
|---|---|
| `00` | `AUTO` |
| `01` | `1` |
| `02` | `2` |
| `03` | `3` |
| `04` | `4` |
| `05` | `5` |
| `07` | `SWING` |

`06` is unmapped (decodes as `AUTO`).

### Wide vane (horizontal)

| Byte (low nibble) | String |
|---|---|
| `01` | `<<` |
| `02` | `<` |
| `03` | `\|` |
| `04` | `>` |
| `05` | `>>` |
| `08` | `<>` |
| `0C` | `SWING` |

Unknown nibble decodes as `<<`. On send, OR `0x80` into the byte when the adjustment flag is latched.

### Timer mode

| Byte | String |
|---|---|
| `00` | `NONE` |
| `01` | `OFF` |
| `02` | `ON` |
| `03` | `BOTH` |

### Setpoint, legacy encoding

Byte = `31 - degrees C`, whole degrees only, 16 to 31 C:

```text
 C: 31  30  29  28  27  26  25  24  23  22  21  20  19  18  17  16
 B: 00  01  02  03  04  05  06  07  08  09  0A  0B  0C  0D  0E  0F
```

An unknown legacy byte decodes as 31 C.

## Temperature encodings

| Item | Legacy | Extended |
|---|---|---|
| Resolution | 1 C | 0.5 C |
| Setpoint range handled by library | 16 to 31 C | 10 to 31 C (library clamps) |
| Setpoint in settings reply | `P[5]` = `31 - C` | `P[11]` = `2C + 128` (non-zero) |
| Setpoint in set packet | offset 10 = `31 - C` | offset 19 = `2C + 128` |
| Room temperature in reply | `P[3]` = `C - 10` | `P[6]` = `2C + 128` (non-zero) |

Extended mode ("`tempMode`" in the library) switches on the first time a settings reply has `P[11] != 0` and is never switched off until restart. It only changes how setpoints are written (offset 19 instead of 10) and how the wanted temperature is rounded:

| Library rule | Legacy mode | Extended mode |
|---|---|---|
| Wanted temperature accepted by `setTemperature(T)` | if `(int)(T + 0.5)` is in 16..31, keep T unrounded; otherwise store 31 | round T to nearest 0.5, clamp to 10..31 |
| Value written to the packet | `31 - (int)T` (truncation, so 22.9 sends 22) | `(int)(T x 2 + 128)` |

Defects: in legacy mode a wanted value in [15.5, 16) passes the check but yields lookup index -1 and an out-of-bounds read (H-29); a non-integer wanted value never equals the unit's reported integer, which causes repeated resends (H-11).

## Polling and timing

### Constants

| Constant | Value | Meaning |
|---|---|---|
| `PACKET_SENT_INTERVAL_MS` | 1000 ms | Minimum gap after any send before a set/remote/function packet may be sent; also the wait before a reply is read |
| `PACKET_INFO_INTERVAL_MS` | 2000 ms | Minimum gap after any send before the next info request |
| Liveness timeout | 10 000 ms | `10 x PACKET_SENT_INTERVAL_MS` |
| Connect settle delay | 1000 ms | Before the first connect packet (ESP32 build) |
| Read delay after start byte | 100 ms | Inside `readPacket()` |
| `AUTOUPDATE_GRACE_PERIOD_IGNORE_EXTERNAL_UPDATES_MS` | 30 000 ms | See "Wanted and current settings" |
| `TIMER_INCREMENT_MINUTES` | 10 | Timer unit |

"Any send" includes the connect packet. `lastSend` is updated by every packet written.

### Info rotation

Each info request advances a counter through six types, then wraps:

| Step | Info type | Name |
|---|---|---|
| 0 | `02` | settings |
| 1 | `03` | room temperature |
| 2 | `04` | unknown |
| 3 | `05` | timers |
| 4 | `06` | status |
| 5 | `09` | standby |

With one request per 2 s, a full rotation takes 12 s, so each value is refreshed every 12 s at best. After a successful set (ack), the counter is reset to step 0 when auto update is off; when auto update is on, a one-off settings request (`02`) is sent instead and the counter is not changed.

### Main polling step (`sync()`)

One call does at most one of the following, checked in this order:

1. If not connected, or no valid packet for more than 10 s: run the connect procedure (blocking, see "Connect handshake").
2. Else if a reply is pending and at least 1000 ms passed since the last send: read and handle all bytes available in the UART.
3. Else if auto update is on, the first settings reply was received, and wanted settings differ from current settings: run `update()` (below).
4. Else if at least 2000 ms passed since the last send: send the next info request.

A reply is "pending" from every write until a packet read actually runs. The flag is cleared only inside the packet reader. If step 2 finds no byte in the UART the flag stays set and step 2 repeats on every call, so nothing is sent until a byte arrives or the 10 s liveness timeout forces a reconnect (a silent unit stalls the driver; it does not retry the send).

Step 3 pre-empts step 4: while wanted differs from current, no info request is sent, the rotation is paused, and current is refreshed only by the one settings request that follows each acknowledged set (H-41).

The library never reads sooner than 1000 ms after a send; a real implementation may read as soon as bytes arrive, as long as it keeps the send spacing.

### `update()` (send wanted settings)

1. Wait until 1000 ms passed since the last send.
2. Read and handle everything in the UART (flush stale replies).
3. Build and send the set packet from wanted vs current.
4. Wait until 1000 ms after the send, read one packet.
5. If it is type `61`: success. With auto update on, wait until 2000 ms after the send and send one settings info request (`02`); the reply is handled on a later poll. With auto update off, reset the rotation to step 0. Return true.
6. Otherwise return false. Wanted settings are kept and `update()` runs again on the next poll (no retry limit; see "The 30 s grace hack"). Only one packet is read, so any other packet queued ahead of the ack also counts as failure.

## Connection state and loss detection

| Rule | Behaviour |
|---|---|
| Connected flag set | When the connect procedure gets a valid `7A` packet (also set if a `7A` packet is seen anywhere in `readPacket()`) |
| Connected flag cleared | Only when a connect attempt fails |
| Liveness | Every packet with a valid checksum (any type, including ignored `04` and `09` replies) refreshes the last-received time |
| Loss detection | `now - lastReceived > 10 000 ms` makes the next poll run the full connect procedure |
| Initial liveness value | construction time minus 10 s (stale at once; irrelevant because the flag starts false) |
| Failed `update()` | Does not drop the connection |
| Stale data | Settings and status keep their last values; nothing is cleared on loss |

Legacy application behaviour (not library): when `isConnected()` is false, `loop()` calls `sync()` only once per 60 s (`HP_RETRY_INTERVAL_MS`); the first attempt at boot is immediate. While connected, `sync()` runs on every loop pass.

## Wanted and current settings

The library keeps two copies of the settings struct:

| Copy | Written by | Meaning |
|---|---|---|
| current | every settings reply (`P[0] = 02`) | what the unit reports |
| wanted | `set...()` calls, plus adoption rules below | what the host wants the unit to be |

A setter stores the value (unknown strings become the first map entry, see `hvac-control-model.md`) and records the time (`lastWanted`). `update()` runs when wanted differs from current (compares power, mode, temperature, fan, vane, wide vane, iSee).

### Adoption: wanted := current

On each settings reply, wanted is overwritten with current when either condition holds:

| Condition | Effect |
|---|---|
| First settings reply since boot (`firstRun`) | Wanted copies the unit's state; commands set before this are lost |
| Auto update and external update both on, and `now - lastWanted > 30 000 ms` | Any change made on the unit (remote control) is accepted; also drops any command that still has not been applied |

### Auto update and external update

| Flag | Enabled by | Effect |
|---|---|---|
| auto update | `enableAutoUpdate()` | `sync()` sends wanted settings by itself (step 3 of the poll) |
| external update | `enableExternalUpdate()` (also enables auto update) | Allows adoption after the 30 s grace period |

The legacy firmware calls `enableExternalUpdate()`, so both are on.

### The 30 s grace hack

Within 30 s after the latest setter call, unit-side changes are not adopted. Wanted still differs from current, so the next poll sends wanted again and the change made with the remote control is reverted. After 30 s without a setter call the next settings reply adopts the unit's state: within about 3 s while a set is being retried (each ack triggers a settings request), up to 12 s otherwise.

Consequences:

- A command that the unit acknowledges but does not apply is retried (about every 3 s) for about 30 s and then silently dropped.
- If the unit never sends a `61` ack, no settings reply is ever requested (step 3 pre-empts the rotation), so adoption never happens: the set is resent until the unit answers, and the 10 s liveness rule repeatedly forces a reconnect (inferred from the code, H-41).
- Every setter call restarts the window, even when the value equals the unit's state. A client that sends commands more often than every 30 s prevents adoption permanently, and every remote-control change is reverted (H-12).

## Quirks to preserve or consciously drop

| Quirk | Detail |
|---|---|
| Wide vane adjustment flag | Settings reply `P[10]` high nibble equal to `8` latches `wideVaneAdj = true` (any other nibble clears it). When the host writes the wide vane, it ORs `0x80` into offset 18 if the flag is set. The latest settings reply overwrites the flag every time. |
| iSee | Read-only. Derived from `P[4] > 0x08`. The set packet never writes it; whether a mode write on an iSee unit keeps iSee on is not known. iSee is part of the wanted-versus-current comparison, so an iSee flip alone makes `update()` send a set packet with no flag set (offsets 6 and 7 both `00`), repeated until adoption (H-42). |
| Extended temperature latch | See "Temperature encodings". Never reset. |
| Unknown bytes | Map to the first entry of the table (H-28). |
| Replies `04`, `09` | Accepted and counted as liveness, content ignored. |
| Set ack check | Any valid `61` packet counts, even for an older request. |
| Debug packet hook | The library offers a callback for every sent packet and every received packet with a valid checksum. Received packets are always reported with length 22, even for shorter ones, and the tail is uninitialised stack data (H-30). |

## Function-code packets (out of scope)

Installer function codes (tested on PVA air handlers only). Documented for completeness; the rewrite does not need them.

| Packet | Bytes |
|---|---|
| Get part 1 | info request with offset 5 = `20` |
| Get part 2 | info request with offset 5 = `22` |
| Reply | type `62`, `P[0]` = `20` or `22`, N = `0x10`, `P[1..15]` = 15 function bytes (accepted only if N = `0x10`) |
| Set part 1 | `FC 41 01 30 10 1F` + 15 data bytes at offsets 6..20 + checksum |
| Set part 2 | `FC 41 01 30 10 21` + 15 data bytes + checksum |
| Function byte | `((code - 100) << 2) + value`; code 101..128, value 1..3 |
| Set sanity rules | Data byte at offset 20 must be `00`; bytes at offsets 6..19 must be non-zero |

## Golden vectors

All checksums below were computed with the formula above. Use them for codec tests; "decode" lines give the expected parse result.

### Requests (host to unit)

| ID | Description | Bytes |
|---|---|---|
| V1 | Connect request | `FC 5A 01 30 02 CA 01 A8` |
| V2 | Info request settings (`02`) | `FC 42 01 30 10 02 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 7B` |
| V3 | Info request room temp (`03`) | `FC 42 01 30 10 03 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 7A` |
| V4 | Set: power ON, mode COOL, 22 C (legacy), fan `2`. Flags 1 = `0F` | `FC 41 01 30 10 01 0F 00 01 03 09 03 00 00 00 00 00 00 00 00 00 5E` |
| V5 | Set: 22.5 C in extended mode only. Flags 1 = `04`, offset 19 = `AD` | `FC 41 01 30 10 01 04 00 00 00 00 00 00 00 00 00 00 00 00 AD 00 CC` |
| V6 | Set: wide vane `>` with adjustment flag. Flags 2 = `01`, offset 18 = `84` | `FC 41 01 30 10 01 00 01 00 00 00 00 00 00 00 00 00 00 84 00 00 F8` |
| V7 | Set: power OFF only | `FC 41 01 30 10 01 01 00 00 00 00 00 00 00 00 00 00 00 00 00 00 7C` |
| V8 | Set: vane SWING only | `FC 41 01 30 10 01 10 00 00 00 00 00 07 00 00 00 00 00 00 00 00 66` |
| V9 | Remote temperature 22.5 C (offset 7 = `1C`, offset 8 = `AD`) | `FC 41 01 30 10 07 01 1C AD 00 00 00 00 00 00 00 00 00 00 00 00 AD` |
| V10 | Remote temperature disable | `FC 41 01 30 10 07 00 00 80 00 00 00 00 00 00 00 00 00 00 00 00 F7` |

Checksums of the other info requests (same layout as V2, only offset 5 and checksum differ):

| Offset 5 | `04` | `05` | `06` | `09` | `20` | `22` |
|---|---|---|---|---|---|---|
| Checksum | `79` | `78` | `77` | `74` | `5D` | `5B` |

### Replies (unit to host)

| ID | Description | Bytes |
|---|---|---|
| R1 | Connect reply | `FC 7A 01 30 01 00 54` |
| R2 | Settings reply, legacy encoding | `FC 62 01 30 10 02 00 00 01 03 09 03 00 00 00 03 00 00 00 00 00 48` |
| R3 | Settings reply, extended + iSee + wide vane adjustment | `FC 62 01 30 10 02 00 00 01 10 00 00 07 00 00 83 AD 00 00 00 00 13` |
| R4 | Room temperature reply, extended 22.5 C | `FC 62 01 30 10 03 00 00 0C 00 00 AD 00 00 00 00 00 00 00 00 00 A1` |
| R5 | Room temperature reply, legacy 22 C | `FC 62 01 30 10 03 00 00 0C 00 00 00 00 00 00 00 00 00 00 00 00 4E` |
| R6 | Status reply | `FC 62 01 30 10 06 00 00 1E 01 00 00 00 00 00 00 00 00 00 00 00 38` |
| R7 | Timers reply | `FC 62 01 30 10 05 00 00 03 06 0C 03 09 00 00 00 00 00 00 00 00 37` |
| R8 | Set reply, 22-byte form (typical length assumed) | `FC 61 01 30 10 01 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 5D` |
| R9 | Set reply, short form (also valid for the library) | `FC 61 01 30 01 00 6D` |

Expected decode:

| ID | Result |
|---|---|
| R2 | power ON, mode COOL, setpoint 22 C, fan `2`, vane AUTO, wide vane `\|`, iSee false, adjustment false, extended latch stays false |
| R3 | power ON, mode AUTO, iSee true, setpoint 22.5 C (from `P[11] = AD`; `P[5]` ignored), fan AUTO, vane SWING, wide vane `\|`, adjustment true, extended latch on |
| R4 | room temperature 22.5 C |
| R5 | room temperature 22.0 C |
| R6 | compressor frequency 30, operating true |
| R7 | timer mode BOTH, on-set 60 min, off-set 120 min, on-remaining 30 min, off-remaining 90 min |
| R8, R9 | set acknowledged |

## Minimum behaviour of a fake heat pump

| Host sends | Fake answers |
|---|---|
| Type `5A` | Type `7A` (R1) |
| Type `42`, offset 5 = t | Type `62` with `P[0] = t` and the data for t (R2 to R7); for `04` and `09` any 16 bytes |
| Type `41`, offset 5 = `01` | Apply flagged fields from the payload, answer type `61` (R8). Settings replies then show the new values. |
| Type `41`, offset 5 = `07` | Store or clear the remote temperature; answer type `61` (assumed, the library ignores any answer) |
| Bad checksum, wrong offsets 2/3, unknown type | No answer |

Reply latency must stay below about 900 ms to be read by the library's timing (it reads 1000 ms after the send). Any fake must also be able to emit R3 style data (extended setpoint, iSee, adjustment bit) to test the latches.

## Open questions

- The real length byte of type `61` replies from the unit is not in the sources (R8 assumes `10`, R9 shows the short form). The library accepts any length.
- The reply payload of `7A` is assumed `00`; the library does not inspect it.
- How long the unit keeps using a remote temperature without a refresh, and whether it answers a remote-temperature packet at all, are not in the sources.
- Whether a set packet without the iSee offset on the mode byte keeps iSee active on iSee units is unknown.
- The meaning of settings-reply bytes `P[1]`, `P[2]`, `P[8]`, `P[9]`, `P[12..15]` and of replies `04` and `09` is not in the sources.
- Electrical level shifting for the 5 V CN105 signals is not in the sources.
