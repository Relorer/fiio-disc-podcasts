#ifndef FIO_DISC_PODCASTS_BACKEND_H
#define FIO_DISC_PODCASTS_BACKEND_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    char tag[24], notes[1024], digest[72];
    unsigned size;
    bool available;
} release_t;

typedef struct {
    release_t items[20];
    int count, percent;
    bool busy, installed;
    const char *status;
} updates_t;

const updates_t *backend_updates(void);
void backend_check_updates(void);
void backend_install_update(int index);

#define BACKEND_LIBRARY_LIMIT 2048
#define BACKEND_MAX_RESULTS 16

typedef enum {
    DL_NONE = 0,
    DL_QUEUED,
    DL_DOWNLOADING,
    DL_DONE,
    DL_ERROR,
} download_state;

typedef struct {
    int id;
    char title[96];
    char author[64];
    char description[220];
    char keywords[96]; /* demo-search helper; SQLite backend searches FTS/description */
    char feed_url[1024];
    char image_url[192];
    uint32_t color;
    bool subscribed;
} podcast_t;

typedef struct {
    int id;
    int podcast_id;
    char title[128];
    char description[260];
    char enclosure_url[2048];
    char guid[256];
    int64_t published_at;
    int duration_s;
    int pub_days_ago;
    download_state dl;
    int progress;       /* 0..100, valid while DL_DOWNLOADING / DL_DONE */
    float progress_f;   /* internal simulation accumulator */
    int position_ms;    /* legacy library field */
} episode_t;

void backend_init(void);
void backend_shutdown(void);
void backend_request_search(const char *query);
const char *backend_search_status(void);
const char *backend_feed_status(int podcast_id);
void backend_refresh_feed(int podcast_id);
void backend_artwork_keys(const podcast_t *podcast, const episode_t *ep, char *base, char *fallback, size_t size);
bool backend_artwork_path(const podcast_t *podcast, const episode_t *episode, char *out, size_t size);
const char *backend_episode_description(const episode_t *episode);
bool backend_episode_has_transcript(const episode_t *episode);
typedef enum { WIFI_UNKNOWN, WIFI_CONNECTING, WIFI_LINKED } wifi_state;
void backend_poll(uint32_t dt_ms, bool interacting, wifi_state wifi);
int backend_artwork_revision(void);

int backend_revision(void);

int backend_podcast_count(void);
podcast_t *backend_podcast_at(int index);
podcast_t *backend_podcast_by_id(int id);

int backend_episode_count(int podcast_id);
/* A positive ID selects a feed. Zero selects the downloads tab. */
int backend_list_episodes(int podcast_id, int *ids, int capacity);
episode_t *backend_episode_by_id(int episode_id);
episode_t *backend_episode_at(int podcast_id, int index);

/* Copies matching podcast ids (all podcasts for an empty query). */
int backend_search(const char *query, int *ids, int max_ids);

void backend_subscribe(int podcast_id, bool subscribed);
void backend_toggle_download(int episode_id);

/* True when a subscribed podcast has an episode newer than its last opened time. */
bool backend_podcast_has_new_episodes(int podcast_id);
/* Marks the podcast page as opened now and clears its new-episode state. */
void backend_podcast_opened(int podcast_id);


/* Builds the local path of a downloaded episode. */
void backend_episode_path(const episode_t *episode, char *out, size_t out_size);

const char *backend_download_state_text(const episode_t *episode);

#ifdef __cplusplus
}
#endif

#endif
