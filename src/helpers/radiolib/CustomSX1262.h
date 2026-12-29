#pragma once

#include <RadioLib.h>
#include "MeshCore.h"

// PowerSaving variant
#include "RXPowerSaving.h"   // MC_TCXO_DELAY_US
#include "SX1262RxPowerSaving.h"   // SX1262SymbolTimeout

#ifndef SX126X_REGISTER_PATCH
  #define SX126X_REGISTER_PATCH 2
#endif

class CustomSX1262 : public SX1262 {
  uint32_t _preambleMillis = 66;
  uint32_t _maxPayloadMillis = 3934;
  uint32_t _activityAt = 0;
  bool _headerSeen = false;

#if SX126X_REGISTER_PATCH
  bool _agcRetained = false;

  // Semtech's retention list holds four big-endian addresses after the count.
  // Keep other entries and only publish a larger count after verifying the data.
  bool retainGainAndAgc(uint16_t reg) {
    constexpr uint16_t base = RADIOLIB_SX126X_REG_RX_GAIN_RETENTION_0;
    uint8_t list[9], check[9];
    if (readRegister(base, list, sizeof(list)) || list[0] > 4) return false;
    const uint8_t oldCount = list[0];
    const uint16_t required[] = {RADIOLIB_SX126X_REG_RX_GAIN, reg};
    for (uint16_t addr : required) {
      uint8_t i = 0;
      while (i < list[0] && (list[1 + 2*i] << 8 | list[2 + 2*i]) != addr) ++i;
      if (i < list[0]) continue;
      if (i == 4) return false;
      list[1 + 2*i] = addr >> 8;
      list[2 + 2*i] = addr & 0xFF;
      ++list[0];
    }
    if (list[0] == oldCount) return true;
    const uint8_t offset = 1 + 2*oldCount, size = 2*(list[0] - oldCount);
    if (writeRegister(base + offset, list + offset, size) ||
        readRegister(base + offset, check, size) || memcmp(list + offset, check, size)) return false;
    return !writeRegister(base, list, 1) && !readRegister(base, check, 1) && check[0] == list[0];
  }
#endif

  public:
    // PowerSaving variant
    // The sleep -> RX transition RadioLib subtracts from a duty-cycle sleep.
    // Protected in the RadioLib base, so the RXPS layer reads it through here.
    uint32_t getTcxoDelay() const { return tcxoDelay; }

    CustomSX1262(Module *mod) : SX1262(mod) { }

    // PowerSaving variant
    // RadioLib's begin() installs its own 5000 us TCXO startup delay and
    // setTCXO() does not recalibrate, so MeshCore's value has to be written
    // afterwards and the RC calibrations redone against the new clock-gating
    // window. Overriding begin() puts that in one place: every variant reaches
    // the radio through this class, whether it calls std_init() or begin()
    // directly, so no target.cpp or variant .ini has to know about it.
    int16_t begin(float freq = 434.0, float bw = 125.0, uint8_t sf = 9, uint8_t cr = 7,
                  uint8_t syncWord = RADIOLIB_SX126X_SYNC_WORD_PRIVATE, int8_t power = 10,
                  uint16_t preambleLength = 8, float tcxoVoltage = 1.6,
                  bool useRegulatorLDO = false) {
      int16_t state = SX1262::begin(freq, bw, sf, cr, syncWord, power, preambleLength,
                                    tcxoVoltage, useRegulatorLDO);
      if (state == RADIOLIB_ERR_NONE) state = applyMeshCoreTcxoDelay();
      return state;
    }

    // PowerSaving variant
    // Read tcxoVoltage back from the chip object rather than from the argument:
    // begin() zeroes it when it falls back to an XTAL, and re-asserting a TCXO
    // supply on DIO3 for a board that has none would be worse than a long delay.
    int16_t applyMeshCoreTcxoDelay() {
      if (tcxoVoltage <= 0.0f) return RADIOLIB_ERR_NONE;
      int16_t state = setTCXO(tcxoVoltage, MC_TCXO_DELAY_US);
      RADIOLIB_ASSERT(state);
      state = calibrate(RADIOLIB_SX126X_CALIBRATE_ALL);
      delay(50);
      return state;
    }

