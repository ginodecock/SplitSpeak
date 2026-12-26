#ifndef APP_SPLITSPEAK_H
#define APP_SPLITSPEAK_H
#include <stdint.h>
void app_splitspeak_start(void);
/* Queue one session event for a background HTTP POST. */
void app_splitspeak_post_event(const char *event, uint32_t session_id,
                               uint32_t lap_number, uint32_t split_ms);
#endif
