#include "decider.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QPointer>
#include <QRegularExpression>

#include "gate.h"
#include "localdecider.h"
#include "secrets.h"
#include "settings.h"

namespace {

// Both allow 255.
const int mostApps = 240, mostWindows = 60;
// What is longer is seldom one plain thing.
const int longest = 120;
// How sure it has to be, when more depends on it than on most, see Decider::read.
const double surer = 0.9;
// Whether it is for the assistant at all. Of 50 made-up beginnings of a request 23 were at
// least 0.9 and 44 at least 0.7, and of 50 things said to somebody else one was either.
const double likely = 0.7; // As Decider::meant has it.
// The same for what it sees. With made-up screens where something wasn't done yet it never
// said more than 0.87, and where it wasn't there yet never more than 0.92: that was both
// times a video that was still loading.
const double sureDone = 0.9, sureThere = 0.95;
// There is nothing left in the picture of what was done in a window that has closed. Of made-up
// requests the ones that were done got 0.84 and more then, and the others 0.67 at the most.
const double sureClosed = 0.8;
// Of 92 made-up screens with something wrong it then sees two thirds, and nearly all of what
// goes wrong in a spreadsheet. Of 45 where all was right it is wrong about one.
// The one on this PC is less certain of what is right, and now and then quite certain of what
// is only a part of it, as with "install Krita for me". So it is asked once more whether what
// came out is all that they want, and that tells them apart.
const double enoughHere = 0.7, allHere = 0.8, surerHere = 0.9;
// Of 25 buttons and 41 remarks it got none wrong from here on.
const double sureOfButtonHere = 0.6, sureOfRemarkHere = 0.65, surerOfRemarkHere = 0.75;
const double surelyNotDone = 0.3, sureOfPart = 0.8;
const qsizetype mostParts = 6;

const QString none = QStringLiteral("none");

QJsonObject choice(const QString &instructions, const QJsonObject &criteria) {
    return {{"type", "choice"}, {"instructions", instructions}, {"criteria", criteria}};
}

// Two with one name can't be told apart, so neither of them is there to pick.
QHash<QString, App> byName(Apps &apps) {
    QHash<QString, App> all;
    QSet<QString> twice;
    for (const App &app : apps.all()) {
        const QString name = app.name.simplified().left(100);
        if (name.isEmpty() || name == none || twice.contains(name))
            continue;
        if (all.contains(name)) {
            all.remove(name);
            twice.insert(name);
        } else if (all.size() < mostApps) {
            all.insert(name, app);
        }
    }
    return all;
}

QString nameOf(const Window &window) {
    // Without a class the Gate goes by the title, and that stays here.
    return !window.appName.isEmpty() ? window.appName : window.itsApp().isEmpty() ? QStringLiteral("an app without a name") : Gate::nameOf(window);
}

int numberOf(const QString &workspace) {
    bool ok = false;
    const int number = workspace.toInt(&ok);
    return ok && number >= 1 && number <= 10 ? number : 0;
}

struct Pick {
    QString what;
    double sure = 0;
};
Pick picked(const QJsonObject &answers, const QString &question) {
    const QJsonObject answer = answers.value(question).toObject();
    const QString what = answer.value("choice").toString();
    // Confidence means something else with each of them, and the chance doesn't.
    const QJsonValue chance = answer.value("probabilities").toObject().value(what);
    return {what, what.isEmpty() ? 0 : chance.isDouble() ? chance.toDouble() : answer.value("confidence").toDouble()};
}

} // namespace

Decider::Decider(Settings *settings, Secrets *secrets, QObject *parent) : Decider(settings, secrets, Places(), parent) {}

Decider::Decider(Settings *settings, Secrets *secrets, const Places &places, QObject *parent)
    : QObject(parent), m_settings(settings), m_secrets(secrets), m_places(places), m_here(new LocalDecider(settings, places.within, this)) {
    m_here->setTrial([this](const auto &done) { tryHere(done); });
    connect(m_here, &LocalDecider::changed, this, [this] {
        m_asked.clear();
        m_restsFor = 0;
        emit changed();
    });
    connect(settings, &Settings::changed, this, [this] {
        if (m_keyOf != chosen()) {
            m_key.clear();
            m_keyOf.clear();
            m_asked.clear();
            m_restsFor = m_blindFor = 0;
            m_warm.invalidate();
            endTest({});
            setTrouble({});
        }
        m_here->setOn(isHere());
        emit changed();
    });
    m_here->setOn(isHere());
}

QString Decider::chosen() const {
    const QString which = m_settings->decides();
    return which == "gemini" || which == "jev" || which == "local" ? which : QString();
}

bool Decider::hasKey() const { return isHere() ? m_here->works() : !chosen().isEmpty() && m_settings->providerOption(account(chosen()), "key") == "saved"; }

QString Decider::hereState() const {
    switch (m_here->state()) {
    case LocalDecider::Unknown: return "unknown";
    case LocalDecider::NoOllama: return "no_ollama";
    case LocalDecider::Missing: return "missing";
    case LocalDecider::Fetching: return "fetching";
    case LocalDecider::Trying: return "trying";
    case LocalDecider::Works: return "works";
    case LocalDecider::Slow: return "slow";
    case LocalDecider::NoRoom: return "no_room";
    case LocalDecider::Failed: return "failed";
    }
    return {};
}

