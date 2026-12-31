#include "speedreport.h"

#include <QClipboard>
#include <QDate>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLocale>
#include <QSaveFile>
#include <QStandardPaths>
#include <QtMath>

#include <algorithm>

namespace {

// With more than this only the chosen one takes part: nobody ticks hundreds of them.
constexpr qsizetype few = 12;

QString seconds(double value) { return QLocale().toString(value, 'f', 1); }

} // namespace

SpeedReport::SpeedReport(Providers *providers, const QString &file, QObject *parent) : QObject(parent), m_providers(providers), m_file(file) {
    if (m_file.isEmpty())
        m_file = QStandardPaths::writableLocation(QStandardPaths::GenericStateLocation) + "/omargo/speed.json";
    load();
    connect(providers, &Providers::changed, this, &SpeedReport::changed);
}

QVariantList SpeedReport::candidates() const {
    QVariantList all;
    const QString inUse = m_providers->current().value("id").toString();
    for (const QVariant &one : m_providers->list()) {
        const QVariantMap ai = one.toMap();
        if (ai["state"] != "ready")
            continue;
        const QString id = ai["id"].toString(), chosen = ai["model"].toString();
        // On this PC it takes minutes. And Google may block an account for it, as some people
        // wrote, so that is up to the user.
        const bool onlyInUse = ai["kind"] == "local" || id == "antigravity";
        QVariantList models;
        const auto add = [&](const QString &model, const QString &name, const QString &about) {
            const QString key = Job{id, model, {}}.key();
            models << QVariantMap{{"key", key}, {"name", name}, {"about", about}, {"picked", m_picks.value(key, model == chosen && (!onlyInUse || id == inUse))}};
        };
        const QVariantList listed = ai["models"].toList();
        QStringList added;
        for (const QVariant &each : listed) {
            const QVariantMap model = each.toMap();
            const QString name = model["id"].toString();
            if (listed.size() <= few || name == chosen) {
                add(name, model["name"].toString(), model["note"].toString());
                added << name;
            }
        }
        // It works without saying which models it has, and may have one that it picks itself.
        if (!added.contains(chosen) && (listed.isEmpty() || !chosen.isEmpty()))
            add(chosen, ai["tests"].toString().isEmpty() ? chosen.isEmpty() ? ai["name"].toString() : chosen : ai["tests"].toString(), {});
        all << QVariantMap{{"id", id}, {"name", ai["name"]}, {"kind", ai["kind"]}, {"models", models}};
    }
    return all;
}

QList<SpeedReport::Job> SpeedReport::queue() const {
    QList<Job> all, here;
    for (const QVariant &one : candidates()) {
        const QVariantMap ai = one.toMap();
        for (const QVariant &each : ai["models"].toList())
            if (const QVariantMap model = each.toMap(); model["picked"].toBool())
                (ai["kind"] == "local" ? here : all) << Job{ai["id"].toString(), model["key"].toString().section('\n', 1), ai["name"].toString()};
    }
    // The slow ones last, so there is something to see soon.
    return all + here;
}

int SpeedReport::minutes() const {
    int total = 0;
    for (const Job &job : queue())
        total += m_providers->find(job.id)["kind"] == "local" ? 120 : 30;
    return qCeil(total / 60.0);
}

QVariantMap SpeedReport::now() const {
    if (!m_running)
        return {};
    return {{"name", m_bench.name}, {"through", m_job.through}, {"request", m_trial ? qMin(m_trial->at() + 1, SpeedTrial::requests) : 0},
            {"requests", SpeedTrial::requests}, {"model", m_models - int(m_left.size())}, {"models", m_models}};
}

// How much of it was right, from 0 to 1.
double SpeedReport::share(const QVariantMap &result) {
    const int all = result["asked"].toInt() + result["aimed"].toInt();
    return all == 0 ? 0 : (result["right"].toInt() + result["hit"].toInt()) / double(all);
}

bool SpeedReport::isBetter(const QVariantMap &one, const QVariantMap &other) {
    const auto works = [](const QVariantMap &result) { return result["problem"].toString().isEmpty() && result["first"].toDouble() > 0; };
    if (works(one) != works(other))
        return works(one);
    if (works(one) && one["first"] != other["first"])
        return one["first"].toDouble() < other["first"].toDouble();
    return one["key"].toString() < other["key"].toString();
}

QVariantList SpeedReport::results() const {
    QList<QVariantMap> sorted = m_results.values();
    std::sort(sorted.begin(), sorted.end(), isBetter);
    return QVariantList(sorted.cbegin(), sorted.cend());
}

QString SpeedReport::advice() const {
    QList<QVariantMap> good;
    for (const QVariantMap &result : m_results)
        if (result["problem"].toString().isEmpty() && result["first"].toDouble() > 0)
            good << result;
    if (m_running || good.size() < 2)
        return {};
    std::sort(good.begin(), good.end(), [](const QVariantMap &one, const QVariantMap &other) {
        return share(one) != share(other) ? share(one) > share(other) : isBetter(one, other);
    });
    const QString best = good[0]["name"].toString(), through = good[0]["through"].toString();
    return share(good[0]) == 1 ? tr("%1 through %2 is the quickest of those that did everything right.").arg(best, through)
                               : tr("None of them did everything right. %1 through %2 came closest.").arg(best, through);
}

void SpeedReport::look() {
    for (const QVariant &one : m_providers->list()) {
        const QVariantMap ai = one.toMap();
        if (ai["state"] == "ready" && ai["kind"] == "subscription" && ai["models"].toList().isEmpty())
            m_providers->refreshOne(ai["id"].toString());
    }
}

