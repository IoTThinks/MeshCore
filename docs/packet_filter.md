# MeshCore Repeater — Packet Filter Engine

The filter engine allows fine-grained control over which packets a repeater forwards. Rules are evaluated in order — the first matching rule wins. If no rule matches, the default policy (`mode`) applies.

The engine supports two independent profiles. Only the active profile evaluates packets. Profiles and the active selection survive reboot.

Rules are stored in `/filter_rules.json`. If the format changes between firmware versions, the file is automatically discarded and rules start fresh. The old binary `/filter_rules.bin` format is no longer read; rules from that format must be entered again.

---

## Build flag

The filter is compiled in with `-D PACKET_FILTER=1`, which is set in `[arduino_base]` in the main `platformio.ini`.

To leave it out completely (no code, no RAM, no `filter` CLI command), add `-D PACKET_FILTER=0` to the `build_flags` of a board or env. The later `-D` wins. A build where `PACKET_FILTER` is not defined at all also leaves the filter out.

---

## Filter Builder

`packet_filter_builder.html` is a single-file web page that builds the rules from menus and outputs the `filter` commands ready to paste. Open it in a browser; no install or server is needed. It enforces the limits listed below, can save/open setups as JSON, calculates channel hashes from a `#name`, and (in Chrome or Edge) can read the current rules from a repeater over USB.

---

## Profiles

```
filter set profile 1    → switch active profile to 1 (default at first boot)
filter set profile 2    → switch active profile to 2
filter profile          → show active profile number
```

A typical use is profile 1 as a normal blacklist and profile 2 as a lockdown whitelist.

---

## Commands

All commands are prefixed with `filter`. Commands operate on the active profile by default. Prefix with `1` or `2` to target a specific profile.

| Command | Description |
|---|---|
| `filter add <action> <field> [<op> <value>] [and ...]` | Add rule to active profile |
| `filter 1 add ...` / `filter 2 add ...` | Add rule to specific profile |
| `filter edit <id> <action> <field> ...` | Replace a rule in place — same syntax as `add` |
| `filter del <id>` | Delete rule by ID |
| `filter disable <id>` | Temporarily disable a rule |
| `filter enable <id>` | Re-enable a disabled rule |
| `filter list [<page>]` | List rules — page 0 by default |
| `filter 1 list` / `filter 2 list` | List rules in specific profile |
| `filter clear` | Delete all rules in active profile |
| `filter mode <allow\|drop>` | Set default policy for active profile |
| `filter 1 mode drop` / `filter 2 mode allow` | Set mode for specific profile |
| `filter set profile <1\|2>` | Switch active profile |
| `filter profile` | Show active profile number (and any unconfirmed change) |
| `filter confirm` | Save a remote change to the active profile — see below |

> Rules are added **disabled** by default. Use `filter enable <id>` to activate them.

> A command with extra or misplaced text returns an error and changes nothing. The profile number goes right after `filter`: `filter 2 clear`, not `filter clear 2`.

### Editing a rule

`filter edit <id>` replaces rule `<id>` with a new rule, written exactly as after `filter add`. The rule keeps its ID, its place in the order and its on/off state, so there is no need to delete it, add it again and enable it.

```
filter list
0 allow repeater
1 drop payload eq grptxt
filter edit 1 drop payload eq grptxt and hops gt 2
OK - rule 1 updated (enabled)
```

Tip: copy the rule from `filter list` (leave out the ID and any `*`) and change what you need. `filter 2 edit <id> ...` edits a rule in profile 2. Editing an empty slot gives `Err - rule <id> not in use`.

---

## Confirming remote changes

A remote CLI command that changes how the **active** profile filters is applied at once but **not saved**. This holds in both `allow` and `drop` mode, because a drop rule on an `allow` profile can lock out the remote CLI too (for example `drop payload eq txt`). If the change locks you out, it undoes itself:

