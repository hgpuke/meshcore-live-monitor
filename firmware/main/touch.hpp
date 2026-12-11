#pragma once

#include "driver/gpio.h"
#include "driver/spi_master.h"

void init_touch(spi_host_device_t host, gpio_num_t cs);
