#pragma once
// Phần đầu thêm cho MỌI bản tin PC -> Gateway trên đường Ethernet (điều khiển TRB / PSU), để Gateway biết chuyển cho
// loại thiết bị nào và biết độ dài trọn khung (mỗi lệnh là một bản tin độc lập):
//   [AB CD][DEV][LEN 2B, big-endian][CMD ...][...][CRC][E1 E2]
//   DEV: 0x01 = TRB, 0x02 = PSU, 0x03 = TRSU (sau này).
//   LEN: tổng độ dài của cả khung SAU KHI chèn (tính cả AB CD, DEV, LEN, CMD ... E1 E2).
//   CRC vẫn tính từ byte địa chỉ như khung gốc (DEV và LEN không nằm trong CRC), nên không đổi khi Gateway bỏ 3 byte này đi để ghép lại khung gốc gửi xuống thiết bị.
// Không áp dụng cho chiều trả lời (Gateway -> PC, vẫn là khung gốc) và cho bản tin beam 42 byte (đi đường RS422 COM riêng, không qua Ethernet).
#include <QByteArray>

namespace proto::gwhdr {

enum Device : quint8 { Trb = 0x01, Psu = 0x02, Trsu = 0x03 };
constexpr int kOffDevice = 2;
constexpr int kExtra = 3;                  // DEV + LEN(2)

// DEV cho từng loại bản tin điều khiển: lệnh TRB (A2, 14 14) đi cho TRB, lệnh PSU đi cho PSU.
constexpr Device kDevTrbControl = Trb, kDevPsuControl = Psu;

// Chèn DEV và LEN sau AB CD.
QByteArray add(Device dev, const QByteArray &frame);
QByteArray insert(Device dev, const QByteArray &frame);
// Bỏ DEV và LEN, ghép lại khung gốc; rỗng nếu thiếu AB CD, DEV không hợp lệ hoặc LEN không bằng độ dài khung.
QByteArray strip(const QByteArray &frame);

} // namespace proto::gwhdr
