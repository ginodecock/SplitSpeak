#include "app_splitspeak.h"
#include "app_lwip.h"
#include "app_logger.h"
#include "app_sntp_client.h"
#include "app_config.h"
#include "main.h"
#include "FreeRTOS.h"
#include "task.h"
#include "queue.h"
#include "lwip/api.h"
#include "mx_hal_def.h"
#include <stdio.h>
#include <string.h>

#define APP_NAME "AppSplitSpeak"
#define USER_BUTTON_PORT HAL_GPIOC
#define USER_BUTTON_PIN HAL_GPIO_PIN_13
#define SPLITSPEAK_HOST "g-dc.be"
#define SPLITSPEAK_DEVICE "splitspeak-01"

typedef struct
{
  char event[6];
  uint32_t session_id;
  uint32_t lap_number;
  uint32_t split_ms;
  uint64_t timestamp;
  uint8_t timestamp_valid;
} split_event_t;

static ip_addr_t split_speak_address;
static uint8_t split_speak_address_valid;
static QueueHandle_t split_queue;

static void split_speak_format_u64(char *buffer, size_t buffer_size, uint64_t value)
{
  char reversed[20];
  size_t digits = 0U;
  size_t i;

  do
  {
    reversed[digits++] = (char)('0' + (value % 10ULL));
    value /= 10ULL;
  } while (value != 0ULL && digits < sizeof(reversed));

  if (buffer_size <= digits)
  {
    if (buffer_size > 0U)
      buffer[0] = '\0';
    return;
  }
  for (i = 0U; i < digits; ++i)
    buffer[i] = reversed[digits - i - 1U];
  buffer[digits] = '\0';
}

static void split_speak_post(const char *body)
{
  ip_addr_t address;
  struct netconn *conn;
  char request[512];
  int body_len;
  int request_len;
  err_t err;
  size_t bytes_written = 0U;
  struct netbuf *response = NULL;
  void *response_data = NULL;
  u16_t response_len = 0U;

  if (split_speak_address_valid == 0U)
  {
    if (app_lwip_dns_resolve(SPLITSPEAK_HOST, &split_speak_address, 10000U) != EXEC_STATUS_OK)
      return;
    split_speak_address_valid = 1U;
  }

  address = split_speak_address;
  conn = netconn_new(NETCONN_TCP);
  if (conn == NULL)
  {
    APP_LOG_ERROR(APP_NAME, "Plain HTTP socket allocation failed\n");
    return;
  }
  err = netconn_connect(conn, &address, 83);
  if (err != ERR_OK)
  {
    APP_LOG_ERROR(APP_NAME, "Plain HTTP connect failed (%d)\n", err);
    split_speak_address_valid = 0U;
    netconn_delete(conn);
    return;
  }
  netconn_set_sendtimeout(conn, 10000U);
  netconn_set_recvtimeout(conn, 10000U);

  body_len = (int)strlen(body);
  request_len = snprintf(request, sizeof(request),
    "POST /sense/splitspeak HTTP/1.1\r\nHost: " SPLITSPEAK_HOST
    "\r\nContent-Type: application/json\r\nContent-Length: %d\r\n"
    "Connection: close\r\n\r\n%s", body_len, body);
  if (body_len > 0 && body_len < 256 &&
      request_len > 0 && request_len < (int)sizeof(request))
    err = netconn_write_partly(conn, request, (size_t)request_len, NETCONN_COPY,
                               &bytes_written);
  else
    err = ERR_VAL;

  if (err != ERR_OK || bytes_written != (size_t)request_len)
  {
    APP_LOG_ERROR(APP_NAME, "Plain HTTP SplitSpeak POST failed (%d, %lu/%d bytes)\n",
                  err, (unsigned long)bytes_written, request_len);
  }
  else
  {
    APP_LOG_INFO(APP_NAME, "Plain HTTP SplitSpeak POST queued (%lu bytes); waiting for response\n",
                 (unsigned long)bytes_written);

    err = netconn_recv(conn, &response);
    if (err == ERR_OK && response != NULL)
    {
      if (netbuf_data(response, &response_data, &response_len) == ERR_OK)
      {
        APP_LOG_INFO(APP_NAME, "Plain HTTP SplitSpeak response (%u bytes): %.*s\n",
                     (unsigned)response_len, (int)response_len,
                     (const char *)response_data);
      }
      else
      {
        APP_LOG_ERROR(APP_NAME, "Plain HTTP response buffer is invalid\n");
      }
      netbuf_delete(response);
    }
    else
    {
      APP_LOG_ERROR(APP_NAME, "Plain HTTP response receive failed (%d)\n", err);
    }
  }

  netconn_close(conn);
  netconn_delete(conn);
}

