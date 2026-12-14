#pragma once
// Điều khiển beam (chỉ gửi, không có trả lời), đi chung đường Ethernet giám sát/điều khiển. Một lần gửi là 42 byte = 3 khung 14 byte nối nhau:
//   khung 14 byte: [AB CD][ESP 2B][BETA 2B][FREQ 2B][MODE 2B][CRC 2B][EF FF]   (byte đếm từ 1: ESP 3-4, BETA 5-6, FREQ 7-8, MODE 9-10, CRC 11-12)
//   Ba khung ứng với ba mode, byte 10 của MODE lần lượt 0x01, 0x10, 0x11; mỗi khung có ESP, BETA, FREQ, MODE (byte 9) riêng, CRC và đuôi riêng.
//   Riêng khung này gửi little endian (byte thấp trước) cho mọi trường 2 byte, kể cả CRC.
//   ESP, BETA: số có dấu bù 2, 1 chữ số sau dấu phẩy, gửi giá trị x 10
//   FREQ: số nguyên MHz (không dấu)
//   MODE: byte 9 = số nguyên 0..255 (người dùng nhập riêng cho từng khung); byte 10 = 0x01 / 0x10 / 0x11 theo thứ tự khung
//   CRC16-CCITT-FALSE tính từ HEADER (AB CD) tới hết MODE (byte 1..10), ghi byte thấp trước; riêng khung beam tính như vậy. Đuôi khung là EF FF (khác E1 E2 của các khung khác).
// 42 byte này là một bản tin độc lập: khi gửi qua Gateway có thêm DEV + LEN sau AB CD đầu tiên (gateway_header_proto.h), LEN = 45.
//
// Chiều ngược lại (chế độ Normal): RDPU gửi bản tin beam tới ACTL qua RS422, ACTL forward thêm cho PC (đường Debug) qua Ethernet. Giả định khung forward
// giống chiều PC -> Gateway: [AB CD][05][LEN 2B big-endian = 47][42 byte beam nguyên vẹn] (3 khung 14 byte như trên). parseForward bóc và kiểm CRC / đuôi từng khung.
#include "../core/frame.h"
#include <QByteArray>
#include <QList>
#include <QString>

namespace proto::beameth {

constexpr int kFrameLength = 14, kFrameCount = 3, kLength = kFrameLength * kFrameCount;   // kLength = 42 byte mỗi lần gửi
constexpr double kAngleMax = 3276.7, kAngleMin = -3276.8;   // giới hạn của số 16 bit có dấu chia 10
constexpr int kFreqMax = 65535, kModeValueMax = 255;

// Giá trị của một khung (một mode).
struct FrameParams {
    double esp = 0, beta = 0;          // đơn vị như người dùng nhập (một chữ số sau dấu phẩy)
    int freqMhz = 0;
    int modeValue = 0;                 // byte 9 của MODE
};

// Ba khung, theo thứ tự mode 01, 10, 11 (modeByte(k)).
struct Params {
    FrameParams frame[kFrameCount];
};

quint8 modeByte(int index);            // byte 10 của khung thứ index (0..2): 0x01, 0x10, 0x11
qint16 toTenths(double v);             // làm tròn v x 10 tới số nguyên gần nhất

// ---- Bản tin beam do ACTL forward lên PC ----
constexpr quint8 kForwardType = 0x05;
constexpr int kForwardHeader = 5, kForwardLength = kForwardHeader + kLength;   // 47
core::FrameSpec forwardSpec();                                                 // đăng ký vào FrameRegistry (không kiểm CRC/đuôi ở tầng tách khung)

struct Sample {
    int index = 0;                     // 0..2 theo thứ tự khung (mode 01, 10, 11)
    quint8 mode = 0;                   // byte 10 của MODE
    double esp = 0, beta = 0;          // độ (đã chia 10)
    int freqMhz = 0;
    int modeValue = 0;                 // byte 9 của MODE
};
// Bóc khung forward 47 byte thành các mẫu của những khung con hợp lệ (đúng đầu, đuôi, CRC và byte mode). bad = số khung con bị loại.
QList<Sample> parseForward(const QByteArray &frame, int *bad = nullptr);

// Rỗng nếu hợp lệ, ngược lại là câu báo lỗi.
QString validate(const Params &p);
// Dựng bản tin 42 byte (đã kiểm tra hợp lệ); trả rỗng nếu tham số không hợp lệ.
QByteArray buildFrame(const Params &p);

} // namespace proto::beameth
