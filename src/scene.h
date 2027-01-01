#pragma once

#include <QColor>
#include <QImage>
#include <QJsonObject>
#include <QList>
#include <QPointF>
#include <QStringList>
#include <QVector3D>

// Something in three dimensions that is drawn over the desktop, such as an engine to
// explain. It is made of simple parts, and it turns. Omargo draws it by itself, so it
// needs no 3D library and looks the same on every graphics card.
class Scene {
public:
    struct Point {
        QVector3D at, normal;
    };
    struct Part {
        QColor color;
        QString label;
        bool glass = false; // What is inside it is seen through it.
        bool spins = false;
        QVector3D center, axis; // What it spins about.
        QList<Point> points;
        QList<quint32> corners; // Three for each triangle.
    };
    // How it is looked at, in degrees: from which side, from how high, and how far what
    // spins has come.
    struct View {
        double side = 0, height = 20, spun = 0;
    };

    // What the AI wrote. An empty one with the error says what is wrong with it.
    static Scene read(const QJsonObject &model, QString *error);

    bool isEmpty() const { return m_parts.isEmpty(); }
    const QList<Part> &parts() const { return m_parts; }
    QString title() const { return m_title; }
    // All the way round, or only to and fro so that it stays clear what is what.
    bool turnsRound() const { return m_turnsRound; }
    View rest() const { return m_rest; }
    qsizetype triangles() const;
    QStringList labels() const;

    // It fits in the size whichever way it turns. Transparent around it.
    QImage picture(const QSize &size, const View &view) const;
    // Where what the labels are about is in that picture, in the order of labels().
    QList<QPointF> places(const QSize &size, const View &view) const;

    // The names of the colors that parts can have, for the AI.
    static QStringList colors();
    // "1, 2.5 -3" or [1, 2.5, -3]: the AI writes one as easily as the other.
    static QList<double> numbers(const QJsonValue &value);
    static constexpr int mostParts = 60, mostCopies = 90;
    static constexpr double swings = 32; // Degrees to each side.

private:
    struct Camera {
        double sideSin, sideCos, heightSin, heightCos, scale, away;
        QPointF middle;
    };
    Camera camera(const QSize &size, const View &view) const;
    void measure();
    void findLabels();

    QList<Part> m_parts;
    QList<QVector3D> m_labelled; // What each label points at.
    QString m_title;
    QVector3D m_center;
    double m_radius = 1;
    QRectF m_reach; // What it takes up for a scale of 1, whichever way it turns.
    bool m_turnsRound = false;
    View m_rest;
};
