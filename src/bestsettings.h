#pragma once

#include <QList>
#include <QObject>
#include <QVariantMap>

#include <functional>
#include <optional>

#include "localprofile.h"
#include "modelloader.h"
#include "modeltrial.h"

// Finds out which settings suit one model on this PC, whatever the model and the
// graphics card are, by giving it the made-up tasks of ModelTrial in a few ways.
// It keeps and changes nothing itself.
//
// First, in Ollama: how much room for a conversation the card has. Then the ways,
// each only when the ones before leave something to win, and no longer than it can
// still win. At the end the best one gets six other pictures, and only those say
// whether it may press at a place: the best of several is partly luck.
class BestSettings : public QObject {
    Q_OBJECT

public:
    // What is known of the model beforehand.
    struct Ground {
        bool all = false; // In Ollama, where there is more to choose.
        bool canBeDirect = false; // It thinks first, and can be asked not to.
        int most = 0; // How many tokens it takes at the most, when that is known.
    };
    struct Way {
        enum Kind {
            Quick, // Without thinking, steady, and places from 0 to 1000.
            QuickInPixels,
            Made, // As its maker made it, with the units of the best so far.
            MadeOther, // The same with the other units.
        } kind = Quick;
        LocalProfile profile;
        ModelTrial::Score score = {};
    };
    static constexpr int mostWays(bool all) { return all ? 4 : 2; }

    // The rules. Tried has the ways in the order they were tried, all of them done.
    static Way first(const Ground &ground, int context);
    static std::optional<Way> next(const QList<Way> &tried, const Ground &ground);
    static const Way &best(const QList<Way> &tried, const Ground &ground);
    static bool isBetter(const Way &way, const Way &best, const Ground &ground);
    // It could still be better, were all that is left right at once.
    static bool mayWin(Way way, const Way &best, const Ground &ground);
    // Good enough to press at a place, as in Calibration.
    static bool points(const ModelTrial::Score &score) { return score.points == ModelTrial::points && score.pointed * 6 >= ModelTrial::points * 5; }

    struct Result {
        LocalProfile profile;
        ModelTrial::Score score;
        // Of the last pictures it got, and whether it was too slow for some of those.
        int hits = 0, pictures = 0;
        bool slow = false;
    };
    using Make = std::function<Engine *(const LocalProfile &profile, bool points)>;
    // Only in Ollama does the loader say anything about the card. Without one the model
    // is taken to be there.
    BestSettings(const Ground &ground, const Make &make, ModelLoader *loader, QObject *parent = nullptr);

    void start(int limit = 60000);
    // Nothing comes after this.
    void cancel();
    // Leaves the model to somebody else for a while.
    void hold();
    void goOn();
    bool isHeld() const { return m_held; }
    // For QML: stage ("loading", "trying", "checking" or "waiting"), way and ways,
    // and best, with right, of and seconds, once there is one.
    QVariantMap progress() const;

signals:
    void progressed();
    // One of these, once.
    void found(const Result &result);
    void cannotLoad(const QString &problem);
    void stopped(const QString &message);

private:
    void makeRoom(int context);
    void tryWay(const Way &way);
    void check();
    void giveUp(const ModelLoader::Loaded &loaded);
    ModelTrial::Load loading();
    void run(const ModelTrial::Setup &setup, const std::function<void(const ModelTrial::Score &)> &then);
    void over();

    Ground m_ground;
    Make m_make;
    ModelLoader *m_loader;
    int m_limit = 60000;
    int m_context = LocalProfile::large;
    // It was just loaded with that, and has read nothing yet. Elsewhere than in
    // Ollama it is enough that it is there.
    bool m_fresh = false;
    int m_onCard = -1;
    // The size that is being tried, as long as that isn't settled.
    int m_room = 0;
    QList<Way> m_tried;
    int m_way = 0;
    bool m_checking = false, m_held = false, m_over = false;
    ModelTrial *m_trial = nullptr;
};
