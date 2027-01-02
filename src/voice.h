#pragma once

#include <QByteArray>
#include <QObject>
#include <QString>
#include <QVariantList>
#include <QVariantMap>
#include <functional>

#include "hearing.h"
#include "microphone.h"

// What the user says. The microphone is open between start() and finish() or
// cancel(), and never otherwise. What sounds like speech is cut out of it, and
// turned into text on this PC: by Voxtype, or by what Omarchy has of its own for
// that. An AI that hears gets the sound itself as well, and goes by that.
class Voice : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool available READ available NOTIFY availableChanged)
    Q_PROPERTY(bool listening READ listening NOTIFY listeningChanged)
    // Somebody is talking right now.
    Q_PROPERTY(bool speaking READ speaking NOTIFY speakingChanged)
    // How loud it is, 0 to 1, for showing that it hears something.
    Q_PROPERTY(qreal level READ level NOTIFY levelChanged)
    // Why it hears nothing although it listens: "taken" while another app
    // records, "muted" when the microphone gives no sound at all, "gone" when
    // there is none to open and it keeps trying, or empty.
    Q_PROPERTY(QString obstacle READ obstacle NOTIFY obstacleChanged)
    // About the model of setModel(): "here", "missing", "fetching", or empty when there is
    // none or nobody knows yet. And why it couldn't be fetched, for the user.
    Q_PROPERTY(QString modelState READ modelState NOTIFY modelChanged)
    Q_PROPERTY(QString modelTrouble READ modelTrouble NOTIFY modelChanged)
    // What turns speech into text as things are now: "voxtype", "parakeet" (by Voxtype),
    // "omarchy", or empty when nothing does.
    Q_PROPERTY(QString recognizer READ recognizer NOTIFY modelChanged)
    // Whether there is one at all, also when it doesn't know the chosen language.
    Q_PROPERTY(bool hasRecognizer READ hasRecognizer NOTIFY modelChanged)

