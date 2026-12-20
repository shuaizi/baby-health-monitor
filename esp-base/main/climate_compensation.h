#pragma once

/* Subtract a steady board-heat offset from a five-in-one temperature and
 * recompute relative humidity at constant absolute humidity. offset_centi_c
 * is hundredths of a degree, so 150 subtracts 1.50 °C. Zero leaves both
 * values unchanged, including humidity outside 0–100. A non-zero offset
 * clamps the recomputed humidity to that range. */
void climate_compensate(float raw_temperature_c, float raw_humidity_percent,
                        int offset_centi_c, float *temperature_c,
                        float *humidity_percent);
