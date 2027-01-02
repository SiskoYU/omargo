#include "ownsettings.h"

#include <QRegularExpression>
#include <QVersionNumber>

#include <algorithm>
#include <optional>

#include "debuglog.h"
#include "providers.h"
#include "settings.h"
#include "speaker.h"
#include "voice.h"

namespace {

// Enough to choose from, for a service that has hundreds.
constexpr int mostModels = 40;

bool isSame(const QString &a, const QString &b) { return a.compare(b, Qt::CaseInsensitive) == 0; }

std::optional<bool> onOrOff(const QString &value) {
    if (QStringList{"on", "true", "yes", "1"}.contains(value.toLower()))
        return true;
    if (QStringList{"off", "false", "no", "0"}.contains(value.toLower()))
        return false;
    return {};
}

QStringList namesOf(const QVariantList &some) {
    QStringList names;
    for (const QVariant &one : some)
        names << one.toMap().value("name").toString();
    return names;
}

// Those that are there. One that has gone missing is in the list as well.
QVariantList modelsOf(const QVariantMap &provider) {
    QVariantList models;
    for (const QVariant &one : provider.value("models").toList())
        if (one.toMap().value("fits").toBool())
            models << one;
    return models;
}

QString nameOfModel(const QVariantMap &provider) {
    const QString model = provider.value("model").toString();
    for (const QVariant &one : provider.value("models").toList())
        if (one.toMap().value("id") == model)
            return one.toMap().value("name").toString();
    return model;
}

// "GPT-6.2 Sol" is {gpt, sol} of version 6.2. How large a model is, as in "9b",
// is one of its words.
struct ModelName {
    QStringList words;
    QVersionNumber version;
};

ModelName nameIn(const QString &text) {
    static const QRegularExpression number("(\\d+(?:[.-]\\d+)*)(?![\\p{L}\\d])", QRegularExpression::UseUnicodePropertiesOption),
        comma("(?<=\\d),(?=\\d)"), word("[\\p{L}\\d]+", QRegularExpression::UseUnicodePropertiesOption);
    ModelName name;
    QString rest = text.toLower().replace(comma, ".");
    if (const auto match = number.match(rest); match.hasMatch()) {
        name.version = QVersionNumber::fromString(match.captured(1).replace('-', '.'));
        rest.replace(match.capturedStart(), match.capturedLength(), " ");
    }
    for (auto words = word.globalMatch(rest); words.hasNext();)
        name.words << words.next().captured();
    return name;
}

// The settings that are one of a few words, as they are kept.
struct Choice {
    const char *setting;
    QString (Settings::*now)() const;
    void (Settings::*set)(const QString &);
    // What it is called for the AI, and what that is as it is kept.
    QList<std::pair<QString, QString>> values;
    const char *about;
};

const QList<Choice> &choices() {
    static const QList<Choice> all{
        {"listening", &Settings::talking, &Settings::setTalking, {{"always", "always"}, {"held", "held"}},
         "off is to stop listening for now, and leaves the rest as it is: take that for \"stop listening\"; always is until the user turns it off, and they are asked before that; "
         "held is only while they hold the shortcut down, from now on"},
        {"pointer_speed", &Settings::speed, &Settings::setSpeed, {{"calm", "calm"}, {"balanced", "balanced"}, {"fast", "fast"}}, "how fast the pointer moves"},
        {"sees", &Settings::view, &Settings::setView, {{"window", "window"}, {"screen", "screen"}},
         "window is only the one in front; screen is all of the monitor in use, and the user is asked before that"},
        {"asks_first", &Settings::confirm, &Settings::setConfirm, {{"every_step", "always"}, {"risky_steps", "risky"}},
         "when Omargo asks before it does something; the user is asked before risky_steps"},
        {"voice_goes_to", &Settings::hearing, &Settings::setHearing, {{"ai", "ai"}, {"this_pc", "here"}},
         "ai is the sound of what the user says; with this_pc the AI only gets the text; the user is asked before ai"},
    };
    return all;
}

QString named(const Choice &choice, const QString &kept) {
    for (const auto &[name, value] : choice.values)
        if (value == kept)
            return name;
    return kept;
}

// Between one name and the next, without the last being anything else.
QString listed(QStringList names, qsizetype most) {
    const qsizetype more = names.size() - most;
    names = names.mid(0, most);
    return names.join(", ") + (more > 0 ? QStringLiteral(", …") : QString());
}

} // namespace

