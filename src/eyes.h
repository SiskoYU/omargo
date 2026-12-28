#pragma once

#include <QImage>
#include <QObject>
#include <QStringList>
#include <QThread>

#include <atomic>
#include <functional>

#include "types.h"

class Hyprland;

// Looks at the desktop: a picture of a monitor or a window, together with what
// the accessibility tree says is in the window in front. The two are fetched at
// the same time, each on its own thread, and all answers arrive on this one.
class Eyes : public QObject {
    Q_OBJECT

public:
    struct Request {
        QString view = "screen"; // Or "window": only the window in front.
        QString monitor; // By name; empty is the one with the window in front.
        // Only this part of it, in the global layout, for a closer look.
        QRect area;
        // How long the picture's longest side may be, and what it is encoded as.
        int longest = 1568;
        bool lossless = false;
        // Omargo's own panel: what is behind it is shown instead.
        QList<QRect> cover;
        QStringList privateApps;
        // After a step: wait until the screen has stopped changing.
        bool settle = false;
    };
    // A close look at one spot, right before pressing there.
    struct Inspection {
        // The surroundings, at full size, for reading what is on the button.
        // Null when no picture could be taken.
        QImage crop;
        // The same for a whole dialog around it, for what an "OK" is about. It
        // knows how sharp it is, by its device pixel ratio.
        QImage dialog;
        // Still looks like it did in the observation.
        bool same = true;
        Element element;
    };

    explicit Eyes(Hyprland *hyprland, QObject *parent = nullptr);
    ~Eyes() override;

    // A null observation comes with the reason. A later look() or cancel()
    // makes an earlier one that is still settling hurry up.
    virtual void look(const Request &request, std::function<void(const Observation &, const QString &error)> done);
    // element is the one that is meant, when the model named one.
    virtual void inspect(const Observation &seen, const QPoint &point, const Element &element, const Window &window,
                         const QList<QRect> &cover, std::function<void(const Inspection &)> done);
    // What has the keyboard in window right now, when the tree says.
    virtual void focused(const Window &window, std::function<void(const Element &)> done);
    void cancel() { ++m_generation; }

    // How different two pictures of the same size look, 0 to 255, at a glance.
    static qreal difference(const QImage &one, const QImage &other);
    // Blacks out the windows nobody may see, in a picture of region.
    static void mask(QImage *picture, const QRect &region, const QList<Window> &windows, const QStringList &privateApps);

private:
    void lookNow(const Request &request, std::function<void(const Observation &, const QString &error)> done);

    struct Camera;
    struct Tree;
    Hyprland *m_hyprland;
    QThread m_cameraThread, m_treeThread;
    Camera *m_camera = nullptr;
    Tree *m_tree = nullptr;
    std::atomic<int> m_generation{0};
};
