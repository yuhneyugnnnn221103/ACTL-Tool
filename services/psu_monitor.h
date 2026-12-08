#pragma once
#include "alarm_engine.h"
#include "../core/link.h"
#include "../model/psu_store.h"
#include <QHash>

namespace services {

// Nhận bản tin giám sát PSU từ link và cập nhật PsuStore. Ngưỡng và cảnh báo khóa theo (địa chỉ PSU, 0).
class PsuMonitor : public QObject {
    Q_OBJECT
public:
    static bool registerFrames(core::FrameRegistry &registry, bool checkCrc);

    PsuMonitor(core::Link *link, model::PsuStore *store, AlarmEngine *alarms = nullptr, QObject *parent = nullptr);
    quint64 badAddressFrames() const { return m_badAddress; }

public slots:
    void onFrame(const core::Frame &frame);
    // PSU không trả lời lần hỏi (Debug COM hết thời gian chờ): chỉ tính vào thống kê lỗi. KHÔNG đặt X (X chỉ khi nhận khung rỗng);
    // không nhận được khung nào trong staleMs thì thành "?" nhờ PsuStore::markStale.
    void onSilent(int addr);

signals:
    void psuUpdated(int addr, bool statusChanged);
    // Sự kiện suy ra từ độ thay đổi giữa hai bản tin (PSU không gửi thời gian trip, nên thời điểm là lúc PC nhận):
    void tripDetected(int addr, const QString &text);     // trip_count của một cụm đổi (kể cả mất nhiều lần trip giữa hai lần đọc)
    void psuReset(int addr);                              // uptime giảm: PSU vừa reset
    void protocolMismatch(int addr, int rev);             // byte 289 khác PROTO_REV: không giải mã (chỉ báo khi giá trị đổi)

private:
    void detectTrips(int addr, const QList<double> &values);

    model::PsuStore *m_store;
    AlarmEngine *m_alarms;
    quint64 m_badAddress = 0;
    QHash<int, int> m_lastBadRev;   // phiên bản lạ đã báo gần nhất theo PSU (để không báo lặp)
};

} // namespace services
