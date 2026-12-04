/* MAX17048 fuel gauge (src/target/fuel_gauge.c). Core 0 only. */
#pragma once
#include <stdbool.h>

bool fuel_gauge_init(void);       /* false if no gauge answers          */
bool fuel_gauge_present(void);
int  fuel_gauge_pct(void);        /* 0..100, -1 without a gauge          */
int  fuel_gauge_mv(void);         /* cell voltage, 0 without a gauge     */