QString Decider::hereSays() const { return m_here->sentence(); }
void Decider::fetchHere() { m_here->fetch(); }
void Decider::stopFetchingHere() { m_here->stopFetching(); }

void Decider::setTrouble(const QString &trouble) {
    if (m_trouble == trouble)
        return;
    m_trouble = trouble;
    emit changed();
}

void Decider::setKey(const QString &key, bool andTest) {
    const QString which = chosen(), clean = key.trimmed();
    if (which.isEmpty() || isHere() || !m_secrets)
        return;
    endTest({});
    // Anything else can't be part of a request, and is a slip of the clipboard.
    static const QRegularExpression valid("^[\\x21-\\x7e]+$");
    if (!valid.match(clean).hasMatch()) {
        setTrouble(tr("That doesn't look like a key. Copy it once more."));
        return;
    }
    m_secrets->set(account(which), clean, [this, which, clean, andTest, guard = QPointer<Decider>(this)](bool ok, const QString &error) {
        if (!guard)
            return;
        if (!ok) {
            setTrouble(error);
            return;
        }
        if (chosen() == which) {
            m_key = clean;
            m_keyOf = which;
            m_asked.clear();
            m_restsFor = m_blindFor = 0;
            setTrouble({});
        }
        m_settings->setProviderOption(account(which), "key", "saved");
        emit changed();
        if (andTest && chosen() == which)
            test();
    });
}

void Decider::removeKey() {
    const QString which = chosen();
    if (which.isEmpty() || isHere())
        return;
    m_key.clear();
    m_asked.clear();
    endTest({});
    setTrouble({});
    m_settings->setProviderOption(account(which), "key", "");
    if (m_secrets)
        m_secrets->remove(account(which));
    emit changed();
}

void Decider::withKey(const std::function<void(const QString &)> &done) {
    const QString which = chosen();
    // That one takes none.
    if (isHere()) {
        done(hasKey() ? which : QString());
        return;
    }
    if (!hasKey() || !m_secrets || (m_keyOf == which && !m_key.isEmpty())) {
        done(hasKey() ? m_key : QString());
        return;
    }
    m_secrets->get(account(which), [this, which, done, guard = QPointer<Decider>(this)](const QString &key) {
        if (!guard)
            return;
        if (chosen() == which) {
            m_key = key;
            m_keyOf = which;
        }
        done(chosen() == which ? key : QString());
    });
}

void Decider::warmUp() {
    if (isHere()) {
        m_here->getReady();
        return;
    }
    if (!hasKey() || (m_warm.isValid() && m_warm.elapsed() < 60000))
        return;
    m_warm.start();
    withKey([](const QString &) {});
    m_requests.warmUp(chosen() == "gemini" ? m_places.gemini : m_places.jev);
}

bool Decider::isFor(const QString &said) const {
    const QString text = said.simplified();
    return hasKey() && text.size() <= longest && text.contains(' ') && !(m_restsFor > 0 && m_rests.isValid() && m_rests.elapsed() < m_restsFor);
}

void Decider::ask(const QString &said, Apps &apps, const QList<Window> &windows, const Done &done) {
    QString about = said.simplified();
    for (const Window &window : windows)
        about += '\n' + window.address + ' ' + window.workspace;
    if (about == m_asked && (m_busy || m_since.elapsed() < 5000)) {
        if (m_busy)
            m_waiting << done;
        else
            done(m_answer);
        return;
    }
    // Nobody needs the one before it any more, but whoever waits for it is told.
    answer({});
    // It may be the one whose answer this comes from.
    if (m_asking)
        m_asking->deleteLater();
    m_asked = about;
    m_busy = true;
    m_since.start();
    m_waiting << done;
    withKey([this, said, windows, round = ++m_round, apps = QPointer<Apps>(&apps)](const QString &key) {
        if (round != m_round || !m_busy)
            return;
        if (key.isEmpty() || !apps) {
            answer({{}, QStringLiteral("there is no key")});
            return;
        }
        QStringList open;
        for (qsizetype i = 0; i < windows.size() && i < mostWindows; ++i)
            open << nameOf(windows[i]);
        post(key, said, open, questions(*apps, windows), m_places.within, [this, round, windows, apps, here = isHere()](const JsonAnswer &reply) {
            if (round != m_round || !m_busy)
                return;
            const qint64 took = m_since.elapsed();
            if (reply.ok() && apps) {
                m_restsFor = m_lateInARow = 0;
                setTrouble({});
                const QJsonObject answers = reply.body.value("answers").toObject();
                Answer found = here ? read(answers, *apps, windows, enoughHere, surerHere) : read(answers, *apps, windows);
                if (const double all = answers["whole"].toObject()["noul"].toDouble(); here && found.command.isValid() && all < allHere) {
                    found.command = {};
                    found.why += QStringLiteral(", which may not be all of it (%1%)").arg(qRound(all * 100));
                }
                const Pick order = picked(answers, "order");
                found.isOrder = order.what == "order" && order.sure >= surer;
                found.isLikelyOrder = order.what == "order" && order.sure >= likely;
                found.isTalk = order.what == "talk" && order.sure >= likely;
                if (order.what == "order" || order.what == "talk")
                    found.why += QStringLiteral(", and %1 for Omargo (%2%)").arg(found.isOrder ? "surely" : found.isLikelyOrder ? "likely" : found.isTalk ? "likely not" : "maybe").arg(qRound(order.sure * 100));
                found.why = QStringLiteral("%1, after %2 ms").arg(found.why).arg(took);
                answer(found);
                return;
            }
            // It would only take time to ask it once more right away.
            m_rests.start();
            m_restsFor = reply.status == 0 ? 20000 : 60000;
            if (here && reply.body.value("unloaded").toBool()) {
                // That takes some seconds, and the AI does it until then.
                m_restsFor = 3000;
                m_here->getReady();
                answer({{}, QStringLiteral("it isn't loaded")});
                return;
            }
            // Something else needs the graphics card, such as a game, and may do so for long.
            if (here && reply.status == 0)
                m_restsFor = qMin(20000 << qMin(m_lateInARow++, 5), 10 * 60 * 1000);
            noteTrouble(reply);
            answer({{}, reply.status == 0 ? QStringLiteral("no answer after %1 ms").arg(took) : QStringLiteral("error %1").arg(reply.status)});
        });
    });
}

