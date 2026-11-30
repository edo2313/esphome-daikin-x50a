# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 edo2313

import esphome.codegen as cg
from esphome.components import climate, uart

CODEOWNERS = ["@edo2313"]
DEPENDENCIES = ["uart", "climate"]

daikin_x50a_ns = cg.esphome_ns.namespace("daikin_x50a")
# Declare C++ parent classes so ESPHome's Python layer knows the inheritance.
DaikinX50AClimate = daikin_x50a_ns.class_(
    "DaikinX50AClimate",
    cg.PollingComponent,
    uart.UARTDevice,
    climate.Climate,
)
