#pragma once
// The texts in the code are German. A German system shows them as they are,
// every other language gets the English translation.
#include <QCoreApplication>
#include <QLocale>
#include <QTranslator>

inline void installTranslation(QCoreApplication* app, const QString& locale = QLocale::system().name())
{
    if (locale.startsWith(QLatin1String("de")))
        return;
    QTranslator* t = new QTranslator(app);
    if (t->load(QStringLiteral("/usr/share/harbour-fernablage/translations/harbour-fernablage-en.qm")))
        app->installTranslator(t);
    else
        delete t;
}
