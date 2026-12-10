// Test phần PSU: bảng trường, khung điều khiển, giám sát (qua Link), cấu hình (qua Link với PSU giả lập).
#include "../core/link.h"
#include "../model/device_store.h"
#include "../model/psu_store.h"
#include "../proto/psu_config_proto.h"
#include "../proto/psu_control_proto.h"
#include "../proto/psu_monitor_proto.h"
#include "../proto/trb_monitor_proto.h"
#include "../proto/stm_ota_proto.h"
#include "../core/frame_parser.h"
#include "../services/fpga_ota.h"
#include "../services/psu_config.h"
#include "../services/psu_monitor.h"
#include "../services/stm_ota.h"
#include "../services/trb_config.h"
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

QByteArray configReply(int addr, const QList<double> &values)
{
    QByteArray f(psucfg::kLength, 0);
    f.replace(2, 2, psucfg::replyCmd());
    f[psucfg::kOffAddr] = char(addr);
    psucfg::table().encode(values, f);
    core::seal(f, psucfg::kCrcStart);
    return f;
}

// PSU giả lập trên RS485: nhớ cấu hình đã ghi, trả lời lệnh đọc.
struct FakePsu {
    QHash<int, QList<double>> config;
    QByteArray lastWrite;
    int corruptField = -1;   // >= 0: lưu sai trường này để thử đọc lại không khớp

    void attach(FakeTransport *t)
    {
        t->onWrite = [this, t](const QByteArray &raw) {
            const QByteArray &d = raw;
            const int addr = quint8(d.at(psucfg::kOffAddr));
            if (d.mid(2, 2) == psucfg::writeCmd()) {
                lastWrite = d;
                config[addr] = psucfg::table().decode(d);
                if (corruptField >= 0) config[addr][corruptField] += 1;
            } else if (d.mid(2, 2) == psucfg::readCmd() && config.contains(addr)) {
                const QByteArray reply = configReply(addr, config.value(addr));
                QTimer::singleShot(0, t, [t, reply] { t->inject(reply); });
            }
        };
    }
};

}

// PSU giả: app ('A') không nhận lệnh nạp; ENTER_REC thì ACK rồi sang bootloader recovery ('R'); chỉ recovery mới ERASE / BEGIN / SET_VERSION / DATA / END / COMMIT.
// SET_VERSION chỉ nhận sau ERASE và trước END (sai thời điểm: Busy); sau COMMIT sang app 'A' và GET_VERSION trả chuỗi đã đặt.
struct FakeStmPsu {
    char slot = 'A';
    int silentInfos = 0;         // số INFO đầu tiên không trả lời (app treo / chưa cấp nguồn lại)
    quint8 enterStatus = stmota::Ok, eraseStatus = stmota::Ok;
    bool erased = false, ended = false;
    bool ignoreSetVersion = false;     // firmware cũ: không biết SET_VERSION
    QString pendingVersion, runningVersion;   // chuỗi đã SET (đang nạp) và chuỗi của ảnh đang chạy
    QString mangleVersion;             // khác rỗng: GET_VERSION trả chuỗi này thay vì chuỗi thật (thử lệch)
    QList<quint8> cmds;
    QByteArray lastBegin;

