#include "displays.h"

#include <QGuiApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QScreen>
#include <QStandardPaths>

#include <cmath>
#include <numeric>

Displays::Displays(QObject *parent, const QString &hyprctl) : QObject(parent), m_hyprctl(hyprctl) {
    if (m_hyprctl.isEmpty() && !qEnvironmentVariableIsEmpty("HYPRLAND_INSTANCE_SIGNATURE"))
        m_hyprctl = QStandardPaths::findExecutable("hyprctl");

    // Plugging in a display fires several signals at once; ask once for all.
    m_debounce.setSingleShot(true);
    m_debounce.setInterval(80);
    connect(&m_debounce, &QTimer::timeout, this, &Displays::refresh);

    const auto follow = [this](QScreen *screen) {
        connect(screen, &QScreen::geometryChanged, &m_debounce, qOverload<>(&QTimer::start));
        connect(screen, &QScreen::physicalDotsPerInchChanged, &m_debounce, qOverload<>(&QTimer::start));
    };
    for (QScreen *screen : QGuiApplication::screens())
        follow(screen);
    connect(qGuiApp, &QGuiApplication::screenAdded, this, [this, follow](QScreen *screen) {
        follow(screen);
        m_debounce.start();
    });
    connect(qGuiApp, &QGuiApplication::screenRemoved, &m_debounce, qOverload<>(&QTimer::start));

    m_timeout.setSingleShot(true);
    m_timeout.setInterval(1000);
    connect(&m_timeout, &QTimer::timeout, &m_process, &QProcess::kill);
    connect(&m_process, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart) {
            m_timeout.stop();
            useQtScreens();
        }
    });
    connect(&m_process, &QProcess::finished, this, [this] {
        m_timeout.stop();
        const QList<Monitor> found = parse(m_process.readAllStandardOutput());
        if (found.isEmpty())
            useQtScreens();
        else
            set(found);
    });
    refresh();
}

Displays::~Displays() {
    // Destroying a running QProcess reports back into this half-gone object.
    m_process.disconnect(this);
    if (m_process.state() != QProcess::NotRunning) {
        m_process.kill();
        m_process.waitForFinished(200);
    }
}

void Displays::refresh() {
    if (m_hyprctl.isEmpty()) {
        useQtScreens();
    } else if (m_process.state() != QProcess::NotRunning) {
        // The running query may have answered from before the change.
        m_debounce.start();
    } else {
        m_process.start(m_hyprctl, {"-j", "monitors"});
        m_timeout.start();
    }
}

QList<Monitor> Displays::parse(const QByteArray &json) {
    QList<Monitor> found;
    for (const QJsonValue &value : QJsonDocument::fromJson(json).array()) {
        const QJsonObject monitor = value.toObject();
        QSize pixels(monitor["width"].toInt(), monitor["height"].toInt());
        // Odd transforms are the quarter turns, flipped or not.
        if (monitor["transform"].toInt() % 2 == 1)
            pixels.transpose();
        if (pixels.isEmpty() || monitor["disabled"].toBool())
            continue;
        const QString model = (monitor["make"].toString() + ' ' + monitor["model"].toString()).trimmed();
        found << Monitor{monitor["name"].toString(), model, pixels, monitor["focused"].toBool()};
    }
    return found;
}

void Displays::useQtScreens() {
    QList<Monitor> found;
    for (QScreen *screen : QGuiApplication::screens()) {
        const QSize pixels = (QSizeF(screen->size()) * screen->devicePixelRatio()).toSize();
        if (!pixels.isEmpty())
            found << Monitor{screen->name(), (screen->manufacturer() + ' ' + screen->model()).trimmed(), pixels,
                             screen == QGuiApplication::primaryScreen()};
    }
    set(found);
}

void Displays::set(const QList<Monitor> &list) {
    if (list == m_list)
        return;
    m_list = list;
    emit changed();
}

QString Displays::ratioLabel(const QSize &pixels) {
    if (pixels.isEmpty())
        return {};
    static const QList<QSize> known{{1, 1}, {5, 4}, {4, 3}, {3, 2}, {16, 10}, {16, 9}, {17, 9}, {21, 9}, {32, 10}, {32, 9}};
    const bool portrait = pixels.height() > pixels.width();
    const QSize wide = portrait ? pixels.transposed() : pixels;
    const double ratio = double(wide.width()) / wide.height();

    QSize best;
    double off = 0.03;
    for (const QSize &shape : known) {
        const double distance = std::abs(ratio * shape.height() / shape.width() - 1);
        if (distance < off) {
            off = distance;
            best = shape;
        }
    }
    if (best.isEmpty()) {
        const int divisor = std::gcd(wide.width(), wide.height());
        best = wide / divisor;
    }
    if (portrait)
        best.transpose();
    return QStringLiteral("%1:%2").arg(best.width()).arg(best.height());
}
