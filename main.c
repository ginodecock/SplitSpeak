/**
  ******************************************************************************
  * file           : main.c
  * brief          : Main program body
  *                  main() calls the target system initialization,
  *                  then calls the example entry point.
  ******************************************************************************
  *
  * Copyright (c) 2026 G-DC.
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
#include "audio_samples.h"
#include "FreeRTOS.h"
#include "task.h"
#include "stm32c5xx_drivers/utils/i2c_timing/stm32_utils_i2c.h"
#include "stm32c5xx_ll_bus.h"
#include "stm32c5xx_ll_dac.h"
#include "stm32c5xx_ll_gpio.h"
#include <stdbool.h>
/* Private typedef -----------------------------------------------------------*/
typedef struct
{
  uint8_t range_status;
  uint16_t distance_mm;
  uint16_t signal_rate;
  uint16_t ambient_rate;
} vl53l1_measurement_t;

typedef struct
{
  uint32_t sample_count;
  uint32_t valid_count;
  uint32_t profile_count;
  uint32_t distance_count;
  uint32_t signal_sum;
  uint32_t ambient_sum;
  uint32_t distance_sum;
  int32_t net_signal_sum;
  int32_t net_signal_min;
  int32_t net_signal_max;
} vl53l1_calibration_t;

/* Private define ------------------------------------------------------------*/
/* Private macro -------------------------------------------------------------*/
/* Private variables ---------------------------------------------------------*/
app_status_t ExecStatus = EXEC_STATUS_UNKNOWN; /* application status */

/* Private functions prototype -----------------------------------------------*/
static void error_handler(void);
static void tof_sensor_task(void *argument);
static void internet_connected_task(void *argument);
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
static hal_status_t vl53l1_read_measurement(vl53l1_measurement_t *measurement);
static bool vl53l1_collect_calibration(uint32_t duration_ms,
                                       bool require_near_range,
                                       vl53l1_calibration_t *calibration);
static void vl53l1_print_calibration(const char *name,
                                     const vl53l1_calibration_t *calibration);
static void i2c_bus_recover(void);
static bool vl53l1_init(void);
static hal_status_t vl53l1_set_short_distance_mode(void);
static hal_status_t vl53l1_set_timing_budget_us(uint32_t budget_us);
static void vl53l1_deinit(void);
static void audio_speak_startup(void);
static void audio_play_clip(audio_clip_id_t clip_id);
static void audio_speak_number(uint32_t value);
static void audio_speak_lap_time(uint32_t elapsed_ms);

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
#define VL53L1_RANGE_CONFIG_MIN_COUNT_RATE 0x0066U
#define VL53L1_RESULT_AMBIENT_RATE     0x0090U
#define VL53L1_RESULT_SIGNAL_RATE      0x0098U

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

/* Run control: PE13 button (high pulse on press); PC0 blinks during a run. */
#define RUN_BUTTON_PORT                HAL_GPIOE
#define RUN_BUTTON_PIN                 HAL_GPIO_PIN_13
#define RUN_LED_PORT                   HAL_GPIOC
#define RUN_LED_PIN                    HAL_GPIO_PIN_0
#define RUN_LED_BLINK_MS               500U
#define RUN_BUTTON_POLL_MS             20U
#define RUN_BUTTON_DOUBLE_PRESS_MS     500U
#define RUN_PASS_THRESHOLD_MM          400U     /* runner crosses at <= 40 cm */
#define RUN_PASS_CLEAR_SAMPLES         5U       /* 100 ms without a usable near return */
#define RUN_PASS_CANDIDATE_SAMPLES     2U
#define RUN_PASS_MAX_DISTANCE_DELTA_MM 200U
#define RUN_PASS_MIN_SIGNAL_RATE_RAW   0x0040U /* 0.5 MCPS in 7.9 format */
#define VL53L1_AMBIENT_CALIBRATION_MS  2000U
#define VL53L1_PASS_CALIBRATION_MS     1000U
#define VL53L1_CALIBRATION_MIN_SAMPLES 10U
#define VL53L1_CALIBRATION_MIN_DELTA   0x0040

