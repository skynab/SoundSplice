#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "engine/Adm.h"
#include "engine/AdmXml.h"

namespace soundsplice::engine::adm
{
/**
    Reading an ADM file (ITU-R BS.2076, carried as BS.2088 has it): what
    each of its channels is, from its chna and its axml together. A chna
    track names a track format (or, as BS.2076-2 allows, a channel format);
    one of BS.2094's common definitions is known without the file defining
    it, and any other is followed through the axml - track format to stream
    format to channel format - to what that channel format says: a speaker,
    by its label or where it is; an ambisonic component, by its order and
    degree; or an object, with where it is over time.

    JUCE-free, on text, as engine/Adm.h is.
*/

/** What one of a file's channels is. */
struct Meaning
{
    enum class Kind
    {
        Unknown,
        Speaker,   // bit: its WAV channel-mask bit
        Ambisonic, // acn, and whether it's SN3D as AmbiX is
        Object     // object: which of Reading::objects
    };

    Kind kind   = Kind::Unknown;
    int  bit    = -1;
    int  acn    = -1;
    bool sn3d   = true;
    int  object = -1;

    bool operator==(const Meaning&) const = default;
};

/** A file's channels as its ADM says, and its objects: each one's channels
    in the file (objectChannels), in the order of its channels' positions
    (objects[o].channels). */
struct Reading
{
    std::vector<Meaning>          channels;
    std::vector<Object>           objects;
    std::vector<std::vector<int>> objectChannels;
};

namespace detail
{
    inline std::string upper(std::string text)
    {
        for (auto& c : text)
            c = (char) std::toupper((unsigned char) c);
        return text;
    }

    /** The number in an ID such as ac_00010003 or AT_00031001_01. */
    inline std::optional<std::uint32_t> idNumber(const std::string& id)
    {
        if (id.size() < 11 || id[2] != '_')
            return std::nullopt;
        char*      end   = nullptr;
        const auto digits = id.substr(3, 8);
        const auto value  = std::strtoul(digits.c_str(), &end, 16);
        if (end == nullptr || *end != '\0')
            return std::nullopt;
        return (std::uint32_t) value;
    }

    /** A time as ADM writes one: hh:mm:ss.zzzzz, or hh:mm:ss.nnnnnSdddd (a
        fraction nnnnn over dddd). Nothing for anything else. */
    inline std::optional<double> parseTime(const std::string& text)
    {
        const auto first = text.find(':');
        const auto second = first == std::string::npos ? std::string::npos : text.find(':', first + 1);
        if (second == std::string::npos)
            return std::nullopt;
        const double hours   = std::atof(text.substr(0, first).c_str());
        const double minutes = std::atof(text.substr(first + 1, second - first - 1).c_str());
        auto         rest    = text.substr(second + 1);
        double       seconds = 0.0;
        if (const auto s = rest.find_first_of("Ss"); s != std::string::npos)
        {
            const auto dot = rest.find('.');
            if (dot == std::string::npos || dot > s)
                return std::nullopt;
            const double whole = std::atof(rest.substr(0, dot).c_str());
            const double part  = std::atof(rest.substr(dot + 1, s - dot - 1).c_str());
            const double over  = std::atof(rest.substr(s + 1).c_str());
            if (! (over > 0.0))
                return std::nullopt;
            seconds = whole + part / over;
        }
        else
            seconds = std::atof(rest.c_str());
        return hours * 3600.0 + minutes * 60.0 + seconds;
    }

    /** The WAV channel-mask bit an ITU-R BS.2051 speaker label is (M+030,
        or urn:itu:bs:2051:0:speaker:M+030), or one of a few names no one
        reads two ways; -1 for any other. */
    inline int labelBit(std::string label)
    {
        if (const auto colon = label.rfind(':'); colon != std::string::npos)
            label = label.substr(colon + 1);
        label = upper(label);
        static const std::pair<const char*, int> labels[] {
            { "M+030", 0 }, { "M-030", 1 }, { "M+000", 2 }, { "LFE", 3 }, { "LFE1", 3 }, { "LFEL", 3 },
            { "M+110", 4 }, { "M-110", 5 }, { "M+135", 4 }, { "M-135", 5 }, { "M+022", 6 }, { "M-022", 7 },
            { "M+180", 8 }, { "M+090", 9 }, { "M-090", 10 }, { "T+000", 11 }, { "U+030", 12 }, { "U+000", 13 },
            { "U-030", 14 }, { "U+110", 15 }, { "U+180", 16 }, { "U-110", 17 }, { "U+135", 15 }, { "U-135", 17 },
            { "M+045", 0 }, { "M-045", 1 }, { "L", 0 }, { "R", 1 }, { "C", 2 },
        };
        for (const auto& [name, bit] : labels)
            if (label == name)
                return bit;
        return -1;
    }