  #ifdef RP2040_PLATFORM
    bool std_init(SPIClassRP2040* spi = NULL)
  #else
    bool std_init(SPIClass* spi = NULL)
  #endif
    {
  #ifdef SX126X_DIO3_TCXO_VOLTAGE
      float tcxo = SX126X_DIO3_TCXO_VOLTAGE;
  #else
      float tcxo = 1.6f;
  #endif

  #ifdef LORA_CR
      uint8_t cr = LORA_CR;
  #else
      uint8_t cr = 5;
  #endif

  #ifdef SX126X_USE_REGULATOR_LDO
      constexpr bool useRegulatorLDO = SX126X_USE_REGULATOR_LDO;
  #else
      constexpr bool useRegulatorLDO = false;
  #endif

      MESH_DEBUG_PRINTLN("SX1262 regulator requested: %s", useRegulatorLDO ? "LDO" : "DC-DC");

  #if defined(P_LORA_SCLK)
    #ifdef NRF52_PLATFORM
      if (spi) { spi->setPins(P_LORA_MISO, P_LORA_SCLK, P_LORA_MOSI); spi->begin(); }
    #elif defined(RP2040_PLATFORM)
      if (spi) {
        spi->setMISO(P_LORA_MISO);
        //spi->setCS(P_LORA_NSS); // Setting CS results in freeze
        spi->setSCK(P_LORA_SCLK);
        spi->setMOSI(P_LORA_MOSI);
        spi->begin();
      }
    #else
      if (spi) spi->begin(P_LORA_SCLK, P_LORA_MISO, P_LORA_MOSI);
    #endif
  #endif
      int status = begin(LORA_FREQ, LORA_BW, LORA_SF, cr, RADIOLIB_SX126X_SYNC_WORD_PRIVATE, LORA_TX_POWER, 16, tcxo, useRegulatorLDO);
      // if radio init fails with -707/-706, try again with tcxo voltage set to 0.0f
      if (status == RADIOLIB_ERR_SPI_CMD_FAILED || status == RADIOLIB_ERR_SPI_CMD_INVALID) {
        MESH_DEBUG_PRINTLN("SX1262 init failed with error %d, retrying with TCXO at 0.0V", status);
        tcxo = 0.0f;
        status = begin(LORA_FREQ, LORA_BW, LORA_SF, cr, RADIOLIB_SX126X_SYNC_WORD_PRIVATE, LORA_TX_POWER, 16, tcxo, useRegulatorLDO);
      }
      if (status != RADIOLIB_ERR_NONE) {
        Serial.print("ERROR: radio init failed: ");
        Serial.println(status);
        return false;  // fail
      }
    
      setCRC(1);
  
  #ifdef SX126X_CURRENT_LIMIT
      setCurrentLimit(SX126X_CURRENT_LIMIT);
  #endif
  #ifdef SX126X_DIO2_AS_RF_SWITCH
      setDio2AsRfSwitch(SX126X_DIO2_AS_RF_SWITCH);
  #endif
  #ifdef SX126X_RX_BOOSTED_GAIN
      setRxBoostedGainMode(SX126X_RX_BOOSTED_GAIN);
  #endif
  #if defined(SX126X_RXEN) || defined(SX126X_TXEN)
    #ifndef SX126X_RXEN
      #define SX126X_RXEN RADIOLIB_NC
    #endif
    #ifndef SX126X_TXEN
      #define SX126X_TXEN RADIOLIB_NC
    #endif
      setRfSwitchPins(SX126X_RXEN, SX126X_TXEN);
  #endif 

      applyAgcLockupFix();

      MESH_DEBUG_PRINTLN("SX1262 status=0x%02X device_errors=0x%04X", getStatus(), getDeviceErrors());

      return true;  // success
    }

