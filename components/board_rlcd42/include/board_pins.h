#pragma once

#include "driver/gpio.h"
#include "driver/spi_master.h"
#include "hal/adc_types.h"

/* ST7305 Reflective LCD (native 300x400 / 400x300 landscape) */
#define RLCD_SPI_HOST       SPI3_HOST
#define RLCD_SPI_CLOCK_HZ   (10 * 1000 * 1000)
#define RLCD_PIN_DC         GPIO_NUM_5
#define RLCD_PIN_TE         GPIO_NUM_6
#define RLCD_PIN_SCK        GPIO_NUM_11
#define RLCD_PIN_MOSI       GPIO_NUM_12
#define RLCD_PIN_CS         GPIO_NUM_40
#define RLCD_PIN_RST        GPIO_NUM_41

/* Shared I2C bus (PCF85063 RTC @ 0x51, SHTC3 @ 0x70, Audio codecs) */
#define BOARD_I2C_PORT      0
#define BOARD_I2C_SDA_PIN   GPIO_NUM_13
#define BOARD_I2C_SCL_PIN   GPIO_NUM_14
#define BOARD_I2C_FREQ_HZ   400000

/* User buttons (active low) */
#define BOARD_PIN_BOOT_BTN  GPIO_NUM_0
#define BOARD_PIN_KEY_BTN   GPIO_NUM_18

/* 18650 Battery ADC (GPIO 4 = ADC1_CH3, 1:3 voltage divider) */
#define BOARD_BAT_ADC_UNIT  ADC_UNIT_1
#define BOARD_BAT_ADC_CHAN  ADC_CHANNEL_3
#define BOARD_BAT_DIVIDER   3.0f

/* MicroSD (TF) card slot via 1-bit SDMMC */
#define BOARD_SD_PIN_CLK    GPIO_NUM_38
#define BOARD_SD_PIN_CMD    GPIO_NUM_21
#define BOARD_SD_PIN_D0     GPIO_NUM_39
