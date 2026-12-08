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

// Bản tin PSU hợp lệ phải mang PROTO_REV 2 ở byte 289; mọi giá trị khác 0 do từng test đặt thêm.
QList<double> psuValues()
{
    QList<double> v(psumon::kNumFields, 0.0);
    v[psumon::kIdxProtoRev] = psumon::kProtoRev;
    return v;
}

void setEn(QList<double> &v, int c, bool on)   // PWR_EN cụm c = bit c của byte 259
{
    const int b = int(v[psumon::kIdxPwrFt]);
    v[psumon::kIdxPwrFt] = on ? (b | 1 << c) : (b & ~(1 << c));
}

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
        for (int i = 0; i < psumon::kNumFields; ++i) { const Field &f = t.fields().at(i); QCOMPARE(f.offset, end); end += f.size; }   // liền nhau từ byte 5
        QCOMPARE(psumon::kLength, 310);
        QCOMPARE(end, 290);                                    // hết PROTO_REV (byte 289); byte 290..305 dự phòng, CRC 306-307, E1 E2
        QCOMPARE(t.fields().at(psumon::clusterField(1, psumon::TempFet)).offset, 5 + 48 + 18 + 6 + 20); // cụm 2, dưới 3 ADC + AMC + 10 XDP
        QCOMPARE(t.fields().at(psumon::kIdxSupply0).offset, 5 + 4 * 48);
        QCOMPARE(t.fields().at(psumon::kIdxTrip0).offset, 228);            // TRIP1
        QCOMPARE(psumon::kNumTrip, 31);
        QCOMPARE(t.fields().at(psumon::kIdxTrip0 + 30).offset, 258);       // TRIP31
        QCOMPARE(psumon::clusterFieldLabel(psumon::TempFet), QStringLiteral("Nhiệt độ FET"));
    }

    // Bản đồ byte của bản tin PROTO_REV 2 (byte đếm từ 0, theo PC_MONITOR_GUIDE)
    void monitorProtoRev2ByteMap()
    {
        const FieldTable &t = psumon::table();
        auto at = [&](int idx) { return t.fields().at(idx).offset; };
        QCOMPARE(at(psumon::kIdxPwrFt), 259);
        QCOMPARE(at(psumon::kIdxSafeState(0)), 260);   QCOMPARE(at(psumon::kIdxSafeState(1)), 264);
        QCOMPARE(at(psumon::kIdxSafeState(2)), 268);   QCOMPARE(at(psumon::kIdxSafeState(3)), 272);
        QCOMPARE(at(psumon::kIdxTripCount(0)), 261);   QCOMPARE(t.fields().at(psumon::kIdxTripCount(0)).size, 2);
        QCOMPARE(at(psumon::kIdxTripCount(1)), 265);   QCOMPARE(at(psumon::kIdxTripCount(3)), 273);
        QCOMPARE(at(psumon::kIdxCause(0)), 263);       QCOMPARE(at(psumon::kIdxCause(1)), 267);
        QCOMPARE(at(psumon::kIdxCause(2)), 271);       QCOMPARE(at(psumon::kIdxCause(3)), 275);
        QCOMPARE(at(psumon::kIdxSlot), 276);
        QCOMPARE(at(psumon::kIdxLastCmd), 277);        QCOMPARE(at(psumon::kIdxLastResult), 278);
        QCOMPARE(at(psumon::kIdxCmdCount), 279);       QCOMPARE(t.fields().at(psumon::kIdxCmdCount).size, 2);
        QCOMPARE(at(psumon::kIdxRxBadCrc), 281);       QCOMPARE(at(psumon::kIdxTxSkipped), 283);
        QCOMPARE(at(psumon::kIdxUptime), 285);         QCOMPARE(t.fields().at(psumon::kIdxUptime).size, 4);
        QCOMPARE(at(psumon::kIdxProtoRev), 289);

        QList<double> v = psuValues();
        v[psumon::kIdxSafeState(2)] = psumon::SafeOn;
        v[psumon::kIdxSlot] = 'A';
        v[psumon::kIdxTripCount(1)] = 0xABCD;           // u16 big-endian
        v[psumon::kIdxUptime] = 0x01020304;             // u32 big-endian
        setEn(v, 0, true); setEn(v, 2, true);
        v[psumon::kIdxPwrFt] = int(v[psumon::kIdxPwrFt]) | 0x20;   // bit 5 = FT cụm 2
        const QByteArray f = psumon::buildFrame(2, v);
        QCOMPARE(f.size(), 310);
        QVERIFY(crcOk(f, 4));
        QCOMPARE(quint8(f.at(259)), quint8(0x25));
        QCOMPARE(quint8(f.at(265)), quint8(0xAB)); QCOMPARE(quint8(f.at(266)), quint8(0xCD));
        QCOMPARE(f.mid(285, 4).toHex(), QByteArray("01020304"));
        QCOMPARE(quint8(f.at(289)), quint8(2));
        const QList<double> back = t.decode(f);
        QVERIFY(psumon::protoOk(back));
        QCOMPARE(back.at(psumon::kIdxSafeState(2)), double(psumon::SafeOn));
        QCOMPARE(back.at(psumon::kIdxSlot), double('A'));
        QVERIFY(psumon::enOn(back, 0) && !psumon::enOn(back, 1) && psumon::enOn(back, 2) && !psumon::enOn(back, 3));
        QVERIFY(!psumon::ftOn(back, 0) && psumon::ftOn(back, 1) && !psumon::ftOn(back, 2));
        QCOMPARE(psumon::safeStateText(psumon::SafeTripped), QStringLiteral("TRIPPED"));
        QList<double> old = back;
        old[psumon::kIdxProtoRev] = 1;
        QVERIFY(!psumon::protoOk(old));
    }

    // Nhóm trip hiển thị trên trang PSU: chỉ gồm bit có ý nghĩa; đếm số bit đang set theo nhóm
    void tripCategoriesCountOnlyMeaningfulBits()
    {
        QCOMPARE(int(psumon::kNumTripCategories), 9);
        QCOMPARE(psumon::tripCategoryName(psumon::CatCluster3), QStringLiteral("Cụm 3"));
        QCOMPARE(psumon::tripCategoryName(psumon::CatIna2), QStringLiteral("INA2"));
        QCOMPARE(psumon::tripCategoryName(psumon::CatSystem), QStringLiteral("Hệ thống"));
        for (int c = 0; c < 4; ++c) QCOMPARE(psumon::tripCategoryBits(psumon::CatCluster1 + c).size(), 13);   // 6 MAX + FT + 6 MIN
        for (int i = 0; i < 4; ++i) QCOMPARE(psumon::tripCategoryBits(psumon::CatIna1 + i).size(), 5);
        QCOMPARE(psumon::tripCategoryBits(psumon::CatSystem).size(), 7);                                     // bit 0..6
        for (int cat = 0; cat < psumon::kNumTripCategories; ++cat)
            for (const psumon::TripBit &b : psumon::tripCategoryBits(cat)) QVERIFY(!b.name.isEmpty());          // không có bit dự phòng

        QList<double> v = psuValues();
        QCOMPARE(psumon::tripCategoryActive(v, psumon::CatCluster1), 0);
        v[psumon::kIdxTrip0 + 0] = 0x41;       // TRIP1 (DCM MAX cụm 1): bit 0 và bit 6 (FT)
        v[psumon::kIdxTrip0 + 9] = 0x02;       // TRIP10 (DCM MIN cụm 1): bit 1
        v[psumon::kIdxTrip0 + 20] = 0x08;      // TRIP21 (INA3): BUSOL
        v[psumon::kIdxTrip0 + 30] = 0x60;      // TRIP31: mất I2C + ALERT
        QCOMPARE(psumon::tripCategoryActive(v, psumon::CatCluster1), 3);
        QCOMPARE(psumon::tripCategoryActive(v, psumon::CatCluster2), 0);
        QCOMPARE(psumon::tripCategoryActive(v, psumon::CatIna3), 1);
        QCOMPARE(psumon::tripCategoryActive(v, psumon::CatIna1), 0);
        QCOMPARE(psumon::tripCategoryActive(v, psumon::CatSystem), 2);
        QVERIFY(psumon::tripUnassignedSet(v).isEmpty());
        v[psumon::kIdxTrip0 + 0] = 0x81;       // bit 7 dự phòng của DCM MAX: không thuộc nhóm nào, báo ở "Khác"
        v[psumon::kIdxTrip0 + 3] = 0x01;       // TRIP4 chưa dùng
        QCOMPARE(psumon::tripCategoryActive(v, psumon::CatCluster1), 3 - 1);   // còn bit 0 của MAX và bit 1 của MIN
        const QList<psumon::TripBit> other = psumon::tripUnassignedSet(v);
        QCOMPARE(other.size(), 2);
        QCOMPARE(other.at(0).byte, 0); QCOMPARE(other.at(0).bit, 7);
        QCOMPARE(other.at(1).byte, 3);
    }

    void supplyRawValuesAreSignedForCurrentOnly()
    {
        QList<double> v = psuValues();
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
        // TRIP1/3/5/7 = DCM MAX cụm 1..4, TRIP10/12/14/16 = DCM MIN cụm 1..4 (TRIPn = byte 227 + n)
        QCOMPARE(psumon::tripBitName(0, 0), QStringLiteral("Cụm 1: I_OUT_ADC1 vượt MAX"));
        QCOMPARE(psumon::tripBitName(2, 5), QStringLiteral("Cụm 2: TEMP_ADC3 vượt MAX"));
        QCOMPARE(psumon::tripBitName(0, 6), QStringLiteral("Cụm 1: FT (chân báo lỗi DCM)"));
        QCOMPARE(psumon::tripBitName(9, 0), QStringLiteral("Cụm 1: I_OUT_ADC1 dưới MIN"));
        QVERIFY(psumon::tripBitName(9, 6).isEmpty());                       // MIN không có bit FT
        QVERIFY(psumon::tripBitName(0, 7).isEmpty());                       // bit 7 dự phòng
        QCOMPARE(psumon::tripBitName(18, 1), QStringLiteral("INA1 SHNTOL (quá dòng shunt)"));   // TRIP19 = INA1
        QCOMPARE(psumon::tripBitName(20, 3), QStringLiteral("INA3 BUSOL (quá áp bus)"));
        QVERIFY(psumon::tripBitName(18, 5).isEmpty());                      // INA chỉ có bit 0..4
        QCOMPARE(psumon::tripBitName(30, 5), QStringLiteral("Mất liên lạc I²C"));               // TRIP31
        QCOMPARE(psumon::tripBitName(30, 6), QStringLiteral("ALERT cắt nhưng không rõ nguyên nhân"));
        for (int unused : {1, 3, 8, 10, 17, 22, 29}) QVERIFY2(psumon::tripName(unused).isEmpty(), qPrintable(QString::number(unused)));   // chưa dùng
        // Mã nguyên nhân id = (byte - 228) * 8 + bit: ví dụ trong hướng dẫn
        QCOMPARE(psumon::causeText(0), QStringLiteral("Cụm 1: I_OUT_ADC1 vượt MAX"));
        QCOMPARE(psumon::causeText(6), QStringLiteral("Cụm 1: FT (chân báo lỗi DCM)"));
        QCOMPARE(psumon::causeText(72), QStringLiteral("Cụm 1: I_OUT_ADC1 dưới MIN"));
        QVERIFY(psumon::causeText(145).startsWith("INA1 SHNTOL"));         // byte 246 = TRIP19, bit 1
        QVERIFY(psumon::causeText(163).startsWith("INA3 BUSOL"));
        QCOMPARE(psumon::causeText(246), QStringLiteral("ALERT cắt nhưng không rõ nguyên nhân"));
        QCOMPARE(psumon::causeText(0xFF), QStringLiteral("chưa có"));
        QCOMPARE(psumon::causeText(200), QStringLiteral("mã 200"));         // bit chưa gán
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

        QList<double> v = psuValues();
        setEn(v, 2, true);                                            // cụm 3 đang bật nguồn: mới so ngưỡng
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

        v = psuValues();                                      // PSU đã clear trip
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

    // Bản tin PROTO_REV 2: phát hiện trip bằng trip_count, trip lỡ, reset, phiên bản giao thức, bộ đếm theo độ tăng, xác nhận trip phía giao diện
    void tripDetectionFromTripCountAndProtocolRevision()
    {
        core::FrameRegistry registry;
        services::PsuMonitor::registerFrames(registry, true);
        auto *tp = new FakeTransport;
        core::Link link("monitor", tp, &registry);
        link.start();
        model::PsuStore store(0, 5);
        services::PsuMonitor mon(&link, &store, nullptr);
        QSignalSpy trips(&mon, &services::PsuMonitor::tripDetected), resets(&mon, &services::PsuMonitor::psuReset),
                   mismatch(&mon, &services::PsuMonitor::protocolMismatch);

        QList<double> v = psuValues();
        v[psumon::kIdxTripCount(0)] = 5;                       // lịch sử từ lúc reset: lần đầu thấy PSU không phải trip mới
        v[psumon::kIdxUptime] = 100;
        v[psumon::kIdxRxBadCrc] = 7; v[psumon::kIdxTxSkipped] = 3;
        tp->inject(monitorFrame(1, v));
        QCOMPARE(trips.count(), 0);
        QVERIFY(!store.anyTripUnacked(1));
        QCOMPARE(store.rxBadCrcDelta(1), 0);

        // Trip mới ở cụm 1: trip_count 5 -> 6, nguyên nhân FT (id 6), TRIP1 bit 6 (0x40); trạng thái TRIPPED; đã log trước khi bị xóa
        v[psumon::kIdxTripCount(0)] = 6; v[psumon::kIdxCause(0)] = 6;
        v[psumon::kIdxTrip0] = 0x40;
        v[psumon::kIdxSafeState(0)] = psumon::SafeTripped;
        v[psumon::kIdxUptime] = 110; v[psumon::kIdxRxBadCrc] = 9; v[psumon::kIdxTxSkipped] = 3;
        tp->inject(monitorFrame(1, v));
        QCOMPARE(trips.count(), 1);
        const QString text = trips.last().at(1).toString();
        QVERIFY2(text.contains("PSU 2 cụm 1") && text.contains("tổng 6") && text.contains("FT (chân báo lỗi DCM)") && text.contains("mã 6"), qPrintable(text));
        QVERIFY(text.contains("40 00"));                       // 31 trip byte ghi vào log
        QVERIFY(!text.contains("MẤT"));
        QCOMPARE(store.psu(1).status, model::Status::Trip);
        QCOMPARE(store.rxBadCrcDelta(1), 2);                   // chỉ xem theo độ tăng
        QCOMPARE(store.txSkippedDelta(1), 0);
        QVERIFY(store.tripUnacked(1, 0) && store.anyTripUnacked(1));
        QVERIFY(!store.tripUnacked(1, 1));

        // ClearTrip: 31 trip byte về 0, trip_count và nguyên nhân giữ lại; trip chưa xác nhận vẫn còn tới khi người vận hành bấm xác nhận
        v[psumon::kIdxTrip0] = 0; v[psumon::kIdxSafeState(0)] = psumon::SafeOff; v[psumon::kIdxUptime] = 120;
        tp->inject(monitorFrame(1, v));
        QCOMPARE(trips.count(), 1);                            // trip_count không đổi: không báo lại
        QCOMPARE(store.psu(1).status, model::Status::Ok);
        QVERIFY(store.tripUnacked(1, 0));
        store.acknowledgeTrips(1);
        QVERIFY(!store.anyTripUnacked(1));

        // Trip lỡ: trip_count nhảy 6 -> 9 giữa hai lần đọc (mất ≥ 2 lần trip)
        v[psumon::kIdxTripCount(0)] = 9; v[psumon::kIdxUptime] = 130;
        tp->inject(monitorFrame(1, v));
        QCOMPARE(trips.count(), 2);
        QVERIFY(trips.last().at(1).toString().contains("MẤT ≥ 2 lần trip"));

        // u16 quay vòng: 65535 -> 0 vẫn là một trip (so khác nhau, không so lớn hơn)
        v[psumon::kIdxTripCount(2)] = 65535; v[psumon::kIdxUptime] = 140;
        tp->inject(monitorFrame(1, v));
        QCOMPARE(trips.count(), 3);
        v[psumon::kIdxTripCount(2)] = 0; v[psumon::kIdxUptime] = 150;
        tp->inject(monitorFrame(1, v));
        QCOMPARE(trips.count(), 4);
        QVERIFY(!trips.last().at(1).toString().contains("MẤT"));

        // PSU reset: uptime giảm, trip_count về 0 không bị báo là trip mới; bộ đếm lấy lại mốc
        v = psuValues();
        v[psumon::kIdxUptime] = 5; v[psumon::kIdxRxBadCrc] = 0;
        tp->inject(monitorFrame(1, v));
        QCOMPARE(resets.count(), 1);
        QCOMPARE(trips.count(), 4);
        QCOMPARE(store.rxBadCrcDelta(1), 0);
        QVERIFY(!store.anyTripUnacked(1));

        // Phiên bản giao thức khác 2 (firmware cũ): từ chối giải mã, không đụng vào dữ liệu đang có, chỉ báo một lần cho mỗi giá trị lạ
        const quint64 frames = store.psu(1).frames;
        QList<double> old = v;
        old[psumon::kIdxProtoRev] = 1;
        tp->inject(monitorFrame(1, old));
        tp->inject(monitorFrame(1, old));
        QCOMPARE(mismatch.count(), 1);
        QCOMPARE(mismatch.last().at(1).toInt(), 1);
        QCOMPARE(store.psu(1).frames, frames);
        old[psumon::kIdxProtoRev] = 0;                         // firmware cũ hơn nữa (byte 289 = 00)
        tp->inject(monitorFrame(1, old));
        QCOMPARE(mismatch.count(), 2);
        QCOMPARE(store.psu(1).frames, frames);
        tp->inject(monitorFrame(1, v));                        // bản tin đúng phiên bản lại được nhận bình thường
        QCOMPARE(store.psu(1).frames, frames + 1);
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
        QList<double> v = psuValues();
        setEn(v, 0, true); v[psumon::kIdxSafeState(0)] = psumon::SafeOn; v[t0] = 500;   // cụm 1 bật, trong ngưỡng
        v[psumon::kIdxSafeState(1)] = psumon::SafeOff;                                          // cụm 2 tắt, giá trị 0
        tp->inject(monitorFrame(2, v));
        QCOMPARE(store.psu(2).status, model::Status::Ok);                    // cụm 2 không bị tính quá ngưỡng
        QVERIFY(store.psu(2).alarms.isEmpty());
        QVERIFY(store.clusterOff(2, 1));
        QVERIFY(!store.clusterOff(2, 0));
        QCOMPARE(store.clusterStatus(2, 0), model::Status::Ok);

        setEn(v, 1, true); v[psumon::kIdxSafeState(1)] = psumon::SafeOn;   // bật cụm 2 mà giá trị vẫn 0: bây giờ vi phạm
        tp->inject(monitorFrame(2, v));
        QCOMPARE(store.psu(2).status, model::Status::Warning);
        QCOMPARE(store.clusterStatus(2, 1), model::Status::Warning);
        QVERIFY(!store.clusterOff(2, 1));

        setEn(v, 1, false); v[psumon::kIdxSafeState(1)] = psumon::SafeTripped;   // trip: firmware cắt EN, nhưng không được hiện OFF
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
        QList<double> v = psuValues();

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
            QList<double> pv = psuValues();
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
        store.updatePsu(2, psuValues(), {}, 1000, model::Status::Warning, {c1});
        QCOMPARE(store.clusterStatus(2, 0), model::Status::Ok);
        QCOMPARE(store.clusterStatus(2, 1), model::Status::Warning);
        QCOMPARE(store.clusterAlarms(2, 1), QList<int>{c1});
        QVERIFY(store.clusterAlarms(2, 3).isEmpty());
        // Trip cấp PSU không gán cho cụm nào; cụm vẫn theo ngưỡng của chính nó.
        store.updatePsu(2, psuValues(), {}, 2000, model::Status::Trip, {});
        QCOMPARE(store.clusterStatus(2, 1), model::Status::Ok);
        store.markStale(10000, 3000);
        for (int c = 0; c < 4; ++c) QCOMPARE(store.clusterStatus(2, c), model::Status::Lost);
    }

};

QTEST_MAIN(PsuTest)
#include "psu_test.moc"
