#include "circles.h"

namespace {

constexpr int rounds = 3;
// One that is longer is hard to tell from work.
constexpr int longest = 4;

} // namespace

int Circles::add(const QByteArray &screen, const QByteArray &step) {
    m_steps << step;
    return screen.isEmpty() ? 1 : ++m_times[screen + '\n' + step];
}

int Circles::round() {
    for (int length = 2; length <= longest; ++length) {
        const qsizetype from = m_steps.size() - qsizetype(length) * rounds;
        if (from < 0)
            break;
        bool again = true, varied = false;
        for (qsizetype i = from + length; i < m_steps.size() && again; ++i)
            again = m_steps[i] == m_steps[i - length];
        for (qsizetype i = from + 1; i < from + length; ++i)
            varied = varied || m_steps[i] != m_steps[from];
        // The same step all the time is how one goes through a list or turns something up.
        if (again && varied) {
            m_steps.clear();
            return length;
        }
    }
    return 0;
}

void Circles::clear() {
    m_times.clear();
    m_steps.clear();
}
