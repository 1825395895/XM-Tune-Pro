#pragma once

#include "PlaybackReadSource.h"
#include "../Content/ContentKey.h"
#include "../Utils/TimeCoordinate.h"
#include <map>
#include <mutex>

namespace OpenTune {

// Control/worker-side source registry. Audio callbacks borrow the immutable

class PlaybackSourcePublisher
{
public:
    void setPlaybackSampleRate(double sr);

    void publish(ContentKey key, PlaybackReadSource source);

    bool get(ContentKey key, PlaybackReadSource& out) const noexcept;
    bool tryObserve(ContentKey key, PlaybackReadSource& out) const {
        std::unique_lock<std::mutex> lock(mutex_,std::try_to_lock);
        if (!lock) return false;
        auto it = entries_.find(key);
        if (it != entries_.end()) out = it->second;
        return true;
    }
    void remove(ContentKey key);
    void clear();

private:
    // Preparation thread / offline export. Native identity and global origin
    // travel with the immutable result.
    static PlaybackPreparedDry prepareDry(const NativePcmSource& native, double targetSr);

    void prepareSourceDryLocked(PlaybackReadSource& source) const;

    mutable std::mutex mutex_;
    std::map<ContentKey, PlaybackReadSource> entries_;
    double playbackSampleRate_{TimeCoordinate::kRenderSampleRate};
};

} // namespace OpenTune
