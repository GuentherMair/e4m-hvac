#pragma once

// Exactly one sensor family per build (docs/spec/sensors.md).
#if defined(E4M_SENSOR_BME688) && defined(E4M_SENSOR_ENV4)
#error "E4M_SENSOR_BME688 and E4M_SENSOR_ENV4 are mutually exclusive"
#endif
#if !defined(E4M_SENSOR_BME688) && !defined(E4M_SENSOR_ENV4)
#error "define exactly one of E4M_SENSOR_BME688 or E4M_SENSOR_ENV4"
#endif
#if defined(E4M_BSEC2) && !defined(E4M_SENSOR_BME688)
#error "E4M_BSEC2 needs E4M_SENSOR_BME688"
#endif