- If you still get replies, send `filter confirm` within 5 minutes. The change is then saved.
- Without `filter confirm`, the repeater goes back to the saved rules after 5 minutes.
- A restart before `filter confirm` also goes back to the saved rules, because nothing was written to flash.

```
filter enable 0
OK - rule 0 enabled
Not saved: 'filter confirm' within 300s
filter confirm
OK - filter changes saved
```

Commands that are held: `set profile`, and `mode`, `enable`, `disable`, `del` and `clear` on the active profile, plus `edit` of an enabled rule on the active profile. While a change is held, every further remote change is held too and restarts the 5-minute window, so one `filter confirm` at the end of a batch is enough.

Saved at once over the remote CLI, when nothing is held: `add` (new rules are added disabled), `edit` of a disabled rule, and changes to the profile that is not active.

Commands on the local USB console are always saved at once and end any hold, because the USB console is never filtered. `filter profile` shows the time left while a change is held.

The time can be changed at build time with `-D FILTER_CONFIRM_TIMEOUT_MS=<ms>` (default `300000`).

---

## Actions

| Token | Description |
|---|---|
| `drop` | Drop the packet — do not forward |
| `allow` | Allow the packet — forward it |

---

## Fields

| Token | Matches | Operators | Notes |
|---|---|---|---|
| `route` | Route type | `eq` `neq` | |
| `payload` | Payload type | `eq` `neq` `gt` `lt` | |
| `hops` | Number of entries in the path: hops passed for flood and trace packets, hops left for other direct packets | `eq` `neq` `gt` `lt` | |
| `pathsize` | Path hash size in bytes (1–3) | `eq` `neq` `gt` `lt` | |
| `path` | Last repeater in the path: for flood packets the one it was heard from, for direct packets the last one before the destination (not meaningful for `trace`) | `eq` `neq` | OR-list; primary field only |
| `channel` | Channel hash byte | `eq` `neq` | OR-list; GRP_TXT/GRP_DATA only; primary field only |
| `snr` | SNR in whole dB | `eq` `neq` `gt` `lt` | Prefer over `rssi` for flood packets |
| `rssi` | RSSI in dBm | `eq` `neq` `gt` `lt` | May be inaccurate for delayed flood packets |
| `repeater` | Management payload types | *(no op/value)* | Primary field only; see below |
| `scope` | Named region (transport scope) | *(no op)* | Case-sensitive name |
| `advtype` | Node type announced in an advert | `eq` `neq` `gt` `lt` | Adverts only; `nodetype` is accepted as an alias; see below |

---

## Operators

| Token | Meaning |
|---|---|
| `eq` | Equal to |
| `neq` | Not equal to |
| `gt` | Greater than |
| `lt` | Less than |

---

## AND conditions

A rule can combine multiple conditions with `and`. All conditions must match for the rule to fire.

```
filter add <action> <field> [<op> <value>] [and <field> <op> <value>] [and source <hash> ...] [and scope <name>]
```

**Available AND conditions:**

