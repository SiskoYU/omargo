.pragma library

// The sign of something that happened, the same in the window with a task's steps
// and in the history. A check mark only for what was really done. A task that was
// stopped is over; one that somebody took over only waited.
function of(kind, over) {
    return { step: "check", confirmed: "person", declined: "close", unanswered: "question", refused: "shield", problem: "warning",
             stopped: over ? "stop" : "pause" }[kind] || "pointer";
}
