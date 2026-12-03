#pragma once
#include "../core/link.h"
#include "../proto/mode_proto.h"
#include <QHash>

namespace services {

// Gửi mode (Normal / Debug) cho ACTL qua link Ethernet. Không có ACK: "đã gửi" chỉ có nghĩa là đã ghi ra đường truyền,
// nên mode hiện hiển thị là mode vừa gửi lần gần nhất (không phải xác nhận từ ACTL).
class ModeControl : public QObject {
    Q_OBJECT
public:
    explicit ModeControl(core::Link *link, QObject *parent = nullptr);

    void sendMode(proto::mode::Mode mode);
    bool hasSent() const { return m_hasSent; }
    proto::mode::Mode lastSent() const { return m_last; }

signals:
    void modeSent(int mode, bool sent);     // sent = false: không ghi được ra đường truyền (chưa kết nối)

private:
    core::Link *m_link;
    QHash<quint64, proto::mode::Mode> m_pending;
    proto::mode::Mode m_last = proto::mode::Normal;
    bool m_hasSent = false;
};

} // namespace services
