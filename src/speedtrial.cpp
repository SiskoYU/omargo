#include "speedtrial.h"

#include <QBuffer>
#include <QPainter>
#include <QPointer>
#include <QTimer>

#include <algorithm>

#include "tools.h"

namespace {

double middle(QList<qint64> times) {
    if (times.isEmpty())
        return 0;
    std::sort(times.begin(), times.end());
    const qsizetype half = times.size() / 2;
    return (times.size() % 2 ? times[half] : (times[half - 1] + times[half]) / 2.0) / 1000;
}

} // namespace

QVariantMap SpeedTrial::Score::map() const {
    const auto [least, most] = std::minmax_element(first.cbegin(), first.cend());
    return {{"asked", asked}, {"right", right}, {"aimed", aimed}, {"hit", hit}, {"late", late}, {"first", middle(first)}, {"found", middle(found)},
            {"fastest", first.isEmpty() ? 0 : *least / 1000.0}, {"slowest", first.isEmpty() ? 0 : *most / 1000.0},
            {"whole", middle(whole)}, {"started", started < 0 ? -1 : started / 1000.0}};
}

// Through each other, so that one kind doesn't get all of what is slow at the start.
QList<SpeedTrial::Request> SpeedTrial::all() {
    return {{Control, 1}, {Colour}, {Control, 2}, {Place}, {Control, 3}, {Colour}, {Control, 4}, {Place}};
}

SpeedTrial::SpeedTrial(const Setup &setup, QObject *parent) : QObject(parent), m_setup(setup) {}

void SpeedTrial::start(int limit) {
    m_limit = limit;
    if (!m_setup.load)
        return next();
    m_clock.start();
    m_setup.load([this, guard = QPointer<SpeedTrial>(this)](int, const QString &problem) {
        if (!guard || m_over)
            return;
        if (!problem.isEmpty())
            return end(problem);
        m_score.started = since();
        QTimer::singleShot(0, this, &SpeedTrial::next);
    });
}

void SpeedTrial::end(const QString &problem) {
    if (std::exchange(m_over, true))
        return;
    if (m_engine) {
        m_engine->disconnect(this);
        m_engine->interrupt();
    }
    emit finished(problem);
}

void SpeedTrial::next() {
    if (m_over)
        return;
    emit progress();
    if (m_at == requests)
        return end({});
    if (m_lateInARow == 2)
        return end(tr("It didn't answer within a minute, twice in a row."));
    m_request = all()[m_at];
    // One of the user's own begins each with nothing before it, as ModelTrial has it.
    if (m_setup.local && m_engine) {
        m_engine->disconnect(this);
        m_engine->deleteLater();
        m_engine = nullptr;
    }
    if (!m_engine) {
        m_engine = m_setup.make();
        if (!m_engine)
            return end(tr("It can't be used right now."));
        m_engine->setParent(this);
        connect(m_engine, &Engine::toolCall, this, &SpeedTrial::called);
        connect(m_engine, &Engine::turnFinished, this, [this] { over(); });
        connect(m_engine, &Engine::sentOff, this, [this] {
            if (!m_open || m_calls > 0)
                return;
            // Omargo starts it before the user has asked anything.
            if (m_at == 0 && m_score.started < 0)
                m_score.started = since();
            m_clock.restart();
        });
        connect(m_engine, &Engine::failed, this, [this](Engine::Problem problem, const QString &message) {
            // The way to it is broken, or it wants a pause or money. That comes back every time.
            if (PressTest::isOnTheWay(problem) || ++m_badInARow == 2)
                return end(message.isEmpty() ? tr("The model couldn't answer. Try again.") : message);
            over();
        });
    }
    // Some of them only get what is in the list.
    if (m_request.kind == Place && !m_engine->manner().points) {
        ++m_at;
        QTimer::singleShot(0, this, &SpeedTrial::next);
        return;
    }
    ask();
}

void SpeedTrial::ask() {
    const Engine::Manner manner = m_engine->manner();
    QString request;
    m_compact = {};
    if (m_request.kind == Control) {
        m_wanted = ModelTrial::requests()[m_request.number];
        m_seen = ModelTrial::window(manner.units);
        request = m_wanted.request;
        if (manner.compact)
            m_compact = Compact::match(request, m_seen, {});
        ++m_score.asked;
    } else {
        m_shop = PressTest::shop(manner.units);
        m_seen = m_shop.window;
        request = m_request.kind == Colour ? m_shop.press() : PressTest::Shop::click();
        ++(m_request.kind == Colour ? m_score.asked : m_score.aimed);
    }
    m_open = true;
    m_did = false;
    m_calls = 0;
    QTimer::singleShot(m_limit, this, [this, mine = ++m_serial] {
        if (mine == m_serial)
            over(true);
    });

    // As Assistant has it: a small model gets only what it has room for.
    const bool roomy = !m_setup.local;
    if (!m_compact.isValid())
        m_engine->setUp(Tools::instructions({}, {}, {}, manner.units, manner.points, roomy), Tools::definitions(manner.units, roomy));
    m_clock.start();
    if (m_compact.isValid())
        m_engine->sendApart(Compact::instructions(), Compact::definitions(), {Compact::message(m_compact, m_seen), {}});
    else
        m_engine->send({request + "\n\n" + Tools::describe(m_seen, {}, roomy), {{m_seen.encoded, m_seen.mimeType}}});
}

