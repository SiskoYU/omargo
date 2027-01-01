#include "scene.h"

#include <QJsonArray>
#include <QMatrix4x4>
#include <QRegularExpression>
#include <QSemaphore>
#include <QThreadPool>
#include <QtMath>

#include <array>
#include <atomic>
#include <cmath>
#include <functional>
#include <limits>
#include <vector>

namespace {

constexpr int around = 56; // Flat sides of something round.
constexpr int finer = 2; // It is drawn this much larger, and then made smaller: smooth edges.
constexpr qsizetype mostTriangles = 160000;
// Of those larger pixels, in one piece. A whole monitor at once took half a gigabyte for
// every picture of it.
constexpr qsizetype mostAtOnce = 1 << 19;

const QList<std::pair<QString, QColor>> &palette() {
    static const QList<std::pair<QString, QColor>> all{
        {"red", "#dd4a45"}, {"orange", "#ee8a38"}, {"yellow", "#edc43f"}, {"green", "#48ad68"}, {"blue", "#3f82dc"}, {"purple", "#8d62d6"}, {"pink", "#e070b0"},
        {"white", "#e6eaee"}, {"black", "#33373d"}, {"gray", "#8a929a"}, {"silver", "#c2cad1"}, {"gold", "#dcae4b"}, {"copper", "#c17a4b"}, {"brown", "#80604a"}};
    return all;
}

QColor colorOf(const QString &name, qsizetype index) {
    const QString wanted = name.trimmed().toLower();
    for (const auto &[known, color] : palette())
        if (known == wanted)
            return color;
    static const QRegularExpression hex("^#[0-9a-f]{6}$");
    if (hex.match(wanted).hasMatch())
        return QColor(wanted);
    static const QStringList turns{"silver", "blue", "orange", "green", "purple", "gold", "red", "gray"};
    return colorOf(turns[index % turns.size()], 0);
}

QVector3D vectorOf(const QJsonValue &value) {
    const QList<double> all = Scene::numbers(value);
    return {float(all.value(0)), float(all.value(1)), float(all.value(2))};
}

// — Shapes, all of them made along x —

using Part = Scene::Part;

void triangle(Part &part, quint32 a, quint32 b, quint32 c) { part.corners << a << b << c; }

// A flat piece with corners of its own, or its edges would look round.
void flat(Part &part, const QList<QVector3D> &corners) {
    if (corners.size() < 3)
        return;
    QVector3D normal;
    for (qsizetype i = 1; i + 1 < corners.size() && normal.isNull(); ++i)
        normal = QVector3D::normal(corners[0], corners[i], corners[i + 1]);
    const auto first = quint32(part.points.size());
    for (const QVector3D &corner : corners)
        part.points << Scene::Point{corner, normal};
    for (quint32 i = 1; i + 1 < quint32(corners.size()); ++i)
        triangle(part, first, first + i, first + i + 1);
}

// One side of something that is round about x: along and how far out, from end to end.
void turn(Part &part, const QList<QPointF> &line, bool outward, double from, double to) {
    const int steps = qMax(3, qRound(around * (to - from) / (2 * M_PI)));
    const auto leaning = [&](qsizetype i) {
        const QPointF way = line[i + 1] - line[i];
        const double length = std::hypot(way.x(), way.y());
        return length > 0 ? QPointF(-way.y() / length, way.x() / length) : QPointF(0, 1);
    };
    for (qsizetype i = 0; i + 1 < line.size(); ++i) {
        const QPointF own = leaning(i);
        // Round on from one piece to the next, unless there is an edge between them.
        const auto shared = [&](qsizetype other) {
            if (other < 0 || other + 1 >= line.size())
                return own;
            const QPointF next = leaning(other);
            return QPointF::dotProduct(own, next) > 0.72 ? own + next : own;
        };
        const QPointF ends[2]{shared(i - 1), shared(i + 1)};
        const auto first = quint32(part.points.size());
        for (int k = 0; k <= steps; ++k) {
            const double angle = from + (to - from) * k / steps, c = std::cos(angle), s = std::sin(angle);
            for (int end = 0; end < 2; ++end) {
                const QPointF &at = line[i + end];
                QVector3D normal(float(ends[end].x()), float(ends[end].y() * c), float(ends[end].y() * s));
                part.points << Scene::Point{QVector3D(float(at.x()), float(at.y() * c), float(at.y() * s)), (outward ? normal : -normal).normalized()};
            }
        }
        for (int k = 0; k < steps; ++k) {
            const quint32 a = first + quint32(k) * 2;
            triangle(part, a, a + 1, a + 3);
            triangle(part, a, a + 3, a + 2);
        }
    }
}

// All of it: the outside, the inside when it is hollow, its two ends, and where it is cut
// open what it looks like there. Both lines have the same places along x.
void round(Part &part, const QList<QPointF> &outer, const QList<QPointF> &inner, double cut, double cutAt) {
    const double half = qDegreesToRadians(cut) / 2, middle = qDegreesToRadians(cutAt), from = middle + half, to = middle + 2 * M_PI - half;
    turn(part, outer, true, from, to);
    const bool hollow = std::any_of(inner.begin(), inner.end(), [](const QPointF &at) { return at.y() > 0; });
    if (hollow)
        turn(part, inner, false, from, to);
    for (const bool last : {false, true}) {
        const QPointF &out = last ? outer.last() : outer.first(), &in = last ? inner.last() : inner.first();
        if (out.y() - in.y() > 1e-6)
            turn(part, last ? QList<QPointF>{out, in} : QList<QPointF>{in, out}, true, from, to);
    }
    if (cut <= 0)
        return;
    for (const double angle : {from, to}) {
        const float c = float(std::cos(angle)), s = float(std::sin(angle));
        const auto at = [&](const QPointF &point) { return QVector3D(float(point.x()), float(point.y()) * c, float(point.y()) * s); };
        for (qsizetype i = 0; i + 1 < outer.size(); ++i)
            flat(part, {at(inner[i]), at(inner[i + 1]), at(outer[i + 1]), at(outer[i])});
    }
}

QList<QPointF> withRadius(const QList<QPointF> &line, const std::function<double(const QPointF &)> &radius) {
    QList<QPointF> other;
    for (const QPointF &at : line)
        other << QPointF(at.x(), qMax(0.0, radius(at)));
    return other;
}

void box(Part &part, double width, double height, double depth) {
    const float x = float(width / 2), y = float(height / 2), z = float(depth / 2);
    const auto at = [&](int i) { return QVector3D(i & 1 ? x : -x, i & 2 ? y : -y, i & 4 ? z : -z); };
    for (const auto &side : {std::array{0, 2, 3, 1}, std::array{4, 5, 7, 6}, std::array{0, 1, 5, 4}, std::array{2, 6, 7, 3}, std::array{0, 4, 6, 2}, std::array{1, 3, 7, 5}})
        flat(part, {at(side[0]), at(side[1]), at(side[2]), at(side[3])});
}

// The blades of a fan: steep at the hub and flatter further out, and bent like a spoon.
void blades(Part &part, double length, double inner, double outer, int count) {
    constexpr int out = 7, along = 5;
    for (int blade = 0; blade < count; ++blade) {
        const auto first = quint32(part.points.size());
        const double base = 2 * M_PI * blade / count;
        for (int i = 0; i <= out; ++i) {
            const double part1 = double(i) / out, radius = inner + (outer - inner) * part1, pitch = qDegreesToRadians(24 + 34 * part1);
            // Two of them never touch, however many there are.
            const double chord = qMin(length / qMax(0.35, std::cos(pitch)), 2 * M_PI * qMax(radius, outer * 0.3) / count * 0.92 / std::sin(pitch));
            for (int j = 0; j <= along; ++j) {
                const double at = double(j) / along - 0.5, bent = (0.25 - at * at) * chord * 0.28;
                const double x = at * chord * std::cos(pitch) + bent * std::sin(pitch), aside = at * chord * std::sin(pitch) - bent * std::cos(pitch);
                const double angle = base + aside / qMax(radius, 1e-6);
                part.points << Scene::Point{QVector3D(float(x), float(radius * std::cos(angle)), float(radius * std::sin(angle))), {}};
            }
        }
        for (int i = 0; i < out; ++i)
            for (int j = 0; j < along; ++j) {
                const quint32 a = first + quint32(i * (along + 1) + j), b = a + along + 1;
                triangle(part, a, a + 1, b + 1);
                triangle(part, a, b + 1, b);
            }
        // Smooth: each point has the mean of what meets there.
        for (qsizetype k = part.corners.size() - 6 * out * along; k < part.corners.size(); k += 3) {
            const auto point = [&](int i) -> Scene::Point & { return part.points[part.corners[k + i]]; };
            const QVector3D normal = QVector3D::crossProduct(point(1).at - point(0).at, point(2).at - point(0).at);
            for (int i = 0; i < 3; ++i)
                point(i).normal += normal;
        }
        for (auto k = qsizetype(first); k < part.points.size(); ++k)
            part.points[k].normal.normalize();
    }
}

double turned(const QPointF &a, const QPointF &b, const QPointF &c) { return (b.x() - a.x()) * (c.y() - a.y()) - (b.y() - a.y()) * (c.x() - a.x()); }

// An outline with some thickness. Its corners are cut off one by one until nothing is left.
bool plate(Part &part, QList<QPointF> outline, double thick) {
    double area = 0;
    for (qsizetype i = 0; i < outline.size(); ++i)
        area += outline[i].x() * outline[(i + 1) % outline.size()].y() - outline[(i + 1) % outline.size()].x() * outline[i].y();
    if (qFuzzyIsNull(area))
        return false;
    if (area < 0)
        std::reverse(outline.begin(), outline.end());
    const float z = float(thick / 2);
    for (qsizetype i = 0; i < outline.size(); ++i) {
        const QPointF &a = outline[i], &b = outline[(i + 1) % outline.size()];
        flat(part, {QVector3D(float(a.x()), float(a.y()), z), QVector3D(float(a.x()), float(a.y()), -z), QVector3D(float(b.x()), float(b.y()), -z), QVector3D(float(b.x()), float(b.y()), z)});
    }
    while (outline.size() > 2) {
        const qsizetype n = outline.size();
        qsizetype ear = 0;
        for (; ear < n; ++ear) {
            const QPointF a = outline[(ear + n - 1) % n], b = outline[ear], c = outline[(ear + 1) % n];
            if (turned(a, b, c) <= 0)
                continue;
            if (std::none_of(outline.begin(), outline.end(), [&](const QPointF &p) {
                    return p != a && p != b && p != c && turned(a, b, p) >= 0 && turned(b, c, p) >= 0 && turned(c, a, p) >= 0;
                }))
                break;
        }
        // One that crosses itself has none at some point: what is there by then stays.
        ear %= n;
        const QPointF a = outline[(ear + n - 1) % n], b = outline[ear], c = outline[(ear + 1) % n];
        for (const float side : {z, -z})
            flat(part, {QVector3D(float(a.x()), float(a.y()), side), QVector3D(float(b.x()), float(b.y()), side), QVector3D(float(c.x()), float(c.y()), side)});
        outline.removeAt(ear);
    }
    return true;
}

// From along x to along the other two.
QVector3D laid(const QVector3D &at, char axis) {
    return axis == 'y' ? QVector3D(at.z(), at.x(), at.y()) : axis == 'z' ? QVector3D(at.y(), at.z(), at.x()) : at;
}
QVector3D fromLaid(const QVector3D &at, char axis) {
    return axis == 'y' ? QVector3D(at.y(), at.z(), at.x()) : axis == 'z' ? QVector3D(at.z(), at.x(), at.y()) : at;
}
QVector3D alongOf(char axis) { return laid({1, 0, 0}, axis); }

char axisOf(const QJsonValue &value, char otherwise) {
    const QString name = value.toString().trimmed().toLower();
    return name.size() == 1 && QString("xyz").contains(name) ? name[0].toLatin1() : otherwise;
}

// Made once, and shown in many a part. What is wrong with it, or nothing.
QString make(const QJsonObject &from, Part &part, char axis, double cutAt) {
    const QString shape = from.value("shape").toString().trimmed().toLower();
    QList<double> size = Scene::numbers(from.value("size"));
    for (double &one : size)
        one = std::abs(one);
    const double cut = qBound(0.0, from.value("cut").toDouble(), 340.0);
    const auto sized = [&size](int least) { return size.size() >= least && std::all_of(size.begin(), size.begin() + least, [](double one) { return one > 0; }); };
    QList<QPointF> points;
    const QList<double> flatList = Scene::numbers(from.value("outline"));
    for (qsizetype i = 0; i + 1 < flatList.size() && points.size() < 120; i += 2)
        points << QPointF(flatList[i], flatList[i + 1]);

    if (shape == "box" || shape == "cube") {
        if (!sized(1))
            return QStringLiteral("give size as width,height,depth.");
        box(part, size[0], size.value(1, size[0]), size.value(2, size[0]));
        return {};
    }
    if (shape == "ball" || shape == "sphere") {
        if (!sized(1))
            return QStringLiteral("give size as a radius, or three of them.");
        QList<QPointF> line;
        for (int i = 0; i <= 28; ++i)
            line << QPointF(-std::cos(M_PI * i / 28), std::sin(M_PI * i / 28));
        round(part, line, withRadius(line, [](const QPointF &) { return 0.0; }), cut, cutAt);
        const QVector3D scale = laid({float(size[0]), float(size.value(1, size[0])), float(size.value(2, size[0]))}, axis == 'x' ? 'x' : axis == 'y' ? 'z' : 'y');
        for (Scene::Point &point : part.points) {
            point.at *= scale;
            point.normal = (point.normal / scale).normalized();
        }
        return {};
    }
    if (shape == "cylinder" || shape == "cone" || shape == "tube") {
        if (!sized(2))
            return QStringLiteral("give size as length,radius.");
        const double half = size[0] / 2, other = shape == "cone" ? size.value(2, 0) : size[1];
        const QList<QPointF> line{{-half, size[1]}, {half, other}};
        const double wall = shape == "tube" ? qBound(0.0, size.value(2, size[1] * 0.8), size[1] * 0.995) : 0;
        round(part, line, withRadius(line, [wall](const QPointF &) { return wall; }), cut, cutAt);
        return {};
    }
    if (shape == "ring" || shape == "torus") {
        if (!sized(1))
            return QStringLiteral("give size as radius,thickness.");
        const double thick = qMin(size.value(1, size[0] * 0.2), size[0]) / 2;
        QList<QPointF> line;
        for (int i = 0; i <= 14; ++i)
            line << QPointF(-std::cos(M_PI * i / 14) * thick, size[0] + std::sin(M_PI * i / 14) * thick);
        round(part, line, withRadius(line, [&](const QPointF &at) { return 2 * size[0] - at.y(); }), cut, cutAt);
        return {};
    }
    if (shape == "turned" || shape == "lathe") {
        for (QPointF &at : points)
            at.setY(std::abs(at.y()));
        if (points.size() < 2)
            return QStringLiteral("give outline: its place along the axis and its radius there, from one end to the other, such as 0,1 2,1.4 3,0.8.");
        if (points.last().x() < points.first().x())
            std::reverse(points.begin(), points.end());
        const double wall = size.value(0);
        round(part, points, withRadius(points, [wall](const QPointF &at) { return wall > 0 ? at.y() - wall : 0; }), cut, cutAt);
        return {};
    }
    if (shape == "blades" || shape == "fan") {
        if (!sized(3))
            return QStringLiteral("give size as length,inner radius,outer radius,number.");
        blades(part, size[0], qMin(size[1], size[2]), qMax(size[1], size[2]), qBound(2, int(size.value(3, 12)), Scene::mostCopies));
        return {};
    }
    if (shape == "plate" || shape == "extrude") {
        if (points.size() > 1 && points.first() == points.last())
            points.removeLast();
        if (points.size() < 3 || !plate(part, points, size.value(0) > 0 ? size[0] : 0.2))
            return QStringLiteral("give outline: at least three corners, such as 0,0 4,0 2,3.");
        return {};
    }
    return QStringLiteral("shape is one of box, ball, cylinder, cone, tube, ring, turned, blades and plate.");
}

} // namespace

