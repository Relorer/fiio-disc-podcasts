#include "backend.h"
#include "audio_transfer.h"
#include "media_cover.h"
#include "cover_shrink.h"
#include "app.h"
#include "localization.h"
#include "theme.h"

#include <curl/curl.h>
#include <expat.h>
#include <json/json.h>
#include <pthread.h>
#include <sys/stat.h>
#include <algorithm>
#include <atomic>
#include <cerrno>
#include <memory>
#include <climits>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <string>
#include <utility>
#include <vector>
#ifdef _WIN32
#include <windows.h>
#else
#include <dlfcn.h>
#include <sys/mman.h>
#include <unistd.h>
#endif

#ifndef FIO_DISC_PODCASTS_DATA_ROOT
#define FIO_DISC_PODCASTS_DATA_ROOT APP_DATA_ROOT
#endif
#ifndef FIO_DISC_PODCASTS_PODCAST_ROOT
#define FIO_DISC_PODCASTS_PODCAST_ROOT APP_TF_ROOT "/Podcasts"
#endif
#define MEDIA FIO_DISC_PODCASTS_PODCAST_ROOT
#define LEGACY_MEDIA FIO_DISC_PODCASTS_DATA_ROOT "/media"
#define LIBRARY FIO_DISC_PODCASTS_DATA_ROOT "/library-v1"

namespace {
constexpr int max_feeds = 128;
constexpr int max_episodes = BACKEND_LIBRARY_LIMIT;
constexpr size_t max_response = 8 * 1024 * 1024;
constexpr unsigned library_version = 6;
constexpr size_t max_episode_description = 8192;
constexpr int media_name_size = 244;
struct Feed {
    podcast_t podcast;
    time_t checked;
    time_t attempted;
    time_t opened; /* Last time the podcast page was opened. */
};
/* On-disk feed layout of library versions 1..5. */
struct LegacyFeed {
    podcast_t podcast;
    time_t checked;
    time_t attempted;
};
enum class TranscriptFormat : unsigned char { None, Vtt, Srt, Html, Json };

struct Transcript {
    char url[2048];
    TranscriptFormat format;
};

struct Library {
    unsigned version = library_version;
    int feeds = 0;
    int episodes = 0;
    bool reserved = false; // Preserves the on-disk library header layout.
    Feed feed[max_feeds]{};
    episode_t episode[max_episodes]{};
    char media_name[max_episodes][media_name_size]{};
    Transcript transcript[max_episodes]{};
    char episode_image[max_episodes][1024]{};
};
Library library;
std::string episode_descriptions[max_episodes];
int revision = 1;
bool dirty, ready, running;
pthread_t worker;
std::atomic<bool> complete, cancelled;
std::atomic<int> progress;
enum class Kind { Releases, Install, Search, Feed, Download, Transcript, Artwork, UpdateTags };
struct FeedEpisode {
    episode_t episode;
    Transcript transcript;
    char image[1024];
    std::string description;
};
struct Job {
    Kind kind;
    int id;
    std::string input;
    bool ok;
    podcast_t results[BACKEND_MAX_RESULTS];
    std::vector<FeedEpisode> episodes;
    TranscriptFormat transcript_format;
    std::string transcript_body;
    int count;
    std::string extension;
    bool retry_download;
    bool connection_failed;
    std::string cover_path;
    std::string episode_art_url, podcast_art_url;
    struct stat cover_source;
    EpisodeTags tags;
    MediaTagResult tag_result;
};
Job job{};
std::string pending_search;
int pending_feed;
bool search_pending;
const char *search_message;
int matches[BACKEND_MAX_RESULTS], match_count;
int episode_order[max_episodes];
bool transcript_attempted[max_episodes];
bool transcript_present[max_episodes];
time_t next_save_attempt;
time_t retry_at[max_episodes];
bool retry_on_link[max_episodes];
bool wifi_linked;
uint32_t idle_scan_ms;
time_t podcast_art_retry[max_feeds], episode_art_retry[max_episodes];
bool user_cancelled_download;
time_t cover_retry[max_episodes];
bool cover_checked[max_episodes], tags_checked[max_episodes];
constexpr MediaTagResult tag_failure{MediaTagState::Failed, false, false};


void order_episodes()
{
    for (int i = 0; i < library.episodes; ++i)
        episode_order[i] = i;
    std::sort(episode_order, episode_order + library.episodes, [](int a, int b) {
        const auto &left = library.episode[a];
        const auto &right = library.episode[b];
        if (left.podcast_id != right.podcast_id)
            return left.podcast_id < right.podcast_id;
        if (left.published_at != right.published_at)
            return left.published_at > right.published_at;
        return a > b;
    });
}

template <size_t N> void copy(char (&out)[N], const std::string &text)
{
    size_t count = text.size() < N ? text.size() : N - 1;
    while (count && (static_cast<unsigned char>(text[count]) & 0xc0) == 0x80)
        --count;
    memcpy(out, text.data(), count);
    out[count] = 0;
}

bool web_url(const std::string &url)
{
    return url.compare(0, 8, "https://") == 0 || url.compare(0, 7, "http://") == 0;
}

// The writer owns an immutable snapshot. The UI can keep mutating the library
// while the SD card is busy. Keep the existing library-v1 byte layout.
struct Snapshot {
    std::vector<char> bytes;
    FILE *direct = nullptr;
    bool ok = true;

    void append(const void *src, size_t length)
    {
        if (direct) {
            if (ok && length)
                ok = fwrite(src, 1, length, direct) == length;
            return;
        }
        const char *data = static_cast<const char *>(src);
        if (length)
            bytes.insert(bytes.end(), data, data + length);
    }

