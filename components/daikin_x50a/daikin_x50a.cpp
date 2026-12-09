// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 edo2313

#include "daikin_x50a.h"
#include "esphome/core/log.h"
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>

namespace esphome {
namespace daikin_x50a {

static const char *const TAG = "daikin_x50a";

// ── Frame hex dump ────────────────────────────────────────────────────────────
// Local helper: ESPHome's format_hex_pretty() changed signature in 2026.x, so we
// don't depend on it. Output looks like "06.CA.17.01.00 ...".
static constexpr size_t HEX_BUF_LEN = 3 * 128 + 1;  // 3 chars per byte of a max-size frame

static const char *to_hex(const uint8_t *data, size_t len, char *out, size_t out_size) {
  size_t pos = 0;
  out[0] = '\0';
  for (size_t i = 0; i < len && pos + 4 <= out_size; i++)
    pos += snprintf(out + pos, out_size - pos, i ? ".%02X" : "%02X", data[i]);
  return out;
}

// ── Mode / fan mapping ────────────────────────────────────────────────────────
static climate::ClimateMode to_climate_mode(uint8_t mode) {
  switch (mode) {
    case X50A_MODE_FAN:  return climate::CLIMATE_MODE_FAN_ONLY;
    case X50A_MODE_HEAT: return climate::CLIMATE_MODE_HEAT;
    case X50A_MODE_COOL: return climate::CLIMATE_MODE_COOL;
    case X50A_MODE_AUTO: return climate::CLIMATE_MODE_HEAT_COOL;
    case X50A_MODE_DRY:  return climate::CLIMATE_MODE_DRY;
    default:
      ESP_LOGW(TAG, "Unknown mode value %u", mode);
      return climate::CLIMATE_MODE_COOL;
  }
}

static uint8_t from_climate_mode(climate::ClimateMode mode) {
  switch (mode) {
    case climate::CLIMATE_MODE_FAN_ONLY:  return X50A_MODE_FAN;
    case climate::CLIMATE_MODE_HEAT:      return X50A_MODE_HEAT;
    case climate::CLIMATE_MODE_HEAT_COOL: return X50A_MODE_AUTO;
    case climate::CLIMATE_MODE_DRY:       return X50A_MODE_DRY;
    case climate::CLIMATE_MODE_COOL:
    default:                              return X50A_MODE_COOL;
  }
}

static climate::ClimateFanMode to_climate_fan(uint8_t fan) {
  switch (fan) {
    case 0:  return climate::CLIMATE_FAN_AUTO;
    case 1:
    case 2:
    case 6:  return climate::CLIMATE_FAN_LOW;  // 6 = quiet, closest supported speed
    case 3:  return climate::CLIMATE_FAN_MEDIUM;
    default: return climate::CLIMATE_FAN_HIGH;
  }
}

static uint8_t from_climate_fan(climate::ClimateFanMode fan) {
  switch (fan) {
    case climate::CLIMATE_FAN_LOW:    return X50A_FAN_LOW;
    case climate::CLIMATE_FAN_MEDIUM: return X50A_FAN_MED;
    case climate::CLIMATE_FAN_HIGH:   return X50A_FAN_HIGH;
    case climate::CLIMATE_FAN_AUTO:
    default:                          return X50A_FAN_AUTO;
  }
}

// ── ClimateTraits ─────────────────────────────────────────────────────────────
climate::ClimateTraits DaikinX50AClimate::traits() {
  auto t = climate::ClimateTraits();
  t.set_supported_modes({
      climate::CLIMATE_MODE_OFF,
      climate::CLIMATE_MODE_HEAT_COOL,
      climate::CLIMATE_MODE_COOL,
      climate::CLIMATE_MODE_HEAT,
      climate::CLIMATE_MODE_FAN_ONLY,
      climate::CLIMATE_MODE_DRY,
  });
  t.set_supported_fan_modes({
      climate::CLIMATE_FAN_AUTO,
      climate::CLIMATE_FAN_LOW,
      climate::CLIMATE_FAN_MEDIUM,
      climate::CLIMATE_FAN_HIGH,
  });
  t.add_feature_flags(climate::CLIMATE_SUPPORTS_CURRENT_TEMPERATURE |
                      climate::CLIMATE_SUPPORTS_ACTION);
  t.set_visual_min_temperature(16.0f);
  t.set_visual_max_temperature(32.0f);
  t.set_visual_temperature_step(0.5f);
  return t;
}

void DaikinX50AClimate::dump_config() {
  ESP_LOGCONFIG(TAG, "Daikin X50A Climate");
  ESP_LOGCONFIG(TAG, "  UART: 9600 baud, 8E1");
  ESP_LOGCONFIG(TAG, "  Mode: %s", read_only_ ? "read only, CA/CB sent with empty payload"
                                              : "control enabled");
  LOG_UPDATE_INTERVAL(this);
  LOG_SENSOR("  ", "Inlet temperature", inlet_sensor_);
  LOG_SENSOR("  ", "Room temperature", room_sensor_);
  LOG_SENSOR("  ", "Liquid temperature", liquid_sensor_);
  LOG_SENSOR("  ", "Fan RPM", fan_rpm_sensor_);
  LOG_TEXT_SENSOR("  ", "Model", model_sensor_);
}

void DaikinX50AClimate::setup() {
  this->mode = climate::CLIMATE_MODE_OFF;
  this->fan_mode = climate::CLIMATE_FAN_AUTO;
}

// ── Cycle control ─────────────────────────────────────────────────────────────
void DaikinX50AClimate::update() {
  if (cycle_active_) {
    ESP_LOGW(TAG, "Previous poll cycle still running, skipping");
    return;
  }
  start_cycle_();
}

void DaikinX50AClimate::start_cycle_() {
  queue_len_ = 0;
  queue_pos_ = 0;
  if (!initialized_) {
    queue_[queue_len_++] = X50A_CMD_INIT;
    queue_[queue_len_++] = X50A_CMD_MODEL;
    queue_[queue_len_++] = X50A_CMD_BB;
  }
  queue_[queue_len_++] = X50A_CMD_TEMPS;
  queue_[queue_len_++] = X50A_CMD_FLAGS;
  queue_[queue_len_++] = X50A_CMD_STATE;
  queue_[queue_len_++] = X50A_CMD_FAN;
  cycle_active_ = true;
}

void DaikinX50AClimate::abort_cycle_(const char *reason) {
  if (online_ || initialized_) {
    ESP_LOGW(TAG, "Link lost: %s", reason);
  } else {
    ESP_LOGD(TAG, "No link: %s", reason);
  }
  online_ = false;
  initialized_ = false;
  cycle_active_ = false;
  waiting_ = false;
  rx_len_ = 0;
}

void DaikinX50AClimate::loop() {
  if (!waiting_) {
    if (cycle_active_)
      send_next_();
    return;
  }

  while (this->available() && rx_len_ < MAX_FRAME_LEN) {
    uint8_t b;
    this->read_byte(&b);
    if (rx_len_ == 0 && b != X50A_HEAD) {
      ESP_LOGV(TAG, "Skipping stray byte 0x%02X", b);
      continue;
    }
    rx_buf_[rx_len_++] = b;
    if (rx_len_ >= 3) {
      uint8_t expected = rx_buf_[2];
      if (expected < X50A_MIN_LEN || expected > MAX_FRAME_LEN) {
        char hex[HEX_BUF_LEN];
        ESP_LOGW(TAG, "Bad length byte %u: %s", expected, to_hex(rx_buf_, rx_len_, hex, sizeof(hex)));
        abort_cycle_("bad frame length");
        return;
      }
      if (rx_len_ == expected) {
        waiting_ = false;
        handle_frame_();
        return;
      }
    }
  }

  if (millis() - sent_ms_ > REPLY_TIMEOUT_MS) {
    if (rx_len_) {
      char hex[HEX_BUF_LEN];
      ESP_LOGW(TAG, "Partial reply to 0x%02X: %s", queue_[queue_pos_ - 1],
               to_hex(rx_buf_, rx_len_, hex, sizeof(hex)));
    }
    abort_cycle_("reply timeout");
  }
}

void DaikinX50AClimate::send_next_() {
  if (queue_pos_ >= queue_len_) {
    cycle_active_ = false;
    check_pending_();
    publish_climate_();
    return;
  }
  uint8_t cmd = queue_[queue_pos_++];
  switch (cmd) {
    case X50A_CMD_INIT: {
      const uint8_t p[1] = {0x01};
      send_frame_(cmd, p, sizeof(p));
      break;
    }
    case X50A_CMD_STATE: {
      // All-zero payload means "no change, just report".
      uint8_t ca[X50A_CA_LEN] = {0};
      if (has_pending_ && !read_only_) {
        ca[0] = 2 + (desired_power_ ? 1 : 0);
        ca[1] = 0x10 + desired_mode_;
        if (mode_has_setpoint_(desired_mode_)) {
          int t = lroundf(desired_target_ * 10.0f);
          ca[3] = t / 10;
          ca[4] = 0x80 + (t % 10);
        }
      }
      send_frame_(cmd, ca, sizeof(ca));
      break;
    }
    case X50A_CMD_FAN: {
      uint8_t cb[X50A_CB_LEN] = {0};
      if (has_pending_ && !read_only_) {
        cb[0] = (desired_mode_ == X50A_MODE_HEAT || desired_mode_ == X50A_MODE_COOL) ? desired_mode_ : 6;
        cb[1] = 0x80 + ((desired_fan_ & 7) << 4);
      }
      send_frame_(cmd, cb, sizeof(cb));
      break;
    }
    default:
      send_frame_(cmd, nullptr, 0);
      break;
  }
}

void DaikinX50AClimate::send_frame_(uint8_t cmd, const uint8_t *payload, uint8_t len) {
  uint8_t buf[MAX_FRAME_LEN];
  uint8_t total = len + X50A_MIN_LEN;
  buf[0] = X50A_HEAD;
  buf[1] = cmd;
  buf[2] = total;
  buf[3] = X50A_FORM;
  buf[4] = 0x00;
  if (len)
    memcpy(buf + X50A_HDR_LEN, payload, len);
  uint8_t sum = 0;
  for (uint8_t i = 0; i < total - 1; i++)
    sum += buf[i];
  buf[total - 1] = ~sum;

  // Drop anything left over from a previous exchange.
  uint8_t junk;
  while (this->available())
    this->read_byte(&junk);

  char hex[HEX_BUF_LEN];
  ESP_LOGD(TAG, "TX %s", to_hex(buf, total, hex, sizeof(hex)));
  this->write_array(buf, total);
  rx_len_ = 0;
  waiting_ = true;
  sent_ms_ = millis();
}

void DaikinX50AClimate::handle_frame_() {
  const uint8_t cmd = queue_[queue_pos_ - 1];
  const uint8_t len = rx_len_;
  char hex[HEX_BUF_LEN];
  ESP_LOGD(TAG, "RX %s", to_hex(rx_buf_, len, hex, sizeof(hex)));

  uint8_t sum = 0;
  for (uint8_t i = 0; i < len; i++)
    sum += rx_buf_[i];
  if (sum != 0xFF) {
    ESP_LOGW(TAG, "Checksum error on reply to 0x%02X (sum 0x%02X)", cmd, sum);
    abort_cycle_("checksum error");
    return;
  }
  if (rx_buf_[3] != X50A_FORM) {
    abort_cycle_("unexpected frame format byte");
    return;
  }
  if (rx_buf_[4] == 0x00) {
    // Our own frame came back: TX and RX are shorted, or the unit is not driving the line.
    if (!loopback_) {
      ESP_LOGE(TAG, "Loopback detected: received our own frame, check wiring");
    }
    loopback_ = true;
    abort_cycle_("loopback");
    return;
  }
  loopback_ = false;
  if (rx_buf_[1] == X50A_CMD_FAULT) {
    ESP_LOGW(TAG, "Unit reported fault in reply to 0x%02X: %s", cmd, to_hex(rx_buf_, len, hex, sizeof(hex)));
    return;  // carry on with the cycle, like Faikout
  }
  if (rx_buf_[1] != cmd) {
    ESP_LOGW(TAG, "Reply command 0x%02X does not match request 0x%02X", rx_buf_[1], cmd);
    abort_cycle_("command mismatch");
    return;
  }

  if (!online_) {
    ESP_LOGI(TAG, "Link up");
  }
  online_ = true;

  const uint8_t *p = rx_buf_ + X50A_HDR_LEN;
  const uint8_t plen = len - X50A_MIN_LEN;
  switch (cmd) {
    case X50A_CMD_INIT:  handle_init_(p, plen); break;
    case X50A_CMD_MODEL: handle_model_(p, plen); break;
    case X50A_CMD_TEMPS: handle_temps_(p, plen); break;
    case X50A_CMD_FLAGS: handle_flags_(p, plen); break;
    case X50A_CMD_STATE: handle_state_(p, plen); break;
    default: break;  // BB, CB: nothing we use
  }
}

// ── Reply handlers ────────────────────────────────────────────────────────────
void DaikinX50AClimate::handle_init_(const uint8_t *p, uint8_t len) {
  if (len >= 1 && p[0] == 0) {
    abort_cycle_("unit not ready (init refused)");
    return;
  }
  initialized_ = true;
}

void DaikinX50AClimate::handle_model_(const uint8_t *p, uint8_t len) {
  std::string model;
  for (uint8_t i = 0; i < len && p[i]; i++)
    if (p[i] >= 0x20 && p[i] < 0x7F)
      model += static_cast<char>(p[i]);
  while (!model.empty() && model.back() == ' ')
    model.pop_back();
  ESP_LOGI(TAG, "Model: '%s'", model.c_str());
  if (model_sensor_ != nullptr && model_sensor_->state != model)
    model_sensor_->publish_state(model);
}

void DaikinX50AClimate::publish_if_changed_(sensor::Sensor *s, float v) {
  if (s == nullptr)
    return;
  if (!s->has_state() || s->state != v)
    s->publish_state(v);
}

void DaikinX50AClimate::handle_temps_(const uint8_t *p, uint8_t len) {
  if (len < 10) {
    ESP_LOGW(TAG, "0xBD reply too short: %u bytes", len);
    return;
  }
  // 0 means "not fitted / not set"; anything >= 100 °C is garbage.
  auto valid = [](float t) { return t != 0.0f && t < 100.0f; };
  float inlet = decode_temp_(p + 0);
  float room = decode_temp_(p + 2);
  float liquid = decode_temp_(p + 4);
  float target = decode_temp_(p + 8);
  if (valid(inlet)) {
    unit_inlet_ = inlet;
    publish_if_changed_(inlet_sensor_, inlet);
  }
  if (valid(room)) {
    unit_room_ = room;
    publish_if_changed_(room_sensor_, room);
  }
  if (valid(liquid))
    publish_if_changed_(liquid_sensor_, liquid);
  if (valid(target))
    unit_target_ = target;
  ESP_LOGD(TAG, "0xBD: inlet=%.2f room=%.2f liquid=%.2f target=%.2f", inlet, room, liquid, target);
}

void DaikinX50AClimate::handle_flags_(const uint8_t *p, uint8_t len) {
  if (len < 7) {
    ESP_LOGW(TAG, "0xBE reply too short: %u bytes", len);
    return;
  }
  publish_if_changed_(fan_rpm_sensor_, p[2] | (p[3] << 8));
  ESP_LOGD(TAG, "0xBE: rpm=%u flap=%u antifreeze=%u", p[2] | (p[3] << 8), p[5], p[6]);
}

void DaikinX50AClimate::handle_state_(const uint8_t *p, uint8_t len) {
  if (len < 7) {
    ESP_LOGW(TAG, "0xCA reply too short: %u bytes", len);
    return;
  }
  unit_power_ = p[0] != 0;
  unit_mode_ = p[1];
  unit_heating_ = p[2] == 1;
  unit_fan_ = (p[6] >> 4) & 7;
  have_state_ = true;
  ESP_LOGD(TAG, "0xCA: power=%u mode=%u heating=%u fan=%u slave=%u", p[0], p[1], p[2], unit_fan_,
           len > 9 ? p[9] : 0);
}

// ── State reconciliation ──────────────────────────────────────────────────────
void DaikinX50AClimate::check_pending_() {
  if (!has_pending_ || !have_state_)
    return;
  bool match = unit_power_ == desired_power_;
  if (match && desired_power_) {
    match = unit_mode_ == desired_mode_ && unit_fan_ == desired_fan_;
    if (match && mode_has_setpoint_(desired_mode_))
      match = !std::isnan(unit_target_) && std::fabs(unit_target_ - desired_target_) < 0.25f;
  }
  if (match) {
    ESP_LOGI(TAG, "Change confirmed by unit: power=%d mode=%u target=%.1f fan=%u", desired_power_,
             desired_mode_, desired_target_, desired_fan_);
    has_pending_ = false;
  } else if (millis() - pending_since_ms_ > PENDING_TIMEOUT_MS) {
    ESP_LOGW(TAG, "Pending change not confirmed within %us, reverting to unit state",
             static_cast<unsigned>(PENDING_TIMEOUT_MS / 1000));
    has_pending_ = false;
  }
}

void DaikinX50AClimate::publish_climate_() {
  if (!have_state_ || has_pending_)
    return;  // keep the optimistic state from control() until confirmed

  this->mode = unit_power_ ? to_climate_mode(unit_mode_) : climate::CLIMATE_MODE_OFF;
  this->fan_mode = to_climate_fan(unit_fan_);
  if (!std::isnan(unit_target_))
    this->target_temperature = unit_target_;
  this->current_temperature = !std::isnan(unit_room_) ? unit_room_ : unit_inlet_;

  if (!unit_power_) {
    this->action = climate::CLIMATE_ACTION_OFF;
  } else {
    switch (unit_mode_) {
      case X50A_MODE_HEAT: this->action = climate::CLIMATE_ACTION_HEATING; break;
      case X50A_MODE_COOL: this->action = climate::CLIMATE_ACTION_COOLING; break;
      case X50A_MODE_DRY:  this->action = climate::CLIMATE_ACTION_DRYING; break;
      case X50A_MODE_FAN:  this->action = climate::CLIMATE_ACTION_FAN; break;
      case X50A_MODE_AUTO:
        this->action = unit_heating_ ? climate::CLIMATE_ACTION_HEATING : climate::CLIMATE_ACTION_COOLING;
        break;
      default: this->action = climate::CLIMATE_ACTION_IDLE; break;
    }
  }
  this->publish_state();
}

// ── Control from Home Assistant ───────────────────────────────────────────────
void DaikinX50AClimate::control(const climate::ClimateCall &call) {
  if (read_only_) {
    ESP_LOGW(TAG, "Read-only mode, ignoring control request");
    this->publish_state();
    return;
  }

  // Start from the current unit state so a partial call only changes what was asked.
  if (!has_pending_ && have_state_) {
    desired_power_ = unit_power_;
    desired_mode_ = unit_mode_;
    desired_fan_ = unit_fan_;
    if (!std::isnan(unit_target_))
      desired_target_ = unit_target_;
  }

  if (call.get_mode().has_value()) {
    climate::ClimateMode m = *call.get_mode();
    if (m == climate::CLIMATE_MODE_OFF) {
      desired_power_ = false;
    } else {
      desired_power_ = true;
      desired_mode_ = from_climate_mode(m);
    }
    this->mode = m;
  }
  if (call.get_target_temperature().has_value()) {
    desired_target_ = *call.get_target_temperature();
    this->target_temperature = desired_target_;
  }
  if (call.get_fan_mode().has_value()) {
    desired_fan_ = from_climate_fan(*call.get_fan_mode());
    this->fan_mode = *call.get_fan_mode();
  }

  has_pending_ = true;
  pending_since_ms_ = millis();
  ESP_LOGI(TAG, "Requested: power=%d mode=%u target=%.1f fan=%u", desired_power_, desired_mode_,
           desired_target_, desired_fan_);
  this->publish_state();  // optimistic; corrected after the unit confirms or the change times out

  // Send it now instead of waiting for the next poll.
  if (!cycle_active_)
    start_cycle_();
}

}  // namespace daikin_x50a
}  // namespace esphome
