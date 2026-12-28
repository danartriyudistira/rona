#include "rona/ui/splash_screen.h"

#include <QApplication>
#include <QColor>
#include <QCoreApplication>
#include <QDateTime>
#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QFontMetricsF>
#include <QGuiApplication>
#include <QKeyEvent>
#include <QLinearGradient>
#include <QLocale>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QScreen>
#include <QUrl>

#include <algorithm>
#include <cmath>

#include "rona/platform/paths.h"
#include "rona/platform/update_checker.h"
#include "rona/ui/theme.h"

namespace rona::ui {
namespace {

constexpr qreal kCardX = 44;
constexpr qreal kCardY = 390;
constexpr qreal kCardW = 458;
constexpr qreal kCardH = 258;

QFont inter(int pixelSize, QFont::Weight weight = QFont::Normal, double letterSpacing = 0.0) {
    QFont font = QApplication::font();
    font.setPixelSize(pixelSize);
    font.setWeight(weight);
    if (letterSpacing != 0.0) font.setLetterSpacing(QFont::AbsoluteSpacing, letterSpacing);
    return font;
}

QString formatDate(const QString& iso) {
    if (iso.isEmpty()) return {};
    QDateTime dt = QDateTime::fromString(iso, Qt::ISODate);
    if (!dt.isValid()) dt = QDateTime::fromString(iso, Qt::ISODateWithMs);
    if (!dt.isValid()) return {};
    static const QLocale locale(QLocale::Indonesian, QLocale::Indonesia);
    return locale.toString(dt.toLocalTime().date(), QStringLiteral("d MMM yyyy"));
}

/// Word-wraps `text` into at most two lines, eliding the second line when it overflows.
QStringList wrapTwoLines(const QFontMetricsF& fm, QString text, qreal maxWidth) {
    text = text.simplified();
    QStringList lines;
    QString current;
    const QStringList words = text.split(QLatin1Char(' '), Qt::SkipEmptyParts);
    for (const QString& word : words) {
        const QString candidate = current.isEmpty() ? word : current + QLatin1Char(' ') + word;
        if (current.isEmpty() || fm.horizontalAdvance(candidate) <= maxWidth) {
            current = candidate;
        } else if (lines.isEmpty()) {
            lines << current;
            current = word;
        } else {
            current += QLatin1Char(' ') + word;
        }
    }
    if (!current.isEmpty()) lines << current;
    if (lines.isEmpty()) lines << QString();
    if (lines.size() > 2) lines[1] = lines.mid(1).join(QLatin1Char(' '));
    while (lines.size() < 2) lines << QString();
    lines[0] = fm.elidedText(lines.at(0), Qt::ElideRight, maxWidth);
    lines[1] = fm.elidedText(lines.at(1), Qt::ElideRight, maxWidth);
    return lines;
}

} // namespace

SplashScreen::SplashScreen(QWidget* parent, QScreen* screen) : QWidget(parent) {
    setWindowFlags(Qt::SplashScreen | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint);
    setAttribute(Qt::WA_QuitOnClose, false);
    setFocusPolicy(Qt::StrongFocus);
    setMouseTracking(true);
    setWindowTitle(QStringLiteral("RONA - Live VJ Mixer"));

    if (qEnvironmentVariableIsSet("RONA_SPLASH_MIN_MS"))
        minDisplayMs_ = std::max(0, qEnvironmentVariableIntValue("RONA_SPLASH_MIN_MS"));
    if (qEnvironmentVariableIsSet("RONA_SPLASH_MAX_MS"))
        postReadyWaitMs_ = std::max(0, qEnvironmentVariableIntValue("RONA_SPLASH_MAX_MS"));

    loadAssets();

    // Splash size: 60% of the screen (capped at the 1376x768 design size), keeping the
    // artwork aspect ratio so the update card and its "Update Sekarang" button stay easy
    // to read and click on hi-dpi / large displays.
    constexpr qreal kSplashScreenFraction = 0.60;
    qreal scale = kSplashScreenFraction;
    QRect available;
    QScreen* target = screen ? screen : QGuiApplication::primaryScreen();
    if (target) {
        available = target->availableGeometry();
        const qreal fitW = available.width() * kSplashScreenFraction / kDesignWidth;
        const qreal fitH = available.height() * kSplashScreenFraction / kDesignHeight;
        scale = std::min({fitW, fitH, 1.0});
    }
    if (scale <= 0.0) scale = kSplashScreenFraction;
    const int w = std::max(1, qRound(kDesignWidth * scale));
    const int h = std::max(1, qRound(w * double(kDesignHeight) / kDesignWidth));
    setFixedSize(w, h);
    if (available.isValid())
        move(available.center().x() - w / 2, available.center().y() - h / 2);

    update_ = {};
    update_.state = rona::UpdateInfo::State::Idle;
    update_.currentVersion = rona::UpdateChecker::currentVersion();
    update_.buildCommit = rona::UpdateChecker::buildCommit();
    statusText_ = QStringLiteral("Memuat komponen RONA\u2026");
    updateHitRects();

    clock_.start();
    animTimer_.setInterval(16);
    connect(&animTimer_, &QTimer::timeout, this, &SplashScreen::tick);
}

SplashScreen::~SplashScreen() = default;

void SplashScreen::loadAssets() {
    const QString dir = Paths::resourceDir() + QStringLiteral("/branding");
    background_.load(dir + QStringLiteral("/splash.jpg"));
    logo_.load(dir + QStringLiteral("/icon.png"));
}

qint64 SplashScreen::elapsedMs() const {
    return clock_.isValid() ? clock_.elapsed() : 0;
}

QPointF SplashScreen::toDesign(const QPointF& pos) const {
    const qreal s = width() / qreal(kDesignWidth);
    return pos / (s > 0.0 ? s : 1.0);
}

void SplashScreen::setStartupStatus(const QString& text) {
    statusText_ = text;
    update();
}

void SplashScreen::setUpdateInfo(const rona::UpdateInfo& info) {
    update_ = info;
    updateHitRects();
    if (aboutMode_ && info.state != rona::UpdateInfo::State::Idle &&
        info.state != rona::UpdateInfo::State::Checking)
        animTimer_.stop();
    update();
}

void SplashScreen::setAboutMode(bool about) {
    aboutMode_ = about;
    updateHitRects();
    update();
}

void SplashScreen::finishWhenReady() {
    ready_ = true;
    if (readyAtMs_ < 0) readyAtMs_ = elapsedMs();
    if (statusText_ == QStringLiteral("Menyiapkan antarmuka\u2026"))
        statusText_ = QStringLiteral("Siap");
    tick();
}

void SplashScreen::dismiss() {
    beginFade();
}

void SplashScreen::beginFade() {
    if (dismissing_) return;
    dismissing_ = true;
    fadeStartMs_ = elapsedMs();
    // The about window stops the animation timer once the update check settles; the
    // closing fade needs it running again or the window would never finish closing.
    if (!animTimer_.isActive()) animTimer_.start();
}

void SplashScreen::showEvent(QShowEvent* event) {
    QWidget::showEvent(event);
    shownAtMs_ = elapsedMs();
    // Fully opaque right away: the first repaint must already be solid while startup work
    // blocks the event loop. Only the closing fade animates window opacity.
    setWindowOpacity(1.0);
    if (!animTimer_.isActive()) animTimer_.start();
}

void SplashScreen::tick() {
    const qint64 now = elapsedMs();
    if (dismissing_) {
        const qreal t = std::clamp(double(now - fadeStartMs_) / 260.0, 0.0, 1.0);
        setWindowOpacity(1.0 - t);
        if (t >= 1.0) {
            animTimer_.stop();
            hide();
            close();
            emit dismissed();
            return;
        }
    } else {
        if (ready_) {
            const qint64 elapsed = now - shownAtMs_;
            const qint64 readyElapsed = readyAtMs_ >= 0 ? now - readyAtMs_ : 0;
            const bool minOk = elapsed >= minDisplayMs_;
            const bool checkDone = update_.state != rona::UpdateInfo::State::Checking &&
                                   update_.state != rona::UpdateInfo::State::Idle;
            // The update-check budget starts once the main window is shown and the event
            // loop actually runs; startup work never eats into it.
            if (!aboutMode_ && minOk && (checkDone || readyElapsed >= postReadyWaitMs_))
                beginFade();
        }
    }
    update();
}

void SplashScreen::updateHitRects() {
    const qreal innerRight = kCardX + kCardW - 22;
    const qreal y = kCardY + 196;
    const qreal h = 38;
    const QFont buttonFont = inter(13, QFont::DemiBold);
    const QFontMetricsF fm(buttonFont);

    const QString repoLabel = QStringLiteral("Buka Repo \u2197");
    const qreal repoW = std::ceil(fm.horizontalAdvance(repoLabel)) + 30;
    repoRect_ = QRectF(innerRight - repoW, y, repoW, h);
    updateRect_ = QRectF();
    if (update_.state == rona::UpdateInfo::State::UpdateAvailable &&
        !update_.assetUrl.isEmpty()) {
        const QString updateLabel = QStringLiteral("Update Sekarang");
        const qreal updateW = std::ceil(fm.horizontalAdvance(updateLabel)) + 36;
        updateRect_ = QRectF(repoRect_.left() - 10 - updateW, y, updateW, h);
    }
}

void SplashScreen::mouseMoveEvent(QMouseEvent* event) {
    const QPointF p = toDesign(event->position());
    updateHitRects();
    const bool overRepo = repoRect_.contains(p);
    const bool overUpdate = updateRect_.contains(p);
    if (overRepo != hoverRepo_ || overUpdate != hoverUpdate_) {
        hoverRepo_ = overRepo;
        hoverUpdate_ = overUpdate;
        update();
    }
    const bool hand = overRepo || overUpdate;
    if (hand != cursorHand_) {
        cursorHand_ = hand;
        setCursor(hand ? Qt::PointingHandCursor : Qt::ArrowCursor);
    }
    QWidget::mouseMoveEvent(event);
}

void SplashScreen::mousePressEvent(QMouseEvent* event) {
    if (event->button() == Qt::LeftButton) {
        updateHitRects();
        const QPointF p = toDesign(event->position());
        if (updateRect_.contains(p) && onUpdateRequested_) {
            onUpdateRequested_();
            return;
        }
        if (repoRect_.contains(p)) {
            QDesktopServices::openUrl(QUrl(rona::UpdateChecker::repositoryUrl()));
            return;
        }
        if (aboutMode_ || elapsedMs() - shownAtMs_ > 500) {
            dismiss();
            return;
        }
    }
    QWidget::mousePressEvent(event);
}

void SplashScreen::keyPressEvent(QKeyEvent* event) {
    switch (event->key()) {
        case Qt::Key_Escape:
        case Qt::Key_Return:
        case Qt::Key_Enter:
        case Qt::Key_Space:
            if (aboutMode_ || elapsedMs() - shownAtMs_ > 500) {
                dismiss();
                return;
            }
            break;
        default:
            break;
    }
    QWidget::keyPressEvent(event);
}

void SplashScreen::paintEvent(QPaintEvent* /*event*/) {
    QPainter p(this);
    p.setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing |
                         QPainter::SmoothPixmapTransform,
                     true);