    void capture()
    {
        size_t size = offsetof(Library, feed) + sizeof(Feed) * library.feeds +
            library.episodes * (sizeof(episode_t) + media_name_size + sizeof(Transcript) +
                                sizeof(library.episode_image[0]) + sizeof(uint32_t));
        for (int i = 0; i < library.episodes; ++i)
            size += episode_descriptions[i].size();
        if (!direct)
            bytes.reserve(size);
        append(&library, offsetof(Library, feed));
        append(library.feed, sizeof(Feed) * library.feeds);
        append(library.episode, sizeof(episode_t) * library.episodes);
        append(library.media_name, media_name_size * library.episodes);
        append(library.transcript, sizeof(Transcript) * library.episodes);
        append(library.episode_image, sizeof(library.episode_image[0]) * library.episodes);
        for (int i = 0; i < library.episodes; ++i) {
            const auto &text = episode_descriptions[i];
            uint32_t length = text.size();
            append(&length, sizeof(length));
            append(text.data(), length);
        }
    }
};

pthread_t writer;
bool saving, write_ok;
std::atomic<bool> write_done;
int artwork_revision;

bool commit_library(FILE *file, bool ok)
{
    if (fclose(file) || !ok)
        return false;
#ifdef _WIN32
    return MoveFileExA(LIBRARY ".tmp", LIBRARY, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
#else
    return rename(LIBRARY ".tmp", LIBRARY) == 0;
#endif
}

void *write_snapshot(void *ptr)
{
    std::unique_ptr<Snapshot> snapshot(static_cast<Snapshot *>(ptr));
    FILE *file = fopen(LIBRARY ".tmp", "wb");
    write_ok = false;
    if (file) {
        const auto &bytes = snapshot->bytes;
        bool written = fwrite(bytes.data(), 1, bytes.size(), file) == bytes.size();
        write_ok = commit_library(file, written);
    }
    snapshot.reset();
    write_done.store(true);
    return nullptr;
}

void finish_save()
{
    if (saving) {
        pthread_join(writer, nullptr);
        saving = false;
        dirty = dirty || !write_ok;
    }
}

void save(bool wait = false)
{
    if (saving && (wait || write_done.load()))
        finish_save();
    if (saving || !dirty || (!wait && time(nullptr) < next_save_attempt))
        return;
    next_save_attempt = time(nullptr) + 2;
    try {
        std::unique_ptr<Snapshot> snapshot(new Snapshot);
        snapshot->capture();
        write_done.store(false);
        auto *data = snapshot.release();
        dirty = false;
        saving = pthread_create(&writer, nullptr, write_snapshot, data) == 0;
        if (!saving) {
            write_snapshot(data);
            dirty = !write_ok;
        } else if (wait)
            finish_save();
    } catch (const std::bad_alloc &) {
        // With little RAM, still persist changes without a second library copy.
        Snapshot fallback;
        fallback.direct = fopen(LIBRARY ".tmp", "wb");
        if (fallback.direct) {
            fallback.capture();
            dirty = !commit_library(fallback.direct, fallback.ok);
        }
    }
}

size_t write_response(char *data, size_t size, size_t count, void *target)
{
    auto &body = *static_cast<std::string *>(target);
    size_t bytes = size * count;
    if (bytes > max_response - body.size())
        return 0;
    body.append(data, bytes);
    return bytes;
}

int transfer_progress(void *audio, curl_off_t total, curl_off_t now, curl_off_t, curl_off_t)
{
    if (audio && total > 0) {
        double offset = *static_cast<curl_off_t *>(audio);
        progress.store(static_cast<int>(100.0 * (offset + now) / (offset + total)));
    }
    return cancelled.load() ? 1 : 0;
}

struct AudioFormat {
    const char *extension;
    const char *mime;
};
constexpr AudioFormat audio_formats[] = {
    {"mp3", "audio/mpeg"}, {"m4a", "audio/mp4"}, {"aac", "audio/aac"},
    {"ogg", "audio/ogg"}, {"opus", "audio/opus"}, {"wav", "audio/wav"},
    {"flac", "audio/flac"}, {"m4b", "audio/x-m4b"},
};

std::string media_extension(const char *type, const char *url)
{
    std::string mime = type ? type : "";
    mime = mime.substr(0, mime.find(';'));
    if (mime == "text/html" || mime == "application/json" || mime == "text/plain")
        return {};
    std::string path = url ? url : "";
    path = path.substr(0, path.find_first_of("?#"));
    auto dot = path.rfind('.');
    std::string extension = dot == std::string::npos ? "" : path.substr(dot + 1);
    for (char &c : extension)
        if (c >= 'A' && c <= 'Z')
            c += 'a' - 'A';
    for (const auto &format : audio_formats)
        if (extension == format.extension &&
            (mime == format.mime || mime.empty() || mime == "application/octet-stream" ||
             (extension == "m4b" && mime == "audio/mp4")))
            return extension;
    for (const auto &format : audio_formats)
        if (mime == format.mime)
            return format.extension;
    return "mp3";
}

bool fetch(const std::string &url, std::string *body, FILE *file, unsigned binary_size = 0, AudioTransfer *audio = nullptr)
{
    if (!web_url(url))
        return false;
    CURL *curl = curl_easy_init();
    if (!curl)
        return false;
    curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(curl, CURLOPT_MAXREDIRS, 8L);
#if LIBCURL_VERSION_NUM >= 0x075500
    curl_easy_setopt(curl, CURLOPT_PROTOCOLS_STR, "http,https");
    curl_easy_setopt(curl, CURLOPT_REDIR_PROTOCOLS_STR,
                     url.compare(0, 8, "https://") == 0 ? "https" : "http,https");
#else
    curl_easy_setopt(curl, CURLOPT_PROTOCOLS, CURLPROTO_HTTP | CURLPROTO_HTTPS);
    curl_easy_setopt(curl, CURLOPT_REDIR_PROTOCOLS,
                     url.compare(0, 8, "https://") == 0 ? CURLPROTO_HTTPS :
                     CURLPROTO_HTTP | CURLPROTO_HTTPS);
#endif
    curl_easy_setopt(curl, CURLOPT_FAILONERROR, 1L);
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(curl, CURLOPT_USERAGENT, "Podcasts/" APP_VERSION);
    struct stat ca;
    if (stat(APP_TF_ROOT "/apps/fiio-disc-podcasts/ca-certificates.crt", &ca) == 0)
        curl_easy_setopt(curl, CURLOPT_CAINFO, APP_TF_ROOT "/apps/fiio-disc-podcasts/ca-certificates.crt");
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 10L);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, (file || audio) ? 1800L : 25L);
    curl_easy_setopt(curl, CURLOPT_LOW_SPEED_LIMIT, 128L);
    curl_easy_setopt(curl, CURLOPT_LOW_SPEED_TIME, 20L);
    curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
    curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, transfer_progress);
    curl_off_t zero = 0;
    curl_easy_setopt(curl, CURLOPT_XFERINFODATA, audio ? &audio->offset : (file ? &zero : nullptr));
    curl_slist *headers = nullptr;
    std::string range;
    if (audio) {
        audio->curl = curl;
        if (audio->offset) {
            range = std::to_string(audio->offset) + "-";
            curl_easy_setopt(curl, CURLOPT_RANGE, range.c_str());
            if (!audio->validator.empty()) {
                headers = curl_slist_append(nullptr, ("If-Range: " + audio->validator).c_str());
                if (!headers) {
                    curl_easy_cleanup(curl);
                    return false;
                }
                curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
            }
        }
        curl_easy_setopt(curl, CURLOPT_HEADERFUNCTION, AudioTransfer::header);
        curl_easy_setopt(curl, CURLOPT_HEADERDATA, audio);
        curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, AudioTransfer::write);
        curl_easy_setopt(curl, CURLOPT_WRITEDATA, audio);
    } else if (body) {
        curl_easy_setopt(curl, CURLOPT_ACCEPT_ENCODING, "");
        curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, write_response);
        curl_easy_setopt(curl, CURLOPT_WRITEDATA, body);
    } else {
        curl_easy_setopt(curl, CURLOPT_WRITEDATA, file);
    }
    if (binary_size)
        curl_easy_setopt(curl, CURLOPT_MAXFILESIZE_LARGE, static_cast<curl_off_t>(binary_size));
    CURLcode result = curl_easy_perform(curl);
    long status = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &status);
    if (binary_size) {
        curl_easy_cleanup(curl);
        return result == CURLE_OK && status == 200;
    }
    bool ok = result == CURLE_OK && status == 200;
    if (audio) {
        ok = audio->finish(status, result);
        job.connection_failed = result == CURLE_COULDNT_CONNECT ||
                                result == CURLE_COULDNT_RESOLVE_HOST;
        job.retry_download = job.connection_failed ||
                             result == CURLE_OPERATION_TIMEDOUT ||
                             result == CURLE_PARTIAL_FILE || result == CURLE_RECV_ERROR ||
                             status == 408 || status == 429 || (status >= 500 && status < 600);
    }
    if (audio && ok) {
        char *type = nullptr, *final_url = nullptr;
        curl_easy_getinfo(curl, CURLINFO_CONTENT_TYPE, &type);
        curl_easy_getinfo(curl, CURLINFO_EFFECTIVE_URL, &final_url);
        job.extension = media_extension(type, final_url);
    }
    curl_easy_cleanup(curl);
    curl_slist_free_all(headers);
    return ok && (!audio || !job.extension.empty());
}

bool find_podcasts()
{
    if (web_url(job.input)) {
        auto &result = job.results[job.count++];
        copy(result.feed_url, job.input);
        copy(result.title, "Open RSS feed");
        return true;
    }
    CURL *curl = curl_easy_init();
    if (!curl)
        return false;
    char *escaped = curl_easy_escape(curl, job.input.c_str(), 0);
    std::string url = "https://itunes.apple.com/search?media=podcast&entity=podcast&limit=16&term=";
    if (escaped)
        url += escaped;
    curl_free(escaped);
    curl_easy_cleanup(curl);
    std::string body;
    if (!fetch(url, &body, nullptr))
        return false;
    Json::Value response;
    Json::CharReaderBuilder builder;
    std::unique_ptr<Json::CharReader> reader(builder.newCharReader());
    if (!reader->parse(body.data(), body.data() + body.size(), &response, nullptr) ||
        !response.isObject() || !response["results"].isArray())
        return false;
    for (const auto &item : response["results"]) {
        if (!item.isObject() || !item["feedUrl"].isString())
            continue;
        auto feed = item["feedUrl"].asString();
        if (!web_url(feed) || feed.size() >= sizeof(podcast_t::feed_url))
            continue;
        auto &podcast = job.results[job.count++];
        podcast = {};
        copy(podcast.feed_url, feed);
        if (item["collectionName"].isString())
            copy(podcast.title, item["collectionName"].asString());
        if (item["artworkUrl100"].isString())
            copy(podcast.image_url, item["artworkUrl100"].asString());
        if (item["artistName"].isString())
            copy(podcast.author, item["artistName"].asString());
        if (job.count == BACKEND_MAX_RESULTS)
            break;
    }
    return true;
}

TranscriptFormat transcript_type(const char *mime)
{
    size_t length = strcspn(mime, "; ");
    std::string type(mime, length);
    if (type == "text/vtt")
        return TranscriptFormat::Vtt;
    if (type == "application/x-subrip" || type == "application/srt" || type == "text/srt")
        return TranscriptFormat::Srt;
    if (type == "text/html")
        return TranscriptFormat::Html;
    if (type == "application/json")
        return TranscriptFormat::Json;
    return TranscriptFormat::None;
}

const char *transcript_extension(TranscriptFormat format)
{
    switch (format) {
    case TranscriptFormat::Vtt: return ".vtt";
    case TranscriptFormat::Srt: return ".srt";
    case TranscriptFormat::Html: return ".html";
    case TranscriptFormat::Json: return ".json";
    default: return "";
    }
}

void read_transcript_tag(const char **attrs, Transcript &transcript)
{
    const char *url = nullptr;
    TranscriptFormat format = TranscriptFormat::None;
    for (; *attrs; attrs += 2) {
        if (strcmp(attrs[0], "url") == 0)
            url = attrs[1];
        else if (strcmp(attrs[0], "type") == 0)
            format = transcript_type(attrs[1]);
    }
    if (format == TranscriptFormat::None || !url ||
        strlen(url) >= sizeof(transcript.url) || !web_url(url))
        return;
    if (transcript.format == TranscriptFormat::None || format < transcript.format) {
        copy(transcript.url, url);
        transcript.format = format;
    }
}

struct FeedParser {
    int depth = 0;
    int item_depth = 0;
    int field_depth = 0;
    int rss_image_depth = 0;
    bool valid = false;
    std::string field, value, description;
    int description_priority = 0;
    episode_t episode{};
    Transcript transcript{};
    char image[1024]{};
};

const char *local_name(const char *name)
{
    const char *separator = strrchr(name, '|');
    return separator ? separator + 1 : name;
}

