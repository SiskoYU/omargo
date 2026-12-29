#pragma once

#include <QCoreApplication>
#include <QImage>
#include <QString>

#include <memory>

// Takes pictures of a monitor or of one window, straight from the compositor
// into memory: no helper program, no file, no encoding. On its own Wayland
// connection, and each call blocks for a frame or two, so it belongs on a
// worker thread, and always the same one.
class Capture {
    Q_DECLARE_TR_FUNCTIONS(Capture)

public:
    // Undoes the way a monitor hangs, a wl_output transform: a buffer comes as
    // the panel scans it out.
    static QImage upright(const QImage &image, uint32_t transform);

    Capture();
    ~Capture();
    Capture(const Capture &) = delete;
    Capture &operator=(const Capture &) = delete;

    // The monitor as it is now, the right way up, without the mouse pointer.
    QImage monitor(const QString &name);
    // One window as it is, whatever covers it, by the id Hyprland gives it.
    QImage window(const QString &stableId);
    QString error() const;
    // Whatever is being waited for ends, and nothing more is taken. From any thread.
    void stop();

private:
    struct Private;
    std::unique_ptr<Private> d;
};