QList<double> Scene::numbers(const QJsonValue &value) {
    QList<double> found;
    const auto add = [&found](double number) {
        if (std::isfinite(number))
            found << qBound(-100000.0, number, 100000.0);
    };
    if (value.isDouble())
        add(value.toDouble());
    for (const QJsonValue &one : value.toArray())
        if (one.isArray())
            found << numbers(one);
        else
            add(one.isString() ? one.toString().toDouble() : one.toDouble());
    if (value.isString()) {
        static const QRegularExpression number("[-+]?(\\d+\\.?\\d*|\\.\\d+)([eE][-+]?\\d+)?");
        for (auto all = number.globalMatch(value.toString()); all.hasNext();)
            add(all.next().captured().toDouble());
    }
    return found;
}

QStringList Scene::colors() {
    QStringList names;
    for (const auto &[name, color] : palette())
        names << name;
    return names;
}

qsizetype Scene::triangles() const {
    qsizetype all = 0;
    for (const Part &part : m_parts)
        all += part.corners.size() / 3;
    return all;
}

QStringList Scene::labels() const {
    QStringList all;
    for (const Part &part : m_parts)
        if (!part.label.isEmpty())
            all << part.label;
    return all;
}

Scene Scene::read(const QJsonObject &model, QString *error) {
    Scene scene;
    const QJsonArray list = model.value("parts").toArray();
    const auto wrong = [error](const QString &what) {
        *error = what;
        return Scene();
    };
    if (list.isEmpty())
        return wrong(QStringLiteral("The model has no parts. Give at least one, such as {\"shape\": \"box\", \"size\": \"2,1,1\"}."));
    if (list.size() > mostParts)
        return wrong(QStringLiteral("A model has at most %1 parts. Use copies for what is there more than once.").arg(mostParts));
    const QList<double> seenFrom = numbers(model.value("seen_from"));
    scene.m_rest = {seenFrom.isEmpty() ? -28 : seenFrom[0], seenFrom.size() > 1 ? qBound(-89.0, seenFrom[1], 89.0) : 18, 0};
    // Where the one who looks at it is, and somewhat above: there it is cut open.
    const double side = qDegreesToRadians(scene.m_rest.side), height = qDegreesToRadians(scene.m_rest.height);
    const QVector3D viewer(float(-std::sin(side) * std::cos(height)), float(std::sin(height)) + 0.5f, float(std::cos(side) * std::cos(height)));
    for (qsizetype i = 0; i < list.size(); ++i) {
        const QJsonObject from = list[i].toObject();
        const bool isFlat = QStringList({"box", "cube", "plate", "extrude", "ball", "sphere"}).contains(from.value("shape").toString().trimmed().toLower());
        // A box and an outline are as they are given; the others lie along something.
        const char axis = axisOf(from.value("along"), isFlat ? 'y' : 'x');
        const bool turnsOver = !isFlat || (from.value("shape").toString().contains("ball") || from.value("shape").toString().contains("sphere"));
        const QVector3D at = vectorOf(from.value("at")), leaning = vectorOf(from.value("turn"));
        QMatrix4x4 place;
        place.translate(at);
        place.rotate(leaning.z(), 0, 0, 1);
        place.rotate(leaning.y(), 0, 1, 0);
        place.rotate(leaning.x(), 1, 0, 0);
        const QVector3D towards = fromLaid(place.inverted().mapVector(viewer), axis);
        Part part;
        if (const QString trouble = make(from, part, axis, std::hypot(towards.y(), towards.z()) > 0.05 ? qRadiansToDegrees(std::atan2(towards.z(), towards.y())) : 45); !trouble.isEmpty())
            return wrong(QStringLiteral("Part %1: %2").arg(i + 1).arg(trouble));
        part.color = colorOf(from.value("color").toString(), i);
        part.label = from.value("label").toString().simplified().left(60);
        part.glass = from.value("glass").toBool();
        part.spins = from.value("spins").toBool();
        for (Point &point : part.points) {
            if (turnsOver) {
                point.at = laid(point.at, axis);
                point.normal = laid(point.normal, axis);
            }
            point.at = place.map(point.at);
            point.normal = place.mapVector(point.normal);
        }
        part.center = at;
        part.axis = place.mapVector(alongOf(axis)).normalized();
        if (const int copies = qBound(1, from.value("copies").toInt(1), mostCopies); copies > 1) {
            const QVector3D about = alongOf(axisOf(from.value("around"), 'x'));
            const QList<Point> points = part.points;
            const QList<quint32> corners = part.corners;
            if (corners.size() / 3 * copies > mostTriangles)
                return wrong(QStringLiteral("Part %1 has too many copies.").arg(i + 1));
            for (int copy = 1; copy < copies; ++copy) {
                QMatrix4x4 on;
                on.rotate(360.0f * copy / copies, about);
                const auto first = quint32(part.points.size());
                for (const Point &point : points)
                    part.points << Point{on.map(point.at), on.mapVector(point.normal)};
                for (const quint32 corner : corners)
                    part.corners << first + corner;
            }
            part.center = {};
            part.axis = about;
        }
        scene.m_parts << part;
        if (scene.triangles() > mostTriangles)
            return wrong(QStringLiteral("That is more than can be drawn while it turns. Leave out the smallest parts, or use fewer copies."));
    }
    scene.m_title = model.value("title").toString().simplified().left(80);
    scene.m_turnsRound = model.value("turns").toBool();
    scene.measure();
    if (!(scene.m_radius > 0))
        return wrong(QStringLiteral("All parts of the model are in one point. Give them a size."));
    scene.findLabels();
    return scene;
}

