/**
  ******************************************************************************
  * file           : main.c
  * brief          : Main program body
  *                  main() calls the target system initialization,
  *                  then calls the example entry point.
  ******************************************************************************
  *
  * Copyright (c) 2026 STMicroelectronics.
  * All rights reserved.
  *
  * This software is licensed under terms that can be found in the LICENSE file
  * in the root directory of this software component.
  * If no LICENSE file comes with this software, it is provided AS-IS.
  *
  ******************************************************************************
  */
/* Includes ------------------------------------------------------------------*/
#include "main.h"
#include "mx_basic_stdio_app.h"
#include "app_splitspeak.h"
#include "app_lwip.h"
#include "app_sntp_client.h"
#include "FreeRTOS.h"
#include "task.h"
#include "stm32c5xx_drivers/utils/i2c_timing/stm32_utils_i2c.h"
#include "stm32c5xx_ll_bus.h"
#include "stm32c5xx_ll_dac.h"
#include "stm32c5xx_ll_gpio.h"
#include <stdbool.h>
/* Private typedef -----------------------------------------------------------*/
/* Private define ------------------------------------------------------------*/
/* Private macro -------------------------------------------------------------*/
/* Private variables ---------------------------------------------------------*/
app_status_t ExecStatus = EXEC_STATUS_UNKNOWN; /* application status */

/* Private functions prototype -----------------------------------------------*/
static void error_handler(void);
static void distance_led_task(void *argument);
static void network_led_task(void *argument);
static void run_button_task(void *argument);
static void run_countdown(void);
static void red_led_on(void);
static void red_led_off(void);
static hal_status_t vl53l1_write(uint16_t reg, const uint8_t *data, uint32_t size);
static hal_status_t vl53l1_read(uint16_t reg, uint8_t *data, uint32_t size);
static hal_status_t vl53l1_write32(uint16_t reg, uint32_t value);
static hal_status_t vl53l1_write16(uint16_t reg, uint16_t value);
static hal_status_t vl53l1_read16(uint16_t reg, uint16_t *value);
static hal_status_t vl53l1_write8(uint16_t reg, uint8_t value);
static hal_status_t vl53l1_read8(uint16_t reg, uint8_t *value);
static hal_status_t vl53l1_data_ready(bool *ready);
static void i2c_bus_recover(void);
static bool vl53l1_init(void);
static hal_status_t vl53l1_set_short_distance_mode(void);
static hal_status_t vl53l1_set_timing_budget_us(uint32_t budget_us);
static void vl53l1_deinit(void);
static void lpc_speak_startup(void);
static void lpc_speak_lap_time(uint32_t elapsed_ms);

/* Set to 1 (e.g. -DVL53L1_I2C_SCAN_ENABLE=1) to scan the bus at startup.
 * Debug only: each empty address busy-waits for the probe timeout. */
#ifndef VL53L1_I2C_SCAN_ENABLE
#define VL53L1_I2C_SCAN_ENABLE         0
#endif
#if VL53L1_I2C_SCAN_ENABLE
static void i2c_scan(void);
#endif /* VL53L1_I2C_SCAN_ENABLE */

#define VL53L1_I2C_FREQ_HZ             100000U
#define VL53L1_I2C_TIMEOUT_MS          100U
#define VL53L1_I2C_SCL_PIN             HAL_GPIO_PIN_6   /* PB6 */
#define VL53L1_I2C_SDA_PIN             HAL_GPIO_PIN_7   /* PB7 */
#define VL53L1_INTERMEASUREMENT_MS     20U              /* must be >= timing budget (20 ms) */
#define VL53L1_RANGE_STATUS_VALID      9U               /* raw RESULT__RANGE_STATUS for a valid range */

/* Fast-run preset: short distance mode + minimum 20 ms timing budget.
 * Register sequence copied from ST's ULD (SetDistanceMode / SetTimingBudgetInMs). */
#define VL53L1_TIMING_BUDGET_US        20000U           /* ULD minimum is 20 ms */
#define VL53L1_RANGE_CONFIG_VCSEL_PERIOD_A   0x0060U
#define VL53L1_RANGE_CONFIG_VCSEL_PERIOD_B   0x0063U
#define VL53L1_RANGE_CONFIG_TIMEOUT_MACROP_A 0x005EU
#define VL53L1_RANGE_CONFIG_TIMEOUT_MACROP_B 0x0061U
#define VL53L1_RANGE_CONFIG_VALID_PHASE_HIGH 0x0069U
#define VL53L1_PHASECAL_CONFIG_TIMEOUT_MACROP 0x004BU
#define VL53L1_SD_CONFIG_WOI_SD0             0x0078U
#define VL53L1_SD_CONFIG_INITIAL_PHASE_SD0   0x007AU

#define VL53L1_I2C_ADDRESS             (0x29U << 1)
#define VL53L1_XSHUT_PORT              HAL_GPIOB
#define VL53L1_XSHUT_PIN               HAL_GPIO_PIN_5
#define VL53L1_GPIO1_PORT              HAL_GPIOH
#define VL53L1_GPIO1_PIN               HAL_GPIO_PIN_1
#define RED_LED_PORT                   HAL_GPIOG
#define RED_LED_PIN                    HAL_GPIO_PIN_1

/* Run control: PE13 button (high pulse on press) starts/stops the run,
 * PC0 LED blinks while the run is active. */
#define RUN_BUTTON_PORT                HAL_GPIOE
#define RUN_BUTTON_PIN                 HAL_GPIO_PIN_13
#define RUN_LED_PORT                   HAL_GPIOC
#define RUN_LED_PIN                    HAL_GPIO_PIN_0
#define RUN_LED_BLINK_MS               500U
#define RUN_BUTTON_POLL_MS             20U
#define RUN_PASS_THRESHOLD_MM          400U     /* runner crosses at <= 40 cm */

static volatile bool run_active = false;

static hal_i2c_handle_t vl53l1_i2c;
static const char *vl53l1_init_stage = "not started";

/* PA4 is DAC1_OUT1.  These are the canonical Talkie LPC parameters and the
 * START/UP vocabulary frames from the Talkie US vocabulary. */
#define LPC_SAMPLE_RATE_HZ             8000U
#define LPC_DAC_MID                    2048U
#define LPC_FRAME_SAMPLES              200U

static const uint8_t talkie_energy[16] =
  {0, 2, 3, 4, 5, 7, 10, 15, 20, 32, 41, 57, 81, 114, 161, 255};
static const uint8_t talkie_period[64] = {
  0,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,
  31,32,33,34,35,36,37,38,39,40,41,42,43,45,47,49,
  51,53,54,57,59,61,63,66,69,71,73,77,79,81,85,87,
  92,95,99,102,106,110,115,119,123,128,133,138,143,149,154,160
};
static const int16_t talkie_k1[32] = {
 -32064,-31872,-31808,-31680,-31552,-31424,-31232,-30848,
 -30592,-30336,-30016,-29696,-29376,-28928,-28480,-27968,
 -26368,-24256,-21632,-18368,-14528,-10048,-5184,0,
  5184,10048,14528,18368,21632,24256,26368,27968
};
static const int16_t talkie_k2[32] = {
 -20992,-19328,-17536,-15552,-13440,-11200,-8768,-6272,
 -3712,-1088,1536,4160,6720,9216,11584,13824,
  15936,17856,19648,21248,22656,24000,25152,26176,
  27072,27840,28544,29120,29632,30080,30464,32384
};
static const int8_t talkie_k3[16] = {-110,-97,-83,-70,-56,-43,-29,-16,-2,11,25,38,52,65,79,92};
static const int8_t talkie_k4[16] = {-82,-68,-54,-40,-26,-12,1,15,29,43,57,71,85,99,113,126};
static const int8_t talkie_k5[16] = {-82,-70,-59,-47,-35,-24,-12,-1,11,23,34,46,57,69,81,92};
static const int8_t talkie_k6[16] = {-64,-53,-42,-31,-20,-9,3,14,25,36,47,58,69,80,91,102};
static const int8_t talkie_k7[16] = {-77,-65,-53,-41,-29,-17,-5,7,19,31,43,55,67,79,90,102};
static const int8_t talkie_k8[8] = {-64,-40,-16,7,31,55,79,102};
static const int8_t talkie_k9[8] = {-64,-44,-24,-4,16,37,57,77};
static const int8_t talkie_k10[8] = {-51,-33,-15,4,22,32,59,77};
static const int8_t talkie_chirp[20] = {0,3,15,40,76,108,113,80,37,38,76,68,26,50,59,19,55,26,37,31};

