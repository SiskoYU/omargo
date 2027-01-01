#include "way.h"

#include <QtMath>

#include <algorithm>

namespace {

constexpr int mostPlaces = 1200;
constexpr double ease = 0.22; // The part of the way in which it gets up to speed, or slows down.

double lengthOf(const QPointF &of) { return std::hypot(of.x(), of.y()); }
QPointF placeOf(const Whereabouts &is) { return {is.x, is.y}; }

// How far a point is from the nearest side of it; 0 is inside.
double awayFrom(const QRectF &area, const QPointF &at) {
    return std::hypot(qMax(0.0, qMax(area.left() - at.x(), at.x() - area.right())), qMax(0.0, qMax(area.top() - at.y(), at.y() - area.bottom())));
}

// From -180 up to 180.
double turnOf(double degrees) { return degrees - 360 * std::floor((degrees + 180) / 360); }

// The middle of what comes before and after each, and at the ends what it was.
void soften(QList<double> *all, qsizetype reach) {
    const QList<double> was = *all;
    QList<double> sums(was.size() + 1);
    for (qsizetype i = 0; i < was.size(); ++i)
        sums[i + 1] = sums[i] + was[i];
    for (qsizetype i = 0; i < was.size(); ++i) {
        const qsizetype by = qMin(reach, qMin(i, was.size() - 1 - i));
        (*all)[i] = (sums[i + by + 1] - sums[i - by]) / double(2 * by + 1);
    }
}

// Through all the points as a pen would go, see path() in Marks.js.
QList<QPointF> flowing(const QList<QPointF> &points, bool closed) {
    const qsizetype n = points.size();
    const auto at = [&](qsizetype i) { return closed ? points[(i + n - 1) % (n - 1)] : points[qBound<qsizetype>(0, i, n - 1)]; };
    QList<QPointF> line{points.first()};
    for (qsizetype i = 0; i + 1 < n; ++i) {
        const QPointF before = at(i - 1), from = at(i), to = at(i + 1), after = at(i + 2);
        const double way = lengthOf(to - from);
        const auto lean = [way](const QPointF &a, const QPointF &b) {
            const double length = lengthOf(b - a);
            return length > 0 ? (b - a) / length * qMin(length / 6, way / 2.5) : QPointF();
        };
        const QPointF one = n < 3 ? from + (to - from) / 3 : from + lean(before, to), other = n < 3 ? to - (to - from) / 3 : to - lean(from, after);
        const int steps = qBound(4, qCeil(way / 6), 400);
        for (int k = 1; k <= steps; ++k) {
            const double t = double(k) / steps, s = 1 - t;
            line << from * (s * s * s) + one * (3 * s * s * t) + other * (3 * s * t * t) + to * (t * t * t);
        }
    }
    return line;
}

// How far it is after a part of the time: at one speed, but for where it sets off or comes
// to a stand before their eyes.
double eased(double time, bool in, bool out) {
    const double a = in ? ease : 0, b = out ? ease : 0, all = 1 - a / 2 - b / 2;
    if (time < a)
        return time * time / (2 * a) / all;
    if (time > 1 - b)
        return 1 - (1 - time) * (1 - time) / (2 * b) / all;
    return (time - a / 2) / all;
}
// When it is that far.
double timeOf(double part, bool in, bool out) {
    double from = 0, to = 1;
    for (int i = 0; i < 40; ++i) {
        const double half = (from + to) / 2;
        (eased(half, in, out) < part ? from : to) = half;
    }
    return to;
}

} // namespace

struct Way::Laid {
    Asked asked;
    QPointF middle;
    double reach = 0; // From its middle to what is farthest from that.
    QList<QPointF> line;
    double length = 0;
    int takes = 0;
    bool startsOut = false, endsOut = false, closed = false; // Out is off every screen.
    QList<Place> places, back; // One after the other at the same distance.
    // Whether it gets up to speed first, and slows down. Round and round it never stands still.
    bool setsOff(bool returning) const { return !(returning ? endsOut : startsOut) && !round(); }
    bool comesToAStand(bool returning) const { return !(returning ? startsOut : endsOut) && !round(); }
    bool round() const { return closed && asked.times != 1 && !asked.back; }
    qint64 once() const { return qint64(takes) * (asked.back ? 2 : 1); }
};

