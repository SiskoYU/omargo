#include "coordinates.h"

#include <QtMath>

namespace {

bool isWithin(double value, double most) { return qIsFinite(value) && value >= 0 && value <= most; }

// "0.74, 0.75" is somebody writing from 0 to 1 after all. As thousandths it would
// be the very corner of the picture, where there is always something to click.
bool isFraction(double value) { return value > 0 && value < 1; }
bool isOtherScale(const QPointF &written) { return written.x() <= 1 && written.y() <= 1 && (isFraction(written.x()) || isFraction(written.y())); }

double pixelOf(double value, int size) { return qMin(size - 1, qFloor(value * size / Coordinates::full)); }

} // namespace

std::optional<QPointF> Coordinates::point(Units units, const QPointF &written, const QSize &picture) {
    if (picture.isEmpty())
        return {};
    if (units == Units::Normalized) {
        if (!isWithin(written.x(), full) || !isWithin(written.y(), full) || isOtherScale(written))
            return {};
        return QPointF(pixelOf(written.x(), picture.width()), pixelOf(written.y(), picture.height()));
    }
    if (!isWithin(written.x(), picture.width()) || !isWithin(written.y(), picture.height())
        || written.x() >= picture.width() || written.y() >= picture.height())
        return {};
    // The pixel it falls in. With a fraction the last one could reach the next monitor.
    return QPointF(qFloor(written.x()), qFloor(written.y()));
}

std::optional<QRectF> Coordinates::area(Units units, const QRectF &written, const QSize &picture) {
    if (picture.isEmpty())
        return {};
    const bool normalized = units == Units::Normalized;
    const double right = normalized ? full : picture.width(), bottom = normalized ? full : picture.height();
    if (!qIsFinite(written.x()) || !qIsFinite(written.y()) || !qIsFinite(written.width()) || !qIsFinite(written.height()) || written.width() <= 0 || written.height() <= 0)
        return {};
    // In pixels, what sticks out over an edge is cut off below.
    if (normalized && (!isWithin(written.x(), right) || !isWithin(written.y(), bottom) || !isWithin(written.width(), right) || !isWithin(written.height(), bottom)
                       || (written.width() <= 1 && written.height() <= 1 && written.x() <= 1 && written.y() <= 1)))
        return {};
    // Edges lie between the pixels, so unlike a point they aren't rounded to one.
    const double sx = picture.width() / right, sy = picture.height() / bottom;
    const QRectF part = QRectF(written.x() * sx, written.y() * sy, written.width() * sx, written.height() * sy)
        & QRectF(QPointF(), QSizeF(picture));
    return part.isEmpty() ? std::nullopt : std::optional(part);
}

QPoint Coordinates::written(Units units, const QPoint &pixel, const QSize &picture) {
    if (units == Units::Pixels || picture.isEmpty())
        return pixel;
    // The middle of the pixel, so that it comes back as the same one or the next.
    return {qBound(0, qRound((pixel.x() + 0.5) * full / picture.width()), full), qBound(0, qRound((pixel.y() + 0.5) * full / picture.height()), full)};
}
