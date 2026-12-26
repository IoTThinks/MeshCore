# Battery Control

Battery control can adjust the behaviour of repeaters, room servers and companions based on battery level.
- The repeater steps down through power levels as the battery voltage drops, and steps back up once the battery has recovered. This saves power on solar or battery-powered nodes, so the devices stays alive and reachable instead of draining completely.

## Levels

Example: `batcontrol 3100 3300 3500`

| Level | Battery | Action |
|---|---|---|
| Normal (`NORMAL`) | at or above `<suspend-mV>`, e.g. >= 3.30 V<br>(coming back from Suspend: at or above `<resume-mV>`, e.g. >= 3.50 V) | Everything on: forwarding, adverts, CLI, display. |
| Suspend (`SUSPENDED`) | below `<suspend-mV>`, e.g. < 3.30 V | Forwarding off:<br>- does not forward packets<br>- does not answer discovery requests<br>- reports itself as disabled (same as `set repeat off`)<br>Its own scheduled adverts and remote CLI access keep working. No advert is sent at boot, and the display is not turned on at boot (the user button still turns it on). |
| Hibernate | below `<hibernate-mV>`, e.g. < 3.10 V | Deep sleep for 30 minutes, then reboot and check again. Stays in this loop until the battery is at or above `<hibernate-mV>`. |

- The battery must reach `<resume-mV>` to leave Suspend. The gap between `<suspend-mV>` and `<resume-mV>` prevents the level from toggling back and forth.
- Hibernate is left by rebooting. At boot, the battery is read and the level is applied straight away: below `<hibernate-mV>` the repeater goes back to sleep before starting the display UI or sending its advert; below `<suspend-mV>` it starts in Suspend.
- After a brownout reset (ESP32: the battery voltage collapsed under load and reset the chip), the repeater starts in Suspend even if the battery now reads at or above `<suspend-mV>`. It leaves Suspend the normal way, at `<resume-mV>`. Below `<hibernate-mV>` it still hibernates. The screen stays off from the start of the boot (no "Please wait..."); the user button still turns it on.

## Commands

| Command | Description |
|---|---|
| `batcontrol` | Shows the current battery voltage, the level (`NORMAL` / `SUSPENDED`) and the configured thresholds. |
| `batcontrol off` | Disables battery control. |
| `batcontrol <suspend-mV> <resume-mV>` | Enables Normal and Suspend levels. Hibernate is off. |
| `batcontrol <hibernate-mV> <suspend-mV> <resume-mV>` | Enables all levels. |

## Examples

```
batcontrol 3300 3500
```

Forwarding stops below 3.30 V and starts again at 3.50 V.

```
batcontrol 3100 3400 3600
```

Same, and the repeater hibernates below 3.10 V.

## Behaviour

- All values must be within 2000–5000 mV, and `<hibernate-mV>` < `<suspend-mV>` < `<resume-mV>`.
- The battery is read every 30 seconds; each reading is the average of 10 samples. The level only changes after 3 consecutive readings asking for the same level, which filters out voltage sag during TX and ADC noise. At boot the level is applied from one reading, without waiting.
- If the battery drops below several thresholds at once, the repeater goes straight to the deepest level (e.g. from Normal directly to Hibernate).
- When new thresholds are set, the current voltage is checked immediately (Normal or Suspend; never Hibernate from the CLI).
- On nRF52, the 30-minute hibernate sleep is a delay with the peripherals off, followed by a reboot.
- Brownout detection is ESP32 only. The nRF52 does not report a brownout separately from a normal power-on.
- A reading of 0 mV, from a board without battery measurement, never changes the level.
- The setting is independent of `set repeat on/off` and is saved in the node preferences, so it survives a reboot.
