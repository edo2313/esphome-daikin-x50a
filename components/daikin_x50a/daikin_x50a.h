// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 edo2313

#pragma once

#include "esphome/core/component.h"
#include "esphome/core/helpers.h"
#include "esphome/components/uart/uart.h"
#include "esphome/components/climate/climate.h"
#include "esphome/components/sensor/sensor.h"
#include "esphome/components/text_sensor/text_sensor.h"

namespace esphome {
namespace daikin_x50a {

// X50A frame layout (both directions):
//   [0] 0x06  [1] cmd  [2] total length  [3] 0x01  [4] 0x00 tx / 0x06 rx
//   [5..n-2] payload  [n-1] ~sum(bytes 0..n-2)
// Protocol reverse engineered by the Faikout project (codeberg.org/RevK/ESP32-Faikout).
static const uint8_t X50A_HEAD       = 0x06;
static const uint8_t X50A_FORM       = 0x01;
static const uint8_t X50A_HDR_LEN    = 5;
static const uint8_t X50A_MIN_LEN    = 6;   // header + checksum, empty payload

// Commands
static const uint8_t X50A_CMD_INIT   = 0xAA;  // payload 01, reply[0] == 0 → not ready
static const uint8_t X50A_CMD_MODEL  = 0xBA;  // reply: model name string
static const uint8_t X50A_CMD_BB     = 0xBB;  // sent at startup, reply unused
static const uint8_t X50A_CMD_TEMPS  = 0xBD;  // reply: int16 LE temperatures / 128
static const uint8_t X50A_CMD_FLAGS  = 0xBE;  // reply: fan rpm, flap, antifreeze
static const uint8_t X50A_CMD_STATE  = 0xCA;  // read/write power, mode, setpoint
static const uint8_t X50A_CMD_FAN    = 0xCB;  // read/write fan speed
static const uint8_t X50A_CMD_FAULT  = 0xFF;  // unit reports an error frame

static const uint8_t X50A_CA_LEN     = 17;
static const uint8_t X50A_CB_LEN     = 2;

// Mode values (Faikout "FHCA456D" ordering)
static const uint8_t X50A_MODE_FAN   = 0;
static const uint8_t X50A_MODE_HEAT  = 1;
static const uint8_t X50A_MODE_COOL  = 2;
static const uint8_t X50A_MODE_AUTO  = 3;
static const uint8_t X50A_MODE_DRY   = 7;

// Fan values: 0 = auto, 1..5 = speed, 6 = quiet. Three-speed units use 1/3/5.
// Verified on FBQ71C7VEB. Other units may differ: check the CA/CB debug log.
static const uint8_t X50A_FAN_AUTO   = 0;
static const uint8_t X50A_FAN_LOW    = 1;
static const uint8_t X50A_FAN_MED    = 3;
static const uint8_t X50A_FAN_HIGH   = 5;

class DaikinX50AClimate : public PollingComponent,
                          public uart::UARTDevice,
                          public climate::Climate {
 public:
  void setup() override;
  void loop() override;
  void update() override;
  void dump_config() override;
  void control(const climate::ClimateCall &call) override;
  climate::ClimateTraits traits() override;

  float get_setup_priority() const override { return setup_priority::DATA; }

  void set_read_only(bool v) { read_only_ = v; }
  void set_inlet_temperature_sensor(sensor::Sensor *s) { inlet_sensor_ = s; }
  void set_room_temperature_sensor(sensor::Sensor *s) { room_sensor_ = s; }
  void set_liquid_temperature_sensor(sensor::Sensor *s) { liquid_sensor_ = s; }
  void set_fan_rpm_sensor(sensor::Sensor *s) { fan_rpm_sensor_ = s; }
  void set_model_text_sensor(text_sensor::TextSensor *s) { model_sensor_ = s; }

 protected:
  static constexpr uint8_t  MAX_FRAME_LEN      = 128;
  static constexpr uint32_t REPLY_TIMEOUT_MS   = 500;    // same as Faikout READ_TIMEOUT
  static constexpr uint32_t PENDING_TIMEOUT_MS = 60000;  // give up on an unconfirmed change
  static constexpr uint8_t  MAX_QUEUE          = 8;

  // ── Command cycle ──────────────────────────────────────────────────────
  uint8_t  queue_[MAX_QUEUE]{};
  uint8_t  queue_len_{0};
  uint8_t  queue_pos_{0};
  bool     cycle_active_{false};
  bool     waiting_{false};
  uint32_t sent_ms_{0};

  uint8_t  rx_buf_[MAX_FRAME_LEN]{};
  uint8_t  rx_len_{0};

  // ── Link state ─────────────────────────────────────────────────────────
  bool     initialized_{false};  // AA handshake accepted
  bool     online_{false};
  bool     loopback_{false};

  // ── Last values read from the unit ─────────────────────────────────────
  bool     have_state_{false};
  bool     unit_power_{false};
  uint8_t  unit_mode_{X50A_MODE_COOL};
  uint8_t  unit_fan_{X50A_FAN_AUTO};
  bool     unit_heating_{false};
  float    unit_target_{NAN};
  float    unit_inlet_{NAN};
  float    unit_room_{NAN};

  // ── Desired state (set by HA via control()) ─────────────────────────────
  bool     desired_power_{false};
  uint8_t  desired_mode_{X50A_MODE_COOL};
  float    desired_target_{24.0f};
  uint8_t  desired_fan_{X50A_FAN_AUTO};
  bool     has_pending_{false};
  uint32_t pending_since_ms_{0};

  bool     read_only_{false};

  sensor::Sensor *inlet_sensor_{nullptr};
  sensor::Sensor *room_sensor_{nullptr};
  sensor::Sensor *liquid_sensor_{nullptr};
  sensor::Sensor *fan_rpm_sensor_{nullptr};
  text_sensor::TextSensor *model_sensor_{nullptr};

  // ── Helpers ─────────────────────────────────────────────────────────────
  void start_cycle_();
  void send_next_();
  void send_frame_(uint8_t cmd, const uint8_t *payload, uint8_t len);
  void handle_frame_();
  void abort_cycle_(const char *reason);
  void handle_init_(const uint8_t *p, uint8_t len);
  void handle_model_(const uint8_t *p, uint8_t len);
  void handle_temps_(const uint8_t *p, uint8_t len);
  void handle_flags_(const uint8_t *p, uint8_t len);
  void handle_state_(const uint8_t *p, uint8_t len);
  void check_pending_();
  void publish_climate_();

  static bool mode_has_setpoint_(uint8_t mode) {
    return mode == X50A_MODE_HEAT || mode == X50A_MODE_COOL || mode == X50A_MODE_AUTO;
  }
  static float decode_temp_(const uint8_t *p) {
    return static_cast<int16_t>(p[0] | (p[1] << 8)) / 128.0f;
  }
  static void publish_if_changed_(sensor::Sensor *s, float v);
};

}  // namespace daikin_x50a
}  // namespace esphome
