// SPDX-License-Identifier: GPL-3.0-or-later
// The Store follows the shapes a person chose in Settings (corners and
// density), and looks as before without a choice.
#include <QColor>
#include <QFile>
#include <QGuiApplication>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QTest>
#include <memory>

class TestShapes : public QObject
{
    Q_OBJECT
    QQmlEngine m_engine;

    std::unique_ptr<QObject> makeTheme()
    {
        QFile file(QStringLiteral(RAYE_TESTS_DIR "/../src/qml/ui/Theme.qml"));
        if (!file.open(QIODevice::ReadOnly))
            return nullptr;
        // a singleton cannot be made by hand: the same file without that line
        QByteArray qml = file.readAll();
        if (!qml.contains("pragma Singleton"))
            return nullptr;
        qml.replace("pragma Singleton", "");
        QQmlComponent component(&m_engine);
        component.setData(qml, QUrl());
        std::unique_ptr<QObject> theme(component.create());
        if (!theme)
            qWarning() << component.errorString();
        return theme;
    }

private Q_SLOTS:
    void sizesFollowTheChoice()
    {
        const std::unique_ptr<QObject> theme = makeTheme();
        QVERIFY(theme);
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

    // a look changes what its file names, and nothing else; the corners a
    // person chose go over it
    void colorsAndCornersFollowTheLook()
    {
        const std::unique_ptr<QObject> theme = makeTheme();
        QVERIFY(theme);
        const auto color = [&theme](const char *name) { return theme->property(name).value<QColor>(); };
        const QColor text = color("text");
        QVERIFY(!theme->property("glossy").toBool());
        QCOMPARE(color("backdropSolid"), QColor(QStringLiteral("#141318")));

        const QVariantMap face{{QStringLiteral("text"), QStringLiteral("#17151c")}};
        theme->setProperty("_over", QVariantMap{{QStringLiteral("bgBase"), QStringLiteral("#1c2330")}, {QStringLiteral("radiusControl"), 3},
                                                {QStringLiteral("sizePillWidth"), 0}, {QStringLiteral("faceRest"), face}});
        QCOMPARE(color("backdropSolid"), QColor(QStringLiteral("#1c2330")));
        QCOMPARE(color("text"), text);
        QCOMPARE(theme->property("radiusControl").toInt(), 3);
        QCOMPARE(theme->property("radiusCard").toInt(), 8);
        QCOMPARE(theme->property("pillWidth").toInt(), 0);
        QVERIFY(theme->property("glossy").toBool());

        theme->setProperty("shapes", QVariantMap{{QStringLiteral("corners"), 200}});
        QCOMPARE(theme->property("radiusControl").toInt(), 12);
    }
};
QTEST_MAIN(TestShapes)
#include "test_shapes.moc"
