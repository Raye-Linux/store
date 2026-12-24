// SPDX-License-Identifier: GPL-3.0-or-later
#include "gamecheck.h"

#include <KLocalizedString>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>

#include <algorithm>

namespace {
// below this, a few people are not an answer
constexpr int minReports = 5;
constexpr double worksShare = 0.75;

// "ELDEN RING™" and "Elden  Ring" are one game
QString folded(const QString &name)
{
    QString out;
    for (const QChar c : name.normalized(QString::NormalizationForm_D))
        if (c.isLetterOrNumber())
            out += c.toCaseFolded();
    // the trade mark sign decomposes into the letters TM
    if (name.contains(QChar(0x2122)) && out.endsWith(QLatin1String("tm")))
        out.chop(2);
    return out;
}

// A launch option comes from a stranger and is pasted by the person:
// only settings (NAME=value), %command% and plain switches pass.
bool safeOption(const QString &option)
{
    static const QRegularExpression shape(QStringLiteral(
        "^(?:[A-Za-z][A-Za-z0-9_]{1,40}=[A-Za-z0-9_.,:-]{1,60} +)*(?:%command%)?(?: *--?[A-Za-z][A-Za-z0-9_=-]{0,30})*$"));
    return !option.isEmpty() && option.size() <= 120 && !option.startsWith(QLatin1String("LD_"))
        && !option.contains(QLatin1String(" LD_")) && !option.contains(QLatin1String("battleye"), Qt::CaseInsensitive)
        && !option.contains(QLatin1String("eac"), Qt::CaseInsensitive) && shape.match(option).hasMatch();
}

QString changeText(const QString &kind, const QString &value)
{
    if (kind == QLatin1String("ge"))
        return i18n("Use GE-Proton. Add it with ProtonUp-Qt from the Store, then in Steam open the game's Properties, Compatibility, and choose it.");
    if (kind == QLatin1String("experimental"))
        return i18n("Use Proton Experimental. In Steam, open the game's Properties, Compatibility, and choose it.");
    if (kind == QLatin1String("option") && safeOption(value))
        return i18n("In Steam, open the game's Properties and paste this in Launch options: %1", value);
    return {};
}

GameSource sourceFrom(const QJsonObject &o)
{
    return {o.value(QLatin1String("name")).toString(), o.value(QLatin1String("url")).toString(),
            o.value(QLatin1String("licence")).toString(),
            QDate::fromString(o.value(QLatin1String("checked")).toString(), Qt::ISODate)};
}

QStringList strings(const QJsonValue &v)
{
    QStringList out;
    for (const auto &e : v.toArray())
        out << e.toString();
    return out;
}
} // namespace

bool GameData::load(const QByteArray &json)
{
    const QJsonObject root = QJsonDocument::fromJson(json).object();
    const QJsonObject sources = root.value(QLatin1String("sources")).toObject();
    const GameSource antiCheat = sourceFrom(sources.value(QLatin1String("awacy")).toObject());
    const GameSource reports = sourceFrom(sources.value(QLatin1String("protondb")).toObject());
    if (root.value(QLatin1String("format")).toInt() != 1 || !antiCheat.checked.isValid() || !reports.checked.isValid())
        return false;

    m_antiCheatSource = antiCheat;
    m_reportsSource = reports;
    // the copy names it in English; the page is in the person's language
    m_reportsSource.name = i18nc("@info source of an answer", "ProtonDB player reports");
    m_antiCheat.clear();
    for (const auto &v : root.value(QLatin1String("anticheat")).toArray()) {
        const QJsonObject o = v.toObject();
        m_antiCheat << AntiCheat{o.value(QLatin1String("n")).toString(), o.value(QLatin1String("s")).toString(),
                                 o.value(QLatin1String("st")).toString(), strings(o.value(QLatin1String("ac")))};
    }
    m_reports.clear();
    const QJsonObject all = root.value(QLatin1String("reports")).toObject();
    for (auto it = all.begin(); it != all.end(); ++it) {
        const QJsonArray a = it.value().toArray();
        if (a.size() == 7)
            m_reports.insert(it.key(), {a[0].toString(), a[5].toString(), a[6].toString(),
                                        a[1].toInt(), a[2].toInt(), a[3].toInt(), a[4].toInt()});
    }
    m_raye.clear();
    const QJsonObject raye = root.value(QLatin1String("raye")).toObject();
    m_rayeChecked = QDate::fromString(raye.value(QLatin1String("checked")).toString(), Qt::ISODate);
    for (const auto &v : raye.value(QLatin1String("blocked")).toArray())
        m_raye.insert(v.toObject().value(QLatin1String("n")).toString(), v.toObject().value(QLatin1String("url")).toString());
    index();
    return true;
}