QStringList OwnSettings::kindsOf(const QVariantList &models) {
    static const QRegularExpression word("(?<![\\p{L}\\d.])\\p{Lu}\\p{Ll}{2,}(?![\\p{L}\\d])", QRegularExpression::UseUnicodePropertiesOption);
    QStringList kinds;
    for (const QVariant &one : models)
        for (auto words = word.globalMatch(one.toMap().value("name").toString().section(": ", -1)); words.hasNext();)
            kinds << words.next().captured();
    kinds.removeDuplicates();
    return kinds;
}

QStringList OwnSettings::names() {
    return {"ai", "model", "fast_mode", "answer_aloud", "voice", "language", "listening", "pointer_speed", "sees", "asks_first", "asks_to_close", "voice_goes_to", "debug_log", "mark"};
}

QVariantList OwnSettings::modelsCalled(const QString &said, const QVariantList &all) {
    QVariantList models = all;
    models.removeIf([](const QVariant &one) { return !one.toMap().value("fits", true).toBool(); });
    for (const QVariant &one : models)
        if (isSame(one.toMap().value("id").toString(), said.trimmed()) || isSame(one.toMap().value("name").toString(), said.trimmed()))
            return {one};

    ModelName wanted = nameIn(said);
    static const QStringList around{"the", "your", "a", "an", "to", "model", "version", "de", "het", "een", "je", "jouw", "naar", "versie"};
    wanted.words.removeIf([](const QString &word) { return around.contains(word); });
    // Any of them is "GPT", so that word says nothing.
    QStringList shared = models.isEmpty() ? QStringList() : nameIn(models.first().toMap().value("name").toString()).words;
    for (const QVariant &one : models) {
        const QStringList words = nameIn(one.toMap().value("name").toString()).words;
        shared.removeIf([&](const QString &word) { return models.size() < 2 || !words.contains(word); });
    }
    // Who made it doesn't either: "OpenAI: GPT-6.2".
    for (const QVariant &one : models)
        shared << nameIn(one.toMap().value("name").toString().section(": ", 0, -2)).words;
    if (std::all_of(wanted.words.cbegin(), wanted.words.cend(), [&](const QString &word) { return shared.contains(word); }))
        return {};

    // The newest of each kind, for two of another kind aren't an older and a newer one.
    struct Kind {
        QStringList words;
        QVersionNumber newest;
        QVariantList models;
    };
    QList<Kind> kinds;
    qsizetype fewest = 0;
    for (const QVariant &one : models) {
        const ModelName name = nameIn(one.toMap().value("name").toString());
        const bool fits = std::all_of(wanted.words.cbegin(), wanted.words.cend(), [&](const QString &word) { return name.words.contains(word); })
            && (wanted.version.isNull() || wanted.version.isPrefixOf(name.version));
        if (!fits)
            continue;
        // "Sol" is rather the Sol than the Sol Mini, however new that one is.
        const qsizetype more = std::count_if(name.words.cbegin(), name.words.cend(), [&](const QString &word) { return !shared.contains(word) && !wanted.words.contains(word); });
        if (kinds.isEmpty() || more < fewest)
            kinds.clear();
        else if (more > fewest)
            continue;
        fewest = more;
        const auto kind = std::find_if(kinds.begin(), kinds.end(), [&](const Kind &known) { return known.words == name.words; });
        if (kind == kinds.end())
            kinds << Kind{name.words, name.version, {one}};
        else if (name.version > kind->newest)
            *kind = {name.words, name.version, {one}};
        else if (name.version == kind->newest)
            kind->models << one;
    }
    QVariantList best;
    for (const Kind &kind : std::as_const(kinds))
        best << kind.models;
    return best;
}

