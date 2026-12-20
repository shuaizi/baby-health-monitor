#include <assert.h>
#include <math.h>
#include <stddef.h>

#include "../main/climate_compensation.h"

static void expect(float raw_temperature, float raw_humidity, int offset_centi_c,
                   float temperature, float humidity)
{
    float corrected_temperature = 0.0f;
    float corrected_humidity = 0.0f;
    climate_compensate(raw_temperature, raw_humidity, offset_centi_c,
                       &corrected_temperature, &corrected_humidity);
    assert(corrected_temperature == temperature);
    assert(fabsf(corrected_humidity - humidity) < 0.001f);
}

int main(void)
{
    float temperature = 1.0f;
    float humidity = 1.0f;
    climate_compensate(27.1f, 6553.5f, 0, &temperature, &humidity);
    assert(temperature == 27.1f);
    assert(humidity == 6553.5f);

    expect(26.0f, 50.0f, 100, 25.0f, 53.0583f);
    expect(27.0f, 50.0f, 200, 25.0f, 56.2789f);
    expect(26.0f, 90.0f, 100, 25.0f, 95.5049f);
    expect(27.0f, 90.0f, 200, 25.0f, 100.0f);
    expect(-1.0f, 40.0f, 100, -2.0f, 43.0455f);
    climate_compensate(26.0f, 50.0f, 100, NULL, &humidity);
    assert(humidity == 6553.5f);
    return 0;
}