bool GameData::loadAntiCheatList(const QByteArray &json, const QDate &fetched, int atLeast)
{
    QList<AntiCheat> list;
    for (const auto &v : QJsonDocument::fromJson(json).array()) {
        const QJsonObject o = v.toObject();
        const AntiCheat a{o.value(QLatin1String("name")).toString(),
                          o.value(QLatin1String("storeIds")).toObject().value(QLatin1String("steam")).toString(),
                          o.value(QLatin1String("status")).toString(), strings(o.value(QLatin1String("anticheats")))};
        if (!a.title.isEmpty() && !a.status.isEmpty())
            list << a;
    }
    if (list.isEmpty() || list.size() < atLeast || !fetched.isValid())
        return false;
    m_antiCheat = list;
    m_antiCheatSource.checked = fetched;
    index();
    return true;
}

void GameData::index()
{
    m_games.clear();
    QHash<QString, QString> nameById;
    for (auto it = m_reports.cbegin(); it != m_reports.cend(); ++it) {
        const QString key = folded(it->title);
        Game &g = m_games[key];
        // two Steam entries of one name: the one more people play
        if (it->total > g.reports.total)
            g.reports = *it;
        g.title = g.reports.title;
        nameById.insert(it.key(), key);
    }
    for (const AntiCheat &a : std::as_const(m_antiCheat)) {
        const QString byName = folded(a.title);
        // Steam may call it something else ("... Legacy"): both names answer
        const QString byId = a.appId.isEmpty() ? QString() : nameById.value(a.appId);
        Game &g = m_games[byName];
        g.title = a.title;
        g.antiCheat = a;
        if (!byId.isEmpty() && byId != byName) {
            g.reports = m_games.value(byId).reports;
            m_games[byId].antiCheat = a;
        }
    }
    for (auto it = m_raye.cbegin(); it != m_raye.cend(); ++it) {
        Game &g = m_games[folded(it.key())];
        if (g.title.isEmpty())
            g.title = it.key();
        g.rayeUrl = it.value();
    }
    m_games.remove(QString());
}