OwnSettings::Change OwnSettings::change(const QString &setting, const QString &given) const {
    const QString value = given.trimmed();
    if (setting == "ai")
        return ai(value);
    if (setting == "model")
        return model(value);
    if (setting == "fast_mode")
        return fastMode(value);
    if (setting == "answer_aloud")
        return answerAloud(value);
    if (setting == "voice")
        return voice(value);
    if (setting == "language")
        return language(value);
    if (setting == "mark")
        return mark(value);
    if (setting == "debug_log") {
        Change change{setting};
        const auto on = onOrOff(value);
        if (!on) {
            change.why = tr("It can be on or off.");
            return change;
        }
        change.value = *on ? "on" : "off";
        change.already = d.settings->debug() == *on;
        change.say = *on ? tr("The debug log is on") : tr("The debug log is off");
        // It writes down what the AI does, so that isn't for the AI to end.
        if (!*on) {
            change.title = tr("Turn the debug log off?");
            change.detail = tr("What Omargo does is then no longer written down. What is in the log already stays there.");
        }
        return change;
    }

    if (setting == "asks_to_close") {
        Change change{setting};
        const auto on = onOrOff(value);
        if (!on) {
            change.why = tr("It can be on or off.");
            return change;
        }
        change.value = *on ? "on" : "off";
        change.already = d.settings->asksToClose() == *on;
        change.say = *on ? tr("I ask before I close a window") : tr("I close a window without asking");
        if (!*on) {
            change.title = tr("Close windows without asking?");
            change.detail = d.settings->confirm() == "always" ? tr("Omargo asks before every step now, so before this too.")
                                                              : tr("Most apps ask about what isn't saved, but not all of them do. Omargo still asks about a terminal, and before it closes all windows at once.");
        }
        return change;
    }

    for (const Choice &choice : choices()) {
        if (setting != choice.setting)
            continue;
        Change change{setting};
        // Not a choice that is kept, but what "you can stop listening" asks for.
        if (setting == "listening" && (isSame(value, "off") || isSame(value, "stop"))) {
            change.value = "off";
            change.say = tr("I stopped listening. The shortcut turns it on again");
            return change;
        }
        QStringList names;
        for (const auto &[name, kept] : choice.values) {
            names << name;
            if (isSame(name, value) || isSame(kept, value))
                change.value = kept;
        }
        if (change.value.isEmpty()) {
            change.why = tr("It can be: %1.").arg(names.join(", "));
            return change;
        }
        change.already = (d.settings->*choice.now)() == change.value;
        const QString &now = change.value;
        if (setting == "listening") {
            change.say = now == "always" ? tr("Press the shortcut and I listen, until you press it again") : tr("Listening only while you hold the shortcut");
            if (now == "always") {
                change.title = tr("Listen until you turn it off?");
                change.detail = tr("The shortcut then turns the microphone on until you press it again, and not only while you hold it down.");
            }
        } else if (setting == "pointer_speed") {
            change.say = now == "calm" ? tr("The pointer moves calmly") : now == "fast" ? tr("The pointer moves fast") : tr("The pointer moves at its usual speed");
        } else if (setting == "sees") {
            change.say = now == "window" ? tr("I only look at the window in front") : tr("I look at the whole screen");
            if (now == "screen") {
                change.title = tr("Look at the whole screen?");
                change.detail = tr("Pictures for the AI then show everything on the monitor you use, not only the window in front. Private apps stay out of them.");
            }
        } else if (setting == "asks_first") {
            change.say = now == "always" ? tr("I ask before every step") : tr("I ask before risky steps");
            if (now == "risky") {
                change.title = tr("Ask you less often?");
                change.detail = tr("Only before Omargo sends, deletes, buys or installs something, and other steps that are hard to take back.");
            }
        } else if (setting == "voice_goes_to") {
            const QVariantMap provider = d.providers->current();
            const QString name = provider.value("name").toString();
            change.say = now == "ai" ? tr("%1 hears what you say").arg(name) : tr("The AI only gets the text of what you say");
            if (now == "ai" && !provider.value("hears").toBool()) {
                change.why = tr("%1 can't listen, so it only gets the text of what you say.").arg(nameOfModel(provider));
            } else if (now == "ai") {
                change.title = tr("Let %1 hear your voice?").arg(name);
                change.detail = tr("The sound of what you say then goes to the AI as well, not only the text of it.");
            } else if (d.voice && !d.voice->writes()) {
                change.why = tr("That needs something on this PC that turns speech into text. In Settings, General, “Check my setup” says how to get it.");
            }
        }
        return change;
    }
    return {setting, value, {}, tr("There is no setting “%1” to change like this. See Settings.").arg(setting)};
}