static void split_speak_task(void *argument)
{
  hal_gpio_config_t config = {0};
  hal_gpio_pin_state_t previous = HAL_GPIO_PIN_RESET;
  (void)argument;
  HAL_RCC_GPIOC_EnableClock();
  config.mode = HAL_GPIO_MODE_INPUT;
  config.pull = HAL_GPIO_PULL_DOWN;
  HAL_GPIO_Init(USER_BUTTON_PORT, USER_BUTTON_PIN, &config);
  for (;;)
  {
    hal_gpio_pin_state_t current = HAL_GPIO_ReadPin(USER_BUTTON_PORT, USER_BUTTON_PIN);
    if (current == HAL_GPIO_PIN_SET && previous == HAL_GPIO_PIN_RESET)
    {
      char body[40];
      char formatted_time[20];

      audio_speak_current_time();
      if (app_sntp_format_time(formatted_time, sizeof(formatted_time)) >= 0)
      {
        (void)snprintf(body, sizeof(body), "splittime=%s", formatted_time);
        split_speak_post(body);
      }
      else
      {
        APP_LOG_ERROR(APP_NAME, "Unable to read RTC time for SplitSpeak POST\n");
      }
    }
    previous = current;
    vTaskDelay(pdMS_TO_TICKS(20U));
  }
}

/* Blocks on the event queue and POSTs each session event as JSON. Runs on its
 * own task so a slow network never
 * blocks the lap detection. */
static void split_post_task(void *argument)
{
  split_event_t event;
  (void)argument;

  for (;;)
  {
    if (xQueueReceive(split_queue, &event, portMAX_DELAY) == pdTRUE)
    {
      char body[256];
      char timestamp_text[21];
      split_speak_format_u64(timestamp_text, sizeof(timestamp_text), event.timestamp);
      (void)snprintf(body, sizeof(body),
        "{\"device\":\"" SPLITSPEAK_DEVICE "\",\"event\":\"%s\","
        "\"session_id\":%lu,\"lap_number\":%lu,\"split_ms\":%lu,"
        "\"timestamp_valid\":%s,\"timestamp\":%s}",
        event.event, (unsigned long)event.session_id,
        (unsigned long)event.lap_number, (unsigned long)event.split_ms,
        event.timestamp_valid ? "true" : "false",
        timestamp_text);
      split_speak_post(body);
    }
  }
}

void app_splitspeak_post_event(const char *event_name, uint32_t session_id,
                               uint32_t lap_number, uint32_t split_ms)
{
  split_event_t event;
  if (event_name == NULL || strlen(event_name) >= sizeof(event.event))
    return;
  memset(&event, 0, sizeof(event));
  (void)snprintf(event.event, sizeof(event.event), "%s", event_name);
  event.session_id = session_id;
  event.lap_number = lap_number;
  event.split_ms = split_ms;
  event.timestamp_valid = app_sntp_is_internet_connected();
  event.timestamp = event.timestamp_valid ?
    ((uint64_t)app_sntp_get_unix_time() * 1000ULL) : 0ULL;
  if (split_queue == NULL || xQueueSend(split_queue, &event, 0U) != pdTRUE)
  {
    APP_LOG_ERROR(APP_NAME, "Session event queue full; %s event dropped\n",
                  event.event);
  }
}

void app_splitspeak_start(void)
{
  split_queue = xQueueCreate(8U, sizeof(split_event_t));

  xTaskCreate(split_post_task, "SplitPost", configMINIMAL_STACK_SIZE * 4U,
              NULL, APP_SNTP_CLIENT_THREAD_PRIO, NULL);

  xTaskCreate(split_speak_task, APP_NAME, configMINIMAL_STACK_SIZE * 4U,
              NULL, APP_SNTP_CLIENT_THREAD_PRIO, NULL);
}
