#include "psu_monitor_proto.h"
#include <cmath>

namespace proto::psumon {

namespace {
struct Def { const char *name; const char *label; int size; };

const Def kCluster[kClusterFields] = {
    {"I_OUT_ADC1", "Dòng Output ADC 1", 3},   {"TEMP_ADC1", "Nhiệt độ ADC 1", 3},
    {"I_OUT_ADC2", "Dòng Output ADC 2", 3},   {"TEMP_ADC2", "Nhiệt độ ADC 2", 3},
    {"I_OUT_ADC3", "Dòng Output ADC 3", 3},   {"TEMP_ADC3", "Nhiệt độ ADC 3", 3},
    {"I_IN_AMC", "Dòng Input AMC", 3},        {"V_IN_AMC", "Áp Input AMC", 3},
    {"V_IN_XDP", "Áp XDP (VIN)", 2},          {"V_IN_XDP_PEAK", "Áp XDP PEAK (VIN)", 2},
    {"V_IN_XDP_VALLEY", "Áp XDP VALLEY (VIN)", 2},
    {"V_OUT_XDP", "Áp XDP (VOUT)", 2},        {"V_OUT_XDP_PEAK", "Áp XDP PEAK (VOUT)", 2},
    {"V_OUT_XDP_VALLEY", "Áp XDP VALLEY (VOUT)", 2},
    {"I_OUT_XDP", "Dòng tổng XDP (IOUT)", 2}, {"I_OUT_XDP_PEAK", "Dòng tổng XDP PEAK (IOUT)", 2},
    {"I_OUT_XDP_VALLEY", "Dòng tổng XDP VALLEY (IOUT)", 2},
    {"I_OUT_XDP_RMS", "Dòng tổng XDP RMS (IOUT)", 2},
    {"TEMP_FET", "Nhiệt độ FET", 2},          {"TEMP_XDP", "Nhiệt độ XDP", 2},
};
const Def kSupply[kNumSupply] = {
    {"I_DCM", "Dòng DCM Supply", 3}, {"V_DCM", "Áp DCM Supply", 3}, {"I_5V", "Dòng 5V", 3}, {"V_5V", "Áp 5V", 3},
    {"I_3V3_1", "Dòng 3V3_1", 3},    {"V_3V3_1", "Áp 3V3_1", 3},    {"I_3V3_2", "Dòng 3V3_2", 3},
    {"V_3V3_2", "Áp 3V3_2", 3},
};
const char *const kRtc[kNumRtc] = {"YEAR", "MONTH", "DAY", "HOUR", "MINUTE", "SECOND", "MS"};
const char *const kRtcLabel[kNumRtc] = {"Năm", "Tháng", "Ngày", "Giờ", "Phút", "Giây", "Mili giây"};
}

QByteArray cmd() { return QByteArray::fromHex("8181"); }

core::FrameSpec spec(bool checkCrc)
{
    // Gateway thay khung của PSU không phản hồi / sai CRC / lỗi bằng khung chỉ có địa chỉ: AB CD 81 81 ADDR, data và CRC toàn 0x00, E1 E2 (như TRB).
    return {cmd(), kLength, kCrcStart, checkCrc, QStringLiteral("PSU giám sát"), kOffAddr + 1};
}

static FieldTable build()
{
    FieldTable t;
    int off = kOffAddr + 1;
    auto add = [&](const QString &name, int size, const QString &group) { t.add(name, off, size, 1.0, {}, group); off += size; };

    for (int c = 0; c < kNumCluster; ++c) {
        const QString group = QStringLiteral("Cụm %1").arg(c + 1);
        for (const Def &d : kCluster) add(QStringLiteral("C%1.%2").arg(c + 1).arg(d.name), d.size, group);
    }
    for (const Def &d : kSupply) {
        add(QStringLiteral("SUPPLY.") + d.name, d.size, QStringLiteral("Supply"));
        if (d.name[0] == 'I') t.setSigned(t.size() - 1);                   // dòng có dấu, áp không dấu
    }
    for (const char *n : kRtc) add(QStringLiteral("RTC.") + n, 1, QStringLiteral("RTC"));
    for (int i = 1; i <= kNumTrip; ++i) add(QStringLiteral("TRIP%1").arg(i), 1, QStringLiteral("Trip"));   // byte 228..258
    // Từ byte 259 (bản tin PROTO_REV 2): PWR_EN/FT, từng cụm (safe_state, trip_count u16, nguyên nhân), slot, lệnh cuối, bộ đếm, uptime, phiên bản giao thức.
    const QString fw = QStringLiteral("Firmware");
    auto fwAdd = [&](const QString &name, int size) { t.add(name, off, size, 1.0, {}, fw); off += size; };
    fwAdd(QStringLiteral("FW.PWR_EN_FT"), 1);
    for (int c = 1; c <= kNumCluster; ++c) {
        fwAdd(QStringLiteral("FW.SAFE_STATE%1").arg(c), 1);
        fwAdd(QStringLiteral("FW.TRIP_COUNT%1").arg(c), 2);
        fwAdd(QStringLiteral("FW.CAUSE%1").arg(c), 1);
    }
    fwAdd(QStringLiteral("FW.SLOT"), 1);
    fwAdd(QStringLiteral("FW.LAST_CMD"), 1);
    fwAdd(QStringLiteral("FW.LAST_RESULT"), 1);
    fwAdd(QStringLiteral("FW.CMD_COUNT"), 2);
    fwAdd(QStringLiteral("FW.RX_BADCRC"), 2);
    fwAdd(QStringLiteral("FW.TX_SKIPPED"), 2);
    fwAdd(QStringLiteral("FW.UPTIME"), 4);
    fwAdd(QStringLiteral("FW.PROTO_REV"), 1);
    Q_ASSERT(t.size() == kNumFields && off == 290);   // byte 290..305 dự phòng, rồi CRC (306-307), E1 E2
    return t;
}

const FieldTable &table()
{
    static const FieldTable t = build();
    return t;
}

QByteArray pollCmd() { return QByteArray::fromHex("0202"); }

core::FrameSpec pollSpec(bool checkCrc) { return {pollCmd(), kPollLength, kCrcStart, checkCrc, QStringLiteral("PSU hỏi giám sát")}; }

QByteArray buildPoll(int addr)
{
    QByteArray f(kPollLength, 0);
    f.replace(2, 2, pollCmd());
    f[kOffAddr] = char(addr);
    core::seal(f, kCrcStart);
    return f;
}

QByteArray buildFrame(int addr, const QList<double> &values)
{
    QByteArray f(kLength, 0);
    f.replace(2, 2, cmd());
    f[kOffAddr] = char(addr);
    table().encode(values, f);
    core::seal(f, kCrcStart);
    return f;
}

bool clusterTripped(const QList<double> &values, int c)
{
    const int st = int(values.at(kIdxSafeState(c)));
    return st == SafeTripped;
}

bool clusterOff(const QList<double> &values, int c)
{
    return !enOn(values, c) && !clusterTripped(values, c);
}

QSet<int> offClusterFields(const QList<double> &values)
{
    QSet<int> out;
    for (int c = 0; c < kNumCluster; ++c) {
        if (!clusterOff(values, c)) continue;
        const int first = clusterField(c, ClusterField(0));
        for (int f = 0; f < kClusterFields; ++f) out.insert(first + f);
    }
    return out;
}

QString safeStateText(int state)
{
    switch (state) {
    case SafeBoot:    return QStringLiteral("BOOT");
    case SafeOff:     return QStringLiteral("OFF");
    case SafeArming:  return QStringLiteral("ARMING");
    case SafeOn:      return QStringLiteral("ON");
    case SafeTripped: return QStringLiteral("TRIPPED");
    default:          return QStringLiteral("? (%1)").arg(state);
    }
}

double supplyShown(double raw) { return std::floor(raw / 16.0); }

// Bảng trip (31 byte, TRIPn = byte 227 + n). Bit của phần cứng chưa có luôn 0.
//   TRIP1/3/5/7:   DCM MAX cụm 1..4: bit 0..2 I_OUT_ADC1..3 vượt MAX, bit 3..5 TEMP_ADC1..3 vượt MAX, bit 6 FT, bit 7 dự phòng
//   TRIP10/12/14/16: DCM MIN cụm 1..4: bit 0..5 như trên (dưới MIN)
//   TRIP19..22:    INA1..4: bit0 TMPOL, bit1 SHNTOL, bit2 SHNTUL, bit3 BUSOL, bit4 BUSUL
//   TRIP31:        bit0 cấu hình INA sai; bit1..4 không đọc được INA1..4 (firmware chưa phát sinh); bit5 mất I2C; bit6 ALERT cắt nhưng không rõ nguyên nhân
//   TRIP2/4/6/8, 9, 11/13/15/17, 18 (AMC/XDP, Supply) và TRIP23..30 (XDP1..4): chưa dùng (00)
namespace {
enum TripGroup { None, DcmMax, DcmMin, Ina, Sys };
struct TripSlot { TripGroup group; int index; };   // index: cụm (DcmMax/DcmMin) hoặc INA (0..3)
TripSlot tripSlot(int i)
{
    if (i == 0 || i == 2 || i == 4 || i == 6) return {DcmMax, i / 2};
    if (i == 9 || i == 11 || i == 13 || i == 15) return {DcmMin, (i - 9) / 2};
    if (i >= 18 && i <= 21) return {Ina, i - 18};
    if (i == 30) return {Sys, 0};
    return {None, 0};
}
}

QString tripName(int i)
{
    const TripSlot t = i >= 0 && i < kNumTrip ? tripSlot(i) : TripSlot{None, 0};
    switch (t.group) {
    case DcmMax: return QStringLiteral("DCM cụm %1 vượt MAX").arg(t.index + 1);
    case DcmMin: return QStringLiteral("DCM cụm %1 dưới MIN").arg(t.index + 1);
    case Ina:    return QStringLiteral("INA%1").arg(t.index + 1);
    case Sys:    return QStringLiteral("Hệ thống");
    default:     return {};
    }
}

QString tripBitName(int i, int bit)
{
    if (i < 0 || i >= kNumTrip || bit < 0 || bit > 7) return {};
    const TripSlot t = tripSlot(i);
    switch (t.group) {
    case DcmMax: case DcmMin: {
        const bool max = t.group == DcmMax;
        const QString suffix = max ? QStringLiteral("vượt MAX") : QStringLiteral("dưới MIN");
        const QString cl = QStringLiteral("Cụm %1: ").arg(t.index + 1);
        if (bit < 3) return cl + QStringLiteral("I_OUT_ADC%1 %2").arg(bit + 1).arg(suffix);
        if (bit < 6) return cl + QStringLiteral("TEMP_ADC%1 %2").arg(bit - 2).arg(suffix);
        if (bit == 6 && max) return cl + QStringLiteral("FT (chân báo lỗi DCM)");
        return {};
    }
    case Ina: {
        static const char *const kIna[] = {"TMPOL (quá nhiệt)", "SHNTOL (quá dòng shunt)", "SHNTUL (dưới dòng shunt)", "BUSOL (quá áp bus)", "BUSUL (sụt áp bus)"};
        return bit < 5 ? QStringLiteral("INA%1 %2").arg(t.index + 1).arg(QString::fromUtf8(kIna[bit])) : QString();
    }
    case Sys: {
        switch (bit) {
        case 0: return QStringLiteral("Cấu hình INA sai");
        case 1: case 2: case 3: case 4: return QStringLiteral("Không đọc được INA%1 (firmware chưa phát sinh)").arg(bit);
        case 5: return QStringLiteral("Mất liên lạc I²C");
        case 6: return QStringLiteral("ALERT cắt nhưng không rõ nguyên nhân");
        default: return {};
        }
    }
    default: return {};
    }
}

QString tripCategoryName(int cat)
{
    if (cat >= CatCluster1 && cat <= CatCluster4) return QStringLiteral("Cụm %1").arg(cat + 1);
    if (cat >= CatIna1 && cat <= CatIna4) return QStringLiteral("INA%1").arg(cat - CatIna1 + 1);
    return cat == CatSystem ? QStringLiteral("Hệ thống") : QString();
}

QList<TripBit> tripCategoryBits(int cat)
{
    QList<int> bytes;
    if (cat >= CatCluster1 && cat <= CatCluster4) bytes = {2 * cat, 9 + 2 * cat};     // DCM MAX (TRIP1/3/5/7) rồi DCM MIN (TRIP10/12/14/16)
    else if (cat >= CatIna1 && cat <= CatIna4) bytes = {18 + (cat - CatIna1)};         // TRIP19..22
    else if (cat == CatSystem) bytes = {30};                                           // TRIP31
    QList<TripBit> out;
    for (int b : bytes)
        for (int bit = 0; bit < 8; ++bit) {
            const QString n = tripBitName(b, bit);
            if (!n.isEmpty()) out.append({b, bit, n});
        }
    return out;
}

int tripCategoryActive(const QList<double> &values, int cat)
{
    int n = 0;
    for (const TripBit &t : tripCategoryBits(cat)) n += int(values.at(kIdxTrip0 + t.byte)) >> t.bit & 1;
    return n;
}

QList<TripBit> tripUnassignedSet(const QList<double> &values)
{
    QList<TripBit> out;
    for (int i = 0; i < kNumTrip; ++i)
        for (int bit = 0; bit < 8; ++bit)
            if ((int(values.at(kIdxTrip0 + i)) >> bit & 1) && tripBitName(i, bit).isEmpty())
                out.append({i, bit, QStringLiteral("TRIP%1 bit %2 (chưa gán ý nghĩa)").arg(i + 1).arg(bit)});
    return out;
}

QString causeText(int id)
{
    if (id == 0xFF) return QStringLiteral("chưa có");
    const QString n = id >= 0 && id <= 247 ? tripBitName(id / 8, id % 8) : QString();
    return n.isEmpty() ? QStringLiteral("mã %1").arg(id) : n;
}

QString lastCmdText(int cmd)
{
    return cmd == 0x01 ? QStringLiteral("01 điều khiển") : cmd == 0x04 ? QStringLiteral("04 ghi cấu hình") : cmd == 0 ? QStringLiteral("chưa có") : QStringLiteral("%1 (lạ)").arg(cmd, 2, 16, QLatin1Char('0')).toUpper();
}

QString lastResultText(int r)
{
    switch (r) {
    case 0: return QStringLiteral("OK");
    case 2: return QStringLiteral("bật bị từ chối (cụm đang TRIPPED)");
    case 3: return QStringLiteral("Flash lỗi");
    case 4: return QStringLiteral("hoãn");
    default: return QStringLiteral("mã %1").arg(r);
    }
}

QString clusterFieldLabel(int f) { return QString::fromUtf8(kCluster[f].label); }
QString supplyLabel(int i) { return QString::fromUtf8(kSupply[i].label); }
QString rtcLabel(int i) { return QString::fromUtf8(kRtcLabel[i]); }

} // namespace proto::psumon
