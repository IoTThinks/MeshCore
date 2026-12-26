# Battery Control

Battery control changes what the repeater does based on its battery voltage. It steps down as the battery drains and steps back up once the battery has recovered, so solar or battery nodes stay alive instead of draining completely.

## Levels

| Level | Battery | What it does |
|---|---|---|
| Normal | at or above `<suspend-mV>` | Everything is working. |
| Suspended | below `<suspend-mV>` | Screen off at boot and no repeat forwarding. |
| Hibernated | below `<hibernate-mV>` | Deep sleep for 30 minutes, reboot, check again. |

- To leave Suspended level, the battery must reach `<resume-mV>`. The gap prevents toggling.
- The battery is read every 30 s. The level changes after 3 readings in a row (about 1–1.5 min), so short drops during TX are ignored. At boot it is set from one reading.
- After a brownout reset (ESP32), the repeater boots in Suspended level.
- A board that reads 0 mV never changes level.

## Commands

| Command | Description |
|---|---|
| `batcontrol` | Shows the battery, the level, the thresholds and `susp_pkts` (packets not forwarded in Suspend since boot). |
| `batcontrol off` | Disables battery control (default). |
| `batcontrol <suspend-mV> <resume-mV>` | Normal and Suspended level only. |
| `batcontrol <hibernate-mV> <suspend-mV> <resume-mV>` | All levels. |

Battery control is off by default. Values: 2000–5000 mV, hibernate-mV < suspend-mV < resume-mV. The settings are persisted across reboots.

> [!CAUTION]
> Choose `<hibernate-mV>` carefully based on your battery type and reading. In Hibernate the repeater is unreachable: no forwarding, no remote CLI, and it goes back to sleep right after each boot. It only comes back when the battery reads at or above `<hibernate-mV>`.
> - If the value is too high, or the board reads the battery too low, the repeater can hibernate even with a usable battery and stay offline.
> - Before enabling it, check the reading with `batcontrol` against a multimeter, and correct it with `set adc.multiplier` if needed.
> - To recover a hibernating node, connect USB (the charger raises the battery voltage), then change the `<hibernate-mV>` to the right value.
> - If unsure, leave Hibernate off: `batcontrol <suspend-mV> <resume-mV>`.

## Example

```
batcontrol 3100 3300 3500
```

| Battery | Level |
|---|---|
| 3.50 V and up | Normal |
| 3.30–3.50 V | Keeps the current level (stays Normal or stays Suspend), so it doesn't switch back and forth. |
| 3.10–3.30 V | Suspended mode |
| below 3.10 V | Hibernate mode |

```
batcontrol
batt:4296 mV, NORMAL (hibernate<3100, suspend<3300, resume>=3500 mV), susp_pkts:0
```

With `set repeat off`, the reply ends with `repeat off`. Nothing is forwarded, and `susp_pkts` does not count:

```
batcontrol
batt:4296 mV, NORMAL (hibernate<3100, suspend<3300, resume>=3500 mV), susp_pkts:0, repeat off
```