    /** The WAV channel-mask bit of the speaker nearest to @p azimuth degrees
        (ADM's: positive to the left) and @p elevation up, within 25 degrees;
        -1 if there's none that near. */
    inline int nearestBit(double azimuth, double elevation)
    {
        struct Place
        {
            int    bit;
            double azimuth, elevation;
        };
        static const Place places[] {
            { 0, 30, 0 },    { 1, -30, 0 },   { 2, 0, 0 },     { 4, 110, 0 },  { 5, -110, 0 },  { 4, 135, 0 },
            { 5, -135, 0 },  { 6, 22.5, 0 },  { 7, -22.5, 0 }, { 8, 180, 0 },  { 9, 90, 0 },    { 10, -90, 0 },
            { 11, 0, 90 },   { 12, 30, 30 },  { 13, 0, 30 },   { 14, -30, 30 }, { 15, 110, 30 }, { 16, 180, 30 },
            { 17, -110, 30 }, { 0, 45, 0 },   { 1, -45, 0 },
        };
        constexpr double toRadians = 3.14159265358979323846 / 180.0;
        const auto       unit      = [](double az, double el)
        {
            return std::array<double, 3> { std::cos(el * toRadians) * std::cos(az * toRadians),
                                           std::cos(el * toRadians) * std::sin(az * toRadians), std::sin(el * toRadians) };
        };
        const auto at   = unit(azimuth, elevation);
        int        best = -1;
        double     near = std::cos(25.0 * toRadians);
        for (const auto& place : places)
        {
            const auto p   = unit(place.azimuth, place.elevation);
            const double c = at[0] * p[0] + at[1] * p[1] + at[2] * p[2];
            if (c > near)
            {
                near = c;
                best = place.bit;
            }
        }
        return best;
    }

