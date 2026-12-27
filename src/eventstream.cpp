#include "eventstream.h"

QList<EventStream::Event> EventStream::feed(const QByteArray &bytes) {
    QList<Event> events;
    m_buffer += bytes;
    qsizetype start = 0, at = m_searched;
    for (; at < m_buffer.size(); ++at) {
        const char c = m_buffer.at(at);
        // A line ends in \r, \n or both, and the two can come in separate pieces.
        if (c == '\n' && m_afterReturn) {
            m_afterReturn = false;
            start = at + 1;
            continue;
        }
        m_afterReturn = c == '\r';
        if (c != '\n' && c != '\r')
            continue;
        take(m_buffer.mid(start, at - start), &events);
        start = at + 1;
    }
    m_buffer.remove(0, start);
    m_searched = m_buffer.size();
    return events;
}

QList<EventStream::Event> EventStream::finish() {
    QList<Event> events;
    if (!m_buffer.isEmpty())
        take(m_buffer, &events);
    close(&events);
    m_buffer.clear();
    m_searched = 0;
    return events;
}

void EventStream::take(const QByteArray &received, QList<Event> *events) {
    QByteArray line = received;
    if (m_first && line.startsWith("\xEF\xBB\xBF"))
        line.remove(0, 3);
    m_first = false;

    if (m_format == Lines) {
        if (!line.trimmed().isEmpty())
            events->append({{}, line});
        return;
    }
    if (line.isEmpty())
        return close(events);

    const qsizetype colon = line.indexOf(':');
    const QByteArray field = colon < 0 ? line : line.left(colon);
    QByteArray value = colon < 0 ? QByteArray() : line.mid(colon + 1);
    if (value.startsWith(' '))
        value.remove(0, 1);
    if (field == "event") {
        m_event.name = value;
    } else if (field == "data") {
        if (m_hasData)
            m_event.data += '\n';
        m_event.data += value;
        m_hasData = true;
    }
}

void EventStream::close(QList<Event> *events) {
    if (m_hasData)
        events->append(m_event);
    m_event = {};
    m_hasData = false;
}
