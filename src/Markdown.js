.pragma library

// A link in an answer is the model's choice, so only an ordinary web or mail
// address is ever opened.
function canOpen(link) {
    return /^(https?:\/\/|mailto:)/i.test(link);
}
