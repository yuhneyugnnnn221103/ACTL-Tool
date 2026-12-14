#include "beam_logger.h"
#include <QDir>

namespace services {

namespace {
const char kHeader[] = "time,epoch_ms,mode,esp_deg,beta_deg,freq_mhz,mode_value,raw_hex\n";
QString stamp(const QDateTime &t) { return t.toString(QStringLiteral("yyyyMMdd-HHmmss")); }
}

BeamLogger::BeamLogger(const QString &dir, BeamMonitor *monitor, const LogRecorder *recorder, QObject *parent)
    : QObject(parent), m_dir(dir + QStringLiteral("/beam")), m_recorder(recorder)
{
    connect(monitor, &BeamMonitor::sampleReceived, this, &BeamLogger::onSample);
    if (recorder) connect(recorder, &LogRecorder::recordingChanged, this, [this](bool on) { if (!on) close(); });   // dừng ghi log: đóng file beam cùng lúc
    m_flushTimer.setInterval(2000);
    connect(&m_flushTimer, &QTimer::timeout, this, &BeamLogger::flush);
}

bool BeamLogger::open(qint64 nowMs)
{
    QDir().mkpath(m_dir);
    m_startedAt = QDateTime::fromMSecsSinceEpoch(nowMs);
    m_file.setFileName(QStringLiteral("%1/BEAM_%2_dang-ghi.csv").arg(m_dir, stamp(m_startedAt)));
    int n = 1;
    while (m_file.exists()) m_file.setFileName(QStringLiteral("%1/BEAM_%2_dang-ghi_%3.csv").arg(m_dir, stamp(m_startedAt)).arg(++n));
    if (!m_file.open(QIODevice::WriteOnly)) {
        if (!m_errorReported) emit errorOccurred(QStringLiteral("Không mở được file log beam %1: %2").arg(m_file.fileName(), m_file.errorString()));
        m_errorReported = true;
        return false;
    }
    m_errorReported = false;
    m_file.write(kHeader);
    m_flushTimer.start();
    return true;
}

void BeamLogger::close()
{
    if (!m_file.isOpen()) return;
    m_flushTimer.stop();
    const QString old = m_file.fileName();
    m_file.close();
    QString name = old;
    name.replace(QStringLiteral("dang-ghi"), stamp(QDateTime::currentDateTime()));
    if (!QFile::rename(old, name)) emit errorOccurred(QStringLiteral("Không đổi được tên file log beam %1").arg(old));
}

void BeamLogger::flush()
{
    if (!m_file.isOpen()) return;
    m_file.flush();
    if (m_maxFileBytes > 0 && m_file.size() >= m_maxFileBytes) close();   // dòng kế tiếp mở file mới
}

void BeamLogger::onSample(qint64 t, const proto::beameth::Sample &s, const QByteArray &raw)
{
    if (!recording()) return;
    if (!m_file.isOpen() && !open(t)) return;
    const QString line = QStringLiteral("%1,%2,%3,%4,%5,%6,%7,%8\n")
        .arg(QDateTime::fromMSecsSinceEpoch(t).toString(QStringLiteral("yyyy-MM-dd HH:mm:ss.zzz")))
        .arg(t)
        .arg(s.mode, 2, 16, QLatin1Char('0')).arg(s.esp, 0, 'f', 1).arg(s.beta, 0, 'f', 1).arg(s.freqMhz).arg(s.modeValue)
        .arg(QString::fromLatin1(raw.toHex().toUpper()));
    m_file.write(line.toUtf8());
    ++m_rows;
}

} // namespace services
