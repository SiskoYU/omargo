#pragma once

#include <QColor>
#include <QHash>
#include <QObject>
#include <QPoint>
#include <QPointer>
#include <QQuickWindow>
#include <QRect>
#include <QString>
#include <QUrl>

struct wl_callback;
class QQmlEngine;
class QQuickTextDocument;

// The things the panel needs that QML has no way to do: let clicks through
// everywhere it isn't drawn, find out where the compositor put it, which a
// Wayland window is never told, and give an answer the theme's looks.
class PanelWindow : public QObject {
    Q_OBJECT
    // The window's top left corner in the global layout.
    Q_PROPERTY(QPoint position READ position NOTIFY positionChanged)
    // The compositor said so, and it isn't a guess. Without a compositor to ask
    // the guess is all there is.
    Q_PROPERTY(bool found READ found NOTIFY positionChanged)

public:
    // Tests pass their own directory with a .socket.sock in it.
    explicit PanelWindow(const QString &hyprland = {}, QObject *parent = nullptr);
    ~PanelWindow() override;

    // Makes "panelWindow" known to the QML, and keeps the QML off the network:
    // an answer is written by a model that reads whatever is on screen, and a
    // picture in it would be fetched from an address of its choosing. Call it
    // before loading Main.qml.
    static PanelWindow *setUp(QQmlEngine *engine);

    QPoint position() const { return m_position; }
    bool found() const { return m_found; }

    // Only box and what hangs under it, in the window's own coordinates, take
    // clicks; nothing does while clickThrough.
    Q_INVOKABLE void setInput(QQuickWindow *window, const QRect &box, bool clickThrough, const QRect &hanging = {});
    // Looks up position, now and whenever the compositor says that it may have
    // changed. margin is how far below the bar it was asked to be, or from the
    // bottom when it is low.
    Q_INVOKABLE void locate(QQuickWindow *window, const QString &scope, int margin, bool low = false);

    // Fills a document with an answer, which is Markdown, made fit for a small
    // panel: a heading is a bold line, tags show as the text they are, links
    // have the given colour, and a picture is a link to it and is never opened,
    // not even one on this PC.
    Q_INVOKABLE void write(QQuickTextDocument *page, const QString &answer, const QColor &link) const;

    // Opens a link or a file, and says when the panel can go. Qt first asks the
    // compositor for leave, in the name of the window with the keyboard. When that
    // window goes before the answer is in, nothing opens, and nothing says so.
    Q_INVOKABLE void open(const QUrl &url);

public slots:
    // What Hyprland says that happened: a surface is only there to be found once
    // it says so, and another one that comes or goes may push it aside.
    void happened(const QString &event, const QString &about);

public:
    bool eventFilter(QObject *watched, QEvent *event) override;

signals:
    void positionChanged();
    void opened();

private:
    void apply();
    void setPosition(const QPoint &position, bool found);
    void ask();
    void forget();

    QString m_hyprland;
    QPointer<QQuickWindow> m_window;
    wl_callback *m_opening = nullptr; // Until the compositor got to it.
    QRegion m_input;
    bool m_applied = false;
    QPoint m_position;
    bool m_found = false;
    int m_asked = 0;
    // What locate() was last asked about.
    QPointer<QQuickWindow> m_located;
    QString m_scope, m_monitor, m_place;
    // Where it was last time on each monitor: right until the answer is in.
    QHash<QString, QPoint> m_known;
};