QString Decider::company() const { return chosen() == "gemini" ? QStringLiteral("Google") : QStringLiteral("TypeSafe"); }

static QString stateOf(const QString &said, const QStringList &open) {
    return QStringLiteral("Said aloud or typed to Omargo, the assistant of this PC. What was said may be written down with a wrong word: %1\nOpen now: %2")
                              .arg(QString::fromUtf8(QJsonDocument(QJsonArray{said.simplified()}).toJson(QJsonDocument::Compact)), open.isEmpty() ? QStringLiteral("nothing") : open.join(", "));
}

void Decider::post(const QString &key, const QString &said, const QStringList &open, const QJsonObject &questions, int within, const JsonRequests::Done &done) {
    const QString state = stateOf(said, open);
    if (isHere())
        m_asking = askHere(state, questions, within, done);
    else
        send(key, state, questions, within, done);
}

void Decider::send(const QString &key, const QString &state, const QJsonObject &questions, int within, const JsonRequests::Done &done) {
    if (isHere()) {
        m_here->ask(state, questions, {}, within, done);
        return;
    }
    const bool google = chosen() == "gemini";
    // The preview of Jev knows a third more of these than its latest, see docs/providers.md.
    const QJsonObject body{{"model", google ? "gemini-decision-2" : "jev-preview"}, {google ? "input" : "state", state}, {"questions", questions}};
    const JsonRequests::Headers headers = google ? JsonRequests::Headers{{"x-goog-api-key", key.toUtf8()}} : JsonRequests::bearer(key);
    m_requests.postJson(google ? m_places.gemini : m_places.jev, body, headers, within, done);
}

// What would be done, in the words of the question about that.
static QString stepOf(const QString &kind, const QJsonObject &answers, const QJsonObject &questions) {
    const auto pick = [&](const char *question) {
        const QString what = picked(answers, question).what;
        return what == none ? QString() : what;
    };
    // Without where it is, which comes after its name there.
    const QString window = questions["window"].toObject()["criteria"].toObject()[pick("window")].toString().section(", workspace ", 0, 0).section(", in front: ", 0, 0);
    const QString app = pick("app"), number = pick("workspace");
    const QString workspace = number == "next" || number == "previous" ? "the " + number + " workspace" : number.isEmpty() ? QString() : "workspace " + number;
    if (kind == "open_app")
        return app.isEmpty() ? QString() : "open the app " + app;
    if (kind == "go_to_workspace")
        return workspace.isEmpty() ? QString() : "show " + workspace;
    if (window.isEmpty() || (kind == "move_window" && workspace.isEmpty()))
        return {};
    return kind == "go_to_window" ? "bring the open window of " + window + " to the front" : kind == "close_window" ? "close the window of " + window : "move the window of " + window + " to " + workspace;
}

