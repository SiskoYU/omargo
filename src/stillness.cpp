#include "stillness.h"

#include <algorithm>

namespace {

// A blinking caret or a clock is no reason to wait.
constexpr int few = 3;
// For a step that changes nothing, or only what moves anyway.
constexpr int nothing = 350;
constexpr int longest = 1300;
// What still moves over this last part of it, and in most of the looks, isn't the step's doing.
constexpr int lately = 600;
// Something that lies still for as long as this has stopped.
constexpr int stopped = 400;

} // namespace

Stillness::Stillness(Restless *restless, bool moved, const QList<int> &already) : m_restless(restless), m_moved(moved) {
    const auto news = std::count_if(already.cbegin(), already.cend(), [restless](int square) { return !restless->contains(square); });
    // At the edge of a video there is always a square that wasn't known yet.
    m_moved = m_moved || news > (restless->isEmpty() ? 0 : few);
}

bool Stillness::isStill(const QList<int> &changed, int milliseconds) {
    m_looks << milliseconds;
    int news = 0;
    for (const int square : changed) {
        m_times[square] << milliseconds;
        news += !m_restless->contains(square);
    }
    for (auto one = m_restless->begin(); one != m_restless->end(); ++one)
        *one = changed.contains(one.key()) ? 0 : *one + milliseconds - m_before;
    m_restless->removeIf([](Restless::iterator one) { return *one >= stopped; });
    m_before = milliseconds;
    m_moved = m_moved || news > 0;
    const bool still = news <= few && (m_moved || milliseconds > nothing);
    if (!still && milliseconds <= longest)
        return false;
    if (!still)
        learn();
    return true;
}

void Stillness::learn() {
    const int from = m_looks.last() - lately;
    const auto since = [from](const QList<int> &times) { return std::count_if(times.cbegin(), times.cend(), [from](int when) { return when > from; }); };
    const auto looks = since(m_looks);
    for (auto square = m_times.cbegin(); square != m_times.cend(); ++square)
        if (since(*square) * 2 > looks)
            m_restless->insert(square.key(), 0);
}
