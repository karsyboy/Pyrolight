#pragma once

#include "splitlayout.h"
#include "settings/streamingpreferences.h"

namespace SplitScreen {

// Calculate the resolution and video budget once for the whole window. The
// two independently selected codecs do not change that shared budget.
struct VideoSettings {
    int width;
    int height;
    int fps;
    int codec;
    int combinedKbps;
    bool automatic;
    int sideWidth;
    int sideHeight;
};

inline VideoSettings videoSettings(const QVariantMap& values, Layout layout,
                                   int width = 0, int height = 0, int fps = 0, int bitrate = 0)
{
    VideoSettings result{};
    result.width = width > 0 ? width : values.value("width").toInt();
    result.height = height > 0 ? height : values.value("height").toInt();
    result.fps = fps > 0 ? fps : values.value("fps").toInt();
    result.codec = values.value("videocfg").toInt();
    result.automatic = bitrate == 0 && values.value("autoadjustbitrate").toBool();
    if (bitrate > 0) {
        result.combinedKbps = bitrate;
    }
    else if (result.automatic) {
        result.combinedKbps = StreamingPreferences::getDefaultBitrate(
            result.width, result.height, result.fps, values.value("yuv444").toBool(), result.codec, false);
    }
    else {
        result.combinedKbps = values.value("bitrate").toInt();
    }
    result.combinedKbps = std::max(2, result.combinedKbps);
    sideStreamSize(layout, result.width, result.height, result.sideWidth, result.sideHeight);
    return result;
}

} // namespace SplitScreen
