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
    Q_PROPERTY(bool bare MEMBER m_bare NOTIFY changed)
    // It goes by: then nobody sees whether it is as sharp as can be.
    Q_PROPERTY(bool passing READ passing WRITE setPassing NOTIFY changed)
    // It was on the screen already, drawn by another one of these.
    Q_PROPERTY(bool goesOn MEMBER m_goesOn)
    Q_PROPERTY(qreal lean READ lean NOTIFY changed)

public:
    // How it looks around the model itself.
    struct Style {
        QColor surface{"#1d2027"}, ink{"#eef1f3"}, edge{"#5a616c"};
        qreal radius = 10;
        QFont font;
        bool bare = false; // Only the model, as it is when it goes over the screen.
    };

    explicit SceneItem(QQuickItem *parent = nullptr);
    ~SceneItem() override;

    QVariantMap model() const { return m_model; }
    void setModel(const QVariantMap &model);
    bool passing() const { return m_passing; }
    void setPassing(bool passing);
    qreal lean() const { return leanOf(*m_scene); }
    void paint(QPainter *painter) override;

    // Where the model goes in the whole of it, next to the names.
    static QRectF room(const Scene &scene, const QSizeF &size, const Style &style);
    // All of it, with a picture of the model that was made for its room.
    static void draw(QPainter *painter, const Scene &scene, const QSizeF &size, const Scene::View &view, const QImage &picture, const Style &style);
    // The same as one picture, for the AI to see what became of it.
    static QImage still(const Scene &scene, const QSize &size, const Style &style);
    static Scene::View after(const Scene &scene, qint64 milliseconds, bool bare = false);
    // What lies flat in it, from left to right, goes down by this many degrees in a picture
    // that is made from a little higher and from one side.
    static qreal leanOf(const Scene &scene);
    static void registerType();

signals:
    void changed();

protected:
    void geometryChange(const QRectF &now, const QRectF &before) override;
    void componentComplete() override;

private:
    void next();
    bool isAtRest() const { return !m_passing && m_since.elapsed() >= m_rests; }
    Style style() const { return {m_surface, m_ink, m_edge, m_radius, m_font, m_bare}; }

    QVariantMap m_model;
    std::shared_ptr<const Scene> m_scene = std::make_shared<Scene>(), m_shown = m_scene; // And the one that the picture is of.
    QColor m_surface{"#1d2027"}, m_ink{"#eef1f3"}, m_edge{"#5a616c"};
    qreal m_radius = 10;
    QFont m_font;
    bool m_moving = true, m_bare = false, m_passing = false, m_goesOn = false, m_busy = false, m_again = false;
    QImage m_picture;
    bool m_borrowed = false; // That is the one of another item.
    quint64 m_made = 0; // The last picture of all has the highest.
    Scene::View m_view;
    QTimer m_timer;
    QElapsedTimer m_since;
    qint64 m_rests; // How long after that it stands still.
};
