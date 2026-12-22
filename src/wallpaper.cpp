#include "wallpaper.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QStandardPaths>

namespace {

const QString pluginId = QStringLiteral("omacrop.background");

QByteArray read(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

// Returns what went wrong, if anything.
QString write(const QString &path, const QByteArray &contents) {
    QDir().mkpath(QFileInfo(path).absolutePath());
    QSaveFile file(path);
    if (file.open(QIODevice::WriteOnly) && file.write(contents) == contents.size() && file.commit())
        return {};
    return file.errorString();
}

} // namespace

Wallpaper::Wallpaper(QObject *parent, const QString &home, const QString &shell)
    : QObject(parent), m_home(home.isEmpty() ? QDir::homePath() : home),
      m_shell(shell.isEmpty() ? QStandardPaths::findExecutable("omarchy-shell") : shell) {
    m_timeout.setSingleShot(true);
    m_timeout.setInterval(5000);
    connect(&m_timeout, &QTimer::timeout, &m_process, &QProcess::kill);
    m_retry.setSingleShot(true);
    m_retry.setInterval(200);
    connect(&m_retry, &QTimer::timeout, this, [this] { call({"shell", "enablePlugin", pluginId, "{}"}); });
    connect(&m_process, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart)
            answered(false);
    });
    connect(&m_process, &QProcess::finished, this,
            [this](int code, QProcess::ExitStatus status) { answered(code == 0 && status == QProcess::NormalExit); });
}

Wallpaper::~Wallpaper() {
    // Destroying a running QProcess reports back into this half-gone object.
    m_process.disconnect(this);
    if (m_process.state() != QProcess::NotRunning) {
        m_process.kill();
        m_process.waitForFinished(200);
    }
}

void Wallpaper::set(const QString &display, const QString &image) {
    QString error = remember(display, image);
    if (error.isEmpty())
        error = installPlugin();
    if (!error.isEmpty()) {
        emit finished(error);
        return;
    }
    m_attempts = 0;
    m_enabling = false;
    call({"shell", "rescanPlugins"});
}

QString Wallpaper::remember(const QString &display, const QString &image) const {
    const QString path = m_home + "/.local/state/omacrop/backgrounds.json";
    const QString current = m_home + "/.local/state/omarchy/current";
    QJsonObject all = QJsonDocument::fromJson(read(path)).object();
    all[display] = QJsonObject{{"image", image},
                               {"theme", QString::fromUtf8(read(current + "/theme.name")).trimmed()},
                               {"background", QFileInfo(current + "/background").canonicalFilePath()}};
    return write(path, QJsonDocument(all).toJson());
}

QString Wallpaper::installPlugin() const {
    // The manifest goes last: with it, the folder is a plugin.
    for (const QString &name : {QStringLiteral("Service.qml"), QStringLiteral("manifest.json")}) {
        const QByteArray contents = read(":/plugin/" + name);
        const QString path = m_home + "/.config/omarchy/plugins/" + pluginId + '/' + name;
        // The shell reloads a plugin whose files are written, so only write changes.
        if (read(path) == contents)
            continue;
        if (const QString error = write(path, contents); !error.isEmpty())
            return error;
    }
    return {};
}

void Wallpaper::call(const QStringList &arguments) {
    m_process.start(m_shell, arguments);
    m_timeout.start();
}

void Wallpaper::answered(bool ok) {
    m_timeout.stop();
    const QString output = QString::fromUtf8(m_process.readAllStandardOutput()).trimmed();
    const QString error = QString::fromUtf8(m_process.readAllStandardError()).trimmed();
    if (!ok) {
        emit finished(error.isEmpty() ? tr("The Omarchy shell did not answer.") : error);
    } else if (!m_enabling) {
        m_enabling = true;
        m_retry.start();
    } else if (output == "ok") {
        emit finished({});
    } else if (output == "unknown" && ++m_attempts < 25) {
        // The shell is still looking through its plugins.
        m_retry.start();
    } else {
        emit finished(output.isEmpty() ? tr("The Omarchy shell did not answer.") : output);
    }
}
