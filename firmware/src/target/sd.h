#pragma once
#include <stdbool.h>
#include <stdint.h>

bool     sd_init(void);
bool     sd_ready(void);
bool     sd_read(uint32_t lba, uint8_t *buf, uint32_t count);
bool     sd_write(uint32_t lba, const uint8_t *buf, uint32_t count);
uint32_t sd_sectors(void);