OwnSettings::Change OwnSettings::ai(const QString &value) const {
    Change change{"ai"};
    QStringList ready;
    QVariantMap wanted;
    for (const QVariant &one : d.providers->list()) {
        const QVariantMap provider = one.toMap();
        if (isSame(provider.value("id").toString(), value) || isSame(provider.value("name").toString(), value))
            wanted = provider;
        if (provider.value("state") == "ready")
            ready << provider.value("name").toString();
    }
    // "Switch to Astra": that is a model of the AI in use, and no other AI.
    if (wanted.isEmpty() && modelsCalled(value, modelsOf(d.providers->current())).size() == 1)
        return model(value);
    const QString name = wanted.value("name").toString(), id = wanted.value("id").toString();
    change.value = id;
    change.already = !id.isEmpty() && id == d.settings->provider();
    if (wanted.isEmpty())
        change.why = tr("There is no AI “%1” here. Ready to use: %2.").arg(value, ready.join(", "));
    else if (!change.already && wanted.value("state") != "ready")
        change.why = tr("%1 isn't ready: %2 That is done in Settings, under AI.").arg(name, wanted.value("status").toString());
    // Where the screen goes is for the user to read and agree to, in its own place.
    else if (wanted.value("leavesPc").toBool() && !d.settings->consented(id))
        change.why = tr("%1 gets pictures of your screen, and you haven't said yet that this is fine with you. That is done in Settings, under AI.").arg(name);
    change.say = tr("%1 from now on").arg(name);
    change.title = tr("Switch to %1?").arg(name);
    change.detail = wanted.value("privacy").toString() + ' ' + tr("It begins a new conversation.");
    return change;
}

OwnSettings::Change OwnSettings::model(const QString &value) const {
    Change change{"model"};
    const QVariantMap now = d.providers->current();
    const QVariantList models = modelsOf(now), called = modelsCalled(value, models);
    if (models.isEmpty())
        change.why = tr("There are no models to choose from right now. See Settings, under AI.");
    else if (called.isEmpty())
        change.why = tr("%1 has no model “%2”. There are: %3.").arg(now.value("name").toString(), value, listed(namesOf(models), mostModels));
    else if (called.size() > 1)
        change.why = tr("“%1” can be more than one model: %2.").arg(value, listed(namesOf(called), mostModels));
    if (!change.why.isEmpty())
        return change;
    const QVariantMap model = called.first().toMap();
    change.value = model.value("id").toString();
    change.already = change.value == now.value("model");
    change.say = tr("%1 from now on").arg(model.value("name").toString());
    return change;
}

OwnSettings::Change OwnSettings::fastMode(const QString &value) const {
    Change change{"fast_mode"};
    const QVariantMap now = d.providers->current();
    const auto on = onOrOff(value);
    if (!on)
        change.why = tr("It can be on or off.");
    else if (*on && now.value("kind") != "subscription")
        change.why = tr("Fast mode is only there with a ChatGPT plan.");
    else if (*on && !now.value("canBeFast").toBool())
        change.why = tr("%1 has no fast mode.").arg(nameOfModel(now));
    if (!change.why.isEmpty())
        return change;
    change.value = *on ? "on" : "off";
    change.already = now.value("fast").toBool() == *on;
    change.say = *on ? tr("Fast mode from now on") : tr("The usual speed from now on");
    return change;
}

