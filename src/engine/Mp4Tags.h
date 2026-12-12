#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <initializer_list>
#include <optional>
#include <string>
#include <vector>

namespace soundsplice::engine
{
/**
    Tags, a cover and chapters put into an MP4 (M4A) file after its writer
    has finished: Media Foundation's MPEG-4 writer, which makes the M4A
    exports, has no way to add them.

    Everything that describes an MP4 is in its moov box, and the audio is in
    mdat, so the moov is rebuilt and the audio left where it is:
      - Tags as iTunes writes them, the list every player reads: moov/udta/
        meta/ilst, an item per tag (©nam, ©ART, ©alb, ©day, ©gen, ©cmt, trkn)
        and covr for the cover.
      - Chapters twice, as the two kinds of player look for them: a Nero
        chpl box in moov/udta (FFmpeg, VLC and most podcast apps), and a
        QuickTime chapter track, a text track of the titles that the audio
        track points to with tref/chap (Apple's players).

    The new file is the old one up to the moov, the new moov, whatever came
    after the old moov, and then the chapter titles in an mdat of their own.
    The chunk offsets of anything after the old moov move by how much the
    moov grew, so a file with its moov first (as streaming servers like)
    works as well as one with it last (as Media Foundation writes it).

    JUCE-free: tested on files built in memory.
*/
namespace mp4tags
{
    struct Chapter
    {
        double      startSeconds = 0.0;
        std::string title; // UTF-8
    };

    struct Tags
    {
        std::string               title, artist, album, year, genre, comment, track; // UTF-8; track "3" or "3/12"
        std::vector<std::uint8_t> cover;                                             // JPEG or PNG
        bool                      coverIsPng = false;
        std::vector<Chapter>      chapters;
    };

    namespace detail
    {
        using Bytes = std::vector<std::uint8_t>;

        inline std::uint64_t bigEndian(const std::uint8_t* bytes, int count)
        {
            std::uint64_t value = 0;
            for (int i = 0; i < count; ++i)
                value = (value << 8) | bytes[i];
            return value;
        }

        inline void putBigEndian(Bytes& out, std::uint64_t value, int count)
        {
            for (int i = count - 1; i >= 0; --i)
                out.push_back((std::uint8_t) (value >> (8 * i)));
        }

        inline void setBigEndian(Bytes& out, std::size_t at, std::uint64_t value, int count)
        {
            for (int i = 0; i < count; ++i)
                out[at + (std::size_t) i] = (std::uint8_t) (value >> (8 * (count - 1 - i)));
        }

        inline void putBytes(Bytes& out, const void* bytes, std::size_t count)
        {
            const auto* b = static_cast<const std::uint8_t*>(bytes);
            out.insert(out.end(), b, b + count);
        }

        /** A box: its 32-bit size, @p type and @p body. */
        inline Bytes box(const char* type, const Bytes& body)
        {
            Bytes out;
            putBigEndian(out, 8 + body.size(), 4);
            putBytes(out, type, 4);
            out.insert(out.end(), body.begin(), body.end());
            return out;
        }

        /** A full box: version and flags, then @p body. */
        inline Bytes fullBox(const char* type, int version, std::uint32_t flags, const Bytes& body)
        {
            Bytes inner;
            inner.push_back((std::uint8_t) version);
            putBigEndian(inner, flags, 3);
            inner.insert(inner.end(), body.begin(), body.end());
            return box(type, inner);
        }

        inline Bytes join(std::initializer_list<Bytes> parts)
        {
            Bytes out;
            for (const auto& part : parts)
                out.insert(out.end(), part.begin(), part.end());
            return out;
        }

        /** A box found in a run of them: where it starts, where its body
            starts, and where it ends. */
        struct Found
        {
            std::uint64_t start = 0, body = 0, end = 0;
            char          type[5] {};
        };

