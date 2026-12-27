#pragma once

#include <QColor>
#include <QHash>
#include <QObject>
#include <QPoint>
#include <QPointer>
#include <QQuickWindow>
#include <QRect>
#include <QString>

class QQmlEngine;
class QQuickTextDocument;

// The things the panel needs that QML has no way to do: let clicks through
// everywhere it isn't drawn, find out where the compositor put it, which a
// Wayland window is never told, and give an answer the theme's looks.
class PanelWindow : public QObject {
    Q_OBJECT
    // The window's top left corner in the global layout.
    Q_PROPERTY(QPoint position READ position NOTIFY positionChanged)

public:
    // Tests pass their own directory with a .socket.sock in it.
    explicit PanelWindow(const QString &hyprland = {}, QObject *parent = nullptr);

    // Makes "panelWindow" known to the QML, and keeps the QML off the network:
    // an answer is written by a model that reads whatever is on screen, and a
    // picture in it would be fetched from an address of its choosing. Call it
    // before loading Main.qml.
    static void setUp(QQmlEngine *engine);

    QPoint position() const { return m_position; }

    // Only box, in the window's own coordinates, takes clicks; nothing does
    // while clickThrough.
    Q_INVOKABLE void setInput(QQuickWindow *window, const QRect &box, bool clickThrough);
    // Looks up position again. margin is how far below the bar it was asked to
    // be, or from the bottom when it is low.
    Q_INVOKABLE void locate(QQuickWindow *window, const QString &scope, int margin, bool low = false);

    // Links in the given colour, bold no heavier than the rest of the panel has
    // it, and lists a little in from the edge instead of a lot.
    Q_INVOKABLE void dress(QQuickTextDocument *answer, const QColor &link) const;

    bool eventFilter(QObject *watched, QEvent *event) override;

signals:
    void positionChanged();

private:
    void apply();
    void setPosition(const QPoint &position);

    QString m_hyprland;
    QPointer<QQuickWindow> m_window;
    QRegion m_input;
    bool m_applied = false;
    QPoint m_position;
    QString m_monitor;
    // Where it was last time on each monitor: right until the answer is in.
    QHash<QString, QPoint> m_known;
};
