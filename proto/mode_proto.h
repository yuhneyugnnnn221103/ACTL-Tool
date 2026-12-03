#pragma once
// Chọn mode cho ACTL (PC debug -> ACTL, qua Ethernet): ACTL dựa vào bản tin này để quyết định nhận lệnh điều khiển từ luồng nào.
//   Normal (0): luồng chính, ACTL nhận lệnh điều khiển từ RDPU (RDPU Sim)
//   Debug  (1): luồng debug, ACTL nhận lệnh điều khiển từ PC (ACTL Tool)
// Khung 13 byte, TYPE 0x06 nằm ở vị trí byte thiết bị (không có DEV), LEN = tổng độ dài cả khung (big-endian) = 0x000D:
//   [AB CD][06][LEN 00 0D][CMD 01 01][Mode 1B][Dự phòng 00][CRC16][E1 E2]
// CRC16-CCITT-FALSE, byte cao trước, phủ từ byte ngay sau CMD (Mode, Dự phòng); AB CD, TYPE, LEN và CMD không nằm trong CRC (cùng quy ước với các khung khác:
// phần đầu không vào CRC). Không có ACK.
#include <QByteArray>
#include <QString>

namespace proto::mode {

enum Mode : quint8 { Normal = 0, Debug = 1 };

constexpr quint8 kType = 0x06;
constexpr int kLength = 13, kOffType = 2, kOffLen = 3, kOffCmd = 5, kOffMode = 7, kCrcStart = 7;

QByteArray cmd();                       // 01 01
QByteArray buildFrame(Mode mode);       // 13 byte
QString name(Mode mode);                // "Normal" / "Debug"

} // namespace proto::mode
