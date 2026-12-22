#include "nodes/runtime/svg_animation.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#include <QDomDocument>
#include <QFile>
#include <QFileInfo>
#include <QPainter>
#include <QSvgRenderer>
#include <QStringList>
#include <QTextStream>

namespace rona::render {
namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr size_t kMaxCachedDocs = 8;

QString localTag(const QDomElement& element) {
    QString tag = element.tagName();
    const int colon = tag.indexOf(QLatin1Char(':'));
    if (colon >= 0) tag = tag.mid(colon + 1);
    return tag;
}

QStringList splitSemicolonValues(const QString& raw) {
    QStringList out;
    for (const QString& part : raw.split(QLatin1Char(';'))) {
        const QString trimmed = part.trimmed();
        if (!trimmed.isEmpty()) out.push_back(trimmed);
    }
    return out;
}

QVector<double> parseNumberList(QString text) {
    text.replace(QLatin1Char(','), QLatin1Char(' '));
    text.replace(QLatin1Char(';'), QLatin1Char(' '));
    QTextStream stream(&text, QIODevice::ReadOnly);
    QVector<double> out;
    double value = 0.0;
    while (!stream.atEnd()) {
        stream >> value;
        if (stream.status() != QTextStream::Ok) break;
        if (std::isfinite(value)) out.push_back(value);
    }
    return out;
}

QString formatNumber(double value) {
    if (!std::isfinite(value)) value = 0.0;
    if (std::fabs(value) < 5e-7) value = 0.0;
    QString text = QString::number(value, 'f', 3);
    if (text.contains(QLatin1Char('.'))) {
        while (text.endsWith(QLatin1Char('0'))) text.chop(1);
        if (text.endsWith(QLatin1Char('.'))) text.chop(1);
    }
    if (text == QStringLiteral("-0")) text = QStringLiteral("0");
    return text;
}

double parseClock(const QString& raw, double fallback = 0.0) {
    QString text = raw.trimmed();
    if (text.isEmpty() || text == QStringLiteral("indefinite")) return fallback;
    // SMIL clock values can be a whitespace/semicolon list (begin="0s; 1s"); the first wins.
    const int sep = text.indexOf(QLatin1Char(';'));
    if (sep >= 0) text = text.left(sep).trimmed();
    double scale = 1.0;
    if (text.endsWith(QStringLiteral("ms"), Qt::CaseInsensitive)) {
        scale = 0.001;
        text.chop(2);
    } else if (text.endsWith(QStringLiteral("min"), Qt::CaseInsensitive)) {
        scale = 60.0;
        text.chop(3);
    } else if (text.endsWith(QLatin1Char('s'), Qt::CaseInsensitive)) {
        text.chop(1);
    } else if (text.endsWith(QLatin1Char('h'), Qt::CaseInsensitive)) {
        scale = 3600.0;
        text.chop(1);
    }
    bool ok = false;
    const double value = text.trimmed().toDouble(&ok);
    return ok ? value * scale : fallback;
}

struct SmilTiming {
    double begin = 0.0;
    double dur = 0.0;
    double repeatCount = 1.0;
    bool repeatIndefinite = false;
    bool freeze = false;
};

struct Keyframes {
    QVector<double> keyTimes;
    QVector<std::array<double, 4>> splines;
    QString calcMode = QStringLiteral("linear");
};

double cubicBezierEase(double x1, double y1, double x2, double y2, double x) {
    x = std::clamp(x, 0.0, 1.0);
    if (x <= 0.0) return 0.0;
    if (x >= 1.0) return 1.0;
    auto bezier = [](double s, double p1, double p2) {
        const double inv = 1.0 - s;
        return 3.0 * inv * inv * s * p1 + 3.0 * inv * s * s * p2 + s * s * s;
    };
    double lo = 0.0;
    double hi = 1.0;
    for (int i = 0; i < 24; ++i) {
        const double mid = 0.5 * (lo + hi);
        if (bezier(mid, x1, x2) < x)
            lo = mid;
        else
            hi = mid;
    }
    const double s = 0.5 * (lo + hi);
    return std::clamp(bezier(s, y1, y2), 0.0, 1.0);
}

bool progressAt(const SmilTiming& timing, double time, double& progress) {
    if (!(timing.dur > 0.0)) return false;
    const double local = time - timing.begin;
    if (local < 0.0) return false;
    if (timing.repeatIndefinite) {
        double phase = std::fmod(local, timing.dur);
        if (phase < 0.0) phase += timing.dur;
        progress = std::clamp(phase / timing.dur, 0.0, 1.0);
        return true;
    }
    const double total = timing.dur * std::max(1.0, timing.repeatCount);
    if (local >= total) {
        if (!timing.freeze) return false;
        progress = 1.0;
        return true;
    }
    double phase = std::fmod(local, timing.dur);
    if (phase < 0.0) phase += timing.dur;
    progress = std::clamp(phase / timing.dur, 0.0, 1.0);
    return true;
}

struct Segment {
    int index = 0;
    double fraction = 0.0;
};

Segment locateSegment(const Keyframes& keys, double progress) {
    const int count = keys.keyTimes.size();
    if (count < 2) return {0, 0.0};
    const double p = std::clamp(progress, 0.0, 1.0);
    if (p <= keys.keyTimes[0]) return {0, 0.0};
    if (p >= keys.keyTimes[count - 1]) return {count - 2, 1.0};
    int index = 0;
    while (index + 2 < count && p >= keys.keyTimes[index + 1]) ++index;
    const double t0 = keys.keyTimes[index];
    const double t1 = keys.keyTimes[index + 1];
    double u = t1 > t0 ? (p - t0) / (t1 - t0) : 0.0;
    u = std::clamp(u, 0.0, 1.0);
    if (keys.calcMode == QStringLiteral("discrete")) {
        u = 0.0;
    } else if (keys.calcMode == QStringLiteral("spline") && index < keys.splines.size()) {
        const auto& s = keys.splines[index];
        u = cubicBezierEase(s[0], s[1], s[2], s[3], u);
    }
    return {index, u};
}

bool parseKeyframes(const QDomElement& element, int valueCount, Keyframes& keys) {
    keys = Keyframes{};
    keys.calcMode = element.attribute(QStringLiteral("calcMode"), QStringLiteral("linear"))
                        .trimmed()
                        .toLower();
    if (keys.calcMode.isEmpty()) keys.calcMode = QStringLiteral("linear");
    const QString keyTimesText = element.attribute(QStringLiteral("keyTimes"));
    if (!keyTimesText.isEmpty()) {
        const QStringList parts = splitSemicolonValues(keyTimesText);
        for (const QString& part : parts) {
            bool ok = false;
            const double value = part.toDouble(&ok);
            if (ok) keys.keyTimes.push_back(value);
        }
    }
    if (keys.keyTimes.size() != valueCount) {
        keys.keyTimes.clear();
        keys.keyTimes.reserve(valueCount);
        for (int i = 0; i < valueCount; ++i) {
            keys.keyTimes.push_back(valueCount > 1
                                        ? static_cast<double>(i) / (valueCount - 1)
                                        : 0.0);
        }
    }
    for (int i = 1; i < keys.keyTimes.size(); ++i)
        keys.keyTimes[i] = std::max(keys.keyTimes[i], keys.keyTimes[i - 1]);
    const QString splinesText = element.attribute(QStringLiteral("keySplines"));
    if (!splinesText.isEmpty()) {
        for (const QString& part : splinesText.split(QLatin1Char(';'))) {
            const QVector<double> values = parseNumberList(part);
            if (values.size() >= 4) {
                keys.splines.push_back(
                    {values[0], values[1], values[2], values[3]});
            } else {
                keys.splines.push_back({0.0, 0.0, 1.0, 1.0});
            }
        }
    }
    return keys.keyTimes.size() >= 2;
}

bool parseTiming(const QDomElement& element, SmilTiming& timing) {
    timing = SmilTiming{};
    const QString durText = element.attribute(QStringLiteral("dur")).trimmed();
    if (durText.isEmpty() || durText == QStringLiteral("indefinite")) return false;
    timing.dur = parseClock(durText, 0.0);
    if (!(timing.dur > 0.0)) return false;
    timing.begin = parseClock(element.attribute(QStringLiteral("begin")), 0.0);
    const QString repeatText = element.attribute(QStringLiteral("repeatCount")).trimmed();
    if (repeatText == QStringLiteral("indefinite")) {
        timing.repeatIndefinite = true;
        timing.repeatCount = std::numeric_limits<double>::infinity();
    } else if (!repeatText.isEmpty()) {
        bool ok = false;
        const double count = repeatText.toDouble(&ok);
        if (ok && count > 0.0) timing.repeatCount = count;
    }
    timing.freeze =
        element.attribute(QStringLiteral("fill")).trimmed() == QStringLiteral("freeze");
    return true;
}

QStringList animationValues(const QDomElement& element) {
    QStringList values = splitSemicolonValues(element.attribute(QStringLiteral("values")));
    if (!values.isEmpty()) return values;
    const QString from = element.attribute(QStringLiteral("from")).trimmed();
    const QString to = element.attribute(QStringLiteral("to")).trimmed();
    if (!from.isEmpty() && !to.isEmpty()) return {from, to};
    const QString by = element.attribute(QStringLiteral("by")).trimmed();
    if (!from.isEmpty() && !by.isEmpty()) {
        const QVector<double> fromNums = parseNumberList(from);
        const QVector<double> byNums = parseNumberList(by);
        if (fromNums.size() == byNums.size() && !fromNums.isEmpty()) {
            QStringList pair;
            pair.push_back(from);
            QStringList endParts;
            for (int i = 0; i < fromNums.size(); ++i)
                endParts.push_back(formatNumber(fromNums[i] + byNums[i]));
            pair.push_back(endParts.join(QLatin1Char(' ')));
            return pair;
        }
    }
    return {};
}

struct TransformTrack {
    QString type;
    bool additiveSum = false;
    SmilTiming timing;
    Keyframes keys;
    QVector<QVector<double>> frames;
    QString baseValue;
};

struct PathToken {
    bool isCommand = false;
    QChar command;
    double value = 0.0;
};

struct PathTrack {
    SmilTiming timing;
    Keyframes keys;
    QStringList rawFrames;
    QVector<QVector<PathToken>> frames;
    QString baseValue;
};

struct NumericTrack {
    SmilTiming timing;
    Keyframes keys;
    QVector<double> frames;
    QString baseValue;
};

bool parsePathTokens(const QString& input, QVector<PathToken>& out) {
    out.clear();
    const QString text = input.trimmed();
    int i = 0;
    const int n = text.size();
    auto isCommand = [](QChar c) {
        static const QString commands = QStringLiteral("MmLlHhVvCcSsQqTtAaZz");
        return commands.contains(c);
    };
    while (i < n) {
        const QChar c = text[i];
        if (c.isSpace() || c == QLatin1Char(',')) {
            ++i;
            continue;
        }
        if (c.isLetter()) {
            if (!isCommand(c)) return false;
            PathToken token;
            token.isCommand = true;
            token.command = c;
            out.push_back(token);
            ++i;
            continue;
        }
        const int start = i;
        if (c == QLatin1Char('+') || c == QLatin1Char('-')) ++i;
        bool sawDigit = false;
        while (i < n && text[i].isDigit()) {
            sawDigit = true;
            ++i;
        }
        if (i < n && text[i] == QLatin1Char('.')) {
            ++i;
            while (i < n && text[i].isDigit()) {
                sawDigit = true;
                ++i;
            }
        }
        if (!sawDigit) return false;
        if (i < n && (text[i] == QLatin1Char('e') || text[i] == QLatin1Char('E'))) {
            const int expStart = i;
            ++i;
            if (i < n && (text[i] == QLatin1Char('+') || text[i] == QLatin1Char('-'))) ++i;
            bool expDigit = false;
            while (i < n && text[i].isDigit()) {
                expDigit = true;
                ++i;
            }
            if (!expDigit) i = expStart;
        }
        bool ok = false;
        const double value = text.mid(start, i - start).toDouble(&ok);
        if (!ok) return false;
        PathToken token;
        token.value = value;
        out.push_back(token);
    }
    return !out.isEmpty();
}

bool samePathStructure(const QVector<PathToken>& a, const QVector<PathToken>& b) {
    if (a.size() != b.size()) return false;
    for (int i = 0; i < a.size(); ++i) {
        if (a[i].isCommand != b[i].isCommand) return false;
        if (a[i].isCommand && a[i].command != b[i].command) return false;
    }
    return true;
}

QString interpolatePath(const PathTrack& track, const Segment& segment) {
    if (track.frames.isEmpty()) return track.baseValue;
    const int frameCount = static_cast<int>(track.frames.size());
    const int i0 = std::clamp(segment.index, 0, std::max(0, frameCount - 1));
    const int i1 = std::min(i0 + 1, frameCount - 1);
    const auto& a = track.frames[i0];
    const auto& b = track.frames[i1];
    if (!samePathStructure(a, b)) return track.rawFrames.value(i0);
    QString out;
    out.reserve(track.rawFrames.value(i0).size() + 16);
    for (int t = 0; t < a.size(); ++t) {
        if (a[t].isCommand) {
            out += a[t].command;
            continue;
        }
        const double value = a[t].value + (b[t].value - a[t].value) * segment.fraction;
        out += QLatin1Char(' ');
        out += formatNumber(value);
    }
    return out;
}

QString transformFunction(const QString& type, const QVector<double>& v) {
    auto at = [&](int index, double fallback) {
        return index < v.size() ? v[index] : fallback;
    };
    if (type == QStringLiteral("translate")) {
        const double tx = at(0, 0.0);
        const double ty = at(1, 0.0);
        return QStringLiteral("translate(%1 %2)").arg(formatNumber(tx), formatNumber(ty));
    }
    if (type == QStringLiteral("scale")) {
        const double sx = at(0, 1.0);
        const double sy = v.size() > 1 ? v[1] : sx;
        return QStringLiteral("scale(%1 %2)").arg(formatNumber(sx), formatNumber(sy));
    }
    if (type == QStringLiteral("rotate")) {
        const double angle = at(0, 0.0);
        if (v.size() >= 3)
            return QStringLiteral("rotate(%1 %2 %3)")
                .arg(formatNumber(angle), formatNumber(v[1]), formatNumber(v[2]));
        return QStringLiteral("rotate(%1)").arg(formatNumber(angle));
    }
    if (type == QStringLiteral("skewX")) {
        return QStringLiteral("skewX(%1)").arg(formatNumber(at(0, 0.0)));
    }
    if (type == QStringLiteral("skewY")) {
        return QStringLiteral("skewY(%1)").arg(formatNumber(at(0, 0.0)));
    }
    return {};
}

struct Target {
    enum class Kind { Transform, PathD, Numeric };
    Kind kind = Kind::Numeric;
    QString placeholder;
    QString attributeName;
    QString baseValue;
    QVector<TransformTrack> transforms;
    QVector<PathTrack> pathTracks;
    QVector<NumericTrack> numericTracks;
};

struct PreparedSvg {
    bool animated = false;
    QString templateXml;
    std::vector<Target> targets;
};

QVector<double> normalizeTransformValue(const QString& type, QVector<double> values,
                                        int maxComponents) {
    if (type == QStringLiteral("translate")) {
        while (values.size() < 2) values.push_back(0.0);
    } else if (type == QStringLiteral("scale")) {
        if (values.size() == 1) values.push_back(values[0]);
        while (values.size() < 2) values.push_back(1.0);
    } else if (type == QStringLiteral("rotate")) {
        if (values.size() >= 3) {
            while (values.size() < 3) values.push_back(0.0);
        } else if (maxComponents >= 3) {
            while (values.size() < 3) values.push_back(0.0);
        } else {
            while (values.size() < 1) values.push_back(0.0);
        }
    } else {
        while (values.size() < 1) values.push_back(0.0);
    }
    if (values.size() < maxComponents) {
        const double pad = values.size() > 1 ? values[1] : values.value(0, 0.0);
        while (values.size() < maxComponents) values.push_back(pad);
    }
    return values;
}

bool parseTransformTrack(const QDomElement& child, TransformTrack& track) {
    if (!parseTiming(child, track.timing)) return false;
    track.type = child.attribute(QStringLiteral("type"), QStringLiteral("translate")).trimmed();
    track.additiveSum =
        child.attribute(QStringLiteral("additive")).trimmed() == QStringLiteral("sum");
    track.baseValue = child.parentNode().toElement().attribute(QStringLiteral("transform"));
    const QStringList values = animationValues(child);
    if (values.isEmpty()) return false;
    int maxComponents = 0;
    for (const QString& value : values)
        maxComponents =
            std::max(maxComponents, static_cast<int>(parseNumberList(value).size()));
    if (maxComponents == 0) return false;
    for (const QString& value : values) {
        QVector<double> nums = parseNumberList(value);
        track.frames.push_back(normalizeTransformValue(track.type, nums, maxComponents));
    }
    return parseKeyframes(child, track.frames.size(), track.keys);
}

bool parseAnimatePathTrack(const QDomElement& child, PathTrack& track) {
    if (!parseTiming(child, track.timing)) return false;
    track.rawFrames = animationValues(child);
    if (track.rawFrames.isEmpty()) return false;
    track.baseValue = child.parentNode().toElement().attribute(QStringLiteral("d"));
    for (const QString& frame : track.rawFrames) {
        QVector<PathToken> tokens;
        if (!parsePathTokens(frame, tokens)) return false;
        track.frames.push_back(std::move(tokens));
    }
    return parseKeyframes(child, track.frames.size(), track.keys);
}

bool parseAnimateNumericTrack(const QDomElement& child, NumericTrack& track) {
    if (!parseTiming(child, track.timing)) return false;
    const QStringList values = animationValues(child);
    if (values.isEmpty()) return false;
    for (const QString& value : values) {
        bool ok = false;
        const double number = value.trimmed().toDouble(&ok);
        if (!ok) return false;
        track.frames.push_back(number);
    }
    track.baseValue = child.parentNode().toElement().attribute(
        child.attribute(QStringLiteral("attributeName")).trimmed());
    return parseKeyframes(child, track.frames.size(), track.keys);
}

void collectAnimations(QDomElement element, PreparedSvg& prepared) {
    struct Group {
        QString kind; // transform, d, numeric
        QString attribute;
        QVector<TransformTrack> transforms;
        QVector<PathTrack> paths;
        QVector<NumericTrack> numerics;
    };
    std::vector<Group> groups;
    auto findGroup = [&](const QString& kind, const QString& attribute) -> Group& {
        for (Group& group : groups)
            if (group.kind == kind && group.attribute == attribute) return group;
        groups.push_back(Group{kind, attribute, {}, {}, {}});
        return groups.back();
    };

    QVector<QDomElement> removeList;
    for (QDomElement child = element.firstChildElement(); !child.isNull();
         child = child.nextSiblingElement()) {
        const QString tag = localTag(child);
        bool consumed = false;
        if (tag == QStringLiteral("animateTransform")) {
            const QString attribute =
                child.attribute(QStringLiteral("attributeName"), QStringLiteral("transform"))
                    .trimmed();
            TransformTrack track;
            if (attribute == QStringLiteral("transform") && parseTransformTrack(child, track)) {
                findGroup(QStringLiteral("transform"), attribute).transforms.push_back(track);
                consumed = true;
            }
        } else if (tag == QStringLiteral("animate")) {
            const QString attribute =
                child.attribute(QStringLiteral("attributeName")).trimmed();
            if (attribute == QStringLiteral("d")) {
                PathTrack track;
                if (parseAnimatePathTrack(child, track)) {
                    findGroup(QStringLiteral("path"), attribute).paths.push_back(track);
                    consumed = true;
                }
            } else if (!attribute.isEmpty()) {
                NumericTrack track;
                if (parseAnimateNumericTrack(child, track)) {
                    findGroup(QStringLiteral("numeric"), attribute).numerics.push_back(track);
                    consumed = true;
                }
            }
        }
        if (consumed) removeList.push_back(child);
    }
    for (const QDomElement& child : removeList) element.removeChild(child);

    for (const Group& group : groups) {
        Target target;
        target.placeholder = QStringLiteral("__RONA_SMIL_%1__").arg(prepared.targets.size());
        target.attributeName = group.attribute;
        target.baseValue = element.attribute(group.attribute);
        if (group.kind == QStringLiteral("transform")) {
            target.kind = Target::Kind::Transform;
            target.transforms = group.transforms;
        } else if (group.kind == QStringLiteral("path")) {
            target.kind = Target::Kind::PathD;
            target.pathTracks = group.paths;
        } else {
            target.kind = Target::Kind::Numeric;
            target.numericTracks = group.numerics;
        }
        bool hasUsable = target.kind == Target::Kind::Transform
                             ? !target.transforms.isEmpty()
                             : target.kind == Target::Kind::PathD
                                   ? !target.pathTracks.isEmpty()
                                   : !target.numericTracks.isEmpty();
        if (!hasUsable) continue;
        element.setAttribute(group.attribute, target.placeholder);
        prepared.targets.push_back(std::move(target));
    }

    for (QDomElement child = element.firstChildElement(); !child.isNull();
         child = child.nextSiblingElement()) {
        collectAnimations(child, prepared);
    }
}

std::shared_ptr<PreparedSvg> prepareSvgDocument(const QString& document) {
    auto prepared = std::make_shared<PreparedSvg>();
    QDomDocument dom;
    const auto parsed = dom.setContent(document);
    if (!parsed) return prepared;
    QDomElement root = dom.documentElement();
    if (root.isNull()) return prepared;
    collectAnimations(root, *prepared);
    if (prepared->targets.empty()) return prepared;
    prepared->animated = true;
    prepared->templateXml = dom.toString(-1);
    return prepared;
}

QString evaluateTransformTarget(const Target& target, double time) {
    QStringList pieces;
    bool usedBase = false;
    bool any = false;
    for (const TransformTrack& track : target.transforms) {
        double progress = 0.0;
        if (!progressAt(track.timing, time, progress)) continue;
        const Segment segment = locateSegment(track.keys, progress);
        const int frameCount = static_cast<int>(track.frames.size());
        const int i0 = std::clamp(segment.index, 0, std::max(0, frameCount - 1));
        const int i1 = std::min(i0 + 1, frameCount - 1);
        const auto& a = track.frames[i0];
        const auto& b = track.frames[i1];
        const int components = static_cast<int>(std::max(a.size(), b.size()));
        QVector<double> values;
        values.reserve(components);
        for (int i = 0; i < components; ++i) {
            const double av = a.value(i, a.value(static_cast<int>(a.size()) - 1, 0.0));
            const double bv = b.value(i, b.value(static_cast<int>(b.size()) - 1, 0.0));
            values.push_back(av + (bv - av) * segment.fraction);
        }
        const QString function = transformFunction(track.type, values);
        if (function.isEmpty()) continue;
        if (track.additiveSum && !target.baseValue.isEmpty() && !usedBase) {
            pieces.push_back(target.baseValue);
            usedBase = true;
        }
        pieces.push_back(function);
        any = true;
    }
    if (!any) return target.baseValue;
    return pieces.join(QLatin1Char(' '));
}

QString evaluateTarget(const Target& target, double time) {
    if (target.kind == Target::Kind::Transform)
        return evaluateTransformTarget(target, time);
    if (target.kind == Target::Kind::PathD) {
        for (const PathTrack& track : target.pathTracks) {
            double progress = 0.0;
            if (!progressAt(track.timing, time, progress)) continue;
            const Segment segment = locateSegment(track.keys, progress);
            return interpolatePath(track, segment);
        }
        return target.baseValue;
    }
    for (const NumericTrack& track : target.numericTracks) {
        double progress = 0.0;
        if (!progressAt(track.timing, time, progress)) continue;
        const Segment segment = locateSegment(track.keys, progress);
        const int frameCount = static_cast<int>(track.frames.size());
        const int i0 = std::clamp(segment.index, 0, std::max(0, frameCount - 1));
        const int i1 = std::min(i0 + 1, frameCount - 1);
        const double value =
            track.frames[i0] + (track.frames[i1] - track.frames[i0]) * segment.fraction;
        return formatNumber(value);
    }
    return target.baseValue;
}

QRectF fittedTarget(QSvgRenderer& renderer, int width, int height, const QString& fit) {
    const QRectF canvas(0.0, 0.0, width, height);
    if (fit == QStringLiteral("stretch")) return canvas;
    const QRectF viewBox = renderer.viewBoxF();
    if (!(viewBox.height() > 0.0)) return canvas;
    const double sourceAspect = viewBox.width() / viewBox.height();
    const double canvasAspect = static_cast<double>(width) / height;
    const bool cover = fit == QStringLiteral("cover");
    double targetWidth = width;
    double targetHeight = height;
    if ((sourceAspect > canvasAspect) == cover) {
        targetHeight = height;
        targetWidth = height * sourceAspect;
    } else {
        targetWidth = width;
        targetHeight = width / sourceAspect;
    }
    return QRectF((width - targetWidth) * 0.5, (height - targetHeight) * 0.5,
                  targetWidth, targetHeight);
}

std::shared_ptr<PreparedSvg> cachedPrepared(const QString& document) {
    static std::mutex mutex;
    static std::unordered_map<std::string, std::shared_ptr<PreparedSvg>> cache;
    const std::string key = document.toStdString();
    std::lock_guard<std::mutex> lock(mutex);
    const auto found = cache.find(key);
    if (found != cache.end()) return found->second;
    auto prepared = prepareSvgDocument(document);
    if (cache.size() >= kMaxCachedDocs) cache.clear();
    cache.emplace(key, prepared);
    return prepared;
}

QImage cachedStaticSvg(const QString& document, int width, int height, const QString& fit) {
    struct StaticCache {
        std::mutex mutex;
        std::unordered_map<std::string, QImage> images;
    };
    static StaticCache cache;
    const std::string key = document.toStdString() + "|" + std::to_string(width) + "x" +
                            std::to_string(height) + "|" + fit.toStdString();
    {
        std::lock_guard<std::mutex> lock(cache.mutex);
        const auto it = cache.images.find(key);
        if (it != cache.images.end()) return it->second;
    }
    QSvgRenderer renderer(document.toUtf8());
    if (!renderer.isValid()) return QImage();
    QImage image(width, height, QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::transparent);
    QPainter painter(&image);
    renderer.render(&painter, fittedTarget(renderer, width, height, fit));
    {
        std::lock_guard<std::mutex> lock(cache.mutex);
        if (cache.images.size() >= kMaxCachedDocs) cache.images.clear();
        cache.images.emplace(key, image);
    }
    return image;
}

QString readSvgFile(const QString& path) {
    struct FileCacheEntry {
        qint64 size = -1;
        qint64 modified = -1;
        QString document;
    };
    static std::mutex mutex;
    static std::unordered_map<std::string, FileCacheEntry> cache;
    const QFileInfo info(path);
    if (!info.exists() || !info.isFile()) return {};
    const std::string key = path.toStdString();
    const qint64 size = info.size();
    const qint64 modified = info.lastModified().toMSecsSinceEpoch();
    {
        std::lock_guard<std::mutex> lock(mutex);
        auto& entry = cache[key];
        if (entry.size != size || entry.modified != modified || entry.document.isEmpty()) {
            QFile file(path);
            if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) return {};
            entry.document = QString::fromUtf8(file.readAll());
            entry.size = size;
            entry.modified = modified;
        }
        return entry.document;
    }
}

} // namespace

QImage renderSvgDocument(const QString& document, int width, int height, const QString& fit,
                         double timeSeconds) {
    if (document.isEmpty() || width <= 0 || height <= 0) return QImage();
    const auto prepared = cachedPrepared(document);
    if (!prepared || !prepared->animated)
        return cachedStaticSvg(document, width, height, fit);

    QString xml = prepared->templateXml;
    for (const Target& target : prepared->targets) {
        const QString value = evaluateTarget(target, timeSeconds);
        xml.replace(target.placeholder, value);
    }
    QSvgRenderer renderer(xml.toUtf8());
    if (!renderer.isValid()) return QImage();
    QImage image(width, height, QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::transparent);
    QPainter painter(&image);
    renderer.render(&painter, fittedTarget(renderer, width, height, fit));
    return image;
}

QImage renderSvgFile(const QString& path, int width, int height, const QString& fit,
                     double timeSeconds) {
    const QString document = readSvgFile(path);
    if (document.isEmpty()) return QImage();
    return renderSvgDocument(document, width, height, fit, timeSeconds);
}

} // namespace rona::render
