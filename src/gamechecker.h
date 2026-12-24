// SPDX-License-Identifier: GPL-3.0-or-later
// "Does this game work?" for the page: the copy shipped with the Store,
// then a newer one fetched now and then. Nothing about the person or the
// game asked about is sent: whole public files are downloaded. Without a
// network the last copy answers, with its own date.
#pragma once

#include "gamecheck.h"

#include <QNetworkAccessManager>
#include <QObject>
#include <QUrl>
#include <QVariantMap>
#include <functional>

class GameChecker : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QStringList installed READ installed CONSTANT)
    // goes up when a newer copy came in: ask again
    Q_PROPERTY(int revision READ revision NOTIFY revisionChanged)

public:
    struct Places {
        QString shipped;  // games-check.json of the package
        QString cacheDir; // where newer copies are kept
        QUrl antiCheatList, reports;
        QString home;
        int antiCheatAtLeast = 500;
    };

    explicit GameChecker(QObject *parent = nullptr);
    explicit GameChecker(const Places &places, QObject *parent = nullptr);

    QStringList installed() const { return installedSteamGames(m_places.home); }
    int revision() const { return m_revision; }

    // a date as a sentence takes it: the sentence brings its own full stop
    static QString shownDate(const QDate &date, const QString &format);

    Q_INVOKABLE QVariantMap answer(const QString &name) const;
    Q_INVOKABLE QStringList suggest(const QString &typed) const { return m_data.suggest(typed, 8); }
    // fetches what is older than a week
    Q_INVOKABLE void refresh();

Q_SIGNALS:
    void revisionChanged();

private:
    void load();
    bool takeReports(const QByteArray &json);
    bool takeAntiCheatList(const QByteArray &json, const QDate &day);
    void fetch(const QUrl &url, const QString &file, std::function<bool(const QByteArray &)> take);

    Places m_places;
    GameData m_data;
    QNetworkAccessManager m_network;
    int m_revision = 0;
};