GameAnswer GameData::answer(const QString &name) const
{
    GameAnswer a;
    a.title = name.trimmed();
    const auto found = m_games.constFind(folded(name));
    const Game g = found == m_games.cend() ? Game() : *found;
    if (found != m_games.cend())
        a.title = g.title;

    const QString anti = g.antiCheat.status;
    const QString kinds = g.antiCheat.kinds.join(QLatin1String(", "));
    const bool enough = g.reports.total >= minReports;
    const double share = enough ? double(g.reports.yes) / g.reports.total : 0;

    if (!g.rayeUrl.isEmpty()) {
        a.verdict = QStringLiteral("blocked");
        a.headline = i18n("Does not run on Raye today");
        a.detail = i18n("Its anti-cheat does not accept Raye. There is no setting that changes this.");
        a.sources << GameSource{i18n("Raye team, from the game maker's requirements"), g.rayeUrl, QString(), m_rayeChecked};
        return a;
    }
    if (anti == QLatin1String("Denied") || anti == QLatin1String("Broken") || anti == QLatin1String("Planned")) {
        a.verdict = QStringLiteral("blocked");
        a.headline = i18n("Blocked by its anti-cheat");
        a.detail = kinds.isEmpty() ? i18n("Its anti-cheat does not let it run on Linux today.")
                                   : i18n("Its anti-cheat (%1) does not let it run on Linux today.", kinds);
        if (enough && share >= worksShare)
            a.detail += QLatin1Char(' ') + i18n("Players report that parts without the anti-cheat do run, such as playing alone.");
        a.sources << m_antiCheatSource;
        return a;
    }

    if (enough) {
        a.sources << m_reportsSource;
        const QString counted = i18n("%1 of %2 players who reported in the past year got it running.", g.reports.yes, g.reports.total);
        if (share >= worksShare && g.reports.plainNo > g.reports.plainYes) {
            a.change = changeText(g.reports.changeKind, g.reports.changeValue);
            if (!a.change.isEmpty()) {
                a.verdict = QStringLiteral("change");
                a.headline = i18n("Works with a change");
                a.detail = counted;
                return a;
            }
            a.headline = i18n("Not known");
            a.detail = counted + QLatin1Char(' ') + i18n("Most had to change something, and not the same thing.");
            return a;
        }
        if (share >= worksShare && g.reports.plainYes > 0) {
            a.verdict = QStringLiteral("works");
            a.headline = i18n("Works");
            a.detail = counted;
            return a;
        }
        a.headline = i18n("Not known");
        a.detail = share < 0.5 ? i18n("Most players who reported in the past year say it does not work.")
                               : i18n("Players do not agree on whether it works.");
        return a;
    }

    if (anti == QLatin1String("Supported") || anti == QLatin1String("Running")) {
        a.verdict = QStringLiteral("works");
        a.headline = i18n("Works");
        a.detail = i18n("Its anti-cheat lets it run on Linux.");
        a.sources << m_antiCheatSource;
        return a;
    }
    a.headline = i18n("Not known");
    a.detail = i18n("Not enough people have reported on this game.");
    a.sources << m_reportsSource << m_antiCheatSource;
    return a;
}

QStringList GameData::suggest(const QString &typed, int max) const
{
    const QString key = folded(typed);
    if (key.size() < 2)
        return {};
    // names that start with it first, then those that hold it; the best known first
    QList<std::pair<std::pair<int, int>, QString>> hits;
    for (auto it = m_games.cbegin(); it != m_games.cend(); ++it)
        if (const int at = it.key().indexOf(key); at >= 0)
            hits.append({{at == 0 ? 0 : 1, -it->reports.total}, it->title});
    std::sort(hits.begin(), hits.end());
    QStringList out;
    for (const auto &h : std::as_const(hits)) {
        if (out.size() >= max)
            break;
        if (!out.contains(h.second))
            out << h.second;
    }
    return out;
}

QStringList installedSteamGames(const QString &home)
{
    static const QRegularExpression name(QStringLiteral("\"name\"\\s+\"((?:[^\"\\\\]|\\\\.)*)\""));
    static const QRegularExpression path(QStringLiteral("\"path\"\\s+\"((?:[^\"\\\\]|\\\\.)*)\""));
    // Steam's own tools are listed like games
    static const QRegularExpression tool(QStringLiteral("^(Proton\\b|Steam Linux Runtime|Steamworks )"));
    const auto read = [](const QString &file) {
        QFile f(file);
        return f.open(QIODevice::ReadOnly) ? QString::fromUtf8(f.read(1 << 20)) : QString();
    };
    QStringList libraries;
    for (const auto *steam : {"/.var/app/com.valvesoftware.Steam/.local/share/Steam", "/.local/share/Steam"}) {
        const QString apps = home + QLatin1String(steam) + QStringLiteral("/steamapps");
        libraries << apps;
        for (auto it = path.globalMatch(read(apps + QStringLiteral("/libraryfolders.vdf"))); it.hasNext();)
            libraries << it.next().captured(1) + QStringLiteral("/steamapps");
    }
    QStringList out;
    for (const QString &library : std::as_const(libraries)) {
        const QDir dir(library);
        for (const QString &manifest : dir.entryList({QStringLiteral("appmanifest_*.acf")}, QDir::Files)) {
            const QString game = name.match(read(dir.filePath(manifest))).captured(1);
            if (!game.isEmpty() && !tool.match(game).hasMatch() && !out.contains(game))
                out << game;
        }
    }
    out.sort(Qt::CaseInsensitive);
    return out;
}
