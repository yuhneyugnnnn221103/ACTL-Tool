#pragma once
// Bản tin giám sát PSU, CMD 2 byte 81 81, 310 byte (cùng độ dài với khung giám sát TRB; các byte thêm là dự phòng) (theo "Định nghĩa bản tin"), CRC phủ từ byte địa chỉ (ngay sau CMD, như TRB):
// [AB CD][81 81][Addr][CỤM 1..4: 4x48B][SUPPLY 24B][RTC 7B][Trip 10B][Dự phòng 24B][CRC 2B][E1 E2]
// Mỗi cụm: 6 giá trị ADC + 2 giá trị AMC (3 byte) rồi 12 giá trị XDP (2 byte).
// Giá trị là số thô (chưa có công thức quy đổi). Supply là thanh ghi CURRENT / VBUS của INA228 (3 byte, dữ liệu ở bit 23..4):
// dòng có dấu (bù 2, 24 bit), áp không dấu. Giá trị lưu trong app là thô đủ 24 bit (so ngưỡng cùng đơn vị với firmware);
// khi hiển thị thì dịch phải 4 bit (supplyShown).
// Bản tin giám sát mới (PROTO_REV 2, nguồn chuẩn PC_MONITOR_GUIDE / PSU_Message_Spec_newTripCodeMonitor_v4): chỉ đổi nội dung từ byte 228 (byte đếm từ 0, AB = byte 0):
//   228..258  31 trip byte (TRIPn = byte 227 + n)         259  bit 0..3 = PWR_EN cụm 1..4, bit 4..7 = FT cụm 1..4 (tức thời)
//   260/264/268/272  safe_state cụm 1..4 (0 BOOT, 1 OFF, 2 ARMING, 3 ON, 4 TRIPPED)
//   261-262/265-266/269-270/273-274  trip_count cụm (u16, TỔNG từ lúc reset, tràn quay vòng)
//   263/267/271/275  mã nguyên nhân lần trip gần nhất của cụm (FF = chưa có); id = (byte - 228) * 8 + bit
//   276 slot ('A') · 277 lệnh cuối (01 điều khiển, 04 ghi cấu hình) · 278 kết quả (0 OK, 2 bật bị từ chối, 3 Flash lỗi, 4 hoãn)
//   279-280 bộ đếm lệnh (u16) · 281-282 rx_badcrc (u16) · 283-284 tx_skipped (u16) · 285-288 uptime giây (u32) · 289 phiên bản giao thức = 2 · 290..305 dự phòng
// Mọi trip đều latch (cụm vào TRIPPED, PWR_EN cắt) đến khi PC gửi ClearTrip; ClearTrip xóa 31 trip byte nhưng KHÔNG xóa trip_count và mã nguyên nhân.
#include "../core/frame.h"
#include "field_table.h"
#include <QSet>
#include <QString>

