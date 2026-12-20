#include "climate_compensation.h"

#include <math.h>
#include <stddef.h>

/* Sensirion constant-absolute-humidity relation. T1 is the warmer sensor
 * reading and T2 is the corrected air temperature. */
#define CLIMATE_MAGNUS_B 4283.78
#define CLIMATE_MAGNUS_C 243.12

void climate_compensate(float raw_temperature_c, float raw_humidity_percent,
                        int offset_centi_c, float *temperature_c,
                        float *humidity_percent)
{
    if (temperature_c == NULL || humidity_percent == NULL) {
        return;
    }
    if (offset_centi_c == 0) {
        *temperature_c = raw_temperature_c;
        *humidity_percent = raw_humidity_percent;
        return;
    }

    double raw_temperature = (double)raw_temperature_c;
    double corrected_temperature = raw_temperature - (double)offset_centi_c / 100.0;
    double corrected_humidity = (double)raw_humidity_percent;
    double denominator = (CLIMATE_MAGNUS_C + raw_temperature) *
                         (CLIMATE_MAGNUS_C + corrected_temperature);
    if (isfinite(raw_temperature) && isfinite(corrected_humidity) &&
        denominator != 0.0 && isfinite(denominator)) {
        corrected_humidity *= exp(CLIMATE_MAGNUS_B *
                                  (raw_temperature - corrected_temperature) / denominator);
    }
    if (!isfinite(corrected_humidity) || corrected_humidity < 0.0) {
        corrected_humidity = 0.0;
    } else if (corrected_humidity > 100.0) {
        corrected_humidity = 100.0;
    }
    *temperature_c = (float)corrected_temperature;
    *humidity_percent = (float)corrected_humidity;
}