// For this one every question is as much work again, where the others answer all of them at
// once. So it is first asked what kind of thing it is, then only what that needs, and at last
// whether what came out is all that they want.
QObject *Decider::askHere(const QString &state, const QJsonObject &questions, int within, const JsonRequests::Done &done) {
    // Goes with whoever gets this back, and takes what it asks along.
    auto *whole = new QObject(this);
    const auto since = std::make_shared<QElapsedTimer>();
    since->start();
    const auto over = [whole, done](const JsonAnswer &reply) {
        whole->deleteLater();
        done(reply);
    };
    const QJsonObject first{{"kind", questions["kind"]}, {"order", questions["order"]}};
    m_here->ask(state, first, {}, within, [this, whole, since, state, questions, within, over](const JsonAnswer &reply) {
        const QJsonObject answers = reply.body.value("answers").toObject();
        const Pick kind = picked(answers, "kind");
        static const QHash<QString, QStringList> needs{{"open_app", {"app"}}, {"go_to_workspace", {"workspace"}}, {"go_to_window", {"window"}}, {"close_window", {"window"}}, {"move_window", {"window", "workspace"}}};
        QJsonObject second;
        for (const QString &one : needs.value(kind.what))
            if (questions.contains(one))
                second[one] = questions[one];
        if (!reply.ok() || kind.sure < enoughHere || second.size() != needs.value(kind.what).size() || second.isEmpty())
            return over(reply);
        m_here->ask(state, second, {}, qMax(1, within - int(since->elapsed())), [this, whole, since, state, questions, within, kind, answers, over](const JsonAnswer &reply) {
            JsonAnswer all = reply;
            QJsonObject both = answers;
            const QJsonObject more = reply.body.value("answers").toObject();
            double least = kind.sure;
            for (auto one = more.begin(); one != more.end(); ++one) {
                both[one.key()] = one.value();
                least = std::min(least, picked(more, one.key()).sure);
            }
            all.body["answers"] = both;
            const QString step = stepOf(kind.what, both, questions);
            if (!reply.ok() || step.isEmpty() || least < enoughHere)
                return over(all);
            const QJsonObject third{{"whole", QJsonObject{{"type", "noul"}, {"instructions", "The assistant would do only this: " + step + ". Is that exactly what the user asks it to do now, and all of it?"},
                                                          {"criteria", QJsonObject{{"true", "Yes, after that there is nothing left of what they asked for"},
                                                                                   {"false", "No, they ask for something else, for more than that, or for another time, or they ask nothing of the assistant"}}}}}};
            m_here->ask(state, third, {}, qMax(1, within - int(since->elapsed())), [both, over](const JsonAnswer &reply) {
                JsonAnswer all = reply;
                QJsonObject three = both;
                three["whole"] = reply.body.value("answers").toObject().value("whole");
                all.body["answers"] = three;
                over(all);
            })->setParent(whole);
        })->setParent(whole);
    })->setParent(whole);
    return whole;
}

// As long a list as anybody has, and nothing of theirs in it.
void Decider::tryHere(const std::function<void(bool right, int took, const QString &problem)> &done) {
    static const QStringList kinds{"Alarm Clock", "Archive Manager", "Audio Mixer", "Backup Tool", "Barcode Scanner", "Bluetooth Manager", "Calculator", "Calendar", "Camera", "Character Map", "Chess", "Color Picker", "Contacts", "Crosswords",
                                   "Database Browser", "Dictionary", "Disk Usage", "Document Viewer", "Download Manager", "Drawing Board", "E-book Reader", "File Manager", "Firewall", "Flight Simulator", "Font Viewer", "Genealogy", "Habit Tracker",
                                   "Image Viewer", "Invoice Maker", "Journal", "Karaoke", "Keyboard Settings", "Language Course", "Mail", "Maps", "Mind Maps", "Movie Player", "Music Player", "News Reader", "Notes", "Package Updates", "Password Manager",
                                   "Photo Library", "Podcast Player", "Presentation Maker", "Printer Settings", "Puzzle Box", "Recipes", "Remote Desktop", "Screen Recorder", "Sound Recorder", "Spreadsheet", "Stopwatch", "System Monitor", "Terminal",
                                   "Text Editor", "Torrents", "Video Editor", "Virtual Machines", "Weather", "Web Browser", "World Clock"};
    QJsonObject app{{none, "No app of this list, or it isn't about an app"}};
    for (const QString &kind : kinds)
        app[kind] = QString();
    QJsonObject all = questions(*std::make_unique<Apps>(QStringList{QStringLiteral(":/no-apps")}), {});
    all["app"] = choice("Which app do they want to open? They may say what it is for, or its name may be written down wrong.", app);
    static constexpr int patience = 60000;
    const auto since = std::make_shared<QElapsedTimer>();
    since->start();
    askHere(stateOf(QStringLiteral("Start the calculator for me, please"), {"Web Browser", "Text Editor"}), all, patience, [since, done](const JsonAnswer &reply) {
        // It is at work all that time, so it is only slow.
        if (reply.status == 0 && since->elapsed() >= patience * 9 / 10)
            return done(false, int(since->elapsed()), {});
        if (!reply.ok())
            return done(false, 0, reply.status == 0 ? tr("It didn't answer.") : tr("It didn't work. Ollama says: %1").arg(reply.status));
        const QJsonObject answers = reply.body.value("answers").toObject();
        done(picked(answers, "app").what == "Calculator", int(since->elapsed()), {});
    });
}

void Decider::noteTrouble(const JsonAnswer &reply) {
    if (isHere())
        return;
    // A key that Google doesn't know is a 400 there.
    if (reply.status == 401 || reply.status == 403 || (reply.status == 400 && QJsonDocument(reply.body).toJson().contains("API_KEY")))
        setTrouble(tr("%1 turned the key down. Copy it once more.").arg(company()));
    else if (reply.status == 429)
        setTrouble(tr("%1 allows no more for now. Until then your AI does it, as before.").arg(company()));
}

