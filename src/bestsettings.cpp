#include "bestsettings.h"

#include <algorithm>
#include <utility>

namespace {

// So much of the model on the card counts as all of it.
const int kAllOfIt = 99;
// With its thoughts it is better at long tasks, which the made-up ones aren't. So
// it gets to think when that is as good and nobody has to wait for it.
const double kSoon = 5;

LocalProfile inOtherUnits(LocalProfile profile) {
    profile.normalized = !profile.normalized;
    return profile;
}

} // namespace

BestSettings::Way BestSettings::first(const Ground &ground, int context) {
    Way way;
    way.profile.compact = way.profile.normalized = true;
    way.profile.steady = ground.all;
    way.profile.direct = ground.all && ground.canBeDirect;
    if (ground.all)
        way.profile.context = context;
    return way;
}

std::optional<BestSettings::Way> BestSettings::next(const QList<Way> &tried, const Ground &ground) {
    const auto of = [&](Way::Kind kind) {
        const auto way = std::find_if(tried.begin(), tried.end(), [kind](const Way &one) { return one.kind == kind; });
        return way == tried.end() ? nullptr : &*way;
    };
    const Way &quick = tried.first(), &best = BestSettings::best(tried, ground);
    const Way *made = of(Way::Made);
    if (!made && !of(Way::QuickInPixels) && !points(quick.score) && !quick.score.slow)
        return Way{Way::QuickInPixels, inOtherUnits(quick.profile)};
    if (!made && ground.all && !best.score.slow
        && (best.score.right() <= ModelTrial::each - 2 || (ground.canBeDirect && best.score.seconds() <= kSoon))) {
        Way way{Way::Made, best.profile};
        way.profile.direct = way.profile.steady = false;
        return way;
    }
    if (made && !of(Way::MadeOther) && !made->score.slow && std::none_of(tried.begin(), tried.end(), [](const Way &way) { return points(way.score); }))
        return Way{Way::MadeOther, inOtherUnits(made->profile)};
    return {};
}

const BestSettings::Way &BestSettings::best(const QList<Way> &tried, const Ground &ground) {
    const Way *best = &tried.first();
    for (const Way &way : tried)
        if (&way != best && isBetter(way, *best, ground))
            best = &way;
    return *best;
}

bool BestSettings::isBetter(const Way &way, const Way &best, const Ground &ground) {
    const int more = way.score.right() - best.score.right();
    if (way.kind == Way::QuickInPixels)
        return way.score.pointed > best.score.pointed && more >= 0;
    if (way.kind == Way::MadeOther)
        return points(way.score) && more >= 0;
    if (points(best.score) && !points(way.score))
        return false;
    return more >= 2 || (ground.canBeDirect && more >= 0 && way.score.seconds() <= kSoon);
}

bool BestSettings::mayWin(Way way, const Way &best, const Ground &ground) {
    ModelTrial::Score &score = way.score;
    const int left = ModelTrial::each - score.tasks();
    score.pointed += ModelTrial::points - score.points;
    score.chosen += ModelTrial::choices - score.choices;
    score.points = ModelTrial::points;
    score.choices = ModelTrial::choices;
    score.times += QList<qint64>(left, 0);
    return isBetter(way, best, ground);
}

BestSettings::BestSettings(const Ground &ground, const Make &make, ModelLoader *loader, QObject *parent)
    : QObject(parent), m_ground(ground), m_make(make), m_loader(loader) {
    if (loader)
        loader->setParent(this);
}

void BestSettings::start(int limit) {
    m_limit = limit;
    if (m_loader && m_ground.all)
        makeRoom(m_ground.most > 0 ? qMin(m_ground.most, LocalProfile::large) : LocalProfile::large);
    else
        tryWay(first(m_ground, m_context));
}

void BestSettings::over() {
    m_over = true;
    if (m_loader)
        m_loader->stop();
}

void BestSettings::cancel() {
    over();
    if (m_trial)
        m_trial->cancel();
}

void BestSettings::hold() {
    if (m_over || m_held)
        return;
    m_held = true;
    m_fresh = false;
    if (m_loader)
        m_loader->stop();
    if (m_trial)
        m_trial->hold();
    emit progressed();
}

void BestSettings::goOn() {
    if (m_over || !m_held)
        return;
    m_held = false;
    emit progressed();
    if (m_over)
        return;
    if (m_trial)
        m_trial->goOn();
    else if (m_room)
        makeRoom(m_room);
}

QVariantMap BestSettings::progress() const {
    QVariantMap map{{"stage", m_held ? "waiting" : m_checking || m_over ? "checking" : m_room ? "loading" : "trying"}, {"way", m_way}, {"ways", mostWays(m_ground.all)}};
    if (!m_tried.isEmpty()) {
        const ModelTrial::Score &score = best(m_tried, m_ground).score;
        map["best"] = QVariantMap{{"right", score.right()}, {"of", ModelTrial::each}, {"seconds", score.seconds()}};
    }
    return map;
}

