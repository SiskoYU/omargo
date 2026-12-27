#pragma once

#include <QByteArray>
#include <QList>

// Takes a reply apart while it is still arriving, whatever pieces the network
// cuts it into. Most servers send server-sent events; Ollama sends one JSON
// object to a line.
class EventStream {
public:
    enum Format { Events, Lines };
    struct Event {
        QByteArray name;
        QByteArray data;
    };

    explicit EventStream(Format format = Events) : m_format(format) {}

    // The events that are complete with these bytes.
    QList<Event> feed(const QByteArray &bytes);
    // What was still waiting for its end when the server hung up. Some leave
    // out the empty line that should close the last event.
    QList<Event> finish();

private:
    void take(const QByteArray &line, QList<Event> *events);
    void close(QList<Event> *events);

    Format m_format;
    QByteArray m_buffer;
    // How far the buffer has been searched for the end of a line, so a long
    // line that comes in many pieces isn't searched again for each.
    qsizetype m_searched = 0;
    bool m_first = true;
    bool m_afterReturn = false;
    bool m_hasData = false;
    Event m_event;
};