static const uint8_t talkie_start[] = {
  0x0C,0x78,0xC6,0x95,0x01,0x3F,0xA5,0x28,0xE0,0xB7,0x52,0x0B,0x04,0xE0,0xB7,0x54,
  0x04,0x4E,0x51,0xAA,0x42,0x35,0x40,0x01,0x43,0xBA,0x31,0x60,0x73,0xB5,0x55,0xE6,
  0x98,0xEA,0xA5,0x5B,0x46,0x9D,0x5D,0x6B,0x0E,0xF5,0x19,0x75,0xB1,0xC7,0xBE,0x94,
  0xBB,0x55,0xB9,0x1B,0x9F,0xD8,0xAD,0x5E,0xB5,0xB2,0x0C,0xA3,0x71,0xED,0x90,0x8A,
  0xBA,0xD8,0x55,0x22,0x09,0x02,0xA7,0x28,0x55,0xA1,0x1A,0x00,0x10,0x80,0x21,0xDD,
  0x14,0xB0,0xB9,0x1A,0x02,0xA7,0x28,0x55,0xA1,0x1A,0xFF,0x0F
};
static const uint8_t talkie_up[] = {
  0x69,0x2C,0x6A,0x32,0xCC,0x97,0xAC,0xA1,0xC8,0x4D,0x37,0x5F,0xB3,0xFA,0xA2,0x36,
  0x42,0x63,0xC9,0x6A,0x93,0x9B,0x08,0xCD,0x25,0xAB,0xCD,0x76,0x32,0x25,0x96,0x94,
  0x21,0x96,0x4A,0x97,0xB9,0xE3,0xA6,0xD0,0x3D,0x2C,0xF6,0x0A,0x02,0xA7,0x28,0x55,
  0xA1,0x1A,0x00,0x00,0x04,0x70,0x2E,0x44,0x00,0x39,0xB9,0x23,0x20,0x35,0xD7,0xFF,
  0x07
};
/* Talkie US vocabulary "CONNECTED" */
static const uint8_t talkie_connected[] = {
  0x06,0xA8,0xD5,0x29,0x24,0x3D,0xAC,0xB3,0x52,0xE6,0x55,0x97,
  0xA0,0x56,0x12,0x8D,0x4F,0xDB,0x9C,0x6A,0x4B,0x2C,0x2D,0xDD,
  0xC8,0xA8,0xEE,0xE9,0xB4,0xF6,0xAB,0x6B,0x4E,0xB5,0x28,0x93,
  0xAC,0xB6,0xC5,0x66,0x4F,0xDB,0x7C,0xBB,0xDB,0xEF,0x69,0x9E,
  0xE5,0x69,0xA1,0x39,0x3C,0x96,0x20,0x50,0x84,0x72,0x17,0x91,
  0x0D,0x00,0x20,0x80,0xA5,0xC3,0x1C,0xB0,0xEC,0x97,0x05,0x18,
  0xD0,0xCB,0xDA,0xFF,0x03
};
/* Talkie US vocabulary digits 0..9, used to announce HHMMSS. */
static const uint8_t talkie_digit_0[] = {0x69,0xFB,0x59,0xDD,0x51,0xD5,0xD7,0xB5,0x6F,0x0A,0x78,0xC0,0x52,0x01,0x0F,0x50,0xAC,0xF6,0xA8,0x16,0x15,0xF2,0x7B,0xEA,0x19,0x47,0xD0,0x64,0xEB,0xAD,0x76,0xB5,0xEB,0xD1,0x96,0x24,0x6E,0x62,0x6D,0x5B,0x1F,0x0A,0xA7,0xB9,0xC5,0xAB,0xFD,0x1A,0x62,0xF0,0xF0,0xE2,0x6C,0x73,0x1C,0x73,0x52,0x1D,0x19,0x94,0x6F,0xCE,0x7D,0xED,0x6B,0xD9,0x82,0xDC,0x48,0xC7,0x2E,0x71,0x8B,0xBB,0xDF,0xFF,0x1F};
static const uint8_t talkie_digit_1[] = {0x66,0x4E,0xA8,0x7A,0x8D,0xED,0xC4,0xB5,0xCD,0x89,0xD4,0xBC,0xA2,0xDB,0xD1,0x27,0xBE,0x33,0x4C,0xD9,0x4F,0x9B,0x4D,0x57,0x8A,0x76,0xBE,0xF5,0xA9,0xAA,0x2E,0x4F,0xD5,0xCD,0xB7,0xD9,0x43,0x5B,0x87,0x13,0x4C,0x0D,0xA7,0x75,0xAB,0x7B,0x3E,0xE3,0x19,0x6F,0x7F,0xA7,0xA7,0xF9,0xD0,0x30,0x5B,0x1D,0x9E,0x9A,0x34,0x44,0xBC,0xB6,0x7D,0xFE,0x1F};
static const uint8_t talkie_digit_2[] = {0x06,0xB8,0x59,0x34,0x00,0x27,0xD6,0x38,0x60,0x58,0xD3,0x91,0x55,0x2D,0xAA,0x65,0x9D,0x4F,0xD1,0xB8,0x39,0x17,0x67,0xBF,0xC5,0xAE,0x5A,0x1D,0xB5,0x7A,0x06,0xF6,0xA9,0x7D,0x9D,0xD2,0x6C,0x55,0xA5,0x26,0x75,0xC9,0x9B,0xDF,0xFC,0x6E,0x0E,0x63,0x3A,0x34,0x70,0xAF,0x3E,0xFF,0x1F};
static const uint8_t talkie_digit_3[] = {0x0C,0xE8,0x2E,0x94,0x01,0x4D,0xBA,0x4A,0x40,0x03,0x16,0x68,0x69,0x36,0x1C,0xE9,0xBA,0xB8,0xE5,0x39,0x70,0x72,0x84,0xDB,0x51,0xA4,0xA8,0x4E,0xA3,0xC9,0x77,0xB1,0xCA,0xD6,0x52,0xA8,0x71,0xED,0x2A,0x7B,0x4B,0xA6,0xE0,0x37,0xB7,0x5A,0xDD,0x48,0x8E,0x94,0xF1,0x64,0xCE,0x6D,0x19,0x55,0x91,0xBC,0x6E,0xD7,0xAD,0x1E,0xF5,0xAA,0x77,0x7A,0xC6,0x70,0x22,0xCD,0xC7,0xF9,0x89,0xCF,0xFF,0x03};
static const uint8_t talkie_digit_4[] = {0x08,0x68,0x21,0x0D,0x03,0x04,0x28,0xCE,0x92,0x03,0x23,0x4A,0xCA,0xA6,0x1C,0xDA,0xAD,0xB4,0x70,0xED,0x19,0x64,0xB7,0xD3,0x91,0x45,0x51,0x35,0x89,0xEA,0x66,0xDE,0xEA,0xE0,0xAB,0xD3,0x29,0x4F,0x1F,0xFA,0x52,0xF6,0x90,0x52,0x3B,0x25,0x7F,0xDD,0xCB,0x9D,0x72,0x72,0x8C,0x79,0xCB,0x6F,0xFA,0xD2,0x10,0x9E,0xB4,0x2C,0xE1,0x4F,0x25,0x70,0x3A,0xDC,0xBA,0x2F,0x6F,0xC1,0x75,0xCB,0xF2,0xFF};
static const uint8_t talkie_digit_5[] = {0x08,0x68,0x4E,0x9D,0x02,0x1C,0x60,0xC0,0x8C,0x69,0x12,0xB0,0xC0,0x28,0xAB,0x8C,0x9C,0xC0,0x2D,0xBB,0x38,0x79,0x31,0x15,0xA3,0xB6,0xE4,0x16,0xB7,0xDC,0xF5,0x6E,0x57,0xDF,0x54,0x5B,0x85,0xBE,0xD9,0xE3,0x5C,0xC6,0xD6,0x6D,0xB1,0xA5,0xBF,0x99,0x5B,0x3B,0x5A,0x30,0x09,0xAF,0x2F,0xED,0xEC,0x31,0xC4,0x5C,0xBE,0xD6,0x33,0xDD,0xAD,0x88,0x87,0xE2,0xD2,0xF2,0xF4,0xE0,0x16,0x2A,0xB2,0xE3,0x63,0x1F,0xF9,0xF0,0xE7,0xFF,0x01};
static const uint8_t talkie_digit_6[] = {0x04,0xF8,0xAD,0x4C,0x02,0x16,0xB0,0x80,0x06,0x56,0x35,0x5D,0xA8,0x2A,0x6D,0xB9,0xCD,0x69,0xBB,0x2B,0x55,0xB5,0x2D,0xB7,0xDB,0xFD,0x9C,0x0D,0xD8,0x32,0x8A,0x7B,0xBC,0x02,0x00,0x03,0x0C,0xB1,0x2E,0x80,0xDF,0xD2,0x35,0x20,0x01,0x0E,0x60,0xE0,0xFF,0x01};
static const uint8_t talkie_digit_7[] = {0x0C,0xF8,0x5E,0x4C,0x01,0xBF,0x95,0x7B,0xC0,0x02,0x16,0xB0,0xC0,0xC8,0xBA,0x36,0x4D,0xB7,0x27,0x37,0xBB,0xC5,0x29,0xBA,0x71,0x6D,0xB7,0xB5,0xAB,0xA8,0xCE,0xBD,0xD4,0xDE,0xA6,0xB2,0x5A,0xB1,0x34,0x6A,0x1D,0xA7,0x35,0x37,0xE5,0x5A,0xAE,0x6B,0xEE,0xD2,0xB6,0x26,0x4C,0x37,0xF5,0x4D,0xB9,0x9A,0x34,0x39,0xB7,0xC6,0xE1,0x1E,0x81,0xD8,0xA2,0xEC,0xE6,0xC7,0x7F,0xFE,0xFB,0x7F};
static const uint8_t talkie_digit_8[] = {0x65,0x69,0x89,0xC5,0x73,0x66,0xDF,0xE9,0x8C,0x33,0x0E,0x41,0xC6,0xEA,0x5B,0xEF,0x7A,0xF5,0x33,0x25,0x50,0xE5,0xEA,0x39,0xD7,0xC5,0x6E,0x08,0x14,0xC1,0xDD,0x45,0x64,0x03,0x00,0x80,0x00,0xAE,0x70,0x33,0xC0,0x73,0x33,0x1A,0x10,0x40,0x8F,0x2B,0x14,0xF8,0x7F};
static const uint8_t talkie_digit_9[] = {0xE6,0xA8,0x1A,0x35,0x5D,0xD6,0x9A,0x35,0x4B,0x8C,0x4E,0x6B,0x1A,0xD6,0xA6,0x51,0xB2,0xB5,0xEE,0x58,0x9A,0x13,0x4F,0xB5,0x35,0x67,0x68,0x26,0x3D,0x4D,0x97,0x9C,0xBE,0xC9,0x75,0x2F,0x6D,0x7B,0xBB,0x5B,0xDF,0xFA,0x36,0xA7,0xEF,0xBA,0x25,0xDA,0x16,0xDF,0x69,0xAC,0x23,0x05,0x45,0xF9,0xAC,0xB9,0x8F,0xA3,0x97,0x20,0x73,0x9F,0x54,0xCE,0x1E,0x45,0xC2,0xA2,0x4E,0x3E,0xD3,0xD5,0x3D,0xB1,0x79,0x24,0x0D,0xD7,0x48,0x4C,0x6E,0xE1,0x2C,0xDE,0xFF,0x0F};
static const uint8_t *const talkie_digits[10] = {talkie_digit_0,talkie_digit_1,talkie_digit_2,talkie_digit_3,talkie_digit_4,talkie_digit_5,talkie_digit_6,talkie_digit_7,talkie_digit_8,talkie_digit_9};