void XMLCALL begin_element(void *context, const char *qualified, const char **attrs)
{
    auto &state = *static_cast<FeedParser *>(context);
    const char *name = local_name(qualified);
    ++state.depth;
    if (state.depth == 1)
        state.valid = strcmp(name, "rss") == 0 || strcmp(name, "feed") == 0 ||
                      strcmp(name, "RDF") == 0;
    if (!state.item_depth && (strcmp(name, "item") == 0 || strcmp(name, "entry") == 0)) {
        state.item_depth = state.depth;
        state.episode = {};
        state.description.clear();
        state.description_priority = 0;
        state.transcript = {};
        state.image[0] = 0;
    } else if (strcmp(name, "image") == 0 &&
               (state.item_depth ? state.depth == state.item_depth + 1 : state.depth <= 3)) {
        if (!state.item_depth)
            state.rss_image_depth = state.depth;
        for (; *attrs; attrs += 2) {
            if (strcmp(attrs[0], "href") != 0 || !web_url(attrs[1]))
                continue;
            if (state.item_depth && strlen(attrs[1]) < sizeof(state.image))
                copy(state.image, attrs[1]);
            else if (!state.item_depth && strlen(attrs[1]) < sizeof(podcast_t::image_url))
                copy(job.results[0].image_url, attrs[1]);
        }
    } else if (!state.item_depth &&
               ((state.rss_image_depth && state.depth == state.rss_image_depth + 1 &&
                 strcmp(name, "url") == 0) ||
                (!state.rss_image_depth && state.depth <= 3 &&
                 (strcmp(name, "title") == 0 || strcmp(name, "description") == 0 ||
                  strcmp(name, "subtitle") == 0)))) {
        state.field = name;
        state.value.clear();
        state.field_depth = state.depth;
    } else if (state.item_depth && state.depth == state.item_depth + 1) {
        if (strcmp(qualified, "https://podcastindex.org/namespace/1.0|transcript") == 0 ||
            strcmp(qualified, "http://podcastindex.org/namespace/1.0|transcript") == 0) {
            read_transcript_tag(attrs, state.transcript);
            return;
        }
        const char *url = nullptr;
        bool enclosure = strcmp(name, "enclosure") == 0;
        bool link = strcmp(name, "link") == 0;
        for (; *attrs; attrs += 2) {
            if ((enclosure && strcmp(attrs[0], "url") == 0) ||
                (link && strcmp(attrs[0], "href") == 0))
                url = attrs[1];
            if (link && strcmp(attrs[0], "rel") == 0 && strcmp(attrs[1], "enclosure") == 0)
                enclosure = true;
        }
        if (enclosure && url && web_url(url) && strlen(url) < sizeof(state.episode.enclosure_url))
            copy(state.episode.enclosure_url, url);
        state.field = name;
        state.value.clear();
        state.field_depth = state.depth;
    }
}

int description_priority(const std::string &field)
{
    if (field == "encoded" || field == "content")
        return 3;
    if (field == "description")
        return 2;
    return field == "summary" ? 1 : 0;
}

void XMLCALL characters(void *context, const char *data, int count)
{
    auto &state = *static_cast<FeedParser *>(context);
    const size_t limit = state.item_depth && description_priority(state.field) ?
                         max_episode_description + 4 : 2048;
    if (state.field_depth && state.value.size() < limit) {
        size_t remaining = limit - state.value.size();
        state.value.append(data, static_cast<size_t>(count) < remaining ? count : remaining);
    }
}

void XMLCALL end_element(void *context, const char *)
{
    auto &state = *static_cast<FeedParser *>(context);
    auto &episode = state.episode;
    if (state.depth == state.rss_image_depth)
        state.rss_image_depth = 0;
    if (state.depth == state.field_depth) {
        if (!state.item_depth) {
            if (state.field == "title")
                copy(job.results[0].title, state.value);
            else if (state.field == "url") {
                auto start = state.value.find_first_not_of(" \r\n\t");
                if (!job.results[0].image_url[0] && start != std::string::npos) {
                    auto end = state.value.find_last_not_of(" \r\n\t");
                    auto url = state.value.substr(start, end - start + 1);
                    if (web_url(url) && url.size() < sizeof(podcast_t::image_url))
                        copy(job.results[0].image_url, url);
                }
            } else
                copy(job.results[0].description, state.value);
            state.field_depth = 0;
            --state.depth;
            return;
        }
        if (state.field == "title")
            copy(episode.title, state.value);
        if (state.field == "guid" || state.field == "id")
            copy(episode.guid, state.value);
        const int priority = description_priority(state.field);
        if (priority >= state.description_priority && priority > 0 && !state.value.empty()) {
            size_t length = state.value.size();
            if (length > max_episode_description) {
                length = max_episode_description;
                while (length && (static_cast<unsigned char>(state.value[length]) & 0xc0) == 0x80)
                    --length;
            }
            state.description.assign(state.value, 0, length);
            state.description_priority = priority;
            copy(episode.description, state.description);
        }
        if (state.field == "duration") {
            unsigned a = 0, b = 0, c = 0;
            int fields = sscanf(state.value.c_str(), "%8u:%8u:%8u", &a, &b, &c);
            unsigned seconds = fields == 3 ? 3600U * (a < 600 ? a : 600) + 60U * (b % 60) + c % 60 :
                               fields == 2 ? 60U * (a < 36000 ? a : 36000) + b % 60 : a;
            if (seconds <= INT_MAX / 1000)
                episode.duration_s = seconds;
        }
        if (state.field == "pubDate" || state.field == "published" || state.field == "updated") {
            time_t date = curl_getdate(state.value.c_str(), nullptr);
            if (date > 0)
                episode.published_at = date;
        }
        state.field_depth = 0;
    }
    if (state.depth == state.item_depth) {
        if (episode.enclosure_url[0] && job.episodes.size() < max_episodes) {
            FeedEpisode entry{episode, state.transcript, {}, std::move(state.description)};
            copy(entry.image, state.image);
            job.episodes.push_back(std::move(entry));
        }
        state.item_depth = 0;
    }
    --state.depth;
}

bool read_feed_url(const std::string &url)
{
    job.episodes.clear();
    job.results[0] = {};
    std::string body;
    if (!fetch(url, &body, nullptr))
        return false;
    XML_Parser parser = XML_ParserCreateNS(nullptr, '|');
    if (!parser)
        return false;
    FeedParser state;
    XML_SetUserData(parser, &state);
    XML_SetElementHandler(parser, begin_element, end_element);
    XML_SetCharacterDataHandler(parser, characters);
    bool ok = XML_Parse(parser, body.data(), static_cast<int>(body.size()), XML_TRUE) == XML_STATUS_OK;
    XML_ParserFree(parser);
    return ok && state.valid;
}

bool read_feed()
{
    // Apple lists this mirror. Keep it as the subscription identifier, but
    // prefer the RSS endpoint published on the podcast's own website.
    if (job.input == "https://feeds.podcastmirror.com/zavtracast" ||
        job.input == "https://feeds.podcastmirror.com/zavtracast/") {
        if (read_feed_url("https://zavtracast.ru/podcast/feed") && !job.episodes.empty())
            return true;
        if (cancelled.load())
            return false;
    }
    return read_feed_url(job.input);
}

void part_path(int id, char *out, size_t size)
{
    snprintf(out, size, MEDIA "/ep%d.part", id);
}

void discard_partial(int id)
{
    char path[512];
    part_path(id, path, sizeof(path));
    remove(path);
    remove((std::string(path) + ".resume").c_str());
}

bool download_audio()
{
    char path[512];
    part_path(job.id, path, sizeof(path));
    AudioTransfer transfer(path, job.input);
    transfer.restore();
    if (fetch(job.input, nullptr, nullptr, 0, &transfer))
        return true;
    if (!transfer.restart || cancelled.load())
        return false;
    // A changed resource or rejected range gets one clean request.
    AudioTransfer fresh(path, job.input);
    return fetch(job.input, nullptr, nullptr, 0, &fresh);
}

bool download_transcript()
{
    auto &body = job.transcript_body;
    if (!fetch(job.input, &body, nullptr))
        return false;
    size_t start = body.compare(0, 3, "\xEF\xBB\xBF") == 0 ? 3 : 0;
    start = body.find_first_not_of(" \r\n\t", start);
    if (start == std::string::npos)
        return false;
    switch (job.transcript_format) {
    case TranscriptFormat::Vtt: return body.compare(start, 6, "WEBVTT") == 0;
    case TranscriptFormat::Srt: return body[start] != '<' && body.find(" --> ", start) != std::string::npos;
    case TranscriptFormat::Html: return body[start] == '<';
    case TranscriptFormat::Json: return body[start] == '{' || body[start] == '[';
    default: return false;
    }
}

std::string artwork_path(const char *url)
{
    uint64_t hash = UINT64_C(14695981039346656037);
    for (const unsigned char *p = reinterpret_cast<const unsigned char *>(url); *p; ++p)
        hash = (hash ^ *p) * UINT64_C(1099511628211);
    return FIO_DISC_PODCASTS_DATA_ROOT "/art-" + std::to_string(hash);
}

bool cached_artwork(const char *url, char *out, size_t size)
{
    if (!*url)
        return false;
    auto base = artwork_path(url);
    struct stat status;
    for (const char *extension : {".jpg", ".png"}) {
        auto path = base + extension;
        if (stat(path.c_str(), &status) == 0 && S_ISREG(status.st_mode)) {
            if (out)
                snprintf(out, size, "D:%s", path.c_str());
            return true;
        }
    }
    return false;
}