void Decider::endTest(const QString &outcome) {
    ++m_test;
    if (!m_testing && m_outcome == outcome)
        return;
    m_testing = false;
    m_outcome = outcome;
    emit changed();
}

void Decider::test() {
    if (isHere())
        m_here->look(true);
    if (isHere() || !hasKey() || m_testing)
        return;
    endTest({});
    m_testing = true;
    emit changed();
    withKey([this, round = m_test, which = chosen()](const QString &key) {
        if (round != m_test)
            return;
        if (key.isEmpty()) {
            endTest(tr("The key isn't in the keyring any more. Fill it in once more."));
            return;
        }
        // Nothing of theirs is in it. Without a folder it would look for theirs.
        const auto someApps = std::make_shared<Apps>(QStringList{QStringLiteral(":/no-apps")});
        const auto since = std::make_shared<QElapsedTimer>();
        since->start();
        post(key, QStringLiteral("Bring me over to the third workspace, would you"), {}, questions(*someApps, {}), 6000, [this, round, which, someApps, since](const JsonAnswer &reply) {
            if (round != m_test || chosen() != which)
                return;
            const qint64 took = since->elapsed();
            const QString seconds = QLocale(QLocale::English).toString(took / 1000.0, 'f', 2);
            if (!reply.ok()) {
                noteTrouble(reply);
                endTest(!m_trouble.isEmpty() ? QString() : reply.status == 0 ? tr("%1 didn't answer. Is this PC online?").arg(company()) : tr("%1 answered with error %2. Try it again in a while.").arg(company()).arg(reply.status));
                return;
            }
            setTrouble({});
            m_restsFor = m_blindFor = 0;
            const Instant::Command command = read(reply.body.value("answers").toObject(), *someApps, {}).command;
            const bool right = command.actions.size() == 1 && command.actions[0].window == "workspace:3";
            endTest(!right ? tr("%1 answered, but didn't understand the test. Your AI does more then.").arg(company())
                           : took > m_places.within ? tr("It works, but the answer took %1 seconds. After %2 Omargo goes to your AI.").arg(seconds, QLocale(QLocale::English).toString(m_places.within / 1000.0, 'f', 1))
                                                    : tr("It works. %1 answered in %2 seconds.").arg(company(), seconds));
        });
    });
}

bool Decider::mayLook() const { return chosen() == "gemini" && m_settings->glances() && hasKey(); }

bool Decider::looks() const {
    return mayLook() && !(m_blindFor > 0 && m_blind.isValid() && m_blind.elapsed() < m_blindFor);
}

// The one on this PC keeps nothing from this PC.
bool Decider::picks() const { return isHere() ? hasKey() : looks(); }

static QString asJson(const QString &text) { return QString::fromUtf8(QJsonDocument(QJsonArray{text.simplified().left(600)}).toJson(QJsonDocument::Compact)); }

void Decider::look(const Look &at, int within, const std::function<void(const Seen &)> &done) {
    if (!looks() || at.picture.isEmpty()) {
        done({});
        return;
    }
    withKey([this, at, within, done](const QString &key) {
        // They may have turned it off while the keyring took its time.
        if (key.isEmpty() || !looks()) {
            done({});
            return;
        }
        const auto question = [](const QString &instructions, const QString &yes, const QString &no) {
            return QJsonObject{{"type", "noul"}, {"instructions", instructions}, {"criteria", QJsonObject{{"true_description", yes}, {"false_description", no}}}};
        };
        const QString text = "An assistant works on the PC of a user.\n" + (at.before.isEmpty() ? QString() : "Before this the user said: " + asJson(at.before) + '\n') + "The user said: " + asJson(at.said)
            + "\nWhat it did for that, from first to last: " + at.did.join(", ") + ".\nThe screen now:";
        QJsonObject questions{
            {"done", question("Does the picture show that all of what the user asked for is done, and done right?", "Everything they asked for is there, complete and correct, with nothing wrong, missing, extra or still loading",
                              "Something is missing, wrong, extra, in the wrong place, still loading, waiting for a click, failed, or can't be seen in the picture")},
            {"there", question("Has what the last step sets off come up in the picture, and finished loading?", "What that step leads to is on the screen and complete: a page, a window, a menu, a question, a sign-in, a message that it worked or an error",
                               "The screen still looks as it did before that step, or it is still busy: a spinner, gray placeholders, an empty page or window, a progress message")},
            {"tells", question("Does the user want to be told something in words: an answer, a summary, advice, or whether something is so?", "They have to hear or read something from the assistant itself",
                               "They want something done or shown on the screen, and seeing it there is enough")}};
        for (qsizetype i = 0; i < at.parts.size(); ++i)
            questions["part" + QString::number(i + 1)] = choice("How is it with this part of what the user asked for: " + asJson(at.parts[i]) + '?',
                {{"right", "The picture shows it: complete, correct and in the right place"},
                 {"wrong", "The picture shows that it went wrong: it is in the wrong place, column, row or field, incomplete, double, or not what they asked for"},
                 {"missing", "The picture shows the place where it should be, and it isn't there"},
                 {"unseen", "The picture can't tell: it would be in another window or on another page, it is gone by now, or this part asks for nothing that can be seen"}});
        const QJsonArray input{QJsonObject{{"type", "text"}, {"text", text}},
                               QJsonObject{{"type", "image"}, {"data", QString::fromLatin1(at.picture.toBase64())}, {"mime_type", at.mimeType}, {"resolution", "medium"}}};
        const auto since = std::make_shared<QElapsedTimer>();
        since->start();
        m_requests.postJson(m_places.gemini, {{"model", "gemini-decision-2"}, {"input", input}, {"questions", questions}}, {{"x-goog-api-key", key.toUtf8()}}, within, [this, since, done, parts = at.parts, closed = at.closed](const JsonAnswer &reply) {
            if (reply.ok()) {
                m_blindFor = 0;
                setTrouble({});
                Seen seen = saw(reply.body.value("answers").toObject(), parts, closed);
                seen.why += QStringLiteral(", after %1 ms").arg(since->elapsed());
                done(seen);
                return;
            }
            // One that is late now and then is no reason to stop.
            m_blind.start();
            m_blindFor = reply.status == 0 ? 5000 : 60000;
            noteTrouble(reply);
            done({false, false, reply.status == 0 ? QStringLiteral("no answer after %1 ms").arg(since->elapsed()) : QStringLiteral("error %1").arg(reply.status), {}, {}});
        });
    });
}

