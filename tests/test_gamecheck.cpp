// SPDX-License-Identifier: GPL-3.0-or-later
// u"Does this game work?"_s: the answers, each with its source and date.
#include "gamecheck.h"

#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <QTest>

using namespace Qt::StringLiterals;

class TestGameCheck : public QObject
{
    Q_OBJECT

    GameData data;

    static QByteArray fixture()
    {
        QFile f(QStringLiteral(RAYE_TESTS_DIR "/fixtures/games-check.json"));
        return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
    }
    QString verdict(const char *name) const { return data.answer(QString::fromUtf8(name)).verdict; }

private Q_SLOTS:
    void initTestCase() { QVERIFY(data.load(fixture())); }

    void aWorkingABlockedAndAnUnknownGame()
    {
        QCOMPARE(verdict("Elden Ring"), u"works"_s);
        QCOMPARE(verdict("Valorant"), u"blocked"_s);
        QCOMPARE(verdict("A game nobody heard of"), u"unknown"_s);
    }

    void everyAnswerNamesItsSourceAndDate()
    {
        for (const char *name : {"Elden Ring", "Valorant", "Fortnite", "Mixed Game", "Listed Only"}) {
            const GameAnswer a = data.answer(QString::fromUtf8(name));
            QVERIFY2(!a.sources.isEmpty(), name);
            for (const GameSource &s : a.sources) {
                QVERIFY2(!s.name.isEmpty() && s.url.startsWith(u"https://"_s), name);
                QVERIFY2(s.checked.isValid(), name);
            }
        }
        // the date is the one of the source that answered
        QCOMPARE(data.answer(u"Elden Ring"_s).sources.first().checked, QDate(2026, 12, 1));
        QCOMPARE(data.answer(u"Valorant"_s).sources.first().checked, QDate(2026, 12, 23));
    }

    void fortniteDoesNotRunWhateverTheListSays()
    {
        const GameAnswer a = data.answer(u"fortnite"_s);
        QCOMPARE(a.verdict, u"blocked"_s);
        QVERIFY(a.headline.contains(u"Does not run"_s));
    }

    void anAntiCheatBlockBeatsGoodReports()
    {
        const GameAnswer a = data.answer(u"Grand Theft Auto V"_s);
        QCOMPARE(a.verdict, u"blocked"_s);
        QVERIFY(a.detail.contains(u"BattlEye"_s));
    }

    void aChangeIsNamed()
    {
        GameAnswer a = data.answer(u"Total War: WARHAMMER III"_s);
        QCOMPARE(a.verdict, u"change"_s);
        QVERIFY(a.change.contains(u"GE-Proton"_s));
        a = data.answer(u"Needs An Option"_s);
        QCOMPARE(a.verdict, u"change"_s);
        QVERIFY(a.change.contains(u"PROTON_USE_WINED3D=1 %command%"_s));
    }

    void aCommandFromAStrangerIsNeverShown()
    {
        const GameAnswer a = data.answer(u"Nasty Option"_s);
        QCOMPARE(a.verdict, u"unknown"_s);
        QVERIFY(!a.change.contains(u"rm"_s) && !a.detail.contains(u"rm -rf"_s));
    }

    void doubtIsNotKnown()
    {
        QCOMPARE(verdict("Mixed Game"), u"unknown"_s);
        QCOMPARE(verdict("Broken Game"), u"unknown"_s);
        QVERIFY(data.answer(u"Broken Game"_s).detail.contains(u"does not work"_s));
        QCOMPARE(verdict("Rare Game"), u"unknown"_s);
    }

    void aNameIsFoundHoweverItIsTyped()
    {
        QCOMPARE(data.answer(u"  eldenring "_s).title, u"Elden Ring"_s);
        QCOMPARE(data.answer(u"ELDEN RING™"_s).title, u"Elden Ring"_s);
        const QStringList found = data.suggest(u"total war"_s, 8);
        QCOMPARE(found, QStringList{u"Total War: WARHAMMER III"_s});
        QVERIFY(data.suggest(u"x"_s, 8).isEmpty());
    }

    void aNewerAntiCheatListReplacesTheCopy()
    {
        GameData mine;
        QVERIFY(mine.load(fixture()));
        const QByteArray list = R"([{"name":"Valorant","status":"Supported","anticheats":["Vanguard"],"storeIds":{}}])";
        // a list this short is a broken download
        QVERIFY(!mine.loadAntiCheatList(list, QDate(2027, 1, 5), 500));
        QVERIFY(mine.loadAntiCheatList(list, QDate(2027, 1, 5), 1));
        const GameAnswer a = mine.answer(u"Valorant"_s);
        QCOMPARE(a.verdict, u"works"_s);
        QCOMPARE(a.sources.first().checked, QDate(2027, 1, 5));
    }

    void junkChangesNothing()
    {
        GameData mine;
        QVERIFY(mine.load(fixture()));
        QVERIFY(!mine.load("<html>not found</html>"));
        QVERIFY(!mine.loadAntiCheatList("{}", QDate(2027, 1, 5), 1));
        QCOMPARE(mine.answer(u"Valorant"_s).verdict, u"blocked"_s);
    }

    void installedSteamGamesAreListed()
    {
        QTemporaryDir home, disk;
        const QString steam = home.path() + u"/.var/app/com.valvesoftware.Steam/.local/share/Steam/steamapps"_s;
        QVERIFY(QDir().mkpath(steam) && QDir().mkpath(disk.path() + u"/steamapps"_s));
        const auto write = [](const QString &path, const QString &text) {
            QFile f(path);
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write(text.toUtf8());
        };
        write(steam + u"/appmanifest_1245620.acf"_s, u"\"AppState\"\n{\n \"appid\" \"1245620\"\n \"name\" \"ELDEN RING\"\n}\n"_s);
        write(steam + u"/appmanifest_1493710.acf"_s, u"\"AppState\"\n{\n \"appid\" \"1493710\"\n \"name\" \"Proton Experimental\"\n}\n"_s);
        write(steam + u"/libraryfolders.vdf"_s, u"\"libraryfolders\"\n{\n \"1\"\n {\n  \"path\" \""_s + disk.path() + u"\"\n }\n}\n"_s);
        write(disk.path() + u"/steamapps/appmanifest_555.acf"_s, u"\"AppState\"\n{\n \"appid\" \"555\"\n \"name\" \"Needs An Option\"\n}\n"_s);
        QCOMPARE(installedSteamGames(home.path()), (QStringList{u"ELDEN RING"_s, u"Needs An Option"_s}));
    }
};

QTEST_GUILESS_MAIN(TestGameCheck)
#include "test_gamecheck.moc"
