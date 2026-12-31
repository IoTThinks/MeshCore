# MeshCore Repeater — Packet Filter Engine

The filter engine allows fine-grained control over which packets a repeater forwards. Rules are evaluated in order — the first matching rule wins. If no rule matches, the default policy (`mode`) applies.

The engine supports two independent profiles. Only the active profile evaluates packets. Profiles and the active selection survive reboot.

Rules are stored in `/filter_rules.json`. If the format changes between firmware versions, the file is automatically discarded and rules start fresh. The old binary `/filter_rules.bin` format is no longer read; rules from that format must be entered again.

---

## Build flag

The filter is compiled in with `-D PACKET_FILTER=1`, which is set in `[arduino_base]` in the main `platformio.ini`.

To leave it out completely (no code, no RAM, no `filter` CLI command), add `-D PACKET_FILTER=0` to the `build_flags` of a board or env. The later `-D` wins. A build where `PACKET_FILTER` is not defined at all also leaves the filter out.

ESP32 and nRF52 repeaters with the packet filter include [advert rate limits](#advert-rate-limits) by default. Use `-D PACKET_ADVERT_THROTTLE=0` to omit the limiter and free its RAM, or `-D PACKET_ADVERT_THROTTLE=1` to include it on another platform.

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
| `filter ratelimit advert` | Show [advert rate limits](#advert-rate-limits) for this profile |
| `filter ratelimit advert client <hours> [count]` | Allow 1 or 2 adverts per client key in 3, 6 or 12 hours |
| `filter ratelimit advert infra <hours> [count]` | Allow 1 or 2 adverts per infrastructure key in 6, 12 or 24 hours |
| `filter ratelimit advert <group> off` | Disable one group |
| `filter ratelimit advert burst` | Show shared limits, available tokens and drops per group |
| `filter ratelimit advert burst <group> <capacity> <seconds>` | Set a group's token capacity and seconds per token (1–255 each) |
| `filter ratelimit advert burst <group> off` | Disable only the shared limit for one group |
| `filter ratelimit advert stats` | Show decisions and estimated TX airtime saved |
| `filter ratelimit advert stats reset` | Reset counters and saved airtime, keeping the current limits and history |
| `filter ratelimit advert clear [group]` | Forget admissions and refill buckets for one group or both, keeping counters and settings |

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

The [advert limiter](#advert-rate-limits) saves its settings separately. Its commands do not require `filter confirm` and leave any pending rule or profile change and its deadline untouched.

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

## Advert rate limits

A busy node can send several different adverts in a few minutes. The repeater can still process each update locally while limiting how often it forwards that node's adverts. A shared limit also controls bursts from many different keys. Both groups start **off**.

### Set a limit

Run these commands on the repeater to allow two adverts per client and one per infrastructure node in a 12-hour window.

```text
filter ratelimit advert client 12 2
filter ratelimit advert infra 12 1
filter ratelimit advert
```

With profile 1 active, the last command should return `advert p1* client=2/12h infra=1/12h storage=ok`. The star marks the active profile. Changes take effect immediately without using a rule slot or requiring `filter enable`.

The first number is the window in hours. The optional second number is the allowance per public key, either `1` or `2`. Omitting it always selects the group default, even if you previously chose a different allowance.

| Group | Type in the signed advert | Default count | Window in hours |
|---|---|---:|---|
| `client` | Chat (Companion) or Sensor | 2 | `3`, `6`, `12`, `off` |
| `infra` | Repeater, Room or any other type | 1 | `6`, `12`, `24`, `off` |

In this example, a Companion can announce itself and immediately send a location update. If it sends four distinct adverts in quick succession with a fresh history, the first two pass and the next two are suppressed. Each admission expires with its own 15-minute time slice. Dropped adverts never extend the window.

To allow two infrastructure adverts in 24 hours, use `filter ratelimit advert infra 24 2`. To return to one in 24 hours, use `filter ratelimit advert infra 24`.

### Limit bursts across different senders

Each enabled group shares a token bucket across all its keys, routes and regions. Each admission costs one token. The bucket starts full and recovers gradually, up to its capacity. These commands restore the defaults for the selected profile.

```text
filter ratelimit advert burst client 10 30
filter ratelimit advert burst infra 16 15
filter ratelimit advert burst
```

Clients can use ten tokens immediately and recover one every 30 seconds. Infrastructure has sixteen tokens and recovers one every 15 seconds. Both values are integers from 1 to 255. The second value is the time to recover **one** token in seconds. With no further traffic, a completely empty bucket refills in five minutes for clients and four minutes for infrastructure at these settings.

An empty bucket blocks forwarding before the key enters the Bloom filter. A per-key rejection leaves the token available for another sender. During heavy traffic a legitimate new sender can also be held back. Check the burst counters before tightening the limit.

Run `filter ratelimit advert burst` to see settings and live counters. In this example, clients have two tokens left and four adverts have been held back by the shared limit.

```text
burst p1*
client=10/30s left=2 drop=4
infra=16/15s left=16 drop=0
```

`left` counts whole tokens. The burst `drop` counts only empty-bucket rejections and is included in the total `drop` in `stats`. A group marked `idle` has no active window or belongs to the inactive profile. A burst setting alone does not enable a group. Use `filter ratelimit advert burst client off` to keep only the per-key allowance for clients. Use `filter ratelimit advert client off` to disable both checks for clients.

### Check the effect

Run `filter ratelimit advert stats` to see the active profile's counters. In this example the repeater suppressed two of nine client adverts.

```text
advert p1
client active=~7 admit=7 drop=2 (22%)
infra active=~48 admit=48 drop=1 (2%)
saved=~3.8s
```

- `active` estimates how many admitted adverts are still in the window. One key can count twice when the allowance is two. A `?` means at least one time slice is saturated.
- `admit` and `drop` count forwarding decisions since the last reset. The percentage is `drop / (admit + drop)` for that group. Large values use `+` and `-` to fit one reply. Disabled groups do not count traffic.
- `saved` estimates the total TX airtime avoided across both groups, including the path hash this repeater would add. Missing estimates contribute zero. An admission still counts if the radio later fails to transmit.

### Start a new measurement or clear history

| Command | Effect on the active profile |
|---|---|
| `filter ratelimit advert stats reset` | Zero `admit`, `drop`, drop percentages and `saved` for both groups. Existing limits stay in force and `active` can still be nonzero. |
| `filter ratelimit advert clear client` | Give all clients their full allowance again. |
| `filter ratelimit advert clear infra` | Give all infrastructure nodes their full allowance again. |
| `filter ratelimit advert clear` | Give both groups their full allowances again. |

Clearing history also refills the selected buckets and keeps all cumulative statistics. A stats reset clears both groups' burst drop counters and preserves tokens and history. To start completely fresh, use `clear` and `stats reset` together. These commands only affect RAM. An explicit inactive profile returns `inactive` and changes nothing.

### Profiles and disabling limits

Commands use the active profile. For example, `filter 2 ratelimit advert infra 24` updates profile 2 without switching to it. Use `filter 2 ratelimit advert` to check its settings. Only the active profile has live statistics.

A remote `filter set profile` switches rules and advert limits together. Send `filter confirm` within five minutes to keep the selection. If the switch times out, the limiter follows the restored profile. Rolling back a rule within the same profile preserves advert history, tokens and counters.

Limit and burst changes save immediately over USB and radio, even during a pending switch. Use an explicit profile number to choose which profile to update.

To disable both limits on the active profile, run both commands. Use just one to leave the other group unchanged.

```text
filter ratelimit advert client off
filter ratelimit advert infra off
```

- `filter clear` clears ordinary rules and leaves advert limits in place.
- Rebooting or switching profiles clears history and counters and refills both buckets. Changing a window or count on the active profile resets only that group. Changing only a burst setting refills that bucket and keeps per-key history and counters. Reapplying the same settings preserves all state.
- Earlier hours-only and per-key settings retain their windows and counts on upgrade. Enabled groups automatically gain the default shared limits. The next settings change writes the new MAT3 format. Older builds cannot read MAT3. Check both profiles after a downgrade.
- The repeater saves both profiles' limits in `/advert.bin`. If you see `storage=backup`, check the recovered settings. With `storage=error`, neither copy was valid and the limits start off. Reconfigure each profile.

### What gets counted

Packet rules such as `filter add drop advtype eq sensor` run first. A rule that drops an advert prevents local processing and consumes no allowance or token. The limiter runs after signature verification, local advert processing and the usual forwarding checks. It only acts on flood and transport flood adverts. A packet that matches an `allow` rule still goes through these checks. Direct packets and the repeater's own adverts are unaffected.

Each group tracks the origin's full public key across routes and regions. The sender declares its type. A change of group uses the other group's history. The limiter skips adverts with a missing type byte or incomplete location or feature data.

Rotating Bloom filters use 6 KiB of bit arrays (2 KiB for clients and 4 KiB for infrastructure) plus a small amount of bookkeeping, even with both groups off. A match can occasionally suppress an eligible advert. The current 15-minute slice counts toward the window. An entry in a 12-hour window therefore lasts between 11 h 45 min and 12 h. This avoids holding back the next scheduled advert just because the previous one arrived partway through a slice.

Jason Huebert's [advert limiter](https://github.com/jhuebert/MeshCore/blob/06cfe8023bbf0e47cd45ae70303ea342d15d43ca/FILTER.md#cutting-advert-noise-rate-limiter) inspired the rotating Bloom filters. The two profiles come from Michael Gjelsø's [packet filter](https://github.com/IoTThinks/MeshCore/pull/40).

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
