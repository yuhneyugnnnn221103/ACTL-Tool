#pragma once
// Trạng thái mới nhất của các PSU, địa chỉ liên tiếp từ firstAddr. Chỉ truy cập từ thread UI.
#include "device_store.h"

namespace model {

struct PsuState {
    ReplyStats reply;
    Status status = Status::NoData;
    Status lastLive = Status::NoData;   // trạng thái gần nhất khác Lost / NoData
    qint64 lastSeenMs = 0;
    quint64 frames = 0;
    QList<double> values;   // theo thứ tự bảng trường proto::psumon::table()
    QList<int> alarms;      // chỉ số các trường đang vượt ngưỡng
    QByteArray raw;
    bool noReply = false;   // X: vừa nhận khung RỖNG (toàn 00) của Gateway cho PSU này và chưa có bản tin thật nào sau đó; tự hết khi quá hạn không nhận thêm khung nào
    qint64 lastRxMs = 0;    // lần nhận khung rỗng gần nhất (khung thật thì lastSeenMs): còn nhận được khung thì chưa phải "?"
    // Bộ đếm sức khỏe liên lạc chỉ có ý nghĩa theo độ tăng: lưu giá trị lúc thấy khung đầu tiên (hoặc lúc PSU reset, uptime giảm).
    quint32 rxBadCrcBase = 0, txSkippedBase = 0;
    // trip_count của từng cụm đã được người vận hành xác nhận trên giao diện (latch phía giao diện, độc lập với ClearTrip gửi tới PSU).
    int ackTripCount[4] = {0, 0, 0, 0};
};

class PsuStore : public QObject {
    Q_OBJECT
public:
    PsuStore(int firstAddr, int count, QObject *parent = nullptr);

    int firstAddr() const { return m_firstAddr; }
    int count() const { return m_psus.size(); }
    bool contains(int addr) const { return addr >= m_firstAddr && addr < m_firstAddr + m_psus.size(); }
    const PsuState &psu(int addr) const { return m_psus.at(addr - m_firstAddr); }

    // Trạng thái một cụm DCM (0..3; chỉ số 4 = nhóm Supply): mất kết nối/chưa có dữ liệu theo PSU, Quá ngưỡng nếu có giá trị của cụm
    // vượt ngưỡng, còn lại Tốt. Trip chưa gán được cho cụm vì chưa có bảng trip code, nên không hiện ở đây.
    // Cụm (0..3) đang TRIPPED theo safe_state của cụm; cụm đang OFF (chân EN tắt, không TRIPPED) không so ngưỡng. Cụm OFF vẫn có thể TRIPPED: lúc đó hiện Trip, không hiện OFF. Ô Supply (4) không có hai trạng thái này.
    bool clusterTripped(int addr, int cluster) const;
    bool clusterOff(int addr, int cluster) const;
    Status clusterStatus(int addr, int cluster) const;
    QList<int> clusterAlarms(int addr, int cluster) const;
    // Trạng thái để tô màu ô: mất kết nối thì lấy theo số liệu cuối (cụm: Quá ngưỡng hoặc Tốt; PSU: Trip > Quá ngưỡng > Tốt).
    Status clusterDisplayStatus(int addr, int cluster) const;
    Status displayStatus(int addr) const;
    bool isLost(int addr) const { return psu(addr).status == Status::Lost; } // chỉ số trường (trong bảng giám sát) đang vượt ngưỡng

    void updatePsu(int addr, const QList<double> &values, const QByteArray &raw, qint64 timestampMs,
                   Status status, const QList<int> &alarms = {});
    // Độ tăng rx_badcrc / tx_skipped (u16, quay vòng) từ lúc thấy khung đầu hoặc lúc PSU reset.
    int rxBadCrcDelta(int addr) const;
    int txSkippedDelta(int addr) const;
    // Trip chưa xác nhận: trip_count của cụm khác giá trị đã xác nhận. PSU chỉ giữ trip tới ClearTrip, giao diện giữ cảnh báo tới khi người vận hành xác nhận.
    bool tripUnacked(int addr, int cluster) const;
    bool anyTripUnacked(int addr) const;
    void acknowledgeTrips(int addr);
    void markStale(qint64 nowMs, int staleMs); // quá hạn -> Lost
    void recordReply(int addr, bool empty);
    void resetReplyStats();
    void setNoReply(int addr, bool on);
    void markEmpty(int addr, qint64 timestampMs);   // nhận khung rỗng: đặt X và ghi nhận còn nhận được khung (không chuyển Lost)

signals:
    void psuStatusChanged(int addr, model::Status from, model::Status to);

private:
    void setStatus(int addr, Status s);

    int m_firstAddr;
    QList<PsuState> m_psus;
};

} // namespace model