static void lpc_sample(uint16_t sample)
{
  LL_DAC_ConvertData12RightAligned(DAC1, LL_DAC_CHANNEL_1, sample);
  LL_DAC_TrigSWConversion(DAC1, LL_DAC_CHANNEL_1);
}

static void lpc_wait_sample(uint32_t start, uint32_t cycles_per_sample)
{
  while ((uint32_t)(DWT->CYCCNT - start) < cycles_per_sample) { }
}

static void lpc_silence(uint32_t sample_count)
{
  const uint32_t cycles_per_sample = SystemCoreClock / LPC_SAMPLE_RATE_HZ;
  while (sample_count-- != 0U)
  {
    const uint32_t start = DWT->CYCCNT;
    lpc_sample(LPC_DAC_MID);
    lpc_wait_sample(start, cycles_per_sample);
  }
}

static uint8_t talkie_reverse8(uint8_t value)
{
  value = (uint8_t)((value >> 4) | (value << 4));
  value = (uint8_t)(((value & 0xCCU) >> 2) | ((value & 0x33U) << 2));
  return (uint8_t)(((value & 0xAAU) >> 1) | ((value & 0x55U) << 1));
}

static uint8_t talkie_get_bits(const uint8_t *data, uint32_t *bit_pos, uint8_t count)
{
  uint8_t value = 0U;
  uint8_t i;
  for (i = 0U; i < count; ++i)
  {
    const uint8_t byte = talkie_reverse8(data[*bit_pos >> 3U]);
    value = (uint8_t)((value << 1U) | ((byte >> (7U - (*bit_pos & 7U))) & 1U));
    ++(*bit_pos);
  }
  return value;
}

