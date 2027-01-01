#pragma once

#include <QElapsedTimer>
#include <QObject>
#include <QRegularExpression>
#include <QSet>
#include <QStringList>
#include <QTimer>

// A whole session in the order it happened, to find out afterwards what went
// wrong: what the user asked and did, what the AI wanted, what came of it, and
// why something didn't. Off unless the user turns it on. Each session is a text
// file of its own in ~/.local/state/omargo/debug, for them to read, and to share
// if they want to: nothing here sends it anywhere.
//
// Never in it: pictures, what was typed, what is in a field, what was said to
// somebody else, and which app is private, as far as Omargo can tell. What looks
// like a secret in the rest is taken out.
class DebugLog : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool on READ isOn NOTIFY changed)
    // The newest file, also when it is off by now. Empty when there is none.
    Q_PROPERTY(QString path READ path NOTIFY changed)
    // The same with ~ for the home folder.
    Q_PROPERTY(QString place READ place NOTIFY changed)
    // How often something was marked as wrong in this session.
    Q_PROPERTY(int marked READ marked NOTIFY markedChanged)
    // Why it can't be written, or empty.
    Q_PROPERTY(QString problem READ problem NOTIFY changed)

public:
    enum Who { You, Omargo, Ai };
    static constexpr int keptFiles = 10;

    // Most: how large one file gets before it goes on in the next.
    explicit DebugLog(const QString &folder = {}, qint64 most = 4 * 1024 * 1024, QObject *parent = nullptr);
    ~DebugLog() override;

    bool isOn() const { return m_on; }
    QString path() const { return m_path; }
    QString place() const;
    int marked() const { return m_marked; }
    QString problem() const { return m_problem; }

    // About: how Omargo is set up, for the top of the file.
    void set(bool on, const QStringList &about = {});
    // %1 and so on in the text stand for the words that come from elsewhere. Those
    // go in without anything private; the text itself has to be free of that.
    void add(Who who, const QString &text, const QStringList &words = {});
    // Something that was done or tried, which is what a mark points back at.
    void addStep(const QString &text, const QStringList &words = {});
    void addRequest(const QString &text, const QStringList &words = {});
    // From now on this doesn't come up in it, whoever quotes it: what was typed,
    // or stands in a field.
    void keepOut(const QString &text);
    // What these are called doesn't come up in it either.
    void neverName(const QStringList &apps);

    // The user says that something went wrong. Words: how they put it, or empty
    // when they pressed the button. Asked: the last request was only to mark it, so
    // it is about what was going on before that.
    Q_INVOKABLE void mark(const QString &words = {}, bool asked = false);
    // Takes away every file.
    Q_INVOKABLE void clear();

    // The words with which somebody says that it isn't right: "that's not right",
    // "dat klopt niet". Only those, not what comes after them. Empty when it is
    // about something else.
    static QString complaint(const QString &said);
    // Without what looks like a password, a key, an address or a number of
    // somebody, and without the name of the user and their folder.
    static QString withoutSecrets(const QString &text);

signals:
    void changed();
    void markedChanged();

private:
    struct Entry {
        int number = 0;
        qint64 at = 0;
        QString time, text;
    };
    Entry write(Who who, const QString &text, const QStringList &words);
    QString cleaned(const QString &words) const;
    QString withoutParts(const QString &text) const;
    void open(const QStringList &top);
    void close(const QString &why);
    void put(const QString &lines);
    QTimer m_toDisk; // Until what was written goes there.
    QStringList files() const;

    QString m_folder, m_path, m_problem, m_day;
    qint64 m_most, m_size = 0;
    bool m_on = false;
    int m_number = 0, m_marked = 0;
    QElapsedTimer m_since;
    Entry m_step, m_request, m_answer;
    struct {
        Entry step, request, answer;
    } m_earlier; // As they were before the last request.
    QStringList m_about, m_keptOut, m_unnamed;
    QRegularExpression m_unnamedPattern;
    // Every few words in a row of what is kept out, for who quotes only a part. The
    // older ones go when there are very many.
    QSet<size_t> m_runs, m_olderRuns;
};
