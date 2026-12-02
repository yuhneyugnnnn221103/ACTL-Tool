// Test phần PSU: bảng trường, khung điều khiển, giám sát (qua Link), cấu hình (qua Link với PSU giả lập).
#include "../core/link.h"
#include "../model/device_store.h"
#include "../model/psu_store.h"
#include "../proto/psu_control_proto.h"
#include "../proto/psu_monitor_proto.h"
#include "../proto/trb_monitor_proto.h"
#include "../core/frame_parser.h"
#include "../services/psu_monitor.h"
#include "../services/trb_monitor.h"
#include "test_support.h"
#include <QSignalSpy>
#include <QtTest>
#include <functional>

using namespace proto;
using testsupport::FakeTransport;
using testsupport::crcOk;

namespace {

QByteArray monitorFrame(int addr, const QList<double> &values)
{
    QByteArray f(psumon::kLength, 0);
    f.replace(2, 2, psumon::cmd());
    f[psumon::kOffAddr] = char(addr);
    psumon::table().encode(values, f);
    core::seal(f, psumon::kCrcStart);
    return f;
}

}

class PsuTest : public QObject {
    Q_OBJECT
private slots:
    void monitorTableLayout()
    {
        const FieldTable &t = psumon::table();
        QCOMPARE(t.size(), psumon::kNumFields);
        int end = psumon::kOffAddr + 1;
        for (int i = 0; i < psumon::kIdxExt0; ++i) { const Field &f = t.fields().at(i); QCOMPARE(f.offset, end); end += f.size; }
        QCOMPARE(psumon::kLength, 310);
        QCOMPARE(end, 5 + 4 * 48 + 24 + 7 + 10);             // hết Trip; vùng mở rộng firmware 24 byte (chỉ dùng 5 trường) nằm sau
        QCOMPARE(t.fields().at(psumon::clusterField(1, psumon::TempFet)).offset, 5 + 48 + 18 + 6 + 20); // cụm 2, dưới 3 ADC + AMC + 10 XDP
        QCOMPARE(t.fields().at(psumon::kIdxSupply0).offset, 5 + 4 * 48);
        QCOMPARE(t.fields().at(psumon::kIdxTrip0).offset, 5 + 4 * 48 + 24 + 7);
        QCOMPARE(psumon::clusterFieldLabel(psumon::TempFet), QStringLiteral("Nhiệt độ FET"));
    }

    void monitorFirmwareExtensionLayout()
    {
        const FieldTable &t = psumon::table();
        auto first = [&](int idx) { return t.fields().at(idx).offset + 1; };    // byte đếm từ 1
        QCOMPARE(first(psumon::kIdxSafeState(0)), 239);                         // cụm 1: +0 safe, +1 EN, +2 trip
        QCOMPARE(first(psumon::kIdxEn(0)), 240);
        QCOMPARE(first(psumon::kIdxTripCount(0)), 241);
        QCOMPARE(first(psumon::kIdxSafeState(3)), 248);                         // cụm 4: +9
        QCOMPARE(first(psumon::kIdxTripCount(3)), 250);
        QCOMPARE(first(psumon::kIdxSlot), 251);                                 // +12
        QCOMPARE(psumon::kNumFields, psumon::kIdxSlot + 1);                    // không còn FW.VERSION (byte 252..255 là dự phòng 00)

        QList<double> v(psumon::kNumFields, 0.0);
        v[psumon::kIdxSafeState(2)] = psumon::SafeOn;
        v[psumon::kIdxSlot] = 'A';
        const QByteArray f = psumon::buildFrame(2, v);
        QCOMPARE(f.size(), 310);
        QVERIFY(crcOk(f, 4));
        const QList<double> back = t.decode(f);
        QCOMPARE(back.at(psumon::kIdxSafeState(2)), double(psumon::SafeOn));
        QCOMPARE(back.at(psumon::kIdxSlot), double('A'));
        QCOMPARE(psumon::safeStateText(psumon::SafeTripped), QStringLiteral("TRIPPED"));
    }

