#include "psu_monitor.h"
#include "../proto/psu_address.h"
#include "../proto/psu_monitor_proto.h"

namespace services {

using namespace proto;

bool PsuMonitor::registerFrames(core::FrameRegistry &registry, bool checkCrc)
{
    return registry.add(psumon::spec(checkCrc));
}

PsuMonitor::PsuMonitor(core::Link *link, model::PsuStore *store, AlarmEngine *alarms, QObject *parent)
    : QObject(parent), m_store(store), m_alarms(alarms)
{
    connect(link, &core::Link::frameReceived, this, &PsuMonitor::onFrame);
}

void PsuMonitor::onSilent(int addr)
{
    if (m_store->contains(addr)) m_store->recordReply(addr, true);
}

// So với bản tin trước: uptime giảm = PSU vừa reset; trip_count của cụm đổi (so khác nhau, không phải lớn hơn, vì u16 quay vòng) = có trip mới.
// Gọi trước khi ghi bản tin mới vào store, và trước khi người vận hành gửi ClearTrip nên 31 trip byte của lần trip này luôn được ghi vào log.
void PsuMonitor::detectTrips(int addr, const QList<double> &v)
{
    const model::PsuState &prev = m_store->psu(addr);
    if (prev.frames == 0 || prev.values.size() != v.size()) return;       // lần đầu thấy PSU: trip_count là lịch sử từ lúc reset, không phải trip mới
    if (v.at(psumon::kIdxUptime) < prev.values.at(psumon::kIdxUptime)) { emit psuReset(addr); return; }
    for (int c = 0; c < psumon::kNumCluster; ++c) {
        const int now = int(v.at(psumon::kIdxTripCount(c))), was = int(prev.values.at(psumon::kIdxTripCount(c)));
        if (now == was) continue;
        const int delta = (now - was) & 0xFFFF;
        QStringList bytes;
        for (int i = 0; i < psumon::kNumTrip; ++i) bytes << QStringLiteral("%1").arg(int(v.at(psumon::kIdxTrip0 + i)), 2, 16, QLatin1Char('0')).toUpper();
        const int cause = int(v.at(psumon::kIdxCause(c)));
        QString text = QStringLiteral("PSU %1 cụm %2: TRIP mới (tổng %3 lần từ lúc reset), nguyên nhân: %4 [mã %5]")
                           .arg(proto::psuaddr::displayNo(addr)).arg(c + 1).arg(now).arg(psumon::causeText(cause)).arg(cause);
        if (delta >= 2) text += QStringLiteral("; MẤT ≥ %1 lần trip giữa hai lần đọc (chỉ có nguyên nhân của lần cuối)").arg(delta - 1);
        text += QStringLiteral("; trip byte: ") + bytes.join(' ');
        emit tripDetected(addr, text);
    }
}

void PsuMonitor::onFrame(const core::Frame &frame)
{
    if (frame.cmd != psumon::cmd()) return;
    const int addr = frame.at(psumon::kOffAddr);
    if (!m_store->contains(addr)) { ++m_badAddress; return; }

    if (frame.empty) {                    // khung rỗng (toàn 00) của Gateway: X ngay; khung rỗng không đưa PSU sang "mất kết nối" (không đếm số khung rỗng)
        m_store->recordReply(addr, true);
        m_store->markEmpty(addr, frame.timestampMs);
        return;
    }
    const QList<double> v = psumon::table().decode(frame.raw);
    if (!psumon::protoOk(v)) {            // bản tin không phải PROTO_REV 2: offset khác hẳn, không giải mã (tính là khung lỗi)
        m_store->recordReply(addr, true);
        const int rev = int(v.at(psumon::kIdxProtoRev));
        if (m_lastBadRev.value(addr, -1) != rev) { m_lastBadRev[addr] = rev; emit protocolMismatch(addr, rev); }
        return;
    }
    m_lastBadRev.remove(addr);
    m_store->recordReply(addr, false);
    detectTrips(addr, v);
    // Như TRB: có trip code khác 0 là Trip, ưu tiên hơn Quá ngưỡng. Thêm: một cụm DCM ở TRIPPED (safe_state của cụm) cũng là Trip, kể cả cụm đã OFF (EN = 0).
    bool trip = false;
    for (int i = 0; i < psumon::kNumTrip; ++i) trip = trip || v.at(psumon::kIdxTrip0 + i) != 0;   // 31 trip byte
    for (int c = 0; c < psumon::kNumCluster; ++c) trip = trip || psumon::clusterTripped(v, c);

    // Cụm đang tắt (chân EN = 0, không trip) không so ngưỡng: số đo của cụm tắt không có ý nghĩa và không được kéo trạng thái PSU lên Quá ngưỡng.
    const QList<int> bad = m_alarms ? m_alarms->check(addr, 0, v, psumon::offClusterFields(v)) : QList<int>();
    const model::Status before = m_store->psu(addr).status;
    const model::Status now = trip ? model::Status::Trip : bad.isEmpty() ? model::Status::Ok : model::Status::Warning;
    m_store->updatePsu(addr, v, frame.raw, frame.timestampMs, now, bad);
    emit psuUpdated(addr, before != now);
}

} // namespace services
