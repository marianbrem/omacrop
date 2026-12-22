// omacrop — crop an image to the shape of a display.

#include <QGuiApplication>
#include <QDir>
#include <QIcon>
#include <QImageReader>
#include <QKeySequence>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QTimer>
#include <QUrl>

#include "backend.h"
#include "displays.h"
#include "portalfilepicker.h"
#include "previewprovider.h"
#include "theme.h"
#include "translator.h"
#include "wallpaper.h"

int main(int argc, char *argv[]) {
    QGuiApplication app(argc, argv);
    app.setApplicationName("omacrop");
    app.setApplicationVersion("0.1.0");

    // Matches the window to omacrop.desktop, so the compositor (Wayland app_id)
    // and the launcher pick up the installed icon. The compiled-in copy covers
    // a run from build/, and needs qt6-svg's icon engine.
    app.setDesktopFileName("omacrop");
    app.setWindowIcon(QIcon::fromTheme("omacrop", QIcon(":/omacrop.svg")));

    QQuickStyle::setStyle("Material");

    // Installed before anything is translated, and every qsTr() binding is
    // re-evaluated when the Omarchy language changes.
    Translator translator;
    app.installTranslator(&translator);

    Theme theme;
    // Qt's default of 256 MB turns away large photos and panoramas.
    QImageReader::setAllocationLimit(2048);

    Backend backend;
    Displays displays;
    const auto showDisplays = [&] { backend.setDisplays(displays.list()); };
    QObject::connect(&displays, &Displays::changed, &backend, showDisplays);
    showDisplays();

    Wallpaper wallpaper;
    backend.setCanSetBackground(wallpaper.available());
    QObject::connect(&backend, &Backend::backgroundWanted, &wallpaper, &Wallpaper::set);
    QObject::connect(&wallpaper, &Wallpaper::finished, &backend, &Backend::backgroundSet);

    PortalFilePicker picker;
    QObject::connect(&picker, &FilePicker::openSelected, &backend, &Backend::open);
    QObject::connect(&picker, &FilePicker::failed, &backend, &Backend::pickerFailed);

    if (const QStringList arguments = app.arguments(); arguments.size() > 1)
        backend.open(QUrl::fromUserInput(arguments[1], QDir::currentPath(), QUrl::AssumeLocalFile));

    QQmlApplicationEngine engine;
    QObject::connect(&translator, &Translator::changed, &engine, &QQmlEngine::retranslate);
    engine.rootContext()->setContextProperty("translator", &translator);
    engine.rootContext()->setContextProperty("theme", &theme);
    engine.rootContext()->setContextProperty("backend", &backend);
    engine.rootContext()->setContextProperty("picker", &picker);
    engine.addImageProvider("preview", new PreviewProvider(&backend));
    engine.load(QUrl("qrc:/Main.qml"));
    if (engine.rootObjects().isEmpty())
        return 1;

    // `omarchy agent look app` runs the app offscreen with these set, to see
    // the window without a display: size it to OMARCHY_LOOK_SIZE when given,
    // press the keys in OMARCHY_LOOK_KEYS through the window's Shortcuts,
    // save it once it has settled, and quit.
    if (const QString shot = qEnvironmentVariable("OMARCHY_LOOK_SCREENSHOT"); !shot.isEmpty()) {
        const QStringList size = qEnvironmentVariable("OMARCHY_LOOK_SIZE").split('x');
        if (auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().constFirst()); window && size.size() == 2)
            window->resize(size[0].toInt(), size[1].toInt());
        const QStringList keys = qEnvironmentVariable("OMARCHY_LOOK_KEYS").split(' ', Qt::SkipEmptyParts);
        for (int i = 0; i < keys.size(); ++i) {
            QTimer::singleShot(800 + i * 300, &app, [&engine, key = QKeySequence(keys[i])] {
                for (QObject *shortcut : engine.rootObjects().constFirst()->findChildren<QObject *>()) {
                    if (qstrcmp(shortcut->metaObject()->className(), "QQuickShortcut") == 0
                        && shortcut->property("enabled").toBool()
                        && QKeySequence(shortcut->property("sequence").toString()) == key) {
                        QMetaObject::invokeMethod(shortcut, "activated");
                        break;
                    }
                }
            });
        }
        const int delay = qEnvironmentVariableIsSet("OMARCHY_LOOK_DELAY_MS") ? qEnvironmentVariableIntValue("OMARCHY_LOOK_DELAY_MS") : 1500;
        QTimer::singleShot(800 + keys.size() * 300 + delay, &app, [&engine, shot] {
            if (auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().constFirst()))
                window->grabWindow().save(shot);
            QCoreApplication::quit();
        });
    }

    return app.exec();
}