Way::Way(const Asked &asked, const QPointF &middle, double reach, const QList<QRect> &screens) : Way(asked, middle, reach, screens, nullptr) {}

Way::Way(const Asked &asked, const QPointF &middle, double reach, const QList<QRect> &screens, const Laid *before) {
    if (asked.points.isEmpty() || screens.isEmpty())
        return;
    auto laid = std::make_shared<Laid>();
    laid->asked = asked;
    laid->middle = middle;
    laid->reach = reach;
    const auto sizeAt = [&asked](double part) {
        if (asked.sizes.isEmpty())
            return 1.0;
        const double at = part * double(asked.sizes.size() - 1);
        const qsizetype one = qsizetype(std::floor(at)), next = qMin(one + 1, asked.sizes.size() - 1);
        return asked.sizes[one] + (asked.sizes[next] - asked.sizes[one]) * (at - double(one));
    };
    const auto isClear = [&](const QPointF &at, double reach) {
        return std::all_of(screens.begin(), screens.end(), [&](const QRect &screen) { return awayFrom(screen, at) >= reach; });
    };
    const auto isOutside = [&](const QPointF &at) {
        return std::none_of(screens.begin(), screens.end(), [&](const QRect &screen) { return QRectF(screen).contains(at); });
    };
    // An end that is off the screen is where nothing of it is left there, and no farther:
    // nobody waits for what can't be seen.
    const auto putOut = [&](const QPointF &from, const QPointF &end, double reach) {
        const double far = lengthOf(end - from);
        if (!isOutside(end) || far < 1)
            return end;
        constexpr double step = 4, most = 40000;
        const QPointF way = (end - from) / far;
        double last = -1;
        for (double at = 0; at <= far; at += step)
            if (!isClear(from + way * at, reach))
                last = at;
        if (last < 0)
            return end;
        double at = last;
        while (at < most && !isClear(from + way * at, reach))
            at += step;
        return from + way * at;
    };
    QList<QPointF> points = before ? before->line : QList<QPointF>{asked.points.first()};
    for (const QPointF &point : before ? QList<QPointF>() : asked.points)
        if (lengthOf(point - points.last()) >= 1)
            points << point;
    const qsizetype last = points.size() - 1;
    if (last > 0 && !(before && before->closed)) {
        points[0] = putOut(points[1], points[0], laid->reach * sizeAt(0));
        points[last] = putOut(points[last - 1], points[last], laid->reach * sizeAt(1));
    }
    laid->closed = before ? before->closed : last > 2 && lengthOf(points[last] - points[0]) < 3;
    laid->startsOut = isClear(points[0], laid->reach * sizeAt(0));
    laid->endsOut = isClear(points[last], laid->reach * sizeAt(1));

    // Places at the same distance from each other, so that it goes at one speed.
    const QList<QPointF> line = laid->line = last > 0 && !before ? flowing(points, laid->closed) : points;
    QList<double> far{0};
    for (qsizetype i = 1; i < line.size(); ++i)
        far << far.last() + lengthOf(line[i] - line[i - 1]);
    const double length = laid->length = far.last();
    // What stays where it is can still become larger and smaller.
    const qsizetype count = last > 0 ? qBound(24, qCeil(length / 6), mostPlaces) : asked.sizes.size() > 1 ? 120 : 1;
    QList<QPointF> at;
    for (qsizetype i = 0, k = 0; i <= count; ++i) {
        const double want = length * double(i) / double(count);
        while (k + 2 < far.size() && far[k + 1] < want)
            ++k;
        const double part = k + 1 < far.size() && far[k + 1] > far[k] ? qBound(0.0, (want - far[k]) / (far[k + 1] - far[k]), 1.0) : 0;
        at << (k + 1 < line.size() ? line[k] + (line[k + 1] - line[k]) * part : line.first());
    }
    laid->takes = asked.takes > 0 ? asked.takes : int(qBound(1200.0, length / 450 * 1000, 20000.0));

    const auto laidOut = [&](const QList<QPointF> &at, bool backwards) {
        const qsizetype n = at.size();
        QList<double> turned(n, 0), flip(n, 1);
        if (!asked.front.isEmpty() && length > 0) {
            // Where it goes at each place, without a jump from one side to the other.
            QList<double> towards;
            for (qsizetype i = 0; i < n; ++i) {
                const QPointF way = at[qMin(i + 2, n - 1)] - at[qMax<qsizetype>(i - 2, 0)];
                const double now = lengthOf(way) > 0 ? qRadiansToDegrees(std::atan2(way.y(), way.x())) : towards.value(i - 1, 0);
                towards << (i == 0 ? now : towards.last() + turnOf(now - towards.last()));
            }
            if (asked.front == "up" || asked.front == "down") {
                for (qsizetype i = 0; i < n; ++i)
                    turned[i] = turnOf(towards.first() + (asked.front == "up" ? 90 : -90)) + towards[i] - towards.first();
            } else {
                // It stays upright on its way back, as if it turned round. Only in a whole
                // circle it goes over its head.
                const bool circles = std::abs(towards.last() - towards.first()) >= 300;
                const auto side = [&](qsizetype i) { return std::cos(qDegreesToRadians(towards[i])); };
                double facing = 1;
                for (qsizetype i = 0; i < n; ++i)
                    if (std::abs(side(i)) > 0.15) {
                        facing = side(i) > 0 ? 1 : -1;
                        break;
                    }
                const double first = turnOf(towards.first() - (facing > 0 ? 0 : 180));
                for (qsizetype i = 0; i < n; ++i) {
                    if (!circles && side(i) * facing < -0.15)
                        facing = -facing;
                    flip[i] = asked.front == "left" ? -facing : facing;
                    turned[i] = circles ? first + towards[i] - towards.first() : turnOf(towards[i] - (facing > 0 ? 0 : 180));
                }
            }
            const qsizetype reach = qBound<qsizetype>(qsizetype(2), qsizetype(qCeil(90 / qMax(0.1, length / double(count)))), n / 8);
            for (int again = 0; again < 2; ++again) {
                soften(&turned, reach);
                soften(&flip, reach);
            }
        }
        QList<Place> places;
        for (qsizetype i = 0; i < n; ++i) {
            const double part = double(i) / double(qMax<qsizetype>(1, n - 1));
            Place place;
            place.x = at[i].x();
            place.y = at[i].y();
            place.turned = turned[i];
            place.flip = flip[i];
            place.size = sizeAt(backwards ? 1 - part : part);
            places << place;
        }
        return places;
    };
    laid->places = laidOut(at, false);
    if (asked.back) {
        std::reverse(at.begin(), at.end());
        laid->back = laidOut(at, true);
        // It turns round at each end, before it goes the other way.
        const auto turnRound = [](QList<Place> *from, const Place &to) {
            const qsizetype n = from->size(), over = n / 9;
            // The short way round, also after a loop.
            const double turned = from->last().turned + turnOf(to.turned - from->last().turned);
            for (qsizetype i = n - 1 - over; i < n; ++i) {
                const double part = double(i - (n - 1 - over)) / double(qMax<qsizetype>(1, over)), smooth = part * part * (3 - 2 * part);
                (*from)[i].turned += (turned - (*from)[i].turned) * smooth;
                (*from)[i].flip += (to.flip - (*from)[i].flip) * smooth;
            }
        };
        const Place first = laid->places.first();
        turnRound(&laid->places, laid->back.first());
        turnRound(&laid->back, first);
    }
    m_laid = laid;
}