void SpeedTrial::called(const QString &callId, const QString &name, const QJsonObject &arguments) {
    if (!m_open)
        return;
    const auto answer = [this, &callId](const QString &words) {
        m_engine->answerTool(callId, {words + "\n\n" + Tools::describe(m_seen, {}, !m_setup.local), {{m_seen.encoded, m_seen.mimeType}}}, true);
    };
    ++m_calls;
    // It goes on and on. What it did first is what counts.
    if (m_calls > 4)
        return over();
    // Another look takes its time, and is a part of how soon it begins.
    if (name == "look")
        return answer("This is what there is.");
    const auto done = [&] {
        if (name == "act")
            change(arguments);
        answer(name == "mark" ? "It is on the screen." : "Done.");
    };
    if (m_did)
        return done();

    m_did = true;
    m_score.first << since();
    if (m_request.kind == Place)
        m_score.found << m_score.first.last();
    QString tool = name;
    QJsonObject call = arguments;
    bool right = m_engine->proposed() <= 1 || !m_setup.local;
    if (m_compact.isValid()) {
        const Compact::Choice choice = Compact::read(name, arguments, m_compact, m_seen);
        right = right && choice.isValid();
        tool = choice.tool;
        call = choice.arguments;
    }
    if (m_request.kind == Control) {
        right = right && ModelTrial::isRight(m_wanted, m_seen, tool, call, m_engine->manner().points);
    } else {
        QString error;
        const QList<Action> steps = tool == "act" ? Tools::actions(call, m_seen, &error) : QList<Action>();
        const bool click = right && steps.size() == 1 && steps[0].type == Action::Click;
        const Element &button = *m_seen.element(m_shop.wanted);
        right = click && (m_request.kind == Place ? !steps[0].element && m_shop.isInCircle(steps[0].position)
                          : steps[0].element ? steps[0].element == button.id : button.box.contains(steps[0].position.toPoint()));
    }
    (m_request.kind == Place ? m_score.hit : m_score.right) += right;
    // The app does the rest of these by itself.
    if (m_compact.isValid())
        return over();
    done();
}

// What it did shows in the window, as it does on the user's screen. Without that it tries
// again, or goes into why nothing happened, and that takes its time.
void SpeedTrial::change(const QJsonObject &call) {
    QString error, told;
    QPainter painter(&m_seen.image);
    painter.setRenderHint(QPainter::Antialiasing);
    QFont font = painter.font();
    font.setPixelSize(24);
    painter.setFont(font);
    Element *on = nullptr;
    for (const Action &step : Tools::actions(call, m_seen, &error)) {
        if (step.type == Action::Click || step.type == Action::Enter) {
            on = nullptr;
            for (Element &each : m_seen.elements)
                if (step.element ? each.id == step.element : each.box.contains(step.position.toPoint()))
                    on = &each;
            if (on && !on->editable)
                told = on->name + " was pressed";
            else if (!on && m_request.kind != Control && m_shop.isInCircle(step.position))
                told = "The circle was clicked";
        } else if (step.type == Action::Type_ && on && on->editable) {
            on->value = step.text;
            painter.setPen(QColor("#5a3e36"));
            painter.setBrush(Qt::white);
            painter.drawRoundedRect(on->box, 8, 8);
            painter.setPen(Qt::black);
            painter.drawText(on->box.adjusted(16, 0, -16, 0), Qt::AlignVCenter | Qt::AlignLeft, on->value);
        }
    }
    if (!told.isEmpty()) {
        const QRect line(40, 20, m_seen.image.width() - 80, 60);
        painter.fillRect(line, m_seen.image.pixelColor(2, 2));
        painter.setPen(Qt::black);
        painter.drawText(line, Qt::AlignVCenter | Qt::AlignLeft, told);
    }
    painter.end();
    m_seen.full = m_seen.image;
    m_seen.encoded.clear();
    QBuffer buffer(&m_seen.encoded);
    m_seen.image.save(&buffer, "PNG");
}

void SpeedTrial::over(bool late) {
    if (!std::exchange(m_open, false) || m_over)
        return;
    ++m_serial;
    if (late) {
        ++m_score.late;
        m_engine->interrupt();
    } else if (m_did) {
        m_score.whole << since();
        m_badInARow = 0;
        // It has said what it had to say, except on the short way and when it went on and on.
        if (m_compact.isValid() || m_calls > 4)
            m_engine->interrupt();
    }
    m_lateInARow = late ? m_lateInARow + 1 : 0;
    ++m_at;
    QTimer::singleShot(0, this, &SpeedTrial::next);
}