OwnSettings::Change OwnSettings::answerAloud(const QString &value) const {
    Change change{"answer_aloud"};
    const auto on = onOrOff(value);
    if (!on)
        change.why = tr("It can be on or off.");
    else if (*on && !(d.speaker && d.speaker->available()))
        change.why = tr("There is no voice on this PC to answer with. Settings, under General, says how to get one.");
    if (!change.why.isEmpty())
        return change;
    change.value = *on ? "on" : "off";
    change.already = d.settings->speaks() == *on;
    change.say = *on ? tr("I talk back again") : tr("I no longer talk back");
    return change;
}

OwnSettings::Change OwnSettings::voice(const QString &value) const {
    Change change{"voice"};
    const QVariantList voices = d.speaker ? d.speaker->voices() : QVariantList();
    if (voices.isEmpty()) {
        change.why = tr("There is no other voice to choose. ChatGPT's voices come with Codex.");
        return change;
    }
    for (const QVariant &one : voices) {
        const QString id = one.toMap().value("id").toString(), name = one.toMap().value("name").toString();
        // "ChatGPT: Marin" is Marin.
        if (!isSame(id, value) && !isSame(name, value) && !isSame(name.section(": ", -1), value))
            continue;
        change.value = id;
        change.already = d.settings->voice() == id;
        change.say = id == "here" ? tr("A voice on this PC from now on") : tr("The voice %1 from now on").arg(name.section(": ", -1));
        return change;
    }
    change.why = tr("There is no voice “%1”. There are: %2.").arg(value, namesOf(voices).join(", "));
    return change;
}

OwnSettings::Change OwnSettings::language(const QString &value) const {
    Change change{"language"};
    // None in particular leaves it to what Voxtype is set to, if that is here.
    if (value.isEmpty() || isSame(value, "any")) {
        change.already = d.settings->speechLanguage().isEmpty();
        change.say = d.voice && d.voice->hasVoxtype() ? tr("I go by the language that Voxtype is set to") : tr("I find out which language you talk in");
        return change;
    }
    for (const QVariant &one : Voice::languages()) {
        const QVariantMap language = one.toMap();
        const QString name = language.value("name").toString();
        if (!isSame(language.value("id").toString(), value) && !isSame(name, value) && !isSame(language.value("note").toString(), value))
            continue;
        change.value = language.value("id").toString();
        change.already = d.settings->speechLanguage() == change.value;
        change.say = tr("I expect you to talk in %1").arg(name);
        return change;
    }
    change.why = tr("I don't know the language “%1”.").arg(value);
    return change;
}

OwnSettings::Change OwnSettings::mark(const QString &words) const {
    Change change{"mark", words, tr("Marked in the debug log")};
    // A complaint is marked the moment it is heard.
    change.already = !DebugLog::complaint(words).isEmpty();
    if (!d.debug || !d.debug->isOn())
        change.why = tr("The debug log is off, so there is nothing to mark. Say “debug log on” to turn it on.");
    return change;
}

OwnSettings::Change OwnSettings::presentation(const QString &given) const {
    const QString value = given == "on" ? QStringLiteral("bar") : given;
    Change change{"presentation", value};
    change.already = d.settings->presentation() == value;
    change.say = value == "bar" ? tr("The command bar is on")
        : value == "compact"    ? tr("I use the small panel from now on")
                                : tr("The command bar is off, and a small panel comes when there is something to read or to answer");
    return change;
}

void OwnSettings::make(const Change &change) const {
    const QString provider = d.settings->provider();
    const bool on = change.value == "on";
    if (change.setting == "ai")
        d.providers->choose(change.value);
    else if (change.setting == "model")
        d.providers->setModel(provider, change.value);
    else if (change.setting == "fast_mode")
        d.providers->setFast(provider, on);
    else if (change.setting == "answer_aloud")
        d.settings->setSpeaks(on);
    else if (change.setting == "voice")
        d.settings->setVoice(change.value);
    else if (change.setting == "language")
        d.settings->setSpeechLanguage(change.value);
    else if (change.setting == "debug_log")
        d.settings->setDebug(on);
    else if (change.setting == "asks_to_close")
        d.settings->setAsksToClose(on);
    else if (change.setting == "presentation")
        d.settings->setPresentation(change.value);
    else if (change.setting == "mark" && d.debug)
        d.debug->mark(change.value, true);
    for (const Choice &choice : choices())
        if (change.setting == choice.setting && std::any_of(choice.values.begin(), choice.values.end(), [&change](const auto &value) { return value.second == change.value; }))
            (d.settings->*choice.set)(change.value);
}

