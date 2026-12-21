#pragma once

#include <cstdint>
#include <cstdlib>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace soundsplice::engine::adm::xml
{
/**
    Just enough XML to read an ADM file's axml chunk (ITU-R BS.2076, as
    BS.2088 carries it), JUCE-free like the rest of engine/Adm.h: elements,
    their attributes and text, the five named entities and numeric ones,
    comments, CDATA, processing instructions and a DOCTYPE skipped. A name's
    namespace prefix is dropped (adm:audioObject is audioObject), since
    tools write ADM with and without one. Not a validating parser: what
    isn't well formed enough to read is nothing.
*/
struct Element
{
    std::string                                      name;
    std::vector<std::pair<std::string, std::string>> attributes;
    std::string                                      text; // its own text, entities decoded, not its children's
    std::vector<Element>                             children;

    /** Attribute @p key (its prefix dropped too), or null. */
    const std::string* attribute(const std::string& key) const
    {
        for (const auto& [k, v] : attributes)
            if (k == key)
                return &v;
        return nullptr;
    }

    /** The first child called @p child, or null. */
    const Element* first(const std::string& child) const
    {
        for (const auto& c : children)
            if (c.name == child)
                return &c;
        return nullptr;
    }

    /** Every child called @p child. */
    std::vector<const Element*> all(const std::string& child) const
    {
        std::vector<const Element*> found;
        for (const auto& c : children)
            if (c.name == child)
                found.push_back(&c);
        return found;
    }

    /** Calls @p each on this element and every one under it, depth first. */
    template <typename Each>
    void visit(Each&& each) const
    {
        each(*this);
        for (const auto& c : children)
            c.visit(each);
    }

    /** Its text with the space either side trimmed. */
    std::string trimmed() const
    {
        const auto from = text.find_first_not_of(" \t\r\n");
        if (from == std::string::npos)
            return {};
        return text.substr(from, text.find_last_not_of(" \t\r\n") - from + 1);
    }
};

namespace detail
{
    inline std::string localName(const std::string& name)
    {
        const auto colon = name.rfind(':');
        return colon == std::string::npos ? name : name.substr(colon + 1);
    }

    inline void appendUtf8(std::string& out, std::uint32_t code)
    {
        if (code < 0x80)
            out += (char) code;
        else if (code < 0x800)
        {
            out += (char) (0xc0 | (code >> 6));
            out += (char) (0x80 | (code & 0x3f));
        }
        else if (code < 0x10000)
        {
            out += (char) (0xe0 | (code >> 12));
            out += (char) (0x80 | ((code >> 6) & 0x3f));
            out += (char) (0x80 | (code & 0x3f));
        }
        else
        {
            out += (char) (0xf0 | (code >> 18));
            out += (char) (0x80 | ((code >> 12) & 0x3f));
            out += (char) (0x80 | ((code >> 6) & 0x3f));
            out += (char) (0x80 | (code & 0x3f));
        }
    }

    /** @p raw with its entities decoded; one it doesn't know is kept as it is. */
    inline std::string decoded(const std::string& raw)
    {
        std::string out;
        for (std::size_t i = 0; i < raw.size(); ++i)
        {
            if (raw[i] != '&')
            {
                out += raw[i];
                continue;
            }
            const auto end = raw.find(';', i);
            if (end == std::string::npos || end - i > 12)
            {
                out += raw[i];
                continue;
            }
            const auto name = raw.substr(i + 1, end - i - 1);
            if (name == "amp") out += '&';
            else if (name == "lt") out += '<';
            else if (name == "gt") out += '>';
            else if (name == "quot") out += '"';
            else if (name == "apos") out += '\'';
            else if (name.size() > 1 && name[0] == '#')
            {
                const bool  hex  = name[1] == 'x' || name[1] == 'X';
                char*       stop = nullptr;
                const auto  code = std::strtoul(name.c_str() + (hex ? 2 : 1), &stop, hex ? 16 : 10);
                if (stop == nullptr || *stop != '\0')
                {
                    out += raw.substr(i, end - i + 1);
                    i = end;
                    continue;
                }
                appendUtf8(out, (std::uint32_t) code);
            }
            else
            {
                out += raw.substr(i, end - i + 1);
            }
            i = end;
        }
        return out;
    }

    struct Reader
    {
        const std::string& s;
        std::size_t        at = 0;

        bool startsWith(const char* text) const { return s.compare(at, std::char_traits<char>::length(text), text) == 0; }

        bool skipPast(const char* text)
        {
            const auto found = s.find(text, at);
            if (found == std::string::npos)
                return false;
            at = found + std::char_traits<char>::length(text);
            return true;
        }

        void skipSpace()
        {
            while (at < s.size() && (s[at] == ' ' || s[at] == '\t' || s[at] == '\r' || s[at] == '\n'))
                ++at;
        }

        std::string name()
        {
            const auto from = at;
            while (at < s.size() && s[at] != ' ' && s[at] != '\t' && s[at] != '\r' && s[at] != '\n' && s[at] != '>'
                   && s[at] != '/' && s[at] != '=')
                ++at;
            return s.substr(from, at - from);
        }

        /** Skips what isn't an element: comments, processing instructions, a
            DOCTYPE. False if one runs off the end. */
        bool skipMarkup()
        {
            for (;;)
            {
                skipSpace();
                if (startsWith("<!--"))
                {
                    if (! skipPast("-->"))
                        return false;
                }
                else if (startsWith("<?"))
                {
                    if (! skipPast("?>"))
                        return false;
                }
                else if (startsWith("<!DOCTYPE") || startsWith("<!doctype"))
                {
                    if (! skipPast(">"))
                        return false;
                }
                else
                    return true;
            }
        }

        /** The element starting at '<', and everything in it. */
        std::optional<Element> element(int depth)
        {
            if (depth > 64 || at >= s.size() || s[at] != '<')
                return std::nullopt;
            ++at;
            Element e;
            e.name = localName(name());
            if (e.name.empty())
                return std::nullopt;

            for (;;)
            {
                skipSpace();
                if (at >= s.size())
                    return std::nullopt;
                if (s[at] == '/')
                {
                    if (at + 1 >= s.size() || s[at + 1] != '>')
                        return std::nullopt;
                    at += 2;
                    return e; // <empty/>
                }
                if (s[at] == '>')
                {
                    ++at;
                    break;
                }
                const auto key = localName(name());
                skipSpace();
                if (key.empty() || at >= s.size() || s[at] != '=')
                    return std::nullopt;
                ++at;
                skipSpace();
                if (at >= s.size() || (s[at] != '"' && s[at] != '\''))
                    return std::nullopt;
                const char quote = s[at++];
                const auto close = s.find(quote, at);
                if (close == std::string::npos)
                    return std::nullopt;
                e.attributes.emplace_back(key, decoded(s.substr(at, close - at)));
                at = close + 1;
            }

            // Its content, to its closing tag.
            for (;;)
            {
                if (at >= s.size())
                    return std::nullopt;
                if (s[at] != '<')
                {
                    const auto next = s.find('<', at);
                    if (next == std::string::npos)
                        return std::nullopt;
                    e.text += decoded(s.substr(at, next - at));
                    at = next;
                    continue;
                }
                if (startsWith("</"))
                {
                    at += 2;
                    const auto closing = localName(name());
                    skipSpace();
                    if (closing != e.name || at >= s.size() || s[at] != '>')
                        return std::nullopt;
                    ++at;
                    return e;
                }
                if (startsWith("<![CDATA["))
                {
                    at += 9;
                    const auto end = s.find("]]>", at);
                    if (end == std::string::npos)
                        return std::nullopt;
                    e.text += s.substr(at, end - at);
                    at = end + 3;
                    continue;
                }
                if (startsWith("<!--") || startsWith("<?"))
                {
                    if (! skipPast(startsWith("<!--") ? "-->" : "?>"))
                        return std::nullopt;
                    continue;
                }
                auto child = element(depth + 1);
                if (! child)
                    return std::nullopt;
                e.children.push_back(std::move(*child));
            }
        }
    };
}

/** The document @p text is, by its root element; nothing if it isn't one. */
inline std::optional<Element> parse(const std::string& text)
{
    detail::Reader reader { text };
    if (reader.startsWith("\xef\xbb\xbf"))
        reader.at = 3; // a byte-order mark
    if (! reader.skipMarkup())
        return std::nullopt;
    return reader.element(0);
}

} // namespace soundsplice::engine::adm::xml
