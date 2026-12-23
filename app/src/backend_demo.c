#include "backend.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "app.h"
#include "localization.h"

/* In-memory sample library with simulated downloads. */

static podcast_t podcasts[] = {
    {
        .id = 1,
        .title = "History in Minutes",
        .author = "History Desk",
        .description = "Short stories from ancient Rome to the twentieth century.",
        .keywords = "history rome",
        .feed_url = "https://example.invalid/history.xml",
        .image_url = "",
        .color = 0xFF7A59,
        .subscribed = true,
    },
    {
        .id = 2,
        .title = "Tech Explained",
        .author = "Code and Context",
        .description = "How gadgets, networks and artificial intelligence work.",
        .keywords = "tech technology",
        .feed_url = "https://example.invalid/tech.xml",
        .image_url = "",
        .color = 0x5FD3C4,
        .subscribed = false,
    },
    {
        .id = 3,
        .title = "Science in Brief",
        .author = "Lab 42",
        .description = "Big questions in short episodes.",
        .keywords = "science",
        .feed_url = "https://example.invalid/science.xml",
        .image_url = "",
        .color = 0x7C9CFF,
        .subscribed = true,
    },
    {
        .id = 4,
        .title = "Film Notes",
        .author = "Frame by Frame",
        .description = "A closer look at films worth watching again.",
        .keywords = "cinema movie",
        .feed_url = "https://example.invalid/cinema.xml",
        .image_url = "",
        .color = 0xF2C14E,
        .subscribed = false,
    },
};

static episode_t episodes[] = {
    {.id = 101, .podcast_id = 1, .title = "Why Did Rome Fall?",
     .description = "A crisis of leadership, inflation and the cost of defending Rome.",
     .enclosure_url = "https://example.invalid/history/101.mp3", .duration_s = 760,
     .pub_days_ago = 2, .dl = DL_DONE, .progress = 100, .progress_f = 100.0f},
    {.id = 102, .podcast_id = 1, .title = "The Lost Library",
     .description = "What happened to the books collected by Ivan the Terrible?",
     .enclosure_url = "https://example.invalid/history/102.mp3", .duration_s = 920,
     .pub_days_ago = 9, .dl = DL_NONE},
    {.id = 103, .podcast_id = 1, .title = "Voyager at 45",
     .description = "How two spacecraft launched in 1977 keep working in interstellar space.",
     .enclosure_url = "https://example.invalid/history/103.mp3", .duration_s = 640,
     .pub_days_ago = 16, .dl = DL_NONE},
    {.id = 201, .podcast_id = 2, .title = "Why Is Wi-Fi 7 Faster?",
     .description = "Multi-link operation, wider channels and 4K-QAM explained.",
     .enclosure_url = "https://example.invalid/tech/201.mp3", .duration_s = 1080,
     .pub_days_ago = 1, .dl = DL_NONE},
    {.id = 202, .podcast_id = 2, .title = "How TLS Works",
     .description = "Certificates, handshakes and a little math.",
     .enclosure_url = "https://example.invalid/tech/202.mp3", .duration_s = 1320,
     .pub_days_ago = 8, .dl = DL_NONE},
    {.id = 301, .podcast_id = 3, .title = "What Is Time?",
     .description = "From the SI second to gravitational time dilation.",
     .enclosure_url = "https://example.invalid/science/301.mp3", .duration_s = 1140,
     .pub_days_ago = 3, .dl = DL_NONE},
    {.id = 302, .podcast_id = 3, .title = "Where Did Oxygen Come From?",
     .description = "The Great Oxidation Event.",
     .enclosure_url = "https://example.invalid/science/302.mp3", .duration_s = 890,
     .pub_days_ago = 11, .dl = DL_NONE},
    {.id = 401, .podcast_id = 4, .title = "Revisiting The Matrix",
     .description = "A fresh look at the 1999 film.",
     .enclosure_url = "https://example.invalid/cinema/401.mp3", .duration_s = 1560,
     .pub_days_ago = 4, .dl = DL_NONE},
    {.id = 402, .podcast_id = 4, .title = "Wes Anderson in Color",
     .description = "How a color palette can tell a story.",
     .enclosure_url = "https://example.invalid/cinema/402.mp3", .duration_s = 1010,
     .pub_days_ago = 13, .dl = DL_NONE},
};

