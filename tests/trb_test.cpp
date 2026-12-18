// Test phần TRB: bảng trường và khung bản tin, tách khung, giám sát, cảnh báo, điều khiển, cấu hình
// (qua Link với TRB giả lập), ngưỡng, log CSV.
#include "../core/frame_parser.h"
#include "../core/link.h"
#include "../model/device_store.h"
#include "../model/thresholds.h"
#include "../proto/trb_calib_proto.h"
#include "../proto/trb_config_proto.h"
#include "../proto/trb_control_proto.h"
#include "../proto/beam_eth_proto.h"
#include "../proto/trb_monitor_proto.h"
#include "../services/alarm_engine.h"
#include "../sim/sim_world.h"
#include "../services/log_recorder.h"
#include "../services/beam_logger.h"
#include "../services/beam_monitor.h"
#include "../services/direct_poller.h"
#include "../proto/direct_query_proto.h"
#include "../services/trb_calib.h"
#include "../services/trb_config.h"
#include "../services/trb_control.h"
#include "../services/trb_monitor.h"
#include "../proto/psu_config_proto.h"
#include "../proto/mode_proto.h"
#include "../proto/psu_control_proto.h"
#include "../services/mode_control.h"
#include "../proto/psu_monitor_proto.h"
#include "../proto/stm_ota_proto.h"
#include "../ui/log_filter.h"
#include "test_support.h"
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest>

using namespace proto;
using testsupport::FakeTransport;
using testsupport::crcOk;

namespace {

QByteArray monitorFrame(int mb, int trb, const QList<double> &values)
{
    QByteArray f(trbmon::kLength, 0);
    f[2] = f[3] = char(0x23);
    f[trbmon::kOffMb] = char(mb);
    f[trbmon::kOffTrb] = char(trb);
    trbmon::table().encode(values, f);
    core::seal(f, trbmon::kCrcStart);
    return f;
}

QByteArray configReply(int mb, int trb, const QList<double> &values)
{
    QByteArray f(trbcfg::kLength, 0);
    f[2] = f[3] = char(0xA4);
    f[trbcfg::kOffMb] = char(mb);
    f[trbcfg::kOffTrb] = char(trb);
    trbcfg::table().encode(values, f);
    core::seal(f, 4);
    return f;
}

QList<double> zeros(int n) { return QList<double>(n, 0.0); }

// TRB giả lập trên RS485: nhớ cấu hình đã ghi, trả lời lệnh đọc.
struct FakeTrb {
    QHash<int, QList<double>> config;     // khóa mb << 8 | trb
    int corruptField = -1;                // >= 0: lưu sai trường này để thử đọc lại không khớp
    int writes = 0;
    bool replyToWrite = false;            // true: ghi xong phản hồi A4 như TRB thật (bản đang lưu)

    static int key(int mb, int trb) { return mb << 8 | trb; }

    void attach(FakeTransport *t)
    {
        t->onWrite = [this, t](const QByteArray &raw) {
            const QByteArray &d = raw;
            const int mb = quint8(d.at(4)), trb = quint8(d.at(5));
            if (quint8(d.at(2)) == 0xA1) {
                ++writes;
                config[key(mb, trb)] = trbcfg::table().decode(d);
                if (corruptField >= 0) config[key(mb, trb)][corruptField] += 1;
                if (replyToWrite) t->injectLater(configReply(mb, trb, config.value(key(mb, trb))));
            } else if (quint8(d.at(2)) == 0xA3 && config.contains(key(mb, trb))) {
                t->injectLater(configReply(mb, trb, config.value(key(mb, trb))));
            }
        };
    }
};

struct Rig {
    core::FrameRegistry registry;
    FakeTransport *transport = new FakeTransport;
    core::Link link;
    explicit Rig(const QString &name = "link") : link(name, transport, &registry) {}
};
}

class TrbTest : public QObject {
    Q_OBJECT
private slots:
    void trmStateNames()
    {
        namespace tm = proto::trbmon;
        QCOMPARE(tm::stateName(1), QStringLiteral("power_up"));
        QCOMPARE(tm::stateName(4), QStringLiteral("idle (chờ allow PA)"));
        QCOMPARE(tm::stateName(10), QStringLiteral("process (đang chạy TR)"));
        QCOMPARE(tm::stateName(12), QStringLiteral("tắt VD tạm (allow PA = 0)"));
        QCOMPARE(tm::stateName(0), QStringLiteral("không rõ"));
        QCOMPARE(tm::stateName(13), QStringLiteral("không rõ"));
        for (int c = 1; c <= tm::kNumStates; ++c) QVERIFY(tm::stateKnown(c) && tm::stateName(c) != QStringLiteral("không rõ"));
        QVERIFY(tm::stateIsTrip(11) && !tm::stateIsTrip(10));
    }

    // Beam do ACTL forward: AB CD 05 LEN(47) + 42 byte; bóc ra 3 mẫu (mode 01, 10, 11), loại khung con sai CRC.
    void beamForwardParsedAndPlotted()
    {
        namespace be = proto::beameth;
        be::Params p;
        p.frame[0] = {-12.3, 4.5, 2100, 7};
        p.frame[1] = {0.0, -3276.8, 65535, 255};
        p.frame[2] = {3276.7, 1.0, 0, 0};
        const QByteArray wrapped = proto::gwhdr::addBeam(be::buildFrame(p));      // cùng khung với chiều PC -> Gateway
        QCOMPARE(wrapped.size(), be::kForwardLength);

        int bad = -1;
        const auto s = be::parseForward(wrapped, &bad);
        QCOMPARE(bad, 0);
        QCOMPARE(s.size(), 3);
        QCOMPARE(s[0].esp, -12.3); QCOMPARE(s[0].beta, 4.5); QCOMPARE(s[0].freqMhz, 2100); QCOMPARE(s[0].modeValue, 7); QCOMPARE(s[0].mode, quint8(0x01));
        QCOMPARE(s[1].beta, -3276.8); QCOMPARE(s[1].freqMhz, 65535); QCOMPARE(s[1].mode, quint8(0x10));
        QCOMPARE(s[2].esp, 3276.7); QCOMPARE(s[2].index, 2);

        QByteArray broken = wrapped;
        broken[be::kForwardHeader + 14 + 3] ^= 0x40;                               // hỏng khung con thứ hai
        const auto s2 = be::parseForward(broken, &bad);
        QCOMPARE(s2.size(), 2);
        QCOMPARE(bad, 1);

        core::FrameRegistry registry;
        QVERIFY(services::BeamMonitor::registerFrames(registry));
        QVERIFY(services::TrbMonitor::registerFrames(registry, true));            // không xung đột CMD
        auto *tp = new FakeTransport;
        core::Link link("monitor", tp, &registry);
        link.start();
        services::BeamMonitor mon(&link);
        tp->inject(wrapped.left(20));                                              // nhận làm hai nửa
        tp->inject(wrapped.mid(20));
        tp->inject(broken);
        QCOMPARE(mon.frames(), quint64(2));
        QCOMPARE(mon.badSubFrames(), quint64(1));
        QCOMPARE(mon.series(0).t.size(), 2);
        QCOMPARE(mon.series(1).t.size(), 1);
        QCOMPARE(mon.series(2).freq.last(), 0.0);
        QCOMPARE(mon.series(0).esp.first(), -12.3);
        mon.clear();
        QCOMPARE(mon.frames(), quint64(0));
        QVERIFY(mon.series(0).t.isEmpty());

        // Log CSV: mỗi khung con hợp lệ một dòng; dừng ghi (LogRecorder tắt) thì không ghi; đóng file thì đổi tên.
        QTemporaryDir dir;
        services::LogRecorder rec(dir.path(), 0);
        rec.setRecording(true);
        services::BeamLogger logger(dir.path(), &mon, &rec);
        tp->inject(wrapped);
        QCOMPARE(logger.rows(), quint64(3));
        const QString open = logger.currentFile();
        QVERIFY(open.contains(QStringLiteral("dang-ghi")) && open.endsWith(QStringLiteral(".csv")));
        rec.setRecording(false);                                  // đóng và đổi tên
        QVERIFY(logger.currentFile().isEmpty());
        tp->inject(wrapped);
        QCOMPARE(logger.rows(), quint64(3));
        const QStringList files = QDir(dir.path() + "/beam").entryList({"BEAM_*.csv"});
        QCOMPARE(files.size(), 1);
        QVERIFY(!files.first().contains(QStringLiteral("dang-ghi")));
        QFile f(dir.path() + "/beam/" + files.first());
        QVERIFY(f.open(QIODevice::ReadOnly));
        const QList<QByteArray> lines = f.readAll().split('\n');
        QCOMPARE(lines.size(), 5);                                // tiêu đề + 3 dòng + phần rỗng cuối
        QVERIFY(lines[0].startsWith("time,epoch_ms,mode,esp_deg"));
        QVERIFY(lines[1].contains(",01,-12.3,4.5,2100,7,ABCD"));
        QVERIFY(lines[2].contains(",10,0.0,-3276.8,65535,255,"));
    }

    // ---------- Bố cục bản tin ----------
    void monitorTableLayout()
    {
        const FieldTable &t = trbmon::table();
        QCOMPARE(t.size(), trbmon::kNumFields);
        int end = 6;
        for (const Field &f : t.fields()) {
            QCOMPARE(f.offset, end);
            end += f.size;
        }
        QCOMPARE(end, trbmon::kLength - 4 - 11);              // 11 byte dự phòng rồi CRC, tailer
        QCOMPARE(trbmon::kLength, 310);
        QCOMPARE(t.fields().at(trbmon::kIdxTrm0).name, QStringLiteral("TRM1.I SEN1"));
        QCOMPARE(t.fields().at(trbmon::kIdxTrm0 + trbmon::kTrmFields).offset, 6 + 50);     // TRM2 sau 50 byte
        QCOMPARE(t.fields().at(trbmon::kIdxTrbV).offset, 6 + 4 * 50);
        QCOMPARE(t.fields().at(trbmon::kIdxTrip0).offset, 6 + 4 * 50 + 6);
        QCOMPARE(t.fields().at(trbmon::kIdxInitAdar).offset, 6 + 4 * 50 + 6 + 16 + 4);
        QCOMPARE(t.fields().at(trbmon::kIdxHumidity).size, 2);
        QCOMPARE(t.fields().at(trbmon::kIdxInitData).name, QStringLiteral("INIT DATA"));
        QCOMPARE(t.fields().at(trbmon::kIdxInitData).offset + 1, 240);   // số byte tính từ 1
        QCOMPARE(t.fields().at(trbmon::kIdxInitData).size, 1);
        // INIT DATA: 7 bit liên tiếp, LUT = bit 5, Geometry = bit 6; 0x3F sáng 6 đèn đầu (kể cả LUT), Geometry tắt
        QCOMPARE(trbmon::kNumInitBits, 7);
        const char *names[7] = {"eMMC Init", "DDR3 Calib", "eMMC Config", "Array Calib", "Amp Calib", "LUT", "Geometry"};
        for (int i = 0; i < 7; ++i) {
            QCOMPARE(trbmon::kInitBits[i].bit, i);
            QCOMPARE(QString::fromLatin1(trbmon::kInitBits[i].name), QString::fromLatin1(names[i]));
            QCOMPARE((0x3F >> trbmon::kInitBits[i].bit & 1) != 0, i != 6);
        }
        // Số byte tính từ 1: lỗi 241-264, PERIOD TXEN 265-268, PULSE TXEN 269-270, PERIOD BEAMSYNC 271-274, PULSE BEAMSYNC 275-276, debug 277-295.
        auto first = [&](int idx) { return t.fields().at(idx).offset + 1; };
        QCOMPARE(t.fields().at(trbmon::kIdxErr0).name, QStringLiteral("BẢN TIN LỖI 1"));
        QCOMPARE(first(trbmon::kIdxErr0), 241);
        QCOMPARE(trbmon::kNumErr, 12);
        QCOMPARE(t.fields().at(trbmon::kIdxErr0).size, 2);                                  // mỗi bộ đếm 2 byte
        QCOMPARE(first(trbmon::kIdxErr0 + trbmon::kNumErr - 1), 263);                       // bộ đếm cuối chiếm byte 263-264
        QCOMPARE(t.fields().at(trbmon::kIdxErr0 + trbmon::kNumErr - 1).name, QStringLiteral("BẢN TIN LỖI 12"));
        QCOMPARE(first(trbmon::kIdxPeriodTxen), 265);
        QCOMPARE(t.fields().at(trbmon::kIdxPeriodTxen).size, 4);
        QCOMPARE(first(trbmon::kIdxPulseTxen), 269);
        QCOMPARE(t.fields().at(trbmon::kIdxPulseTxen).size, 2);
        QCOMPARE(first(trbmon::kIdxPeriodBeamsync), 271);
        QCOMPARE(t.fields().at(trbmon::kIdxPeriodBeamsync).size, 4);
        QCOMPARE(first(trbmon::kIdxPulseBeamsync), 275);
        QCOMPARE(t.fields().at(trbmon::kIdxPulseBeamsync).size, 2);
        QCOMPARE(first(trbmon::kIdxDebug0), 277);                                           // 17 trường debug, mỗi trường 1 byte
        QCOMPARE(t.fields().at(trbmon::kIdxDebug0).name, QStringLiteral("MEM_ERR_1"));
        QCOMPARE(t.fields().at(trbmon::kIdxDebug0 + 4).name, QStringLiteral("MEM_ERR_CNT_LO"));
        QCOMPARE(t.fields().at(trbmon::kIdxDebug0 + 5).name, QStringLiteral("BEAM_DONE_CNT"));   // 282-283
        QCOMPARE(first(trbmon::kIdxDebug0 + 5), 282);
        QCOMPARE(t.fields().at(trbmon::kIdxDebug0 + 5).size, 2);
        QCOMPARE(first(trbmon::kIdxDebug0 + 6), 284);                                       // BEAM_NOT_READY_CNT
        QCOMPARE(t.fields().at(trbmon::kIdxDebug0 + 7).name, QStringLiteral("BEAM_LAST_TIME"));
        QCOMPARE(first(trbmon::kIdxDebug0 + 7), 285);                                       // 285-286
        QCOMPARE(t.fields().at(trbmon::kIdxDebug0 + 7).size, 2);
        QCOMPARE(first(trbmon::kIdxDebug0 + trbmon::kNumDebug - 1), 295);
        QCOMPARE(t.fields().at(trbmon::kIdxDebug0 + trbmon::kNumDebug - 1).name, QStringLiteral("STATUS_TEMP"));
        QCOMPARE(t.fields().at(trbmon::kIdxDebug0 + trbmon::kNumDebug - 1).size, 1);
        QCOMPARE(t.size(), trbmon::kNumFields);
    }

