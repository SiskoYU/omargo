#include "modeltrial.h"

#include <QBuffer>
#include <QPainter>
#include <QPointer>

#include <algorithm>

#include "compact.h"
#include "presstest.h"
#include "tools.h"

QVariantMap ModelTrial::Score::map() const {
    QList<qint64> sorted = times;
    std::sort(sorted.begin(), sorted.end());
    const qsizetype half = sorted.size() / 2;
    const double median = sorted.isEmpty() ? 0 : sorted.size() % 2 ? sorted[half] : (sorted[half - 1] + sorted[half]) / 2.0;
    return {{"name", name}, {"pointed", pointed}, {"points", points}, {"chosen", chosen}, {"choices", choices}, {"missed", missed},
            {"timedOut", timedOut}, {"seconds", median / 1000}, {"onCard", onCard}};
}

ModelTrial::ModelTrial(const QList<Setup> &setups, const Placement &placement, QObject *parent)
    : QObject(parent), m_setups(setups), m_placement(placement) {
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
            {"Type only the word accordion in the search field. Do not press Enter.", "act", 13, "accordion"}};
}

void ModelTrial::start(int limit) {
    m_limit = limit;
    next();
}

void ModelTrial::cancel() {
    m_over = true;
    delete std::exchange(m_task, nullptr);
}

void ModelTrial::end(const QString &message) {
    if (m_over)
        return;
    m_over = true;
    emit finished(message);
}

void ModelTrial::next() {
    if (m_over)
        return;
    constexpr int each = points + choices;
    const int setup = m_step / each, task = m_step % each;
    if (m_step > 0 && task == 0) {
        emit through(setup - 1);
        if (m_over)
            return;
    }
    if (setup >= m_setups.size())
        return end({});
    if (task < points)
        point(task);
    else
        choose(task - points);
}

void ModelTrial::point(int number) {
    const int setup = m_step / (points + choices);
    // Any numbers do, as long as they stay the same.
    auto *test = new PressTest(m_setups[setup].make(), PressTest::draw(4100 + number), this);
    m_task = test;
    connect(test, &PressTest::finished, this, [this, test, setup](bool ok, const QString &message) {
        m_task = nullptr;
        test->deleteLater();
        // The way to it is broken. An answer that is no good says something about the model.
        if (test->outcome() == PressTest::Trouble && test->isOutOfReach())
            return end(message);
        Score &score = m_scores[setup];
        ++score.points;
        score.pointed += ok;
        score.timedOut += test->outcome() == PressTest::TimedOut;
        score.missed += !ok && test->outcome() != PressTest::TimedOut;
        score.times << test->took();
        ++m_step;
        // Only now it is certain that the model is in memory.
        if (m_placement && score.points == 1)
            m_placement([this, guard = QPointer<ModelTrial>(this), setup](int percent) {
                if (!guard || m_over)
                    return;
                m_scores[setup].onCard = percent;
                emit progress();
            });
        emit progress();
        QTimer::singleShot(0, this, &ModelTrial::next);
    });
    test->start(m_limit, false);
}

void ModelTrial::choose(int number) {
    const int setup = m_step / (points + choices);
    auto *task = new QObject(this);
    m_task = task;
    Engine *engine = m_setups[setup].make();
    engine->setParent(task);
    const Engine::Manner manner = engine->manner();
    const Observation seen = window(manner.units);
    const Choice wanted = requests()[number];
    const Compact::Task compact = manner.compact ? Compact::match(wanted.request, seen, {}) : Compact::Task();
    // As Assistant has it for a model on this PC: only what there is room for.
    constexpr bool roomy = false;

    auto *clock = new QElapsedTimer;
    connect(task, &QObject::destroyed, [clock] { delete clock; });
    enum End { Right, Wrong, TooLate };
    const auto over = [this, task, engine, clock, setup](End how) {
        if (m_task != task)
            return;
        m_task = nullptr;
        engine->disconnect(task);
        engine->interrupt();
        Score &score = m_scores[setup];
        ++score.choices;
        score.chosen += how == Right;
        score.missed += how == Wrong;
        score.timedOut += how == TooLate;
        score.times << clock->elapsed();
        ++m_step;
        task->deleteLater();
        emit progress();
        QTimer::singleShot(0, this, &ModelTrial::next);
    };
    connect(engine, &Engine::toolCall, task, [over, engine, seen, wanted, compact, manner](const QString &, const QString &name, const QJsonObject &arguments) {
        QString tool = name, error;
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
        const Element &target = *seen.element(wanted.element);
        if (tool != wanted.tool)
            return over(Wrong);
        if (tool == "mark") {
            const QList<Mark> marks = Tools::marks(call, seen, &error);
            return over(marks.size() == 1 && marks[0].shape == "circle" && target.box.contains(marks[0].box.center()) ? Right : Wrong);
        }
        const QList<Action> steps = Tools::actions(call, seen, &error);
        const bool typing = !wanted.text.isEmpty();
        // At a place is refused in a real task as long as it isn't trusted with one.
        const bool right = steps.size() == (typing ? 2 : 1) && steps[0].type == Action::Click
            && (steps[0].element ? steps[0].element == target.id : manner.points && target.box.contains(steps[0].position.toPoint()))
            && (!typing || (steps[1].type == Action::Type_ && steps[1].text == wanted.text));
        over(right ? Right : Wrong);
    });
    connect(engine, &Engine::turnFinished, task, [over] { over(Wrong); });
    connect(engine, &Engine::failed, task, [this, over](Engine::Problem problem, const QString &message) {
        if (problem == Engine::Problem::Unreachable || problem == Engine::Problem::SignIn || problem == Engine::Problem::NotSetUp)
            end(message);
        else
            over(Wrong);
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