| AND keyword | Description |
|---|---|
| `and <field> <op> <value>` | Scalar field — maximum one per rule |
| `and source <id> [...]` | OR-list of sender ids, 1–3 bytes each (start of the sender's public key) |
| `and scope <name>` | Named region — packet must belong to this scope |

**Restrictions:**
- `path`, `channel`, `repeater` and `scope` cannot be used as scalar AND fields
- The scalar AND field must differ from the primary field
- `source` and `scope` can be combined freely with any primary field and with each other

**`advtype` as AND condition:** `advtype` is a scalar field, so it can be the one scalar AND condition, e.g. `and advtype eq chat`.

**`source` check coverage:**

| Payload type | Sender in packet | Bytes compared |
|---|---|---|
| `anonreq` | Full public key (`payload[1..32]`) | All bytes of the id (1–3) |
| `advert` | Full public key (`payload[0..31]`) | All bytes, **only for 2- and 3-byte ids**. With 1-byte ids adverts auto-pass (unchanged behaviour, so `allow repeater and source 0xNN` still lets every advert through) |
| `req`, `resp`, `txt`, `path` | 1-byte src_hash (`payload[1]`) | First byte only, whatever the id length |
| everything else (`ack`, `ctrl`, `grptxt`, `grpdata`, …) | None | Auto-pass |

The 1-byte src_hash in `req`/`resp`/`txt`/`path` is fixed by the packet format (`PATH_HASH_SIZE = 1`) and does not follow the mesh's 1/2/3-byte path hash setting. A source condition on those types also hits every other node with the same first public-key byte.

---

## `repeater` field

Matches all management payload types needed to maintain control over the repeater:
`advert`, `txt`, `req`, `resp`, `ack`, `anonreq`, `path`, `ctrl`

No operator or value — just `repeater`. Primarily useful in `drop` mode.

```
filter add allow repeater                             ← allow all management traffic
filter add allow repeater and source 0x6D             ← only from sender 0x6D
filter add allow repeater and source 0xAA 0xBB 0xCC  ← OR-list of senders
filter add allow repeater and scope myregion          ← only within a scope
filter add allow repeater and source 0x6D and scope myregion
```

---

## `scope` field

Matches packets whose transport scope matches a named region in the repeater's region map. Region names are **case-sensitive**.

```
filter add allow scope myregion          ← primary field
filter add allow payload eq grptxt and scope myregion  ← scope as AND condition
```

Only matches scoped packets (`tflood`/`tdirect`). Direct packets (`direct`/`flood`) have no transport scope and auto-pass the scope AND condition.

---

## `advtype` field

`advtype` (advert type) was called `nodetype` in earlier versions. `nodetype` is still accepted as an alias, but `filter list` shows `advtype`.

Matches the node type a node announces in its advert: the low nibble of the flags byte, the first byte of the advert's app data (`payload[100]`, after the 32-byte public key, 4-byte timestamp and 64-byte signature). Values follow `ADV_TYPE_*` in `helpers/AdvertDataHelpers.h`.

Only `advert` packets can match. Every other payload type, and an advert with no app data, never matches — also with `neq`. So `advtype neq repeater` means "adverts from nodes that are not repeaters", not "everything except repeater adverts".

```
filter add drop advtype eq chat and hops gt 2   ← drop chat-node adverts from more than 2 hops away
filter add drop advtype eq sensor               ← drop all sensor adverts
filter add allow advtype eq repeater            ← let repeater adverts through a lockdown
```

> The filter runs before the repeater handles the packet. A dropped advert is not forwarded **and** not learned by the repeater itself, so those nodes will not show up in its neighbour list.

> On an `advtype` rule, `and source` needs 2- or 3-byte ids. With a 1-byte id it always passes, so the rule hits that node type from every sender: `filter add drop advtype eq chat and source 0xA1B2C3`.

---

## Values

### `route` values

| Token | Constant |
|---|---|
| `tflood` | `ROUTE_TYPE_TRANSPORT_FLOOD` |
| `flood` | `ROUTE_TYPE_FLOOD` |
| `direct` | `ROUTE_TYPE_DIRECT` |
| `tdirect` | `ROUTE_TYPE_TRANSPORT_DIRECT` |

### `payload` values

| Token | Constant | Description |
|---|---|---|
| `req` | `PAYLOAD_TYPE_REQ` | Request |
| `resp` | `PAYLOAD_TYPE_RESPONSE` | Response |
| `txt` | `PAYLOAD_TYPE_TXT_MSG` | Direct text / remote CLI command |
| `ack` | `PAYLOAD_TYPE_ACK` | Acknowledgement |
| `advert` | `PAYLOAD_TYPE_ADVERT` | Node advertisement |
| `grptxt` | `PAYLOAD_TYPE_GRP_TXT` | Group text message |
| `grpdata` | `PAYLOAD_TYPE_GRP_DATA` | Group data packet |
| `anonreq` | `PAYLOAD_TYPE_ANON_REQ` | Anonymous request / login |
| `path` | `PAYLOAD_TYPE_PATH` | Path packet |
| `trace` | `PAYLOAD_TYPE_TRACE` | Trace packet |
| `multi` | `PAYLOAD_TYPE_MULTIPART` | Multipart packet |
| `ctrl` | `PAYLOAD_TYPE_CONTROL` | Control/discovery packet |
| `raw` | `PAYLOAD_TYPE_RAW_CUSTOM` | Raw custom packet |

Numeric values are also accepted, e.g. `5` or `0x05`.

### `advtype` values

| Token | Constant | Node |
|---|---|---|
| `none` | `ADV_TYPE_NONE` (0) | No type set |
| `chat` | `ADV_TYPE_CHAT` (1) | Chat node / companion |
| `repeater` | `ADV_TYPE_REPEATER` (2) | Repeater |
| `room` | `ADV_TYPE_ROOM` (3) | Room server |
| `sensor` | `ADV_TYPE_SENSOR` (4) | Sensor |

Numeric values 0–15 are also accepted, for future node types. `filter list` shows types 5–15 as numbers.

### `path` values

OR-list of hex strings. Hash size is auto-detected from character count:

| Hex chars | Bytes | Example |
|---|---|---|
| 2 | 1 | `AB` |
| 4 | 2 | `ABBA` |
| 6 | 3 | `ABBA11` |

All hashes in a rule must be the same size. The size must match the network's hash size.

```
filter add drop path eq AB              ← single 1-byte hash
filter add drop path eq AB CD EF        ← any of three 1-byte hashes
filter add drop path eq ABBA CDCD       ← any of two 2-byte hashes
```

### `channel` values

OR-list of hex bytes, with or without `0x` prefix (never decimal). Only applies to `grptxt` and `grpdata`.

```
filter add drop channel eq 0xAB
filter add drop channel eq 0x81 0x11 0x22
```

### `source` values

OR-list of up to 4 sender ids in hex. An id is the first 1, 2 or 3 bytes of the sender's public key. All ids in one rule must have the same size (otherwise `Err - mixed hash sizes in rule`).

```
filter add allow repeater and source 0x6D
filter add allow repeater and source 0xAA 0xBB 0xCC 0xDD
filter add drop payload eq anonreq and source 0xA1B2C3
filter add drop payload eq advert and source 0xA1B2C3 0x0F1E2D
```

A longer id hits fewer nodes by mistake, but only where the packet carries more than one byte of the sender (see the coverage table above). For `req`, `resp`, `txt` and `path` only the first byte is compared, whatever the id length.

### `snr` values

Signed integer in whole dB, e.g. `-10` or `5`.

> Prefer `snr` over `rssi` for flood packet rules — RSSI may be inaccurate for packets that have been queued in the inbound buffer.

### `rssi` values

Signed integer in dBm, e.g. `-110`. Reliable for direct packets; may be stale for flood packets.

---

## Default mode

Each profile has its own default policy applied when no rule matches:

| Token | Behaviour |
|---|---|
| `allow` | Forward the packet *(default at first boot)* |
| `drop` | Drop the packet |

---

## `filter list` output

Page size adapts dynamically. The header shows the profile number and `*` if active.

```
p1* mode:allow rules:3/8
0 drop payload eq grptxt
1 drop route eq tflood and hops gt 5
2* drop snr lt -10
```

```
p2 mode:drop rules:6/8 pg1/2
0 allow repeater and source 0x6D
1 allow scope myregion
-> filter 2 list 1
```

- `p1*` — profile 1, currently active
- `*` after rule ID — rule is disabled
- Pages are 0-indexed in commands, 1-indexed in output

---

## Examples

### Block group messages from 1-byte-path nodes (keeps DMs)
```
filter add drop pathsize eq 1 and payload eq grptxt
filter add drop pathsize eq 1 and payload eq grpdata
```

### Block direct messages from a specific sender
```
filter add drop payload eq txt and source 0xBB
```

> `source` cannot single out a sender of group messages: `grptxt`/`grpdata` carry no readable sender hash, so the condition passes for all of them.

### Stop answering a node's anonymous requests (e.g. an observer's neighbour/region scan)
```
filter add drop payload eq anonreq and source 0xA1B2C3
```

An observer that scans its neighbours sends a zero-hop `anonreq` to each one, and every reply costs airtime. `anonreq` carries the sender's full public key, so a 3-byte id singles out one node. The filter runs before the repeater handles the packet, so the repeater does not send its (large) region-list reply. **This also blocks logins from that key.**

### Block a node's adverts
```
filter add drop payload eq advert and source 0xA1B2C3
```

Use a 2- or 3-byte id: with a 1-byte id the source condition auto-passes on adverts and the rule would drop every advert.

### Allow a private channel through a lockdown
```
filter add allow channel eq 0xBB
```

### Lockdown profile — allow only management traffic from known sender
```
filter 2 mode drop
filter 2 add allow repeater and source 0x6D
filter 2 add allow scope myregion
filter 2 enable 0
filter 2 enable 1
filter set profile 2
```

Over the remote CLI, send `filter confirm` after `filter set profile 2` once you see that you still get replies. The same goes for `filter set profile 1`.

Return to normal:
```
filter set profile 1
```

### Write to a specific profile without switching
```
filter 2 add drop payload eq grptxt
filter 2 mode drop
filter 2 list
filter 2 clear
```

### Stop distant chat-node adverts but keep repeater adverts
```
filter add drop advtype eq chat and hops gt 3
```

### Combined AND conditions
```
filter add drop channel eq 0x11 0x22 and hops gt 8
filter add drop snr lt -10 and rssi lt -100
filter add allow repeater and source 0xAB 0xCD and scope myregion
```

---

## JSON file format

```json
{ap:1,pa:{mode:0,ra:{...},...},pb:{mode:1,ra:{...},...}}
```

| Key | Description |
|---|---|
| `ap` | Active profile (0 = profile 1, 1 = profile 2) |
| `pa` / `pb` | Profile 1 / Profile 2 |
| `mode` | Default policy (0=allow, 1=drop) |
| `ra`..`rh` | Rules 0–7 |

Per rule keys:

| Key | Field |
|---|---|
| `act` | Action (0=drop, 1=allow) |
| `fld` | Field (0=route 1=payload 2=hops 3=pathsize 4=path 5=channel 6=snr 7=rssi 8=repeater 9=scope 10=advtype) |
| `op` | Operator (0=eq 1=neq 2=gt 3=lt) |
| `val` | Scalar value |
| `af` / `aop` / `av` | Scalar AND field / operator / value (`af` 255 = none) |
| `ch` / `ch_n` | Channel hashes (4-byte blob) / count |
| `path` / `pl` / `pn` | Path hashes (12-byte blob) / hash length / count |
| `src` / `src_n` | First byte of each source id (4-byte blob) / count |
| `srt` / `sl` | Bytes 2–3 of each source id (8-byte blob) / id length (missing or 0 = 1 byte) |
| `scn` | Scope name (string, max 15 chars, case-sensitive) |
| `en` / `use` | Enabled / in use (true/false) |

---

## Limits

| Parameter | Value |
|---|---|
| Profiles | 2 |
| Maximum rules per profile | 8 |
| Maximum scalar AND conditions per rule | 1 |
| Maximum path hashes per rule | 4 |
| Maximum channel hashes per rule | 4 |
| Maximum source ids per AND condition | 4 |
| Source id size | 1, 2 or 3 bytes — all ids in a rule must be the same size |
| Path hash size | 1, 2 or 3 bytes — all hashes in a rule must be the same size |
| Scope name length | Max 15 characters, case-sensitive |
| `path` / `channel` / `repeater` / `scope` as scalar AND field | Not supported |