namespace proto::psumon {

constexpr int kLength = 310, kCrcStart = 4, kOffAddr = 4;
constexpr int kNumCluster = 4, kClusterFields = 20, kNumSupply = 8, kNumRtc = 7, kNumTrip = 31;
constexpr int kProtoRev = 2;      // byte 289; khác 2 thì không giải mã
constexpr int kPollLength = 13;   // khung hỏi 02 02

// Thứ tự trường trong một cụm (cũng là thứ tự trong bảng trường).
enum ClusterField {
    IOutAdc1, TempAdc1, IOutAdc2, TempAdc2, IOutAdc3, TempAdc3, IInAmc, VInAmc,
    VInXdp, VInXdpPeak, VInXdpValley, VOutXdp, VOutXdpPeak, VOutXdpValley,
    IOutXdp, IOutXdpPeak, IOutXdpValley, IOutXdpRms, TempFet, TempXdp
};

constexpr int clusterField(int cluster, ClusterField f) { return cluster * kClusterFields + f; }
constexpr int kIdxSupply0 = kNumCluster * kClusterFields;
constexpr int kIdxRtc0 = kIdxSupply0 + kNumSupply;
constexpr int kIdxTrip0 = kIdxRtc0 + kNumRtc;
// Mở rộng firmware (theo thứ tự byte từ 259).
constexpr int kIdxPwrFt = kIdxTrip0 + kNumTrip;   // byte 259: bit 0..3 PWR_EN, bit 4..7 FT
// Theo từng cụm DCM, mỗi cụm 3 trường: safe_state (1 byte), trip_count (u16), nguyên nhân (1 byte).
constexpr int kFwPerCluster = 3;
constexpr int kIdxCluster0 = kIdxPwrFt + 1;
constexpr int kIdxSafeState(int c) { return kIdxCluster0 + c * kFwPerCluster; }
constexpr int kIdxTripCount(int c) { return kIdxCluster0 + c * kFwPerCluster + 1; }
constexpr int kIdxCause(int c) { return kIdxCluster0 + c * kFwPerCluster + 2; }
constexpr int kIdxSlot = kIdxCluster0 + kNumCluster * kFwPerCluster;   // byte 276: 'A' (app)
constexpr int kIdxLastCmd = kIdxSlot + 1, kIdxLastResult = kIdxSlot + 2, kIdxCmdCount = kIdxSlot + 3;
constexpr int kIdxRxBadCrc = kIdxSlot + 4, kIdxTxSkipped = kIdxSlot + 5, kIdxUptime = kIdxSlot + 6, kIdxProtoRev = kIdxSlot + 7;
constexpr int kNumFields = kIdxProtoRev + 1;

// PWR_EN và FT của cụm c (0..3) từ byte 259 đã giải mã.
inline bool enOn(const QList<double> &values, int c) { return int(values.at(kIdxPwrFt)) >> c & 1; }
inline bool ftOn(const QList<double> &values, int c) { return int(values.at(kIdxPwrFt)) >> (4 + c) & 1; }
inline bool protoOk(const QList<double> &values) { return int(values.at(kIdxProtoRev)) == kProtoRev; }

enum SafeState { SafeBoot = 0, SafeOff = 1, SafeArming = 2, SafeOn = 3, SafeTripped = 4 };   // firmware đã bỏ LOCKOUT (5)
QString safeStateText(int state);
// Trạng thái theo từng cụm DCM (c = 0..3) từ bản tin đã giải mã (values theo thứ tự table()):
bool clusterTripped(const QList<double> &values, int c);   // safe_state của cụm là TRIPPED (kể cả khi EN đã về 0)
bool clusterOff(const QList<double> &values, int c);       // chân EN tắt và cụm không TRIPPED: không so ngưỡng, hiện "OFF"
QSet<int> offClusterFields(const QList<double> &values);   // chỉ số các trường đo của mọi cụm đang OFF (bỏ qua khi so ngưỡng)
           // "BOOT", "OFF", ...
QString tripName(int i);                    // i = 0..30 (TRIP1..31): ý nghĩa cả byte; rỗng nếu chưa dùng
QString tripBitName(int i, int bit);        // rỗng nếu bit chưa dùng
// Nhóm trip để giám sát (giao diện): Cụm 1..4 (DCM MAX + MIN + FT của cụm), INA1..4, Hệ thống (TRIP31). Chỉ gồm các bit có ý nghĩa, không có bit dự phòng.
enum TripCategory { CatCluster1, CatCluster2, CatCluster3, CatCluster4, CatIna1, CatIna2, CatIna3, CatIna4, CatSystem, kNumTripCategories };
struct TripBit { int byte; int bit; QString name; };   // byte 0..30 (TRIPn = byte + 1)
QString tripCategoryName(int cat);
QList<TripBit> tripCategoryBits(int cat);                          // các bit có ý nghĩa của nhóm, theo thứ tự byte
int tripCategoryActive(const QList<double> &values, int cat);      // số bit đang set trong nhóm
QList<TripBit> tripUnassignedSet(const QList<double> &values);     // bit đang set nhưng chưa gán ý nghĩa (nên không thuộc nhóm nào)
QString causeText(int id);                  // id = (byte - 228) * 8 + bit; 0xFF = chưa có
QString lastCmdText(int cmd);               // 01 điều khiển, 04 ghi cấu hình
QString lastResultText(int result);         // 0 OK, 2 bật bị từ chối, 3 Flash lỗi, 4 hoãn
double supplyShown(double raw);             // dịch phải 4 bit (bậc thang xuống), giữ dấu

QByteArray cmd();   // 81 81
QByteArray pollCmd();                       // 02 02
core::FrameSpec pollSpec(bool checkCrc);    // khung hỏi giám sát 13 byte (cho giả lập/test)
QByteArray buildPoll(int addr);
QByteArray buildFrame(int addr, const QList<double> &values);   // 81 81 đủ 310 byte (giả lập/test)
core::FrameSpec spec(bool checkCrc);
const FieldTable &table();

// Nhãn tiếng Việt cho giao diện (tên trong bảng trường là mã ASCII dùng cho CSV và file ngưỡng).
QString clusterFieldLabel(int f);  // f = ClusterField
QString supplyLabel(int i);        // i = 0..kNumSupply-1
QString rtcLabel(int i);

} // namespace proto::psumon