bool fetch_artwork(const std::string &url, std::string &image)
{
    image.clear();
    if (!fetch(url, &image, nullptr) || cancelled.load())
        return false;
    const char *extension;
    if (image.compare(0, 8, "\x89PNG\r\n\x1a\n") == 0)
        extension = ".png";
    else if (image.compare(0, 3, "\xff\xd8\xff") == 0)
        extension = ".jpg";
    else
        return false;
    // A valid image can still be embedded if writing its cache file fails.
    auto path = artwork_path(url.c_str()) + extension;
    auto part = path + ".tmp";
    FILE *file = fopen(part.c_str(), "wb");
    if (file) {
        bool ok = fwrite(image.data(), image.size(), 1, file) == 1;
        if (fclose(file) != 0)
            ok = false;
        if (!ok || rename(part.c_str(), path.c_str()) != 0)
            remove(part.c_str());
    }
    return true;
}

bool download_artwork()
{
    std::string image;
    return fetch_artwork(job.input, image);
}

std::string cover_temp_path(int id)
{
    return MEDIA "/.episode-cover-" + std::to_string(id) + ".tmp";
}

bool copy_audio_for_cover(const char *source, const char *target)
{
    FILE *input = fopen(source, "rb");
    if (!input)
        return false;
    FILE *output = fopen(target, "wb");
    bool ok = output != nullptr;
    if (output) {
        char buffer[64 * 1024];
        while (ok && !cancelled.load()) {
            size_t count = fread(buffer, 1, sizeof(buffer), input);
            ok = fwrite(buffer, 1, count, output) == count && !ferror(input);
            if (count < sizeof(buffer))
                break;
        }
        if (fclose(output) != 0)
            ok = false;
    }
    fclose(input);
    return ok && !cancelled.load();
}

bool read_cover_image(const char *path, std::string &image)
{
    struct stat status;
    if (stat(path, &status) != 0 || !S_ISREG(status.st_mode) || status.st_size <= 0 ||
        status.st_size > static_cast<decltype(status.st_size)>(max_response))
        return false;
    FILE *file = fopen(path, "rb");
    if (!file)
        return false;
    image.resize(status.st_size);
    bool read = fread(&image[0], 1, image.size(), file) == image.size();
    fclose(file);
    return read && !cancelled.load();
}

bool cover_for_url(const std::string &url, std::string &image)
{
    if (url.empty() || cancelled.load())
        return false;
    char path[512];
    if (cached_artwork(url.c_str(), path, sizeof(path)) && read_cover_image(path + 2, image))
        return true;
    return fetch_artwork(url, image);
}

// Stock players refuse to draw multi-megapixel covers that feeds routinely
// publish. Shrink oversized artwork to a player-friendly PNG; on failure the
// original bytes are kept.
void shrink_embedded_cover(std::string &image)
{
    unsigned char *small = NULL;
    size_t size = 0;
    if (cover_shrink(reinterpret_cast<const unsigned char *>(image.data()), image.size(),
                     600, &small, &size)) {
        image.assign(reinterpret_cast<const char *>(small), size);
        free(small);
    }
}

MediaTagResult stage_tags(const char *source, const char *extension, const std::string &image,
                          const MediaTagResult &existing)
{
    if (!existing.needs_metadata && image.empty())
        return existing;
    auto part = cover_temp_path(job.id);
    if (!copy_audio_for_cover(source, part.c_str()))
        return tag_failure;
    auto result = media_tags(part.c_str(), extension, job.tags, true, image);
    if (result.state != MediaTagState::Written)
        return tag_failure;

    struct stat tagged;
    if (stat(part.c_str(), &tagged) != 0 || tagged.st_size < job.cover_source.st_size)
        return tag_failure;
    auto verified = media_tags(part.c_str(), extension, job.tags);
    if (verified.state != MediaTagState::Unchanged || verified.needs_metadata ||
        ((existing.has_cover || !image.empty()) && !verified.has_cover))
        return tag_failure;
    verified.state = MediaTagState::Written;
    return verified;
}

MediaTagResult prepare_tags(const char *source, const char *extension, bool new_download)
{
    if (stat(source, &job.cover_source) != 0 || !S_ISREG(job.cover_source.st_mode))
        return tag_failure;
    const auto existing = media_tags(source, extension, job.tags);
    if (existing.state != MediaTagState::Unchanged)
        return existing;
    std::string image;
    if (!existing.has_cover) {
        bool have_image;
        if (new_download) {
            have_image = cover_for_url(job.episode_art_url, image) ||
                         (job.episode_art_url != job.podcast_art_url &&
                          cover_for_url(job.podcast_art_url, image));
        } else {
            have_image = !job.cover_path.empty() && read_cover_image(job.cover_path.c_str(), image);
        }
        if (!have_image)
            image.clear();
        else
            shrink_embedded_cover(image);
    }
    return cancelled.load() ? tag_failure : stage_tags(source, extension, image, existing);
}

MediaTagResult prepare_existing_tags()
{
    const char *source = job.input.c_str();
    const char *extension = strrchr(source, '.');
    if (!extension)
        return {MediaTagState::Unsupported, false, false};
    return prepare_tags(source, extension + 1, false);
}

void record_tag_status(int index, const MediaTagResult &result)
{
    if (result.state == MediaTagState::Failed)
        return;
    cover_checked[index] = result.has_cover || result.state == MediaTagState::Unsupported;
    tags_checked[index] = !result.needs_metadata || result.state == MediaTagState::Unsupported;
}

bool download()
{
    if (!download_audio() || cancelled.load())
        return false;
    progress.store(99);
    char path[512];
    part_path(job.id, path, sizeof(path));
    try {
        job.tag_result = prepare_tags(path, job.extension.c_str(), true);
    } catch (...) {
        // The freshly downloaded audio is still intact if artwork processing fails.
        job.tag_result = tag_failure;
    }
    return !cancelled.load();
}

void finish_tags()
{
    auto part = cover_temp_path(job.id);
    const auto *episode = backend_episode_by_id(job.id);
    if (episode && episode->dl == DL_DONE && !cancelled.load()) {
        auto result = job.tag_result;
        if (result.state == MediaTagState::Written) {
            struct stat current;
            const char *target = job.input.c_str();
            bool unchanged = stat(target, &current) == 0 &&
                             current.st_dev == job.cover_source.st_dev &&
                             current.st_ino == job.cover_source.st_ino &&
                             current.st_size == job.cover_source.st_size &&
                             current.st_mtime == job.cover_source.st_mtime &&
                             current.st_ctime == job.cover_source.st_ctime;
#ifdef _WIN32
            if (!unchanged || !MoveFileExA(part.c_str(), target, MOVEFILE_REPLACE_EXISTING))
#else
            if (!unchanged || rename(part.c_str(), target) != 0)
#endif
                result = tag_failure;
        }
        record_tag_status(job.id - 1, result);
    }
    remove(part.c_str());
}

static updates_t updates, pending_releases;
static int requested = -2; // -2 idle, -1 list, otherwise release index
static release_t selected_release;

int version_number(const std::string &tag)
{
    int major, minor, patch, end = 0;
    if (tag.empty() || tag.find_first_not_of("0123456789.", 1) != std::string::npos ||
        sscanf(tag.c_str(), "v%3d.%3d.%3d%n", &major, &minor, &patch, &end) != 3 ||
        static_cast<size_t>(end) != tag.size())
        return -1;
    return major * 1000000 + minor * 1000 + patch;
}

bool list_releases()
{
    std::string body;
    if (!fetch("https://api.github.com/repos/Relorer/fiio-disc-podcasts/releases?per_page=30", &body, nullptr))
        return false;
    Json::Value releases;
    Json::CharReaderBuilder builder;
    std::unique_ptr<Json::CharReader> reader(builder.newCharReader());
    if (!reader->parse(body.data(), body.data() + body.size(), &releases, nullptr) || !releases.isArray())
        return false;
    pending_releases = {};
    for (const auto &entry : releases) {
        if (!entry.isObject() || !entry["tag_name"].isString() || entry["draft"].asBool() ||
            entry["prerelease"].asBool() || !entry["assets"].isArray())
            continue;
        auto tag = entry["tag_name"].asString();
        int version = version_number(tag);
        if (version < 0)
            continue;
        auto &item = pending_releases.items[pending_releases.count++];
        copy(item.tag, tag);
        if (entry["body"].isString())
            copy(item.notes, entry["body"].asString());
        for (const auto &asset : entry["assets"]) {
            if (asset["name"].asString() != "podcasts-fw273-v1.bin" ||
                !asset["size"].isUInt() || !asset["digest"].isString())
                continue;
            auto hash = asset["digest"].asString();
            item.size = asset["size"].asUInt();
            if (hash.size() == 71 && hash.compare(0, 7, "sha256:") == 0 &&
                item.size > 4096 && item.size <= 32 * 1024 * 1024) {
                copy(item.digest, hash);
                item.available = version > version_number("v" APP_VERSION);
            }
        }
        if (pending_releases.count == 20)
            break;
    }
    return true;
}

