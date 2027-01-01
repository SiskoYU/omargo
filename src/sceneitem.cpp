#include "sceneitem.h"

#include <QFontMetricsF>
#include <QJsonObject>
#include <QPainter>
#include <QPainterPath>
#include <QPointer>
#include <QQuickWindow>
#include <QThreadPool>
#include <QtMath>

namespace {

constexpr qreal padding = 18, gap = 9, widest = 180;
constexpr int everyMs = 40;
// One that takes longer than that lets the PC be for as long as it took, up to this.
constexpr qint64 longestRest = 1000;
// Nobody looks at it for longer without asking something, and then it may rest.
constexpr qint64 movesFor = 180000;

QFont titleFont(QFont font) {
    font.setPixelSize(qMax(1, qRound(font.pixelSize() * 1.25)));
    font.setWeight(QFont::DemiBold);
    return font;
}

QSizeF sizeOf(const QString &label, const QFont &font, qreal within) {
    const QRectF box = QFontMetricsF(font).boundingRect(QRectF(0, 0, within - 2 * gap, 1000), Qt::TextWordWrap | Qt::AlignLeft, label);
    return {qCeil(box.width()) + 2 * gap + 1, qCeil(box.height()) + 9.0};
}

qreal columnFor(const Scene &scene, const QSizeF &size, const QFont &font) {
    qreal width = 0;
    const qreal most = qMin(widest, size.width() * 0.26);
    for (const QString &label : scene.labels())
        width = qMax(width, sizeOf(label, font, most).width());
    return width;
}

} // namespace

SceneItem::SceneItem(QQuickItem *parent) : QQuickPaintedItem(parent) {
    m_font.setPixelSize(14);
    m_timer.setSingleShot(true);
    connect(&m_timer, &QTimer::timeout, this, &SceneItem::next);
    connect(this, &SceneItem::changed, this, [this] { m_timer.start(0); });
    connect(this, &QQuickItem::visibleChanged, this, [this] { m_timer.start(0); });
}

void SceneItem::registerType() { qmlRegisterType<SceneItem>("Omargo.Scene", 1, 0, "SceneItem"); }

void SceneItem::setModel(const QVariantMap &model) {
    if (model == m_model)
        return;
    m_model = model;
    QString error;
    m_scene = std::make_shared<Scene>(Scene::read(QJsonObject::fromVariantMap(model), &error));
    // With a part more it goes on turning from where it was, and is there all the time.
    if (m_picture.isNull() || m_since.elapsed() >= movesFor)
        m_since.start();
    emit changed();
}

void SceneItem::geometryChange(const QRectF &now, const QRectF &before) {
    QQuickPaintedItem::geometryChange(now, before);
    if (now.size() != before.size())
        m_timer.start(0);
}

Scene::View SceneItem::after(const Scene &scene, qint64 milliseconds) {
    Scene::View view = scene.rest();
    const double seconds = milliseconds / 1000.0;
    view.side += scene.turnsRound() ? seconds * 20 : Scene::swings * std::sin(seconds * 2 * M_PI / 11);
    view.spun = seconds * 70;
    return view;
}

void SceneItem::next() {
    if (!isVisible() || m_scene->isEmpty() || width() < 1 || height() < 1)
        return;
    if (m_busy) {
        m_again = true;
        return;
    }
    const qreal ratio = window() ? window()->effectiveDevicePixelRatio() : 1;
    const QSize size = (room(*m_scene, {width(), height()}, style()).size() * ratio).toSize();
    const Scene::View view = m_moving ? after(*m_scene, qMin(m_since.elapsed(), movesFor)) : m_scene->rest();
    m_busy = true;
    m_again = false;
    QThreadPool::globalInstance()->start([self = QPointer(this), app = QPointer(QCoreApplication::instance()), scene = m_scene, size, view] {
        QElapsedTimer since;
        since.start();
        const QImage picture = scene->picture(size, view);
        if (!app)
            return;
        QMetaObject::invokeMethod(app, [self, scene, view, picture, took = since.elapsed()] {
            if (!self)
                return;
            self->m_busy = false;
            // Another one came while this was being made.
            if (scene == self->m_scene) {
                self->m_picture = picture;
                self->m_shown = scene;
                self->m_view = view;
                self->update();
            }
            if (self->m_again || scene != self->m_scene)
                self->m_timer.start(0);
            else if (self->m_moving && self->m_since.elapsed() < movesFor)
                self->m_timer.start(took > everyMs ? int(qMin(took, longestRest)) : everyMs - int(self->m_since.elapsed() % everyMs));
        }, Qt::QueuedConnection);
    });
}

QRectF SceneItem::room(const Scene &scene, const QSizeF &size, const Style &style) {
    const qreal column = columnFor(scene, size, style.font), side = padding + (column > 0 ? column + padding : 0);
    const qreal top = padding + (scene.title().isEmpty() ? 0 : QFontMetricsF(titleFont(style.font)).height() + gap);
    return QRectF(side, top, qMax(1.0, size.width() - 2 * side), qMax(1.0, size.height() - top - padding));
}

