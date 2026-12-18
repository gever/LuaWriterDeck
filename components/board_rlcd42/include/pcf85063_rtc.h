#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    uint16_t year;   /* 2000..2099 */
    uint8_t month;   /* 1..12 */
    uint8_t day;     /* 1..31 */
    uint8_t hour;    /* 0..23 */
    uint8_t minute;  /* 0..59 */
    uint8_t second;  /* 0..59 */
    uint8_t weekday; /* 0..6 (0=Sunday) */
    bool valid;      /* False if OS bit set (clock lost power) */
} rtc_datetime_t;

esp_err_t pcf85063_init(void);
esp_err_t pcf85063_get_datetime(rtc_datetime_t *out);
esp_err_t pcf85063_set_datetime(const rtc_datetime_t *dt);

#ifdef __cplusplus
}
#endif