void Decider::pick(const QString &said, const QString &name, const QStringList &controls, const std::function<void(int, const QString &)> &done) {
    pickFrom(controls, "An assistant works on the PC of a user. The user said: " + asJson(said) + "\nIts plan says that the next click is on: " + asJson(name) + "\nThese controls are on the screen now.",
             "Which of the controls does the plan mean? Its name can be a little different from what the plan says. Pick one only when it plainly is that one.", done);
}

void Decider::answers(const QString &said, const QString &asks, const QStringList &buttons, const std::function<void(int, const QString &)> &done) {
    pickFrom(buttons, "An app on the PC of a user asks them something: " + asJson(asks) + "\nThe user said: " + asJson(said),
             "Which of these buttons of the app does the user want pressed? Pick one only when what they said is their answer to that question, and plainly means that button. "
             "When they ask something themselves, want something else done as well, or talk to somebody else, it is none of them.", done);
}

void Decider::pickFrom(const QStringList &list, const QString &text, const QString &question, const std::function<void(int, const QString &)> &done) {
    // Google takes no more than 255, and with one of them there is nothing to pick.
    constexpr qsizetype most = 250;
    if (!picks() || list.isEmpty() || list.size() > most) {
        done(-1, QStringLiteral("not asked"));
        return;
    }
    withKey([this, list, text, question, done](const QString &key) {
        if (key.isEmpty() || !picks()) {
            done(-1, QStringLiteral("not asked"));
            return;
        }
        QJsonObject all{{none, "None of these, or it isn't clear which"}};
        for (qsizetype i = 0; i < list.size(); ++i)
            all["c" + QString::number(i + 1)] = list[i].left(120);
        const auto since = std::make_shared<QElapsedTimer>();
        since->start();
        send(key, text, {{"control", choice(question, all)}}, m_places.within, [this, count = list.size(), since, done, enoughIs = isHere() ? sureOfButtonHere : surer](const JsonAnswer &reply) {
            if (!reply.ok()) {
                noteTrouble(reply);
                done(-1, reply.status == 0 ? QStringLiteral("no answer after %1 ms").arg(since->elapsed()) : QStringLiteral("error %1").arg(reply.status));
                return;
            }
            setTrouble({});
            const Pick pick = picked(reply.body.value("answers").toObject(), "control");
            const int which = pick.what.startsWith('c') ? pick.what.mid(1).toInt() - 1 : -1;
            const bool enough = which >= 0 && which < count && pick.sure >= enoughIs;
            done(enough ? which : -1, QStringLiteral("%1 (%2%), after %3 ms").arg(which < 0 ? QStringLiteral("none of them") : enough ? QStringLiteral("one of them") : QStringLiteral("one of them, which isn't enough")).arg(qRound(pick.sure * 100)).arg(since->elapsed()));
        });
    });
}

