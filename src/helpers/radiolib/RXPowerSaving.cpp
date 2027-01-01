// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Jarosław Domański, https://github.com/Dom4n
//
// RXPS: window calculator for the RXPS levels.
// Written for Kevin Le's (IoTThinks) MeshCore PowerSaving firmware.
// Overview, usage and version history: src/helpers/radiolib/RXPowerSaving.h

#include "RXPowerSaving.h"
#include <math.h>

static uint32_t ceilRxPowerSavingValue(float value) {
  uint32_t rounded = (uint32_t)value;
  return value > (float)rounded ? rounded + 1 : rounded;
}

// The calculator uses the SX1262's 15.625 us ticks and truncates the
// microsecond value on the way in, so a period of 10013 us is really 10000 us
// on air while the CLI happily reports 10013. Snapping to the nearest tick and
// returning the smallest microsecond value that still lands on it makes the
// reported periods the ones the hardware runs - which matters here, because the
// register value turned out to be what a duty-cycle defect keys on, not the
// microseconds we asked for.
static uint32_t rxPowerSavingTickToUs(uint64_t tick) {
  if (tick == 0) tick = 1;
  return (uint32_t)((tick * 125 + 7) / 8);            // ceil(tick * 15.625)
}

static uint32_t snapRxPowerSavingToTick(uint32_t us) {
  return rxPowerSavingTickToUs(((uint64_t)us * 8 + 62) / 125);   // nearest
}

// Rounding the listen window to the *nearest* tick can shave a few microseconds
// off, and the timer guard below has no room to give: it must hold with the
// register values the radio actually runs. So that one rounds up.
static uint32_t snapRxPowerSavingUpToTick(uint32_t us) {
  return rxPowerSavingTickToUs(((uint64_t)us * 8 + 124) / 125);  // ceil
}

bool isValidRxPowerSavingPeriod(uint32_t us) {
  return us >= RX_POWERSAVING_MIN_PERIOD_US && us <= RX_POWERSAVING_MAX_PERIOD_US;
}

uint8_t rxPowerSavingPreambleForSF(uint8_t sf) {
  return sf <= 8 ? 32 : 16;
}

bool isRxPowerSavingNumeric(const char* value) {
  if (value == nullptr || *value == 0) return false;
  while (*value) {
    if (*value < '0' || *value > '9') return false;
    value++;
  }
  return true;
}

float rxPowerSavingCaptureCost(const RxPowerSavingControl* control) {
  return control != nullptr ? control->rxPowerSavingCaptureCostSymbols()
                            : RX_POWERSAVING_CAPTURE_COST_SYMBOLS;
}

uint32_t rxPowerSavingTransition(const RxPowerSavingControl* control) {
  return control != nullptr ? control->rxPowerSavingTransitionUs()
                            : RX_POWERSAVING_TRANSITION_US;
}