QString OwnSettings::described() const {
    const QVariantMap now = d.providers->current();
    const auto state = [](bool on) { return on ? QStringLiteral("on") : QStringLiteral("off"); };
    QStringList lines{QStringLiteral("How Omargo is set, by the names to change it with:")};

    QStringList others;
    for (const QVariant &one : d.providers->list()) {
        const QVariantMap provider = one.toMap();
        const QString id = provider.value("id").toString();
        if (id != d.settings->provider() && provider.value("state") == "ready" && (!provider.value("leavesPc").toBool() || d.settings->consented(id)))
            others << provider.value("name").toString();
    }
    lines << QStringLiteral("- ai: %1. %2").arg(now.value("name").toString(),
        others.isEmpty() ? QStringLiteral("No other is ready to use.") : QStringLiteral("Can also be: %1. The user is asked first, and it begins a new conversation.").arg(others.join(", ")));

    QStringList models;
    for (const QVariant &one : modelsOf(now)) {
        const QVariantMap model = one.toMap();
        const QString note = model.value("note").toString().simplified().left(120);
        models << model.value("name").toString() + (note.isEmpty() ? QString() : " (" + note + ')');
    }
    lines << QStringLiteral("- model: %1, which is what you are now. Can be: %2").arg(nameOfModel(now), listed(models, mostModels));
    lines << QStringLiteral("- fast_mode: %1. %2").arg(state(now.value("canBeFast").toBool() && now.value("fast").toBool()),
        now.value("canBeFast").toBool() ? QStringLiteral("On, answers come sooner and the plan is used up 2 to 2.5 times as fast.") : QStringLiteral("This model has none."));
    lines << QStringLiteral("- answer_aloud: %1%2 (the user may call it voice mode or talking back)")
                 .arg(state(d.settings->speaks()), d.speaker && d.speaker->available() ? QString() : QStringLiteral(", but there is no voice on this PC to do it with"));
    if (const QVariantList voices = d.speaker ? d.speaker->voices() : QVariantList(); !voices.isEmpty())
        lines << QStringLiteral("- voice: %1. Can be: %2").arg(d.settings->voice(), namesOf(voices).join(", "));
    lines << QStringLiteral("- language: %1. The language the user talks in; any goes by Voxtype").arg(d.settings->speechLanguage().isEmpty() ? QStringLiteral("any") : d.settings->speechLanguage());
    for (const Choice &choice : choices()) {
        QStringList values;
        for (const auto &one : choice.values)
            values << one.first;
        lines << QStringLiteral("- %1: %2. Can be: %3 (%4)").arg(QString::fromLatin1(choice.setting), named(choice, (d.settings->*choice.now)()), values.join(", "), QString::fromLatin1(choice.about));
    }
    lines << QStringLiteral("- asks_to_close: %1. Whether Omargo asks before it closes a window; the user is asked before off").arg(state(d.settings->asksToClose()));
    lines << QStringLiteral("- debug_log: %1. Writes down on this PC what Omargo does, to find out what went wrong").arg(state(d.debug && d.debug->isOn()));
    lines << QStringLiteral("- mark: puts a mark in the debug log, for something that went wrong");
    lines << QStringLiteral("Only the user changes these, in the Settings window (settings_window opens it). AI: signing in, keys, a server's address, and agreeing to an AI that wasn't used before. "
                            "General: the shortcut, the icon in the bar, starting at login, whether you look over your own work after an answer, and their own instructions. Privacy: the private apps, the names Omargo learned, "
                            "and the log of what was done. History: what was asked and done.");
    return lines.join('\n');
}