static const int podcast_count = (int)(sizeof(podcasts) / sizeof(podcasts[0]));
static const int episode_count = (int)(sizeof(episodes) / sizeof(episodes[0]));
static int revision;
static time_t opened_at[sizeof(podcasts) / sizeof(podcasts[0])];
/* Preview-only flag: shows the new-episode badge on the first subscription. */
static bool demo_new_episode;

static void bump(void)
{
    ++revision;
}

void backend_init(void)
{
    revision = 1;
    demo_new_episode = getenv("PODCASTS_PREVIEW_NEW") != NULL;
    backend_revision();
}

int backend_revision(void)
{
    return revision;
}

int backend_podcast_count(void)
{
    return podcast_count;
}

podcast_t *backend_podcast_at(int index)
{
    if (index < 0 || index >= podcast_count)
        return NULL;
    return &podcasts[index];
}

podcast_t *backend_podcast_by_id(int id)
{
    for (int i = 0; i < podcast_count; ++i) {
        if (podcasts[i].id == id)
            return &podcasts[i];
    }
    return NULL;
}

episode_t *backend_episode_by_id(int episode_id)
{
    for (int i = 0; i < episode_count; ++i) {
        if (episodes[i].id == episode_id)
            return &episodes[i];
    }
    return NULL;
}

int backend_list_episodes(int id, int *ids, int capacity)
{
    int count = 0;
    for (int i = 0; i < episode_count && count < capacity; ++i)
        if (id ? episodes[i].podcast_id == id : episodes[i].dl != DL_NONE)
            ids[count++] = episodes[i].id;
    return count;
}

episode_t *backend_episode_at(int podcast_id, int index)
{
    int seen = 0;
    for (int i = 0; i < episode_count; ++i) {
        if (episodes[i].podcast_id != podcast_id)
            continue;
        if (seen++ == index)
            return &episodes[i];
    }
    return NULL;
}

int backend_episode_count(int podcast_id)
{
    int count = 0;
    for (int i = 0; i < episode_count; ++i) {
        if (episodes[i].podcast_id == podcast_id)
            ++count;
    }
    return count;
}

static void ascii_lower(char *dst, size_t dst_size, const char *src)
{
    size_t i = 0;
    for (; src[i] && i + 1 < dst_size; ++i) {
        unsigned char c = (unsigned char)src[i];
        dst[i] = (char)(c < 128 ? tolower(c) : c);
    }
    dst[i] = '\0';
}

int backend_search(const char *query, int *ids, int max_ids)
{
    char needle[96] = "";
    if (query)
        ascii_lower(needle, sizeof(needle), query);
    int count = 0;
    for (int i = 0; i < podcast_count && count < max_ids; ++i) {
        if (needle[0] == '\0') {
            ids[count++] = podcasts[i].id;
            continue;
        }
        char haystack[320];
        char lower[320];
        snprintf(haystack, sizeof(haystack), "%s %s %s", podcasts[i].title,
                 podcasts[i].author, podcasts[i].keywords);
        ascii_lower(lower, sizeof(lower), haystack);
        if (strstr(lower, needle))
            ids[count++] = podcasts[i].id;
    }
    return count;
}

void backend_subscribe(int podcast_id, bool subscribed)
{
    podcast_t *podcast = backend_podcast_by_id(podcast_id);
    if (!podcast || podcast->subscribed == subscribed)
        return;
    podcast->subscribed = subscribed;
    bump();
}

bool backend_podcast_has_new_episodes(int podcast_id)
{
    if (podcast_id <= 0 || podcast_id > podcast_count || !podcasts[podcast_id - 1].subscribed)
        return false;
    if (podcast_id == 1 && demo_new_episode)
        return true;
    for (int i = 0; i < episode_count; ++i)
        if (episodes[i].podcast_id == podcast_id &&
            episodes[i].published_at > (int64_t)opened_at[podcast_id - 1])
            return true;
    return false;
}