static void talkie_say_word(const uint8_t *data)
{
  const uint32_t cycles_per_sample = SystemCoreClock / LPC_SAMPLE_RATE_HZ;
  int32_t x[10] = {0};
  int16_t k1 = 0, k2 = 0;
  int8_t k3 = 0, k4 = 0, k5 = 0, k6 = 0, k7 = 0, k8 = 0, k9 = 0, k10 = 0;
  uint8_t period = 0U;
  uint8_t energy = 0U;
  uint8_t period_counter = 0U;
  uint32_t bit_pos = 0U;
  uint16_t frame_sample;
  uint8_t repeat;

  for (;;)
  {
    const uint8_t frame_energy = talkie_get_bits(data, &bit_pos, 4U);
    if (frame_energy == 0x0FU) break;
    energy = talkie_energy[frame_energy];
    repeat = 0U;
    if (frame_energy != 0U)
    {
      repeat = talkie_get_bits(data, &bit_pos, 1U);
      period = talkie_period[talkie_get_bits(data, &bit_pos, 6U)];
      if (repeat == 0U)
      {
        k1 = talkie_k1[talkie_get_bits(data, &bit_pos, 5U)];
        k2 = talkie_k2[talkie_get_bits(data, &bit_pos, 5U)];
        k3 = talkie_k3[talkie_get_bits(data, &bit_pos, 4U)];
        k4 = talkie_k4[talkie_get_bits(data, &bit_pos, 4U)];
        if (period != 0U)
        {
          k5 = talkie_k5[talkie_get_bits(data, &bit_pos, 4U)];
          k6 = talkie_k6[talkie_get_bits(data, &bit_pos, 4U)];
          k7 = talkie_k7[talkie_get_bits(data, &bit_pos, 4U)];
          k8 = talkie_k8[talkie_get_bits(data, &bit_pos, 3U)];
          k9 = talkie_k9[talkie_get_bits(data, &bit_pos, 3U)];
          k10 = talkie_k10[talkie_get_bits(data, &bit_pos, 3U)];
        }
      }
    }

    for (frame_sample = 0U; frame_sample < LPC_FRAME_SAMPLES; ++frame_sample)
    {
      const uint32_t start = DWT->CYCCNT;
      int32_t u[11];
      int32_t output;
      if (period != 0U)
      {
        period_counter = (period_counter < period) ? (uint8_t)(period_counter + 1U) : 0U;
        u[10] = (period_counter < sizeof(talkie_chirp)) ?
                ((talkie_chirp[period_counter] * (uint32_t)energy) >> 8U) : 0;
      }
      else
      {
        static uint16_t random_state = 1U;
        random_state = (uint16_t)((random_state >> 1U) ^ ((random_state & 1U) ? 0xB800U : 0U));
        u[10] = (random_state & 1U) ? energy : -(int32_t)energy;
      }
      u[9] = u[10] - ((k10 * x[9]) >> 7); u[8] = u[9] - ((k9 * x[8]) >> 7);
      u[7] = u[8] - ((k8 * x[7]) >> 7);   u[6] = u[7] - ((k7 * x[6]) >> 7);
      u[5] = u[6] - ((k6 * x[5]) >> 7);   u[4] = u[5] - ((k5 * x[4]) >> 7);
      u[3] = u[4] - ((k4 * x[3]) >> 7);   u[2] = u[3] - ((k3 * x[2]) >> 7);
      u[1] = u[2] - (((int32_t)k2 * x[1]) >> 15);
      u[0] = u[1] - (((int32_t)k1 * x[0]) >> 15);
      x[9] = x[8] + ((k9 * u[8]) >> 7); x[8] = x[7] + ((k8 * u[7]) >> 7);
      x[7] = x[6] + ((k7 * u[6]) >> 7); x[6] = x[5] + ((k6 * u[5]) >> 7);
      x[5] = x[4] + ((k5 * u[4]) >> 7); x[4] = x[3] + ((k4 * u[3]) >> 7);
      x[3] = x[2] + ((k3 * u[2]) >> 7); x[2] = x[1] + (((int32_t)k2 * u[1]) >> 15);
      x[1] = x[0] + (((int32_t)k1 * u[0]) >> 15); x[0] = u[0];
      output = LPC_DAC_MID + (u[0] * 4);
      if (output < 0) output = 0;
      if (output > 4095) output = 4095;
      lpc_sample((uint16_t)output);
      lpc_wait_sample(start, cycles_per_sample);
    }
  }
}

static void lpc_speak_startup(void)
{
  CoreDebug->DEMCR |= CoreDebug_DEMCR_TRCENA_Msk;
  DWT->CYCCNT = 0U;
  DWT->CTRL |= DWT_CTRL_CYCCNTENA_Msk;
  LL_AHB2_GRP1_EnableClock(LL_AHB2_GRP1_PERIPH_GPIOA | LL_AHB2_GRP1_PERIPH_DAC1);
  LL_GPIO_SetPinMode(GPIOA, LL_GPIO_PIN_4, LL_GPIO_MODE_ANALOG);
  LL_GPIO_SetPinPull(GPIOA, LL_GPIO_PIN_4, LL_GPIO_PULL_NO);
  LL_DAC_SetTriggerSource(DAC1, LL_DAC_CHANNEL_1, LL_DAC_TRIGGER_SOFTWARE);
  LL_DAC_SetOutputBuffer(DAC1, LL_DAC_CHANNEL_1, LL_DAC_OUTPUT_BUFFER_ENABLE);
  LL_DAC_Enable(DAC1, LL_DAC_CHANNEL_1);
  talkie_say_word(talkie_start);
  talkie_say_word(talkie_up);
  lpc_sample(LPC_DAC_MID);
}

void lpc_speak_current_time(void)
{
  const uint32_t now = app_sntp_get_unix_time();
  const uint32_t hour24 = (now / 3600U) % 24U;
  const uint32_t minute = (now / 60U) % 60U;

  /* Convert to 12-hour format for natural clock speech */
  const uint32_t hour12 = hour24 % 12U;

  /* Speak hour - handle 12:xx specially */
  if (hour12 == 0U)
  {
    talkie_say_word(talkie_digits[1]);
    talkie_say_word(talkie_digits[2]);
  }
  else
  {
    if (hour12 >= 10U) talkie_say_word(talkie_digits[1]);
    talkie_say_word(talkie_digits[hour12 % 10U]);
  }
  lpc_silence(LPC_SAMPLE_RATE_HZ / 5U);

  /* Speak minute */
  if (minute >= 10U) talkie_say_word(talkie_digits[minute / 10U]);
  talkie_say_word(talkie_digits[minute % 10U]);
  lpc_silence(LPC_SAMPLE_RATE_HZ / 5U);

  lpc_sample(LPC_DAC_MID);
}

/* To use Standard Talkie Clock Vocabulary (word-based speech):
 * 1. Add vocabulary arrays for hours 1-12, minutes 0-59, o'clock, AM, PM
 * 2. Replace the digit-based speaking above with word-based speaking
 * 3. Get the actual LPC data from: https://github.com/ArjoChakraborty/Talkie
 *    Use arrays like: talkie_sp_OCLOCK, talkie_sp_ONE, talkie_sp_TWO, etc.
 */

void lpc_speak_connected(void)
{
  talkie_say_word(talkie_connected);
  lpc_sample(LPC_DAC_MID);
}

/* Voice countdown before timing starts: "3", "2", "1", then START.
 * The existing Talkie vocabulary has no "GO", so START stands in for it. */
static void run_countdown(void)
{
  const uint32_t one_second = LPC_SAMPLE_RATE_HZ;

  lpc_silence(one_second / 2U);
  talkie_say_word(talkie_digit_3);
  lpc_silence(one_second);
  talkie_say_word(talkie_digit_2);
  lpc_silence(one_second);
  talkie_say_word(talkie_digit_1);
  lpc_silence(one_second / 2U);
  talkie_say_word(talkie_start);
  lpc_silence(one_second / 2U);
}

/* Speak a split time as [minutes seconds], digit by digit, rounded to the
 * nearest second: e.g. 12780 ms -> "one three". */
static void lpc_speak_lap_time(uint32_t elapsed_ms)
{
  uint32_t seconds = (elapsed_ms + 500U) / 1000U;
  const uint32_t minutes = seconds / 60U;

  seconds %= 60U;
  if (minutes > 0U)
  {
    if (minutes >= 10U) talkie_say_word(talkie_digits[minutes / 10U]);
    talkie_say_word(talkie_digits[minutes % 10U]);
    lpc_silence(LPC_SAMPLE_RATE_HZ / 5U);
    if (seconds < 10U) talkie_say_word(talkie_digit_0);
  }
  if (seconds >= 10U) talkie_say_word(talkie_digits[seconds / 10U]);
  talkie_say_word(talkie_digits[seconds % 10U]);
  lpc_sample(LPC_DAC_MID);
}

/** brief:  The application entry point.
  * retval: none but we specify int to comply with C99 standard
  */
