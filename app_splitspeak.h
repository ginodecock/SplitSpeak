#ifndef APP_SPLITSPEAK_H
#define APP_SPLITSPEAK_H
#include <stdint.h>
void app_splitspeak_start(void);
/* Queue one split time (ms) for a background HTTP POST. */
void app_splitspeak_post_split(uint32_t split_ms);
#endif