    void configTableLayout()
    {
        const FieldTable &t = trbcfg::table();
        int end = 6;
        for (const Field &f : t.fields()) { QCOMPARE(f.offset, end); end += f.size; }
        QCOMPARE(end, trbcfg::kLength - 4);   // bảng phủ kín vùng dữ liệu (byte dự phòng đã thành 23 ô nhập)
        QCOMPARE(t.fields().at(t.indexOf("CAL", "dy")).offset, 6);
        QCOMPARE(t.fields().at(t.indexOf("ADAR 1", "CONFIG_RESET")).offset, 6 + 9);
        QCOMPARE(t.fields().at(t.indexOf("ADAR 2", "CONFIG_RESET")).offset, 6 + 9 + 25);
        QCOMPARE(t.fields().at(t.indexOf("LUT", "TEMP_MAX_LUT")).offset, 6 + 9 + 8 * 25);
        QCOMPARE(t.fields().at(t.indexOf("TRM 1", "I_SEN_1_MAX")).offset, 6 + 9 + 8 * 25 + 28);
        QCOMPARE(t.fields().at(t.indexOf("TRM 2", "I_SEN_1_MAX")).offset, 6 + 9 + 8 * 25 + 28 + 48);
        QCOMPARE(t.fields().at(t.indexOf("GENERAL", "TEMP_TRB_MAX")).offset, 6 + 9 + 8 * 25 + 28 + 4 * 48);
        // DEBUG đã gộp vào GENERAL; PULSE_TR_MIN, PERIOD_TR_MIN, PERIOD_TR_MAX nối ngay sau PERIOD_TR_DEBUG
        QCOMPARE(t.indexOf("DEBUG", "PERIOD_TR_DEBUG"), -1);
        const int dbg = t.indexOf("GENERAL", "PERIOD_TR_DEBUG");
        QCOMPARE(t.fields().at(dbg).size, 4);
        QCOMPARE(t.indexOf("GENERAL", "PULSE_TR_DEBUG") + 1, dbg);
        QCOMPARE(t.indexOf("GENERAL", "PULSE_TR_MIN"), dbg + 1);
        QCOMPARE(t.fields().at(dbg + 1).size, 2);
        QCOMPARE(t.indexOf("GENERAL", "PERIOD_TR_MIN"), dbg + 2);
        QCOMPARE(t.fields().at(dbg + 2).size, 4);
        QCOMPARE(t.indexOf("GENERAL", "PERIOD_TR_MAX"), dbg + 3);
        QCOMPARE(t.fields().at(dbg + 3).size, 4);
        // DUTY_MAX byte 490-491, DELAY_TRIGGER_ADC_TR 492-493 (tính từ 1), rồi 23 byte dự phòng 494..516
        QCOMPARE(t.fields().at(dbg + 3).offset + 4, 489);
        QCOMPARE(t.indexOf("GENERAL", "DUTY_MAX"), dbg + 4);
        QCOMPARE(t.fields().at(dbg + 4).offset, 489);
        QCOMPARE(t.fields().at(dbg + 4).size, 2);
        QCOMPARE(t.indexOf("GENERAL", "DELAY_TRIGGER_ADC_TR"), dbg + 5);
        QCOMPARE(t.fields().at(dbg + 5).offset, 491);
        const int r0 = t.indexOf("RESERVED", "BYTE_494");
        QCOMPARE(r0, dbg + 6);
        QCOMPARE(t.fields().at(r0).offset, 493);
        QVERIFY(t.fields().at(r0).hex);
        QCOMPARE(t.fields().at(r0 + 22).offset + 1, trbcfg::kLength - 4);
        QCOMPARE(trbcfg::kLength, 520);
    }

    void configJsonOldDebugGroupStillLoads()
    {
        QJsonObject old;
        old.insert("DEBUG", QJsonObject{{"PULSE_TR_DEBUG", 7}, {"PERIOD_TR_DEBUG", 900000}});
        QList<double> v = zeros(trbcfg::table().size());
        trbcfg::fromJson(old, v);
        QCOMPARE(v.at(trbcfg::table().indexOf("GENERAL", "PULSE_TR_DEBUG")), 7.0);
        QCOMPARE(v.at(trbcfg::table().indexOf("GENERAL", "PERIOD_TR_DEBUG")), 900000.0);
    }

    void thresholdMapPointsAtRealFields()
    {
        const auto &map = trbcfg::thresholdMap();
        QCOMPARE(map.size(), 4 * (8 + 4 + 4) + 4);   // 4 TRM x (I_SEN + I_SEN_PA + TEMP) + V, I, nhiệt power, nhiệt MCU
        QSet<int> seen;
        for (const auto &m : map) {
            QVERIFY(m.monitorField >= 0 && m.monitorField < trbmon::kNumFields);
            QVERIFY(!seen.contains(m.monitorField));
            seen.insert(m.monitorField);
            QVERIFY(trbcfg::table().fields().at(m.cfgMax).name.endsWith("_MAX"));
            QVERIFY(trbcfg::table().fields().at(m.cfgMin).name.endsWith("_MIN"));
        }
        QVERIFY(seen.contains(trbmon::kIdxTrbV) && seen.contains(trbmon::kIdxMcuTemp));
        QVERIFY(!seen.contains(trbmon::kIdxTrip0));
        // TEMP_TRB dùng chung cho nhiệt độ TRM1..4 (TEMP1..4 của mỗi TRM).
        const int tMax = trbcfg::table().indexOf("GENERAL", "TEMP_TRB_MAX"), tMin = trbcfg::table().indexOf("GENERAL", "TEMP_TRB_MIN");
        int shared = 0;
        for (const auto &m : map) {
            if (m.cfgMax != tMax) continue;
            QCOMPARE(m.cfgMin, tMin);
            QVERIFY(trbmon::table().fields().at(m.monitorField).name.contains("TEMP"));
            ++shared;
        }
        QCOMPARE(shared, 16);
    }

    void encodeDecodeRoundTripIsBigEndian()
    {
        QList<double> v = zeros(trbmon::kNumFields);
        v[trbmon::kIdxTrbV] = 0x1234 * 0.4;                              // TRB.V = raw × 0,4 (V): raw 0x1234
        v[trbmon::kIdxPa] = 0x0A;
        v[trbmon::kIdxTrip0 + 15] = 0xFF;
        const QByteArray f = monitorFrame(3, 5, v);
        QCOMPARE(quint8(f.at(206)), quint8(0x12));
        QCOMPARE(quint8(f.at(207)), quint8(0x34));
        const QList<double> d = trbmon::table().decode(f);
        QCOMPARE(d.size(), v.size());
        for (int i = 0; i < v.size(); ++i) QVERIFY2(qAbs(d.at(i) - v.at(i)) < 0.002, qPrintable(QStringLiteral("trường %1").arg(i)));   // SHT31 và nhiệt độ có lượng tử hóa
    }

    void tripCodeNames()
    {
        // Trip 1-4: vượt max I SEN của TRM1..4; bit 0 = I SEN1, bit 7 = I SEN8
        QCOMPARE(trbmon::tripName(0), QStringLiteral("Max I SEN TRM1"));
        QCOMPARE(trbmon::tripName(3), QStringLiteral("Max I SEN TRM4"));
        QCOMPARE(trbmon::tripBitName(1, 0), QStringLiteral("TRM2 I SEN1"));
        QCOMPARE(trbmon::tripBitName(2, 7), QStringLiteral("TRM3 I SEN8"));
        // Trip 5: PA của TRM1 (bit 0-3) và TRM2 (bit 4-7); Trip 6: TRM3 và TRM4
        QCOMPARE(trbmon::tripName(4), QStringLiteral("Max PA TRM1-2"));
        QCOMPARE(trbmon::tripBitName(4, 0), QStringLiteral("TRM1 PA1"));
        QCOMPARE(trbmon::tripBitName(4, 3), QStringLiteral("TRM1 PA4"));
        QCOMPARE(trbmon::tripBitName(4, 4), QStringLiteral("TRM2 PA1"));
        QCOMPARE(trbmon::tripBitName(4, 7), QStringLiteral("TRM2 PA4"));
        QCOMPARE(trbmon::tripName(5), QStringLiteral("Max PA TRM3-4"));
        QCOMPARE(trbmon::tripBitName(5, 5), QStringLiteral("TRM4 PA2"));
        // Trip 7: System 1
        QCOMPARE(trbmon::tripName(6), QStringLiteral("System 1"));
        QCOMPARE(trbmon::tripBitName(6, 0), QStringLiteral("TRM temp max"));
        QCOMPARE(trbmon::tripBitName(6, 1), QStringLiteral("TRM temp min"));
        QCOMPARE(trbmon::tripBitName(6, 2), QStringLiteral("V TRB trip max"));
        QCOMPARE(trbmon::tripBitName(6, 3), QStringLiteral("V TRB trip min"));
        QCOMPARE(trbmon::tripBitName(6, 4), QStringLiteral("I TRB trip max"));
        QCOMPARE(trbmon::tripBitName(6, 5), QStringLiteral("I TRB trip min"));
        QVERIFY(trbmon::tripBitName(6, 6).isEmpty() && trbmon::tripBitName(6, 7).isEmpty());
        // Trip 9: System 2 (xung TXEN / BSYNC)
        QCOMPARE(trbmon::tripName(8), QStringLiteral("System 2"));
        const char *const sys2[] = {"Pulse TXEN trip max", "Pulse TXEN trip min", "Period BSYNC trip max", "Period BSYNC trip min",
                                    "Pulse BSYNC trip max", "Pulse BSYNC trip min", "Period TXEN trip max", "Period TXEN trip min"};
        for (int b = 0; b < 8; ++b) QCOMPARE(trbmon::tripBitName(8, b), QString::fromLatin1(sys2[b]));
        // Trip 10-15: như 1-6 nhưng dưới min
        QCOMPARE(trbmon::tripName(9), QStringLiteral("Min I SEN TRM1"));
        QCOMPARE(trbmon::tripName(12), QStringLiteral("Min I SEN TRM4"));
        QCOMPARE(trbmon::tripBitName(12, 7), QStringLiteral("TRM4 I SEN8"));
        QCOMPARE(trbmon::tripName(13), QStringLiteral("Min PA TRM1-2"));
        QCOMPARE(trbmon::tripName(14), QStringLiteral("Min PA TRM3-4"));
        QCOMPARE(trbmon::tripBitName(14, 6), QStringLiteral("TRM4 PA3"));
        // Trip 8, 16 dự phòng
        for (int i : {7, 15}) {
            QCOMPARE(trbmon::tripName(i), QStringLiteral("Dự phòng"));
            QVERIFY(trbmon::tripBitName(i, 0).isEmpty());
        }
        QSet<QString> names;                                    // 14 trip có nghĩa, tên không trùng nhau
        for (int i = 0; i < trbmon::kNumTrip; ++i)
            if (trbmon::tripName(i) != QStringLiteral("Dự phòng")) names.insert(trbmon::tripName(i));
        QCOMPARE(names.size(), 14);
    }

    // ---------- Bản tin Calib ----------
    void calibFrameLayoutAndFile()
    {
        namespace cb = proto::calib;
        cb::Data d;
        d.rxEn = 0x80000001u | (1u << 9);        // kênh 0, 9, 31
        d.txEn = 1u << 24;                       // kênh 24
        d.phaseTx[0] = 11; d.phaseRx[0] = 12; d.ampTx[0] = 13; d.ampRx[0] = 14;
        d.phaseTx[1] = 21; d.phaseRx[1] = 22; d.ampTx[1] = 23; d.ampRx[1] = 24;
        d.phaseTx[31] = 201; d.phaseRx[31] = 202; d.ampTx[31] = 203; d.ampRx[31] = 255;
        const QByteArray f = cb::buildFrame(2, 5, d);
        QCOMPARE(f.size(), 150);
        QCOMPARE(f.left(6).toHex(), QByteArray("abcd18180205"));              // AB CD 18 18 MB TRB
        QCOMPARE(f.right(2).toHex(), QByteArray("e1e2"));
        QVERIFY(crcOk(f, 4));                                                  // CRC phủ từ byte MB (byte 5)
        // RX_CHN_EN byte 7..10 (byte 7 = kênh 24-31, byte 10 = kênh 0-7): kênh 31 -> byte 7 bit 7; kênh 9 -> byte 9 bit 1; kênh 0 -> byte 10 bit 0
        QCOMPARE(f.mid(6, 4).toHex(), QByteArray("80000201"));
        QCOMPARE(f.mid(10, 4).toHex(), QByteArray("01000000"));                // TX: kênh 24 -> byte 11 bit 0
        QCOMPARE(f.mid(14, 4).toHex(), QByteArray("0b0c0d0e"));                // kênh 0: byte 15..18 = phase TX, phase RX, amp TX, amp RX
        QCOMPARE(f.mid(18, 4).toHex(), QByteArray("15161718"));                // kênh 1 từ byte 19
        QCOMPARE(f.mid(138, 4).toHex(), QByteArray("c9cacbff"));               // kênh 31 từ byte 139 tới 142
        QCOMPARE(f.mid(142, 4), QByteArray(4, '\0'));                          // dự phòng 143-146

        cb::Data back;
        QVERIFY(cb::parseFrame(f, back));
        QCOMPARE(back.rxEn, d.rxEn);
        QCOMPARE(back.txEn, d.txEn);
        QCOMPARE(int(back.ampRx[31]), 255);
        QCOMPARE(cb::buildFrame(2, 5, back), f);

        cb::Data fromFile;                                                     // xuất rồi nhập lại file JSON giữ nguyên mọi giá trị
        QVERIFY(cb::fromJson(cb::toJson(d), fromFile).isEmpty());
        QCOMPARE(cb::buildFrame(2, 5, fromFile), f);
        // file hỏng bị từ chối và không ghi đè dữ liệu
        QJsonObject bad = cb::toJson(d);
        QJsonArray ch = bad.value("channels").toArray();
        QJsonObject c0 = ch.at(0).toObject();
        c0["amp_rx"] = 256;
        ch[0] = c0;
        bad["channels"] = ch;
        cb::Data keep = d;
        QVERIFY(cb::fromJson(bad, keep).contains("amp_rx"));
        QCOMPARE(keep.rxEn, d.rxEn);
        QJsonObject badCh = cb::toJson(d);
        badCh["rx_enabled"] = QJsonArray{40};
        QVERIFY(!cb::fromJson(badCh, keep).isEmpty());
        QVERIFY(!cb::fromJson(QJsonObject(), keep).isEmpty());
    }

    // Gửi Calib: khung 150 byte gửi nguyên vẹn qua đường Ethernet (không thêm byte nào), không chờ trả lời.
    void calibServiceSendsPlainFrame()
    {
        Rig rig("monitor");
        rig.link.start();
        services::TrbCalib calib(&rig.link);
        QSignalSpy done(&calib, &services::TrbCalib::commandFinished);
        proto::calib::Data d;
        d.rxEn = 0xF;
        d.phaseTx[3] = 77;
        calib.send(1, 2, d);
        QVERIFY(done.wait(1000));
        QVERIFY(done.last().at(1).toBool());
        QVERIFY(done.last().at(0).toString().contains("MB2 / TRB3"));
        QCOMPARE(rig.transport->written.size(), 1);
        const QByteArray sent = rig.transport->written.first();
        QCOMPARE(sent.size(), 150 + 3);                       // có thêm DEV (01 = TRB) và LEN (2 byte) sau AB CD
        QCOMPARE(sent.left(7).toHex(), QByteArray("abcd0100991818"));   // LEN = 153 = 0x0099
        QCOMPARE(proto::gwhdr::strip(sent), proto::calib::buildFrame(1, 2, d));   // bỏ 3 byte thì ra đúng khung gốc, CRC không đổi
        QVERIFY(testsupport::crcOk(sent, 4 + 3));
        calib.send(proto::calib::kBroadcast, proto::calib::kBroadcast, d);
        QVERIFY(done.wait(1000));
        QVERIFY(done.last().at(0).toString().contains("tất cả TRB"));
        // nhóm log của các khung gửi xuống
        QCOMPARE(ui::classifyFrame(proto::gwhdr::strip(sent)).group, int(ui::LogCalib));
        QCOMPARE(ui::classifyFrame(trbcfg::buildReadRequest(1, 1)).group, int(ui::LogTrbConfig));
    }