#ifndef _WIN32
// The firmware ships OpenSSL 1.1. Fail closed if its digest API is missing.
bool verify_binary(FILE *file, const release_t &release)
{
    struct stat info;
    if (fflush(file) || fsync(fileno(file)) || fstat(fileno(file), &info) ||
        info.st_size != static_cast<off_t>(release.size))
        return false;
    void *lib = dlopen("libcrypto.so.1.1", RTLD_NOW);
    if (!lib)
        return false;
    using Hash = unsigned char *(*)(const unsigned char *, size_t, unsigned char *);
    auto sha = reinterpret_cast<Hash>(dlsym(lib, "SHA256"));
    void *map = mmap(nullptr, release.size, PROT_READ, MAP_PRIVATE, fileno(file), 0);
    bool ok = false;
    if (map != MAP_FAILED) {
        auto bytes = static_cast<const unsigned char *>(map);
        unsigned char digest[32];
        if (sha && !memcmp(bytes, "\177ELF\1\1", 6) && bytes[18] == 8 && bytes[19] == 0 &&
            sha(bytes, release.size, digest)) {
            char hex[65];
            for (int i = 0; i < 32; ++i)
                snprintf(hex + 2*i, 3, "%02x", digest[i]);
            ok = !strcmp(hex, release.digest + 7);
        }
        munmap(map, release.size);
    }
    dlclose(lib);
    return ok;
}

bool publish_binary(const std::string &path, const std::string &part)
{
    // FAT has no hard links. Copy the running binary before replacing its name.
    std::string backup = path + ".bak";
    FILE *src = fopen(path.c_str(), "rb");
    if (!src)
        return false;
    FILE *dst = fopen(backup.c_str(), "wb");
    bool ok = dst != nullptr;
    char buffer[16384];
    while (ok && !cancelled.load()) {
        size_t n = fread(buffer, 1, sizeof(buffer), src);
        if (!n)
            break;
        ok = fwrite(buffer, 1, n, dst) == n;
    }
    ok = ok && feof(src) && !ferror(src) && !fflush(dst) && !fsync(fileno(dst));
    fclose(src);
    if (dst && fclose(dst))
        ok = false;
    if (!ok || cancelled.load() || rename(part.c_str(), path.c_str()))
        return false;
    sync();
    return true;
}
#endif

bool install_release()
{
#ifdef _WIN32
    return false;
#else
    std::string path = APP_TF_ROOT "/apps/fiio-disc-podcasts/fiio-disc-podcasts";
    std::string part = path + ".part";
    std::string url = "https://github.com/Relorer/fiio-disc-podcasts/releases/download/";
    url += selected_release.tag;
    url += "/podcasts-fw273-v1.bin";
    FILE *file = fopen(part.c_str(), "w+b");
    if (!file)
        return false;
    bool ok = fetch(url, nullptr, file, selected_release.size) &&
              verify_binary(file, selected_release) &&
              (access(part.c_str(), X_OK) == 0 || !fchmod(fileno(file), 0755));
    if (fclose(file))
        ok = false;
    if (ok && publish_binary(path, part))
        return true;
    remove(part.c_str());
    return false;
#endif
}

void *run(void *)
{
    try {
        switch (job.kind) {
        case Kind::Releases: job.ok = list_releases(); break;
        case Kind::Install: job.ok = install_release(); break;
        case Kind::UpdateTags: job.tag_result = prepare_existing_tags(); break;
        case Kind::Artwork: job.ok = download_artwork(); break;
        case Kind::Search: job.ok = find_podcasts(); break;
        case Kind::Feed: job.ok = read_feed(); break;
        case Kind::Download: job.ok = download(); break;
        case Kind::Transcript: job.ok = download_transcript(); break;
        }
    } catch (...) {
        job.ok = false;
    }
    complete.store(true);
    return nullptr;
}

bool launch(Kind kind, int id, const char *input, TranscriptFormat format = TranscriptFormat::None,
            const char *cover = "", const char *episode_art = "", const char *podcast_art = "")
{
    job.kind = kind;
    job.count = 0;
    job.ok = false;
    job.retry_download = false;
    job.connection_failed = false;
    job.extension.clear();
    // Only the feed metadata is read before a result slot is filled.
    job.results[0] = {};
    job.id = id;
    job.input = input;
    job.cover_path = cover;
    job.episode_art_url = episode_art;
    job.podcast_art_url = podcast_art;
    job.tag_result = tag_failure;
    if (kind == Kind::Download || kind == Kind::UpdateTags) {
        const auto *episode = backend_episode_by_id(id);
        const auto *podcast = backend_podcast_by_id(episode->podcast_id);
        job.tags = {episode->title, podcast->title};
    }
    job.transcript_format = format;
    job.transcript_body.clear();
    complete.store(false);
    cancelled.store(false);
    progress.store(0);
    running = ready && pthread_create(&worker, nullptr, run, nullptr) == 0;
    return running;
}

void merge_feed()
{
    if (!job.ok) {
        std::vector<FeedEpisode>().swap(job.episodes);
        return;
    }
    Feed &feed = library.feed[job.id - 1];
    feed.checked = time(nullptr);
    if (job.results[0].title[0])
        copy(feed.podcast.title, job.results[0].title);
    if (job.results[0].image_url[0] && strcmp(feed.podcast.image_url, job.results[0].image_url)) {
        copy(feed.podcast.image_url, job.results[0].image_url);
        podcast_art_retry[job.id - 1] = 0;
    }
    if (job.results[0].description[0])
        copy(feed.podcast.description, job.results[0].description);
    for (auto it = job.episodes.rbegin(); it != job.episodes.rend(); ++it) {
        auto &entry = *it;
        episode_t incoming = entry.episode;
        incoming.podcast_id = job.id;
        episode_t *existing = nullptr;
        for (int j = 0; j < library.episodes; ++j) {
            auto &candidate = library.episode[j];
            if (candidate.podcast_id == job.id &&
                (strcmp(candidate.enclosure_url, incoming.enclosure_url) == 0 ||
                 (incoming.guid[0] && strcmp(candidate.guid, incoming.guid) == 0))) {
                existing = &candidate;
                break;
            }
        }
        if (existing) {
            incoming.id = existing->id;
            incoming.position_ms = existing->position_ms;
            incoming.dl = existing->dl;
            incoming.progress = existing->progress;
            if (entry.description.empty()) {
                copy(incoming.description, existing->description);
            } else {
                episode_descriptions[incoming.id - 1] = std::move(entry.description);
            }
            *existing = incoming;
            if (strcmp(library.episode_image[incoming.id - 1], entry.image)) {
                copy(library.episode_image[incoming.id - 1], entry.image);
                episode_art_retry[incoming.id - 1] = 0;
            }
            auto &transcript = library.transcript[incoming.id - 1];
            if (strcmp(transcript.url, entry.transcript.url) != 0 ||
                transcript.format != entry.transcript.format)
                transcript_attempted[incoming.id - 1] = false;
            transcript = entry.transcript;
        } else if (library.episodes < max_episodes) {
            incoming.id = library.episodes + 1;
            library.media_name[library.episodes][0] = 0;
            copy(library.episode_image[library.episodes], entry.image);
            library.transcript[library.episodes] = entry.transcript;
            episode_descriptions[library.episodes] = std::move(entry.description);
            transcript_attempted[library.episodes] = false;
            transcript_present[library.episodes] = false;
            library.episode[library.episodes++] = incoming;
        }
    }
    std::vector<FeedEpisode>().swap(job.episodes);
    order_episodes();
    dirty = true;
}

void merge_search()
{
    if (search_pending || pending_search != job.input)
        return;
    match_count = 0;
    search_message = job.ok ? nullptr : "Search failed. Check Wi-Fi.";
    if (!job.ok)
        return;
    for (int i = 0; i < job.count; ++i) {
        podcast_t &result = job.results[i];
        int slot = 0;
        while (slot < library.feeds &&
               strcmp(library.feed[slot].podcast.feed_url, result.feed_url) != 0)
            ++slot;
        if (slot == library.feeds) {
            for (int j = 0; j < library.feeds; ++j) {
                if (!library.feed[j].podcast.subscribed && !backend_episode_count(j + 1) &&
                    library.feed[j].attempted == 0) {
                    bool used = false;
                    for (int k = 0; k < match_count; ++k)
                        used |= matches[k] == j + 1;
                    if (!used) {
                        slot = j;
                        break;
                    }
                }
            }
            if (slot == max_feeds) {
                search_message = "Podcast storage is full.";
                continue;
            }
            if (slot == library.feeds)
                ++library.feeds;
            result.id = slot + 1;
            result.color = COL_ACCENT;
            library.feed[slot].podcast = result;
        }
        bool duplicate = false;
        for (int j = 0; j < match_count; ++j)
            duplicate |= matches[j] == slot + 1;
        if (!duplicate)
            matches[match_count++] = slot + 1;
    }
}

std::string safe_component(const char *title, const char *fallback)
{
    std::string name = title;
    for (char &character : name) {
        auto byte = static_cast<unsigned char>(character);
        if (byte < 32 || byte == 127 || strchr("<>:\"/\\|?*", character))
            character = '-';
    }
    const size_t first = name.find_first_not_of(" .");
    if (first == std::string::npos)
        return fallback;
    name = name.substr(first, name.find_last_not_of(" .") - first + 1);

    // FAT also reserves DOS device names, even when followed by an extension.
    std::string stem = name.substr(0, name.find('.'));
    for (char &character : stem)
        character = static_cast<char>(std::toupper(static_cast<unsigned char>(character)));
    if (stem == "CON" || stem == "PRN" || stem == "AUX" || stem == "NUL" ||
        (stem.size() == 4 && (stem.compare(0, 3, "COM") == 0 || stem.compare(0, 3, "LPT") == 0) &&
         stem[3] >= '1' && stem[3] <= '9'))
        name.insert(name.begin(), '_');
    return name;
}

