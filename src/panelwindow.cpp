#include "panelwindow.h"
#include "sceneitem.h"

#include <QDesktopServices>
#include <QGuiApplication>
#include <QEvent>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocalSocket>
#include <QNetworkAccessManager>
#include <QNetworkRequest>
#include <QQmlContext>
#include <QQmlEngine>
#include <QQmlNetworkAccessManagerFactory>
#include <QRegion>
#include <QQuickTextDocument>
#include <QScreen>
#include <QStyleHints>
#include <QTextBlock>
#include <QTextCursor>
#include <QTextDocument>

#include <wayland-client.h>

namespace {

class NoNetwork : public QNetworkAccessManager {
public:
    using QNetworkAccessManager::QNetworkAccessManager;

protected:
    // A request without an address fails by itself, before anything is sent.
    QNetworkReply *createRequest(Operation operation, const QNetworkRequest &, QIODevice *data) override {
        return QNetworkAccessManager::createRequest(operation, QNetworkRequest(), data);
    }
};

class NoNetworkFactory : public QQmlNetworkAccessManagerFactory {
public:
    QNetworkAccessManager *create(QObject *parent) override { return new NoNetwork(parent); }
};

} // namespace

PanelWindow::PanelWindow(const QString &hyprland, QObject *parent) : QObject(parent), m_hyprland(hyprland) {
    if (m_hyprland.isEmpty() && !qEnvironmentVariableIsEmpty("HYPRLAND_INSTANCE_SIGNATURE"))
        m_hyprland = qEnvironmentVariable("XDG_RUNTIME_DIR") + "/hypr/" + qEnvironmentVariable("HYPRLAND_INSTANCE_SIGNATURE");
}

PanelWindow::~PanelWindow() {
    if (m_opening)
        wl_callback_destroy(m_opening);
}

void PanelWindow::open(const QUrl &url) {
    const bool taken = QDesktopServices::openUrl(url);
    const auto *wayland = taken ? qGuiApp->nativeInterface<QNativeInterface::QWaylandApplication>() : nullptr;
    if (!wayland || !wayland->display()) {
        emit opened();
        return;
    }
    if (m_opening)
        return;
    // It answers in the order it was asked, so by this one Qt has its leave.
    static const wl_callback_listener listener{[](void *data, wl_callback *callback, uint32_t) {
        auto *window = static_cast<PanelWindow *>(data);
        wl_callback_destroy(callback);
        window->m_opening = nullptr;
        // Not from in here: what Qt does with it may still have to happen.
        QMetaObject::invokeMethod(window, &PanelWindow::opened, Qt::QueuedConnection);
    }};
    m_opening = wl_display_sync(wayland->display());
    if (!m_opening) {
        emit opened();
        return;
    }
    wl_callback_add_listener(m_opening, &listener, this);
    wl_display_flush(wayland->display());
}

PanelWindow *PanelWindow::setUp(QQmlEngine *engine) {
    static NoNetworkFactory offline;
    engine->setNetworkAccessManagerFactory(&offline);
    SceneItem::registerType();
    auto *window = new PanelWindow({}, engine);
    engine->rootContext()->setContextProperty("panelWindow", window);
    // The carets stand still, and the timer that would make them blink redraws
    // the window twice a second all the same.
    QGuiApplication::styleHints()->setCursorFlashTime(0);
    return window;
}

void PanelWindow::setInput(QQuickWindow *window, const QRect &box, bool clickThrough, const QRect &hanging) {
    if (!window)
        return;
    if (m_window != window) {
        if (m_window)
            m_window->removeEventFilter(this);
        m_window = window;
        window->installEventFilter(this);
    }
    // An empty region means "everywhere" to Qt, so nowhere is a spot outside
    // the window.
    m_input = clickThrough || box.isEmpty() ? QRegion(-1, -1, 1, 1) : QRegion(box) + QRegion(hanging);
    apply();
}

void PanelWindow::apply() {
    if (!m_window || !m_window->isExposed())
        return;
    m_applied = true;
    m_window->setMask(m_input);
    // It takes effect with the next frame, and with nothing moving there is none.
    m_window->update();
}

bool PanelWindow::eventFilter(QObject *watched, QEvent *event) {
    // Hiding throws the surface away, and the region with it.
    if (watched == m_window && event->type() == QEvent::Hide)
        m_applied = false;
    else if (watched == m_window && event->type() == QEvent::Expose && m_window->isExposed() && !m_applied)
        apply();
    return QObject::eventFilter(watched, event);
}

