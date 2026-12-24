#include "MainWindow.h"
#include <QApplication>
#include <QFileOpenEvent>
#include <QLocale>
#include <QSettings>

// macOS delivers a double-clicked file as an event
class App : public QApplication {
public:
    using QApplication::QApplication;
    MainWindow *window = nullptr;
    QString pending;

protected:
    bool event(QEvent *e) override
    {
        if (e->type() == QEvent::FileOpen) {
            const QString p = static_cast<QFileOpenEvent *>(e)->file();
            if (window)
                window->openWithPrompt(p);
            else
                pending = p;
            return true;
        }
        return QApplication::event(e);
    }
};

// The program used to be called geoTools; its settings are taken over once
static void takeOldSettings()
{
    QSettings now;
    const QSettings old(QStringLiteral("geoTools"), QStringLiteral("geoTools"));
    if (now.contains(QStringLiteral("renamed")))
        return;
    now.setValue(QStringLiteral("renamed"), true);
    for (const QString &group : {QStringLiteral("point/"), QStringLiteral("print/")})
        for (const char *k : {"shape", "width", "color", "text", "withLines", "footer", "space"})
            if (const QString key = group + QLatin1String(k); old.contains(key) && !now.contains(key))
                now.setValue(key, old.value(key));
    if (old.contains(QStringLiteral("dir")) && !now.contains(QStringLiteral("dir")))
        now.setValue(QStringLiteral("dir"), old.value(QStringLiteral("dir")));
}

int main(int argc, char **argv)
{
    App app(argc, argv);
    App::setApplicationName(QStringLiteral("GeoSzkic"));
    App::setOrganizationName(QStringLiteral("GeoSzkic"));
    App::setApplicationVersion(QStringLiteral("0.4.0"));
    takeOldSettings();
    QLocale::setDefault(QLocale(QLocale::Polish, QLocale::Poland));
    MainWindow w;
    app.window = &w;
    w.show();
    QTimer::singleShot(0, &w, [&] {
        w.offerRecovery();
        const QStringList a = App::arguments();
        const QString p = !app.pending.isEmpty() ? app.pending : a.size() > 1 ? a[1] : QString();
        if (!p.isEmpty())
            w.openWithPrompt(p);
    });
    return App::exec();
}
