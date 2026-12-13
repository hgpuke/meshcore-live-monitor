#pragma once

#include "driver/gpio.h"
#include "driver/spi_master.h"

void install_touch(spi_host_device_t host, gpio_num_t cs);
void init_touch(bool sd_ready, gpio_num_t backlight);
