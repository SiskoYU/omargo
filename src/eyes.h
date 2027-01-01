#pragma once

#include <QImage>
#include <QObject>
#include <QStringList>
#include <QThread>

#include <atomic>
#include <functional>
#include <optional>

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
        // Half the size the screen has, as long as that isn't under what text can still be
        // read at. Listed: when the app names its controls, see mayBeSmaller().
        enum class Smaller { Never, Listed, Always } smaller = Smaller::Never;
        bool lossless = false;
        // Omargo's own panel: what is behind it is shown instead.
        QList<QRect> cover;
        QStringList privateApps;
        // Where Omargo's own pointer is drawn. That it is there now, or was at the
        // time before, is no change.
        QRect own;
        // Omargo's own window with the steps. It changes with each of them, which
        // says nothing about the app.
        QRect steps;
        // Of own, the arrow alone, without what a press draws around it.
        QRect arrow;
        // Only a change in here counts; empty is anywhere.
        QRect within;
        // After a step: wait until the screen has stopped changing.
        bool settle = false;
        // It has changed since the last picture already, so only until it has stopped.
        bool moved = false;
        // The picture alone, without what the app says that is in it.
        bool bare = false;
        // At most so much of what a web page has out of view as well, in words.
        int further = 0;
    };
    // A close look at one spot, right before pressing there.
    struct Inspection {
        // The surroundings, at full size, for reading what is on the button, and
        // where in them the place itself is. Null when no picture could be taken.
        QImage crop;
        QPoint at;
        // The same for a whole dialog around it, for what an "OK" is about. It
        // knows how sharp it is, by its device pixel ratio.
        QImage dialog;
        // Still looks like it did in the observation.
        bool same = true;
        Element element;
        // What a click there would land on instead of the element, by its name.
        std::optional<QString> over;
        // Of a point that is no element's: what an open menu of the app in front
        // has there, which can hang over other windows. Invalid when it can't be
        // told what that is.
        std::optional<Element> menu;
    };

    explicit Eyes(Hyprland *hyprland, QObject *parent = nullptr);
    ~Eyes() override;

    // A null observation comes with the reason. A later look() or cancel()
    // makes an earlier one that is still settling hurry up.
    virtual void look(const Request &request, std::function<void(const Observation &, const QString &error)> done);
    // element is the one that is meant, when the model named one.
    virtual void inspect(const Observation &seen, const QPoint &point, const Element &element, const Window &window,
                         const QList<QRect> &cover, std::function<void(const Inspection &)> done);
    // What has the keyboard in window right now, when the tree says. Slow: the
    // app hadn't answered by then, which isn't that it has nothing to say. With
    // patience it gets a second for it.
    virtual void focused(const Window &window, std::function<void(const Element &, bool slow)> done, bool patient = false);
    // These three ask the app itself, and get an invalid element when that didn't
    // go: to scroll to an element, to give it the keyboard, and what elements
    // hold now, in the order they were asked for.
    virtual void bring(const Element &element, const Window &window, std::function<void(const Element &)> done);
    virtual void enter(const Element &element, const Window &window, std::function<void(const Element &)> done);
    virtual void again(const QList<Element> &elements, const Window &window, std::function<void(const QList<Element> &)> done);
    // What there is in window right now, by name alone and without a picture.
    virtual void names(const Window &window, std::function<void(const QList<Element> &, bool complete)> done);
    void cancel() { ++m_generation; }

    // All that a close look at a point takes in.
    static QRect closeTo(const QPoint &point);
    // How different two pictures of the same size look, 0 to 255, at a glance.
    static qreal difference(const QImage &one, const QImage &other);
    // As the AI gets a picture of the screen.
    static QByteArray encoded(const QImage &picture);
    // Listed: when there is hardly anything to find by sight, as the app names all it has and
    // that is spread over its window. Of a game or a canvas it is often only what is along the
    // edge. In a sheet where something stands is half of what there is to read.
    static bool mayBeSmaller(const Observation &seen, Request::Smaller when);
    // With a ring around one place on the desktop, and what is right around that place, as
    // sharp as it is and without the ring, which would lie over what it is about.
    struct Ringed {
        QByteArray whole, close;
    };
    static Ringed ringed(const Observation &seen, const QPoint &place);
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
    // As the last request had them.
    QStringList m_privateApps;
};