    // RadioLib's persistent gain setter replaces the entire retention list.
    // applyAgcLockupFix() retains gain and the selected register together.
    int16_t setRxBoostedGainMode(bool enabled, bool persist = true) {
      // RadioLib caches the request before writing and does not check the gain.
      const bool previous = rxBoostedGainMode;
      const uint8_t expected = enabled ? RADIOLIB_SX126X_RX_GAIN_BOOSTED : RADIOLIB_SX126X_RX_GAIN_POWER_SAVING;
      int16_t state = RADIOLIB_ERR_SPI_WRITE_FAILED;
      for (uint8_t attempt = 0; attempt < 2; ++attempt) {
        state = SX1262::setRxBoostedGainMode(enabled, persist && !SX126X_REGISTER_PATCH);
        if (state) continue;
        uint8_t gain = 0;
        state = readRegister(RADIOLIB_SX126X_REG_RX_GAIN, &gain, 1);
        if (state) continue;
        if (gain == expected) return RADIOLIB_ERR_NONE;
        state = RADIOLIB_ERR_SPI_WRITE_FAILED;
      }
      rxBoostedGainMode = previous;
      return state;
    }

    // Patch 2 uses the STM32WL workaround. Patch 1 sets bit 0 of 0x08B5.
    void applyAgcLockupFix() {
    #if SX126X_REGISTER_PATCH
      constexpr uint16_t reg = SX126X_REGISTER_PATCH == 2 ? 0x08A3 : 0x08B5;
      uint8_t value, check;
      _agcRetained = false;
      if (readRegister(reg, &value, 1)) return;
      value = SX126X_REGISTER_PATCH == 2 ? (value & 1) : (value | 1);
      if (writeRegister(reg, &value, 1) || readRegister(reg, &check, 1) || check != value) return;
      _agcRetained = retainGainAndAgc(reg);
    #endif
    }

    int16_t startReceive() override {
      // include the PREAMBLE_DETECTED irq bit in reported flags
      return SX1262::startReceive(RADIOLIB_SX126X_RX_TIMEOUT_INF, RADIOLIB_IRQ_RX_DEFAULT_FLAGS | (1UL << RADIOLIB_IRQ_PREAMBLE_DETECTED), RADIOLIB_IRQ_RX_DEFAULT_MASK, 0);
    }

    // PowerSaving variant
    // symbolTimeout 0 turns the symbol timeout off. It is written from standby,
    // before RadioLib stages RX; the wrapper sets it back to 0 when it stops.
    int16_t startReceiveDutyCycle(uint32_t rxPeriod, uint32_t sleepPeriod,
                                  RadioLibIrqFlags_t irqFlags = RADIOLIB_IRQ_RX_DEFAULT_FLAGS,
                                  RadioLibIrqFlags_t irqMask = RADIOLIB_IRQ_RX_DEFAULT_MASK,
                                  uint8_t symbolTimeout = 0) {
      int16_t state = standby();
      RADIOLIB_ASSERT(state);
    #if SX126X_REGISTER_PATCH
      // Retry a failed setup within the wrapper's bounded RXPS arm attempts.
      if (!_agcRetained) {
        applyAgcLockupFix();
        if (!_agcRetained) return RADIOLIB_ERR_SPI_WRITE_FAILED;
      }
    #endif
      state = setRxSymbolTimeout(symbolTimeout);
      RADIOLIB_ASSERT(state);
      state = SX1262::startReceiveDutyCycle(rxPeriod, sleepPeriod, irqFlags, irqMask);
      if (state == RADIOLIB_ERR_NONE) {
        // RadioLib stages RX through standby, which leaves a host-controlled
        // RXEN switch in IDLE. Set it back to RX for the whole duty-cycle;
        // boards without an external RXEN table are unaffected.
        this->mod->setRfSwitchState(Module::MODE_RX);
      }
      return state;
    }

    // PowerSaving variant
    bool isChipBusy() {
      uint32_t busy = this->mod->getGpio();
      return busy != RADIOLIB_NC && this->mod->hal->digitalRead(busy);
    }

