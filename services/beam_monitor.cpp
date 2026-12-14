#include "beam_monitor.h"

namespace services {

bool BeamMonitor::registerFrames(core::FrameRegistry &registry) { return registry.add(proto::beameth::forwardSpec()); }

BeamMonitor::BeamMonitor(core::Link *link, QObject *parent) : QObject(parent)
{
    connect(link, &core::Link::frameReceived, this, &BeamMonitor::onFrame);
}

void BeamMonitor::clear()
{
    for (Series &s : m_series) s = Series();
    m_frames = m_bad = 0;
    m_lastMs = 0;
    emit cleared();
}

void BeamMonitor::onFrame(const core::Frame &frame)
{
    if (frame.cmd != proto::beameth::forwardSpec().cmd) return;
    int bad = 0;
    const QList<proto::beameth::Sample> samples = proto::beameth::parseForward(frame.raw, &bad);
    ++m_frames;
    m_bad += bad;
    m_lastMs = frame.timestampMs;
    for (const proto::beameth::Sample &s : samples) {
        Series &x = m_series[s.index];
        if (x.t.size() >= kMaxPoints) {
            const int n = kMaxPoints / 10;   // bỏ một đoạn đầu cho đỡ dịch mảng từng điểm
            x.t.remove(0, n); x.esp.remove(0, n); x.beta.remove(0, n); x.freq.remove(0, n);
        }
        x.t << frame.timestampMs;
        x.esp << s.esp;
        x.beta << s.beta;
        x.freq << s.freqMhz;
        x.modeValue = s.modeValue;
        emit sampleReceived(frame.timestampMs, s, frame.raw.mid(proto::beameth::kForwardHeader + s.index * proto::beameth::kFrameLength, proto::beameth::kFrameLength));
    }
    emit received(frame.timestampMs);
}

} // namespace services