        /** The boxes in @p data from @p from to @p to, or nothing if they
            don't fit there exactly. */
        inline std::optional<std::vector<Found>> boxesIn(const Bytes& data, std::uint64_t from, std::uint64_t to)
        {
            std::vector<Found> found;
            for (std::uint64_t at = from; at < to;)
            {
                if (at + 8 > to)
                    return std::nullopt;
                Found f;
                f.start           = at;
                std::uint64_t size = bigEndian(data.data() + at, 4);
                std::memcpy(f.type, data.data() + at + 4, 4);
                f.body = at + 8;
                if (size == 1)
                {
                    if (at + 16 > to)
                        return std::nullopt;
                    size   = bigEndian(data.data() + at + 8, 8);
                    f.body = at + 16;
                }
                else if (size == 0)
                    size = to - at;
                if (size < f.body - at || at + size > to)
                    return std::nullopt;
                f.end = at + size;
                found.push_back(f);
                at = f.end;
            }
            return found;
        }

        inline bool is(const Found& f, const char* type) { return std::memcmp(f.type, type, 4) == 0; }

        inline Bytes slice(const Bytes& data, std::uint64_t from, std::uint64_t to)
        {
            return Bytes(data.begin() + (std::ptrdiff_t) from, data.begin() + (std::ptrdiff_t) to);
        }

        /** The box types whose children are boxes, on the way to the chunk
            offsets and the handler. */
        inline bool isContainer(const Found& f)
        {
            return is(f, "trak") || is(f, "mdia") || is(f, "minf") || is(f, "stbl") || is(f, "edts") || is(f, "dinf");
        }

        /** @p box (a copy of one from the file) with every chunk offset at
            or past @p from moved by @p delta. False if one won't fit. */
        inline bool shiftChunkOffsets(Bytes& box, std::uint64_t from, std::int64_t delta)
        {
            const auto children = boxesIn(box, 8, box.size());
            if (! children)
                return false;
            for (const auto& child : *children)
            {
                if (isContainer(child))
                {
                    auto inner = slice(box, child.start, child.end);
                    if (inner.size() < 8 || child.body != child.start + 8 || ! shiftChunkOffsets(inner, from, delta))
                        return false;
                    std::copy(inner.begin(), inner.end(), box.begin() + (std::ptrdiff_t) child.start);
                }
                else if (is(child, "stco") || is(child, "co64"))
                {
                    const int width = is(child, "stco") ? 4 : 8;
                    if (child.body + 8 > child.end)
                        return false;
                    const auto count = bigEndian(box.data() + child.body + 4, 4);
                    if (child.body + 8 + count * (std::uint64_t) width > child.end)
                        return false;
                    for (std::uint64_t i = 0; i < count; ++i)
                    {
                        const auto at     = child.body + 8 + i * (std::uint64_t) width;
                        const auto offset = bigEndian(box.data() + at, width);
                        if (offset < from)
                            continue;
                        const auto moved = (std::int64_t) offset + delta;
                        if (moved < 0 || (width == 4 && moved > 0xffffffffLL))
                            return false;
                        setBigEndian(box, (std::size_t) at, (std::uint64_t) moved, width);
                    }
                }
            }
            return true;
        }

        /** The handler type of a trak (soun, text, vide...), or "". */
        inline std::string handlerOf(const Bytes& data, const Found& trak)
        {
            const auto children = boxesIn(data, trak.body, trak.end);
            if (! children)
                return {};
            for (const auto& mdia : *children)
                if (is(mdia, "mdia"))
                    if (const auto inner = boxesIn(data, mdia.body, mdia.end))
                        for (const auto& hdlr : *inner)
                            if (is(hdlr, "hdlr") && hdlr.body + 12 <= hdlr.end)
                                return std::string((const char*) data.data() + hdlr.body + 8, 4);
            return {};
        }

        /** The first track ID of a trak, from its tkhd. */
        inline std::uint32_t trackIdOf(const Bytes& data, const Found& trak)
        {
            if (const auto children = boxesIn(data, trak.body, trak.end))
                for (const auto& tkhd : *children)
                    if (is(tkhd, "tkhd") && tkhd.body + 24 <= tkhd.end)
                        return (std::uint32_t) bigEndian(data.data() + tkhd.body + (data[tkhd.body] == 1 ? 20 : 12), 4);
            return 0;
        }

        /** @p text cut to at most @p limit bytes, not inside a character. */
        inline std::string clipUtf8(std::string text, std::size_t limit)
        {
            if (text.size() <= limit)
                return text;
            std::size_t end = limit;
            while (end > 0 && ((std::uint8_t) text[end] & 0xc0) == 0x80)
                --end;
            text.resize(end);
            return text;
        }