bool Way::operator==(const Way &other) const {
    return m_laid == other.m_laid || (m_laid && other.m_laid && m_laid->asked == other.m_laid->asked && m_laid->middle == other.m_laid->middle && qFuzzyCompare(1 + m_laid->reach, 1 + other.m_laid->reach));
}

void Way::begin(int id, qint64 now) {
    m_id = id;
    m_began = now;
    m_stopped = 0;
}

void Way::stop(qint64 now) {
    // At the end of its way it has stopped already, also when that is off the screen.
    if (m_stopped == 0 && (isEndless() || now < ends()))
        m_stopped = now;
}

Way Way::reaching(double reach, const QList<QRect> &screens, qint64 now) const {
    if (!m_laid)
        return {};
    // An end that is off the screen is farther away now. It takes as long as it did.
    Asked asked = m_laid->asked;
    asked.takes = m_laid->takes;
    Way way(asked, m_laid->middle, reach, screens, m_laid.get());
    way.m_id = m_id;
    way.m_began = m_began;
    way.m_stopped = m_stopped;
    const qint64 when = m_stopped > 0 ? qMin(now, m_stopped) : now;
    if (!way.m_laid || m_began == 0 || when <= m_began + asked.waits || (m_stopped == 0 && !isEndless() && when >= ends()))
        return way;
    // But what is on its way stays where it is, so for that it is as if it began at another time.
    const Laid &laid = *way.m_laid;
    const Stage is = stageAt(when);
    double part = is.part;
    if (laid.length > 0) {
        const QPointF more = is.returning ? placeOf(laid.places.last()) - placeOf(m_laid->places.last()) : placeOf(laid.places.first()) - placeOf(m_laid->places.first());
        part = qBound(0.0, (is.part * m_laid->length + lengthOf(more)) / laid.length, 1.0);
    }
    const double time = timeOf(part, laid.setsOff(is.returning), laid.comesToAStand(is.returning));
    way.m_began = when - asked.waits - is.rounds * laid.once() - (is.returning ? laid.takes : 0) - qRound64(time * laid.takes);
    return way;
}

