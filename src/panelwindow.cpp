#include "panelwindow.h"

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

void PanelWindow::setUp(QQmlEngine *engine) {
    static NoNetworkFactory offline;
    engine->setNetworkAccessManagerFactory(&offline);
    engine->rootContext()->setContextProperty("panelWindow", new PanelWindow({}, engine));
    // The carets stand still, and the timer that would make them blink redraws
    // the window twice a second all the same.
    QGuiApplication::styleHints()->setCursorFlashTime(0);
}

void PanelWindow::setInput(QQuickWindow *window, const QRect &box, bool clickThrough) {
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
    m_input = clickThrough || box.isEmpty() ? QRegion(-1, -1, 1, 1) : QRegion(box);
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

void PanelWindow::setPosition(const QPoint &position) {
    if (position == m_position)
        return;
    m_position = position;
    emit positionChanged();
}

void PanelWindow::locate(QQuickWindow *window, const QString &scope, int margin, bool low) {
    if (!window || !window->screen())
        return;
    const QString monitor = window->screen()->name();
    const QRect screen = window->screen()->geometry();
    const QString place = monitor + (low ? " low" : "");
    const int y = low ? screen.bottom() + 1 - margin - window->height() : screen.y() + margin;
    setPosition(m_known.value(place, QPoint(screen.x() + (screen.width() - window->width()) / 2, y)));
    // An answer that comes after the panel went elsewhere is about where it was.
    const int asked = ++m_asked;
    if (m_hyprland.isEmpty())
        return;

    auto *socket = new QLocalSocket(this);
    connect(socket, &QLocalSocket::connected, socket, [socket] { socket->write("j/layers"); });
    connect(socket, &QLocalSocket::errorOccurred, socket, [socket](QLocalSocket::LocalSocketError error) {
        if (error != QLocalSocket::PeerClosedError)
            socket->deleteLater();
    });
    connect(socket, &QLocalSocket::disconnected, this, [this, socket, monitor, place, scope, asked] {
        socket->deleteLater();
        if (asked != m_asked)
            return;
        const QJsonObject levels = QJsonDocument::fromJson(socket->readAll()).object().value(monitor).toObject()
                                       .value("levels").toObject();
        for (const QJsonValue &level : levels) {
            for (const QJsonValue &surface : level.toArray()) {
                const QJsonObject layer = surface.toObject();
                if (layer.value("namespace").toString() != scope || layer.value("pid").toInteger() != QCoreApplication::applicationPid())
                    continue;
                const QPoint found(layer.value("x").toInt(), layer.value("y").toInt());
                m_known.insert(place, found);
                setPosition(found);
                return;
            }
        }
    });
    socket->connectToServer(m_hyprland + "/.socket.sock");
}
