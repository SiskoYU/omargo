#include "modeltrial.h"

#include <QBuffer>
#include <QPainter>
#include <QPointer>

#include <algorithm>

#include "compact.h"
#include "input.h"
#include "presstest.h"
#include "tools.h"

double ModelTrial::Score::seconds(int more) const {
    QList<qint64> sorted = times + QList<qint64>(more, 0);
    std::sort(sorted.begin(), sorted.end());
    const qsizetype half = sorted.size() / 2;
    return (sorted.isEmpty() ? 0 : sorted.size() % 2 ? sorted[half] : (sorted[half - 1] + sorted[half]) / 2.0) / 1000;
}

QVariantMap ModelTrial::Score::map() const {
    return {{"name", name}, {"pointed", pointed}, {"points", points}, {"chosen", chosen}, {"choices", choices}, {"missed", missed},
            {"timedOut", timedOut}, {"seconds", seconds()}, {"onCard", onCard}};
}

ModelTrial::ModelTrial(const QList<Setup> &setups, QObject *parent) : QObject(parent), m_setups(setups) {
    for (const Setup &setup : setups) {
        Score score;
        score.name = setup.name;
        m_scores << score;
    }
}

Observation ModelTrial::window(Units units) {
    Observation seen;
    seen.units = units;
    seen.region = QRect(0, 0, 1280, 800);
    seen.image = QImage(seen.region.size(), QImage::Format_RGB32);
    seen.image.fill(QColor("#f2f0ea"));
    seen.window.address = "0x1";
    seen.window.appClass = "tunes";
    seen.window.title = "Tunes";
    seen.window.geometry = seen.region;
    seen.window.focused = seen.window.onScreen = true;
    seen.windows << seen.window;
    seen.complete = true;

    QPainter painter(&seen.image);
    painter.setRenderHint(QPainter::Antialiasing);
    QFont font = painter.font();
    font.setPixelSize(22);
    painter.setFont(font);
    const QList<std::pair<QString, QRect>> controls{{"Playlists", {80, 120, 210, 60}}, {"Artists", {340, 120, 210, 60}}, {"Settings", {600, 120, 210, 60}},
                                                    {"Search", {860, 120, 340, 60}},   {"Shuffle", {200, 600, 230, 70}}, {"Podcasts", {700, 600, 230, 70}}};
    for (const auto &[name, box] : controls) {
        Element element;
        // Not one after the other, so counting along isn't enough.
        element.id = 4 + int(seen.elements.size()) * 3;
        element.name = name;
        element.box = box;
        element.editable = name == "Search";
        element.role = element.editable ? "text field" : "button";
        seen.elements << element;
        painter.setPen(QColor("#5a3e36"));
        painter.setBrush(element.editable ? QColor(Qt::white) : QColor("#7a4f43"));
        painter.drawRoundedRect(box, 8, 8);
        painter.setPen(element.editable ? QColor("#6a625c") : QColor(Qt::white));
        painter.drawText(box, Qt::AlignCenter, name);
    }
    painter.end();
    seen.full = seen.image;
    seen.mimeType = "image/png";
    QBuffer buffer(&seen.encoded);
    seen.image.save(&buffer, "PNG");
    return seen;
}

QList<ModelTrial::Choice> ModelTrial::requests() {
    return {{"Where are the settings? Circle the correct button, but don't click it.", "mark", 10, {}},
            {"I want to see who made my music. Click the Artists button once.", "act", 7, {}},
            {"Type only the word accordion in the search field. Do not press Enter.", "act", 13, "accordion"},
            {"I feel like hearing songs in a random order. Press the button for that, please.", "act", 16, {}, false},
            {"Where would I go for radio shows? Circle that button, but don't click it.", "mark", 19, {}, false},
            {"I'm looking for accordion music. Fill in accordion where I can search, but don't press Enter yet.", "act", 13, "accordion", false}};
}