void PanelWindow::write(QQuickTextDocument *page, const QString &answer, const QColor &link) const {
    QTextDocument *document = page ? page->textDocument() : nullptr;
    if (!document)
        return;
    // Lists a little in from the edge instead of a lot.
    if (document->indentWidth() != 22)
        document->setIndentWidth(22);
    // Laid out only at the end, or each picture would be read before it is gone.
    QTextCursor whole(document);
    whole.beginEditBlock();
    document->setMarkdown(answer, QTextDocument::MarkdownFeatures(QTextDocument::MarkdownDialectGitHub) | QTextDocument::MarkdownNoHTML);
    // The space Qt puts around a paragraph, but not around a heading.
    const int room = document->defaultFont().pointSize() * 2 / 3;
    // Changing the text while walking through it would upset the walk.
    QList<QPair<QTextCursor, QTextCharFormat>> changes, pictures;
    for (QTextBlock block = document->begin(); block.isValid(); block = block.next()) {
        QTextBlockFormat shape = block.blockFormat();
        const bool heading = shape.headingLevel() > 0;
        if (heading) {
            shape.clearProperty(QTextFormat::HeadingLevel);
            shape.setTopMargin(room);
            shape.setBottomMargin(room);
            QTextCursor(block).setBlockFormat(shape);
        }
        for (auto it = block.begin(); !it.atEnd(); ++it) {
            const QTextFragment piece = it.fragment();
            const QTextCharFormat format = piece.charFormat();
            QTextCursor cursor(document);
            cursor.setPosition(piece.position());
            cursor.setPosition(piece.position() + piece.length(), QTextCursor::KeepAnchor);
            if (format.isImageFormat()) {
                pictures.append({cursor, format});
                continue;
            }
            QTextCharFormat wanted = format;
            wanted.clearProperty(QTextFormat::FontSizeAdjustment);
            if (format.isAnchor())
                wanted.setForeground(link);
            // Bold no heavier than the rest of the panel has it. Code has a
            // weight of its own.
            if (format.fontWeight() > QFont::DemiBold || (heading && !format.fontFixedPitch()))
                wanted.setFontWeight(QFont::DemiBold);
            if (wanted != format)
                changes.append({cursor, wanted});
        }
    }
    for (auto &[cursor, wanted] : changes)
        cursor.setCharFormat(wanted);
    for (auto &[cursor, format] : pictures) {
        QTextCharFormat address;
        address.setAnchor(true);
        address.setAnchorHref(format.toImageFormat().name());
        address.setForeground(link);
        cursor.insertText(format.stringProperty(QTextFormat::ImageAltText), address);
    }
    whole.endEditBlock();
}

void PanelWindow::setPosition(const QPoint &position, bool found) {
    if (position == m_position && found == m_found)
        return;
    m_position = position;
    m_found = found;
    emit positionChanged();
}

void PanelWindow::locate(QQuickWindow *window, const QString &scope, int margin, bool low) {
    if (!window || !window->screen())
        return;
    const QRect screen = window->screen()->geometry();
    connect(window->screen(), &QScreen::geometryChanged, this, &PanelWindow::forget, Qt::UniqueConnection);
    m_located = window;
    m_scope = scope;
    m_monitor = window->screen()->name();
    m_place = m_monitor + ' ' + scope + (low ? " low" : "");
    const int y = low ? screen.bottom() + 1 - margin - window->height() : screen.y() + margin;
    setPosition(m_known.value(m_place, QPoint(screen.x() + (screen.width() - window->width()) / 2, y)), m_hyprland.isEmpty());
    ask();
}

void PanelWindow::happened(const QString &event, const QString &about) {
    if (event == "monitoradded" || event == "monitorremoved" || event == "configreloaded")
        forget();
    // Omargo's own arrow comes and goes with every task, and moves nothing.
    else if ((event == "openlayer" || event == "closelayer") && about != "omargo-overlay" && m_located && m_located->isVisible())
        ask();
}

// Nothing is where it was.
void PanelWindow::forget() {
    m_known.clear();
    if (m_located && m_located->isVisible())
        ask();
}

void PanelWindow::ask() {
    // An answer that comes after the panel went elsewhere is about where it was.
    const int asked = ++m_asked;
    if (m_hyprland.isEmpty() || !m_located)
        return;

    auto *socket = new QLocalSocket(this);
    connect(socket, &QLocalSocket::connected, socket, [socket] { socket->write("j/layers"); });
    connect(socket, &QLocalSocket::errorOccurred, socket, [socket](QLocalSocket::LocalSocketError error) {
        if (error != QLocalSocket::PeerClosedError)
            socket->deleteLater();
    });
    connect(socket, &QLocalSocket::disconnected, this, [this, socket, asked] {
        socket->deleteLater();
        if (asked != m_asked)
            return;
        const QJsonObject levels = QJsonDocument::fromJson(socket->readAll()).object().value(m_monitor).toObject()
                                       .value("levels").toObject();
        for (const QJsonValue &level : levels) {
            for (const QJsonValue &surface : level.toArray()) {
                const QJsonObject layer = surface.toObject();
                if (layer.value("namespace").toString() != m_scope || layer.value("pid").toInteger() != QCoreApplication::applicationPid())
                    continue;
                // One that is still being made has no size, and no place either.
                if (layer.value("w").toInt(1) < 1)
                    return;
                const QPoint found(layer.value("x").toInt(), layer.value("y").toInt());
                m_known.insert(m_place, found);
                setPosition(found, true);
                return;
            }
        }
    });
    socket->connectToServer(m_hyprland + "/.socket.sock");
}