    // ---------- Khung điều khiển tổng ----------
    void controlFrameLayout()
    {
        namespace gh = proto::gwhdr;
        // Không còn khung tổng 107 byte có mask: mỗi lệnh điều khiển là một bản tin độc lập, qua Gateway có thêm DEV + LEN sau AB CD.
        {   // CTRL: bit4-5 mode (00 Normal, 01 Debug, 10 Calib), bit6-7 ADC (00 liên tục, 01 trigger theo TR)
            trbctl::ControlCmd m;
            m.mode = trbctl::Mode::Calib; m.adc = trbctl::AdcMode::TriggerTr; m.start = true;
            const QByteArray f = trbctl::buildControl(1, 2, m);
            QCOMPARE(quint8(f.at(7)), quint8(0x02 | 0x20 | 0x40));
            m.mode = trbctl::Mode::Debug; m.adc = trbctl::AdcMode::Continuous;
            QCOMPARE(quint8(trbctl::buildControl(1, 2, m).at(7)), quint8(0x02 | 0x10));
            QVERIFY(m.debug());
            m.mode = trbctl::Mode::Calib;
            QVERIFY(!m.debug());
        }
        const QByteArray a2 = trbctl::buildControl(1, 2, trbctl::ControlCmd{});
        QCOMPARE(a2.size(), 14);
        const QByteArray s = gh::insert(gh::kDevTrbControl, a2);
        QCOMPARE(s.size(), 17);
        QCOMPARE(s.left(5).toHex(), QByteArray("abcd010011"));              // DEV 01 (TRB), LEN = 17
        QCOMPARE(gh::strip(s), a2);
        QVERIFY(testsupport::crcOk(s, 4 + 3));                              // CRC vẫn tính từ byte địa chỉ

        const QByteArray bt = trbctl::buildBeam(0, 0, trbctl::BeamCmd{});    // 14 14, 17 byte
        QCOMPARE(gh::insert(gh::kDevTrbControl, bt).size(), 20);
        QCOMPARE(gh::insert(gh::kDevTrbControl, bt).left(5).toHex(), QByteArray("abcd010014"));

        const QByteArray psu = proto::psuctl::buildControl(3, proto::psuctl::ControlCmd{});   // 13 byte
        const QByteArray sp = gh::insert(gh::kDevPsuControl, psu);
        QCOMPARE(sp.left(5).toHex(), QByteArray("abcd020010"));             // DEV 02 (PSU), LEN = 16
        QCOMPARE(gh::strip(sp), psu);

        const QByteArray beam = proto::beameth::buildFrame(proto::beameth::Params{});         // 42 byte = 3 khung 14 byte
        QCOMPARE(beam.size(), 42);
        const QByteArray sb = gh::insertBeam(beam);
        QCOMPARE(sb.size(), 47);
        QCOMPARE(sb.left(5).toHex(), QByteArray("abcd05002f"));             // AB CD + TYPE 05 + LEN = 47, rồi 42 byte nguyên vẹn
        QCOMPARE(sb.mid(5), beam);
        QCOMPARE(gh::strip(sb), beam);
        gh::Unwrapper u;
        QCOMPARE(u.feed(sb), beam);                                         // Gateway bỏ 5 byte đầu
    }

    // Ngưỡng lưu số thô (như cấu hình, file JSON); get() quy đổi cùng công thức với giá trị giám sát; 0 = tắt phía đó
    void thresholdStoredRawConvertedOnGet()
    {
        model::Thresholds th(&trbmon::table());
        const int trm = trbmon::kIdxTrm0 + 16;                                   // TRM1.TEMP1
        th.set(0, 0, trm, {0xFF80, 4480});                                       // min = signed16 -128, max = 4480
        QCOMPARE(th.getRaw(0, 0, trm).max, 4480.0);
        QCOMPARE(th.get(0, 0, trm).min, -1.0);
        QCOMPARE(th.get(0, 0, trm).max, 35.0);
        th.set(0, 0, trbmon::kIdxMcuTemp, {0, 6400});
        QCOMPARE(th.get(0, 0, trbmon::kIdxMcuTemp).min, 0.0);                    // tắt giữ nguyên 0
        QCOMPARE(th.get(0, 0, trbmon::kIdxMcuTemp).max, 50.0);
        th.set(0, 0, trbmon::kIdxTrbTemp, {0, 65535});
        QVERIFY(qAbs(th.get(0, 0, trbmon::kIdxTrbTemp).max - 130.0) < 1e-9);     // SHT31
        th.set(0, 0, trbmon::kIdxTrbV, {10, 1234});
        QVERIFY(qAbs(th.get(0, 0, trbmon::kIdxTrbV).max - 1234 * 0.4) < 1e-9);   // LTC4260: V = raw × 0,4
        th.set(0, 0, trbmon::kIdxTrip0, {10, 1234});
        QCOMPARE(th.get(0, 0, trbmon::kIdxTrip0).max, 1234.0);                   // trường không có hệ số giữ nguyên
        const model::Limit lim = th.get(0, 0, trbmon::kIdxMcuTemp);
        QVERIFY(lim.violatedBy(51.0));
        QVERIFY(!lim.violatedBy(50.0));
        // file JSON lưu số thô
        QTemporaryDir dir;
        QVERIFY(th.save(dir.path() + "/t.json"));
        QFile f(dir.path() + "/t.json");
        QVERIFY(f.open(QIODevice::ReadOnly));
        QVERIFY2(f.readAll().contains("4480"), "file phải chứa số thô 4480");
        model::Thresholds back(&trbmon::table());
        QVERIFY(back.load(dir.path() + "/t.json"));
        QCOMPARE(back.get(0, 0, trm).max, 35.0);
    }

    // Hệ số quy đổi của sheet "bản tin giám sát TRB": giá trị thô (byte) -> đơn vị thực
    void monitorConversionFactors()
    {
        const FieldTable &t = trbmon::table();
        QByteArray f(trbmon::kLength, '\0');
        auto put = [&](const QString &name, quint32 raw) {
            const Field &fd = t.fields().at(t.indexOf({}, name));
            for (int i = 0; i < fd.size; ++i) f[fd.offset + i] = char(raw >> (8 * (fd.size - 1 - i)) & 0xFF);
        };
        put("TRM1.I SEN1", 1000);      put("TRM2.DET3", 4095);     put("TRM3.I PA2", 1000);    put("TRM4.I LNA", 1000);
        put("TRB.V", 70);              put("TRB.I", 20);
        put("PERIOD TXEN", 50000);     put("PULSE TXEN", 5000);    put("PERIOD BEAMSYNC", 100000); put("PULSE BEAMSYNC", 65535);
        const QList<double> v = t.decode(f);
        auto at = [&](const QString &n) { return v.at(t.indexOf({}, n)); };
        QVERIFY(qAbs(at("TRM1.I SEN1") - 1000 * 2500.0 / 4096 / 0.6) < 1e-9);       // I_SEN: 1,0173 mA / LSB (shunt 30 mΩ × 20 V/V)
        QVERIFY(qAbs(at("TRM1.I SEN1") - 1017.25) < 0.01);
        QVERIFY(qAbs(at("TRM2.DET3") - 4095 * 2.5 / 4096) < 1e-9);                   // detector: V = code × 2,5 / 4096
        QVERIFY(qAbs(at("TRM3.I PA2") - 1000 * 2500.0 / 4096 / 0.337) < 1e-9);       // PA: 1,8110 mA / LSB
        QVERIFY(qAbs(at("TRM4.I LNA") - 1000 * 2500.0 / 4096 / 2.0) < 1e-9);         // LNA: 0,3052 mA / LSB
        QVERIFY(qAbs(at("TRB.V") - 28.0) < 1e-9);                                    // LTC4260 SOURCE: 0,4 V / LSB
        QVERIFY(qAbs(at("TRB.I") - 1000.0) < 1e-9);                                  // LTC4260 SENSE: 50 mA / LSB
        QVERIFY(qAbs(at("PERIOD TXEN") - 1000.0) < 1e-9);                            // 50000 × 20 ns = 1000 µs
        QVERIFY(qAbs(at("PULSE TXEN") - 100.0) < 1e-9);
        QVERIFY(qAbs(at("PERIOD BEAMSYNC") - 2000.0) < 1e-9);
        QVERIFY(qAbs(at("PULSE BEAMSYNC") - 1310.7) < 0.01);                          // bão hòa FFFF = 1,31 ms
        QCOMPARE(t.fields().at(t.indexOf({}, "TRM1.I SEN1")).unit, QStringLiteral("mA"));
        QCOMPARE(t.fields().at(t.indexOf({}, "TRM2.DET3")).unit, QStringLiteral("V"));
        QCOMPARE(t.fields().at(t.indexOf({}, "PERIOD TXEN")).unit, QStringLiteral("µs"));
        // chuỗi hiển thị: trường có đơn vị hiện số thập phân, trường thô hiện nguyên
        QCOMPARE(proto::formatValue(t.fields().at(t.indexOf({}, "TRM1.I SEN1")), 1017.2531), QStringLiteral("1017.3"));
        QCOMPARE(proto::formatValue(t.fields().at(t.indexOf({}, "TRM2.DET3")), 2.49939), QStringLiteral("2.499"));
        QCOMPARE(proto::formatValue(t.fields().at(trbmon::kIdxTrip0), 4.0), QStringLiteral("4"));
    }

    // Nhiệt độ TRM (byte 39-46, 89-96, 139-146, 189-196) và MCU (236-237), đếm từ 1: signed16(raw) / 128
    void temperatureScale()
    {
        const FieldTable &t = trbmon::table();
        QByteArray f(trbmon::kLength, '\0');
        auto put = [&](int byte1, qint16 raw) { f[byte1 - 1] = char(quint16(raw) >> 8); f[byte1] = char(quint16(raw) & 0xFF); };
        put(39, 128);          // TRM1.TEMP1 = 1.0
        put(45, -64);          // TRM1.TEMP4 = -0.5
        put(89, 4480);         // TRM2.TEMP1 = 35.0
        put(195, 3);           // TRM4.TEMP4 = 0.0234375
        put(236, -256);        // TEMP MCU = -2.0
        const QList<double> v = t.decode(f);
        auto at = [&](const QString &name) { for (int i = 0; i < t.size(); ++i) if (t.fields().at(i).name == name) return v.at(i); return -9999.0; };
        QCOMPARE(at(QStringLiteral("TRM1.TEMP1")), 1.0);
        QCOMPARE(at(QStringLiteral("TRM1.TEMP4")), -0.5);
        QCOMPARE(at(QStringLiteral("TRM2.TEMP1")), 35.0);
        QCOMPARE(at(QStringLiteral("TRM4.TEMP4")), 3 * 0.0078125);
        QCOMPARE(at(QStringLiteral("TEMP MCU")), -2.0);
        // SHT31: nhiệt độ power = -45 + 175 * raw / 65535, độ ẩm = 100 * raw / 65535 (không dấu)
        for (int i = 0; i < t.size(); ++i) if (t.fields().at(i).name == QStringLiteral("TRB.TEMP POWER")) { f[t.fields().at(i).offset] = char(0xFF); f[t.fields().at(i).offset + 1] = char(0xFF); }
        for (int i = 0; i < t.size(); ++i) if (t.fields().at(i).name == QStringLiteral("HUMIDITY POWER")) { f[t.fields().at(i).offset] = char(0x80); f[t.fields().at(i).offset + 1] = char(0x00); }
        const QList<double> v2 = t.decode(f);
        auto at2 = [&](const QString &name) { for (int i = 0; i < t.size(); ++i) if (t.fields().at(i).name == name) return v2.at(i); return -9999.0; };
        QVERIFY(qAbs(at2(QStringLiteral("TRB.TEMP POWER")) - 130.0) < 1e-9);           // raw 65535 -> -45 + 175
        QVERIFY(qAbs(at2(QStringLiteral("HUMIDITY POWER")) - 100.0 * 32768 / 65535) < 1e-9);
        QCOMPARE(at(QStringLiteral("TRM1.I SEN1")), 0.0);                 // trường khác vẫn là giá trị thô
    }

    // ---------- Mode ACTL (PC debug -> ACTL) ----------
    void modeFrameLayoutAndService()
    {
        namespace pm = proto::mode;
        const QByteArray dbg = pm::buildFrame(pm::Debug), nor = pm::buildFrame(pm::Normal);
        QCOMPARE(dbg.size(), 13);
        QCOMPARE(dbg.left(8).toHex(), QByteArray("abcd06000d010101"));          // AB CD | 06 | LEN 000D | CMD 0101 | Mode 01
        QCOMPARE(dbg.mid(8, 1).toHex(), QByteArray("00"));                       // dự phòng
        QCOMPARE(dbg.right(2).toHex(), QByteArray("e1e2"));
        QCOMPARE(nor.mid(7, 1).toHex(), QByteArray("00"));                       // Normal = 0
        QVERIFY(crcOk(dbg, pm::kCrcStart));                                     // CRC phủ Mode + dự phòng
        QVERIFY(crcOk(nor, pm::kCrcStart));
        QVERIFY(dbg.mid(9, 2) != nor.mid(9, 2));                                 // CRC phụ thuộc mode
        QCOMPARE((quint8(dbg.at(3)) << 8 | quint8(dbg.at(4))), dbg.size());      // LEN = tổng độ dài
        QVERIFY(proto::gwhdr::strip(dbg).isEmpty());                             // TYPE 06 không phải DEV 01..03, không bị nhận nhầm
        QCOMPARE(int(ui::classifyFrame(dbg).group), int(ui::LogSystem));         // hiện ở mọi trang trong khung hex

        Rig rig("monitor");
        rig.link.start();
        services::ModeControl mc(&rig.link);
        QSignalSpy sent(&mc, &services::ModeControl::modeSent);
        QVERIFY(!mc.hasSent());
        mc.sendMode(pm::Debug);
        QVERIFY(sent.wait(1000));
        QCOMPARE(sent.last().at(0).toInt(), int(pm::Debug));
        QVERIFY(sent.last().at(1).toBool());
        QVERIFY(mc.hasSent());
        QCOMPARE(int(mc.lastSent()), int(pm::Debug));
        QCOMPARE(rig.transport->written.last(), dbg);                            // gửi nguyên khung, không chèn DEV + LEN nữa
    }

    // ---------- Beam Ethernet ----------
    void beamEthFrame()
    {
        namespace be = proto::beameth;
        be::Params p;
        // Mỗi mode có giá trị riêng: mode 01 = (12.3, -4.5, 2400, 5), mode 10 = (-1.0, 0.0, 100, 6), mode 11 = (3276.7, -3276.8, 65535, 255)
        p.frame[0] = {12.3, -4.5, 2400, 5};     // x10 = 123 = 007B (byte thấp trước: 7B 00); -45 = FFD3 (D3 FF); 2400 = 0960 (60 09)
        p.frame[1] = {-1.0, 0.0, 100, 6};
        p.frame[2] = {3276.7, -3276.8, 65535, 255};
        const QByteArray all = be::buildFrame(p);
        QCOMPARE(all.size(), 42);                                        // 3 khung x 14 byte
        const quint8 modes[3] = {0x01, 0x10, 0x11};
        const QByteArray heads[3] = {QByteArray::fromHex("abcd7b00d3ff600905"), QByteArray::fromHex("abcdf6ff0000640006"),
                                     QByteArray::fromHex("abcdff7f0080ffffff")};
        for (int k = 0; k < 3; ++k) {
            const QByteArray f = all.mid(k * 14, 14);
            QCOMPARE(f.left(9), heads[k]);                                            // dữ liệu riêng từng khung, byte 9 = số nhập của khung đó
            QCOMPARE(quint8(f[9]), modes[k]);                                          // byte 10 lần lượt 01, 10, 11
            QCOMPARE(f.right(2).toHex(), QByteArray("efff"));                          // mỗi khung có đuôi EF FF
            // CRC16 từng khung tính từ HEADER tới hết MODE (byte 1..10), ghi byte thấp trước
            const quint16 crc = core::crc16(reinterpret_cast<const quint8 *>(f.constData()), 10);
            QCOMPARE(quint8(f[10]), quint8(crc & 0xFF));
            QCOMPARE(quint8(f[11]), quint8(crc >> 8));
        }
        QVERIFY(all.mid(10, 2) != all.mid(24, 2));                      // CRC khác nhau vì byte 10 khác
        QCOMPARE(be::modeByte(0), quint8(0x01));
        QCOMPARE(be::modeByte(1), quint8(0x10));
        QCOMPARE(be::modeByte(2), quint8(0x11));
        QCOMPARE(be::toTenths(0.3), qint16(3));                          // 0.3 x 10 = 3.0000000000000004 vẫn ra 3
        QCOMPARE(be::toTenths(-3276.8), qint16(-32768));
        QCOMPARE(be::toTenths(3276.7), qint16(32767));

        be::Params bad = p;
        bad.frame[1].esp = 4000;           // vượt giới hạn 16 bit có dấu chia 10, ở khung mode 10
        QVERIFY(be::validate(bad).contains("Mode 10"));
        QVERIFY(be::buildFrame(bad).isEmpty());
        bad = p; bad.frame[2].freqMhz = 70000;
        QVERIFY(!be::validate(bad).isEmpty());
        bad = p; bad.frame[0].modeValue = 256;
        QVERIFY(be::validate(bad).contains("Mode 01"));
    }

