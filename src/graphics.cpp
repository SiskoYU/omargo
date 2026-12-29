#include "graphics.h"

#include <QGuiApplication>
#include <QPlatformSurfaceEvent>
#include <QQuickWindow>

#include <unistd.h>

namespace {
constexpr auto without = "OMARGO_WITHOUT_GRAPHICS_CARD";
}

Graphics::Graphics(QObject *parent) : QObject(parent) { qGuiApp->installEventFilter(this); }

bool Graphics::startsWithout() {
    if (!qEnvironmentVariableIsSet(without))
        return false;
    // Not for the apps that Omargo opens.
    qunsetenv(without);
    QQuickWindow::setGraphicsApi(QSGRendererInterface::Software);
    return true;
}

void Graphics::startAgain(const char *program) {
    qputenv(without, "1");
    // Also there when an update has replaced the file.
    execl("/proc/self/exe", program, "start", "--hidden", static_cast<char *>(nullptr));
}

bool Graphics::eventFilter(QObject *watched, QEvent *event) {
    if (event->type() == QEvent::PlatformSurface && static_cast<QPlatformSurfaceEvent *>(event)->surfaceEventType() == QPlatformSurfaceEvent::SurfaceCreated)
        if (auto *window = qobject_cast<QQuickWindow *>(watched)) {
            disconnect(window, &QQuickWindow::sceneGraphError, this, nullptr);
            connect(window, &QQuickWindow::sceneGraphError, this, [this] {
                if (!std::exchange(m_failed, true))
                    emit failed();
            });
        }
    return false;
}