    /** An audioBlockFormat's position: polar, or cartesian (X right, Y
        ahead, Z up) turned into it. */
    inline ObjectBlock blockOf(const xml::Element& block)
    {
        ObjectBlock out;
        if (const auto* rtime = block.attribute("rtime"))
            out.start = parseTime(*rtime).value_or(0.0);
        if (const auto* duration = block.attribute("duration"))
            out.duration = parseTime(*duration).value_or(0.0);

        const auto* cartesian = block.first("cartesian");
        const bool  xyz       = cartesian != nullptr && cartesian->trimmed() == "1";
        double      x = 0.0, y = 1.0, z = 0.0;
        for (const auto* position : block.all("position"))
        {
            const auto* coordinate = position->attribute("coordinate");
            if (coordinate == nullptr)
                continue;
            const double value = std::atof(position->trimmed().c_str());
            const auto   which = upper(*coordinate);
            if (which == "AZIMUTH") out.azimuth = value;
            else if (which == "ELEVATION") out.elevation = value;
            else if (which == "DISTANCE") out.distance = value;
            else if (which == "X") x = value;
            else if (which == "Y") y = value;
            else if (which == "Z") z = value;
        }
        if (xyz)
        {
            constexpr double toDegrees = 180.0 / 3.14159265358979323846;
            out.azimuth   = std::atan2(-x, y) * toDegrees;
            out.elevation = std::atan2(z, std::hypot(x, y)) * toDegrees;
            out.distance  = (std::min)(1.0, std::sqrt(x * x + y * y + z * z));
        }
        return out;
    }
}

/**
    What each of @p channels channels is, as @p tracks (the file's chna)
    and @p axmlText (its axml, which may be empty if it has none) say.
    Nothing if the chna doesn't give each channel a track. A channel whose
    track leads nowhere it can follow is Unknown.
*/
inline std::optional<Reading> read(const std::vector<Track>& tracks, const std::string& axmlText, int channels)
{
    if (channels <= 0)
        return std::nullopt;
    std::vector<const Track*> byIndex((std::size_t) channels, nullptr);
    for (const auto& track : tracks)
        if (track.index >= 1 && track.index <= channels && byIndex[(std::size_t) track.index - 1] == nullptr)
            byIndex[(std::size_t) track.index - 1] = &track;
    for (const auto* track : byIndex)
        if (track == nullptr)
            return std::nullopt;

    // Every element with an ID, by it in lower case.
    const auto document = axmlText.empty() ? std::nullopt : xml::parse(axmlText);
    std::map<std::string, const xml::Element*> trackFormats, streamFormats, channelFormats, trackUids;
    std::vector<const xml::Element*>           objects, packs;
    if (document)
        document->visit([&](const xml::Element& e)
        {
            const auto keep = [&e](std::map<std::string, const xml::Element*>& into, const char* key)
            {
                if (const auto* id = e.attribute(key))
                    into[detail::lower(*id)] = &e;
            };
            if (e.name == "audioTrackFormat") keep(trackFormats, "audioTrackFormatID");
            else if (e.name == "audioStreamFormat") keep(streamFormats, "audioStreamFormatID");
            else if (e.name == "audioChannelFormat") keep(channelFormats, "audioChannelFormatID");
            else if (e.name == "audioTrackUID") keep(trackUids, "UID");
            else if (e.name == "audioObject") objects.push_back(&e);
            else if (e.name == "audioPackFormat") packs.push_back(&e);
        });

    const auto refOf = [](const xml::Element* e, const char* child) -> std::string
    {
        const auto* ref = e != nullptr ? e->first(child) : nullptr;
        return ref != nullptr ? detail::lower(ref->trimmed()) : std::string();
    };

    // A track's channel format: through the axml's track and stream formats,
    // or a common definition's own (AT_00010003_01 is AC_00010003's).
    const auto channelFormatOf = [&](const Track& track) -> std::string
    {
        const auto& ref = track.trackFormat;
        if (ref.compare(0, 3, "ac_") == 0)
            return ref.substr(0, 11);
        if (ref.compare(0, 3, "at_") != 0)
            return {};
        if (const auto tf = trackFormats.find(ref); tf != trackFormats.end())
        {
            const auto stream = streamFormats.find(refOf(tf->second, "audioStreamFormatIDRef"));
            if (stream != streamFormats.end())
                if (auto channel = refOf(stream->second, "audioChannelFormatIDRef"); ! channel.empty())
                    return channel;
        }
        if (const auto uid = trackUids.find(track.uid); uid != trackUids.end())
            if (auto channel = refOf(uid->second, "audioChannelFormatIDRef"); ! channel.empty())
                return channel;
        return ref.size() >= 11 ? "ac_" + ref.substr(3, 8) : std::string();
    };

    // A pack's normalisation, for HOA that says it there rather than in each block.
    const auto packNormalisation = [&](const std::string& channelFormat) -> std::string
    {
        for (const auto* pack : packs)
            for (const auto* ref : pack->all("audioChannelFormatIDRef"))
                if (detail::lower(ref->trimmed()) == channelFormat)
                    if (const auto* n = pack->first("normalization"))
                        return detail::upper(n->trimmed());
        return {};
    };

    Reading reading;
    reading.channels.resize((std::size_t) channels);
    std::map<std::string, int> objectOfChannelFormat; // an object channel's own object, failing an audioObject

    for (int i = 0; i < channels; ++i)
    {
        auto&      meaning = reading.channels[(std::size_t) i];
        const auto id      = channelFormatOf(*byIndex[(std::size_t) i]);
        const auto defined = channelFormats.find(id);

        if (defined == channelFormats.end())
        {
            // A common definition: BS.2094's speakers, or its AmbiX - SN3D,
            // in ACN order from 0x0001 - or N3D from 0x0101.
            const auto number = detail::idNumber(id);
            if (! number)
                continue;
            const auto type = *number >> 16, suffix = *number & 0xffff;
            if (type == 0x0001 && suffix < 0x1000)
            {
                if (const int bit = detail::bitFor(suffix); bit >= 0)
                    meaning = { Meaning::Kind::Speaker, bit };
            }
            else if (type == 0x0004 && suffix >= 0x0001 && suffix < 0x0100)
                meaning = { Meaning::Kind::Ambisonic, -1, (int) suffix - 1, true };
            else if (type == 0x0004 && suffix >= 0x0101 && suffix < 0x0200)
                meaning = { Meaning::Kind::Ambisonic, -1, (int) suffix - 0x0101, false };
            continue;
        }

        const auto& format = *defined->second;
        auto        type   = format.attribute("typeDefinition") != nullptr ? detail::upper(*format.attribute("typeDefinition")) : "";
        if (type.empty() && format.attribute("typeLabel") != nullptr)
        {
            const auto label = *format.attribute("typeLabel");
            type = label == "0001" ? "DIRECTSPEAKERS" : label == "0003" ? "OBJECTS" : label == "0004" ? "HOA" : "";
        }
        const auto blocks = format.all("audioBlockFormat");

        if (type == "DIRECTSPEAKERS")
        {
            int bit = -1;
            if (! blocks.empty())
            {
                for (const auto* label : blocks.front()->all("speakerLabel"))
                    if (bit < 0)
                        bit = detail::labelBit(label->trimmed());
                if (bit < 0)
                {
                    const auto place = detail::blockOf(*blocks.front());
                    bit              = detail::nearestBit(place.azimuth, place.elevation);
                }
            }
            // An LFE says so by its low-pass, whatever its label.
            if (const auto* frequency = format.first("frequency"))
                if (const auto* kind = frequency->attribute("typeDefinition"); kind != nullptr && detail::upper(*kind) == "LOWPASS")
                    bit = 3;
            if (bit >= 0)
                meaning = { Meaning::Kind::Speaker, bit };
        }
        else if (type == "HOA" && ! blocks.empty())
        {
            const auto* order  = blocks.front()->first("order");
            const auto* degree = blocks.front()->first("degree");
            if (order != nullptr && degree != nullptr)
            {
                const int n = std::atoi(order->trimmed().c_str());
                const int m = std::atoi(degree->trimmed().c_str());
                auto      normalisation = blocks.front()->first("normalization") != nullptr
                                              ? detail::upper(blocks.front()->first("normalization")->trimmed())
                                              : packNormalisation(id);
                if (n >= 0 && std::abs(m) <= n)
                    meaning = { Meaning::Kind::Ambisonic, -1, n * (n + 1) + m, normalisation.empty() || normalisation == "SN3D" };
            }
        }
        else if (type == "OBJECTS")
        {
            // Its object: the audioObject that plays its track, or one of its own.
            const auto& uid    = byIndex[(std::size_t) i]->uid;
            int         object = -1;
            for (int o = 0; o < (int) objects.size() && object < 0; ++o)
                for (const auto* ref : objects[(std::size_t) o]->all("audioTrackUIDRef"))
                    if (detail::lower(ref->trimmed()) == uid)
                    {
                        const auto* name = objects[(std::size_t) o]->attribute("audioObjectName");
                        const auto  key  = "object:" + std::to_string(o);
                        auto        it   = objectOfChannelFormat.find(key);
                        if (it == objectOfChannelFormat.end())
                        {
                            it = objectOfChannelFormat.emplace(key, (int) reading.objects.size()).first;
                            reading.objects.push_back({ name != nullptr ? *name : std::string(), {} });
                            reading.objectChannels.emplace_back();
                        }
                        object = it->second;
                        break;
                    }
            if (object < 0)
            {
                const auto* name = format.attribute("audioChannelFormatName");
                object           = (int) reading.objects.size();
                reading.objects.push_back({ name != nullptr ? *name : std::string(), {} });
                reading.objectChannels.emplace_back();
            }

            std::vector<ObjectBlock> where;
            for (const auto* block : blocks)
                where.push_back(detail::blockOf(*block));
            reading.objects[(std::size_t) object].channels.push_back(std::move(where));
            reading.objectChannels[(std::size_t) object].push_back(i);
            meaning = { Meaning::Kind::Object, -1, -1, true, object };
        }
    }
    return reading;
}

/** What @p reading's channels are, as WAV's speakers in its order or as
    AmbiX: nothing for anything else - objects among them, a channel it
    couldn't tell, speakers out of WAV's order, N3D. */
inline std::optional<layouttags::Stated> statedBy(const Reading& reading)
{
    const int channels = (int) reading.channels.size();
    if (channels <= 0)
        return std::nullopt;

    const int order = layouttags::detail::ambisonicOrderOf(channels);
    bool      hoa   = order > 0;
    for (int i = 0; i < channels && hoa; ++i)
    {
        const auto& m = reading.channels[(std::size_t) i];
        hoa           = m.kind == Meaning::Kind::Ambisonic && m.sn3d && m.acn == i;
    }
    if (hoa)
        return layouttags::Stated { 0, order };

    std::uint32_t mask     = 0;
    int           previous = -1;
    for (const auto& m : reading.channels)
    {
        if (m.kind != Meaning::Kind::Speaker || m.bit <= previous || m.bit >= 18)
            return std::nullopt;
        mask |= 1u << m.bit;
        previous = m.bit;
    }
    return layouttags::Stated { mask, 0 };
}

/** The bed of @p reading - its speakers, apart from its objects - as WAV's
    channel mask, and which of the file's channels they are: what's left
    to play in place when the objects are taken out. A mask of 0 when the
    speakers aren't in WAV's order, or there are none. */
inline std::pair<std::uint32_t, std::vector<int>> bedOf(const Reading& reading)
{
    std::pair<std::uint32_t, std::vector<int>> bed { 0u, {} };
    int                                        previous = -1;
    bool                                       ordered  = true;
    for (int i = 0; i < (int) reading.channels.size(); ++i)
    {
        const auto& m = reading.channels[(std::size_t) i];
        if (m.kind != Meaning::Kind::Speaker)
            continue;
        ordered = ordered && m.bit > previous && m.bit < 18;
        previous = m.bit;
        bed.first |= m.bit >= 0 && m.bit < 18 ? 1u << m.bit : 0u;
        bed.second.push_back(i);
    }
    if (! ordered)
        bed.first = 0;
    return bed;
}

} // namespace soundsplice::engine::adm