    // ---------- Khung điều khiển ----------
    void controlFrame()
    {
        trbctl::ControlCmd c;
        c.paMask = 0x15;       // bit cao hơn 4 bị loại
        c.clearTrip = true;
        c.start = true;
        c.mode = proto::trbctl::Mode::Debug;
        const QByteArray f = trbctl::buildControl(7, 3, c);
        QCOMPARE(f.size(), 14);
        QCOMPARE(f.left(8).toHex(), QByteArray("abcda2a2" "0703" "05" "13"));   // PA=5, clear|start|debug
        QCOMPARE(f.right(2).toHex(), QByteArray("e1e2"));
        QVERIFY(crcOk(f, 4));

        trbctl::ControlCmd stop;                                   // mặc định: Stop, Normal, không xóa trip
        QCOMPARE(quint8(trbctl::buildControl(0, 0, stop).at(7)), quint8(0));
        trbctl::ControlCmd sync;
        sync.beamSync = true;
        QCOMPARE(quint8(trbctl::buildControl(0, 0, sync).at(7)), quint8(0x04));
    }

    void beamFrameAndBroadcast()
    {
        trbctl::BeamCmd b;
        b.phaseTx = 1; b.phaseRx = 2; b.ampTx = 3; b.ampRx = 4; b.chMask = 0xFA; b.adarMask = 0x81;
        const QByteArray f = trbctl::buildBeam(trbctl::kBroadcast, trbctl::kBroadcast, b);
        QCOMPARE(f.size(), 17);
        QCOMPARE(f.left(12).toHex(), QByteArray("abcd1414" "ffff" "01020304" "0a" "81"));  // CH chỉ 4 bit thấp
        QVERIFY(crcOk(f, 4));
    }

    void controlServiceSendsAndReports()
    {
        Rig rig("monitor");
        rig.link.start();
        services::TrbControl control(&rig.link);
        QSignalSpy done(&control, &services::TrbControl::commandFinished);

        trbctl::ControlCmd c;
        c.paMask = 0x03;
        c.start = true;
        control.sendControl(2, 4, c);
        QVERIFY(done.wait(1000));
        QCOMPARE(done.last().at(1).toBool(), true);
        QVERIFY(done.last().at(0).toString().contains("MB3 / TRB5"));
        QVERIFY(done.last().at(0).toString().contains("Start"));
        QCOMPARE(rig.transport->written.size(), 1);
        QCOMPARE(rig.transport->written.first(), proto::gwhdr::insert(proto::gwhdr::Trb, trbctl::buildControl(2, 4, c)));
        QCOMPARE(rig.transport->written.first().size(), 17);          // A2 14 byte + DEV + LEN

        control.sendControl(trbctl::kBroadcast, trbctl::kBroadcast, {});
        QVERIFY(done.wait(1000));
        QVERIFY(done.last().at(0).toString().contains("tất cả TRB"));

        rig.transport->close();                                 // chưa kết nối Gateway: báo không gửi được
        control.sendControl(0, 0, c);
        QVERIFY(done.wait(1000));
        QCOMPARE(done.last().at(1).toBool(), false);
    }

    void onlyOneTrbMayBeInDebug()
    {
        using Check = services::TrbControl::Check;
        Rig rig("monitor");
        rig.link.start();
        services::TrbControl control(&rig.link);
        QSignalSpy done(&control, &services::TrbControl::commandFinished);
        QSignalSpy changed(&control, &services::TrbControl::debugTrbChanged);
        auto settle = [&](int n) { while (done.size() < n) QVERIFY(done.wait(1000)); };

        trbctl::ControlCmd debug;
        debug.mode = proto::trbctl::Mode::Debug;
        debug.paMask = 0x03;
        debug.start = true;
        trbctl::ControlCmd normal;
        QVERIFY(!control.debugTrb().has_value());

        QCOMPARE(control.sendControl(1, 1, debug), Check::Ok);          // TRB đầu tiên được Debug
        settle(1);
        QCOMPARE(control.debugTrb().value(), services::TrbControl::Device(1, 1));
        QCOMPARE(changed.size(), 1);

        const int sent = rig.transport->written.size();
        QCOMPARE(control.sendControl(2, 2, debug), Check::OtherInDebug); // TRB thứ hai bị từ chối, không gửi gì
        QCOMPARE(control.check(2, 2, debug), Check::OtherInDebug);
        QCOMPARE(control.check(2, 2, normal), Check::Ok);               // Normal cho TRB khác vẫn được
        QCOMPARE(control.sendControl(trbctl::kBroadcast, trbctl::kBroadcast, debug), Check::BroadcastDebug);
        QCOMPARE(control.sendControl(0, trbctl::kBroadcast, debug), Check::BroadcastDebug);   // broadcast theo từng MB cũng vậy
        QCOMPARE(rig.transport->written.size(), sent);
        QCOMPARE(control.debugTrb().value(), services::TrbControl::Device(1, 1));

        QCOMPARE(control.sendControl(1, 1, debug), Check::Ok);          // gửi lại cho chính TRB đang Debug thì được
        settle(2);

        // Chuyển Debug sang TRB khác: TRB cũ về Normal (giữ PA, Start), rồi TRB mới sang Debug.
        QCOMPARE(control.sendControlSwitchDebug(2, 2, debug), Check::Ok);
        settle(4);
        QCOMPARE(control.debugTrb().value(), services::TrbControl::Device(2, 2));
        QList<QByteArray> w;                                           // bỏ DEV + LEN của khung A2
        for (const QByteArray &f : rig.transport->written) w << proto::gwhdr::strip(f);
        trbctl::ControlCmd released = debug;
        released.mode = proto::trbctl::Mode::Normal;
        QCOMPARE(w.at(w.size() - 2), trbctl::buildControl(1, 1, released));
        QCOMPARE(w.at(w.size() - 1), trbctl::buildControl(2, 2, debug));
        QCOMPARE(quint8(w.at(w.size() - 2).at(6)), quint8(0x03));       // PA không bị tắt khi thoát Debug
        QCOMPARE(quint8(w.at(w.size() - 2).at(7)), quint8(0x02));       // Start giữ nguyên, không còn bit debug

        QCOMPARE(control.sendControl(2, 2, normal), Check::Ok);         // Normal cho TRB Debug: hết Debug
        settle(5);
        QVERIFY(!control.debugTrb().has_value());
        QCOMPARE(control.sendControl(3, 3, debug), Check::Ok);          // giờ TRB khác được Debug
        settle(6);
        QCOMPARE(control.debugTrb().value(), services::TrbControl::Device(3, 3));
        QCOMPARE(control.sendControl(trbctl::kBroadcast, trbctl::kBroadcast, normal), Check::Ok);   // broadcast Normal: hết Debug
        settle(7);
        QVERIFY(!control.debugTrb().has_value());
    }

    void debugStateIgnoresCommandThatWasNotSent()
    {
        Rig rig("monitor");                    // chưa mở link: lệnh không ra đường truyền
        services::TrbControl control(&rig.link);
        QSignalSpy done(&control, &services::TrbControl::commandFinished);
        trbctl::ControlCmd debug;
        debug.mode = proto::trbctl::Mode::Debug;
        control.sendControl(1, 1, debug);
        QVERIFY(done.wait(1000));
        QCOMPARE(done.last().at(1).toBool(), false);
        QVERIFY(!control.debugTrb().has_value());
    }

    void logFramesAreGroupedByCmd()
    {
        using namespace ui;
        auto cls = [](const QByteArray &f) { return classifyFrame(f); };

        // TRB: giám sát, điều khiển, beam có địa chỉ MB/TRB để trang chi tiết lọc theo TRB đang xem.
        FrameClass c = cls(monitorFrame(7, 3, zeros(trbmon::kNumFields)));
        QCOMPARE(c.group, int(LogTrbMonitor));
        QCOMPARE(c.mb, 7);
        QCOMPARE(c.trb, 3);
        c = cls(trbctl::buildControl(4, 5, {}));
        QCOMPARE(c.group, int(LogTrbMonitor));
        QCOMPARE(c.mb, 4);
        c = cls(trbctl::buildBeam(2, 6, {}));
        QCOMPARE(c.group, int(LogTrbMonitor));
        QCOMPARE(c.trb, 6);
        QCOMPARE(cls(trbcfg::buildReadRequest(1, 1)).group, int(LogTrbConfig));
        QCOMPARE(cls(trbcfg::buildWrite(1, 1, zeros(trbcfg::table().size()))).group, int(LogTrbConfig));
        QCOMPARE(cls(configReply(1, 1, zeros(trbcfg::table().size()))).group, int(LogTrbConfig));

        // PSU
        QCOMPARE(cls(psuctl::buildControl(2, {})).group, int(LogPsuMonitor));
        QCOMPARE(cls(psuctl::buildControl(2, {})).mb, -1);
        QByteArray psuMon(psumon::kLength, 0);
        psuMon.replace(2, 2, psumon::cmd());
        QCOMPARE(cls(psuMon).group, int(LogPsuMonitor));
        QCOMPARE(cls(psucfg::buildReadRequest(2)).group, int(LogPsuConfig));
        QCOMPARE(cls(psucfg::buildWrite(2, psucfg::defaultValues())).group, int(LogPsuConfig));
        QByteArray psuReply(psucfg::kLength, 0);
        psuReply.replace(2, 2, psucfg::replyCmd());
        QCOMPARE(cls(psuReply).group, int(LogPsuConfig));

        // Nạp code: FPGA (5555 6666 8888 AAAA 9999) và STM32 (9090 ... 9595)
        for (const char *hex : {"abcd5555", "abcd6666", "abcd8888", "abcdaaaa", "abcd9999"})
            QCOMPARE(cls(QByteArray::fromHex(hex) + QByteArray(10, 0)).group, int(LogFirmware));
        QCOMPARE(cls(stmota::buildBegin(1, 100, 0)).group, int(LogFirmware));
        QCOMPARE(cls(stmota::buildData(1, 0, QByteArray(4, 'x'))).group, int(LogFirmware));
        QCOMPARE(cls(stmota::buildCtrl(1, stmota::kInfo)).group, int(LogFirmware));

        // Không nhận ra hoặc quá ngắn: hiện ở mọi trang (nhóm hệ thống)
        QCOMPARE(cls(QByteArray::fromHex("abcd7777") + QByteArray(10, 0)).group, int(LogSystem));
        QCOMPARE(cls(QByteArray::fromHex("abcd")).group, int(LogSystem));
        QCOMPARE(cls({}).group, int(LogSystem));
    }

    // Khung đủ độ dài nhưng sai CRC/đuôi: loại bỏ, đếm riêng và báo lý do (CRC nhận, CRC tính, 12 byte đầu) để chẩn đoán.
    void rejectedFramesAreDiagnosed()
    {
        Rig rig("monitor");
        services::TrbMonitor::registerFrames(rig.registry, true);
        rig.link.start();
        QSignalSpy rejected(&rig.link, &core::Link::frameRejected);
        QSignalSpy errors(&rig.link, &core::Link::rxErrorsChanged);

        QByteArray badCrc = monitorFrame(1, 2, zeros(trbmon::kNumFields));
        badCrc[100] = char(badCrc.at(100) ^ 0x55);                       // hỏng dữ liệu: CRC không khớp
        rig.transport->inject(badCrc + badCrc + badCrc);                  // 3 khung x 310 byte đều bị bỏ
        QVERIFY(rejected.size() >= 1);                                    // mỗi lần nhận byte báo một lần (khung cuối cùng bị loại)
        const QString text = rejected.last().at(0).toString();
        QVERIFY(text.contains("23 23") && text.contains("CRC nhận") && text.contains("tính từ byte 5") && text.contains("AB CD 23 23 01 02"));
        QCOMPARE(errors.last().at(0).toULongLong(), quint64(3));          // lỗi CRC
        QVERIFY(errors.last().at(1).toULongLong() > 0);                   // byte bỏ qua (byte 0x00 tính riêng là phần đệm của Gateway)
        QCOMPARE(errors.last().at(2).toULongLong(), quint64(0));          // sai đuôi

        QByteArray badTail = monitorFrame(1, 2, zeros(trbmon::kNumFields));
        badTail[trbmon::kLength - 1] = char(0x00);
        rig.transport->inject(badTail);
        QVERIFY(rejected.last().at(0).toString().contains("đuôi nhận"));
        QCOMPARE(errors.last().at(2).toULongLong(), quint64(1));
    }

    // Gửi nhầm chữ hex dạng ASCII ("AB CD 23 23 ...", 310 byte x 3 ký tự = 930 byte) thay vì byte thật: toàn bộ bị bỏ, app gợi ý nguyên nhân.
    void asciiHexTextIsDetected()
    {
        Rig rig("monitor");
        services::TrbMonitor::registerFrames(rig.registry, true);
        rig.link.start();
        QSignalSpy rejected(&rig.link, &core::Link::frameRejected);
        QSignalSpy errors(&rig.link, &core::Link::rxErrorsChanged);
        const QByteArray frame = monitorFrame(1, 2, zeros(trbmon::kNumFields));
        rig.transport->inject(frame.toHex(' ').toUpper());              // 310 byte -> 929 ký tự (3 ký tự mỗi byte, trừ dấu cách cuối)
        QVERIFY(errors.last().at(1).toULongLong() > 900);
        QVERIFY(rejected.size() >= 1);
        QVERIFY(rejected.last().at(0).toString().contains("ASCII"));
        QVERIFY(rejected.last().at(0).toString().contains("HEX"));
    }