    if (!background_.isNull()) {
        const qreal dpr = devicePixelRatioF();
        const QSize target = (QSizeF(size()) * dpr).toSize();
        if (backgroundScaled_.size() != target ||
            !qFuzzyCompare(backgroundScaled_.devicePixelRatio(), dpr)) {
            backgroundScaled_ =
                background_.scaled(target, Qt::KeepAspectRatioByExpanding, Qt::SmoothTransformation);
            backgroundScaled_.setDevicePixelRatio(dpr);
        }
        p.drawPixmap(0, 0, backgroundScaled_);
    } else {
        QLinearGradient fallback(0, 0, width(), height());
        fallback.setColorAt(0.0, QColor(8, 4, 16));
        fallback.setColorAt(0.55, QColor(31, 12, 46));
        fallback.setColorAt(1.0, QColor(14, 6, 24));
        p.fillRect(rect(), fallback);
    }

    const qreal s = width() / qreal(kDesignWidth);
    p.save();
    p.scale(s, s);

    // Keep the left column readable over the artwork without hiding it.
    QLinearGradient shade(0, 0, 660, 0);
    shade.setColorAt(0.0, QColor(6, 2, 14, 92));
    shade.setColorAt(1.0, QColor(6, 2, 14, 0));
    p.fillRect(QRectF(0, 0, 660, kDesignHeight), shade);
    QLinearGradient bottomShade(0, 560, 0, kDesignHeight);
    bottomShade.setColorAt(0.0, QColor(6, 2, 14, 0));
    bottomShade.setColorAt(1.0, QColor(6, 2, 14, 72));
    p.fillRect(QRectF(0, 560, kDesignWidth, 208), bottomShade);