void Scene::measure() {
    constexpr float far = std::numeric_limits<float>::max();
    QVector3D least(far, far, far), most(-far, -far, -far);
    for (const Part &part : std::as_const(m_parts))
        for (const Point &point : part.points)
            for (int i = 0; i < 3; ++i) {
                least[i] = qMin(least[i], point.at[i]);
                most[i] = qMax(most[i], point.at[i]);
            }
    m_center = (least + most) / 2;
    m_radius = 0;
    for (const Part &part : std::as_const(m_parts))
        for (const Point &point : part.points)
            m_radius = qMax(m_radius, double((point.at - m_center).length()));
    if (!(m_radius > 0))
        return;
    // All it takes up while it turns, so that it never gets larger or smaller then.
    m_reach = {};
    const double turns = m_turnsRound ? 180 : swings;
    const qsizetype step = qMax<qsizetype>(1, triangles() / 4000);
    for (int i = 0; i <= 12; ++i) {
        m_reach = m_reach.isNull() ? QRectF(-1e-9, -1e-9, 2e-9, 2e-9) : m_reach;
        const double side = qDegreesToRadians(m_rest.side - turns + 2 * turns * i / 12), height = qDegreesToRadians(m_rest.height);
        const double ss = std::sin(side), sc = std::cos(side), hs = std::sin(height), hc = std::cos(height), away = m_radius * 4.6;
        for (const Part &part : std::as_const(m_parts))
            for (qsizetype k = 0; k < part.points.size(); k += step) {
                const QVector3D at = part.points[k].at - m_center;
                const double x = at.x() * sc + at.z() * ss, z1 = -at.x() * ss + at.z() * sc, y = at.y() * hc - z1 * hs, z = at.y() * hs + z1 * hc, closer = away / (away - z);
                m_reach = m_reach.united(QRectF(QPointF(x * closer, -y * closer), QSizeF(1e-9, 1e-9)));
            }
    }
}

