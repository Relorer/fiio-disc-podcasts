#ifndef FIO_DISC_PODCASTS_MEDIA_COVER_H
#define FIO_DISC_PODCASTS_MEDIA_COVER_H

#include <string>

struct EpisodeTags {
    std::string title;
    std::string podcast;
};

enum class MediaTagState { Unchanged, Written, Unsupported, Failed };

struct MediaTagResult {
    MediaTagState state;
    bool has_cover;
    bool needs_metadata;
};

// By default this only inspects the file. The caller edits a staging copy.
MediaTagResult media_tags(const char *path, const std::string &extension,
                          const EpisodeTags &defaults, bool write = false,
                          const std::string &image = {});

#endif
