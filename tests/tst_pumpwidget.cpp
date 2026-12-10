#include <QtTest>
#include <QApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTimer>
#include <QtWidgets>
#include <windows.h>
#include <intrin.h>
#include "fakes.h"
#include "event_profiler.h"
#include "ui/PumpWidget.h"

using namespace NZXTKrakenPump;

namespace {

// Longest gap between two ticks of a 5 ms timer on the GUI thread: any work done
// on that thread (by the widget or by slots it receives) shows up in this gap.
class GuiGapProbe {
public:
    GuiGapProbe()
    {
        m_timer.setTimerType(Qt::PreciseTimer);
        m_timer.setInterval(5);
        QObject::connect(&m_timer, &QTimer::timeout, [this] {
            const qint64 now = m_clock.elapsed();
            m_maxGap = std::max(m_maxGap, now - m_last);
            m_last = now;
        });
    }
    void start() { m_clock.start(); m_last = 0; m_maxGap = 0; m_timer.start(); }
    qint64 stop() { m_timer.stop(); return m_maxGap; }
private:
    QTimer        m_timer;
    QElapsedTimer m_clock;
    qint64        m_last = 0, m_maxGap = 0;
};

void runFor(int ms)
{
    QElapsedTimer t; t.start();
    while (t.elapsed() < ms) QTest::qWait(10);
}

// OpenRGB's own window is up before a plugin tab is shown: fonts, style and native
// windowing are already initialised there, so do it here before measuring.
void warmUpQt()
{
    QWidget warm;
    auto* l = new QVBoxLayout(&warm);
    auto* cb = new QComboBox; cb->addItems({ QStringLiteral("a"), QStringLiteral("b") });
    l->addWidget(cb); l->addWidget(new QLabel(QStringLiteral("x"))); l->addWidget(new QPushButton(QStringLiteral("y")));
    l->addWidget(new QLineEdit); l->addWidget(new QSpinBox); l->addWidget(new QSlider); l->addWidget(new QCheckBox);
    warm.show();
    if (!QTest::qWaitForWindowExposed(&warm))
        qWarning("warm-up window not exposed");
}

// CPU time (all threads, user + kernel) used by this process so far, in ms: cycles
// (QueryProcessCycleTime) converted with the time-stamp counter rate measured once.
double processCpuMs()
{
    static const double tscPerMs = [] {
        QElapsedTimer t; t.start();
        const unsigned long long c0 = __rdtsc();
        while (t.elapsed() < 200) {}
        return double(__rdtsc() - c0) / (t.nsecsElapsed() / 1e6);
    }();
    ULONG64 cycles = 0;
    QueryProcessCycleTime(GetCurrentProcess(), &cycles);
    return double(cycles) / tscPerMs;
}

void addSuperIoFans()   // 7 Super I/O headers in all, as on an NCT6799D
{
    for (int i = 2; i <= 6; ++i)
        fake::lhwm.channels.append({ QStringLiteral("/lpc/nct6799d/0/control/%1").arg(i),
                                     QStringLiteral("/lpc/nct6799d/0/fan/%1").arg(i),
                                     QStringLiteral("Fan #%1").arg(i), QStringLiteral("Nuvoton NCT6799D") });
}

} // namespace

class TestPumpWidget : public QObject {
    Q_OBJECT

    QString m_cfgDir;

    QJsonObject savedFans() const
    {
        QFile f(m_cfgDir + QStringLiteral("/OpenRGB/NZXTKrakenPump/settings.json"));
        if (!f.open(QIODevice::ReadOnly)) return {};
        return QJsonDocument::fromJson(f.readAll()).object()
               .value(QStringLiteral("fans")).toObject();
    }

private slots:
    void initTestCase()
    {
        // Config written by the widget goes under this folder, never to the real %APPDATA%.
        m_cfgDir = QCoreApplication::applicationDirPath() + QStringLiteral("/tst_pumpwidget_appdata");
        qputenv("APPDATA", QDir::toNativeSeparators(m_cfgDir).toLocal8Bit());
    }