Scene::Camera Scene::camera(const QSize &size, const View &view) const {
    const double side = qDegreesToRadians(view.side), height = qDegreesToRadians(view.height);
    const double scale = 0.96 * qMin(size.width() / qMax(1e-6, m_reach.width()), size.height() / qMax(1e-6, m_reach.height()));
    return {std::sin(side), std::cos(side), std::sin(height), std::cos(height), scale, m_radius * 4.6,
            QPointF(size.width() / 2.0, size.height() / 2.0) - m_reach.center() * scale};
}

namespace {

// Where a point ends up: x and y in the picture, and z larger for what is closer.
struct Spot {
    float x, y, z;
    QVector3D normal;
};

// Draws one triangle: what it does with each pixel of it is up to pixel(), which gets
// its place in the picture, how close it is and how much each corner counts there.
template <typename Pixel> void fill(const Spot &a, const Spot &b, const Spot &c, int width, int height, Pixel &&pixel) {
    const float whole = (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
    if (std::abs(whole) < 1e-7f)
        return;
    const int left = qMax(0, int(std::floor(qMin(a.x, qMin(b.x, c.x))))), right = qMin(width - 1, int(std::ceil(qMax(a.x, qMax(b.x, c.x)))));
    const int top = qMax(0, int(std::floor(qMin(a.y, qMin(b.y, c.y))))), bottom = qMin(height - 1, int(std::ceil(qMax(a.y, qMax(b.y, c.y)))));
    const float over = 1 / whole, stepU = (c.y - a.y) * over, stepV = -(b.y - a.y) * over;
    for (int y = top; y <= bottom; ++y) {
        const float py = float(y) + 0.5f - a.y, px = float(left) + 0.5f - a.x;
        float u = (px * (c.y - a.y) - py * (c.x - a.x)) * over, v = (py * (b.x - a.x) - px * (b.y - a.y)) * over;
        bool was = false;
        for (int x = left; x <= right; ++x, u += stepU, v += stepV) {
            if (u < 0 || v < 0 || u + v > 1) {
                if (was)
                    break;
                continue;
            }
            was = true;
            pixel(y * width + x, a.z + u * (b.z - a.z) + v * (c.z - a.z), u, v);
        }
    }
}

struct Light {
    float red, green, blue;
};

// Light from the upper left, a little from the right, and some from all around.
Light lit(QVector3D normal, const Light &base, float shine) {
    normal.normalize();
    if (normal.z() < 0)
        normal = -normal;
    static const QVector3D key = QVector3D(-0.45f, 0.72f, 0.62f).normalized(), other = QVector3D(0.8f, -0.1f, 0.5f).normalized(), half = (key + QVector3D(0, 0, 1)).normalized();
    const float light = 0.22f + 0.1f * normal.y() + 0.66f * qMax(0.0f, QVector3D::dotProduct(normal, key)) + 0.2f * qMax(0.0f, QVector3D::dotProduct(normal, other));
    float spot = qMax(0.0f, QVector3D::dotProduct(normal, half));
    for (int i = 0; i < 5; ++i)
        spot *= spot;
    const float edge = 1 - normal.z(), more = shine * spot + 0.1f * edge * edge * edge;
    return {base.red * light + more, base.green * light + more, base.blue * light + more};
}

} // namespace

QImage Scene::picture(const QSize &size, const View &view) const {
    if (size.isEmpty() || isEmpty())
        return {};
    const int width = size.width() * finer, height = size.height() * finer;
    const Camera eye = camera(QSize(width, height), view);
    // First where every corner ends up, then the pixels: some rows at a time, side by side.
    std::vector<std::vector<Spot>> spots(size_t(m_parts.size()));
    std::vector<Light> colors;
    for (qsizetype p = 0; p < m_parts.size(); ++p) {
        const Part &part = m_parts[p];
        QMatrix4x4 spun;
        if (part.spins) {
            spun.translate(part.center);
            spun.rotate(float(view.spun), part.axis);
            spun.translate(-part.center);
        }
        const auto seen = [&eye](const QVector3D &v) {
            const double x = v.x() * eye.sideCos + v.z() * eye.sideSin, z = -v.x() * eye.sideSin + v.z() * eye.sideCos;
            return QVector3D(float(x), float(v.y() * eye.heightCos - z * eye.heightSin), float(v.y() * eye.heightSin + z * eye.heightCos));
        };
        spots[size_t(p)].reserve(size_t(part.points.size()));
        for (const Point &point : part.points) {
            const QVector3D there = seen((part.spins ? spun.map(point.at) : point.at) - m_center);
            const double closer = eye.away / (eye.away - there.z());
            spots[size_t(p)].push_back({float(eye.middle.x() + there.x() * closer * eye.scale), float(eye.middle.y() - there.y() * closer * eye.scale), float(there.z() / (eye.away - there.z())),
                                        seen(part.spins ? spun.mapVector(point.normal) : point.normal)});
        }
        // The square is close to how light adds up.
        colors.push_back({float(part.color.redF() * part.color.redF()), float(part.color.greenF() * part.color.greenF()), float(part.color.blueF() * part.color.blueF())});
    }
    // What is seen through comes last, and the farthest of that first.
    struct Pane {
        qsizetype part, first;
        float z;
    };
    std::vector<Pane> panes;
    for (qsizetype p = 0; p < m_parts.size(); ++p)
        for (qsizetype i = 0; m_parts[p].glass && i + 2 < m_parts[p].corners.size(); i += 3)
            panes.push_back({p, i, spots[size_t(p)][m_parts[p].corners[i]].z + spots[size_t(p)][m_parts[p].corners[i + 1]].z + spots[size_t(p)][m_parts[p].corners[i + 2]].z});
    std::sort(panes.begin(), panes.end(), [](const Pane &one, const Pane &other) { return one.z < other.z; });

    QImage image(size, QImage::Format_ARGB32_Premultiplied);
    uchar *const pixels = image.bits();
    const qsizetype lineLength = image.bytesPerLine();
    struct Seen {
        float z = -std::numeric_limits<float>::max();
        int part = -1;
        QVector3D normal;
    };
    // Used again for the next piece.
    struct Room {
        std::vector<Seen> nearest;
        std::vector<Light> light;
        std::vector<float> cover;
    };
    const auto rows = [&](int from, int to, Room &room) {
        const int top = from * finer, high = (to - from) * finer;
        std::vector<Seen> &nearest = room.nearest;
        std::vector<Light> &light = room.light;
        std::vector<float> &cover = room.cover;
        nearest.assign(size_t(width) * high, Seen());
        const auto lower = [top](Spot spot) {
            spot.y -= float(top);
            return spot;
        };
        for (qsizetype p = 0; p < m_parts.size(); ++p) {
            if (m_parts[p].glass)
                continue;
            const std::vector<Spot> &at = spots[size_t(p)];
            const QList<quint32> &corners = m_parts[p].corners;
            for (qsizetype i = 0; i + 2 < corners.size(); i += 3) {
                const Spot a = lower(at[corners[i]]), b = lower(at[corners[i + 1]]), c = lower(at[corners[i + 2]]);
                fill(a, b, c, width, high, [&](int where, float z, float u, float v) {
                    if (Seen &seen = nearest[size_t(where)]; z > seen.z)
                        seen = {z, int(p), a.normal * (1 - u - v) + b.normal * u + c.normal * v};
                });
            }
        }
        // Only what is seen in the end is lit.
        light.assign(nearest.size(), Light{0, 0, 0});
        cover.assign(nearest.size(), 0);
        for (int y = 0; y < high; y += finer)
            for (int x = 0; x < width; x += finer) {
                const size_t at[]{size_t(y) * width + x, size_t(y) * width + x + 1, size_t(y + 1) * width + x, size_t(y + 1) * width + x + 1};
                const Seen &first = nearest[at[0]];
                if (std::all_of(at, at + 4, [&](size_t one) { return nearest[one].part == first.part && QVector3D::dotProduct(nearest[one].normal, first.normal) > 0.97f; })) {
                    const Light all = first.part < 0 ? Light{0, 0, 0} : lit(nearest[at[0]].normal + nearest[at[3]].normal, colors[size_t(first.part)], 0.42f);
                    for (const size_t one : at) {
                        light[one] = all;
                        cover[one] = first.part < 0 ? 0 : 1;
                    }
                    continue;
                }
                for (const size_t one : at)
                    if (const Seen &seen = nearest[one]; seen.part >= 0) {
                        light[one] = lit(seen.normal, colors[size_t(seen.part)], 0.42f);
                        cover[one] = 1;
                    }
            }
        for (const Pane &pane : panes) {
            const std::vector<Spot> &at = spots[size_t(pane.part)];
            const QList<quint32> &corners = m_parts[pane.part].corners;
            const Spot a = lower(at[corners[pane.first]]), b = lower(at[corners[pane.first + 1]]), c = lower(at[corners[pane.first + 2]]);
            fill(a, b, c, width, high, [&](int where, float z, float u, float v) {
                if (z <= nearest[size_t(where)].z)
                    return;
                const QVector3D normal = (a.normal * (1 - u - v) + b.normal * u + c.normal * v).normalized();
                const float edge = 1 - std::abs(normal.z()), much = 0.13f + 0.5f * edge * edge;
                const Light here = lit(normal, colors[size_t(pane.part)], 0.5f);
                Light &all = light[size_t(where)];
                all = {all.red * (1 - much) + here.red * much, all.green * (1 - much) + here.green * much, all.blue * (1 - much) + here.blue * much};
                cover[size_t(where)] += (1 - cover[size_t(where)]) * much;
            });
        }
        for (int y = from; y < to; ++y) {
            auto *line = reinterpret_cast<QRgb *>(pixels + y * lineLength);
            for (int x = 0; x < size.width(); ++x) {
                Light sum{0, 0, 0};
                float covered = 0;
                for (int i = 0; i < finer * finer; ++i) {
                    const size_t at = size_t((y - from) * finer + i / finer) * width + size_t(x * finer + i % finer);
                    sum.red += light[at].red;
                    sum.green += light[at].green;
                    sum.blue += light[at].blue;
                    covered += cover[at];
                }
                if (covered <= 0) {
                    line[x] = 0;
                    continue;
                }
                const float much = covered / (finer * finer);
                const auto shown = [&](float value) { return int(qBound(0.0f, std::sqrt(value / covered), 1.0f) * much * 255 + 0.5f); };
                line[x] = qRgba(shown(sum.red), shown(sum.green), shown(sum.blue), int(much * 255 + 0.5f));
            }
        }
    };
    constexpr int workers = 4;
    const int pieces = qMin(size.height(), qMax(workers, int(qsizetype(width) * height / mostAtOnce) + 1));
    std::atomic<int> next = 0;
    const auto work = [&] {
        Room room;
        for (int i = next++; i < pieces; i = next++)
            rows(int(qint64(size.height()) * i / pieces), int(qint64(size.height()) * (i + 1) / pieces), room);
    };
    QSemaphore done;
    int others = 0;
    // With nobody free it does all of it by itself.
    for (int i = 1; i < workers; ++i)
        if (QThreadPool::globalInstance()->tryStart([&] {
                work();
                done.release();
            }))
            ++others;
    work();
    done.acquire(others);
    return image;
}

// Each label points at a place of its part that is seen when nothing has turned yet.
void Scene::findLabels() {
    m_labelled.clear();
    const QSize size(360, 260);
    const Camera eye = camera(size, m_rest);
    const auto there = [&](const QVector3D &point) {
        const QVector3D v = point - m_center;
        const double x = v.x() * eye.sideCos + v.z() * eye.sideSin, z1 = -v.x() * eye.sideSin + v.z() * eye.sideCos;
        const double y = v.y() * eye.heightCos - z1 * eye.heightSin, z = v.y() * eye.heightSin + z1 * eye.heightCos, closer = eye.away / (eye.away - z);
        return Spot{float(eye.middle.x() + x * closer * eye.scale), float(eye.middle.y() - y * closer * eye.scale), float(z / (eye.away - z)), point};
    };
    struct Seen {
        float z = -std::numeric_limits<float>::max();
        int part = -1;
        QVector3D at;
    };
    std::vector<Seen> solid(size_t(size.width()) * size.height()), glass = solid;
    for (qsizetype p = 0; p < m_parts.size(); ++p) {
        std::vector<Seen> &into = m_parts[p].glass ? glass : solid;
        for (qsizetype i = 0; i + 2 < m_parts[p].corners.size(); i += 3) {
            const Spot a = there(m_parts[p].points[m_parts[p].corners[i]].at), b = there(m_parts[p].points[m_parts[p].corners[i + 1]].at), c = there(m_parts[p].points[m_parts[p].corners[i + 2]].at);
            fill(a, b, c, size.width(), size.height(), [&](int at, float z, float u, float v) {
                if (z > into[size_t(at)].z)
                    into[size_t(at)] = {z, int(p), a.normal * (1 - u - v) + b.normal * u + c.normal * v};
            });
        }
    }
    // In the middle of a piece of it with nothing else around, and not next to another label.
    QList<QPointF> taken;
    for (qsizetype p = 0; p < m_parts.size(); ++p) {
        const Part &part = m_parts[p];
        if (part.label.isEmpty())
            continue;
        const std::vector<Seen> &in = part.glass ? glass : solid;
        const int width = size.width(), height = size.height();
        // How far it is to something else, in steps: from above and the left, and then back.
        std::vector<int> room(in.size(), 0);
        QPointF sum;
        int count = 0;
        const auto at = [&](int x, int y) { return x < 0 || y < 0 || x >= width || y >= height ? 0 : room[size_t(y) * width + x]; };
        for (int y = 0; y < height; ++y)
            for (int x = 0; x < width; ++x) {
                const size_t i = size_t(y) * width + x;
                // Glass over something says more where there is nothing behind it.
                if (in[i].part != p || (part.glass && solid[i].part >= 0))
                    continue;
                room[i] = 1 + qMin(at(x - 1, y), at(x, y - 1));
                sum += QPointF(x, y);
                ++count;
            }
        QVector3D found;
        for (const Point &point : part.points)
            found += point.at / float(part.points.size());
        double best = -std::numeric_limits<double>::max();
        QPointF place;
        for (int y = height - 1; y >= 0; --y)
            for (int x = width - 1; x >= 0; --x) {
                const size_t i = size_t(y) * width + x;
                if (room[i] == 0)
                    continue;
                room[i] = qMin(room[i], 1 + qMin(at(x + 1, y), at(x, y + 1)));
                double score = qMin(room[i], 24) * 2.5 - std::hypot(x - sum.x() / count, y - sum.y() / count) * 0.3;
                for (const QPointF &other : std::as_const(taken))
                    score -= qMax(0.0, 36 - std::hypot(x - other.x(), y - other.y())) * 1.5;
                if (score > best) {
                    best = score;
                    found = in[i].at;
                    place = QPointF(x, y);
                }
            }
        if (count > 0)
            taken << place;
        m_labelled << found;
    }
}

QList<QPointF> Scene::places(const QSize &size, const View &view) const {
    const Camera eye = camera(size, view);
    QList<QPointF> all;
    for (const QVector3D &point : m_labelled) {
        const QVector3D v = point - m_center;
        const double x = v.x() * eye.sideCos + v.z() * eye.sideSin, z1 = -v.x() * eye.sideSin + v.z() * eye.sideCos;
        const double y = v.y() * eye.heightCos - z1 * eye.heightSin, z = v.y() * eye.heightSin + z1 * eye.heightCos, closer = eye.away / (eye.away - z);
        all << QPointF(eye.middle.x() + x * closer * eye.scale, eye.middle.y() - y * closer * eye.scale);
    }
    return all;
}
