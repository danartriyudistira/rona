#include "web_receiver.h"

#include "stage_mapping/defaults.h"

#include <QByteArray>
#include <QImage>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QUrl>

#include <algorithm>
#include <cstring>

namespace rona::stage {
namespace {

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

struct WebReceiver::Impl {
    QNetworkAccessManager manager;
    QNetworkReply* reply = nullptr;
    QByteArray buffer;
    Image pending;
    bool hasPending = false;
    bool active = false;
    bool streaming = false;
    uint64_t nextFetchMs = 0;
    uint64_t lastNowMs = 0;
    uint64_t intervalMs = defaults::kWebPollIntervalMs;
    bool started = false;
};

WebReceiver::WebReceiver(const std::string& url) : url_(url) {
    const QUrl parsed(QString::fromStdString(url_));
    if (url_.empty() || !parsed.isValid() || parsed.scheme().isEmpty())
        status_ = "Web: URL tidak valid";
    else
        status_ = "Web: menunggu frame";
}

WebReceiver::~WebReceiver() { close(); }

void WebReceiver::close() {
    if (impl_) {
        if (impl_->reply) {
            impl_->reply->disconnect();
            impl_->reply->abort();
            impl_->reply->deleteLater();
            impl_->reply = nullptr;
        }
        impl_.reset();
    }
    status_ = "Web: closed";
}

bool WebReceiver::active() const { return impl_ && impl_->active; }

bool WebReceiver::receive(Image& out, uint64_t nowMs) {
    if (url_.empty()) return false;
    if (!impl_) impl_ = std::make_unique<Impl>();
    impl_->lastNowMs = nowMs;

    if (impl_->hasPending) {
        out = std::move(impl_->pending);
        impl_->pending.clear();
        impl_->hasPending = false;
        return true;
    }

    const QUrl url(QString::fromStdString(url_));
    if (!url.isValid() || url.scheme().isEmpty()) return false;

    if (!impl_->reply && (impl_->nextFetchMs == 0 || nowMs >= impl_->nextFetchMs)) {
        impl_->started = true;
        impl_->streaming = false;
        impl_->buffer.clear();
        QNetworkRequest request(url);
        request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                             QNetworkRequest::NoLessSafeRedirectPolicy);
        request.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("RonaStageMapping/1.0"));
        impl_->reply = impl_->manager.get(request);
        QNetworkReply* reply = impl_->reply;
        QObject::connect(reply, &QNetworkReply::readyRead, reply, [this, reply] {
            if (!impl_ || reply != impl_->reply) return;
            impl_->buffer.append(reply->readAll());
            const QString contentType =
                reply->header(QNetworkRequest::ContentTypeHeader).toString().toLower();
            if (!impl_->streaming &&
                (contentType.contains(QStringLiteral("multipart")) ||
                 contentType.contains(QStringLiteral("mjpeg")) ||
                 reply->url().toString().contains(QStringLiteral(".mjpg"), Qt::CaseInsensitive) ||
                 reply->url().toString().contains(QStringLiteral(".mjpeg"), Qt::CaseInsensitive))) {
                impl_->streaming = true;
            }
            if (impl_->streaming) {
                // Extract complete JPEG frames between SOI (FF D8) and EOI (FF D9).
                for (int guard = 0; guard < 8; ++guard) {
                    const int start = impl_->buffer.indexOf(QByteArray("\xFF\xD8", 2));
                    if (start < 0) {
                        if (impl_->buffer.size() > 4) impl_->buffer = impl_->buffer.right(2);
                        break;
                    }
                    const int end = impl_->buffer.indexOf(QByteArray("\xFF\xD9", 2), start + 2);
                    if (end < 0) {
                        if (start > 0) impl_->buffer.remove(0, start);
                        if (impl_->buffer.size() > 16 * 1024 * 1024)
                            impl_->buffer.clear();
                        break;
                    }
                    const QByteArray jpg = impl_->buffer.mid(start, end + 2 - start);
                    impl_->buffer.remove(0, end + 2);
                    const QImage image = QImage::fromData(jpg);
                    if (qImageToStageImage(image, impl_->pending)) {
                        impl_->hasPending = true;
                        impl_->active = true;
                        impl_->nextFetchMs = impl_->lastNowMs + defaults::kWebMjpegRetryMs;
                        status_ = "Web: MJPEG live";
                    }
                }
                if (impl_->buffer.size() > 8 * 1024 * 1024)
                    impl_->buffer = impl_->buffer.right(1024 * 1024);
            } else if (impl_->buffer.size() > 32 * 1024 * 1024) {
                impl_->buffer.clear();
            }
        });
        QObject::connect(reply, &QNetworkReply::finished, reply, [this, reply] {
            if (!impl_ || reply != impl_->reply) {
                reply->deleteLater();
                return;
            }
            if (!impl_->streaming) {
                impl_->buffer.append(reply->readAll());
                if (reply->error() == QNetworkReply::NoError) {
                    const QImage image = QImage::fromData(impl_->buffer);
                    if (qImageToStageImage(image, impl_->pending)) {
                        impl_->hasPending = true;
                        impl_->active = true;
                        status_ = "Web: image live";
                    } else {
                        impl_->active = false;
                        status_ = "Web: response bukan gambar";
                    }
                } else {
                    impl_->active = false;
                    status_ = "Web: " + reply->errorString().toStdString();
                }
            } else if (reply->error() != QNetworkReply::NoError) {
                impl_->active = false;
                status_ = "Web: " + reply->errorString().toStdString();
            }
            impl_->reply = nullptr;
            reply->deleteLater();
            impl_->buffer.clear();
            impl_->nextFetchMs = impl_->streaming
                                     ? impl_->lastNowMs + defaults::kWebErrorRetryMs
                                     : impl_->lastNowMs + impl_->intervalMs;
        });
    }
    return false;
}

} // namespace rona::stage
