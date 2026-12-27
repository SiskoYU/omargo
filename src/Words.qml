import QtQuick

// Text as most of it is here. It is never taken for markup, since much of it
// comes from an AI or from other programs; and it starts where the language
// starts its lines, even when its first word is a name in other letters.
Text {
    textFormat: Text.PlainText
    horizontalAlignment: Text.AlignLeft
    wrapMode: Text.Wrap
    elide: Text.ElideRight
    color: Look.text
    font.pixelSize: Look.body
}