QTransform Way::puts(qint64 now) const {
    const Place is = at(now, {});
    const double size = qMax(0.01, is.size);
    QTransform puts;
    puts.translate(is.x, is.y);
    puts.rotate(is.turned);
    // Halfway turning round it would be as thin as a line.
    puts.scale(is.flip < 0 ? -size : size, size);
    puts.translate(-middle().x(), -middle().y());
    return puts;
}

QPointF Way::middle() const { return m_laid ? m_laid->middle : QPointF(); }
double Way::reach() const { return m_laid ? m_laid->reach : 0; }
bool Way::sideways() const { return m_laid && (m_laid->asked.front == "right" || m_laid->asked.front == "left"); }
bool Way::leaves() const { return m_laid && (m_laid->asked.back ? m_laid->startsOut : m_laid->endsOut) && m_stopped == 0 && !isEndless(); }
bool Way::isEndless() const { return m_laid && m_laid->asked.times == 0 && m_stopped == 0; }
int Way::takes() const { return m_laid ? m_laid->takes : 0; }

qint64 Way::ends() const {
    if (!m_laid || isEndless())
        return 0;
    const qint64 whole = m_began + m_laid->asked.waits + qint64(m_laid->takes) * (m_laid->asked.back ? 2 : 1) * m_laid->asked.times;
    return m_stopped > 0 && (m_laid->asked.times == 0 || m_stopped < whole) ? m_stopped : whole;
}

Way::Stage Way::stageAt(qint64 now) const {
    const Asked &asked = m_laid->asked;
    const qint64 once = m_laid->once(), since = qMax<qint64>(0, (m_stopped > 0 ? qMin(now, m_stopped) : now) - m_began - asked.waits);
    Stage stage;
    stage.rounds = asked.times > 0 ? qMin<qint64>(since / once, asked.times - 1) : since / once;
    const qint64 into = qMin(since - stage.rounds * once, once);
    stage.returning = asked.back && into >= m_laid->takes;
    const double time = double(stage.returning ? into - m_laid->takes : into) / m_laid->takes;
    stage.part = qBound(0.0, eased(time, m_laid->setsOff(stage.returning), m_laid->comesToAStand(stage.returning)), 1.0);
    return stage;
}

Whereabouts Way::at(qint64 now, const QRectF &area) const {
    if (!m_laid)
        return {};
    const Stage stage = stageAt(now);
    const QList<Place> &places = stage.returning ? m_laid->back : m_laid->places;
    const double at = stage.part * double(places.size() - 1);
    const qsizetype one = qsizetype(std::floor(at)), next = qMin(one + 1, places.size() - 1);
    const double part = at - double(one);
    const Place &from = places[one], &to = places[next];
    const auto between = [part](double a, double b) { return a + (b - a) * part; };
    Place place;
    place.x = between(from.x, to.x);
    place.y = between(from.y, to.y);
    place.turned = between(from.turned, to.turned);
    place.flip = between(from.flip, to.flip);
    place.size = between(from.size, to.size);
    place.over = !isEndless() && now >= ends();
    place.here = awayFrom(area, {place.x, place.y}) < m_laid->reach * place.size;
    return place;
}

bool Way::reaches(const QRectF &area) const {
    return m_laid && std::any_of(m_laid->places.begin(), m_laid->places.end(), [&](const Place &place) { return awayFrom(area, {place.x, place.y}) < m_laid->reach * place.size; });
}
