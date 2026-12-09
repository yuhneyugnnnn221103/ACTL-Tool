#include "../model/device_store.h"
#include "../proto/trb_monitor_proto.h"
#include "../ui/heatmap.h"
#include <QtTest>

class HeatmapTest : public QObject {
    Q_OBJECT
private slots:
    void heatmapSourceAndHottestPoint()
    {
        model::DeviceStore store(20, 8);
        ui::TrbHeatSource src(&store);
        const auto L = src.layout();
        QCOMPARE(L.cols, 20);
        QCOMPARE(L.rows, 8);
        QCOMPARE(L.subCols, 4);   // 4 TRM
        QCOMPARE(L.subRows, 3);   // TEMP1..3
        double v = 0;
        QVERIFY(!src.value(0, 0, 0, 0, v));   // chưa có dữ liệu

        const int n = proto::trbmon::table().size();
        QList<double> vals(n, 30.0);
        vals[2 * proto::trbmon::kTrmFields + 16 + 1] = 77.5;   // TRM3.TEMP2
        vals[1 * proto::trbmon::kTrmFields + 16 + 3] = 99.0;   // TEMP4: bỏ qua
        store.updateTrb(4, 2, vals, QByteArray(), 1000, model::Status::Ok);
        QVERIFY(src.value(4, 2, 2, 1, v));
        QCOMPARE(v, 77.5);

        ui::HeatmapView view;
        view.setSources({&src});
        ui::HeatPoint hot;
        double lo = 0, hi = 0;
        int cnt = 0;
        QVERIFY(view.scan(&hot, &lo, &hi, &cnt));
        QCOMPARE(cnt, 12);
        QCOMPARE(hot.section, 0);
        QCOMPARE(hot.col, 4);
        QCOMPARE(hot.row, 2);
        QCOMPARE(hot.subCol, 2);
        QCOMPARE(hot.subRow, 1);
        QCOMPARE(hot.value, 77.5);
        QCOMPARE(hi, 77.5);
        QCOMPARE(lo, 30.0);
        QCOMPARE(src.pointName(4, 2, 2, 1), QStringLiteral("MB5 · TRB3 · TRM3 · TEMP2"));
        QVERIFY(ui::heatColor(0).blue() > ui::heatColor(0).red());
        QVERIFY(ui::heatColor(1).red() > ui::heatColor(1).blue());
    }
};

QTEST_MAIN(HeatmapTest)
#include "heatmap_test.moc"