    // Hex thô hiện cả byte bị loại: nguyên khung sai CRC/đuôi (một lần, không báo lại từng byte của nó như rác) và đoạn rác / CMD lạ.
    void parserReportsDiscardedBytes()
    {
        core::FrameRegistry registry;
        services::TrbMonitor::registerFrames(registry, true);
        core::FrameParser parser(&registry);
        struct Item { core::FrameParser::DiscardKind kind; QByteArray bytes; };
        QList<Item> items;
        int frames = 0;
        auto onFrame = [&](const core::Frame &) { ++frames; };
        auto onDiscard = [&](const QByteArray &b, core::FrameParser::DiscardKind k) { items.append({k, b}); };

        const QByteArray good = monitorFrame(1, 2, zeros(trbmon::kNumFields));
        QByteArray badCrc = good;
        badCrc[100] = char(badCrc.at(100) ^ 0x55);
        QByteArray badTail = good;
        badTail[trbmon::kLength - 1] = char(0x00);
        QByteArray unknown = QByteArray::fromHex("ABCD7777") + QByteArray(40, char(0x5A));   // CMD không đăng ký
        parser.feed(QByteArray::fromHex("5555AA") + good + badCrc + good + badTail + unknown + good, onFrame, onDiscard);

        QCOMPARE(frames, 3);
        QVERIFY(items.size() >= 4);
        QCOMPARE(int(items.at(0).kind), int(core::FrameParser::Junk));
        QCOMPARE(items.at(0).bytes, QByteArray::fromHex("5555AA"));
        QCOMPARE(int(items.at(1).kind), int(core::FrameParser::BadCrc));
        QCOMPARE(items.at(1).bytes, badCrc);                                   // nguyên khung 310 byte, một lần
        QCOMPARE(int(items.at(2).kind), int(core::FrameParser::BadTail));
        QCOMPARE(items.at(2).bytes, badTail);
        int junkBytes = 0;
        for (int i = 3; i < items.size(); ++i) { QCOMPARE(int(items.at(i).kind), int(core::FrameParser::Junk)); junkBytes += items.at(i).bytes.size(); }
        QCOMPARE(junkBytes, unknown.size());                                   // khung CMD lạ hiện như rác, không thiếu byte nào

        items.clear();                                                         // byte 0x00 đệm của Gateway không phải rác
        parser.feed(QByteArray(20, '\0') + good, onFrame, onDiscard);
        QVERIFY(items.isEmpty());
        QCOMPARE(frames, 4);

        parser.feed(QByteArray("AB CD 23 23"), onFrame, onDiscard);            // chữ ASCII: toàn bộ là rác
        parser.feed(QByteArray(" 00 01 02 03 04 05"), onFrame, onDiscard);
        int ascii = 0;
        for (const Item &it : items) ascii += it.bytes.size();
        QVERIFY(ascii >= 20);
    }

    // Gateway gửi một lượt 25 thiết bị = 25 x 310 = 7750 byte: nhận trọn trong một lần hoặc bị TCP cắt ở ranh giới bất kỳ (MSS 1460) đều đủ 25 khung.
    void monitorHandlesBurstOf25Devices()
    {
        for (int chunk : {7750, 1460, 733, 1}) {
            Rig rig("monitor");
            services::TrbMonitor::registerFrames(rig.registry, true);
            rig.link.start();
            model::DeviceStore store(4, 8);
            services::TrbMonitor mon(&rig.link, &store, nullptr);
            QList<double> v = zeros(trbmon::kNumFields);
            v[trbmon::kIdxPg] = 0x0F;                                          // PG tốt, nếu không sẽ tính là Trip
            QByteArray burst;
            for (int i = 0; i < 25; ++i) burst += monitorFrame(i / 8, i % 8, v);
            QCOMPARE(burst.size(), 7750);
            QElapsedTimer timer;
            timer.start();
            for (int i = 0; i < burst.size(); i += chunk) rig.transport->inject(burst.mid(i, chunk));
            QCOMPARE(store.count(model::Status::Ok), 25);
            QCOMPARE(store.trb(3, 0).frames, quint64(1));                      // thiết bị thứ 25 (MB4/TRB1) không bị mất
            QCOMPARE(store.trb(3, 1).frames, quint64(0));                      // và không có thiết bị thứ 26
            QVERIFY2(timer.elapsed() < 500, qPrintable(QStringLiteral("quá chậm: %1 ms (chunk %2)").arg(timer.elapsed()).arg(chunk)));
        }
    }

    // ---------- Tách khung ----------
    void parserResyncsAfterGarbageAndSplitChunks()
    {
        core::FrameRegistry registry;
        services::TrbMonitor::registerFrames(registry, true);
        core::FrameParser parser(&registry);
        QList<core::Frame> got;
        auto sink = [&](const core::Frame &f) { got << f; };

        const QByteArray a = monitorFrame(1, 2, zeros(trbmon::kNumFields));
        const QByteArray b = monitorFrame(3, 4, zeros(trbmon::kNumFields));
        QByteArray stream = QByteArray::fromHex("00ffab") + a + QByteArray::fromHex("abcd") + b;   // rác và đầu khung cụt
        for (int i = 0; i < stream.size(); i += 50) parser.feed(stream.mid(i, 50), sink);          // chia nhỏ ngẫu nhiên
        QCOMPARE(got.size(), 2);
        QCOMPARE(got.at(0).raw, a);
        QCOMPARE(got.at(1).raw, b);
        QVERIFY(parser.stats().droppedBytes > 0);
    }

    void parserDropsBadCrcAndBadTailer()
    {
        core::FrameRegistry registry;
        services::TrbMonitor::registerFrames(registry, true);
        core::FrameParser parser(&registry);
        int frames = 0;
        auto sink = [&](const core::Frame &) { ++frames; };

        QByteArray bad = monitorFrame(1, 1, zeros(trbmon::kNumFields));
        bad[100] = char(bad.at(100) ^ 0x01);
        parser.feed(bad, sink);
        QCOMPARE(frames, 0);
        QVERIFY(parser.stats().crcErrors >= 1);

        QByteArray tail = monitorFrame(1, 1, zeros(trbmon::kNumFields));
        tail[tail.size() - 1] = char(0x00);
        parser.feed(tail, sink);
        QCOMPARE(frames, 0);

        parser.feed(monitorFrame(1, 1, zeros(trbmon::kNumFields)), sink);   // vẫn nhận được khung tốt sau đó
        QCOMPARE(frames, 1);
    }

    void registryRejectsConflicts()
    {
        core::FrameRegistry r;
        QVERIFY(r.add(trbmon::spec(true)));
        QVERIFY(!r.add(trbmon::spec(true)));                                       // trùng CMD
        QVERIFY(!r.add({QByteArray(1, char(0x23)), 20, 2, true, "trùng byte đầu"})); // CMD 1 byte trùng byte đầu CMD 2 byte
        QVERIFY(r.add({QByteArray(1, char(0x7E)), 20, 2, true, "khác"}));
    }

    // ---------- Giám sát ----------
    void monitorUpdatesStoreAndStatus()
    {
        Rig rig("monitor");
        services::TrbMonitor::registerFrames(rig.registry, true);
        rig.link.start();
        model::DeviceStore store(20, 8);
        model::Thresholds thr(&trbmon::table());
        services::AlarmEngine alarms(&thr, &trbmon::table());
        services::TrbMonitor mon(&rig.link, &store, &alarms);
        QSignalSpy updated(&mon, &services::TrbMonitor::trbUpdated);
        QSignalSpy changed(&store, &model::DeviceStore::trbStatusChanged);

        thr.set(3, 5, trbmon::kIdxTrbV, {100, 200});                 // ngưỡng thô, so sau khi quy đổi (× 0,4 V)
        QList<double> v = zeros(trbmon::kNumFields);
        v[trbmon::kIdxPg] = 0x0F;       // PG tốt, nếu không sẽ tính là trip
        v[trbmon::kIdxTrbV] = 150 * 0.4;
        v[trbmon::kIdxTrm0] = 77;
        rig.transport->inject(monitorFrame(3, 5, v));
        QCOMPARE(store.trb(3, 5).status, model::Status::Ok);
        QVERIFY(qAbs(store.trb(3, 5).values.at(trbmon::kIdxTrm0) - 77.0) < 1.0);   // I SEN1 (mA): lượng tử hóa 1,0173 mA / LSB
        QCOMPARE(store.trb(3, 5).frames, quint64(1));
        QCOMPARE(store.trb(3, 4).status, model::Status::NoData);
        QCOMPARE(store.count(model::Status::Ok), 1);
        QCOMPARE(store.count(model::Status::NoData), 20 * 8 - 1);
        QCOMPARE(updated.last().at(2).toBool(), true);          // lần đầu: đổi trạng thái

        v[trbmon::kIdxTrbV] = 250;                              // vượt ngưỡng
        rig.transport->inject(monitorFrame(3, 5, v));
        QCOMPARE(store.trb(3, 5).status, model::Status::Warning);
        QCOMPARE(store.trb(3, 5).alarms, QList<int>{trbmon::kIdxTrbV});

        v[trbmon::kIdxTrip0 + 9] = 4;                           // trip code khác 0: Trip, ưu tiên hơn Quá ngưỡng
        rig.transport->inject(monitorFrame(3, 5, v));
        QCOMPARE(store.trb(3, 5).status, model::Status::Trip);

        v = zeros(trbmon::kNumFields);
        v[trbmon::kIdxPg] = 0x0F;
        v[trbmon::kIdxTrbV] = 150 * 0.4;
        rig.transport->inject(monitorFrame(3, 5, v));
        QCOMPARE(store.trb(3, 5).status, model::Status::Ok);
        QCOMPARE(updated.last().at(2).toBool(), true);
        QCOMPARE(changed.size(), 4);                            // NoData>Ok>Warning>Trip>Ok
        rig.transport->inject(monitorFrame(3, 5, v));
        QCOMPARE(updated.last().at(2).toBool(), false);         // cùng trạng thái: không báo đổi
    }

    void monitorIgnoresBadAddressAndBadCrc()
    {
        Rig rig("monitor");
        services::TrbMonitor::registerFrames(rig.registry, true);
        rig.link.start();
        model::DeviceStore store(20, 8);
        services::TrbMonitor mon(&rig.link, &store);

        rig.transport->inject(monitorFrame(20, 0, zeros(trbmon::kNumFields)));   // MB ngoài dải
        rig.transport->inject(monitorFrame(0, 8, zeros(trbmon::kNumFields)));    // TRB ngoài dải
        QCOMPARE(mon.badAddressFrames(), quint64(2));
        QCOMPARE(store.count(model::Status::NoData), 20 * 8);

        QByteArray bad = monitorFrame(1, 1, zeros(trbmon::kNumFields));
        bad[50] = char(bad.at(50) ^ 0x40);
        rig.transport->inject(bad);
        QCOMPARE(store.trb(1, 1).status, model::Status::NoData);
    }

    void storeMarksStaleAsLost()
    {
        model::DeviceStore store(2, 2);
        QSignalSpy changed(&store, &model::DeviceStore::trbStatusChanged);
        store.updateTrb(1, 1, zeros(trbmon::kNumFields), {}, 1000, model::Status::Ok);
        store.markStale(2500, 3000);
        QCOMPARE(store.trb(1, 1).status, model::Status::Ok);
        store.markStale(5000, 3000);
        QCOMPARE(store.trb(1, 1).status, model::Status::Lost);
        QCOMPARE(store.count(model::Status::Lost), 1);
        QCOMPARE(changed.size(), 2);
        store.markStale(9000, 3000);                              // đã Lost thì không báo lại
        QCOMPARE(changed.size(), 2);
        store.updateTrb(1, 1, zeros(trbmon::kNumFields), {}, 9500, model::Status::Ok);   // có lại tin: hồi phục
        QCOMPARE(store.trb(1, 1).status, model::Status::Ok);
        QVERIFY(!store.contains(2, 0) && !store.contains(0, 2) && !store.contains(-1, 0));
    }

    void statusCountersMayOverlapAndSumPastTheDeviceCount()
    {
        model::DeviceStore store(1, 4);
        const QList<double> v = zeros(trbmon::kNumFields);
        store.updateTrb(0, 0, v, {}, 1000, model::Status::Ok);
        store.updateTrb(0, 1, v, {}, 1000, model::Status::Warning, {5});
        store.updateTrb(0, 2, v, {}, 1000, model::Status::Trip, {5, 6});      // vừa trip vừa quá ngưỡng
        store.updateTrb(0, 3, v, {}, 1000, model::Status::Trip);
        store.markStale(9000, 3000);                                           // cả 4 mất kết nối nhưng nhớ trạng thái cũ
        store.updateTrb(0, 0, v, {}, 9500, model::Status::Ok);                 // TRB 0 có tin lại
        store.updateTrb(0, 2, v, {}, 9500, model::Status::Trip, {5, 6});       // TRB 2 vẫn vừa trip vừa quá ngưỡng

        using model::Status;
        QCOMPARE(store.countCondition(Status::Ok), 1);       // TRB 0
        QCOMPARE(store.countCondition(Status::Lost), 2);     // TRB 1, 3
        QCOMPARE(store.countCondition(Status::Trip), 2);     // TRB 2 (đang trip) + TRB 3 (mất kết nối, trước đó trip)
        QCOMPARE(store.countCondition(Status::Warning), 2);  // TRB 1 (mất kết nối, còn ô quá ngưỡng) + TRB 2
        QVERIFY(store.countCondition(Status::Ok) + store.countCondition(Status::Lost) + store.countCondition(Status::Trip)
                    + store.countCondition(Status::Warning) > 4);   // tổng vượt số TRB
    }

    void gatewayBurstOfEightFramesInOneChunkIsAllParsed()
    {
        Rig rig("monitor");
        services::TrbMonitor::registerFrames(rig.registry, true);
        rig.link.start();
        model::DeviceStore store(2, 8);
        services::TrbMonitor mon(&rig.link, &store, nullptr);
        QSignalSpy updated(&mon, &services::TrbMonitor::trbUpdated);
        QList<double> v = zeros(trbmon::kNumFields);
        v[trbmon::kIdxPg] = 0x0F;
        QByteArray burst;
        for (int t = 0; t < 8; ++t) burst += monitorFrame(1, t, v);       // Gateway gửi dồn 8 TRB của MB1 trong một lần
        QCOMPARE(burst.size(), 8 * trbmon::kLength);
        rig.transport->inject(burst);
        QCOMPARE(updated.size(), 8);
        QCOMPARE(store.count(model::Status::Ok), 8);
        QCOMPARE(store.trb(1, 7).frames, quint64(1));
        // Chia mảnh bất kỳ giữa các khung (TCP không giữ ranh giới) cũng không mất khung nào.
        for (int off = 0; off < burst.size(); off += 333) rig.transport->inject(burst.mid(off, 333));
        QCOMPARE(updated.size(), 16);
    }

    void conditionsListEveryStateOfOneTrb()
    {
        using model::Status;
        model::DeviceStore store(1, 4);
        const QList<double> v = zeros(trbmon::kNumFields);
        QCOMPARE(store.conditions(0, 0), QList<Status>({Status::NoData}));
        store.updateTrb(0, 0, v, {}, 1000, Status::Ok);
        QCOMPARE(store.conditions(0, 0), QList<Status>({Status::Ok}));
        store.updateTrb(0, 1, v, {}, 1000, Status::Warning, {5});
        QCOMPARE(store.conditions(0, 1), QList<Status>({Status::Warning}));
        store.updateTrb(0, 2, v, {}, 1000, Status::Trip, {5});
        QCOMPARE(store.conditions(0, 2), QList<Status>({Status::Trip, Status::Warning}));
        store.markStale(9000, 3000);                              // mất kết nối: giữ cả trip và quá ngưỡng cũ
        QCOMPARE(store.conditions(0, 2), QList<Status>({Status::Trip, Status::Warning, Status::Lost}));
        QCOMPARE(store.conditions(0, 1), QList<Status>({Status::Warning, Status::Lost}));
        QCOMPARE(store.conditions(0, 0), QList<Status>({Status::Lost}));
    }

    void eventLinesCarryATypeTag()
    {
        QCOMPARE(ui::tagged(ui::EventKind::Trip, "MB0 / TRB1: Trip"), QStringLiteral("[TRIP] MB0 / TRB1: Trip"));
        QCOMPARE(ui::eventTag(ui::EventKind::Net), QStringLiteral("NET"));
        QSet<QString> tags;
        for (int k = int(ui::EventKind::Trip); k <= int(ui::EventKind::Auth); ++k) tags.insert(ui::eventTag(ui::EventKind(k)));
        QCOMPARE(tags.size(), 11);                                // mọi loại có mã riêng
    }

