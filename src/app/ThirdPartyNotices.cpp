#include "ThirdPartyNotices.h"

#include <SoundSpliceNotices.h> // generated: cmake/notices.cmake

namespace soundsplice::notices
{
const Notices& thisBuild()
{
    static const Notices notices = []
    {
        // The one file it embeds, whatever name JUCE gave its symbol.
        int         size = 0;
        const auto* data = soundsplice_notices::getNamedResource(soundsplice_notices::namedResourceList[0], size);
        return parse(juce::String::fromUTF8(data, size));
    }();
    return notices;
}
} // namespace soundsplice::notices
