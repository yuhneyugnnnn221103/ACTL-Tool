#include "psu_store.h"
#include "../proto/psu_monitor_proto.h"

namespace model {

PsuStore::PsuStore(int firstAddr, int count, QObject *parent)
    : QObject(parent), m_firstAddr(firstAddr), m_psus(count) {}

QList<int> PsuStore::clusterAlarms(int addr, int cluster) const
{
    QList<int> out;
    using namespace proto::psumon;
    const bool supply = cluster == kNumCluster;   // cột thứ 5 của tổng quan là nhóm Supply
    const int first = supply ? kIdxSupply0 : clusterField(cluster, ClusterField(0));
    const int n = supply ? kNumSupply : kClusterFields;
    for (int f : psu(addr).alarms)
        if (f >= first && f < first + n) out.append(f);
    return out;
}

bool PsuStore::clusterTripped(int addr, int cluster) const
{
    const PsuState &p = psu(addr);
    return p.frames > 0 && cluster < proto::psumon::kNumCluster && proto::psumon::clusterTripped(p.values, cluster);
}

bool PsuStore::clusterOff(int addr, int cluster) const
{
    const PsuState &p = psu(addr);
    return p.frames > 0 && cluster < proto::psumon::kNumCluster && proto::psumon::clusterOff(p.values, cluster);
}

Status PsuStore::clusterStatus(int addr, int cluster) const
{
    const Status s = psu(addr).status;
    if (s == Status::NoData || s == Status::Lost || s == Status::Updating) return s;
    if (clusterTripped(addr, cluster)) return Status::Trip;
    return clusterAlarms(addr, cluster).isEmpty() ? Status::Ok : Status::Warning;
}

Status PsuStore::clusterDisplayStatus(int addr, int cluster) const
{
    const Status s = psu(addr).status;
    if (s == Status::NoData || s == Status::Updating) return s;
    if (clusterTripped(addr, cluster)) return Status::Trip;
    return clusterAlarms(addr, cluster).isEmpty() ? Status::Ok : Status::Warning;
}

Status PsuStore::displayStatus(int addr) const
{
    const PsuState &p = psu(addr);
    if (p.status != Status::Lost) return p.status;
    if (p.lastLive == Status::Trip) return Status::Trip;
    if (!p.alarms.isEmpty()) return Status::Warning;
    return p.lastLive == Status::Updating ? Status::Updating : Status::Ok;
}

void PsuStore::updatePsu(int addr, const QList<double> &values, const QByteArray &raw, qint64 timestampMs,
                         Status status, const QList<int> &alarms)
{
    if (!contains(addr)) return;
    PsuState &s = m_psus[addr - m_firstAddr];
    namespace pm = proto::psumon;
    const bool first = s.frames == 0 || s.values.size() != values.size();
    const bool reset = !first && values.at(pm::kIdxUptime) < s.values.at(pm::kIdxUptime);   // uptime giảm = PSU vừa reset: mọi bộ đếm về 0
    if (first || reset) {
        s.rxBadCrcBase = quint32(values.at(pm::kIdxRxBadCrc));
        s.txSkippedBase = quint32(values.at(pm::kIdxTxSkipped));
        for (int c = 0; c < pm::kNumCluster; ++c) s.ackTripCount[c] = int(values.at(pm::kIdxTripCount(c)));
    }
    s.values = values;
    s.raw = raw;
    s.alarms = alarms;
    s.lastSeenMs = timestampMs;
    ++s.frames;
    s.noReply = false;                          // có bản tin thật: hết sự cố
    setStatus(addr, status);
}

int PsuStore::rxBadCrcDelta(int addr) const
{
    const PsuState &s = psu(addr);
    return s.frames ? int((quint32(s.values.at(proto::psumon::kIdxRxBadCrc)) - s.rxBadCrcBase) & 0xFFFF) : 0;
}

int PsuStore::txSkippedDelta(int addr) const
{
    const PsuState &s = psu(addr);
    return s.frames ? int((quint32(s.values.at(proto::psumon::kIdxTxSkipped)) - s.txSkippedBase) & 0xFFFF) : 0;
}

bool PsuStore::tripUnacked(int addr, int cluster) const
{
    const PsuState &s = psu(addr);
    return s.frames && int(s.values.at(proto::psumon::kIdxTripCount(cluster))) != s.ackTripCount[cluster];
}

bool PsuStore::anyTripUnacked(int addr) const
{
    for (int c = 0; c < proto::psumon::kNumCluster; ++c) if (tripUnacked(addr, c)) return true;
    return false;
}

void PsuStore::acknowledgeTrips(int addr)
{
    if (!contains(addr)) return;
    PsuState &s = m_psus[addr - m_firstAddr];
    if (!s.frames) return;
    for (int c = 0; c < proto::psumon::kNumCluster; ++c) s.ackTripCount[c] = int(s.values.at(proto::psumon::kIdxTripCount(c)));
}

void PsuStore::markStale(qint64 nowMs, int staleMs)
{
    for (int i = 0; i < m_psus.size(); ++i) {
        PsuState &s = m_psus[i];
        // "?" = không nhận được khung nào (kể cả khung rỗng) trong staleMs; khung rỗng vẫn tính là còn nhận được, lúc đó hiện X.
        if (s.noReply && nowMs - s.lastRxMs > staleMs) s.noReply = false;
        const bool live = s.status == Status::Ok || s.status == Status::Warning || s.status == Status::Trip;
        if (live && nowMs - qMax(s.lastSeenMs, s.lastRxMs) > staleMs) setStatus(m_firstAddr + i, Status::Lost);
    }
}

void PsuStore::recordReply(int addr, bool empty)
{
    if (contains(addr)) m_psus[addr - m_firstAddr].reply.add(empty);
}

void PsuStore::resetReplyStats()
{
    for (PsuState &s : m_psus) s.reply.reset();
}

void PsuStore::setNoReply(int addr, bool on)
{
    if (contains(addr)) m_psus[addr - m_firstAddr].noReply = on;
}

void PsuStore::markEmpty(int addr, qint64 timestampMs)
{
    if (!contains(addr)) return;
    PsuState &s = m_psus[addr - m_firstAddr];
    s.noReply = true;
    s.lastRxMs = timestampMs;
}

void PsuStore::setStatus(int addr, Status to)
{
    PsuState &s = m_psus[addr - m_firstAddr];
    const Status from = s.status;
    if (from == to) return;
    s.status = to;
    if (to != Status::Lost && to != Status::NoData) s.lastLive = to;
    emit psuStatusChanged(addr, from, to);
}

} // namespace model
