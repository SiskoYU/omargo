#include "lookout.h"

#include "eyes.h"
#include "hyprland.h"
#include "labels.h"

#include <QRegularExpression>

#include <algorithm>

namespace {

// An app that says nothing for this long isn't going to.
constexpr int silentFor = 5000;
// What was never seen to be there may still have to come up first.
constexpr int neverSeenFor = 1500;
// Between two commands of a list the shell has the terminal back for a moment.
constexpr int stillBackAfter = 1000;

// What is on show, in short, to tell whether anything of it changed.
size_t inShort(const Window &window, const QList<Element> &elements) {
    size_t all = qHashMulti(0, window.address, window.title, elements.size());
    for (const Element &element : elements)
        all = qHashMulti(all, element.role, element.name, element.value, element.enabled);
    return all;
}

// It says itself that there is more to come.
bool isBusy(const QList<Element> &elements) {
    static const QRegularExpression busy("^\\W*(loading|please wait|one moment|just a moment|working|processing|signing (you )?in|connecting|searching|laden|bezig|even geduld|een moment|wordt geladen|zoeken|verbinden)\\b[^.!?…]{0,30}[.…\\s]*$",
                                         QRegularExpression::CaseInsensitiveOption);
    return std::any_of(elements.begin(), elements.end(), [](const Element &element) { return element.role.contains("progress") || (element.name.size() < 60 && busy.match(element.name).hasMatch()); });
}

} // namespace

Lookout::Lookout(Hyprland *hyprland, Eyes *eyes, std::function<bool(const Window &)> may, int every, QObject *parent)
    : QObject(parent), m_hyprland(hyprland), m_eyes(eyes), m_may(std::move(may)), m_every(every) {
    m_rest.setSingleShot(true);
    connect(&m_rest, &QTimer::timeout, this, &Lookout::read);
    // A window that isn't listed may just be in a group or out of sight, so only
    // this says that it is gone.
    connect(hyprland, &Hyprland::happened, this, [this](const QString &name, const QString &data) {
        if (name != "closewindow")
            return;
        if (m_order.window.isValid() && "0x" + data == m_order.window.address)
            m_closed = true;
        if ("0x" + data == m_reading)
            m_reading.clear();
    });
}

void Lookout::start(const Order &order, std::function<void(const Sight &)> done) {
    stop();
    m_order = order;
    m_done = std::move(done);
    m_readings = m_without = 0;
    m_there = m_anything = m_closed = false;
    m_since.start();
    m_rest.start(0);
}

void Lookout::stop() {
    ++m_turn;
    m_rest.stop();
    m_done = nullptr;
}

QString Lookout::among(const QStringList &words, const QString &button, const QString &title, const QList<Element> &elements, QString *text, const QStringList &inPart) {
    for (const QString &word : words) {
        const bool pressed = word == button, ofAll = !inPart.contains(word);
        if (!pressed && Labels::saysByNow(title, word, ofAll)) {
            if (text)
                *text = title;
            return word;
        }
        for (const Element &element : elements) {
            // What is greyed out isn't there yet.
            if ((element.canBePressed() && !element.enabled) || (pressed && !element.canBePressed()) || !Labels::saysByNow(element.name, word, ofAll))
                continue;
            if (text)
                *text = element.name;
            return word;
        }
    }
    return {};
}

int Lookout::called(const QString &name, const QList<Element> &elements) {
    const QString plain = Labels::plainName(name);
    return int(std::count_if(elements.begin(), elements.end(), [&plain](const Element &element) { return element.canBePressed() && Labels::plainName(element.name) == plain; }));
}

