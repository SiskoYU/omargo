#pragma once

#include <QObject>
#include <QTimer>

class Hyprland;

// The desktop's own pointer, out of sight while Omargo's arrow is in its place,
// so that there is one to look at.
//
// And never none: hiding it is only ever borrowed. The line that hides it also
// starts a timer inside Hyprland that shows it again, and this keeps putting that
// off for as long as it is needed. When Omargo crashes or hangs, the pointer
// comes back by itself.
class RealPointer : public QObject {
    Q_OBJECT

public:
    explicit RealPointer(Hyprland *hyprland, QObject *parent = nullptr);
    ~RealPointer() override;

    // Only for when the arrow is on the screen. Where Hyprland won't have it, the
    // pointer just stays.
    void hide();
    // As the user had it, which can be hidden too.
    void show();

signals:
    // Hidden or shown, but by itself Hyprland looks at that only twice a second:
    // Hands::stir().
    void changed();

private:
    void take();
    void renew();
    void standOut();

    Hyprland *m_hyprland;
    QTimer m_renewal;
    // Also when Hyprland said no, or nothing: it may still have been on its way.
    bool m_borrowed = false;
};