    // ---------- Phần đầu DEV + LEN cho bản tin PC -> Gateway (Ethernet) ----------
    void gatewayHeaderInsertAndStrip()
    {
        namespace gh = proto::gwhdr;
        const QByteArray cfg = trbcfg::buildReadRequest(3, 4);                    // 10 byte
        const QByteArray sent = gh::insert(gh::Trb, cfg);
        QCOMPARE(sent.size(), 13);
        QCOMPARE(sent.left(5), QByteArray::fromHex("ABCD01000D"));                // DEV 01, LEN 0x000D = 13 (tổng cả khung, big-endian)
        QCOMPARE(sent.mid(5), cfg.mid(2));                                        // phần còn lại giữ nguyên, CRC không đổi
        QCOMPARE(gh::strip(sent), cfg);
        QCOMPARE(gh::insert(gh::Psu, QByteArray(915, 'x').prepend("\xAB\xCD").left(915)).mid(2, 3), QByteArray::fromHex("02" "0396"));   // 915 + 3 = 918 = 0x0396
        QVERIFY(gh::strip(cfg).isEmpty());                                        // khung gốc không có phần đầu
        QByteArray bad = sent;
        bad[4] = char(0x0E);
        QVERIFY(gh::strip(bad).isEmpty());                                        // LEN sai
        // Bộ tách dòng byte: chia mảnh, nối nhiều khung.
        const QByteArray stream = sent + gh::insert(gh::Trb, trbctl::buildControl(1, 1, trbctl::ControlCmd{})) + gh::insert(gh::Psu, psucfg::buildReadRequest(2));
        gh::Unwrapper u;
        QByteArray out;
        for (int i = 0; i < stream.size(); i += 7) out += u.feed(stream.mid(i, 7));
        QCOMPARE(out, cfg + trbctl::buildControl(1, 1, trbctl::ControlCmd{}) + psucfg::buildReadRequest(2));
        // Chế độ Debug COM: không chèn.
        gh::setDirectMode(true);
        QCOMPARE(gh::add(gh::Trb, cfg), cfg);
        gh::setDirectMode(false);
        QCOMPARE(gh::add(gh::Trb, cfg), sent);
    }

    // ---------- Chế độ Debug COM ----------
    void directQueryFrames()
    {
        const QByteArray t = proto::directq::buildTrb(3, 5);      // AB CD 23 23 MB TRB 00 00 CRC E1 E2
        QCOMPARE(t.size(), 12);
        QCOMPARE(t.left(6), QByteArray::fromHex("ABCD23230305"));
        QCOMPARE(t.mid(6, 2), QByteArray(2, '\0'));
        QCOMPARE(t.right(2), QByteArray::fromHex("E1E2"));
        QVERIFY(testsupport::crcOk(t, 4));                          // CRC từ byte địa chỉ
        const QByteArray p = proto::directq::buildPsu(2);         // AB CD 02 02 PSU 00 00 00 00 CRC E1 E2
        QCOMPARE(p.size(), 13);
        QCOMPARE(p.left(5), QByteArray::fromHex("ABCD020202"));
        QCOMPARE(p.mid(5, 4), QByteArray(4, '\0'));
        QCOMPARE(p.right(2), QByteArray::fromHex("E1E2"));
        QVERIFY(testsupport::crcOk(p, 4));
    }

    void directPollerQueriesAndMarksSilentDevice()
    {
        Rig rig("monitor");
        services::TrbMonitor::registerFrames(rig.registry, true);
        model::DeviceStore store(2, 8);
        model::PsuStore psuStore(1, 5);
        services::TrbMonitor trbMon(&rig.link, &store, nullptr);
        services::PsuMonitor psuMon(&rig.link, &psuStore, nullptr);
        services::DirectPoller poller(&rig.link, &trbMon, &psuMon);
        poller.setReplyTimeoutMs(60);
        rig.link.start();                                           // sau khi poller đã nghe trạng thái đường truyền
        QList<double> v = zeros(trbmon::kNumFields);
        v[trbmon::kIdxPg] = 0x0F;
        bool answer = true;
        rig.transport->onWrite = [&](const QByteArray &d) {         // TRB thật: trả bản tin giám sát đúng địa chỉ được hỏi
            if (answer && d.size() == 12 && d.mid(2, 2) == QByteArray::fromHex("2323"))
                rig.transport->injectLater(monitorFrame(quint8(d.at(4)), quint8(d.at(5)), v));
        };

        poller.setTarget(services::DirectPoller::Kind::Trb, 1, 4);
        QCOMPARE(poller.query(), proto::directq::buildTrb(1, 4));
        poller.pollOnce();
        QTRY_COMPARE_WITH_TIMEOUT(poller.replied(), quint64(1), 1000);
        QCOMPARE(rig.transport->written.last(), proto::directq::buildTrb(1, 4));
        QCOMPARE(store.trb(1, 4).status, model::Status::Ok);        // trả lời đi qua đường giám sát bình thường
        QVERIFY(!store.trb(1, 4).noReply);
        QCOMPARE(store.trb(1, 4).reply.okTotal, quint64(1));

        answer = false;                                             // thiết bị im lặng: không có khung nào, nên KHÔNG có X (X chỉ khi nhận khung rỗng)
        for (int i = 1; i <= 3; ++i) {
            poller.pollOnce();
            QTRY_COMPARE_WITH_TIMEOUT(poller.timeouts(), quint64(i), 1000);
        }
        QVERIFY(!store.trb(1, 4).noReply);
        QCOMPARE(store.trb(1, 4).status, model::Status::Ok);        // không có cơ chế "3 lần thì mất kết nối"
        QCOMPARE(store.trb(1, 4).reply.emptyTotal, quint64(3));      // nhưng vẫn tính vào thống kê lỗi
        store.markStale(store.trb(1, 4).lastSeenMs + 5000, 3000);   // quá hạn không có khung nào: "?" (Lost)
        QCOMPARE(store.trb(1, 4).status, model::Status::Lost);

        poller.setTarget(services::DirectPoller::Kind::Psu, 2);     // PSU: lệnh 02 02, im lặng thì cũng không đặt X
        poller.pollOnce();
        QTRY_COMPARE_WITH_TIMEOUT(poller.timeouts(), quint64(4), 1000);
        QCOMPARE(rig.transport->written.last(), proto::directq::buildPsu(2));
        QVERIFY(!psuStore.psu(2).noReply);                              // PSU hỏi hết thời gian chờ: không đặt X (X chỉ khi nhận khung rỗng), chỉ tính vào thống kê lỗi
        QCOMPARE(psuStore.psu(2).reply.emptyTotal, quint64(1));

        const int before = rig.transport->written.size();           // đang chờ lệnh trước thì không gửi chồng, đóng đường thì không hỏi
        poller.pollOnce();
        poller.pollOnce();
        QTest::qWait(10);                                           // Link gửi qua hàng đợi sự kiện
        QCOMPARE(rig.transport->written.size(), before + 1);
        QTRY_COMPARE_WITH_TIMEOUT(poller.timeouts(), quint64(5), 1000);
        rig.transport->close();
        QTest::qWait(20);
        poller.pollOnce();
        QCOMPARE(rig.transport->written.size(), before + 1);
    }

    // X chỉ khi nhận khung rỗng; ? chỉ khi không nhận được khung nào trong staleMs; không có cơ chế "đủ N khung rỗng thì ?".
    void gatewayEmptyFrameMarksTrbWithXOnly()
    {
        Rig rig("monitor");
        services::TrbMonitor::registerFrames(rig.registry, true);
        rig.link.start();
        model::DeviceStore store(1, 8);
        services::TrbMonitor mon(&rig.link, &store, nullptr);
        QSignalSpy updated(&mon, &services::TrbMonitor::trbUpdated);
        QList<double> v = zeros(trbmon::kNumFields);
        v[trbmon::kIdxPg] = 0x0F;
        // Khung rỗng của Gateway: AB CD 23 23 MB TRB, data và CRC toàn 0x00, E1 E2.
        auto empty = [](int mb, int trb) {
            QByteArray f(trbmon::kLength, '\0');
            f[0] = char(0xAB); f[1] = char(0xCD); f[2] = f[3] = char(0x23);
            f[4] = char(mb); f[5] = char(trb);
            f[trbmon::kLength - 2] = char(0xE1); f[trbmon::kLength - 1] = char(0xE2);
            return f;
        };
        auto burst = [&](const QList<int> &silent) {
            QByteArray b;
            for (int t = 0; t < 8; ++t) b += silent.contains(t) ? empty(0, t) : monitorFrame(0, t, v);
            return b;
        };

        rig.transport->inject(burst({3, 6}));                // lần đầu đã có TRB im lặng: chưa có số liệu nên giữ "chưa có dữ liệu"
        QCOMPARE(updated.size(), 6);
        QCOMPARE(store.trb(0, 3).status, model::Status::NoData);
        QCOMPARE(store.trb(0, 4).status, model::Status::Ok);
        QVERIFY(store.trb(0, 3).noReply);                    // khung rỗng: đánh dấu X ngay, dù chưa có dữ liệu
        QVERIFY(store.trb(0, 6).noReply);
        QVERIFY(!store.trb(0, 4).noReply);

        rig.transport->inject(burst({}));                    // cả 8 TRB có số liệu
        QCOMPARE(store.count(model::Status::Ok), 8);
        QVERIFY(!store.trb(0, 3).noReply);                   // có bản tin thật: hết X
        for (int i = 0; i < 5; ++i) rig.transport->inject(burst({3}));   // nhiều khung rỗng liên tiếp: vẫn X, KHÔNG thành mất kết nối
        QVERIFY(store.trb(0, 3).noReply);
        QCOMPARE(store.trb(0, 3).status, model::Status::Ok);
        QCOMPARE(store.trb(0, 4).status, model::Status::Ok);
        QVERIFY(store.trb(0, 3).frames > 0);
        // Còn nhận được khung rỗng thì không phải "?", dù số liệu thật đã cũ; không nhận được khung nào quá hạn thì "?" và hết X, giữ số liệu cuối.
        const qint64 now = store.trb(0, 3).lastRxMs + 10000;
        store.markEmpty(0, 3, now - 100);
        store.markStale(now, 3000);
        QCOMPARE(store.trb(0, 3).status, model::Status::Ok);
        QVERIFY(store.trb(0, 3).noReply);
        store.markStale(now + 5000, 3000);
        QCOMPARE(store.trb(0, 3).status, model::Status::Lost);
        QVERIFY(!store.trb(0, 3).noReply);
        QCOMPARE(store.trb(0, 3).lastLive, model::Status::Ok);
        rig.transport->inject(burst({}));                    // có tin lại: hồi phục
        QCOMPARE(store.trb(0, 3).status, model::Status::Ok);
        {   // thống kê trả lời: TRB 3 đã nhận 8 lần = rỗng, có, 5 lần rỗng, có
            const model::ReplyStats &r = store.trb(0, 3).reply;
            QCOMPARE(r.okTotal, quint64(2));
            QCOMPARE(r.emptyTotal, quint64(6));
            QCOMPARE(r.count(), 8);
            QCOMPARE(r.windowEmpty, 6);
            QVERIFY(qAbs(r.rate() - 6.0 / 8) < 1e-9);
            QCOMPARE(store.trb(0, 4).reply.emptyTotal, quint64(0));
            model::ReplyStats w;   // cửa sổ trượt: 150 lần rỗng rồi 100 lần có dữ liệu -> cửa sổ chỉ còn lần có dữ liệu, tổng cộng dồn vẫn giữ
            for (int i = 0; i < 150; ++i) w.add(true);
            QCOMPARE(w.rate(), 1.0);
            for (int i = 0; i < model::ReplyStats::kWindow; ++i) w.add(false);
            QCOMPARE(w.rate(), 0.0);
            QCOMPARE(w.emptyTotal, quint64(150));
        }
        rig.transport->inject(burst({3}));                   // khung rỗng sau khi hồi phục: X, trạng thái giữ nguyên
        rig.transport->inject(burst({3}));
        QCOMPARE(store.trb(0, 3).status, model::Status::Ok);
        QVERIFY(store.trb(0, 3).noReply);

        // Khung rỗng hợp lệ về địa chỉ nên không bị tính là byte lỗi hay lỗi CRC.
        core::FrameParser parser(&rig.registry);
        int frames = 0, empties = 0;
        parser.feed(burst({3, 6}), [&](const core::Frame &f) { ++frames; empties += f.empty; });
        QCOMPARE(frames, 8);
        QCOMPARE(empties, 2);
        QCOMPARE(parser.stats().droppedBytes, quint64(0));
        QCOMPARE(parser.stats().crcErrors, quint64(0));
        // Khung giám sát thường bị sai CRC vẫn bị loại, không được lẫn với khung rỗng.
        QByteArray bad = monitorFrame(0, 1, v);
        bad[50] = char(bad.at(50) ^ 0x40);
        int frames2 = 0;
        core::FrameParser parser2(&rig.registry);
        parser2.feed(bad, [&](const core::Frame &) { ++frames2; });
        QCOMPARE(frames2, 0);
        QCOMPARE(parser2.stats().crcErrors, quint64(1));
    }

    void powerGoodFailureCountsAsTrip()
    {
        Rig rig("monitor");
        services::TrbMonitor::registerFrames(rig.registry, true);
        rig.link.start();
        model::DeviceStore store(2, 2);
        services::TrbMonitor mon(&rig.link, &store, nullptr);
        QSignalSpy pg(&mon, &services::TrbMonitor::powerGoodChanged);

        QList<double> v = zeros(trbmon::kNumFields);
        v[trbmon::kIdxPg] = 0x0F;
        rig.transport->inject(monitorFrame(1, 1, v));
        QCOMPARE(store.trb(1, 1).status, model::Status::Ok);
        QCOMPARE(pg.size(), 0);

        v[trbmon::kIdxPg] = 0b1010;                     // PG TRM1 và TRM3 mất
        rig.transport->inject(monitorFrame(1, 1, v));
        QCOMPARE(store.trb(1, 1).status, model::Status::Trip);
        QCOMPARE(pg.size(), 1);
        QCOMPARE(pg.last().at(2).toInt(), 0b0101);
        rig.transport->inject(monitorFrame(1, 1, v));   // không đổi: không báo lại
        QCOMPARE(pg.size(), 1);

        v[trbmon::kIdxPg] = 0xF0 | 0x0F;                // bit cao không tính
        rig.transport->inject(monitorFrame(1, 1, v));
        QCOMPARE(store.trb(1, 1).status, model::Status::Ok);
        QCOMPARE(pg.last().at(2).toInt(), 0);
        QCOMPARE(trbmon::pgFaultBits(0x07), 0b1000);
    }

    void lostTrbRemembersWhatItWasBeforeAndKeepsItsData()
    {
        model::DeviceStore store(1, 2);
        QList<double> v = zeros(trbmon::kNumFields);
        v[trbmon::kIdxTrip0] = 4;
        store.updateTrb(0, 0, v, {}, 1000, model::Status::Trip, {3});
        store.updateTrb(0, 1, zeros(trbmon::kNumFields), {}, 1000, model::Status::Warning, {5});
        QCOMPARE(store.trb(0, 0).lastLive, model::Status::Trip);
        store.markStale(9000, 3000);
        for (int t = 0; t < 2; ++t) QCOMPARE(store.trb(0, t).status, model::Status::Lost);
        QCOMPARE(store.trb(0, 0).lastLive, model::Status::Trip);       // trạng thái cũ còn được nhớ
        QCOMPARE(store.trb(0, 1).lastLive, model::Status::Warning);
        QCOMPARE(store.trb(0, 0).values.at(trbmon::kIdxTrip0), 4.0);   // số liệu và ô vượt ngưỡng cuối cùng còn nguyên
        QCOMPARE(store.trb(0, 1).alarms, QList<int>({5}));
        store.updateTrb(0, 0, v, {}, 9500, model::Status::Ok);
        QCOMPARE(store.trb(0, 0).lastLive, model::Status::Ok);
    }