void SpeedReport::pick(const QString &key, bool on) {
    m_picks[key] = on;
    emit changed();
}

void SpeedReport::start() {
    if (m_running)
        return;
    m_left = queue();
    if (m_left.isEmpty())
        return;
    m_models = int(m_left.size());
    m_running = true;
    next();
}

void SpeedReport::stop() {
    if (!m_running)
        return;
    ++m_serial;
    m_running = false;
    m_left.clear();
    delete m_trial;
    m_bench = {};
    emit changed();
}

void SpeedReport::next() {
    m_bench = {};
    if (m_left.isEmpty()) {
        m_running = false;
        emit changed();
        return;
    }
    m_job = m_left.takeFirst();
    m_bench.name = m_job.model;
    emit changed();
    m_providers->bench(m_job.id, m_job.model, [guard = QPointer<SpeedReport>(this), mine = ++m_serial](const Providers::Bench &bench) {
        if (guard && mine == guard->m_serial)
            guard->begin(bench);
    });
}

void SpeedReport::begin(const Providers::Bench &bench) {
    const QString known = m_bench.name;
    m_bench = bench;
    if (m_bench.name.isEmpty())
        m_bench.name = known;
    if (!bench.why.isEmpty())
        return keep(bench.why);
    m_trial = new SpeedTrial(bench.setup, this);
    connect(m_trial, &SpeedTrial::progress, this, &SpeedReport::changed);
    connect(m_trial, &SpeedTrial::finished, this, &SpeedReport::keep);
    m_trial->start();
}

void SpeedReport::keep(const QString &problem) {
    QVariantMap result = (m_trial ? m_trial->score() : SpeedTrial::Score()).map();
    result.insert({{"key", m_job.key()}, {"id", m_job.id}, {"model", m_job.model}, {"name", m_bench.name}, {"through", m_job.through},
                   {"day", QDate::currentDate().toString(Qt::ISODate)}, {"problem", problem}});
    m_results[m_job.key()] = result;
    save();
    emit measured(QStringLiteral("%1 through %2: first step %3 s (%4 to %5), whole request %6 s, %7 of %8 right, %9%10")
                      .arg(result["name"].toString(), m_job.through, seconds(result["first"].toDouble()), seconds(result["fastest"].toDouble()),
                           seconds(result["slowest"].toDouble()), seconds(result["whole"].toDouble()))
                      .arg(result["right"].toInt()).arg(result["asked"].toInt())
                      .arg(QStringLiteral("%1 of %2 places in the picture").arg(result["hit"].toInt()).arg(result["aimed"].toInt()), problem.isEmpty() ? QString() : ", " + problem));
    if (m_trial) {
        // It is the one that says this.
        m_trial->disconnect(this);
        m_trial->deleteLater();
        m_trial = nullptr;
    }
    QTimer::singleShot(0, this, [this, mine = m_serial] {
        if (m_running && mine == m_serial)
            next();
    });
}

void SpeedReport::clear() {
    if (m_running)
        return;
    m_results.clear();
    QFile::remove(m_file);
    emit changed();
}

void SpeedReport::load() {
    QFile file(m_file);
    if (!file.open(QIODevice::ReadOnly))
        return;
    for (const QJsonValue &one : QJsonDocument::fromJson(file.readAll())["results"].toArray()) {
        const QVariantMap result = one.toObject().toVariantMap();
        if (!result["key"].toString().isEmpty() && !result["name"].toString().isEmpty())
            m_results[result["key"].toString()] = result;
    }
}

void SpeedReport::save() const {
    QJsonArray all;
    for (const QVariant &one : results())
        all << QJsonObject::fromVariantMap(one.toMap());
    QDir().mkpath(QFileInfo(m_file).path());
    QSaveFile file(m_file);
    if (file.open(QIODevice::WriteOnly) && file.write(QJsonDocument(QJsonObject{{"results", all}}).toJson()) >= 0
        && file.setPermissions(QFile::ReadOwner | QFile::WriteOwner))
        file.commit();
}

QString SpeedReport::text() const {
    // A name with a bar in it would begin a column of its own.
    const auto cell = [](QString words) { return words.replace('|', '/').simplified(); };
    QStringList lines{tr("| Model | Through | First step | Between | Whole request | Right | Places in the picture | Measured on |"), "|---|---|---|---|---|---|---|---|"};
    for (const QVariant &one : results()) {
        const QVariantMap r = one.toMap();
        const bool timed = r["first"].toDouble() > 0;
        QStringList cells{cell(r["name"].toString()), cell(r["through"].toString()), timed ? tr("%1 s").arg(seconds(r["first"].toDouble())) : cell(r["problem"].toString()),
                          timed ? tr("%1 and %2 s").arg(seconds(r["fastest"].toDouble()), seconds(r["slowest"].toDouble())) : "",
                          timed ? tr("%1 s").arg(seconds(r["whole"].toDouble())) : "", tr("%1 of %2").arg(r["right"].toInt()).arg(r["asked"].toInt()),
                          r["aimed"].toInt() > 0 ? tr("%1 of %2").arg(r["hit"].toInt()).arg(r["aimed"].toInt()) : "", r["day"].toString()};
        lines << "| " + cells.join(" | ") + " |";
    }
    return lines.join('\n') + '\n';
}

void SpeedReport::copy() const { QGuiApplication::clipboard()->setText(text()); }