int main(void)
{
  /** System Init: this generated code placed in targets folder initializes your system.
    * It calls the initialization (and sets the initial configuration) of the peripherals.
    * You can use STM32CubeMX to generate and call this code or not in this project.
    * It also contains the HAL|LL initialization and the initial clock configuration.
    */
  if (mx_system_init() != SYSTEM_OK)
  {
    ExecStatus = EXEC_STATUS_ERROR; /* memorize the error */
  }
  else
  {
#if defined(USE_TRACE) && USE_TRACE != 0
    /* Initialize basic_stdio separately, but after system init. */
    mx_basic_stdio_init();
#endif /* defined(USE_TRACE) && USE_TRACE != 0 */

    /** ########## Step 1 ##########
      * Initialize the application by creating the example task
      */
    PRINTF("[INFO] Starting SplitSpeak \n");
    ExecStatus = app_init();

    /* Give the board a voice before starting the application scheduler. */
    lpc_speak_startup();

    if (ExecStatus != EXEC_STATUS_ERROR)
    {
      BaseType_t task_status;
      PRINTF("[VL53L1] creating distance task\r\n");
      task_status = xTaskCreate(distance_led_task, "DistanceLED",
                                configMINIMAL_STACK_SIZE * 2U, NULL,
                                tskIDLE_PRIORITY + 2U, NULL);
      if (task_status != pdPASS)
      {
        PRINTF("[VL53L1] distance task creation failed\r\n");
      }

      task_status = xTaskCreate(run_button_task, "RunButton",
                                configMINIMAL_STACK_SIZE * 2U, NULL,
                                tskIDLE_PRIORITY + 3U, NULL);
      if (task_status != pdPASS)
      {
        PRINTF("[RUN] run button task creation failed\r\n");
      }

      task_status = xTaskCreate(network_led_task, "NetworkLED",
                                configMINIMAL_STACK_SIZE * 2U, NULL,
                                tskIDLE_PRIORITY + 1U, NULL);
      if (task_status != pdPASS)
      {
        PRINTF("[NET] network LED task creation failed\r\n");
      }

      /** ########## Step 2 ##########
        * Starts the FreeRTOS kernel scheduler
        * by calling the vTaskStartScheduler().
        * Once started the FreeRTOS kernel runs indefinitely.
        */
      PRINTF("[INFO] Starting FreeRTOS Scheduler \n");
      vTaskStartScheduler();
    }
  }

  /** This point must not be reached:
    * unless an init fails,
    * or the FreeRTOS scheduler cannot start.
    */
  error_handler();
} /* end main */

/* VL53L1X ULD default configuration, registers 0x2D..0x87 (VL53L1X_SensorInit).
 * Only change from the ULD table: 0x2E bit0 = 1 because the I2C pull-ups are at
 * AVDD (3.3 V breakout), not 1.8 V. */
#define VL53L1_DEFAULT_CONFIG_START    0x002DU
static const uint8_t vl53l1_default_config[] = {
  0x00, 0x01, 0x00, 0x01, 0x02, 0x00, 0x02, 0x08, /* 0x2D..0x34 */
  0x00, 0x08, 0x10, 0x01, 0x01, 0x00, 0x00, 0x00, /* 0x35..0x3C */
  0x00, 0xFF, 0x00, 0x0F, 0x00, 0x00, 0x00, 0x00, /* 0x3D..0x44 */
  0x00, 0x20, 0x0B, 0x00, 0x00, 0x02, 0x0A, 0x21, /* 0x45..0x4C */
  0x00, 0x00, 0x05, 0x00, 0x00, 0x00, 0x00, 0xC8, /* 0x4D..0x54 */
  0x00, 0x00, 0x38, 0xFF, 0x01, 0x00, 0x08, 0x00, /* 0x55..0x5C */
  0x00, 0x01, 0xCC, 0x0F, 0x01, 0xF1, 0x0D, 0x01, /* 0x5D..0x64 */
  0x68, 0x00, 0x80, 0x08, 0xB8, 0x00, 0x00, 0x00, /* 0x65..0x6C */
  0x00, 0x0F, 0x89, 0x00, 0x00, 0x00, 0x00, 0x00, /* 0x6D..0x74 */
  0x00, 0x00, 0x01, 0x0F, 0x0D, 0x0E, 0x0E, 0x00, /* 0x75..0x7C */
  0x00, 0x02, 0xC7, 0xFF, 0x9B, 0x00, 0x00, 0x00, /* 0x7D..0x84 */
  0x01, 0x00, 0x00                                /* 0x85..0x87 */
};
_Static_assert(sizeof(vl53l1_default_config) == (0x87U - 0x2DU + 1U),
               "VL53L1X default config must cover 0x2D..0x87");

static hal_status_t vl53l1_write(uint16_t reg, const uint8_t *data, uint32_t size)
{
  return HAL_I2C_MASTER_MemWrite(&vl53l1_i2c, VL53L1_I2C_ADDRESS, reg,
                                 HAL_I2C_MEM_ADDR_16BIT, data, size, VL53L1_I2C_TIMEOUT_MS);
}

static hal_status_t vl53l1_read(uint16_t reg, uint8_t *data, uint32_t size)
{
  return HAL_I2C_MASTER_MemRead(&vl53l1_i2c, VL53L1_I2C_ADDRESS, reg,
                                HAL_I2C_MEM_ADDR_16BIT, data, size, VL53L1_I2C_TIMEOUT_MS);
}

static hal_status_t vl53l1_write8(uint16_t reg, uint8_t value)
{
  return vl53l1_write(reg, &value, 1U);
}

static hal_status_t vl53l1_read8(uint16_t reg, uint8_t *value)
{
  return vl53l1_read(reg, value, 1U);
}

/* Data ready over I2C (ULD CheckForDataReady): compare GPIO__TIO_HV_STATUS bit0
 * with the polarity programmed in GPIO_HV_MUX__CTRL bit4 (0 = active high). */
static hal_status_t vl53l1_data_ready(bool *ready)
{
  uint8_t mux_ctrl;
  uint8_t tio_status;
  uint8_t active_level;
  hal_status_t status = vl53l1_read8(0x0030U, &mux_ctrl);

  if (status == HAL_OK)
  {
    status = vl53l1_read8(0x0031U, &tio_status);
  }
  if (status == HAL_OK)
  {
    active_level = ((mux_ctrl & 0x10U) != 0U) ? 0U : 1U;
    *ready = ((tio_status & 0x01U) == active_level);
  }
  return status;
}

static hal_status_t vl53l1_write16(uint16_t reg, uint16_t value)
{
  uint8_t data[2] = {(uint8_t)(value >> 8), (uint8_t)value};
  return vl53l1_write(reg, data, sizeof(data));
}

static hal_status_t vl53l1_write32(uint16_t reg, uint32_t value)
{
  uint8_t data[4] = {(uint8_t)(value >> 24), (uint8_t)(value >> 16),
                     (uint8_t)(value >> 8), (uint8_t)value};
  return vl53l1_write(reg, data, sizeof(data));
}

static hal_status_t vl53l1_read16(uint16_t reg, uint16_t *value)
{
  uint8_t data[2];
  hal_status_t status = vl53l1_read(reg, data, sizeof(data));
  if (status == HAL_OK)
  {
    *value = ((uint16_t)data[0] << 8) | data[1];
  }
  return status;
}

/* Short distance mode preset, from ST's ULD VL53L1X_SetDistanceMode(SHORT):
 * VCSEL periods, valid phase, sample-detection windows and the mode-tagged
 * phasecal timeout (0x14) that identifies short mode to the sensor. */
static hal_status_t vl53l1_set_short_distance_mode(void)
{
  if (vl53l1_write8(VL53L1_PHASECAL_CONFIG_TIMEOUT_MACROP, 0x14U) != HAL_OK ||
      vl53l1_write8(VL53L1_RANGE_CONFIG_VCSEL_PERIOD_A, 0x07U) != HAL_OK ||
      vl53l1_write8(VL53L1_RANGE_CONFIG_VCSEL_PERIOD_B, 0x05U) != HAL_OK ||
      vl53l1_write8(VL53L1_RANGE_CONFIG_VALID_PHASE_HIGH, 0x38U) != HAL_OK ||
      vl53l1_write16(VL53L1_SD_CONFIG_WOI_SD0, 0x0705U) != HAL_OK ||
      vl53l1_write16(VL53L1_SD_CONFIG_INITIAL_PHASE_SD0, 0x0606U) != HAL_OK)
  {
    return HAL_ERROR;
  }
  return HAL_OK;
}

/* Timing budget lookup, from ST's ULD VL53L1X_SetTimingBudgetInMs (short
 * distance mode column): MACROP timeout words for sequences A and B. */
