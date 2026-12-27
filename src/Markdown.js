.pragma library

// Makes an answer fit to show: a picture becomes a link to it, tags show as
// the text they are, and a heading is a bold line, since the panel is small.
// Code is left as it is.
function light(text) {
    let fence = "";
    return text.split("\n").map(line => {
        const mark = line.match(/^ {0,3}(`{3,}|~{3,})(.*)$/);
        if (fence !== "") {
            if (mark && mark[1].startsWith(fence) && mark[2].trim() === "")
                fence = "";
            return line;
        }
        if (mark) {
            fence = mark[1];
            return line;
        }
        const heading = line.match(/^ {0,3}#{1,6}\s+(.*?)\s*#*$/);
        const words = heading && heading[1] !== "" ? "**" + heading[1].replace(/\*\*/g, "") + "**" : line;
        // Every second piece is between backticks.
        return words.split(/(`+[^`]+`+)/).map((piece, i) => i % 2 ? piece
            : piece.replace(/!\[/g, "[").replace(/<(?=[a-zA-Z\/!?])/g, "\\<")).join("");
    }).join("\n");
}

// A link in an answer is the model's choice, so only an ordinary web or mail
// address is ever opened.
function canOpen(link) {
    return /^(https?:\/\/|mailto:)/i.test(link);
}