static volatile bool run_active = false;
static volatile bool vl53l1_calibrated = false;
static volatile bool ambient_calibration_requested = false;
static volatile bool ambient_calibration_in_progress = false;
static volatile bool run_session_started = false;
static volatile uint32_t run_session_id = 0U;
static volatile uint32_t run_lap_number = 0U;
static volatile uint32_t run_last_split_ms = 0U;

static hal_i2c_handle_t vl53l1_i2c;
static const char *vl53l1_init_stage = "not started";

/* PA4 is DAC1_OUT1.  Audio clips are 16 kHz 8-bit unsigned PCM in audio_samples.h. */

static void audio_sample(uint16_t sample)
{
  LL_DAC_ConvertData12RightAligned(DAC1, LL_DAC_CHANNEL_1, sample);
  LL_DAC_TrigSWConversion(DAC1, LL_DAC_CHANNEL_1);
}

static void audio_wait_sample(uint32_t start, uint32_t cycles_per_sample)
{
  while ((uint32_t)(DWT->CYCCNT - start) < cycles_per_sample) { }
}

static void audio_silence(uint32_t duration_ms)
{
  const uint32_t cycles_per_sample = SystemCoreClock / AUDIO_SAMPLE_RATE_HZ;
  uint32_t sample_count = (AUDIO_SAMPLE_RATE_HZ * duration_ms) / 1000U;

  while (sample_count-- != 0U)
  {
    const uint32_t start = DWT->CYCCNT;
    audio_sample(AUDIO_DAC_MID);
    audio_wait_sample(start, cycles_per_sample);
  }
}

static void audio_play_clip(audio_clip_id_t clip_id)
{
  const audio_clip_t *clip;
  const uint8_t *samples;
  const uint32_t cycles_per_sample = SystemCoreClock / AUDIO_SAMPLE_RATE_HZ;
  uint32_t i;

  if ((uint32_t)clip_id >= (uint32_t)AUDIO_CLIP_COUNT)
  {
    return;
  }

  clip = &audio_clips[clip_id];
  samples = &audio_pcm_data[clip->offset];
  for (i = 0U; i < clip->length; ++i)
  {
    const uint32_t start = DWT->CYCCNT;
    /* Map 8-bit unsigned PCM (0..255, silence = 128) to 12-bit DAC (0..4095, mid = 2048). */
    audio_sample((uint16_t)samples[i] << 4U);
    audio_wait_sample(start, cycles_per_sample);
  }
}

static void audio_speak_number(uint32_t value)
{
  audio_play_clip((audio_clip_id_t)(value % 60U));
}

static void audio_speak_startup(void)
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
  audio_play_clip(AUDIO_CLIP_STARTUP);
  audio_sample(AUDIO_DAC_MID);
}

/* Announce the current 24-hour wall-clock time using 0..59 PCM clips:
 * e.g. 14:36 -> "14", "36"; 09:05 -> "9", "0", "5"; 14:00 -> "14", "0", "0". */
void audio_speak_current_time(void)
{
  const uint32_t now = app_sntp_get_unix_time();
  const uint32_t hour24 = (now / 3600U) % 24U;
  const uint32_t minute = (now / 60U) % 60U;

  audio_speak_number(hour24);
  audio_silence(120U);

  if (minute < 10U)
  {
    audio_speak_number(0U);
    audio_silence(60U);
  }
  audio_speak_number(minute);
  audio_sample(AUDIO_DAC_MID);
}

void audio_speak_connected(void)
{
  audio_play_clip(AUDIO_CLIP_CONNECTED);
  audio_sample(AUDIO_DAC_MID);
}

/* Voice countdown before timing starts: "3, 2, 1, go" from PCM WAV. */
static void run_countdown(void)
{
  audio_play_clip(AUDIO_CLIP_COUNTDOWN);
  audio_sample(AUDIO_DAC_MID);
}