static hal_status_t vl53l1_set_timing_budget_us(uint32_t budget_us)
{
  uint16_t timeout_a;
  uint16_t timeout_b;
  hal_status_t status;

  switch (budget_us)
  {
    case 15000U:  timeout_a = 0x001DU; timeout_b = 0x0027U; break;
    case 20000U:  timeout_a = 0x0051U; timeout_b = 0x006EU; break;
    case 33000U:  timeout_a = 0x00D6U; timeout_b = 0x006EU; break;
    case 50000U:  timeout_a = 0x01AEU; timeout_b = 0x01E8U; break;
    case 100000U: timeout_a = 0x02E1U; timeout_b = 0x0388U; break;
    case 200000U: timeout_a = 0x03E1U; timeout_b = 0x0496U; break;
    default: return HAL_INVALID_PARAM;
  }
  status = vl53l1_write16(VL53L1_RANGE_CONFIG_TIMEOUT_MACROP_A, timeout_a);
  if (status == HAL_OK)
  {
    status = vl53l1_write16(VL53L1_RANGE_CONFIG_TIMEOUT_MACROP_B, timeout_b);
  }
  return status;
}

/* Release a bus held low by a target that was interrupted mid-transfer (e.g. MCU
 * reset during a read): clock SCL up to 9 times until SDA is high, then send STOP.
 * Must run before the pins are switched to the I2C alternate function. */
static void i2c_bus_recover(void)
{
  hal_gpio_config_t od_out = {
    .mode = HAL_GPIO_MODE_OUTPUT, .speed = HAL_GPIO_SPEED_FREQ_LOW,
    .pull = HAL_GPIO_PULL_UP, .output_type = HAL_GPIO_OUTPUT_OPENDRAIN,
    .alternate = HAL_GPIO_AF_0, .init_state = HAL_GPIO_PIN_SET
  };
  uint32_t pulses;

  (void)HAL_GPIO_Init(HAL_GPIOB, VL53L1_I2C_SCL_PIN | VL53L1_I2C_SDA_PIN, &od_out);
  vTaskDelay(pdMS_TO_TICKS(1U));
  if (HAL_GPIO_ReadPin(HAL_GPIOB, VL53L1_I2C_SDA_PIN) == HAL_GPIO_PIN_SET)
  {
    return; /* bus idle */
  }

  PRINTF("[I2C] SDA stuck low, recovering bus\r\n");
  for (pulses = 0U; pulses < 9U &&
       HAL_GPIO_ReadPin(HAL_GPIOB, VL53L1_I2C_SDA_PIN) == HAL_GPIO_PIN_RESET; ++pulses)
  {
    HAL_GPIO_WritePin(HAL_GPIOB, VL53L1_I2C_SCL_PIN, HAL_GPIO_PIN_RESET);
    vTaskDelay(pdMS_TO_TICKS(1U));
    HAL_GPIO_WritePin(HAL_GPIOB, VL53L1_I2C_SCL_PIN, HAL_GPIO_PIN_SET);
    vTaskDelay(pdMS_TO_TICKS(1U));
  }

  /* STOP condition: SDA low -> high while SCL is high. */
  HAL_GPIO_WritePin(HAL_GPIOB, VL53L1_I2C_SDA_PIN, HAL_GPIO_PIN_RESET);
  vTaskDelay(pdMS_TO_TICKS(1U));
  HAL_GPIO_WritePin(HAL_GPIOB, VL53L1_I2C_SDA_PIN, HAL_GPIO_PIN_SET);
  vTaskDelay(pdMS_TO_TICKS(1U));
}

#if VL53L1_I2C_SCAN_ENABLE
static void i2c_scan(void)
{
  uint32_t address;
  uint32_t found = 0U;

  PRINTF("[I2C] scan start (7-bit addresses 0x08..0x77)\r\n");
  for (address = 0x08U; address <= 0x77U; ++address)
  {
    /* PollForSlaveReady retries until timeout on NACK, so keep it short. */
    if (HAL_I2C_MASTER_PollForSlaveReady(&vl53l1_i2c, address << 1U, 2U) == HAL_OK)
    {
      PRINTF("[I2C] device found at 7-bit address 0x%02lX (HAL 0x%02lX)\r\n",
             (unsigned long)address,
             (unsigned long)(address << 1U));
      ++found;
    }
  }
  PRINTF("[I2C] scan complete: %lu device(s)\r\n", (unsigned long)found);
}
#endif /* VL53L1_I2C_SCAN_ENABLE */