    bool isReceiving() {
      uint32_t irq = getIrqFlags();
      bool preamble = irq & RADIOLIB_SX126X_IRQ_PREAMBLE_DETECTED; // bit 2
      bool header   = irq & RADIOLIB_SX126X_IRQ_HEADER_VALID;      // bit 4
      bool hdrErr   = irq & RADIOLIB_SX126X_IRQ_HEADER_ERR;        // bit 5
      uint32_t now  = millis();
      if (hdrErr) {
        clearIrqFlags(RADIOLIB_SX126X_IRQ_PREAMBLE_DETECTED | RADIOLIB_SX126X_IRQ_HEADER_VALID | RADIOLIB_SX126X_IRQ_HEADER_ERR | RADIOLIB_SX126X_IRQ_SYNC_WORD_VALID);
        _activityAt = 0;
        _headerSeen = false;
        return false;
      }
      if (!header && _headerSeen) {
        // something cleared the header flag, reset our state.
        _activityAt = 0; _headerSeen = false;
        return false;
      }

      if (header) {
        if (!_headerSeen) { _headerSeen = true; _activityAt = now; };
        if (now - _activityAt > _maxPayloadMillis) {
          MESH_DEBUG_PRINTLN("Clearing header IRQ after %ums", _maxPayloadMillis);
          clearIrqFlags(RADIOLIB_SX126X_IRQ_PREAMBLE_DETECTED | RADIOLIB_SX126X_IRQ_HEADER_VALID | RADIOLIB_SX126X_IRQ_HEADER_ERR | RADIOLIB_SX126X_IRQ_SYNC_WORD_VALID);
          _activityAt = 0; _headerSeen = false;
          return false;
        }
        return true;
      }
      if (preamble) {
        if (_activityAt == 0) _activityAt = now;
        if (now - _activityAt > _preambleMillis) {
          clearIrqFlags(RADIOLIB_SX126X_IRQ_PREAMBLE_DETECTED);
          _activityAt = 0;
          MESH_DEBUG_PRINTLN("Clearing preamble IRQ after %ums", _preambleMillis);

          return false;
        }
        return true;
      }
      _activityAt = 0; _headerSeen = false;
      return false;
    }

    // PowerSaving variant
    int16_t stopRTC() {
      uint8_t rtcStop = 0x00;
      int16_t state = writeRegister(RADIOLIB_SX126X_REG_RTC_CTRL, &rtcStop, 1);
      RADIOLIB_ASSERT(state);

      uint8_t rtcEvent = 0;
      state = readRegister(RADIOLIB_SX126X_REG_EVENT_MASK, &rtcEvent, 1);
      RADIOLIB_ASSERT(state);

      rtcEvent |= 0x02;
      return writeRegister(RADIOLIB_SX126X_REG_EVENT_MASK, &rtcEvent, 1);
    }

    // PowerSaving variant
    // SetLoRaSymbNumTimeout; 0 turns it off. Like LoRaMac-node, a nonzero count
    // is also written straight to the sync timeout register.
    int16_t setRxSymbolTimeout(uint8_t symbols) {
      const SX1262SymbolTimeout timeout = sx1262SymbolTimeout(symbols);
      int16_t state = this->mod->SPIwriteStream(RADIOLIB_SX126X_CMD_SET_LORA_SYMB_NUM_TIMEOUT,
                                                &timeout.count, 1);
      RADIOLIB_ASSERT(state);
      if (symbols == 0) return RADIOLIB_ERR_NONE;
      return writeRegister(RADIOLIB_SX126X_REG_LORA_SYNC_TIMEOUT, &timeout.reg, 1);
    }

    void setPreambleMillis(uint32_t preambleMillis) {
      _preambleMillis = preambleMillis;
      MESH_DEBUG_PRINTLN("Set _preambleMillis=%u", _preambleMillis);
    }
    void setMaxPayloadMillis(uint32_t payloadMillis) {
      _maxPayloadMillis = payloadMillis;
      MESH_DEBUG_PRINTLN("Set _maxPayloadMillis=%u", _maxPayloadMillis);
    }

    bool getRxBoostedGainMode() {
      uint8_t rxGain = 0;
      // A failed read before AGC reset must not silently disable boost.
      if (readRegister(RADIOLIB_SX126X_REG_RX_GAIN, &rxGain, 1)) return rxBoostedGainMode;
      if (rxGain == RADIOLIB_SX126X_RX_GAIN_BOOSTED) return true;
      if (rxGain == RADIOLIB_SX126X_RX_GAIN_POWER_SAVING) return false;
      return rxBoostedGainMode;
    }
};