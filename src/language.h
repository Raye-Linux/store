// SPDX-License-Identifier: GPL-3.0-or-later
// The language of the words the Store reads from its data files.
#pragma once

#include <QJsonObject>
#include <QJsonValue>
#include <QLocale>
#include <QStringList>

// "hu_HU.UTF-8" -> "hu", "pt_PT" -> "pt_BR", any other Raye lacks -> "en"
inline QString dataLanguage(const QString &locale)
{
    static const QStringList offered{QStringLiteral("de"), QStringLiteral("es"), QStringLiteral("fr"), QStringLiteral("hu"),
                                     QStringLiteral("it"), QStringLiteral("ru"), QStringLiteral("uk")};
    qsizetype end = 0;
    while (end < locale.size() && locale.at(end).isLetter())
        ++end;
    const QString code = locale.left(end);
    if (code == QLatin1String("pt"))
        return QStringLiteral("pt_BR");
    return offered.contains(code) ? code : QStringLiteral("en");
}

inline QString userLanguage()
{
    const QString first = qEnvironmentVariable("LANGUAGE").section(QLatin1Char(':'), 0, 0);
    return dataLanguage(first.isEmpty() ? QLocale().name() : first);
}

// {"en": ..., "fr": ..., ...}, or a plain string read as English
inline QString localized(const QJsonValue &v, const QString &lang)
{
    if (v.isString())
        return v.toString();
    const QJsonObject o = v.toObject();
    const QString own = o.value(lang).toString();
    return own.isEmpty() ? o.value(QStringLiteral("en")).toString() : own;
}