static bool vl53l1_init(void)
{
  hal_gpio_config_t gpio = {
    .mode = HAL_GPIO_MODE_ALTERNATE, .speed = HAL_GPIO_SPEED_FREQ_HIGH,
    .pull = HAL_GPIO_PULL_UP, .output_type = HAL_GPIO_OUTPUT_OPENDRAIN,
    .alternate = HAL_GPIO_AF4_I2C1, .init_state = HAL_GPIO_PIN_SET
  };
  hal_gpio_config_t xshut = {
    .mode = HAL_GPIO_MODE_OUTPUT, .speed = HAL_GPIO_SPEED_FREQ_LOW,
    .pull = HAL_GPIO_PULL_NO, .output_type = HAL_GPIO_OUTPUT_PUSHPULL,
    .alternate = HAL_GPIO_AF_0, .init_state = HAL_GPIO_PIN_RESET
  };
  hal_gpio_config_t gpio1 = {
    .mode = HAL_GPIO_MODE_INPUT, .speed = HAL_GPIO_SPEED_FREQ_LOW,
    .pull = HAL_GPIO_PULL_UP, .output_type = HAL_GPIO_OUTPUT_PUSHPULL,
    .alternate = HAL_GPIO_AF_0, .init_state = HAL_GPIO_PIN_RESET
  };
  hal_gpio_config_t red_led = {
    .mode = HAL_GPIO_MODE_OUTPUT, .speed = HAL_GPIO_SPEED_FREQ_LOW,
    .pull = HAL_GPIO_PULL_NO, .output_type = HAL_GPIO_OUTPUT_PUSHPULL,
    .alternate = HAL_GPIO_AF_0, .init_state = HAL_GPIO_PIN_SET
  };
  hal_i2c_config_t i2c_config;
  stm32_utils_i2c_timing_basic_config_t timing_config;
  uint32_t timing;
  uint16_t model_id;
  hal_status_t model_read_status;
  uint16_t clock_pll;
  uint8_t firmware_status;
  uint32_t attempts;
  uint32_t i;
  bool ready;

  vl53l1_init_stage = "GPIO setup";
  HAL_RCC_GPIOB_EnableClock();
  HAL_RCC_GPIOA_EnableClock();
  HAL_RCC_GPIOH_EnableClock();
  HAL_RCC_GPIOG_EnableClock();
  if (HAL_GPIO_Init(VL53L1_XSHUT_PORT, VL53L1_XSHUT_PIN, &xshut) != HAL_OK ||
      HAL_GPIO_Init(VL53L1_GPIO1_PORT, VL53L1_GPIO1_PIN, &gpio1) != HAL_OK ||
      HAL_GPIO_Init(RED_LED_PORT, RED_LED_PIN, &red_led) != HAL_OK)
  {
    return false;
  }

  /* Free the bus before handing the pins to the I2C peripheral. */
  vl53l1_init_stage = "I2C bus recovery";
  i2c_bus_recover();
  if (HAL_GPIO_Init(HAL_GPIOB, VL53L1_I2C_SCL_PIN | VL53L1_I2C_SDA_PIN, &gpio) != HAL_OK)
  {
    return false;
  }

  /* Select the I2C1 kernel clock explicitly and derive the timing from its real
   * frequency instead of assuming the reset default. */
  vl53l1_init_stage = "I2C clock";
  if (HAL_RCC_I2C1_SetKernelClkSource(HAL_RCC_I2C1_CLK_SRC_PCLK1) != HAL_OK)
  {
    return false;
  }
  HAL_RCC_I2C1_EnableClock();
  timing_config.clock_src_freq_hz = HAL_RCC_I2C1_GetKernelClkFreq();
  timing_config.i2c_freq_hz = VL53L1_I2C_FREQ_HZ;
  if (timing_config.clock_src_freq_hz == 0U ||
      STM32_UTILS_I2C_ComputeTimingBasic(&timing_config, &timing) != STM32_UTILS_I2C_OK)
  {
    return false;
  }
  PRINTF("[I2C] I2C1 kernel clock %lu Hz, SCL %lu Hz, TIMINGR 0x%08lX\r\n",
         (unsigned long)timing_config.clock_src_freq_hz,
         (unsigned long)timing_config.i2c_freq_hz, (unsigned long)timing);

  vl53l1_init_stage = "I2C peripheral init";
  if (HAL_I2C_Init(&vl53l1_i2c, HAL_I2C1) != HAL_OK)
  {
    return false;
  }
  i2c_config.timing = timing;
  i2c_config.own_address1 = 0U;
  i2c_config.addressing_mode = HAL_I2C_ADDRESSING_7BIT;
  vl53l1_init_stage = "I2C configuration";
  if (HAL_I2C_SetConfig(&vl53l1_i2c, &i2c_config) != HAL_OK)
  {
    return false;
  }

  /* Release XSHUT; the sensor needs ~1.2 ms to boot its firmware. */
  HAL_GPIO_WritePin(VL53L1_XSHUT_PORT, VL53L1_XSHUT_PIN, HAL_GPIO_PIN_SET);
  vTaskDelay(pdMS_TO_TICKS(10U));
#if VL53L1_I2C_SCAN_ENABLE
  vl53l1_init_stage = "I2C scan";
  i2c_scan();
#endif /* VL53L1_I2C_SCAN_ENABLE */

  vl53l1_init_stage = "model ID read";
  model_id = 0U;
  model_read_status = HAL_I2C_MASTER_PollForSlaveReady(&vl53l1_i2c,
                                                        VL53L1_I2C_ADDRESS, VL53L1_I2C_TIMEOUT_MS);
  model_read_status = (model_read_status == HAL_OK) ?
                      vl53l1_read16(0x010F, &model_id) : model_read_status;
  PRINTF("[VL53L1] I2C probe status=%d error=0x%08lX model=0x%04X XSHUT=%d GPIO1=%d\r\n",
         (int)model_read_status,
         (unsigned long)vl53l1_i2c.last_error_codes,
         model_id,
         (int)HAL_GPIO_ReadPin(VL53L1_XSHUT_PORT, VL53L1_XSHUT_PIN),
         (int)HAL_GPIO_ReadPin(VL53L1_GPIO1_PORT, VL53L1_GPIO1_PIN));
  if (model_read_status != HAL_OK || model_id != 0xEACCU)
  {
    return false;
  }

  /* Software reset, then wait for FIRMWARE__SYSTEM_STATUS boot bit. */
  vl53l1_init_stage = "software reset";
  if (vl53l1_write8(0x0000U, 0x00U) != HAL_OK) return false;
  vTaskDelay(pdMS_TO_TICKS(1U));
  if (vl53l1_write8(0x0000U, 0x01U) != HAL_OK) return false;
  vTaskDelay(pdMS_TO_TICKS(2U));

  vl53l1_init_stage = "sensor boot";
  for (attempts = 0U; attempts < 100U; ++attempts)
  {
    if (vl53l1_read8(0x00E5U, &firmware_status) != HAL_OK) return false;
    if ((firmware_status & 0x01U) != 0U) break;
    vTaskDelay(pdMS_TO_TICKS(1U));
  }
  if (attempts == 100U) return false;

  /* ULD VL53L1X_SensorInit: full default configuration (long distance mode,
   * 100 ms timing budget), one dummy ranging for VHV calibration, then the
   * two post-calibration writes. */
  vl53l1_init_stage = "default configuration";
  for (i = 0U; i < sizeof(vl53l1_default_config); ++i)
  {
    if (vl53l1_write8((uint16_t)(VL53L1_DEFAULT_CONFIG_START + i),
                      vl53l1_default_config[i]) != HAL_OK) return false;
  }

  vl53l1_init_stage = "VHV calibration";
  if (vl53l1_write8(0x0087U, 0x40U) != HAL_OK) return false;  /* start ranging */
  ready = false;
  for (attempts = 0U; attempts < 50U && !ready; ++attempts)
  {
    vTaskDelay(pdMS_TO_TICKS(10U));
    if (vl53l1_data_ready(&ready) != HAL_OK) return false;
  }
  if (!ready) return false;
  if (vl53l1_write8(0x0086U, 0x01U) != HAL_OK ||   /* clear interrupt */
      vl53l1_write8(0x0087U, 0x00U) != HAL_OK ||   /* stop ranging */
      vl53l1_write8(0x0008U, 0x09U) != HAL_OK ||   /* VHV_CONFIG__TIMEOUT_MACROP_LOOP_BOUND */
      vl53l1_write8(0x000BU, 0x00U) != HAL_OK) return false;

  /* Rework the timing for the gate: short distance mode, then the lookup-table
   * 20 ms timing budget from ST's ULD (the budget registers used by the old
   * long-mode preset no longer apply). */
  vl53l1_init_stage = "short distance mode";
  if (vl53l1_set_short_distance_mode() != HAL_OK) return false;
  vl53l1_init_stage = "timing budget";
  if (vl53l1_set_timing_budget_us(VL53L1_TIMING_BUDGET_US) != HAL_OK) return false;

  /* Inter-measurement period (ULD SetInterMeasurementInMs):
   * SYSTEM__INTERMEASUREMENT_PERIOD = (OSC_CALIBRATE_VAL & 0x3FF) * ms * 1.075 */
  vl53l1_init_stage = "inter-measurement period";
  if (vl53l1_read16(0x00DEU, &clock_pll) != HAL_OK) return false;
  clock_pll &= 0x03FFU;
  if (vl53l1_write32(0x006CU,
                     ((uint32_t)clock_pll * VL53L1_INTERMEASUREMENT_MS * 1075U) / 1000U) != HAL_OK)
    return false;

  /* Start timed continuous ranging. */
  vl53l1_init_stage = "start ranging";
  if (vl53l1_write8(0x0086U, 0x01U) != HAL_OK ||
      vl53l1_write8(0x0087U, 0x40U) != HAL_OK) return false;
  return true;
}

/* Leave the bus and sensor in a safe state after a failed init. */
static void vl53l1_deinit(void)
{
  if (vl53l1_i2c.global_state != HAL_I2C_STATE_RESET)
  {
    HAL_I2C_DeInit(&vl53l1_i2c);
  }
  HAL_RCC_I2C1_DisableClock();
  HAL_GPIO_WritePin(VL53L1_XSHUT_PORT, VL53L1_XSHUT_PIN, HAL_GPIO_PIN_RESET);
}

/* Watches PE13 for a rising edge: first press starts the run (PC0 blinks),
 * next press ends it (PC0 off). */
static void run_button_task(void *argument)
{
  hal_gpio_config_t button = {
    .mode = HAL_GPIO_MODE_INPUT, .speed = HAL_GPIO_SPEED_FREQ_LOW,
    .pull = HAL_GPIO_PULL_DOWN, .output_type = HAL_GPIO_OUTPUT_PUSHPULL,
    .alternate = HAL_GPIO_AF_0, .init_state = HAL_GPIO_PIN_RESET
  };
  hal_gpio_config_t led = {
    .mode = HAL_GPIO_MODE_OUTPUT, .speed = HAL_GPIO_SPEED_FREQ_LOW,
    .pull = HAL_GPIO_PULL_NO, .output_type = HAL_GPIO_OUTPUT_PUSHPULL,
    .alternate = HAL_GPIO_AF_0, .init_state = HAL_GPIO_PIN_RESET
  };
  hal_gpio_pin_state_t previous = HAL_GPIO_PIN_RESET;
  TickType_t last_toggle = 0U;
  (void)argument;

  HAL_RCC_GPIOE_EnableClock();
  HAL_RCC_GPIOC_EnableClock();
  if (HAL_GPIO_Init(RUN_BUTTON_PORT, RUN_BUTTON_PIN, &button) != HAL_OK ||
      HAL_GPIO_Init(RUN_LED_PORT, RUN_LED_PIN, &led) != HAL_OK)
  {
    PRINTF("[RUN] GPIO init failed\r\n");
    vTaskDelete(NULL);
  }
  HAL_GPIO_WritePin(RUN_LED_PORT, RUN_LED_PIN, HAL_GPIO_PIN_RESET);

  for (;;)
  {
    const hal_gpio_pin_state_t current =
      HAL_GPIO_ReadPin(RUN_BUTTON_PORT, RUN_BUTTON_PIN);

    if (current == HAL_GPIO_PIN_SET && previous == HAL_GPIO_PIN_RESET)
    {
      run_active = !run_active;
      if (run_active)
      {
        last_toggle = xTaskGetTickCount() - pdMS_TO_TICKS(RUN_LED_BLINK_MS);
        PRINTF("[RUN] started\r\n");
      }
      else
      {
        HAL_GPIO_WritePin(RUN_LED_PORT, RUN_LED_PIN, HAL_GPIO_PIN_RESET);
        PRINTF("[RUN] stopped\r\n");
      }
    }
    previous = current;

    if (run_active &&
        (xTaskGetTickCount() - last_toggle) >= pdMS_TO_TICKS(RUN_LED_BLINK_MS))
    {
      HAL_GPIO_TogglePin(RUN_LED_PORT, RUN_LED_PIN);
      last_toggle = xTaskGetTickCount();
    }
    vTaskDelay(pdMS_TO_TICKS(RUN_BUTTON_POLL_MS));
  }
}

