// SPDX-License-Identifier: GPL-3.0-or-later
// The copy that updates by itself, and answers without a network.
#include "gamechecker.h"

#include <QFile>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>

using namespace Qt::StringLiterals;

class TestGameChecker : public QObject
{
    Q_OBJECT

    static QByteArray fixture()
    {
        QFile f(QStringLiteral(RAYE_TESTS_DIR "/fixtures/games-check.json"));
        return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
    }
    static void write(const QString &path, const QByteArray &data)
    {
        QFile f(path);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write(data);
    }
    static GameChecker::Places places(const QTemporaryDir &dir)
    {
        return {QStringLiteral(RAYE_TESTS_DIR "/fixtures/games-check.json"), dir.filePath(u"cache"_s),
                QUrl::fromLocalFile(dir.filePath(u"list.json"_s)), QUrl::fromLocalFile(dir.filePath(u"reports.json"_s)),
                dir.path(), 1};
    }
    static QString verdict(const GameChecker &c, const char *name) { return c.answer(QString::fromUtf8(name)).value(u"verdict"_s).toString(); }

private Q_SLOTS:
    void aDateNeverEndsWithADot()
    {
        // the sentence around it ends with one: Hungarian writes "2026. november 1."
        const QString shown = GameChecker::shownDate(QDate(2026, 11, 1), QString::fromUtf8("yyyy. M d."));
        QCOMPARE(shown, QString::fromUtf8("2026. 11 1"));
    }

    void withoutANetworkTheShippedCopyAnswers()
    {
        QTemporaryDir dir;
        GameChecker c(places(dir));
        QSignalSpy changed(&c, &GameChecker::revisionChanged);
        c.refresh();
        QTest::qWait(200);
        QCOMPARE(changed.count(), 0);
        QCOMPARE(verdict(c, "Elden Ring"), u"works"_s);
        const QVariantMap source = c.answer(u"Elden Ring"_s).value(u"sources"_s).toList().first().toMap();
        QCOMPARE(source.value(u"checked"_s).toString(), u"1 December 2026"_s);
    }

    void aNewerCopyIsFetchedKeptAndUsed()
    {
        QTemporaryDir dir;
        QByteArray newer = fixture();
        newer.replace("2026-12-01", "2027-02-01").replace("\"ELDEN RING\", 201, 193, 68, 22", "\"ELDEN RING\", 201, 20, 1, 9");
        write(dir.filePath(u"reports.json"_s), newer);
        write(dir.filePath(u"list.json"_s), R"([{"name":"Valorant","status":"Supported","anticheats":[],"storeIds":{}}])");
        {
            GameChecker c(places(dir));
            QSignalSpy changed(&c, &GameChecker::revisionChanged);
            c.refresh();
            QTRY_COMPARE(changed.count(), 2);
            QCOMPARE(verdict(c, "Elden Ring"), u"unknown"_s);
            QCOMPARE(verdict(c, "Valorant"), u"works"_s);
            QCOMPARE(verdict(c, "Fortnite"), u"blocked"_s); // Raye's own rule stays
        }
        // the next start, with nothing to fetch from
        QFile::remove(dir.filePath(u"reports.json"_s));
        QFile::remove(dir.filePath(u"list.json"_s));
        GameChecker again(places(dir));
        QCOMPARE(verdict(again, "Elden Ring"), u"unknown"_s);
    }

    void junkAndOlderCopiesChangeNothing()
    {
        QTemporaryDir dir;
        write(dir.filePath(u"reports.json"_s), QByteArray(fixture()).replace("2026-12-01", "2020-01-01"));
        write(dir.filePath(u"list.json"_s), "<html>moved</html>");
        GameChecker c(places(dir));
        c.refresh();
        QTest::qWait(200);
        QCOMPARE(verdict(c, "Elden Ring"), u"works"_s);
        QCOMPARE(verdict(c, "Grand Theft Auto V"), u"blocked"_s);
    }
};

QTEST_GUILESS_MAIN(TestGameChecker)
#include "test_gamechecker.moc"