    void supplyRawValuesAreSignedForCurrentOnly()
    {
        QList<double> v(psumon::kNumFields, 0.0);
        v[psumon::kIdxSupply0] = -4800;               // I_DCM: 24 bit bù 2
        v[psumon::kIdxSupply0 + 1] = 0xF00000;        // V_DCM: không dấu, bit cao 1 vẫn là số dương
        const QList<double> back = psumon::table().decode(psumon::buildFrame(1, v));
        QCOMPARE(back.at(psumon::kIdxSupply0), -4800.0);
        QCOMPARE(back.at(psumon::kIdxSupply0 + 1), 15728640.0);
        QCOMPARE(psumon::supplyShown(0x1230), 0x123 * 1.0);   // dịch phải 4 bit
        QCOMPARE(psumon::supplyShown(-16), -1.0);
        QCOMPARE(psumon::supplyShown(-17), -2.0);             // bậc thang xuống như dịch số học
    }

    void pollFrameAndTripNames()
    {
        const QByteArray p = psumon::buildPoll(4);
        QCOMPARE(p.size(), 13);
        QCOMPARE(p.mid(2, 3).toHex(), QByteArray("020204"));
        QVERIFY(crcOk(p, 4));
        QCOMPARE(psumon::tripBitName(0, 2), QStringLiteral("I_5V vượt MAX"));
        QCOMPARE(psumon::tripBitName(1, 7), QStringLiteral("V_3V3_2 dưới MIN"));
        QCOMPARE(psumon::tripBitName(2, 5), QStringLiteral("INA2 SHNTUL"));
        QCOMPARE(psumon::tripBitName(4, 4), QStringLiteral("DCM1 chân FT báo lỗi"));
        QVERIFY(psumon::tripBitName(5, 4).isEmpty());
        QVERIFY(psumon::tripBitName(7, 0).isEmpty());
    }

    void controlFrame()
    {
        const QByteArray f = psuctl::buildControl(3, {0b0101, true});
        QCOMPARE(f.size(), 13);
        QCOMPARE(f.left(9).toHex(), QByteArray("abcd0101" "03" "05" "01" "0000"));
        QCOMPARE(f.right(2).toHex(), QByteArray("e1e2"));
        QVERIFY(crcOk(f, 4));
        const QByteArray g = psuctl::buildControl(1, {0xFF, false});
        QCOMPARE(quint8(g.at(psuctl::kOffMask)), quint8(0x0F)); // chỉ 4 bit thấp
        QCOMPARE(quint8(g.at(psuctl::kOffClearTrip)), quint8(0));
    }

    // Nạp code: các gói đi liên tiếp, chỉ hỏi 0x88 sau gói cuối (cả broadcast lẫn gửi riêng).
    void fpgaLoadQueriesOnlyAfterLastPacket_data()
    {
        QTest::addColumn<bool>("broadcast");
        QTest::newRow("broadcast") << true;
        QTest::newRow("unicast") << false;
    }

    void monitorUpdatesStoreAndAlarms()
    {
        core::FrameRegistry registry;
        services::PsuMonitor::registerFrames(registry, true);
        auto *tp = new FakeTransport;
        core::Link link("monitor", tp, &registry);
        link.start();

        model::PsuStore store(1, 5);
        model::Thresholds thr(&psumon::table());
        services::AlarmEngine alarms(&thr, &psumon::table());
        services::PsuMonitor mon(&link, &store, &alarms);

        const int tempAdc = psumon::clusterField(2, psumon::TempAdc2);       // có ngưỡng
        const int tempFet = psumon::clusterField(2, psumon::TempFet);        // không có ngưỡng: chỉ hiển thị
        thr.set(3, 0, tempAdc, {100, 2000});

        QList<double> v(psumon::kNumFields, 0.0);
        v[psumon::kIdxEn(2)] = 1;                                            // cụm 3 đang bật nguồn: mới so ngưỡng
        v[psumon::kIdxSafeState(2)] = psumon::SafeOn;
        v[tempAdc] = 500;
        v[tempFet] = 60000;
        v[psumon::kIdxRtc0] = 26;
        tp->inject(monitorFrame(3, v));
        QCOMPARE(store.psu(3).status, model::Status::Ok);
        QCOMPARE(store.psu(3).values.at(tempAdc), 500.0);
        QCOMPARE(store.psu(3).values.at(tempFet), 60000.0);
        QVERIFY(store.psu(3).alarms.isEmpty());
        QCOMPARE(store.psu(1).status, model::Status::NoData);

        v[tempAdc] = 5000;
        tp->inject(monitorFrame(3, v));
        QCOMPARE(store.psu(3).status, model::Status::Warning);
        QCOMPARE(store.psu(3).alarms, QList<int>{tempAdc});

        v[psumon::kIdxTrip0 + 4] = 7;
        tp->inject(monitorFrame(3, v));
        QCOMPARE(store.psu(3).status, model::Status::Trip);   // Trip ưu tiên hơn Quá ngưỡng

        v.fill(0);                                            // PSU đã clear trip
        v[tempAdc] = 500;
        tp->inject(monitorFrame(3, v));
        QCOMPARE(store.psu(3).status, model::Status::Ok);

        tp->inject(monitorFrame(9, v));                       // ngoài dải địa chỉ
        QCOMPARE(mon.badAddressFrames(), quint64(1));

        QByteArray bad = monitorFrame(2, v);
        bad[100] = char(bad.at(100) ^ 0x55);                  // hỏng CRC
        tp->inject(bad);
        QCOMPARE(store.psu(2).status, model::Status::NoData);

        store.markStale(store.psu(3).lastSeenMs + 5000, 3000);
        QCOMPARE(store.psu(3).status, model::Status::Lost);
    }