void Decider::sort(const QString &task, const QString &said, const std::function<void(Meant, const QString &)> &done) {
    withKey([this, task, said, done](const QString &key) {
        if (key.isEmpty()) {
            done(Meant::Unsure, QStringLiteral("there is no key"));
            return;
        }
        const auto quoted = [](const QString &text) { return QString::fromUtf8(QJsonDocument(QJsonArray{text.simplified().right(600)}).toJson(QJsonDocument::Compact)); };
        const QString text = "An assistant is at work on the PC of a user, in the middle of a task. The task: " + quoted(task) + "\nWhile it works, this is heard, which may be written down with a wrong word: " + quoted(said);
        const QJsonObject questions{{"meant", choice("What is meant by what was heard?",
                                                     {{"stop", "End the whole task now: they don't want it any more, or it has to stop right away. Not when only one thing in it should be different"},
                                                      {"correct", "The task goes on, but differently: something in it is wrong, was misheard, or should be another one than they said or than the assistant is doing now"},
                                                      {"add", "Something more to do, now or after this task, or a detail that only adds to it. Nothing that was asked before changes"},
                                                      {"how_far", "They only ask how far the assistant is, what it is doing now, or whether it is done yet"},
                                                      {"other", "Any other question or remark to the assistant, or it isn't clear"},
                                                      {"talk", "Not for the assistant: said to somebody else in the room or on the phone, from a video, or about something that has nothing to do with the PC"}})}};
        const auto since = std::make_shared<QElapsedTimer>();
        since->start();
        send(key, text, questions, m_places.soon, [this, since, done, here = isHere()](const JsonAnswer &reply) {
            if (!reply.ok()) {
                noteTrouble(reply);
                done(Meant::Unsure, reply.status == 0 ? QStringLiteral("no answer after %1 ms").arg(since->elapsed()) : QStringLiteral("error %1").arg(reply.status));
                return;
            }
            setTrouble({});
            QString why;
            const QJsonObject answers = reply.body.value("answers").toObject();
            const Meant what = here ? meant(answers, &why, sureOfRemarkHere, surerOfRemarkHere) : meant(answers, &why);
            done(what, QStringLiteral("%1, after %2 ms").arg(why).arg(since->elapsed()));
        });
    });
}

Decider::Meant Decider::meant(const QJsonObject &answers, QString *why, double enoughIs, double enoughToStop) {
    static const QHash<QString, Meant> all{{"stop", Meant::Stop}, {"correct", Meant::Correct}, {"add", Meant::Add}, {"how_far", Meant::HowFar}, {"talk", Meant::Talk}};
    const Pick pick = picked(answers, "meant");
    const Meant what = all.value(pick.what, Meant::Unsure);
    // To stop for something else throws the work away, and a question that isn't passed on gets no answer.
    const bool enough = pick.sure >= (what == Meant::Correct || what == Meant::Add ? enoughIs : enoughToStop);
    if (why)
        *why = QStringLiteral("%1 (%2%)%3").arg(pick.what.isEmpty() ? QStringLiteral("nothing") : pick.what).arg(qRound(pick.sure * 100)).arg(enough || what == Meant::Unsure ? "" : ", which isn't enough");
    return enough ? what : Meant::Unsure;
}

Decider::Seen Decider::saw(const QJsonObject &answers, const QStringList &parts, bool closed) {
    // Without an answer to one of them it is as unsure as can be.
    const auto chance = [&](const char *question, double otherwise) {
        const double said = answers.value(question).toObject().value("noul").toDouble(-1);
        return said >= 0 && said <= 1 ? said : otherwise;
    };
    const double done = chance("done", 0), there = chance("there", 0), tells = chance("tells", 1);
    Seen seen{done >= (closed ? sureClosed : sureDone) && tells < 0.5, there >= sureThere,
              QStringLiteral("done %1%, there %2%%3").arg(qRound(done * 100)).arg(qRound(there * 100)).arg(tells < 0.5 ? QString() : QStringLiteral(", and they want to be told something")), {}, {}};
    for (qsizetype i = 0; i < parts.size() && done <= surelyNotDone; ++i) {
        const QJsonObject chances = answers.value("part" + QString::number(i + 1)).toObject().value("probabilities").toObject();
        const double wrong = chances.value("wrong").toDouble(), missing = chances.value("missing").toDouble();
        if (!(wrong + missing >= sureOfPart && wrong + missing <= 1.01))
            continue;
        (wrong >= missing ? seen.wrong : seen.missing) << parts[i];
        seen.why += QStringLiteral(", part %1 of %2 %3 (%4%)").arg(i + 1).arg(parts.size()).arg(wrong >= missing ? "went wrong" : "isn't there").arg(qMin(100, qRound((wrong + missing) * 100)));
    }
    return seen;
}

