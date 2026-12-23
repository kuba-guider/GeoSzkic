#include "MainWindow.h"
#include <QApplication>
#include <QFileOpenEvent>
#include <QLocale>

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

int main(int argc, char **argv)
{
    App app(argc, argv);
    App::setApplicationName(QStringLiteral("geoTools"));
    App::setOrganizationName(QStringLiteral("geoTools"));
    App::setApplicationVersion(QStringLiteral("0.3.0"));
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
