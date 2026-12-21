#include "backend.h"

#include <ctype.h>
#include <stdio.h>
#include <string.h>

#include "app.h"

/* In-memory sample library with simulated downloads. */

static podcast_t podcasts[] = {
    {
        .id = 1,
        .title = "История за 60 секунд",
        .author = "Медиа Проект",
        .description = "Короткие истории о важных событиях: от Древнего Рима до XX века.",
        .keywords = "history istoriya история",
        .feed_url = "https://example.invalid/history.xml",
        .image_url = "",
        .color = 0xFF7A59,
        .subscribed = true,
    },
    {
        .id = 2,
        .title = "Технологии без воды",
        .author = "Код и смысл",
        .description = "Объясняем, как устроены гаджеты, сети и искусственный интеллект.",
        .keywords = "tech technology технологии",
        .feed_url = "https://example.invalid/tech.xml",
        .image_url = "",
        .color = 0x5FD3C4,
        .subscribed = false,
    },
    {
        .id = 3,
        .title = "Наука на пальцах",
        .author = "Лаборатория 42",
        .description = "Наука для тех, у кого мало времени.",
        .keywords = "science наука",
        .feed_url = "https://example.invalid/science.xml",
        .image_url = "",
        .color = 0x7C9CFF,
        .subscribed = true,
    },
    {
        .id = 4,
        .title = "Кино и смысл",
        .author = "Кадр за кадром",
        .description = "Разбираем фильмы, которые стоит пересмотреть.",
        .keywords = "cinema movie кино",
        .feed_url = "https://example.invalid/cinema.xml",
        .image_url = "",
        .color = 0xF2C14E,
        .subscribed = false,
    },
};

static episode_t episodes[] = {
    {.id = 101, .podcast_id = 1, .title = "Почему пал Древний Рим?",
     .description = "Кризис III века, инфляция и армия: три причины, которые объясняют всё.",
     .enclosure_url = "https://example.invalid/history/101.mp3", .duration_s = 760,
     .pub_days_ago = 2, .dl = DL_DONE, .progress = 100, .progress_f = 100.0f},
    {.id = 102, .podcast_id = 1, .title = "Загадка библиотеки Ивана Грозного",
     .description = "Что на самом деле случилось с собранием книг первого русского царя.",
     .enclosure_url = "https://example.invalid/history/102.mp3", .duration_s = 920,
     .pub_days_ago = 9, .dl = DL_NONE},
    {.id = 103, .podcast_id = 1, .title = "Полёт «Вояджера»: 45 лет в пути",
     .description = "Как два аппарата из 1977 года до сих пор работают в межзвёздном пространстве.",
     .enclosure_url = "https://example.invalid/history/103.mp3", .duration_s = 640,
     .pub_days_ago = 16, .dl = DL_NONE},
    {.id = 201, .podcast_id = 2, .title = "Почему Wi-Fi 7 быстрее?",
     .description = "MLO, 320 МГц и 4K-QAM простыми словами.",
     .enclosure_url = "https://example.invalid/tech/201.mp3", .duration_s = 1080,
     .pub_days_ago = 1, .dl = DL_NONE},
    {.id = 202, .podcast_id = 2, .title = "Как работает TLS простыми словами",
     .description = "Сертификаты, рукопожатие и немного математики.",
     .enclosure_url = "https://example.invalid/tech/202.mp3", .duration_s = 1320,
     .pub_days_ago = 8, .dl = DL_NONE},
    {.id = 301, .podcast_id = 3, .title = "Что такое время?",
     .description = "От секунды СИ до гравитационного замедления времени.",
     .enclosure_url = "https://example.invalid/science/301.mp3", .duration_s = 1140,
     .pub_days_ago = 3, .dl = DL_NONE},
    {.id = 302, .podcast_id = 3, .title = "Откуда взялся кислород",
     .description = "Великая кислородная катастрофа и её последствия.",
     .enclosure_url = "https://example.invalid/science/302.mp3", .duration_s = 890,
     .pub_days_ago = 11, .dl = DL_NONE},
    {.id = 401, .podcast_id = 4, .title = "Почему «Матрица» всё ещё актуальна",
     .description = "Смотрим на фильм 1999 года глазами 2026-го.",
     .enclosure_url = "https://example.invalid/cinema/401.mp3", .duration_s = 1560,
     .pub_days_ago = 4, .dl = DL_NONE},
    {.id = 402, .podcast_id = 4, .title = "Цвет в фильмах Уэса Андерсона",
     .description = "Как палитра становится частью драматургии.",
     .enclosure_url = "https://example.invalid/cinema/402.mp3", .duration_s = 1010,
     .pub_days_ago = 13, .dl = DL_NONE},
};

static const int podcast_count = (int)(sizeof(podcasts) / sizeof(podcasts[0]));
static const int episode_count = (int)(sizeof(episodes) / sizeof(episodes[0]));
static int revision;

static void bump(void)
{
    ++revision;
}

void backend_init(void)
{
    revision = 1;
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

void backend_poll(uint32_t dt_ms)
{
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
        return "Queued";
    case DL_DOWNLOADING:
        return "Downloading";
    case DL_DONE:
        return "Downloaded";
    case DL_ERROR:
        return "Download failed";
    case DL_NONE:
    default:
        return "Not downloaded";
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
    return episode ? episode->description : "";
}

const updates_t *backend_updates(void)
{
    static const updates_t demo = {.status = "Updates unavailable in demo"};
    return &demo;
}
void backend_check_updates(void) {}
void backend_install_update(int index) { (void)index; }
