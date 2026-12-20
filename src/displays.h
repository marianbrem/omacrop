#pragma once

#include <QList>
#include <QObject>
#include <QProcess>
#include <QSize>
#include <QString>
#include <QTimer>

struct Monitor {
    QString name;         // The connector, such as DP-2.
    QString description;  // Make and model.
    QSize pixels;         // As the display is turned, so a portrait one is taller than wide.
    bool focused = false;

    bool operator==(const Monitor &other) const {
        return name == other.name && description == other.description && pixels == other.pixels
            && focused == other.focused;
    }
};

// The connected displays in real pixels. Hyprland knows them exactly, while
// Qt only sees a size already divided by a fractional scale and rounded.
class Displays : public QObject {
    Q_OBJECT

public:
    // Tests pass a fake hyprctl.
    explicit Displays(QObject *parent = nullptr, const QString &hyprctl = {});
    ~Displays() override;

    QList<Monitor> list() const { return m_list; }
    void refresh();

    static QList<Monitor> parse(const QByteArray &json);
    // What people call the shape: 3440x1440 is 21:9, though it reduces to 43:18.
    static QString ratioLabel(const QSize &pixels);

signals:
    void changed();

private:
    void set(const QList<Monitor> &list);
    void useQtScreens();

    QString m_hyprctl;
    QProcess m_process;
    QTimer m_debounce;
    QTimer m_timeout;
    QList<Monitor> m_list;
};