bool ModelTrial::isRight(const Choice &wanted, const Observation &seen, const QString &tool, const QJsonObject &call, bool points) {
    QString error;
    const Element &target = *seen.element(wanted.element);
    if (tool != wanted.tool)
        return false;
    if (tool == "mark") {
        const QList<Mark> marks = Tools::marks(call, seen, &error);
        return marks.size() == 1 && marks[0].shape == "circle" && target.box.contains(marks[0].box.center());
    }
    const QList<Action> steps = Tools::actions(call, seen, &error);
    if (!error.isEmpty())
        return false;
    // At a place is refused in a real task as long as it isn't trusted with one.
    const auto there = [&](const Action &step) {
        return step.element ? step.element == target.id : points && target.box.contains(step.position.toPoint());
    };
    if (wanted.text.isEmpty())
        return steps.size() == 1 && steps[0].type == Action::Click && there(steps[0]);
    // There is more than one good way to it: many empty the field first, or fill it in at once.
    static const QList<QStringList> empties{Input::parseCombination("Ctrl+A"), Input::parseCombination("Delete"), Input::parseCombination("Backspace")};
    bool in = false, typed = false;
    for (const Action &step : steps) {
        switch (step.type) {
        case Action::Click:
        case Action::Enter:
            if (typed || !there(step))
                return false;
            in = true;
            break;
        case Action::Key:
            if (!in || typed || !empties.contains(step.keys))
                return false;
            break;
        case Action::Type_:
            if (!in || typed || step.text != wanted.text)
                return false;
            typed = true;
            break;
        case Action::Verify:
            break;
        default:
            return false;
        }
    }
    return typed;
}

void ModelTrial::start(int limit) {
    m_limit = limit;
    next();
}

void ModelTrial::cancel() {
    m_over = true;
    delete std::exchange(m_task, nullptr);
}

void ModelTrial::hold() {
    if (m_over || m_held)
        return;
    m_held = true;
    delete std::exchange(m_task, nullptr);
    // Whoever has it now may have it loaded in another way.
    m_loaded = false;
    ++m_loads;
}

void ModelTrial::goOn() {
    if (std::exchange(m_held, false))
        next();
}

void ModelTrial::end(const QString &message) {
    if (m_over)
        return;
    m_over = true;
    emit finished(message);
}

void ModelTrial::next() {
    if (m_over || m_held || m_task)
        return;
    if (m_setup >= m_setups.size())
        return end({});
    const Setup &setup = m_setups[m_setup];
    const Score &score = m_scores[m_setup];
    if (score.tasks() == points + setup.requests || (score.tasks() > 0 && setup.worth && !setup.worth(score))) {
        emit through(m_setup++);
        m_loaded = false;
        m_lateInARow = 0;
        // Whoever heard that may be done with it.
        return next();
    }
    if (setup.load && !m_loaded)
        load();
    else if (score.points < points)
        point(score.points);
    else
        choose(score.choices);
}

void ModelTrial::load() {
    m_setups[m_setup].load([this, guard = QPointer<ModelTrial>(this), mine = ++m_loads](int onCard, const QString &problem) {
        if (!guard || m_over || mine != m_loads)
            return;
        if (!problem.isEmpty())
            return end(problem);
        m_loaded = true;
        m_scores[m_setup].onCard = onCard;
        emit progress();
        QTimer::singleShot(0, this, &ModelTrial::next);
    });
}

