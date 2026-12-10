#pragma once
#include <QApplication>
#include <QElapsedTimer>
#include <QEvent>
#include <QHash>
#include <QMetaEnum>
#include <QThread>
#include <QVector>
#include <algorithm>

// Measurement only: GUI thread time spent handling each (receiver class, event type),
// exclusive of the events sent from inside it (a parent's paint does not count its children's).
class ProfilingApplication : public QApplication {
public:
    using QApplication::QApplication;

    void begin() { m_ms.clear(); m_stack.clear(); m_on = true; }
    void end() { m_on = false; }

    double totalMs() const
    {
        double t = 0;
        for (double v : m_ms) t += v;
        return t;
    }
    QByteArray top(int n) const
    {
        QVector<QPair<double, QString>> v;
        for (auto it = m_ms.cbegin(); it != m_ms.cend(); ++it) v.append({ it.value(), it.key() });
        std::sort(v.begin(), v.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
        QByteArray out;
        for (int i = 0; i < std::min(n, int(v.size())); ++i)
            out += QByteArray::number(v[i].first, 'f', 1) + " ms  " + v[i].second.toLatin1() + '\n';
        return out;
    }

    bool notify(QObject* receiver, QEvent* e) override
    {
        if (!m_on || QThread::currentThread() != thread())
            return QApplication::notify(receiver, e);
        const QString key = QString::fromLatin1(receiver->metaObject()->className()) + QLatin1Char(' ')
                          + QString::fromLatin1(QMetaEnum::fromType<QEvent::Type>().valueToKey(e->type()));
        m_stack.append(0.0);
        QElapsedTimer t;
        t.start();
        const bool r = QApplication::notify(receiver, e);
        const double total = t.nsecsElapsed() / 1e6;
        const double nested = m_stack.takeLast();
        m_ms[key] += total - nested;
        if (!m_stack.isEmpty()) m_stack.last() += total;
        return r;
    }

private:
    bool                   m_on = false;
    QHash<QString, double> m_ms;
    QVector<double>        m_stack;
};

inline ProfilingApplication* profiler() { return static_cast<ProfilingApplication*>(qApp); }

#define PROFILED_TEST_MAIN(TestObject)                    \
    int main(int argc, char** argv)                       \
    {                                                     \
        ProfilingApplication app(argc, argv);             \
        app.setAttribute(Qt::AA_Use96Dpi, true);          \
        TestObject tc;                                    \
        QTEST_SET_MAIN_SOURCE_PATH                        \
        return QTest::qExec(&tc, argc, argv);             \
    }
