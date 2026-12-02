#include "log_filter.h"
#include "../proto/gateway_header_proto.h"

namespace ui {

QString eventTag(EventKind k)
{
    switch (k) {
    case EventKind::Trip:  return QStringLiteral("TRIP");   // TRB/PSU vào trạng thái Trip
    case EventKind::Warn:  return QStringLiteral("WARN");   // giá trị vượt ngưỡng
    case EventKind::Ok:    return QStringLiteral("OK");     // trở lại bình thường
    case EventKind::Pg:    return QStringLiteral("PG");     // Power Good
    case EventKind::Ctrl:  return QStringLiteral("CTRL");   // lệnh điều khiển / beam đã gửi
    case EventKind::Debug: return QStringLiteral("DBG");    // chế độ Debug
    case EventKind::Net:   return QStringLiteral("NET");    // kết nối, ngắt kết nối Gateway
    case EventKind::Err:   return QStringLiteral("ERR");    // lỗi đường truyền, file, nhập liệu
    }
    return {};
}

QString tagged(EventKind k, const QString &text) { return QStringLiteral("[%1] %2").arg(eventTag(k), text); }

FrameClass classifyFrame(const QByteArray &raw)
{
    FrameClass c;
    const QByteArray inner = proto::gwhdr::strip(raw);   // khung PC gửi xuống Gateway có DEV + LEN sau AB CD: phân loại theo khung gốc
    if (!inner.isEmpty()) return classifyFrame(inner);
    if (raw.size() < 4) return c;
    if (raw.size() == 42 && quint8(raw.at(12)) == 0xEF && quint8(raw.at(13)) == 0xFF) { c.group = LogBeam; return c; }   // bản tin beam: 3 khung 14 byte, đuôi EF FF
    const quint16 cmd = quint16(quint8(raw.at(2)) << 8 | quint8(raw.at(3)));
    switch (cmd) {
    case 0x2323:            // giám sát TRB
    case 0xA2A2:            // điều khiển TRB
    case 0x1414:            // beam TRB
        c.group = LogTrbMonitor;
        if (raw.size() >= 6) { c.mb = quint8(raw.at(4)); c.trb = quint8(raw.at(5)); }
        break;
    case 0x8181: case 0x0101:
        c.group = LogPsuMonitor;
        break;
    default:
        break;
    }
    return c;
}

} // namespace ui
