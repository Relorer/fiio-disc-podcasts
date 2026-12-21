#include "media_cover.h"

#include <attachedpictureframe.h>
#include <flacfile.h>
#include <flacpicture.h>
#include <id3v2tag.h>
#include <id3v2header.h>
#include <infotag.h>
#include <mp4coverart.h>
#include <mp4file.h>
#include <mp4tag.h>
#include <mpegfile.h>
#include <oggflacfile.h>
#include <opusfile.h>
#include <vorbisfile.h>
#include <wavfile.h>
#include <xiphcomment.h>

namespace {
bool has_id3_cover(const TagLib::ID3v2::Tag *tag)
{
    return tag && !tag->frameList("APIC").isEmpty();
}

bool has_xiph_cover(TagLib::Ogg::XiphComment *tag)
{
    return tag && (!tag->pictureList().isEmpty() ||
                   tag->contains("METADATA_BLOCK_PICTURE") || tag->contains("COVERART"));
}

struct Artwork {
    TagLib::ByteVector bytes;
    bool png;

    const char *mime() const { return png ? "image/png" : "image/jpeg"; }

    TagLib::FLAC::Picture *picture() const
    {
        auto *picture = new TagLib::FLAC::Picture;
        picture->setType(TagLib::FLAC::Picture::FrontCover);
        picture->setMimeType(mime());
        picture->setData(bytes);
        return picture;
    }

    void add_id3(TagLib::ID3v2::Tag *tag) const
    {
        auto *picture = new TagLib::ID3v2::AttachedPictureFrame;
        picture->setType(TagLib::ID3v2::AttachedPictureFrame::FrontCover);
        picture->setMimeType(mime());
        picture->setPicture(bytes);
        tag->addFrame(picture);
    }
};

bool fill_metadata(const TagLib::Tag *existing, const TagLib::Tag *alternate,
                   TagLib::Tag *target, const EpisodeTags &defaults)
{
    using Tag = TagLib::Tag;
    struct Field {
        TagLib::String (Tag::*get)() const;
        void (Tag::*set)(const TagLib::String &);
        const std::string &value;
    };
    const std::string genre = "Podcast";
    const Field fields[] = {
        {&Tag::title, &Tag::setTitle, defaults.title},
        {&Tag::artist, &Tag::setArtist, defaults.podcast},
        {&Tag::album, &Tag::setAlbum, defaults.podcast},
        {&Tag::genre, &Tag::setGenre, genre},
    };
    bool missing = false;
    for (const auto &field : fields) {
        if (field.value.empty() ||
            (existing && !(existing->*field.get)().stripWhiteSpace().isEmpty()) ||
            (alternate && !(alternate->*field.get)().stripWhiteSpace().isEmpty()))
            continue;
        missing = true;
        if (target)
            (target->*field.set)(TagLib::String(field.value, TagLib::String::UTF8));
    }
    return missing;
}

constexpr MediaTagResult failed{MediaTagState::Failed, false, false};
constexpr MediaTagResult unsupported{MediaTagState::Unsupported, false, false};

template <class AddPicture, class Save>
MediaTagResult update_tags(TagLib::Tag *target, const TagLib::Tag *existing,
                           const TagLib::Tag *alternate, bool has_cover,
                           const EpisodeTags &defaults, bool write, const Artwork &artwork,
                           AddPicture add_picture, Save save)
{
    bool missing = fill_metadata(existing, alternate, write ? target : nullptr, defaults);
    const bool add_cover = !has_cover && !artwork.bytes.isEmpty();
    if (!write || (!missing && !add_cover))
        return {MediaTagState::Unchanged, has_cover, missing};
    if (add_cover)
        add_picture();
    return save() ? MediaTagResult{MediaTagState::Written, has_cover || add_cover, false} : failed;
}

template <class File> MediaTagResult ogg_tags(File &file, const EpisodeTags &defaults,
                                             bool write, const Artwork &artwork)
{
    if (!file.isOpen())
        return failed;
    auto *tag = file.tag();
    if (!file.isValid() || !tag)
        return unsupported;
    return update_tags(tag, tag, nullptr, has_xiph_cover(tag), defaults, write, artwork,
                       [&] { tag->addPicture(artwork.picture()); }, [&] { return file.save(); });
}
}

