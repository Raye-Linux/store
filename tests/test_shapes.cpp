// SPDX-License-Identifier: GPL-3.0-or-later
// The Store follows the shapes a person chose in Settings (corners and
// density), and looks as before without a choice.
#include <QFile>
#include <QGuiApplication>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QTest>
#include <memory>

class TestShapes : public QObject
{
    Q_OBJECT
private Q_SLOTS:
    void sizesFollowTheChoice()
    {
        QFile file(QStringLiteral(RAYE_TESTS_DIR "/../src/qml/ui/Theme.qml"));
        QVERIFY(file.open(QIODevice::ReadOnly));
        // a singleton cannot be made by hand: the same file without that line
        QByteArray qml = file.readAll();
        QVERIFY(qml.contains("pragma Singleton"));
        qml.replace("pragma Singleton", "");
        QQmlEngine engine;
        QQmlComponent component(&engine);
        component.setData(qml, QUrl());
        std::unique_ptr<QObject> theme(component.create());
        QVERIFY2(theme, qPrintable(component.errorString()));
        const auto sizes = [&theme](const QVariantMap &shapes) {
            theme->setProperty("shapes", shapes);
            QList<int> list;
            for (const char *name : {"radiusControl", "radiusCard", "radiusHero", "radiusSmall", "controlHeight", "listRowHeight"})
                list << theme->property(name).toInt();
            return list;
        };
        QCOMPARE(sizes({}), (QList<int>{6, 8, 12, 2, 32, 64}));
        QCOMPARE(sizes({{QStringLiteral("corners"), 0}, {QStringLiteral("density"), QStringLiteral("compact")}}), (QList<int>{0, 0, 0, 0, 28, 54}));
        QCOMPARE(sizes({{QStringLiteral("corners"), 200}, {QStringLiteral("density"), QStringLiteral("roomy")}}), (QList<int>{12, 16, 24, 4, 36, 74}));
        QCOMPARE(sizes({}), (QList<int>{6, 8, 12, 2, 32, 64}));
    }
};
QTEST_MAIN(TestShapes)
#include "test_shapes.moc"