QStringList Decider::partsOf(const QString &said) {
    static const QRegularExpression between("(?<=[.!?;])\\s+(?:(?:and|en)\\s+)?(?:(?:then|dan|daarna)\\s+)?|\\s*\\n\\s*|,?\\s+(?:and then|then|en dan|en daarna|daarna)\\s+|,\\s+(?:and|en)\\s+",
                                            QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression edge("^[\\s,.;]+|[\\s,.;]+$");
    QStringList parts;
    QString before; // Too short to be one, such as "Okay".
    for (QString part : said.split(between)) {
        part.remove(edge);
        if (part.isEmpty())
            continue;
        const bool isShort = part.count(' ') < 2;
        if (isShort && parts.isEmpty())
            before += part + ", ";
        else if (isShort || parts.size() == mostParts)
            parts.last() += ", " + part;
        else
            parts << std::exchange(before, {}) + part;
    }
    if (parts.isEmpty() && !before.isEmpty())
        parts << before.chopped(2);
    return parts;
}

void Decider::answer(const Answer &answer) {
    m_answer = answer;
    m_busy = false;
    const QList<Done> waiting = std::exchange(m_waiting, {});
    for (const Done &done : waiting)
        done(answer);
}

QJsonObject Decider::questions(Apps &apps, const QList<Window> &windows) {
    QJsonObject app{{none, "No app of this list, or it isn't about an app"}}, window{{none, "No window of this list, or it isn't about a window"}}, workspace{{none, "No workspace is named"}};
    const auto all = byName(apps);
    for (auto one = all.begin(); one != all.end(); ++one) {
        const QString kind = one->genericName.simplified().left(80);
        app[one.key()] = kind == one.key() ? QString() : kind;
    }
    for (qsizetype i = 0; i < windows.size() && i < mostWindows; ++i)
        window["w" + QString::number(i + 1)] = nameOf(windows[i]).left(100) + (windows[i].workspace.isEmpty() ? QString() : ", workspace " + windows[i].workspace)
            + (windows[i].focused && windows[i].onScreen ? ", in front: this is “this”, “it” and “the current app”" : "");
    for (int i = 1; i <= 10; ++i)
        workspace[QString::number(i)] = "Workspace " + QString::number(i);
    workspace["next"] = "The one after this";
    workspace["previous"] = "The one before this";
    QJsonObject questions{{"kind", choice("What does the user want the assistant to do? Pick something other than something_else only when it is one plain thing, and all of what they want.",
                            {{"open_app", "Start or open an app that is on this PC"},
                             {"go_to_workspace", "Go or switch to a workspace, also called desktop"},
                             {"go_to_window", "Bring a window that is open already to the front"},
                             {"close_window", "Close one window or app that is open now"},
                             {"move_window", "Move or send an open window to a workspace"},
                             {"something_else", "Anything else: a question, a website, a file, a tab, more than one thing or window, work inside an app, something said to somebody else or about another time, something not to do, or not clear"}})},
            {"workspace", choice("Which workspace do they want to go to, or to send a window to?", workspace)}};
    // Google takes 2 to 255 choices, and turns all of it down when one of them has fewer.
    questions["order"] = choice("Is this the user telling the assistant of this PC to do something on it?",
                                {{"order", "Yes, it is an instruction to the assistant: to do something in an app or on a website, or with a file, a mail, a message, a text, a drawing, a table, a window or a setting"},
                                 {"talk", "No, or it may well be something else: said to somebody else in the room or in a call, about something in the room, a story, a thought, a remark, from a video, or words that make no sense"}});
    if (app.size() > 1)
        questions["app"] = choice("Which app do they want to open? They may say what it is for, or its name may be written down wrong.", app);
    if (window.size() > 1)
        questions["window"] = choice("Which open window do they mean?", window);
    return questions;
}

Decider::Answer Decider::read(const QJsonObject &answers, Apps &apps, const QList<Window> &windows, double enoughIs, double enoughToClose) {
    const Pick kind = picked(answers, "kind");
    double least = kind.sure;
    // Only what that kind of thing needs counts: the rest was asked for nothing.
    const auto also = [&](const char *question) {
        const Pick pick = picked(answers, question);
        least = std::min(least, pick.sure);
        return pick.what == none ? QString() : pick.what;
    };
    const auto window = [&]() -> Window { return windows.value(also("window").mid(1).toInt() - 1); };
    Action action;
    QString say;
    if (kind.what == "open_app") {
        const App app = byName(apps).value(also("app"));
        action.type = Action::Open;
        action.text = app.id;
        if (app.isValid())
            say = tr("Opening %1").arg(app.name);
    } else if (kind.what == "go_to_workspace") {
        const QString which = also("workspace");
        const int number = numberOf(which);
        action.type = Action::Focus;
        action.window = "workspace:" + (which == "next" ? "+1" : which == "previous" ? "-1" : QString::number(number));
        if (number || which == "next" || which == "previous")
            say = number ? tr("Workspace %1").arg(number) : which == "next" ? tr("Next workspace") : tr("Previous workspace");
    } else if (kind.what == "go_to_window" || kind.what == "close_window" || kind.what == "move_window") {
        const Window which = window();
        const int number = kind.what == "move_window" ? numberOf(also("workspace")) : 0;
        action.type = kind.what == "go_to_window" ? Action::Focus : kind.what == "close_window" ? Action::CloseWindow : Action::MoveWindow;
        action.window = which.address;
        if (number)
            action.text = QString::number(number);
        if (which.isValid() && (number || action.type != Action::MoveWindow))
            say = action.type == Action::Focus ? tr("Going to %1").arg(nameOf(which)) : action.type == Action::CloseWindow ? tr("Closing %1").arg(nameOf(which)) : tr("%1 to workspace %2").arg(nameOf(which)).arg(number);
    } else {
        return {{}, QStringLiteral("something else (%1%)").arg(qRound(kind.sure * 100))};
    }
    const bool enough = !say.isEmpty() && least >= (action.type == Action::CloseWindow ? enoughToClose : enoughIs);
    return {enough ? Instant::Command{{action}, say, {}} : Instant::Command(),
            QStringLiteral("%1 (%2%)%3").arg(say.isEmpty() ? kind.what + QStringLiteral(", and not which") : say).arg(qRound(least * 100)).arg(enough ? QString() : QStringLiteral(", which isn't enough"))};
}