    // Cụm tắt (EN = 0, không trip): không so ngưỡng, ô hiện OFF; cụm TRIPPED là Trip và kéo PSU thành Trip dù EN đã về 0.
    void offClusterIsNotCheckedAndTrippedClusterTripsPsu()
    {
        core::FrameRegistry registry;
        services::PsuMonitor::registerFrames(registry, true);
        auto *tp = new FakeTransport;
        core::Link link("monitor", tp, &registry);
        link.start();
        model::PsuStore store(1, 5);
        model::Thresholds thr(&psumon::table());
        services::AlarmEngine alarms(&thr, &psumon::table());
        services::PsuMonitor mon(&link, &store, &alarms);

        const int t0 = psumon::clusterField(0, psumon::TempAdc2), t1 = psumon::clusterField(1, psumon::TempAdc2);
        thr.set(2, 0, t0, {100, 2000});                                       // ngưỡng dưới 100: giá trị 0 của cụm tắt sẽ vi phạm nếu có so
        thr.set(2, 0, t1, {100, 2000});
        QList<double> v(psumon::kNumFields, 0.0);
        v[psumon::kIdxEn(0)] = 1; v[psumon::kIdxSafeState(0)] = psumon::SafeOn; v[t0] = 500;   // cụm 1 bật, trong ngưỡng
        v[psumon::kIdxSafeState(1)] = psumon::SafeOff;                                          // cụm 2 tắt, giá trị 0
        tp->inject(monitorFrame(2, v));
        QCOMPARE(store.psu(2).status, model::Status::Ok);                    // cụm 2 không bị tính quá ngưỡng
        QVERIFY(store.psu(2).alarms.isEmpty());
        QVERIFY(store.clusterOff(2, 1));
        QVERIFY(!store.clusterOff(2, 0));
        QCOMPARE(store.clusterStatus(2, 0), model::Status::Ok);

        v[psumon::kIdxEn(1)] = 1; v[psumon::kIdxSafeState(1)] = psumon::SafeOn;   // bật cụm 2 mà giá trị vẫn 0: bây giờ vi phạm
        tp->inject(monitorFrame(2, v));
        QCOMPARE(store.psu(2).status, model::Status::Warning);
        QCOMPARE(store.clusterStatus(2, 1), model::Status::Warning);
        QVERIFY(!store.clusterOff(2, 1));

        v[psumon::kIdxEn(1)] = 0; v[psumon::kIdxSafeState(1)] = psumon::SafeTripped;   // trip: firmware cắt EN, nhưng không được hiện OFF
        tp->inject(monitorFrame(2, v));
        QVERIFY(store.clusterTripped(2, 1));
        QVERIFY(!store.clusterOff(2, 1));
        QCOMPARE(store.clusterStatus(2, 1), model::Status::Trip);
        QCOMPARE(store.clusterStatus(2, 0), model::Status::Ok);               // cụm khác không bị kéo theo
        QCOMPARE(store.psu(2).status, model::Status::Trip);                   // PSU Trip khi một cụm trip

        // Cụm OFF vẫn có thể trip: về OFF (EN = 0) rồi trip lại thì vẫn Trip, không bị che bởi OFF. Cụm khác đang OFF thật thì vẫn OFF.
        QVERIFY(store.clusterOff(2, 2));                                      // cụm 3: EN = 0, safe_state 0 (BOOT), không trip: OFF
        QVERIFY(!store.clusterOff(2, 1));
        v[psumon::kIdxSafeState(1)] = 5;                                      // mã 5 (LOCKOUT cũ) firmware đã bỏ: không còn là trip
        tp->inject(monitorFrame(2, v));
        QVERIFY(!store.clusterTripped(2, 1));
        QVERIFY(store.clusterOff(2, 1));
        QCOMPARE(psumon::safeStateText(5), QStringLiteral("? (5)"));
    }

