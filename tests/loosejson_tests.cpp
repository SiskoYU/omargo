#include <QJsonDocument>
#include <QTest>

#include "loosejson.h"
#include "tools.h"

class LooseJsonTests : public QObject {
    Q_OBJECT

    static QJsonObject parameters() {
        for (const QJsonValue &tool : Tools::definitions(Units::Normalized, false))
            if (tool["name"].toString() == "act")
                return tool["parameters"].toObject();
        return {};
    }

private slots:
    void readsWhatWasMeant_data() {
        QTest::addColumn<QByteArray>("written");
        QTest::addColumn<QByteArray>("meant");
        // moc trips over a raw string with a quote in it: ' is a quote here, and ` one within text.
        const auto quoted = [](QByteArray written) { return written.replace('`', "\\\"").replace('\'', '"'); };
        const auto row = [&](const char *name, const QByteArray &written, const QByteArray &meant) { QTest::newRow(name) << quoted(written) << quoted(meant); };
        const QByteArray open = "[{'do':'open','text':'YouTube'}]", click = "[{'do':'click','element':6}]", two = "[{'do':'click','element':6},{'do':'type','text':'a, b: [c]'}]";
        row("right", open, open);
        row("as text", '\'' + QByteArray(two).replace('\'', '`') + '\'', two);
        row("one without a list", "{'do':'click','element':6}", click);
        // The first three came from Qwen 3.5 4B.
        row("a word and fields", "'[`open`, `text`: `YouTube`]'", open);
        row("a word and an object", "['click',{'element':6}]", click);
        row("names and values in a row", "'[`click`, `element`, 6], [`type`, `text`, `a, b: [c]`]'", two);
        row("several in one", "'[`click`, `element`: 6, `type`, `text`: `a, b: [c]`]'", two);
        row("several words and objects", "['click',{'element':6},'type',{'text':'a, b: [c]'}]", two);
        row("the wrong bracket", "'[{`do`: `open`, `text`: `YouTube`]]'", open);
        row("without the list around it", "'{`do`:`click`,`element`:6},{`do`:`type`,`text`:`a, b: [c]`}'", two);
        row("a kind as the text", "'[`type`, `text`: `open`]'", "[{'do':'type','text':'open'}]");
        // Half of it isn't what was meant, and neither is a guess.
        for (const char *written : {"'[`type`, `text`: `rm -r'", "'[`type`, `text`: `rm`'", "'[{`do`: `type`, `text`: `a`'", "'[`open`, `YouTube`]'", "'[`text`: `YouTube`]'", "'[`click`, `element`: 6, `element`: 7]'",
                                    "'[`click`, `where`: 6]'", "'[`click`, `element`: ]'", "'[`dance`, `element`: 6]'", "'open YouTube'", "'[click element 6]'", "''", "'[]'", "[]", "[6]", "[{'element':6},'click']",
                                    "'[`click`, `element`: 6]] and more'", "'[`type`, `element`: 07, `text`: `Ada`]'", "'[`click`, `element`: 6, `target`: `\\\\u12`]'", "7", "null"})
            row(written, written, written);
    }
    void readsWhatWasMeant() {
        QFETCH(QByteArray, written);
        QFETCH(QByteArray, meant);
        const auto value = [](const QByteArray &json) { return QJsonDocument::fromJson('[' + json + ']').array().at(0); };
        QVERIFY(!value(written).isUndefined());
        const QJsonObject arguments = LooseJson::asMeant({{"steps", value(written)}, {"note", "[open]"}}, parameters());
        QCOMPARE(arguments.value("steps"), value(meant));
        QCOMPARE(arguments.value("note").toString(), QString("[open]"));
    }
};

QTEST_GUILESS_MAIN(LooseJsonTests)
#include "loosejson_tests.moc"