    void init()
    {
        QDir(m_cfgDir).removeRecursively();
        fake::reset();
        fake::dev.pid      = 0x3012;
        fake::dev.readings = { 30.f, 2000, 60, 1200, 50 };
        fake::lhwm.channels = {
            { QStringLiteral("/lpc/nct6799d/0/control/1"), QStringLiteral("/lpc/nct6799d/0/fan/1"),
              QStringLiteral("CPU Fan"), QStringLiteral("Nuvoton NCT6799D") },
            { QStringLiteral("adlx/0/control"), QStringLiteral("adlx/0/fan"),
              QStringLiteral("GPU Fan"), QStringLiteral("AMD Radeon RX 9070 XT") },
        };
        fake::lhwm.tempIds   = { QStringLiteral("/amdcpu/0/temperature/2"),
                                 QStringLiteral("/gpu-amd/0/temperature/0") };
        fake::lhwm.tempNames = { QStringLiteral("CPU Average"), QStringLiteral("GPU Average") };
        fake::lhwm.values[QStringLiteral("/amdcpu/0/temperature/2")]  = 40.f;
        fake::lhwm.values[QStringLiteral("/gpu-amd/0/temperature/0")] = 70.f;
    }

    // Documented default (README / v1.0.8): a GPU fan without saved settings follows "GPU Average".
    void gpuFanDefaultsToGpuAverage()
    {
        {
            PumpWidget w;
            QTRY_VERIFY_WITH_TIMEOUT(std::any_of(fake::lhwm.setDutyCalls.cbegin(),
                                                 fake::lhwm.setDutyCalls.cend(),
                                                 [](const QPair<QString, int>& c) {
                                                     return c.first == QLatin1String("adlx/0/control"); }),
                                     5000);
        }   // destructor saves the configuration
        const QJsonObject fans = savedFans();
        QVERIFY(fans.contains(QStringLiteral("adlx/0/control")));
        QCOMPARE(fans.value(QStringLiteral("adlx/0/control")).toObject()
                     .value(QStringLiteral("source")).toString(),
                 QStringLiteral("GPU Average"));
        QCOMPARE(fans.value(QStringLiteral("/lpc/nct6799d/0/control/1")).toObject()
                     .value(QStringLiteral("source")).toString(),
                 QStringLiteral("CPU Average"));
    }