    // PSU: X chỉ khi nhận khung RỖNG của Gateway (AB CD 81 81 ADDR, dữ liệu và CRC toàn 0, E1 E2); "?" (mất kết nối) chỉ khi không nhận được khung nào
    // trong một khoảng thời gian. Không còn cơ chế "đủ 3 khung rỗng thì thành ?".
    void psuXOnlyForEmptyFrameAndQuestionMarkOnlyWhenNoFrames()
    {
        core::FrameRegistry registry;
        services::PsuMonitor::registerFrames(registry, true);
        auto *tp = new FakeTransport;
        core::Link link("monitor", tp, &registry);
        link.start();
        model::PsuStore store(1, 5);
        services::PsuMonitor mon(&link, &store);
        auto empty = [](int addr) {
            QByteArray f(psumon::kLength, '\0');
            f[0] = char(0xAB); f[1] = char(0xCD);
            f.replace(2, 2, psumon::cmd());
            f[psumon::kOffAddr] = char(addr);
            f[psumon::kLength - 2] = char(0xE1); f[psumon::kLength - 1] = char(0xE2);
            return f;
        };
        QList<double> v(psumon::kNumFields, 0.0);

        tp->inject(empty(2));                                           // chưa từng có dữ liệu: X ngay, trạng thái vẫn "chưa có dữ liệu"
        QVERIFY(store.psu(2).noReply);
        QCOMPARE(store.psu(2).status, model::Status::NoData);
        QVERIFY(!store.psu(3).noReply);

        tp->inject(monitorFrame(2, v));                                  // có bản tin thật: hết X
        QVERIFY(!store.psu(2).noReply);
        QCOMPARE(store.psu(2).status, model::Status::Ok);
        for (int i = 0; i < 10; ++i) tp->inject(empty(2));              // nhiều khung rỗng liên tiếp: vẫn X, KHÔNG thành mất kết nối
        QVERIFY(store.psu(2).noReply);
        QCOMPARE(store.psu(2).status, model::Status::Ok);
        QVERIFY(store.psu(2).frames > 0);

        // Vẫn nhận được khung rỗng thì không bao giờ là "?", dù số liệu thật đã cũ.
        const qint64 now = store.psu(2).lastRxMs + 10000;
        store.markEmpty(2, now - 100);                                  // khung rỗng mới nhận 100 ms trước
        store.markStale(now, 3000);
        QCOMPARE(store.psu(2).status, model::Status::Ok);
        QVERIFY(store.psu(2).noReply);

        // Không nhận được khung nào nữa quá hạn: hết X và thành "?" (Lost), giữ số liệu cuối.
        store.markStale(now + 5000, 3000);
        QCOMPARE(store.psu(2).status, model::Status::Lost);
        QVERIFY(!store.psu(2).noReply);
        QVERIFY(store.psu(2).frames > 0);

        tp->inject(monitorFrame(2, v));
        QCOMPARE(store.psu(2).status, model::Status::Ok);

        // Chưa từng có dữ liệu mà Gateway ngừng gửi khung rỗng: X tự hết, vẫn "chưa có dữ liệu".
        tp->inject(empty(4));
        QVERIFY(store.psu(4).noReply);
        store.markStale(store.psu(4).lastRxMs + 5000, 3000);
        QVERIFY(!store.psu(4).noReply);
        QCOMPARE(store.psu(4).status, model::Status::NoData);
    }