bool calcRxPowerSavingLevel(uint8_t level, uint8_t sf, float bw, uint8_t preamble,
                            uint32_t* rx_us, uint32_t* sleep_us,
                            float capture_cost_symbols, uint32_t transition_us) {
  if (rx_us == nullptr || sleep_us == nullptr || level < 1 ||
      level > RX_POWERSAVING_RISKY_WORKING_MAX_LEVEL || sf < 5 || sf > 12 ||
      !isfinite(bw) || bw <= 0.0f || !isfinite(capture_cost_symbols) ||
      capture_cost_symbols <= 0 || capture_cost_symbols >= preamble || transition_us >= RX_POWERSAVING_MAX_PERIOD_US || (preamble != 16 && preamble != 32)) {
    return false;
  }
  const bool unguarded = isRxPowerSavingUnguardedLevel(level);

  const float symbol_us = (1000.0f * (float)(1UL << sf)) / bw;
  if (!isfinite(symbol_us) || symbol_us * 64.0f > (float)(UINT32_MAX / 8)) return false;
  // Worst case a preamble starts the instant an RX window closes, so the part
  // that survives into the next window is `preamble - sleep`. The absolute
  // limit is therefore reached when that equals the chip's capture cost; the
  // unguarded levels are pinned to geometries measured at or past that point,
  // which is why they still need it.
  const float sleep_edge_symbols = (float)preamble - capture_cost_symbols;

  float sleep_symbols;
  float rx_symbols = 0.0f;      // only used by the unguarded levels
  if (unguarded) {
    // Kept on the old interpolation because that is the geometry the bench
    // measured: overdrive is the top of the profile, and `riskyWorkingMax` is
    // the point past it where delivery started to fall.
    float amount = 1.0f;
    if (isRxPowerSavingRiskyWorkingMaxLevel(level)) {
      const float virtual_level = preamble == 16 ? RX_POWERSAVING_RISKY_WORKING_MAX_VIRTUAL_P16
                                                 : RX_POWERSAVING_RISKY_WORKING_MAX_VIRTUAL_P32;
      amount = (virtual_level - 1.0f) / 9.0f;
    }
    const float rx_start_symbols = preamble == 16 ? 12.0f : 16.0f;
    const float sleep_start_symbols = preamble == 16 ? 2.0f : 15.0f;
    rx_symbols = rx_start_symbols + amount * (8.0f - rx_start_symbols);
    sleep_symbols = sleep_start_symbols + amount * (sleep_edge_symbols - sleep_start_symbols);
  } else {
    // Guarded levels state their catch directly, so the sleep is just what is
    // left of the preamble - no capture cost involved. The pad makes the node
    // catch a fifth of a symbol more than promised.
    const float catch_symbols = rxPowerSavingLevelCatch(level, preamble);
    // A level that undertakes to catch less than this radio needs to latch is
    // not usable: say so rather than return a geometry that cannot work.
    if (catch_symbols < capture_cost_symbols) return false;
    sleep_symbols = (float)preamble - catch_symbols - RX_POWERSAVING_MARGIN_PAD_SYMBOLS;
    if (sleep_symbols < 0.0f) sleep_symbols = 0.0f;
  }

  *sleep_us = (uint32_t)(sleep_symbols * symbol_us);

  // Below the hardware floor the duty cycle cannot be armed at all: the driver
  // returns -708 and the wrapper quietly runs continuous RX, so the node keeps
  // reporting power saving while spending full RX current. Just above that the
  // SX1262 arms with ERR_NONE and then detects no preambles at all, which is
  // worse. Measured floor: 6050-6100 us dead, 6200 us and up lossless.
  const uint32_t min_sleep_us = transition_us + RX_POWERSAVING_MIN_SLEEP_MARGIN_US;
  if (*sleep_us < min_sleep_us) {
    if ((float)min_sleep_us > sleep_edge_symbols * symbol_us) {
      // Even zero margin would not fit above the floor: no level of this
      // profile can duty cycle at this SF/BW. Say so instead of returning
      // something that will silently fall back.
      return false;
    }
    // The floor eats into the margin. Levels below it collapse onto one point;
    // the reply still reports the periods, so the loss of margin is visible.
    *sleep_us = min_sleep_us;
  }
  *sleep_us = transition_us + snapRxPowerSavingToTick(*sleep_us - transition_us);

  // Nominal timer guard: preamble + header <= 2*RX + sleep (register periods).
  // SX1262 applies its measured timer workaround separately when arming RXPS,
  // including manual periods and P32 senders received with the P16 profile.
  const float sync_symbols =
      sf <= 6 ? RX_POWERSAVING_SYNC_SYMBOLS_LOW_SF : RX_POWERSAVING_SYNC_SYMBOLS;
  const float need_us =
      ((float)preamble + sync_symbols + RX_POWERSAVING_HEADER_SYMBOLS +
       RX_POWERSAVING_TIMER_SLACK_SYMBOLS) * symbol_us;
  // Work in the radio's own units: the driver truncates (sleep - transition) to
  // 15.625 us ticks, so the microsecond difference overstates the programmed
  // sleep by up to one tick - enough to leave the condition short on every
  // level of a profile.
  const uint32_t sleep_ticks = ((*sleep_us - transition_us) * 8) / 125;
  const float programmed_sleep_us = (float)sleep_ticks * RX_POWERSAVING_TICK_US;

  if (unguarded) {
    *rx_us = ceilRxPowerSavingValue(rx_symbols * symbol_us);
  } else {
    const float min_rx_us = (need_us - programmed_sleep_us) / 2.0f;
    *rx_us = ceilRxPowerSavingValue(min_rx_us > 0.0f ? min_rx_us : symbol_us);
  }

  *rx_us = snapRxPowerSavingUpToTick(*rx_us);
  return true;
}

void ensureRxPowerSavingDefaults(uint32_t* rx_us, uint32_t* sleep_us) {
  if (!isValidRxPowerSavingPeriod(*rx_us)) *rx_us = RX_POWERSAVING_DEFAULT_RX_US;
  if (!isValidRxPowerSavingPeriod(*sleep_us)) *sleep_us = RX_POWERSAVING_DEFAULT_SLEEP_US;
}