    static QByteArray ack(quint8 ackCmd, quint8 status, quint32 info, char slot)
    {
        QByteArray a(17, 0);
        a.replace(2, 2, stmota::cmdBytes(stmota::kAck));
        a[4] = char(3); a[5] = char(ackCmd); a[6] = char(status);
        for (int i = 0; i < 4; ++i) a[7 + i] = char(info >> (24 - 8 * i));
        a[11] = slot; a[12] = char(slot == 'A' ? 0x80 : 0);
        core::seal(a, 4);
        return a;
    }
    static QByteArray versionReply(const QString &v)
    {
        QByteArray f(stmota::kVersionLength, 0);
        f.replace(2, 2, stmota::cmdBytes(stmota::kVersionReply));
        f[4] = char(3);
        f.replace(5, v.size(), v.toLatin1());
        core::seal(f, 4);
        return f;
    }
    void attach(FakeTransport *tp)
    {
        tp->onWrite = [this, tp](const QByteArray &d) {
            const quint8 c = quint8(d[2]);
            cmds << c;
            auto reply = [&](quint8 status, quint32 info = 0) { tp->injectLater(ack(c, status, info, slot)); };
            if (c == stmota::kInfo) {
                if (silentInfos > 0) { --silentInfos; return; }
                reply(stmota::Ok, 0);                                         // Info = 0: version không còn nằm trong INFO
            } else if (c == stmota::kGetVersion) {
                tp->injectLater(versionReply(!mangleVersion.isEmpty() ? mangleVersion : slot == 'A' ? runningVersion : QString()));
            } else if (c == stmota::kEnterRec) {
                reply(enterStatus);
                if (enterStatus == stmota::Ok) slot = 'R';                   // reset sang bootloader
            } else if (slot != 'R') {
                reply(stmota::NotRecovery);                                   // app nhận lệnh nạp: từ chối
            } else if (c == stmota::kErase) {
                erased = eraseStatus == stmota::Ok;
                ended = false;
                pendingVersion.clear();
                reply(eraseStatus, eraseStatus == stmota::Ok ? 1 : 0x55);
            } else if (c == stmota::kBegin) {
                lastBegin = d;
                reply(erased ? stmota::Ok : stmota::NotErased);
            } else if (c == stmota::kSetVersion) {
                if (ignoreSetVersion) return;
                if (!erased || ended) { reply(stmota::Busy); return; }       // chưa ERASE hoặc đã END
                pendingVersion = stmota::parseVersionReply(d);               // cùng bố cục: chuỗi ở byte 6..37
                reply(stmota::Ok);
            } else if (c == stmota::kEnd) {
                ended = true;
                reply(stmota::Ok);
            } else if (c == stmota::kCommit) {
                reply(stmota::Ok);
                slot = 'A';                                                   // bootloader chạy app mới
                runningVersion = pendingVersion;
            } else {
                reply(stmota::Ok);                                            // DATA
            }
        };
    }
};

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

    void supplyThresholdUsesSignedCurrentAndZeroDisables()
    {
        const FieldTable &c = psucfg::table();
        QVERIFY(c.fields().at(c.indexOf("Supply - Ngưỡng", "I_DCM_MIN")).isSigned);
        QVERIFY(!c.fields().at(c.indexOf("Supply - Ngưỡng", "V_DCM_MIN")).isSigned);
        QList<double> v = psucfg::defaultValues();
        v[c.indexOf("Supply - Ngưỡng", "I_DCM_MIN")] = -1000;
        QCOMPARE(c.decode(psucfg::buildWrite(1, v)).at(c.indexOf("Supply - Ngưỡng", "I_DCM_MIN")), -1000.0);
        QVERIFY(model::Limit({-1000, 5000}).violatedBy(-1001));
        QVERIFY(!model::Limit({0, 5000}).violatedBy(-1));       // 0 = tắt cận dưới
        QVERIFY(!model::Limit({10, 0}).violatedBy(99999));      // 0 = tắt cận trên
    }

    void configTableLayout()
    {
        const FieldTable &t = psucfg::table();
        int end = psucfg::kOffFirstField;
        for (const Field &f : t.fields()) { QCOMPARE(f.offset, end); end += f.size; }
        QCOMPARE(end, psucfg::kLength - 4 - 16);
        // Cụm 2 bắt đầu sau 6 byte tiêu đề + 192 byte của cụm 1; INA1 ở byte 774 (STT 775).
        QCOMPARE(t.fields().at(t.indexOf("Cụm 2 - Ngưỡng", "I_OUT_ADC1_MAX")).offset, 7 + 192);
        QCOMPARE(t.fields().at(t.indexOf("INA", "INA1_CONFIG")).offset, 7 + 4 * 192);
        QCOMPARE(t.fields().at(t.indexOf("Supply - Ngưỡng", "I_DCM_MAX")).offset, 7 + 4 * 192 + 72);
        QCOMPARE(t.fields().at(t.indexOf("Cụm 1 - XDP", "OPERATION")).offset, 7 + 60);
        QCOMPARE(t.fields().at(t.indexOf("Cụm 1 - ADS", "MODE")).offset, 7 + 60 + 38);
        QCOMPARE(t.fields().at(t.indexOf("Cụm 4 - ADS", "CH7_GCAL_LSB")).offset, 7 + 3 * 192 + 190);
        QVERIFY(t.fields().at(t.indexOf("Cụm 1 - XDP", "RETRY")).hex);
        QVERIFY(!t.fields().at(t.indexOf("Cụm 1 - Ngưỡng", "I_OUT_ADC1_MAX")).hex);
    }

    void thresholdMapCoversEveryLimit()
    {
        const auto &map = psucfg::thresholdMap();
        QCOMPARE(map.size(), 4 * 11 + 8);
        QSet<int> seen;
        for (const auto &m : map) {
            QVERIFY(m.monitorField >= 0 && m.monitorField < psumon::kNumFields);
            QVERIFY(!seen.contains(m.monitorField));
            seen.insert(m.monitorField);
            QVERIFY(psucfg::table().fields().at(m.cfgMax).name.endsWith("_MAX"));
            QVERIFY(psucfg::table().fields().at(m.cfgMin).name.endsWith("_MIN"));
        }
        // Giá trị không có ngưỡng trong bản tin cấu hình thì không được ánh xạ.
        QVERIFY(!seen.contains(psumon::clusterField(0, psumon::TempFet)));
        QVERIFY(!seen.contains(psumon::clusterField(0, psumon::VInXdpPeak)));
        QVERIFY(!seen.contains(psumon::kIdxTrip0));
    }

    void defaultsFromVendor()
    {
        const QList<double> d = psucfg::defaultValues();
        const FieldTable &t = psucfg::table();
        for (int c = 1; c <= 4; ++c) {
            const QString g = QStringLiteral("Cụm %1 - XDP").arg(c);
            QCOMPARE(d.at(t.indexOf(g, "OPERATION")), double(0x80));
            QCOMPARE(d.at(t.indexOf(g, "ENABLE_FAULTS")), double(0x3EFF));
            QCOMPARE(d.at(t.indexOf(g, "MASK_FAULTS")), double(0x3EFF));
            QCOMPARE(d.at(t.indexOf(g, "RETRY")), double(0x3FBF));
            QCOMPARE(d.at(t.indexOf(g, "MODE")), 0.0);
        }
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

    void readRequestAndWriteFrames()
    {
        const QByteArray r = psucfg::buildReadRequest(2);
        QCOMPARE(r.size(), 13);
        QCOMPARE(r.left(8).toHex(), QByteArray("abcd0303" "02" "000000"));
        QVERIFY(crcOk(r, 4));

        QList<double> v = psucfg::defaultValues();
        const QByteArray w = psucfg::buildWrite(2, v);
        QCOMPARE(w.size(), 915);
        QCOMPARE(w.left(7).toHex(), QByteArray("abcd0404" "02" "ffff"));
        QVERIFY(crcOk(w, 4));
        QCOMPARE(psucfg::table().decode(w), v);
    }

    void everyPsuCommandIsTwoBytes()
    {
        // Mọi CMD phía PSU (giám sát, điều khiển, cấu hình, nạp STM32) là 2 byte, mã lặp hai lần như TRB.
        const QList<QByteArray> cmds = {psumon::cmd(), psuctl::cmd(), psucfg::readCmd(), psucfg::writeCmd(), psucfg::replyCmd(),
                                        stmota::cmdBytes(stmota::kBegin), stmota::cmdBytes(stmota::kData), stmota::cmdBytes(stmota::kEnd),
                                        stmota::cmdBytes(stmota::kCommit), stmota::cmdBytes(stmota::kAck), stmota::cmdBytes(stmota::kInfo),
                                        stmota::cmdBytes(stmota::kErase), stmota::cmdBytes(stmota::kEnterRec),
                                        stmota::cmdBytes(stmota::kSetVersion), stmota::cmdBytes(stmota::kGetVersion), stmota::cmdBytes(stmota::kVersionReply)};
        QSet<QByteArray> seen;
        for (const QByteArray &c : cmds) {
            QCOMPARE(c.size(), 2);
            QCOMPARE(c.at(0), c.at(1));
            seen.insert(c);
        }
        QCOMPARE(seen.size(), cmds.size());
        QCOMPARE(psumon::cmd().toHex(), QByteArray("8181"));
        QCOMPARE(psucfg::replyCmd().toHex(), QByteArray("8282"));
        QCOMPARE(psumon::spec(true).cmd.size(), 2);
        QCOMPARE(psucfg::readReplySpec(true).cmd.size(), 2);
        QCOMPARE(stmota::ackSpec().cmd.size(), 2);
    }

    void stmOtaFramesLayout()
    {
        const QByteArray b = stmota::buildBegin(3, 0x01020304, 0xAABBCCDD);
        QCOMPARE(b.size(), 17);                                   // không còn version u32
        QCOMPARE(b.left(13).toHex(), QByteArray("abcd9090" "03" "01020304" "aabbccdd"));
        QVERIFY(crcOk(b, 4));
        // Vector của firmware (Addr = 1, Size 0x1000, CRC32 DEADBEEF).
        QCOMPARE(stmota::buildBegin(1, 0x1000, 0xDEADBEEF).toHex(' ').toUpper(), QByteArray("AB CD 90 90 01 00 00 10 00 DE AD BE EF 2D 82 E1 E2"));
        QCOMPARE(stmota::buildCtrl(1, stmota::kGetVersion).toHex(' ').toUpper(), QByteArray("AB CD 99 99 01 F1 D1 E1 E2"));

        const QByteArray sv = stmota::buildSetVersion(2, QStringLiteral("PSU_v1.2.3_abc123"));
        QCOMPARE(sv.size(), 41);
        QCOMPARE(sv.left(5).toHex(), QByteArray("abcd9a9a02"));
        QCOMPARE(sv.mid(5, 17), QByteArray("PSU_v1.2.3_abc123"));
        QCOMPARE(sv.mid(22, 15), QByteArray(15, '\0'));           // đệm 00 tới 32 ký tự
        QCOMPARE(sv.right(2).toHex(), QByteArray("e1e2"));
        QVERIFY(crcOk(sv, 4));                                    // CRC từ byte địa chỉ tới hết chuỗi
        QCOMPARE(stmota::parseVersionReply(sv), QStringLiteral("PSU_v1.2.3_abc123"));
        QByteArray cut = sv;
        cut[10] = char(0xFF);                                     // byte ngoài 0x20..0x7E cắt chuỗi tại đó
        QCOMPARE(stmota::parseVersionReply(cut), QStringLiteral("PSU_v"));
        QCOMPARE(stmota::parseVersionReply(FakeStmPsu::versionReply({})), QString());   // chuỗi rỗng = chưa đặt

        // Chuỗi version từ tên file: bỏ thư mục và đuôi; ký tự lạ thành "_" kèm cờ cảnh báo; quá 32 ký tự thì từ chối.
        auto v = stmota::versionFromFileName(QStringLiteral("C:/fw/PSU_v1.2.3_abc1234.bin"));
        QCOMPARE(v.text, QStringLiteral("PSU_v1.2.3_abc1234"));
        QVERIFY(v.error.isEmpty() && !v.replaced);
        v = stmota::versionFromFileName(QStringLiteral("PSU_bản_1.bin"));
        QVERIFY(v.replaced && v.error.isEmpty());
        QCOMPARE(v.text, QStringLiteral("PSU_b_n_1"));
        v = stmota::versionFromFileName(QStringLiteral("0123456789012345678901234567890123.bin"));   // 34 ký tự
        QVERIFY(!v.error.isEmpty());
        QCOMPARE(stmota::versionFromFileName(QStringLiteral("01234567890123456789012345678901.bin")).text.size(), 32);   // đúng 32 thì được
        QVERIFY(stmota::versionFromFileName(QStringLiteral("01234567890123456789012345678901.bin")).error.isEmpty());
        QVERIFY(stmota::versionReplySpec().cmd == QByteArray::fromHex("A9A9") && stmota::versionReplySpec().length == 41);

        const QByteArray d = stmota::buildData(2, 0x0102, QByteArray(10, 'x'));
        QCOMPARE(d.size(), 269);
        QCOMPARE(d.left(9).toHex(), QByteArray("abcd9191" "02" "0102" "000a"));
        QCOMPARE(d.mid(9, 10), QByteArray(10, 'x'));
        QCOMPARE(quint8(d.at(19)), quint8(0xFF));                 // chunk cuối đệm 0xFF
        QVERIFY(crcOk(d, 4));

        for (quint8 code : {stmota::kEnd, stmota::kCommit, stmota::kInfo, stmota::kErase, stmota::kEnterRec, stmota::kGetVersion}) {
            const QByteArray c = stmota::buildCtrl(5, code);
            QCOMPARE(c.size(), 9);
            QCOMPARE(c.left(5), stmota::cmdBytes(code).prepend(QByteArray::fromHex("abcd")).append(char(5)));
            QVERIFY(crcOk(c, 4));
        }
        QCOMPARE(stmota::buildCtrl(5, stmota::kEnterRec).left(5).toHex(), QByteArray("abcd989805"));   // ENTER_REC = 98 98
        QCOMPARE(stmota::kMaxImageBytes, 639 * 1024);
    }

    void stmOtaAckParses()
    {
        core::FrameRegistry registry;
        QVERIFY(registry.add(stmota::ackSpec()));
        QByteArray ack(17, 0);
        ack.replace(2, 2, stmota::cmdBytes(stmota::kAck));
        ack[4] = char(3);                       // địa chỉ PSU
        ack[5] = char(stmota::kInfo);           // ack_cmd vẫn là mã 1 byte
        ack[6] = char(stmota::Ok);
        ack.replace(7, 4, QByteArray::fromHex("0000002A"));
        ack[11] = 'R';
        core::seal(ack, 4);

        core::FrameParser parser(&registry);
        QList<core::Frame> got;
        parser.feed(ack, [&](const core::Frame &f) { got << f; });
        QCOMPARE(got.size(), 1);
        const stmota::Ack a = stmota::parseAck(got.first().raw);
        QCOMPARE(a.addr, quint8(3));
        QCOMPARE(a.ackCmd, stmota::kInfo);
        QCOMPARE(a.status, quint8(stmota::Ok));
        QCOMPARE(a.info, quint32(42));
        QCOMPARE(a.slot, 'R');
    }

    void fpgaStatusCarriesVersionAndWriteVersionFrame()
    {
        namespace fo = proto::fpgaota;
        QCOMPARE(fo::versionFromFileName("C:/x/20261013.bin"), quint32(20261013));
        QCOMPARE(fo::versionFromFileName("2026101302.bin"), quint32(2026101302)); // cùng ngày, thêm số thứ tự
        QCOMPARE(fo::versionFromFileName("v1.2.bin"), quint32(0));
        QCOMPARE(fo::versionFromFileName("20261013_2.bin"), quint32(0));
        QCOMPARE(fo::versionFromFileName("99999999999.bin"), quint32(0));          // quá 32 bit
        QCOMPARE(fo::versionBytes(20261013), QByteArray::fromHex("01352895"));
        QCOMPARE(fo::versionValue(fo::versionBytes(2026101302)), quint32(2026101302));
        QCOMPARE(fo::versionText(fo::versionBytes(20261013)), QString("20261013"));
        QCOMPARE(fo::versionText(QByteArray(4, '\0')), QString());
        QCOMPARE(fo::versionText(QByteArray(4, char(0xFF))), QString());

        core::FrameRegistry registry;
        QVERIFY(services::FpgaOta::registerFrames(registry));
        QByteArray reply(40, '\0');
        reply[0] = char(0xAB); reply[1] = char(0xCD); reply[2] = reply[3] = char(0x99);
        reply[4] = 1; reply[5] = 2;
        reply.replace(18, 4, fo::versionBytes(20261013));
        reply[38] = char(0xE1); reply[39] = char(0xE2);
        core::seal(reply, 4);
        core::FrameParser parser(&registry);
        QList<core::Frame> got;
        parser.feed(reply, [&](const core::Frame &f) { got << f; });
        QCOMPARE(got.size(), 1);
        const fo::Status st = fo::parseStatus(got.first().raw);
        QCOMPARE(st.code, quint8(2));
        QCOMPARE(fo::versionValue(st.version), quint32(20261013));

        const QByteArray w = fo::buildWriteVersion(2, 5, fo::versionBytes(20261014));
        QCOMPARE(w.size(), 269);
        QCOMPARE(w.mid(2, 2), QByteArray::fromHex("4444"));
        QCOMPARE(quint8(w[4]), quint8(2));
        QCOMPARE(quint8(w[5]), quint8(5));
        QCOMPARE(fo::versionValue(w.mid(6, 4)), quint32(20261014));
        QCOMPARE(w.right(2), QByteArray::fromHex("E1E2"));
        const quint16 crc = core::crc16(reinterpret_cast<const quint8 *>(w.constData()) + 4, 269 - 8);
        QCOMPARE(quint8(w[265]), quint8(crc >> 8));
        QCOMPARE(quint8(w[266]), quint8(crc & 0xFF));
    }

    // Nạp code: các gói đi liên tiếp, chỉ hỏi 0x88 sau gói cuối (cả broadcast lẫn gửi riêng).
    void fpgaLoadQueriesOnlyAfterLastPacket_data()
    {
        QTest::addColumn<bool>("broadcast");
        QTest::newRow("broadcast") << true;
        QTest::newRow("unicast") << false;
    }

    void fpgaLoadQueriesOnlyAfterLastPacket()
    {
        QFETCH(bool, broadcast);
        namespace fo = proto::fpgaota;
        core::FrameRegistry registry;
        services::FpgaOta::registerFrames(registry);
        auto *tp = new FakeTransport;
        core::Link link("service", tp, &registry);
        link.start();
        QByteArray status(40, '\0');                          // trả lời 99 99 mọi lệnh hỏi 0x88
        status[2] = status[3] = char(0x99);
        status[38] = char(0xE1); status[39] = char(0xE2);
        core::seal(status, 4);
        tp->onWrite = [&](const QByteArray &d) { if (d.size() == 269 && quint8(d[2]) == 0x88) tp->injectLater(status); };

        services::FpgaOta ota(&link);
        ota.setNodes({{0, 0}, {0, 1}});
        ota.checkOnline();
        QTRY_VERIFY(!ota.busy());
        QCOMPARE(ota.nodes().size(), 2);

        services::FpgaOta::Options o;
        o.broadcast = broadcast;
        o.packetGapMs = 0;
        tp->written.clear();
        ota.load(QByteArray(256 * 3 - 10, 'x'), o);              // 3 gói
        QTRY_VERIFY_WITH_TIMEOUT(!ota.busy(), 3000);

        QList<quint8> cmds;                                      // chuỗi lệnh đã gửi
        for (const QByteArray &d : tp->written) cmds << quint8(FakeTransport::unwrapped(d)[2]);
        const int loads = broadcast ? 3 : 6;                     // gửi riêng: 3 gói x 2 TRB
        QCOMPARE(cmds.mid(0, loads), QList<quint8>(loads, 0x55));   // toàn bộ gói đi trước, không xen lệnh hỏi
        QCOMPARE(cmds.mid(loads), (QList<quint8>{0x88, 0x88}));     // rồi mới hỏi từng TRB
    }

    // Cấu hình PSU: thanh ghi nhập được hexa 0x... hoặc số nguyên; số 0 đứng đầu là thập phân; trường có dấu nhận số âm.
    void psuConfigInputParsing()
    {
        const auto &t = proto::psucfg::table();
        const proto::Field *reg = nullptr, *thr = nullptr, *cur = nullptr;
        for (const proto::Field &f : t.fields()) {
            if (!reg && f.hex && f.size == 2) reg = &f;
            if (!thr && !f.hex && !f.isSigned && f.size == 2) thr = &f;
            if (!cur && f.isSigned) cur = &f;
        }
        QVERIFY(reg && thr && cur);
        double v = -1;
        QVERIFY(proto::parseFieldInput(*reg, "0x1A2B", v)); QCOMPARE(v, 6699.0);
        QVERIFY(proto::parseFieldInput(*reg, "6699", v));   QCOMPARE(v, 6699.0);
        QVERIFY(!proto::parseFieldInput(*reg, "0x10000", v));
        QVERIFY(proto::parseFieldInput(*thr, "010", v));    QCOMPARE(v, 10.0);   // không phải bát phân
        QVERIFY(proto::parseFieldInput(*thr, " 65535 ", v)); QCOMPARE(v, 65535.0);
        QVERIFY(!proto::parseFieldInput(*thr, "65536", v));
        QVERIFY(!proto::parseFieldInput(*thr, "-1", v));
        QVERIFY(!proto::parseFieldInput(*thr, "abc", v));
        QVERIFY(!proto::parseFieldInput(*thr, "", v));
        QVERIFY(proto::parseFieldInput(*cur, "-5", v));     QCOMPARE(v, -5.0);   // 24 bit có dấu
        QVERIFY(proto::parseFieldInput(*cur, "0xFFFFFF", v)); QCOMPARE(v, -1.0);
        QVERIFY(!proto::parseFieldInput(*cur, "8388608", v));
        QVERIFY(proto::parseFieldInput(*cur, "-8388608", v)); QCOMPARE(v, -8388608.0);
    }

    // Nạp code ACTL: cùng bản tin như TRB nhưng DEV = 0x06, địa chỉ 00 00, luôn gửi riêng (không broadcast).
    void actlOtaUsesDevice06AndAddressZero()
    {
        namespace fo = proto::fpgaota;
        core::FrameRegistry registry;
        services::FpgaOta::registerFrames(registry);
        auto *tp = new FakeTransport;
        core::Link link("service", tp, &registry);
        link.start();
        QByteArray status(40, '\0');
        status[2] = status[3] = char(0x99);
        status[38] = char(0xE1); status[39] = char(0xE2);
        core::seal(status, 4);
        tp->onWrite = [&](const QByteArray &d) { if (d.size() == 272 && quint8(d[2]) == 0x06 && quint8(d[5]) == 0x88) tp->injectLater(status); };

        services::FpgaOta ota(&link, proto::gwhdr::Actl);
        ota.setNodes({{0, 0}});
        ota.checkOnline();
        QTRY_VERIFY(!ota.busy());
        QVERIFY(ota.nodes().at(0).online);

        services::FpgaOta::Options o;
        o.broadcast = true;                                      // bị bỏ qua với ACTL
        o.packetGapMs = 0;
        tp->written.clear();
        ota.load(QByteArray(300, 'x'), o);
        QTRY_VERIFY_WITH_TIMEOUT(!ota.busy(), 3000);
        QVERIFY(!tp->written.isEmpty());
        for (const QByteArray &d : tp->written) {
            QCOMPARE(quint8(d[2]), quint8(0x06));                // DEV = ACTL
            QCOMPARE((quint8(d[3]) << 8) | quint8(d[4]), d.size());   // LEN = tổng độ dài khung
            const QByteArray raw = d.left(2) + d.mid(5);              // bỏ DEV + LEN
            QCOMPARE(quint8(raw[4]), quint8(0x00));              // địa chỉ 00 00
            QCOMPARE(quint8(raw[5]), quint8(0x00));
        }
        QCOMPARE(quint8(tp->written.first()[5]), quint8(0x55));
    }

    // Trình tự mới: INFO (app, slot A) -> ENTER_REC -> hỏi INFO tới khi slot R -> ERASE -> BEGIN -> DATA... -> END -> COMMIT.
    void stmOtaEntersRecoveryThenErasesAndFlashes()
    {
        core::FrameRegistry registry;
        QVERIFY(services::StmOta::registerFrames(registry));
        auto *tp = new FakeTransport;
        core::Link link("service", tp, &registry);
        link.start();
        FakeStmPsu psu;
        psu.attach(tp);
        services::StmOta ota(&link);
        QSignalSpy info(&ota, &services::StmOta::deviceInfo), fin(&ota, &services::StmOta::deviceFinished);
        QSignalSpy ver(&ota, &services::StmOta::deviceVersion);
        ota.start({3}, QByteArray(300, 'b'), QStringLiteral("PSU_v1.2.3_abc123"));   // 300 byte = 2 gói
        QTRY_VERIFY_WITH_TIMEOUT(!ota.busy(), 8000);
        // SET_VERSION ngay sau BEGIN; sau COMMIT hỏi INFO (slot A) rồi GET_VERSION.
        const QList<quint8> expect{stmota::kInfo, stmota::kEnterRec, stmota::kInfo, stmota::kErase, stmota::kBegin, stmota::kSetVersion,
                                   stmota::kData, stmota::kData, stmota::kEnd, stmota::kCommit, stmota::kInfo, stmota::kGetVersion};
        QCOMPARE(psu.cmds, expect);
        QCOMPARE(psu.lastBegin.size(), 17);                                 // BEGIN không còn version
        QCOMPARE(psu.pendingVersion, QStringLiteral("PSU_v1.2.3_abc123"));
        QCOMPARE(info.first().at(1).toChar().toLatin1(), 'A');             // INFO đầu: app
        QCOMPARE(info.first().at(2).toUInt(), 0x80u);                       // trial: đã xác nhận
        QCOMPARE(info.at(1).at(1).toChar().toLatin1(), 'R');                // INFO sau reset: recovery
        QCOMPARE(info.last().at(1).toChar().toLatin1(), 'A');               // INFO sau COMMIT: app mới
        QCOMPARE(ver.size(), 1);
        QCOMPARE(ver.first().at(1).toString(), QStringLiteral("PSU_v1.2.3_abc123"));   // GET_VERSION đọc lại đúng chuỗi đã gửi
        QCOMPARE(fin.size(), 1);
        QVERIFY(fin.first().at(1).toBool());
        QVERIFY(fin.first().at(2).toString().contains("khớp"));
        QVERIFY(psu.erased);
    }

    void stmOtaSkipsEnterRecWhenAlreadyInRecovery()
    {
        core::FrameRegistry registry;
        services::StmOta::registerFrames(registry);
        auto *tp = new FakeTransport;
        core::Link link("service", tp, &registry);
        link.start();
        FakeStmPsu psu;
        psu.slot = 'R';                                                     // board mới / app hỏng: đã ở recovery
        psu.silentInfos = 2;                                                // vừa cấp nguồn lại: hai INFO đầu chưa được trả lời, phần mềm hỏi lặp lại
        psu.attach(tp);
        services::StmOta ota(&link);
        QSignalSpy fin(&ota, &services::StmOta::deviceFinished);
        ota.start({3}, QByteArray(100, 'a'), QStringLiteral("v1"));
        QTRY_VERIFY_WITH_TIMEOUT(!ota.busy(), 8000);
        const QList<quint8> expect{stmota::kInfo, stmota::kInfo, stmota::kInfo, stmota::kErase, stmota::kBegin, stmota::kSetVersion, stmota::kData,
                                   stmota::kEnd, stmota::kCommit, stmota::kInfo, stmota::kGetVersion};
        QCOMPARE(psu.cmds, expect);                                         // không có ENTER_REC
        QVERIFY(fin.first().at(1).toBool());
    }

    void stmOtaFailuresAreReportedAndNothingIsErasedForBadImage()
    {
        core::FrameRegistry registry;
        services::StmOta::registerFrames(registry);
        auto *tp = new FakeTransport;
        core::Link link("service", tp, &registry);
        link.start();
        FakeStmPsu psu;
        psu.attach(tp);
        services::StmOta ota(&link);
        QSignalSpy fin(&ota, &services::StmOta::deviceFinished);

        ota.start({3}, {}, QStringLiteral("v1"));                                        // chưa chọn file: không ENTER_REC, không xóa app
        QTRY_VERIFY_WITH_TIMEOUT(!ota.busy(), 3000);
        QVERIFY(!fin.last().at(1).toBool());
        QCOMPARE(psu.cmds, (QList<quint8>{stmota::kInfo}));
        psu.cmds.clear();
        ota.start({3}, QByteArray(stmota::kMaxImageBytes + 1, 'x'), QStringLiteral("v1"));   // quá 639 KB
        QTRY_VERIFY_WITH_TIMEOUT(!ota.busy(), 3000);
        QVERIFY(!fin.last().at(1).toBool());
        QVERIFY(fin.last().at(2).toString().contains("639"));
        QCOMPARE(psu.cmds, (QList<quint8>{stmota::kInfo}));
        QCOMPARE(psu.slot, 'A');

        psu.cmds.clear();
        psu.enterStatus = stmota::Refused;                                  // còn cụm chưa OFF: ENTER_REC bị từ chối, app vẫn chạy
        ota.start({3}, QByteArray(100, 'a'), QStringLiteral("v1"));
        QTRY_VERIFY_WITH_TIMEOUT(!ota.busy(), 3000);
        QVERIFY(!fin.last().at(1).toBool());
        QVERIFY(fin.last().at(2).toString().contains("ENTER_REC") && fin.last().at(2).toString().contains("DCM"));
        QCOMPARE(psu.slot, 'A');

        psu.enterStatus = stmota::Ok;                                       // vào được recovery nhưng xóa lỗi
        psu.eraseStatus = stmota::EraseFail;
        ota.start({3}, QByteArray(100, 'a'), QStringLiteral("v1"));
        QTRY_VERIFY_WITH_TIMEOUT(!ota.busy(), 6000);
        QVERIFY(!fin.last().at(1).toBool());
        QVERIFY(fin.last().at(2).toString().contains("xóa"));

        // Firmware cũ không biết SET_VERSION: không ACK, thử 3 lần rồi dừng và báo (không nạp tiếp ảnh không version).
        psu.eraseStatus = stmota::Ok;
        psu.ignoreSetVersion = true;
        psu.cmds.clear();
        ota.start({3}, QByteArray(100, 'a'), QStringLiteral("v1"));
        QTRY_VERIFY_WITH_TIMEOUT(!ota.busy(), 8000);
        QVERIFY(!fin.last().at(1).toBool());
        QVERIFY(fin.last().at(2).toString().contains("SET_VERSION"));
        QCOMPARE(psu.cmds.count(stmota::kSetVersion), 3);
        QCOMPARE(psu.cmds.count(stmota::kData), 0);
        psu.ignoreSetVersion = false;

        // Version đọc lại không khớp chuỗi đã gửi: báo lỗi (ảnh đã kích hoạt).
        psu.slot = 'R';
        psu.mangleVersion = QStringLiteral("khac");
        ota.start({3}, QByteArray(100, 'a'), QStringLiteral("v1"));
        QTRY_VERIFY_WITH_TIMEOUT(!ota.busy(), 8000);
        QVERIFY(!fin.last().at(1).toBool());
        QVERIFY(fin.last().at(2).toString().contains("không khớp"));
        psu.mangleVersion.clear();

        // Không có version (chuỗi rỗng): bỏ qua SET_VERSION, vẫn nạp được.
        psu.slot = 'R';
        psu.cmds.clear();
        ota.start({3}, QByteArray(100, 'a'), QString());
        QTRY_VERIFY_WITH_TIMEOUT(!ota.busy(), 8000);
        QVERIFY(fin.last().at(1).toBool());
        QCOMPARE(psu.cmds.count(stmota::kSetVersion), 0);

        QCOMPARE(stmota::statusText(stmota::NotErased), QStringLiteral("chưa ERASE vùng app"));
        QVERIFY(stmota::statusText(stmota::NotRecovery).contains("recovery"));
        QVERIFY(stmota::statusText(stmota::WrongSlot).contains("Reset_Handler"));
    }

    void stmOtaInfoOnly()
    {
        core::FrameRegistry registry;
        services::StmOta::registerFrames(registry);
        auto *tp = new FakeTransport;
        core::Link link("service", tp, &registry);
        link.start();
        FakeStmPsu psu;
        psu.attach(tp);
        services::StmOta ota(&link);
        QSignalSpy fin(&ota, &services::StmOta::deviceFinished), ver(&ota, &services::StmOta::deviceVersion);
        psu.runningVersion = QStringLiteral("PSU_v1.0.0_aaaaaaa");
        ota.queryInfo({3});
        QTRY_VERIFY_WITH_TIMEOUT(!ota.busy(), 3000);
        QVERIFY(fin.first().at(1).toBool());
        QCOMPARE(psu.cmds, (QList<quint8>{stmota::kInfo, stmota::kGetVersion}));   // chỉ đọc: INFO rồi GET_VERSION, không đổi gì
        QCOMPARE(ver.first().at(1).toString(), QStringLiteral("PSU_v1.0.0_aaaaaaa"));
        QVERIFY(fin.first().at(2).toString().contains("PSU_v1.0.0_aaaaaaa"));
    }

    void allFramesCanBeRegistered()
    {
        core::FrameRegistry registry;
        QVERIFY(services::TrbMonitor::registerFrames(registry, true));
        QVERIFY(services::TrbConfig::registerFrames(registry, true));
        QVERIFY(services::PsuMonitor::registerFrames(registry, true));
        QVERIFY(services::PsuConfig::registerFrames(registry, true));
        QVERIFY(services::FpgaOta::registerFrames(registry));
        QVERIFY(services::StmOta::registerFrames(registry));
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

    void configWriteVerifyAndThresholds()
    {
        core::FrameRegistry registry;
        services::PsuConfig::registerFrames(registry, true);
        auto *tp = new FakeTransport;
        core::Link link("service", tp, &registry);
        link.start();
        FakePsu psu;
        psu.attach(tp);

        model::Thresholds thr(&psumon::table());
        services::PsuConfig cfg(&link, &thr, QString(), 500, 0);
        QSignalSpy finished(&cfg, &services::PsuConfig::finished);
        QSignalSpy device(&cfg, &services::PsuConfig::deviceFinished);

        QList<double> v = psucfg::defaultValues();
        const int maxIdx = psucfg::table().indexOf("Cụm 3 - Ngưỡng", "TEMP_ADC2_MAX");
        const int minIdx = psucfg::table().indexOf("Cụm 3 - Ngưỡng", "TEMP_ADC2_MIN");
        v[maxIdx] = 3000;
        v[minIdx] = 200;
        cfg.writeFull(2, v);
        QVERIFY(finished.wait(3000));
        QCOMPARE(finished.last().at(0).toInt(), 1);
        QCOMPARE(finished.last().at(1).toInt(), 0);
        QVERIFY2(device.last().at(1).toBool(), qPrintable(device.last().at(2).toString()));
        QCOMPARE(psu.config.value(2), v);
        QVERIFY(cfg.cached(2) && *cfg.cached(2) == v);

        const int mon = psumon::clusterField(2, psumon::TempAdc2);
        QCOMPARE(thr.get(2, 0, mon).min, 200.0);
        QCOMPARE(thr.get(2, 0, mon).max, 3000.0);
        QVERIFY(!thr.get(3, 0, mon).isSet());                 // PSU khác không bị ảnh hưởng
    }

    // PSU không phản hồi lệnh ghi: chờ writeGap (mặc định 3 s) rồi mới chủ động gửi 03 03 hỏi lại.
    void configWaitsAfterWriteBeforeAskingBack()
    {
        core::FrameRegistry registry;
        services::PsuConfig::registerFrames(registry, true);
        auto *tp = new FakeTransport;
        core::Link link("service", tp, &registry);
        link.start();
        FakePsu psu;
        psu.attach(tp);
        QList<QPair<QByteArray, qint64>> seen;
        QElapsedTimer clock;
        clock.start();
        auto inner = tp->onWrite;
        tp->onWrite = [&](const QByteArray &d) { seen << qMakePair(d.mid(2, 2), clock.elapsed()); inner(d); };
        model::Thresholds thr(&psumon::table());
        services::PsuConfig cfg(&link, &thr, QString(), 500, 400);
        QSignalSpy finished(&cfg, &services::PsuConfig::finished);
        cfg.writeFull(2, psucfg::defaultValues());
        QVERIFY(finished.wait(5000));
        qint64 writeAt = -1, readAfter = -1;
        for (const auto &e : seen) {
            if (e.first == psucfg::writeCmd()) writeAt = e.second;
            else if (e.first == psucfg::readCmd() && writeAt >= 0 && readAfter < 0) readAfter = e.second;
        }
        QVERIFY(writeAt >= 0 && readAfter >= 0);
        QVERIFY2(readAfter - writeAt >= 380, qPrintable(QString::number(readAfter - writeAt)));   // chờ ~400 ms giữa lệnh ghi và lệnh hỏi
    }

    // Boot FPGA: sau lệnh boot chờ bootWaitMs (người dùng đặt, mặc định 10 s) rồi mới hỏi 0x88.
    void fpgaWaitsConfiguredTimeAfterBootBeforeQuery()
    {
        QCOMPARE(services::FpgaOta::Options().bootWaitMs, 10000);
        core::FrameRegistry registry;
        services::FpgaOta::registerFrames(registry);
        auto *tp = new FakeTransport;
        core::Link link("service", tp, &registry);
        link.start();
        QByteArray status(40, '\0');
        status[2] = status[3] = char(0x99);
        status[38] = char(0xE1); status[39] = char(0xE2);
        core::seal(status, 4);
        QList<QPair<quint8, qint64>> seen;
        QElapsedTimer clock;
        clock.start();
        tp->onWrite = [&](const QByteArray &d) {
            seen << qMakePair(quint8(d[2]), clock.elapsed());
            if (d.size() == 269 && quint8(d[2]) == 0x88) tp->injectLater(status);
        };
        services::FpgaOta ota(&link);
        ota.setNodes({{0, 0}});
        ota.checkOnline();
        QTRY_VERIFY(!ota.busy());
        seen.clear();
        services::FpgaOta::Options o;
        o.broadcast = false;
        o.bootWaitMs = 400;
        ota.bootAndVerify(o);
        QTRY_VERIFY_WITH_TIMEOUT(!ota.busy(), 5000);
        qint64 bootAt = -1, queryAt = -1;
        for (const auto &e : seen) {
            if (e.first == 0xAA && bootAt < 0) bootAt = e.second;
            else if (e.first == 0x88 && bootAt >= 0 && queryAt < 0) queryAt = e.second;
        }
        QVERIFY(bootAt >= 0 && queryAt >= 0);
        QVERIFY2(queryAt - bootAt >= 380, qPrintable(QString::number(queryAt - bootAt)));
    }

    void configVerifyDetectsMismatch()
    {
        core::FrameRegistry registry;
        services::PsuConfig::registerFrames(registry, true);
        auto *tp = new FakeTransport;
        core::Link link("service", tp, &registry);
        link.start();
        FakePsu psu;
        psu.corruptField = 5;
        psu.attach(tp);

        model::Thresholds thr(&psumon::table());
        services::PsuConfig cfg(&link, &thr, QString(), 500, 0);
        QSignalSpy finished(&cfg, &services::PsuConfig::finished);
        QSignalSpy device(&cfg, &services::PsuConfig::deviceFinished);
        cfg.writeFull(1, psucfg::defaultValues());
        QVERIFY(finished.wait(3000));
        QCOMPARE(finished.last().at(1).toInt(), 1);
        QVERIFY(device.last().at(2).toString().contains("KHÔNG khớp"));
    }

    void configWriteFullToManyDevices()
    {
        core::FrameRegistry registry;
        services::PsuConfig::registerFrames(registry, true);
        auto *tp = new FakeTransport;
        core::Link link("service", tp, &registry);
        link.start();
        FakePsu psu;
        psu.attach(tp);
        psu.config[2] = QList<double>(psucfg::table().size(), 9.0);   // cấu hình cũ phải bị ghi đè hoàn toàn

        model::Thresholds thr(&psumon::table());
        services::PsuConfig cfg(&link, &thr, QString(), 500, 0);
        QSignalSpy finished(&cfg, &services::PsuConfig::finished);

        const QList<double> v = psucfg::defaultValues();
        cfg.writeFullMany({1, 2, 3}, v);
        QVERIFY(finished.wait(5000));
        QCOMPARE(finished.last().at(0).toInt(), 3);
        QCOMPARE(finished.last().at(1).toInt(), 0);
        for (int a : {1, 2, 3}) QCOMPARE(psu.config.value(a), v);
    }

    void configReadTimeoutAndBatchApply()
    {
        core::FrameRegistry registry;
        services::PsuConfig::registerFrames(registry, true);
        auto *tp = new FakeTransport;
        core::Link link("service", tp, &registry);
        link.start();
        FakePsu psu;
        psu.attach(tp);

        // PSU 1 và 2 có cấu hình khác nhau; PSU 4 không trả lời.
        QList<double> a = psucfg::defaultValues(), b = a;
        const int ina = psucfg::table().indexOf("INA", "INA2_SHUNT_CAL");
        const int tmr = psucfg::table().indexOf("Cụm 4 - XDP", "V_TMR");
        a[ina] = 111;
        b[ina] = 222;
        psu.config[1] = a;
        psu.config[2] = b;

        model::Thresholds thr(&psumon::table());
        services::PsuConfig cfg(&link, &thr, QString(), 200, 0);
        QSignalSpy finished(&cfg, &services::PsuConfig::finished);

        cfg.applyChanges({1, 2, 4}, {{tmr, 0x1234}});
        QVERIFY(finished.wait(5000));
        QCOMPARE(finished.last().at(0).toInt(), 2);
        QCOMPARE(finished.last().at(1).toInt(), 1);
        QCOMPARE(psu.config[1].at(tmr), double(0x1234));
        QCOMPARE(psu.config[2].at(tmr), double(0x1234));
        QCOMPARE(psu.config[1].at(ina), 111.0);   // trường không sửa được giữ nguyên theo từng PSU
        QCOMPARE(psu.config[2].at(ina), 222.0);
        QVERIFY(!psu.config.contains(4));
    }
};

QTEST_MAIN(PsuTest)
#include "psu_test.moc"
