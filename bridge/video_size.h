#pragma once

#include <cstdlib>
#include <cstring>

struct VideoSize {
    unsigned width, height;
};

inline VideoSize bridgeVideoSize(VideoSize legacy)
{
    const char *profile = std::getenv("SNAPCAM_RESOLUTION");
    if (profile && std::strcmp(profile, "1080p") == 0)
        return {1920, 1080};
    if (profile && std::strcmp(profile, "720p") == 0)
        return {1280, 720};
    return legacy;
}