    const qint64 now = elapsedMs();
    const qreal phase = double(now - shownAtMs_) / 1000.0;

    // --- Brand lockup ---------------------------------------------------------------
    if (!logo_.isNull()) {
        p.save();
        p.setCompositionMode(QPainter::CompositionMode_Screen);
        p.drawPixmap(QRectF(42, 34, 88, 88), logo_, QRectF(logo_.rect()));
        p.restore();
    }

    const QFont titleFont = brandFont(96);
    const QFontMetricsF titleFm(titleFont);
    const qreal glyphTop = 34 + (88 - titleFm.capHeight()) / 2.0;
    const qreal titleBaseline = glyphTop + titleFm.ascent();
    p.setFont(titleFont);
    p.setPen(QColor(247, 245, 255));
    p.drawText(QPointF(142, titleBaseline), QStringLiteral("RONA"));

    QFont seqFont = brandFont(30);
    seqFont.setLetterSpacing(QFont::AbsoluteSpacing, 5.0);
    p.setFont(seqFont);
    p.setPen(QColor(22, 255, 113, 60));
    p.drawText(QPointF(49, 195.5), QStringLiteral("LIVE VJ MIXER"));
    p.setPen(QColor(22, 255, 113, 255));
    p.drawText(QPointF(48, 194), QStringLiteral("LIVE VJ MIXER"));