    // ---------- Ngưỡng và cảnh báo ----------
    void thresholdsPerDeviceFallBackToDefault()
    {
        model::Thresholds thr(&trbmon::table());
        const int f = trbmon::kIdxTrip0;    // trường không có hệ số quy đổi
        QVERIFY(!thr.get(1, 1, f).isSet());
        thr.setDefault(f, {10, 20});
        QCOMPARE(thr.get(1, 1, f).max, 20.0);
        thr.set(1, 1, f, {30, 40});
        QCOMPARE(thr.get(1, 1, f).min, 30.0);
        QCOMPARE(thr.get(2, 2, f).min, 10.0);                    // thiết bị khác vẫn dùng mặc định
        thr.set(1, 1, f, {0, 0});                                // 0/0 = chưa đặt: quay về mặc định
        QCOMPARE(thr.get(1, 1, f).min, 10.0);
        QVERIFY(model::Limit({5, 6}).violatedBy(4));
        QVERIFY(model::Limit({5, 6}).violatedBy(7));
        QVERIFY(!model::Limit({5, 6}).violatedBy(5));
        QVERIFY(!model::Limit({0, 0}).violatedBy(1000));
    }

    void thresholdsSaveLoadRoundTrip()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath("thresholds.json");
        model::Thresholds a(&trbmon::table());
        a.setDefault(trbmon::kIdxMcuTemp, {1, 99});
        a.set(19, 7, trbmon::kIdxTrbI, {11, 22});
        QVERIFY(a.save(path));

        model::Thresholds b(&trbmon::table());
        QString err;
        QVERIFY2(b.load(path, &err), qPrintable(err));
        QCOMPARE(b.getRaw(5, 5, trbmon::kIdxMcuTemp).max, 99.0);
        QCOMPARE(b.getRaw(19, 7, trbmon::kIdxTrbI).min, 11.0);
        QVERIFY(!b.get(19, 6, trbmon::kIdxTrbI).isSet());