// As much as the card has room for besides all of the model. More than that would
// push a part of the model off the card, and make every answer slower.
void BestSettings::makeRoom(int context) {
    m_room = context;
    emit progressed();
    if (m_over || m_held)
        return;
    m_loader->load(context, [this, context](const ModelLoader::Loaded &loaded) {
        const auto settle = [this](int size, bool fresh, int onCard) {
            m_room = 0;
            m_context = size;
            m_fresh = fresh;
            m_onCard = onCard;
            tryWay(first(m_ground, size));
        };
        const bool allOfIt = loaded.how == ModelLoader::Loaded::Yes && loaded.onCard >= kAllOfIt;
        // The size before this one was fine.
        if (context == LocalProfile::largest)
            return allOfIt ? settle(context, true, loaded.onCard) : settle(LocalProfile::large, false, -1);
        if (loaded.how == ModelLoader::Loaded::Yes)
            return context == LocalProfile::large && allOfIt && m_ground.most >= LocalProfile::largest ? makeRoom(LocalProfile::largest) : settle(context, true, loaded.onCard);
        if (loaded.how == ModelLoader::Loaded::No && context > LocalProfile::small)
            return makeRoom(LocalProfile::small);
        giveUp(loaded);
    });
}

void BestSettings::giveUp(const ModelLoader::Loaded &loaded) {
    if (m_trial)
        m_trial->cancel();
    over();
    if (loaded.how == ModelLoader::Loaded::No)
        emit cannotLoad(loaded.problem);
    else
        emit stopped(loaded.how == ModelLoader::Loaded::Gone ? loaded.problem : tr("The server gave no answer."));
}

// Every way begins with a model that has read nothing yet, or the pictures that the
// one before it read as well would make this one look quick. And the time it takes to
// get it there, also after somebody else had it, isn't the time of a task.
ModelTrial::Load BestSettings::loading() {
    if (!m_loader)
        return {};
    return [this](const std::function<void(int, const QString &)> &done) {
        if (m_fresh) {
            m_fresh = !m_ground.all;
            return done(m_onCard, {});
        }
        m_loader->load(m_context, [this, done](const ModelLoader::Loaded &loaded) {
            if (loaded.how != ModelLoader::Loaded::Yes)
                return giveUp(loaded);
            m_fresh = !m_ground.all;
            done(loaded.onCard, {});
        });
    };
}

void BestSettings::run(const ModelTrial::Setup &setup, const std::function<void(const ModelTrial::Score &)> &then) {
    auto *trial = new ModelTrial({setup}, this);
    m_trial = trial;
    connect(trial, &ModelTrial::progress, this, &BestSettings::progressed);
    connect(trial, &ModelTrial::finished, this, [this, trial, then](const QString &message) {
        m_trial = nullptr;
        trial->deleteLater();
        if (message.isEmpty())
            return then(trial->scores()[0]);
        over();
        emit stopped(message);
    });
    emit progressed();
    if (!m_over)
        trial->start(m_limit);
}

void BestSettings::tryWay(const Way &way) {
    ++m_way;
    ModelTrial::Setup setup;
    setup.make = [this, way](const ModelTrial::Score &soFar) { return m_make(way.profile, points(soFar)); };
    setup.load = loading();
    if (!m_tried.isEmpty())
        setup.worth = [this, way](const ModelTrial::Score &soFar) { return mayWin({way.kind, way.profile, soFar}, best(m_tried, m_ground), m_ground); };
    run(setup, [this, way](const ModelTrial::Score &score) {
        m_tried << Way{way.kind, way.profile, score};
        if (const auto another = next(m_tried, m_ground))
            tryWay(*another);
        else
            check();
    });
}

void BestSettings::check() {
    const Way &best = BestSettings::best(m_tried, m_ground);
    Result result{best.profile, best.score, best.score.pointed, best.score.points, best.score.slow};
    if (!points(best.score)) {
        over();
        emit found(result);
        return;
    }
    m_checking = true;
    ModelTrial::Setup setup;
    setup.first = 4200;
    setup.requests = 0;
    setup.make = [this, profile = best.profile](const ModelTrial::Score &) { return m_make(profile, true); };
    // It is still there from the last way, and these pictures it has never seen.
    m_fresh = true;
    setup.load = loading();
    run(setup, [this, result](const ModelTrial::Score &score) mutable {
        result.hits = score.pointed;
        result.pictures = score.points;
        result.slow = score.timedOut > 0;
        over();
        emit found(result);
    });
}