        /** An ilst item: @p type's data box, of @p dataType (1 text, 0
            binary, 13 JPEG, 14 PNG). */
        inline Bytes item(const char* type, std::uint32_t dataType, const Bytes& value)
        {
            Bytes data;
            putBigEndian(data, dataType, 4);
            putBigEndian(data, 0, 4); // locale
            data.insert(data.end(), value.begin(), value.end());
            return box(type, box("data", data));
        }

        inline Bytes textItem(const char* type, const std::string& text)
        {
            return item(type, 1, Bytes(text.begin(), text.end()));
        }

        inline Bytes ilst(const Tags& t)
        {
            Bytes items;
            const auto add = [&items](const Bytes& b) { items.insert(items.end(), b.begin(), b.end()); };
            if (! t.title.empty())   add(textItem("\xa9nam", t.title));
            if (! t.artist.empty())  add(textItem("\xa9" "ART", t.artist));
            if (! t.album.empty())   add(textItem("\xa9" "alb", t.album));
            if (! t.year.empty())    add(textItem("\xa9" "day", t.year));
            if (! t.genre.empty())   add(textItem("\xa9gen", t.genre));
            if (! t.comment.empty()) add(textItem("\xa9" "cmt", t.comment));
            if (! t.track.empty())
            {
                // Track and total, each 16 bits, between two of padding.
                const auto slash  = t.track.find('/');
                const int  number = std::max(0, std::min(65535, std::atoi(t.track.substr(0, slash).c_str())));
                const int  total  = slash == std::string::npos ? 0 : std::max(0, std::min(65535, std::atoi(t.track.substr(slash + 1).c_str())));
                if (number > 0)
                    add(item("trkn", 0, { 0, 0, (std::uint8_t) (number >> 8), (std::uint8_t) number,
                                          (std::uint8_t) (total >> 8), (std::uint8_t) total, 0, 0 }));
            }
            add(textItem("\xa9too", "SoundSplice"));
            if (! t.cover.empty())
                add(item("covr", t.coverIsPng ? 14 : 13, t.cover));
            return box("ilst", items);
        }

        /** moov/udta/meta: iTunes' handler, then the list. */
        inline Bytes meta(const Tags& t)
        {
            Bytes handler;
            putBigEndian(handler, 0, 4); // pre-defined
            putBytes(handler, "mdirappl", 8);
            putBigEndian(handler, 0, 8);
            handler.push_back(0); // no name
            return fullBox("meta", 0, 0, join({ fullBox("hdlr", 0, 0, handler), ilst(t) }));
        }

        /** Nero's chapter list: 100-ns start times and titles of up to 255
            bytes, up to 255 of them. */
        inline Bytes chpl(const std::vector<Chapter>& chapters)
        {
            Bytes body;
            putBigEndian(body, 0, 4); // reserved
            const auto count = std::min<std::size_t>(255, chapters.size());
            body.push_back((std::uint8_t) count);
            for (std::size_t i = 0; i < count; ++i)
            {
                putBigEndian(body, (std::uint64_t) std::llround(chapters[i].startSeconds * 1.0e7), 8);
                const auto title = clipUtf8(chapters[i].title, 255);
                body.push_back((std::uint8_t) title.size());
                putBytes(body, title.data(), title.size());
            }
            return fullBox("chpl", 1, 0, body);
        }

        /** A 3GPP timed-text sample description (tx3g), plain: what a
            chapter track's titles are described by. */
        inline Bytes tx3g()
        {
            Bytes body(6, 0);           // reserved
            putBigEndian(body, 1, 2);   // data reference
            putBigEndian(body, 0, 4);   // display flags
            body.push_back(1);          // centred
            body.push_back(0xff);       // at the bottom
            putBigEndian(body, 0, 4);   // no background
            putBigEndian(body, 0, 8);   // default text box
            putBigEndian(body, 0, 4);   // style: from the first character to the last
            putBigEndian(body, 1, 2);   // font 1
            body.push_back(0);          // plain
            body.push_back(18);         // size
            putBigEndian(body, 0xffffffffu, 4); // white
            Bytes fonts;
            putBigEndian(fonts, 1, 2);
            putBigEndian(fonts, 1, 2);
            fonts.push_back(10);
            putBytes(fonts, "Sans-Serif", 10);
            body = join({ body, box("ftab", fonts) });
            return box("tx3g", body);
        }

