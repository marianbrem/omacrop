#include "backend.h"

#include <QBuffer>
#include <QColorSpace>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImageReader>
#include <QImageWriter>
#include <QMutexLocker>
#include <QtConcurrent>

#include <algorithm>

namespace {

// Enough for the largest displays, and small enough for any GPU's textures.
constexpr int previewLimit = 4096;

struct Opened {
    QImage image;
    QImage preview;
    QString error;
};

struct Saved {
    QString path;
    QString error;
};

Opened readImage(const QString &path) {
    QImageReader reader(path);
    // Upright as the camera held it, which is also how it is saved.
    reader.setAutoTransform(true);
    reader.setDecideFormatFromContent(true);
    Opened opened;
    opened.image = reader.read();
    if (opened.image.isNull()) {
        opened.error = reader.errorString();
        return opened;
    }
    opened.preview = opened.image;
    if (std::max(opened.image.width(), opened.image.height()) > previewLimit)
        opened.preview = opened.image.scaled(previewLimit, previewLimit, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    if (opened.preview.colorSpace().isValid() && opened.preview.colorSpace() != QColorSpace(QColorSpace::SRgb)) {
        const QImage converted =
            opened.preview.convertedToColorSpace(QColorSpace::SRgb, QImage::Format_ARGB32_Premultiplied);
        if (!converted.isNull())
            opened.preview = converted;
    }
    return opened;
}

Saved writeCrop(const QImage &image, const QRect &area, const QString &original, const QString &label) {
    const QFileInfo info(original);
    // Keep the original's format where Qt can write it well; PNG otherwise.
    static const QList<QByteArray> kept{"jpg", "jpeg", "png", "webp", "tif", "tiff", "bmp"};
    QString suffix = info.suffix();
    QByteArray format = suffix.toLower().toLatin1();
    if (!kept.contains(format) || !QImageWriter::supportedImageFormats().contains(format))
        suffix = format = "png";

    // Encoded in memory first, so a failed encode leaves nothing on disk.
    QByteArray bytes;
    QBuffer buffer(&bytes);
    buffer.open(QIODevice::WriteOnly);
    QImageWriter writer(&buffer, format);
    if (format == "jpg" || format == "jpeg")
        writer.setQuality(95);
    else if (format == "webp")
        writer.setQuality(100);
    if (!writer.write(image.copy(area)))
        return {{}, writer.errorString()};

    const QString stem = info.absolutePath() + '/' + info.completeBaseName() + '-' + QString(label).replace(':', 'x');
    for (int copy = 1;; ++copy) {
        const QString path = stem + (copy > 1 ? QStringLiteral("-%1").arg(copy) : QString()) + '.' + suffix;
        QFile file(path);
        // NewOnly has the kernel refuse a name that is taken, even by a file
        // that appeared this instant, so no file is ever overwritten. That is
        // why this isn't a QSaveFile, whose commit replaces what is there.
        if (!file.open(QIODevice::WriteOnly | QIODevice::NewOnly)) {
            const QFileInfo taken(path);
            if (taken.exists() || taken.isSymLink())
                continue;
            return {{}, file.errorString()};
        }
        if (file.write(bytes) != bytes.size() || !file.flush()) {
            const QString error = file.errorString();
            file.remove();
            return {{}, error};
        }
        return {path, {}};
    }
}

} // namespace

QString Backend::fileName() const {
    return QFileInfo(m_path).fileName();
}

QString Backend::previewUrl() const {
    return hasImage() ? QStringLiteral("image://preview/%1").arg(m_revision) : QString();
}

QString Backend::savedName() const {
    return QFileInfo(m_savedPath).fileName();
}

QImage Backend::preview() const {
    QMutexLocker locker(&m_previewLock);
    return m_preview;
}

void Backend::open(const QUrl &url) {
    if (!url.isLocalFile()) {
        fail(NotLocal, {});
        return;
    }
    const QString path = url.toLocalFile();
    const int request = ++m_openRequest;
    m_opening = true;
    clearStatus();
    emit statusChanged();
    QtConcurrent::run(readImage, path).then(this, [this, path, request](const Opened &opened) {
        // Another image was asked for while this one was being read.
        if (request != m_openRequest)
            return;
        m_opening = false;
        if (opened.image.isNull()) {
            fail(OpenFailed, opened.error);
            return;
        }
        m_image = opened.image;
        m_path = path;
        {
            QMutexLocker locker(&m_previewLock);
            m_preview = opened.preview;
        }
        ++m_revision;
        emit imageChanged();
        resetCrop();
        emit statusChanged();
    });
}

void Backend::save() {
    if (m_crop.isEmpty() || busy())
        return;
    // Nothing changed since the last save, so a second copy would be the same.
    if (!m_savedPath.isEmpty() && QFileInfo::exists(m_savedPath))
        return;
    saveCrop({});
}

void Backend::setAsBackground() {
    if (!m_canSetBackground || !hasImage() || m_shape != DisplayShape || m_displayIndex < 0 || busy())
        return;
    const QString display = m_displays[m_displayIndex].name;
    if (!m_savedPath.isEmpty() && QFileInfo::exists(m_savedPath))
        requestBackground(display, m_savedPath);
    else
        saveCrop(display);
}

void Backend::requestBackground(const QString &display, const QString &path) {
    m_settingBackground = true;
    m_requestedDisplay = display;
    m_requestedPath = path;
    emit statusChanged();
    emit backgroundWanted(display, QFileInfo(path).absoluteFilePath());
}

void Backend::backgroundSet(const QString &error) {
    m_settingBackground = false;
    if (!error.isEmpty()) {
        // The crop itself is saved, so trying again must not save another.
        const QString saved = m_savedPath;
        fail(BackgroundFailed, error);
        m_savedPath = saved;
        return;
    }
    // Moved on to another crop meanwhile, which this says nothing about.
    if (m_savedPath == m_requestedPath) {
        m_problem = NoProblem;
        m_problemDetail.clear();
        m_backgroundDisplay = m_requestedDisplay;
    }
    emit statusChanged();
}

void Backend::setCanSetBackground(bool can) {
    m_canSetBackground = can;
    emit statusChanged();
}

// A display to set the background of once saved, or none.
void Backend::saveCrop(const QString &backgroundFor) {
    m_saving = true;
    clearStatus();
    emit statusChanged();
    const QRectF cropped = m_crop;
    // Runs on the global thread pool, which the application waits for when it
    // quits, so closing the window never cuts a save short.
    QtConcurrent::run(writeCrop, m_image, output(), m_path, label()).then(this, [this, cropped, backgroundFor](const Saved &saved) {
        m_saving = false;
        if (saved.path.isEmpty()) {
            fail(SaveFailed, saved.error);
            return;
        }
        if (cropped == m_crop)
            m_savedPath = saved.path;
        if (backgroundFor.isEmpty())
            emit statusChanged();
        else
            requestBackground(backgroundFor, saved.path);
    });
}

void Backend::setDisplays(const QList<Monitor> &displays) {
    const QSizeF before = largestCrop();
    const qreal shape = ratio();
    m_displays = displays;

    // Stay on the display the user picked while it is connected, and start
    // on the one they are looking at.
    m_displayIndex = displays.isEmpty() ? -1 : 0;
    for (int i = 0; i < displays.size(); ++i)
        if (displays[i].focused)
            m_displayIndex = i;
    for (int i = 0; i < displays.size(); ++i)
        if (displays[i].name == m_pickedDisplay)
            m_displayIndex = i;
    emit displaysChanged();
    reshape(before, shape);
}

void Backend::reshape(const QSizeF &largestBefore, qreal ratioBefore) {
    if (m_crop.isEmpty())
        resetCrop();
    else if (!qFuzzyCompare(ratioBefore, ratio())) {
        const QPointF middle = m_crop.center();
        QRectF next({}, largestCrop() * (m_crop.width() / largestBefore.width()));
        next.moveCenter(middle);
        setCrop(next);
    }
}

void Backend::selectDisplay(int index) {
    if (index < 0 || index >= m_displays.size() || (m_shape == DisplayShape && index == m_displayIndex))
        return;
    const QSizeF before = largestCrop();
    const qreal shape = ratio();
    m_shape = DisplayShape;
    m_displayIndex = index;
    m_pickedDisplay = m_displays[index].name;
    m_backgroundDisplay.clear();
    emit displaysChanged();
    emit statusChanged();
    reshape(before, shape);
}

void Backend::selectShape(Shape shape) {
    if (shape == m_shape)
        return;
    const QSizeF before = largestCrop();
    const qreal ratioBefore = ratio();
    m_shape = shape;
    m_backgroundDisplay.clear();
    emit displaysChanged();
    emit statusChanged();
    reshape(before, ratioBefore);
}

// What the crop's shape is called in the saved file's name.
QString Backend::label() const {
    if (m_shape == Square)
        return QStringLiteral("1:1");
    // A free shape rarely has a ratio worth reading, so it goes by its size.
    if (m_shape == Custom)
        return QStringLiteral("%1:%2").arg(output().width()).arg(output().height());
    return Displays::ratioLabel(m_displays[m_displayIndex].pixels);
}

QVariantList Backend::displays() const {
    QVariantList list;
    for (const Monitor &display : m_displays)
        list << QVariantMap{{"name", display.name},
                            {"description", display.description},
                            {"pixels", display.pixels},
                            {"ratio", Displays::ratioLabel(display.pixels)}};
    return list;
}

qreal Backend::ratio() const {
    if (m_shape == Square)
        return 1;
    // A custom crop's own shape, which resizing around its middle keeps.
    if (m_shape == Custom)
        return m_crop.isEmpty() ? 0 : m_crop.width() / m_crop.height();
    if (m_displayIndex < 0)
        return 0;
    const QSize pixels = m_displays[m_displayIndex].pixels;
    return qreal(pixels.width()) / pixels.height();
}

QSizeF Backend::largestCrop() const {
    if (!hasImage() || ratio() <= 0)
        return {};
    const qreal width = std::min(qreal(m_image.width()), m_image.height() * ratio());
    return {width, width / ratio()};
}

qreal Backend::smallestWidth() const {
    // At least 16 pixels along the short side, unless the image is smaller.
    return std::min(16 * std::max(1.0, ratio()), largestCrop().width());
}

QRect Backend::output() const {
    if (m_crop.isEmpty())
        return {};
    const QSize size = QSize(std::max(1, qRound(m_crop.width())), std::max(1, qRound(m_crop.height())))
                           .boundedTo(m_image.size());
    return {QPoint(std::clamp(qRound(m_crop.x()), 0, m_image.width() - size.width()),
                   std::clamp(qRound(m_crop.y()), 0, m_image.height() - size.height())),
            size};
}

void Backend::resetCrop() {
    QRectF crop({}, m_shape == Custom ? QSizeF(m_image.size()) : largestCrop());
    crop.moveCenter(QRectF(m_image.rect()).center());
    setCrop(crop);
}

void Backend::nudge(qreal dx, qreal dy) {
    setCrop(m_crop.translated(dx, dy));
}

void Backend::scaleCrop(qreal factor) {
    if (m_crop.isEmpty())
        return;
    const qreal width = std::clamp(m_crop.width() * factor, smallestWidth(), largestCrop().width());
    QRectF next(0, 0, width, width / ratio());
    next.moveCenter(m_crop.center());
    setCrop(next);
}

void Backend::dragMove(qreal dx, qreal dy) {
    setCrop(m_dragStart.translated(dx, dy));
}

void Backend::dragResize(int horizontal, int vertical, qreal dx, qreal dy) {
    if (m_dragStart.isEmpty() || (!horizontal && !vertical))
        return;
    if (m_shape == Custom) {
        // Only the grabbed sides move, up to the image's edge and no closer
        // to the opposite one than 16 pixels.
        QRectF next = m_dragStart;
        const qreal minWidth = std::min(16.0, next.width());
        const qreal minHeight = std::min(16.0, next.height());
        if (horizontal > 0)
            next.setRight(std::max(std::min(next.right() + dx, qreal(m_image.width())), next.left() + minWidth));
        else if (horizontal < 0)
            next.setLeft(std::min(std::max(next.left() + dx, 0.0), next.right() - minWidth));
        if (vertical > 0)
            next.setBottom(std::max(std::min(next.bottom() + dy, qreal(m_image.height())), next.top() + minHeight));
        else if (vertical < 0)
            next.setTop(std::min(std::max(next.top() + dy, 0.0), next.bottom() - minHeight));
        setCrop(next);
        return;
    }
    // The opposite side stays put; a side not grabbed grows both ways, and
    // setCrop() slides it back when it meets the image's edge.
    qreal width = 0;
    qreal room = largestCrop().width();
    if (horizontal) {
        width = m_dragStart.width() + horizontal * dx;
        room = std::min(room, horizontal > 0 ? m_image.width() - m_dragStart.left() : m_dragStart.right());
    }
    if (vertical) {
        width = std::max(width, (m_dragStart.height() + vertical * dy) * ratio());
        room = std::min(room, ratio() * (vertical > 0 ? m_image.height() - m_dragStart.top() : m_dragStart.bottom()));
    }
    width = std::max(std::min(width, room), std::min(smallestWidth(), room));

    QRectF next(0, 0, width, width / ratio());
    next.moveCenter(m_dragStart.center());
    if (horizontal > 0)
        next.moveLeft(m_dragStart.left());
    else if (horizontal < 0)
        next.moveRight(m_dragStart.right());
    if (vertical > 0)
        next.moveTop(m_dragStart.top());
    else if (vertical < 0)
        next.moveBottom(m_dragStart.bottom());
    setCrop(next);
}

void Backend::setCrop(QRectF crop) {
    crop.moveLeft(std::clamp(crop.x(), 0.0, std::max(0.0, m_image.width() - crop.width())));
    crop.moveTop(std::clamp(crop.y(), 0.0, std::max(0.0, m_image.height() - crop.height())));
    if (crop == m_crop)
        return;
    m_crop = crop;
    clearStatus();
    emit cropChanged();
    emit statusChanged();
}

void Backend::clearStatus() {
    m_savedPath.clear();
    m_backgroundDisplay.clear();
    m_problem = NoProblem;
    m_problemDetail.clear();
}

void Backend::fail(Problem problem, const QString &detail) {
    clearStatus();
    m_problem = problem;
    m_problemDetail = detail;
    emit statusChanged();
}