bool valid_media_name(const char *name)
{
    const char *divider = strchr(name, '/');
    return *name && *name != '.' && divider && divider[1] && divider[1] != '.' &&
           !strchr(divider + 1, '/') && !strchr(name, '\\') && !strchr(name, ':');
}

bool reserve_media(const episode_t &episode, const char *extension, std::string &destination)
{
    const auto *podcast = backend_podcast_by_id(episode.podcast_id);
    if (!podcast)
        return false;
    const auto folder = safe_component(podcast->title, "Podcast");
    const auto title = safe_component(episode.title, "Episode");
    const auto directory = std::string(MEDIA "/") + folder;
#ifdef _WIN32
    int created = mkdir(directory.c_str());
#else
    int created = mkdir(directory.c_str(), 0755);
#endif
    if (created != 0 && errno != EEXIST)
        return false;
    struct stat status;
    if (stat(directory.c_str(), &status) != 0 || !S_ISDIR(status.st_mode))
        return false;

    std::string relative;
    for (int suffix = 1; suffix <= max_episodes + 1; ++suffix) {
        relative = folder + "/" + title;
        if (suffix > 1)
            relative += " (" + std::to_string(suffix) + ")";
        relative += ".";
        relative += extension;
        if (relative.size() >= media_name_size)
            return false;
        destination = MEDIA "/" + relative;
        if (stat(destination.c_str(), &status) != 0) {
            if (errno != ENOENT)
                return false;
            break;
        }
        if (suffix == max_episodes + 1)
            return false;
    }
    auto &saved_name = library.media_name[episode.id - 1];
    // Reserve the name on disk before publishing. A restart can then recognize
    // either the old file or the newly renamed file.
    copy(saved_name, relative);
    dirty = true;
    next_save_attempt = 0;
    return true;
}

// Startup migration runs before the event loop. Normal downloads instead
// wait for the reservation asynchronously, keeping the UI responsive.
bool migrate_media(const episode_t &episode, const char *source, const char *extension)
{
    std::string destination;
    if (!reserve_media(episode, extension, destination))
        return false;
    save(true);
    auto &saved_name = library.media_name[episode.id - 1];
    if (!dirty && rename(source, destination.c_str()) == 0)
        return true;
    saved_name[0] = 0;
    dirty = true;
    return false;
}

constexpr TranscriptFormat transcript_formats[] = {
    TranscriptFormat::Vtt, TranscriptFormat::Srt, TranscriptFormat::Html, TranscriptFormat::Json,
};

bool has_transcript(const char *audio)
{
    struct stat status;
    for (auto format : transcript_formats) {
        std::string path = std::string(audio) + transcript_extension(format);
        if (stat(path.c_str(), &status) == 0 && S_ISREG(status.st_mode) && status.st_size > 0)
            return true;
    }
    return false;
}

void finish_transcript()
{
    auto *episode = backend_episode_by_id(job.id);
    if (!job.ok || cancelled.load() || !episode || episode->dl != DL_DONE)
        return;
    char audio[512];
    backend_episode_path(episode, audio, sizeof(audio));
    struct stat status;
    if (stat(audio, &status) != 0 || !S_ISREG(status.st_mode))
        return;

    std::string path = std::string(audio) + transcript_extension(job.transcript_format);
    std::string part = path + ".part";
    FILE *file = fopen(part.c_str(), "wb");
    if (!file)
        return;
    bool complete_write = fwrite(job.transcript_body.data(), job.transcript_body.size(), 1, file) == 1;
    if (fclose(file) != 0)
        complete_write = false;
    if (!complete_write || rename(part.c_str(), path.c_str()) != 0)
        remove(part.c_str());
    else
        transcript_present[job.id - 1] = true;
}

std::string reserved_destination;
bool publishing;

void finish_download(bool reserved)
{
    auto *episode = backend_episode_by_id(job.id);
    char part[512];
    part_path(job.id, part, sizeof(part));
    auto tagged = cover_temp_path(job.id);
    const char *source = job.tag_result.state == MediaTagState::Written ? tagged.c_str() : part;
    bool ok = reserved && !cancelled.load() && rename(source, reserved_destination.c_str()) == 0;
    if (!ok && publishing)
        library.media_name[job.id - 1][0] = 0;
    publishing = false;
    if (ok || user_cancelled_download)
        discard_partial(job.id);
    remove(tagged.c_str());
    if (ok)
        episode->dl = DL_DONE;
    else if (user_cancelled_download)
        episode->dl = DL_NONE;
    else if (job.retry_download) {
        episode->dl = DL_QUEUED;
        retry_at[job.id - 1] = time(nullptr) + 30;
        retry_on_link[job.id - 1] = job.connection_failed;
    } else
        episode->dl = DL_ERROR;
    episode->progress = ok ? 100 : user_cancelled_download ? 0 : episode->progress;
    if (ok) {
        transcript_attempted[job.id - 1] = false;
        cover_checked[job.id - 1] = false;
        tags_checked[job.id - 1] = false;
        record_tag_status(job.id - 1, job.tag_result);
        cover_retry[job.id - 1] = 0;
    }
    dirty = true;
}
} // namespace

const updates_t *backend_updates(void) { return &updates; }

void backend_check_updates(void)
{
    if (updates.busy || updates.installed)
        return;
    updates.busy = true;
    updates.percent = 0;
    updates.status = "Checking for updates...";
    requested = -1;
}

void backend_install_update(int index)
{
    if (updates.busy || updates.installed || index < 0 ||
        index >= updates.count || !updates.items[index].available)
        return;
    updates.busy = true;
    updates.percent = 0;
    updates.status = "Waiting to download...";
    requested = index;
}

void backend_init(void)
{
#ifdef _WIN32
    mkdir(FIO_DISC_PODCASTS_DATA_ROOT);
    mkdir(MEDIA);
#else
    mkdir(FIO_DISC_PODCASTS_DATA_ROOT, 0755);
    mkdir(MEDIA, 0755);
#endif
    wifi_linked = false;
    idle_scan_ms = 500;
    ready = curl_global_init(CURL_GLOBAL_DEFAULT) == CURLE_OK;
    FILE *file = fopen(LIBRARY, "rb");
    if (file) {
        bool ok = fread(&library, offsetof(Library, feed), 1, file) == 1 &&
                  (library.version >= 1 && library.version <= library_version) && library.feeds >= 0 && library.feeds <= max_feeds &&
                  library.episodes >= 0 && library.episodes <= max_episodes;
        if (ok && library.version < 6) {
            for (int i = 0; ok && i < library.feeds; ++i) {
                LegacyFeed old{};
                ok = fread(&old, sizeof(old), 1, file) == 1;
                if (!ok)
                    break;
                library.feed[i].podcast = old.podcast;
                library.feed[i].checked = old.checked;
                library.feed[i].attempted = old.attempted;
                // Treat episodes from an old library as already seen.
                library.feed[i].opened = time(nullptr);
            }
        } else if (ok) {
            ok = fread(library.feed, sizeof(Feed), library.feeds, file) ==
                 static_cast<size_t>(library.feeds);
        }
        if (ok)
            ok = fread(library.episode, sizeof(episode_t), library.episodes, file) ==
                 static_cast<size_t>(library.episodes);
        if (ok && library.version >= 2)
            ok = fread(library.media_name, media_name_size, library.episodes, file) ==
                 static_cast<size_t>(library.episodes);
        if (ok && library.version >= 3)
            ok = fread(library.transcript, sizeof(Transcript), library.episodes, file) ==
                 static_cast<size_t>(library.episodes);
        if (ok && library.version >= 4)
            ok = fread(library.episode_image, sizeof(library.episode_image[0]), library.episodes, file) ==
                 static_cast<size_t>(library.episodes);
        if (ok && library.version >= 5) {
            for (int i = 0; ok && i < library.episodes; ++i) {
                uint32_t length;
                ok = fread(&length, sizeof(length), 1, file) == 1 && length <= max_episode_description;
                if (ok && length) {
                    auto &description = episode_descriptions[i];
                    description.resize(length);
                    ok = fread(&description[0], 1, length, file) == length;
                }
            }
        }
        fclose(file);
        if (ok) {
            for (int i = 0; i < library.feeds; ++i) {
                auto &podcast = library.feed[i].podcast;
                if (library.version < 5 && podcast.subscribed) {
                    library.feed[i].checked = 0;
                    library.feed[i].attempted = 0;
                }
                podcast.title[sizeof(podcast.title) - 1] = 0;
                podcast.author[sizeof(podcast.author) - 1] = 0;
                podcast.feed_url[sizeof(podcast.feed_url) - 1] = 0;
                podcast.image_url[sizeof(podcast.image_url) - 1] = 0;
                if (podcast.id != i + 1)
                    ok = false;
            }
            for (int i = 0; i < library.episodes; ++i) {
                auto &episode = library.episode[i];
                episode.title[sizeof(episode.title) - 1] = 0;
                episode.description[sizeof(episode.description) - 1] = 0;
                episode.enclosure_url[sizeof(episode.enclosure_url) - 1] = 0;
                episode.guid[sizeof(episode.guid) - 1] = 0;
                library.episode_image[i][sizeof(library.episode_image[i]) - 1] = 0;
                auto &transcript = library.transcript[i];
                transcript.url[sizeof(transcript.url) - 1] = 0;
                if (transcript.format > TranscriptFormat::Json)
                    transcript = {};
                auto &name = library.media_name[i];
                name[media_name_size - 1] = 0;
                if (!valid_media_name(name))
                    name[0] = 0;
                if (episode.id != i + 1 || episode.podcast_id <= 0 ||
                    episode.podcast_id > library.feeds)
                    ok = false;
            }
        }
        if (!ok) {
            library.feeds = 0;
            library.episodes = 0;
        }
    }
    library.reserved = false;
    library.version = library_version;
    order_episodes();
    for (int i = 0; i < library.episodes; ++i) {
        auto &episode = library.episode[i];
        char path[512];
        struct stat info;
        backend_episode_path(&episode, path, sizeof(path));
        const char *extension = strrchr(path, '.');
        char named[512];
        snprintf(named, sizeof(named), MEDIA "/%s", library.media_name[i]);
        if (extension && strcmp(path, named) != 0 &&
            stat(path, &info) == 0 && S_ISREG(info.st_mode) && info.st_size > 0 &&
            migrate_media(episode, path, extension + 1))
            backend_episode_path(&episode, path, sizeof(path));
        if (stat(path, &info) == 0 && info.st_size > 0) {
            episode.dl = DL_DONE;
            episode.progress = 100;
            transcript_present[i] = has_transcript(path);
        } else if (episode.dl == DL_DONE) {
            episode.dl = DL_NONE;
            episode.progress = 0;
        } else if (episode.dl == DL_DOWNLOADING) {
            episode.dl = DL_QUEUED;
        }
        if (episode.dl == DL_NONE || episode.dl == DL_DONE)
            discard_partial(episode.id);
        remove(cover_temp_path(episode.id).c_str());
    }
}

