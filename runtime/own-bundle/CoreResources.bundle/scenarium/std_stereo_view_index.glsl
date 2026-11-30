#pragma once

// CoreProject independently written engine header: std_stereo_view_index.glsl
#include <required.glsl>

#define SC_STEREO_MAINTENANCE_VERSION 1
#define SC_STEREO_VIEW_INDEX_LEFT 0
#define SC_STEREO_VIEW_INDEX_RIGHT 1

int sc_GetStereoViewIndex()
{
#if defined(sc_EnableInstancedClippedStereoRendering) || defined(sc_EnableMultiviewStereoRendering)
    return int(sc_StereoViewIndex);
#else
    return 0;
#endif
}