    // settings.json can be edited by hand: a custom curve whose points are out of order
    // must still be applied as a curve over temperature (85 °C here: 30 % at 50 °C, 100 % at 90 °C).
    void unsortedCurveFromFileIsAppliedInTemperatureOrder()
    {
        fake::lhwm.values[QStringLiteral("/amdcpu/0/temperature/2")] = 85.f;
        QDir().mkpath(m_cfgDir + QStringLiteral("/OpenRGB/NZXTKrakenPump"));
        QFile f(m_cfgDir + QStringLiteral("/OpenRGB/NZXTKrakenPump/settings.json"));
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write(R"({"v":3,"fans":{"/lpc/nct6799d/0/control/1":{"mode":3,"source":"CPU Average",
                  "rise":100,"fall":100,"zero":0,"fixed":50,"curve":[[30,20],[90,100],[50,30]]}}})");
        f.close();

        PumpWidget w;
        const auto firstDuty = [] {
            for (const auto& c : fake::lhwm.setDutyCalls)
                if (c.first == QLatin1String("/lpc/nct6799d/0/control/1")) return c.second;
            return -1;
        };
        QTRY_VERIFY_WITH_TIMEOUT(firstDuty() >= 0, 5000);
        QCOMPARE(firstDuty(), 91);   // 30 + 70 * (85 - 50) / (90 - 50)
    }

    // Measurement (run each row in its own process: the cost is paid once per process): first
    // layout of a label showing a glyph missing from the UI font, like the ✕ of the fan panels.
    void fontCost_data()
    {
        QTest::addColumn<QString>("family");
        QTest::addColumn<bool>("prewarm");
        QTest::newRow("UI font") << QString() << false;
        QTest::newRow("UI font, glyph looked up first on another thread") << QString() << true;
        QTest::newRow("Segoe UI Symbol") << QStringLiteral("font-family:\"Segoe UI Symbol\";") << false;
    }
    void fontCost()
    {
        QFETCH(QString, family);
        QFETCH(bool, prewarm);
        const QString css = QStringLiteral("font-size:12px;");
        QLabel warm(QStringLiteral("warm")); warm.sizeHint();   // UI font already in use
        qint64 otherThreadMs = -1;
        if (prewarm) {   // what PumpWidget now does on its worker thread
            QElapsedTimer o; o.start();
            QThread* th = QThread::create([] { QFontMetrics(QFont()).horizontalAdvance(QChar(0x2715)); });
            th->start(); th->wait(); delete th;
            otherThreadMs = o.elapsed();
        }
        QLabel l(QString(QChar(0x2715)));
        l.setStyleSheet(css + family);
        QElapsedTimer t; t.start();
        l.sizeHint();
        const qint64 guiMs = t.elapsed();
        QLabel ref(l.text());   // what the fan panels show
        ref.setStyleSheet(css);
        l.resize(40, 24); ref.resize(40, 24);
        qInfo("MEASURE glyph U+2715, %s: GUI thread %lld ms, other thread %lld ms, same pixels as the UI font %d",
              qPrintable(QFontInfo(l.font()).family()), guiMs, otherThreadMs,
              int(l.grab().toImage() == ref.grab().toImage()));
    }

    // Measurement, not a pass/fail check: CPU used by the plugin per second (7 Super I/O fans,
    // GPU fan, Kraken), hidden then shown, and the GUI thread's share when shown.
    void cpuCost()
    {
        if (!qEnvironmentVariableIsSet("NZXT_MEASURE_CPU"))
            QSKIP("~25 s measurement: set NZXT_MEASURE_CPU=1 to run it");
        addSuperIoFans();
        warmUpQt();
        double c0 = processCpuMs();
        runFor(5000);
        const double idle = (processCpuMs() - c0) / 5.0;
        auto* w = new PumpWidget;
        runFor(3000);
        c0 = processCpuMs();
        runFor(8000);
        const double hidden = (processCpuMs() - c0) / 8.0;
        w->resize(1100, 800);
        w->show();
        QVERIFY(QTest::qWaitForWindowExposed(w));
        runFor(2000);
        profiler()->begin();
        c0 = processCpuMs();
        runFor(8000);
        const double shown = (processCpuMs() - c0) / 8.0;
        profiler()->end();
        qInfo("MEASURE pump cpu: hidden %.1f ms/s | shown %.1f ms/s, GUI events %.1f ms/s | idle loop %.1f ms/s;"
              " top GUI:\n%s", hidden, shown, profiler()->totalMs() / 8.0, idle, profiler()->top(6).constData());
        delete w;
    }

    // Measurement, not a pass/fail check: GUI thread cost of the widget, hidden and shown,
    // with the sensor back end taking 3 s to start (as LibreHardwareMonitor does at boot).
    void guiThreadCost()
    {
        fake::lhwm.initDelayMs = 3000;
        addSuperIoFans();
        GuiGapProbe probe;

        QElapsedTimer t; t.start();
        auto* w = new PumpWidget;
        const qint64 ctorMs = t.elapsed();

        probe.start();
        runFor(5000);                       // hidden: LHM start + 2 worker ticks
        const qint64 hiddenGap = probe.stop();

        warmUpQt();
        t.restart();
        profiler()->begin();
        QElapsedTimer ph; ph.start();
        w->resize(1100, 800);
        w->ensurePolished();
        const qint64 polishMs = ph.restart();
        if (w->layout()) w->layout()->activate();
        const qint64 layoutMs = ph.restart();
        w->winId();
        const qint64 nativeMs = ph.restart();
        w->show();
        const qint64 showCallMs = ph.restart();
        QVERIFY(QTest::qWaitForWindowExposed(w));
        const qint64 exposeMs = ph.restart();
        const qint64 showMs = t.elapsed();
        profiler()->end();
        qInfo("MEASURE pump first show: polish %lld | layout %lld | native window %lld | show() %lld"
              " | until exposed %lld ms; events %.1f ms, top:\n%s", polishMs, layoutMs, nativeMs, showCallMs,
              exposeMs, profiler()->totalMs(), profiler()->top(8).constData());

        probe.start();
        runFor(3000);
        const qint64 shownGap = probe.stop();

        t.restart();
        delete w;
        const qint64 dtorMs = t.elapsed();

        qInfo("MEASURE pump: ctor %lld ms | hidden max GUI gap %lld ms | first show %lld ms"
              " | shown max GUI gap %lld ms | dtor %lld ms",
              ctorMs, hiddenGap, showMs, shownGap, dtorMs);
    }
};

PROFILED_TEST_MAIN(TestPumpWidget)
#include "tst_pumpwidget.moc"
