#pragma once

#include <QElapsedTimer>
#include <QFont>
#include <QQuickPaintedItem>
#include <QTimer>

#include <memory>

#include "scene.h"

// Shows a Scene on the desktop while it turns, with the names of its parts beside it. A
// picture is made on another thread, and the next one only when that is done.
class SceneItem : public QQuickPaintedItem {
    Q_OBJECT
    Q_PROPERTY(QVariantMap model READ model WRITE setModel NOTIFY changed)
    Q_PROPERTY(QColor surface MEMBER m_surface NOTIFY changed)
    Q_PROPERTY(QColor ink MEMBER m_ink NOTIFY changed)
    Q_PROPERTY(QColor edge MEMBER m_edge NOTIFY changed)
    Q_PROPERTY(qreal radius MEMBER m_radius NOTIFY changed)
    Q_PROPERTY(QFont font MEMBER m_font NOTIFY changed)
    Q_PROPERTY(bool moving MEMBER m_moving NOTIFY changed)

public:
    // How it looks around the model itself.
    struct Style {
        QColor surface{"#1d2027"}, ink{"#eef1f3"}, edge{"#5a616c"};
        qreal radius = 10;
        QFont font;
    };

    explicit SceneItem(QQuickItem *parent = nullptr);

    QVariantMap model() const { return m_model; }
    void setModel(const QVariantMap &model);
    void paint(QPainter *painter) override;

    // Where the model goes in the whole of it, next to the names.
    static QRectF room(const Scene &scene, const QSizeF &size, const Style &style);
    // All of it, with a picture of the model that was made for its room.
    static void draw(QPainter *painter, const Scene &scene, const QSizeF &size, const Scene::View &view, const QImage &picture, const Style &style);
    // The same as one picture, for the AI to see what became of it.
    static QImage still(const Scene &scene, const QSize &size, const Style &style);
    static Scene::View after(const Scene &scene, qint64 milliseconds);
    static void registerType();

signals:
    void changed();

protected:
    void geometryChange(const QRectF &now, const QRectF &before) override;

private:
    void next();
    Style style() const { return {m_surface, m_ink, m_edge, m_radius, m_font}; }

    QVariantMap m_model;
    std::shared_ptr<const Scene> m_scene = std::make_shared<Scene>(), m_shown = m_scene; // And the one that the picture is of.
    QColor m_surface{"#1d2027"}, m_ink{"#eef1f3"}, m_edge{"#5a616c"};
    qreal m_radius = 10;
    QFont m_font;
    bool m_moving = true, m_busy = false, m_again = false;
    QImage m_picture;
    Scene::View m_view;
    QTimer m_timer;
    QElapsedTimer m_since;
};