MediaTagResult media_tags(const char *path, const std::string &extension,
                          const EpisodeTags &defaults, bool write, const std::string &image)
{
    const bool png = image.compare(0, 8, "\x89PNG\r\n\x1a\n") == 0;
    if (!image.empty() && !png && image.compare(0, 3, "\xff\xd8\xff") != 0)
        return failed;
    const Artwork artwork{TagLib::ByteVector(image.data(), image.size()), png};
    if (extension == "mp3" || extension == "aac") {
        TagLib::MPEG::File file(path, false);
        if (!file.isOpen())
            return failed;
        if (!file.isValid())
            return unsupported;
        auto *tag = file.ID3v2Tag(true);
        const auto version = file.hasID3v2Tag() && tag->header()->majorVersion() == 4 ?
                             TagLib::ID3v2::v4 : TagLib::ID3v2::v3;
        return update_tags(tag, file.tag(), nullptr, has_id3_cover(tag), defaults, write, artwork,
                           [&] { artwork.add_id3(tag); },
                           [&] { return file.save(TagLib::MPEG::File::ID3v2, TagLib::File::StripNone,
                                                   version, TagLib::File::DoNotDuplicate); });
    }
    if (extension == "m4a" || extension == "m4b") {
        TagLib::MP4::File file(path, false);
        if (!file.isOpen())
            return failed;
        auto *tag = file.tag();
        if (!file.isValid() || !tag)
            return unsupported;
        return update_tags(tag, tag, nullptr, tag->contains("covr"), defaults, write, artwork,
                           [&] {
                               TagLib::MP4::CoverArtList covers;
                               covers.append(TagLib::MP4::CoverArt(png ? TagLib::MP4::CoverArt::PNG :
                                                                 TagLib::MP4::CoverArt::JPEG, artwork.bytes));
                               tag->setItem("covr", TagLib::MP4::Item(covers));
                           }, [&] { return file.save(); });
    }
    if (extension == "flac") {
        TagLib::FLAC::File file(path, false);
        if (!file.isOpen())
            return failed;
        if (!file.isValid())
            return unsupported;
        const bool has_cover = !file.pictureList().isEmpty() || has_xiph_cover(file.xiphComment()) ||
                               has_id3_cover(file.ID3v2Tag());
        return update_tags(file.xiphComment(true), file.tag(), nullptr, has_cover, defaults, write,
                           artwork, [&] { file.addPicture(artwork.picture()); }, [&] { return file.save(); });
    }
    if (extension == "wav") {
        TagLib::RIFF::WAV::File file(path, false);
        if (!file.isOpen())
            return failed;
        auto *tag = file.ID3v2Tag();
        if (!file.isValid() || !tag)
            return unsupported;
        const auto version = file.hasID3v2Tag() && tag->header()->majorVersion() == 4 ?
                             TagLib::ID3v2::v4 : TagLib::ID3v2::v3;
        return update_tags(tag, tag, file.InfoTag(), has_id3_cover(tag), defaults, write, artwork,
                           [&] { artwork.add_id3(tag); },
                           [&] { return file.save(TagLib::RIFF::WAV::File::ID3v2,
                                                   TagLib::File::StripNone, version); });
    }
    if (extension == "opus" || extension == "ogg") {
        {
            TagLib::Ogg::Opus::File opus(path, false);
            auto result = ogg_tags(opus, defaults, write, artwork);
            if (result.state != MediaTagState::Unsupported)
                return result;
        }
        {
            TagLib::Ogg::Vorbis::File vorbis(path, false);
            auto result = ogg_tags(vorbis, defaults, write, artwork);
            if (result.state != MediaTagState::Unsupported)
                return result;
        }
        TagLib::Ogg::FLAC::File flac(path, false);
        return ogg_tags(flac, defaults, write, artwork);
    }
    return unsupported;
}