void backend_podcast_opened(int podcast_id)
{
    if (podcast_id <= 0 || podcast_id > podcast_count)
        return;
    if (backend_podcast_has_new_episodes(podcast_id))
        bump();
    if (podcast_id == 1)
        demo_new_episode = false;
    opened_at[podcast_id - 1] = time(NULL);
}

void backend_toggle_download(int episode_id)
{
    episode_t *episode = backend_episode_by_id(episode_id);
    if (!episode)
        return;
    switch (episode->dl) {
    case DL_NONE:
    case DL_ERROR:
        episode->dl = DL_DOWNLOADING;
        episode->progress = 0;
        episode->progress_f = 0.0f;
        break;
    case DL_QUEUED:
    case DL_DOWNLOADING:
    case DL_DONE:
        episode->dl = DL_NONE;
        episode->progress = 0;
        episode->progress_f = 0.0f;
        break;
    }
    bump();
}

int backend_artwork_revision(void) { return 0; }

void backend_poll(uint32_t dt_ms, bool interacting, wifi_state wifi)
{
    (void)interacting;
    (void)wifi;
    bool finished = false;
    for (int i = 0; i < episode_count; ++i) {
        episode_t *episode = &episodes[i];
        if (episode->dl != DL_DOWNLOADING)
            continue;
        episode->progress_f += (float)dt_ms * 0.02f;
        if (episode->progress_f >= 100.0f) {
            episode->progress_f = 100.0f;
            episode->progress = 100;
            episode->dl = DL_DONE;
            finished = true;
        } else {
            episode->progress = (int)episode->progress_f;
        }
    }
    if (finished)
        bump();
}

void backend_episode_path(const episode_t *episode, char *out, size_t out_size)
{
    if (!episode || !out || out_size == 0)
        return;
    snprintf(out, out_size, APP_MEDIA_ROOT "/ep%d.mp3", episode->id);
}

const char *backend_download_state_text(const episode_t *episode)
{
    if (!episode)
        return "";
    switch (episode->dl) {
    case DL_QUEUED:
        return T(QUEUED);
    case DL_DOWNLOADING:
        return T(DOWNLOADING);
    case DL_DONE:
        return T(DOWNLOADED);
    case DL_ERROR:
        return T(DOWNLOAD_FAILED);
    case DL_NONE:
    default:
        return T(NOT_DOWNLOADED);
    }
}

void backend_shutdown(void) {}
void backend_request_search(const char *query) { (void)query; }
const char *backend_search_status(void) { return NULL; }
void backend_refresh_feed(int id) { (void)id; }
bool backend_episode_has_transcript(const episode_t *episode)
{
    (void)episode;
    return false;
}

const char *backend_feed_status(int id) { (void)id; return NULL; }

void backend_artwork_keys(const podcast_t *podcast, const episode_t *ep, char *base, char *fallback, size_t size)
{
    (void)podcast;
    (void)ep;
    (void)size;
    base[0] = fallback[0] = 0;
}

bool backend_artwork_path(const podcast_t *podcast, const episode_t *episode, char *out, size_t size)
{
    (void)podcast;
    (void)episode;
    (void)out;
    (void)size;
    return false;
}

const char *backend_episode_description(const episode_t *episode)
{
    if (episode && episode->id == 101)
        return "Why did Rome lose its western provinces? We look at three turning points.\n\n"
               "00:00  Who chose the emperors during the crisis of the third century?\n\n"
               "03:20  What does the silver content of Roman coins tell us about inflation?\n\n"
               "08:40  How much did it cost to defend the frontiers?\n\n"
               "11:30  What survived the fall of Rome in 476?";
    return episode ? episode->description : "";
}

const updates_t *backend_updates(void)
{
    static const updates_t demo = {
        .items = {
            {.tag = "v" APP_VERSION, .notes = "Smoother list scrolling."},
            {.tag = "v1.0.4", .notes = "Faster navigation and cached artwork."},
            {.tag = "v1.0.3", .notes = "Improved navigation and search."}
        },
        .count = 3
    };
    return &demo;
}
void backend_check_updates(void) {}
void backend_install_update(int index) { (void)index; }
