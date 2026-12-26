#pragma once

#include <QImage>
#include <QList>
#include <QMutex>
#include <QObject>
#include <QRectF>
#include <QSize>
#include <QUrl>
#include <QVariantList>

#include "displays.h"

// The open image and the crop on it, in the image's own pixels. The crop has
// the chosen display's shape, is square, or is any shape at all, and always
// lies inside the image.
class Backend : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool hasImage READ hasImage NOTIFY imageChanged)
    Q_PROPERTY(QSize imageSize READ imageSize NOTIFY imageChanged)
    Q_PROPERTY(QString fileName READ fileName NOTIFY imageChanged)
    Q_PROPERTY(QString previewUrl READ previewUrl NOTIFY imageChanged)
    Q_PROPERTY(QRectF crop READ crop NOTIFY cropChanged)
    Q_PROPERTY(QRect output READ output NOTIFY cropChanged)
    Q_PROPERTY(QVariantList displays READ displays NOTIFY displaysChanged)
    // The display last chosen, kept while the crop is square or custom.
    Q_PROPERTY(int displayIndex READ displayIndex NOTIFY displaysChanged)
    Q_PROPERTY(Shape shape READ shape NOTIFY displaysChanged)
    Q_PROPERTY(bool busy READ busy NOTIFY statusChanged)
    Q_PROPERTY(QString savedName READ savedName NOTIFY statusChanged)
    // The display whose background the saved crop has just become.
    Q_PROPERTY(QString backgroundDisplay READ backgroundDisplay NOTIFY statusChanged)
    Q_PROPERTY(bool canSetBackground READ canSetBackground NOTIFY statusChanged)
    Q_PROPERTY(Problem problem READ problem NOTIFY statusChanged)
    Q_PROPERTY(QString problemDetail READ problemDetail NOTIFY statusChanged)

public:
    // What the crop's shape follows. A custom one has each side move freely.
    enum Shape { DisplayShape, Square, Custom };
    Q_ENUM(Shape)

    // What went wrong, worded in QML so it follows a language switch.
    enum Problem { NoProblem, NotLocal, OpenFailed, SaveFailed, PickerFailed, BackgroundFailed };
    Q_ENUM(Problem)

    explicit Backend(QObject *parent = nullptr) : QObject(parent) {}

    bool hasImage() const { return !m_image.isNull(); }
    QSize imageSize() const { return m_image.size(); }
    QString fileName() const;
    QString previewUrl() const;
    QRectF crop() const { return m_crop; }
    QRect output() const;
    QVariantList displays() const;
    int displayIndex() const { return m_displayIndex; }
    Shape shape() const { return m_shape; }
    bool busy() const { return m_opening || m_saving || m_settingBackground; }
    QString savedName() const;
    QString backgroundDisplay() const { return m_backgroundDisplay; }
    bool canSetBackground() const { return m_canSetBackground; }
    Problem problem() const { return m_problem; }
    QString problemDetail() const { return m_problemDetail; }

    // Read by the QML image loader's thread.
    QImage preview() const;

    void setDisplays(const QList<Monitor> &displays);
    void pickerFailed(const QString &detail) { fail(PickerFailed, detail); }

    void setCanSetBackground(bool can);
    // The answer to backgroundWanted(); an empty error is success.
    void backgroundSet(const QString &error);

    Q_INVOKABLE void open(const QUrl &url);
    Q_INVOKABLE void save();
    // Saves the crop if it isn't yet, and makes it its display's background.
    Q_INVOKABLE void setAsBackground();
    Q_INVOKABLE void selectDisplay(int index);
    Q_INVOKABLE void selectShape(Shape shape);
    Q_INVOKABLE void resetCrop();
    Q_INVOKABLE void nudge(qreal dx, qreal dy);
    // Resizes around the crop's middle.
    Q_INVOKABLE void scaleCrop(qreal factor);
    // A drag is measured from where it began, so rounding and clamping along
    // the way never add up.
    Q_INVOKABLE void beginDrag() { m_dragStart = m_crop; }
    Q_INVOKABLE void dragMove(qreal dx, qreal dy);
    // The grabbed side: -1 left or top, 1 right or bottom, 0 neither.
    Q_INVOKABLE void dragResize(int horizontal, int vertical, qreal dx, qreal dy);

signals:
    void imageChanged();
    void cropChanged();
    void displaysChanged();
    void statusChanged();
    void backgroundWanted(const QString &display, const QString &path);

private:
    qreal ratio() const;
    QSizeF largestCrop() const;
    qreal smallestWidth() const;
    void setCrop(QRectF crop);
    // Gives the crop the shape now chosen, about as large as it was before.
    void reshape(const QSizeF &largestBefore, qreal ratioBefore);
    QString label() const;
    void saveCrop(const QString &backgroundFor);
    void requestBackground(const QString &display, const QString &path);
    void clearStatus();
    void fail(Problem problem, const QString &detail);

    QImage m_image;
    QString m_path;
    mutable QMutex m_previewLock;
    QImage m_preview;
    int m_revision = 0;
    int m_openRequest = 0;

    QRectF m_crop;
    QRectF m_dragStart;

    QList<Monitor> m_displays;
    int m_displayIndex = -1;
    Shape m_shape = DisplayShape;
    QString m_pickedDisplay;

    bool m_opening = false;
    bool m_saving = false;
    bool m_settingBackground = false;
    bool m_canSetBackground = false;
    QString m_requestedDisplay;
    QString m_requestedPath;
    QString m_backgroundDisplay;
    QString m_savedPath;
    Problem m_problem = NoProblem;
    QString m_problemDetail;
};