    const QFont byFont = inter(22, QFont::Medium);
    const QFontMetricsF byFm(byFont);
    const qreal byX = 50, byBase = 234;
    p.setFont(byFont);
    p.setPen(QColor(166, 158, 200));
    p.drawText(QPointF(byX, byBase), QStringLiteral("by "));
    p.setFont(inter(22, QFont::DemiBold));
    p.setPen(QColor(243, 240, 255));
    p.drawText(QPointF(byX + byFm.horizontalAdvance(QStringLiteral("by ")), byBase),
               QStringLiteral("Syntetika"));

    QLinearGradient rule(50, 0, 370, 0);
    rule.setColorAt(0.0, QColor(22, 255, 113, 230));
    rule.setColorAt(0.55, QColor(22, 255, 113, 90));
    rule.setColorAt(1.0, QColor(22, 255, 113, 0));
    p.setPen(Qt::NoPen);
    p.setBrush(rule);
    p.drawRoundedRect(QRectF(50, 256, 320, 2.5), 1.25, 1.25);

    // --- Update card ----------------------------------------------------------------
    const QRectF card(kCardX, kCardY, kCardW, kCardH);
    const qreal padX = 22;
    const qreal innerLeft = card.left() + padX;
    const qreal innerRight = card.right() - padX;
    const qreal innerWidth = innerRight - innerLeft;