static void distance_led_task(void *argument)
{
  uint8_t range_status;
  uint16_t distance_mm;
  bool ready;
  hal_status_t status;
  TickType_t last_heartbeat = 0U;
  TickType_t last_pass_tick = 0U;
  bool pass_armed = false;
  bool countdown_done = false;
  bool sensor_ready = false;
  (void)argument;

  red_led_off();

  for (;;)
  {
    /* Between runs re-arm the pass detection and drain pending samples so the
     * timed sequencer is idle and clean before the next start. */
    if (!run_active)
    {
      bool pending = false;
      red_led_off();
      if (sensor_ready && vl53l1_data_ready(&pending) == HAL_OK && pending)
      {
        (void)vl53l1_write8(0x0086U, 0x01U);
      }
      pass_armed = false;
      countdown_done = false;
      sensor_ready = false;
      vTaskDelay(pdMS_TO_TICKS(RUN_BUTTON_POLL_MS));
      continue;
    }
    /* Each run re-initializes the sensor (XSHUT reset, fresh ranging config). */
    if (!sensor_ready)
    {
      sensor_ready = true;
      if (!vl53l1_init())
      {
        /* PA5 is the generated green status LED; red is reserved for distance. */
        led_on(MX_STATUS_LED);
        PRINTF("[VL53L1] initialization failed at %s (I2C error 0x%08lX)\r\n",
               vl53l1_init_stage, (unsigned long)vl53l1_i2c.last_error_codes);
        vl53l1_deinit();
        vTaskDelete(NULL);
      }
      PRINTF("[VL53L1] ranging started\r\n");
    }
    if (!countdown_done)
    {
      countdown_done = true;
      run_countdown();
      /* Timer runs from the end of the countdown; each pass resets it. */
      last_pass_tick = xTaskGetTickCount();
      pass_armed = false;
    }
    /* Data-ready is polled over I2C so it does not depend on the GPIO1 wiring
     * or polarity. */
    ready = false;
    status = vl53l1_data_ready(&ready);
    if (status == HAL_OK && ready)
    {
      status = vl53l1_read8(0x0089U, &range_status);
      if (status == HAL_OK)
      {
        /* RESULT__FINAL_CROSSTALK_CORRECTED_RANGE_MM_SD0 is already in mm. */
        status = vl53l1_read16(0x0096U, &distance_mm);
      }
      if (status == HAL_OK)
      {
        range_status &= 0x1FU;
        if (range_status == VL53L1_RANGE_STATUS_VALID)
        {
         // PRINTF("[VL53L1] distance: %u mm\r\n", distance_mm);
          /* Single gate threshold: the red LED shows gate occupancy and the
           * same edge scores a split. */
          if (distance_mm < RUN_PASS_THRESHOLD_MM)
          {
            red_led_on();
          }
          else
          {
            red_led_off();
          }

          /* Pass detection: trigger on the edge into the gate zone so a
           * runner lingering inside it only scores once. */
          if (distance_mm >= RUN_PASS_THRESHOLD_MM)
          {
            pass_armed = true;
          }
          else if (pass_armed)
          {
            const TickType_t now = xTaskGetTickCount();
            const uint32_t elapsed_ms =
              (uint32_t)((now - last_pass_tick) * portTICK_PERIOD_MS);
            last_pass_tick = now;
            pass_armed = false;
            PRINTF("[RUN] split %lu.%lu s\r\n",
                   (unsigned long)(elapsed_ms / 1000U),
                   (unsigned long)((elapsed_ms / 100U) % 10U));
            red_led_off();
            app_splitspeak_post_split(elapsed_ms);
            lpc_speak_lap_time(elapsed_ms);
          }
        }
        else
        {
          /* No target / signal too weak: don't act on the reading. */
          red_led_off();
        }
      }
      /* Always clear the interrupt so the next measurement can be reported. */
      (void)vl53l1_write8(0x0086U, 0x01U);
    }

    if (status != HAL_OK)
    {
      PRINTF("[VL53L1] I2C error status=%d error=0x%08lX\r\n",
             (int)status, (unsigned long)vl53l1_i2c.last_error_codes);
    }
    else if (!ready && (xTaskGetTickCount() - last_heartbeat) >= pdMS_TO_TICKS(1000U))
    {
      PRINTF("[VL53L1] waiting for data-ready\r\n");
      last_heartbeat = xTaskGetTickCount();
    }
    if (ready)
    {
      last_heartbeat = xTaskGetTickCount();
    }
    /* Sensorfree-ranges every ~20 ms; poll well below that so samples are
     * picked up without added latency. */
    vTaskDelay(pdMS_TO_TICKS(5U));
  }
}

static void network_led_task(void *argument)
{
  uint8_t was_connected = 0U;
  (void)argument;

  for (;;)
  {
    uint8_t is_connected = app_sntp_is_internet_connected();
    if (is_connected != 0U)
    {
      led_on(MX_STATUS_LED);
      if (was_connected == 0U)
      {
        lpc_speak_connected();
      }
    }
    else
    {
      led_off(MX_STATUS_LED);
    }
    was_connected = is_connected;
    vTaskDelay(pdMS_TO_TICKS(100U));
  }
}

static void red_led_on(void)
{
  /* LD2 on NUCLEO-C5A3ZG is active-low on PG1. */
  HAL_GPIO_WritePin(RED_LED_PORT, RED_LED_PIN, HAL_GPIO_PIN_RESET);
}

static void red_led_off(void)
{
  HAL_GPIO_WritePin(RED_LED_PORT, RED_LED_PIN, HAL_GPIO_PIN_SET);
}

/** Redefines the HardFault handler from the startup file.
  * brief:  Hard Fault Handler
  * retval: None (infinite loop)
  *
  * The default handler is redefined here so that:
  * 1. The example status can be updated.
  * 2. You can easily set a breakpoint to investigate the issue.
  */
void HardFault_Handler(void)
{
  /* The example encountered an unrecoverable error */
  ExecStatus = EXEC_STATUS_ERROR;

  /* Take a chance to turn the status LED off (this might fail) */
  led_off(MX_STATUS_LED);

  /* Unrecoverable error: infinite loop */
  while (1);
}

/** ----------------------------------------------------------
  * The functions below are used to report the example status.
  * ----------------------------------------------------------
  */

/**
  * brief:  Error notification
  * retval: None (infinite loop)
  */
static void error_handler(void)
{

  while (1)
  {
    /* Repeated flashing status LED (50ms on and 2sec off) when execution loop is exited */
    led_on(MX_STATUS_LED);
    HAL_Delay(50);
    led_off(MX_STATUS_LED);
    HAL_Delay(2000);
  }
} /* end error_handler */

