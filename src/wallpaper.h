#pragma once

#include <QObject>
#include <QProcess>
#include <QString>
#include <QTimer>

// Makes an image the background of one display. Omarchy has one background
// for all of them, so a plugin for its shell, carried in the app's resources
// and installed on first use, draws the image over it on that display.
class Wallpaper : public QObject {
    Q_OBJECT

public:
    // Tests pass their own home and a fake omarchy-shell.
    explicit Wallpaper(QObject *parent = nullptr, const QString &home = {}, const QString &shell = {});
    ~Wallpaper() override;

    // Whether there is an Omarchy shell to draw it.
    bool available() const { return !m_shell.isEmpty(); }
    void set(const QString &display, const QString &image);

signals:
    // An empty error is success.
    void finished(const QString &error);

private:
    QString remember(const QString &display, const QString &image) const;
    QString installPlugin() const;
    void call(const QStringList &arguments);
    void answered(bool ok);

    QString m_home;
    QString m_shell;
    QProcess m_process;
    QTimer m_timeout;
    QTimer m_retry;
    bool m_enabling = false;
    int m_attempts = 0;
};
