#pragma once

#include <QQuickImageProvider>

#include "backend.h"

// Hands the window the image the backend has already decoded.
class PreviewProvider : public QQuickImageProvider {
public:
    explicit PreviewProvider(const Backend *backend) : QQuickImageProvider(Image), m_backend(backend) {}

    QImage requestImage(const QString &, QSize *size, const QSize &) override {
        const QImage image = m_backend->preview();
        if (size)
            *size = image.size();
        return image;
    }

private:
    const Backend *m_backend;
};
