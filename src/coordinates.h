#pragma once

#include <QPointF>
#include <QRectF>
#include <QSize>

#include <optional>

// How a model writes a place in a picture.
enum class Units {
    Pixels, // Of that picture, from its top left corner.
    Normalized, // From 0 to 1000 along each side, whatever its size.
};

// The one way from what a model writes to the pixels of the picture it was
// shown, and back. Which units it uses is agreed before it is asked anything;
// what comes back is never read in another one because that would fit better.
class Coordinates {
public:
    static constexpr int full = 1000;

    // The pixel a point falls in. Nothing when it isn't in the picture, or is
    // plainly written in other units than agreed.
    static std::optional<QPointF> point(Units units, const QPointF &written, const QSize &picture);
    // The part of the picture an area covers, up to its far edges. Nothing when
    // it is empty or begins outside.
    static std::optional<QRectF> area(Units units, const QRectF &written, const QSize &picture);
    // How a pixel is written for the model.
    static QPoint written(Units units, const QPoint &pixel, const QSize &picture);
};
