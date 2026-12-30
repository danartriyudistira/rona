#include "media_receiver.h"

#include "stage_mapping/defaults.h"

#include <QImage>
#include <QFileInfo>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>

#if defined(RONA_STAGE_HAVE_FFMPEG)
extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/imgutils.h>
#include <libswscale/swscale.h>
}
#endif

namespace rona::stage {

#if defined(RONA_STAGE_HAVE_FFMPEG)
struct MediaReceiver::Impl {
    AVFormatContext* fmt = nullptr;
    AVCodecContext* dec = nullptr;
    AVPacket* pkt = nullptr;
    AVFrame* frame = nullptr;
    SwsContext* sws = nullptr;
    int stream = -1;
    int width = 0;
    int height = 0;
    uint64_t nextDueMs = 0;
    double frameIntervalMs = defaults::kDefaultImageIntervalMs;
    bool opened = false;
    bool failed = false;
};
#else
struct MediaReceiver::Impl {};
#endif

namespace {

std::string lowerExtension(const std::string& path) {
    const QFileInfo info(QString::fromStdString(path));
    return info.suffix().toLower().toStdString();
}

bool looksLikeImage(const std::string& path) {
    const std::string ext = lowerExtension(path);
    static const char* exts[] = {"png", "jpg", "jpeg", "bmp", "gif", "webp",
                                 "tga", "tif", "tiff", "ppm", "pgm", "pbm"};
    for (const char* e : exts)
        if (ext == e) return true;
    return false;
}

bool qImageToStageImage(const QImage& source, Image& out) {
    if (source.isNull()) return false;
    QImage rgba = source.convertToFormat(QImage::Format_RGBA8888);
    if (rgba.isNull()) return false;
    out.width = rgba.width();
    out.height = rgba.height();
    out.rgba.resize(static_cast<size_t>(out.width) * out.height * 4);
    for (int y = 0; y < out.height; ++y) {
        std::memcpy(out.rgba.data() + static_cast<size_t>(y) * out.width * 4,
                    rgba.constScanLine(y), static_cast<size_t>(out.width) * 4);
    }
    return true;
}

} // namespace

MediaReceiver::MediaReceiver(const std::string& path) : path_(path) {
    isImage_ = looksLikeImage(path);
    if (path.empty()) status_ = "Media: no file selected";
}

MediaReceiver::~MediaReceiver() { close(); }

void MediaReceiver::close() {
#if defined(RONA_STAGE_HAVE_FFMPEG)
    if (impl_) {
        if (impl_->sws) sws_freeContext(impl_->sws);
        if (impl_->frame) av_frame_free(&impl_->frame);
        if (impl_->pkt) av_packet_free(&impl_->pkt);
        if (impl_->dec) avcodec_free_context(&impl_->dec);
        if (impl_->fmt) avformat_close_input(&impl_->fmt);
        impl_.reset();
    }
#else
    impl_.reset();
#endif
    imageLoaded_ = false;
}

bool MediaReceiver::active() const {
    if (path_.empty()) return false;
    if (isImage_) return imageLoaded_;
    return impl_ && impl_->opened && !impl_->failed;
}

bool MediaReceiver::receive(Image& out, uint64_t nowMs) {
    if (path_.empty()) return false;
    const QString qpath = QString::fromStdString(path_);

    if (isImage_) {
        if (imageLoaded_) return false;
        QImage image(qpath);
        if (image.isNull()) {
            status_ = "Media: could not load image";
            return false;
        }
        if (!qImageToStageImage(image, out)) {
            status_ = "Media: unsupported image";
            return false;
        }
        imageLoaded_ = true;
        status_ = "Media: image live";
        return true;
    }

#if defined(RONA_STAGE_HAVE_FFMPEG)
    if (!impl_) impl_ = std::make_unique<Impl>();
    if (!impl_->opened) {
        if (impl_->failed) return false;
        const std::string utf8 = path_;
        if (avformat_open_input(&impl_->fmt, utf8.c_str(), nullptr, nullptr) < 0 || !impl_->fmt) {
            // Some builds need UTF-8 paths; fall back to Qt image loader for mislabeled images.
            QImage image(qpath);
            if (!image.isNull() && qImageToStageImage(image, out)) {
                isImage_ = true;
                imageLoaded_ = true;
                status_ = "Media: image live";
                return true;
            }
            status_ = "Media: could not open video";
            impl_->failed = true;
            return false;
        }
        if (avformat_find_stream_info(impl_->fmt, nullptr) < 0) {
            status_ = "Media: no stream info";
            impl_->failed = true;
            return false;
        }
        const AVCodec* codec = nullptr;
        impl_->stream = av_find_best_stream(impl_->fmt, AVMEDIA_TYPE_VIDEO, -1, -1, &codec, 0);
        if (impl_->stream < 0 || !codec) {
            status_ = "Media: no video stream";
            impl_->failed = true;
            return false;
        }
        impl_->dec = avcodec_alloc_context3(codec);
        if (!impl_->dec) {
            status_ = "Media: codec alloc failed";
            impl_->failed = true;
            return false;
        }
        AVStream* stream = impl_->fmt->streams[impl_->stream];
        avcodec_parameters_to_context(impl_->dec, stream->codecpar);
        if (avcodec_open2(impl_->dec, codec, nullptr) < 0) {
            status_ = "Media: codec open failed";
            impl_->failed = true;
            return false;
        }
        impl_->width = impl_->dec->width;
        impl_->height = impl_->dec->height;
        if (impl_->width <= 0 || impl_->height <= 0) {
            status_ = "Media: invalid video size";
            impl_->failed = true;
            return false;
        }
        impl_->pkt = av_packet_alloc();
        impl_->frame = av_frame_alloc();
        impl_->sws = sws_getContext(impl_->width, impl_->height, impl_->dec->pix_fmt,
                                    impl_->width, impl_->height, AV_PIX_FMT_RGBA,
                                    SWS_BILINEAR, nullptr, nullptr, nullptr);
        if (!impl_->pkt || !impl_->frame || !impl_->sws) {
            status_ = "Media: decoder setup failed";
            impl_->failed = true;
            return false;
        }
        AVRational rate = stream->avg_frame_rate;
        if (rate.num <= 0 || rate.den <= 0) rate = stream->r_frame_rate;
        double fps = (rate.num > 0 && rate.den > 0)
                         ? static_cast<double>(rate.num) / static_cast<double>(rate.den)
                         : 30.0;
        fps = std::clamp(fps, 1.0, 120.0);
        impl_->frameIntervalMs = std::clamp(1000.0 / fps, 8.0, 1000.0);
        impl_->opened = true;
        impl_->nextDueMs = 0;
        status_ = "Media: video live";
    }

    if (nowMs != 0 && impl_->nextDueMs != 0 && nowMs < impl_->nextDueMs) return false;

    bool gotFrame = false;
    int safety = 0;
    while (!gotFrame && safety++ < 512) {
        int ret = avcodec_receive_frame(impl_->dec, impl_->frame);
        if (ret == 0) {
            Image converted;
            converted.allocate(impl_->width, impl_->height);
            uint8_t* dstData[4] = {converted.rgba.data(), nullptr, nullptr, nullptr};
            int dstLines[4] = {impl_->width * 4, 0, 0, 0};
            sws_scale(impl_->sws, impl_->frame->data, impl_->frame->linesize, 0, impl_->height,
                      dstData, dstLines);
            av_frame_unref(impl_->frame);
            out = std::move(converted);
            gotFrame = true;
            break;
        }
        if (ret != AVERROR(EAGAIN) && ret != AVERROR_EOF) break;
        if (ret == AVERROR_EOF) {
            av_seek_frame(impl_->fmt, impl_->stream, 0, AVSEEK_FLAG_BACKWARD);
            avcodec_flush_buffers(impl_->dec);
            if (safety++ > 4) break;
            continue;
        }
        if (av_read_frame(impl_->fmt, impl_->pkt) < 0) {
            av_seek_frame(impl_->fmt, impl_->stream, 0, AVSEEK_FLAG_BACKWARD);
            avcodec_flush_buffers(impl_->dec);
            continue;
        }
        if (impl_->pkt->stream_index == impl_->stream) {
            avcodec_send_packet(impl_->dec, impl_->pkt);
        }
        av_packet_unref(impl_->pkt);
    }
    if (gotFrame) {
        impl_->nextDueMs = nowMs + static_cast<uint64_t>(impl_->frameIntervalMs);
        status_ = "Media: video live";
        return true;
    }
    return false;
#else
    (void)nowMs;
    if (!isImage_) {
        status_ = "Media video requires FFmpeg (RONA_HAVE_FFMPEG)";
        return false;
    }
    return false;
#endif
}

} // namespace rona::stage