    p.setPen(Qt::NoPen);
    for (int i = 7; i >= 1; --i) {
        p.setBrush(QColor(0, 0, 0, 9));
        p.drawRoundedRect(card.adjusted(-i * 1.6, -i * 1.2 + 6, i * 1.6, i * 1.6 + 10), 16 + i, 16 + i);
    }
    p.setBrush(QColor(12, 8, 22, 216));
    p.setPen(QPen(QColor(255, 255, 255, 30), 1.0));
    p.drawRoundedRect(card, 16, 16);

    p.save();
    QPainterPath clip;
    clip.addRoundedRect(card, 16, 16);
    p.setClipPath(clip);
    QLinearGradient cardGlow(card.topLeft(), QPointF(card.left(), card.top() + 96));
    cardGlow.setColorAt(0.0, QColor(22, 255, 113, 26));
    cardGlow.setColorAt(1.0, QColor(22, 255, 113, 0));
    p.fillRect(card, cardGlow);
    p.restore();

    QString mainText, detail1, detail2;
    QColor dotColor(77, 245, 136), mainColor(236, 232, 250);
    const QString slug = rona::UpdateChecker::repositorySlug();
    const QFont detailFont = inter(12.5, QFont::Normal);
    const QFontMetricsF detailFm(detailFont);

    switch (update_.state) {
        case rona::UpdateInfo::State::Idle:
        case rona::UpdateInfo::State::Checking: {
            const int dots = 1 + (int(phase * 3.0) % 3);
            mainText = QStringLiteral("Memeriksa update") + QString(dots, QLatin1Char('.'));
            detail1 = QStringLiteral("Menghubungi GitHub \u00B7 %1").arg(slug);
            detail2 = QStringLiteral("Mengambil info rilis terbaru dari repositori\u2026");
            const qreal pulse = 0.55 + 0.45 * (0.5 + 0.5 * std::sin(phase * 5.0));
            dotColor = QColor(77, 245, 136);
            dotColor.setAlphaF(float(pulse));
            break;
        }
        case rona::UpdateInfo::State::UpdateAvailable: {
            const QString sha = update_.commit.isEmpty() ? update_.latestVersion : update_.commit;
            if (!update_.releaseVersion.isEmpty()) {
                mainText = QStringLiteral("Update tersedia \u2014 v%1").arg(update_.releaseVersion);
                detail1 = update_.title;
                detail2 = update_.releaseTag;
                if (update_.prerelease) detail2 += QStringLiteral(" \u00B7 pre-release");
                if (update_.assetUrl.isEmpty()) detail2 += QStringLiteral(" \u00B7 paket update belum ada");
                else if (update_.assetSize > 0)
                    detail2 += QStringLiteral(" \u00B7 %1 MB").arg(
                        static_cast<double>(update_.assetSize) / (1024.0 * 1024.0), 0, 'f', 1);
            } else {
                mainText = QStringLiteral("Update tersedia \u2014 commit %1").arg(sha);
                detail1 = update_.title;
                detail2 = QStringLiteral("commit %1").arg(sha);
            }
            const QString date = formatDate(update_.publishedAt);
            if (!date.isEmpty()) detail2 += QStringLiteral(" \u00B7 ") + date;
            dotColor = QColor(61, 245, 139);
            mainColor = QColor(77, 245, 136);
            break;
        }
        case rona::UpdateInfo::State::UpToDate: {
            mainText = QStringLiteral("Sudah versi terbaru");
            detail1 = update_.message;
            if (!update_.releaseTag.isEmpty())
                detail2 = QStringLiteral("Rilis %1").arg(update_.releaseTag);
            else
                detail2 = update_.commit.isEmpty() ? slug
                                                   : QStringLiteral("commit %1").arg(update_.commit);
            const QString date = formatDate(update_.publishedAt);
            if (!date.isEmpty()) detail2 += QStringLiteral(" \u00B7 ") + date;
            dotColor = QColor(61, 245, 139);
            break;
        }
        case rona::UpdateInfo::State::Unavailable: {
            mainText = QStringLiteral("Info update tidak tersedia");
            const QString message = update_.message.isEmpty()
                                        ? QStringLiteral("Tidak dapat memeriksa update.")
                                        : update_.message;
            const QStringList wrapped = wrapTwoLines(detailFm, message, innerWidth);
            detail1 = wrapped.value(0);
            detail2 = wrapped.value(1);
            dotColor = QColor(255, 194, 102);
            mainColor = QColor(255, 196, 107);
            break;
        }
    }

