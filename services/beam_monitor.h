#pragma once
// Nhận bản tin beam do ACTL forward lên PC (RDPU -> RS422 -> ACTL -> Ethernet), bóc tách và lưu lịch sử Esp, Beta, Freq theo thời gian
// cho từng mode (01, 10, 11). Sống ở thread UI.
#include "../core/link.h"
#include "../proto/beam_eth_proto.h"
#include <QObject>
#include <QVector>

namespace services {

class BeamMonitor : public QObject {
    Q_OBJECT
public:
    static constexpr int kMaxPoints = 50000;   // mỗi mode; quá thì bỏ điểm cũ nhất

    struct Series {
        QVector<qint64> t;                      // ms từ epoch
        QVector<double> esp, beta, freq;
        int modeValue = 0;                      // byte 9 của MODE gần nhất
    };

    static bool registerFrames(core::FrameRegistry &registry);
    explicit BeamMonitor(core::Link *link, QObject *parent = nullptr);

    const Series &series(int mode) const { return m_series[mode]; }
    quint64 frames() const { return m_frames; }          // số bản tin 47 byte đã nhận
    quint64 badSubFrames() const { return m_bad; }       // khung con sai CRC / đuôi / mode
    qint64 lastMs() const { return m_lastMs; }
    void clear();

public slots:
    void onFrame(const core::Frame &frame);

signals:
    void received(qint64 timestampMs);
    void sampleReceived(qint64 timestampMs, const proto::beameth::Sample &sample, const QByteArray &rawFrame14);   // từng khung con hợp lệ (cho ghi log)
    void cleared();

private:
    Series m_series[proto::beameth::kFrameCount];
    quint64 m_frames = 0, m_bad = 0;
    qint64 m_lastMs = 0;
};

} // namespace services
