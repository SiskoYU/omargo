#pragma once

#include <QObject>

// What Omargo draws with. A graphics card can be full, for one with a language model
// on it, and then a window that opens can't be drawn. Qt ends the app over that.
class Graphics : public QObject {
    Q_OBJECT

public:
    // Follows every window from now on.
    explicit Graphics(QObject *parent = nullptr);

    // Whether the Omargo before this one gave up on the card. Then this one draws
    // without it. Call it once, before there is a window.
    static bool startsWithout();
    // This same program from the start, and without the card. Only comes back when
    // that can't be done.
    static void startAgain(const char *program);

    bool eventFilter(QObject *watched, QEvent *event) override;

signals:
    // A window couldn't be drawn. Said once.
    void failed();

private:
    bool m_failed = false;
};