// A short preamble limits the gap between usable RX windows. The initial
// listen window only needs to trigger detection. The SX1262 wrapper separately
// extends reception through the header of a long (P32) packet.
static bool optimizedWindow(uint8_t sf, float bw, float capture, uint32_t transition_us,
                            uint32_t* rx_us, uint32_t* sleep_us) {
  if (sf < 5 || sf > 8 || !isfinite(bw) || bw < 7.8f || bw > 500.0f ||
      capture != RX_POWERSAVING_CAPTURE_COST_SYMBOLS) return false;

  const double symbol_ticks = 64.0 * (1UL << sf) / bw;
  // Bound by the symbol durations at SF8/BW500 and SF5/BW7.8.
  if (symbol_ticks < 0.512 * 64.0 || symbol_ticks > 4.103 * 64.0) return false;
  const double listen = sf <= 6 ? 6.0 : 4.0;
  // Reserve two extra symbols for arrivals just before sleep and 0.2 symbol of timing margin.
  const double gap = 16.0 - capture - 2.0 - 0.2;
  const double sleep_ticks = floor(gap * symbol_ticks - transition_us * 8.0 / 125);
  if (sleep_ticks < RX_POWERSAVING_MIN_SLEEP_MARGIN_US * 8.0 / 125) return false;

  // Round listening up and the gap down. RadioLib subtracts startup once.
  *rx_us = rxPowerSavingTickToUs((uint32_t)ceil(listen * symbol_ticks));
  *sleep_us = transition_us + rxPowerSavingTickToUs((uint32_t)sleep_ticks);
  return true;
}

uint8_t rxPowerSavingDriverLevel(uint8_t level, uint8_t sf, float bw,
                                 const RxPowerSavingControl* control) {
  if (level != RX_POWERSAVING_OPTIMIZED) return level;
  uint32_t rx, sleep;
  return optimizedWindow(sf, bw, rxPowerSavingCaptureCost(control),
                         rxPowerSavingTransition(control), &rx, &sleep)
      ? 0 : RX_POWERSAVING_BALANCED_LEVEL;
}

bool recalcRxPowerSavingFromLevel(uint8_t level, uint8_t sf, float bw, uint8_t preamble,
                                  uint32_t* rx_us, uint32_t* sleep_us,
                                  float capture_cost_symbols, uint32_t transition_us) {
  if (level == RX_POWERSAVING_OPTIMIZED) {
    if (optimizedWindow(sf, bw, capture_cost_symbols, transition_us, rx_us, sleep_us)) return true;
    level = RX_POWERSAVING_BALANCED_LEVEL;
    preamble = RX_POWERSAVING_PROFILE_PREAMBLE;
  }
  if (level < 1 || level > RX_POWERSAVING_RISKY_WORKING_MAX_LEVEL) return false;
  if (preamble == 0) preamble = rxPowerSavingPreambleForSF(sf);

  uint32_t calculated_rx_us = 0;
  uint32_t calculated_sleep_us = 0;
  if (!calcRxPowerSavingLevel(level, sf, bw, preamble, &calculated_rx_us, &calculated_sleep_us,
                              capture_cost_symbols, transition_us) ||
      !isValidRxPowerSavingPeriod(calculated_rx_us) ||
      !isValidRxPowerSavingPeriod(calculated_sleep_us)) {
    return false;
  }

  *rx_us = calculated_rx_us;
  *sleep_us = calculated_sleep_us;
  return true;
}

bool normalizeRxPowerSavingConfig(RxPowerSavingConfig* config, uint8_t sf, float bw,
                                  float capture_cost_symbols, uint32_t transition_us) {
  if (config == nullptr || sf < 5 || sf > 12 || !isfinite(bw) || bw <= 0) return false;
  RxPowerSavingConfig proposed = *config;
  proposed.enabled = proposed.enabled ? 1 : 0;
  if (proposed.level > RX_POWERSAVING_OPTIMIZED) {
    proposed.level = RX_POWERSAVING_BALANCED_LEVEL;
  }
  if (proposed.preamble != 0 && proposed.preamble != 16 && proposed.preamble != 32) {
    proposed.preamble = RX_POWERSAVING_PROFILE_PREAMBLE;
  }
  if (proposed.level == 0) {
    if (!isValidRxPowerSavingPeriod(proposed.rx_us) ||
        !isValidRxPowerSavingPeriod(proposed.sleep_us)) return false;
  } else if (!recalcRxPowerSavingFromLevel(proposed.level, sf, bw, proposed.preamble,
                                         &proposed.rx_us, &proposed.sleep_us,
                                         capture_cost_symbols, transition_us)) {
    return false;
  }
  *config = proposed;
  return true;
}

bool applyRxPowerSavingConfig(RxPowerSavingConfig* config, uint8_t sf, float bw,
                              RxPowerSavingControl* control) {
  if (config == nullptr) return false;
  const bool valid = !config->enabled || normalizeRxPowerSavingConfig(
      config, sf, bw, rxPowerSavingCaptureCost(control), rxPowerSavingTransition(control));
  if (control == nullptr) return !config->enabled;
  control->setRxPowerSavingLevel(rxPowerSavingDriverLevel(config->level, sf, bw, control));
  const bool accepted = control->setRxPowerSaving(
      config->enabled && valid, config->rx_us, config->sleep_us);
  control->setRxPowerSavingConfigError(!valid);
  return valid && accepted;
}
