#include "media/media_probe.h"

#include <filesystem>

#if defined(RONA_HAVE_FFMPEG)
extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/pixdesc.h>
}
#endif

namespace rona::media {

FootageInfo probeFootage(const std::string& path) {
    FootageInfo info;
    if (path.empty()) {
        info.error = "empty path";
        return info;
    }
    std::error_code ec;
    const auto size = std::filesystem::file_size(std::filesystem::u8path(path), ec);
    if (!ec) info.sizeBytes = static_cast<uint64_t>(size);

#if defined(RONA_HAVE_FFMPEG)
    AVFormatContext* format = nullptr;
    if (avformat_open_input(&format, path.c_str(), nullptr, nullptr) < 0 || !format) {
        info.error = "cannot open media";
        return info;
    }
    if (avformat_find_stream_info(format, nullptr) < 0) {
        avformat_close_input(&format);
        info.error = "cannot read stream info";
        return info;
    }

    const int videoIndex = av_find_best_stream(format, AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
    const int audioIndex = av_find_best_stream(format, AVMEDIA_TYPE_AUDIO, -1, -1, nullptr, 0);
    if (videoIndex >= 0) {
        AVStream* stream = format->streams[videoIndex];
        const AVCodecParameters* par = stream->codecpar;
        info.hasVideo = true;
        info.codec = avcodec_get_name(par->codec_id);
        info.width = par->width;
        info.height = par->height;
        const enum AVPixelFormat pix = static_cast<enum AVPixelFormat>(par->format);
        if (const AVPixFmtDescriptor* desc = av_pix_fmt_desc_get(pix)) {
            info.pixelFormat = desc->name ? desc->name : "";
            info.hasAlpha = (desc->flags & AV_PIX_FMT_FLAG_ALPHA) != 0;
        }
        AVRational rate = av_guess_frame_rate(format, stream, nullptr);
        if (rate.den <= 0 || rate.num <= 0) rate = stream->avg_frame_rate;
        if (rate.den > 0) info.fps = av_q2d(rate);
        if (info.fps <= 0.0 || info.fps > 240.0) info.fps = 0.0;
    }
    if (audioIndex >= 0) {
        AVStream* stream = format->streams[audioIndex];
        const AVCodecParameters* par = stream->codecpar;
        info.hasAudio = true;
        info.audioCodec = avcodec_get_name(par->codec_id);
        info.sampleRate = par->sample_rate;
        info.channels = par->ch_layout.nb_channels;
    }
    if (!info.hasVideo && !info.hasAudio) {
        avformat_close_input(&format);
        info.error = "no audio/video stream";
        return info;
    }
    info.durationSecs = format->duration != AV_NOPTS_VALUE
                            ? static_cast<double>(format->duration) / static_cast<double>(AV_TIME_BASE)
                            : 0.0;
    info.bitrate = format->bit_rate;
    if (info.bitrate <= 0 && info.durationSecs > 0.0 && info.sizeBytes > 0) {
        info.bitrate = static_cast<int64_t>(static_cast<double>(info.sizeBytes) * 8.0 /
                                            info.durationSecs);
    }
    avformat_close_input(&format);
    info.ok = true;
    return info;
#else
    info.error = "FFmpeg support not built";
    return info;
#endif
}

} // namespace rona::media