/* Speak a split time using 0..59 PCM clips as minutes and seconds:
 * 12780 ms -> "13", 85200 ms -> "1", "25", 65000 ms -> "1", "0", "5",
 * 60000 ms -> "1". A sub-half-second split is silent. */
static void audio_speak_lap_time(uint32_t elapsed_ms)
{
  const uint32_t seconds_total = (elapsed_ms + 500U) / 1000U;
  const uint32_t minutes = (seconds_total / 60U) % 60U;
  const uint32_t seconds = seconds_total % 60U;

  if (minutes > 0U)
  {
    audio_speak_number(minutes);
    if (seconds > 0U)
    {
      audio_silence(120U);
      if (seconds < 10U)
      {
        audio_speak_number(0U);
        audio_silence(60U);
      }
      audio_speak_number(seconds);
    }
  }
  else if (seconds > 0U)
  {
    audio_speak_number(seconds);
  }
  audio_sample(AUDIO_DAC_MID);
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
    audio_speak_startup();

    if (ExecStatus != EXEC_STATUS_ERROR)
    {
      BaseType_t task_status;
      PRINTF("[VL53L1] creating ToF sensor task\r\n");
      task_status = xTaskCreate(tof_sensor_task, "ToFSensor",
                                configMINIMAL_STACK_SIZE * 2U, NULL,
                                tskIDLE_PRIORITY + 2U, NULL);
      if (task_status != pdPASS)
      {
        PRINTF("[VL53L1] ToF sensor task creation failed\r\n");
      }

      task_status = xTaskCreate(run_button_task, "RunButton",
                                configMINIMAL_STACK_SIZE * 2U, NULL,
                                tskIDLE_PRIORITY + 3U, NULL);
      if (task_status != pdPASS)
      {
        PRINTF("[RUN] run button task creation failed\r\n");
      }

      task_status = xTaskCreate(internet_connected_task, "InternetConnected",
                                configMINIMAL_STACK_SIZE * 2U, NULL,
                                tskIDLE_PRIORITY + 1U, NULL);
      if (task_status != pdPASS)
      {
        PRINTF("[NET] internet connected task creation failed\r\n");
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
  /* Lower the default 1 MCPS return threshold to 0.5 MCPS so weak leg returns
   * remain measurable; the pass filter separately rejects ambient-dominated
   * measurements. The register uses 9.7 format (128 counts per MCPS). */
  vl53l1_init_stage = "minimum signal threshold";
  if (vl53l1_write16(VL53L1_RANGE_CONFIG_MIN_COUNT_RATE, 0x0040U) != HAL_OK) return false;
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

static hal_status_t vl53l1_read_measurement(vl53l1_measurement_t *measurement)
{
  hal_status_t status;

  status = vl53l1_read8(0x0089U, &measurement->range_status);
  if (status == HAL_OK)
  {
    status = vl53l1_read16(0x0096U, &measurement->distance_mm);
  }
  if (status == HAL_OK)
  {
    status = vl53l1_read16(VL53L1_RESULT_SIGNAL_RATE, &measurement->signal_rate);
  }
  if (status == HAL_OK)
  {
    status = vl53l1_read16(VL53L1_RESULT_AMBIENT_RATE, &measurement->ambient_rate);
  }

  {
    const hal_status_t interrupt_status = vl53l1_write8(0x0086U, 0x01U);
    if (status == HAL_OK && interrupt_status != HAL_OK)
    {
      status = interrupt_status;
    }
  }

  if (status == HAL_OK)
  {
    measurement->range_status &= 0x1FU;
  }
  return status;
}

static bool vl53l1_collect_calibration(uint32_t duration_ms,
                                       bool require_near_range,
                                       vl53l1_calibration_t *calibration)
{
  const TickType_t start_tick = xTaskGetTickCount();
  const TickType_t duration_ticks = pdMS_TO_TICKS(duration_ms);
  bool first_profile_sample = true;

  calibration->sample_count = 0U;
  calibration->valid_count = 0U;
  calibration->profile_count = 0U;
  calibration->distance_count = 0U;
  calibration->signal_sum = 0U;
  calibration->ambient_sum = 0U;
  calibration->distance_sum = 0U;
  calibration->net_signal_sum = 0;
  calibration->net_signal_min = 0;
  calibration->net_signal_max = 0;

  while ((xTaskGetTickCount() - start_tick) < duration_ticks)
  {
    bool ready = false;
    hal_status_t status = vl53l1_data_ready(&ready);

    if (status != HAL_OK)
    {
      PRINTF("[VL53L1] calibration data-ready error status=%d error=0x%08lX\r\n",
             (int)status, (unsigned long)vl53l1_i2c.last_error_codes);
      return false;
    }

    if (ready)
    {
      vl53l1_measurement_t measurement;
      status = vl53l1_read_measurement(&measurement);
      if (status != HAL_OK)
      {
        PRINTF("[VL53L1] calibration read error status=%d error=0x%08lX\r\n",
               (int)status, (unsigned long)vl53l1_i2c.last_error_codes);
        return false;
      }

      ++calibration->sample_count;
      if (measurement.range_status == VL53L1_RANGE_STATUS_VALID)
      {
        ++calibration->valid_count;
        if (!require_near_range ||
            measurement.distance_mm < RUN_PASS_THRESHOLD_MM)
        {
          calibration->distance_sum += measurement.distance_mm;
          ++calibration->distance_count;
        }
      }

      if (!require_near_range ||
          (measurement.range_status == VL53L1_RANGE_STATUS_VALID &&
           measurement.distance_mm < RUN_PASS_THRESHOLD_MM))
      {
        const int32_t net_signal =
          (int32_t)measurement.signal_rate - (int32_t)measurement.ambient_rate;

        ++calibration->profile_count;
        calibration->signal_sum += measurement.signal_rate;
        calibration->ambient_sum += measurement.ambient_rate;
        calibration->net_signal_sum += net_signal;
        if (first_profile_sample)
        {
          calibration->net_signal_min = net_signal;
          calibration->net_signal_max = net_signal;
          first_profile_sample = false;
        }
        else
        {
          if (net_signal < calibration->net_signal_min)
          {
            calibration->net_signal_min = net_signal;
          }
          if (net_signal > calibration->net_signal_max)
          {
            calibration->net_signal_max = net_signal;
          }
        }
      }
    }

    vTaskDelay(pdMS_TO_TICKS(5U));
  }

  if (calibration->profile_count < VL53L1_CALIBRATION_MIN_SAMPLES)
  {
    PRINTF("[VL53L1] calibration insufficient: samples=%lu profile=%lu\r\n",
           (unsigned long)calibration->sample_count,
           (unsigned long)calibration->profile_count);
    return false;
  }
  return true;
}

static void vl53l1_print_calibration(const char *name,
                                     const vl53l1_calibration_t *calibration)
{
  const uint32_t signal_average =
    calibration->signal_sum / calibration->profile_count;
  const uint32_t ambient_average =
    calibration->ambient_sum / calibration->profile_count;
  const int32_t net_signal_average =
    calibration->net_signal_sum / (int32_t)calibration->profile_count;
  const uint32_t distance_average = calibration->distance_count > 0U ?
    calibration->distance_sum / calibration->distance_count : 0U;

  PRINTF("[VL53L1] %s calibration: samples=%lu valid=%lu profile=%lu "
         "distance_avg=%lu mm signal_avg=%lu ambient_avg=%lu "
         "net_avg=%ld net_min=%ld net_max=%ld\r\n",
         name,
         (unsigned long)calibration->sample_count,
         (unsigned long)calibration->valid_count,
         (unsigned long)calibration->profile_count,
         (unsigned long)distance_average,
         (unsigned long)signal_average,
         (unsigned long)ambient_average,
         (long)net_signal_average,
         (long)calibration->net_signal_min,
         (long)calibration->net_signal_max);
}

/* PE13 single press starts/stops a run; a double press calibrates ambient. */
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
  TickType_t click_tick = 0U;
  bool click_pending = false;
  bool pending_click_stopped_run = false;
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
    const TickType_t now = xTaskGetTickCount();
    if (click_pending &&
        (now - click_tick) >= pdMS_TO_TICKS(RUN_BUTTON_DOUBLE_PRESS_MS))
    {
      click_pending = false;
      if (!pending_click_stopped_run)
      {
        if (!vl53l1_calibrated)
        {
          PRINTF("[RUN] start ignored: empty-gate sensor calibration is not ready\r\n");
        }
        else if (ambient_calibration_requested || ambient_calibration_in_progress)
        {
          PRINTF("[RUN] start ignored: ambient calibration is in progress\r\n");
        }
        else
        {
          run_active = true;
          last_toggle = now - pdMS_TO_TICKS(RUN_LED_BLINK_MS);
          PRINTF("[RUN] started\r\n");
        }
      }
    }

    const hal_gpio_pin_state_t current =
      HAL_GPIO_ReadPin(RUN_BUTTON_PORT, RUN_BUTTON_PIN);

    if (current == HAL_GPIO_PIN_SET && previous == HAL_GPIO_PIN_RESET)
    {
      if (click_pending)
      {
        click_pending = false;
        if (ambient_calibration_requested || ambient_calibration_in_progress)
        {
          PRINTF("[RUN] ambient calibration ignored: calibration is already active\r\n");
        }
        else
        {
          ambient_calibration_requested = true;
          PRINTF("[RUN] ambient calibration requested\r\n");
        }
      }
      else
      {
        if (run_active)
        {
          run_active = false;
          if (run_session_started)
          {
            app_splitspeak_post_event("stop", run_session_id,
                                      run_lap_number, run_last_split_ms);
            run_session_started = false;
          }
          HAL_GPIO_WritePin(RUN_LED_PORT, RUN_LED_PIN, HAL_GPIO_PIN_RESET);
          PRINTF("[RUN] stopped\r\n");
          pending_click_stopped_run = true;
        }
        else
        {
          pending_click_stopped_run = false;
        }
        click_pending = true;
        click_tick = now;
        PRINTF("[RUN] press again within %u ms to calibrate ambient\r\n",
               (unsigned int)RUN_BUTTON_DOUBLE_PRESS_MS);
      }
    }
    previous = current;

    if (!run_active)
    {
      HAL_GPIO_WritePin(RUN_LED_PORT, RUN_LED_PIN, HAL_GPIO_PIN_RESET);
    }
    else if ((xTaskGetTickCount() - last_toggle) >= pdMS_TO_TICKS(RUN_LED_BLINK_MS))
    {
      HAL_GPIO_TogglePin(RUN_LED_PORT, RUN_LED_PIN);
      last_toggle = xTaskGetTickCount();
    }
    vTaskDelay(pdMS_TO_TICKS(RUN_BUTTON_POLL_MS));
  }
}

static void tof_sensor_task(void *argument)
{
  vl53l1_measurement_t measurement;
  vl53l1_calibration_t ambient_calibration;
  vl53l1_calibration_t pass_calibration;
  uint16_t previous_candidate_distance = 0U;
  uint8_t candidate_samples = 0U;
  uint8_t clear_samples = 0U;
  bool ready;
  hal_status_t status;
  TickType_t last_heartbeat = 0U;
  TickType_t last_pass_tick = 0U;
  bool pass_armed = false;
  bool countdown_done = false;
  int32_t ambient_net_average;
  int32_t pass_net_average;
  int32_t pass_net_threshold;
  bool pass_signal_increases;
  (void)argument;

  red_led_off();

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
  PRINTF("[VL53L1] calibrating empty gate for %u ms\r\n",
         (unsigned int)VL53L1_AMBIENT_CALIBRATION_MS);
  ambient_calibration_in_progress = true;
  if (!vl53l1_collect_calibration(VL53L1_AMBIENT_CALIBRATION_MS, false,
                                  &ambient_calibration))
  {
    ambient_calibration_in_progress = false;
    PRINTF("[VL53L1] empty-gate calibration failed; run start is disabled\r\n");
    vl53l1_deinit();
    vTaskDelete(NULL);
  }
  vl53l1_print_calibration("ambient", &ambient_calibration);
  ambient_calibration_in_progress = false;
  vl53l1_calibrated = true;

  for (;;)
  {
    /* Between runs re-arm the pass detection and drain pending samples so the
     * timed sequencer is idle and clean before the next start. */
    if (!run_active)
    {
      bool pending = false;
      red_led_off();
      if (ambient_calibration_requested)
      {
        vl53l1_calibration_t updated_ambient_calibration;
        ambient_calibration_requested = false;
        ambient_calibration_in_progress = true;
        PRINTF("[VL53L1] recalibrating empty gate for %u ms; keep gate clear\r\n",
               (unsigned int)VL53L1_AMBIENT_CALIBRATION_MS);
        if (vl53l1_collect_calibration(VL53L1_AMBIENT_CALIBRATION_MS, false,
                                       &updated_ambient_calibration))
        {
          ambient_calibration = updated_ambient_calibration;
          vl53l1_print_calibration("ambient", &ambient_calibration);
          PRINTF("[VL53L1] ambient calibration updated\r\n");
        }
        else
        {
          PRINTF("[VL53L1] ambient recalibration failed; previous profile retained\r\n");
        }
        ambient_calibration_in_progress = false;
      }
      if (vl53l1_data_ready(&pending) == HAL_OK && pending)
      {
        (void)vl53l1_write8(0x0086U, 0x01U);
      }
      pass_armed = false;
      candidate_samples = 0U;
      clear_samples = 0U;
      countdown_done = false;
      vTaskDelay(pdMS_TO_TICKS(RUN_BUTTON_POLL_MS));
      continue;
    }
    if (!countdown_done)
    {
      PRINTF("[VL53L1] stand at the crossing distance for pass calibration\r\n");
      PRINTF("[VL53L1] calibrating runner profile for %u ms\r\n",
             (unsigned int)VL53L1_PASS_CALIBRATION_MS);
      if (!vl53l1_collect_calibration(VL53L1_PASS_CALIBRATION_MS, true,
                                      &pass_calibration))
      {
        if (run_active)
        {
          PRINTF("[VL53L1] pass calibration failed; run cancelled\r\n");
          run_active = false;
        }
        continue;
      }
      vl53l1_print_calibration("pass", &pass_calibration);
      if (!run_active)
      {
        continue;
      }

      ambient_net_average = ambient_calibration.net_signal_sum /
                            (int32_t)ambient_calibration.profile_count;
      pass_net_average = pass_calibration.net_signal_sum /
                         (int32_t)pass_calibration.profile_count;
      pass_signal_increases = pass_net_average > ambient_net_average;
      {
        const int32_t profile_delta = pass_net_average - ambient_net_average;
        if (profile_delta > -(int32_t)VL53L1_CALIBRATION_MIN_DELTA &&
            profile_delta < (int32_t)VL53L1_CALIBRATION_MIN_DELTA)
        {
          PRINTF("[VL53L1] calibration profiles are too similar: ambient_net=%ld "
                 "pass_net=%ld delta=%ld; run cancelled\r\n",
                 (long)ambient_net_average, (long)pass_net_average,
                 (long)profile_delta);
          run_active = false;
          continue;
        }
        pass_net_threshold = ambient_net_average + (profile_delta / 2);
      }
      PRINTF("[VL53L1] detector profile: ambient_net=%ld pass_net=%ld "
             "threshold=%ld direction=%s\r\n",
             (long)ambient_net_average, (long)pass_net_average,
             (long)pass_net_threshold,
             pass_signal_increases ? "higher" : "lower");

      run_countdown();
      if (!run_active)
      {
        continue;
      }
      /* Timer runs from the end of the countdown; each pass resets it. */
      last_pass_tick = xTaskGetTickCount();
      pass_armed = false;
      candidate_samples = 0U;
      clear_samples = 0U;
      ++run_session_id;
      if (run_session_id == 0U)
      {
        ++run_session_id;
      }
      run_lap_number = 0U;
      run_last_split_ms = 0U;
      run_session_started = true;
      app_splitspeak_post_event("start", run_session_id, 0U, 0U);
      countdown_done = true;
    }
    /* Data-ready is polled over I2C so it does not depend on the GPIO1 wiring
     * or polarity. */
    ready = false;
    status = vl53l1_data_ready(&ready);
    if (status == HAL_OK && ready)
    {
      status = vl53l1_read_measurement(&measurement);
      if (status == HAL_OK)
      {
        const bool range_valid =
          measurement.range_status == VL53L1_RANGE_STATUS_VALID;
        const bool usable_signal =
          range_valid && measurement.signal_rate >= RUN_PASS_MIN_SIGNAL_RATE_RAW;
        const int32_t net_signal =
          (int32_t)measurement.signal_rate - (int32_t)measurement.ambient_rate;
        const bool matches_pass_profile = pass_signal_increases ?
          net_signal > pass_net_threshold : net_signal < pass_net_threshold;
        const bool gate_occupied =
          measurement.distance_mm < RUN_PASS_THRESHOLD_MM &&
          usable_signal && matches_pass_profile;

        if (gate_occupied)
        {
          red_led_on();
        }
        else
        {
          red_led_off();
        }

        if (measurement.distance_mm >= RUN_PASS_THRESHOLD_MM)
        {
          candidate_samples = 0U;
          if (clear_samples < RUN_PASS_CLEAR_SAMPLES)
          {
            ++clear_samples;
          }
          if (clear_samples >= RUN_PASS_CLEAR_SAMPLES)
          {
            pass_armed = true;
          }
        }
        else
        {
          clear_samples = 0U;
          if (pass_armed && gate_occupied)
          {
            uint16_t distance_delta =
              (measurement.distance_mm > previous_candidate_distance) ?
              (uint16_t)(measurement.distance_mm - previous_candidate_distance) :
              (uint16_t)(previous_candidate_distance - measurement.distance_mm);

            if (candidate_samples == 0U ||
                distance_delta > RUN_PASS_MAX_DISTANCE_DELTA_MM)
            {
              candidate_samples = 1U;
            }
            else if (candidate_samples < RUN_PASS_CANDIDATE_SAMPLES)
            {
              ++candidate_samples;
            }
            previous_candidate_distance = measurement.distance_mm;

            if (candidate_samples >= RUN_PASS_CANDIDATE_SAMPLES)
            {
              const TickType_t now = xTaskGetTickCount();
              const uint32_t elapsed_ms =
                (uint32_t)((now - last_pass_tick) * portTICK_PERIOD_MS);
              last_pass_tick = now;
              ++run_lap_number;
              run_last_split_ms = elapsed_ms;
              pass_armed = false;
              candidate_samples = 0U;
              PRINTF("[RUN] split %lu.%lu s\r\n",
                     (unsigned long)(elapsed_ms / 1000U),
                     (unsigned long)((elapsed_ms / 100U) % 10U));
              red_led_off();
              app_splitspeak_post_event("lap", run_session_id,
                                        run_lap_number, elapsed_ms);
              audio_speak_lap_time(elapsed_ms);
            }
          }
          else
          {
            candidate_samples = 0U;
          }
        }
      }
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
    /* The sensor ranges every ~20 ms; poll well below that so samples are
     * picked up without added latency. */
    vTaskDelay(pdMS_TO_TICKS(5U));
  }
}

static void internet_connected_task(void *argument)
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
        audio_speak_connected();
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