public:
    enum Mode {
        Held, // One thing is said, from start() to finish().
        Always, // Everything that is said, one after the other, until cancel().
    };
    // A silence after which they turned out to go on. In milliseconds after the last word
    // before it.
    struct Pause {
        int lasted = 0;
        int written = -1; // When the text until there was known, or -1 when it wasn't yet.
        int patience = 0; // How long it would have waited, going by that text.
    };
    struct Said {
        QString text; // Empty when only the sound is there.
        QByteArray sound; // As a WAV file.
        qint64 began = 0; // In milliseconds, as in now().
        // Nothing else could be heard on this PC in the meantime, so it was
        // somebody in the room and not a video.
        bool alone = true;
        // The AI wasn't to get the sound when this was said, and so it never does.
        bool staysHere = false;
        // Which of all they said this is: what they said so far has the same as all of it.
        int turn = 0;
        qint64 ended = 0; // The last word, as in now().
        // As in Pause, of the silence at the end, and those before it. Only with Always.
        int written = -1, patience = 0;
        QList<Pause> pauses = {};
        // Of what they said so far: they are silent, so this may be all of it.
        bool quiet = false;
    };
    // The chance, 0 to 1, that these 10 ms are speech; samples as Microphone has them.
    using Detector = std::function<float(const qint16 *samples)>;
    static constexpr int frame = Microphone::rate / 100;

    explicit Voice(Microphone *microphone, const QString &transcriber = {}, const Detector &detector = {}, QObject *parent = nullptr);
    ~Voice() override;

    bool available() const;
    // What is missing, for the user: which program, and how to get it.
    QString missing() const;
    // How to get one that knows this language, or any when it is empty: {name, command, note}, and
    // the other one also a problem: why what there is won't do.
    // Omarchy has one of its own after 4.6, and had Voxtype until then.
    static QVariantMap advice(const QString &language);
    Q_INVOKABLE QVariantMap advice() const;
    QString recognizer() const;
    bool hasRecognizer() const;
    Q_INVOKABLE bool hasVoxtype() const;
    // Looks again at what there is: the user may have installed something.
    // Mended: what didn't work may do so now, for they ask for it themselves.
    Q_INVOKABLE void lookAgain(bool mended = false);
    // Where that of Omarchy is, which program runs it when it isn't this one, and whether a
    // command is there. Something else only in tests.
    static Hearing::Files omarchys;
    static QString omarchysProgram;
    static std::function<bool(const QString &command)> hasCommand;
    // What is spoken, as a code such as "nl". Knowing it beats guessing it from
    // a few words; empty leaves it to the user's own Voxtype settings.
    void setLanguage(const QString &code);
    // What was spoken last, as far as anybody can tell. A few words are too short
    // to hear the language of: "ja, doe maar" was written down as "yeah, do more".
    // Only counts when Voxtype guesses from every language, or from a few with this
    // one among them. Of those few English needs no telling.
    void expectLanguage(const QString &code);
    QString expectedLanguage() const;
    // Which of the models() writes it down, or empty for the one that the user has Voxtype use
    // for everything. As long as this one isn't on this PC, that one does it as well.
    void setModel(const QString &name);
    QString modelState() const;
    QString modelTrouble() const;
    // Has Voxtype download it, which leaves the user's own choice there alone.
    Q_INVOKABLE void fetchModel();
    // To choose from: {id, name, size, note}.
    Q_INVOKABLE static QVariantList models();
    // Names they may well say now, such as that of an open app: Voxtype's small
    // models write those down as ordinary words. A few, for with many of them it
    // makes words out of noise.
    void setNames(const std::function<QStringList()> &names);
    // Has something short written down once more, for when a few words are awaited and it
    // was none of them: in this language, or without one as Voxtype would, by itself and
    // with those words in mind. The second makes them out more often, and also out of what
    // only resembles them, so that is no more than a guess. Both are empty when it can't be
    // done. Nothing comes of it once the asker is gone.
    void hearAgain(const QByteArray &sound, const QString &language, const QStringList &words, QObject *asker,
                   const std::function<void(const QString &plain, const QString &guess)> &then);
    // A few words, too short to tell what language they are in.
    static bool isShort(const QByteArray &sound);
    // To choose from: {id, name, note}, the note being what its speakers call it.
    Q_INVOKABLE static QVariantList languages();
    // The AI takes the sound, so it also goes without anything that writes it down.
    void setSoundWillDo(bool will);
    // Voxtype is there or the other one, so that Said has a text.
    bool writes() const;
    Q_INVOKABLE bool canWrite() const { return writes(); }
    // How long a silence, in milliseconds, means that the user is done, going by
    // what they said until then.
    void setPatience(const std::function<int(const QString &text)> &patience);
    // The same for who only knows it a moment later: what they said until now is this, and
    // it is all of it.
    void hurry(const QString &text, int patience);

    // What was said so far, while they may still be in the middle of it: at a short pause,
    // and now and then without one. The sound isn't with it, and all of it comes in heard()
    // once they are done, where the words may have come out differently. Returns whether
    // more of the same is worth hearing this way. Only with a Voxtype that is quick enough.
    // Busy: nothing can begin right now, so it isn't worth a look until that is over.
    void setMeanwhile(const std::function<bool(const Said &soFar)> &meanwhile, const std::function<bool()> &busy = {});

    // Asked each time before it opens a microphone again that it had lost.
    void setMayOpen(const std::function<bool()> &mayOpen);
    // The graphics card may have room again: another AI, or none on this PC any more.
    void tryCardAgain();
    // For the debug log, when it isn't the usual way: how it is written down, and why.
    QString way() const;
    // Where a graphics card shows up that a program has open. Something else only in tests.
    static QStringList cards;
    // The sound of the speakers is being taken out of what it hears.
    bool withoutEcho() const;

    bool listening() const { return m_listening; }
    bool speaking() const { return m_speaking; }
    qreal level() const { return m_level; }
    QString obstacle() const { return m_obstacle; }
    static qint64 now();

    // It goes on when this comes after something that only interrupted it: what
    // it waits for then is what it waited for before.
    void start(Mode mode = Held, bool goesOn = false);
    // Closes the microphone; what was said so far still ends in heard(), or failed().
    void finish();
    void cancel();
    // What was said until now is for nobody any more. It goes on listening, also to
    // what is being said at this moment.
    void forgetSaid();

signals:
    void availableChanged();
    void listeningChanged();
    void speakingChanged();
    void levelChanged();
    void obstacleChanged();
    void modelChanged();
    void heard(const Voice::Said &said);
    // After Held also when there was nothing but silence. With Always it means
    // that listening is over.
    void failed(const QString &message);

private:
    struct Private;
    QString howToGetIt() const;
    Private *d = nullptr;
    bool m_listening = false, m_speaking = false;
    qreal m_level = 0;
    QString m_obstacle;
};
