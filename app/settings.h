#pragma once
#include <QCoreApplication>
#include <QSettings>

// Cấu hình đọc từ rdpu_sim.ini cạnh file chạy; thiếu khóa nào thì ghi giá trị mặc định ra file.
struct Settings {
    int mbCount, trbPerMb, staleMs;
    QString monitorAddress;    // địa chỉ IP (hoặc tên máy) của Gateway; PC là TCP client
    quint16 monitorPort;
    QString monitorReplayFile; // khác rỗng: phát lại file hex thay cho TCP (để thử)
    int replayIntervalMs;
    bool trbCheckCrc, psuCheckCrc;
    bool logEnabled, logAutoStart;
    QString logDir, thresholdsFile, psuThresholdsFile;
    int logPeriodMs;
    int logMaxFileMb;      // tự chia file log khi đạt chừng này MB; 0 = không chia
    QString beamPort;      // RS422 COM gửi bản tin beam 42 byte (không qua Ethernet)
    int beamBaud, beamPeriodMs;
    int psuCount, psuFirstAddr;

    static QString iniPath() { return QCoreApplication::applicationDirPath() + "/rdpu_sim.ini"; }
    static void save(const QString &key, const QVariant &value)
    {
        QSettings(iniPath(), QSettings::IniFormat).setValue(key, value);
    }

    static Settings load()
    {
        QSettings ini(iniPath(), QSettings::IniFormat);
        auto get = [&](const QString &key, const QVariant &def) {
            if (!ini.contains(key)) ini.setValue(key, def);
            return ini.value(key);
        };
        const QString appDir = QCoreApplication::applicationDirPath();
        Settings s;
        s.mbCount = get("system/mbCount", 20).toInt();
        s.trbPerMb = get("system/trbPerMb", 8).toInt();
        s.staleMs = get("system/staleMs", 3000).toInt();
        s.monitorAddress = get("monitor/gatewayAddress", "192.168.1.10").toString();
        s.monitorPort = quint16(get("monitor/gatewayPort", 5000).toUInt());
        s.monitorReplayFile = get("monitor/replayFile", "").toString();
        s.replayIntervalMs = get("monitor/replayIntervalMs", 5).toInt();
        s.trbCheckCrc = get("trb/checkCrc", true).toBool();
        s.psuCheckCrc = get("psu/checkCrc", true).toBool();
        s.logEnabled = get("log/enabled", true).toBool();
        s.logAutoStart = get("log/autoStart", true).toBool(); // false: mở app ở trạng thái chưa ghi, bấm "Bắt đầu ghi" hoặc hẹn giờ
        s.logDir = get("log/dir", appDir + "/logs").toString();
        s.logPeriodMs = get("log/minIntervalMs", 0).toInt(); // 0: ghi mọi bản tin nhận được; >0: tối thiểu ms giữa hai dòng của một thiết bị (đổi trạng thái thì ghi ngay). Khóa mới vì khóa cũ log/periodMs đã bị ghi 10000 vào file ini ở các lần chạy trước
        s.logMaxFileMb = get("log/maxFileMb", 100).toInt();
        s.beamPort = get("beam/port", "").toString();
        s.beamBaud = get("beam/baud", 115200).toInt();
        s.beamPeriodMs = get("beam/periodMs", 10).toInt();   // chu kỳ gửi liên tục mặc định
        s.thresholdsFile = get("alarm/thresholdsFile", appDir + "/thresholds.json").toString();
        s.psuThresholdsFile = get("alarm/psuThresholdsFile", appDir + "/psu_thresholds.json").toString();
        s.psuCount = get("psu/count", 5).toInt();
        s.psuFirstAddr = get("psu/firstAddrRaw", 0).toInt(); // địa chỉ PSU trong bản tin: 0..4 (hiển thị 1..5). Khóa mới vì khóa cũ psu/firstAddr đã bị ghi 1 vào file ini ở các lần chạy trước
        return s;
    }
};
