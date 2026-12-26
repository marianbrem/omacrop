#include <QDir>
#include <QFile>
#include <QImage>
#include <QImageReader>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocalServer>
#include <QLocalSocket>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickItem>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QRegularExpression>
#include <QTemporaryDir>
#include <QtTest>

#include "backend.h"
#include "displays.h"
#include "filepicker.h"
#include "previewprovider.h"
#include "theme.h"
#include "translator.h"
#include "wallpaper.h"

namespace {

bool write(const QString &path, const QByteArray &contents) {
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(contents) == contents.size();
}

int lines(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll().count('\n') : 0;
}

// The window's item with this objectName. What a Repeater, ListView or Loader
// makes isn't a QObject child of the window, so findChild never finds it; walk
// the items instead. Popups aren't items: find those with findChild.
QQuickItem *item(QQuickItem *from, const QString &name) {
    for (auto *child : from->childItems()) {
        if (child->objectName() == name)
            return child;
        if (auto *found = item(child, name))
            return found;
    }
    return nullptr;
}

// A hyprctl that answers with response.json beside it and counts its calls.
QString fakeHyprctl(const QString &directory) {
    const QString command = directory + "/hyprctl";
    write(command, "#!/bin/bash\necho >> '" + directory.toUtf8() + "/calls'\ncat '" + directory.toUtf8()
                       + "/response.json'\n");
    QFile::setPermissions(command, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
    return command;
}

QJsonObject readCatalog(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(file.readAll()).object() : QJsonObject();
}

// The placeholders in a text, sorted: %1 to %99, and the count (%n, %Ln).
QStringList placeholders(const QString &text) {
    static const QRegularExpression placeholder("%L?(?:[1-9][0-9]?|n)");
    QStringList found;
    for (auto it = placeholder.globalMatch(text); it.hasNext();)
        found << it.next().captured();
    found.sort();
    return found;
}

// Every text the sources hand to qsTr() or tr(), and whether a call passes it
// a count. It walks the code a token at a time, so a string never hides a
// comment or the other way round, C++'s adjacent literals join, and QML's
// single quotes count. A text that isn't a literal can't be in a catalog.
QMap<QString, bool> translatables(const QString &folder, QStringList *problems) {
    QMap<QString, bool> found;
    for (const QFileInfo &info : QDir(folder).entryInfoList({"*.qml", "*.js", "*.cpp", "*.h"}, QDir::Files)) {
        QFile file(info.filePath());
        if (!file.open(QIODevice::ReadOnly))
            continue;
        const QString code = QString::fromUtf8(file.readAll());
        qsizetype i = 0;
        auto literal = [&](QString *text) {
            const QChar quote = code[i++];
            for (; i < code.size() && code[i] != quote; ++i) {
                if (code[i] == '\\' && i + 1 < code.size()) {
                    const QChar escaped = code[++i];
                    const int digits = escaped == 'u' ? 4 : escaped == 'x' ? 2 : 0;
                    bool hex = false;
                    const ushort unit = code.mid(i + 1, digits).toUShort(&hex, 16);
                    if (digits && hex) {
                        *text += QChar(unit);
                        i += digits;
                    } else {
                        *text += escaped == 'n' ? QChar('\n') : escaped == 't' ? QChar('\t') : escaped;
                    }
                } else {
                    *text += code[i];
                }
            }
            ++i;
        };
        auto skipSpace = [&] {
            while (i < code.size() && code[i].isSpace())
                ++i;
        };
        while (i < code.size()) {
            const QChar c = code[i];
            if (code.mid(i, 2) == "//") {
                i = code.indexOf('\n', i);
                if (i < 0)
                    break;
            } else if (code.mid(i, 2) == "/*") {
                i = code.indexOf("*/", i + 2);
                if (i < 0)
                    break;
                i += 2;
            } else if (c == '"' || c == '\'') {
                QString skipped;
                literal(&skipped);
            } else if (c.isLetter() || c == '_') {
                const qsizetype start = i;
                while (i < code.size() && (code[i].isLetterOrNumber() || code[i] == '_'))
                    ++i;
                const QString word = code.mid(start, i - start);
                skipSpace();
                if ((word != "qsTr" && word != "tr") || i >= code.size() || code[i] != '(')
                    continue;
                ++i;
                skipSpace();
                if (i >= code.size() || (code[i] != '"' && code[i] != '\'')) {
                    *problems << info.fileName() + ": not a literal: " + code.mid(start, 40);
                    continue;
                }
                QString text;
                do {
                    literal(&text);
                    skipSpace();
                } while (i < code.size() && code[i] == '"');
                // The arguments after the text, to the call's closing parenthesis.
                int depth = 0, commas = 0;
                while (i < code.size()) {
                    const QChar d = code[i];
                    if (d == '"' || d == '\'') {
                        QString skipped;
                        literal(&skipped);
                        continue;
                    }
                    if (d == '(' || d == '[' || d == '{')
                        ++depth;
                    else if ((d == ')' || d == ']' || d == '}') && depth-- == 0)
                        break;
                    else if (d == ',' && depth == 0)
                        ++commas;
                    ++i;
                }
                found[text] = found.value(text) || commas >= 2;
            } else {
                ++i;
            }
        }
    }
    return found;
}

Monitor wide() { return {"DP-1", "Wide", {3440, 1440}, true}; }
Monitor tall() { return {"HDMI-A-1", "Tall", {1080, 1920}, false}; }

class FakePicker : public FilePicker {
public:
    int asked = 0;
    void openImage() override { ++asked; }
};

// A picture whose every pixel tells where it came from.
QImage picture(int width, int height) {
    QImage image(width, height, QImage::Format_RGB32);
    for (int y = 0; y < height; ++y)
        for (int x = 0; x < width; ++x)
            image.setPixel(x, y, qRgb(x % 256, y % 256, (x / 256) * 16 + y / 256));
    return image;
}

QByteArray contents(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

bool load(Backend &backend, const QString &path) {
    backend.open(QUrl::fromLocalFile(path));
    return QTest::qWaitFor([&] { return !backend.busy(); }) && backend.hasImage();
}

bool save(Backend &backend) {
    backend.save();
    return QTest::qWaitFor([&] { return !backend.busy(); }) && !backend.savedName().isEmpty();
}

// The crop has the display's shape and is inside the image.
bool sound(const Backend &backend, qreal ratio) {
    const QRectF crop = backend.crop();
    return qAbs(crop.width() / crop.height() - ratio) < 1e-6 && crop.x() >= 0 && crop.y() >= 0
        && crop.right() <= backend.imageSize().width() + 1e-6 && crop.bottom() <= backend.imageSize().height() + 1e-6;
}

} // namespace

class OmacropTests : public QObject {
    Q_OBJECT

private slots:
    void initTestCase() { QQuickStyle::setStyle("Material"); }

    void displaysAreReadInRealPixels() {
        const auto found = Displays::parse(R"([
            {"name": "DP-1", "make": "A", "model": "B", "width": 3440, "height": 1440, "transform": 0, "focused": true},
            {"name": "DP-2", "width": 2560, "height": 1440, "transform": 3},
            {"name": "DP-3", "width": 1920, "height": 1080, "transform": 2},
            {"name": "DP-4", "width": 1920, "height": 1080, "disabled": true}])");
        QCOMPARE(found.size(), 3);
        QCOMPARE(found[0].pixels, QSize(3440, 1440));
        QCOMPARE(found[0].description, QString("A B"));
        QVERIFY(found[0].focused);
        QCOMPARE(found[1].pixels, QSize(1440, 2560));
        QCOMPARE(found[2].pixels, QSize(1920, 1080));
        QVERIFY(Displays::parse("not json").isEmpty());
    }

    void displaysAskHyprland() {
        QTemporaryDir dir;
        const QString command = fakeHyprctl(dir.path());
        QVERIFY(write(dir.filePath("response.json"), R"([{"name": "DP-9", "width": 2256, "height": 1504}])"));
        Displays displays(nullptr, command);
        QTRY_COMPARE(displays.list().size(), 1);
        QCOMPARE(displays.list().first().name, QString("DP-9"));
        // Without an answer, Qt's own screens do.
        Displays fallback(nullptr, dir.filePath("missing"));
        QTRY_COMPARE(fallback.list().size(), QGuiApplication::screens().size());
    }

    void ratiosGoByTheirCommonNames() {
        const QList<QPair<QSize, QString>> names{
            {{3440, 1440}, "21:9"}, {{2560, 1080}, "21:9"}, {{3840, 2160}, "16:9"},  {{1366, 768}, "16:9"},
            {{2880, 1800}, "16:10"}, {{2256, 1504}, "3:2"}, {{5120, 1440}, "32:9"}, {{1080, 1920}, "9:16"},
            {{1280, 1024}, "5:4"},  {{1000, 450}, "20:9"}};
        for (const auto &[pixels, name] : names)
            QCOMPARE(Displays::ratioLabel(pixels), name);
    }

    void cropFollowsTheDisplay() {
        QTemporaryDir dir;
        QVERIFY(picture(800, 600).save(dir.filePath("a.png")));
        Backend backend;
        // Displays may arrive after the image.
        QVERIFY(load(backend, dir.filePath("a.png")));
        QVERIFY(backend.crop().isEmpty());
        backend.setDisplays({tall(), wide()});
        QCOMPARE(backend.displayIndex(), 1);
        QVERIFY(sound(backend, 3440.0 / 1440));
        QCOMPARE(backend.output(), QRect(0, 133, 800, 335));

        backend.selectDisplay(0);
        QVERIFY(sound(backend, 1080.0 / 1920));
        QCOMPARE(backend.output().height(), 600);

        // A picked display survives a change in the others, and losing it
        // goes back to the focused one.
        backend.setDisplays({wide(), tall()});
        QCOMPARE(backend.displayIndex(), 1);
        backend.setDisplays({wide()});
        QCOMPARE(backend.displayIndex(), 0);
        QVERIFY(sound(backend, 3440.0 / 1440));
    }

    void cropMovesAndResizesInsideTheImage() {
        QTemporaryDir dir;
        QVERIFY(picture(800, 600).save(dir.filePath("a.png")));
        Backend backend;
        backend.setDisplays({wide(), tall()});
        QVERIFY(load(backend, dir.filePath("a.png")));
        backend.nudge(0, -1000);
        QCOMPARE(backend.crop().y(), 0.0);
        backend.nudge(0, 1000);
        QCOMPARE(backend.crop().bottom(), 600.0);

        for (int display : {0, 1}) {
            backend.selectDisplay(display);
            const QSize pixels = display ? tall().pixels : wide().pixels;
            const qreal ratio = qreal(pixels.width()) / pixels.height();
            for (int x : {-1, 0, 1}) {
                for (int y : {-1, 0, 1}) {
                    if (!x && !y)
                        continue;
                    for (qreal by : {-5000.0, -60.0, 0.0, 60.0, 5000.0}) {
                        backend.resetCrop();
                        backend.scaleCrop(0.5);
                        backend.nudge(37, -21);
                        const QRectF before = backend.crop();
                        backend.beginDrag();
                        backend.dragResize(x, y, by * x, by * y);
                        const QRectF after = backend.crop();
                        QVERIFY(sound(backend, ratio));
                        QVERIFY(after.width() >= 8);
                        // The side opposite the grabbed one never moves.
                        if (x)
                            QVERIFY(qAbs(x > 0 ? after.left() - before.left() : after.right() - before.right()) < 1e-6);
                        if (y)
                            QVERIFY(qAbs(y > 0 ? after.top() - before.top() : after.bottom() - before.bottom()) < 1e-6);
                    }
                }
            }
        }
        for (int i = 0; i < 200; ++i)
            backend.scaleCrop(0.9);
        QVERIFY(sound(backend, 1080.0 / 1920));
        for (int i = 0; i < 200; ++i)
            backend.scaleCrop(1.1);
        QCOMPARE(backend.output().height(), 600);
    }

    void squareAndCustomNeedNoDisplay() {
        QTemporaryDir dir;
        QVERIFY(picture(800, 600).save(dir.filePath("a.png")));
        Backend backend;
        QVERIFY(load(backend, dir.filePath("a.png")));
        backend.selectShape(Backend::Square);
        QCOMPARE(backend.output(), QRect(100, 0, 600, 600));
        backend.scaleCrop(0.5);
        QVERIFY(sound(backend, 1));
        QVERIFY(save(backend));
        QCOMPARE(backend.savedName(), QString("a-1x1.png"));
        QCOMPARE(QImage(dir.filePath("a-1x1.png")).size(), QSize(300, 300));

        // Custom starts from the crop there is, and resets to the whole image.
        const QRectF square = backend.crop();
        backend.selectShape(Backend::Custom);
        QCOMPARE(backend.crop(), square);
        backend.resetCrop();
        QCOMPARE(backend.output(), QRect(0, 0, 800, 600));

        // Only the grabbed sides move, within the image and never past each other.
        const auto drag = [&](int x, int y, qreal dx, qreal dy) {
            backend.beginDrag();
            backend.dragResize(x, y, dx, dy);
        };
        drag(1, 0, -300, 50);
        QCOMPARE(backend.crop(), QRectF(0, 0, 500, 600));
        drag(-1, -1, 100, 200);
        QCOMPARE(backend.crop(), QRectF(100, 200, 400, 400));
        drag(0, 1, 0, -100);
        QCOMPARE(backend.crop(), QRectF(100, 200, 400, 300));
        drag(-1, 1, 5000, 5000);
        QCOMPARE(backend.crop(), QRectF(484, 200, 16, 400));
        drag(1, -1, 5000, -5000);
        QCOMPARE(backend.crop(), QRectF(484, 0, 316, 600));
        drag(-1, 1, -84, -300);
        QCOMPARE(backend.crop(), QRectF(400, 0, 400, 300));

        // Resizing around the middle keeps the shape it was given.
        backend.scaleCrop(0.5);
        QCOMPARE(backend.output().size(), QSize(200, 150));
        QVERIFY(save(backend));
        QCOMPARE(backend.savedName(), QString("a-200x150.png"));

        // Displays coming and going leave such a crop alone.
        const QRectF custom = backend.crop();
        backend.setDisplays({wide(), tall()});
        backend.setDisplays({wide()});
        QCOMPARE(backend.crop(), custom);
        QCOMPARE(backend.shape(), Backend::Custom);

        // They have no display to be the background of.
        QSignalSpy wanted(&backend, &Backend::backgroundWanted);
        backend.setCanSetBackground(true);
        backend.setAsBackground();
        QVERIFY(!backend.busy());
        QCOMPARE(wanted.size(), 0);

        // The display chosen all along can be gone back to.
        backend.selectDisplay(0);
        QCOMPARE(backend.shape(), Backend::DisplayShape);
        QVERIFY(sound(backend, 3440.0 / 1440));
    }

    void savingNeverOverwrites() {
        QTemporaryDir dir;
        const QString original = dir.filePath("my.photo.png");
        QVERIFY(picture(800, 600).save(original));
        const QByteArray before = contents(original);
        QVERIFY(write(dir.filePath("my.photo-21x9.png"), "someone else's"));

        Backend backend;
        backend.setDisplays({wide(), tall()});
        QVERIFY(load(backend, original));
        backend.scaleCrop(0.5);
        const QRect area = backend.output();
        QVERIFY(save(backend));
        QCOMPARE(backend.savedName(), QString("my.photo-21x9-2.png"));
        QCOMPARE(contents(dir.filePath("my.photo-21x9.png")), QByteArray("someone else's"));
        QCOMPARE(QImage(dir.filePath("my.photo-21x9-2.png")).convertToFormat(QImage::Format_RGB32),
                 picture(800, 600).copy(area));

        // The same crop again makes no second copy; another display does.
        backend.save();
        QVERIFY(!backend.busy());
        backend.selectDisplay(1);
        QVERIFY(backend.savedName().isEmpty());
        QVERIFY(save(backend));
        QCOMPARE(backend.savedName(), QString("my.photo-9x16.png"));
        QCOMPARE(QDir(dir.path()).entryList(QDir::Files).size(), 4);
        QCOMPARE(contents(original), before);
    }

    void savingKeepsTheFormatItCan() {
        QTemporaryDir dir;
        QVERIFY(picture(320, 240).save(dir.filePath("a.JPG"), "jpg"));
        QVERIFY(picture(320, 240).save(dir.filePath("b.ppm")));
        Backend backend;
        backend.setDisplays({wide()});
        QVERIFY(load(backend, dir.filePath("a.JPG")));
        QVERIFY(save(backend));
        QCOMPARE(backend.savedName(), QString("a-21x9.JPG"));
        QCOMPARE(QImageReader::imageFormat(dir.filePath("a-21x9.JPG")), QByteArray("jpeg"));
        QVERIFY(load(backend, dir.filePath("b.ppm")));
        QVERIFY(save(backend));
        QCOMPARE(backend.savedName(), QString("b-21x9.png"));
        QCOMPARE(QImageReader::imageFormat(dir.filePath("b-21x9.png")), QByteArray("png"));
    }

    void failuresAreReported() {
        QTemporaryDir dir;
        QVERIFY(write(dir.filePath("broken.png"), "nope"));
        QVERIFY(picture(320, 240).save(dir.filePath("a.png")));
        Backend backend;
        backend.setDisplays({wide()});
        backend.open(QUrl("https://example.com/a.png"));
        QCOMPARE(backend.problem(), Backend::NotLocal);
        backend.open(QUrl::fromLocalFile(dir.filePath("broken.png")));
        QTRY_COMPARE(backend.problem(), Backend::OpenFailed);
        QVERIFY(!backend.problemDetail().isEmpty());
        QVERIFY(load(backend, dir.filePath("a.png")));
        QCOMPARE(backend.problem(), Backend::NoProblem);
        // The folder going away fails for every user, root in CI included.
        QVERIFY(QDir(dir.path()).removeRecursively());
        backend.save();
        QTRY_COMPARE(backend.problem(), Backend::SaveFailed);
    }

    void backgroundIsSetForTheCropsDisplay() {
        QTemporaryDir dir;
        QVERIFY(picture(800, 600).save(dir.filePath("a.png")));
        Backend backend;
        QSignalSpy wanted(&backend, &Backend::backgroundWanted);
        backend.setDisplays({wide(), tall()});
        QVERIFY(load(backend, dir.filePath("a.png")));
        backend.setAsBackground();
        QVERIFY(!backend.busy());
        backend.setCanSetBackground(true);

        // Saves first, and is busy until the desktop answers.
        backend.selectDisplay(1);
        backend.setAsBackground();
        QTRY_COMPARE(wanted.size(), 1);
        QCOMPARE(wanted[0][0].toString(), tall().name);
        QCOMPARE(wanted[0][1].toString(), dir.filePath("a-9x16.png"));
        QVERIFY(backend.busy());
        backend.backgroundSet("no");
        QCOMPARE(backend.problem(), Backend::BackgroundFailed);
        QVERIFY(!backend.busy());

        // Trying again uses the crop already saved.
        backend.setAsBackground();
        QCOMPARE(wanted.size(), 2);
        QCOMPARE(wanted[1][1], wanted[0][1]);
        backend.backgroundSet({});
        QCOMPARE(backend.problem(), Backend::NoProblem);
        QCOMPARE(backend.backgroundDisplay(), tall().name);
        backend.selectDisplay(0);
        QVERIFY(backend.backgroundDisplay().isEmpty());
    }

    void wallpaperInstallsThePluginAndRemembersEachDisplay() {
        QTemporaryDir home, bin;
        const QString current = home.filePath(".local/state/omarchy/current");
        QVERIFY(QDir().mkpath(current));
        QVERIFY(write(current + "/theme.name", "mars\n"));
        QVERIFY(write(home.filePath("sky.png"), "x"));
        QVERIFY(QFile::link(home.filePath("sky.png"), current + "/background"));
        // Knows the plugin only the second time it is asked to enable it.
        const QString shell = bin.filePath("omarchy-shell");
        QVERIFY(write(shell, "#!/bin/bash\necho \"$*\" >> '" + bin.path().toUtf8() + "/calls'\n"
                             "[[ $2 == enablePlugin ]] || exit 0\n"
                             "(( $(grep -c enablePlugin '" + bin.path().toUtf8() + "/calls') > 1 )) && echo ok || echo unknown\n"));
        QFile::setPermissions(shell, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);

        Wallpaper wallpaper(nullptr, home.path(), shell);
        QVERIFY(wallpaper.available());
        QSignalSpy finished(&wallpaper, &Wallpaper::finished);
        wallpaper.set("DP-1", "/one.png");
        QTRY_COMPARE(finished.size(), 1);
        QCOMPARE(finished[0][0].toString(), QString());
        QCOMPARE(contents(bin.filePath("calls")), QByteArray("shell rescanPlugins\n"
                 "shell enablePlugin omacrop.background {}\nshell enablePlugin omacrop.background {}\n"));
        const QString plugin = home.filePath(".config/omarchy/plugins/omacrop.background/");
        QCOMPARE(contents(plugin + "Service.qml"), contents(":/plugin/Service.qml"));
        QVERIFY(!contents(plugin + "manifest.json").isEmpty());

        wallpaper.set("DP-2", "/two.png");
        QTRY_COMPARE(finished.size(), 2);
        const QJsonObject all = readCatalog(home.filePath(".local/state/omacrop/backgrounds.json"));
        QCOMPARE(all.keys(), QStringList({"DP-1", "DP-2"}));
        const QJsonObject one = all["DP-1"].toObject();
        QCOMPARE(one["image"].toString(), QString("/one.png"));
        QCOMPARE(one["theme"].toString(), QString("mars"));
        QCOMPARE(one["background"].toString(), QFileInfo(home.filePath("sky.png")).canonicalFilePath());

        Wallpaper silent(nullptr, home.path(), bin.filePath("missing"));
        QSignalSpy failed(&silent, &Wallpaper::finished);
        silent.set("DP-1", "/one.png");
        QTRY_COMPARE(failed.size(), 1);
        QVERIFY(!failed[0][0].toString().isEmpty());
    }

    void themeFallsBack() {
        QTemporaryDir dir;
        Theme theme(dir.path());
        QCOMPARE(theme.accent(), QColor("#FFD60A"));
        QCOMPARE(theme.accentForeground(), QColor("black"));
        QVERIFY(!theme.light());
        QCOMPARE(theme.radius(), 0);
    }

    void themeReadsThePalette() {
        QTemporaryDir dir;
        QVERIFY(QDir(dir.path()).mkpath("theme"));
        QVERIFY(write(dir.path() + "/theme/colors.toml", "mode = \"light\"\n"
                                                         "theme_type = \"dark\"\n"
                                                         "accent = \"#112233\"\n"
                                                         "bg = #fafafa # paper\n"
                                                         "foreground = '#202020'\n"
                                                         "color1 = \"#aa0000\"\n"));

        Theme theme(dir.path());
        QCOMPARE(theme.accent(), QColor("#112233"));
        QCOMPARE(theme.accentForeground(), QColor("white"));
        QCOMPARE(theme.background(), QColor("#fafafa"));
        QCOMPARE(theme.foreground(), QColor("#202020"));
        QCOMPARE(theme.colors().value("red").value<QColor>(), QColor("#aa0000"));
        QVERIFY(theme.light());
    }

    void themeAsksHyprlandAgainOnlyWhenItReloads() {
        // The fake Hyprland lives outside the theme directory, whose changes
        // the Theme also follows.
        QTemporaryDir dir, hypr;
        const QString command = fakeHyprctl(hypr.path());
        QVERIFY(write(hypr.filePath("response.json"), "{\"int\":4}"));
        QLocalServer events;
        QVERIFY(events.listen(hypr.filePath("events.sock")));

        // Once on start, and once more when the event socket connects.
        Theme theme(dir.path(), nullptr, command, events.fullServerName());
        QTRY_VERIFY(events.hasPendingConnections());
        QLocalSocket *hyprland = events.nextPendingConnection();
        QTRY_COMPARE(lines(hypr.filePath("calls")), 2);
        QTRY_COMPARE(theme.radius(), 4);

        QVERIFY(write(hypr.filePath("response.json"), "{\"int\":10}"));
        QTest::qWait(300);
        QCOMPARE(lines(hypr.filePath("calls")), 2);
        // Events arrive in pieces; only a whole configreloaded line counts.
        hyprland->write("activewindow>>kitty,~\nconfigrel");
        hyprland->flush();
        QTest::qWait(100);
        QCOMPARE(lines(hypr.filePath("calls")), 2);
        hyprland->write("oaded>>\n");
        QTRY_COMPARE(theme.radius(), 10);
        QCOMPARE(lines(hypr.filePath("calls")), 3);
    }

    void themeReachesHyprlandOnceItListens() {
        QTemporaryDir dir, hypr;
        const QString command = fakeHyprctl(hypr.path());
        QVERIFY(write(hypr.filePath("response.json"), "{\"int\":4}"));
        Theme theme(dir.path(), nullptr, command, hypr.filePath("events.sock"));
        QTRY_COMPARE(theme.radius(), 4);

        QVERIFY(write(hypr.filePath("response.json"), "{\"int\":8}"));
        QLocalServer events;
        QVERIFY(events.listen(hypr.filePath("events.sock")));
        QTRY_VERIFY_WITH_TIMEOUT(events.hasPendingConnections(), 5000);
        QTRY_COMPARE(theme.radius(), 8);
    }

    void translatorFallsBackToEnglish() {
        QTemporaryDir dir;
        Translator translator(dir.path() + "/language", dir.path());
        QCOMPARE(translator.language(), QString("en"));
        QVERIFY(translator.translate("Main", "Save").isNull());
    }

    void translatorFollowsTheLanguageFile() {
        QTemporaryDir dir;
        QVERIFY(write(dir.path() + "/language", "pt-BR\n"));
        QVERIFY(write(dir.path() + "/pt.json", R"({"Save": "Guardar", "Open": "Abrir"})"));
        QVERIFY(write(dir.path() + "/pt-BR.json", R"({"Save": "Salvar"})"));

        Translator translator(dir.path() + "/language", dir.path());
        QCOMPARE(translator.language(), QString("pt-BR"));
        QCOMPARE(translator.translate("Main", "Save"), QString("Salvar"));
        QCOMPARE(translator.translate("Main", "Open"), QString("Abrir"));
        QVERIFY(translator.translate("Main", "Quit").isNull());
    }

    void translatorSeesAFirstPick() {
        // Before the first pick there is no ~/.config/omarchy to watch.
        QTemporaryDir dir;
        QVERIFY(write(dir.path() + "/da.json", R"({"Save": "Gem"})"));
        Translator translator(dir.path() + "/omarchy/language", dir.path());
        QVERIFY(QDir(dir.path()).mkpath("omarchy"));
        QVERIFY(write(dir.path() + "/omarchy/language", "da\n"));
        QTRY_COMPARE(translator.translate("Main", "Save"), QString("Gem"));
    }

    void translatorPicksPluralForms() {
        QTemporaryDir dir;
        QVERIFY(write(dir.path() + "/language", "ru\n"));
        QVERIFY(write(dir.path() + "/en.json", R"({"%n clips": {"one": "%n clip", "other": "%n clips"},
                                                   "%n files": {"one": "%n file", "other": "%n files"}})"));
        QVERIFY(write(dir.path() + "/ru.json", R"({"%n clips": {"one": "%n клип", "few": "%n клипа", "many": "%n клипов", "other": "%n клипа"}})"));

        Translator translator(dir.path() + "/language", dir.path());
        QCOMPARE(translator.translate("Main", "%n clips", nullptr, 21), QString("%n клип"));
        QCOMPARE(translator.translate("Main", "%n clips", nullptr, 22), QString("%n клипа"));
        QCOMPARE(translator.translate("Main", "%n clips", nullptr, 25), QString("%n клипов"));
        // An untranslated counted string falls back to English, with English rules.
        QCOMPARE(translator.translate("Main", "%n files", nullptr, 21), QString("%n files"));
    }

    void englishCatalogListsEveryString() {
        // en.json is what translators work from: every text the sources
        // translate is in it, as itself or, when counted, as its English
        // plural forms, and nothing else is.
        const QString sources = QFileInfo(QFINDTESTDATA("../src/Main.qml")).absolutePath();
        QStringList problems;
        const QMap<QString, bool> used = translatables(sources, &problems);
        const QJsonObject english = readCatalog(sources + "/i18n/en.json");
        for (auto it = used.begin(); it != used.end(); ++it) {
            const QJsonValue value = english.value(it.key());
            if (value.isUndefined())
                problems << "missing from en.json: " + it.key();
            else if (it.value() && (value.toObject().keys() != QStringList{"one", "other"}
                                    || value.toObject().value("other").toString() != it.key()))
                problems << "counted, so needs its one and other forms: " + it.key();
            else if (!it.value() && value.toString() != it.key())
                problems << "should be itself: " + it.key();
        }
        for (const QString &key : english.keys())
            if (!used.contains(key))
                problems << "in en.json but no source translates it: " + key;
        QVERIFY2(problems.isEmpty(), qPrintable(problems.join('\n')));
    }

    void catalogsMatchTheEnglishOne() {
        // A catalog may lack a string (it shows in English meanwhile), but what
        // it has translates something in en.json, with the same placeholders,
        // and a counted string has every form its language uses.
        const QString folder = QFileInfo(QFINDTESTDATA("../src/i18n/en.json")).absolutePath();
        const QJsonObject english = readCatalog(folder + "/en.json");
        QStringList problems;
        for (const QFileInfo &file : QDir(folder).entryInfoList({"*.json"}, QDir::Files)) {
            const QString code = file.completeBaseName();
            const QJsonObject catalog = readCatalog(file.filePath());
            if (catalog.isEmpty())
                problems << code + ": not a JSON object, or empty";
            // Some languages reach a form only at a million ("many" in French).
            QSet<QString> categories{"other", Translator::pluralCategory(code, 1000000)};
            for (long long n = 0; n <= 1000; ++n)
                categories << Translator::pluralCategory(code, n);
            for (auto it = catalog.begin(); it != catalog.end(); ++it) {
                const QString where = code + ": " + it.key() + ": ";
                const QJsonValue source = english.value(it.key());
                if (source.isUndefined()) {
                    problems << where + "not in en.json";
                } else if (source.isString()) {
                    if (!it.value().isString() || it.value().toString().isEmpty())
                        problems << where + "needs a translation";
                    else if (placeholders(it.value().toString()) != placeholders(it.key()))
                        problems << where + "has other placeholders than the English";
                } else {
                    const QJsonObject forms = it.value().toObject();
                    const QStringList wanted = placeholders(source.toObject().value("other").toString());
                    for (const QString &category : categories)
                        if (forms.value(category).toString().isEmpty())
                            problems << where + "needs its " + category + " form";
                    // A form other than "other" may say its number in words.
                    for (auto form = forms.begin(); form != forms.end(); ++form) {
                        const QStringList has = placeholders(form.value().toString());
                        QStringList needed = wanted;
                        if (form.key() != "other")
                            needed.removeIf([&](const QString &p) { return p.endsWith('n') && !has.contains(p); });
                        if (has != needed)
                            problems << where + form.key() + " has other placeholders than the English";
                    }
                }
            }
        }
        QVERIFY2(problems.isEmpty(), qPrintable(problems.join('\n')));
    }

    void windowLoadsAndAnswersTheKeyboard() {
        // A temp language and theme, so the test never depends on the desktop's.
        QTemporaryDir dir;
        Translator translator(dir.path() + "/language");
        QCoreApplication::installTranslator(&translator);
        Theme theme(dir.path());
        QVERIFY(picture(800, 600).save(dir.filePath("a.png")));
        Backend backend;
        backend.setDisplays({wide(), tall()});
        FakePicker picker;

        QQmlApplicationEngine engine;
        QStringList warnings;
        connect(&engine, &QQmlEngine::warnings, this, [&](const QList<QQmlError> &errors) {
            for (const auto &error : errors)
                warnings << error.toString();
        });
        engine.rootContext()->setContextProperty("translator", &translator);
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.rootContext()->setContextProperty("picker", &picker);
        engine.addImageProvider("preview", new PreviewProvider(&backend));
        engine.load(QUrl("qrc:/Main.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());
        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        QVERIFY(window);
        QVERIFY(QTest::qWaitForWindowExposed(window));
        window->requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(window));

        QTest::keyClick(window, Qt::Key_O);
        QCOMPARE(picker.asked, 1);
        auto *button = item(window->contentItem(), "openButton");
        QVERIFY(button);
        QTest::mouseClick(window, Qt::LeftButton, {}, button->mapToScene({20, 20}).toPoint());
        QCOMPARE(picker.asked, 2);
        // The caption reads on the accent: black on the fallback yellow.
        QCOMPARE(button->property("contentItem").value<QQuickItem *>()->property("color").value<QColor>(),
                 theme.accentForeground());

        QVERIFY(load(backend, dir.filePath("a.png")));
        auto *frame = item(window->contentItem(), "frame");
        auto *status = item(window->contentItem(), "status");
        QVERIFY(frame && status);
        QCOMPARE(status->property("text").toString(), QString("800 × 335"));
        const qreal zoom = frame->width() / backend.crop().width();
        const auto at = [&](qreal x, qreal y) {
            return frame->mapToScene({frame->width() * x, frame->height() * y}).toPoint();
        };
        const auto drag = [&](QPoint from, QPoint by) {
            QTest::mouseMove(window, from);
            QTest::mousePress(window, Qt::LeftButton, {}, from);
            QTest::mouseMove(window, from + by / 2);
            QTest::mouseMove(window, from + by);
            QTest::mouseRelease(window, Qt::LeftButton, {}, from + by);
        };

        // A corner resizes against the opposite one, the middle moves.
        QRectF before = backend.crop();
        drag(at(1, 1), {-200, -80});
        QVERIFY(sound(backend, 3440.0 / 1440));
        QCOMPARE(backend.crop().topLeft(), before.topLeft());
        QVERIFY(qAbs(backend.crop().width() - (before.width() - 80 * 3440.0 / 1440 / zoom)) < 3);
        before = backend.crop();
        drag(at(0.5, 0.5), {40, 30});
        QCOMPARE(backend.crop().size(), before.size());
        QVERIFY(qAbs(backend.crop().x() - before.x() - 40 / zoom) < 0.01);
        QVERIFY(qAbs(backend.crop().y() - before.y() - 30 / zoom) < 0.01);

        before = backend.crop();
        QTest::keyClick(window, Qt::Key_Left);
        QCOMPARE(backend.crop().x(), before.x() - 10);
        QTest::keyClick(window, Qt::Key_Down, Qt::ShiftModifier);
        QCOMPARE(backend.crop().y(), before.y() + 1);
        QTest::keyClick(window, '-');
        QVERIFY(backend.crop().width() < before.width());
        QTest::keyClick(window, Qt::Key_R);
        QCOMPARE(backend.output().width(), 800);

        QTest::keyClick(window, Qt::Key_2);
        QCOMPARE(backend.displayIndex(), 1);
        QTest::keyClick(window, Qt::Key_Tab);
        QCOMPARE(backend.displayIndex(), 0);
        auto *chip = item(window->contentItem(), "display1");
        QVERIFY(chip);
        QTest::mouseClick(window, Qt::LeftButton, {}, chip->mapToScene({10, 10}).toPoint());
        QCOMPARE(backend.displayIndex(), 1);

        QTest::keyClick(window, Qt::Key_S);
        QCOMPARE(backend.shape(), Backend::Square);
        QTest::keyClick(window, Qt::Key_C);
        QCOMPARE(backend.shape(), Backend::Custom);
        for (const auto &[name, shape] : {std::pair{"square", Backend::Square}, {"custom", Backend::Custom}}) {
            auto *option = item(window->contentItem(), name);
            QVERIFY(option);
            QTest::mouseClick(window, Qt::LeftButton, {}, option->mapToScene({10, 10}).toPoint());
            QCOMPARE(backend.shape(), shape);
        }
        // Tab goes back to the display left behind.
        QTest::keyClick(window, Qt::Key_Tab);
        QCOMPARE(backend.shape(), Backend::DisplayShape);
        QCOMPARE(backend.displayIndex(), 1);
        backend.resetCrop();

        QTest::keyClick(window, Qt::Key_Space);
        QTRY_COMPARE(status->property("text").toString(), QString("Saved a-9x16.png"));

        // The background button is there only where the desktop can do it.
        auto *background = item(window->contentItem(), "backgroundButton");
        QVERIFY(background && !background->isVisible());
        backend.setCanSetBackground(true);
        QVERIFY(background->isVisible());
        QTest::keyClick(window, Qt::Key_B);
        backend.backgroundSet({});
        QCOMPARE(status->property("text").toString(), QString("a-9x16.png is now the background on HDMI-A-1"));

        // In a narrow window the shapes and the buttons don't overlap.
        window->resize(640, 460);
        auto *custom = item(window->contentItem(), "custom");
        auto *bar = item(window->contentItem(), "bar");
        QVERIFY(custom && bar);
        QTRY_VERIFY(bar->property("stacked").toBool());
        QTRY_VERIFY(custom->mapToScene({0, custom->height()}).y() <= status->mapToScene({0, 0}).y());

        auto *help = window->findChild<QObject *>("help");
        QTest::keyClick(window, '?');
        QTRY_VERIFY(help->property("opened").toBool());
        // A Material popup animates out: `opened` drops at once, `visible` after.
        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_VERIFY(!help->property("visible").toBool());

        QVERIFY2(warnings.isEmpty(), qPrintable(warnings.join('\n')));
        QCoreApplication::removeTranslator(&translator);
    }
};

QTEST_MAIN(OmacropTests)
#include "omacrop_tests.moc"
