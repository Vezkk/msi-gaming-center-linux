#include <QSignalSpy>
#include <QTest>

#include "../fancurvewidget.h"
#include "../toggleswitch.h"
#include "../../sudohelper.h"

class TestGui : public QObject {
    Q_OBJECT

private slots:
    // --- ToggleSwitch Tests ---
    void testToggleSwitchDefaults() {
        ToggleSwitch sw;
        QVERIFY(sw.isCheckable());
        QVERIFY(!sw.isChecked());
        QCOMPARE(sw.sizeHint(), QSize(40, 20));
    }

    void testToggleSwitchSignals() {
        ToggleSwitch sw;
        QSignalSpy spy(&sw, &QAbstractButton::toggled);
        QVERIFY(spy.isValid());

        sw.setChecked(true);
        QCOMPARE(spy.count(), 1);
        QCOMPARE(spy.takeFirst().at(0).toBool(), true);

        sw.setChecked(false);
        QCOMPARE(spy.count(), 1);
        QCOMPARE(spy.takeFirst().at(0).toBool(), false);

        // Blocking signals
        bool blocked = sw.blockSignals(true);
        sw.setChecked(true);
        QCOMPARE(spy.count(), 0);
        sw.blockSignals(blocked);
    }

    // --- FanCurveWidget Tests ---
    void testFanCurveDefaults() {
        FanCurveWidget w;
        const auto &pts = w.points();
        QVERIFY(!pts.isEmpty());
        // Verify points are monotonically non-decreasing in temp and duty
        for (int i = 1; i < pts.size(); ++i) {
            QVERIFY(pts[i].temp >= pts[i - 1].temp);
            QVERIFY(pts[i].temp >= 0 && pts[i].temp <= 100);
            QVERIFY(pts[i].duty >= 0 && pts[i].duty <= 100);
        }
    }

    void testFanCurvePresets() {
        FanCurveWidget w;

        // Full speed preset
        w.setPresetFullSpeed();
        for (const auto &pt : w.points()) {
            QCOMPARE(pt.duty, 100);
        }

        // Silent preset
        w.setPresetSilent();
        const auto silentPts = w.points();
        QVERIFY(!silentPts.isEmpty());
        QVERIFY(silentPts.first().duty <= 30);

        // Performance preset
        w.setPresetPerformance();
        const auto perfPts = w.points();
        QVERIFY(!perfPts.isEmpty());
        QVERIFY(perfPts.first().duty >= silentPts.first().duty);

        // Balanced preset
        w.setPresetBalanced();
        QVERIFY(!w.points().isEmpty());

        // OEM presets
        w.setPresetOemGaming();
        QVERIFY(!w.points().isEmpty());
        w.setPresetOemSilent();
        QVERIFY(!w.points().isEmpty());
    }

    void testFanCurveInterpolation() {
        FanCurveWidget w;
        QVector<CurvePoint> testPoints = {
            {20, 10},
            {40, 30},
            {60, 50},
            {80, 80},
            {100, 100}
        };
        w.setPoints(testPoints);

        // Boundary clamping
        QCOMPARE(w.dutyForTemp(10), 10);
        QCOMPARE(w.dutyForTemp(110), 100);

        // Exact points
        QCOMPARE(w.dutyForTemp(20), 10);
        QCOMPARE(w.dutyForTemp(40), 30);
        QCOMPARE(w.dutyForTemp(60), 50);

        // Linear interpolation midpoints
        QCOMPARE(w.dutyForTemp(30), 20); // (10 + 30) / 2
        QCOMPARE(w.dutyForTemp(50), 40); // (30 + 50) / 2
        QCOMPARE(w.dutyForTemp(70), 65); // (50 + 80) / 2
    }

    void testPointsStringRoundtrip() {
        FanCurveWidget w;
        QString original = QStringLiteral("20:10,40:30,60:50,80:80,100:100");
        QVERIFY(w.fromPointsString(original));
        QCOMPARE(w.toPointsString(), original);

        // Invalid string rejection
        QVERIFY(!w.fromPointsString(QStringLiteral("invalid:string")));
        QVERIFY(!w.fromPointsString(QStringLiteral("")));
    }

    void testJsonRoundtrip() {
        FanCurveWidget w;
        w.setPresetBalanced();
        QByteArray json = w.toJson();
        QVERIFY(!json.isEmpty());

        FanCurveWidget w2;
        w2.setPresetFullSpeed();
        QVERIFY(w2.fromJson(json));
        QCOMPARE(w2.toPointsString(), w.toPointsString());

        // Invalid JSON rejection
        QVERIFY(!w2.fromJson(QByteArray("not a valid json")));
    }

    void testAddAndRemovePoints() {
        FanCurveWidget w;
        QVector<CurvePoint> testPoints = {
            {30, 20},
            {70, 70}
        };
        w.setPoints(testPoints);
        QCOMPARE(w.points().size(), 2);

        // Add a point in between
        w.addPointAt(50, 45);
        QCOMPARE(w.points().size(), 3);
        QCOMPARE(w.points().at(1).temp, 50);
        QCOMPARE(w.points().at(1).duty, 45);

        // Remove point near 50
        w.removePointNear(50);
        QCOMPARE(w.points().size(), 2);
        QCOMPARE(w.points().at(0).temp, 30);
        QCOMPARE(w.points().at(1).temp, 70);
    }

    // --- SudoHelper Tests ---
    void testNormalizeLedRgb() {
        QCOMPARE(msigcNormalizeLedRgb(QStringLiteral("#112233")), QStringLiteral("#112233"));
        QCOMPARE(msigcNormalizeLedRgb(QStringLiteral("112233")), QStringLiteral("#112233"));
        QCOMPARE(msigcNormalizeLedRgb(QStringLiteral("#AABBCC")), QStringLiteral("#aabbcc"));
        QCOMPARE(msigcNormalizeLedRgb(QStringLiteral("AABBCC")), QStringLiteral("#aabbcc"));
        QCOMPARE(msigcNormalizeLedRgb(QStringLiteral("  #ff00ff  ")), QStringLiteral("#ff00ff"));

        // Invalid hex
        QVERIFY(msigcNormalizeLedRgb(QStringLiteral("")).isEmpty());
        QVERIFY(msigcNormalizeLedRgb(QStringLiteral("#123")).isEmpty());
        QVERIFY(msigcNormalizeLedRgb(QStringLiteral("#GGGGGG")).isEmpty());
        QVERIFY(msigcNormalizeLedRgb(QStringLiteral("1234567")).isEmpty());
    }

    void testSharedLedSettingsRoundtrip() {
        const QString origRgb = msigcLedLastRgb();
        const int origMode = msigcLedLastMode();
        const bool origRgbOn = msigcLedRgbOn();
        const bool origHddOn = msigcLedHddOn();

        msigcSetLedLast(QStringLiteral("#334455"), 2);
        QCOMPARE(msigcLedLastRgb(), QStringLiteral("#334455"));
        QCOMPARE(msigcLedLastMode(), 2);

        msigcSetLedRgbOn(false);
        QVERIFY(!msigcLedRgbOn(true));
        msigcSetLedRgbOn(true);
        QVERIFY(msigcLedRgbOn(false));

        msigcSetLedHddOn(false);
        QVERIFY(!msigcLedHddOn(true));
        msigcSetLedHddOn(true);
        QVERIFY(msigcLedHddOn(false));

        // Restore original
        msigcSetLedLast(origRgb, origMode);
        msigcSetLedRgbOn(origRgbOn);
        msigcSetLedHddOn(origHddOn);
    }
};

QTEST_MAIN(TestGui)
#include "tst_gui.moc"