        /** The chapter track: one sample per chapter, each lasting until the
            next starts, the last until @p endSeconds, timed in milliseconds,
            all in one chunk at @p dataOffset. Disabled, so no player shows it
            as subtitles. */
        inline Bytes chapterTrak(const std::vector<Chapter>& chapters, double endSeconds, std::uint32_t trackId,
                                 std::uint32_t movieTimescale, std::uint64_t dataOffset, std::vector<Bytes>& samples)
        {
            constexpr std::uint32_t kTimescale = 1000;
            std::vector<std::uint32_t> durations;
            samples.clear();
            for (std::size_t i = 0; i < chapters.size(); ++i)
            {
                const double start = chapters[i].startSeconds;
                const double end   = i + 1 < chapters.size() ? chapters[i + 1].startSeconds : endSeconds;
                durations.push_back((std::uint32_t) std::max<long long>(1, std::llround((end - start) * kTimescale)));

                const auto title = clipUtf8(chapters[i].title, 65535);
                Bytes      sample;
                putBigEndian(sample, title.size(), 2);
                putBytes(sample, title.data(), title.size());
                samples.push_back(std::move(sample));
            }
            std::uint64_t total = 0;
            for (const auto d : durations)
                total += d;

            Bytes tkhd;
            putBigEndian(tkhd, 0, 8); // created, modified
            putBigEndian(tkhd, trackId, 4);
            putBigEndian(tkhd, 0, 4);
            putBigEndian(tkhd, total * movieTimescale / kTimescale, 4);
            putBigEndian(tkhd, 0, 8);
            putBigEndian(tkhd, 0, 8); // layer, alternate group, volume, reserved
            for (const std::uint32_t m : { 0x10000u, 0u, 0u, 0u, 0x10000u, 0u, 0u, 0u, 0x40000000u })
                putBigEndian(tkhd, m, 4); // the identity matrix
            putBigEndian(tkhd, 0, 8);     // no width or height

            Bytes mdhd;
            putBigEndian(mdhd, 0, 8);
            putBigEndian(mdhd, kTimescale, 4);
            putBigEndian(mdhd, total, 4);
            putBigEndian(mdhd, 0x55c4, 2); // "und"
            putBigEndian(mdhd, 0, 2);

            Bytes hdlr;
            putBigEndian(hdlr, 0, 4);
            putBytes(hdlr, "text", 4);
            putBigEndian(hdlr, 0, 12);
            putBytes(hdlr, "Chapters", 9); // with its terminator

            Bytes dref;
            putBigEndian(dref, 1, 4);
            dref = join({ dref, fullBox("url ", 0, 1, {}) }); // in this file

            Bytes stsd;
            putBigEndian(stsd, 1, 4);
            stsd = join({ stsd, tx3g() });

            Bytes stts;
            putBigEndian(stts, durations.size(), 4);
            for (const auto d : durations)
            {
                putBigEndian(stts, 1, 4);
                putBigEndian(stts, d, 4);
            }

            Bytes stsc;
            putBigEndian(stsc, 1, 4);
            putBigEndian(stsc, 1, 4);
            putBigEndian(stsc, samples.size(), 4);
            putBigEndian(stsc, 1, 4);

            Bytes stsz;
            putBigEndian(stsz, 0, 4);
            putBigEndian(stsz, samples.size(), 4);
            for (const auto& s : samples)
                putBigEndian(stsz, s.size(), 4);

            Bytes stco;
            putBigEndian(stco, 1, 4);
            putBigEndian(stco, dataOffset, 4);

            const auto stbl = box("stbl", join({ fullBox("stsd", 0, 0, stsd), fullBox("stts", 0, 0, stts),
                                                 fullBox("stsc", 0, 0, stsc), fullBox("stsz", 0, 0, stsz),
                                                 fullBox("stco", 0, 0, stco) }));
            const auto minf = box("minf", join({ fullBox("nmhd", 0, 0, {}), box("dinf", fullBox("dref", 0, 0, dref)), stbl }));
            const auto mdia = box("mdia", join({ fullBox("mdhd", 0, 0, mdhd), fullBox("hdlr", 0, 0, hdlr), minf }));
            return box("trak", join({ fullBox("tkhd", 0, 2, tkhd), mdia })); // in the movie, not enabled
        }

