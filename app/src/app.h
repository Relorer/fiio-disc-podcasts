#ifndef FIO_DISC_PODCASTS_APP_H
#define FIO_DISC_PODCASTS_APP_H

#include <stdbool.h>

#define APP_VERSION "1.0.2"
#define APP_NAME "Podcasts"
#define APP_TF_ROOT "/tmp/sdcard"
#define APP_DATA_ROOT APP_TF_ROOT "/apps/fiio-disc-podcasts/data"
#define APP_MEDIA_ROOT APP_DATA_ROOT "/media"
#define APP_DB_PATH APP_DATA_ROOT "/fiio-disc-podcasts.db"

void app_request_exit(void);
bool app_exiting(void);

#endif
