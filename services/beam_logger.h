#pragma once
// Ghi log beam nhận từ ACTL (Esp, Beta, Freq, Mode theo thời gian) ra file CSV, mở được bằng Excel / Python:
//   <thư mục log>/beam/BEAM_<bắt đầu>_<kết thúc>.csv   (yyyyMMdd-HHmmss; đang ghi thì phần kết thúc là "dang-ghi", đổi tên khi đóng file)
//   Cột: time (giờ máy, mili giây), epoch_ms, mode (01/10/11), esp_deg, beta_deg, freq_mhz, mode_value (byte 9 của MODE), raw_hex (khung 14 byte gốc).
// Mỗi khung con hợp lệ một dòng. Ghi cùng lúc với log giám sát: bật/tắt, hẹn giờ theo LogRecorder (nút "Ghi log" ở thanh trên); tự chia file theo dung lượng.
#include "beam_monitor.h"
#include "log_recorder.h"
#include <QFile>
#include <QTimer>

namespace services {

class BeamLogger : public QObject {
    Q_OBJECT
public:
    // recorder có thể null: khi đó luôn ghi.
    BeamLogger(const QString &dir, BeamMonitor *monitor, const LogRecorder *recorder, QObject *parent = nullptr);
    ~BeamLogger() override { close(); }

    void setMaxFileBytes(qint64 bytes) { m_maxFileBytes = bytes; }
    QString dir() const { return m_dir; }
    QString currentFile() const { return m_file.isOpen() ? m_file.fileName() : QString(); }
    quint64 rows() const { return m_rows; }          // số dòng đã ghi từ lúc mở app
    bool recording() const { return !m_recorder || m_recorder->recording(); }
    void close();                                     // đóng và đổi tên file đang ghi
    void flush();

signals:
    void errorOccurred(const QString &message);

private:
    void onSample(qint64 t, const proto::beameth::Sample &s, const QByteArray &raw);
    bool open(qint64 nowMs);

    QString m_dir;
    const LogRecorder *m_recorder;
    qint64 m_maxFileBytes = 100LL * 1024 * 1024;
    QFile m_file;
    QDateTime m_startedAt;
    quint64 m_rows = 0;
    QTimer m_flushTimer;
    bool m_errorReported = false;
};

} // namespace services
