// SPDX-License-Identifier: GPL-3.0-or-later
// "Does this game work?": one plain answer about a game, with where it
// comes from and the day it was checked. Never a promise.
#pragma once

#include <QDate>
#include <QHash>
#include <QList>
#include <QString>
#include <QStringList>

struct GameSource {
    QString name;
    QString url;
    QString licence;
    QDate checked;
};

struct GameAnswer {
    QString verdict = QStringLiteral("unknown"); // works, change, blocked, unknown
    QString title;
    QString headline;
    QString detail;
    QString change;
    QList<GameSource> sources;
};

// The small copy of the public data, and the rules that read it.
class GameData
{
public:
    // the copy made by tools/make-game-data.py; false (and nothing changed) on junk
    bool load(const QByteArray &json);
    // Are We Anti-Cheat Yet's own games.json, newer than the copy's part;
    // a list shorter than atLeast is a broken download
    bool loadAntiCheatList(const QByteArray &json, const QDate &fetched, int atLeast);
    // the newest day the player reports were checked
    QDate reportsChecked() const { return m_reportsSource.checked; }
    QDate antiCheatChecked() const { return m_antiCheatSource.checked; }

    GameAnswer answer(const QString &name) const;
    QStringList suggest(const QString &typed, int max) const;

private:
    struct AntiCheat {
        QString title, appId, status;
        QStringList kinds;
    };
    struct Reports {
        QString title, changeKind, changeValue;
        int total = 0, yes = 0, plainYes = 0, plainNo = 0;
    };
    struct Game {
        QString title;
        AntiCheat antiCheat;
        Reports reports;
        QString rayeUrl; // set: Raye knows it does not run
    };

    void index();

    QList<AntiCheat> m_antiCheat;
    QHash<QString, Reports> m_reports; // by Steam app id
    QHash<QString, QString> m_raye;    // name -> where the rule is explained
    QDate m_rayeChecked;
    GameSource m_antiCheatSource, m_reportsSource;
    QHash<QString, Game> m_games; // by folded name
};

// the games installed in Steam (its Flatpak or a plain one), sorted
QStringList installedSteamGames(const QString &home);