    // Header row: pulsing dot + label.
    const qreal headerBase = card.top() + 30;
    p.setPen(Qt::NoPen);
    p.setBrush(dotColor);
    p.drawEllipse(QPointF(innerLeft + 6, headerBase - 4), 4.0, 4.0);
    p.setFont(inter(11, QFont::DemiBold, 1.4));
    p.setPen(QColor(166, 158, 198));
    p.drawText(QPointF(innerLeft + 20, headerBase), QStringLiteral("PEMBARUAN SOFTWARE"));

    // Main status line.
    const QFont mainFont = inter(21, QFont::Bold);
    const QFontMetricsF mainFm(mainFont);
    p.setFont(mainFont);
    p.setPen(mainColor);
    p.drawText(QPointF(innerLeft, card.top() + 74),
               mainFm.elidedText(mainText, Qt::ElideRight, innerWidth));

    // Detail lines.
    p.setFont(detailFont);
    p.setPen(QColor(189, 181, 216));
    p.drawText(QPointF(innerLeft, card.top() + 102),
               detailFm.elidedText(detail1, Qt::ElideRight, innerWidth));
    p.setPen(QColor(158, 150, 188));
    p.drawText(QPointF(innerLeft, card.top() + 122),
               detailFm.elidedText(detail2, Qt::ElideRight, innerWidth));

    // Divider.
    p.setPen(QPen(QColor(255, 255, 255, 16), 1.0));
    p.drawLine(QPointF(innerLeft, card.top() + 146), QPointF(innerRight, card.top() + 146));

    // Buttons.
    updateHitRects();
    const QFont buttonFont = inter(13, QFont::DemiBold);
    const QFontMetricsF buttonFm(buttonFont);
    auto drawPill = [&](const QRectF& rect, const QString& label, bool primary, bool hover) {
        if (rect.isEmpty()) return;
        p.setPen(Qt::NoPen);
        if (primary) {
            p.setBrush(hover ? QColor(99, 247, 155) : QColor(43, 230, 118));
            p.drawRoundedRect(rect, rect.height() / 2.0, rect.height() / 2.0);
            p.setPen(QColor(5, 20, 10));
        } else {
            p.setBrush(hover ? QColor(255, 255, 255, 32) : QColor(255, 255, 255, 10));
            p.setPen(QPen(QColor(255, 255, 255, hover ? 100 : 52), 1.0));
            p.drawRoundedRect(rect, rect.height() / 2.0, rect.height() / 2.0);
            p.setPen(QColor(239, 234, 255));
        }
        p.setFont(buttonFont);
        const qreal tx = rect.center().x() - buttonFm.horizontalAdvance(label) / 2.0;
        const qreal ty = rect.center().y() + (buttonFm.ascent() - buttonFm.descent()) / 2.0;
        p.drawText(QPointF(tx, ty), label);
    };
    drawPill(updateRect_, QStringLiteral("Update Sekarang"), true, hoverUpdate_);
    drawPill(repoRect_, QStringLiteral("Buka Repo \u2197"), false, hoverRepo_);

