// SPDX-License-Identifier: GPL-3.0-or-later
#include "gamechecker.h"

#include <KLocalizedString>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QLocale>
#include <QNetworkReply>
#include <QSaveFile>
#include <QStandardPaths>

namespace {
constexpr int freshDays = 7;
// far above the real files, below anything that would hurt
constexpr qint64 biggest = 8 * 1024 * 1024;
const QString reportsFile = QStringLiteral("games-check.json");
const QString listFile = QStringLiteral("games-anticheat.json");

QByteArray read(const QString &path)
{
    QFile f(path);
    return f.open(QIODevice::ReadOnly) ? f.read(biggest) : QByteArray();
}

GameChecker::Places installedPlaces()
{
    return {QStandardPaths::locate(QStandardPaths::GenericDataLocation, QStringLiteral("raye-store/games-check.json")),
            QStandardPaths::writableLocation(QStandardPaths::CacheLocation),
            QUrl(QStringLiteral("https://raw.githubusercontent.com/AreWeAntiCheatYet/AreWeAntiCheatYet/master/games.json")),
            QUrl(QStringLiteral("https://raw.githubusercontent.com/Raye-Linux/store/main/data/games-check.json")),
            QDir::homePath()};
}
} // namespace

GameChecker::GameChecker(QObject *parent)
    : GameChecker(installedPlaces(), parent)
{
    refresh();
}

GameChecker::GameChecker(const Places &places, QObject *parent)
    : QObject(parent)
    , m_places(places)
{
    load();
}

void GameChecker::load()
{
    m_data.load(read(m_places.shipped));
    takeReports(read(m_places.cacheDir + QLatin1Char('/') + reportsFile));
    const QString list = m_places.cacheDir + QLatin1Char('/') + listFile;
    takeAntiCheatList(read(list), QFileInfo(list).lastModified().date());
}

// a copy with newer player reports than the one in hand
bool GameChecker::takeReports(const QByteArray &json)
{
    GameData candidate;
    if (!candidate.load(json) || candidate.reportsChecked() <= m_data.reportsChecked())
        return false;
    // a list fetched by this PC is newer than the one inside the copy
    const QString list = m_places.cacheDir + QLatin1Char('/') + listFile;
    m_data = candidate;
    takeAntiCheatList(read(list), QFileInfo(list).lastModified().date());
    return true;
}

bool GameChecker::takeAntiCheatList(const QByteArray &json, const QDate &day)
{
    // never older than what is in hand
    if (json.isEmpty() || day < m_data.antiCheatChecked())
        return false;
    return m_data.loadAntiCheatList(json, day, m_places.antiCheatAtLeast);
}

void GameChecker::refresh()
{
    fetch(m_places.antiCheatList, listFile,
          [this](const QByteArray &json) { return takeAntiCheatList(json, QDate::currentDate()); });
    // an older copy than ours is kept too: the week counts from the fetch
    fetch(m_places.reports, reportsFile, [this](const QByteArray &json) {
        GameData candidate;
        return candidate.load(json) && (takeReports(json), true);
    });
}

void GameChecker::fetch(const QUrl &url, const QString &file, std::function<bool(const QByteArray &)> take)
{
    const QString path = m_places.cacheDir + QLatin1Char('/') + file;
    const QFileInfo have(path);
    if (have.exists() && have.lastModified().daysTo(QDateTime::currentDateTime()) < freshDays)
        return;
    QNetworkRequest request(url);
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
    request.setTransferTimeout(30000);
    QNetworkReply *reply = m_network.get(request);
    connect(reply, &QNetworkReply::downloadProgress, reply, [reply](qint64 got, qint64) {
        if (got > biggest)
            reply->abort();
    });
    // no network, or junk: silent, the copy in hand answers
    connect(reply, &QNetworkReply::finished, this, [this, reply, path, take] {
        reply->deleteLater();
        if (reply->error() != QNetworkReply::NoError)
            return;
        const QByteArray json = reply->readAll();
        if (!take(json))
            return;
        QDir().mkpath(m_places.cacheDir);
        QSaveFile out(path);
        if (out.open(QIODevice::WriteOnly) && out.write(json) == json.size())
            out.commit();
        ++m_revision;
        Q_EMIT revisionChanged();
    });
}

QString GameChecker::shownDate(const QDate &date, const QString &format)
{
    QString shown = QLocale().toString(date, format);
    if (shown.endsWith(QLatin1Char('.')))
        shown.chop(1);
    return shown;
}

QVariantMap GameChecker::answer(const QString &name) const
{
    const GameAnswer a = m_data.answer(name);
    QVariantList sources;
    for (const GameSource &s : a.sources)
        sources << QVariantMap{{QStringLiteral("name"), s.name}, {QStringLiteral("url"), s.url},
                               {QStringLiteral("licence"), s.licence},
                               {QStringLiteral("checked"), shownDate(s.checked, i18nc("@info a date format, as in 23 December 2026", "d MMMM yyyy"))}};
    return {{QStringLiteral("verdict"), a.verdict}, {QStringLiteral("title"), a.title},
            {QStringLiteral("headline"), a.headline}, {QStringLiteral("detail"), a.detail},
            {QStringLiteral("change"), a.change}, {QStringLiteral("sources"), sources}};
}