    // Không hỏi thì không có khung nào: hỏi hết thời gian chờ (Debug COM) chỉ tính vào thống kê lỗi, không đặt X.
    void psuPollTimeoutDoesNotSetX()
    {
        core::FrameRegistry registry;
        services::PsuMonitor::registerFrames(registry, true);
        auto *tp = new FakeTransport;
        core::Link link("monitor", tp, &registry);
        link.start();
        model::PsuStore store(1, 5);
        services::PsuMonitor mon(&link, &store);
        mon.onSilent(2);
        QVERIFY(!store.psu(2).noReply);
        QCOMPARE(store.psu(2).reply.emptyTotal, quint64(1));
    }

    // Gateway gửi một lượt 20 TRB + 5 PSU = 25 x 310 = 7750 byte (hai loại khung cùng 310 byte, phân biệt bằng CMD 23 23 / 81 81):
    // nhận trọn một lần hoặc bị TCP cắt ở ranh giới bất kỳ, cả 25 thiết bị đều vào đúng store.
    void mixedBurstOf20TrbAnd5Psu()
    {
        for (int chunk : {7750, 1460, 733, 1}) {
            core::FrameRegistry registry;
            services::TrbMonitor::registerFrames(registry, true);
            services::PsuMonitor::registerFrames(registry, true);
            auto *tp = new FakeTransport;
            core::Link link("monitor", tp, &registry);
            link.start();
            model::DeviceStore trbs(3, 8);
            model::PsuStore psus(1, 5);
            services::TrbMonitor trbMon(&link, &trbs, nullptr);
            services::PsuMonitor psuMon(&link, &psus);
            QList<double> tv(proto::trbmon::kNumFields, 0.0);
            tv[proto::trbmon::kIdxPg] = 0x0F;
            QList<double> pv(psumon::kNumFields, 0.0);
            QByteArray burst;
            for (int i = 0; i < 20; ++i) burst += proto::trbmon::buildFrame(i / 8, i % 8, tv);
            for (int a = 1; a <= 5; ++a) burst += monitorFrame(a, pv);
            QCOMPARE(burst.size(), 7750);
            QCOMPARE(psumon::kLength, proto::trbmon::kLength);
            for (int i = 0; i < burst.size(); i += chunk) tp->inject(burst.mid(i, chunk));
            QCOMPARE(trbs.count(model::Status::Ok), 20);
            QCOMPARE(trbs.trb(2, 3).frames, quint64(1));                // TRB thứ 20 không mất
            QCOMPARE(trbs.trb(2, 4).frames, quint64(0));
            for (int a = 1; a <= 5; ++a) QCOMPARE(psus.psu(a).frames, quint64(1));
            QCOMPARE(trbMon.badAddressFrames(), quint64(0));
            QCOMPARE(psuMon.badAddressFrames(), quint64(0));
        }
    }

    void clusterStatusFollowsAlarmsPerCluster()
    {
        model::PsuStore store(1, 5);
        QCOMPARE(store.clusterStatus(2, 0), model::Status::NoData);
        const int c1 = psumon::clusterField(1, psumon::TempFet);
        store.updatePsu(2, QList<double>(psumon::kNumFields, 0.0), {}, 1000, model::Status::Warning, {c1});
        QCOMPARE(store.clusterStatus(2, 0), model::Status::Ok);
        QCOMPARE(store.clusterStatus(2, 1), model::Status::Warning);
        QCOMPARE(store.clusterAlarms(2, 1), QList<int>{c1});
        QVERIFY(store.clusterAlarms(2, 3).isEmpty());
        // Trip cấp PSU không gán cho cụm nào; cụm vẫn theo ngưỡng của chính nó.
        store.updatePsu(2, QList<double>(psumon::kNumFields, 0.0), {}, 2000, model::Status::Trip, {});
        QCOMPARE(store.clusterStatus(2, 1), model::Status::Ok);
        store.markStale(10000, 3000);
        for (int c = 0; c < 4; ++c) QCOMPARE(store.clusterStatus(2, c), model::Status::Lost);
    }

};

QTEST_MAIN(PsuTest)
#include "psu_test.moc"
