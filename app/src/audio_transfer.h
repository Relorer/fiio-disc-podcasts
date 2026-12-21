#pragma once

#include <curl/curl.h>
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <string>
#include <sys/stat.h>

// Never write to the playable filename. Only finish_download publishes audio.
struct AudioTransfer {
    std::string path, meta, url, validator, etag, modified, range, overlap;
    FILE *output = nullptr;
    CURL *curl = nullptr;
    curl_off_t offset = 0, expected = -1, received = 0;
    size_t matched = 0;
    bool restart = false;

    AudioTransfer(const char *part, const std::string &source)
        : path(part), meta(path + ".resume"), url(source) {}

    void restore()
    {
        struct stat info;
        if (stat(path.c_str(), &info) || !S_ISREG(info.st_mode) || info.st_size <= 0)
            return;
        FILE *f = fopen(meta.c_str(), "rb");
        if (!f)
            return;
        char source[4096], tag[1024];
        bool ok = fgets(source, sizeof(source), f) && fgets(tag, sizeof(tag), f);
        fclose(f);
        if (!ok || url + "\n" != source || !strchr(tag, '\n') || strchr(tag, '\r'))
            return;
        validator.assign(tag, strcspn(tag, "\n"));
        offset = info.st_size;
        // Without an HTTP validator compare a small overlap before appending.
        if (validator.empty()) {
            size_t n = offset > 4096 ? 4096 : static_cast<size_t>(offset / 2);
            offset -= n;
            f = fopen(path.c_str(), "rb");
            overlap.resize(n);
            if (!f || !n || fseek(f, static_cast<long>(offset), SEEK_SET) ||
                fread(&overlap[0], 1, n, f) != n) {
                offset = 0;
                overlap.clear();
            }
            if (f)
                fclose(f);
        }
    }

    static size_t header(char *data, size_t size, size_t count, void *ctx)
    {
        auto &t = *static_cast<AudioTransfer *>(ctx);
        size_t bytes = size * count;
        std::string line(data, bytes);
        if (line.compare(0, 5, "HTTP/") == 0) {
            t.etag.clear();
            t.modified.clear();
            t.range.clear();
        } else if (!t.output) {
            auto pos = line.find(':');
            if (pos == std::string::npos)
                return bytes;
            auto key = line.substr(0, pos);
            for (char &c : key)
                if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
            auto start = line.find_first_not_of(" \t", pos + 1);
            if (start == std::string::npos)
                return bytes;
            auto value = line.substr(start, line.find_first_of("\r\n", start) - start);
            if (key == "content-range") t.range = value;
            if (key == "etag" && !value.empty() && value[0] == '"') t.etag = value;
            if (key == "last-modified") t.modified = value;
        }
        return bytes;
    }

    bool begin()
    {
        long status = 0;
        curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &status);
        if (status == 206 && offset) {
            long long first, last, total;
            char extra;
            const auto &current = !validator.empty() && validator[0] == '"' ? etag : modified;
            if (sscanf(range.c_str(), "bytes %lld-%lld/%lld%c", &first, &last, &total, &extra) != 3 ||
                first != offset || total <= first || last != total - 1 ||
                (!validator.empty() && !current.empty() && validator != current)) {
                restart = true;
                return false;
            }
            expected = total - first;
            output = fopen(path.c_str(), "ab");
        } else if (status == 200) {
            offset = 0;
            overlap.clear();
            output = fopen(path.c_str(), "wb");
            if (output) {
                const auto &tag = etag.empty() ? modified : etag;
                remove(meta.c_str());
                FILE *f = fopen(meta.c_str(), "wb");
                if (f) {
                    bool ok = fprintf(f, "%s\n%s\n", url.c_str(), tag.c_str()) > 0;
                    if (fclose(f) || !ok)
                        remove(meta.c_str());
                }
            }
        }
        return output != nullptr;
    }

    static size_t write(char *data, size_t size, size_t count, void *ctx)
    {
        auto &t = *static_cast<AudioTransfer *>(ctx);
        if (!t.output && !t.begin())
            return 0;
        size_t bytes = size * count;
        size_t skip = std::min(bytes, t.overlap.size() - t.matched);
        if ((skip && memcmp(data, t.overlap.data() + t.matched, skip)) ||
            (t.expected >= 0 && static_cast<curl_off_t>(bytes) > t.expected - t.received)) {
            t.restart = true;
            return 0;
        }
        t.matched += skip;
        size_t written = fwrite(data + skip, 1, bytes - skip, t.output);
        t.received += skip + written;
        return skip + written;
    }

    bool finish(long status, CURLcode result)
    {
        if (offset && (status == 416 || result == CURLE_RANGE_ERROR))
            restart = true;
        if (!output)
            return false;
        bool ok = fclose(output) == 0;
        output = nullptr;
        return ok && result == CURLE_OK && received > 0 && matched == overlap.size() &&
               (status == 200 || (status == 206 && expected == received));
    }
};