void backend_shutdown(void)
{
    if (publishing) {
        finish_save();
        finish_download(write_ok);
    }
    if (running) {
        cancelled.store(true);
        pthread_join(worker, nullptr);
        if (job.kind == Kind::UpdateTags)
            finish_tags();
        if (job.kind == Kind::Download) {
            if (user_cancelled_download)
                discard_partial(job.id);
            remove(cover_temp_path(job.id).c_str());
            backend_episode_by_id(job.id)->dl = user_cancelled_download ? DL_NONE : DL_QUEUED;
            dirty = true;
        }
        running = false;
    }
    next_save_attempt = 0;
    save(true);
    if (ready)
        curl_global_cleanup();
}

int backend_artwork_revision(void) { return artwork_revision; }

void backend_poll(uint32_t dt_ms, bool interacting, wifi_state wifi)
{
    idle_scan_ms += dt_ms;
    // Keep a link event pending across early returns while a worker finishes.
    if (wifi != WIFI_LINKED)
        wifi_linked = false;
    if (saving && write_done.load())
        finish_save();
    if (publishing) {
        if (saving)
            return;
        finish_download(write_ok);
        ++revision;
    }
    if (running && complete.load()) {
        if (saving && job.kind == Kind::Download)
            return;
        if (interacting && job.kind != Kind::Search && job.kind != Kind::Releases && job.kind != Kind::Install)
            return;
        pthread_join(worker, nullptr);
        running = false;
        switch (job.kind) {
        case Kind::Releases:
            if (job.ok)
                updates = pending_releases;
            updates.busy = false;
            updates.status = !job.ok ? "Check failed. Check Wi-Fi." :
                             updates.count ? nullptr : "No releases found.";
            break;
        case Kind::Install:
            updates.busy = false;
            updates.installed = job.ok;
            updates.status = job.ok ? "Installed. Close and reopen Podcasts." :
                                      "Update failed. Check Wi-Fi and card space.";
            break;
        case Kind::UpdateTags: finish_tags(); break;
        case Kind::Artwork:
            if (job.ok) {
                ++artwork_revision;
                for (int i = 0; i < library.episodes; ++i) {
                    const auto &episode = library.episode[i];
                    if (episode.dl == DL_DONE && !cover_checked[i] &&
                        (job.input == library.episode_image[i] ||
                         job.input == library.feed[episode.podcast_id - 1].podcast.image_url))
                        cover_retry[i] = 0;
                }
            }
            break;
        case Kind::Search: merge_search(); break;
        case Kind::Feed: merge_feed(); break;
        case Kind::Download:
            ++artwork_revision;
            if (job.ok && !cancelled.load() &&
                reserve_media(*backend_episode_by_id(job.id), job.extension.c_str(), reserved_destination)) {
                publishing = true;
                save();
                if (saving)
                    return;
                finish_download(!dirty);
            } else
                finish_download(false);
            break;
        case Kind::Transcript:
            finish_transcript();
            std::string().swap(job.transcript_body);
            break;
        }
        if (job.kind != Kind::Artwork && job.kind != Kind::UpdateTags)
            ++revision;
        idle_scan_ms = 1000;
    }
    if (!interacting)
        save();
    if (running) {
        if (job.kind == Kind::Install)
            updates.percent = std::min(progress.load(), 99);
        if (job.kind == Kind::Download)
            backend_episode_by_id(job.id)->progress = std::min(progress.load(), 99);
        return;
    }
    if (requested != -2) {
        bool install = requested >= 0;
        if (install)
            selected_release = updates.items[requested];
        requested = -2;
        if (!launch(install ? Kind::Install : Kind::Releases, 0, "")) {
            updates.busy = false;
            updates.status = "Cannot start update.";
        } else if (install)
            updates.status = "Downloading";
        return;
    }
    if (search_pending) {
        search_pending = false;
        if (!launch(Kind::Search, 0, pending_search.c_str())) {
            search_message = ready ? "Could not start search." :
                             "Could not start networking.";
            ++revision;
        }
        return;
    }
    if (pending_feed) {
        int id = pending_feed;
        pending_feed = 0;
        library.feed[id - 1].attempted = time(nullptr);
        launch(Kind::Feed, id, backend_podcast_by_id(id)->feed_url);
        return;
    }
    // Wi-Fi restoration runs asynchronously. A premature DNS lookup can
    // otherwise put the entire restored queue into a 30-second backoff.
    if (wifi == WIFI_CONNECTING)
        return;
    if (wifi == WIFI_LINKED && !wifi_linked) {
        wifi_linked = true;
        idle_scan_ms = 500;
        for (int i = 0; i < library.episodes; ++i)
            if (retry_on_link[i])
                retry_at[i] = 0;
        /* Check subscriptions for new episodes on every start and Wi-Fi link. */
        for (int i = 0; i < library.feeds; ++i) {
            if (!library.feed[i].podcast.subscribed)
                continue;
            library.feed[i].checked = 0;
            library.feed[i].attempted = 0;
        }
    }
    if (interacting || idle_scan_ms < 500)
        return;
    idle_scan_ms = 0;
    int tag_probes = 8;
    for (int i = 0; i < library.episodes; ++i) {
        auto &episode = library.episode[i];
        if (episode.dl != DL_QUEUED || time(nullptr) < retry_at[i])
            continue;
        retry_on_link[i] = false;
        user_cancelled_download = false;
        const auto *podcast = backend_podcast_by_id(episode.podcast_id);
        if (!launch(Kind::Download, episode.id, episode.enclosure_url, TranscriptFormat::None,
                    "", library.episode_image[i], podcast->image_url)) {
            retry_at[i] = time(nullptr) + 30;
            continue;
        }
        episode.dl = DL_DOWNLOADING;
        dirty = true;
        ++revision;
        return;
    }
    time_t now = time(nullptr);
    for (int i = 0; i < library.episodes; ++i) {
        const auto &episode = library.episode[i];
        if (episode.dl != DL_DONE || (cover_checked[i] && tags_checked[i]) || now < cover_retry[i])
            continue;
        const auto *podcast = backend_podcast_by_id(episode.podcast_id);
        if (!cover_checked[i]) {
            if (!tag_probes)
                break;
            --tag_probes;
        }
        char cover[512];
        const bool have_cover = !cover_checked[i] && backend_artwork_path(podcast, &episode, cover, sizeof(cover));
        if (tags_checked[i] && !have_cover) {
            cover_retry[i] = now + 300;
            continue;
        }
        char audio[512];
        backend_episode_path(&episode, audio, sizeof(audio));
        cover_retry[i] = now + 300;
        if (launch(Kind::UpdateTags, episode.id, audio, TranscriptFormat::None, have_cover ? cover + 2 : ""))
            return;
    }
    for (int i = 0; i < library.episodes; ++i) {
        const auto &episode = library.episode[i];
        const auto &transcript = library.transcript[i];
        if (episode.dl != DL_DONE || transcript_attempted[i] || transcript_present[i] || !transcript.url[0])
            continue;
        transcript_attempted[i] = true;
        if (launch(Kind::Transcript, episode.id, transcript.url, transcript.format))
            return;
    }
    // Check each cached file at most once per retry interval, including hits.
    int probes = 8;
    auto missing = [now, &probes](const char *url, time_t &retry) {
        if (!*url || now < retry || !probes)
            return false;
        --probes;
        retry = now + 300;
        return !cached_artwork(url, nullptr, 0);
    };
    bool needs_cover_feed[max_feeds]{};
    for (int i = 0; i < library.feeds; ++i) {
        const auto &podcast = library.feed[i].podcast;
        if (podcast.subscribed && missing(podcast.image_url, podcast_art_retry[i])) {
            if (launch(Kind::Artwork, podcast.id, podcast.image_url))
                return;
        }
    }
    for (int i = 0; i < library.episodes; ++i) {
        const auto &episode = library.episode[i];
        if (episode.dl != DL_DONE)
            continue;
        const auto *podcast = backend_podcast_by_id(episode.podcast_id);
        const char *url = library.episode_image[i];
        const int feed = episode.podcast_id - 1;
        if (!cover_checked[i] && !podcast->image_url[0] && !url[0])
            needs_cover_feed[feed] = true;
        if (missing(podcast->image_url, podcast_art_retry[feed])) {
            if (launch(Kind::Artwork, podcast->id, podcast->image_url))
                return;
        }
        if (missing(url, episode_art_retry[i])) {
            if (launch(Kind::Artwork, episode.id, url))
                return;
        }
    }
    for (int i = 0; i < library.feeds; ++i) {
        auto &feed = library.feed[i];
        if ((feed.podcast.subscribed || needs_cover_feed[i]) && now - feed.checked >= 3600 &&
            now - feed.attempted >= 300) {
            feed.attempted = now;
            launch(Kind::Feed, i + 1, feed.podcast.feed_url);
            return;
        }
    }
}