void ModelTrial::count(End how, qint64 took, const QString &down) {
    // A server that breaks down over everything says nothing about the model.
    m_downInARow = down.isEmpty() ? 0 : m_downInARow + 1;
    if (m_downInARow == 3)
        return end(down);
    Score &score = m_scores[m_setup];
    const bool picture = score.points < points;
    // Of the kind it is in, so many come after this one.
    const int kind = points / 2, left = picture ? points - score.points - 1 : kind - 1 - score.choices % kind;
    int &tasks = picture ? score.points : score.choices;
    ++tasks;
    (picture ? score.pointed : score.chosen) += how == Right;
    score.missed += how == Wrong;
    score.timedOut += how == TooLate;
    score.times << took;
    m_lateInARow = how == TooLate ? m_lateInARow + 1 : 0;
    // The others are no easier, so waiting for each of those says nothing new.
    if (m_lateInARow == 2) {
        tasks += left;
        score.timedOut += left;
        score.slow |= picture;
    }
    // The next kind has a chance of its own.
    if (left == 0 || m_lateInARow == 2)
        m_lateInARow = 0;
    emit progress();
    QTimer::singleShot(0, this, &ModelTrial::next);
}

void ModelTrial::point(int number) {
    // Any numbers do, as long as they stay the same.
    auto *test = new PressTest(m_setups[m_setup].make(m_scores[m_setup]), PressTest::draw(m_setups[m_setup].first + number), this);
    m_task = test;
    connect(test, &PressTest::finished, this, [this, test](bool ok, const QString &message) {
        m_task = nullptr;
        test->deleteLater();
        // The way to it is broken. An answer that is no good says something about the model.
        if (test->outcome() == PressTest::Trouble && test->isOutOfReach())
            return end(message);
        count(ok ? Right : test->outcome() == PressTest::TimedOut ? TooLate : Wrong, test->took(), test->brokeDown() ? message : QString());
    });
    test->start(m_limit, false);
}

void ModelTrial::choose(int number) {
    auto *task = new QObject(this);
    m_task = task;
    Engine *engine = m_setups[m_setup].make(m_scores[m_setup]);
    engine->setParent(task);
    const Engine::Manner manner = engine->manner();
    const Observation seen = window(manner.units);
    const Choice wanted = requests()[number];
    const Compact::Task compact = manner.compact ? Compact::match(wanted.request, seen, {}) : Compact::Task();
    // As Assistant has it for a model on this PC: only what there is room for.
    constexpr bool roomy = false;

    auto *clock = new QElapsedTimer;
    connect(task, &QObject::destroyed, [clock] { delete clock; });
    const auto over = [this, task, engine, clock](End how, const QString &down = {}) {
        if (m_task != task)
            return;
        m_task = nullptr;
        engine->disconnect(task);
        engine->interrupt();
        task->deleteLater();
        count(how, clock->elapsed(), down);
    };
    connect(engine, &Engine::toolCall, task, [over, engine, seen, wanted, compact, manner](const QString &, const QString &name, const QJsonObject &arguments) {
        QString tool = name;
        QJsonObject call = arguments;
        // One thing was asked. On the short way the app refuses two as well.
        if (engine->proposed() > 1)
            return over(Wrong);
        if (compact.isValid()) {
            const Compact::Choice choice = Compact::read(name, arguments, compact, seen);
            if (!choice.isValid())
                return over(Wrong);
            tool = choice.tool;
            call = choice.arguments;
        }
        over(isRight(wanted, seen, tool, call, manner.points) ? Right : Wrong);
    });
    connect(engine, &Engine::turnFinished, task, [over] { over(Wrong); });
    connect(engine, &Engine::failed, task, [this, over, engine](Engine::Problem problem, const QString &message) {
        if (PressTest::isOnTheWay(problem))
            end(message);
        else
            over(Wrong, engine->brokeDown() ? message : QString());
    });
    QTimer::singleShot(m_limit, task, [over] { over(TooLate); });

    clock->start();
    if (compact.isValid()) {
        engine->sendApart(Compact::instructions(), Compact::definitions(), {Compact::message(compact, seen), {}});
    } else {
        engine->setUp(Tools::instructions({}, {}, {}, manner.units, manner.points, roomy), Tools::definitions(manner.units, roomy));
        engine->send({wanted.request + "\n\n" + Tools::describe(seen, {}, roomy), {{seen.encoded, seen.mimeType}}});
    }
}
