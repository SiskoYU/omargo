#include "localprofile.h"

#include <QHostAddress>
#include <QUrl>

LocalProfile LocalProfile::from(const QJsonObject &kept) {
    LocalProfile profile;
    profile.direct = kept.value("direct").toBool();
    profile.context = kept.value("context").toInt() == small ? small : large;
    profile.compact = kept.value("compact").toBool();
    profile.normalized = kept.value("normalized").toBool();
    profile.steady = kept.value("steady").toBool();
    return profile;
}

QJsonObject LocalProfile::kept() const {
    // Only what is different, so an ordinary one leaves nothing behind.
    QJsonObject all;
    if (direct)
        all["direct"] = true;
    if (context == small)
        all["context"] = small;
    if (compact)
        all["compact"] = true;
    if (normalized)
        all["normalized"] = true;
    if (steady)
        all["steady"] = true;
    return all;
}

// See docs/local-models.md for the measurements.
LocalProfile LocalProfile::suggested(const QString &model, bool *measured) {
    // Another size, or somebody else's version of it, is another model.
    const bool points = model == "qwen3.5:4b", known = points || model == "bonsai-2:9b";
    if (measured)
        *measured = known;
    LocalProfile profile;
    profile.direct = profile.compact = true;
    profile.context = known ? small : large;
    // Both of them finish more when they are kept from changing their own digits
    // and names.
    profile.steady = known;
    // Bonsai misses nearly everything it points at, in any units. It does well
    // with the numbers of controls.
    profile.normalized = points;
    return profile;
}

LocalProfile LocalProfile::suggestedElsewhere(const QString &model) {
    // The names there are those of files and pages, so they never match one of
    // Ollama's. Qwen learned to point from 0 to 1000 as of its third version.
    LocalProfile profile;
    profile.compact = true;
    profile.normalized = model.contains("qwen3", Qt::CaseInsensitive);
    return profile;
}

LocalProfile LocalProfile::elsewhere() const {
    LocalProfile profile;
    profile.compact = compact;
    profile.normalized = normalized;
    return profile;
}

QString LocalProfile::endpoint(const QString &address) {
    const QUrl url(address.trimmed());
    QString host = url.host().toLower();
    if (host == "localhost" || QHostAddress(host).isLoopback())
        host = "localhost";
    QString path = url.path();
    while (path.endsWith('/'))
        path.chop(1);
    if (path.endsWith("/v1"))
        path.chop(3);
    if (host.isEmpty())
        return {};
    return QStringLiteral("%1://%2:%3%4").arg(url.scheme().toLower(), host.contains(':') ? '[' + host + ']' : host)
        .arg(url.port(url.scheme() == "https" ? 443 : 80)).arg(path);
}

Calibration Calibration::from(const QJsonObject &kept) {
    return {kept.value("digest").toString(), LocalProfile::from(kept.value("profile").toObject()), kept.value("hits").toInt(), kept.value("of").toInt()};
}

QJsonObject Calibration::kept() const { return {{"digest", digest}, {"profile", profile.kept()}, {"hits", hits}, {"of", of}}; }

bool Calibration::isAbout(const QString &version, const LocalProfile &now) const {
    // How long a conversation may be, and which requests skip the picture, have
    // nothing to do with one press in one picture.
    return !version.isEmpty() && digest == version && of > 0 && profile.direct == now.direct && profile.normalized == now.normalized && profile.steady == now.steady;
}

bool Calibration::covers(const QString &version, const LocalProfile &now) const {
    // Five of six, which is what the best of them does.
    return isAbout(version, now) && of >= 6 && hits * 6 >= of * 5;
}