        QFile bad(dir.filePath("bad.json"));
        QVERIFY(bad.open(QIODevice::WriteOnly));
        bad.write("{ not json");
        bad.close();
        QVERIFY(!b.load(dir.filePath("bad.json"), &err));
        QVERIFY(!b.load(dir.filePath("missing.json"), &err));
    }

    void alarmEngineReportsOnlyTransitions()
    {
        model::Thresholds thr(&trbmon::table());
        thr.set(0, 0, trbmon::kIdxTrbV, {100, 200});
        services::AlarmEngine engine(&thr, &trbmon::table());
        QSignalSpy events(&engine, &services::AlarmEngine::alarmEvent);

        QList<double> v = zeros(trbmon::kNumFields);
        v[trbmon::kIdxTrbV] = 150 * 0.4;
        QVERIFY(engine.check(0, 0, v).isEmpty());
        QCOMPARE(events.size(), 0);

        v[trbmon::kIdxTrbV] = 300 * 0.4;
        QCOMPARE(engine.check(0, 0, v), QList<int>{trbmon::kIdxTrbV});
        QCOMPARE(events.size(), 1);
        QCOMPARE(events.last().at(3).toBool(), true);
        QVERIFY(events.last().at(2).toString().contains("TRB.V"));
        engine.check(0, 0, v);                                    // còn vượt: không lặp sự kiện
        QCOMPARE(events.size(), 1);

        v[trbmon::kIdxTrbV] = 50 * 0.4;                                 // dưới min vẫn là vượt, không phát lại
        QCOMPARE(engine.check(0, 0, v).size(), 1);
        QCOMPARE(events.size(), 1);

        v[trbmon::kIdxTrbV] = 150 * 0.4;
        QVERIFY(engine.check(0, 0, v).isEmpty());
        QCOMPARE(events.size(), 2);
        QCOMPARE(events.last().at(3).toBool(), false);

        QVERIFY(engine.check(1, 1, v).isEmpty());                 // thiết bị khác không có ngưỡng
    }

    // ---------- Cấu hình ----------
    void configJsonRoundTripAndRangeCheck()
    {
        QList<double> v = zeros(trbcfg::table().size());
        v[trbcfg::table().indexOf("GENERAL", "TEMP_MCU_MAX")] = 1234;
        v[trbcfg::table().indexOf("ADAR 3", "LDO")] = 200;
        v[trbcfg::table().indexOf("GENERAL", "PERIOD_TR_DEBUG")] = 4000000000.0;
        const QJsonObject json = trbcfg::toJson(v);
        QCOMPARE(json.value("GENERAL").toObject().value("TEMP_MCU_MAX").toInt(), 1234);

        QList<double> back = zeros(v.size());
        trbcfg::fromJson(json, back);
        QCOMPARE(back, v);

        QList<double> keep = v;                                   // ngoài dải độ rộng hoặc kiểu sai thì giữ nguyên
        QJsonObject odd;
        odd["ADAR 3"] = QJsonObject{{"LDO", 256}, {"CONFIG_RESET", -1}, {"CONFIG_LDO", "x"}};
        odd["GENERAL"] = QJsonObject{{"TEMP_MCU_MAX", 65536}};
        trbcfg::fromJson(odd, keep);
        QCOMPARE(keep, v);
    }

    void configFramesAreWellFormed()
    {
        const QByteArray r = trbcfg::buildReadRequest(6, 2);
        QCOMPARE(r.toHex(), QByteArray("abcda3a3" "0602") + r.mid(6).toHex());
        QCOMPARE(r.size(), 10);
        QVERIFY(crcOk(r, 4));

        QList<double> v = zeros(trbcfg::table().size());
        v[0] = 0x010203;
        const QByteArray w = trbcfg::buildWrite(6, 2, v);
        QCOMPARE(w.size(), 520);
        QCOMPARE(w.left(6).toHex(), QByteArray("abcda1a10602"));
        QCOMPARE(w.mid(6, 3).toHex(), QByteArray("010203"));
        QVERIFY(crcOk(w, 4));
    }

    void configWriteVerifyAndThresholds()
    {
        Rig rig("service");
        services::TrbConfig::registerFrames(rig.registry, true);
        rig.link.start();
        FakeTrb trb;
        trb.attach(rig.transport);
        model::Thresholds thr(&trbmon::table());
        services::TrbConfig cfg(&rig.link, &thr, QString(), 500, 0);
        QSignalSpy finished(&cfg, &services::TrbConfig::finished);
        QSignalSpy device(&cfg, &services::TrbConfig::deviceFinished);
        QSignalSpy read(&cfg, &services::TrbConfig::configRead);

        QList<double> v = zeros(trbcfg::table().size());
        const FieldTable &t = trbcfg::table();
        v[t.indexOf("GENERAL", "VOLTAGE_TRB_MAX")] = 3000;
        v[t.indexOf("GENERAL", "VOLTAGE_TRB_MIN")] = 100;
        v[t.indexOf("TRM 2", "I_SEN_3_MAX")] = 900;
        v[t.indexOf("TRM 2", "I_SEN_3_MIN")] = 10;
        cfg.writeFull({4, 6}, v);
        QVERIFY(finished.wait(3000));
        QCOMPARE(finished.last().at(0).toInt(), 1);
        QCOMPARE(finished.last().at(1).toInt(), 0);
        QVERIFY2(device.last().at(2).toBool(), qPrintable(device.last().at(3).toString()));
        QCOMPARE(trb.config.value(FakeTrb::key(4, 6)), v);
        QVERIFY(cfg.cached(4, 6) && *cfg.cached(4, 6) == v);
        QVERIFY(cfg.cached(4, 7) == nullptr);
        QVERIFY(read.size() >= 1);

        QVERIFY(qAbs(thr.get(4, 6, trbmon::kIdxTrbV).max - 3000 * 0.4) < 1e-9);                     // ngưỡng cập nhật từ cấu hình đọc về
        QVERIFY(qAbs(thr.get(4, 6, trbmon::kIdxTrbV).min - 100 * 0.4) < 1e-9);
        QVERIFY(qAbs(thr.get(4, 6, trbmon::kIdxTrm0 + trbmon::kTrmFields + 2).max - 900 * 2500.0 / 4096 / 0.6) < 1e-6);   // TRM2 I_SEN3: ngưỡng thô × 1,0173 mA
        QVERIFY(!thr.get(4, 7, trbmon::kIdxTrbV).isSet());
    }

    // TRB ghi flash xong thì phản hồi A4: nhận được sớm và khớp thì thoát ngay (không chờ hết 3 s, không gửi A3).
    void configWriteFinishesEarlyOnA4Reply()
    {
        Rig rig("monitor");
        services::TrbConfig::registerFrames(rig.registry, true);
        rig.link.start();
        FakeTrb trb;
        trb.replyToWrite = true;
        trb.attach(rig.transport);
        model::Thresholds thr(&trbmon::table());
        services::TrbConfig cfg(&rig.link, &thr, QString(), 500, 3000);   // thời gian chờ phản hồi sau ghi: 3 s
        QSignalSpy finished(&cfg, &services::TrbConfig::finished), device(&cfg, &services::TrbConfig::deviceFinished);
        QElapsedTimer clock;
        clock.start();
        cfg.writeFull({1, 2}, zeros(trbcfg::table().size()));
        QVERIFY(finished.wait(2500));
        QVERIFY(clock.elapsed() < 1500);                                  // thoát sớm, xa mức 3000 ms
        QVERIFY(device.last().at(2).toBool());
        QVERIFY(device.last().at(3).toString().contains("A4"));
        int reads = 0;
        for (const QByteArray &d : rig.transport->written) reads += quint8(FakeTransport::unwrapped(d)[2]) == 0xA3;
        QCOMPARE(reads, 0);                                                // không cần A3 hỏi lại

        // Phản hồi A4 lệch giá trị đã ghi: chưa kết luận, hỏi lại bằng A3 để chốt (ở đây vẫn lệch nên báo không khớp).
        trb.corruptField = 5;
        cfg.writeFull({1, 2}, zeros(trbcfg::table().size()));
        QVERIFY(finished.wait(3000));
        reads = 0;
        for (const QByteArray &d : rig.transport->written) reads += quint8(FakeTransport::unwrapped(d)[2]) == 0xA3;
        QCOMPARE(reads, 1);
        QVERIFY(!device.last().at(2).toBool());
        QVERIFY(device.last().at(3).toString().contains("KHÔNG khớp"));
    }

    // Không có phản hồi A4 (hết thời gian chờ ghi): sau writeGap mới gửi A3 hỏi lại.
    void configWaitsAfterWriteBeforeAskingBack()
    {
        Rig rig("monitor");
        services::TrbConfig::registerFrames(rig.registry, true);
        rig.link.start();
        FakeTrb trb;
        trb.attach(rig.transport);
        QList<QPair<quint8, qint64>> seen;
        QElapsedTimer clock;
        clock.start();
        auto inner = rig.transport->onWrite;
        rig.transport->onWrite = [&](const QByteArray &d) { seen << qMakePair(quint8(d[2]), clock.elapsed()); inner(d); };
        model::Thresholds thr(&trbmon::table());
        services::TrbConfig cfg(&rig.link, &thr, QString(), 500, 400);
        QSignalSpy finished(&cfg, &services::TrbConfig::finished);
        cfg.writeFull({1, 2}, zeros(trbcfg::table().size()));
        QVERIFY(finished.wait(5000));
        qint64 writeAt = -1, readAfter = -1;
        for (const auto &e : seen) {
            if (e.first == 0xA1) writeAt = e.second;
            else if (e.first == 0xA3 && writeAt >= 0 && readAfter < 0) readAfter = e.second;
        }
        QVERIFY(writeAt >= 0 && readAfter >= 0);
        QVERIFY2(readAfter - writeAt >= 380, qPrintable(QString::number(readAfter - writeAt)));
    }

    void configVerifyDetectsMismatch()
    {
        Rig rig("service");
        services::TrbConfig::registerFrames(rig.registry, true);
        rig.link.start();
        FakeTrb trb;
        trb.corruptField = 10;
        trb.attach(rig.transport);
        model::Thresholds thr(&trbmon::table());
        services::TrbConfig cfg(&rig.link, &thr, QString(), 500, 0);
        QSignalSpy finished(&cfg, &services::TrbConfig::finished);
        QSignalSpy device(&cfg, &services::TrbConfig::deviceFinished);

        cfg.writeFull({0, 0}, zeros(trbcfg::table().size()));
        QVERIFY(finished.wait(3000));
        QCOMPARE(finished.last().at(1).toInt(), 1);
        QVERIFY(device.last().at(3).toString().contains("KHÔNG khớp"));
    }

    void configBatchApplyKeepsOtherFieldsAndReportsTimeouts()
    {
        Rig rig("service");
        services::TrbConfig::registerFrames(rig.registry, true);
        rig.link.start();
        FakeTrb trb;
        trb.attach(rig.transport);

        const FieldTable &t = trbcfg::table();
        const int own = t.indexOf("CAL", "dx");
        const int shared = t.indexOf("GENERAL", "TEMP_OFFSET_MCU");
        QList<double> a = zeros(t.size()), b = zeros(t.size());
        a[own] = 111;
        b[own] = 222;
        trb.config[FakeTrb::key(0, 1)] = a;
        trb.config[FakeTrb::key(0, 2)] = b;                       // TRB 0/3 không có trong trb.config: không trả lời

        model::Thresholds thr(&trbmon::table());
        services::TrbConfig cfg(&rig.link, &thr, QString(), 150, 0);
        QSignalSpy finished(&cfg, &services::TrbConfig::finished);
        QSignalSpy progress(&cfg, &services::TrbConfig::progress);
        QSignalSpy device(&cfg, &services::TrbConfig::deviceFinished);

        cfg.applyChanges({{0, 1}, {0, 2}, {0, 3}}, {{shared, 42}});
        QVERIFY(finished.wait(5000));
        QCOMPARE(finished.last().at(0).toInt(), 2);
        QCOMPARE(finished.last().at(1).toInt(), 1);
        QCOMPARE(trb.config[FakeTrb::key(0, 1)].at(shared), 42.0);
        QCOMPARE(trb.config[FakeTrb::key(0, 2)].at(shared), 42.0);
        QCOMPARE(trb.config[FakeTrb::key(0, 1)].at(own), 111.0);  // trường không sửa giữ nguyên theo từng TRB
        QCOMPARE(trb.config[FakeTrb::key(0, 2)].at(own), 222.0);
        QVERIFY(!trb.config.contains(FakeTrb::key(0, 3)));
        QCOMPARE(device.last().at(2).toBool(), false);
        QVERIFY(device.last().at(3).toString().contains("không trả lời"));
        QCOMPARE(progress.last().at(0).toInt(), 3);
        QCOMPARE(progress.last().at(1).toInt(), 3);
        QVERIFY(!cfg.busy());
    }

    void configWriteFullToSeveralTrbs()
    {
        Rig rig("service");
        services::TrbConfig::registerFrames(rig.registry, true);
        rig.link.start();
        FakeTrb trb;
        trb.attach(rig.transport);
        trb.config[FakeTrb::key(1, 1)] = QList<double>(trbcfg::table().size(), 9.0);   // cấu hình cũ bị ghi đè hoàn toàn

        model::Thresholds thr(&trbmon::table());
        services::TrbConfig cfg(&rig.link, &thr, QString(), 500, 0);
        QSignalSpy finished(&cfg, &services::TrbConfig::finished);

        QList<double> v = zeros(trbcfg::table().size());
        v[trbcfg::table().indexOf("GENERAL", "PULSE_TR_MAX")] = 5;
        cfg.writeFullMany({{1, 1}, {1, 2}, {19, 7}}, v);
        QVERIFY(finished.wait(5000));
        QCOMPARE(finished.last().at(0).toInt(), 3);
        QCOMPARE(finished.last().at(1).toInt(), 0);
        for (auto k : {FakeTrb::key(1, 1), FakeTrb::key(1, 2), FakeTrb::key(19, 7)}) QCOMPARE(trb.config.value(k), v);
        QCOMPARE(trb.writes, 3);
    }

    void configIgnoresNewJobWhileBusy()
    {
        Rig rig("service");
        services::TrbConfig::registerFrames(rig.registry, true);
        rig.link.start();
        FakeTrb trb;
        trb.attach(rig.transport);
        model::Thresholds thr(&trbmon::table());
        services::TrbConfig cfg(&rig.link, &thr, QString(), 500, 0);
        QSignalSpy finished(&cfg, &services::TrbConfig::finished);

        const QList<double> v = zeros(trbcfg::table().size());
        cfg.writeFull({0, 0}, v);
        QVERIFY(cfg.busy());
        cfg.writeFull({0, 1}, v);                                 // bị bỏ qua vì đang bận
        QVERIFY(finished.wait(3000));
        QCOMPARE(finished.size(), 1);
        QVERIFY(!trb.config.contains(FakeTrb::key(0, 1)));
    }

    // ---------- Log nhị phân nén (.alog) ----------
    // Một lần ghi = một file; tên có thời điểm bắt đầu và kết thúc; hẹn giờ bắt đầu/dừng; sau khi dừng không ghi thêm; bật lại ra file mới.
    void logRecorderSplitsLargeFile()
    {
        QTemporaryDir dir;
        services::LogRecorder logger(dir.path(), 0);
        logger.setMaxFileBytes(20000);                         // nhỏ để thử; dữ liệu ngẫu nhiên gần như không nén được
        model::TrbState s;
        s.lastSeenMs = 1'700'000'000'000;
        int total = 0;
        for (int i = 0; i < 300; ++i) {
            s.raw.resize(310);
            for (char &c : s.raw) c = char(QRandomGenerator::global()->bounded(256));
            s.lastSeenMs += 10;
            logger.logTrb(0, 0, s, false);
            ++total;
            if (i % 10 == 9) logger.flush();                   // chia file chỉ xét sau flush
        }
        logger.flush();
        const QStringList files = QDir(dir.path()).entryList({"*.alog"}, QDir::Files, QDir::Name);
        QVERIFY2(files.size() >= 4, qPrintable(QString::number(files.size())));
        int samples = 0, closed = 0;
        for (const QString &f : files) {
            logfile::Data d;
            QVERIFY(logfile::load(dir.path() + "/" + f, d));
            samples += d.series.value(logfile::deviceKey(logfile::KindTrb, 0, 0)).count();
            if (!f.contains("dang-ghi")) ++closed;
            QVERIFY(QFileInfo(dir.path() + "/" + f).size() < 20000 + 10000);   // không vượt giới hạn quá một khối nhỏ
        }
        QCOMPARE(samples, total);                              // chia file không mất bản ghi nào
        QCOMPARE(closed, files.size() - 1);                    // chỉ file cuối còn "dang-ghi"
        logfile::Data last;
        QVERIFY(logfile::load(dir.path() + "/" + files.last(), last));
        QVERIFY(!last.events.isEmpty() && last.events.first().text.contains("tự chia file"));
    }

    // Log lưu giá trị thô; khi đọc lại (đồ thị) áp cùng hệ số quy đổi, dấu và bias như giao diện giám sát
    void logViewerAppliesScaleAndBias()
    {
        QTemporaryDir dir;
        services::LogRecorder logger(dir.path(), 0);
        const FieldTable &t = trbmon::table();
        QList<double> raw = QList<double>(trbmon::kNumFields, 0.0);
        auto idx = [&](const QString &n) { for (int i = 0; i < t.size(); ++i) if (t.fields().at(i).name == n) return i; return -1; };
        QByteArray f(trbmon::kLength, '\0');
        auto put = [&](const QString &n, quint16 v) { const int o = t.fields().at(idx(n)).offset; f[o] = char(v >> 8); f[o + 1] = char(v & 0xFF); };
        put(QStringLiteral("TRM1.TEMP1"), quint16(qint16(-256)));      // -2.0 °C
        put(QStringLiteral("TEMP MCU"), 4480);                          // 35.0 °C
        put(QStringLiteral("TRB.TEMP POWER"), 65535);                   // 130 °C
        put(QStringLiteral("HUMIDITY POWER"), 65535);                   // 100 %
        model::TrbState st;
        st.raw = f;
        st.lastSeenMs = 1'700'000'000'000;
        logger.logTrb(0, 0, st, false);
        logger.flush();
        const QStringList files = QDir(dir.path()).entryList({"*.alog"}, QDir::Files, QDir::Name);
        QVERIFY(!files.isEmpty());
        logfile::Data d;
        QVERIFY(logfile::load(dir.path() + "/" + files.first(), d));
        const logfile::Series &ser = d.series.value(logfile::deviceKey(logfile::KindTrb, 0, 0));
        QCOMPARE(ser.count(), 1);
        QCOMPARE(logfile::fieldValue(ser, 0, t.fields().at(idx(QStringLiteral("TRM1.TEMP1")))), -2.0);
        QCOMPARE(logfile::fieldValue(ser, 0, t.fields().at(idx(QStringLiteral("TEMP MCU")))), 35.0);
        QVERIFY(qAbs(logfile::fieldValue(ser, 0, t.fields().at(idx(QStringLiteral("TRB.TEMP POWER")))) - 130.0) < 1e-9);
        QVERIFY(qAbs(logfile::fieldValue(ser, 0, t.fields().at(idx(QStringLiteral("HUMIDITY POWER")))) - 100.0) < 1e-9);
    }

    void logRecorderStartsAndStopsBySchedule()
    {
        QTemporaryDir dir;
        services::LogRecorder logger(dir.path(), 0);
        model::TrbState s;
        s.lastSeenMs = 1'700'000'000'000;
        s.raw = monitorFrame(0, 0, zeros(trbmon::kNumFields));
        auto files = [&] { logger.flush(); return QDir(dir.path()).entryList({"*.alog"}, QDir::Files, QDir::Name); };
        auto samples = [&](const QString &name) {
            logfile::Data d;
            return logfile::load(dir.path() + "/" + name, d) && d.series.contains(logfile::deviceKey(logfile::KindTrb, 0, 0))
                       ? d.series.value(logfile::deviceKey(logfile::KindTrb, 0, 0)).count() : -1;
        };

        logger.setRecording(false);
        logger.logTrb(0, 0, s, false);
        QVERIFY(files().isEmpty());                            // chưa ghi thì không tạo file

        const QDateTime t0 = QDateTime::currentDateTime();
        logger.setSchedule(t0.addSecs(60), t0.addSecs(120));
        logger.tick(t0.addSecs(30));
        QVERIFY(!logger.recording());
        logger.tick(t0.addSecs(61));                           // tới giờ bắt đầu
        QVERIFY(logger.recording());
        QVERIFY(!logger.startAt().isValid());
        logger.logTrb(0, 0, s, false);
        s.lastSeenMs += 10;
        logger.logTrb(0, 0, s, false);                         // ghi sau mỗi bản tin, không bỏ bản nào
        QCOMPARE(files().size(), 1);
        QVERIFY(files().first().contains("dang-ghi"));         // đang ghi: chưa có thời điểm kết thúc
        logger.tick(t0.addSecs(121));                          // tới giờ dừng
        QVERIFY(!logger.recording());
        s.lastSeenMs += 10;
        logger.logTrb(0, 0, s, true);                          // sau khi dừng không ghi thêm
        const QStringList done = files();
        QCOMPARE(done.size(), 1);
        QVERIFY(!done.first().contains("dang-ghi"));
        QDateTime from, to;
        QVERIFY(logfile::parseFileName(done.first(), from, to));
        QVERIFY(to.isValid() && from <= to);                   // tên thể hiện bắt đầu và kết thúc
        QCOMPARE(samples(done.first()), 2);

        logger.setRecording(true);                             // bật lại: lần ghi mới ra file mới, file cũ không bị nối thêm
        s.lastSeenMs += 10;
        logger.logTrb(0, 0, s, false);
        QCOMPARE(files().size(), 2);
        QCOMPARE(samples(done.first()), 2);

        logger.setSchedule(QDateTime(), t0.addSecs(-5));       // mốc dừng đã qua: dừng ngay
        QVERIFY(!logger.recording());
        QCOMPARE(files().size(), 2);
    }

    // Ghi rồi đọc lại: mọi trường giải mã đúng, trạng thái, PSU, sự kiện; chu kỳ tối thiểu; file lớn dần theo số bản tin rất chậm nhờ nén.
    void logFileRoundTripAndCompression()
    {
        QTemporaryDir dir;
        const QString path = dir.path() + "/x.alog";
        const qint64 t0 = 1'700'000'000'000;
        QList<double> v = zeros(trbmon::kNumFields);
        v[trbmon::kIdxPg] = 0x0F;
        const int fV = trbmon::kIdxTrbV, fPeriod = trbmon::kIdxPeriodTxen, fDebug = trbmon::kIdxDebug0;
        qint64 rawBytes = 0;
        {
            logfile::Writer w;
            QVERIFY(w.open(path, t0));
            for (int i = 0; i < 2000; ++i) {                      // 20 TRB, mỗi TRB 100 mẫu, giá trị đổi chậm như số đo thật
                for (int k = 0; k < 20; ++k) {
                    v[fV] = 150 + (i + k) % 7;
                    v[fPeriod] = 1000 + i;
                    v[fDebug] = (i / 50) & 0xFF;
                    const QByteArray frame = monitorFrame(k / 8, k % 8, v);
                    rawBytes += frame.size();
                    w.addTrb(t0 + i * 20 + k, k / 8, k % 8, i == 1500 ? int(model::Status::Trip) : int(model::Status::Ok), frame);
                }
                if (i % 500 == 0) w.addEvent(t0 + i * 20, QStringLiteral("[TRIP] sự kiện %1").arg(i));
            }
            QList<double> pv(proto::psumon::kNumFields, 0.0);
            pv[proto::psumon::kIdxSlot] = 65;
            w.addPsu(t0 + 5, 3, int(model::Status::Ok), proto::psumon::buildFrame(3, pv));
            w.close();
        }
        const qint64 size = QFileInfo(path).size();
        qInfo("log nén: %lld byte từ %lld byte thô (%.1f lần), %d bản tin", size, rawBytes, double(rawBytes) / double(size), 40000);
        QVERIFY2(size * 20 < rawBytes, qPrintable(QStringLiteral("nén kém: %1 byte từ %2 byte").arg(size).arg(rawBytes)));   // nén tốt hơn 20 lần

        logfile::Data d;
        QString err;
        QVERIFY2(logfile::load(path, d, &err), qPrintable(err));
        QVERIFY(d.warnings.isEmpty());
        QCOMPARE(d.series.size(), 21);
        const int key = logfile::deviceKey(logfile::KindTrb, 1, 3);        // MB2 / TRB4 = k 11
        const logfile::Series &s = d.series.value(key);
        QCOMPARE(s.count(), 2000);
        QCOMPARE(s.t.first(), t0 + 11);
        QCOMPARE(s.t.at(1999), t0 + 1999 * 20 + 11);
        QCOMPARE(int(quint8(s.status.at(1500))), int(model::Status::Trip));
        QCOMPARE(int(quint8(s.status.at(1499))), int(model::Status::Ok));
        const proto::FieldTable &t = trbmon::table();
        QVERIFY(qAbs(logfile::fieldValue(s, 123, t.fields().at(fV)) - double(150 + (123 + 11) % 7)) <= 0.2 + 1e-9);   // TRB.V = raw × 0,4: lượng tử hóa 0,4 V
        QVERIFY(qAbs(logfile::fieldValue(s, 1999, t.fields().at(fPeriod)) - double(1000 + 1999)) <= 0.01 + 1e-9);    // trường 4 byte, µs = raw / 50
        QCOMPARE(logfile::fieldValue(s, 1000, t.fields().at(fDebug)), double((1000 / 50) & 0xFF));
        QCOMPARE(d.events.size(), 4);
        QVERIFY(d.events.first().text.contains("sự kiện 0"));
        QCOMPARE(logfile::deviceName(key), QStringLiteral("MB2 / TRB4"));
        QCOMPARE(d.series.value(logfile::deviceKey(logfile::KindPsu, 3)).count(), 1);
        const proto::Field &slot = proto::psumon::table().fields().at(proto::psumon::kIdxSlot);
        QCOMPARE(logfile::fieldValue(d.series.value(logfile::deviceKey(logfile::KindPsu, 3)), 0, slot), 65.0);

        // File bị cắt giữa chừng vẫn đọc được các khối đầy đủ trước đó, kèm cảnh báo.
        QFile f(path);
        QVERIFY(f.open(QIODevice::ReadWrite));
        QByteArray all = f.readAll();
        f.close();
        QFile cut(dir.path() + "/cut.alog");
        QVERIFY(cut.open(QIODevice::WriteOnly));
        cut.write(all.left(all.size() - 30));
        cut.close();
        logfile::Data part;
        QVERIFY(logfile::load(dir.path() + "/cut.alog", part));
        QVERIFY(!part.warnings.isEmpty());
        QVERIFY(part.series.size() > 0);
        QVERIFY(!logfile::load(dir.path() + "/none.alog", part));
        QFile bad(dir.path() + "/bad.alog");
        QVERIFY(bad.open(QIODevice::WriteOnly));
        bad.write("not a log file at all");
        bad.close();
        QVERIFY(!logfile::load(dir.path() + "/bad.alog", part, &err));
        QVERIFY(err.contains("ACTL"));

        // Nhiều file lên cùng trục thời gian: ghép đúng thứ tự dù thứ tự mở khác nhau.
        logfile::Data late, early;
        {
            logfile::Writer w;
            QVERIFY(w.open(dir.path() + "/b.alog", t0 + 100000));
            w.addTrb(t0 + 100000, 0, 0, 1, monitorFrame(0, 0, v));
            w.close();
            QVERIFY(w.open(dir.path() + "/a.alog", t0));
            w.addTrb(t0 + 5, 0, 0, 1, monitorFrame(0, 0, v));
            w.close();
        }
        QVERIFY(logfile::load(dir.path() + "/b.alog", late));
        QVERIFY(logfile::load(dir.path() + "/a.alog", early));
        logfile::merge(late, early);
        const logfile::Series &m = late.series.value(logfile::deviceKey(logfile::KindTrb, 0, 0));
        QCOMPARE(m.count(), 2);
        QCOMPARE(m.t.first(), t0 + 5);
        QCOMPARE(m.t.last(), t0 + 100000);
        QCOMPARE(late.startMs, t0 + 5);

        // Chu kỳ tối thiểu: không ghi bản tin đến sớm hơn, trừ khi ép (đổi trạng thái).
        QTemporaryDir dir2;
        services::LogRecorder logger(dir2.path(), 10000);
        model::TrbState st;
        st.status = model::Status::Warning;
        st.lastSeenMs = t0;
        st.raw = monitorFrame(2, 3, v);
        logger.logTrb(2, 3, st, false);
        st.lastSeenMs += 2000;
        logger.logTrb(2, 3, st, false);                       // chưa đủ 10 s
        st.lastSeenMs += 2000;
        logger.logTrb(2, 3, st, true);                        // ép ghi
        logger.logEvent(QStringLiteral("sự kiện \"thử\""));
        logger.setRecording(false);
        const QStringList out = QDir(dir2.path()).entryList({"*.alog"});
        QCOMPARE(out.size(), 1);
        logfile::Data r;
        QVERIFY(logfile::load(dir2.path() + "/" + out.first(), r));
        QCOMPARE(r.series.value(logfile::deviceKey(logfile::KindTrb, 2, 3)).count(), 2);
        QCOMPARE(r.events.size(), 1);
        QCOMPARE(r.events.first().text, QStringLiteral("sự kiện \"thử\""));
    }
};

QTEST_MAIN(TrbTest)
#include "trb_test.moc"