void SceneItem::draw(QPainter *painter, const Scene &scene, const QSizeF &size, const Scene::View &view, const QImage &picture, const Style &style) {
    painter->setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform | QPainter::TextAntialiasing);
    QColor surface = style.surface;
    surface.setAlphaF(0.93f);
    painter->setPen(QPen(style.edge, 1));
    painter->setBrush(surface);
    painter->drawRoundedRect(QRectF(QPointF(0.5, 0.5), size - QSizeF(1, 1)), style.radius, style.radius);
    const QRectF place = room(scene, size, style);
    if (!scene.title().isEmpty()) {
        painter->setFont(titleFont(style.font));
        painter->setPen(style.ink);
        const QRectF line(padding, padding - 2, size.width() - 2 * padding, place.top() - padding);
        painter->drawText(line, Qt::AlignHCenter | Qt::AlignTop, QFontMetricsF(painter->font()).elidedText(scene.title(), Qt::ElideRight, line.width()));
    }
    painter->drawImage(place, picture);

    // The names go to the nearest side, half of them to each, in the order of what they
    // are about: so no line crosses another while it stands still.
    const QStringList labels = scene.labels();
    const QSize asked = place.size().toSize();
    const QList<QPointF> still = scene.places(asked, scene.rest()), now = scene.places(asked, view);
    QList<QColor> colors;
    for (const Scene::Part &part : scene.parts())
        if (!part.label.isEmpty())
            colors << part.color;
    QList<int> order(labels.size());
    std::iota(order.begin(), order.end(), 0);
    std::stable_sort(order.begin(), order.end(), [&](int a, int b) { return still[a].x() < still[b].x(); });
    const qsizetype left = labels.size() == 1 ? (still[0].x() < asked.width() / 2.0 ? 1 : 0) : labels.size() / 2;
    const qreal column = columnFor(scene, size, style.font);
    painter->setFont(style.font);
    for (const bool onLeft : {true, false}) {
        QList<int> here = onLeft ? order.mid(0, left) : order.mid(left);
        std::stable_sort(here.begin(), here.end(), [&](int a, int b) { return still[a].y() < still[b].y(); });
        QList<QRectF> boxes;
        qreal top = place.top();
        for (const int i : here) {
            const QSizeF box = sizeOf(labels[i], style.font, qMin(widest, size.width() * 0.26));
            const qreal y = qMax(top, place.top() + still[i].y() - box.height() / 2);
            boxes << QRectF(QPointF(onLeft ? padding + column - box.width() : size.width() - padding - column, y), box);
            top = y + box.height() + 12;
        }
        // What went too far down pushes the others up again.
        qreal bottom = place.bottom();
        for (qsizetype i = boxes.size() - 1; i >= 0; --i) {
            boxes[i].moveBottom(qMin(bottom, boxes[i].bottom()));
            bottom = boxes[i].top() - 12;
        }
        for (qsizetype i = 0; i < boxes.size(); ++i) {
            const QPointF from(onLeft ? boxes[i].right() : boxes[i].left(), boxes[i].center().y()), to = place.topLeft() + now[here[i]];
            QPainterPath line(from);
            line.lineTo(from + QPointF(onLeft ? 10 : -10, 0));
            line.lineTo(to);
            painter->setBrush(Qt::NoBrush);
            painter->setPen(QPen(surface, 3.4, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            painter->drawPath(line);
            painter->setPen(QPen(style.ink, 1.3, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            painter->drawPath(line);
            painter->setPen(QPen(surface, 1.4));
            painter->setBrush(style.ink);
            painter->drawEllipse(to, 3.6, 3.6);
            QColor fill = style.surface;
            painter->setPen(QPen(colors[here[i]], 1.5));
            painter->setBrush(fill);
            painter->drawRoundedRect(boxes[i], qMin(6.0, style.radius), qMin(6.0, style.radius));
            painter->setPen(style.ink);
            painter->drawText(boxes[i].adjusted(gap, 0, -gap + 1, 0), Qt::AlignVCenter | Qt::AlignLeft | Qt::TextWordWrap, labels[here[i]]);
        }
    }
}

QImage SceneItem::still(const Scene &scene, const QSize &size, const Style &style) {
    QImage image(size, QImage::Format_RGB32);
    image.fill(style.surface);
    QPainter painter(&image);
    draw(&painter, scene, size, scene.rest(), scene.picture(room(scene, size, style).size().toSize(), scene.rest()), style);
    return image;
}

void SceneItem::paint(QPainter *painter) {
    if (!m_shown->isEmpty() && !m_picture.isNull())
        draw(painter, *m_shown, {width(), height()}, m_view, m_picture, style());
}