    // Installed version, bottom-left of the card.
    const qreal versionBase =
        repoRect_.center().y() + (buttonFm.ascent() - buttonFm.descent()) / 2.0;
    const QFont versionFont = inter(11.5, QFont::Medium);
    const QFontMetricsF versionFm(versionFont);
    const QString build = rona::UpdateChecker::buildCommit();
    const QString versionCore = QStringLiteral("v%1").arg(rona::UpdateChecker::currentVersion());
    QString fullVersion = versionCore;
    if (!build.isEmpty() && build.compare(QStringLiteral("unknown"), Qt::CaseInsensitive) != 0)
        fullVersion += QStringLiteral(" \u00B7 build %1").arg(build);
    qreal versionLimit = innerRight;
    if (!updateRect_.isEmpty()) versionLimit = updateRect_.left() - 10;
    else if (!repoRect_.isEmpty()) versionLimit = repoRect_.left() - 10;
    const qreal versionWidth = std::max<qreal>(0, versionLimit - innerLeft);
    const QString installedLabel = QStringLiteral("Terpasang  ");
    const qreal installedW = versionFm.horizontalAdvance(installedLabel);
    p.setFont(versionFont);
    if (installedW + versionFm.horizontalAdvance(fullVersion) <= versionWidth) {
        p.setPen(QColor(142, 134, 172));
        p.drawText(QPointF(innerLeft, versionBase), installedLabel);
        p.setPen(QColor(208, 200, 236));
        p.drawText(QPointF(innerLeft + installedW, versionBase), fullVersion);
    } else if (installedW + versionFm.horizontalAdvance(versionCore) <= versionWidth) {
        p.setPen(QColor(142, 134, 172));
        p.drawText(QPointF(innerLeft, versionBase), installedLabel);
        p.setPen(QColor(208, 200, 236));
        p.drawText(QPointF(innerLeft + installedW, versionBase), versionCore);
    } else {
        p.setPen(QColor(208, 200, 236));
        p.drawText(QPointF(innerLeft, versionBase),
                   versionFm.elidedText(versionCore, Qt::ElideRight, versionWidth));
    }

    // --- Footer: startup status + repository URL -----------------------------------
    const qreal footerBase = 701;
    const qreal spinCx = 57, spinCy = footerBase - 4.5, spinR = 6.0;
    if (aboutMode_) {
        // About window: a static marker replaces the startup spinner.
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(22, 255, 113));
        p.drawEllipse(QPointF(spinCx, spinCy), 4.0, 4.0);
    } else {
        p.setBrush(Qt::NoBrush);
        p.setPen(QPen(QColor(22, 255, 113), 2.0, Qt::SolidLine, Qt::RoundCap));
        const int startAngle = int(-90 * 16 - phase * 320.0 * 16);
        p.drawArc(QRectF(spinCx - spinR, spinCy - spinR, spinR * 2, spinR * 2), startAngle,
                  250 * 16);
    }

    p.setFont(inter(12.5, QFont::Medium));
    p.setPen(QColor(179, 171, 208));
    p.drawText(QPointF(75, footerBase),
               statusText_.isEmpty() ? QStringLiteral("Memuat komponen RONA\u2026") : statusText_);

    p.setFont(inter(11, QFont::Normal));
    p.setPen(QColor(128, 121, 160));
    p.drawText(QRectF(640, footerBase - 14, kDesignWidth - 44 - 640, 20),
               Qt::AlignRight | Qt::AlignVCenter,
               QStringLiteral("github.com/") + slug);

    if (aboutMode_) {
        p.setFont(inter(11.5, QFont::Medium));
        p.setPen(QColor(214, 207, 236, 205));
        p.drawText(QRectF(kDesignWidth - 404, 30, 360, 22), Qt::AlignRight | Qt::AlignVCenter,
                   QStringLiteral("Klik atau Esc untuk menutup"));
    }

    p.restore();
}

} // namespace rona::ui