void Lookout::read() {
    if (!m_done)
        return;
    const bool late = m_since.elapsed() >= m_order.most;
    if (m_order.ready && !m_order.ready()) {
        // Somebody waits for a short one, whatever comes in between.
        if (late && !m_order.calm)
            end({});
        else
            rest();
        return;
    }
    if (m_closed) {
        // What had to go went with it.
        end({m_order.gone.isEmpty() ? Sight::Closed : Sight::Gone, m_order.gone.value(0), {}, m_order.window});
        return;
    }
    Window window;
    for (const Window &candidate : m_hyprland->windows()) {
        if (m_order.window.isValid() ? candidate.isSame(m_order.window) : candidate.onScreen) {
            window = candidate;
            break;
        }
    }
    if (late) {
        Sight sight;
        sight.window = window;
        sight.blind = !m_anything && !m_order.shell.isValid();
        end(sight);
        return;
    }
    if (!window.isValid() || !m_may(window)) {
        rest();
        return;
    }
    if (m_order.shell.isValid()) {
        quint64 work = 0;
        const bool back = Foreground::isBack(&m_order.shell, &work);
        m_without = !back ? 0 : m_without > 0 && work == m_work ? m_without + 1 : 1;
        m_work = work;
        if (m_without > 1)
            end({Sight::Ended, {}, {}, window});
        else if (m_without == 1)
            m_rest.start(m_every > 0 ? m_every : stillBackAfter);
        else
            rest();
        return;
    }
    QElapsedTimer took;
    took.start();
    m_reading = window.address;
    m_eyes->names(window, [this, guard = QPointer<Lookout>(this), turn = m_turn, window, took](const QList<Element> &elements, bool complete) {
        if (!guard || turn != m_turn)
            return;
        // It can have become private, gone to the back, or the screen locked, in
        // between. One that closed was as it was until then.
        Window now = m_reading.isEmpty() ? window : Window();
        for (const Window &candidate : now.isValid() ? QList<Window>() : m_hyprland->windows())
            if (candidate.isSame(window))
                now = candidate;
        if (now.isValid() && m_may(now) && (!m_order.ready || m_order.ready()))
            weigh(window, elements, complete);
        if (guard && turn == m_turn)
            rest(took.elapsed());
    });
}

void Lookout::weigh(const Window &window, const QList<Element> &elements, bool complete) {
    ++m_readings;
    m_anything = m_anything || !elements.isEmpty();
    if (!m_anything && !m_order.calm && m_since.elapsed() >= silentFor) {
        Sight sight;
        sight.window = window;
        sight.blind = true;
        end(sight);
        return;
    }
    QString text;
    if (!m_order.gone.isEmpty()) {
        const bool there = std::any_of(m_order.gone.begin(), m_order.gone.end(), [&](const QString &word) {
            return Labels::says(window.title, word) || std::any_of(elements.begin(), elements.end(), [&word](const Element &element) { return Labels::says(element.name, word); });
        });
        // From then on it is about that window, whichever comes to the front.
        if (there && !m_there) {
            m_order.window = window;
            m_closed = m_reading.isEmpty(); // While it was read.
        }
        m_there = m_there || there;
        // A list with gaps doesn't tell that something isn't there.
        m_without = there ? 0 : complete ? m_without + 1 : m_without;
        if (m_without > 1 && (m_there || m_since.elapsed() >= neverSeenFor))
            end({Sight::Gone, m_order.gone.first(), {}, window});
        return;
    }
    const QString word = among(m_order.words, m_order.button, window.title, elements, &text, m_order.inPart);
    if (word.isEmpty()) {
        if (m_order.still <= 0)
            return;
        const size_t shown = inShort(window, elements);
        if (m_readings == 1 || shown != m_shown || isBusy(elements))
            m_same.start();
        m_shown = shown;
        if (m_anything && m_same.elapsed() >= m_order.still) {
            Sight sight;
            sight.what = Sight::Still;
            sight.window = window;
            end(sight);
        }
        return;
    }
    Sight sight{Sight::Word, word, text, window};
    sight.only = complete && called(word, elements) == 1;
    sight.atOnce = m_readings == 1;
    end(sight);
}

void Lookout::rest(qint64 took) {
    // An app that is slow to tell what it shows isn't asked all the time.
    const qint64 usual = m_order.calm ? qMax(qBound(qint64(2000), m_since.elapsed() / 60, qint64(10000)), 20 * took) : qMax<qint64>(100, 2 * took);
    m_rest.start(int(m_every > 0 ? m_every : usual));
}

void Lookout::end(Sight sight) {
    // Whoever hears of it may start the next one, or throw this one away.
    const auto done = std::exchange(m_done, nullptr);
    stop();
    done(sight);
}