        /** @p trak (a copy) with a tref pointing to @p chapterTrack put after
            its tkhd. */
        inline std::optional<Bytes> withChapterReference(const Bytes& trak, std::uint32_t chapterTrack)
        {
            const auto children = boxesIn(trak, 8, trak.size());
            if (! children || trak.size() < 8 || bigEndian(trak.data(), 4) == 1)
                return std::nullopt;
            Bytes chap;
            putBigEndian(chap, chapterTrack, 4);
            const auto tref = box("tref", box("chap", chap));

            Bytes body;
            for (const auto& child : *children)
            {
                if (is(child, "tref"))
                    continue; // replaced
                const auto part = slice(trak, child.start, child.end);
                body.insert(body.end(), part.begin(), part.end());
                if (is(child, "tkhd"))
                    body.insert(body.end(), tref.begin(), tref.end());
            }
            return box("trak", body);
        }
    }

    /** @p file, a whole MP4, with its tags and chapters replaced by @p tags'
        (a file without them loses its old ones). Nothing if it isn't an MP4
        this can rebuild: one moov, holding an mvhd and a sound track, and
        no chapter track of its own already. */
    inline std::optional<std::vector<std::uint8_t>> rewrite(const std::vector<std::uint8_t>& file, const Tags& tags)
    {
        using namespace detail;
        const auto top = boxesIn(file, 0, file.size());
        if (! top)
            return std::nullopt;

        const Found* moov = nullptr;
        for (const auto& b : *top)
            if (is(b, "moov"))
            {
                if (moov != nullptr)
                    return std::nullopt;
                moov = &b;
            }
        if (moov == nullptr || moov->body != moov->start + 8)
            return std::nullopt;
        const auto children = boxesIn(file, moov->body, moov->end);
        if (! children)
            return std::nullopt;

        // What the chapters need: the movie's length and timescale, the
        // next free track ID, and the sound track to point to them.
        std::uint32_t timescale = 0, nextTrackId = 0;
        std::uint64_t duration  = 0;
        const Found*  sound     = nullptr;
        for (const auto& c : *children)
        {
            if (is(c, "mvhd"))
            {
                const bool v1 = file[c.body] == 1;
                if (c.body + (v1 ? 112u : 100u) > c.end)
                    return std::nullopt;
                timescale   = (std::uint32_t) bigEndian(file.data() + c.body + (v1 ? 20 : 12), 4);
                duration    = bigEndian(file.data() + c.body + (v1 ? 24 : 16), v1 ? 8 : 4);
                nextTrackId = (std::uint32_t) bigEndian(file.data() + c.body + (v1 ? 108 : 96), 4);
            }
            else if (is(c, "trak"))
            {
                const auto handler = handlerOf(file, c);
                if (handler == "text")
                    return std::nullopt; // chapters of its own already
                if (handler == "soun" && sound == nullptr)
                    sound = &c;
            }
        }
        if (timescale == 0 || sound == nullptr)
            return std::nullopt;

        // The chapters a chapter track can play: in order, inside the audio,
        // and the first from the start, since the track covers all of it.
        const double endSeconds = (double) duration / (double) timescale;
        std::vector<Chapter> chapters;
        for (auto chapter : tags.chapters)
            if (chapter.startSeconds < endSeconds - 1.0e-3)
                chapters.push_back(chapter);
        std::stable_sort(chapters.begin(), chapters.end(),
                         [](const Chapter& a, const Chapter& b) { return a.startSeconds < b.startSeconds; });
        chapters.erase(std::unique(chapters.begin(), chapters.end(),
                                   [](const Chapter& a, const Chapter& b) { return b.startSeconds - a.startSeconds < 1.0e-3; }),
                       chapters.end());
        if (! chapters.empty())
            chapters.front().startSeconds = 0.0;
        const bool          withChapters = ! chapters.empty();
        const std::uint32_t chapterTrack = std::max<std::uint32_t>(nextTrackId, 2);

        // Built twice: once to learn the moov's size, which says where the
        // chapter titles will be, then with that.
        const std::uint64_t moovSize = moov->end - moov->start;
        std::vector<Bytes>  samples;
        const auto build = [&](std::uint64_t chapterData) -> std::optional<Bytes>
        {
            Bytes body;
            bool  haveUdta = false;
            const auto udta = [&](const Found* old) -> std::optional<Bytes>
            {
                Bytes inner;
                if (old != nullptr)
                {
                    const auto kept = boxesIn(file, old->body, old->end);
                    if (! kept)
                        return std::nullopt;
                    for (const auto& k : *kept)
                        if (! is(k, "meta") && ! is(k, "chpl"))
                        {
                            const auto part = slice(file, k.start, k.end);
                            inner.insert(inner.end(), part.begin(), part.end());
                        }
                }
                const auto ours = withChapters ? join({ meta(tags), chpl(chapters) }) : meta(tags);
                inner.insert(inner.begin(), ours.begin(), ours.end());
                return box("udta", inner);
            };

            for (const auto& c : *children)
            {
                auto part = slice(file, c.start, c.end);
                if (is(c, "mvhd") && withChapters)
                    setBigEndian(part, (std::size_t) ((c.body - c.start) + (file[c.body] == 1 ? 108 : 96)), chapterTrack + 1, 4);
                else if (is(c, "trak") && &c == sound && withChapters)
                {
                    auto referenced = withChapterReference(part, chapterTrack);
                    if (! referenced)
                        return std::nullopt;
                    part = std::move(*referenced);
                }
                else if (is(c, "udta"))
                {
                    auto rebuilt = udta(&c);
                    if (! rebuilt)
                        return std::nullopt;
                    part     = std::move(*rebuilt);
                    haveUdta = true;
                }
                body.insert(body.end(), part.begin(), part.end());
            }
            if (withChapters)
            {
                const auto trak = chapterTrak(chapters, endSeconds, chapterTrack, timescale, chapterData, samples);
                body.insert(body.end(), trak.begin(), trak.end());
            }
            if (! haveUdta)
            {
                auto rebuilt = udta(nullptr);
                body.insert(body.end(), rebuilt->begin(), rebuilt->end());
            }
            return box("moov", body);
        };

        const auto first = build(0);
        if (! first)
            return std::nullopt;
        const std::uint64_t newSize     = first->size();
        const std::int64_t  delta       = (std::int64_t) newSize - (std::int64_t) moovSize;
        const std::uint64_t tail        = file.size() - moov->end;
        const std::uint64_t chapterData = moov->start + newSize + tail + 8; // past the mdat's header
        if (withChapters && chapterData > 0xffffffffu)
            return std::nullopt;

        auto rebuilt = build(chapterData);
        if (! rebuilt || rebuilt->size() != newSize)
            return std::nullopt;

        // What was after the old moov is now later by delta.
        if (delta != 0)
        {
            const auto moved = boxesIn(*rebuilt, 8, rebuilt->size());
            if (! moved)
                return std::nullopt;
            for (const auto& c : *moved)
                if (is(c, "trak") && ! (withChapters && trackIdOf(*rebuilt, c) == chapterTrack))
                {
                    auto part = slice(*rebuilt, c.start, c.end);
                    if (! shiftChunkOffsets(part, moov->end, delta))
                        return std::nullopt;
                    std::copy(part.begin(), part.end(), rebuilt->begin() + (std::ptrdiff_t) c.start);
                }
        }

        Bytes out(file.begin(), file.begin() + (std::ptrdiff_t) moov->start);
        out.insert(out.end(), rebuilt->begin(), rebuilt->end());
        out.insert(out.end(), file.begin() + (std::ptrdiff_t) moov->end, file.end());
        if (withChapters)
        {
            Bytes data;
            for (const auto& s : samples)
                data.insert(data.end(), s.begin(), s.end());
            const auto mdat = box("mdat", data);
            out.insert(out.end(), mdat.begin(), mdat.end());
        }
        return out;
    }
}

} // namespace soundsplice::engine
