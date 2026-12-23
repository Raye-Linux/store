// SPDX-License-Identifier: GPL-3.0-or-later
// "Does this game work?": the answers, each with its source and date.
#include "gamecheck.h"

#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <QTest>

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
        QCOMPARE(verdict("Elden Ring"), "works");
        QCOMPARE(verdict("Valorant"), "blocked");
        QCOMPARE(verdict("A game nobody heard of"), "unknown");
    }

    void everyAnswerNamesItsSourceAndDate()
    {
        for (const char *name : {"Elden Ring", "Valorant", "Fortnite", "Mixed Game", "Listed Only"}) {
            const GameAnswer a = data.answer(QString::fromUtf8(name));
            QVERIFY2(!a.sources.isEmpty(), name);
            for (const GameSource &s : a.sources) {
                QVERIFY2(!s.name.isEmpty() && s.url.startsWith("https://"), name);
                QVERIFY2(s.checked.isValid(), name);
            }
        }
        // the date is the one of the source that answered
        QCOMPARE(data.answer("Elden Ring").sources.first().checked, QDate(2026, 12, 1));
        QCOMPARE(data.answer("Valorant").sources.first().checked, QDate(2026, 12, 23));
    }

    void fortniteDoesNotRunWhateverTheListSays()
    {
        const GameAnswer a = data.answer("fortnite");
        QCOMPARE(a.verdict, "blocked");
        QVERIFY(a.headline.contains("Does not run"));
    }

    void anAntiCheatBlockBeatsGoodReports()
    {
        const GameAnswer a = data.answer("Grand Theft Auto V");
        QCOMPARE(a.verdict, "blocked");
        QVERIFY(a.detail.contains("BattlEye"));
    }

    void aChangeIsNamed()
    {
        GameAnswer a = data.answer("Total War: WARHAMMER III");
        QCOMPARE(a.verdict, "change");
        QVERIFY(a.change.contains("GE-Proton"));
        a = data.answer("Needs An Option");
        QCOMPARE(a.verdict, "change");
        QVERIFY(a.change.contains("PROTON_USE_WINED3D=1 %command%"));
    }

    void aCommandFromAStrangerIsNeverShown()
    {
        const GameAnswer a = data.answer("Nasty Option");
        QCOMPARE(a.verdict, "unknown");
        QVERIFY(!a.change.contains("rm") && !a.detail.contains("rm -rf"));
    }

    void doubtIsNotKnown()
    {
        QCOMPARE(verdict("Mixed Game"), "unknown");
        QCOMPARE(verdict("Broken Game"), "unknown");
        QVERIFY(data.answer("Broken Game").detail.contains("does not work"));
        QCOMPARE(verdict("Rare Game"), "unknown");
    }

    void aNameIsFoundHoweverItIsTyped()
    {
        QCOMPARE(data.answer("  eldenring ").title, "Elden Ring");
        QCOMPARE(data.answer("ELDEN RING™").title, "Elden Ring");
        const QStringList found = data.suggest("total war", 8);
        QCOMPARE(found, QStringList{"Total War: WARHAMMER III"});
        QVERIFY(data.suggest("x", 8).isEmpty());
    }

    void aNewerAntiCheatListReplacesTheCopy()
    {
        GameData mine;
        QVERIFY(mine.load(fixture()));
        const QByteArray list = R"([{"name":"Valorant","status":"Supported","anticheats":["Vanguard"],"storeIds":{}}])";
        // a list this short is a broken download
        QVERIFY(!mine.loadAntiCheatList(list, QDate(2027, 1, 5), 500));
        QVERIFY(mine.loadAntiCheatList(list, QDate(2027, 1, 5), 1));
        const GameAnswer a = mine.answer("Valorant");
        QCOMPARE(a.verdict, "works");
        QCOMPARE(a.sources.first().checked, QDate(2027, 1, 5));
    }

    void junkChangesNothing()
    {
        GameData mine;
        QVERIFY(mine.load(fixture()));
        QVERIFY(!mine.load("<html>not found</html>"));
        QVERIFY(!mine.loadAntiCheatList("{}", QDate(2027, 1, 5), 1));
        QCOMPARE(mine.answer("Valorant").verdict, "blocked");
    }

    void installedSteamGamesAreListed()
    {
        QTemporaryDir home, disk;
        const QString steam = home.path() + "/.var/app/com.valvesoftware.Steam/.local/share/Steam/steamapps";
        QVERIFY(QDir().mkpath(steam) && QDir().mkpath(disk.path() + "/steamapps"));
        const auto write = [](const QString &path, const QString &text) {
            QFile f(path);
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write(text.toUtf8());
        };
        write(steam + "/appmanifest_1245620.acf", "\"AppState\"\n{\n \"appid\" \"1245620\"\n \"name\" \"ELDEN RING\"\n}\n");
        write(steam + "/appmanifest_1493710.acf", "\"AppState\"\n{\n \"appid\" \"1493710\"\n \"name\" \"Proton Experimental\"\n}\n");
        write(steam + "/libraryfolders.vdf", "\"libraryfolders\"\n{\n \"1\"\n {\n  \"path\" \"" + disk.path() + "\"\n }\n}\n");
        write(disk.path() + "/steamapps/appmanifest_555.acf", "\"AppState\"\n{\n \"appid\" \"555\"\n \"name\" \"Needs An Option\"\n}\n");
        QCOMPARE(installedSteamGames(home.path()), (QStringList{"ELDEN RING", "Needs An Option"}));
    }
};

QTEST_GUILESS_MAIN(TestGameCheck)
#include "test_gamecheck.moc"
