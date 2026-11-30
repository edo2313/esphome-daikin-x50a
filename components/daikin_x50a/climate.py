# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 edo2313

import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.components import climate, sensor, text_sensor, uart
from esphome.const import (
    CONF_ID,
    CONF_MODEL,
    DEVICE_CLASS_TEMPERATURE,
    ENTITY_CATEGORY_DIAGNOSTIC,
    STATE_CLASS_MEASUREMENT,
    UNIT_CELSIUS,
    UNIT_REVOLUTIONS_PER_MINUTE,
)
from . import DaikinX50AClimate

AUTO_LOAD = ["climate", "sensor", "text_sensor"]
DEPENDENCIES = ["uart"]

CONF_READ_ONLY = "read_only"
CONF_INLET_TEMPERATURE = "inlet_temperature"
CONF_ROOM_TEMPERATURE = "room_temperature"
CONF_LIQUID_TEMPERATURE = "liquid_temperature"
CONF_FAN_RPM = "fan_rpm"


def _temperature_schema():
    return sensor.sensor_schema(
        unit_of_measurement=UNIT_CELSIUS,
        accuracy_decimals=1,
        device_class=DEVICE_CLASS_TEMPERATURE,
        state_class=STATE_CLASS_MEASUREMENT,
    )


CONFIG_SCHEMA = (
    climate.climate_schema(DaikinX50AClimate)
    .extend(uart.UART_DEVICE_SCHEMA)
    .extend(cv.polling_component_schema("5s"))
    .extend(
        {
            cv.Optional(CONF_READ_ONLY, default=False): cv.boolean,
            cv.Optional(CONF_INLET_TEMPERATURE): _temperature_schema(),
            cv.Optional(CONF_ROOM_TEMPERATURE): _temperature_schema(),
            cv.Optional(CONF_LIQUID_TEMPERATURE): _temperature_schema(),
            cv.Optional(CONF_FAN_RPM): sensor.sensor_schema(
                unit_of_measurement=UNIT_REVOLUTIONS_PER_MINUTE,
                icon="mdi:fan",
                accuracy_decimals=0,
                state_class=STATE_CLASS_MEASUREMENT,
            ),
            cv.Optional(CONF_MODEL): text_sensor.text_sensor_schema(
                icon="mdi:air-conditioner",
                entity_category=ENTITY_CATEGORY_DIAGNOSTIC,
            ),
        }
    )
)

# X50A is a plain point-to-point UART link: 9600 baud, 8 data bits, even parity, 1 stop.
FINAL_VALIDATE_SCHEMA = uart.final_validate_device_schema(
    "daikin_x50a",
    baud_rate=9600,
    require_tx=True,
    require_rx=True,
    data_bits=8,
    parity="EVEN",
    stop_bits=1,
)


async def to_code(config):
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)
    await climate.register_climate(var, config)
    await uart.register_uart_device(var, config)
    cg.add(var.set_read_only(config[CONF_READ_ONLY]))

    if CONF_INLET_TEMPERATURE in config:
        sens = await sensor.new_sensor(config[CONF_INLET_TEMPERATURE])
        cg.add(var.set_inlet_temperature_sensor(sens))
    if CONF_ROOM_TEMPERATURE in config:
        sens = await sensor.new_sensor(config[CONF_ROOM_TEMPERATURE])
        cg.add(var.set_room_temperature_sensor(sens))
    if CONF_LIQUID_TEMPERATURE in config:
        sens = await sensor.new_sensor(config[CONF_LIQUID_TEMPERATURE])
        cg.add(var.set_liquid_temperature_sensor(sens))
    if CONF_FAN_RPM in config:
        sens = await sensor.new_sensor(config[CONF_FAN_RPM])
        cg.add(var.set_fan_rpm_sensor(sens))
    if CONF_MODEL in config:
        sens = await text_sensor.new_text_sensor(config[CONF_MODEL])
        cg.add(var.set_model_text_sensor(sens))