int backend_revision(void) { return revision; }
int backend_podcast_count(void) { return library.feeds; }
podcast_t *backend_podcast_at(int index)
{
    return index >= 0 && index < library.feeds ? &library.feed[index].podcast : nullptr;
}
podcast_t *backend_podcast_by_id(int id) { return id > 0 ? backend_podcast_at(id - 1) : nullptr; }

episode_t *backend_episode_by_id(int id)
{
    if (id <= 0 || id > library.episodes)
        return nullptr;
    auto &episode = library.episode[id - 1];
    if (episode.published_at > 0) {
        time_t now = time(nullptr);
        if (episode.published_at < now)
            episode.pub_days_ago = static_cast<int>((now - episode.published_at) / 86400);
    }
    return &episode;
}

static const int *first_episode_for(int id)
{
    return std::lower_bound(episode_order, episode_order + library.episodes, id,
                            [](int index, int podcast_id) {
                                return library.episode[index].podcast_id < podcast_id;
                            });
}

int backend_episode_count(int id)
{
    const int *first = first_episode_for(id);
    const int *last = episode_order + library.episodes;
    const int *end = std::upper_bound(first, last, id,
                                      [](int podcast_id, int index) {
                                          return podcast_id < library.episode[index].podcast_id;
                                      });
    return static_cast<int>(end - first);
}

int backend_list_episodes(int id, int *ids, int capacity)
{
    const int *it = id ? first_episode_for(id) : episode_order;
    int count = 0;
    for (; it < episode_order + library.episodes && count < capacity; ++it) {
        const auto &episode = library.episode[*it];
        if (id && episode.podcast_id != id)
            break;
        if (id || episode.dl != DL_NONE)
            ids[count++] = episode.id;
    }
    return count;
}

episode_t *backend_episode_at(int id, int index)
{
    const int *first = first_episode_for(id);
    if (index < 0 || index >= episode_order + library.episodes - first)
        return nullptr;
    auto &episode = library.episode[first[index]];
    if (episode.podcast_id != id)
        return nullptr;
    return backend_episode_by_id(episode.id);
}

void backend_request_search(const char *query)
{
    match_count = 0;
    pending_search = query;
    search_pending = !pending_search.empty();
    search_message = search_pending ? "Searching podcasts…" : nullptr;
    if (running && job.kind == Kind::Search)
        cancelled.store(true);
    ++revision;
}

int backend_search(const char *query, int *ids, int max_ids)
{
    int count = 0;
    if (query && *query) {
        if (pending_search != query)
            return 0;
        while (count < match_count && count < max_ids) {
            ids[count] = matches[count];
            ++count;
        }
    } else {
        for (int i = 0; i < library.feeds && count < max_ids; ++i)
            if (library.feed[i].podcast.subscribed)
                ids[count++] = i + 1;
    }
    return count;
}

const char *backend_search_status(void) { return localization_status(search_message); }

void backend_refresh_feed(int id)
{
    if (backend_podcast_by_id(id) && !(running && job.kind == Kind::Feed && job.id == id)) {
        library.feed[id - 1].attempted = time(nullptr);
        pending_feed = id;
    }
}

const char *backend_feed_status(int id)
{
    if (!backend_podcast_by_id(id))
        return nullptr;
    if (pending_feed == id || (running && job.kind == Kind::Feed && job.id == id))
        return localization_status("Refreshing feed…");
    const auto &feed = library.feed[id - 1];
    if (feed.attempted > feed.checked)
        return localization_status("Feed unavailable. Check Wi-Fi.");
    return nullptr;
}

void backend_subscribe(int id, bool subscribed)
{
    auto *podcast = backend_podcast_by_id(id);
    if (!podcast || podcast->subscribed == subscribed)
        return;
    podcast->subscribed = subscribed;
    if (subscribed) {
        /* Do not mark the existing episodes of a new subscription as new. */
        library.feed[id - 1].opened = time(nullptr);
        backend_refresh_feed(id);
    }
    dirty = true;
    ++revision;
}

bool backend_podcast_has_new_episodes(int id)
{
    const auto *podcast = backend_podcast_by_id(id);
    if (!podcast || !podcast->subscribed)
        return false;
    const time_t opened = library.feed[id - 1].opened;
    for (int i = 0; i < library.episodes; ++i) {
        const auto &episode = library.episode[i];
        if (episode.podcast_id == id && episode.published_at > static_cast<int64_t>(opened))
            return true;
    }
    return false;
}

void backend_podcast_opened(int id)
{
    if (!backend_podcast_by_id(id))
        return;
    const bool had_new = backend_podcast_has_new_episodes(id);
    const time_t now = time(nullptr);
    if (library.feed[id - 1].opened != now) {
        library.feed[id - 1].opened = now;
        dirty = true;
    }
    if (had_new)
        ++revision;
}

void backend_toggle_download(int id)
{
    auto *episode = backend_episode_by_id(id);
    if (!episode)
        return;
    switch (episode->dl) {
    case DL_DONE: {
        char path[512];
        backend_episode_path(episode, path, sizeof(path));
        if (remove(path) != 0 && errno != ENOENT)
            return;
        if (running && job.id == id && (job.kind == Kind::Transcript || job.kind == Kind::UpdateTags))
            cancelled.store(true);
        for (auto format : transcript_formats) {
            std::string companion = std::string(path) + transcript_extension(format);
            remove(companion.c_str());
        }
        library.media_name[id - 1][0] = 0;
        transcript_present[id - 1] = false;
        episode->dl = DL_NONE;
        break;
    }
    case DL_DOWNLOADING:
        user_cancelled_download = true;
        cancelled.store(true);
        return;
    case DL_QUEUED:
        discard_partial(id);
        episode->dl = DL_NONE;
        break;
    default: episode->dl = DL_QUEUED; break;
    }
    episode->progress = 0;
    retry_at[id - 1] = 0;
    retry_on_link[id - 1] = false;
    dirty = true;
    next_save_attempt = 0;
    ++revision;
}

void backend_artwork_keys(const podcast_t *podcast, const episode_t *ep, char *base, char *fallback, size_t size)
{
    const char *image = ep ? library.episode_image[ep->id - 1] : "";
    const char *primary = *image ? image : podcast->image_url;
    base[0] = fallback[0] = 0;
    if (*primary)
        snprintf(base, size, "%s", artwork_path(primary).c_str());
    if (*image && podcast->image_url[0] && strcmp(image, podcast->image_url))
        snprintf(fallback, size, "%s", artwork_path(podcast->image_url).c_str());
}

bool backend_artwork_path(const podcast_t *podcast, const episode_t *episode, char *out, size_t size)
{
    if (episode && cached_artwork(library.episode_image[episode->id - 1], out, size))
        return true;
    return cached_artwork(podcast->image_url, out, size);
}

const char *backend_episode_description(const episode_t *episode)
{
    if (!episode)
        return "";
    const auto &description = episode_descriptions[episode->id - 1];
    return description.empty() ? episode->description : description.c_str();
}

bool backend_episode_has_transcript(const episode_t *episode)
{
    return episode && episode->dl == DL_DONE && episode->id > 0 &&
           episode->id <= library.episodes && transcript_present[episode->id - 1];
}

void backend_episode_path(const episode_t *episode, char *out, size_t size)
{
    if (!episode || !out || !size)
        return;
    struct stat info;
    if (episode->id > 0 && episode->id <= library.episodes) {
        const auto *name = library.media_name[episode->id - 1];
        if (valid_media_name(name)) {
            snprintf(out, size, MEDIA "/%s", name);
            if (stat(out, &info) == 0)
                return;
        }
    }
    for (const auto &format : audio_formats) {
        snprintf(out, size, MEDIA "/fiio-disc-podcasts-%d.%s", episode->id, format.extension);
        if (stat(out, &info) == 0)
            return;
    }
    snprintf(out, size, LEGACY_MEDIA "/ep%d.mp3", episode->id);
    if (stat(out, &info) != 0)
        snprintf(out, size, MEDIA "/fiio-disc-podcasts-%d.mp3", episode->id);
}

const char *backend_download_state_text(const episode_t *episode)
{
    if (!episode)
        return "";
    switch (episode->dl) {
    case DL_QUEUED: return localization_text(STR_QUEUED);
    case DL_DOWNLOADING: return localization_text(STR_DOWNLOADING);
    case DL_DONE: return localization_text(STR_DOWNLOADED);
    case DL_ERROR: return localization_text(STR_DOWNLOAD_FAILED);
    default: return localization_text(STR_NOT_DOWNLOADED);
    }
}
