#include <QtTest>
#include <QApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTimer>
#include "fakes.h"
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

    // Measurement, not a pass/fail check: GUI thread cost of the widget, hidden and shown,
    // with the sensor back end taking 3 s to start (as LibreHardwareMonitor does at boot).
    void guiThreadCost()
    {
        fake::lhwm.initDelayMs = 3000;
        for (int i = 2; i <= 6; ++i)   // 7 Super I/O headers in all, as on an NCT6799D
            fake::lhwm.channels.append({ QStringLiteral("/lpc/nct6799d/0/control/%1").arg(i),
                                         QStringLiteral("/lpc/nct6799d/0/fan/%1").arg(i),
                                         QStringLiteral("Fan #%1").arg(i), QStringLiteral("Nuvoton NCT6799D") });
        GuiGapProbe probe;

        QElapsedTimer t; t.start();
        auto* w = new PumpWidget;
        const qint64 ctorMs = t.elapsed();

        probe.start();
        runFor(5000);                       // hidden: LHM start + 2 worker ticks
        const qint64 hiddenGap = probe.stop();

        t.restart();
        w->resize(1100, 800);
        w->show();
        QVERIFY(QTest::qWaitForWindowExposed(w));
        const qint64 showMs = t.elapsed();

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

QTEST_MAIN(TestPumpWidget)
#include "tst_pumpwidget.moc"
